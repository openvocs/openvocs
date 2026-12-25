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
*/
#include "fuzz.h"

#include <ov_value/ov_value_api.h>
#include <ov_value/ov_value.h>

#include <string.h>

/*----------------------------------------------------------------------------*/

/* Object index differential: whatever is removed and inserted again, each
 * key is found with its own value and the count is right (the open
 * addressing index of an object moves entries on remove). */

#define KEYS_MAX 128

typedef struct {

    const char *keys[KEYS_MAX];
    size_t count;
    const ov_value *obj;

} Keys;

static bool collect_key(const char *key, ov_value *value, void *data) {

    Keys *keys = data;
    if (keys->count >= KEYS_MAX)
        return false;

    /* keys with a NUL inside cannot be named by ov_value_object_remove */
    if (ov_value_object_get(keys->obj, key) == value)
        keys->keys[keys->count++] = key;
    return true;
}

static void check_all(const ov_value *obj, const ov_value *expect,
                      const char *missing) {

    Keys keys = {.obj = expect};
    ov_value_object_for_each(expect, &keys, collect_key);

    for (size_t i = 0; i < keys.count; i++) {

        const ov_value *got = ov_value_object_get(obj, keys.keys[i]);
        if (missing && (0 == strcmp(missing, keys.keys[i]))) {
            FUZZ_CHECK(NULL == got);
            FUZZ_CHECK(!ov_value_object_has(obj, keys.keys[i]));
        } else {
            FUZZ_CHECK(got &&
                       ov_value_equals(got, ov_value_object_get(
                                                expect, keys.keys[i])));
        }
    }
}

static void remove_insert(const ov_value *json, const uint8_t *data,
                          size_t size) {

    if (!ov_value_is_object(json))
        return;

    ov_value *obj = ov_value_clone(json);
    if (!obj)
        return;

    size_t count = ov_value_object_count(obj);
    Keys keys = {.obj = json};
    ov_value_object_for_each(json, &keys, collect_key);

    /* one by one: removed, the others are there, inserted again */
    for (size_t i = 0; i < keys.count; i++) {

        const char *key = keys.keys[i];
        ov_value *removed = ov_value_object_remove(obj, key);
        FUZZ_CHECK(removed);
        FUZZ_CHECK(count - 1 == ov_value_object_count(obj));
        FUZZ_CHECK(NULL == ov_value_object_remove(obj, key));
        check_all(obj, json, key);

        FUZZ_CHECK(ov_value_object_set(obj, key, removed));
        FUZZ_CHECK(count == ov_value_object_count(obj));
        check_all(obj, json, NULL);
    }

    /* all of them in an order taken from the input, inserted again in
     * reverse */
    ov_value *taken[KEYS_MAX] = {0};
    size_t order[KEYS_MAX] = {0};
    for (size_t i = 0; i < keys.count; i++)
        order[i] = i;
    for (size_t i = 0; (i + 1 < keys.count) && (i < size); i++) {
        size_t j = i + data[i] % (keys.count - i);
        size_t t = order[i];
        order[i] = order[j];
        order[j] = t;
    }

    for (size_t i = 0; i < keys.count; i++) {
        taken[i] = ov_value_object_remove(obj, keys.keys[order[i]]);
        FUZZ_CHECK(taken[i]);
        FUZZ_CHECK(count - i - 1 == ov_value_object_count(obj));
        if (i + 1 < keys.count)
            FUZZ_CHECK(ov_value_object_get(obj, keys.keys[order[i + 1]]));
    }

    for (size_t i = keys.count; i > 0; i--) {
        FUZZ_CHECK(
            ov_value_object_set(obj, keys.keys[order[i - 1]], taken[i - 1]));
    }

    FUZZ_CHECK(count == ov_value_object_count(obj));
    check_all(obj, json, NULL);
    FUZZ_CHECK(ov_value_equals(obj, json));

    ov_value_free(obj);
}

/*----------------------------------------------------------------------------*/

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (size > 4096)
        return 0;

    ov_value *json = ov_value_json_parse(
        (const char *)data, size, ov_value_config_default(), NULL);
    if (!json)
        return 0;

    (void)ov_value_api_get_event(json);
    (void)ov_value_api_get_uuid(json);
    (void)ov_value_api_get_type(json);
    (void)ov_value_api_get_error_code(json);
    (void)ov_value_api_get_error_desc(json);
    (void)ov_value_api_get_parameter(json);
    (void)ov_value_api_get_response(json);

    ov_value *ok_resp = ov_value_api_create_success_response(json);
    if (ok_resp) {
        FUZZ_CHECK(ov_value_api_get_response(ok_resp) != NULL);
        ok_resp = ov_value_free(ok_resp);
    }

    ov_value *err_resp =
        ov_value_api_create_error_response(json, 400, "fuzz error");
    if (err_resp) {
        FUZZ_CHECK(400 == ov_value_api_get_error_code(err_resp));
        err_resp = ov_value_free(err_resp);
    }

    remove_insert(json, data, size);

    json = ov_value_free(json);
    return 0;
}
