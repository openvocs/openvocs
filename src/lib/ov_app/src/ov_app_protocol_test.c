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
*//**
        @file           ov_app_protocol_test.c
        @author         Markus Töpfer
        @date           2026-12-22

        ------------------------------------------------------------------------
*/
#include "ov_app_protocol.c"
#include <ov_test/testrun.h>

int test_ov_app_protocol(void) {

    ov_value *msg = ov_value_json_decode("{\"parameter\":{\"a\":1}}");
    ov_value *par = ov_value_object_get(msg, "parameter");

    testrun(OV_APP_PROTOCOL_NONE == ov_app_protocol_check(NULL, NULL, 1));
    testrun(OV_APP_PROTOCOL_NONE == ov_app_protocol_check(msg, "x", 1));
    testrun(!ov_app_protocol_set(NULL));
    testrun(ov_app_protocol_set(par));
    testrun(0 == strcmp("1.0", ov_value_get_string(ov_value_object_get(
                                   par, "protocol_version"))));
    testrun(OV_APP_PROTOCOL_SAME == ov_app_protocol_check(msg, "x", 1));

    const struct {
        const char *text;
        ov_app_protocol_result result;
    } expect[] = {{"1.1", OV_APP_PROTOCOL_MINOR_DIFFERS},
                  {"1.99999", OV_APP_PROTOCOL_MINOR_DIFFERS},
                  {"2.0", OV_APP_PROTOCOL_MAJOR_DIFFERS},
                  {"0.0", OV_APP_PROTOCOL_MAJOR_DIFFERS},
                  {"1", OV_APP_PROTOCOL_NONE},
                  {"1.", OV_APP_PROTOCOL_NONE},
                  {".1", OV_APP_PROTOCOL_NONE},
                  {"1.0.0", OV_APP_PROTOCOL_NONE},
                  {"1.0 ", OV_APP_PROTOCOL_NONE},
                  {"-1.0", OV_APP_PROTOCOL_NONE},
                  {"100000.0", OV_APP_PROTOCOL_NONE}};

    for (size_t i = 0; i < sizeof(expect) / sizeof(expect[0]); i++) {
        testrun(ov_value_object_set(par, OV_APP_PROTOCOL_KEY,
                                    ov_value_string(expect[i].text)));
        testrun(expect[i].result == ov_app_protocol_check(msg, NULL, 1));
    }

    testrun(ov_value_object_set(par, OV_APP_PROTOCOL_KEY, ov_value_number(1)));
    testrun(OV_APP_PROTOCOL_NONE == ov_app_protocol_check(msg, NULL, 1));

    ov_value_free(msg);
    return testrun_log_success();
}

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_app_protocol);

    return testrun_counter;
}

testrun_run(all_tests);
