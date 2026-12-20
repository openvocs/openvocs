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
        @file           ov_vocs_json_test.c
        @author         Markus Töpfer

        @date           2022-07-27


        ------------------------------------------------------------------------
*/
#include "ov_vocs_json.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_case(void) {
    testrun(1 == 1);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_json_get_domain_id(void) {

    testrun(!ov_vocs_json_get_domain_id(NULL, NULL));

    ov_value *domains = ov_value_object();
    ov_value *domain = ov_value_object();
    ov_value *projects = ov_value_object();
    ov_value *project = ov_value_object();

    testrun(ov_value_object_set(domain, OV_KEY_ID, ov_value_string("d1")));
    testrun(ov_value_object_set(domain, OV_KEY_PROJECTS, projects));
    testrun(ov_value_object_set(domains, "d1", domain));

    /* not attached yet */
    testrun(!ov_vocs_json_get_domain_id(domains, project));

    testrun(ov_value_object_set(projects, "p1", project));

    const char *id = ov_vocs_json_get_domain_id(domains, project);
    testrun(id);
    testrun(0 == strcmp(id, "d1"));

    domains = ov_value_free(domains);
    return testrun_log_success();
}


/*----------------------------------------------------------------------------*/

int test_ov_vocs_json_ids(void) {

    ov_value *val = ov_value_object();
    testrun(val);

    testrun(!ov_vocs_json_get_id(NULL));
    testrun(!ov_vocs_json_get_id(val));
    testrun(!ov_vocs_json_get_name(val));

    testrun(!ov_vocs_json_set_id(NULL, "x"));
    testrun(!ov_vocs_json_set_id(val, NULL));
    testrun(!ov_vocs_json_set_session_id(NULL, "x"));
    testrun(!ov_vocs_json_set_session_id(val, NULL));
    testrun(0 == ov_value_object_count(val));

    testrun(ov_vocs_json_set_id(val, "id1"));
    testrun(0 == strcmp("id1", ov_vocs_json_get_id(val)));

    // replaced
    testrun(ov_vocs_json_set_id(val, "id2"));
    testrun(0 == strcmp("id2", ov_vocs_json_get_id(val)));

    testrun(ov_vocs_json_set_session_id(val, "s1"));
    testrun(0 == strcmp("s1", ov_value_get_string(
                                  ov_value_object_get(val, OV_KEY_SESSION))));

    testrun(ov_value_object_set(val, OV_KEY_NAME, ov_value_string("Name")));
    testrun(0 == strcmp("Name", ov_vocs_json_get_name(val)));

    // no string
    testrun(ov_value_object_set(val, OV_KEY_ID, ov_value_number(1)));
    testrun(!ov_vocs_json_get_id(val));

    // set_id on no object fails
    ov_value *arr = ov_value_array();
    testrun(!ov_vocs_json_set_id(arr, "x"));
    testrun(!ov_vocs_json_set_session_id(arr, "x"));
    arr = ov_value_free(arr);

    val = ov_value_free(val);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_json_is_admin_user(void) {

    const char *str = "{\"roles\":{\"admin\":{\"users\":{\"alice\":null}},"
                      "\"ops\":{\"users\":{\"bob\":null}}}}";
    ov_value *val =
        ov_value_json_parse(str, strlen(str), ov_value_config_default(), NULL);
    testrun(val);

    testrun(!ov_vocs_json_is_admin_user(NULL, "alice"));
    testrun(!ov_vocs_json_is_admin_user(val, NULL));
    testrun(ov_vocs_json_is_admin_user(val, "alice"));
    testrun(!ov_vocs_json_is_admin_user(val, "bob"));
    testrun(!ov_vocs_json_is_admin_user(val, "nobody"));

    ov_value *roles = ov_value_object_get(val, OV_KEY_ROLES);
    ov_value_object_del(roles, OV_KEY_ADMIN);
    testrun(!ov_vocs_json_is_admin_user(val, "alice"));

    val = ov_value_free(val);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_json_get_domain_id_more(void) {

    const char *str =
        "{\"d1\":{\"projects\":{\"p0\":{}}},"
        "\"d2\":{\"projects\":[]},"
        "\"d3\":{\"id\":\"D3\",\"projects\":{\"p1\":{},\"p2\":{}}},"
        "\"d4\":{\"projects\":{\"p3\":{}}}}";
    ov_value *domains =
        ov_value_json_parse(str, strlen(str), ov_value_config_default(), NULL);
    testrun(domains);

    // the id of the domain, its key without one
    ov_value *p2 = (ov_value *)ov_value_pointer_get(domains, "/d3/projects/p2");
    testrun(0 == strcmp("D3", ov_vocs_json_get_domain_id(domains, p2)));

    ov_value *p3 = (ov_value *)ov_value_pointer_get(domains, "/d4/projects/p3");
    testrun(0 == strcmp("d4", ov_vocs_json_get_domain_id(domains, p3)));

    testrun(!ov_vocs_json_get_domain_id(domains, NULL));
    testrun(!ov_vocs_json_get_domain_id(NULL, p3));

    // a domain is no project of a domain
    testrun(!ov_vocs_json_get_domain_id(
        domains, ov_value_pointer_get(domains, "/d1")));

    domains = ov_value_free(domains);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();
    testrun_test(test_case);
    testrun_test(test_ov_vocs_json_get_domain_id);
    testrun_test(test_ov_vocs_json_ids);
    testrun_test(test_ov_vocs_json_is_admin_user);
    testrun_test(test_ov_vocs_json_get_domain_id_more);

    return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

testrun_run(all_tests);
