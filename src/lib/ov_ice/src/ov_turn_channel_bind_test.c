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
        @file           ov_turn_channel_bind_test.c
        @author         Markus Töpfer

        @date           2022-01-21


        ------------------------------------------------------------------------
*/
#include "ov_turn_channel_bind.c"
#include <ov_test/testrun.h>

int test_ov_turn_method_is_channel_bind(void) {

    uint8_t frame[20] = {0};

    testrun(!ov_turn_method_is_channel_bind(NULL, 20));
    testrun(!ov_turn_method_is_channel_bind(frame, 20));
    testrun(!ov_turn_method_is_channel_bind(frame, 0));

    testrun(ov_stun_frame_set_method(frame, 20, TURN_CHANNEL_BIND));
    testrun(ov_turn_method_is_channel_bind(frame, 20));

    // whatever the class
    testrun(ov_stun_frame_set_success_response(frame, 20));
    testrun(ov_turn_method_is_channel_bind(frame, 20));
    testrun(TURN_CHANNEL_BIND == ov_stun_frame_get_method(frame, 20));

    testrun(ov_stun_frame_set_method(frame, 20, 0x008));
    testrun(!ov_turn_method_is_channel_bind(frame, 20));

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

    testrun_test(test_ov_turn_method_is_channel_bind);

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
