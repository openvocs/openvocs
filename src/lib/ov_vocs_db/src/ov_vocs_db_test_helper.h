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
*/
#ifndef ov_vocs_db_test_helper_h
#define ov_vocs_db_test_helper_h

#include "../include/ov_vocs_db.h"
#include <ov_base/ov_time.h>

static inline bool create_test_db(ov_vocs_db *db) {

    if (!db)
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "domain1",
                                  OV_VOCS_DB_SCOPE_DOMAIN, NULL))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "domain2",
                                  OV_VOCS_DB_SCOPE_DOMAIN, NULL))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "domain3",
                                  OV_VOCS_DB_SCOPE_DOMAIN, NULL))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "project1",
                                  OV_VOCS_DB_SCOPE_DOMAIN, "domain1"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "project2",
                                  OV_VOCS_DB_SCOPE_DOMAIN, "domain2"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "project3",
                                  OV_VOCS_DB_SCOPE_DOMAIN, "domain3"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loop11",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project1"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loop12",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project1"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loop13",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project1"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loop21",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project2"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loop22",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project2"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loop23",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project2"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loop31",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project3"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loop32",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project3"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loop33",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project3"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "role11",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project1"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "role12",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project1"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "role13",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project1"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "role21",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project2"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "role22",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project2"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "role23",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project2"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "role31",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project3"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "role32",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project3"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "role33",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project3"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user11",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project1"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user12",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project1"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user13",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project1"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user21",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project2"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user22",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project2"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user23",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project2"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user31",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project3"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user32",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project3"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user33",
                                  OV_VOCS_DB_SCOPE_PROJECT, "project3"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user1",
                                  OV_VOCS_DB_SCOPE_DOMAIN, "domain1"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user2",
                                  OV_VOCS_DB_SCOPE_DOMAIN, "domain2"))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user3",
                                  OV_VOCS_DB_SCOPE_DOMAIN, "domain3"))
        goto error;

    ov_value *out = ov_value_object();
    ov_value_object_set(out, "role11", ov_value_true());
    ov_value_object_set(out, "role21", ov_value_false());
    ov_value_object_set(out, "role31", ov_value_false());
    ov_value_object_set(out, "role12", ov_value_true());
    ov_value_object_set(out, "role13", ov_value_true());

    if (!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_LOOP, "loop11",
                                      OV_KEY_ROLES, out))
        goto error;

    out = ov_value_free(out);
    out = ov_value_object();

    ov_value_object_set(out, "user31", ov_value_null());
    ov_value_object_set(out, "user32", ov_value_null());
    ov_value_object_set(out, "user33", ov_value_null());

    if (!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_ROLE, "role31",
                                      OV_KEY_USERS, out))
        goto error;

    out = ov_value_free(out);

    return true;
error:
    return false;
}

static inline bool two_domains(ov_vocs_db *db) {

    ov_value *data = ov_value_json_decode(
        "{\"A\":{\"id\":\"A\",\"users\":{\"alice\":{},\"bob\":{}},"
        "\"roles\":{\"admin\":{\"users\":{\"alice\":null}},"
        "\"rA\":{\"users\":{\"bob\":null}}},"
        "\"loops\":{\"lA\":{\"roles\":{\"rA\":true,\"admin\":true},"
        "\"multicast\":{\"port\":70000}}}},"
        "\"B\":{\"id\":\"B\",\"users\":{\"eve\":{}},"
        "\"roles\":{\"admin\":{\"users\":{\"eve\":null}},"
        "\"rB\":{\"users\":{\"eve\":null}}},"
        "\"loops\":{\"lB\":{\"roles\":{\"rB\":true,\"admin\":true},"
        "\"multicast\":{\"port\":12000}},"
        "\"lC\":{\"multicast\":{\"port\":-5}}}}}");

    if (!data)
        return false;

    if (ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, data))
        return true;

    data = ov_value_free(data);
    return false;
}

#endif /* ov_vocs_db_test_helper_h */
