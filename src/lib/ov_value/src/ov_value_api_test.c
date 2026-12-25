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
        @file           ov_value_api_test.c
        @author         Markus Töpfer

        @date           2021-02-04


        ------------------------------------------------------------------------
*/
#include "ov_value_api.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

/*----------------------------------------------------------------------------*/

int check_no_leaks(void) {

    /* ov_value_api_add_error created some object it never used nor freed,
     * ov_value_api_set_current_timestamp did not free the timestamp string
     * (both seen with LeakSanitizer only) */

    ov_value *msg = ov_value_object();
    testrun(msg);

    testrun(ov_value_api_add_error(msg, 4711, "some error"));
    testrun(4711 == ov_value_api_get_error_code(msg));
    testrun(0 == strcmp("some error", ov_value_api_get_error_desc(msg)));

    testrun(!ov_value_api_add_error(NULL, 4711, "some error"));

    ov_value *non_obj = ov_value_string("not an object");
    testrun(!ov_value_api_add_error(non_obj, 4711, "some error"));
    non_obj = ov_value_free(non_obj);

    // error codes which are no uint64_t: an error all the same
    const double invalid[] = {-1, 1e30, -1e30, 18446744073709551616.0};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        testrun(ov_value_object_set(ov_value_api_get_error(msg),
                                   OV_VALUE_API_KEY_CODE,
                                   ov_value_number(invalid[i])));
        testrun(OV_ERROR_CODE_PROCESSING_ERROR ==
                ov_value_api_get_error_code(msg));
    }

    testrun(0 == ov_value_api_get_error_code(NULL));

    static const struct {
        const char *json;
        uint64_t code;
    } errors[] = {
        // no error
        {"{}", 0},
        {"{\"error\":null}", 0},
        {"{\"error\":false}", 0},
        {"{\"error\":\"\"}", 0},
        {"{\"error\":{}}", 0},
        {"{\"error\":[]}", 0},
        {"{\"error\":{\"code\":0,\"description\":\"\"}}", 0},
        // one with a code
        {"{\"error\":{\"code\":5000}}", 5000},
        // one without
        {"{\"error\":{\"description\":\"failed\"}}", 1000},
        {"{\"error\":{\"code\":\"5000\"}}", 1000},
        {"{\"error\":{\"code\":null}}", 1000},
        {"{\"error\":{\"code\":-1}}", 1000},
        {"{\"error\":\"failed\"}", 1000},
        {"{\"error\":true}", 1000},
        {"{\"error\":[1]}", 1000},
    };

    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {

        ov_value *got = ov_value_json_decode(errors[i].json);
        testrun(got);
        testrun(errors[i].code == ov_value_api_get_error_code(got));

        uint64_t code = 1;
        const char *desc = NULL;
        testrun(ov_value_api_get_error_parameter(got, &code, &desc));
        testrun(errors[i].code == code);
        got = ov_value_free(got);
    }

    testrun(ov_value_api_set_current_timestamp(msg));
    testrun(ov_value_get_string(
        ov_value_object_get(msg, OV_VALUE_API_KEY_TIMESTAMP)));

    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

