/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_vocs_db_entity_test.c
        @author         Markus Töpfer

        @ingroup        ov_vocs_db

        ------------------------------------------------------------------------
*/
#include "ov_vocs_db_entity.c"
#include "ov_vocs_db_test_helper.h"
#include <ov_test/testrun.h>

int test_ov_vocs_db_create_entity(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(!ov_vocs_db_create_entity(NULL, OV_VOCS_DB_DOMAIN, "domain",
                                      OV_VOCS_DB_SCOPE_DOMAIN, NULL));

    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, NULL,
                                      OV_VOCS_DB_SCOPE_DOMAIN, NULL));

    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "domain",
                                      OV_VOCS_DB_SCOPE_DOMAIN, "project"));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "domain",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));

    // already created domain
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "domain",
                                      OV_VOCS_DB_SCOPE_DOMAIN, NULL));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "project",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain"));

    // already created project
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "project",
                                      OV_VOCS_DB_SCOPE_DOMAIN, "domain"));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "domain2",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));

    // already created project in domain
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "project",
                                      OV_VOCS_DB_SCOPE_DOMAIN, "domain2"));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "project2",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain2"));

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

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loop_project2",
                                     OV_VOCS_DB_SCOPE_PROJECT, "project2"));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "role_project2",
                                     OV_VOCS_DB_SCOPE_PROJECT, "project2"));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user_project2",
                                     OV_VOCS_DB_SCOPE_PROJECT, "project2"));

    // check created JSON

    testrun(ov_value_pointer_get(db->data.domains, "/domain"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain2"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops/loop"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/roles"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/roles/role"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/users"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/users/user"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project/loops"));
    testrun(ov_value_pointer_get(db->data.domains,
                        "/domain/projects/project/loops/loop_project"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles"));
    testrun(ov_value_pointer_get(db->data.domains,
                        "/domain/projects/project/roles/role_project"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project/users"));
    testrun(ov_value_pointer_get(db->data.domains,
                        "/domain/projects/project/users/user_project"));

    testrun(ov_value_pointer_get(db->data.domains, "/domain2"));
    testrun(!ov_value_pointer_get(db->data.domains, "/domain2/loops"));
    testrun(!ov_value_pointer_get(db->data.domains, "/domain2/roles"));
    testrun(!ov_value_pointer_get(db->data.domains, "/domain2/users"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain2/projects"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain2/projects/project2"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain2/projects/project2/loops"));
    testrun(ov_value_pointer_get(db->data.domains,
                        "/domain2/projects/project2/loops/loop_project2"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain2/projects/project2/roles"));
    testrun(ov_value_pointer_get(db->data.domains,
                        "/domain2/projects/project2/roles/role_project2"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain2/projects/project2/users"));
    testrun(ov_value_pointer_get(db->data.domains,
                        "/domain2/projects/project2/users/user_project2"));

    // check created index

    testrun(2 == ov_dict_count(db->index.domains));
    testrun(2 == ov_dict_count(db->index.projects));
    testrun(3 == ov_dict_count(db->index.roles));
    testrun(3 == ov_dict_count(db->index.loops));
    testrun(3 == ov_dict_count(db->index.users));

    testrun(ov_dict_get(db->index.domains, "domain") ==
            ov_value_pointer_get(db->data.domains, "/domain"));
    testrun(ov_dict_get(db->index.domains, "domain2") ==
            ov_value_pointer_get(db->data.domains, "/domain2"));

    testrun(ov_dict_get(db->index.users, "user") ==
            ov_value_pointer_get(db->data.domains, "/domain/users/user"));
    testrun(ov_dict_get(db->index.users, "user_project") ==
            ov_value_pointer_get(db->data.domains,
                        "/domain/projects/project/users/user_project"));
    testrun(ov_dict_get(db->index.users, "user_project2") ==
            ov_value_pointer_get(db->data.domains,
                        "/domain2/projects/project2/users/user_project2"));

    testrun(ov_dict_get(db->index.roles, "role") ==
            ov_value_pointer_get(db->data.domains, "/domain/roles/role"));
    testrun(ov_dict_get(db->index.roles, "role_project") ==
            ov_value_pointer_get(db->data.domains,
                        "/domain/projects/project/roles/role_project"));
    testrun(ov_dict_get(db->index.roles, "role_project2") ==
            ov_value_pointer_get(db->data.domains,
                        "/domain2/projects/project2/roles/role_project2"));

    testrun(ov_dict_get(db->index.loops, "loop") ==
            ov_value_pointer_get(db->data.domains, "/domain/loops/loop"));
    testrun(ov_dict_get(db->index.loops, "loop_project") ==
            ov_value_pointer_get(db->data.domains,
                        "/domain/projects/project/loops/loop_project"));
    testrun(ov_dict_get(db->index.loops, "loop_project2") ==
            ov_value_pointer_get(db->data.domains,
                        "/domain2/projects/project2/loops/loop_project2"));

    /*
        // basic Performance testing

        uint64_t start = 0;
        uint64_t stop = 0;

        uint64_t max = 0;
        uint64_t avg = 0;
        uint64_t x = 0;

        for (int i = 3; i < 13; i++){

            char buffer[100] = {0};
            snprintf(buffer, 100, "domain%i", i);

            start = ov_time_get_current_time_usecs();
            testrun(ov_vocs_db_create_entity(
                db,
                OV_VOCS_DB_DOMAIN,
                buffer,
                OV_VOCS_DB_SCOPE_DOMAIN,
                NULL));
            stop = ov_time_get_current_time_usecs();

            x = stop - start;

            if ( x > max) max = x;
            avg+=x;

        }

        fprintf(stdout, "10 domains avg %"PRIu64" max %"PRIu64" usec\n",
       avg/1000, max);

        avg = 0;
        max = 0;

        for (int i = 3; i < 1003; i++){

            char buffer[100] = {0};
            snprintf(buffer, 100, "user%i", i);

            start = ov_time_get_current_time_usecs();
            testrun(ov_vocs_db_create_entity(
                db,
                OV_VOCS_DB_USER,
                buffer,
                OV_VOCS_DB_SCOPE_DOMAIN,
                "domain"));
            stop = ov_time_get_current_time_usecs();

            x = stop - start;

            if ( x > max) max = x;
            avg+=x;

        }

        fprintf(stdout, "1k user avg %"PRIu64" max %"PRIu64" usec\n", avg/1000,
       max);

        avg = 0;
        max = 0;

        for (int i = 3; i < 1003; i++){

            char buffer[100] = {0};
            snprintf(buffer, 100, "user_project%i", i);

            start = ov_time_get_current_time_usecs();
            testrun(ov_vocs_db_create_entity(
                db,
                OV_VOCS_DB_USER,
                buffer,
                OV_VOCS_DB_SCOPE_PROJECT,
                "project"));
            stop = ov_time_get_current_time_usecs();

            x = stop - start;

            if ( x > max) max = x;
            avg+=x;

        }

        fprintf(stdout, "1k project user avg %"PRIu64" max %"PRIu64" usec\n",
       avg/1000, max);
    */
    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_value *create_id_object(const char *id) {

    ov_value *out = ov_value_object();
    ov_value *val = ov_value_string(id);
    ov_value_object_set(out, "id", val);
    return out;
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_update_entity_key(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "domain",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));

    ov_value *par = NULL;
    ov_value *itm = NULL;
    ov_value *out = NULL;
    ov_value *val = ov_value_true();

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "domain", "key",
                                         val));

    testrun(ov_value_pointer_get(db->data.domains, "/domain"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/id"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/key"));
    testrun(ov_value_is_true(ov_value_pointer_get(db->data.domains, "/domain/key")));

    val = ov_value_free(val);
    val = ov_value_false();

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "domain", "key",
                                         val));

    testrun(ov_value_pointer_get(db->data.domains, "/domain"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/id"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/key"));
    testrun(ov_value_is_false(ov_value_pointer_get(db->data.domains, "/domain/key")));

    val = ov_value_free(val);

    // check projects update

    out = ov_value_object();
    val = create_id_object("project1");
    testrun(ov_value_object_set(out, "project1", val));
    val = create_id_object("project2");
    testrun(ov_value_object_set(out, "project2", val));

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "domain",
                                         OV_KEY_PROJECTS, out));

    testrun(ov_value_pointer_get(db->data.domains, "/domain"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/id"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/key"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project1"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project2"));
    testrun(ov_dict_get(db->index.projects, "project1") ==
            ov_value_pointer_get(db->data.domains, "/domain/projects/project1"));
    testrun(ov_dict_get(db->index.projects, "project2") ==
            ov_value_pointer_get(db->data.domains, "/domain/projects/project2"));

    // check projects update with project content

    itm = create_id_object("user1");
    par = ov_value_object();
    testrun(ov_value_object_set(par, "user1", itm));
    itm = create_id_object("user2");
    testrun(ov_value_object_set(par, "user2", itm));
    testrun(ov_value_object_set(val, OV_KEY_USERS, par));

    itm = create_id_object("role1");
    par = ov_value_object();
    testrun(ov_value_object_set(par, "role1", itm));
    itm = create_id_object("role2");
    testrun(ov_value_object_set(par, "role2", itm));
    testrun(ov_value_object_set(val, OV_KEY_ROLES, par));

    itm = create_id_object("loop1");
    par = ov_value_object();
    testrun(ov_value_object_set(par, "loop1", itm));
    itm = create_id_object("loop2");
    testrun(ov_value_object_set(par, "loop2", itm));
    testrun(ov_value_object_set(val, OV_KEY_LOOPS, par));

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "domain",
                                         OV_KEY_PROJECTS, out));

    // testrun(ov_vocs_db_dump(stdout, db));

    testrun(ov_value_pointer_get(db->data.domains, "/domain"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/id"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/key"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project1"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project2"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project2/users"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project2/users/user1"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project2/users/user2"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project2/roles"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project2/roles/role1"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project2/roles/role2"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project2/loops"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project2/loops/loop1"));
    testrun(ov_dict_get(db->index.projects, "project1") ==
            ov_value_pointer_get(db->data.domains, "/domain/projects/project1"));
    testrun(ov_dict_get(db->index.projects, "project2") ==
            ov_value_pointer_get(db->data.domains, "/domain/projects/project2"));
    testrun(
        ov_dict_get(db->index.users, "user1") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project2/users/user1"));
    testrun(
        ov_dict_get(db->index.users, "user2") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project2/users/user2"));
    testrun(
        ov_dict_get(db->index.roles, "role1") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project2/roles/role1"));
    testrun(
        ov_dict_get(db->index.roles, "role2") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project2/roles/role2"));
    testrun(
        ov_dict_get(db->index.loops, "loop1") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project2/loops/loop1"));

    out = ov_value_free(out);

    out = ov_value_object();
    val = create_id_object("project1");
    testrun(ov_value_object_set(out, "project1", val));

    // check projects update with project content moved to project1

    itm = create_id_object("user1");
    par = ov_value_object();
    testrun(ov_value_object_set(par, "user1", itm));
    itm = create_id_object("user2");
    testrun(ov_value_object_set(par, "user2", itm));
    testrun(ov_value_object_set(val, OV_KEY_USERS, par));

    itm = create_id_object("role1");
    par = ov_value_object();
    testrun(ov_value_object_set(par, "role1", itm));
    itm = create_id_object("role2");
    testrun(ov_value_object_set(par, "role2", itm));
    testrun(ov_value_object_set(val, OV_KEY_ROLES, par));

    itm = create_id_object("loop1");
    par = ov_value_object();
    testrun(ov_value_object_set(par, "loop1", itm));
    itm = create_id_object("loop2");
    testrun(ov_value_object_set(par, "loop2", itm));
    testrun(ov_value_object_set(val, OV_KEY_LOOPS, par));

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "domain",
                                         OV_KEY_PROJECTS, out));

    testrun(ov_value_pointer_get(db->data.domains, "/domain"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/id"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/key"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project1"));
    testrun(!ov_value_pointer_get(db->data.domains, "/domain/projects/project2"));
    testrun(!ov_value_pointer_get(db->data.domains, "/domain/projects/project2/users"));
    testrun(!ov_value_pointer_get(db->data.domains,
                         "/domain/projects/project2/users/user1"));
    testrun(!ov_value_pointer_get(db->data.domains,
                         "/domain/projects/project2/users/user2"));
    testrun(!ov_value_pointer_get(db->data.domains, "/domain/projects/project2/roles"));
    testrun(!ov_value_pointer_get(db->data.domains,
                         "/domain/projects/project2/roles/role1"));
    testrun(!ov_value_pointer_get(db->data.domains,
                         "/domain/projects/project2/roles/role2"));
    testrun(!ov_value_pointer_get(db->data.domains, "/domain/projects/project2/loops"));
    testrun(!ov_value_pointer_get(db->data.domains,
                         "/domain/projects/project2/loops/loop1"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project1/users"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project1/users/user1"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project1/users/user2"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project1/roles"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project1/roles/role1"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project1/roles/role2"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project1/loops"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project1/loops/loop1"));
    testrun(ov_dict_get(db->index.projects, "project1") ==
            ov_value_pointer_get(db->data.domains, "/domain/projects/project1"));
    testrun(ov_dict_get(db->index.projects, "project2") ==
            ov_value_pointer_get(db->data.domains, "/domain/projects/project2"));
    testrun(
        ov_dict_get(db->index.users, "user1") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project1/users/user1"));
    testrun(
        ov_dict_get(db->index.users, "user2") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project1/users/user2"));
    testrun(
        ov_dict_get(db->index.roles, "role1") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project1/roles/role1"));
    testrun(
        ov_dict_get(db->index.roles, "role2") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project1/roles/role2"));
    testrun(
        ov_dict_get(db->index.loops, "loop1") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project1/loops/loop1"));

    // update with empty projects

    out = ov_value_free(out);
    out = ov_value_object();

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "domain",
                                         OV_KEY_PROJECTS, out));

    // testrun(ov_vocs_db_dump(stdout, db));

    testrun(ov_value_pointer_get(db->data.domains, "/domain"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/id"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/key"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects"));
    testrun(1 == ov_value_object_count(db->data.domains));
    testrun(3 ==
            ov_value_object_count(ov_value_pointer_get(db->data.domains, "/domain")));
    testrun(0 == ov_value_object_count(
                     ov_value_pointer_get(db->data.domains, "/domain/projects")));
    testrun(0 == ov_dict_count(db->index.projects));
    testrun(0 == ov_dict_count(db->index.users));
    testrun(0 == ov_dict_count(db->index.roles));
    testrun(0 == ov_dict_count(db->index.loops));

    // update domain users

    out = ov_value_free(out);
    out = ov_value_object();

    itm = create_id_object("user1");
    testrun(ov_value_object_set(out, "user1", itm));
    itm = create_id_object("user2");
    testrun(ov_value_object_set(out, "user2", itm));

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "domain",
                                         OV_KEY_USERS, out));

    // testrun(ov_vocs_db_dump(stdout, db));

    testrun(ov_value_pointer_get(db->data.domains, "/domain"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/id"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/key"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/users"));
    testrun(1 == ov_value_object_count(db->data.domains));
    testrun(4 ==
            ov_value_object_count(ov_value_pointer_get(db->data.domains, "/domain")));
    testrun(0 == ov_value_object_count(
                     ov_value_pointer_get(db->data.domains, "/domain/projects")));
    testrun(2 == ov_value_object_count(
                     ov_value_pointer_get(db->data.domains, "/domain/users")));
    testrun(0 == ov_dict_count(db->index.projects));
    testrun(2 == ov_dict_count(db->index.users));
    testrun(0 == ov_dict_count(db->index.roles));
    testrun(0 == ov_dict_count(db->index.loops));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/users/user1"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/users/user2"));
    testrun(ov_dict_get(db->index.users, "user1") ==
            ov_value_pointer_get(db->data.domains, "/domain/users/user1"));
    testrun(ov_dict_get(db->index.users, "user2") ==
            ov_value_pointer_get(db->data.domains, "/domain/users/user2"));

    // update domain roles

    out = ov_value_free(out);
    out = ov_value_object();

    itm = create_id_object("role1");
    testrun(ov_value_object_set(out, "role1", itm));
    itm = create_id_object("role2");
    testrun(ov_value_object_set(out, "role2", itm));
    itm = create_id_object("role3");
    testrun(ov_value_object_set(out, "role3", itm));

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "domain",
                                         OV_KEY_ROLES, out));

    // testrun(ov_vocs_db_dump(stdout, db));

    testrun(ov_value_pointer_get(db->data.domains, "/domain"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/id"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/key"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/users"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/roles"));
    testrun(1 == ov_value_object_count(db->data.domains));
    testrun(5 ==
            ov_value_object_count(ov_value_pointer_get(db->data.domains, "/domain")));
    testrun(0 == ov_value_object_count(
                     ov_value_pointer_get(db->data.domains, "/domain/projects")));
    testrun(2 == ov_value_object_count(
                     ov_value_pointer_get(db->data.domains, "/domain/users")));
    testrun(3 == ov_value_object_count(
                     ov_value_pointer_get(db->data.domains, "/domain/roles")));
    testrun(0 == ov_dict_count(db->index.projects));
    testrun(2 == ov_dict_count(db->index.users));
    testrun(3 == ov_dict_count(db->index.roles));
    testrun(0 == ov_dict_count(db->index.loops));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/roles/role1"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/roles/role2"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/roles/role3"));
    testrun(ov_dict_get(db->index.roles, "role1") ==
            ov_value_pointer_get(db->data.domains, "/domain/roles/role1"));
    testrun(ov_dict_get(db->index.roles, "role2") ==
            ov_value_pointer_get(db->data.domains, "/domain/roles/role2"));
    testrun(ov_dict_get(db->index.roles, "role3") ==
            ov_value_pointer_get(db->data.domains, "/domain/roles/role3"));

    // update domain loops

    out = ov_value_free(out);
    out = ov_value_object();

    itm = create_id_object("loop1");
    testrun(ov_value_object_set(out, "loop1", itm));
    itm = create_id_object("loop2");
    testrun(ov_value_object_set(out, "loop2", itm));
    itm = create_id_object("loop3");
    testrun(ov_value_object_set(out, "loop3", itm));
    itm = create_id_object("loop4");
    testrun(ov_value_object_set(out, "loop4", itm));

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "domain",
                                         OV_KEY_LOOPS, out));

    // testrun(ov_vocs_db_dump(stdout, db));

    testrun(ov_value_pointer_get(db->data.domains, "/domain"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/id"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/key"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/users"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/roles"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops"));
    testrun(1 == ov_value_object_count(db->data.domains));
    testrun(6 ==
            ov_value_object_count(ov_value_pointer_get(db->data.domains, "/domain")));
    testrun(0 == ov_value_object_count(
                     ov_value_pointer_get(db->data.domains, "/domain/projects")));
    testrun(2 == ov_value_object_count(
                     ov_value_pointer_get(db->data.domains, "/domain/users")));
    testrun(3 == ov_value_object_count(
                     ov_value_pointer_get(db->data.domains, "/domain/roles")));
    testrun(4 == ov_value_object_count(
                     ov_value_pointer_get(db->data.domains, "/domain/loops")));
    testrun(0 == ov_dict_count(db->index.projects));
    testrun(2 == ov_dict_count(db->index.users));
    testrun(3 == ov_dict_count(db->index.roles));
    testrun(4 == ov_dict_count(db->index.loops));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops/loop1"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops/loop2"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops/loop3"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops/loop4"));
    testrun(ov_dict_get(db->index.loops, "loop1") ==
            ov_value_pointer_get(db->data.domains, "/domain/loops/loop1"));
    testrun(ov_dict_get(db->index.loops, "loop2") ==
            ov_value_pointer_get(db->data.domains, "/domain/loops/loop2"));
    testrun(ov_dict_get(db->index.loops, "loop3") ==
            ov_value_pointer_get(db->data.domains, "/domain/loops/loop3"));
    testrun(ov_dict_get(db->index.loops, "loop4") ==
            ov_value_pointer_get(db->data.domains, "/domain/loops/loop4"));

    out = ov_value_free(out);
    out = ov_value_object();
    val = create_id_object("project");
    testrun(ov_value_object_set(out, "project", val));

    // entity unknown

    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "unknown",
                                          OV_KEY_PROJECT, out));

    // create project for testing

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "domain",
                                         OV_KEY_PROJECTS, out));

    // testrun(ov_vocs_db_dump(stdout, db));

    testrun(1 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(2 == ov_dict_count(db->index.users));
    testrun(3 == ov_dict_count(db->index.roles));
    testrun(4 == ov_dict_count(db->index.loops));

    // update some key in project

    out = ov_value_free(out);
    out = ov_value_true();

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project",
                                         "key", out));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project/key"));
    testrun(ov_value_is_true(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/key")));
    testrun(!ov_value_pointer_get(db->data.domains, "/domain/projects/project/users"));
    testrun(!ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles"));
    testrun(!ov_value_pointer_get(db->data.domains, "/domain/projects/project/loops"));

    // update project users

    out = ov_value_free(out);
    out = ov_value_object();

    itm = create_id_object("user3");
    testrun(ov_value_object_set(out, "user3", itm));
    itm = create_id_object("user4");
    testrun(ov_value_object_set(out, "user4", itm));

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project",
                                         OV_KEY_USERS, out));

    // testrun(ov_vocs_db_dump(stdout, db));

    testrun(1 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(4 == ov_dict_count(db->index.users));
    testrun(3 == ov_dict_count(db->index.roles));
    testrun(4 == ov_dict_count(db->index.loops));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project/users"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/users/user3"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/users/user4"));

    testrun(ov_dict_get(db->index.users, "user1") ==
            ov_value_pointer_get(db->data.domains, "/domain/users/user1"));
    testrun(ov_dict_get(db->index.users, "user2") ==
            ov_value_pointer_get(db->data.domains, "/domain/users/user2"));
    testrun(
        ov_dict_get(db->index.users, "user3") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/users/user3"));
    testrun(
        ov_dict_get(db->index.users, "user4") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/users/user4"));

    // update project with existing users

    out = ov_value_free(out);
    out = ov_value_object();

    itm = create_id_object("user3");
    testrun(ov_value_object_set(out, "user3", itm));
    itm = create_id_object("user1");
    testrun(ov_value_object_set(out, "user1", itm));

    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project",
                                          OV_KEY_USERS, out));

    // testrun(ov_vocs_db_dump(stdout, db));

    testrun(1 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(4 == ov_dict_count(db->index.users));
    testrun(3 == ov_dict_count(db->index.roles));
    testrun(4 == ov_dict_count(db->index.loops));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project/users"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/users/user3"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/users/user4"));

    testrun(ov_dict_get(db->index.users, "user1") ==
            ov_value_pointer_get(db->data.domains, "/domain/users/user1"));
    testrun(ov_dict_get(db->index.users, "user2") ==
            ov_value_pointer_get(db->data.domains, "/domain/users/user2"));
    testrun(
        ov_dict_get(db->index.users, "user3") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/users/user3"));
    testrun(
        ov_dict_get(db->index.users, "user4") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/users/user4"));

    // update project with project owned existing users

    out = ov_value_free(out);
    out = ov_value_object();

    itm = create_id_object("user3");
    testrun(ov_value_object_set(out, "user3", itm));

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project",
                                         OV_KEY_USERS, out));

    // testrun(ov_vocs_db_dump(stdout, db));

    testrun(1 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(3 == ov_dict_count(db->index.users));
    testrun(3 == ov_dict_count(db->index.roles));
    testrun(4 == ov_dict_count(db->index.loops));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project/users"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/users/user3"));
    testrun(
        !ov_value_pointer_get(db->data.domains, "/domain/projects/project/users/user4"));

    testrun(ov_dict_get(db->index.users, "user1") ==
            ov_value_pointer_get(db->data.domains, "/domain/users/user1"));
    testrun(ov_dict_get(db->index.users, "user2") ==
            ov_value_pointer_get(db->data.domains, "/domain/users/user2"));
    testrun(
        ov_dict_get(db->index.users, "user3") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/users/user3"));

    // update project roles

    out = ov_value_free(out);
    out = ov_value_object();

    itm = create_id_object("role4");
    testrun(ov_value_object_set(out, "role4", itm));
    itm = create_id_object("role5");
    testrun(ov_value_object_set(out, "role5", itm));

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project",
                                         OV_KEY_ROLES, out));

    // testrun(ov_vocs_db_dump(stdout, db));

    testrun(1 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(3 == ov_dict_count(db->index.users));
    testrun(5 == ov_dict_count(db->index.roles));
    testrun(4 == ov_dict_count(db->index.loops));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles/role4"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles/role5"));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/roles/role1"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/roles/role2"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/roles/role3"));
    testrun(ov_dict_get(db->index.roles, "role1") ==
            ov_value_pointer_get(db->data.domains, "/domain/roles/role1"));
    testrun(ov_dict_get(db->index.roles, "role2") ==
            ov_value_pointer_get(db->data.domains, "/domain/roles/role2"));
    testrun(ov_dict_get(db->index.roles, "role3") ==
            ov_value_pointer_get(db->data.domains, "/domain/roles/role3"));
    testrun(
        ov_dict_get(db->index.roles, "role4") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles/role4"));
    testrun(
        ov_dict_get(db->index.roles, "role5") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles/role5"));

    // update project with existing roles

    out = ov_value_free(out);
    out = ov_value_object();

    itm = create_id_object("role4");
    testrun(ov_value_object_set(out, "role4", itm));
    itm = create_id_object("role1");
    testrun(ov_value_object_set(out, "role1", itm));

    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project",
                                          OV_KEY_ROLES, out));

    // testrun(ov_vocs_db_dump(stdout, db));

    testrun(1 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(3 == ov_dict_count(db->index.users));
    testrun(5 == ov_dict_count(db->index.roles));
    testrun(4 == ov_dict_count(db->index.loops));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles/role4"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles/role5"));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/roles/role1"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/roles/role2"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/roles/role3"));
    testrun(ov_dict_get(db->index.roles, "role1") ==
            ov_value_pointer_get(db->data.domains, "/domain/roles/role1"));
    testrun(ov_dict_get(db->index.roles, "role2") ==
            ov_value_pointer_get(db->data.domains, "/domain/roles/role2"));
    testrun(ov_dict_get(db->index.roles, "role3") ==
            ov_value_pointer_get(db->data.domains, "/domain/roles/role3"));
    testrun(
        ov_dict_get(db->index.roles, "role4") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles/role4"));
    testrun(
        ov_dict_get(db->index.roles, "role5") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles/role5"));

    // update project with existing roles owned by project

    out = ov_value_free(out);
    out = ov_value_object();

    itm = create_id_object("role4");
    testrun(ov_value_object_set(out, "role4", itm));

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project",
                                         OV_KEY_ROLES, out));

    // testrun(ov_vocs_db_dump(stdout, db));

    testrun(1 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(3 == ov_dict_count(db->index.users));
    testrun(4 == ov_dict_count(db->index.roles));
    testrun(4 == ov_dict_count(db->index.loops));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles/role4"));
    testrun(
        !ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles/role5"));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/roles/role1"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/roles/role2"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/roles/role3"));
    testrun(ov_dict_get(db->index.roles, "role1") ==
            ov_value_pointer_get(db->data.domains, "/domain/roles/role1"));
    testrun(ov_dict_get(db->index.roles, "role2") ==
            ov_value_pointer_get(db->data.domains, "/domain/roles/role2"));
    testrun(ov_dict_get(db->index.roles, "role3") ==
            ov_value_pointer_get(db->data.domains, "/domain/roles/role3"));
    testrun(
        ov_dict_get(db->index.roles, "role4") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles/role4"));

    // update project loops

    out = ov_value_free(out);
    out = ov_value_object();

    itm = create_id_object("loop5");
    testrun(ov_value_object_set(out, "loop5", itm));
    itm = create_id_object("loop6");
    testrun(ov_value_object_set(out, "loop6", itm));

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project",
                                         OV_KEY_LOOPS, out));

    // testrun(ov_vocs_db_dump(stdout, db));

    testrun(1 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(3 == ov_dict_count(db->index.users));
    testrun(4 == ov_dict_count(db->index.roles));
    testrun(6 == ov_dict_count(db->index.loops));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/loops/loop5"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/loops/loop6"));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops/loop1"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops/loop2"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops/loop3"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops/loop4"));
    testrun(ov_dict_get(db->index.loops, "loop1") ==
            ov_value_pointer_get(db->data.domains, "/domain/loops/loop1"));
    testrun(ov_dict_get(db->index.loops, "loop2") ==
            ov_value_pointer_get(db->data.domains, "/domain/loops/loop2"));
    testrun(ov_dict_get(db->index.loops, "loop3") ==
            ov_value_pointer_get(db->data.domains, "/domain/loops/loop3"));
    testrun(ov_dict_get(db->index.loops, "loop4") ==
            ov_value_pointer_get(db->data.domains, "/domain/loops/loop4"));
    testrun(
        ov_dict_get(db->index.loops, "loop5") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/loops/loop5"));
    testrun(
        ov_dict_get(db->index.loops, "loop6") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/loops/loop6"));

    // update project with existing loops

    out = ov_value_free(out);
    out = ov_value_object();

    itm = create_id_object("loop1");
    testrun(ov_value_object_set(out, "loop1", itm));
    itm = create_id_object("loop6");
    testrun(ov_value_object_set(out, "loop6", itm));

    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project",
                                          OV_KEY_LOOPS, out));

    // testrun(ov_vocs_db_dump(stdout, db));

    testrun(1 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(3 == ov_dict_count(db->index.users));
    testrun(4 == ov_dict_count(db->index.roles));
    testrun(6 == ov_dict_count(db->index.loops));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/loops/loop5"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/loops/loop6"));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops/loop1"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops/loop2"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops/loop3"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops/loop4"));
    testrun(ov_dict_get(db->index.loops, "loop1") ==
            ov_value_pointer_get(db->data.domains, "/domain/loops/loop1"));
    testrun(ov_dict_get(db->index.loops, "loop2") ==
            ov_value_pointer_get(db->data.domains, "/domain/loops/loop2"));
    testrun(ov_dict_get(db->index.loops, "loop3") ==
            ov_value_pointer_get(db->data.domains, "/domain/loops/loop3"));
    testrun(ov_dict_get(db->index.loops, "loop4") ==
            ov_value_pointer_get(db->data.domains, "/domain/loops/loop4"));
    testrun(
        ov_dict_get(db->index.loops, "loop5") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/loops/loop5"));
    testrun(
        ov_dict_get(db->index.loops, "loop6") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/loops/loop6"));

    // update project with existing loops owned by project

    out = ov_value_free(out);
    out = ov_value_object();

    itm = create_id_object("loop5");
    testrun(ov_value_object_set(out, "loop5", itm));
    itm = create_id_object("loop6");
    testrun(ov_value_object_set(out, "loop6", itm));

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project",
                                         OV_KEY_LOOPS, out));

    // testrun(ov_vocs_db_dump(stdout, db));

    testrun(1 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(3 == ov_dict_count(db->index.users));
    testrun(4 == ov_dict_count(db->index.roles));
    testrun(6 == ov_dict_count(db->index.loops));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/loops/loop5"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/loops/loop6"));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops/loop1"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops/loop2"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops/loop3"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops/loop4"));
    testrun(ov_dict_get(db->index.loops, "loop1") ==
            ov_value_pointer_get(db->data.domains, "/domain/loops/loop1"));
    testrun(ov_dict_get(db->index.loops, "loop2") ==
            ov_value_pointer_get(db->data.domains, "/domain/loops/loop2"));
    testrun(ov_dict_get(db->index.loops, "loop3") ==
            ov_value_pointer_get(db->data.domains, "/domain/loops/loop3"));
    testrun(ov_dict_get(db->index.loops, "loop4") ==
            ov_value_pointer_get(db->data.domains, "/domain/loops/loop4"));
    testrun(
        ov_dict_get(db->index.loops, "loop5") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/loops/loop5"));
    testrun(
        ov_dict_get(db->index.loops, "loop6") ==
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/loops/loop6"));

    // update user entity

    out = ov_value_free(out);
    out = ov_value_object();

    itm = create_id_object("something");
    testrun(ov_value_object_set(out, "something", itm));
    itm = create_id_object("name");
    testrun(ov_value_object_set(out, "username", itm));

    testrun(
        ov_vocs_db_update_entity_key(db, OV_VOCS_DB_USER, "user1", "key", out));

    // testrun(ov_vocs_db_dump(stdout, db));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/users/user1/key"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/users/user1/key/something/id"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/users/user1/key/username/id"));

    // update role entity

    out = ov_value_free(out);
    out = ov_value_object();

    itm = create_id_object("something");
    testrun(ov_value_object_set(out, "something", itm));
    itm = create_id_object("name");
    testrun(ov_value_object_set(out, "username", itm));

    testrun(
        ov_vocs_db_update_entity_key(db, OV_VOCS_DB_ROLE, "role1", "key", out));

    // testrun(ov_vocs_db_dump(stdout, db));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/roles/role1/key"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/roles/role1/key/something/id"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/roles/role1/key/username/id"));

    // update loop entity

    out = ov_value_free(out);
    out = ov_value_object();

    itm = create_id_object("something");
    testrun(ov_value_object_set(out, "something", itm));
    itm = create_id_object("name");
    testrun(ov_value_object_set(out, "username", itm));

    testrun(
        ov_vocs_db_update_entity_key(db, OV_VOCS_DB_LOOP, "loop1", "key", out));

    // testrun(ov_vocs_db_dump(stdout, db));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops/loop1/key"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/loops/loop1/key/something/id"));
    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/loops/loop1/key/username/id"));

    out = ov_value_free(out);

    testrun(1 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(3 == ov_dict_count(db->index.users));
    testrun(4 == ov_dict_count(db->index.roles));
    testrun(6 == ov_dict_count(db->index.loops));

    // test delete

    testrun(ov_value_pointer_get(db->data.domains, "/domain/loops/loop1"));
    testrun(ov_dict_get(db->index.loops, "loop1") ==
            ov_value_pointer_get(db->data.domains, "/domain/loops/loop1"));

    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_LOOP, "loop1"));

    testrun(!ov_value_pointer_get(db->data.domains, "/domain/loops/loop1"));
    testrun(ov_dict_get(db->index.loops, "loop1") == NULL);

    testrun(1 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(3 == ov_dict_count(db->index.users));
    testrun(4 == ov_dict_count(db->index.roles));
    testrun(5 == ov_dict_count(db->index.loops));

    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/loops/loop5"));

    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_LOOP, "loop5"));

    testrun(
        !ov_value_pointer_get(db->data.domains, "/domain/projects/project/loops/loop1"));
    testrun(ov_dict_get(db->index.loops, "loop5") == NULL);

    testrun(1 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(3 == ov_dict_count(db->index.users));
    testrun(4 == ov_dict_count(db->index.roles));
    testrun(4 == ov_dict_count(db->index.loops));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/roles/role1"));
    testrun(ov_dict_get(db->index.roles, "role1") ==
            ov_value_pointer_get(db->data.domains, "/domain/roles/role1"));

    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_ROLE, "role1"));

    testrun(!ov_value_pointer_get(db->data.domains, "/domain/roles/role1"));
    testrun(ov_dict_get(db->index.loops, "role1") == NULL);

    testrun(1 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(3 == ov_dict_count(db->index.users));
    testrun(3 == ov_dict_count(db->index.roles));
    testrun(4 == ov_dict_count(db->index.loops));

    testrun(
        ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles/role4"));

    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_ROLE, "role4"));

    testrun(
        !ov_value_pointer_get(db->data.domains, "/domain/projects/project/roles/role4"));
    testrun(ov_dict_get(db->index.loops, "role4") == NULL);

    testrun(1 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(3 == ov_dict_count(db->index.users));
    testrun(2 == ov_dict_count(db->index.roles));
    testrun(4 == ov_dict_count(db->index.loops));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/users/user1"));
    testrun(ov_dict_get(db->index.users, "user1") ==
            ov_value_pointer_get(db->data.domains, "/domain/users/user1"));

    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_USER, "user1"));

    testrun(!ov_value_pointer_get(db->data.domains, "/domain/users/user1"));
    testrun(ov_dict_get(db->index.loops, "user1") == NULL);

    testrun(1 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(2 == ov_dict_count(db->index.users));
    testrun(2 == ov_dict_count(db->index.roles));
    testrun(4 == ov_dict_count(db->index.loops));

    testrun(ov_value_pointer_get(db->data.domains, "/domain/projects/project"));
    testrun(ov_dict_get(db->index.projects, "project") ==
            ov_value_pointer_get(db->data.domains, "/domain/projects/project"));

    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_PROJECT, "project"));

    testrun(!ov_value_pointer_get(db->data.domains, "/domain/projects/project"));
    testrun(ov_dict_get(db->index.loops, "project") == NULL);

    // testrun(ov_vocs_db_dump(stdout, db));

    testrun(1 == ov_dict_count(db->index.domains));
    testrun(0 == ov_dict_count(db->index.projects));
    testrun(1 == ov_dict_count(db->index.users));
    testrun(2 == ov_dict_count(db->index.roles));
    testrun(3 == ov_dict_count(db->index.loops));

    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_DOMAIN, "domain"));

    // testrun(ov_vocs_db_dump(stdout, db));

    testrun(0 == ov_dict_count(db->index.domains));
    testrun(0 == ov_dict_count(db->index.projects));
    testrun(0 == ov_dict_count(db->index.users));
    testrun(0 == ov_dict_count(db->index.roles));
    testrun(0 == ov_dict_count(db->index.loops));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_delete_entity_key(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    testrun(3 == ov_dict_count(db->index.domains));
    testrun(3 == ov_dict_count(db->index.projects));
    testrun(12 == ov_dict_count(db->index.users));
    testrun(9 == ov_dict_count(db->index.roles));
    testrun(9 == ov_dict_count(db->index.loops));

    testrun(
        !ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_USER, "unknown", "key"));

    testrun(ov_value_pointer_get(db->data.domains,
                        "/domain3/projects/project3/users/user31/id"));
    testrun(ov_dict_get(db->index.users, "user31"));

    testrun(!ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_USER, "user31", "id"));

    /* a password was deleted, which update refused */
    testrun(ov_vocs_db_set_password(db, "user31", "secret"));
    testrun(ov_vocs_db_authenticate(db, "user31", "secret"));
    ov_value *pw = ov_value_string("other");
    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_USER, "user31",
                                          OV_KEY_PASSWORD, pw));
    pw = ov_value_free(pw);
    testrun(!ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_USER, "user31",
                                          OV_KEY_PASSWORD));
    testrun(ov_value_pointer_get(db->data.domains,
                        "/domain3/projects/project3/users/user31/password"));
    testrun(ov_vocs_db_authenticate(db, "user31", "secret"));
    testrun(!ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_LOOP, "loop31",
                                          OV_KEY_PASSWORD));
    testrun(!ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_DOMAIN, "domain3",
                                          OV_KEY_PASSWORD));

    /* no entity type, or an entity type without keys */
    testrun(!ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_ENTITY_ERROR,
                                          "user31", "unknown"));

    testrun(
        ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_USER, "user31", "unknown"));

    testrun(ov_value_pointer_get(db->data.domains,
                        "/domain3/projects/project3/users/user31/id"));
    testrun(ov_dict_get(db->index.users, "user31"));

    testrun(ov_value_pointer_get(db->data.domains,
                        "/domain3/projects/project3/roles/role31/id"));
    testrun(ov_dict_get(db->index.roles, "role31"));

    testrun(!ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_ROLE, "role31", "id"));

    testrun(
        ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_ROLE, "role31", "unknown"));

    testrun(ov_value_pointer_get(db->data.domains,
                        "/domain3/projects/project3/roles/role31/id"));
    testrun(ov_dict_get(db->index.roles, "role31"));

    testrun(ov_value_pointer_get(db->data.domains,
                        "/domain3/projects/project3/loops/loop31/id"));

    testrun(!ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_LOOP, "loop31", "id"));

    testrun(
        ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_LOOP, "loop31", "unknown"));

    testrun(ov_value_pointer_get(db->data.domains,
                        "/domain3/projects/project3/loops/loop31/id"));

    testrun(ov_value_pointer_get(db->data.domains, "/domain3/projects/project3/id"));

    testrun(!ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_PROJECT, "project3",
                                          "id"));

    testrun(ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_PROJECT, "project3",
                                         "unknown"));

    testrun(ov_value_pointer_get(db->data.domains, "/domain3/projects/project3/id"));

    testrun(3 == ov_dict_count(db->index.domains));
    testrun(3 == ov_dict_count(db->index.projects));
    testrun(12 == ov_dict_count(db->index.users));
    testrun(9 == ov_dict_count(db->index.roles));
    testrun(9 == ov_dict_count(db->index.loops));

    testrun(ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_PROJECT, "project3",
                                         "users"));

    testrun(!ov_value_pointer_get(db->data.domains, "/domain3/projects/project3/users"));

    testrun(3 == ov_dict_count(db->index.domains));
    testrun(3 == ov_dict_count(db->index.projects));
    testrun(9 == ov_dict_count(db->index.users));
    testrun(9 == ov_dict_count(db->index.roles));
    testrun(9 == ov_dict_count(db->index.loops));

    testrun(ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_PROJECT, "project3",
                                         "roles"));

    testrun(!ov_value_pointer_get(db->data.domains, "/domain3/projects/project3/roles"));

    testrun(3 == ov_dict_count(db->index.domains));
    testrun(3 == ov_dict_count(db->index.projects));
    testrun(9 == ov_dict_count(db->index.users));
    testrun(6 == ov_dict_count(db->index.roles));
    testrun(9 == ov_dict_count(db->index.loops));

    testrun(ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_PROJECT, "project3",
                                         "loops"));

    testrun(!ov_value_pointer_get(db->data.domains, "/domain3/projects/project3/loops"));

    testrun(3 == ov_dict_count(db->index.domains));
    testrun(3 == ov_dict_count(db->index.projects));
    testrun(9 == ov_dict_count(db->index.users));
    testrun(6 == ov_dict_count(db->index.roles));
    testrun(6 == ov_dict_count(db->index.loops));

    testrun(ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_DOMAIN, "domain3",
                                         "projects"));

    testrun(!ov_value_pointer_get(db->data.domains, "/domain3/projects"));

    testrun(3 == ov_dict_count(db->index.domains));
    testrun(2 == ov_dict_count(db->index.projects));
    testrun(9 == ov_dict_count(db->index.users));
    testrun(6 == ov_dict_count(db->index.roles));
    testrun(6 == ov_dict_count(db->index.loops));

    testrun(ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_DOMAIN, "domain2",
                                         "projects"));

    testrun(!ov_value_pointer_get(db->data.domains, "/domain2/projects"));

    testrun(3 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(6 == ov_dict_count(db->index.users));
    testrun(3 == ov_dict_count(db->index.roles));
    testrun(3 == ov_dict_count(db->index.loops));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_delete_entity(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    testrun(3 == ov_dict_count(db->index.domains));
    testrun(3 == ov_dict_count(db->index.projects));
    testrun(12 == ov_dict_count(db->index.users));
    testrun(9 == ov_dict_count(db->index.roles));
    testrun(9 == ov_dict_count(db->index.loops));

    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_DOMAIN, "domain3"));

    testrun(2 == ov_dict_count(db->index.domains));
    testrun(2 == ov_dict_count(db->index.projects));
    testrun(8 == ov_dict_count(db->index.users));
    testrun(6 == ov_dict_count(db->index.roles));
    testrun(6 == ov_dict_count(db->index.loops));

    // non existing entries

    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_DOMAIN, "domain3"));

    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_PROJECT, "domain3"));

    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_LOOP, "domain3"));

    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_ROLE, "domain3"));

    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_USER, "domain3"));

    testrun(2 == ov_dict_count(db->index.domains));
    testrun(2 == ov_dict_count(db->index.projects));
    testrun(8 == ov_dict_count(db->index.users));
    testrun(6 == ov_dict_count(db->index.roles));
    testrun(6 == ov_dict_count(db->index.loops));

    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_PROJECT, "project2"));

    testrun(2 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(5 == ov_dict_count(db->index.users));
    testrun(3 == ov_dict_count(db->index.roles));
    testrun(3 == ov_dict_count(db->index.loops));

    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_LOOP, "loop13"));

    testrun(2 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(5 == ov_dict_count(db->index.users));
    testrun(3 == ov_dict_count(db->index.roles));
    testrun(2 == ov_dict_count(db->index.loops));

    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_ROLE, "role13"));

    testrun(2 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(5 == ov_dict_count(db->index.users));
    testrun(2 == ov_dict_count(db->index.roles));
    testrun(2 == ov_dict_count(db->index.loops));

    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_USER, "user13"));

    testrun(2 == ov_dict_count(db->index.domains));
    testrun(1 == ov_dict_count(db->index.projects));
    testrun(4 == ov_dict_count(db->index.users));
    testrun(2 == ov_dict_count(db->index.roles));
    testrun(2 == ov_dict_count(db->index.loops));

    // testrun(ov_vocs_db_dump(stdout, db));

    // verify data state of test db
    testrun(2 == ov_value_object_count(db->data.domains));
    testrun(ov_value_pointer_get(db->data.domains, "/domain1"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain2"));
    testrun(3 ==
            ov_value_object_count(ov_value_pointer_get(db->data.domains, "/domain1")));
    testrun(ov_value_pointer_get(db->data.domains, "/domain1/id"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain1/projects"));
    testrun(3 ==
            ov_value_object_count(ov_value_pointer_get(db->data.domains, "/domain2")));
    testrun(ov_value_pointer_get(db->data.domains, "/domain2/id"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain2/projects"));
    testrun(0 == ov_value_object_count(
                     ov_value_pointer_get(db->data.domains, "/domain2/projects")));
    testrun(1 == ov_value_object_count(
                     ov_value_pointer_get(db->data.domains, "/domain1/projects")));
    testrun(4 == ov_value_object_count(ov_value_pointer_get(
                     db->data.domains, "/domain1/projects/project1")));
    testrun(ov_value_pointer_get(db->data.domains, "/domain1/projects/project1/id"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain1/projects/project1/users"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain1/projects/project1/roles"));
    testrun(ov_value_pointer_get(db->data.domains, "/domain1/projects/project1/loops"));
    testrun(ov_value_pointer_get(db->data.domains,
                        "/domain1/projects/project1/users/user11"));
    testrun(ov_value_pointer_get(db->data.domains,
                        "/domain1/projects/project1/users/user12"));
    testrun(ov_value_pointer_get(db->data.domains,
                        "/domain1/projects/project1/roles/role11"));
    testrun(ov_value_pointer_get(db->data.domains,
                        "/domain1/projects/project1/roles/role12"));
    testrun(ov_value_pointer_get(db->data.domains,
                        "/domain1/projects/project1/loops/loop11"));
    testrun(ov_value_pointer_get(db->data.domains,
                        "/domain1/projects/project1/loops/loop12"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_verify_entity_item(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    testrun(3 == ov_dict_count(db->index.domains));
    testrun(3 == ov_dict_count(db->index.projects));
    testrun(12 == ov_dict_count(db->index.users));
    testrun(9 == ov_dict_count(db->index.roles));
    testrun(9 == ov_dict_count(db->index.loops));

    // user MUST not contain a password

    ov_value *out = ov_value_object();
    ov_value *val = NULL;
    ov_value *par = NULL;
    ov_value *err = NULL;

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_USER, "unknown", out,
                                          &err));

    testrun(!err);

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_USER, "user11", out,
                                          &err));

    val = ov_value_string("password");
    testrun(ov_value_object_set(out, OV_KEY_PASSWORD, val));

    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_USER, "user11", out,
                                           &err));

    testrun(err);
    err = ov_value_free(err);
    out = ov_value_free(out);

    // role MAY contain everything

    out = ov_value_object();

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_USER, "unknown", out,
                                          &err));

    testrun(!err);

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_USER, "role11", out,
                                          &err));

    testrun(!err);

    // loop MAY contain everything

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_LOOP, "unknown", out,
                                          &err));

    testrun(!err);

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_LOOP, "loop11", out,
                                          &err));

    testrun(!err);

    // check project

    err = ov_value_free(err);
    out = ov_value_free(out);

    out = ov_value_object();

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_PROJECT, "unknown",
                                          out, &err));

    testrun(!err);

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_PROJECT, "project1",
                                          out, &err));

    testrun(!err);

    // project with non existing entries

    par = ov_value_object();
    ov_value_object_set(out, OV_KEY_USERS, par);
    val = create_id_object("unknown_user");
    ov_value_object_set(par, "unknown_user", val);

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_PROJECT, "unknown",
                                          out, &err));

    testrun(!err);

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_PROJECT, "project1",
                                          out, &err));

    testrun(!err);

    par = ov_value_object();
    ov_value_object_set(out, OV_KEY_ROLES, par);
    val = create_id_object("unknown_role");
    ov_value_object_set(par, "unknown_role", val);

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_PROJECT, "unknown",
                                          out, &err));

    testrun(!err);

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_PROJECT, "project1",
                                          out, &err));

    testrun(!err);

    par = ov_value_object();
    ov_value_object_set(out, OV_KEY_LOOPS, par);
    val = create_id_object("unknown_loop");
    ov_value_object_set(par, "unknown_loop", val);

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_PROJECT, "unknown",
                                          out, &err));

    testrun(!err);

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_PROJECT, "project1",
                                          out, &err));

    testrun(!err);

    // check with loop owned by project 1

    val = create_id_object("loop11");
    ov_value_object_set(par, "loop11", val);

    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_PROJECT, "unknown",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_PROJECT, "project1",
                                          out, &err));

    testrun(!err);

    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "unknown",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    // check with role owned by project 1

    ov_value_object_del(par, "loop11");
    par = ov_value_object_get(out, OV_KEY_ROLES);

    val = create_id_object("role11");
    ov_value_object_set(par, "role11", val);

    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_PROJECT, "unknown",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_PROJECT, "project1",
                                          out, &err));

    testrun(!err);

    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "unknown",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    // check with user owned by project 1

    ov_value_object_del(par, "role11");
    par = ov_value_object_get(out, OV_KEY_USERS);

    val = create_id_object("user11");
    ov_value_object_set(par, "user11", val);

    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_PROJECT, "unknown",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_PROJECT, "project1",
                                          out, &err));

    testrun(!err);

    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "unknown",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    ov_value_object_del(par, "user11");

    // unset all known items, verify unknown only content

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_PROJECT, "unknown",
                                          out, &err));

    testrun(!err);

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_PROJECT, "project1",
                                          out, &err));

    testrun(!err);

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "unknown", out,
                                          &err));

    testrun(!err);

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "domain1", out,
                                          &err));

    testrun(!err);

    val = ov_value_object();
    ov_value_object_set(out, OV_KEY_PROJECTS, val);
    ov_value *project = val;
    val = NULL;
    ov_value_copy((void **)&val, out);
    ov_value_object_set(project, "project1", val);
    par = val;

    /* project1 is a project of domain1: a project id of another domain
     * was accepted, as project ids were checked against the loops */
    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "unknown",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "domain1", out,
                                          &err));

    testrun(!err);

    // failure in project

    val = create_id_object("user31");
    ov_value_object_set((ov_value *)ov_value_pointer_get(par, "/" OV_KEY_USERS),
                       "user31", val);

    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "unknown",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "domain1",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    ov_value_object_del((ov_value *)ov_value_pointer_get(par, "/" OV_KEY_USERS),
                       "user31");

    /* project1 is a project of domain1: a project id of another domain
     * was accepted, as project ids were checked against the loops */
    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "unknown",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "domain1", out,
                                          &err));

    testrun(!err);

    val = create_id_object("role31");
    ov_value_object_set((ov_value *)ov_value_pointer_get(par, "/" OV_KEY_ROLES),
                       "role31", val);

    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "unknown",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "domain1",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    ov_value_object_del((ov_value *)ov_value_pointer_get(par, "/" OV_KEY_ROLES),
                       "role31");

    val = create_id_object("loop31");
    ov_value_object_set((ov_value *)ov_value_pointer_get(par, "/" OV_KEY_LOOPS),
                       "loop31", val);

    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "unknown",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "domain1",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    ov_value_object_del((ov_value *)ov_value_pointer_get(par, "/" OV_KEY_LOOPS),
                       "loop31");

    /* project1 is a project of domain1: a project id of another domain
     * was accepted, as project ids were checked against the loops */
    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "unknown",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "domain1", out,
                                          &err));

    testrun(!err);

    // loop owned by project of domain1

    par = (ov_value *)ov_value_pointer_get(out, "/" OV_KEY_LOOPS);
    val = create_id_object("loop11");
    ov_value_object_set(par, "loop11", val);

    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "unknown",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "domain1",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    ov_value_object_del(par, "loop11");

    val = create_id_object("loop1");
    ov_value_object_set(par, "loop1", val);

    /* project1 is a project of domain1: a project id of another domain
     * was accepted, as project ids were checked against the loops */
    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "unknown",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "domain1", out,
                                          &err));

    testrun(!err);

    out = ov_value_free(out);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

