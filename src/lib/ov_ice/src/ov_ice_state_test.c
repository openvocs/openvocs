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
        @file           ov_ice_state_test.c
        @author         Markus

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#include "ov_ice_state.c"
#include <ov_test/testrun.h>

int test_ov_ice_state_to_string(void) {

    testrun(0 == strcmp(OV_KEY_ERROR, ov_ice_state_to_string(OV_ICE_ERROR)));
    testrun(0 == strcmp(OV_KEY_INIT, ov_ice_state_to_string(OV_ICE_INIT)));
    testrun(0 ==
            strcmp(OV_KEY_RUNNING, ov_ice_state_to_string(OV_ICE_RUNNING)));
    testrun(0 ==
            strcmp(OV_KEY_COMPLETED, ov_ice_state_to_string(OV_ICE_COMPLETED)));
    testrun(0 == strcmp(OV_KEY_FAILED, ov_ice_state_to_string(OV_ICE_FAILED)));

    // no state
    testrun(NULL == ov_ice_state_to_string((ov_ice_state)17));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_state_from_string(void) {

    ov_ice_state states[] = {OV_ICE_INIT, OV_ICE_RUNNING, OV_ICE_COMPLETED,
                             OV_ICE_FAILED, OV_ICE_ERROR};

    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i++) {

        testrun(states[i] ==
                ov_ice_state_from_string(ov_ice_state_to_string(states[i])));
    }

    testrun(OV_ICE_ERROR == ov_ice_state_from_string(NULL));
    testrun(OV_ICE_ERROR == ov_ice_state_from_string(""));
    testrun(OV_ICE_ERROR == ov_ice_state_from_string("something"));

    // all of the name
    char buffer[100] = {0};
    snprintf(buffer, sizeof(buffer), "%sx", OV_KEY_COMPLETED);
    testrun(OV_ICE_ERROR == ov_ice_state_from_string(buffer));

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
    testrun_test(test_ov_ice_state_to_string);
    testrun_test(test_ov_ice_state_from_string);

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
