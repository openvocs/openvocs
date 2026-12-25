/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_interconnect_msg_test.c
        @author         Töpfer, Markus

        @date           2026-01-15


        ------------------------------------------------------------------------
*/
#include "ov_interconnect_msg.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_interconnect_msg_register(void) {

    testrun(!ov_interconnect_msg_register(NULL, NULL));
    testrun(!ov_interconnect_msg_register("name", NULL));
    testrun(!ov_interconnect_msg_register(NULL, "pass"));

    ov_value *msg = ov_interconnect_msg_register("name", "pass");
    testrun(msg);

    testrun(ov_value_api_event_is(msg, "register"));
    testrun(0 == strcmp("name", ov_value_get_string(
                                    ov_value_pointer_get(msg, "/parameter/name"))));
    testrun(0 == strcmp("pass", ov_value_get_string(ov_value_pointer_get(
                                    msg, "/parameter/password"))));

    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_interconnect_msg_connect_media(void) {

    testrun(!ov_interconnect_msg_connect_media(NULL, "codec", "host", 1, "f"));
    testrun(!ov_interconnect_msg_connect_media("name", NULL, "host", 1, "f"));
    testrun(!ov_interconnect_msg_connect_media("name", "codec", NULL, 1, "f"));
    testrun(!ov_interconnect_msg_connect_media("name", "codec", "host", 0, "f"));

    // no port
    testrun(
        !ov_interconnect_msg_connect_media("name", "codec", "host", 65536, "f"));

    ov_value *msg = ov_interconnect_msg_connect_media(
        "name", "codec", "host", 65535, "sha-256 AB:CD");
    testrun(msg);

    testrun(ov_value_api_event_is(msg, "connect_media"));
    testrun(0 == strcmp("name", ov_value_get_string(
                                    ov_value_pointer_get(msg, "/parameter/name"))));
    testrun(0 == strcmp("codec", ov_value_get_string(
                                     ov_value_pointer_get(msg, "/parameter/codec"))));
    testrun(0 == strcmp("host", ov_value_get_string(
                                    ov_value_pointer_get(msg, "/parameter/host"))));
    testrun(65535 ==
            ov_value_get_number(ov_value_pointer_get(msg, "/parameter/port")));
    testrun(0 == strcmp("sha-256 AB:CD",
                        ov_value_get_string(
                            ov_value_pointer_get(msg, "/parameter/fingerprint"))));

    msg = ov_value_free(msg);

    // without fingerprint (instances without encryption)

    msg = ov_interconnect_msg_connect_media("name", "codec", "host", 1, NULL);
    testrun(msg);
    testrun(1 == ov_value_get_number(ov_value_pointer_get(msg, "/parameter/port")));
    testrun(!ov_value_pointer_get(msg, "/parameter/fingerprint"));

    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_interconnect_msg_connect_loops(void) {

    ov_value *msg = ov_interconnect_msg_connect_loops();
    testrun(msg);
    testrun(ov_value_api_event_is(msg, "connect_loops"));

    msg = ov_value_free(msg);

    return testrun_log_success();
}

int test_ov_interconnect_msg_keepalive_key(void) {

    uint8_t part[32] = {0};
    uint8_t read[32] = {0};

    for (size_t i = 0; i < sizeof(part); i++)
        part[i] = (uint8_t)(0xf0 + i);

    ov_value *object = ov_value_object();
    testrun(object);

    testrun(!ov_interconnect_msg_set_keepalive_key(NULL, part, sizeof(part)));
    testrun(!ov_interconnect_msg_set_keepalive_key(object, NULL, sizeof(part)));
    testrun(!ov_interconnect_msg_set_keepalive_key(object, part, 0));
    testrun(!ov_interconnect_msg_set_keepalive_key(object, part, 65));
    testrun(!ov_interconnect_msg_get_keepalive_key(object, read, sizeof(read)));

    testrun(ov_interconnect_msg_set_keepalive_key(object, part, sizeof(part)));

    const char *hex = ov_value_get_string(
        ov_value_object_get(object, OV_INTERCONNECT_MSG_KEEPALIVE_KEY));
    testrun(hex);
    testrun(64 == strlen(hex));
    testrun(0 == strncmp(hex, "f0f1f2f3", 8));

    testrun(!ov_interconnect_msg_get_keepalive_key(NULL, read, sizeof(read)));
    testrun(!ov_interconnect_msg_get_keepalive_key(object, NULL, sizeof(read)));
    testrun(!ov_interconnect_msg_get_keepalive_key(object, read, 0));

    // the size is the one expected, nothing else
    testrun(!ov_interconnect_msg_get_keepalive_key(object, read, 31));
    testrun(!ov_interconnect_msg_get_keepalive_key(object, read, 16));

    testrun(ov_interconnect_msg_get_keepalive_key(object, read, sizeof(read)));
    testrun(0 == memcmp(part, read, sizeof(part)));

    // upper case is read, anything but hex digits is not
    char text[65] = {0};
    memset(text, 'A', 64);
    testrun(ov_value_object_set(object, OV_INTERCONNECT_MSG_KEEPALIVE_KEY,
                                ov_value_string(text)));
    testrun(ov_interconnect_msg_get_keepalive_key(object, read, sizeof(read)));
    testrun(0xaa == read[0]);
    testrun(0xaa == read[31]);

    text[63] = 'g';
    testrun(ov_value_object_set(object, OV_INTERCONNECT_MSG_KEEPALIVE_KEY,
                                ov_value_string(text)));
    testrun(!ov_interconnect_msg_get_keepalive_key(object, read, sizeof(read)));
    testrun(0 == read[0]);

    // no string
    testrun(ov_value_object_set(object, OV_INTERCONNECT_MSG_KEEPALIVE_KEY,
                                ov_value_number(1)));
    testrun(!ov_interconnect_msg_get_keepalive_key(object, read, sizeof(read)));

    object = ov_value_free(object);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_interconnect_msg_capabilities(void) {

    testrun(!ov_interconnect_msg_set_capabilities(NULL));
    testrun(1 == ov_interconnect_msg_get_version(NULL));
    testrun(!ov_interconnect_msg_has_capability(NULL, "signed_keepalive"));

    // a remote of version 1 tells nothing
    ov_value *object = ov_value_object();
    testrun(1 == ov_interconnect_msg_get_version(object));
    testrun(!ov_interconnect_msg_has_capability(object, "signed_keepalive"));

    testrun(ov_interconnect_msg_set_capabilities(object));
    testrun(2 == ov_interconnect_msg_get_version(object));
    testrun(ov_interconnect_msg_has_capability(object, "signed_keepalive"));
    testrun(!ov_interconnect_msg_has_capability(object, "signed"));
    testrun(!ov_interconnect_msg_has_capability(object, NULL));

    // whatever the remote sends
    const char *version[] = {"0", "-1", "1.5", "1e300", "\"2\"", "[]", "null"};

    for (size_t i = 0; i < sizeof(version) / sizeof(version[0]); i++) {

        char text[128] = {0};
        snprintf(text, sizeof(text),
                 "{\"version\":%s,\"capabilities\":[1,{},\"x\"]}", version[i]);
        ov_value *other = ov_value_json_decode(text);
        testrun(other);
        testrun(1 == ov_interconnect_msg_get_version(other));
        testrun(!ov_interconnect_msg_has_capability(other, "signed_keepalive"));
        testrun(ov_interconnect_msg_has_capability(other, "x"));
        other = ov_value_free(other);
    }

    ov_value *next = ov_value_json_decode("{\"version\":7,\"capabilities\":{}}");
    testrun(7 == ov_interconnect_msg_get_version(next));
    testrun(!ov_interconnect_msg_has_capability(next, "x"));
    next = ov_value_free(next);

    object = ov_value_free(object);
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
    testrun_test(test_ov_interconnect_msg_register);
    testrun_test(test_ov_interconnect_msg_connect_media);
    testrun_test(test_ov_interconnect_msg_connect_loops);
    testrun_test(test_ov_interconnect_msg_keepalive_key);
    testrun_test(test_ov_interconnect_msg_capabilities);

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