int test_ov_vocs_db_update_entity_item(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    testrun(3 == ov_dict_count(db->index.domains));
    testrun(3 == ov_dict_count(db->index.projects));
    testrun(12 == ov_dict_count(db->index.users));
    testrun(9 == ov_dict_count(db->index.roles));
    testrun(9 == ov_dict_count(db->index.loops));

    ov_value *out = ov_value_object();
    ov_value const *val = NULL;
    ov_value *par = NULL;
    ov_value *err = NULL;

    // user MUST not contain a password

    // user not existing
    testrun(!ov_vocs_db_update_entity_item(db, OV_VOCS_DB_USER, "unknown", out,
                                           &err));

    testrun(err);
    testrun(0 == strcmp(ov_value_get_string(ov_value_pointer_get(err, "/unknown")),
                        "ID not found."));

    err = ov_value_free(err);

    val = ov_value_pointer_get(db->data.domains,
                      "/domain1/projects/project1/users/user11");
    testrun(1 == ov_value_object_count(val));
    testrun(ov_value_pointer_get(val, "/id"));

    testrun(ov_vocs_db_update_entity_item(db, OV_VOCS_DB_USER, "user11", out,
                                          &err));

    val = ov_value_pointer_get(db->data.domains,
                      "/domain1/projects/project1/users/user11");
    testrun(1 == ov_value_object_count(val));
    testrun(ov_value_pointer_get(val, "/id"));

    val = ov_value_true();
    ov_value_object_set(out, "key", (ov_value *)val);

    testrun(ov_vocs_db_update_entity_item(db, OV_VOCS_DB_USER, "user11", out,
                                          &err));

    val = ov_value_pointer_get(db->data.domains,
                      "/domain1/projects/project1/users/user11");
    testrun(2 == ov_value_object_count(val));
    testrun(ov_value_pointer_get(val, "/id"));
    testrun(ov_value_is_true(ov_value_pointer_get(val, "/key")));

    val = ov_value_false();
    ov_value_object_set(out, "key", (ov_value *)val);

    testrun(ov_vocs_db_update_entity_item(db, OV_VOCS_DB_USER, "user11", out,
                                          &err));

    val = ov_value_pointer_get(db->data.domains,
                      "/domain1/projects/project1/users/user11");
    testrun(2 == ov_value_object_count(val));
    testrun(ov_value_pointer_get(val, "/id"));
    testrun(ov_value_is_false(ov_value_pointer_get(val, "/key")));

    val = ov_value_false();
    ov_value_object_set(out, "password", (ov_value *)val);

    testrun(!ov_vocs_db_update_entity_item(db, OV_VOCS_DB_USER, "user11", out,
                                           &err));
    err = ov_value_free(err);

    val = ov_value_pointer_get(db->data.domains,
                      "/domain1/projects/project1/users/user11");
    testrun(2 == ov_value_object_count(val));
    testrun(ov_value_pointer_get(val, "/id"));
    testrun(ov_value_is_false(ov_value_pointer_get(val, "/key")));

    out = ov_value_free(out);
    out = ov_value_object();

    // the LDAP flag is the import's: a local user stays local
    testrun(ov_value_object_set(out, "ldap", ov_value_true()));
    testrun(ov_vocs_db_update_entity_item(db, OV_VOCS_DB_USER, "user11", out,
                                          &err));
    val = ov_value_pointer_get(db->data.domains,
                               "/domain1/projects/project1/users/user11");
    testrun(!ov_value_object_get(val, "ldap"));
    testrun(ov_value_is_false(ov_value_pointer_get(val, "/key")));

    out = ov_value_free(out);
    out = ov_value_object();

    val = ov_value_pointer_get(db->data.domains,
                      "/domain1/projects/project1/roles/role11");
    testrun(1 == ov_value_object_count(val));
    testrun(ov_value_pointer_get(val, "/id"));

    testrun(ov_vocs_db_update_entity_item(db, OV_VOCS_DB_ROLE, "role11", out,
                                          &err));

    val = ov_value_pointer_get(db->data.domains,
                      "/domain1/projects/project1/roles/role11");
    testrun(1 == ov_value_object_count(val));
    testrun(ov_value_pointer_get(val, "/id"));

    val = ov_value_pointer_get(db->data.domains,
                      "/domain1/projects/project1/loops/loop11");
    testrun(2 == ov_value_object_count(val));
    testrun(ov_value_pointer_get(val, "/id"));
    testrun(ov_value_pointer_get(val, "/roles"));

    testrun(ov_vocs_db_update_entity_item(db, OV_VOCS_DB_LOOP, "loop11", out,
                                          &err));

    val = ov_value_pointer_get(db->data.domains,
                      "/domain1/projects/project1/loops/loop11");
    testrun(2 == ov_value_object_count(val));
    testrun(ov_value_pointer_get(val, "/id"));
    testrun(ov_value_pointer_get(val, "/roles"));

    val = ov_value_false();
    ov_value_object_set(out, "key", (ov_value *)val);

    testrun(ov_vocs_db_update_entity_item(db, OV_VOCS_DB_ROLE, "role11", out,
                                          &err));

    val = ov_value_pointer_get(db->data.domains,
                      "/domain1/projects/project1/roles/role11");
    testrun(2 == ov_value_object_count(val));
    testrun(ov_value_pointer_get(val, "/id"));
    testrun(ov_value_is_false(ov_value_pointer_get(val, "/key")));

    testrun(ov_vocs_db_update_entity_item(db, OV_VOCS_DB_LOOP, "loop11", out,
                                          &err));

    val = ov_value_pointer_get(db->data.domains,
                      "/domain1/projects/project1/loops/loop11");
    testrun(3 == ov_value_object_count(val));
    testrun(ov_value_pointer_get(val, "/id"));
    testrun(ov_value_pointer_get(val, "/roles"));
    testrun(ov_value_is_false(ov_value_pointer_get(val, "/key")));

    out = ov_value_free(out);
    out = ov_value_object();
    par = ov_value_object();
    ov_value_object_set(out, OV_KEY_USERS, par);
    val = create_id_object("id");
    ov_value_object_set(par, "user31", (ov_value *)val);

    testrun(!ov_vocs_db_update_entity_item(db, OV_VOCS_DB_PROJECT, "project1",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    testrun(!ov_vocs_db_update_entity_item(db, OV_VOCS_DB_DOMAIN, "domain1",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    testrun(!ov_vocs_db_update_entity_item(db, OV_VOCS_DB_DOMAIN, "domain3",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    // update project owning the user, will delete user32 and user33

    testrun(ov_vocs_db_update_entity_item(db, OV_VOCS_DB_PROJECT, "project3",
                                          out, &err));

    testrun(!err);

    testrun(3 == ov_dict_count(db->index.domains));
    testrun(3 == ov_dict_count(db->index.projects));
    testrun(10 == ov_dict_count(db->index.users));
    testrun(9 == ov_dict_count(db->index.roles));
    testrun(9 == ov_dict_count(db->index.loops));

    val = ov_value_pointer_get(db->data.domains, "/domain3/projects/project3/users");
    testrun(1 == ov_value_object_count(val));
    testrun(ov_value_pointer_get(val, "/user31"));

    out = ov_value_free(out);
    out = ov_value_object();
    par = ov_value_object();
    ov_value_object_set(out, OV_KEY_ROLES, par);
    val = create_id_object("id");
    ov_value_object_set(par, "role31", (ov_value *)val);

    testrun(!ov_vocs_db_update_entity_item(db, OV_VOCS_DB_PROJECT, "project1",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    testrun(!ov_vocs_db_update_entity_item(db, OV_VOCS_DB_DOMAIN, "domain1",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    testrun(!ov_vocs_db_update_entity_item(db, OV_VOCS_DB_DOMAIN, "domain3",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    // update project owning the role, will delete role32 and role33

    testrun(ov_vocs_db_update_entity_item(db, OV_VOCS_DB_PROJECT, "project3",
                                          out, &err));

    testrun(!err);

    testrun(3 == ov_dict_count(db->index.domains));
    testrun(3 == ov_dict_count(db->index.projects));
    testrun(10 == ov_dict_count(db->index.users));
    testrun(7 == ov_dict_count(db->index.roles));
    testrun(9 == ov_dict_count(db->index.loops));

    val = ov_value_pointer_get(db->data.domains, "/domain3/projects/project3/roles");
    testrun(1 == ov_value_object_count(val));
    testrun(ov_value_pointer_get(val, "/role31"));

    out = ov_value_free(out);
    out = ov_value_object();
    par = ov_value_object();
    ov_value_object_set(out, OV_KEY_LOOPS, par);
    val = create_id_object("id");
    ov_value_object_set(par, "loop31", (ov_value *)val);

    testrun(!ov_vocs_db_update_entity_item(db, OV_VOCS_DB_PROJECT, "project1",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    testrun(!ov_vocs_db_update_entity_item(db, OV_VOCS_DB_DOMAIN, "domain1",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    testrun(!ov_vocs_db_update_entity_item(db, OV_VOCS_DB_DOMAIN, "domain3",
                                           out, &err));

    testrun(err);
    err = ov_value_free(err);

    // update project owning the loop, will delete loop32 and loop33

    testrun(ov_vocs_db_update_entity_item(db, OV_VOCS_DB_PROJECT, "project3",
                                          out, &err));

    testrun(!err);

    testrun(3 == ov_dict_count(db->index.domains));
    testrun(3 == ov_dict_count(db->index.projects));
    testrun(10 == ov_dict_count(db->index.users));
    testrun(7 == ov_dict_count(db->index.roles));
    testrun(7 == ov_dict_count(db->index.loops));

    out = ov_value_free(out);

    val = ov_value_pointer_get(db->data.domains, "/domain3/projects/project3/loops");
    testrun(1 == ov_value_object_count(val));
    testrun(ov_value_pointer_get(val, "/loop31"));


    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

int test_ov_vocs_db_get_parent(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loopA",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain1"));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loopB",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain2"));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "userA",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain1"));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "userB",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain2"));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "roleA",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain1"));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "roleB",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain2"));

    // ov_vocs_db_dump(stdout, db);

    ov_vocs_db_parent parent = {0};

    parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_USER, "user11");
    testrun(parent.scope == OV_VOCS_DB_SCOPE_PROJECT);
    testrun(0 == strcmp(parent.id, "project1"));
    testrun(ov_vocs_db_parent_clear(&parent));

    parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_LOOP, "loop11");
    testrun(parent.scope == OV_VOCS_DB_SCOPE_PROJECT);
    testrun(0 == strcmp(parent.id, "project1"));
    testrun(ov_vocs_db_parent_clear(&parent));

    parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_ROLE, "role11");
    testrun(parent.scope == OV_VOCS_DB_SCOPE_PROJECT);
    testrun(0 == strcmp(parent.id, "project1"));
    testrun(ov_vocs_db_parent_clear(&parent));

    parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_USER, "user21");
    testrun(parent.scope == OV_VOCS_DB_SCOPE_PROJECT);
    testrun(0 == strcmp(parent.id, "project2"));
    testrun(ov_vocs_db_parent_clear(&parent));

    parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_LOOP, "loop21");
    testrun(parent.scope == OV_VOCS_DB_SCOPE_PROJECT);
    testrun(0 == strcmp(parent.id, "project2"));
    testrun(ov_vocs_db_parent_clear(&parent));

    parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_ROLE, "role21");
    testrun(parent.scope == OV_VOCS_DB_SCOPE_PROJECT);
    testrun(0 == strcmp(parent.id, "project2"));
    testrun(ov_vocs_db_parent_clear(&parent));

    parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_PROJECT, "project1");
    testrun(parent.scope == OV_VOCS_DB_SCOPE_DOMAIN);
    testrun(0 == strcmp(parent.id, "domain1"));
    testrun(ov_vocs_db_parent_clear(&parent));

    parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_PROJECT, "project2");
    testrun(parent.scope == OV_VOCS_DB_SCOPE_DOMAIN);
    testrun(0 == strcmp(parent.id, "domain2"));
    testrun(ov_vocs_db_parent_clear(&parent));

    parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_DOMAIN, "domain1");
    testrun(parent.scope == OV_VOCS_DB_SCOPE_DOMAIN);
    testrun(0 == strcmp(parent.id, "domain1"));
    testrun(ov_vocs_db_parent_clear(&parent));

    parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_USER, "userA");
    testrun(parent.scope == OV_VOCS_DB_SCOPE_DOMAIN);
    testrun(0 == strcmp(parent.id, "domain1"));
    testrun(ov_vocs_db_parent_clear(&parent));

    parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_LOOP, "loopA");
    testrun(parent.scope == OV_VOCS_DB_SCOPE_DOMAIN);
    testrun(0 == strcmp(parent.id, "domain1"));
    testrun(ov_vocs_db_parent_clear(&parent));

    parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_ROLE, "roleA");
    testrun(parent.scope == OV_VOCS_DB_SCOPE_DOMAIN);
    testrun(0 == strcmp(parent.id, "domain1"));
    testrun(ov_vocs_db_parent_clear(&parent));

    parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_USER, "userB");
    testrun(parent.scope == OV_VOCS_DB_SCOPE_DOMAIN);
    testrun(0 == strcmp(parent.id, "domain2"));
    testrun(ov_vocs_db_parent_clear(&parent));

    parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_LOOP, "loopB");
    testrun(parent.scope == OV_VOCS_DB_SCOPE_DOMAIN);
    testrun(0 == strcmp(parent.id, "domain2"));
    testrun(ov_vocs_db_parent_clear(&parent));

    parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_ROLE, "roleB");
    testrun(parent.scope == OV_VOCS_DB_SCOPE_DOMAIN);
    testrun(0 == strcmp(parent.id, "domain2"));
    testrun(ov_vocs_db_parent_clear(&parent));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

