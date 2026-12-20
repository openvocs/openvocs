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
        @file           ov_vector_list_test.c
        @author         Markus Toepfer

        @date           2018-08-09

        @ingroup        ov_data_structures

        @brief          Unit tests of ov_vector_list.


        ------------------------------------------------------------------------
*/

#include "../../include/ov_list_test_interface.h"

#include "../../include/ov_linked_list.h"
#include "ov_vector_list.c"

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_vector_list_create(void) {

    ov_list_default_implementations default_implementations =
        ov_list_get_default_implementations();

    ov_list *list = ov_vector_list_create((ov_list_config){0});
    VectorList *vector = AS_VECTOR_LIST(list);

    testrun(list);
    testrun(vector);

    // check list specific items

    testrun(list->config.item.free == NULL);
    testrun(list->config.item.clear == NULL);
    testrun(list->config.item.copy == NULL);
    testrun(list->config.item.dump == NULL);

    testrun(list->is_empty == impl_vector_list_is_empty);
    testrun(list->clear == impl_vector_list_clear);
    testrun(list->free == impl_vector_list_free);
    testrun(list->copy == default_implementations.copy);
    testrun(list->get == impl_vector_list_get);
    testrun(list->get_pos == impl_vector_list_get_pos);
    testrun(list->set == impl_vector_list_set);
    testrun(list->insert == impl_vector_list_insert);
    testrun(list->remove == impl_vector_list_remove);
    testrun(list->push == impl_vector_list_push);
    testrun(list->pop == impl_vector_list_pop);
    testrun(list->count == impl_vector_list_count);
    testrun(list->for_each == impl_vector_list_for_each);
    testrun(list->iter == impl_vector_list_iter);
    testrun(list->next == impl_vector_list_next);

    // check vector specific items

    testrun(vector->config.shrink == false);
    testrun(vector->config.rate == VECTOR_DEFAULT_SIZE);
    testrun(vector->last == 0);
    testrun(vector->size == VECTOR_DEFAULT_SIZE);
    testrun(vector->items != NULL);

    list = list->free(list);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vector_list_set_shrink(void) {

    ov_list *list = ov_linked_list_create((ov_list_config){0});
    VectorList *vector = AS_VECTOR_LIST(list);

    testrun(list);
    testrun(!vector);
    testrun(!ov_vector_list_set_shrink(NULL, true));
    testrun(!ov_vector_list_set_shrink(list, true));
    testrun(!ov_vector_list_set_shrink(list, false));
    list = list->free(list);

    list = ov_vector_list_create((ov_list_config){0});
    testrun(list);
    vector = AS_VECTOR_LIST(list);
    testrun(vector);
    testrun(vector->config.shrink == false);
    testrun(ov_vector_list_set_shrink(list, true));
    testrun(vector->config.shrink == true);
    testrun(ov_vector_list_set_shrink(list, false));
    testrun(vector->config.shrink == false);
    list = list->free(list);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vector_list_set_rate(void) {

    ov_list *list = ov_linked_list_create((ov_list_config){0});
    VectorList *vector = AS_VECTOR_LIST(list);

    testrun(list);
    testrun(!vector);
    testrun(!ov_vector_list_set_rate(NULL, 0));
    testrun(!ov_vector_list_set_rate(list, 0));
    testrun(!ov_vector_list_set_rate(list, 100));
    list = list->free(list);

    list = ov_vector_list_create((ov_list_config){0});
    testrun(list);
    vector = AS_VECTOR_LIST(list);
    testrun(vector);
    testrun(vector->config.rate == VECTOR_DEFAULT_SIZE);
    testrun(!ov_vector_list_set_rate(list, 0));
    testrun(vector->config.rate == VECTOR_DEFAULT_SIZE);
    testrun(ov_vector_list_set_rate(list, 1));
    testrun(vector->config.rate == 1);
    list = list->free(list);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int testing_vector_resize(void) {

    ov_list *list = ov_vector_list_create((ov_list_config){0});
    VectorList *vector = AS_VECTOR_LIST(list);

    testrun(list);
    testrun(vector);

    testrun(!vector_resize(NULL, 0));
    testrun(!vector_resize(vector, 0));
    testrun(!vector_resize(NULL, 100));

    testrun(vector_resize(vector, 101));
    testrun(vector->last == 0);
    testrun(vector->size == 100);
    testrun(vector->items);
    testrun(vector_resize(vector, 100));
    testrun(vector->last == 0);
    testrun(vector->size == 99);
    testrun(vector->items);
    testrun(vector_resize(vector, 110));
    testrun(vector->last == 0);
    testrun(vector->size == 109);
    testrun(vector->items);

    testrun(vector_resize(vector, 10));
    testrun(vector->last == 0);
    testrun(vector->size == 9);
    testrun(vector->items);
    testrun(vector_resize(vector, 9));
    testrun(vector->last == 0);
    testrun(vector->size == 8);
    testrun(vector->items);
    testrun(vector_resize(vector, 8));
    testrun(vector->last == 0);
    testrun(vector->size == 7);
    testrun(vector->items);

    testrun(vector_resize(vector, 99));
    testrun(vector->last == 0);
    testrun(vector->size == 98);
    testrun(vector->items);

    vector->last = 70;
    testrun(!vector_resize(vector, 71));
    testrun(vector_resize(vector, 72));
    testrun(vector->last == 70);
    testrun(vector->size == 71);
    testrun(vector->items);
    testrun(vector_resize(vector, 72));
    testrun(vector->last == 70);
    testrun(vector->size == 71);
    testrun(vector->items);

    void *items = vector->items;
    vector->items = NULL;
    testrun(!vector_resize(vector, 123));
    vector->items = items;
    testrun(vector_resize(vector, 123));
    testrun(vector->last == 70);
    testrun(vector->size == 122);
    testrun(vector->items);

    list = list->free(list);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int testing_vector_auto_adjust(void) {

    ov_list *list = ov_vector_list_create((ov_list_config){0});
    VectorList *vector = AS_VECTOR_LIST(list);

    testrun(list);
    testrun(vector);

    testrun(!vector_auto_adjust(NULL));

    testrun(vector->last == 0);
    testrun(vector->size == VECTOR_DEFAULT_SIZE);
    testrun(vector->config.rate == VECTOR_DEFAULT_SIZE);

    testrun(vector_auto_adjust(vector));
    testrun(vector->last == 0);
    testrun(vector->size == VECTOR_DEFAULT_SIZE);
    testrun(vector->config.rate == VECTOR_DEFAULT_SIZE);
    testrun(vector->config.shrink == false);

    vector->last = 98;
    testrun(vector_auto_adjust(vector));
    testrun(vector->last == 98);
    testrun(vector->size == VECTOR_DEFAULT_SIZE);
    testrun(vector->config.rate == VECTOR_DEFAULT_SIZE);
    vector->last = 99;
    testrun(vector_auto_adjust(vector));
    testrun(vector->last == 99);
    testrun(vector->size == VECTOR_DEFAULT_SIZE + vector->config.rate);
    testrun(vector->config.rate == VECTOR_DEFAULT_SIZE);
    vector->last = 100;
    testrun(vector_auto_adjust(vector));
    testrun(vector->last == 100);
    testrun(vector->size == VECTOR_DEFAULT_SIZE + vector->config.rate);
    testrun(vector->config.rate == VECTOR_DEFAULT_SIZE);
    testrun(vector->config.shrink == false);

    // default mode grows geometrically past the first growth (200 -> 400)
    vector->last = vector->size - 1;
    testrun(vector_auto_adjust(vector));
    testrun(vector->size == 4 * VECTOR_DEFAULT_SIZE);
    vector->last = 100;
    testrun(vector_resize(vector, 2 * VECTOR_DEFAULT_SIZE + 1));

    vector->last = 98;
    testrun(vector_auto_adjust(vector));
    testrun(vector->last == 98);
    testrun(vector->size == VECTOR_DEFAULT_SIZE + vector->config.rate);
    testrun(vector->config.rate == VECTOR_DEFAULT_SIZE);
    testrun(vector->config.shrink == false);

    vector->config.shrink = true;
    testrun(vector_auto_adjust(vector));
    testrun(vector->last == 98);
    testrun(vector->size == 198);
    testrun(vector->config.rate == VECTOR_DEFAULT_SIZE);
    testrun(vector->config.shrink == true);

    // a rate as set by ov_vector_list_set_rate: no doubling
    vector->config.rate = 1;
    vector->config.explicit_rate = true;
    vector->size = 100;
    testrun(vector_auto_adjust(vector));
    testrun(vector->last == 98);
    testrun(vector->size == 99);
    testrun(vector->config.rate == 1);
    testrun(vector->config.shrink == true);
    testrun(vector_auto_adjust(vector));
    testrun(vector->last == 98);
    testrun(vector->size == 100);
    testrun(vector->config.rate == 1);
    testrun(vector->config.shrink == true);
    vector->last = 99;
    testrun(vector_auto_adjust(vector));
    testrun(vector->last == 99);
    testrun(vector->size == 101);
    testrun(vector->config.rate == 1);
    testrun(vector->config.shrink == true);
    vector->last = 70;
    testrun(vector_auto_adjust(vector));
    testrun(vector->last == 70);
    testrun(vector->size == 71);
    testrun(vector->config.rate == 1);
    testrun(vector->config.shrink == true);

    list = list->free(list);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int testing_vector_list_is_empty(void) {

    ov_list *list = ov_vector_list_create((ov_list_config){0});
    VectorList *vector = AS_VECTOR_LIST(list);

    testrun(list);
    testrun(vector);

    testrun(!vector_list_is_empty(NULL));
    testrun(vector_list_is_empty(vector));

    vector->last = 1;
    testrun(!vector_list_is_empty(vector));
    vector->last = 0;
    testrun(vector_list_is_empty(vector));

    // ignore 0
    vector->items[0] = vector;
    testrun(vector_list_is_empty(vector));

    list = list->free(list);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t g_freed_items = 0;

static void *count_item_free(void *item) {

    if (item)
        g_freed_items++;
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool items_in_order(ov_list *list, uintptr_t *expected, size_t count) {

    if (count != list->count(list))
        return false;

    for (size_t i = 0; i < count; i++) {
        if ((void *)expected[i] != list->get(list, i + 1))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

int testing_vector_bounds(void) {

    /* Run under ASan: no list state below writes or reads a slot beyond
     * the items allocation. */

    uintptr_t expected[600] = {0};

    // insert into a fresh list holding 98 items (first allocation)
    ov_list *list = ov_vector_list_create((ov_list_config){0});
    testrun(list);

    for (uintptr_t i = 0; i < 98; i++) {
        testrun(list->push(list, (void *)(i + 1)));
        expected[i + 1] = i + 1;
    }

    testrun(list->insert(list, 1, (void *)1000));
    expected[0] = 1000;
    testrun(items_in_order(list, expected, 99));

    // keep inserting in the middle across several resizes
    size_t count = 99;
    for (uintptr_t i = 0; i < 400; i++) {

        size_t pos = count / 2 + 1;
        testrun(list->insert(list, pos, (void *)(2000 + i)));

        memmove(&expected[pos], &expected[pos - 1],
                (count - (pos - 1)) * sizeof(expected[0]));
        expected[pos - 1] = 2000 + i;
        count++;

        testrun(items_in_order(list, expected, count));
    }

    // remove from the full list, front first
    while (count > 0) {

        testrun((void *)expected[0] == list->remove(list, 1));
        memmove(&expected[0], &expected[1], (count - 1) * sizeof(expected[0]));
        count--;

        testrun(items_in_order(list, expected, count));
    }

    testrun(NULL == list->free(list));

    // rate 1: the list must grow on every push
    list = ov_vector_list_create((ov_list_config){0});
    testrun(list);
    testrun(ov_vector_list_set_rate(list, 1));

    for (uintptr_t i = 0; i < 500; i++) {
        testrun(list->push(list, (void *)(i + 1)));
        expected[i] = i + 1;
    }
    testrun(items_in_order(list, expected, 500));

    for (uintptr_t i = 0; i < 50; i++) {
        testrun(list->insert(list, 1, (void *)(i + 1)));
    }
    testrun(550 == list->count(list));

    testrun(NULL == list->free(list));

    // clear frees every item, including the one in the last slot
    list = ov_vector_list_create((ov_list_config){.item.free = count_item_free});
    testrun(list);

    for (uintptr_t i = 0; i < 99; i++) {
        testrun(list->push(list, (void *)(i + 1)));
    }

    g_freed_items = 0;
    testrun(list->clear(list));
    testrun(99 == g_freed_items);
    testrun(0 == list->count(list));

    testrun(NULL == list->free(list));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_vector_set_huge_position(void) {

    /* slots * sizeof(void *) wrapped for a huge position: the block got
     * small and the item was written far behind it. */

    ov_list *list = ov_vector_list_create((ov_list_config){0});
    testrun(list);

    void *item = "item";
    void *old = NULL;

    testrun(list->set(list, 1, item, NULL));

    testrun(!list->set(list, ((size_t)1) << 61, item, &old));
    testrun(!list->set(list, (((size_t)1) << 61) - 2, item, &old));
    testrun(!list->set(list, SIZE_MAX / sizeof(void *), item, &old));
    testrun(!list->set(list, SIZE_MAX, item, &old));
    testrun(!list->set(list, SIZE_MAX - 1, item, &old));
    testrun(!list->set(list, SIZE_MAX - 2, item, &old));

    testrun(1 == list->count(list));
    testrun(item == list->get(list, 1));

    testrun(list->set(list, 500, item, &old));
    testrun(NULL == old);
    testrun(item == list->get(list, 500));

    testrun(NULL == list->free(list));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t g_clear_free_calls = 0;
static size_t g_clear_free_null_calls = 0;
static uintptr_t g_clear_free_sum = 0;

static void *record_item_free(void *item) {

    g_clear_free_calls++;
    if (!item)
        g_clear_free_null_calls++;
    g_clear_free_sum += (uintptr_t)item;
    return NULL;
}

int check_vector_clear_frees_items_only(void) {

    /* Regression (97174b16): clear walked all slots from 0 to size and
     * called the item free for each of them: for the unused slot 0 and
     * for every empty slot behind the last item (101 calls with 0 for an
     * empty default list). Only the items 1..last are freed. */

    ov_list *list = ov_vector_list_create(
        (ov_list_config){.item.free = record_item_free});
    testrun(list);
    VectorList *vector = AS_VECTOR_LIST(list);
    testrun(vector);

    // empty list: nothing to free
    testrun(list->clear(list));
    testrun(0 == g_clear_free_calls);
    testrun(0 == g_clear_free_null_calls);

    testrun(list->push(list, (void *)1));
    testrun(list->push(list, (void *)2));
    testrun(list->push(list, (void *)4));

    /* Slot 0 is unused. Whatever is there is not an item of the list. */
    vector->items[0] = (void *)1000;

    testrun(list->clear(list));
    testrun(3 == g_clear_free_calls);
    testrun(0 == g_clear_free_null_calls);
    testrun(7 == g_clear_free_sum);
    testrun(0 == vector->last);
    testrun(list->is_empty(list));
    testrun(NULL == vector->items[1]);
    testrun(NULL == vector->items[2]);
    testrun(NULL == vector->items[3]);
    testrun((void *)1000 == vector->items[0]);
    vector->items[0] = NULL;

    // cleared again: the items are not freed twice
    testrun(list->clear(list));
    testrun(3 == g_clear_free_calls);

    /* An item set behind the end leaves a gap: the gap is within 1..last
     * and handed to the free function as it is. */
    testrun(list->set(list, 3, (void *)8, NULL));
    testrun(3 == list->count(list));
    testrun(list->clear(list));
    testrun(6 == g_clear_free_calls);
    testrun(2 == g_clear_free_null_calls);
    testrun(15 == g_clear_free_sum);

    // free clears: popped and removed items are not freed again
    testrun(list->push(list, (void *)16));
    testrun(list->push(list, (void *)32));
    testrun(list->push(list, (void *)64));
    testrun((void *)64 == list->pop(list));
    testrun((void *)16 == list->remove(list, 1));
    testrun(NULL == list->free(list));
    testrun(7 == g_clear_free_calls);
    testrun(15 + 32 == g_clear_free_sum);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool count_items(void *item, void *data) {

    (void)item;
    size_t *counter = data;
    *counter += 1;
    return true;
}

int check_vector_foreign_list_and_growth_limit(void) {

    ov_list *list = ov_vector_list_create((ov_list_config){0});
    testrun(list);
    VectorList *vector = AS_VECTOR_LIST(list);
    testrun(vector);

    int a = 1;
    int b = 2;
    void *old = &b;
    void *element = &b;
    size_t counter = 0;

    testrun(list->push(list, &a));
    testrun(list->push(list, &b));

    // position of an item: 0 for no item and for an unknown item
    testrun(1 == list->get_pos(list, &a));
    testrun(2 == list->get_pos(list, &b));
    testrun(0 == list->get_pos(list, NULL));
    testrun(0 == list->get_pos(list, &counter));

    // iteration ends behind the last item, wrong iterators are refused
    void *iter = list->iter(list);
    testrun((void *)(uintptr_t)1 == iter);
    iter = list->next(list, iter, &element);
    testrun(&a == element);
    testrun((void *)(uintptr_t)2 == iter);
    testrun(NULL == list->next(list, iter, &element));
    testrun(&b == element);
    // without element pointer the iteration still advances
    testrun((void *)(uintptr_t)2 == list->next(list, (void *)(uintptr_t)1, 0));
    element = &b;
    testrun(NULL == list->next(list, NULL, &element));
    testrun(NULL == element);
    element = &b;
    testrun(NULL == list->next(list, (void *)(uintptr_t)3, &element));
    testrun(NULL == element);
    testrun(NULL == list->next(list, (void *)(uintptr_t)3, NULL));

    /* A list of another implementation (other type) is refused by every
     * function of the vector list, and left alone. */

    list->type = 0x1111;

    testrun(!impl_vector_list_is_empty(list));
    testrun(!impl_vector_list_clear(list));
    testrun(list == impl_vector_list_free(list));
    testrun(0 == impl_vector_list_get_pos(list, &a));
    testrun(NULL == impl_vector_list_get(list, 1));
    testrun(!impl_vector_list_set(list, 1, &b, &old));
    testrun(&b == old);
    testrun(!impl_vector_list_insert(list, 1, &b));
    testrun(NULL == impl_vector_list_remove(list, 1));
    testrun(!impl_vector_list_push(list, &b));
    testrun(NULL == impl_vector_list_pop(list));
    testrun(0 == impl_vector_list_count(list));
    testrun(!impl_vector_list_for_each(list, &counter, count_items));
    testrun(0 == counter);
    testrun(NULL == impl_vector_list_iter(list));
    element = &b;
    testrun(NULL == impl_vector_list_next(list, (void *)(uintptr_t)1,
                                          &element));
    testrun(NULL == element);
    testrun(!ov_vector_list_set_shrink(list, true));
    testrun(!ov_vector_list_set_rate(list, 10));

    list->type = IMPL_VECTOR_LIST_TYPE;

    // nothing was changed meanwhile
    testrun(2 == list->count(list));
    testrun(&a == list->get(list, 1));
    testrun(&b == list->get(list, 2));
    testrun(!vector->config.shrink);
    testrun(VECTOR_DEFAULT_SIZE == vector->config.rate);

    testrun(!impl_vector_list_for_each(list, &counter, NULL));
    testrun(impl_vector_list_for_each(list, &counter, count_items));
    testrun(2 == counter);

    // positions: 0 is no position, behind the end there is nothing
    testrun(NULL == list->get(list, 0));
    testrun(NULL == list->get(list, 3));
    testrun(NULL == list->remove(list, 0));
    testrun(NULL == list->remove(list, 3));
    testrun(!list->insert(list, 0, &a));
    testrun(!list->set(list, 0, &a, NULL));
    testrun(2 == list->count(list));

    /* Growth which cannot be counted is refused: the list stays as it is
     * (size + rate + 1 would wrap). */

    testrun(ov_vector_list_set_rate(list, SIZE_MAX));
    testrun(!ov_vector_list_set_rate(list, 0));
    testrun(SIZE_MAX == vector->config.rate);

    for (size_t i = 3; i < VECTOR_DEFAULT_SIZE; i++)
        testrun(list->push(list, &a));

    testrun(VECTOR_DEFAULT_SIZE - 1 == vector->last);
    testrun(!vector_auto_adjust(vector));
    testrun(VECTOR_DEFAULT_SIZE == vector->size);

    // the list is full now: push and insert need to grow
    testrun(!list->push(list, &b));
    testrun(!list->insert(list, 1, &b));
    testrun(VECTOR_DEFAULT_SIZE - 1 == list->count(list));
    testrun(VECTOR_DEFAULT_SIZE == vector->size);
    testrun(&a == list->get(list, 1));
    testrun(&b == list->get(list, 2));

    // with a rate which can be counted the same calls work
    testrun(ov_vector_list_set_rate(list, 10));
    testrun(list->insert(list, 1, &b));
    testrun(VECTOR_DEFAULT_SIZE + 10 == vector->size);
    testrun(VECTOR_DEFAULT_SIZE == list->count(list));
    testrun(&b == list->get(list, 1));
    testrun(&a == list->get(list, 2));
    testrun(&b == list->get(list, 3));

    // a vector with more items than slots is not adjusted
    size_t last = vector->last;
    vector->last = vector->size;
    testrun(!vector_auto_adjust(vector));
    vector->last = last;

    // a list which lost its items
    void **items = vector->items;
    vector->items = NULL;
    testrun(!vector_auto_adjust(vector));
    testrun(!vector_list_is_empty(vector));
    testrun(NULL == list->pop(list));
    testrun(NULL == list->iter(list));
    testrun(NULL == list->next(list, (void *)(uintptr_t)1, NULL));
    vector->items = items;

    testrun(VECTOR_DEFAULT_SIZE == list->count(list));
    testrun(NULL == list->free(list));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_vector_growth_is_geometric(void) {

    /* push and insert grow geometrically, not by the rate (100 items)
     * each time: n pushes must not copy n * n / 200 pointers. */

    int a = 1;

    ov_list *list = ov_vector_list_create((ov_list_config){0});
    testrun(list);
    VectorList *vector = AS_VECTOR_LIST(list);
    testrun(vector);

    static const size_t steps[] = {100, 200, 400, 800, 1600, 3200};
    size_t step = 0;
    size_t resized = 0;

    for (size_t i = 1; i <= 3000; i++) {

        size_t before = vector->size;
        testrun(list->push(list, &a));
        testrun(i == list->count(list));

        if (before != vector->size) {
            resized++;
            step++;
            testrun(step < sizeof(steps) / sizeof(steps[0]));
        }

        testrun(steps[step] == vector->size);
    }

    testrun(5 == resized);
    testrun(NULL == list->free(list));

    /* ov_list_create set the default rate as a rate of its own, which
     * turned the doubling off for every ov_list. */
    list = ov_list_create((ov_list_config){0});
    testrun(list);
    vector = AS_VECTOR_LIST(list);
    testrun(vector);
    testrun(!vector->config.shrink);

    for (size_t i = 1; i <= 450; i++)
        testrun(list->push(list, &a));

    testrun(800 == vector->size);
    testrun(NULL == list->free(list));

    // insert in front grows the same way
    list = ov_vector_list_create((ov_list_config){0});
    testrun(list);
    vector = AS_VECTOR_LIST(list);
    testrun(vector);

    testrun(list->push(list, &a));

    for (size_t i = 2; i <= 450; i++)
        testrun(list->insert(list, 1, &a));

    testrun(450 == list->count(list));
    testrun(800 == vector->size);
    testrun(NULL == list->free(list));

    // a rate which was set is kept: growth by that rate
    list = ov_vector_list_create((ov_list_config){0});
    testrun(list);
    vector = AS_VECTOR_LIST(list);
    testrun(vector);
    testrun(ov_vector_list_set_rate(list, 100));

    for (size_t i = 1; i <= 450; i++)
        testrun(list->push(list, &a));

    testrun(500 == vector->size);
    testrun(NULL == list->free(list));

    // the step: doubled, the rate where the double cannot be counted
    VectorList fake = {.size = 100, .config.rate = 100};
    testrun(100 == vector_grow_step(&fake));
    fake.size = 101;
    testrun(101 == vector_grow_step(&fake));
    fake.size = (SIZE_MAX - 1) / 2;
    testrun(fake.size == vector_grow_step(&fake));
    fake.size = (SIZE_MAX - 1) / 2 + 1;
    testrun(100 == vector_grow_step(&fake));
    fake.size = SIZE_MAX - 101;
    testrun(100 == vector_grow_step(&fake));
    fake.size = SIZE_MAX - 100;
    testrun(0 == vector_grow_step(&fake));
    fake.size = SIZE_MAX;
    testrun(0 == vector_grow_step(&fake));
    fake.config.explicit_rate = true;
    fake.config.rate = SIZE_MAX;
    fake.size = 100;
    testrun(0 == vector_grow_step(&fake));
    testrun(0 == vector_grow_step(NULL));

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

    testrun_test(test_ov_vector_list_set_shrink);
    testrun_test(test_ov_vector_list_set_rate);

    testrun_test(testing_vector_resize);
    testrun_test(testing_vector_auto_adjust);
    testrun_test(testing_vector_list_is_empty);
    testrun_test(testing_vector_bounds);
    testrun_test(check_vector_set_huge_position);
    testrun_test(check_vector_clear_frees_items_only);
    testrun_test(check_vector_foreign_list_and_growth_limit);
    testrun_test(check_vector_growth_is_geometric);

    OV_LIST_PERFORM_INTERFACE_TESTS(ov_vector_list_create);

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
