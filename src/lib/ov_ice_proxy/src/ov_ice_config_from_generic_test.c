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
        @file           ov_ice_config_from_generic_test.c
        @author         Markus

        @date           2024-09-11


        ------------------------------------------------------------------------
*/
#include "ov_ice_config_from_generic.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_ice_config_from_generic(void) {

    ov_ice_proxy_generic_config in = {0};

    // nothing set, nothing copied
    ov_ice_config out = ov_ice_config_from_generic(in);
    testrun(!out.loop);
    testrun(0 == out.dtls.cert[0]);
    testrun(0 == out.dtls.key[0]);
    testrun(0 == out.dtls.ca.file[0]);
    testrun(0 == out.dtls.ca.path[0]);
    testrun(0 == out.dtls.srtp.profile[0]);

    in.loop = (ov_event_loop *)&in;
    strcpy(in.config.dtls.cert, "cert");
    strcpy(in.config.dtls.key, "key");
    strcpy(in.config.dtls.ca.file, "file");
    strcpy(in.config.dtls.ca.path, "path");
    strcpy(in.config.dtls.srtp.profile, "SRTP_AES128_CM_SHA1_80");
    in.config.dtls.reconnect_interval_usec = 1;
    in.config.dtls.dtls.keys.quantity = 2;
    in.config.dtls.dtls.keys.length = 3;
    in.config.dtls.dtls.keys.lifetime_usec = 4;
    in.config.limits.transaction_lifetime_usecs = 5;
    in.config.timeouts.stun.connectivity_pace_usecs = 6;
    in.config.timeouts.stun.session_timeout_usecs = 7;
    in.config.timeouts.stun.keepalive_usecs = 8;

    out = ov_ice_config_from_generic(in);
    testrun(out.loop == (ov_event_loop *)&in);
    testrun(0 == strcmp("cert", out.dtls.cert));
    testrun(0 == strcmp("key", out.dtls.key));
    testrun(0 == strcmp("file", out.dtls.ca.file));
    testrun(0 == strcmp("path", out.dtls.ca.path));
    testrun(0 == strcmp("SRTP_AES128_CM_SHA1_80", out.dtls.srtp.profile));
    testrun(1 == out.dtls.reconnect_interval_usec);
    testrun(2 == out.dtls.dtls.keys.quantity);
    testrun(3 == out.dtls.dtls.keys.length);
    testrun(4 == out.dtls.dtls.keys.lifetime_usec);
    testrun(5 == out.limits.transaction_lifetime_usecs);
    testrun(6 == out.limits.stun.connectivity_pace_usecs);
    testrun(7 == out.limits.stun.session_timeout_usecs);
    testrun(8 == out.limits.stun.keepalive_usecs);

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
    testrun_test(test_ov_ice_config_from_generic);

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