int check_update_users(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    ov_value *parent = ov_dict_get(db->index.projects, "project1");
    testrun(parent);

    ov_value *val = ov_value_object_get(parent, OV_KEY_USERS);
    testrun(val);
    testrun(3 == ov_value_object_count(val));
    testrun(ov_value_object_get(val, "user11"));
    testrun(ov_value_object_get(val, "user12"));
    testrun(ov_value_object_get(val, "user13"));

    ov_value *users = ov_value_object();
    ov_value *user1 = ov_value_object();
    ov_value *user2 = ov_value_object();
    ov_value *user3 = ov_value_object();
    testrun(ov_value_object_set(users, "user11", user1)); // existing user
    testrun(ov_value_object_set(users, "user12", user2)); // existing user
    testrun(ov_value_object_set(users, "user14", user3)); // new user

    testrun(!ov_dict_get(db->index.users, "user14"));
    testrun(ov_dict_get(db->index.users, "user11"));
    testrun(ov_dict_get(db->index.users, "user12"));
    testrun(ov_dict_get(db->index.users, "user13"));

    /* users are updated within a transaction, which replaces the data
     * and builds the index anew */
    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project1",
                                         OV_KEY_USERS, users));

    parent = ov_dict_get(db->index.projects, "project1");
    testrun(parent);
    val = ov_value_object_get(parent, OV_KEY_USERS);
    testrun(3 == ov_value_object_count(val));
    testrun(ov_value_object_get(val, "user11"));
    testrun(ov_value_object_get(val, "user12"));
    testrun(ov_value_object_get(val, "user14"));

    testrun(ov_dict_get(db->index.users, "user14"));
    testrun(ov_dict_get(db->index.users, "user11"));
    testrun(ov_dict_get(db->index.users, "user12"));
    testrun(!ov_dict_get(db->index.users, "user13"));
    testrun(!ov_dict_get(db->index.users, "user15"));

    users = ov_value_free(users);
    users = ov_value_object();
    user1 = ov_value_object();
    testrun(ov_value_object_set(user1, OV_KEY_PASSWORD, ov_value_string("x")));
    testrun(ov_value_object_set(user1, OV_KEY_LDAP, ov_value_true()));
    testrun(ov_value_object_set(users, "user15", user1)); // new user

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project1",
                                         OV_KEY_USERS, users));

    parent = ov_dict_get(db->index.projects, "project1");
    testrun(parent);
    val = ov_value_object_get(parent, OV_KEY_USERS);
    testrun(1 == ov_value_object_count(val));
    testrun(ov_value_object_get(val, "user15"));

    testrun(!ov_dict_get(db->index.users, "user14"));
    testrun(!ov_dict_get(db->index.users, "user11"));
    testrun(!ov_dict_get(db->index.users, "user12"));
    testrun(!ov_dict_get(db->index.users, "user13"));
    testrun(ov_dict_get(db->index.users, "user15"));

    // neither a password nor the LDAP flag of a client
    testrun(!ov_value_object_get(ov_dict_get(db->index.users, "user15"),
                                 OV_KEY_PASSWORD));
    testrun(!ov_value_object_get(ov_dict_get(db->index.users, "user15"),
                                 OV_KEY_LDAP));
    users = ov_value_free(users);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_get_entity_domain(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    ov_value *out =
        ov_vocs_db_get_entity_domain(db, OV_VOCS_DB_USER, "user11");
    testrun(out);
    testrun(0 == strcmp("domain1", ov_value_get_string(ov_value_object_get(
                                       out, OV_KEY_DOMAIN))));
    testrun(0 == strcmp("project1", ov_value_get_string(ov_value_object_get(
                                        out, OV_KEY_PROJECT))));
    ov_value_dump(stdout, out);
    out = ov_value_free(out);

    out = ov_vocs_db_get_entity_domain(db, OV_VOCS_DB_USER, "user1");
    testrun(out);
    testrun(0 == strcmp("domain1", ov_value_get_string(ov_value_object_get(
                                       out, OV_KEY_DOMAIN))));
    ov_value_dump(stdout, out);
    out = ov_value_free(out);

    out = ov_vocs_db_get_entity_domain(db, OV_VOCS_DB_USER, "user2");
    testrun(out);
    testrun(0 == strcmp("domain2", ov_value_get_string(ov_value_object_get(
                                       out, OV_KEY_DOMAIN))));
    ov_value_dump(stdout, out);
    out = ov_value_free(out);

    out = ov_vocs_db_get_entity_domain(db, OV_VOCS_DB_ROLE, "role12");
    testrun(out);
    testrun(0 == strcmp("domain1", ov_value_get_string(ov_value_object_get(
                                       out, OV_KEY_DOMAIN))));
    testrun(0 == strcmp("project1", ov_value_get_string(ov_value_object_get(
                                        out, OV_KEY_PROJECT))));
    ov_value_dump(stdout, out);
    out = ov_value_free(out);

    // of the domain itself: not of a project of it, nor of another one
    testrun(ov_vocs_db_user_is_of_domain(db, "user1", "domain1"));
    testrun(!ov_vocs_db_user_is_of_domain(db, "user1", "domain2"));
    testrun(!ov_vocs_db_user_is_of_domain(db, "User1", "domain1"));
    testrun(!ov_vocs_db_user_is_of_domain(db, "user11", "domain1"));
    testrun(ov_vocs_db_user_is_of_domain(db, "user2", "domain2"));
    testrun(!ov_vocs_db_user_is_of_domain(db, "nobody", "domain1"));
    testrun(!ov_vocs_db_user_is_of_domain(db, NULL, "domain1"));
    testrun(!ov_vocs_db_user_is_of_domain(db, "user1", NULL));
    testrun(!ov_vocs_db_user_is_of_domain(NULL, "user1", "domain1"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

const char *vocs_db_permission = "{"
                                 "\"localhost\" : "
                                 "{"
                                 "\"id\" : \"localhost\","
                                 "\"projects\" : "
                                 "{"
                                 "\"project1\" :"
                                 "{"
                                 "\"id\" : \"project1\","
                                 "\"loops\" :"
                                 "{"
                                 "\"loop1\" : "
                                 "{"
                                 "\"id\" : \"loop1\","
                                 "\"sip\" : "
                                 "{"
                                 "\"whitelist\": "
                                 "["
                                 "{"
                                 "\"caller\" : \"1\","
                                 "\"callee\" : \"2\""
                                 "}"
                                 "]"
                                 "}"
                                 "},"
                                 "\"loop2\" : "
                                 "{"
                                 "\"id\" : \"loop2\","
                                 "\"sip\" : "
                                 "{"
                                 "\"whitelist\": "
                                 "["
                                 "{"
                                 "\"caller\" : \"2\","
                                 "\"callee\" : \"2\""
                                 "}"
                                 "]"
                                 "}"
                                 "}"

                                 "}"
                                 "}"
                                 "},"
                                 "\"loops\" : "
                                 "{"
                                 "\"loop3\" :"
                                 "{"
                                 "\"id\" : \"loop3\","
                                 "\"sip\" : "
                                 "{"
                                 "\"whitelist\": "
                                 "["
                                 "{"
                                 "\"caller\" : \"1\","
                                 "\"callee\" : \"2\""
                                 "}"
                                 "]"
                                 "}"
                                 "}"
                                 "}"
                                 "}"
                                 "}";

/*----------------------------------------------------------------------------*/

static bool whitelist_is(ov_vocs_db *db, const char *loop, const char *json) {

    ov_value *sip =
        ov_vocs_db_get_entity_key(db, OV_VOCS_DB_LOOP, loop, OV_KEY_SIP);
    ov_value *list = ov_value_json_decode(json);

    bool ok = list &&
              ov_value_equals(list, ov_value_object_get(sip, OV_KEY_WHITELIST));

    ov_value_free(sip);
    ov_value_free(list);
    return ok;
}

int check_update_sip_permissions(void) {

    ov_value *val = NULL;

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    // add some SIP permission to loop

    ov_value *loop = ov_vocs_db_get_entity(db, OV_VOCS_DB_LOOP, "loop11");
    testrun(loop);

    ov_value *out = NULL;
    ov_value *perm1 =
        ov_value_json_decode("{\"callee\":\"lee\",\"caller\":\"ler\"}");
    ov_value *perm2 = ov_value_json_decode("{\"callee\":\"lee\"}");
    ov_value *perm3 = ov_value_json_decode("{\"caller\":\"ler\"}");
    ov_value *arr = ov_value_array();
    ov_value_array_push(arr, perm1);
    ov_value_array_push(arr, perm2);
    ov_value_array_push(arr, perm3);
    ov_value *whitelist = ov_value_object();
    ov_value_object_set(whitelist, OV_KEY_WHITELIST, arr);
    ov_value_object_set(loop, OV_KEY_SIP, whitelist);

    testrun(ov_vocs_db_update_entity_item(db, OV_VOCS_DB_LOOP, "loop11", loop,
                                          NULL));

    loop = ov_value_free(loop);

    // revoke permissions
    loop = ov_vocs_db_get_entity(db, OV_VOCS_DB_LOOP, "loop11");
    testrun(loop);
    arr = (ov_value *)ov_value_pointer_get(loop, "/sip/whitelist");
    testrun(arr);
    out = ov_value_array_pop(arr);
    out = ov_value_free(out);
    out = ov_value_array_pop(arr);
    out = ov_value_free(out);

    testrun(ov_vocs_db_update_entity_item(db, OV_VOCS_DB_LOOP, "loop11", loop,
                                          NULL));

    loop = ov_value_free(loop);

    // add some SIP permission to project

    val = ov_value_json_decode(vocs_db_permission);
    testrun(val);
    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, val));

    ov_value *project =
        ov_vocs_db_get_entity(db, OV_VOCS_DB_PROJECT, "project1");
    testrun(project);
    ov_value *loops = ov_value_object_get(project, OV_KEY_LOOPS);
    testrun(loops);
    loop = ov_value_object_get(loops, "loop1");
    testrun(loop);

    out = NULL;
    perm1 = ov_value_json_decode("{\"callee\":\"lee\",\"caller\":\"ler\"}");
    arr = ov_value_array();
    ov_value_array_push(arr, perm1);
    whitelist = ov_value_object();
    ov_value_object_set(whitelist, OV_KEY_WHITELIST, arr);
    ov_value_object_set(loop, OV_KEY_SIP, whitelist);

    testrun(ov_vocs_db_update_entity_item(db, OV_VOCS_DB_PROJECT, "project1",
                                          project, NULL));

    project = ov_value_free(project);

    project = ov_vocs_db_get_entity(db, OV_VOCS_DB_PROJECT, "project1");
    testrun(project);
    val = (ov_value *)ov_value_pointer_get(project, "/loops/loop1/sip/whitelist");
    val = ov_value_array_get(val, 0);
    testrun(val);
    out = ov_value_object_get(val, OV_KEY_CALLEE);
    testrun(out);
    testrun(0 == strcmp("lee", ov_value_get_string(out)));
    out = ov_value_object_get(val, OV_KEY_CALLER);
    testrun(out);
    testrun(0 == strcmp("ler", ov_value_get_string(out)));
    project = ov_value_free(project);

    // add to project without loops
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "project2",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "localhost"));

    project = ov_vocs_db_get_entity(db, OV_VOCS_DB_PROJECT, "project2");
    testrun(project);
    loops = ov_value_object();
    ov_value_object_set(project, OV_KEY_LOOPS, loops);
    loop = ov_value_object();
    ov_value_object_set(loops, "loop23", loop);
    perm1 = ov_value_json_decode("{\"callee\":\"lee\",\"caller\":\"ler\"}");
    arr = ov_value_array();
    ov_value_array_push(arr, perm1);
    whitelist = ov_value_object();
    ov_value_object_set(whitelist, OV_KEY_WHITELIST, arr);
    ov_value_object_set(loop, OV_KEY_SIP, whitelist);

    testrun(ov_vocs_db_update_entity_item(db, OV_VOCS_DB_PROJECT, "project2",
                                          project, NULL));

    project = ov_value_free(project);

    // check permission

    project = ov_vocs_db_get_entity(db, OV_VOCS_DB_PROJECT, "project2");
    testrun(project);
    val = (ov_value *)ov_value_pointer_get(project, "/loops/loop23/sip/whitelist");
    val = ov_value_array_get(val, 0);
    testrun(val);
    out = ov_value_object_get(val, OV_KEY_CALLEE);
    testrun(out);
    testrun(0 == strcmp("lee", ov_value_get_string(out)));
    out = ov_value_object_get(val, OV_KEY_CALLER);
    testrun(out);
    testrun(0 == strcmp("ler", ov_value_get_string(out)));
    project = ov_value_free(project);

    // check oldloop not contained in new loops

    project = ov_vocs_db_get_entity(db, OV_VOCS_DB_PROJECT, "project1");
    testrun(project);
    loops = ov_value_object_get(project, "loops");
    testrun(loops);
    testrun(2 == ov_value_object_count(loops));
    ov_value_object_del(loops, "loop1");
    testrun(1 == ov_value_object_count(loops));
    // change permission of loop2
    loop = ov_value_object_get(loops, "loop2");
    perm1 = ov_value_json_decode("{\"callee\":\"lee\",\"caller\":\"ler\"}");
    arr = ov_value_array();
    ov_value_array_push(arr, perm1);
    whitelist = ov_value_object();
    ov_value_object_set(whitelist, OV_KEY_WHITELIST, arr);
    ov_value_object_set(loop, OV_KEY_SIP, whitelist);

    testrun(ov_vocs_db_update_entity_item(db, OV_VOCS_DB_PROJECT, "project1",
                                          project, NULL));

    project = ov_value_free(project);

    project = ov_value_free(project);

    // add some permission at domain level

    ov_value *domain =
        ov_vocs_db_get_entity(db, OV_VOCS_DB_DOMAIN, "localhost");
    testrun(domain);
    loops = ov_value_object_get(domain, OV_KEY_LOOPS);
    testrun(loops);
    loop = ov_value_object_get(loops, "loop3");
    testrun(loop);

    out = NULL;
    perm1 = ov_value_json_decode("{\"callee\":\"lee\",\"caller\":\"ler\"}");
    arr = ov_value_array();
    ov_value_array_push(arr, perm1);
    whitelist = ov_value_object();
    ov_value_object_set(whitelist, OV_KEY_WHITELIST, arr);
    ov_value_object_set(loop, OV_KEY_SIP, whitelist);

    testrun(ov_vocs_db_update_entity_item(db, OV_VOCS_DB_DOMAIN, "localhost",
                                          domain, NULL));
    domain = ov_value_free(domain);

    // what was in the whitelists before is gone, and the loop with its own
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_LOOP, "loop1"));
    testrun(whitelist_is(db, "loop2", "[{\"callee\":\"lee\","
                                      "\"caller\":\"ler\"}]"));
    testrun(whitelist_is(db, "loop3", "[{\"callee\":\"lee\","
                                      "\"caller\":\"ler\"}]"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

static int check_passwords_hidden(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(two_domains(db));

    testrun(ov_vocs_db_set_password(db, "bob", "secret"));

    /* get_entity_key returned the users of a domain with their hashes */
    ov_value *out =
        ov_vocs_db_get_entity_key(db, OV_VOCS_DB_DOMAIN, "A", OV_KEY_USERS);
    testrun(out);
    testrun(ov_value_pointer_get(out, "/bob"));
    testrun(!ov_value_pointer_get(out, "/bob/password"));
    out = ov_value_free(out);

    testrun(NULL ==
            ov_vocs_db_get_entity_key(db, OV_VOCS_DB_DOMAIN, "A", NULL));

    /* unknown users were refused at once (the time of it: see
     * check_refused_alike of ov_vocs_db_auth_test.c) */
    testrun(!ov_vocs_db_authenticate(db, "nobody", "secret"));

    // an empty password was set, and logged in
    testrun(!ov_vocs_db_set_password(db, "bob", ""));
    testrun(!ov_vocs_db_authenticate(db, "bob", ""));
    testrun(ov_vocs_db_authenticate(db, "bob", "secret"));
    testrun(!ov_vocs_db_authenticate(db, "alice", "secret"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

static int check_parent_scope(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(two_domains(db));

    /* Domains without projects were taken for projects */
    ov_vocs_db_parent parent =
        ov_vocs_db_get_parent(db, OV_VOCS_DB_USER, "eve");
    testrun(OV_VOCS_DB_SCOPE_DOMAIN == parent.scope);
    testrun(0 == strcmp("B", parent.id));
    ov_vocs_db_parent_clear(&parent);

    /* alice creates project "B" in A: the entities of domain B were those
     * of project B then, which alice administrates */
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "B",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "A"));

    parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_LOOP, "lB");
    testrun(OV_VOCS_DB_SCOPE_DOMAIN == parent.scope);
    testrun(0 == strcmp("B", parent.id));
    ov_vocs_db_parent_clear(&parent);

    testrun(!ov_vocs_db_authorize_domain_admin(db, "alice", "B"));

    // loops of domains have a domain, no project
    ov_value *loops = ov_vocs_db_get_all_loops_incl_domain(db);
    testrun(ov_value_pointer_get(loops, "/lA/domain"));
    testrun(!ov_value_pointer_get(loops, "/lA/project"));
    loops = ov_value_free(loops);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}
/*----------------------------------------------------------------------------*/

static int check_callbacks_without_key(void) {

    /* The callbacks of the iterations do nothing without a key */

    ov_value *val = ov_value_json_decode("{\"password\":\"x\"}");
    testrun(val);

    testrun(strip_member(NULL, val, NULL));
    testrun(ov_value_object_get(val, OV_KEY_PASSWORD));

    testrun(strip_member("key", val, NULL));
    testrun(!ov_value_object_get(val, OV_KEY_PASSWORD));

    ov_list *list = ov_linked_list_create((ov_list_config){0});
    testrun(list);
    struct container_users users = {.users = val, .list = list};

    testrun(add_user_to_drop(NULL, val, &users));
    testrun(0 == ov_list_count(list));

    // the user "admin" is never dropped, users which are not listed are
    testrun(add_user_to_drop("admin", val, &users));
    testrun(0 == ov_list_count(list));
    testrun(add_user_to_drop("someone", val, &users));
    testrun(1 == ov_list_count(list));
    list = ov_list_free(list);

    testrun(add_new_user(NULL, val, val));
    testrun(0 == ov_value_object_count(val));

    struct preserve_pw_ctx ctx = {.old_users = val};
    testrun(preserve_user_password(NULL, val, &ctx));
    testrun(preserve_project_passwords(NULL, val, val));
    testrun(0 == ov_value_object_count(val));

    struct container_verify verify = {0};
    testrun(verify_user_id(NULL, val, &verify));
    testrun(verify_role_id(NULL, val, &verify));
    testrun(verify_loop_id(NULL, val, &verify));
    testrun(verify_project_id(NULL, val, &verify));
    testrun(!verify.err);

    struct container_db c = {0};
    testrun(update_key_val(NULL, val, &c));
    testrun(!update_key_val("key", val, NULL));
    testrun(!update_key_val("key", NULL, &c));

    val = ov_value_free(val);

    /* errors are collected in one object, if there is somewhere to */
    testrun(!id_error(NULL, "key", "message"));

    ov_value *errors = NULL;
    testrun(!id_error(&errors, "one", "first"));
    testrun(!id_error(&errors, "two", "second"));
    testrun(2 == ov_value_object_count(errors));
    testrun(0 == strcmp("first", ov_value_get_string(
                                     ov_value_object_get(errors, "one"))));
    testrun(0 == strcmp("second", ov_value_get_string(
                                      ov_value_object_get(errors, "two"))));
    errors = ov_value_free(errors);

    /* what can be updated */
    testrun(update_domain == update_func_of(OV_VOCS_DB_DOMAIN));
    testrun(update_project == update_func_of(OV_VOCS_DB_PROJECT));
    testrun(update_loop == update_func_of(OV_VOCS_DB_LOOP));
    testrun(update_entity == update_func_of(OV_VOCS_DB_USER));
    testrun(update_entity == update_func_of(OV_VOCS_DB_ROLE));
    testrun(NULL == update_func_of(OV_VOCS_DB_ENTITY_ERROR));

    testrun(key_changeable(OV_VOCS_DB_USER, "name"));
    testrun(!key_changeable(OV_VOCS_DB_USER, NULL));
    testrun(!key_changeable(OV_VOCS_DB_USER, OV_KEY_ID));
    testrun(!key_changeable(OV_VOCS_DB_USER, OV_KEY_PASSWORD));
    testrun(!key_changeable(OV_VOCS_DB_USER, OV_KEY_LDAP));
    testrun(!key_changeable(OV_VOCS_DB_ENTITY_ERROR, "name"));
    testrun(key_changeable(OV_VOCS_DB_ROLE, OV_KEY_USERS));
    testrun(!key_changeable(OV_VOCS_DB_ROLE, OV_LDAP_IMPORT_KEY_LDAP_USERS));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_broken_index(void) {

    /* Entities whose parents are not known belong to nothing */

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(two_domains(db));

    ov_value *domain = ov_dict_get(db->index.domains, "A");
    ov_value *users = ov_value_object_get(domain, OV_KEY_USERS);
    ov_value *bob = ov_value_object_get(users, "bob");
    testrun(domain && users && bob);
    testrun(bob == ov_dict_get(db->index.users, "bob"));

    testrun(ov_vocs_db_user_is_of_domain(db, "bob", "A"));
    testrun(!ov_vocs_db_user_is_of_domain(db, "bob", "B"));
    testrun(!ov_vocs_db_user_is_of_domain(db, "nobody", "A"));
    testrun(!ov_vocs_db_user_is_of_domain(NULL, "bob", "A"));
    testrun(!ov_vocs_db_user_is_of_domain(db, NULL, "A"));
    testrun(!ov_vocs_db_user_is_of_domain(db, "bob", NULL));

    /* lock_db_get */
    testrun(!lock_db_get(NULL, "bob", db->index.users));
    testrun(!lock_db_get(db, NULL, db->index.users));
    testrun(!lock_db_get(db, "bob", NULL));
    testrun(!lock_db_get(db, "nobody", db->index.users));

    ov_value *copy = lock_db_get(db, "bob", db->index.users);
    testrun(copy);
    testrun(copy != bob);
    testrun(0 == strcmp("bob", ov_value_get_string(
                                   ov_value_object_get(copy, OV_KEY_ID))));
    copy = ov_value_free(copy);

    /* the domain is no member of the domains */
    testrun(ov_dict_del(db->index.parents, domain));

    testrun(!ov_vocs_db_user_is_of_domain(db, "bob", "A"));
    testrun(!ov_vocs_db_get_entity_domain(db, OV_VOCS_DB_LOOP, "lA"));

    testrun(ov_dict_set(db->index.parents, domain, db->data.domains, NULL));
    testrun(ov_vocs_db_user_is_of_domain(db, "bob", "A"));

    /* the users are of no domain */
    testrun(ov_dict_del(db->index.parents, users));

    testrun(!ov_vocs_db_user_is_of_domain(db, "bob", "A"));
    testrun(!ov_vocs_db_get_entity_domain(db, OV_VOCS_DB_USER, "bob"));

    ov_vocs_db_parent parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_USER, "bob");
    testrun(!parent.id);
    testrun(0 == parent.scope);

    testrun(ov_dict_set(db->index.parents, users, domain, NULL));
    testrun(ov_vocs_db_user_is_of_domain(db, "bob", "A"));

    /* the user is of no users */
    testrun(ov_dict_del(db->index.parents, bob));

    testrun(!ov_vocs_db_user_is_of_domain(db, "bob", "A"));
    testrun(!ov_vocs_db_get_entity_domain(db, OV_VOCS_DB_USER, "bob"));

    parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_USER, "bob");
    testrun(!parent.id);
    testrun(0 == parent.scope);

    // nowhere to delete it from
    testrun(!db_delete(db, "bob", OV_VOCS_DB_USER));
    testrun(bob == ov_value_object_get(users, "bob"));

    testrun(ov_dict_set(db->index.parents, bob, users, NULL));

    parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_USER, "bob");
    testrun(OV_VOCS_DB_SCOPE_DOMAIN == parent.scope);
    testrun(0 == strcmp("A", parent.id));
    testrun(ov_vocs_db_parent_clear(&parent));
    testrun(!parent.id);
    testrun(!ov_vocs_db_parent_clear(NULL));

    copy = ov_vocs_db_get_entity_domain(db, OV_VOCS_DB_USER, "bob");
    testrun(copy);
    testrun(0 == strcmp("A", ov_value_get_string(
                                 ov_value_object_get(copy, OV_KEY_DOMAIN))));
    testrun(!ov_value_object_get(copy, OV_KEY_PROJECT));
    copy = ov_value_free(copy);

    // what is not there is deleted
    testrun(db_delete(db, "nobody", OV_VOCS_DB_USER));
    testrun(db_delete(db, "bob", OV_VOCS_DB_USER));
    testrun(!ov_value_object_get(users, "bob"));

    /* a domain without an id */
    domain = ov_dict_get(db->index.domains, "B");
    testrun(domain);
    testrun(ov_vocs_db_user_is_of_domain(db, "eve", "B"));
    testrun(ov_value_object_del(domain, OV_KEY_ID));

    testrun(!ov_vocs_db_user_is_of_domain(db, "eve", "B"));

    parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_USER, "eve");
    testrun(OV_VOCS_DB_SCOPE_DOMAIN == parent.scope);
    testrun(!parent.id);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_parent_of_new_entities(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    /* domains are created within the domains only, which are created with
     * the first */
    testrun(!db->data.domains);
    testrun(!get_parent(db, OV_VOCS_DB_DOMAIN, OV_VOCS_DB_SCOPE_PROJECT, NULL));
    testrun(!db->data.domains);

    ov_value *parent =
        get_parent(db, OV_VOCS_DB_DOMAIN, OV_VOCS_DB_SCOPE_DOMAIN, NULL);
    testrun(parent);
    testrun(parent == db->data.domains);
    testrun(parent ==
            get_parent(db, OV_VOCS_DB_DOMAIN, OV_VOCS_DB_SCOPE_DOMAIN, NULL));

    testrun(create_test_db(db));

    ov_value *domain = ov_dict_get(db->index.domains, "domain2");
    ov_value *project = ov_dict_get(db->index.projects, "project1");
    testrun(domain && project);

    // projects are of domains
    testrun(!get_parent(db, OV_VOCS_DB_PROJECT, OV_VOCS_DB_SCOPE_PROJECT,
                        "project1"));
    testrun(ov_value_object_get(domain, OV_KEY_PROJECTS) ==
            get_parent(db, OV_VOCS_DB_PROJECT, OV_VOCS_DB_SCOPE_DOMAIN,
                       "domain2"));

    // unknown scopes
    testrun(!get_parent(db, OV_VOCS_DB_USER, OV_VOCS_DB_SCOPE_DOMAIN,
                        "domain4"));
    testrun(!get_parent(db, OV_VOCS_DB_USER, OV_VOCS_DB_SCOPE_PROJECT,
                        "project4"));
    testrun(!get_parent(db, OV_VOCS_DB_USER, OV_VOCS_DB_SCOPE_PROJECT,
                        "domain2"));
    testrun(!get_parent(db, OV_VOCS_DB_USER, (ov_vocs_db_scope)99, "domain2"));

    // what is no entity has no parent
    testrun(!get_parent(db, OV_VOCS_DB_ENTITY_ERROR, OV_VOCS_DB_SCOPE_DOMAIN,
                        "domain2"));

    // the parent is created with the first entity
    testrun(!ov_value_object_get(domain, OV_KEY_ROLES));
    parent = get_parent(db, OV_VOCS_DB_ROLE, OV_VOCS_DB_SCOPE_DOMAIN, "domain2");
    testrun(parent);
    testrun(parent == ov_value_object_get(domain, OV_KEY_ROLES));

    testrun(!ov_value_object_get(domain, OV_KEY_LOOPS));
    parent = get_parent(db, OV_VOCS_DB_LOOP, OV_VOCS_DB_SCOPE_DOMAIN, "domain2");
    testrun(parent);
    testrun(parent == ov_value_object_get(domain, OV_KEY_LOOPS));

    parent =
        get_parent(db, OV_VOCS_DB_USER, OV_VOCS_DB_SCOPE_PROJECT, "project1");
    testrun(parent == ov_value_object_get(project, OV_KEY_USERS));
    testrun(3 == ov_value_object_count(parent));

    testrun(get_create_parent(project, OV_KEY_USERS) == parent);

    /* the same with the function for all */
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "project4",
                                      OV_VOCS_DB_SCOPE_PROJECT, "project1"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_PROJECT, "project4"));

    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_ENTITY_ERROR, "any",
                                      OV_VOCS_DB_SCOPE_DOMAIN, "domain1"));
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user4",
                                      (ov_vocs_db_scope)99, "domain1"));
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user4",
                                      OV_VOCS_DB_SCOPE_DOMAIN, "domain4"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "user4"));

    testrun(!ov_vocs_db_create_entity(NULL, OV_VOCS_DB_USER, "user4",
                                      OV_VOCS_DB_SCOPE_DOMAIN, "domain1"));
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, NULL,
                                      OV_VOCS_DB_SCOPE_DOMAIN, "domain1"));

    // ids which are none
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "",
                                      OV_VOCS_DB_SCOPE_DOMAIN, "domain1"));
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, ".hidden",
                                      OV_VOCS_DB_SCOPE_DOMAIN, "domain1"));
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "a/b",
                                      OV_VOCS_DB_SCOPE_DOMAIN, "domain1"));
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "config.json",
                                      OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_DOMAIN, "config.json"));

    // an id in use, in the same and in another scope
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user1",
                                      OV_VOCS_DB_SCOPE_DOMAIN, "domain1"));
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user1",
                                      OV_VOCS_DB_SCOPE_DOMAIN, "domain2"));
    testrun(ov_vocs_db_user_is_of_domain(db, "user1", "domain1"));
    testrun(!ov_vocs_db_user_is_of_domain(db, "user1", "domain2"));

    // each scope has an admin role of its own, but one only
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, OV_KEY_ADMIN,
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain1"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, OV_KEY_ADMIN,
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain2"));
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, OV_KEY_ADMIN,
                                      OV_VOCS_DB_SCOPE_DOMAIN, "domain1"));

    domain = ov_dict_get(db->index.domains, "domain1");
    testrun(ov_value_pointer_get(domain, "/roles/admin/id"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* true if errors is { key : message } - errors is freed */
static bool error_is(ov_value **errors, const char *key, const char *message) {

    const char *string = ov_value_get_string(ov_value_object_get(*errors, key));

    bool result = string && (0 == strcmp(string, message)) &&
                  (1 == ov_value_object_count(*errors));

    *errors = ov_value_free(*errors);
    return result;
}

/* Verifies id of entity with the JSON string given */
static bool verify_json(ov_vocs_db *db, ov_vocs_db_entity entity,
                        const char *id, const char *json, ov_value **errors) {

    ov_value *val = ov_value_json_decode(json);
    if (!val)
        return false;

    bool result = ov_vocs_db_verify_entity_item(db, entity, id, val, errors);
    val = ov_value_free(val);
    return result;
}

static int check_verify_details(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    ov_value *errors = NULL;
    ov_value *val = ov_value_object();

    testrun(!ov_vocs_db_verify_entity_item(NULL, OV_VOCS_DB_USER, "user1", val,
                                           &errors));
    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_USER, NULL, val,
                                           &errors));
    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_USER, "user1", NULL,
                                           &errors));
    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_ENTITY_ERROR,
                                           "user1", val, &errors));
    testrun(!errors);
    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_USER, "user1", val,
                                          &errors));
    testrun(!errors);
    val = ov_value_free(val);

    /* user */
    testrun(!verify_json(db, OV_VOCS_DB_USER, "user1", "true", &errors));
    testrun(error_is(&errors, "user1", "no object"));

    // without anywhere to tell the error
    testrun(!verify_json(db, OV_VOCS_DB_USER, "user1", "true", NULL));
    testrun(!verify_json(db, OV_VOCS_DB_USER, "user1", "{\"id\":5}", NULL));

    testrun(!verify_json(db, OV_VOCS_DB_USER, "user1", "{\"id\":5}", &errors));
    testrun(error_is(&errors, OV_KEY_ID, "id does not match"));

    testrun(
        !verify_json(db, OV_VOCS_DB_USER, "user1", "{\"id\":null}", &errors));
    testrun(error_is(&errors, OV_KEY_ID, "id does not match"));

    testrun(!verify_json(db, OV_VOCS_DB_USER, "user1", "{\"id\":\"user2\"}",
                         &errors));
    testrun(error_is(&errors, OV_KEY_ID, "id does not match"));

    testrun(verify_json(db, OV_VOCS_DB_USER, "user1", "{\"id\":\"user1\"}",
                        &errors));
    testrun(!errors);

    testrun(!verify_json(db, OV_VOCS_DB_USER, "user1",
                         "{\"id\":\"user1\",\"password\":\"x\"}", &errors));
    testrun(error_is(&errors, OV_KEY_PASSWORD, "user password contained."));

    /* role and loop */
    testrun(!verify_json(db, OV_VOCS_DB_ROLE, "role11", "{\"id\":\"role12\"}",
                         &errors));
    testrun(error_is(&errors, OV_KEY_ID, "id does not match"));
    testrun(verify_json(db, OV_VOCS_DB_ROLE, "role11", "{\"name\":\"r\"}",
                        &errors));
    testrun(!verify_json(db, OV_VOCS_DB_LOOP, "loop11", "{\"id\":[]}",
                         &errors));
    testrun(error_is(&errors, OV_KEY_ID, "id does not match"));
    testrun(verify_json(db, OV_VOCS_DB_LOOP, "loop11", "{\"id\":\"loop11\"}",
                        &errors));
    testrun(!errors);

    /* project */
    testrun(!verify_json(db, OV_VOCS_DB_PROJECT, "project1",
                         "{\"id\":\"project2\"}", &errors));
    testrun(error_is(&errors, OV_KEY_ID, "id does not match"));
    testrun(!verify_json(db, OV_VOCS_DB_PROJECT, "project1",
                         "{\"id\":\"project2\"}", NULL));

    // errors of an earlier verification are replaced
    errors = ov_value_json_decode("{\"old\":\"error\",\"another\":\"one\"}");
    testrun(!verify_json(db, OV_VOCS_DB_PROJECT, "project1",
                         "{\"users\":[]}", &errors));
    testrun(error_is(&errors, OV_KEY_USERS, "no object"));

    errors = ov_value_json_decode("{\"old\":\"error\"}");
    testrun(verify_json(db, OV_VOCS_DB_PROJECT, "project1", "{}", &errors));
    testrun(!errors);

    testrun(!verify_json(db, OV_VOCS_DB_PROJECT, "project1",
                         "{\"users\":{\"user11\":{},\"usernew\":1}}",
                         &errors));
    testrun(error_is(&errors, "usernew", "no object"));

    testrun(!verify_json(db, OV_VOCS_DB_PROJECT, "project1",
                         "{\"users\":{\"user21\":{}}}", &errors));
    testrun(error_is(&errors, "user21", "user id already in use."));

    // an id which is none is refused like one in use
    testrun(!verify_json(db, OV_VOCS_DB_PROJECT, "project1",
                         "{\"users\":{\"a/b\":{}}}", &errors));
    testrun(error_is(&errors, "a/b", "id not valid."));

    testrun(verify_json(db, OV_VOCS_DB_PROJECT, "project1",
                        "{\"users\":{\"user11\":{},\"usernew\":{}}}",
                        &errors));
    testrun(!errors);

    testrun(!verify_json(db, OV_VOCS_DB_PROJECT, "project1", "{\"roles\":1}",
                         &errors));
    testrun(error_is(&errors, OV_KEY_ROLES, "no object"));

    testrun(!verify_json(db, OV_VOCS_DB_PROJECT, "project1",
                         "{\"roles\":{\"rolenew\":\"x\"}}", &errors));
    testrun(error_is(&errors, "rolenew", "no object"));

    testrun(!verify_json(db, OV_VOCS_DB_PROJECT, "project1",
                         "{\"roles\":{\"data\":{}}}", &errors));
    testrun(error_is(&errors, OV_KEY_DATA, "reserved role id."));

    testrun(!verify_json(db, OV_VOCS_DB_PROJECT, "project1",
                         "{\"roles\":{\"role21\":{}}}", &errors));
    testrun(error_is(&errors, "role21", "role id already in use."));

    // every scope has an admin role of its own
    testrun(verify_json(db, OV_VOCS_DB_PROJECT, "project1",
                        "{\"roles\":{\"admin\":{},\"role11\":{},"
                        "\"rolenew\":{}}}",
                        &errors));
    testrun(!errors);

    testrun(!verify_json(db, OV_VOCS_DB_PROJECT, "project1",
                         "{\"roles\":{\"admin\":[]}}", &errors));
    testrun(error_is(&errors, OV_KEY_ADMIN, "no object"));

    testrun(!verify_json(db, OV_VOCS_DB_PROJECT, "project1",
                         "{\"loops\":\"loop11\"}", &errors));
    testrun(error_is(&errors, OV_KEY_LOOPS, "no object"));

    testrun(!verify_json(db, OV_VOCS_DB_PROJECT, "project1",
                         "{\"loops\":{\"loopnew\":null}}", &errors));
    testrun(error_is(&errors, "loopnew", "no object"));

    testrun(!verify_json(db, OV_VOCS_DB_PROJECT, "project1",
                         "{\"loops\":{\"loop21\":{}}}", &errors));
    testrun(error_is(&errors, "loop21", "loop id already in use."));

    testrun(verify_json(db, OV_VOCS_DB_PROJECT, "project1",
                        "{\"loops\":{\"loop11\":{},\"loopnew\":{}}}",
                        &errors));
    testrun(!errors);

    // a project which is new may use ids not in use only
    testrun(!verify_json(db, OV_VOCS_DB_PROJECT, "project4",
                         "{\"loops\":{\"loop11\":{}}}", &errors));
    testrun(error_is(&errors, "loop11", "loop id already in use."));

    /* domain */
    testrun(!verify_json(db, OV_VOCS_DB_DOMAIN, "domain1",
                         "{\"id\":\"domain2\"}", &errors));
    testrun(error_is(&errors, OV_KEY_ID, "id does not match"));
    testrun(!verify_json(db, OV_VOCS_DB_DOMAIN, "domain1",
                         "{\"id\":\"domain2\"}", NULL));

    testrun(!verify_json(db, OV_VOCS_DB_DOMAIN, "domain1",
                         "{\"users\":{\"user2\":{}}}", &errors));
    testrun(error_is(&errors, "user2", "user id already in use."));

    testrun(!verify_json(db, OV_VOCS_DB_DOMAIN, "domain1",
                         "{\"projects\":[]}", &errors));
    testrun(error_is(&errors, OV_KEY_PROJECTS, "no object"));

    testrun(!verify_json(db, OV_VOCS_DB_DOMAIN, "domain1",
                         "{\"projects\":{\"project1\":7}}", &errors));
    testrun(error_is(&errors, "project1", "no object"));

    testrun(!verify_json(db, OV_VOCS_DB_DOMAIN, "domain1",
                         "{\"projects\":{\"project2\":{}}}", &errors));
    testrun(error_is(&errors, "project2", "project id already in use."));

    testrun(!verify_json(db, OV_VOCS_DB_DOMAIN, "domain1",
                         "{\"projects\":{\"project1\":{\"id\":\"other\"}}}",
                         &errors));
    testrun(error_is(&errors, OV_KEY_ID, "id does not match"));

    testrun(!verify_json(db, OV_VOCS_DB_DOMAIN, "domain1",
                         "{\"projects\":{\"project1\":"
                         "{\"users\":{\"user21\":{}}}}}",
                         &errors));
    testrun(error_is(&errors, "user21", "user id already in use."));

    testrun(!verify_json(db, OV_VOCS_DB_DOMAIN, "domain1",
                         "{\"projects\":{\"projectnew\":"
                         "{\"loops\":{\"loop11\":{}}}}}",
                         &errors));
    testrun(error_is(&errors, "loop11", "loop id already in use."));

    errors = ov_value_json_decode("{\"old\":\"error\"}");
    testrun(verify_json(db, OV_VOCS_DB_DOMAIN, "domain1",
                        "{\"id\":\"domain1\",\"users\":{\"user1\":{}},"
                        "\"projects\":{\"project1\":"
                        "{\"users\":{\"user11\":{}},"
                        "\"loops\":{\"loop11\":{}}},"
                        "\"projectnew\":{\"users\":{\"usernew\":{}}}}}",
                        &errors));
    testrun(!errors);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Updates key of id of entity with the JSON string given */
