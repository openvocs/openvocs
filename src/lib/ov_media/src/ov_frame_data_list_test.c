/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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

        @author         Michael J. Beer

        ------------------------------------------------------------------------
*/

#include <ov_base/ov_utils.h>

#include <ov_test/ov_test.h>

#include <ov_base/ov_linked_list.h>
#include <ov_net/ov_socket.h>

#include "ov_frame_data_list.c"

/*----------------------------------------------------------------------------*/

static bool list_is_empty(ov_frame_data_list const *list) {

    if (0 == list->frames) {
        return false;
    }

    for (size_t i = 0; i < list->capacity; ++i) {

        if (0 != list->frames[i]) {
            return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static int test_ov_frame_data_list_enable_caching(void) {

    // Get clean
    ov_registered_cache_free_all();

    // No real caching probably - however, we should be able to create & free
    ov_frame_data_list_enable_caching(0);

    ov_frame_data_list *list = ov_frame_data_list_create(12);

    testrun(0 != list);

    list = ov_frame_data_list_free(list);
    testrun(0 == list);

    // Empty cache if there
    for (size_t i = 0; i < 10; ++i) {
        ov_frame_data_list *list = ov_frame_data_list_create(1);
        free_frame_data_list(list);
    }

    // Real caching
    ov_frame_data_list_enable_caching(3);

    list = ov_frame_data_list_create(12);
    testrun(0 != list);

    ov_frame_data_list *cached = list;

    list = ov_frame_data_list_free(list);
    testrun(0 == list);

    // should have been cached
    list = ov_frame_data_list_create(12);
    testrun(list == cached);
    cached = 0;

    list = ov_frame_data_list_free(list);

    // Dealing with more lists than cache buckets available

    const size_t CACHE_SIZE = 20;

    for (size_t i = 0; i < CACHE_SIZE; ++i) {
        list = ov_frame_data_list_create(1 + i);
        testrun(0 != list);

        testrun(i <= list->capacity);
        testrun(list_is_empty(list));

        list = ov_frame_data_list_free(list);
        testrun(0 == list);
    }

    // Put non-empty lists into cache

    list = ov_frame_data_list_create(3);
    testrun(0 != list);

    testrun(3 <= list->capacity);
    testrun(list_is_empty(list));

    for (size_t i = 0; i < list->capacity; ++i) {

        ov_frame_data *data = ov_frame_data_create();
        testrun(0 != data);
        data->ssid = i;
        data = ov_frame_data_list_push_data(list, data);
        testrun(0 == data);
    }

    list = ov_frame_data_list_free(list);
    testrun(0 == list);

    ov_frame_data_list **lists =
        calloc(CACHE_SIZE + 1, sizeof(ov_frame_data_list *));

    // Check that there are really only empty frames in cache
    // We need to buffer all the lists, otherwise they are put back into the
    // cache and we will not see all cached lists
    for (size_t i = 0; i < CACHE_SIZE + 1; ++i) {

        list = ov_frame_data_list_create(1);

        testrun(1 <= list->capacity);
        testrun(list_is_empty(list));
        lists[i] = list;

        list = 0;
    }

    // and free the lists
    for (size_t i = 0; i < CACHE_SIZE + 1; ++i) {

        lists[i] = ov_frame_data_list_free(lists[i]);
        testrun(0 == lists[i]);
    }

    free(lists);
    lists = 0;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_frame_data_list_create(void) {

    testrun(0 == ov_frame_data_list_create(0));

    ov_frame_data_list *list = ov_frame_data_list_create(12);

    testrun(0 != list);
    testrun(FRAME_DATA_LIST_MAGIC_BYTES == list->magic_bytes);
    testrun(12 <= list->capacity);
    testrun(0 != list->frames);

    list = ov_frame_data_list_free(list);
    testrun(0 == list);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_frame_data_list_free(void) {

    testrun(0 == ov_frame_data_list_free(0));

    ov_frame_data_list *list = ov_frame_data_list_create(18);
    testrun(0 != list);

    list = ov_frame_data_list_free(list);
    testrun(0 == list);

    list = ov_frame_data_list_create(18);
    testrun(0 != list);

    ov_frame_data *data = ov_frame_data_create();
    testrun(0 != data);
    data->ssid = 11;

    testrun(0 == ov_frame_data_list_push_data(list, data));

    data = ov_frame_data_create();
    testrun(0 != data);
    data->ssid = 8;

    testrun(0 == ov_frame_data_list_push_data(list, data));

    list = ov_frame_data_list_free(list);
    testrun(0 == list);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_frame_data_list *
get_frame_data_list_with_exactly_num_entries(size_t n) {

    ov_frame_data_list *list = ov_frame_data_list_create(n);

    while (n != list->capacity) {

        free_frame_data_list(list);
        list = ov_frame_data_list_create(n);
    };

    return list;
}

/*----------------------------------------------------------------------------*/

static int test_ov_frame_data_list_push_data(void) {

    testrun(0 == ov_frame_data_list_push_data(0, 0));

    ov_frame_data *data = ov_frame_data_create();
    data->ssid = 13;

    testrun(data == ov_frame_data_list_push_data(0, data));

    ov_frame_data_list *list = get_frame_data_list_with_exactly_num_entries(3);
    testrun(3 == list->capacity);

    testrun(0 == ov_frame_data_list_push_data(list, data));

    data = ov_frame_data_create();
    testrun(0 != data);

    data->ssid = 13;

    ov_frame_data *old = ov_frame_data_list_push_data(list, data);

    testrun(0 != old);
    testrun(13 == old->ssid);
    testrun(old != data);
    data = 0;

    old->ssid = 14;
    testrun(0 == ov_frame_data_list_push_data(list, old));

    old = 0;

    data = ov_frame_data_create();
    data->ssid = 15;
    testrun(0 == ov_frame_data_list_push_data(list, data));

    // Pushing the very frame again changes nothing and hands back nothing:
    // the list still owns it
    testrun(0 == ov_frame_data_list_push_data(list, data));
    size_t found = 0;
    for (size_t i = 0; i < list->capacity; ++i) {
        if (data == list->frames[i]) ++found;
    }
    testrun(1 == found);

    // List exhausted
    data = ov_frame_data_create();
    data->ssid = 16;
    testrun(data == ov_frame_data_list_push_data(list, data));

    // Overwrite another entry
    data->ssid = 14;

    old = ov_frame_data_list_push_data(list, data);

    testrun(0 != old);
    testrun(14 == old->ssid);
    old = ov_frame_data_free(old);
    testrun(0 == old);

    list = ov_frame_data_list_free(list);
    testrun(0 == list);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_frame_data_list_log_limit(void) {

    /* Each frame with an SSID which is in the list already was logged,
     * and each frame for a full list as well. */

    uint64_t suppressed = 17;
    log_limit limit = {0};

    testrun(!log_due(0, 1, &suppressed));
    testrun(!log_due(&limit, 1, 0));
    testrun(17 == suppressed);

    const uint64_t start = 1000;

    // The first one is logged
    testrun(log_due(&limit, start, &suppressed));
    testrun(0 == suppressed);

    // None within the interval
    testrun(!log_due(&limit, start, &suppressed));
    testrun(!log_due(&limit, start + 1, &suppressed));
    testrun(!log_due(&limit, start + LOG_INTERVAL_USEC - 1, &suppressed));
    testrun(0 == suppressed);

    // The interval is over
    testrun(log_due(&limit, start + LOG_INTERVAL_USEC, &suppressed));
    testrun(3 == suppressed);
    testrun(!log_due(&limit, start + LOG_INTERVAL_USEC + 1, &suppressed));
    testrun(log_due(&limit, start + 2 * LOG_INTERVAL_USEC + 1, &suppressed));
    testrun(1 == suppressed);

    // The clock set back by more than an interval: not quiet until then
    atomic_store(&limit.next_usec, 5 * LOG_INTERVAL_USEC);
    testrun(!log_due(&limit, 4 * LOG_INTERVAL_USEC, &suppressed));
    testrun(log_due(&limit, 4 * LOG_INTERVAL_USEC - 1, &suppressed));
    testrun(1 == suppressed);
    testrun(5 * LOG_INTERVAL_USEC - 1 == atomic_load(&limit.next_usec));

    // The end of the clock: no wrap of the next time
    limit = (log_limit){0};
    testrun(log_due(&limit, UINT64_MAX - LOG_INTERVAL_USEC, &suppressed));
    testrun(UINT64_MAX == atomic_load(&limit.next_usec));
    testrun(!log_due(&limit, UINT64_MAX - 1, &suppressed));

    limit = (log_limit){0};
    testrun(log_due(&limit, UINT64_MAX - LOG_INTERVAL_USEC + 1, &suppressed));
    testrun(UINT64_MAX == atomic_load(&limit.next_usec));

    limit = (log_limit){0};
    testrun(log_due(&limit, UINT64_MAX - LOG_INTERVAL_USEC - 1, &suppressed));
    testrun(UINT64_MAX - 1 == atomic_load(&limit.next_usec));

    limit = (log_limit){0};
    testrun(log_due(&limit, UINT64_MAX, &suppressed));
    testrun(log_due(&limit, UINT64_MAX, &suppressed)); // nothing later
    testrun(0 == suppressed);

    /* The list uses it: 1000 frames with the same SSID, one message */

    atomic_store(&g_log_duplicate_ssid.next_usec, 0);
    atomic_store(&g_log_duplicate_ssid.suppressed, 0);

    ov_frame_data_list *list = ov_frame_data_list_create(3);
    testrun(0 != list);

    for (size_t i = 0; i < 1001; ++i) {

        ov_frame_data *data = ov_frame_data_create();
        testrun(0 != data);
        data->ssid = 13;

        ov_frame_data *old = ov_frame_data_list_push_data(list, data);
        testrun((0 == i) == (0 == old));
        old = ov_frame_data_free(old);
    }

    testrun(999 == atomic_load(&g_log_duplicate_ssid.suppressed));
    testrun(0 != atomic_load(&g_log_duplicate_ssid.next_usec));

    /* ... and frames for a full list */

    atomic_store(&g_log_list_full.next_usec, 0);
    atomic_store(&g_log_list_full.suppressed, 0);

    size_t pushed = 0;
    size_t refused = 0;

    for (uint32_t i = 0; i < list->capacity + 100; ++i) {

        ov_frame_data *data = ov_frame_data_create();
        testrun(0 != data);
        data->ssid = 100 + i;

        ov_frame_data *old = ov_frame_data_list_push_data(list, data);

        if (0 == old) {
            ++pushed;
        } else {
            testrun(old == data);
            ++refused;
            old = ov_frame_data_free(old);
        }
    }

    testrun(list->capacity == pushed + 1);
    testrun(101 == refused);
    testrun(100 == atomic_load(&g_log_list_full.suppressed));

    list = ov_frame_data_list_free(list);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_frame_data_list_pop_data(void) {

    testrun(0 == ov_frame_data_list_pop_data(0, 0));

    ov_frame_data_list *list = ov_frame_data_list_create(2);
    testrun(0 != list);

    testrun(0 == ov_frame_data_list_pop_data(list, 0));
    testrun(0 == ov_frame_data_list_pop_data(list, 1));

    ov_frame_data *data_1 = ov_frame_data_create();
    data_1->ssid = 1;

    testrun(0 == ov_frame_data_list_push_data(list, data_1));

    ov_frame_data *data_2 = ov_frame_data_create();
    data_2->ssid = 2;

    testrun(0 == ov_frame_data_list_push_data(list, data_2));

    testrun(0 == ov_frame_data_list_pop_data(list, 3));
    testrun(data_2 == ov_frame_data_list_pop_data(list, 2));
    testrun(data_1 == ov_frame_data_list_pop_data(list, 1));

    testrun(0 == ov_frame_data_list_push_data(list, data_2));
    testrun(0 == ov_frame_data_list_push_data(list, data_1));

    data_2 = 0;
    data_1 = 0;

    list = ov_frame_data_list_free(list);

    testrun(0 == list);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_frame_data_list_edge_cases(void) {

    ov_registered_cache_free_all();
    ov_frame_data_list_enable_caching(3);

    ov_frame_data_list *list = ov_frame_data_list_create(2);
    testrun(0 != list);
    testrun(2 <= list->capacity);

    /* No data to push: nothing comes back, nothing gets in */

    testrun(0 == ov_frame_data_list_push_data(list, 0));
    testrun(list_is_empty(list));

    /* Not a list: the data is handed back */

    uint32_t no_list[16] = {0};

    ov_frame_data *data = ov_frame_data_create();
    testrun(0 != data);
    data->ssid = 5;

    testrun(data ==
            ov_frame_data_list_push_data((ov_frame_data_list *)no_list, data));
    testrun(0 == ov_frame_data_list_pop_data((ov_frame_data_list *)no_list, 5));
    testrun((void *)no_list ==
            (void *)ov_frame_data_list_free((ov_frame_data_list *)no_list));

    testrun(0 == ov_frame_data_list_push_data(list, data));
    testrun(!list_is_empty(list));

    /* A list which comes back from the cache is empty: the data it held
     * was freed with it */

    ov_frame_data_list *cached = list;
    testrun(0 == ov_frame_data_list_free(list));

    list = ov_frame_data_list_create(2);
    testrun(cached == list);
    testrun(list_is_empty(list));
    testrun(0 == ov_frame_data_list_pop_data(list, 5));

    /* The cached list is too small for the entries asked for, and so many
     * of them cannot be had at all: no list */

    testrun(0 == ov_frame_data_list_free(list));
    testrun(0 == ov_frame_data_list_create(SIZE_MAX));
    testrun(0 == ov_frame_data_list_create(SIZE_MAX / sizeof(void *) + 1));

    // and the next one is as good as any other

    list = ov_frame_data_list_create(4);
    testrun(0 != list);
    testrun(4 <= list->capacity);
    testrun(list_is_empty(list));

    for (uint32_t ssid = 1; ssid <= 4; ++ssid) {
        data = ov_frame_data_create();
        testrun(0 != data);
        data->ssid = ssid;
        testrun(0 == ov_frame_data_list_push_data(list, data));
    }

    for (uint32_t ssid = 1; ssid <= 4; ++ssid) {
        data = ov_frame_data_list_pop_data(list, ssid);
        testrun(0 != data);
        testrun(ssid == data->ssid);
        testrun(0 == ov_frame_data_free(data));
    }

    testrun(list_is_empty(list));
    testrun(0 == ov_frame_data_list_free(list));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int tear_down(void) {

    ov_registered_cache_free_all();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_frame_data_list", test_ov_frame_data_list_enable_caching,
            test_ov_frame_data_list_create, test_ov_frame_data_list_free,
            test_ov_frame_data_list_push_data,
            test_ov_frame_data_list_log_limit, test_ov_frame_data_list_pop_data,
            test_ov_frame_data_list_edge_cases, tear_down);

/*----------------------------------------------------------------------------*/
