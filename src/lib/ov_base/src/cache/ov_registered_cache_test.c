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
        @file           ov_registered_cache_test.c
        @author         Michael Beer
        @author         Markus Toepfer

        ------------------------------------------------------------------------
*/
#ifndef __STDC_NO_ATOMICS__
#include <stdatomic.h>
#include <stdbool.h>

/* Set once free_all waits for a busy cache */
static atomic_bool g_free_all_waits = false;
#define OV_REGISTERED_CACHE_TEST_WAITING(cache)                               \
    atomic_store(&g_free_all_waits, true)
#endif

#include "ov_registered_cache.c"
#include <ov_test/ov_test.h>

#ifndef OV_DISABLE_CACHING

#include <pthread.h>
#include <sched.h>
#include <time.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER
 *
 *      ------------------------------------------------------------------------
 */

/* Deterministic concurrent stress count per worker thread (no nanosleep). */
#define REGISTERED_CACHE_WORKER_ITERATIONS 10000

/* To be used to concurrently modify a cache */
static void *cache_worker(void *arg) {

    ov_registered_cache *cache = arg;

    for (size_t i = 0; i < REGISTERED_CACHE_WORKER_ITERATIONS; ++i) {

        size_t *value = ov_registered_cache_get(cache);
        if (0 != value)
            ov_registered_cache_put(cache, value);

        if (0 == (i & 63))
            sched_yield();
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

static int test_ov_registered_cache_get(void) {

    ov_registered_cache_config cfg = {0};

    /* Content does not matter - all we want is addresses */
    size_t testvalues[10] = {0};

    const size_t num_testvalues = sizeof(testvalues) / sizeof(testvalues[0]);

    testrun(0 == ov_registered_cache_get(0));

    ov_registered_cache *cache = ov_registered_cache_extend("get", cfg);

    testrun(0 == ov_registered_cache_get(cache));

    testrun(0 == ov_registered_cache_put(cache, &testvalues[0]));
    testrun(&testvalues[0] == ov_registered_cache_get(cache));

    for (size_t i = 0; num_testvalues > i; ++i) {

        testrun(0 == ov_registered_cache_put(cache, testvalues + i));
    }

    for (size_t i = 0; num_testvalues > i; ++i) {

        void *object = ov_registered_cache_get(cache);
        testrun((void *)testvalues <= object);
        testrun((void *)(testvalues + num_testvalues) > object);
    }

    testrun(0 == ov_registered_cache_get(cache));

    /**********************************************************************
                The same gain, but with finite capacity
     **********************************************************************/

    cfg.capacity = num_testvalues - 1;

    cache = ov_registered_cache_extend("get_2", cfg);

    testrun(0 == ov_registered_cache_get(cache));

    testrun(0 == ov_registered_cache_put(cache, &testvalues[0]));
    testrun(&testvalues[0] == ov_registered_cache_get(cache));

    for (size_t i = 0; num_testvalues - 1 > i; ++i) {

        testrun(0 == ov_registered_cache_put(cache, testvalues + i));
    }

    for (size_t i = 0; num_testvalues - 1 > i; ++i) {

        void *object = ov_registered_cache_get(cache);
        testrun((void *)testvalues <= object);
        testrun((void *)(testvalues + num_testvalues - 1) > object);
    }

    testrun(0 == ov_registered_cache_get(cache));

    for (size_t i = 0; num_testvalues - 1 > i; ++i) {

        testrun(0 == ov_registered_cache_put(cache, testvalues + i));
    }

    ov_registered_cache_free_all();

    cache = 0;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_registered_cache_put(void) {

    /* Tests done by test_ov_registered_cache_get */
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_concurrent_access(void) {

    ov_registered_cache_config cfg = {0};

    /* Content does not matter - all we want is addresses */
    size_t testvalues[10] = {0};

    const size_t num_testvalues = sizeof(testvalues) / sizeof(testvalues[0]);

    testrun(0 == ov_registered_cache_get(0));

    ov_registered_cache *cache =
        ov_registered_cache_extend("multithreaded", cfg);

    for (size_t i = 0; num_testvalues > i; ++i) {

        testrun(0 == ov_registered_cache_put(cache, testvalues + i));
    }

    pthread_t threads[5] = {0};

    const size_t num_threads = sizeof(threads) / sizeof(threads[0]);

    for (size_t i = 0; num_threads > i; ++i) {
        testrun(0 == pthread_create(threads + i, 0, cache_worker, cache));
    }

    void *thread_retval;

    for (size_t i = 0; num_threads > i; ++i) {

        testrun(0 == pthread_join(threads[i], &thread_retval));
    }

    ov_registered_cache_free_all();
    cache = 0;

    return testrun_log_success();
}

/******************************************************************************
 *                        ov_registered_cache_set_element_checker
 ******************************************************************************/

static bool is_23(void *element) {

    OV_ASSERT(0 != element);

    int *ipointer = element;

    return 23 == *ipointer;
}

/*----------------------------------------------------------------------------*/

static int test_ov_registered_cache_set_element_checker(void) {

    ov_registered_cache_config cfg = {0};

    ov_registered_cache *cache = ov_registered_cache_extend("checker", cfg);
    testrun(0 != cache);

    /* Verify it works without element checker */
    int not_correct = 17;
    int correct = 23;

    testrun(0 == ov_registered_cache_put(cache, &not_correct));
    testrun(0 == ov_registered_cache_put(cache, &correct));

    cache = ov_registered_cache_extend("checker_2", cfg);
    testrun(0 != cache);

    ov_registered_cache_set_element_checker(cache, is_23);

    // this test triggers OV_ASSERT
    // testrun(&not_correct == ov_registered_cache_put(cache, &not_correct));
    testrun(0 == ov_registered_cache_put(cache, &correct));

    // this test triggers OV_ASSERT
    // testrun(ov_registered_cache_put(cache, &not_correct));

    /* Regression (97174b16): an element refused by the checker is handed
     * back to the caller and never stored, in DEBUG and release builds
     * alike (not only OV_ASSERTed). */

    cache = ov_registered_cache_extend("checker_3", cfg);
    testrun(0 != cache);
    ov_registered_cache_set_element_checker(cache, is_23);

    testrun(&not_correct == ov_registered_cache_put(cache, &not_correct));
    testrun(0 == cache->next_free);
    testrun(0 == cache->stats.elements_put);
    testrun(1 == cache->stats.put_called);
    testrun(0 == ov_registered_cache_get(cache));

    testrun(0 == ov_registered_cache_put(cache, &correct));
    testrun(&not_correct == ov_registered_cache_put(cache, &not_correct));
    testrun(1 == cache->next_free);
    testrun(1 == cache->stats.elements_put);

    // the refusal released the cache again: it is not left 'in use'
    testrun(&correct == ov_registered_cache_get(cache));
    testrun(0 == ov_registered_cache_get(cache));

    // without checker anything is taken again
    ov_registered_cache_set_element_checker(cache, 0);
    testrun(0 == ov_registered_cache_put(cache, &not_correct));
    testrun(&not_correct == ov_registered_cache_get(cache));

    // no cache: nothing to set, nothing to check
    ov_registered_cache_set_element_checker(0, is_23);
    testrun(!element_type_correct(0, &correct));

    ov_registered_cache_free_all();

    cache = 0;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void *string_free(void *str) {

    if (0 != str) {

        free(str);
        str = 0;
    }

    return str;
}

/*----------------------------------------------------------------------------*/

static int test_ov_registered_cache_register_extend(void) {

#define TEST_NAME "test_cache"

    ov_registered_cache_config cfg = {0};

    /* Should create a non-registered cache with default cache size */
    ov_registered_cache *cache = ov_registered_cache_extend(0, cfg);
    testrun(0 == cache);

    /* Create a registered cache with default capacity */
    cache = ov_registered_cache_extend(TEST_NAME, cfg);
    testrun(0 != cache);

    ov_registered_cache_free_all();

    /* Create a registered cache with capacity 1 */
    cfg.capacity = 1;

    cache = ov_registered_cache_extend(TEST_NAME, cfg);
    testrun(0 != cache);

    /* Extending cache with different item_free should fail */
    void *(*old_free)(void *) = cfg.item_free;

    cfg.item_free = string_free;
    testrun(0 == ov_registered_cache_extend(TEST_NAME, cfg));

    cfg.item_free = old_free;

    int testvals[] = {9, 8, 7, 6, 5, 4, 3, 2, 1};

    const size_t num_testvals = sizeof(testvals) / sizeof(testvals[0]);

    testrun(0 == ov_registered_cache_put(cache, testvals + 0));

    for (size_t i = 1; i < num_testvals; ++i) {
        testrun(testvals + i == ov_registered_cache_put(cache, testvals + i));
    }

    cfg.capacity = 1;
    testrun(cache == ov_registered_cache_extend(TEST_NAME, cfg));

    /* Total capacity: 2 */

    testrun(0 == ov_registered_cache_put(cache, testvals + 1));

    for (size_t i = 0; i < num_testvals; ++i) {
        testrun(testvals + i == ov_registered_cache_put(cache, testvals + i));
    }

    testrun(0 != ov_registered_cache_get(cache));
    testrun(0 != ov_registered_cache_get(cache));

    testrun(0 == ov_registered_cache_get(cache));

    cfg.capacity = num_testvals;
    cache = ov_registered_cache_extend(TEST_NAME, cfg);
    testrun(0 != cache);

    for (size_t i = 0; i < num_testvals; ++i) {
        testrun(0 == ov_registered_cache_put(cache, testvals + i));
    }

    for (size_t i = 0; i < num_testvals; ++i) {
        testrun(0 != ov_registered_cache_get(cache));
    }

    testrun(0 == ov_registered_cache_get(cache));

    /* Lastly: Check whether elements are moved into new cache upon extension */

    for (size_t i = 0; i < num_testvals; ++i) {
        testrun(0 == ov_registered_cache_put(cache, testvals + i));
    }

    cfg.capacity = 12;
    cache = ov_registered_cache_extend(TEST_NAME, cfg);

    for (size_t i = 0; i < num_testvals; ++i) {
        testrun(0 != ov_registered_cache_get(cache));
    }

    testrun(0 == ov_registered_cache_get(cache));

    ov_registered_cache_free_all();
    cache = 0;

    /* Check excess elements properly freed */
    cfg.item_free = string_free;
    cfg.capacity = 12;

    cache = ov_registered_cache_extend(TEST_NAME "_string", cfg);

    for (size_t i = 0; i < 12; ++i) {

        char entry[] = "XXXXXXXXXXXXXXXXXXXX";
        snprintf(entry, sizeof(entry), "entry-%zu", i);
        testrun(0 == ov_registered_cache_put(cache, strdup(entry)));
    }

    ov_registered_cache_free_all();

    cache = 0;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_registered_cache_free_all(void) {

    /* Dummy, there is not really much to test */

    ov_registered_cache_free_all();

    return testrun_log_success();
}

/*****************************************************************************
                                 CONFIGURATION
 ****************************************************************************/

static int test_ov_registered_cache_sizes_free(void) {

    testrun(0 == ov_registered_cache_sizes_free(0));

    ov_registered_cache_sizes *cfg = ov_registered_cache_sizes_create(true);
    testrun(0 != cfg);
    testrun(0 == ov_registered_cache_sizes_free(cfg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_registered_cache_size_for(void) {

#define CACHE_NAME_1 "draupnir"
#define CACHE_NAME_2 "gullinborsti"

    testrun(0 == ov_registered_cache_size_for(0, 0));
    testrun(0 == ov_registered_cache_size_for(0, CACHE_NAME_1));
    testrun(0 == ov_registered_cache_size_for(0, CACHE_NAME_2));

    ov_registered_cache_sizes *sizes = ov_registered_cache_sizes_create(true);
    testrun(0 != sizes);
    testrun(OV_DEFAULT_CACHE_SIZE ==
            ov_registered_cache_size_for(sizes, CACHE_NAME_1));
    testrun(ov_registered_cache_sizes_set(sizes, CACHE_NAME_1, 7));
    testrun(7 == ov_registered_cache_size_for(sizes, CACHE_NAME_1));
    testrun(OV_DEFAULT_CACHE_SIZE ==
            ov_registered_cache_size_for(sizes, CACHE_NAME_2));
    sizes = ov_registered_cache_sizes_free(sizes);
    testrun(0 == sizes);

    sizes = ov_registered_cache_sizes_create(false);
    testrun(0 != sizes);
    testrun(0 == ov_registered_cache_size_for(sizes, CACHE_NAME_1));
    sizes = ov_registered_cache_sizes_free(sizes);
    testrun(0 == sizes);

    return testrun_log_success();

#undef CACHE_NAME_1
#undef CACHE_NAME_2
}

/*----------------------------------------------------------------------------*/

static bool check_caches_enabled(ov_hashtable *sizes, char const **cache_names,
                                 size_t num_names) {

    UNUSED(sizes);

    for (size_t i = 0; i < num_names; ++i) {

        ov_registered_cache *cache =
            ov_hashtable_get(g_registry, cache_names[i]);

        if (0 == cache) {
            testrun_log_error("Expected cache %s not found", cache_names[i]);
            return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool check_caches(ov_registered_cache_sizes *sizes) {

    char const *cache_names[] = {"buffer", "linked_list"};

    size_t num_cache_names = sizeof(cache_names) / sizeof(cache_names[0]);

    if (sizes->enabled) {
        return check_caches_enabled(sizes->sizes, cache_names, num_cache_names);
    }

    OV_ASSERT(0 == sizes->sizes);

    // disabled: not registered, or registered and unable to hold anything
    for (size_t i = 0; i < num_cache_names; ++i) {
        ov_registered_cache *cache =
            ov_hashtable_get(g_registry, cache_names[i]);

        if ((0 != cache) && (0 != cache->capacity)) {
            return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static size_t g_custom_configured_size = 0;

static void custom_enable_caching(size_t capacity) {
    g_custom_configured_size = capacity;
}

static int test_ov_registered_cache_sizes_configure(void) {

    ov_registered_cache_free_all();

    g_custom_configured_size = 0;
    testrun(ov_registered_cache_register_configurer("custom_test_cache",
                                                    custom_enable_caching));

    /* All caches enabled - default values */
    ov_registered_cache_sizes *sizes = ov_registered_cache_sizes_create(true);
    testrun(ov_registered_cache_sizes_set(sizes, "custom_test_cache", 42));
    ov_registered_cache_sizes_configure(sizes);

    testrun(check_caches(sizes));
    testrun(42 == g_custom_configured_size);

    ov_registered_cache_free_all();

    sizes = ov_registered_cache_sizes_free(sizes);
    testrun(0 == sizes);
    sizes = ov_registered_cache_sizes_create(false);

    ov_registered_cache_sizes_configure(sizes);

    testrun(check_caches(sizes));

    sizes = ov_registered_cache_sizes_free(sizes);
    testrun(0 == sizes);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t g_check_items_freed = 0;

static void *check_item_free(void *item) {

    if (item) {
        g_check_items_freed++;
        free(item);
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

static int check_free_all_keeps_caches_valid(void) {

    /* The units keep the pointer to their cache. free_all freed the
     * caches, the next get or put of a unit used freed memory. */

    ov_registered_cache_config cfg = {.item_free = check_item_free,
                                      .capacity = 4};

    ov_registered_cache *cache =
        ov_registered_cache_extend("check_free_all", cfg);
    testrun(cache);

    void *a = calloc(1, 8);
    void *b = calloc(1, 8);

    testrun(0 == ov_registered_cache_put(cache, a));
    testrun(0 == ov_registered_cache_put(cache, b));

    g_check_items_freed = 0;
    ov_registered_cache_free_all();
    testrun(2 == g_check_items_freed);

    // the pointer is still good, the cache holds and takes nothing
    testrun(0 == ov_registered_cache_get(cache));

    void *c = calloc(1, 8);
    testrun(c == ov_registered_cache_put(cache, c));
    testrun(0 == ov_registered_cache_get(cache));

    // twice is fine
    ov_registered_cache_free_all();
    testrun(2 == g_check_items_freed);

    // enabled again, by the same pointer
    testrun(cache == ov_registered_cache_extend("check_free_all", cfg));
    testrun(0 == ov_registered_cache_put(cache, c));
    testrun(c == ov_registered_cache_get(cache));
    testrun(0 == ov_registered_cache_get(cache));

    /* The same object put twice is cached once: one get returns it. */

    testrun(0 == ov_registered_cache_put(cache, c));
    testrun(0 == ov_registered_cache_put(cache, c));
    testrun(c == ov_registered_cache_get(cache));
    testrun(0 == ov_registered_cache_get(cache));

    testrun(0 == ov_registered_cache_put(cache, c));

    /* A unit with caching: buffers before and after free_all. */

    ov_buffer_enable_caching(4);

    ov_buffer *buffer = ov_buffer_create(100);
    testrun(buffer);
    testrun(0 == ov_buffer_free(buffer));

    ov_registered_cache_free_all();
    testrun(3 == g_check_items_freed);

    buffer = ov_buffer_create(100);
    testrun(buffer);
    testrun(ov_buffer_set(buffer, "abc", 3));
    testrun(0 == ov_buffer_free(buffer));

    ov_buffer_enable_caching(4);

    buffer = ov_buffer_create(100);
    testrun(buffer);
    testrun(0 == ov_buffer_free(buffer));

    ov_registered_cache_free_all();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool count_visited_caches(char const *cache_name, size_t capacity,
                                 size_t in_use, void *userdata) {
    UNUSED(cache_name);
    UNUSED(capacity);
    UNUSED(in_use);
    size_t *count = userdata;
    (*count)++;
    return true;
}

static int check_for_each_without_caches(void) {

    testrun(0 == g_registry);
    size_t count = 0;
    testrun(ov_registered_cache_for_each(count_visited_caches, &count));
    testrun(0 == count);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct visit_record {
    size_t visited;
    size_t capacity;
    size_t in_use;
    bool found;
    char const *look_for;
    size_t stop_after;
};

static bool record_visited_cache(char const *cache_name, size_t capacity,
                                 size_t in_use, void *userdata) {

    struct visit_record *record = userdata;
    record->visited++;

    if ((0 != record->look_for) && (0 == strcmp(cache_name, record->look_for))) {
        record->found = true;
        record->capacity = capacity;
        record->in_use = in_use;
    }

    if ((0 != record->stop_after) && (record->visited >= record->stop_after))
        return false;

    return true;
}

static int check_for_each_reports_caches(void) {

    testrun(!ov_registered_cache_for_each(0, 0));

    ov_registered_cache_config cfg = {.capacity = 7};

    ov_registered_cache *one = ov_registered_cache_extend("visit_one", cfg);
    testrun(0 != one);
    cfg.capacity = 3;
    ov_registered_cache *two = ov_registered_cache_extend("visit_two", cfg);
    testrun(0 != two);

    int a = 1;
    int b = 2;
    testrun(0 == ov_registered_cache_put(one, &a));
    testrun(0 == ov_registered_cache_put(one, &b));

    struct visit_record record = {.look_for = "visit_one"};
    testrun(ov_registered_cache_for_each(record_visited_cache, &record));
    testrun(record.found);
    testrun(7 == record.capacity);
    testrun(2 == record.in_use);
    testrun(record.visited >= 2);

    record = (struct visit_record){.look_for = "visit_two"};
    testrun(ov_registered_cache_for_each(record_visited_cache, &record));
    testrun(record.found);
    testrun(3 == record.capacity);
    testrun(0 == record.in_use);

    // a visitor which stops ends the iteration and is reported
    record = (struct visit_record){.stop_after = 1};
    testrun(!ov_registered_cache_for_each(record_visited_cache, &record));
    testrun(1 == record.visited);

    // the visitor of the entries refuses to work without visitor
    struct cache_visit_arg arg = {0};
    testrun(!visit_cache_entry("visit_one", one, 0));
    testrun(!visit_cache_entry("visit_one", one, &arg));
    arg.visitor = record_visited_cache;
    record = (struct visit_record){0};
    arg.userdata = &record;
    // an entry without cache is skipped, not visited
    testrun(visit_cache_entry("visit_one", 0, &arg));
    testrun(0 == record.visited);

    // an emptied cache is still registered, with capacity 0
    ov_registered_cache_free_all();

    record = (struct visit_record){.look_for = "visit_one"};
    testrun(ov_registered_cache_for_each(record_visited_cache, &record));
    testrun(record.found);
    testrun(0 == record.capacity);
    testrun(0 == record.in_use);

    // ... takes nothing and gives nothing
    testrun(&a == ov_registered_cache_put(one, &a));
    testrun(0 == ov_registered_cache_get(one));
    testrun(!cache_empty(0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t g_configured_a = 0;
static size_t g_configured_a_calls = 0;
static size_t g_configured_b = 0;
static size_t g_configured_b_calls = 0;
static size_t g_configured_b_sum = 0;

static void configure_a(size_t size) {
    g_configured_a = size;
    g_configured_a_calls++;
}

static void configure_b(size_t size) {
    g_configured_b = size;
    g_configured_b_sum += size;
    g_configured_b_calls++;
}

static int check_register_configurer(void) {

    testrun(!ov_registered_cache_register_configurer(0, 0));
    testrun(!ov_registered_cache_register_configurer("cfg_a", 0));
    testrun(!ov_registered_cache_register_configurer(0, configure_a));

    size_t before = g_num_configurers;

    testrun(ov_registered_cache_register_configurer("cfg_a", configure_a));
    testrun(before + 1 == g_num_configurers);
    // the name is copied, it is changed right after
    char name[] = "cfg_b";
    testrun(ov_registered_cache_register_configurer(name, configure_b));
    memset(name, 'x', sizeof(name) - 1);
    testrun(before + 2 == g_num_configurers);

    ov_registered_cache_sizes *sizes = ov_registered_cache_sizes_create(true);
    testrun(0 != sizes);
    testrun(ov_registered_cache_sizes_set(sizes, "cfg_a", 11));
    testrun(ov_registered_cache_sizes_set(sizes, "cfg_b", 4));

    // each configurer is called once, with the size set for its name
    testrun(ov_registered_cache_sizes_configure(sizes));
    testrun(1 == g_configured_a_calls);
    testrun(11 == g_configured_a);
    testrun(1 == g_configured_b_calls);
    testrun(4 == g_configured_b);

    // registered again: the function is replaced, no second entry
    testrun(ov_registered_cache_register_configurer("cfg_a", configure_b));
    testrun(before + 2 == g_num_configurers);

    testrun(ov_registered_cache_sizes_configure(sizes));
    testrun(1 == g_configured_a_calls);
    testrun(3 == g_configured_b_calls);
    testrun(4 + 11 + 4 == g_configured_b_sum);

    // a size set again overwrites, 0 switches the cache off
    testrun(ov_registered_cache_sizes_set(sizes, "cfg_a", 5));
    testrun(5 == ov_registered_cache_size_for(sizes, "cfg_a"));
    testrun(ov_registered_cache_sizes_set(sizes, "cfg_a", 0));
    testrun(0 == ov_registered_cache_size_for(sizes, "cfg_a"));
    testrun(ov_registered_cache_sizes_configure(sizes));
    testrun(4 == g_configured_b_calls);
    testrun(4 + 11 + 4 + 4 == g_configured_b_sum);

    // a name without size gets the default size
    testrun(OV_DEFAULT_CACHE_SIZE ==
            ov_registered_cache_size_for(sizes, "cfg_unknown"));

    testrun(!enable_caching_for(sizes, 0, "cfg_a"));
    testrun(!enable_caching_for(sizes, configure_a, 0));

    // the table of configurers is limited
    static char names[MAX_CACHE_CONFIGURERS][16];
    size_t registered = g_num_configurers;

    for (size_t i = registered; i < MAX_CACHE_CONFIGURERS; i++) {
        snprintf(names[i], sizeof(names[i]), "cfg_fill_%zu", i);
        testrun(ov_registered_cache_register_configurer(names[i], configure_b));
    }

    testrun(MAX_CACHE_CONFIGURERS == g_num_configurers);
    testrun(!ov_registered_cache_register_configurer("cfg_too_many",
                                                     configure_a));
    testrun(MAX_CACHE_CONFIGURERS == g_num_configurers);
    // a known name is still replaced in the full table
    testrun(ov_registered_cache_register_configurer("cfg_b", configure_a));
    testrun(MAX_CACHE_CONFIGURERS == g_num_configurers);

    // disabled sizes take nothing
    ov_registered_cache_sizes *disabled =
        ov_registered_cache_sizes_create(false);
    testrun(0 != disabled);
    testrun(!ov_registered_cache_sizes_set(disabled, "cfg_a", 3));
    testrun(!ov_registered_cache_sizes_set(0, "cfg_a", 3));
    testrun(!ov_registered_cache_sizes_set(sizes, 0, 3));
    testrun(0 == ov_registered_cache_sizes_free(disabled));

    testrun(0 == ov_registered_cache_sizes_free(sizes));
    ov_registered_cache_free_all();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool count_visits(char const *cache_name, size_t capacity,
                         size_t in_use, void *userdata) {

    UNUSED(cache_name);
    UNUSED(capacity);
    UNUSED(in_use);

    size_t *visits = userdata;
    ++(*visits);
    return true;
}

/*----------------------------------------------------------------------------*/

int check_busy_cache_is_waited_for_with_a_bound(void) {

    /* A cache whose flag is never cleared: the visitor waited for it for
     * good, with the lock of the registry held. */

    ov_registered_cache_config cfg = {.capacity = 2};

    ov_registered_cache *cache =
        ov_registered_cache_extend("check_busy_bound", cfg);
    testrun(0 != cache);

    size_t all = 0;
    testrun(ov_registered_cache_for_each(count_visits, &all));
    testrun(0 < all);

    const uint64_t wait = g_flag_wait_usec;
    g_flag_wait_usec = 20 * 1000;

    testrun(!atomic_flag_test_and_set(&cache->in_use));

    // the wait itself: refused at the bound, got when the flag is free
    testrun(!cache_acquire(cache, 0));
    testrun(!cache_acquire(cache, 1000));

    size_t visits = 0;
    uint64_t start = ov_time_get_current_time_usecs();
    testrun(!ov_registered_cache_for_each(count_visits, &visits));
    uint64_t waited = ov_time_get_current_time_usecs() - start;

    // the busy cache is left out, the others are still visited
    testrun(all - 1 == visits);
    testrun(waited >= 20 * 1000);
    testrun(waited < 10 * 1000 * 1000);

    // extend gives up as well, and leaves the cache as it is
    testrun(0 == ov_registered_cache_extend("check_busy_bound", cfg));
    testrun(2 == cache->capacity);

    atomic_flag_clear(&cache->in_use);

    testrun(cache_acquire(cache, 0));
    testrun(atomic_flag_test_and_set(&cache->in_use));
    atomic_flag_clear(&cache->in_use);

    visits = 0;
    testrun(ov_registered_cache_for_each(count_visits, &visits));
    testrun(all == visits);

    g_flag_wait_usec = wait;

    testrun(cache == ov_registered_cache_extend("check_busy_bound", cfg));
    testrun(4 == cache->capacity);

    ov_registered_cache_free_all();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void *release_flag_later(void *arg) {

    ov_registered_cache *cache = arg;

    // far beyond the bound of the free: only a free without bound sees it
    struct timespec two_secs = {.tv_sec = 2};
    nanosleep(&two_secs, 0);

    atomic_flag_clear(&cache->in_use);
    return 0;
}

int check_free_all_waits_for_busy_cache_with_a_bound(void) {

    /* timeout_usec 0 must not make free_all wait for a busy cache without
     * end, with the lock of the registry held: it is left as it is, after
     * the same bound as for_each. */

    ov_registered_cache_config cfg = {.capacity = 2, .timeout_usec = 0};

    ov_registered_cache *cache =
        ov_registered_cache_extend("check_free_all_bound", cfg);
    testrun(0 != cache);
    testrun(2 == cache->capacity);

    const uint64_t wait = g_flag_wait_usec;
    g_flag_wait_usec = 20 * 1000;

    testrun(!atomic_flag_test_and_set(&cache->in_use));

    pthread_t releaser;
    testrun(0 == pthread_create(&releaser, 0, release_flag_later, cache));

    ov_registered_cache_free_all();

    // the busy cache was left out: not emptied
    testrun(2 == cache->capacity);

    testrun(0 == pthread_join(releaser, 0));

    g_flag_wait_usec = wait;

    // free again, it is emptied now
    ov_registered_cache_free_all();
    testrun(0 == cache->capacity);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct freer {
    atomic_bool done;
};

static void *free_all_thread(void *arg) {

    struct freer *freer = arg;

    ov_registered_cache_free_all();
    atomic_store(&freer->done, true);

    return 0;
}

static int check_free_all_waits_without_registry_lock(void) {

    /* free_all waited for a busy cache with the lock of the registry held:
     * an extend of another thread waited as well, and gave up after the
     * bound of the lock (1 s), N times the timeout with N busy caches. */

    ov_registered_cache_config cfg = {.capacity = 2,
                                      .timeout_usec = 30 * 1000 * 1000};

    ov_registered_cache *cache =
        ov_registered_cache_extend("check_free_all_unlocked", cfg);
    testrun(0 != cache);
    testrun(2 == cache->capacity);

    testrun(!atomic_flag_test_and_set(&cache->in_use));
    atomic_store(&g_free_all_waits, false);

    struct freer freer = {.done = false};
    pthread_t thread;
    bool started = (0 == pthread_create(&thread, 0, free_all_thread, &freer));

    // waiting for the busy cache, or done
    for (size_t i = 0; started && (i < 5000); ++i) {

        if (atomic_load(&g_free_all_waits) || atomic_load(&freer.done))
            break;

        struct timespec msec = {.tv_nsec = 1000 * 1000};
        nanosleep(&msec, 0);
    }

    bool done_early = atomic_load(&freer.done);

    ov_registered_cache_config other_cfg = {.capacity = 2};
    ov_registered_cache *other =
        ov_registered_cache_extend("check_free_all_unlocked_other", other_cfg);

    bool still_waiting = !atomic_load(&freer.done);

    // free: emptied now
    atomic_flag_clear(&cache->in_use);

    if (started)
        pthread_join(thread, 0);

    testrun(started);
    testrun(!done_early);
    testrun(0 != other);
    testrun(still_waiting);
    testrun(0 == cache->capacity);

    ov_registered_cache_free_all();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("registered_cache", check_for_each_without_caches,
            test_ov_registered_cache_get,
            test_ov_registered_cache_put,
            test_ov_registered_cache_set_element_checker,

            check_concurrent_access,

            test_ov_registered_cache_register_extend,
            test_ov_registered_cache_free_all,
            test_ov_registered_cache_sizes_free,
            test_ov_registered_cache_size_for,
            test_ov_registered_cache_sizes_configure,
            check_free_all_keeps_caches_valid,
            check_for_each_reports_caches,
            check_register_configurer,
            check_busy_cache_is_waited_for_with_a_bound,
            check_free_all_waits_for_busy_cache_with_a_bound,
            check_free_all_waits_without_registry_lock);

#else

int main(int argc, char **argv) {

    UNUSED(argc);
    UNUSED(argv);

    return 0;
}

#endif
