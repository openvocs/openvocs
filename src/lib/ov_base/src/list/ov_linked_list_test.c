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
    @file           ov_linked_list_test.c
    @author         Michael Beer

    @date           2018-07-02

    @ingroup        ov_data_structures

    @brief


    ------------------------------------------------------------------------
    */

#include "../../include/ov_list_test_interface.h"
#include "ov_linked_list.c"
#include "../../include/ov_teardown.h"

int expand_list_to_position_test(void) {

    testrun(0 == expand_list_to_position(0, 0));
    testrun(0 == expand_list_to_position(0, 1));
    testrun(0 == expand_list_to_position(0, 3));

    ov_list *list = ov_linked_list_create((ov_list_config){
        .item = ov_data_string_data_functions(),
    });

    LinkedList *ll = AS_LINKED_LIST(list);

    testrun(!expand_list_to_position(NULL, 0));
    testrun(!expand_list_to_position(list, 0));
    testrun(!expand_list_to_position(NULL, 1));

    ListEntity *entity = expand_list_to_position(list, 0);
    testrun(0 == entity);
    testrun(0 == list->count(list));

    for (size_t i = 0; i < 10; i++) {
        testrun(0 == get_entity_at_position(list, i));
    }

    ListEntity *entity_at_0 = expand_list_to_position(list, 1);
    ListEntity *entity_at_1 = expand_list_to_position(list, 2);

    testrun(0 != entity_at_0);
    testrun(&ll->head == entity_at_0);

    for (size_t i = 2; i < 10; i++) {
        testrun(0 == get_entity_at_position(list, i));
    }
    testrun(1 == list->count(list));

    ListEntity *entity_at_3 = expand_list_to_position(list, 4);
    testrun(0 != entity_at_3);
    testrun(0 == entity_at_3->next);
    testrun(3 == list->count(list));

    testrun(NULL == get_entity_at_position(list, 0));
    testrun(entity_at_1 == get_entity_at_position(list, 1));
    testrun(NULL != get_entity_at_position(list, 2));
    testrun(entity_at_3 == get_entity_at_position(list, 3));

    for (size_t i = 4; i < 10; i++) {
        testrun(0 == get_entity_at_position(list, i));
    }

    testrun(entity_at_1 == get_entity_at_position(list, 1));
    testrun(entity_at_1->next == get_entity_at_position(list, 2));
    testrun(entity_at_3 == get_entity_at_position(list, 3));

    testrun(NULL == ov_list_free(list));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int get_entity_at_position_test(void) {

    char *teststring = strdup("aaa");
    char *teststring2 = strdup("bbb");
    char *teststring3 = strdup("ab1ab123");

    testrun(0 == get_entity_at_position(0, 1));
    testrun(0 == get_entity_at_position(0, 3));
    testrun(0 == get_entity_at_position(0, 4));

    ov_list *list = ov_linked_list_create((ov_list_config){
        .item = ov_data_string_data_functions(),
    });

    testrun(0 == get_entity_at_position(list, 0));
    testrun(0 == get_entity_at_position(list, 1));
    testrun(0 == get_entity_at_position(list, 3));

    testrun(!list->set(list, 0, teststring, NULL));
    testrun(list->set(list, 1, teststring, NULL));

    ListEntity *entity = get_entity_at_position(list, 1);
    testrun(0 != entity);
    testrun(teststring == entity->content);
    testrun(0 == get_entity_at_position(list, 2));
    testrun(0 == get_entity_at_position(list, 3));
    testrun(0 == get_entity_at_position(list, 4));

    testrun(list->set(list, 3, teststring2, NULL));
    entity = get_entity_at_position(list, 1);
    testrun(0 != entity);
    testrun(teststring == entity->content);
    entity = get_entity_at_position(list, 3);
    testrun(0 != entity);
    testrun(teststring2 == entity->content);

    testrun(list->set(list, 4, teststring3, NULL));
    entity = get_entity_at_position(list, 1);
    testrun(0 != entity);
    testrun(teststring == entity->content);
    entity = get_entity_at_position(list, 3);
    testrun(0 != entity);
    testrun(teststring2 == entity->content);
    entity = get_entity_at_position(list, 4);
    testrun(0 != entity);
    testrun(teststring3 == entity->content);

    list = list->free(list);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_ov_linked_list_create(void) {

    ov_list_default_implementations default_implementations =
        ov_list_get_default_implementations();

    ov_list *list = ov_linked_list_create((ov_list_config){0});
    LinkedList *ll = AS_LINKED_LIST(list);

    testrun(list);
    testrun(ll);

    // check list specific items

    testrun(list->config.item.free == NULL);
    testrun(list->config.item.clear == NULL);
    testrun(list->config.item.copy == NULL);
    testrun(list->config.item.dump == NULL);

    testrun(list->is_empty == impl_linked_list_is_empty);
    testrun(list->clear == impl_linked_list_clear);
    testrun(list->free == impl_linked_list_free);
    testrun(list->copy == default_implementations.copy);
    testrun(list->get == impl_linked_list_get);
    testrun(list->get_pos == impl_linked_list_get_pos);
    testrun(list->set == impl_linked_list_set);
    testrun(list->insert == impl_linked_list_insert);
    testrun(list->remove == impl_linked_list_remove);
    testrun(list->push == impl_linked_list_push);
    testrun(list->pop == impl_linked_list_pop);
    testrun(list->count == impl_linked_list_count);
    testrun(list->for_each == impl_linked_list_for_each);
    testrun(list->iter == impl_linked_list_iter);
    testrun(list->next == impl_linked_list_next);

    // check linked list specific items

    testrun(ll->head.next == NULL);
    testrun(ll->head.last == NULL);
    testrun(ll->head.content == NULL);

    list = list->free(list);
    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

static bool (*push_of_list)(ov_list *, void *) = NULL;
static int pushes_left = 0;

static bool push_failing(ov_list *self, void *item) {

    if (0 >= pushes_left) return false;
    --pushes_left;
    return push_of_list(self, item);
}

/*----------------------------------------------------------------------------*/

int check_insert(void) {

    ov_list *list = ov_linked_list_create((ov_list_config){0});

    LinkedList *ll = AS_LINKED_LIST(list);

    void *eins = calloc(1, sizeof(uint64_t));
    void *zwei = calloc(1, sizeof(uint64_t));
    void *drei = calloc(1, sizeof(uint64_t));
    testrun(ov_list_insert(list, 1, drei));
    testrun(ll->head.next->content == drei);
    testrun(ll->head.last->content == drei);
    testrun(ll->head.next->last == NULL);

    testrun(ov_list_insert(list, 1, zwei));
    testrun(ll->head.next->content == zwei);
    testrun(ll->head.last->content == drei);
    testrun(ll->head.next->last == NULL);
    testrun(ll->head.next->next->content == drei);
    testrun(ll->head.next->next->last->content == zwei);

    testrun(ov_list_insert(list, 1, eins));
    testrun(ll->head.next->content == eins);
    testrun(ll->head.last->content == drei);
    testrun(ll->head.next->last == NULL);
    testrun(ll->head.next->next->content == zwei);
    testrun(ll->head.next->next->last->content == eins);
    testrun(ll->head.next->next->next->content == drei);
    testrun(ll->head.next->next->next->last->content == zwei);
    testrun(ll->head.next->next->next->next == NULL);
    testrun(ll->head.next->last == NULL);

    void *item = ov_list_pop(list);
    while (item) {
        free(item);
        item = ov_list_pop(list);
    }

    eins = calloc(1, sizeof(uint64_t));
    zwei = calloc(1, sizeof(uint64_t));
    drei = calloc(1, sizeof(uint64_t));

    testrun(ov_list_insert(list, 2, drei));
    testrun(ov_list_insert(list, 1, eins));
    testrun(ov_list_insert(list, 2, zwei));

    // the list has an empty position: pop until the list is empty
    while (!ov_list_is_empty(list)) {
        item = ov_list_pop(list);
        if (item) free(item);
    }
    
    list = ov_list_free(list);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_linked_list_enable_caching(void) {

    /* Idea: hard to test, best we can do is perform as many list operations
     * as possible with caching enabled  and check for success */

    /* With default cache size */
    ov_linked_list_enable_caching(0);

    /* Required to use OV_LIST_PERFORM_INTERFACE_TESTS */
    int testrun_counter = 0;
    int result = 0;
    testrun(0 == testrun_counter);

    OV_LIST_PERFORM_INTERFACE_TESTS(ov_linked_list_create);

    ov_registered_cache_free_all();

    /* With small cache */
    ov_linked_list_enable_caching(3);

    OV_LIST_PERFORM_INTERFACE_TESTS(ov_linked_list_create);

    /* The entities of the lists have a cache of their own, which was
     * never registered: each push allocated, each pop freed. */

    testrun(0 != g_list_entity_cache);

    ListEntity *entity = acquire_list_entity();
    testrun(entity);
    release_list_entity(entity);
    // taken by the cache, and handed out again
    ListEntity *again = acquire_list_entity();
    testrun(again == entity);
    release_list_entity(again);

    int value = 1;
    ov_list *list = ov_linked_list_create((ov_list_config){0});
    testrun(list);
    testrun(list->push(list, &value));
    testrun(&value == list->pop(list));
    testrun(NULL == list->free(list));

    ov_registered_cache_free_all();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct check_remove_data {
    ov_list *list;
    void *remove;
    size_t calls;
};

static bool check_remove_current(void *item, void *data) {

    struct check_remove_data *d = data;
    d->calls++;

    if (item == d->remove) {

        size_t pos = d->list->get_pos(d->list, item);
        if (item != d->list->remove(d->list, pos))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

int check_linked_for_each_remove_and_set(void) {

    /* for_each read the successor of an item after the callback, which
     * MAY have removed (and so freed) the entity of the item. */

    char *items[] = {"a", "b", "c", "d"};

    for (size_t remove = 0; remove < 4; remove++) {

        ov_list *list = ov_linked_list_create((ov_list_config){0});
        testrun(list);

        for (size_t i = 0; i < 4; i++)
            testrun(list->push(list, items[i]));

        struct check_remove_data data = {.list = list,
                                         .remove = items[remove]};

        testrun(list->for_each(list, &data, check_remove_current));
        testrun(4 == data.calls);
        testrun(3 == list->count(list));
        testrun(0 == list->get_pos(list, items[remove]));

        testrun(NULL == list->free(list));
    }

    /* set writes *old, also behind the end. */

    ov_list *list = ov_linked_list_create((ov_list_config){0});
    testrun(list);

    void *old = items[3];
    testrun(list->set(list, 1, items[0], &old));
    testrun(NULL == old);

    old = items[3];
    testrun(list->set(list, 4, items[1], &old));
    testrun(NULL == old);
    testrun(items[1] == list->get(list, 4));

    testrun(list->set(list, 4, items[2], &old));
    testrun(items[1] == old);

    testrun(NULL == list->free(list));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_linked_list_disable_caching(void) {

    // Nothing to test ...

    return testrun_log_success();
}
/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

/*----------------------------------------------------------------------------*/

static bool count_linked_items(void *item, void *data) {

    (void)item;
    size_t *counter = data;
    *counter += 1;
    return true;
}

int check_linked_foreign_list(void) {

    ov_list *list = ov_linked_list_create((ov_list_config){0});
    testrun(list);
    LinkedList *ll = AS_LINKED_LIST(list);
    testrun(ll);

    int a = 1;
    int b = 2;
    int c = 3;
    void *old = &c;
    void *element = &c;
    size_t counter = 0;

    testrun(list->push(list, &a));
    testrun(list->push(list, &b));

    // position of an item: 0 for no item and for an unknown item
    testrun(1 == list->get_pos(list, &a));
    testrun(2 == list->get_pos(list, &b));
    testrun(0 == list->get_pos(list, NULL));
    testrun(0 == list->get_pos(list, &c));

    // iteration: ends behind the last item, no iterator - no element
    void *iter = list->iter(list);
    testrun(iter);
    iter = list->next(list, iter, &element);
    testrun(&a == element);
    testrun(iter);
    testrun(NULL == list->next(list, iter, &element));
    testrun(&b == element);
    testrun(NULL == list->next(list, iter, NULL));
    testrun(NULL == list->next(list, NULL, &element));
    testrun(NULL == element);
    testrun(NULL == list->next(list, NULL, NULL));

    /* A list of another implementation (other type) is refused by every
     * function of the linked list, and left alone. */

    list->type = 0x1111;

    testrun(!impl_linked_list_is_empty(list));
    testrun(!impl_linked_list_clear(list));
    testrun(list == impl_linked_list_free(list));
    testrun(0 == impl_linked_list_get_pos(list, &a));
    testrun(NULL == impl_linked_list_get(list, 1));
    testrun(!impl_linked_list_set(list, 1, &c, &old));
    testrun(&c == old);
    testrun(!impl_linked_list_insert(list, 1, &c));
    testrun(NULL == impl_linked_list_remove(list, 1));
    testrun(!impl_linked_list_push(list, &c));
    testrun(NULL == impl_linked_list_pop(list));
    testrun(0 == impl_linked_list_count(list));
    testrun(!impl_linked_list_for_each(list, &counter, count_linked_items));
    testrun(0 == counter);
    testrun(NULL == impl_linked_list_iter(list));
    testrun(NULL == impl_linked_list_next(list, ll->head.next, NULL));
    testrun(NULL == get_entity_at_position(list, 1));
    testrun(NULL == expand_list_to_position(list, 1));

    list->type = LINKED_LIST_TYPE;

    // nothing was changed meanwhile
    testrun(2 == list->count(list));
    testrun(&a == list->get(list, 1));
    testrun(&b == list->get(list, 2));

    testrun(!impl_linked_list_for_each(list, &counter, NULL));
    testrun(impl_linked_list_for_each(list, &counter, count_linked_items));
    testrun(2 == counter);

    // positions: 0 is no position, behind the end there is nothing
    testrun(NULL == list->get(list, 0));
    testrun(NULL == list->get(list, 3));
    testrun(NULL == list->remove(list, 0));
    testrun(NULL == list->remove(list, 3));
    testrun(!list->insert(list, 0, &c));
    testrun(!list->set(list, 0, &c, NULL));
    testrun(NULL == get_entity_at_position(list, 0));
    testrun(NULL == get_entity_at_position(list, 3));
    testrun(2 == list->count(list));

    // set replaces and hands out the item replaced
    testrun(list->set(list, 2, &c, &old));
    testrun(&b == old);
    testrun(&c == list->get(list, 2));
    // set behind the end: the gap is filled with items not set
    old = &a;
    testrun(list->set(list, 4, &b, &old));
    testrun(NULL == old);
    testrun(4 == list->count(list));
    testrun(NULL == list->get(list, 3));
    testrun(&b == list->get(list, 4));
    // insert behind the end does the same
    testrun(list->insert(list, 6, &a));
    testrun(6 == list->count(list));
    testrun(NULL == list->get(list, 5));
    testrun(&a == list->get(list, 6));
    // the first of two equal items
    testrun(1 == list->get_pos(list, &a));

    // remove: first, middle, last
    testrun(&a == list->remove(list, 1));
    testrun(&c == list->get(list, 1));
    testrun(NULL == list->remove(list, 2));
    testrun(&b == list->get(list, 2));
    testrun(&a == list->remove(list, 4));
    testrun(3 == list->count(list));
    testrun(NULL == list->pop(list));
    testrun(&b == list->pop(list));
    testrun(&c == list->pop(list));
    testrun(NULL == list->pop(list));
    testrun(list->is_empty(list));
    testrun(NULL == list->iter(list));

    testrun(NULL == list->free(list));

    // helpers of the caches
    testrun(NULL == free_list_entity(NULL));
    release_list_entity(NULL);
    ListEntity *entity = acquire_list_entity();
    testrun(entity);
    testrun(NULL == entity->content);
    testrun(NULL == entity->next);
    testrun(NULL == entity->last);
    release_list_entity(entity);

    char not_a_list[sizeof(LinkedList)] = {0};
    testrun(NULL == linked_list_free(NULL));
    testrun(NULL == linked_list_free(not_a_list));

    return testrun_log_success();
}

/* Without memory halfway, the list is as it was */
int check_shrink_after_failure(void) {

    ov_list *list = ov_linked_list_create((ov_list_config){0});
    testrun(list);
    int item = 1;
    testrun(list->push(list, &item));

    push_of_list = list->push;
    list->push = push_failing;

    for (int insert = 0; insert < 2; insert++) {
        for (pushes_left = 0; pushes_left < 5;) {

            const int left = pushes_left;
            testrun(insert ? !list->insert(list, 7, &item)
                           : !list->set(list, 7, &item, NULL));
            testrun(1 == list->count(list));
            testrun(&item == list->get(list, 1));
            pushes_left = left + 1;
        }
    }

    pushes_left = 100;
    testrun(list->set(list, 7, &item, NULL));
    testrun(7 == list->count(list));
    testrun(&item == list->get(list, 7));

    testrun(NULL == list->free(list));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_linked_list_create);

    testrun_test(expand_list_to_position_test);
    testrun_test(get_entity_at_position_test);

    testrun_test(check_insert);
    testrun_test(check_shrink_after_failure);
    testrun_test(check_linked_foreign_list);

    OV_LIST_PERFORM_INTERFACE_TESTS(ov_linked_list_create);

    testrun_test(test_ov_linked_list_enable_caching);
    testrun_test(check_linked_for_each_remove_and_set);

    ov_teardown();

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
