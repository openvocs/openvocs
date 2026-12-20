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
        @file           ov_ice_core_dtls_config_test.c
        @author         Markus

        @date           2024-09-11


        ------------------------------------------------------------------------
*/
#include "ov_ice_dtls_config.c"
#include <ov_test/testrun.h>

int test_ov_ice_dtls_config_init(void) {

    testrun(!ov_ice_dtls_config_init(NULL));

    ov_ice_dtls_config config = {0};
    testrun(!ov_ice_dtls_config_init(&config));

    strcpy(config.cert, OV_TEST_CERT);
    testrun(!ov_ice_dtls_config_init(&config));

    strcpy(config.key, OV_TEST_CERT_KEY);
    testrun(ov_ice_dtls_config_init(&config));

    testrun(0 == strcmp(OV_ICE_DTLS_SRTP_PROFILES, config.srtp.profile));
    testrun(OV_ICE_DTLS_RECONNECT_INTERVAL_USEC ==
            config.reconnect_interval_usec);
    testrun(OV_ICE_DTLS_KEY_LIFETIME_USEC == config.dtls.keys.lifetime_usec);
    testrun(OV_ICE_DTLS_KEY_QUANTITY == config.dtls.keys.quantity);
    testrun(OV_ICE_DTLS_KEY_LENGTH == config.dtls.keys.length);

    // what is set stays
    config.dtls.keys.quantity = 3;
    config.reconnect_interval_usec = 7;
    strcpy(config.srtp.profile, "SRTP_AES128_CM_SHA1_80");
    testrun(ov_ice_dtls_config_init(&config));
    testrun(3 == config.dtls.keys.quantity);
    testrun(7 == config.reconnect_interval_usec);
    testrun(0 == strcmp("SRTP_AES128_CM_SHA1_80", config.srtp.profile));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_dtls_config_from_value(void) {

    ov_ice_dtls_config config = ov_ice_dtls_config_from_value(NULL);
    testrun(0 == config.cert[0]);

    ov_value *conf = ov_value_object();
    config = ov_ice_dtls_config_from_value(conf);
    testrun(0 == config.cert[0]);

    testrun(ov_value_object_set(conf, OV_ICE_SSL_KEY_CERTIFICATE_FILE,
                               ov_value_string(OV_TEST_CERT)));
    config = ov_ice_dtls_config_from_value(conf);
    testrun(0 == config.cert[0]);

    testrun(ov_value_object_set(conf, OV_ICE_SSL_KEY_CERTIFICATE_KEY,
                               ov_value_string(OV_TEST_CERT_KEY)));
    config = ov_ice_dtls_config_from_value(conf);
    testrun(0 == strcmp(OV_TEST_CERT, config.cert));
    testrun(0 == strcmp(OV_TEST_CERT_KEY, config.key));
    testrun(0 == strcmp(OV_ICE_DTLS_SRTP_PROFILES, config.srtp.profile));
    testrun(0 == config.dtls.keys.quantity);

    /* The numbers of the key renewal: what is no count is the default */

    ov_value *dtls = ov_value_object();
    testrun(ov_value_object_set(conf, OV_ICE_SSL_KEY_DTLS, dtls));
    testrun(ov_value_object_set(dtls, OV_ICE_SSL_KEY_DTLS_KEY_QUANTITY,
                               ov_value_number(5)));
    testrun(ov_value_object_set(dtls, OV_ICE_SSL_KEY_DTLS_KEY_LENGTH,
                               ov_value_number(16)));
    testrun(ov_value_object_set(dtls, OV_ICE_SSL_KEY_DTLS_KEY_LIFETIME_USEC,
                               ov_value_number(1000000)));

    config = ov_ice_dtls_config_from_value(conf);
    testrun(5 == config.dtls.keys.quantity);
    testrun(16 == config.dtls.keys.length);
    testrun(1000000 == config.dtls.keys.lifetime_usec);

    testrun(ov_value_object_set(dtls, OV_ICE_SSL_KEY_DTLS_KEY_QUANTITY,
                               ov_value_number(-5)));
    testrun(ov_value_object_set(dtls, OV_ICE_SSL_KEY_DTLS_KEY_LENGTH,
                               ov_value_number(1e300)));
    testrun(ov_value_object_set(dtls, OV_ICE_SSL_KEY_DTLS_KEY_LIFETIME_USEC,
                               ov_value_string("often")));

    config = ov_ice_dtls_config_from_value(conf);
    testrun(0 == strcmp(OV_TEST_CERT, config.cert));
    testrun(0 == config.dtls.keys.quantity);
    testrun(0 == config.dtls.keys.length);
    testrun(0 == config.dtls.keys.lifetime_usec);

    // defaults for them
    testrun(ov_ice_dtls_config_init(&config));
    testrun(OV_ICE_DTLS_KEY_QUANTITY == config.dtls.keys.quantity);

    /* Files which are not there */

    testrun(ov_value_object_set(conf, OV_ICE_SSL_KEY_CERTIFICATE_KEY,
                               ov_value_string("/nowhere/at/all.key")));
    config = ov_ice_dtls_config_from_value(conf);
    testrun(0 == config.cert[0]);
    testrun(0 == config.key[0]);

    testrun(ov_value_object_set(conf, OV_ICE_SSL_KEY_CERTIFICATE_KEY,
                               ov_value_string(OV_TEST_CERT_KEY)));
    testrun(ov_value_object_set(conf, OV_ICE_SSL_KEY_CA_FILE,
                               ov_value_string("/nowhere/at/all.ca")));
    config = ov_ice_dtls_config_from_value(conf);
    testrun(0 == config.cert[0]);

    testrun(ov_value_object_set(conf, OV_ICE_SSL_KEY_CA_FILE,
                               ov_value_string(OV_TEST_CERT)));

    // a file is no path
    testrun(ov_value_object_set(conf, OV_ICE_SSL_KEY_CA_PATH,
                               ov_value_string(OV_TEST_CERT)));
    config = ov_ice_dtls_config_from_value(conf);
    testrun(0 == config.cert[0]);

    testrun(ov_value_object_del(conf, OV_ICE_SSL_KEY_CA_PATH));
    config = ov_ice_dtls_config_from_value(conf);
    testrun(0 == strcmp(OV_TEST_CERT, config.ca.file));

    /* A profile list which does not fit */

    char *big = calloc(1, 3000);
    testrun(big);
    memset(big, 'A', 2999);

    testrun(ov_value_object_set(conf, OV_ICE_SSL_KEY_DTLS_STRP,
                               ov_value_string(big)));
    config = ov_ice_dtls_config_from_value(conf);
    testrun(0 == config.cert[0]);
    free(big);

    // below "ssl" as well
    testrun(ov_value_object_del(conf, OV_ICE_SSL_KEY_DTLS_STRP));

    ov_value *outer = ov_value_object();
    testrun(ov_value_object_set(outer, OV_ICE_SSL_KEY, conf));
    config = ov_ice_dtls_config_from_value(outer);
    testrun(0 == strcmp(OV_TEST_CERT, config.cert));

    outer = ov_value_free(outer);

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
    testrun_test(test_ov_ice_dtls_config_init);
    testrun_test(test_ov_ice_dtls_config_from_value);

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
