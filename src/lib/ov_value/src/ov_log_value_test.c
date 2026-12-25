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
        @file           ov_log_value_test.c
        @author         Markus Töpfer

        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include "ov_log_value.c"
#include <ov_test/testrun.h>

#include <math.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

int test_ov_log_value_from_entries(void) {

    ov_value *out = ov_log_value_from_entries(NULL);
    testrun(ov_value_is_array(out));
    testrun(0 == ov_value_array_count(out));
    out = ov_value_free(out);

    testrun(ov_log_forward_start("app"));
    ov_log_error("first \"%s\"", "quoted");
    ov_log_debug("second");

    ov_log_entry *list = ov_log_forward_take(10, 100000);
    testrun(list);
    out = ov_log_value_from_entries(list);
    testrun(2 == ov_value_array_count(out));

    const ov_value *entry = ov_value_array_get(out, 0);
    testrun(KEYS == ov_value_object_count(entry));

#define STRING(key) ov_value_get_string(ov_value_object_get(entry, key))

    testrun(0 == strcmp(list->uuid, STRING("uuid")));
    testrun(0 == strcmp(list->time, STRING("time")));
    testrun(0 == strcmp(list->host, STRING("host")));
    testrun(0 == strcmp("app", STRING("application")));
    testrun(0 == strcmp("error", STRING("level")));
    testrun(0 == strcmp(__FILE__, STRING("file")));
    testrun(0 == strcmp(__func__, STRING("function")));
    testrun(0 == strcmp("first \"quoted\"", STRING("message")));
    testrun(getpid() ==
            ov_value_get_number(ov_value_object_get(entry, "pid")));
    testrun(list->line ==
            ov_value_get_number(ov_value_object_get(entry, "line")));

    entry = ov_value_array_get(out, 1);
    testrun(0 == strcmp("debug", STRING("level")));
    testrun(0 == strcmp("second", STRING("message")));

#undef STRING

    ov_value_free(out);
    ov_log_entry_free(list);
    ov_log_forward_stop();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The message with key replaced by the JSON value, or without it */
static bool accepted(const char *key, const char *json) {

    ov_value *value = ov_value_json_decode(
        "{\"uuid\":\"0b5e1c9e-4c1f-4d3e-9a55-0d2f6f1c9d11\",\"time\":\"t\","
        "\"host\":\"h\",\"application\":\"a\",\"pid\":1,"
        "\"level\":\"info\",\"file\":\"f\",\"function\":\"g\","
        "\"line\":2,\"message\":\"\",\"other\":{}}");

    if (key) ov_value_object_del(value, key);
    if (json) set(value, key, ov_value_json_decode(json));

    ov_value *out = ov_log_value_check(value);
    bool ok = (KEYS == ov_value_object_count(out)) &&
              !ov_value_object_get(out, "other");

    ov_value_free(out);
    ov_value_free(value);
    return ok;
}

int test_ov_log_value_check(void) {

    testrun(!ov_log_value_check(NULL));
    testrun(accepted(NULL, NULL));

    for (size_t i = 0; i < KEYS; i++) {

        testrun(!accepted(g_keys[i].key, NULL));
        testrun(!accepted(g_keys[i].key, "{}"));
        testrun(!accepted(g_keys[i].key, g_keys[i].number ? "\"1\"" : "1"));
    }

    testrun(!accepted("pid", "-1"));
    testrun(!accepted("pid", "0"));
    testrun(!accepted("host", "\"\""));
    testrun(!accepted("time", "\"\""));
    testrun(
        !accepted("time", "\"2026-12-13T10:11:12.000000000000Z\""));
    testrun(!accepted("level", "\"invalid\""));
    testrun(!accepted("level", "\"loud\""));
    testrun(!accepted("uuid", "\"0b5e1c9e\""));
    testrun(!accepted("uuid", "\"0b5e1c9e-4c1f-4d3e-9a55-0d2f6f1c9d1x\""));
    testrun(!accepted("uuid", "\"0b5e1c9e04c1f-4d3e-9a55-0d2f6f1c9d11\""));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_log_value_forward(void) {

    ov_value *in = ov_value_json_decode(
        "{\"uuid\":\"0b5e1c9e-4c1f-4d3e-9a55-0d2f6f1c9d11\",\"time\":\"t\","
        "\"host\":\"h\",\"application\":\"a\",\"pid\":7,"
        "\"level\":\"info\",\"file\":\"f\",\"function\":\"g\","
        "\"line\":2,\"message\":\"m\",\"origin\":\"claimed\"}");
    ov_value *message = ov_log_value_check(in);
    testrun(message);

    // not started
    testrun(!ov_log_value_forward(message, "user1"));
    testrun(ov_log_forward_start("app"));
    testrun(!ov_log_value_forward(NULL, "user1"));
    // the origin is required, the one of message is not taken
    testrun(!ov_log_value_forward(message, NULL));
    testrun(!ov_log_value_forward(message, ""));
    testrun(ov_log_value_forward(message, "user1"));

    ov_log_entry *list = ov_log_forward_take(10, 100000);
    ov_value *out = ov_log_value_from_entries(list);
    testrun(1 == ov_value_array_count(out));

    // kept by the check of ov_cc. The same as received, but for the origin
    ov_value *again = ov_log_value_check(ov_value_array_get(out, 0));
    testrun(KEYS + 1 == ov_value_object_count(again));
    testrun(0 == strcmp("user1", string_of(again, "origin")));

    for (size_t i = 0; i < KEYS; i++) {

        const ov_value *was = ov_value_object_get(message, g_keys[i].key);
        const ov_value *is = ov_value_object_get(again, g_keys[i].key);

        if (g_keys[i].number)
            testrun(ov_value_get_number(was) == ov_value_get_number(is));
        else
            testrun(0 == strcmp(ov_value_get_string(was),
                                ov_value_get_string(is)));
    }

    ov_value_free(again);
    ov_value_free(out);
    ov_log_entry_free(list);

    // numbers which are none of an integer, if nobody checked the message
    const double wrong[] = {NAN, INFINITY, -INFINITY, -1.0, 1e300};
    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {

        ov_value *number = ov_value_number(wrong[i]);
        if (!number) continue; // (no value at all)
        testrun(ov_value_object_set(message, "pid", number));
        testrun(ov_value_object_set(message, "line",
                                    ov_value_number(wrong[i])));
        testrun(ov_log_value_forward(message, "user1"));
        list = ov_log_forward_take(10, 100000);
        testrun(list);
        testrun(0 == list->pid);
        testrun(0 == list->line);
        ov_log_entry_free(list);
    }
    list = NULL;

    ov_value_free(message);
    ov_value_free(in);
    ov_log_entry_free(list);
    ov_log_forward_stop();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_log_value_from_entries);
    testrun_test(test_ov_log_value_check);
    testrun_test(test_ov_log_value_forward);

    return testrun_counter;
}

testrun_run(all_tests);
