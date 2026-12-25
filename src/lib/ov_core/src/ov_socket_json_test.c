/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_socket_json_test.c
        @author         Markus

        @date           2024-10-11


        ------------------------------------------------------------------------
*/
#include "ov_socket_json.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

static bool count_sockets_cb(const void *key, void *val, void *data) {

    UNUSED(key); // NULL: socket 0
    size_t *count = data;
    if (val)
        (*count)++;
    return true;
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_json_lifecycle(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    /* loop is mandatory */
    testrun(NULL == ov_socket_json_create((ov_socket_json_config){0}));

    ov_socket_json *sj =
        ov_socket_json_create((ov_socket_json_config){.loop = loop});
    testrun(sj);
    testrun(sj == ov_socket_json_cast(sj));
    testrun(NULL == ov_socket_json_cast(NULL));

    uint16_t bad = 0x1111;
    testrun(NULL == ov_socket_json_cast(&bad));
    testrun(NULL == ov_socket_json_free(NULL));

    testrun(NULL == ov_socket_json_free(sj));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_json_crud(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_socket_json *sj =
        ov_socket_json_create((ov_socket_json_config){.loop = loop});
    testrun(sj);

    /* Absent socket returns a fresh empty object */
    ov_value *v = ov_socket_json_get(sj, 10);
    testrun(v && ov_value_is_object(v));
    testrun(0 == ov_value_object_count(v));
    v = ov_value_free(v);

    /* Set takes ownership and clears caller pointer */
    ov_value *s10 = ov_value_object();
    testrun(ov_value_object_set(s10, "user", ov_value_string("alice")));
    testrun(!ov_socket_json_set(NULL, 10, &s10));
    testrun(!ov_socket_json_set(sj, -1, &s10));
    testrun(!ov_socket_json_set(sj, 10, NULL));
    testrun(ov_socket_json_set(sj, 10, &s10));
    testrun(NULL == s10);

    /* Get returns an independent copy */
    v = ov_socket_json_get(sj, 10);
    testrun(v);
    testrun(0 == strcmp("alice", ov_value_get_string(
                                     ov_value_object_get(v, "user"))));
    testrun(ov_value_object_set(v, "user", ov_value_string("mutated")));
    v = ov_value_free(v);

    v = ov_socket_json_get(sj, 10);
    testrun(0 == strcmp("alice", ov_value_get_string(
                                     ov_value_object_get(v, "user"))));
    v = ov_value_free(v);

    /* Second socket + for_each_set_data + for_each */
    ov_value *s20 = ov_value_object();
    testrun(ov_value_object_set(s20, "user", ov_value_string("bob")));
    testrun(ov_socket_json_set(sj, 20, &s20));

    ov_value *dump = ov_value_object();
    testrun(ov_socket_json_for_each_set_data(sj, dump));
    testrun(0 == strcmp("alice", ov_value_get_string(
                                     ov_value_pointer_get(dump, "/10/user"))));
    testrun(0 == strcmp("bob", ov_value_get_string(
                                   ov_value_pointer_get(dump, "/20/user"))));
    dump = ov_value_free(dump);

    size_t count = 0;
    testrun(!ov_socket_json_for_each(sj, &count, NULL));
    testrun(ov_socket_json_for_each(sj, &count, count_sockets_cb));
    testrun(2 == count);

    /* Drop removes entry */
    testrun(ov_socket_json_drop(sj, 10));
    count = 0;
    testrun(ov_socket_json_for_each(sj, &count, count_sockets_cb));
    testrun(1 == count);

    v = ov_socket_json_get(sj, 10);
    testrun(v && (0 == ov_value_object_count(v)));
    v = ov_value_free(v);

    /* Socket 0 is a socket as any other (stdin closed, a daemon) */
    ov_value *s0 = ov_value_object();
    testrun(ov_value_object_set(s0, "user", ov_value_string("carol")));
    testrun(ov_socket_json_set(sj, 0, &s0));
    testrun(NULL == s0);
    v = ov_socket_json_get(sj, 0);
    testrun(0 == strcmp("carol", ov_value_get_string(
                                     ov_value_object_get(v, "user"))));
    v = ov_value_free(v);
    count = 0;
    testrun(ov_socket_json_for_each(sj, &count, count_sockets_cb));
    testrun(2 == count);
    dump = ov_value_object();
    testrun(ov_socket_json_for_each_set_data(sj, dump));
    testrun(0 == strcmp("carol", ov_value_get_string(
                                     ov_value_pointer_get(dump, "/0/user"))));
    dump = ov_value_free(dump);
    testrun(ov_socket_json_drop(sj, 0));
    v = ov_socket_json_get(sj, 0);
    testrun(v && (0 == ov_value_object_count(v)));
    v = ov_value_free(v);

    testrun(NULL == ov_socket_json_free(sj));
    testrun(NULL == ov_event_loop_free(loop));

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
    testrun_test(test_ov_socket_json_lifecycle);
    testrun_test(test_ov_socket_json_crud);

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
