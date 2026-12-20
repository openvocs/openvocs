/***
        ------------------------------------------------------------------------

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
*/

#include "ov_participation_state.c"
#include <ov_test/ov_test.h>

/*----------------------------------------------------------------------------*/

static int check_string_round_trip(void) {

    /* Each state MUST come back from its own string ("recv" is RECV, not
     * RECV_OFF). */

    ov_participation_state states[] = {
        OV_PARTICIPATION_STATE_NONE,     OV_PARTICIPATION_STATE_RECV,
        OV_PARTICIPATION_STATE_RECV_OFF, OV_PARTICIPATION_STATE_SEND,
        OV_PARTICIPATION_STATE_SEND_OFF, OV_PARTICIPATION_STATE_PTT,
        OV_PARTICIPATION_STATE_PTT_OFF};

    size_t num = sizeof(states) / sizeof(states[0]);

    for (size_t i = 0; i < num; i++) {

        char const *string = ov_participation_state_to_string(states[i]);
        testrun(0 != string);
        testrun(states[i] == ov_participation_state_from_string(string));

        // all strings differ
        for (size_t k = 0; k < i; k++) {
            testrun(0 != strcmp(string, ov_participation_state_to_string(
                                            states[k])));
        }
    }

    testrun(OV_PARTICIPATION_STATE_RECV ==
            ov_participation_state_from_string(OV_KEY_RECV));
    testrun(OV_PARTICIPATION_STATE_RECV_OFF ==
            ov_participation_state_from_string(OV_KEY_RECV "_OFF"));

    testrun(OV_PARTICIPATION_STATE_NONE ==
            ov_participation_state_from_string(0));
    testrun(OV_PARTICIPATION_STATE_NONE ==
            ov_participation_state_from_string(""));
    testrun(OV_PARTICIPATION_STATE_NONE ==
            ov_participation_state_from_string("something"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_participation_state", check_string_round_trip);
