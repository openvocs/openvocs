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
        @file           ov_ice_proxy_generic_dtls_config_test.c
        @author         Markus

        @date           2024-07-26


        ------------------------------------------------------------------------
*/
#include "ov_ice_proxy_generic_dtls_config.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

static ov_value *json(const char *str) {

    return ov_value_json_decode(str);
}

/*----------------------------------------------------------------------------*/

static ov_ice_proxy_generic_dtls_config config_of(const char *str) {

    ov_value *v = json(str);
    ov_ice_proxy_generic_dtls_config c =
        ov_ice_proxy_generic_dtls_config_from_value(v);
    v = ov_value_free(v);
    return c;
}

#define CERT "\"certificate\":\"" OV_TEST_CERT "\""
#define KEY "\"key\":\"" OV_TEST_CERT_KEY "\""

/*----------------------------------------------------------------------------*/

static bool is_empty(const ov_ice_proxy_generic_dtls_config *c) {

    ov_ice_proxy_generic_dtls_config empty = {0};
    return 0 == memcmp(c, &empty, sizeof(empty));
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_generic_dtls_config_from_value(void) {

    ov_ice_proxy_generic_dtls_config c =
        ov_ice_proxy_generic_dtls_config_from_value(NULL);
    testrun(is_empty(&c));

    // no cert or no key
    c = config_of("{}");
    testrun(is_empty(&c));
    c = config_of("{" CERT "}");
    testrun(is_empty(&c));
    c = config_of("{" KEY "}");
    testrun(is_empty(&c));

    // cert or key not readable
    c = config_of("{\"certificate\":\"/nonexistent/cert.pem\"," KEY "}");
    testrun(is_empty(&c));
    c = config_of("{" CERT ",\"key\":\"/nonexistent/key.pem\"}");
    testrun(is_empty(&c));

    // minimal: the default SRTP profiles
    c = config_of("{" CERT "," KEY "}");
    testrun(0 == strcmp(c.cert, OV_TEST_CERT));
    testrun(0 == strcmp(c.key, OV_TEST_CERT_KEY));
    testrun(0 == c.ca.file[0]);
    testrun(0 == c.ca.path[0]);
    testrun(0 ==
            strcmp(c.srtp.profile, ov_ice_proxy_generic_dtls_SRTP_PROFILES));
    testrun(0 == c.dtls.keys.quantity);

    // below "ssl"
    c = config_of("{\"ssl\":{" CERT "," KEY ","
                  "\"srtp\":\"SRTP_AES128_CM_SHA1_80\","
                  "\"dtls\":{\"quantity\":3,\"length\":17,"
                  "\"lifetime usec\":123456}}}");
    testrun(0 == strcmp(c.cert, OV_TEST_CERT));
    testrun(0 == strcmp(c.srtp.profile, "SRTP_AES128_CM_SHA1_80"));
    testrun(3 == c.dtls.keys.quantity);
    testrun(17 == c.dtls.keys.length);
    testrun(123456 == c.dtls.keys.lifetime_usec);

    // invalid numbers of the dtls keys are 0
    c = config_of("{" CERT "," KEY ","
                  "\"dtls\":{\"quantity\":-1,\"length\":\"17\","
                  "\"lifetime usec\":1e300}}");
    testrun(0 == strcmp(c.cert, OV_TEST_CERT));
    testrun(0 == c.dtls.keys.quantity);
    testrun(0 == c.dtls.keys.length);
    testrun(0 == c.dtls.keys.lifetime_usec);

    // CA file must be readable
    c = config_of("{" CERT "," KEY ",\"CA file\":\"/nonexistent/ca.pem\"}");
    testrun(is_empty(&c));

    c = config_of("{" CERT "," KEY ",\"CA file\":\"" OV_TEST_CERT "\"}");
    testrun(0 == strcmp(c.ca.file, OV_TEST_CERT));

    // CA path must be a directory
    c = config_of("{" CERT "," KEY ",\"CA path\":\"" OV_TEST_CERT "\"}");
    testrun(is_empty(&c));

    c = config_of("{" CERT "," KEY ",\"CA path\":\"/nonexistent/path\"}");
    testrun(is_empty(&c));

    c = config_of("{" CERT "," KEY ",\"CA path\":\"/tmp\"}");
    testrun(0 == strcmp(c.ca.path, "/tmp"));

    // SRTP profiles longer than the buffer are refused, not cut
    char profile[OV_ICE_PROXY_SRTP_PROFILE_MAX + 1] = {0};
    char buffer[OV_ICE_PROXY_SRTP_PROFILE_MAX + 1000] = {0};

    memset(profile, 'A', OV_ICE_PROXY_SRTP_PROFILE_MAX);
    snprintf(buffer, sizeof(buffer), "{" CERT "," KEY ",\"srtp\":\"%s\"}",
             profile);
    c = config_of(buffer);
    testrun(is_empty(&c));

    profile[OV_ICE_PROXY_SRTP_PROFILE_MAX - 1] = 0;
    snprintf(buffer, sizeof(buffer), "{" CERT "," KEY ",\"srtp\":\"%s\"}",
             profile);
    c = config_of(buffer);
    testrun(OV_ICE_PROXY_SRTP_PROFILE_MAX - 1 == strlen(c.srtp.profile));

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
    testrun_test(test_ov_ice_proxy_generic_dtls_config_from_value);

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
