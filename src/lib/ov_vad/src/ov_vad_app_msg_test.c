/***
        ------------------------------------------------------------------------

        Copyright (c) 2025 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_vad_app_msg_test.c
        @author         Markus Töpfer

        @date           2025-01-11


        ------------------------------------------------------------------------
*/
#include "ov_vad_app_msg.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

#include <ov_app/ov_app_protocol.h>
#include <ov_base/ov_config_keys.h>

int test_ov_vad_app_msg_register(void) {

    ov_value *msg = ov_vad_app_msg_register();
    testrun(0 != msg);

    char const *event = ov_value_api_get_event(msg);
    testrun(0 != event);
    testrun(0 == strcmp(OV_KEY_REGISTER, event));

    // A request, not a response
    testrun(0 == ov_value_api_get_response(msg));
    testrun(OV_APP_PROTOCOL_SAME == ov_app_protocol_check(msg, "x", 1));

    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vad_app_msg_loops(void) {

    ov_value *msg = ov_vad_app_msg_loops();
    testrun(0 != msg);

    char const *event = ov_value_api_get_event(msg);
    testrun(0 != event);
    testrun(0 == strcmp(OV_KEY_LOOPS, event));
    testrun(0 == ov_value_api_get_response(msg));

    msg = ov_value_free(msg);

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
    testrun_test(test_ov_vad_app_msg_register);
    testrun_test(test_ov_vad_app_msg_loops);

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