static bool update_key_json(ov_vocs_db *db, ov_vocs_db_entity entity,
                            const char *id, const char *key,
                            const char *json) {

    ov_value *val = ov_value_json_decode(json);
    if (!val)
        return false;

    bool result = ov_vocs_db_update_entity_key(db, entity, id, key, val);
    val = ov_value_free(val);
    return result;
}

/* Two loops of one multicast group: everybody hears both */
static int check_groups_of_loops(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    ov_value *one =
        ov_value_json_decode("{\"host\":\"239.9.0.1\",\"port\":9001}");
    ov_value *two =
        ov_value_json_decode("{\"host\":\"239.9.0.1\",\"port\":9002}");
    ov_value *none = ov_value_json_decode("{\"host\":\"\",\"port\":0}");
    testrun(one && two && none);

#define SET_GROUP(loop, group)                                                 \
    ov_vocs_db_update_entity_key(db, OV_VOCS_DB_LOOP, loop, OV_KEY_MULTICAST,  \
                                 group)

    testrun(SET_GROUP("loop11", one));
    testrun(SET_GROUP("loop11", one));
    testrun(!SET_GROUP("loop21", one));
    testrun(SET_GROUP("loop21", two));
    testrun(!SET_GROUP("loop11", two));

    // as it was
    testrun(9001 == ov_vocs_db_get_multicast_group(db, "loop11").port);

    // and told
    ov_value *errors = NULL;
    ov_value *item = ov_value_object();
    testrun(ov_value_object_set(item, OV_KEY_MULTICAST, ov_value_clone(one)));
    testrun(!ov_vocs_db_update_entity_item(db, OV_VOCS_DB_LOOP, "loop21", item,
                                           &errors));
    testrun(0 == strcmp("multicast group already in use.",
                        ov_value_get_string(
                            ov_value_object_get(errors, "loop21"))));
    errors = ov_value_free(errors);

    // loops without one
    testrun(SET_GROUP("loop11", none));
    testrun(SET_GROUP("loop21", none));

    /* A DB which has two of them since before: changed as ever, but no third
     * one */
    ov_value *loop11 = ov_dict_get(db->index.loops, "loop11");
    ov_value *loop21 = ov_dict_get(db->index.loops, "loop21");
    testrun(ov_value_object_set(loop11, OV_KEY_MULTICAST, ov_value_clone(one)));
    testrun(ov_value_object_set(loop21, OV_KEY_MULTICAST, ov_value_clone(one)));
    ov_value *name = ov_value_string("name");
    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_LOOP, "loop11",
                                         OV_KEY_NAME, name));
    testrun(SET_GROUP("loop11", one));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loop_third",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain1"));
    testrun(!SET_GROUP("loop_third", one));
    testrun(SET_GROUP("loop_third", two));
    testrun(SET_GROUP("loop11", none));
    testrun(SET_GROUP("loop21", one));

