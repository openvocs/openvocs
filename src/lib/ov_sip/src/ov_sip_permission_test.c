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
        @file           ov_sip_permission_test.c

        ------------------------------------------------------------------------
*/
#include "ov_sip_permission.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

static ov_sip_permission from_string(const char *string, bool *ok) {

    /* The strings of the permission point into the JSON value, so only
     * the numbers are of use after the value was freed. */

    ov_value *value = ov_value_json_parse(string, strlen(string), ov_value_config_default(), NULL);

    ov_sip_permission permission = {0};
    *ok = false;

    if (!value)
        return permission;

    permission = ov_sip_permission_from_value(value, ok);
    permission.caller = NULL;
    permission.callee = NULL;
    permission.loop = NULL;

    value = ov_value_free(value);

    return permission;
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_permission_to_value(void) {

    ov_sip_permission permission = {.caller = "caller",
                                    .callee = "callee",
                                    .loop = "loop",
                                    .from_epoch = 100,
                                    .until_epoch = 200};

    ov_value *value = ov_sip_permission_to_value(permission);
    testrun(value);

    bool ok = false;
    ov_sip_permission parsed = ov_sip_permission_from_value(value, &ok);
    testrun(ok);
    testrun(0 == strcmp(parsed.caller, "caller"));
    testrun(0 == strcmp(parsed.callee, "callee"));
    testrun(0 == strcmp(parsed.loop, "loop"));
    testrun(100 == parsed.from_epoch);
    testrun(200 == parsed.until_epoch);
    testrun(ov_sip_permission_equals(parsed, permission));

    value = ov_value_free(value);

    /* without limits and without callee */

    permission = (ov_sip_permission){.caller = "caller", .loop = "loop"};

    value = ov_sip_permission_to_value(permission);
    testrun(value);

    parsed = ov_sip_permission_from_value(value, &ok);
    testrun(ok);
    testrun(0 == strcmp(parsed.caller, "caller"));
    testrun(NULL == parsed.callee);
    testrun(0 == parsed.from_epoch);
    testrun(0 == parsed.until_epoch);

    value = ov_value_free(value);

    /* without loop */

    permission = (ov_sip_permission){.caller = "caller"};
    testrun(NULL == ov_sip_permission_to_value(permission));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_permission_from_value(void) {

    bool ok = false;
    ov_sip_permission p = {0};

    /* valid */

    p = from_string("{\"caller\":\"a\",\"loop\":\"l\","
                    "\"valid_from\":1700000000,\"valid_until\":1800000000}",
                    &ok);
    testrun(ok);
    testrun(1700000000 == p.from_epoch);
    testrun(1800000000 == p.until_epoch);

    p = from_string("{\"callee\":\"a\",\"loop\":\"l\"}", &ok);
    testrun(ok);
    testrun(0 == p.from_epoch);
    testrun(0 == p.until_epoch);

    /* absent, null and 0 are "no limit" */

    p = from_string("{\"caller\":\"a\",\"loop\":\"l\",\"valid_from\":0,"
                    "\"valid_until\":null}",
                    &ok);
    testrun(ok);
    testrun(0 == p.from_epoch);
    testrun(0 == p.until_epoch);

    p = from_string("{\"caller\":\"a\",\"loop\":\"l\",\"valid_until\":5}", &ok);
    testrun(ok);
    testrun(0 == p.from_epoch);
    testrun(5 == p.until_epoch);

    /* timestamp strings, as used within the whitelist of a loop */

    p = from_string("{\"caller\":\"a\",\"loop\":\"l\","
                    "\"valid_from\":\"1970-01-02T00:00:00Z\","
                    "\"valid_until\":\"2030-01-01T00:00:10Z\"}",
                    &ok);
    testrun(ok);
    testrun(86400 == p.from_epoch);
    testrun(1893456010 == p.until_epoch);

    p = from_string("{\"caller\":\"a\",\"loop\":\"l\",\"valid_from\":\"\","
                    "\"valid_until\":\"\"}",
                    &ok);
    testrun(ok);
    testrun(0 == p.from_epoch);
    testrun(0 == p.until_epoch);

    /* the strings are mandatory */

    p = from_string("{\"loop\":\"l\"}", &ok);
    testrun(!ok);
    p = from_string("{\"caller\":\"a\"}", &ok);
    testrun(!ok);
    p = from_string("{\"caller\":1,\"loop\":\"l\"}", &ok);
    testrun(!ok);
    p = from_string("{\"caller\":\"a\",\"loop\":1}", &ok);
    testrun(!ok);

    /* a caller / callee of a wrong type is no wildcard */

    p = from_string("{\"caller\":4930123,\"callee\":\"sip:ops@x\","
                    "\"loop\":\"l\"}",
                    &ok);
    testrun(!ok);
    p = from_string("{\"caller\":\"a\",\"callee\":[],\"loop\":\"l\"}", &ok);
    testrun(!ok);
    p = from_string("{\"caller\":\"a\",\"callee\":true,\"loop\":\"l\"}", &ok);
    testrun(!ok);

    /* null is the same as absent */

    p = from_string("{\"caller\":null,\"callee\":\"b\",\"loop\":\"l\"}", &ok);
    testrun(ok);

    /* A limit of some wrong type is an error and NOT "no limit" */

    const char *wrong[] = {
        "{\"caller\":\"a\",\"loop\":\"l\",\"valid_from\":\"tomorrow\"}",
        "{\"caller\":\"a\",\"loop\":\"l\",\"valid_until\":\"1800000000\"}",
        "{\"caller\":\"a\",\"loop\":\"l\",\"valid_until\":\"2030-01-01\"}",
        "{\"caller\":\"a\",\"loop\":\"l\",\"valid_from\":\"1969-01-01T00:00:00Z\"}",
        "{\"caller\":\"a\",\"loop\":\"l\",\"valid_from\":\" \"}",
        "{\"caller\":\"a\",\"loop\":\"l\",\"valid_from\":true}",
        "{\"caller\":\"a\",\"loop\":\"l\",\"valid_until\":false}",
        "{\"caller\":\"a\",\"loop\":\"l\",\"valid_from\":[1]}",
        "{\"caller\":\"a\",\"loop\":\"l\",\"valid_until\":{}}",
        /* out of range */
        "{\"caller\":\"a\",\"loop\":\"l\",\"valid_from\":-1}",
        "{\"caller\":\"a\",\"loop\":\"l\",\"valid_until\":-1700000000}",
        "{\"caller\":\"a\",\"loop\":\"l\",\"valid_from\":1e300}",
        "{\"caller\":\"a\",\"loop\":\"l\",\"valid_until\":1e20}",
        "{\"caller\":\"a\",\"loop\":\"l\",\"valid_until\":18446744073709551616}",
    };

    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {

        ov_value *value =
            ov_value_json_parse(wrong[i], strlen(wrong[i]), ov_value_config_default(), NULL);
        testrun(value);

        ok = true;
        p = ov_sip_permission_from_value(value, &ok);
        testrun(!ok);
        testrun(0 == p.from_epoch);
        testrun(0 == p.until_epoch);
        testrun(NULL == p.loop);

        value = ov_value_free(value);
    }

    /* no json, no ok */

    ok = true;
    p = ov_sip_permission_from_value(NULL, &ok);
    testrun(!ok);

    ov_value *value = ov_value_json_parse(
        "{\"caller\":\"a\",\"loop\":\"l\"}", 25, ov_value_config_default(), NULL);
    testrun(value);
    p = ov_sip_permission_from_value(value, NULL);
    testrun(0 == strcmp("l", p.loop));
    value = ov_value_free(value);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_permission_equals(void) {

    ov_sip_permission p1 = {.caller = "caller",
                            .callee = "callee",
                            .loop = "loop",
                            .from_epoch = 100,
                            .until_epoch = 200};

    ov_sip_permission p2 = p1;

    testrun(ov_sip_permission_equals(p1, p2));

    p2.loop = "other";
    testrun(!ov_sip_permission_equals(p1, p2));
    p2.loop = "loop";

    p2.caller = "other";
    testrun(!ov_sip_permission_equals(p1, p2));
    p2.caller = "caller";

    p2.callee = NULL;
    testrun(!ov_sip_permission_equals(p1, p2));
    p2.callee = "callee";

    p2.from_epoch = 101;
    testrun(!ov_sip_permission_equals(p1, p2));

    // without a limit is another permission than with one
    p2.from_epoch = 0;
    testrun(!ov_sip_permission_equals(p1, p2));
    testrun(!ov_sip_permission_equals(p2, p1));
    p2.from_epoch = 100;
    p2.until_epoch = 0;
    testrun(!ov_sip_permission_equals(p1, p2));
    testrun(!ov_sip_permission_equals(p2, p1));
    p1 = p2;
    testrun(ov_sip_permission_equals(p1, p2));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_permission_data_functions(void) {

    ov_data_function functions = ov_sip_permission_data_functions();

    testrun(functions.clear);
    testrun(functions.free);
    testrun(functions.copy);
    testrun(functions.dump);

    ov_sip_permission source = {.caller = "caller",
                                .callee = "callee",
                                .loop = "loop",
                                .from_epoch = 100,
                                .until_epoch = 200};

    /* copy: the whole struct, not the first byte of it */

    ov_sip_permission *copy = functions.copy(NULL, &source);
    testrun(copy);
    testrun(copy != &source);
    testrun(copy->caller == source.caller);
    testrun(copy->callee == source.callee);
    testrun(copy->loop == source.loop);
    testrun(100 == copy->from_epoch);
    testrun(200 == copy->until_epoch);
    testrun(ov_sip_permission_equals(*copy, source));

    /* copy to some existing destination */

    ov_sip_permission other = {.caller = "x", .loop = "y", .until_epoch = 1};
    void *destination = copy;

    testrun(copy == functions.copy(&destination, &other));
    testrun(destination == copy);
    testrun(copy->caller == other.caller);
    testrun(NULL == copy->callee);
    testrun(copy->loop == other.loop);
    testrun(0 == copy->from_epoch);
    testrun(1 == copy->until_epoch);

    destination = NULL;
    ov_sip_permission *second = functions.copy(&destination, &source);
    testrun(second);
    testrun(destination == second);
    testrun(ov_sip_permission_equals(*second, source));

    testrun(NULL == functions.copy(NULL, NULL));

    /* clear: the whole struct */

    testrun(!functions.clear(NULL));
    testrun(functions.clear(second));

    ov_sip_permission empty = {0};
    testrun(0 == memcmp(&empty, second, sizeof(ov_sip_permission)));

    /* dump: each string once */

    char buffer[2000] = {0};
    FILE *stream = fmemopen(buffer, sizeof(buffer), "w");
    testrun(stream);

    testrun(!functions.dump(NULL, &source));
    testrun(!functions.dump(stream, NULL));
    testrun(functions.dump(stream, &source));
    fclose(stream);

    testrun(NULL != strstr(buffer, "Loop: loop\n"));
    testrun(NULL != strstr(buffer, "Caller: caller\n"));
    testrun(NULL != strstr(buffer, "Callee: callee\n"));
    testrun(NULL != strstr(buffer, "100\n"));
    testrun(NULL != strstr(buffer, "200\n"));
    testrun(NULL == strstr(buffer, "100200"));

    /* some permission without callee, some loop longer than a line */

    char loop[1000] = {0};
    memset(loop, 'l', 999);

    other = (ov_sip_permission){.caller = "caller", .loop = loop};

    memset(buffer, 0, sizeof(buffer));
    stream = fmemopen(buffer, sizeof(buffer), "w");
    testrun(stream);
    testrun(functions.dump(stream, &other));
    fclose(stream);

    testrun(NULL != strstr(buffer, "Loop: lll"));
    testrun(NULL != strstr(buffer, "l\nCaller: caller\n"));
    testrun(NULL == strstr(buffer, "Callee"));

    testrun(NULL == functions.free(copy));
    testrun(NULL == functions.free(second));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_permission_edges(void) {

    /* to value: caller or callee, and the loop, are required */

    ov_sip_permission permission = {.callee = "callee", .loop = "loop"};

    ov_value *value = ov_sip_permission_to_value(permission);
    testrun(value);
    testrun(0 == strcmp("callee", ov_value_get_string(ov_value_pointer_get(
                                      value, "/" OV_KEY_CALLEE))));
    testrun(NULL == ov_value_pointer_get(value, "/" OV_KEY_CALLER));
    testrun(0 == strcmp("loop", ov_value_get_string(ov_value_pointer_get(
                                    value, "/" OV_KEY_LOOP))));
    value = ov_value_free(value);

    permission = (ov_sip_permission){.caller = "caller", .loop = "loop"};
    value = ov_sip_permission_to_value(permission);
    testrun(value);
    testrun(NULL == ov_value_pointer_get(value, "/" OV_KEY_CALLEE));
    value = ov_value_free(value);

    permission = (ov_sip_permission){.loop = "loop", .from_epoch = 1};
    testrun(NULL == ov_sip_permission_to_value(permission));

    permission = (ov_sip_permission){.caller = "caller", .callee = "callee"};
    testrun(NULL == ov_sip_permission_to_value(permission));

    /* numbers which are no epoch */

    struct uint64_from_value_retval retval = uint64_from_value(NULL);
    testrun(retval.not_there);
    testrun(!retval.ok);
    testrun(0 == retval.value);

    value = ov_value_number(1e30);
    testrun(value);
    retval = uint64_from_value(value);
    testrun(!retval.ok);
    testrun(!retval.not_there);
    testrun(0 == retval.value);
    value = ov_value_free(value);

    value = ov_value_number(18446744073709551616.0);
    retval = uint64_from_value(value);
    testrun(!retval.ok);
    testrun(!retval.not_there);
    value = ov_value_free(value);

    value = ov_value_number(-1);
    retval = uint64_from_value(value);
    testrun(!retval.ok);
    testrun(!retval.not_there);
    value = ov_value_free(value);

    value = ov_value_number(4294967296.0);
    retval = uint64_from_value(value);
    testrun(retval.ok);
    testrun(!retval.not_there);
    testrun(4294967296ull == retval.value);
    value = ov_value_free(value);

    value = ov_value_number(0);
    retval = uint64_from_value(value);
    testrun(retval.ok);
    testrun(0 == retval.value);
    value = ov_value_free(value);

    value = ov_value_true();
    retval = uint64_from_value(value);
    testrun(!retval.ok);
    testrun(!retval.not_there);
    value = ov_value_free(value);

    /* from behind until is no permission, 0 is no limit */

    bool ok = false;

    permission = from_string(
        "{\"caller\":\"a\",\"loop\":\"l\",\"valid_from\":200,"
        "\"valid_until\":100}",
        &ok);
    testrun(!ok);
    testrun(0 == permission.from_epoch);
    testrun(0 == permission.until_epoch);

    permission = from_string(
        "{\"caller\":\"a\",\"loop\":\"l\",\"valid_from\":100,"
        "\"valid_until\":100}",
        &ok);
    testrun(ok);
    testrun(100 == permission.from_epoch);
    testrun(100 == permission.until_epoch);

    permission = from_string(
        "{\"caller\":\"a\",\"loop\":\"l\",\"valid_from\":200,"
        "\"valid_until\":0}",
        &ok);
    testrun(ok);
    testrun(200 == permission.from_epoch);
    testrun(0 == permission.until_epoch);

    permission = from_string(
        "{\"caller\":\"a\",\"loop\":\"l\",\"valid_from\":0,"
        "\"valid_until\":100}",
        &ok);
    testrun(ok);
    testrun(0 == permission.from_epoch);
    testrun(100 == permission.until_epoch);

    permission = from_string(
        "{\"callee\":\"a\",\"loop\":\"l\",\"valid_from\":200}", &ok);
    testrun(ok);
    testrun(200 == permission.from_epoch);

    permission = from_string(
        "{\"caller\":\"a\",\"loop\":\"l\",\"valid_from\":1e30}", &ok);
    testrun(!ok);

    permission = from_string(
        "{\"caller\":\"a\",\"loop\":\"l\",\"valid_until\":true}", &ok);
    testrun(!ok);

    // the result is optional
    value = ov_value_json_parse("{\"caller\":\"a\",\"loop\":\"l\"}", 25, ov_value_config_default(), NULL);
    testrun(value);
    permission = ov_sip_permission_from_value(value, NULL);
    testrun(0 == strcmp("a", permission.caller));
    testrun(0 == strcmp("l", permission.loop));
    testrun(NULL == permission.callee);
    value = ov_value_free(value);

    /* the strings of the dump */

    char target[20] = {0};

    testrun(0 == strcmp("", str_with_prefix(target, sizeof(target), "Loop",
                                            NULL)));
    testrun(0 == strcmp("abc",
                        str_with_prefix(target, sizeof(target), NULL, "abc")));
    testrun(0 == strcmp("abc", str_with_prefix(NULL, 0, "Loop", "abc")));
    testrun(0 == target[0]);

    testrun(target == str_with_prefix(target, sizeof(target), "Loop", "abc"));
    testrun(0 == strcmp("Loop: abc\n", target));

    // "Loop: abcdefghijkl\n" is 19 bytes: the last one which fits
    memset(target, 'x', sizeof(target));
    testrun(target ==
            str_with_prefix(target, sizeof(target), "Loop", "abcdefghijkl"));
    testrun(0 == strcmp("Loop: abcdefghijkl\n", target));

    // one byte more is cut, but still some line
    testrun(target ==
            str_with_prefix(target, sizeof(target), "Loop", "abcdefghijklm"));
    testrun(0 == strcmp("Loop: abcdefghijkl\n", target));

    testrun(target == str_with_prefix(target, 8, "Loop", "abcdefghijklm"));
    testrun(0 == strcmp("Loop: \n", target));

    // no room but for the end of the string
    target[0] = 'x';
    testrun(target == str_with_prefix(target, 1, "Loop", "abc"));
    testrun(0 == target[0]);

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
    testrun_test(test_ov_sip_permission_to_value);
    testrun_test(test_ov_sip_permission_from_value);
    testrun_test(test_ov_sip_permission_equals);
    testrun_test(test_ov_sip_permission_data_functions);
    testrun_test(test_permission_edges);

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
