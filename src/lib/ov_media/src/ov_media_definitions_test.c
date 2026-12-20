/***
        ------------------------------------------------------------------------

        Copyright (c) 2021 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_media_definitions_test.c
        @author         author
        @date           2021-06-10


        ------------------------------------------------------------------------
*/
#include "ov_media_definitions.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_media_type_from_string(void) {

    testrun(OV_MEDIA_ERROR == ov_media_type_from_string(NULL));
    testrun(OV_MEDIA_ERROR == ov_media_type_from_string(""));
    testrun(OV_MEDIA_ERROR == ov_media_type_from_string("unknown"));
    testrun(OV_MEDIA_ERROR == ov_media_type_from_string("REQUEST"));
    testrun(OV_MEDIA_ERROR == ov_media_type_from_string("offer "));

    testrun(OV_MEDIA_REQUEST ==
            ov_media_type_from_string(OV_MEDIA_KEY_REQUEST));
    testrun(OV_MEDIA_OFFER == ov_media_type_from_string(OV_MEDIA_KEY_OFFER));
    testrun(OV_MEDIA_ANSWER == ov_media_type_from_string(OV_MEDIA_KEY_ANSWER));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_media_type_to_string(void) {

    testrun(NULL == ov_media_type_to_string(OV_MEDIA_ERROR));
    testrun(NULL == ov_media_type_to_string((ov_media_type)99));

    const char *s = ov_media_type_to_string(OV_MEDIA_REQUEST);
    testrun(s && (0 == strcmp(s, OV_MEDIA_KEY_REQUEST)));
    testrun(OV_MEDIA_REQUEST == ov_media_type_from_string(s));

    s = ov_media_type_to_string(OV_MEDIA_OFFER);
    testrun(s && (0 == strcmp(s, OV_MEDIA_KEY_OFFER)));
    testrun(OV_MEDIA_OFFER == ov_media_type_from_string(s));

    s = ov_media_type_to_string(OV_MEDIA_ANSWER);
    testrun(s && (0 == strcmp(s, OV_MEDIA_KEY_ANSWER)));
    testrun(OV_MEDIA_ANSWER == ov_media_type_from_string(s));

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
    testrun_test(test_ov_media_type_from_string);
    testrun_test(test_ov_media_type_to_string);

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
