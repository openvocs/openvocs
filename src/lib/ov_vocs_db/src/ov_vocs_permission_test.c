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
        @file           ov_vocs_permission_test.c
        @author         Markus

        @date           2022-07-26


        ------------------------------------------------------------------------
*/
#include "ov_vocs_permission.c"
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

int test_ov_vocs_permission_granted(void) {

    testrun(ov_vocs_permission_granted(OV_VOCS_NONE, OV_VOCS_NONE));
    testrun(ov_vocs_permission_granted(OV_VOCS_RECV, OV_VOCS_NONE));
    testrun(ov_vocs_permission_granted(OV_VOCS_SEND, OV_VOCS_NONE));

    testrun(!ov_vocs_permission_granted(OV_VOCS_NONE, OV_VOCS_RECV));
    testrun(ov_vocs_permission_granted(OV_VOCS_RECV, OV_VOCS_RECV));
    testrun(ov_vocs_permission_granted(OV_VOCS_SEND, OV_VOCS_RECV));

    testrun(!ov_vocs_permission_granted(OV_VOCS_NONE, OV_VOCS_SEND));
    testrun(!ov_vocs_permission_granted(OV_VOCS_RECV, OV_VOCS_SEND));
    testrun(ov_vocs_permission_granted(OV_VOCS_SEND, OV_VOCS_SEND));

    /* values outside of the enum are never granted */

    testrun(!ov_vocs_permission_granted(OV_VOCS_SEND, (ov_vocs_permission)3));
    testrun(!ov_vocs_permission_granted(OV_VOCS_SEND, (ov_vocs_permission)-1));
    testrun(!ov_vocs_permission_granted((ov_vocs_permission)3, OV_VOCS_RECV));
    testrun(!ov_vocs_permission_granted((ov_vocs_permission)-1, OV_VOCS_NONE));
    testrun(!ov_vocs_permission_granted((ov_vocs_permission)42,
                                        (ov_vocs_permission)42));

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
    testrun_test(test_ov_vocs_permission_granted);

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
