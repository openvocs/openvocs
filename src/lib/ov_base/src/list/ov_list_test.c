/***
  ------------------------------------------------------------------------

  Copyright 2018 German Aerospace Center DLR e.V. (GSOC)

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
    @file           ov_list_test.c
    @author         Markus Toepfer
    @author         Michael Beer

    @date           2018-07-02

    @ingroup        ov_data_structures

    @brief


    ------------------------------------------------------------------------
    */

#include "../../include/ov_list_test_interface.h"
#include "ov_list.c"
#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

int test_ov_list_cast(void) {

    ov_list *list = ov_list_create((ov_list_config){0});
    testrun(list);
    testrun(ov_list_cast(list));
    testrun(list->magic_byte == MAGIC_BYTE);

    uint16_t type = list->type;

    for (int i = 0; i <= 0xFFFF; i++) {

        list->magic_byte = i;

        if (i != MAGIC_BYTE) {
            testrun(!ov_list_cast(list));
        } else {
            testrun(ov_list_cast(list));
        }

        list->magic_byte = MAGIC_BYTE;
        list->type = i;
        testrun(ov_list_cast(list));
    }

    // reset to free all content
    list->magic_byte = MAGIC_BYTE;
    list->type = type;

    testrun(NULL == ov_list_free(list));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_list_create(void) {

    ov_list *list = ov_list_create((ov_list_config){0});

    testrun(list);
    testrun(ov_list_cast(list));

    testrun(list->clear != NULL);
    testrun(list->free != NULL);
    testrun(list->copy != NULL);
    testrun(list->get != NULL);
    testrun(list->set != NULL);
    testrun(list->insert != NULL);
    testrun(list->remove != NULL);
    testrun(list->push != NULL);
    testrun(list->pop != NULL);
    testrun(list->count != NULL);
    testrun(list->for_each != NULL);

    testrun(list->config.item.free == NULL);
    testrun(list->config.item.clear == NULL);
    testrun(list->config.item.copy == NULL);
    testrun(list->config.item.dump == NULL);

    list = list->free(list);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_list_clear(void) {

    ov_list *list = ov_list_create((ov_list_config){0});

    char *str1 = strdup("content1");
    char *str2 = strdup("content2");
    char *str3 = strdup("content3");

    testrun(!ov_list_clear(NULL));
    testrun(0 == list->count(list));
    testrun(ov_list_clear(list));
    testrun(0 == list->count(list));

    // not a list
    list->magic_byte = MAGIC_BYTE + 1;
    testrun(!ov_list_clear(list));
    list->magic_byte = MAGIC_BYTE;
    testrun(ov_list_clear(list));

    // with items
    list->push(list, str1);
    list->push(list, str2);
    list->push(list, str3);
    testrun(3 == list->count(list));
    testrun(ov_list_clear(list));
    testrun(0 == list->count(list));

    // items untouched
    testrun(strcmp(str1, "content1") == 0);
    testrun(strcmp(str2, "content2") == 0);
    testrun(strcmp(str3, "content3") == 0);

    // clear with content free
    list->config.item = ov_data_string_data_functions();
    testrun(list->config.item.free == ov_data_string_free);
    list->push(list, str1);
    list->push(list, str2);
    list->push(list, str3);
    testrun(3 == list->count(list));
    testrun(ov_list_clear(list));
    testrun(0 == list->count(list));

    // check valgrind run for strdup free

    list = list->free(list);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_list_free(void) {

    ov_list *list = ov_list_create((ov_list_config){0});

    char *str1 = strdup("content1");
    char *str2 = strdup("content2");
    char *str3 = strdup("content3");

    testrun(!ov_list_free(NULL));
    testrun(0 == list->count(list));
    testrun(NULL == ov_list_free(list));

    list = ov_list_create((ov_list_config){0});
    // not a list
    list->magic_byte = MAGIC_BYTE + 1;
    testrun(list == ov_list_free(list));
    list->magic_byte = MAGIC_BYTE;
    testrun(NULL == ov_list_free(list));

    // with items
    list = ov_list_create((ov_list_config){0});
    list->push(list, str1);
    list->push(list, str2);
    list->push(list, str3);
    testrun(3 == list->count(list));
    testrun(NULL == ov_list_free(list));

    // items untouched
    testrun(strcmp(str1, "content1") == 0);
    testrun(strcmp(str2, "content2") == 0);
    testrun(strcmp(str3, "content3") == 0);

    // clear with content free
    list = ov_list_create((ov_list_config){0});
    list->config.item = ov_data_string_data_functions();
    testrun(list->config.item.free == ov_data_string_free);
    list->push(list, str1);
    list->push(list, str2);
    list->push(list, str3);
    testrun(3 == list->count(list));
    testrun(NULL == ov_list_free(list));

    // check valgrind run for strdup free

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_list_copy(void) {

    ov_list *list = ov_list_create((ov_list_config){0});
    ov_list *copy = NULL;

    char *str1 = strdup("content1");
    char *str2 = strdup("content2");
    char *str3 = strdup("content3");

    testrun(!ov_list_copy(NULL, NULL));
    testrun(!ov_list_copy((void **)&copy, NULL));
    testrun(!ov_list_copy(NULL, list));

    // no item copy config (empty): the list made for the copy is freed again
    testrun(!ov_list_copy((void **)&copy, list));
    testrun(NULL == copy);
    testrun(0 == list->count(list));

    // no item config (not empty)
    list->push(list, str1);
    list->push(list, str2);
    list->push(list, str3);
    testrun(3 == list->count(list));
    testrun(!ov_list_copy((void **)&copy, list));

    // with items and items config
    list->config.item = ov_data_string_data_functions();
    testrun(ov_list_copy((void **)&copy, list));
    testrun(copy);
    testrun(3 == list->count(list));
    testrun(3 == copy->count(copy));

    // items copied
    testrun(strcmp(list->get(list, 1), copy->get(copy, 1)) == 0);
    testrun(list->get(list, 1) != copy->get(copy, 1));
    testrun(strcmp(list->get(list, 2), copy->get(copy, 2)) == 0);
    testrun(list->get(list, 2) != copy->get(copy, 2));
    testrun(strcmp(list->get(list, 3), copy->get(copy, 3)) == 0);
    testrun(list->get(list, 3) != copy->get(copy, 3));

    testrun(NULL == ov_list_free(list));
    testrun(NULL == ov_list_free(copy));

    // check valgrind run for strdup free

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_list_dump(void) {

    ov_list *list = ov_list_create((ov_list_config){0});

    char *str1 = strdup("content1");
    char *str2 = strdup("content2");
    char *str3 = strdup("content3");

    testrun(!ov_list_dump(NULL, NULL));
    testrun(!ov_list_dump(stdout, NULL));
    testrun(!ov_list_dump(NULL, list));

    // no item dump
    testrun(ov_list_dump(stdout, list));

    // with items (no item dump)
    list->push(list, str1);
    list->push(list, str2);
    list->push(list, str3);
    testrun(3 == list->count(list));
    testrun(ov_list_dump(stdout, list));

    // with items and items config
    list->config.item = ov_data_string_data_functions();
    testrun(ov_list_dump(stdout, list));

    testrun(NULL == ov_list_free(list));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_list_data_functions(void) {

    ov_data_function f = ov_list_data_functions();

    testrun(f.clear == ov_list_clear);
    testrun(f.free == ov_list_free);
    testrun(f.copy == ov_list_copy);
    testrun(f.dump == ov_list_dump);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_list_get_default_implementations(void) {

    ov_list_default_implementations f = ov_list_get_default_implementations();

    testrun(f.copy == list_copy);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_list_set_magic_bytes(void) {

    ov_list *list = calloc(1, sizeof(ov_list));

    testrun(!ov_list_set_magic_bytes(NULL));
    testrun(ov_list_set_magic_bytes(list));

    testrun(list->magic_byte == MAGIC_BYTE);

    free(list);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_list_remove_if_included(void) {

    ov_list *list = calloc(1, sizeof(ov_list));

    char *str1 = "content1";
    char *str2 = "content2";
    char *str3 = "content3";

    // not a list
    testrun(!ov_list_remove_if_included(list, str1));
    free(list);
    list = ov_list_create((ov_list_config){0});

    testrun(!ov_list_remove_if_included(NULL, NULL));
    testrun(!ov_list_remove_if_included(NULL, str1));

    // no longer included (null)
    testrun(ov_list_remove_if_included(list, NULL));

    // no longer included (content)
    testrun(ov_list_remove_if_included(list, str1));
    testrun(ov_list_remove_if_included(list, str2));
    testrun(ov_list_remove_if_included(list, str3));

    testrun(list->count(list) == 0);
    list->push(list, str1);
    list->push(list, str2);
    list->push(list, str3);
    testrun(list->count(list) == 3);

    testrun(ov_list_remove_if_included(list, str1));
    testrun(list->count(list) == 2);
    testrun(ov_list_remove_if_included(list, str1));
    testrun(list->count(list) == 2);
    testrun(ov_list_remove_if_included(list, str1));
    testrun(list->count(list) == 2);

    testrun(ov_list_remove_if_included(list, str2));
    testrun(list->count(list) == 1);
    testrun(ov_list_remove_if_included(list, str3));
    testrun(list->count(list) == 0);

    list->free(list);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_list_is_empty(void) {

    ov_list *list = ov_list_create((ov_list_config){0});
    void *function = list->is_empty;

    testrun(list);
    testrun(list->is_empty);
    testrun(list->is_empty(list));
    testrun(ov_list_is_empty(list));

    list->is_empty = NULL;
    testrun(!ov_list_is_empty(list));
    list->is_empty = function;
    testrun(ov_list_is_empty(list));

    testrun(list->push(list, "test"));
    testrun(!list->is_empty(list));
    testrun(!ov_list_is_empty(list));

    ov_list_free(list);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_list_get_pos(void) {

    ov_list *list = ov_list_create((ov_list_config){0});
    void *function = list->get_pos;

    void *a = "1";
    void *b = "2";
    void *c = "3";
    void *d = "4";

    testrun(list->push(list, a));
    testrun(list->push(list, b));
    testrun(list->push(list, c));

    testrun(list);
    testrun(list->get_pos);
    testrun(1 == list->get_pos(list, a));
    testrun(2 == list->get_pos(list, b));
    testrun(3 == list->get_pos(list, c));
    testrun(0 == list->get_pos(list, d));
    testrun(1 == ov_list_get_pos(list, a));
    testrun(2 == ov_list_get_pos(list, b));
    testrun(3 == ov_list_get_pos(list, c));
    testrun(0 == ov_list_get_pos(list, d));

    list->get_pos = NULL;
    testrun(0 == ov_list_get_pos(list, a));
    list->get_pos = function;
    testrun(1 == ov_list_get_pos(list, a));

    ov_list_free(list);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_list_get(void) {

    ov_list *list = ov_list_create((ov_list_config){0});
    void *function = list->get;

    void *a = "1";
    void *b = "2";
    void *c = "3";

    testrun(list->push(list, a));
    testrun(list->push(list, b));
    testrun(list->push(list, c));

    testrun(list);
    testrun(list->get);
    testrun(a == list->get(list, 1));
    testrun(b == list->get(list, 2));
    testrun(c == list->get(list, 3));
    testrun(0 == list->get(list, 4));
    testrun(a == ov_list_get(list, 1));
    testrun(b == ov_list_get(list, 2));
    testrun(c == ov_list_get(list, 3));
    testrun(0 == ov_list_get(list, 4));

    list->get = NULL;
    testrun(0 == ov_list_get(list, 1));
    list->get = function;
    testrun(a == ov_list_get(list, 1));

    ov_list_free(list);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_list_set(void) {

    ov_list *list = ov_list_create((ov_list_config){0});
    void *function = list->set;

    void *a = "1";
    void *b = "2";
    void *c = "3";
    void *d = "4";

    testrun(ov_list_set(list, 1, a, NULL));
    testrun(ov_list_set(list, 2, b, NULL));
    testrun(ov_list_set(list, 3, c, NULL));
    testrun(a == ov_list_get(list, 1));
    testrun(b == ov_list_get(list, 2));
    testrun(c == ov_list_get(list, 3));

    list->set = NULL;
    testrun(!ov_list_set(list, 3, d, NULL));
    list->set = function;
    testrun(ov_list_set(list, 3, d, NULL));
    testrun(d == ov_list_get(list, 3));

    ov_list_free(list);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_list_insert(void) {

    ov_list *list = ov_list_create((ov_list_config){0});
    void *function = list->insert;

    void *a = "1";
    void *b = "2";
    void *c = "3";
    void *d = "4";

    testrun(ov_list_insert(list, 1, a));
    testrun(ov_list_insert(list, 1, b));
    testrun(ov_list_insert(list, 1, c));
    testrun(c == ov_list_get(list, 1));
    testrun(b == ov_list_get(list, 2));
    testrun(a == ov_list_get(list, 3));

    list->insert = NULL;
    testrun(!ov_list_insert(list, 1, d));
    list->insert = function;
    testrun(ov_list_insert(list, 1, d));
    testrun(d == ov_list_get(list, 1));

    ov_list_free(list);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_list_remove(void) {

    ov_list *list = ov_list_create((ov_list_config){0});
    void *function = list->remove;

    void *a = "1";
    void *b = "2";
    void *c = "3";

    testrun(ov_list_set(list, 1, a, NULL));
    testrun(ov_list_set(list, 2, b, NULL));
    testrun(ov_list_set(list, 3, c, NULL));
    testrun(a == ov_list_remove(list, 1));
    testrun(b == ov_list_remove(list, 1));

    list->remove = NULL;
    testrun(!ov_list_remove(list, 1));
    list->remove = function;
    testrun(c == ov_list_remove(list, 1));

    ov_list_free(list);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void *dummy_free(void *data) {

    if (data) { /* ignore */
    };
    return NULL;
}

/*----------------------------------------------------------------------------*/

int test_ov_list_delete(void) {

    ov_list *list = ov_list_create((ov_list_config){0});

    void *a = "1";
    void *b = "2";
    void *c = "3";

    testrun(ov_list_set(list, 1, a, NULL));
    testrun(ov_list_set(list, 2, b, NULL));
    testrun(ov_list_set(list, 3, c, NULL));

    testrun(3 == ov_list_count(list));
    testrun(!list->config.item.free);
    testrun(!ov_list_delete(NULL, 0));
    testrun(!ov_list_delete(list, 0));
    testrun(3 == ov_list_count(list));

    list->config.item.free = dummy_free;
    testrun(ov_list_delete(list, 2));
    testrun(2 == ov_list_count(list));

    testrun(a == ov_list_get(list, 1));
    testrun(c == ov_list_get(list, 2));

    testrun(ov_list_delete(list, 1));
    testrun(1 == ov_list_count(list));
    testrun(c == ov_list_get(list, 1));

    // pos > items, and none
    testrun(!ov_list_delete(list, 3));
    testrun(!ov_list_delete(list, 2));
    testrun(!ov_list_delete(list, 0));
    testrun(1 == ov_list_count(list));
    testrun(c == ov_list_get(list, 1));
    testrun(ov_list_delete(list, 1));
    testrun(0 == ov_list_count(list));

    ov_list_free(list);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_list_push(void) {

    ov_list *list = ov_list_create((ov_list_config){0});
    void *function = list->push;

    void *a = "1";
    void *b = "2";
    void *c = "3";

    testrun(ov_list_push(list, a));
    testrun(ov_list_push(list, b));
    testrun(a == ov_list_get(list, 1));
    testrun(b == ov_list_get(list, 2));

    list->push = NULL;
    testrun(!ov_list_push(list, c));
    list->push = function;
    testrun(ov_list_push(list, c));
    testrun(c == ov_list_get(list, 3));

    ov_list_free(list);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_list_pop(void) {

    ov_list *list = ov_list_create((ov_list_config){0});
    void *function = list->pop;

    void *a = "1";
    void *b = "2";
    void *c = "3";

    testrun(ov_list_push(list, a));
    testrun(ov_list_push(list, b));
    testrun(ov_list_push(list, c));
    testrun(c == ov_list_pop(list));
    testrun(b == ov_list_pop(list));

    list->pop = NULL;
    testrun(!ov_list_pop(list));
    list->pop = function;
    testrun(a == ov_list_pop(list));
    testrun(NULL == ov_list_pop(list));

    ov_list_free(list);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_list_count(void) {

    ov_list *list = ov_list_create((ov_list_config){0});
    void *function = list->count;

    void *a = "1";
    void *b = "2";
    void *c = "3";

    testrun(ov_list_push(list, a));
    testrun(1 == ov_list_count(list));
    testrun(ov_list_push(list, b));
    testrun(2 == ov_list_count(list));
    testrun(ov_list_push(list, c));
    testrun(3 == ov_list_count(list));

    list->count = NULL;
    testrun(0 == ov_list_count(list));
    list->count = function;
    testrun(3 == ov_list_count(list));

    ov_list_free(list);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

bool for_each_dummy(void *item, void *data) {

    if (item || data)
        return true;

    return true;
}

/*----------------------------------------------------------------------------*/

int test_ov_list_for_each(void) {

    ov_list *list = ov_list_create((ov_list_config){0});
    void *function = list->for_each;

    void *a = "1";
    void *b = "2";
    void *c = "3";

    testrun(ov_list_push(list, a));
    testrun(ov_list_push(list, b));
    testrun(ov_list_push(list, c));

    testrun(ov_list_for_each(list, NULL, for_each_dummy));

    list->for_each = NULL;
    testrun(!ov_list_for_each(list, NULL, for_each_dummy));
    list->for_each = function;
    testrun(ov_list_for_each(list, NULL, for_each_dummy));

    ov_list_free(list);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_list_queue_push(void) {

    ov_list *list = ov_list_create((ov_list_config){0});

    void *a = "1";
    void *b = "2";
    void *c = "3";

    testrun(!ov_list_queue_push(NULL, NULL));
    testrun(!ov_list_queue_push(list, NULL));
    testrun(!ov_list_queue_push(NULL, a));

    testrun(ov_list_queue_push(list, a));
    testrun(a == ov_list_get(list, 1));

    testrun(ov_list_queue_push(list, b));
    testrun(b == ov_list_get(list, 1));
    testrun(a == ov_list_get(list, 2));

    testrun(ov_list_queue_push(list, c));
    testrun(c == ov_list_get(list, 1));
    testrun(b == ov_list_get(list, 2));
    testrun(a == ov_list_get(list, 3));

    testrun(a == ov_list_queue_pop(list));
    testrun(b == ov_list_queue_pop(list));
    testrun(c == ov_list_queue_pop(list));

    testrun(NULL == ov_list_queue_pop(list));

    ov_list_free(list);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_list_queue_pop(void) {

    ov_list *list = ov_list_create((ov_list_config){0});

    void *a = "1";
    void *b = "2";
    void *c = "3";

    testrun(!ov_list_queue_push(NULL, NULL));
    testrun(!ov_list_queue_push(list, NULL));
    testrun(!ov_list_queue_push(NULL, a));

    testrun(ov_list_queue_push(list, a));
    testrun(a == ov_list_get(list, 1));

    testrun(ov_list_queue_push(list, b));
    testrun(b == ov_list_get(list, 1));
    testrun(a == ov_list_get(list, 2));

    testrun(ov_list_queue_push(list, c));
    testrun(c == ov_list_get(list, 1));
    testrun(b == ov_list_get(list, 2));
    testrun(a == ov_list_get(list, 3));

    testrun(a == ov_list_queue_pop(list));
    testrun(b == ov_list_queue_pop(list));
    testrun(c == ov_list_queue_pop(list));

    testrun(NULL == ov_list_queue_pop(list));

    ov_list_free(list);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_copy_to_used_list(void) {

    /* A copy into a list with items appended to them. */

    ov_list_config config = {.item = ov_data_string_data_functions()};

    ov_list *source = ov_list_create(config);
    ov_list *copy = ov_list_create(config);
    testrun(source);
    testrun(copy);

    testrun(ov_list_push(source, strdup("a")));
    testrun(ov_list_push(source, strdup("b")));
    testrun(ov_list_push(copy, strdup("x")));
    testrun(ov_list_push(copy, strdup("y")));
    testrun(ov_list_push(copy, strdup("z")));

    testrun(copy == ov_list_copy((void **)&copy, source));
    testrun(2 == ov_list_count(copy));
    testrun(0 == strcmp("a", ov_list_get(copy, 1)));
    testrun(0 == strcmp("b", ov_list_get(copy, 2)));
    testrun(ov_list_get(copy, 1) != ov_list_get(source, 1));

    // twice is the same
    testrun(copy == ov_list_copy((void **)&copy, source));
    testrun(2 == ov_list_count(copy));

    // a list is not copied into itself
    testrun(NULL == ov_list_copy((void **)&source, source));
    testrun(2 == ov_list_count(source));
    testrun(0 == strcmp("a", ov_list_get(source, 1)));

    testrun(NULL == ov_list_free(copy));
    testrun(NULL == ov_list_free(source));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t g_item_frees = 0;
static size_t g_item_copies = 0;
static size_t g_fail_copy_at = 0;

static void *counted_item_free(void *item) {

    if (item) {
        g_item_frees++;
        free(item);
    }
    return NULL;
}

static void *stubborn_item_free(void *item) {

    // refuses to free: hands the item back
    return item;
}

static void *counted_item_copy(void **destination, const void *item) {

    g_item_copies++;

    if ((0 != g_fail_copy_at) && (g_item_copies == g_fail_copy_at))
        return NULL;

    *destination = strdup(item);
    return *destination;
}

static bool refuse_clear(ov_list *self) {

    (void)self;
    return false;
}

static bool refuse_push(ov_list *self, void *item) {

    (void)self;
    (void)item;
    return false;
}

static bool refuse_for_each(void *item, void *data) {

    (void)item;
    (void)data;
    return false;
}

static bool dump_item_as_text(FILE *stream, const void *item) {

    return 0 < fprintf(stream, "<%s>", (const char *)item);
}

int check_list_generic_decisions(void) {

    ov_list_config config = {.item = {.free = counted_item_free,
                                      .copy = counted_item_copy}};

    ov_list *list = ov_list_create(config);
    testrun(list);

    char not_a_list[sizeof(ov_list)] = {0};

    /* clear and free need the functions of the list, and a list. */

    testrun(!ov_list_clear(NULL));
    testrun(!ov_list_clear(not_a_list));
    testrun(not_a_list == ov_list_free(not_a_list));
    testrun(NULL == ov_list_free(NULL));

    testrun(ov_list_push(list, strdup("a")));
    testrun(ov_list_push(list, strdup("b")));
    testrun(ov_list_push(list, strdup("c")));

    bool (*clear)(ov_list *) = list->clear;
    ov_list *(*list_free)(ov_list *) = list->free;

    list->clear = NULL;
    testrun(!ov_list_clear(list));
    testrun(list == ov_list_free(list));
    list->clear = refuse_clear;
    testrun(!ov_list_clear(list));
    testrun(list == ov_list_free(list));
    list->clear = clear;
    list->free = NULL;
    testrun(list == ov_list_free(list));
    list->free = list_free;

    // still there, nothing was freed
    testrun(3 == ov_list_count(list));
    testrun(0 == g_item_frees);
    testrun(0 == strcmp("b", ov_list_get(list, 2)));

    /* copy */

    ov_list *copy = NULL;
    void *no_list = not_a_list;

    testrun(NULL == ov_list_copy(NULL, list));
    testrun(NULL == ov_list_copy((void **)&copy, NULL));
    testrun(NULL == ov_list_copy((void **)&copy, not_a_list));
    testrun(NULL == copy);
    testrun(NULL == ov_list_copy(&no_list, list));
    testrun(not_a_list == no_list);

    // a list without copy function is not copied
    ov_list *(*list_copy_function)(const ov_list *, ov_list *) = list->copy;
    list->copy = NULL;
    testrun(NULL == ov_list_copy((void **)&copy, list));
    testrun(NULL == copy);
    list->copy = list_copy_function;

    // ... nor one without copy function for its items
    list->config.item.copy = NULL;
    testrun(NULL == list_copy(list, list));
    list->config.item.copy = counted_item_copy;
    testrun(NULL == list_copy(NULL, list));
    testrun(NULL == list_copy(list, NULL));

    g_item_copies = 0;
    testrun(ov_list_copy((void **)&copy, list));
    testrun(copy);
    testrun(3 == g_item_copies);
    testrun(3 == ov_list_count(copy));
    testrun(0 == strcmp("a", ov_list_get(copy, 1)));
    testrun(0 == strcmp("c", ov_list_get(copy, 3)));
    testrun(ov_list_get(copy, 3) != ov_list_get(list, 3));

    // a destination which cannot be cleared is left alone
    copy->clear = refuse_clear;
    testrun(NULL == ov_list_copy((void **)&copy, list));
    testrun(3 == ov_list_count(copy));
    copy->clear = clear;

    /* the copy of the second item fails: the copy of the first one was
     * left in the destination, a list of 1 of the 3 items reported as no
     * copy. It is taken out again: the destination is empty. */
    g_item_copies = 0;
    g_item_frees = 0;
    g_fail_copy_at = 2;
    testrun(NULL == ov_list_copy((void **)&copy, list));
    testrun(2 == g_item_copies);
    // the 3 items of the former copy and the copy of "a" were freed
    testrun(4 == g_item_frees);
    testrun(0 == ov_list_count(copy));
    testrun(ov_list_is_empty(copy));

    // a destination created by the copy is freed again
    ov_list *created = NULL;
    g_item_copies = 0;
    g_item_frees = 0;
    testrun(NULL == ov_list_copy((void **)&created, list));
    testrun(NULL == created);
    testrun(2 == g_item_copies);
    testrun(1 == g_item_frees);
    g_fail_copy_at = 0;

    /* list_copy_each: an item which cannot be pushed is freed again, an
     * item which is not set is pushed as it is. */

    testrun(!list_copy_each("x", NULL));
    testrun(!list_copy_each("x", not_a_list));

    g_item_copies = 0;
    g_item_frees = 0;
    testrun(list_copy_each(NULL, copy));
    testrun(0 == g_item_copies);
    testrun(1 == ov_list_count(copy));
    testrun(NULL == ov_list_get(copy, 1));

    bool (*push)(ov_list *, void *) = copy->push;
    copy->push = refuse_push;
    testrun(!list_copy_each("x", copy));
    testrun(1 == g_item_copies);
    testrun(1 == g_item_frees);
    testrun(!list_copy_each(NULL, copy));
    testrun(1 == g_item_frees);
    copy->push = push;
    testrun(1 == ov_list_count(copy));

    g_item_frees = 0;
    testrun(NULL == ov_list_free(copy));
    testrun(0 == g_item_frees);

    /* dump: the items with their dump function, the number of items
     * without. */

    testrun(!ov_list_dump(NULL, list));
    testrun(!ov_list_dump(stdout, NULL));
    testrun(!ov_list_dump(stdout, not_a_list));
    testrun(!list_dump(NULL, stdout));
    testrun(!list_dump(list, NULL));
    testrun(!list_dump(list, stdout));
    testrun(!list_dump_each("x", NULL));

    char text[200] = {0};
    char expect[100] = {0};

    FILE *file = tmpfile();
    testrun(file);
    testrun(ov_list_dump(file, list));
    rewind(file);
    testrun(fgets(text, sizeof(text), file));
    snprintf(expect, sizeof(expect), "LIST %p has 3 items\n", (void *)list);
    testrun(0 == strcmp(text, expect));
    fclose(file);

    // neither a dump function nor a count
    size_t (*count)(const ov_list *) = list->count;
    list->count = NULL;
    testrun(!ov_list_dump(stdout, list));
    testrun(0 == ov_list_count(list));
    list->count = count;

    list->config.item.dump = dump_item_as_text;
    memset(text, 0, sizeof(text));
    file = tmpfile();
    testrun(file);
    testrun(ov_list_dump(file, list));
    rewind(file);
    testrun(fgets(text, sizeof(text), file));
    testrun(0 == strcmp(text, "<a><b><c>"));
    fclose(file);

    // a stream which cannot be written: the dump of the items fails,
    // the line with the number of items too
    file = fopen("/dev/null", "r");
    testrun(file);
    testrun(!ov_list_dump(file, list));
    fclose(file);

    /* delete: removes and frees the item. */

    g_item_frees = 0;
    testrun(!ov_list_delete(NULL, 1));
    testrun(ov_list_delete(list, 2));
    testrun(1 == g_item_frees);
    testrun(2 == ov_list_count(list));
    testrun(0 == strcmp("c", ov_list_get(list, 2)));

    // an item which is not freed: reported, but it left the list
    list->config.item.free = stubborn_item_free;
    char *item = ov_list_get(list, 2);
    testrun(!ov_list_delete(list, 2));
    testrun(1 == ov_list_count(list));
    free(item);
    // nothing at that position: nothing to free
    testrun(!ov_list_delete(list, 5));
    testrun(1 == ov_list_count(list));

    list->config.item.free = NULL;
    testrun(!ov_list_delete(list, 1));
    testrun(1 == ov_list_count(list));
    list->config.item.free = counted_item_free;

    void *(*remove)(ov_list *, size_t) = list->remove;
    list->remove = NULL;
    testrun(!ov_list_delete(list, 1));
    testrun(NULL == ov_list_remove(list, 1));
    list->remove = remove;
    testrun(1 == ov_list_count(list));

    /* remove if included */

    item = ov_list_get(list, 1);
    testrun(!ov_list_remove_if_included(NULL, item));
    testrun(!ov_list_remove_if_included((ov_list *)(void *)not_a_list, item));
    testrun(ov_list_remove_if_included(list, NULL));
    testrun(ov_list_remove_if_included(list, text));
    testrun(1 == ov_list_count(list));
    testrun(ov_list_remove_if_included(list, item));
    testrun(0 == ov_list_count(list));
    // an empty list includes nothing
    testrun(ov_list_remove_if_included(list, item));
    free(item);

    /* The wrappers refuse an item which is none, and a list without the
     * function wanted. */

    testrun(!ov_list_set(list, 1, NULL, NULL));
    testrun(!ov_list_insert(list, 1, NULL));
    testrun(0 == ov_list_get_pos(list, NULL));
    testrun(!ov_list_for_each(list, NULL, NULL));
    testrun(0 == ov_list_count(list));

    ov_list empty = {0};
    testrun(!ov_list_is_empty(&empty));
    testrun(0 == ov_list_get_pos(&empty, text));
    testrun(NULL == ov_list_get(&empty, 1));
    testrun(!ov_list_set(&empty, 1, text, NULL));
    testrun(!ov_list_insert(&empty, 1, text));
    testrun(NULL == ov_list_remove(&empty, 1));
    testrun(!ov_list_delete(&empty, 1));
    testrun(!ov_list_push(&empty, text));
    testrun(NULL == ov_list_pop(&empty));
    testrun(0 == ov_list_count(&empty));
    testrun(!ov_list_for_each(&empty, NULL, refuse_for_each));

    testrun(NULL == ov_list_set_magic_bytes(NULL));

    testrun(NULL == ov_list_free(list));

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

    testrun_test(test_ov_list_create);

    OV_LIST_PERFORM_INTERFACE_TESTS(ov_list_create);

    testrun_test(test_ov_list_cast);

    testrun_test(test_ov_list_clear);
    testrun_test(test_ov_list_free);
    testrun_test(test_ov_list_copy);
    testrun_test(test_ov_list_dump);

    testrun_test(test_ov_list_data_functions);
    testrun_test(test_ov_list_get_default_implementations);
    testrun_test(test_ov_list_set_magic_bytes);

    testrun_test(test_ov_list_remove_if_included);

    testrun_test(test_ov_list_is_empty);
    testrun_test(test_ov_list_get_pos);
    testrun_test(test_ov_list_get);
    testrun_test(test_ov_list_set);
    testrun_test(test_ov_list_insert);
    testrun_test(test_ov_list_remove);
    testrun_test(test_ov_list_delete);
    testrun_test(test_ov_list_push);
    testrun_test(test_ov_list_pop);
    testrun_test(test_ov_list_count);
    testrun_test(test_ov_list_for_each);

    testrun_test(test_ov_list_queue_push);
    testrun_test(test_ov_list_queue_pop);
    testrun_test(check_copy_to_used_list);
    testrun_test(check_list_generic_decisions);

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
