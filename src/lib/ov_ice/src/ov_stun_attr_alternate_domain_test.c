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
        @file           ov_stun_attr_alternate_domain_test.c
        @author         Markus Töpfer

        @date           2022-01-22


        ------------------------------------------------------------------------
*/
#include "ov_stun_attr_alternate_domain.c"
#include <ov_test/testrun.h>

int test_ov_stun_attribute_frame_is_alternate_domain(void) {

    uint8_t buffer[12] = {0};

    testrun(!ov_stun_attribute_frame_is_alternate_domain(NULL, 12));
    testrun(!ov_stun_attribute_frame_is_alternate_domain(buffer, 12));

    testrun(ov_stun_attribute_set_type(buffer, 12, STUN_ATTR_ALTERNATE_DOMAIN));
    testrun(ov_stun_attribute_set_length(buffer, 12, 8));

    testrun(ov_stun_attribute_frame_is_alternate_domain(buffer, 12));
    testrun(!ov_stun_attribute_frame_is_alternate_domain(buffer, 7));
    testrun(!ov_stun_attribute_frame_is_alternate_domain(buffer, 0));

    testrun(ov_stun_attribute_set_type(buffer, 12, 0x8023));
    testrun(!ov_stun_attribute_frame_is_alternate_domain(buffer, 12));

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

    testrun_test(test_ov_stun_attribute_frame_is_alternate_domain);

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