#undef SET_GROUP

    ov_value_free(name);
    ov_value_free(item);
    ov_value_free(one);
    ov_value_free(two);
    ov_value_free(none);
    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A value nested deeper than a receiver of the DB reads */
static int check_depth_of_values(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    for (int item = 0; item < 2; item++) {

        size_t limit = 0;

        for (size_t depth = 1; depth < 120; depth++) {

            char json[400] = {0};
            memset(json, '[', depth);
            memset(json + depth, ']', depth);

            bool ok = false;

            if (0 == item) {

                ok = update_key_json(db, OV_VOCS_DB_LOOP, "loop11", "deep",
                                     json);
            } else {

                char all[500] = {0};
                snprintf(all, sizeof(all), "{\"deep\":%s}", json);

                ov_value *errors = NULL;
                ov_value *val = ov_value_json_decode(all);
                testrun(val);
                ok = ov_vocs_db_update_entity_item(db, OV_VOCS_DB_LOOP,
                                                   "loop11", val, &errors);
                val = ov_value_free(val);

                if (!ok)
                    testrun(
                        error_is(&errors, "loop11", "value nested too deep."));
            }

            if (ok) {
                testrun(0 == limit);
                continue;
            }

            if (0 == limit)
                limit = depth;
        }

        testrun(50 < limit);
        testrun(64 > limit);
    }

    // the data is readable, with the limits of any input
    ov_value *out = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    char *json = ov_value_json_encode(out);
    testrun(json);
    out = ov_value_free(out);
    out = ov_value_json_decode(json);
    testrun(out);
    json = ov_data_pointer_free(json);

    /* A DB which has such a value already: it is changed, and the value
     * deleted */
    ov_value *deep = ov_value_array();
    for (size_t i = 0; i < 80; i++) {
        ov_value *outer = ov_value_array();
        testrun(ov_value_array_push(outer, deep));
        deep = outer;
    }

    ov_vocs_db *other = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(other);
    testrun(ov_vocs_db_inject(other, OV_VOCS_DB_TYPE_AUTH, out));
    testrun(ov_value_object_set(ov_dict_get(other->index.loops, "loop11"),
                                "deep", deep));
    testrun(update_key_json(other, OV_VOCS_DB_LOOP, "loop11", OV_KEY_NAME,
                            "\"name\""));
    testrun(ov_vocs_db_delete_entity_key(other, OV_VOCS_DB_LOOP, "loop11",
                                         "deep"));
    testrun(NULL == ov_vocs_db_free(other));
    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_update_refused(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    ov_value *val = ov_value_string("name");

    testrun(!ov_vocs_db_update_entity_key(NULL, OV_VOCS_DB_USER, "user1",
                                          OV_KEY_NAME, val));
    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_USER, NULL,
                                          OV_KEY_NAME, val));
    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_USER, "user1", NULL,
                                          val));
    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_USER, "user1",
                                          OV_KEY_NAME, NULL));
    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_ENTITY_ERROR, "user1",
                                          OV_KEY_NAME, val));
    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_USER, "user4",
                                          OV_KEY_NAME, val));
    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_USER, "user1",
                                          OV_KEY_ID, val));
    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_USER, "user1",
                                          OV_KEY_PASSWORD, val));
    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_LOOP, "loop11",
                                          OV_KEY_PASSWORD, val));

    ov_value *out =
        ov_vocs_db_get_entity_key(db, OV_VOCS_DB_USER, "user1", OV_KEY_NAME);
    testrun(ov_value_is_null(out));
    out = ov_value_free(out);

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_USER, "user1",
                                         OV_KEY_NAME, val));
    out = ov_vocs_db_get_entity_key(db, OV_VOCS_DB_USER, "user1", OV_KEY_NAME);
    testrun(0 == strcmp("name", ov_value_get_string(out)));
    out = ov_value_free(out);
    val = ov_value_free(val);

    /* the entities of a scope are objects */
    testrun(!update_key_json(db, OV_VOCS_DB_PROJECT, "project1", OV_KEY_USERS,
                             "true"));
    testrun(!update_key_json(db, OV_VOCS_DB_PROJECT, "project1", OV_KEY_ROLES,
                             "\"role11\""));
    testrun(!update_key_json(db, OV_VOCS_DB_PROJECT, "project1", OV_KEY_LOOPS,
                             "[\"loop11\"]"));
    testrun(!update_key_json(db, OV_VOCS_DB_DOMAIN, "domain1", OV_KEY_PROJECTS,
                             "[\"project1\"]"));
    testrun(!update_key_json(db, OV_VOCS_DB_DOMAIN, "domain1", OV_KEY_USERS,
                             "1"));

    // a project has no projects
    testrun(!update_key_json(db, OV_VOCS_DB_PROJECT, "project1",
                             OV_KEY_PROJECTS, "{\"project4\":{}}"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_PROJECT, "project4"));

    // members which are no objects
    testrun(!update_key_json(db, OV_VOCS_DB_PROJECT, "project1", OV_KEY_USERS,
                             "{\"user11\":{},\"usernew\":true}"));
    testrun(!update_key_json(db, OV_VOCS_DB_PROJECT, "project1", OV_KEY_ROLES,
                             "{\"role11\":1}"));
    testrun(!update_key_json(db, OV_VOCS_DB_PROJECT, "project1", OV_KEY_LOOPS,
                             "{\"loop11\":null}"));
    testrun(!update_key_json(db, OV_VOCS_DB_DOMAIN, "domain1", OV_KEY_PROJECTS,
                             "{\"project1\":[]}"));

    // ids of others
    testrun(!update_key_json(db, OV_VOCS_DB_PROJECT, "project1", OV_KEY_ROLES,
                             "{\"role11\":{},\"role21\":{}}"));
    testrun(!update_key_json(db, OV_VOCS_DB_PROJECT, "project1", OV_KEY_LOOPS,
                             "{\"loop21\":{}}"));
    testrun(!update_key_json(db, OV_VOCS_DB_DOMAIN, "domain1", OV_KEY_PROJECTS,
                             "{\"project2\":{}}"));

    /* nothing of it was changed */
    ov_value *project = ov_dict_get(db->index.projects, "project1");
    testrun(3 == ov_value_object_count(
                     ov_value_object_get(project, OV_KEY_USERS)));
    testrun(3 == ov_value_object_count(
                     ov_value_object_get(project, OV_KEY_ROLES)));
    testrun(3 == ov_value_object_count(
                     ov_value_object_get(project, OV_KEY_LOOPS)));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_PROJECT, "project2"));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_LOOP, "loop21"));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "user11"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "usernew"));

    // the id is ignored, any other key of a scope is set
    testrun(update_key_json(db, OV_VOCS_DB_PROJECT, "project1", OV_KEY_NAME,
                            "\"Project 1\""));
    project = ov_dict_get(db->index.projects, "project1");
    testrun(0 == strcmp("Project 1",
                        ov_value_get_string(
                            ov_value_object_get(project, OV_KEY_NAME))));

    /* items: a password is no key of a role or a loop, and none of the
     * other keys is set, if one is refused */
    ov_value *errors = NULL;

    val = ov_value_json_decode("{\"name\":\"role\",\"password\":\"x\"}");
    testrun(!ov_vocs_db_update_entity_item(db, OV_VOCS_DB_ROLE, "role11", val,
                                           &errors));
    testrun(error_is(&errors, "role11", "update failed."));
    testrun(!ov_vocs_db_update_entity_item(db, OV_VOCS_DB_ROLE, "role11", val,
                                           NULL));

    out = ov_vocs_db_get_entity(db, OV_VOCS_DB_ROLE, "role11");
    testrun(out);
    testrun(!ov_value_object_get(out, OV_KEY_NAME));
    testrun(!ov_value_object_get(out, OV_KEY_PASSWORD));
    out = ov_value_free(out);

    testrun(!ov_vocs_db_update_entity_item(db, OV_VOCS_DB_LOOP, "loop11", val,
                                           &errors));
    testrun(error_is(&errors, "loop11", "update failed."));

    out = ov_vocs_db_get_entity(db, OV_VOCS_DB_LOOP, "loop11");
    testrun(out);
    testrun(!ov_value_object_get(out, OV_KEY_NAME));
    out = ov_value_free(out);

    testrun(!ov_vocs_db_update_entity_item(db, OV_VOCS_DB_ROLE, "role44", val,
                                           &errors));
    testrun(error_is(&errors, "role44", "ID not found."));
    testrun(!ov_vocs_db_update_entity_item(db, OV_VOCS_DB_ENTITY_ERROR,
                                           "role11", val, &errors));
    testrun(!errors);
    val = ov_value_free(val);

    val = ov_value_json_decode("{\"id\":\"role11\",\"name\":\"role\"}");
    testrun(ov_vocs_db_update_entity_item(db, OV_VOCS_DB_ROLE, "role11", val,
                                          &errors));
    testrun(!errors);
    val = ov_value_free(val);

    out = ov_vocs_db_get_entity_key(db, OV_VOCS_DB_ROLE, "role11", OV_KEY_NAME);
    testrun(0 == strcmp("role", ov_value_get_string(out)));
    out = ov_value_free(out);

    /* keys deleted */
    testrun(!ov_vocs_db_delete_entity_key(NULL, OV_VOCS_DB_ROLE, "role11",
                                          OV_KEY_NAME));
    testrun(!ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_ROLE, NULL,
                                          OV_KEY_NAME));
    testrun(!ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_ROLE, "role11", NULL));
    testrun(!ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_ENTITY_ERROR,
                                          "role11", OV_KEY_NAME));
    testrun(!ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_ROLE, "role44",
                                          OV_KEY_NAME));
    testrun(!ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_ROLE, "role11",
                                          OV_KEY_ID));
    testrun(!ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_ROLE, "role11",
                                          OV_KEY_PASSWORD));

    out = ov_vocs_db_get_entity_key(db, OV_VOCS_DB_ROLE, "role11", OV_KEY_NAME);
    testrun(0 == strcmp("role", ov_value_get_string(out)));
    out = ov_value_free(out);

    // a key which is not there is deleted
    testrun(ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_ROLE, "role11",
                                         "nokey"));
    testrun(ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_ROLE, "role11",
                                         OV_KEY_NAME));
    out = ov_vocs_db_get_entity_key(db, OV_VOCS_DB_ROLE, "role11", OV_KEY_NAME);
    testrun(ov_value_is_null(out));
    out = ov_value_free(out);

    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_ROLE, "role11"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_users_and_passwords_kept(void) {

    /* users of a scope updated: the keys given are set for the users listed,
     * but no password, "admin" stays, the others are dropped, new ones are
     * added without a password */

    ov_value *parent = ov_value_json_decode(
        "{\"users\":{\"admin\":{\"password\":\"a\"},"
        "\"old\":{\"password\":\"o\"},"
        "\"stay\":{\"password\":\"s\",\"name\":\"before\","
        "\"avatar\":\"kept\",\"ldap\":true}}}");
    ov_value *users = ov_value_json_decode(
        "{\"stay\":{\"password\":\"other\",\"name\":\"after\",\"ldap\":false},"
        "\"new\":{\"password\":\"n\",\"name\":\"new\"},"
        "\"flag\":true}");
    testrun(parent && users);

    testrun(ov_vocs_db_update_users(parent, users));

    ov_value *data = ov_value_object_get(parent, OV_KEY_USERS);
    testrun(4 == ov_value_object_count(data));
    testrun(0 == strcmp("a", ov_value_get_string(ov_value_pointer_get(
                                 data, "/admin/password"))));
    testrun(!ov_value_object_get(data, "old"));
    testrun(0 == strcmp("s", ov_value_get_string(ov_value_pointer_get(
                                 data, "/stay/password"))));
    testrun(0 == strcmp("after", ov_value_get_string(ov_value_pointer_get(
                                     data, "/stay/name"))));
    testrun(0 == strcmp("kept", ov_value_get_string(ov_value_pointer_get(
                                    data, "/stay/avatar"))));
    testrun(ov_value_is_true(ov_value_pointer_get(data, "/stay/ldap")));
    testrun(ov_value_pointer_get(data, "/new"));
    testrun(!ov_value_pointer_get(data, "/new/password"));
    testrun(0 == strcmp("new", ov_value_get_string(
                                   ov_value_pointer_get(data, "/new/name"))));
    testrun(ov_value_is_true(ov_value_object_get(data, "flag")));

    // the users given are left as they are
    testrun(ov_value_pointer_get(users, "/new/password"));

    testrun(!ov_vocs_db_update_users(parent, NULL));
    ov_value *array = ov_value_array();
    testrun(!ov_vocs_db_update_users(parent, array));
    array = ov_value_free(array);
    testrun(4 == ov_value_object_count(data));

    // the users are created, if there are none
    ov_value *empty = ov_value_object();
    testrun(ov_vocs_db_update_users(empty, users));
    testrun(3 == ov_value_object_count(
                     ov_value_object_get(empty, OV_KEY_USERS)));
    testrun(!ov_value_pointer_get(empty, "/users/stay/password"));
    empty = ov_value_free(empty);

    // users which are no object
    ov_value *broken = ov_value_json_decode("{\"users\":\"none\"}");
    testrun(!ov_vocs_db_update_users(broken, users));
    testrun(ov_value_is_string(ov_value_object_get(broken, OV_KEY_USERS)));

    testrun(!ov_vocs_db_get_create_object(broken, OV_KEY_USERS));
    ov_value *created = ov_vocs_db_get_create_object(broken, OV_KEY_ROLES);
    testrun(ov_value_is_object(created));
    testrun(created == ov_value_object_get(broken, OV_KEY_ROLES));
    testrun(created == ov_vocs_db_get_create_object(broken, OV_KEY_ROLES));
    broken = ov_value_free(broken);

    users = ov_value_free(users);
    parent = ov_value_free(parent);

    /* projects of a domain updated: passwords given are dropped, the ones
     * stored are kept */

    ov_value *old_projects = ov_value_json_decode(
        "{\"p\":{\"users\":{\"u\":{\"password\":\"stored\"},\"v\":{}}}}");
    ov_value *project = ov_value_json_decode(
        "{\"projects\":{\"nested\":{}},"
        "\"users\":{\"u\":{\"password\":\"given\"},"
        "\"v\":{\"password\":\"given\"},"
        "\"w\":{\"password\":\"given\",\"name\":\"w\"},\"x\":1}}");
    testrun(old_projects && project);

    testrun(preserve_project_passwords("p", project, old_projects));
    testrun(!ov_value_object_get(project, OV_KEY_PROJECTS));
    testrun(0 == strcmp("stored", ov_value_get_string(ov_value_pointer_get(
                                      project, "/users/u/password"))));
    testrun(!ov_value_pointer_get(project, "/users/v/password"));
    testrun(!ov_value_pointer_get(project, "/users/w/password"));
    testrun(ov_value_pointer_get(project, "/users/w/name"));
    testrun(ov_value_is_number(ov_value_pointer_get(project, "/users/x")));
    project = ov_value_free(project);

    // a project which is new, one without users, one which is no object
    project = ov_value_json_decode(
        "{\"users\":{\"u\":{\"password\":\"given\"}}}");
    testrun(preserve_project_passwords("q", project, old_projects));
    testrun(!ov_value_pointer_get(project, "/users/u/password"));
    testrun(preserve_project_passwords("q", project, NULL));
    project = ov_value_free(project);

    project = ov_value_json_decode("{\"projects\":{},\"users\":[]}");
    testrun(preserve_project_passwords("p", project, old_projects));
    testrun(!ov_value_object_get(project, OV_KEY_PROJECTS));
    testrun(ov_value_is_array(ov_value_object_get(project, OV_KEY_USERS)));
    project = ov_value_free(project);

    project = ov_value_true();
    testrun(preserve_project_passwords("p", project, old_projects));
    testrun(ov_value_is_true(project));
    project = ov_value_free(project);

    old_projects = ov_value_free(old_projects);

    /* the same with a DB */

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    testrun(ov_vocs_db_set_password(db, "user11", "secret"));
    testrun(ov_vocs_db_authenticate(db, "user11", "secret"));

    testrun(update_key_json(
        db, OV_VOCS_DB_DOMAIN, "domain1", OV_KEY_PROJECTS,
        "{\"project1\":{\"projects\":{\"nested\":{}},"
        "\"users\":{\"user11\":{\"password\":\"given\"},"
        "\"usernew\":{\"password\":\"given\"}},"
        "\"loops\":{\"loop11\":{}}}}"));

    testrun(ov_vocs_db_authenticate(db, "user11", "secret"));
    testrun(!ov_vocs_db_authenticate(db, "user11", "given"));
    testrun(!ov_vocs_db_authenticate(db, "usernew", "given"));

    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "usernew"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "user12"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_PROJECT, "nested"));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_LOOP, "loop11"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_LOOP, "loop12"));

    ov_value *stored = ov_dict_get(db->index.users, "usernew");
    testrun(stored);
    testrun(!ov_value_object_get(stored, OV_KEY_PASSWORD));

    // a user of a domain: its password stays with the users updated
    testrun(ov_vocs_db_set_password(db, "user2", "secret2"));
    testrun(update_key_json(db, OV_VOCS_DB_DOMAIN, "domain2", OV_KEY_USERS,
                            "{\"user2\":{\"password\":\"given\"},"
                            "\"user2new\":{\"password\":\"given\"}}"));
    testrun(ov_vocs_db_authenticate(db, "user2", "secret2"));
    testrun(!ov_vocs_db_authenticate(db, "user2new", "given"));
    testrun(ov_vocs_db_user_is_of_domain(db, "user2new", "domain2"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_delete_scopes(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    // loops of the domains, next to the ones of their projects
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loop1",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain1"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loop3",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain3"));

    const char *loops[] = {"loop1",  "loop11", "loop12", "loop21",
                           "loop22", "loop3",  "loop31", "loop32"};

    for (size_t i = 0; i < sizeof(loops) / sizeof(loops[0]); i++) {

        char json[200] = {0};
        snprintf(json, sizeof(json),
                 "{\"whitelist\":[{\"caller\":\"%s\",\"callee\":\"x\"}]}",
                 loops[i]);

        testrun(update_key_json(db, OV_VOCS_DB_LOOP, loops[i], OV_KEY_SIP,
                                json));
    }

    testrun(update_key_json(db, OV_VOCS_DB_LOOP, "loop11", OV_KEY_NAME,
                            "\"Loop\""));
    testrun(whitelist_is(db, "loop11",
                         "[{\"caller\":\"loop11\",\"callee\":\"x\"}]"));

    /* the SIP of a loop deleted */
    testrun(ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_LOOP, "loop12",
                                         OV_KEY_SIP));

    // what is not there is deleted
    testrun(ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_LOOP, "loop12",
                                         OV_KEY_SIP));
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_LOOP, "loop12"));

    /* a loop deleted */
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_LOOP, "loop22"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_LOOP, "loop22"));

    /* a project deleted */
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_PROJECT, "project2"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_LOOP, "loop21"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "user21"));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "user2"));

    /* a domain deleted: its loops and the ones of its projects */
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_DOMAIN, "domain1"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_DOMAIN, "domain1"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_PROJECT, "project1"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_LOOP, "loop11"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "user1"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "user11"));

    // deleted already, and what never was there
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_DOMAIN, "domain1"));
    testrun(!ov_vocs_db_delete_entity(db, OV_VOCS_DB_ENTITY_ERROR, "domain2"));
    testrun(!ov_vocs_db_delete_entity(db, OV_VOCS_DB_DOMAIN, NULL));
    testrun(!ov_vocs_db_delete_entity(NULL, OV_VOCS_DB_DOMAIN, "domain2"));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_DOMAIN, "domain2"));

    /* the loops of a project deleted */
    testrun(ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_PROJECT, "project3",
                                         OV_KEY_LOOPS));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_LOOP, "loop33"));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_LOOP, "loop3"));

    /* the projects of a domain deleted */
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loop34",
                                     OV_VOCS_DB_SCOPE_PROJECT, "project3"));
    testrun(update_key_json(
        db, OV_VOCS_DB_LOOP, "loop34", OV_KEY_SIP,
        "{\"whitelist\":[{\"caller\":\"loop34\",\"callee\":\"x\"}]}"));

    testrun(ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_DOMAIN, "domain3",
                                         OV_KEY_PROJECTS));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_PROJECT, "project3"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "user31"));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "user3"));

    /* the loops of a domain deleted */
    testrun(ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_DOMAIN, "domain3",
                                         OV_KEY_LOOPS));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_LOOP, "loop3"));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_DOMAIN, "domain3"));

    /* loops updated: what is not listed is gone */
    testrun(update_key_json(
        db, OV_VOCS_DB_DOMAIN, "domain3", OV_KEY_LOOPS,
        "{\"la\":{\"sip\":{\"whitelist\":[{\"caller\":\"1\"}]}},"
        "\"lb\":{\"sip\":{\"whitelist\":[{\"caller\":\"2\"}]}},"
        "\"lc\":{}}"));

    testrun(update_key_json(
        db, OV_VOCS_DB_DOMAIN, "domain3", OV_KEY_LOOPS,
        "{\"la\":{\"sip\":{\"whitelist\":[{\"caller\":\"1\"}]}},"
        "\"lb\":{\"sip\":{\"whitelist\":[{\"caller\":\"3\"}]}},"
        "\"ld\":{\"sip\":{\"whitelist\":[{\"caller\":\"4\"}]}}}"));
    testrun(whitelist_is(db, "la", "[{\"caller\":\"1\"}]"));
    testrun(whitelist_is(db, "lb", "[{\"caller\":\"3\"}]"));
    testrun(whitelist_is(db, "ld", "[{\"caller\":\"4\"}]"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_LOOP, "lc"));

    /* projects updated */
    testrun(update_key_json(
        db, OV_VOCS_DB_DOMAIN, "domain3", OV_KEY_PROJECTS,
        "{\"pa\":{\"loops\":{\"pla\":{\"sip\":{\"whitelist\":"
        "[{\"caller\":\"5\"}]}}}},"
        "\"pb\":{\"loops\":{\"plb\":{\"sip\":{\"whitelist\":"
        "[{\"caller\":\"6\"}]}}}}}"));

    testrun(update_key_json(
        db, OV_VOCS_DB_DOMAIN, "domain3", OV_KEY_PROJECTS,
        "{\"pa\":{\"loops\":{\"pla\":{\"sip\":{\"whitelist\":"
        "[{\"caller\":\"7\"}]}}}},"
        "\"pc\":{\"loops\":{\"plc\":{\"sip\":{\"whitelist\":"
        "[{\"caller\":\"8\"}]}}}}}"));
    testrun(whitelist_is(db, "pla", "[{\"caller\":\"7\"}]"));
    testrun(whitelist_is(db, "plc", "[{\"caller\":\"8\"}]"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_LOOP, "plb"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_PROJECT, "pb"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The members LDAP gave a role are set by the import only */
static int check_role_ldap_users_preserved(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "d",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "p",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "d"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "r",
                                     OV_VOCS_DB_SCOPE_PROJECT, "p"));

    // as the import sets it
    ov_value *role = ov_dict_get(db->index.roles, "r");
    testrun(role);
    ov_value *imported = ov_value_json_decode("{\"u1\":null}");
    testrun(ov_value_object_set(role, OV_LDAP_IMPORT_KEY_LDAP_USERS, imported));

    ov_value *other = ov_value_json_decode("{\"local\":null}");
    testrun(other);

    // by key: refused
    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_ROLE, "r",
                                          OV_LDAP_IMPORT_KEY_LDAP_USERS,
                                          other));
    testrun(!ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_ROLE, "r",
                                          OV_LDAP_IMPORT_KEY_LDAP_USERS));

    // within an item: kept as it is
    ov_value *item = ov_value_json_decode(
        "{\"id\":\"r\",\"name\":\"n\",\"ldap_users\":{\"local\":null}}");
    testrun(item);
    testrun(ov_vocs_db_update_entity_item(db, OV_VOCS_DB_ROLE, "r", item,
                                          NULL));
    item = ov_value_free(item);
    role = ov_dict_get(db->index.roles, "r");
    testrun(ov_value_object_get(ov_value_object_get(
                                    role, OV_LDAP_IMPORT_KEY_LDAP_USERS),
                                "u1"));
    testrun(!ov_value_object_get(ov_value_object_get(
                                     role, OV_LDAP_IMPORT_KEY_LDAP_USERS),
                                 "local"));

    // within the roles of a project: kept, and none set for a new role
    ov_value *roles = ov_value_json_decode(
        "{\"r\":{\"id\":\"r\",\"ldap_users\":{\"local\":null}},"
        "\"r2\":{\"id\":\"r2\",\"ldap_users\":{\"x\":null}}}");
    testrun(roles);
    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "p",
                                         OV_KEY_ROLES, roles));
    roles = ov_value_free(roles);
    role = ov_dict_get(db->index.roles, "r");
    testrun(ov_value_object_get(ov_value_object_get(
                                    role, OV_LDAP_IMPORT_KEY_LDAP_USERS),
                                "u1"));
    testrun(!ov_value_object_get(ov_dict_get(db->index.roles, "r2"),
                                 OV_LDAP_IMPORT_KEY_LDAP_USERS));

    // within the projects of a domain: the same
    ov_value *projects = ov_value_json_decode(
        "{\"p\":{\"id\":\"p\",\"roles\":{\"r\":{\"id\":\"r\","
        "\"ldap_users\":{\"local\":null}}}}}");
    testrun(projects);
    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "d",
                                         OV_KEY_PROJECTS, projects));
    projects = ov_value_free(projects);
    role = ov_dict_get(db->index.roles, "r");
    testrun(ov_value_object_get(ov_value_object_get(
                                    role, OV_LDAP_IMPORT_KEY_LDAP_USERS),
                                "u1"));
    testrun(!ov_value_object_get(ov_value_object_get(
                                     role, OV_LDAP_IMPORT_KEY_LDAP_USERS),
                                 "local"));

    other = ov_value_free(other);
    testrun(!ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_projects_ldap_preserved(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    // Mark user11 as an LDAP user and give user12 a local password
    ov_value *u11 = ov_dict_get(db->index.users, "user11");
    testrun(u11);
    testrun(ov_value_object_set(u11, OV_KEY_LDAP, ov_value_true()));
    testrun(ov_vocs_db_set_password(db, "user12", "secret123456"));

    // Update domain1 projects:
    // - omit ldap on user11 (must be preserved as true)
    // - forge ldap:true and password on local user12 (ldap must be stripped,
    //   existing password preserved)
    // - add new user15 with forged ldap:true and password (both stripped)
    ov_value *projects = ov_value_json_decode(
        "{\"project1\":{\"id\":\"project1\",\"users\":{"
        "\"user11\":{\"id\":\"user11\",\"name\":\"ldap_u\"},"
        "\"user12\":{\"id\":\"user12\",\"ldap\":true,\"password\":\"forged\"},"
        "\"user15\":{\"id\":\"user15\",\"ldap\":true,\"password\":\"forged\"}"
        "}}}");
    testrun(projects);
    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "domain1",
                                         OV_KEY_PROJECTS, projects));
    projects = ov_value_free(projects);

    ov_value *got11 = ov_dict_get(db->index.users, "user11");
    ov_value *got12 = ov_dict_get(db->index.users, "user12");
    ov_value *got15 = ov_dict_get(db->index.users, "user15");
    testrun(got11 && got12 && got15);
    testrun(ov_value_is_true(ov_value_object_get(got11, OV_KEY_LDAP)));
    testrun(!ov_value_object_get(got12, OV_KEY_LDAP));
    testrun(ov_vocs_db_authenticate(db, "user12", "secret123456"));
    testrun(!ov_value_object_get(got15, OV_KEY_LDAP));
    testrun(!ov_value_object_get(got15, OV_KEY_PASSWORD));

    // Attempting to flip user11 ldap to false via domain update also preserves true
    ov_value *domain_update = ov_value_json_decode(
        "{\"projects\":{\"project1\":{\"id\":\"project1\",\"users\":{"
        "\"user11\":{\"id\":\"user11\",\"ldap\":false},"
        "\"user12\":{\"id\":\"user12\"}"
        "}}}}");
    testrun(domain_update);
    testrun(ov_vocs_db_update_entity_item(db, OV_VOCS_DB_DOMAIN, "domain1",
                                          domain_update, NULL));
    domain_update = ov_value_free(domain_update);

    got11 = ov_dict_get(db->index.users, "user11");
    testrun(got11);
    testrun(ov_value_is_true(ov_value_object_get(got11, OV_KEY_LDAP)));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_vocs_db_create_entity);
    testrun_test(test_ov_vocs_db_delete_entity);
    testrun_test(test_ov_vocs_db_update_entity_key);
    testrun_test(test_ov_vocs_db_delete_entity_key);
    testrun_test(test_ov_vocs_db_verify_entity_item);
    testrun_test(test_ov_vocs_db_update_entity_item);
    testrun_test(test_ov_vocs_db_get_parent);
    testrun_test(test_ov_vocs_db_get_entity_domain);
    testrun_test(check_update_users);
    testrun_test(check_update_sip_permissions);
    testrun_test(check_passwords_hidden);
    testrun_test(check_parent_scope);
    testrun_test(check_callbacks_without_key);
    testrun_test(check_broken_index);
    testrun_test(check_parent_of_new_entities);
    testrun_test(check_verify_details);
    testrun_test(check_groups_of_loops);
    testrun_test(check_update_refused);
    testrun_test(check_depth_of_values);
    testrun_test(check_users_and_passwords_kept);
    testrun_test(check_delete_scopes);
    testrun_test(check_projects_ldap_preserved);
    testrun_test(check_role_ldap_users_preserved);

    return testrun_counter;
}

testrun_run(all_tests);
