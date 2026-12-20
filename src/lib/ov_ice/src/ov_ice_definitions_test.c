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
        @file           ov_ice_definitions_test.c
        @author         Markus

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#include "ov_ice_definitions.c"
#include <ov_test/testrun.h>

#include "../include/ov_ice_dtls_config.h"

int check_definitions(void) {

    /* What the code relies on */

    // ice-pwd: at least 22 ice-chars (128 bit, RFC 8445 5.3), terminated
    testrun(OV_ICE_STUN_PASS_LOCAL >= 22);
    testrun(OV_ICE_STUN_PASS_LOCAL < OV_ICE_STUN_PASS_MAX);
    testrun(OV_ICE_STUN_PASS_MIN <= OV_ICE_STUN_PASS_LOCAL);

    // "<remote ufrag>:<local ufrag>" of a request fits a username
    testrun(OV_ICE_STUN_USER_MAX >= 513);

    // RFC 8445 14.3: 15 seconds, 6.1.2.5: 100 pairs
    testrun(15 * 1000 * 1000 == OV_ICE_DEFAULT_KEEPALIVE_USECS);
    testrun(OV_ICE_PAIRS_MAX <= 100);
    testrun(OV_ICE_REMOTE_CANDIDATES_MAX <= OV_ICE_PAIRS_MAX);
    testrun(OV_ICE_REMOTE_CANDIDATES_MAX >= 8);

    // a transaction lives longer than a check, shorter than a session
    testrun(OV_ICE_DEFAULT_TRANSACTION_LIFETIME_USECS >
            100 * OV_ICE_DEFAULT_CONNECTIVITY_PACE_USECS);
    testrun(OV_ICE_DEFAULT_TRANSACTION_LIFETIME_USECS <=
            OV_ICE_DEFAULT_SESSION_TIMEOUT_USECS);

    // key and salt of each profile offered fit
    testrun(OV_ICE_SRTP_KEY_MAX >= 16 + OV_ICE_SRTP_SALT_MAX);
    testrun(14 == OV_ICE_SRTP_SALT_MAX);

    // "sha-512 " and 64 octets as "XX:"
    testrun((size_t)OV_ICE_DTLS_FINGERPRINT_MAX >= 8 + 64 * 3);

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
    testrun_test(check_definitions);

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