int check_getter_and_setter(void) {

    ov_value *msg = ov_value_object();
    testrun(msg);

    // nothing set
    testrun(NULL == ov_value_api_get_event(msg));
    testrun(NULL == ov_value_api_get_uuid(msg));
    testrun(NULL == ov_value_api_get_type(msg));
    testrun(NULL == ov_value_api_get_channel(msg));
    testrun(0 == ov_value_api_get_version(msg));
    testrun(NULL == ov_value_api_get_error(msg));
    testrun(NULL == ov_value_api_get_request(msg));
    testrun(NULL == ov_value_api_get_response(msg));
    testrun(NULL == ov_value_api_get_parameter(msg));
    testrun(NULL == ov_value_api_get_error_desc(msg));
    testrun(NULL == ov_value_api_get_path(msg));
    testrun(!ov_value_api_event_is(msg, "event"));
    testrun(!ov_value_api_event_is(NULL, "event"));

    testrun(ov_value_api_set_event(msg, "name"));
    testrun(ov_value_api_set_type(msg, "unicast"));
    testrun(ov_value_api_set_uuid(msg, "1-2-3"));
    testrun(ov_value_api_set_channel(msg, "left"));
    testrun(ov_value_api_set_version(msg, 2.5));

    testrun(0 == strcmp("name", ov_value_api_get_event(msg)));
    testrun(0 == strcmp("unicast", ov_value_api_get_type(msg)));
    testrun(0 == strcmp("1-2-3", ov_value_api_get_uuid(msg)));
    testrun(0 == strcmp("left", ov_value_api_get_channel(msg)));
    testrun(2.5 == ov_value_api_get_version(msg));
    testrun(5 == ov_value_object_count(msg));

    testrun(ov_value_api_event_is(msg, "name"));
    testrun(!ov_value_api_event_is(msg, "Name"));
    testrun(!ov_value_api_event_is(msg, "nam"));
    testrun(!ov_value_api_event_is(msg, "names"));
    testrun(!ov_value_api_event_is(msg, NULL));

    // set again: replaced
    testrun(ov_value_api_set_event(msg, "other"));
    testrun(ov_value_api_event_is(msg, "other"));
    testrun(5 == ov_value_object_count(msg));

    ov_value *par = ov_value_api_set_parameter(msg);
    testrun(par);
    testrun(ov_value_is_object(par));
    testrun(par == ov_value_api_get_parameter(msg));
    testrun(0 == ov_value_object_count(par));
    testrun(6 == ov_value_object_count(msg));

    // nothing to set without message, or at something which is no object
    ov_value *string = ov_value_string("string");
    testrun(!ov_value_api_set_event(NULL, "name"));
    testrun(!ov_value_api_set_type(NULL, "name"));
    testrun(!ov_value_api_set_uuid(NULL, "name"));
    testrun(!ov_value_api_set_channel(NULL, "name"));
    testrun(!ov_value_api_set_version(NULL, 1));
    testrun(NULL == ov_value_api_set_parameter(NULL));
    testrun(!ov_value_api_set_current_timestamp(NULL));
    testrun(!ov_value_api_set_event(string, "name"));
    testrun(!ov_value_api_set_type(string, "name"));
    testrun(!ov_value_api_set_uuid(string, "name"));
    testrun(!ov_value_api_set_channel(string, "name"));
    testrun(!ov_value_api_set_version(string, 1));
    testrun(NULL == ov_value_api_set_parameter(string));
    testrun(!ov_value_api_set_current_timestamp(string));
    testrun(!ov_value_api_add_error(string, 1, "error"));
    testrun(0 == strcmp("string", ov_value_get_string(string)));
    string = ov_value_free(string);

    // no string to set: an empty one
    testrun(ov_value_api_set_event(msg, NULL));
    testrun(ov_value_api_event_is(msg, ""));
    testrun(!ov_value_api_event_is(msg, "other"));

    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_messages(void) {

    testrun(NULL == ov_value_api_message_create(NULL, NULL, 0));
    testrun(NULL == ov_value_api_message_create(NULL, "id", 1));

    // with id and version
    ov_value *msg = ov_value_api_message_create("name", "my-id", 3);
    testrun(msg);
    testrun(3 == ov_value_object_count(msg));
    testrun(ov_value_api_event_is(msg, "name"));
    testrun(0 == strcmp("my-id", ov_value_api_get_uuid(msg)));
    testrun(3 == ov_value_api_get_version(msg));
    msg = ov_value_free(msg);

    // without: some new uuid, no version
    msg = ov_value_api_message_create("name", NULL, 0);
    testrun(msg);
    testrun(2 == ov_value_object_count(msg));
    const char *uuid = ov_value_api_get_uuid(msg);
    testrun(uuid);
    testrun(36 == strlen(uuid));

    ov_value *second = ov_value_api_message_create("name", NULL, 0);
    testrun(second);
    testrun(0 != strcmp(uuid, ov_value_api_get_uuid(second)));
    second = ov_value_free(second);

    /* The response of a request: event, uuid, version and client of the
     * request, the request itself and an empty response */

    testrun(NULL == ov_value_api_create_success_response(NULL));

    ov_value *no_event = ov_value_object();
    testrun(ov_value_api_set_uuid(no_event, "1"));
    testrun(NULL == ov_value_api_create_success_response(no_event));
    testrun(NULL == ov_value_api_create_error_response(no_event, 1, "error"));
    no_event = ov_value_free(no_event);

    ov_value *par = ov_value_api_set_parameter(msg);
    testrun(ov_value_object_set(par, "key", ov_value_string("value")));

    ov_value *res = ov_value_api_create_success_response(msg);
    testrun(res);
    testrun(4 == ov_value_object_count(res));
    testrun(ov_value_api_event_is(res, "name"));
    testrun(0 == strcmp(uuid, ov_value_api_get_uuid(res)));
    testrun(0 == ov_value_api_get_version(res));
    testrun(NULL == ov_value_api_get_error(res));
    testrun(ov_value_is_object(ov_value_api_get_response(res)));
    testrun(0 == ov_value_object_count(ov_value_api_get_response(res)));

    // a copy of the request
    const ov_value *request = ov_value_api_get_request(res);
    testrun(request);
    testrun(request != msg);
    testrun(ov_value_api_event_is(request, "name"));
    testrun(0 == strcmp("value", ov_value_get_string(ov_value_pointer_get(
                                     request, "/parameter/key"))));
    res = ov_value_free(res);

    testrun(ov_value_api_set_version(msg, 7));
    testrun(ov_value_object_set(msg, OV_VALUE_API_KEY_CLIENT,
                                ov_value_string("my client")));

    res = ov_value_api_create_success_response(msg);
    testrun(res);
    testrun(6 == ov_value_object_count(res));
    testrun(7 == ov_value_api_get_version(res));
    testrun(0 == strcmp("my client",
                        ov_value_get_string(ov_value_object_get(
                            res, OV_VALUE_API_KEY_CLIENT))));
    res = ov_value_free(res);

    /* The error response: the same with error code and description */

    res = ov_value_api_create_error_response(msg, 4711, "some error");
    testrun(res);
    testrun(7 == ov_value_object_count(res));
    testrun(ov_value_api_event_is(res, "name"));
    testrun(0 == strcmp(uuid, ov_value_api_get_uuid(res)));
    testrun(ov_value_api_get_request(res));
    testrun(ov_value_api_get_response(res));
    testrun(4711 == ov_value_api_get_error_code(res));
    testrun(0 == strcmp("some error", ov_value_api_get_error_desc(res)));

    uint64_t code = 0;
    const char *desc = NULL;
    testrun(ov_value_api_get_error_parameter(res, &code, &desc));
    testrun(4711 == code);
    testrun(0 == strcmp("some error", desc));

    testrun(!ov_value_api_get_error_parameter(NULL, &code, &desc));
    testrun(!ov_value_api_get_error_parameter(res, NULL, &desc));
    testrun(!ov_value_api_get_error_parameter(res, &code, NULL));

    // codes which are no code: an error all the same
    const double invalid[] = {-1, 1e30, -1e30, 18446744073709551616.0};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        testrun(ov_value_object_set(ov_value_api_get_error(res),
                                    OV_VALUE_API_KEY_CODE,
                                    ov_value_number(invalid[i])));
        code = 5;
        desc = NULL;
        testrun(ov_value_api_get_error_parameter(res, &code, &desc));
        testrun(OV_ERROR_CODE_PROCESSING_ERROR == code);
        testrun(0 == strcmp("some error", desc));
    }

    // an error without code and description
    testrun(ov_value_object_set(res, OV_VALUE_API_KEY_ERROR,
                                ov_value_object()));
    code = 5;
    desc = "x";
    testrun(ov_value_api_get_error_parameter(res, &code, &desc));
    testrun(0 == code);
    testrun(NULL == desc);
    res = ov_value_free(res);

    // no error at all
    code = 5;
    desc = "x";
    testrun(ov_value_api_get_error_parameter(msg, &code, &desc));
    testrun(0 == code);
    testrun(NULL == desc);

    // an error response without description has an empty one
    res = ov_value_api_create_error_response(msg, 4711, NULL);
    testrun(res);
    testrun(4711 == ov_value_api_get_error_code(res));
    testrun(0 == strcmp("", ov_value_api_get_error_desc(res)));
    res = ov_value_free(res);

    /* Without request: the error only */

    res = ov_value_api_create_error_response(NULL, 12, "no request");
    testrun(res);
    testrun(1 == ov_value_object_count(res));
    testrun(12 == ov_value_api_get_error_code(res));
    testrun(0 == strcmp("no request", ov_value_api_get_error_desc(res)));
    res = ov_value_free(res);

    res = ov_value_api_create_error(13, "plain error");
    testrun(res);
    testrun(1 == ov_value_object_count(res));
    testrun(2 == ov_value_object_count(ov_value_api_get_error(res)));
    testrun(13 == ov_value_api_get_error_code(res));
    testrun(0 == strcmp("plain error", ov_value_api_get_error_desc(res)));
    res = ov_value_free(res);

    res = ov_value_api_create_error(0, NULL);
    testrun(res);
    testrun(0 == ov_value_api_get_error_code(res));
    testrun(0 == strcmp("", ov_value_api_get_error_desc(res)));
    res = ov_value_free(res);

    res = ov_value_api_create_error_code(14, "code only");
    testrun(res);
    testrun(2 == ov_value_object_count(res));
    testrun(14 == ov_value_get_number(
                      ov_value_object_get(res, OV_VALUE_API_KEY_CODE)));
    testrun(0 == strcmp("code only",
                        ov_value_get_string(ov_value_object_get(
                            res, OV_VALUE_API_KEY_DESCRIPTION))));
    res = ov_value_free(res);

    res = ov_value_api_create_error_code(0, NULL);
    testrun(res);
    testrun(2 == ov_value_object_count(res));
    testrun(0 == strcmp("", ov_value_get_string(ov_value_object_get(
                                res, OV_VALUE_API_KEY_DESCRIPTION))));
    res = ov_value_free(res);

    // an error added to some message replaces the one it has
    testrun(ov_value_api_add_error(msg, 1, "first"));
    testrun(ov_value_api_add_error(msg, 2, "second"));
    testrun(2 == ov_value_api_get_error_code(msg));
    testrun(0 == strcmp("second", ov_value_api_get_error_desc(msg)));
    testrun(ov_value_api_add_error(msg, 3, NULL));
    testrun(3 == ov_value_api_get_error_code(msg));
    testrun(0 == strcmp("", ov_value_api_get_error_desc(msg)));

    msg = ov_value_free(msg);

    /* ping, pong, path */

    msg = ov_value_api_create_ping();
    testrun(msg);
    testrun(1 == ov_value_object_count(msg));
    testrun(ov_value_api_event_is(msg, OV_VALUE_API_PING));
    msg = ov_value_free(msg);

    msg = ov_value_api_create_pong();
    testrun(msg);
    testrun(2 == ov_value_object_count(msg));
    testrun(ov_value_api_event_is(msg, OV_VALUE_API_PONG));
    const char *timestamp = ov_value_get_string(
        ov_value_object_get(msg, OV_VALUE_API_KEY_TIMESTAMP));
    testrun(timestamp);
    testrun(19 < strlen(timestamp));
    testrun('T' == timestamp[10]);
    msg = ov_value_free(msg);

    testrun(NULL == ov_value_api_create_path(NULL));
    msg = ov_value_api_create_path("/some/path");
    testrun(msg);
    testrun(1 == ov_value_object_count(msg));
    testrun(0 == strcmp("/some/path", ov_value_api_get_path(msg)));
    testrun(NULL == ov_value_api_get_path(NULL));
    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();
    testrun_test(check_no_leaks);
    testrun_test(check_getter_and_setter);
    testrun_test(check_messages);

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
