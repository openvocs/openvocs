/***
        ------------------------------------------------------------------------

        Copyright (c) 2018 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_dict_test.c
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2018-08-15

        @ingroup        ov_data_structures

        @brief          Unit tests of


        ------------------------------------------------------------------------
*/
#include "../../include/ov_dict_test_interface.h"
#include "../../include/ov_random.h"

/* While set, the code under test finds no random source */
static bool g_random_fails = false;

static bool random_bytes_or_fail(uint8_t *buffer, size_t size) {

    return !g_random_fails && ov_random_bytes_with_zeros(buffer, size);
}

#define ov_random_bytes_with_zeros random_bytes_or_fail
#include "ov_dict.c"

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_dict_create(void) {

    size_t slots = 20;
    ov_dict_config config = ov_dict_string_key_config(slots);

    ov_dict *dict = ov_dict_create(config);

    // config general data
    testrun(dict);
    testrun(dict->magic_byte == OV_DICT_MAGIC_BYTE);
    testrun(dict->type == IMPL_DEFAULT_DICT_TYPE);

    // config check
    testrun(dict->config.slots == slots);
    testrun(dict->config.key.data_function.free == ov_data_string_free);
    testrun(dict->config.key.data_function.clear == ov_data_string_clear);
    testrun(dict->config.key.data_function.copy == ov_data_string_copy);
    testrun(dict->config.key.data_function.dump == ov_data_string_dump);
    testrun(dict->config.key.hash == ov_hash_pearson_c_string);
    testrun(dict->config.key.match == ov_match_c_string_strict);
    testrun(dict->config.value.data_function.free == NULL);
    testrun(dict->config.value.data_function.clear == NULL);
    testrun(dict->config.value.data_function.copy == NULL);
    testrun(dict->config.value.data_function.dump == NULL);

    // function check
    testrun(dict->is_empty == impl_dict_is_empty);
    testrun(dict->create == ov_dict_create);
    testrun(dict->clear == impl_dict_clear);
    testrun(dict->free == impl_dict_free);
    testrun(dict->get_keys == impl_dict_get_keys);
    testrun(dict->get == impl_dict_get);
    testrun(dict->set == impl_dict_set);
    testrun(dict->del == impl_dict_del);
    testrun(dict->remove == impl_dict_remove);
    testrun(dict->for_each == impl_dict_for_each);

    dict = dict->free(dict);

    // try to create with invalid config
    testrun(!ov_dict_create((ov_dict_config){0}));

    config.key.hash = NULL;
    testrun(!ov_dict_create(config));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_cast(void) {

    char data[10];
    memset(data, 0, 10);

    for (size_t i = 0; i <= 0xFF; i++) {

        data[0] = i;

        if (i == OV_DICT_MAGIC_BYTE) {
            testrun(ov_dict_cast(data));
        } else {
            testrun(!ov_dict_cast(data));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_config_is_valid(void) {

    ov_dict_config config = {0};

    testrun(!ov_dict_config_is_valid(NULL));
    testrun(!ov_dict_config_is_valid(&config));

    // prepare min valid
    config.slots = 1;
    config.key.hash = ov_hash_pearson_c_string;
    config.key.match = ov_match_c_string_strict;
    testrun(ov_dict_config_is_valid(&config));

    config.slots = 0;
    testrun(!ov_dict_config_is_valid(&config));
    config.slots = 100;
    testrun(ov_dict_config_is_valid(&config));

    config.key.hash = NULL;
    testrun(!ov_dict_config_is_valid(&config));
    config.key.hash = ov_hash_simple_c_string;
    testrun(ov_dict_config_is_valid(&config));

    config.key.match = NULL;
    testrun(!ov_dict_config_is_valid(&config));
    config.key.match = ov_match_strict;
    testrun(ov_dict_config_is_valid(&config));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_is_valid(void) {

    ov_dict *dict = ov_dict_create(ov_dict_string_key_config(1));

    testrun(!ov_dict_is_valid(NULL));
    testrun(ov_dict_is_valid(dict));

    // config invalid
    dict->config.key.hash = NULL;
    testrun(!ov_dict_is_valid(dict));
    dict->config.key.hash = ov_hash_simple_c_string;
    testrun(ov_dict_is_valid(dict));

    // wrong magic number
    dict->magic_byte = 0;
    testrun(!ov_dict_is_valid(dict));
    dict->magic_byte = OV_DICT_MAGIC_BYTE;
    testrun(ov_dict_is_valid(dict));

    // check different type bytes
    for (uint16_t i = 0; i < 0xFFFF; i++) {

        dict->type = i;
        testrun(ov_dict_is_valid(dict));
    }

    // check function pointers
    dict->is_empty = NULL;
    testrun(!ov_dict_is_valid(dict));
    dict->is_empty = impl_dict_is_empty;
    testrun(ov_dict_is_valid(dict));

    // check function pointers
    dict->create = NULL;
    testrun(!ov_dict_is_valid(dict));
    dict->create = ov_dict_create;
    testrun(ov_dict_is_valid(dict));

    dict->clear = NULL;
    testrun(!ov_dict_is_valid(dict));
    dict->clear = impl_dict_clear;
    testrun(ov_dict_is_valid(dict));

    dict->free = NULL;
    testrun(!ov_dict_is_valid(dict));
    dict->free = impl_dict_free;
    testrun(ov_dict_is_valid(dict));

    dict->get = NULL;
    testrun(!ov_dict_is_valid(dict));
    dict->get = impl_dict_get;
    testrun(ov_dict_is_valid(dict));

    dict->set = NULL;
    testrun(!ov_dict_is_valid(dict));
    dict->set = impl_dict_set;
    testrun(ov_dict_is_valid(dict));

    dict->del = NULL;
    testrun(!ov_dict_is_valid(dict));
    dict->del = impl_dict_del;
    testrun(ov_dict_is_valid(dict));

    dict->remove = NULL;
    testrun(!ov_dict_is_valid(dict));
    dict->remove = impl_dict_remove;
    testrun(ov_dict_is_valid(dict));

    dict->for_each = NULL;
    testrun(!ov_dict_is_valid(dict));
    dict->for_each = impl_dict_for_each;
    testrun(ov_dict_is_valid(dict));

    dict->type = IMPL_DEFAULT_DICT_TYPE;
    dict->free(dict);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_is_set(void) {

    char *key = NULL;
    ov_dict *dict = ov_dict_create(ov_dict_string_key_config(1));

    key = strdup("key1");
    testrun(!ov_dict_is_set(dict, key));
    testrun(dict->set(dict, key, NULL, NULL));
    testrun(ov_dict_is_set(dict, key));
    key = strdup("key2");
    testrun(!ov_dict_is_set(dict, key));
    testrun(dict->set(dict, key, NULL, NULL));
    testrun(ov_dict_is_set(dict, key));
    key = strdup("key3");
    testrun(!ov_dict_is_set(dict, key));
    testrun(dict->set(dict, key, NULL, NULL));
    testrun(ov_dict_is_set(dict, key));

    // check all again
    testrun(ov_dict_is_set(dict, "key1"));
    testrun(ov_dict_is_set(dict, "key2"));
    testrun(ov_dict_is_set(dict, "key3"));
    // some false checks
    // @NOTE case sensitive checks require case sensitive match!
    testrun(!ov_dict_is_set(dict, "Key1"));
    testrun(!ov_dict_is_set(dict, "keY2"));
    testrun(!ov_dict_is_set(dict, "key4"));

    dict->free(dict);

    // same checks buckets not overloaded
    dict = ov_dict_create(ov_dict_string_key_config(100));
    key = strdup("key1");
    testrun(!ov_dict_is_set(dict, key));
    testrun(dict->set(dict, key, NULL, NULL));
    testrun(ov_dict_is_set(dict, key));
    key = strdup("key2");
    testrun(!ov_dict_is_set(dict, key));
    testrun(dict->set(dict, key, NULL, NULL));
    testrun(ov_dict_is_set(dict, key));
    key = strdup("key3");
    testrun(!ov_dict_is_set(dict, key));
    testrun(dict->set(dict, key, NULL, NULL));
    testrun(ov_dict_is_set(dict, key));

    // check all again
    testrun(ov_dict_is_set(dict, "key1"));
    testrun(ov_dict_is_set(dict, "key2"));
    testrun(ov_dict_is_set(dict, "key3"));

    dict->free(dict);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_set_magic_bytes(void) {

    ov_dict *dict = calloc(1, sizeof(ov_dict));

    testrun(!ov_dict_set_magic_bytes(NULL));

    testrun(dict->magic_byte == 0);
    testrun(ov_dict_set_magic_bytes(dict));
    testrun(dict->magic_byte == OV_DICT_MAGIC_BYTE);
    testrun(ov_dict_set_magic_bytes(dict));
    testrun(dict->magic_byte == OV_DICT_MAGIC_BYTE);

    // check override
    dict->magic_byte = 0xabcd;
    testrun(ov_dict_set_magic_bytes(dict));
    testrun(dict->magic_byte == OV_DICT_MAGIC_BYTE);
    dict->magic_byte = 0x0010;
    testrun(ov_dict_set_magic_bytes(dict));
    testrun(dict->magic_byte == OV_DICT_MAGIC_BYTE);

    free(dict);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_string_key_config(void) {

    ov_dict_config config = {0};

    for (size_t i = 0; i < 10; i++) {

        config = ov_dict_string_key_config(i);

        if (i == 0) {
            testrun(config.slots == IMPL_DEFAULT_SLOTS);
        } else {
            testrun(i == config.slots);
        }

        testrun(config.key.data_function.free == ov_data_string_free);
        testrun(config.key.data_function.clear == ov_data_string_clear);
        testrun(config.key.data_function.copy == ov_data_string_copy);
        testrun(config.key.data_function.dump == ov_data_string_dump);
        testrun(config.key.hash == ov_hash_pearson_c_string);
        testrun(config.key.match == ov_match_c_string_strict);
        testrun(config.value.data_function.free == NULL);
        testrun(config.value.data_function.clear == NULL);
        testrun(config.value.data_function.copy == NULL);
        testrun(config.value.data_function.dump == NULL);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_intptr_key_config(void) {

    ov_dict_config config = {0};

    for (size_t i = 0; i < 10; i++) {

        config = ov_dict_intptr_key_config(i);

        if (i == 0) {
            testrun(config.slots == IMPL_DEFAULT_SLOTS);
        } else {
            testrun(i == config.slots);
        }

        testrun(config.key.data_function.free == NULL);
        testrun(config.key.data_function.clear == NULL);
        testrun(config.key.data_function.copy == NULL);
        testrun(config.key.data_function.dump == intptr_dump);
        testrun(config.key.hash == ov_hash_intptr);
        testrun(config.key.match == ov_match_intptr);
        testrun(config.value.data_function.free == NULL);
        testrun(config.value.data_function.clear == NULL);
        testrun(config.value.data_function.copy == NULL);
        testrun(config.value.data_function.dump == NULL);
    }

    ov_dict *dict = ov_dict_create(config);
    testrun(dict);
    ov_dict_free(dict);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_uint64_key_config(void) {

    ov_dict_config config = {0};

    for (size_t i = 0; i < 10; i++) {

        config = ov_dict_uint64_key_config(i);

        if (i == 0) {
            testrun(config.slots == IMPL_DEFAULT_SLOTS);
        } else {
            testrun(i == config.slots);
        }

        testrun(config.key.data_function.free == ov_data_uint64_free);
        testrun(config.key.data_function.clear == ov_data_uint64_clear);
        testrun(config.key.data_function.copy == ov_data_uint64_copy);
        testrun(config.key.data_function.dump == ov_data_uint64_dump);
        testrun(config.key.hash == ov_hash_uint64);
        testrun(config.key.match == ov_match_uint64);
        testrun(config.value.data_function.free == NULL);
        testrun(config.value.data_function.clear == NULL);
        testrun(config.value.data_function.copy == NULL);
        testrun(config.value.data_function.dump == NULL);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_count(void) {

    char *key = NULL;
    ov_dict *dict = ov_dict_create(ov_dict_string_key_config(1));

    key = strdup("key1");
    testrun(!ov_dict_is_set(dict, key));
    testrun(-1 == ov_dict_count(NULL));
    testrun(0 == ov_dict_count(dict));
    testrun(dict->set(dict, key, NULL, NULL));
    testrun(1 == ov_dict_count(dict));
    key = strdup("key2");
    testrun(!ov_dict_is_set(dict, key));
    testrun(dict->set(dict, key, NULL, NULL));
    testrun(2 == ov_dict_count(dict));
    key = strdup("key3");
    testrun(!ov_dict_is_set(dict, key));
    testrun(dict->set(dict, key, NULL, NULL));
    testrun(3 == ov_dict_count(dict));

    testrun(dict->del(dict, key));
    testrun(2 == ov_dict_count(dict));

    dict->free(dict);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_copy(void) {

    char *key = NULL;
    ov_dict *dict = ov_dict_create(ov_dict_string_key_config(1));
    ov_dict *copy = NULL;

    testrun(!ov_dict_copy(NULL, NULL));
    testrun(!ov_dict_copy((void **)&copy, NULL));
    testrun(!ov_dict_copy(NULL, dict));

    // no value copy
    testrun(!ov_dict_copy((void **)&copy, dict));

    // set string value functions
    dict->config.value.data_function = dict->config.key.data_function;

    // copy empty
    testrun(ov_dict_copy((void **)&copy, dict));
    testrun(copy);
    testrun(copy);
    testrun(copy->magic_byte == OV_DICT_MAGIC_BYTE);
    testrun(copy->type == IMPL_DEFAULT_DICT_TYPE);

    // config check
    testrun(copy->config.slots == 1);
    testrun(copy->config.key.data_function.free == ov_data_string_free);
    testrun(copy->config.key.data_function.clear == ov_data_string_clear);
    testrun(copy->config.key.data_function.copy == ov_data_string_copy);
    testrun(copy->config.key.data_function.dump == ov_data_string_dump);
    testrun(copy->config.key.hash == ov_hash_pearson_c_string);
    testrun(copy->config.key.match == ov_match_c_string_strict);
    testrun(copy->config.value.data_function.free == ov_data_string_free);
    testrun(copy->config.value.data_function.clear == ov_data_string_clear);
    testrun(copy->config.value.data_function.copy == ov_data_string_copy);
    testrun(copy->config.value.data_function.dump == ov_data_string_dump);

    // function check
    testrun(copy->is_empty == impl_dict_is_empty);
    testrun(copy->create == ov_dict_create);
    testrun(copy->clear == impl_dict_clear);
    testrun(copy->free == impl_dict_free);
    testrun(copy->get == impl_dict_get);
    testrun(copy->set == impl_dict_set);
    testrun(copy->del == impl_dict_del);
    testrun(copy->remove == impl_dict_remove);
    testrun(copy->for_each == impl_dict_for_each);

    testrun(0 == ov_dict_count(dict));
    testrun(0 == ov_dict_count(copy));

    // copy with content
    key = strdup("key1");
    testrun(dict->set(dict, key, NULL, NULL));
    key = strdup("key2");
    testrun(dict->set(dict, key, strdup("val2"), NULL));
    key = strdup("key3");
    testrun(dict->set(dict, key, strdup("val3"), NULL));
    testrun(3 == ov_dict_count(dict));
    testrun(0 == ov_dict_count(copy));

    testrun(ov_dict_copy((void **)&copy, dict));
    testrun(3 == ov_dict_count(dict));
    testrun(3 == ov_dict_count(copy));
    testrun(ov_dict_is_set(copy, "key1"));
    testrun(ov_dict_is_set(copy, "key2"));
    testrun(ov_dict_is_set(copy, "key3"));
    testrun(NULL == copy->get(copy, "key1"));
    testrun(0 == strcmp("val2", copy->get(copy, "key2")));
    testrun(0 == strcmp("val3", copy->get(copy, "key3")));
    dict->free(dict);

    // check empty existing content
    dict = ov_dict_create(ov_dict_string_key_config(100));
    dict->config.value.data_function = dict->config.key.data_function;

    testrun(ov_dict_copy((void **)&copy, dict));
    testrun(0 == ov_dict_count(dict));
    testrun(0 == ov_dict_count(copy));

    // check slots are as input (no automated override!)
    testrun(copy->config.slots == 1);
    testrun(dict->config.slots == 100);

    key = strdup("key1");
    testrun(dict->set(dict, key, NULL, NULL));
    key = strdup("key2");
    testrun(dict->set(dict, key, strdup("val2"), NULL));
    key = strdup("key3");
    testrun(dict->set(dict, key, strdup("val3"), NULL));
    testrun(3 == ov_dict_count(dict));
    testrun(0 == ov_dict_count(copy));
    testrun(ov_dict_copy((void **)&copy, dict));
    testrun(3 == ov_dict_count(dict));
    testrun(3 == ov_dict_count(copy));
    testrun(ov_dict_is_set(copy, "key1"));
    testrun(ov_dict_is_set(copy, "key2"));
    testrun(ov_dict_is_set(copy, "key3"));
    testrun(NULL == copy->get(copy, "key1"));
    testrun(0 == strcmp("val2", copy->get(copy, "key2")));
    testrun(0 == strcmp("val3", copy->get(copy, "key3")));
    dict->free(dict);
    copy->free(copy);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool failing_copy_called = false;

static void *failing_copy(void **destination, const void *data) {

    UNUSED(destination);
    UNUSED(data);
    failing_copy_called = true;
    return NULL;
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_copy_error_paths(void) {

    /* Run under ASan: copy_dict_content jumped over the initialization of
     * its key and value copies and freed them uninitialized on error. It
     * also required a key dump function instead of a key copy function. */

    ov_dict_config config = ov_dict_string_key_config(10);
    config.value.data_function = config.key.data_function;

    // no dump functions: copying must still work
    config.key.data_function.dump = NULL;
    config.value.data_function.dump = NULL;

    ov_dict *dict = ov_dict_create(config);
    testrun(dict);
    testrun(ov_dict_set(dict, strdup("key1"), strdup("val1"), NULL));
    testrun(ov_dict_set(dict, strdup("key2"), NULL, NULL));

    ov_dict *copy = NULL;
    testrun(ov_dict_copy((void **)&copy, dict));
    testrun(copy);
    testrun(2 == ov_dict_count(copy));
    testrun(0 == strcmp("val1", ov_dict_get(copy, "key1")));
    testrun(ov_dict_is_set(copy, "key2"));
    testrun(NULL == ov_dict_free(copy));

    // failing value copy: no result, no leak of the key copy
    dict->config.value.data_function.copy = failing_copy;
    failing_copy_called = false;
    copy = NULL;
    testrun(NULL == ov_dict_copy((void **)&copy, dict));
    testrun(failing_copy_called);
    testrun(NULL == copy);

    // failing key copy into an existing destination keeps the destination
    dict->config.value.data_function.copy = ov_data_string_copy;
    dict->config.key.data_function.copy = failing_copy;
    copy = ov_dict_create(config);
    testrun(copy);
    ov_dict *keep = copy;
    testrun(NULL == ov_dict_copy((void **)&copy, dict));
    testrun(keep == copy);
    testrun(NULL == ov_dict_free(copy));

    // copy_dict_content itself with a destination lacking copy functions
    ov_dict_config plain = ov_dict_string_key_config(10);
    plain.key.data_function.copy = NULL;
    ov_dict *target = ov_dict_create(plain);
    testrun(target);
    testrun(!copy_dict_content("key", "value", target));
    testrun(!copy_dict_content("key", "value", NULL));
    testrun(0 == ov_dict_count(target));
    testrun(NULL == ov_dict_free(target));

    dict->config.key.data_function.copy = ov_data_string_copy;
    testrun(NULL == ov_dict_free(dict));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_clear(void) {

    char *key = NULL;
    ov_dict *dict = ov_dict_create(ov_dict_string_key_config(1));

    // clear empty

    testrun(!ov_dict_clear(NULL));
    testrun(ov_dict_clear(dict));

    key = strdup("key1");
    testrun(dict->set(dict, key, NULL, NULL));
    key = strdup("key2");
    testrun(dict->set(dict, key, NULL, NULL));
    key = strdup("key3");
    testrun(dict->set(dict, key, NULL, NULL));
    testrun(3 == ov_dict_count(dict));
    testrun(ov_dict_clear(dict));
    testrun(0 == ov_dict_count(dict));

    dict->free(dict);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_free(void) {

    char *key = NULL;
    ov_dict *dict = ov_dict_create(ov_dict_string_key_config(1));

    // clear empty

    testrun(NULL == ov_dict_free(NULL));
    testrun(NULL == ov_dict_free(dict));

    dict = ov_dict_create(ov_dict_string_key_config(100));
    key = strdup("key1");
    testrun(dict->set(dict, key, NULL, NULL));
    key = strdup("key2");
    testrun(dict->set(dict, key, NULL, NULL));
    key = strdup("key3");
    testrun(dict->set(dict, key, NULL, NULL));
    testrun(3 == ov_dict_count(dict));
    testrun(NULL == ov_dict_free(dict));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_dump(void) {

    ov_dict *dict = ov_dict_create(ov_dict_string_key_config(1));

    // dump empty

    testrun(!ov_dict_dump(NULL, NULL));
    testrun(!ov_dict_dump(stdout, NULL));
    testrun(!ov_dict_dump(NULL, dict));

    testrun(ov_dict_dump(stdout, dict));

    testrun(dict->set(dict, strdup("key1"), NULL, NULL));
    testrun(ov_dict_dump(stdout, dict));

    // no value dump
    testrun(dict->set(dict, strdup("key2"), "value2", NULL));
    testrun(ov_dict_dump(stdout, dict));

    // with value dump
    dict->config.value.data_function.dump = ov_data_string_dump;
    testrun(ov_dict_dump(stdout, dict));

    dict->free(dict);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_data_functions(void) {

    ov_data_function f = ov_dict_data_functions();

    testrun(f.clear == ov_dict_clear);
    testrun(f.free == ov_dict_free);
    testrun(f.copy == ov_dict_copy);
    testrun(f.dump == ov_dict_dump);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_is_empty(void) {

    ov_dict *dict = ov_dict_create(ov_dict_string_key_config(100));
    void *function = dict->is_empty;

    void *value = "value";
    char *key = strdup("key");

    testrun(ov_dict_is_empty(dict));
    testrun(dict->set(dict, key, value, NULL));
    testrun(!ov_dict_is_empty(dict));

    testrun(ov_dict_del(dict, key));
    testrun(ov_dict_is_empty(dict));

    dict->is_empty = NULL;
    testrun(!ov_dict_is_empty(dict));
    dict->is_empty = function;
    testrun(ov_dict_is_empty(dict));

    ov_dict_free(dict);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_del(void) {

    ov_dict *dict = ov_dict_create(ov_dict_string_key_config(100));
    void *function = dict->del;

    void *value = "value";
    char *key = strdup("key");

    testrun(dict->set(dict, key, value, NULL));

    testrun(1 == ov_dict_count(dict));
    testrun(ov_dict_del(dict, key));
    testrun(0 == ov_dict_count(dict));

    key = strdup("key");
    testrun(dict->set(dict, key, value, NULL));

    dict->del = NULL;
    testrun(!ov_dict_del(dict, key));
    dict->del = function;
    testrun(1 == ov_dict_count(dict));
    testrun(ov_dict_del(dict, key));
    testrun(0 == ov_dict_count(dict));

    ov_dict_free(dict);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_get_keys(void) {

    ov_dict *dict = ov_dict_create(ov_dict_string_key_config(100));
    void *function = dict->get_keys;

    void *value = "value";
    char *key = strdup("key");

    testrun(dict->set(dict, key, value, NULL));
    ov_list *list = ov_dict_get_keys(dict, value);
    testrun(list);
    testrun(ov_list_count(list) == 1);
    list = ov_list_free(list);

    dict->get_keys = NULL;
    testrun(!ov_dict_get_keys(dict, value));
    dict->get_keys = function;
    list = ov_dict_get_keys(dict, value);
    testrun(list);
    testrun(ov_list_count(list) == 1);
    list = ov_list_free(list);

    testrun(ov_dict_del(dict, key));
    list = ov_dict_get_keys(dict, value);
    testrun(list);
    testrun(ov_list_count(list) == 0);
    list = ov_list_free(list);

    ov_dict_free(dict);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_get(void) {

    testrun(0 == ov_dict_get(0, 0));
    testrun(0 == ov_dict_get(0, "abc"));

    ov_dict *dict = ov_dict_create(ov_dict_string_key_config(100));
    void *function = dict->get;

    void *value = "value";
    char *key = strdup("key");

    testrun(dict->set(dict, key, value, NULL));

    testrun(value == ov_dict_get(dict, key));

    dict->get = NULL;
    testrun(!ov_dict_get(dict, key));
    dict->get = function;
    testrun(value == ov_dict_get(dict, key));

    ov_dict_free(dict);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_remove(void) {

    ov_dict *dict = ov_dict_create(ov_dict_string_key_config(100));
    void *function = dict->remove;

    void *value = "value";
    char *key = strdup("key");

    void *value2 = "value2";
    char *key2 = strdup("key2");

    testrun(dict->set(dict, key, value, NULL));
    testrun(dict->set(dict, key2, value2, NULL));

    testrun(value == ov_dict_remove(dict, key));

    dict->remove = NULL;
    testrun(!ov_dict_remove(dict, key2));
    dict->remove = function;
    testrun(value2 == ov_dict_remove(dict, key2));

    ov_dict_free(dict);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_set(void) {

    ov_dict *dict = ov_dict_create(ov_dict_string_key_config(100));
    void *function = dict->set;

    void *value = "value";
    char *key = strdup("key");

    void *value2 = "value2";
    char *key2 = strdup("key2");

    testrun(ov_dict_set(dict, key, value, NULL));

    testrun(value == ov_dict_get(dict, key));

    dict->set = NULL;
    testrun(!ov_dict_set(dict, key2, value2, NULL));
    dict->set = function;
    testrun(ov_dict_set(dict, key2, value2, NULL));
    testrun(value == ov_dict_get(dict, key));
    testrun(value2 == ov_dict_get(dict, key2));

    ov_dict_free(dict);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_set_same_pointer(void) {

    /* Run under ASan: setting a key or value again with the pointer the
     * dict already holds must not free it and keep a dangling pointer. */

    ov_dict_config config = ov_dict_string_key_config(10);
    config.value.data_function.free = ov_data_pointer_free;

    ov_dict *dict = ov_dict_create(config);
    testrun(dict);

    char *key = strdup("key");
    char *value = strdup("value");
    testrun(ov_dict_set(dict, key, value, NULL));

    // same key pointer, new value: key stays valid, old value is freed
    char *value2 = strdup("value2");
    testrun(ov_dict_set(dict, key, value2, NULL));
    testrun(value2 == ov_dict_get(dict, "key"));
    testrun(1 == ov_dict_count(dict));

    // key pointer taken from the dict itself
    ov_list *keys = ov_dict_get_keys(dict, value2);
    testrun(keys);
    testrun(1 == ov_list_count(keys));
    char *stored_key = ov_list_get(keys, 1);
    testrun(0 == strcmp(stored_key, "key"));
    char *value3 = strdup("value3");
    testrun(ov_dict_set(dict, stored_key, value3, NULL));
    keys = ov_list_free(keys);
    testrun(value3 == ov_dict_get(dict, "key"));

    // new key copy, same value pointer: value stays valid
    testrun(ov_dict_set(dict, strdup("key"), value3, NULL));
    testrun(value3 == ov_dict_get(dict, "key"));
    testrun(0 == strcmp(value3, "value3"));

    // same key and value pointer, with replaced output
    void *replaced = (void *)1;
    ov_list *k = ov_dict_get_keys(dict, value3);
    testrun(k);
    testrun(ov_dict_set(dict, ov_list_get(k, 1), value3, &replaced));
    k = ov_list_free(k);
    testrun(NULL == replaced);
    testrun(value3 == ov_dict_get(dict, "key"));
    testrun(1 == ov_dict_count(dict));

    // a real replacement is still returned and not freed
    char *value4 = strdup("value4");
    testrun(ov_dict_set(dict, strdup("key"), value4, &replaced));
    testrun(value3 == replaced);
    free(replaced);
    testrun(value4 == ov_dict_get(dict, "key"));

    testrun(ov_dict_del(dict, "key"));
    testrun(0 == ov_dict_count(dict));

    testrun(NULL == ov_dict_free(dict));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

bool dummy_for_each(const void *key, void *value, void *data) {

    if (!key && !value)
        return true;

    if (key || value || data)
        return true;

    return true;
}

/*----------------------------------------------------------------------------*/

int test_ov_dict_for_each(void) {

    ov_dict *dict = ov_dict_create(ov_dict_string_key_config(100));
    void *function = dict->for_each;

    void *value = "value";
    char *key = strdup("key");
    testrun(ov_dict_set(dict, key, value, NULL));

    testrun(ov_dict_for_each(dict, NULL, dummy_for_each));

    dict->for_each = NULL;
    testrun(!ov_dict_for_each(dict, NULL, dummy_for_each));
    dict->for_each = function;
    testrun(ov_dict_for_each(dict, NULL, dummy_for_each));

    ov_dict_free(dict);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool check_delete_current(const void *key, void *value, void *data) {

    UNUSED(value);
    ov_dict *dict = data;

    return ov_dict_del(dict, key);
}

/*----------------------------------------------------------------------------*/

static bool check_count_calls(const void *key, void *value, void *data) {

    UNUSED(key);
    UNUSED(value);

    size_t *calls = data;
    *calls += 1;
    return true;
}

/*----------------------------------------------------------------------------*/

int check_dict_for_each_delete_and_key_zero(void) {

    /* for_each read the successor of a pair after the callback, which
     * MAY have deleted (and so freed) the pair. One slot: all keys are
     * in one overflow list. */

    ov_dict_config config = ov_dict_string_key_config(1);
    config.value.data_function = ov_data_string_data_functions();

    ov_dict *dict = ov_dict_create(config);
    testrun(dict);

    for (size_t i = 0; i < 20; i++) {

        char key[20] = {0};
        snprintf(key, sizeof(key), "key%zu", i);
        testrun(ov_dict_set(dict, strdup(key), strdup("value"), NULL));
    }

    testrun(20 == ov_dict_count(dict));
    testrun(ov_dict_for_each(dict, dict, check_delete_current));
    testrun(0 == ov_dict_count(dict));
    testrun(ov_dict_is_empty(dict));

    /* *replaced is written for a new key too (NULL). */

    void *replaced = dict;
    testrun(ov_dict_set(dict, strdup("key"), strdup("1"), &replaced));
    testrun(NULL == replaced);
    testrun(ov_dict_set(dict, strdup("key"), strdup("2"), &replaced));
    testrun(replaced);
    testrun(0 == strcmp("1", replaced));
    free(replaced);

    testrun(NULL == ov_dict_free(dict));

    /* Key 0 of an intptr dict is a key like any other: seen by count,
     * is_empty and get_keys. */

    dict = ov_dict_create(ov_dict_intptr_key_config(8));
    testrun(dict);
    testrun(ov_dict_is_empty(dict));

    int value = 1;

    testrun(ov_dict_set(dict, (void *)(intptr_t)0, &value, NULL));
    testrun(&value == ov_dict_get(dict, (void *)(intptr_t)0));
    testrun(!ov_dict_is_empty(dict));
    testrun(1 == ov_dict_count(dict));

    testrun(ov_dict_set(dict, (void *)(intptr_t)5, NULL, NULL));
    testrun(ov_dict_set(dict, (void *)(intptr_t)6, &value, NULL));
    testrun(3 == ov_dict_count(dict));

    size_t calls = 0;
    testrun(ov_dict_for_each(dict, &calls, check_count_calls));
    testrun(3 == calls);

    ov_list *keys = ov_dict_get_keys(dict, NULL);
    testrun(keys);
    testrun(3 == ov_list_count(keys));
    keys = ov_list_free(keys);

    keys = ov_dict_get_keys(dict, &value);
    testrun(keys);
    testrun(2 == ov_list_count(keys));
    keys = ov_list_free(keys);

    testrun(ov_dict_del(dict, (void *)(intptr_t)0));
    testrun(2 == ov_dict_count(dict));
    testrun(NULL == ov_dict_get(dict, (void *)(intptr_t)0));

    testrun(NULL == ov_dict_free(dict));

    /* Without memory for the slots create returns NULL, not a dict which
     * fails on its first use. */

    config = ov_dict_intptr_key_config(SIZE_MAX / 2);
    testrun(NULL == ov_dict_create(config));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct delete_other_ctx {
    ov_dict *dict;
    size_t visited;
    bool clear;
};

static bool delete_others(const void *key, void *value, void *data) {

    UNUSED(value);
    struct delete_other_ctx *ctx = data;
    ctx->visited++;

    if (ctx->clear)
        return ov_dict_clear(ctx->dict);

    /* Delete every other key, including the successor in the bucket list
     * and the key of this very call. */
    char copy[20] = {0};
    snprintf(copy, sizeof(copy), "%s", (const char *)key);

    for (size_t i = 0; i < 20; i++) {

        char other[20] = {0};
        snprintf(other, sizeof(other), "key%zu", i);
        if (0 != strcmp(other, copy))
            if (!ov_dict_del(ctx->dict, other))
                return false;
    }

    /* A deleted key is absent at once, setting it again works. */
    if (ov_dict_is_set(ctx->dict, "key0") && (0 != strcmp(copy, "key0")))
        return false;

    return ov_dict_del(ctx->dict, copy);
}

/*----------------------------------------------------------------------------*/

int check_dict_for_each_delete_other_and_clear(void) {

    /* The callback MAY delete any key or clear the dict: for_each must not
     * go on with a successor read before the callback, which may be freed.
     * One slot: all keys are in one overflow list. */

    ov_dict_config config = ov_dict_string_key_config(1);
    config.value.data_function = ov_data_string_data_functions();

    ov_dict *dict = ov_dict_create(config);
    testrun(dict);
    DefaultDict *d = AS_DEFAULT_DICT(dict);

    struct delete_other_ctx ctx = {.dict = dict};

    for (size_t round = 0; round < 2; round++) {

        for (size_t i = 0; i < 20; i++) {

            char key[20] = {0};
            snprintf(key, sizeof(key), "key%zu", i);
            testrun(ov_dict_set(dict, strdup(key), strdup("value"), NULL));
        }

        testrun(20 == ov_dict_count(dict));

        ctx.visited = 0;
        ctx.clear = (1 == round);
        testrun(ov_dict_for_each(dict, &ctx, delete_others));

        /* Only the first pair is visited, all others are gone. */
        testrun(1 == ctx.visited);
        testrun(0 == ov_dict_count(dict));
        testrun(ov_dict_is_empty(dict));
        testrun(0 == d->removed);
        testrun(NULL == d->buckets[0]);
        testrun(NULL == ov_dict_get(dict, "key1"));
    }

    /* A key removed and set again during the iteration is found once. */

    testrun(ov_dict_set(dict, strdup("a"), strdup("1"), NULL));
    d->iterating++;
    testrun(ov_dict_del(dict, "a"));
    testrun(!ov_dict_is_set(dict, "a"));
    testrun(0 == ov_dict_count(dict));
    testrun(ov_dict_set(dict, strdup("a"), strdup("2"), NULL));
    testrun(1 == ov_dict_count(dict));
    testrun(0 == strcmp("2", ov_dict_get(dict, "a")));
    /* Freeing from within an iteration is refused. */
    testrun(dict == ov_dict_free(dict));
    d->iterating--;
    dict_purge_removed(d);
    testrun(0 == d->removed);
    testrun(1 == ov_dict_count(dict));
    testrun(0 == strcmp("2", ov_dict_get(dict, "a")));

    testrun(NULL == ov_dict_free(dict));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct rehash_iter_ctx {
    ov_dict *dict;
    size_t visited;
    bool inserted;
};

static bool insert_during_for_each(const void *key, void *val, void *data) {

    if (!key)
        return true;

    (void)val;
    struct rehash_iter_ctx *ctx = (struct rehash_iter_ctx *)data;
    ctx->visited++;

    if (!ctx->inserted) {
        ctx->inserted = true;
        // Insert enough entries during iteration to exceed current capacity;
        // rehashing must be deferred safely while iterating.
        for (int i = 0; i < 16; i++) {
            char buf[32] = {0};
            snprintf(buf, sizeof(buf), "during_%d", i);
            if (!ov_dict_set(ctx->dict, strdup(buf), (void *)(intptr_t)(i + 1),
                             NULL))
                return false;
        }
    }

    return true;
}

static int test_ov_dict_rehash_and_siphash(void) {

    const size_t total = 5000;
    ov_dict_config cfg = ov_dict_string_key_config(1);
    ov_dict *dict = ov_dict_create(cfg);
    testrun(dict);

    DefaultDict *d = AS_DEFAULT_DICT(dict);
    testrun(d);
    testrun(1 == dict->config.slots);
    testrun(1 == d->capacity);
    testrun(0 == ov_dict_count(dict));
    testrun(ov_dict_is_empty(dict));

    char key[32] = {0};
    for (size_t i = 0; i < total; i++) {
        snprintf(key, sizeof(key), "key_%05zu", i);
        testrun(ov_dict_set(dict, strdup(key), (void *)(uintptr_t)(i + 1),
                            NULL));
    }

    // Config slots remain untouched while internal table dynamically grew.
    testrun(1 == dict->config.slots);
    testrun(d->capacity >= total);
    testrun((int64_t)total == ov_dict_count(dict));
    testrun(!ov_dict_is_empty(dict));

    // Verify keyed 64-bit SipHash distributes well beyond 256 buckets
    // (old 8-bit Pearson hash capped occupied buckets at <= 256).
    size_t occupied_buckets = 0;
    for (size_t i = 0; i < d->capacity; i++) {
        if (d->buckets[i])
            occupied_buckets++;
    }
    testrun(occupied_buckets > 1000);

    // Verify all keys resolve accurately and updates do not inflate count.
    for (size_t i = 0; i < total; i++) {
        snprintf(key, sizeof(key), "key_%05zu", i);
        testrun((void *)(uintptr_t)(i + 1) == ov_dict_get(dict, key));
    }
    testrun(ov_dict_set(dict, strdup("key_00042"), (void *)(uintptr_t)99999,
                        NULL));
    testrun((int64_t)total == ov_dict_count(dict));
    testrun((void *)(uintptr_t)99999 == ov_dict_get(dict, "key_00042"));

    // Delete half and verify O(1) count and lookups.
    for (size_t i = 0; i < total; i += 2) {
        snprintf(key, sizeof(key), "key_%05zu", i);
        testrun(ov_dict_del(dict, key));
    }
    testrun((int64_t)(total / 2) == ov_dict_count(dict));
    for (size_t i = 0; i < total; i++) {
        snprintf(key, sizeof(key), "key_%05zu", i);
        if (i % 2 == 0) {
            testrun(NULL == ov_dict_get(dict, key));
        } else {
            testrun((void *)(uintptr_t)(i + 1) == ov_dict_get(dict, key));
        }
    }

    // Clear must shrink overgrown table back to configured slot count.
    testrun(ov_dict_clear(dict));
    testrun(0 == ov_dict_count(dict));
    testrun(ov_dict_is_empty(dict));
    testrun(1 == d->capacity);

    // Safe re-entrancy: inserting inside for_each skips rehash while iterating,
    // then rehashes on the next insert outside for_each.
    testrun(ov_dict_set(dict, strdup("seed_0"), (void *)1, NULL));
    size_t cap_before = d->capacity;
    struct rehash_iter_ctx ctx = {
        .dict = dict, .visited = 0, .inserted = false};
    testrun(ov_dict_for_each(dict, &ctx, insert_during_for_each));
    testrun(ctx.inserted);
    testrun(ctx.visited >= 1);
    testrun(17 == ov_dict_count(dict));
    testrun(cap_before == d->capacity);

    testrun(ov_dict_set(dict, strdup("after_iter"), (void *)99, NULL));
    testrun(18 == ov_dict_count(dict));
    testrun(d->capacity > cap_before);
    testrun((void *)99 == ov_dict_get(dict, "after_iter"));
    testrun((void *)1 == ov_dict_get(dict, "seed_0"));
    testrun((void *)16 == ov_dict_get(dict, "during_15"));

    testrun(NULL == ov_dict_free(dict));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Re-entrant destructors: they do not free anything (keys and values of
 * the tests are static), so wrong behaviour is counted instead of crashing. */

struct reentrant_ctx {
    ov_dict *dict;
    const char *key;
    size_t key_free_calls;
    size_t value_free_calls;
    int depth;
    bool delete_again;
    int64_t count_seen_by_key_free;
    bool key_set_seen_by_key_free;
    bool key_set_seen_by_value_free;
    void *value_seen_by_value_free;
};

static struct reentrant_ctx g_reentrant = {0};

static void *reentrant_key_free(void *key) {

    g_reentrant.key_free_calls++;

    if ((0 == g_reentrant.dict) || (0 < g_reentrant.depth))
        return NULL;

    g_reentrant.depth++;
    g_reentrant.count_seen_by_key_free = ov_dict_count(g_reentrant.dict);
    g_reentrant.key_set_seen_by_key_free =
        ov_dict_is_set(g_reentrant.dict, key);
    if (g_reentrant.delete_again)
        ov_dict_del(g_reentrant.dict, key);
    g_reentrant.depth--;

    return NULL;
}

static void *reentrant_value_free(void *value) {

    UNUSED(value);
    g_reentrant.value_free_calls++;

    if ((0 == g_reentrant.dict) || (0 == g_reentrant.key))
        return NULL;

    g_reentrant.key_set_seen_by_value_free =
        ov_dict_is_set(g_reentrant.dict, g_reentrant.key);
    g_reentrant.value_seen_by_value_free =
        ov_dict_get(g_reentrant.dict, g_reentrant.key);

    return NULL;
}

static bool delete_key_a(const void *key, void *value, void *data) {

    UNUSED(value);

    if (0 == strcmp("a", key))
        return ov_dict_del(data, "a");

    return true;
}

static bool clear_dict(const void *key, void *value, void *data) {

    UNUSED(key);
    UNUSED(value);
    return ov_dict_clear(data);
}

int check_dict_reentrant_destructors(void) {

    /* Regression (97174b16): dict_pair_drop and dict_pair_replace_value
     * call the destructors of the user AFTER the dict is updated: a
     * destructor using the dict again does not find the pair it is called
     * for. */

    char key_a[] = "a";
    char key_b[] = "b";
    char key_c[] = "c";
    char val_1[] = "1";
    char val_2[] = "2";

    ov_dict_config config = ov_dict_string_key_config(1);
    config.key.data_function = (ov_data_function){.free = reentrant_key_free};
    config.value.data_function =
        (ov_data_function){.free = reentrant_value_free};

    ov_dict *dict = ov_dict_create(config);
    testrun(dict);
    DefaultDict *d = AS_DEFAULT_DICT(dict);

    testrun(ov_dict_set(dict, key_a, val_1, NULL));
    testrun(ov_dict_set(dict, key_b, val_1, NULL));
    testrun(ov_dict_set(dict, key_c, val_1, NULL));
    testrun(3 == ov_dict_count(dict));

    /* (1) del outside of an iteration: the key destructor sees the dict
     * without the pair: d->count is decremented before the key is freed,
     * the destructor sees 2 entries. */

    g_reentrant = (struct reentrant_ctx){.dict = dict};
    testrun(ov_dict_del(dict, "c"));
    testrun(1 == g_reentrant.key_free_calls);
    testrun(1 == g_reentrant.value_free_calls);
    testrun(2 == g_reentrant.count_seen_by_key_free);
    testrun(!g_reentrant.key_set_seen_by_key_free);
    testrun(2 == ov_dict_count(dict));

    /* (2) del within an iteration, the key destructor deletes its key
     * again. The pair stays linked while iterating, but is marked removed
     * first: it is not found a second time, the destructor is called once
     * (no double free) and d->count decremented once. */

    g_reentrant = (struct reentrant_ctx){.dict = dict, .delete_again = true};
    testrun(ov_dict_for_each(dict, dict, delete_key_a));
    testrun(1 == g_reentrant.key_free_calls);
    testrun(1 == g_reentrant.value_free_calls);
    testrun(!g_reentrant.key_set_seen_by_key_free);
    testrun(1 == g_reentrant.count_seen_by_key_free);
    testrun(1 == ov_dict_count(dict));
    testrun(1 == d->count);
    testrun(0 == d->removed);
    testrun(!ov_dict_is_set(dict, "a"));
    testrun(val_1 == ov_dict_get(dict, "b"));

    /* (3) clear within an iteration: the value destructor does not find
     * the pair of its value any more: the pair is marked removed first,
     * get does not return the value which is about to be freed. */

    g_reentrant = (struct reentrant_ctx){.dict = dict, .key = "b"};
    g_reentrant.value_seen_by_value_free = dict;
    g_reentrant.key_set_seen_by_value_free = true;
    testrun(ov_dict_for_each(dict, dict, clear_dict));
    testrun(1 == g_reentrant.key_free_calls);
    testrun(1 == g_reentrant.value_free_calls);
    testrun(!g_reentrant.key_set_seen_by_value_free);
    testrun(NULL == g_reentrant.value_seen_by_value_free);
    testrun(0 == ov_dict_count(dict));
    testrun(ov_dict_is_empty(dict));

    /* (4) replace a value: the destructor of the old value finds the NEW
     * value at the key: it is stored before the destructor is called, get
     * never hands out the value being freed. */

    testrun(ov_dict_set(dict, key_a, val_1, NULL));

    g_reentrant = (struct reentrant_ctx){.dict = dict, .key = "a"};
    testrun(ov_dict_set(dict, key_a, val_2, NULL));
    testrun(1 == g_reentrant.value_free_calls);
    testrun(0 == g_reentrant.key_free_calls);
    testrun(g_reentrant.key_set_seen_by_value_free);
    testrun(val_2 == g_reentrant.value_seen_by_value_free);
    testrun(val_2 == ov_dict_get(dict, "a"));
    testrun(1 == ov_dict_count(dict));

    // replaced handed out: no destructor at all
    void *replaced = NULL;
    g_reentrant = (struct reentrant_ctx){.dict = dict, .key = "a"};
    testrun(ov_dict_set(dict, key_a, val_1, &replaced));
    testrun(val_2 == replaced);
    testrun(0 == g_reentrant.value_free_calls);
    testrun(val_1 == ov_dict_get(dict, "a"));

    g_reentrant = (struct reentrant_ctx){0};
    testrun(NULL == ov_dict_free(dict));
    testrun(1 == g_reentrant.key_free_calls);
    testrun(1 == g_reentrant.value_free_calls);

    g_reentrant = (struct reentrant_ctx){0};
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct setting_ctx {

    ov_dict *dict;
    size_t sets;  // keys still to be set by the destructor
    size_t frees; // values freed
    intptr_t next_key;
};

static struct setting_ctx g_setting = {0};

static char g_setting_value[] = "set while freed";

static void *setting_value_free(void *value) {

    UNUSED(value);
    g_setting.frees++;

    if (!g_setting.dict || (0 == g_setting.sets))
        return NULL;

    g_setting.sets--;
    ov_dict_set(g_setting.dict, (void *)g_setting.next_key++, g_setting_value,
                NULL);

    return NULL;
}

int check_dict_clear_with_destructor_setting_keys(void) {

    /* clear set the count to 0 after the destructors ran: a pair set by a
     * destructor in a bucket already walked stayed in the dict, counted 0.
     * Its delete made the count wrap to SIZE_MAX. */

    for (size_t keys = 1; keys < 40; keys += 7) {

        for (size_t sets = 0; sets < 4; sets++) {

            ov_dict_config config = ov_dict_intptr_key_config(1);
            config.value.data_function.free = setting_value_free;

            ov_dict *dict = ov_dict_create(config);
            testrun(dict);
            DefaultDict *d = AS_DEFAULT_DICT(dict);
            testrun(d);

            for (size_t i = 1; i <= keys; i++)
                testrun(ov_dict_set(dict, (void *)(intptr_t)i, "x", NULL));

            testrun((int64_t)keys == ov_dict_count(dict));

            g_setting = (struct setting_ctx){
                .dict = dict, .sets = sets, .next_key = 1000};

            /* What was there before is cleared, the keys set meanwhile
             * stay, and are counted: one per destructor call. */
            const size_t set = (sets < keys) ? sets : keys;

            testrun(ov_dict_clear(dict));
            testrun(keys == g_setting.frees);
            testrun((int64_t)set == ov_dict_count(dict));
            testrun(set == d->count);
            testrun(0 == d->removed);
            testrun((0 == set) == ov_dict_is_empty(dict));

            for (size_t i = 1; i <= keys; i++)
                testrun(!ov_dict_is_set(dict, (void *)(intptr_t)i));

            for (size_t i = 0; i < set; i++) {
                testrun(g_setting_value ==
                        ov_dict_get(dict, (void *)(intptr_t)(1000 + i)));
            }

            // the delete of each counts down to 0, no wrap
            g_setting.dict = NULL;
            for (size_t i = 0; i < set; i++)
                testrun(ov_dict_del(dict, (void *)(intptr_t)(1000 + i)));

            testrun(0 == ov_dict_count(dict));
            testrun(ov_dict_is_empty(dict));

            // and free frees the keys set by destructors while freeing
            testrun(ov_dict_set(dict, (void *)(intptr_t)1, "x", NULL));
            g_setting.dict = dict;
            g_setting.sets = sets;
            g_setting.frees = 0;
            testrun(NULL == ov_dict_free(dict));
            testrun(1 + sets == g_setting.frees);
        }
    }

    g_setting.dict = NULL;
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_dict *g_resetting_dict = NULL;
static size_t g_resetting_keys = 0;
static size_t g_resetting_frees = 0;
static char g_resetting_value[] = "set again while cleared";

static void *resetting_value_free(void *value) {

    UNUSED(value);
    g_resetting_frees++;

    ov_dict *dict = g_resetting_dict;
    if (!dict)
        return NULL;

    // once only: the sets below free values as well
    g_resetting_dict = NULL;

    for (size_t i = 1; i <= g_resetting_keys; i++)
        ov_dict_set(dict, (void *)(intptr_t)i, g_resetting_value, NULL);

    return NULL;
}

int check_dict_clear_with_destructor_setting_existing_keys(void) {

    /* A destructor which sets a key the clear has not dropped yet only
     * replaced its value, and the clear dropped the key afterwards:
     * "keys set during a clear stay" held for new keys only. */

    for (size_t keys = 1; keys < 40; keys += 3) {

        ov_dict_config config = ov_dict_intptr_key_config(1);
        config.value.data_function.free = resetting_value_free;

        ov_dict *dict = ov_dict_create(config);
        testrun(dict);
        DefaultDict *d = AS_DEFAULT_DICT(dict);
        testrun(d);

        for (size_t i = 1; i <= keys; i++)
            testrun(ov_dict_set(dict, (void *)(intptr_t)i, "x", NULL));

        g_resetting_dict = dict;
        g_resetting_keys = keys;
        g_resetting_frees = 0;

        testrun(ov_dict_clear(dict));

        // all keys were set during the clear: all stay, with the new value
        testrun((int64_t)keys == ov_dict_count(dict));
        testrun(keys == d->count);
        testrun(0 == d->removed);

        for (size_t i = 1; i <= keys; i++) {
            testrun(g_resetting_value ==
                    ov_dict_get(dict, (void *)(intptr_t)i));
        }

        // each old value freed once: dropped or replaced
        testrun(keys == g_resetting_frees);

        // the next clear drops them (the destructor sets nothing any more)
        testrun(ov_dict_clear(dict));
        testrun(0 == ov_dict_count(dict));
        testrun(NULL == ov_dict_free(dict));
    }

    g_resetting_dict = NULL;
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_dict *g_key_free_dict = NULL;
static void *g_key_free_found = NULL;
static size_t g_key_free_calls = 0;

static void *probing_key_free(void *key) {

    g_key_free_calls++;

    if (!key)
        return NULL;

    // the key is gone from here on, whatever its memory still holds
    memset(key, 0, strlen(key));

    ov_dict *dict = g_key_free_dict;
    g_key_free_dict = NULL;

    if (dict) {
        g_key_free_found = ov_dict_get(dict, "key");
        // and a set of another key, which may grow the table
        for (size_t i = 0; i < 20; i++) {
            char name[16] = {0};
            snprintf(name, sizeof(name), "other%zu", i);
            ov_dict_set(dict, strdup(name), "other", NULL);
        }
    }

    free(key);
    return NULL;
}

int check_dict_replace_key_destructor_uses_dict(void) {

    /* On a replace the pair holds the new key before the destructor of
     * the old key runs: a get or set of the same dict by the destructor
     * never compares with the key being freed. */

    ov_dict_config config = ov_dict_string_key_config(1);
    config.key.data_function.free = probing_key_free;

    ov_dict *dict = ov_dict_create(config);
    testrun(dict);

    testrun(ov_dict_set(dict, strdup("key"), "old", NULL));

    g_key_free_dict = dict;
    g_key_free_found = NULL;
    g_key_free_calls = 0;

    void *replaced = NULL;
    testrun(ov_dict_set(dict, strdup("key"), "new", &replaced));
    testrun(1 == g_key_free_calls);
    testrun(0 == strcmp("old", replaced));

    // the destructor found the pair under its new key, with its new value
    testrun(NULL != g_key_free_found);
    testrun(0 == strcmp("new", g_key_free_found));

    testrun(21 == ov_dict_count(dict));
    testrun(0 == strcmp("new", ov_dict_get(dict, "key")));
    testrun(0 == strcmp("other", ov_dict_get(dict, "other19")));

    g_key_free_dict = NULL;
    testrun(NULL == ov_dict_free(dict));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t g_copies = 0;

static void *copy_once(void **destination, const void *source) {

    if (1 < ++g_copies)
        return NULL;

    return ov_data_string_copy(destination, source);
}

int check_dict_copy_to_itself(void) {

    /* ov_dict_copy(&d, d) is refused: clearing the destination, which is
     * the source, would empty d and return it as its copy. */

    ov_dict_config config = ov_dict_string_key_config(4);
    config.value.data_function = ov_data_string_data_functions();

    ov_dict *dict = ov_dict_create(config);
    testrun(dict);

    testrun(ov_dict_set(dict, strdup("a"), strdup("1"), NULL));
    testrun(ov_dict_set(dict, strdup("b"), strdup("2"), NULL));

    void *same = dict;
    testrun(NULL == ov_dict_copy(&same, dict));
    testrun(same == dict);
    testrun(2 == ov_dict_count(dict));
    testrun(0 == strcmp("1", ov_dict_get(dict, "a")));
    testrun(0 == strcmp("2", ov_dict_get(dict, "b")));

    // another destination: still a copy
    void *copy = NULL;
    testrun(copy == NULL);
    testrun(NULL != ov_dict_copy(&copy, dict));
    testrun(2 == ov_dict_count(copy));
    testrun(0 == strcmp("2", ov_dict_get(copy, "b")));
    testrun(ov_dict_get(copy, "b") != ov_dict_get(dict, "b"));

    /* The copy of the second value fails: the first pair is taken out of
     * the destination again, no part of the source is left there. */
    dict->config.value.data_function.copy = copy_once;
    g_copies = 0;
    testrun(NULL == ov_dict_copy(&copy, dict));
    testrun(2 == g_copies);
    testrun(ov_dict_is_empty(copy));

    testrun(NULL == ov_dict_free(copy));
    testrun(NULL == ov_dict_free(dict));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool refuse_xx(const void *data) {

    return (NULL == data) || (0 != strcmp("xx", data));
}

static bool three_calls_for_each(ov_dict *self, void *data,
                                 bool (*function)(const void *key, void *value,
                                                  void *data)) {
    UNUSED(self);

    for (intptr_t i = 1; i < 4; i++) {
        if (!function((void *)i, NULL, data))
            return false;
    }
    return true;
}

int check_dict_foreign_type_and_broken_state(void) {

    char value[] = "value";

    ov_dict_config config = ov_dict_string_key_config(4);
    ov_dict *dict = ov_dict_create(config);
    testrun(dict);
    DefaultDict *d = AS_DEFAULT_DICT(dict);
    testrun(d);

    testrun(ov_dict_set(dict, strdup("key"), value, NULL));
    testrun(1 == ov_dict_count(dict));

    /* A dict of some other implementation (other type) is no DefaultDict:
     * none of the default functions touches it. */

    dict->type = 0x1234;

    testrun(!ov_dict_is_set(dict, "key"));
    testrun(!impl_dict_is_empty(dict));
    testrun(!impl_dict_clear(dict));
    testrun(dict == impl_dict_free(dict));
    testrun(NULL == impl_dict_get(dict, "key"));
    testrun(!impl_dict_set(dict, "other", value, NULL));
    testrun(NULL == impl_dict_remove(dict, "key"));
    testrun(!impl_dict_for_each(dict, NULL, dummy_for_each));
    testrun(NULL == impl_dict_get_keys(dict, NULL));
    testrun(NULL == dict_load_factor(dict));
    testrun(!ov_dict_dump_load_factor(stdout, dict));
    // counted over for_each, which fails here
    testrun(-1 == ov_dict_count(dict));
    // ... and with the for_each of the other implementation
    dict->for_each = three_calls_for_each;
    testrun(3 == ov_dict_count(dict));
    dict->for_each = impl_dict_for_each;

    dict->type = IMPL_DEFAULT_DICT_TYPE;
    testrun(1 == ov_dict_count(dict));
    testrun(value == ov_dict_get(dict, "key"));

    // no dict at all
    testrun(-1 == ov_dict_count(NULL));
    testrun(!impl_dict_clear(NULL));
    testrun(NULL == impl_dict_free(NULL));
    testrun(!impl_dict_del(NULL, "key"));
    testrun(NULL == impl_dict_get_keys(NULL, NULL));
    testrun(!ov_dict_dump_load_factor(NULL, dict));
    testrun(!ov_dict_dump_load_factor(stdout, NULL));

    /* A dict without buckets, or without capacity, is refused. */

    dict_pair **buckets = d->buckets;
    d->buckets = NULL;

    testrun(!ov_dict_is_set(dict, "key"));
    testrun(-1 == ov_dict_count(dict));
    testrun(!impl_dict_is_empty(dict));
    testrun(!impl_dict_clear(dict));
    testrun(NULL == impl_dict_get(dict, "key"));
    testrun(!impl_dict_set(dict, "other", value, NULL));
    testrun(NULL == impl_dict_remove(dict, "key"));
    testrun(!impl_dict_for_each(dict, NULL, dummy_for_each));
    testrun(NULL == dict_load_factor(dict));
    // free needs clear, which fails: the dict stays
    testrun(dict == impl_dict_free(dict));

    d->buckets = buckets;

    size_t capacity = d->capacity;
    d->capacity = 0;
    testrun(!ov_dict_is_set(dict, "key"));
    testrun(NULL == impl_dict_get(dict, "key"));
    testrun(!impl_dict_set(dict, "other", value, NULL));
    testrun(NULL == impl_dict_remove(dict, "key"));
    d->capacity = capacity;

    testrun(ov_dict_is_set(dict, "key"));

    /* An invalid config: no hash can be calculated. */

    void *match = dict->config.key.match;
    dict->config.key.match = NULL;
    uint64_t hash = 0;
    testrun(!dict_calculate_hash(dict, "key", &hash));
    testrun(!ov_dict_is_set(dict, "key"));
    testrun(NULL == impl_dict_get(dict, "key"));
    testrun(!impl_dict_set(dict, "other", value, NULL));
    testrun(NULL == impl_dict_remove(dict, "key"));
    testrun(!ov_dict_dump(stdout, dict));
    void *copy = NULL;
    testrun(NULL == ov_dict_copy(&copy, dict));
    testrun(NULL == copy);
    dict->config.key.match = match;

    testrun(!dict_calculate_hash(NULL, "key", &hash));
    testrun(!dict_calculate_hash(dict, "key", NULL));
    testrun(dict_calculate_hash(dict, NULL, &hash));
    testrun(0 == hash);

    testrun(1 == ov_dict_count(dict));
    testrun(value == ov_dict_get(dict, "key"));

    /* Input validation of keys and values. */

    dict->config.key.validate_input = refuse_xx;
    testrun(!ov_dict_set(dict, "xx", value, NULL));
    testrun(!ov_dict_is_set(dict, "xx"));
    testrun(ov_dict_set(dict, strdup("ok"), value, NULL));
    dict->config.key.validate_input = NULL;
    dict->config.value.validate_input = refuse_xx;
    testrun(!ov_dict_set(dict, "new", "xx", NULL));
    testrun(!ov_dict_is_set(dict, "new"));
    // a refused value leaves the stored value alone
    testrun(!ov_dict_set(dict, "ok", "xx", NULL));
    testrun(value == ov_dict_get(dict, "ok"));
    dict->config.value.validate_input = NULL;
    testrun(2 == ov_dict_count(dict));

    /* Rehash limits. */

    testrun(!dict_rehash(NULL, 100));
    testrun(!dict_rehash(d, d->capacity));
    testrun(!dict_rehash(d, d->capacity - 1));
    testrun(!dict_rehash(d, SIZE_MAX));
    testrun(capacity == d->capacity);
    testrun(dict_rehash(d, capacity * 4));
    testrun(capacity * 4 == d->capacity);
    testrun(value == ov_dict_get(dict, "key"));
    testrun(value == ov_dict_get(dict, "ok"));
    testrun(2 == ov_dict_count(dict));

    /* The helpers of count and get_keys. */

    intptr_t counter = -1;
    testrun(!count_keys("key", value, NULL));
    testrun(!count_keys("key", NULL, NULL));
    testrun(!count_keys("key", value, &counter));
    testrun(-1 == counter);
    counter = 4;
    testrun(count_keys(NULL, NULL, &counter));
    testrun(5 == counter);

    struct data_container container = {.value = value, .list = NULL};
    testrun(check_value_at_key("key", NULL, NULL));
    testrun(!check_value_at_key("key", value, NULL));
    testrun(!check_value_at_key("key", value, &container));
    testrun(!key_collector("key", value, NULL));
    testrun(!key_collector("key", value, &container));

    container.list = ov_list_create((ov_list_config){0});
    testrun(container.list);
    char other[] = "other";
    testrun(check_value_at_key("key", other, &container));
    testrun(0 == ov_list_count(container.list));
    testrun(check_value_at_key("key", value, &container));
    testrun(1 == ov_list_count(container.list));
    testrun(key_collector("key2", NULL, &container));
    testrun(2 == ov_list_count(container.list));
    container.list = ov_list_free(container.list);

    testrun(NULL == ov_dict_free(dict));

    /* Keys of all lengths up to two SipHash blocks are found again, and
     * only those. */

    dict = ov_dict_create(ov_dict_string_key_config(8));
    testrun(dict);

    char keys[18][20] = {{0}};
    for (size_t len = 0; len < 18; len++) {
        memset(keys[len], 'k', len);
        testrun(ov_dict_set(dict, strdup(keys[len]), (void *)(len + 1), NULL));
    }
    testrun(18 == ov_dict_count(dict));
    for (size_t len = 0; len < 18; len++) {
        testrun((void *)(len + 1) == ov_dict_get(dict, keys[len]));
    }
    testrun(NULL == ov_dict_get(dict, "kkkkkkkkkkkkkkkkkkkkk"));
    testrun(NULL == ov_dict_get(dict, "kkkl"));
    for (size_t len = 0; len < 18; len += 2) {
        testrun((void *)(len + 1) == ov_dict_remove(dict, keys[len]));
        testrun(NULL == ov_dict_remove(dict, keys[len]));
    }
    testrun(9 == ov_dict_count(dict));
    testrun(NULL == ov_dict_free(dict));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static char *dump_to_string(bool (*dump)(FILE *, const void *),
                            const void *data, bool *result) {

    FILE *file = tmpfile();
    if (!file)
        return NULL;

    *result = dump(file, data);

    long size = ftell(file);
    rewind(file);

    char *out = calloc(1, (size_t)size + 1);
    if (out && (size > 0) && (1 != fread(out, (size_t)size, 1, file))) {
        free(out);
        out = NULL;
    }

    fclose(file);
    return out;
}

static bool dump_load(FILE *stream, const void *dict) {
    return ov_dict_dump_load_factor(stream, dict);
}

static bool failing_dump(FILE *stream, const void *data) {
    UNUSED(stream);
    UNUSED(data);
    return false;
}

static void *counting_free(void *data) {
    g_reentrant.key_free_calls++;
    free(data);
    return NULL;
}

int check_dict_dump_content_and_copy(void) {

    ov_dict_config config = ov_dict_string_key_config(4);
    ov_dict *dict = ov_dict_create(config);
    testrun(dict);

    char value[] = "some_value";
    testrun(ov_dict_set(dict, strdup("with_value"), value, NULL));
    testrun(ov_dict_set(dict, strdup("without"), NULL, NULL));

    /* No value dump function: the pointer of the value is written. */

    char expect[100] = {0};
    bool ok = false;
    char *out = dump_to_string(ov_dict_dump, dict, &ok);
    testrun(out);
    testrun(ok);
    testrun(strstr(out, "with 2 entries"));
    testrun(strstr(out, "key:\twith_value"));
    testrun(strstr(out, "key:\twithout"));
    testrun(strstr(out, "val:\t(null)"));
    snprintf(expect, sizeof(expect), "val:\t%p\n", (void *)value);
    testrun(strstr(out, expect));
    testrun(!strstr(out, "some_value"));
    free(out);

    /* With value dump function the content is written. */

    dict->config.value.data_function.dump = ov_data_string_dump;
    out = dump_to_string(ov_dict_dump, dict, &ok);
    testrun(out);
    testrun(ok);
    testrun(strstr(out, "val:\tsome_value"));
    testrun(strstr(out, "val:\t(null)"));
    snprintf(expect, sizeof(expect), "%p", (void *)value);
    testrun(!strstr(out, expect));
    free(out);

    /* A failing dump function fails the dump. */

    dict->config.value.data_function.dump = failing_dump;
    out = dump_to_string(ov_dict_dump, dict, &ok);
    testrun(!ok);
    free(out);

    dict->config.value.data_function.dump = NULL;
    dict->config.key.data_function.dump = failing_dump;
    out = dump_to_string(ov_dict_dump, dict, &ok);
    testrun(!ok);
    free(out);

    /* Without key dump function only the header is written. */

    dict->config.key.data_function.dump = NULL;
    out = dump_to_string(ov_dict_dump, dict, &ok);
    testrun(out);
    testrun(ok);
    testrun(strstr(out, "with 2 entries"));
    testrun(!strstr(out, "key:"));
    free(out);

    struct dump_data dd = {.stream = stdout, .dict = dict};
    testrun(dump_dict_content(NULL, value, NULL));
    testrun(!dump_dict_content("key", value, NULL));
    // no key dump function
    testrun(!dump_dict_content("key", value, &dd));
    dd.stream = NULL;
    testrun(!dump_dict_content("key", value, &dd));
    dd = (struct dump_data){.stream = stdout, .dict = NULL};
    testrun(!dump_dict_content("key", value, &dd));

    /* No dict to dump. */

    char no_dict[sizeof(ov_dict)] = {0};
    testrun(!ov_dict_dump(stdout, no_dict));

    /* The load factor lists the used slots and the sum of the items. */

    out = dump_to_string(dump_load, dict, &ok);
    testrun(out);
    testrun(ok);
    DefaultDict *dd_load = AS_DEFAULT_DICT(dict);
    testrun(dd_load);
    snprintf(expect, sizeof(expect), "DICT with %zu items LOAD",
             dd_load->capacity);
    testrun(strstr(out, expect));
    testrun(strstr(out, "items 2 average per slot 0"));
    free(out);

    testrun(NULL == ov_dict_free(dict));

    /* intptr keys are dumped as numbers. */

    testrun(!intptr_dump(NULL, (void *)(intptr_t)17));

    dict = ov_dict_create(ov_dict_intptr_key_config(1));
    testrun(dict);
    testrun(ov_dict_set(dict, (void *)(intptr_t)-17, value, NULL));
    testrun(ov_dict_set(dict, (void *)(intptr_t)4711, NULL, NULL));
    out = dump_to_string(ov_dict_dump, dict, &ok);
    testrun(out);
    testrun(ok);
    testrun(strstr(out, "key:\t-17val:\t"));
    testrun(strstr(out, "key:\t4711val:\t(null)"));
    free(out);

    // one slot configured, grown to 8 with the second key: each used slot
    // is listed with the number of its items
    DefaultDict *dd_int = AS_DEFAULT_DICT(dict);
    testrun(dd_int);
    testrun(8 == dd_int->capacity);
    out = dump_to_string(dump_load, dict, &ok);
    testrun(out);
    testrun(ok);
    testrun(strstr(out, "DICT with 8 items LOAD"));
    size_t listed = 0;
    for (size_t i = 0; i < dd_int->capacity; i++) {
        size_t items = 0;
        for (dict_pair *pair = dd_int->buckets[i]; pair; pair = pair->next)
            items++;
        snprintf(expect, sizeof(expect), "\n%zu %zu\n", i, items);
        if (0 == items) {
            snprintf(expect, sizeof(expect), "\n%zu 0\n", i);
            testrun(!strstr(out, expect));
        } else {
            testrun(strstr(out, expect));
            listed += items;
        }
    }
    testrun(2 == listed);
    testrun(strstr(out, "items 2 average per slot 0"));
    free(out);

    // intptr keys have no copy function: no copy
    void *copy = NULL;
    testrun(NULL == ov_dict_copy(&copy, dict));
    testrun(NULL == copy);
    testrun(NULL == ov_dict_free(dict));

    /* Copy: a failing value copy frees the key copied before, a preset
     * destination which is no dict is refused and left alone. */

    config = ov_dict_string_key_config(4);
    config.value.data_function = ov_data_string_data_functions();
    dict = ov_dict_create(config);
    testrun(dict);
    testrun(ov_dict_set(dict, strdup("key"), strdup("val"), NULL));

    char not_a_dict[sizeof(ov_dict)] = {0};
    copy = not_a_dict;
    testrun(NULL == ov_dict_copy(&copy, dict));
    testrun(not_a_dict == copy);
    testrun(NULL == ov_dict_copy(NULL, dict));
    copy = NULL;
    testrun(NULL == ov_dict_copy(&copy, not_a_dict));
    testrun(NULL == copy);

    // value without copy function
    dict->config.value.data_function.copy = NULL;
    testrun(NULL == ov_dict_copy(&copy, dict));
    testrun(NULL == copy);

    ov_dict_config target_config = config;
    target_config.key.data_function.free = counting_free;
    target_config.value.data_function.copy = failing_copy;
    ov_dict *target = ov_dict_create(target_config);
    testrun(target);

    g_reentrant = (struct reentrant_ctx){0};
    failing_copy_called = false;
    testrun(!copy_dict_content("key", "val", target));
    testrun(failing_copy_called);
    testrun(1 == g_reentrant.key_free_calls);
    testrun(0 == ov_dict_count(target));

    // key 0 is skipped
    testrun(copy_dict_content(NULL, "val", target));
    testrun(0 == ov_dict_count(target));

    // a value which is not set is not copied
    failing_copy_called = false;
    testrun(copy_dict_content("key", NULL, target));
    testrun(!failing_copy_called);
    testrun(1 == ov_dict_count(target));
    testrun(ov_dict_is_set(target, "key"));
    testrun(NULL == ov_dict_get(target, "key"));

    // the target refuses the pair: the copies of key and value are freed
    target->config.value.data_function.copy = ov_data_string_copy;
    target->config.value.data_function.free = counting_free;
    target->config.key.validate_input = refuse_xx;
    g_reentrant = (struct reentrant_ctx){0};
    testrun(!copy_dict_content("xx", "val", target));
    testrun(2 == g_reentrant.key_free_calls);
    testrun(1 == ov_dict_count(target));
    target->config.key.validate_input = NULL;

    // a successful copy into the target
    testrun(copy_dict_content("key2", "val2", target));
    testrun(2 == ov_dict_count(target));
    testrun(0 == strcmp("val2", ov_dict_get(target, "key2")));

    g_reentrant = (struct reentrant_ctx){0};
    testrun(NULL == ov_dict_free(target));
    // 2 keys and 2 values (the destructor is also called for value 0)
    testrun(4 == g_reentrant.key_free_calls);
    g_reentrant = (struct reentrant_ctx){0};

    testrun(NULL == ov_dict_free(dict));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_dict_seed_without_random(void) {

    /* Without random bytes the hash key is made up, it is no constant: not
     * the key before, and another one each time */

    // the once of the process must not run while the keys are changed
    ov_dict *dict = ov_dict_create(ov_dict_string_key_config(10));
    testrun(dict);
    testrun(!ov_dict_is_set(dict, "key"));
    dict = ov_dict_free(dict);

    const uint64_t k0 = g_dict_k0;
    const uint64_t k1 = g_dict_k1;

    g_random_fails = true;

    init_dict_seed();
    const uint64_t first0 = g_dict_k0;
    const uint64_t first1 = g_dict_k1;

    init_dict_seed();
    const uint64_t second0 = g_dict_k0;
    const uint64_t second1 = g_dict_k1;

    g_random_fails = false;

    g_dict_k0 = k0;
    g_dict_k1 = k1;

    testrun((k0 != first0) && (k1 != first1));
    testrun((0 != first0) && (0 != first1));
    testrun((first0 != second0) && (first1 != second1));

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
    testrun_test(test_ov_dict_create);
    testrun_test(test_ov_dict_cast);
    testrun_test(test_ov_dict_config_is_valid);
    testrun_test(test_ov_dict_is_valid);
    testrun_test(test_ov_dict_is_set);
    testrun_test(test_ov_dict_count);
    testrun_test(test_ov_dict_set_magic_bytes);
    testrun_test(test_ov_dict_string_key_config);
    testrun_test(test_ov_dict_intptr_key_config);
    testrun_test(test_ov_dict_uint64_key_config);

    OV_DICT_PERFORM_PERFORM_INTERFACE_TESTS(ov_dict_create);

    testrun_test(test_ov_dict_copy);
    testrun_test(test_ov_dict_copy_error_paths);
    testrun_test(test_ov_dict_clear);
    testrun_test(test_ov_dict_free);
    testrun_test(test_ov_dict_dump);
    testrun_test(test_ov_dict_data_functions);

    testrun_test(test_ov_dict_is_empty);
    testrun_test(test_ov_dict_del);
    testrun_test(test_ov_dict_get_keys);
    testrun_test(test_ov_dict_get);
    testrun_test(test_ov_dict_remove);
    testrun_test(test_ov_dict_set);
    testrun_test(test_ov_dict_set_same_pointer);

    testrun_test(test_ov_dict_for_each);
    testrun_test(check_dict_for_each_delete_and_key_zero);
    testrun_test(check_dict_for_each_delete_other_and_clear);
    testrun_test(test_ov_dict_rehash_and_siphash);
    testrun_test(check_dict_reentrant_destructors);
    testrun_test(check_dict_foreign_type_and_broken_state);
    testrun_test(check_dict_dump_content_and_copy);
    testrun_test(check_dict_clear_with_destructor_setting_keys);
    testrun_test(check_dict_clear_with_destructor_setting_existing_keys);
    testrun_test(check_dict_replace_key_destructor_uses_dict);
    testrun_test(check_dict_copy_to_itself);
    testrun_test(check_dict_seed_without_random);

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
