/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_ringbuffer_test.c
        @author         Michael Beer

        @date           2018-01-11

        @ingroup        ov_ringbuffer

        @brief          Unit tests of


        ------------------------------------------------------------------------
*/
#include "ov_ringbuffer.c"
#include <ov_test/ov_test.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER
 *
 *      ------------------------------------------------------------------------
 */

void count_calls(void *additional_arg, void *element_to_free) {

    if (0 == element_to_free)
        return;

    int *ip = (int *)additional_arg;

    ++*ip;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_ringbuffer_create(void) {

    testrun(0 == ov_ringbuffer_create(0, 0, 0));

    ov_ringbuffer *buffer = ov_ringbuffer_create(1, 0, 0);
    testrun(0 != buffer);
    testrun(0 != buffer->pop);
    testrun(0 != buffer->insert);
    testrun(0 != buffer->clear);
    testrun(0 != buffer->free);

    buffer->free(buffer);

    buffer = ov_ringbuffer_create(1, 0, 0);
    testrun(0 != buffer);

    buffer = buffer->free(buffer);

    /* Should work with some arbitrary additional argument as well -
     * the buffer itself would not use it in ay ways */
    buffer = ov_ringbuffer_create(1, 0, &buffer);

    buffer = buffer->free(buffer);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_impl_ringbuffer_capacity(void) {

    ov_ringbuffer *buffer = ov_ringbuffer_create(1, 0, 0);
    OV_ASSERT(0 == buffer->capacity(0));
    OV_ASSERT(1 == buffer->capacity(buffer));
    OV_ASSERT(1 == buffer->capacity(buffer));
    OV_ASSERT(1 == buffer->capacity(buffer));
    buffer->free(buffer);

    buffer = ov_ringbuffer_create(132, 0, 0);
    OV_ASSERT(132 == buffer->capacity(buffer));
    OV_ASSERT(132 == buffer->capacity(buffer));
    OV_ASSERT(132 == buffer->capacity(buffer));
    OV_ASSERT(132 == buffer->capacity(buffer));
    buffer->free(buffer);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_impl_ringbuffer_pop(void) {

    int a = 1;
    int b = 2;
    int c = 3;
    int d = 4;

    int free_count = 0;

    ov_ringbuffer *buffer = 0;
    buffer = ov_ringbuffer_create(1, count_calls, &free_count);

    testrun(0 == buffer->pop(0));
    testrun(0 == buffer->pop(buffer));

    testrun(buffer->insert(buffer, &a));
    testrun(&a == buffer->pop(buffer));

    /* Free-function should have not been called */
    testrun(0 == free_count);
    testrun(0 == buffer->pop(buffer));

    testrun(buffer->insert(buffer, &a));
    testrun(buffer->insert(buffer, &b));

    testrun(1 == free_count);
    free_count = 0;

    testrun(&b == buffer->pop(buffer));

    testrun(0 == buffer->pop(buffer));
    testrun(0 == buffer->pop(buffer));
    testrun(0 == buffer->pop(buffer));

    buffer->free(buffer);

    free_count = 0;
    buffer = ov_ringbuffer_create(3, count_calls, &free_count);

    testrun(buffer->insert(buffer, &a));
    testrun(&a == buffer->pop(buffer));
    testrun(0 == free_count);

    testrun(buffer->insert(buffer, &b));
    testrun(buffer->insert(buffer, &c));
    testrun(&b == buffer->pop(buffer));
    testrun(0 == free_count);
    testrun(&c == buffer->pop(buffer));
    testrun(0 == free_count);

    testrun(0 == buffer->pop(buffer));
    testrun(0 == free_count);

    /* This should wrap */
    testrun(buffer->insert(buffer, &d));
    testrun(buffer->insert(buffer, &c));
    testrun(buffer->insert(buffer, &b));
    testrun(buffer->insert(buffer, &a));

    testrun(1 == free_count);

    testrun(&c == buffer->pop(buffer));
    testrun(&b == buffer->pop(buffer));
    testrun(&a == buffer->pop(buffer));

    /* Buffer should now be empty again ... */
    testrun(0 == buffer->pop(buffer));
    testrun(0 == buffer->pop(buffer));

    free_count = 0;

    testrun(buffer->insert(buffer, &d));
    testrun(buffer->insert(buffer, &c));
    testrun(buffer->insert(buffer, &b));
    testrun(buffer->insert(buffer, &a));

    testrun(1 == free_count);

    testrun(buffer->insert(buffer, &d));

    testrun(2 == free_count);

    testrun(&b == buffer->pop(buffer));
    testrun(&a == buffer->pop(buffer));
    testrun(&d == buffer->pop(buffer));
    testrun(0 == buffer->pop(buffer));
    testrun(0 == buffer->pop(buffer));

    buffer->free(buffer);
    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_impl_ringbuffer_insert(void) {

    /* Since we wont use internals of the ringbuffer in here,
     * this test is not really this helpful.
     * Better tests are performed in test_impl_ringbuffer_pop()
     */
    int a = 1;
    int b = 2;
    int c = 3;
    int d = 4;

    int free_count = 0;

    ov_ringbuffer *buffer = 0;
    buffer = ov_ringbuffer_create(1, count_calls, &free_count);

    testrun(0 == buffer->insert(0, 0));

    testrun(buffer->insert(buffer, &a));

    buffer->free(buffer);

    testrun(free_count == 1);
    free_count = 0;

    buffer = ov_ringbuffer_create(1, count_calls, &free_count);

    testrun(buffer->insert(buffer, &a));
    testrun(buffer->insert(buffer, &b));

    buffer->free(buffer);

    testrun(free_count == 2);
    free_count = 0;

    /*------------------------------------------------------------------------*/

    buffer = ov_ringbuffer_create(1, count_calls, &free_count);

    testrun(0 == buffer->insert(0, 0));

    testrun(buffer->insert(buffer, &a));
    testrun(buffer->insert(buffer, &b));
    testrun(buffer->insert(buffer, &a));

    buffer->free(buffer);

    testrun(free_count == 3);
    free_count = 0;

    buffer = ov_ringbuffer_create(3, count_calls, &free_count);

    testrun(buffer->insert(buffer, &a));
    testrun(buffer->insert(buffer, &a));
    testrun(buffer->insert(buffer, &b));
    testrun(buffer->insert(buffer, &c));
    testrun(buffer->insert(buffer, &b));
    testrun(buffer->insert(buffer, &d));

    buffer->free(buffer);

    testrun(free_count == 6);
    free_count = 0;

    buffer = ov_ringbuffer_create(132, count_calls, &free_count);

    testrun(buffer->insert(buffer, &a));

    /* Fill until just before wrap should occur */
    for (size_t i = 1; i < 132; ++i) {

        testrun(buffer->insert(buffer, &b));
    }

    for (size_t i = 0; i < 3; ++i) {

        testrun(buffer->insert(buffer, &c));
    }

    buffer->free(buffer);
    testrun(free_count == 135);
    free_count = 0;

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_impl_ringbuffer_clear(void) {

    int a, b, c;

    int free_count = 0;

    testrun(!ringbuffer_clear(0));

    ov_ringbuffer *buffer = ov_ringbuffer_create(1, 0, 0);
    testrun(ringbuffer_clear(buffer));

    testrun(1 == buffer->capacity(buffer));

    testrun(buffer->insert(buffer, &a));
    testrun(ringbuffer_clear(buffer));

    /* buffer should be empty ... */
    testrun(0 == buffer->pop(buffer));
    testrun(0 == buffer->pop(buffer));

    buffer->free(buffer);

    buffer = ov_ringbuffer_create(5, count_calls, &free_count);
    testrun(ringbuffer_clear(buffer));
    testrun(0 == free_count);

    testrun(5 == buffer->capacity(buffer));

    testrun(buffer->insert(buffer, &a));
    testrun(buffer->insert(buffer, &b));
    testrun(buffer->insert(buffer, &c));

    testrun(ringbuffer_clear(buffer));
    testrun(3 == free_count);

    /* buffer should be empty ... */
    testrun(0 == buffer->pop(buffer));
    testrun(0 == buffer->pop(buffer));

    buffer = buffer->free(buffer);

    free_count = 0;

    buffer = ov_ringbuffer_create(1, count_calls, &free_count);

    testrun(buffer->insert(buffer, &a));

    testrun(buffer->clear(buffer));

    testrun(1 == free_count);

    /* buffer should be empty ... */

    testrun(0 == buffer->pop(buffer));
    testrun(0 == buffer->pop(buffer));

    buffer = buffer->free(buffer);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_impl_ringbuffer_free(void) {

    OV_ASSERT(0 == ringbuffer_free(0));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_impl_ringbuffer_get_statistics(void) {

    ov_ringbuffer *buffer = ov_ringbuffer_create(1, 0, 0);

    int a = 1;
    testrun(buffer->insert(buffer, &a));
    ov_ringbuffer_statistics stats = buffer->get_statistics(buffer);
    testrun(0 == stats.elements_dropped);
    testrun(1 == stats.elements_inserted);

    testrun(buffer->insert(buffer, &a));
    stats = buffer->get_statistics(buffer);

    for (size_t i = 1; i < 16; ++i) {

        testrun(buffer->insert(buffer, &a));
        stats = buffer->get_statistics(buffer);
        // testrun(i <= stats.elements_dropped);
        testrun(i + 2 == stats.elements_inserted);
    }

    buffer->pop(buffer);
    stats = buffer->get_statistics(buffer);
    //    testrun(16 == stats.elements_dropped);
    testrun(17 == stats.elements_inserted);

    buffer = buffer->free(buffer);

    return testrun_log_success();
}

/******************************************************************************
 *                                  CACHING
 ******************************************************************************/

static ov_ringbuffer **get_ringbuffers(size_t num, size_t capacity_single_rb) {

    OV_ASSERT(0 < num);

    ov_ringbuffer **rb = calloc(num, sizeof(ov_ringbuffer *));
    OV_ASSERT(0 != rb);

    for (size_t i = 0; i < num; ++i) {

        rb[i] = ov_ringbuffer_create(capacity_single_rb, 0, 0);
    }

    return rb;
}

/*----------------------------------------------------------------------------*/

void free_ringbuffers(ov_ringbuffer **rbs, size_t const num_ringbuffers) {

    OV_ASSERT(0 != rbs);

    for (size_t i = 0; i < num_ringbuffers; ++i) {

        if (0 != rbs[i]) {
            rbs[i]->free(rbs[i]);
        }
    }

    free(rbs);
}

/*----------------------------------------------------------------------------*/

static bool pointer_in_pointer_array(void *ptr, void **ptr_array,
                                     size_t num_entries) {

    for (size_t i = 0; i < num_entries; ++i) {

        if (ptr == ptr_array[i])
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

int test_ov_ringbuffer_enable_caching(void) {

    ov_ringbuffer_enable_caching(0);
    ov_ringbuffer_enable_caching(2);

    size_t num_ringbuffers = 4;

    ov_ringbuffer **rbs = get_ringbuffers(num_ringbuffers, 1);

    for (size_t i = 0; i < num_ringbuffers; ++i) {

        testrun(0 == rbs[i]->free(rbs[i]));
    }

    /* rb now holds the old pointers, which should reappear for new ringbuffers
     */

    ov_ringbuffer **rbs_2 = get_ringbuffers(3, 1);

    testrun(pointer_in_pointer_array(rbs_2[0], (void **)rbs, num_ringbuffers));
    testrun(pointer_in_pointer_array(rbs_2[1], (void **)rbs, num_ringbuffers));

    /* it is tempting to test for the opposite - if caching is disabled,
     * check for new ringbuffers to hold different mem locations as the
     * freed ones - however, malloc could reuse their mem anyways, thus
     * we cannot rely on that - and actually, we don't care */

    free_ringbuffers(rbs_2, 3);
    rbs_2 = 0;

    free(rbs);
    rbs = 0;

    return testrun_log_success();
}
/*----------------------------------------------------------------------------*/

int tear_down(void) {
    ov_registered_cache_free_all();
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

static size_t g_check_freed_first = 0;
static size_t g_check_freed_second = 0;

static void check_free_first(void *arg, void *element) {
    UNUSED(arg);
    UNUSED(element);
    g_check_freed_first++;
}

static void check_free_second(void *arg, void *element) {
    UNUSED(arg);
    UNUSED(element);
    g_check_freed_second++;
}

/*----------------------------------------------------------------------------*/

static int check_clear_and_cached_buffer(void) {

    int a = 1, b = 2, c = 3, d = 4;

    /* clear resets read and write: pop does not return empty slots
     * before the element inserted next. */

    ov_ringbuffer *rb = ov_ringbuffer_create(5, 0, 0);
    testrun(rb);

    testrun(rb->insert(rb, &a));
    testrun(rb->insert(rb, &b));
    testrun(&a == rb->pop(rb));

    testrun(rb->clear(rb));
    testrun(0 == rb->pop(rb));

    testrun(rb->insert(rb, &c));
    testrun(&c == rb->pop(rb));
    testrun(0 == rb->pop(rb));

    // full after a clear
    testrun(rb->insert(rb, &a));
    testrun(rb->clear(rb));

    for (size_t i = 0; i < 5; i++)
        testrun(rb->insert(rb, &d));

    for (size_t i = 0; i < 5; i++)
        testrun(&d == rb->pop(rb));

    testrun(0 == rb->pop(rb));
    testrun(0 == rb->free(rb));

    /* A buffer out of the cache keeps nothing of its former owner: free
     * function, capacity, indices and statistics are new. */

    testrun(0 == ov_ringbuffer_create(0, 0, 0));

    ov_ringbuffer_enable_caching(2);

    rb = ov_ringbuffer_create(10, check_free_first, 0);
    testrun(rb);
    testrun(10 == rb->capacity(rb));

    for (size_t i = 0; i < 7; i++)
        testrun(rb->insert(rb, &a));

    testrun(&a == rb->pop(rb));
    testrun(&a == rb->pop(rb));

    g_check_freed_first = 0;
    g_check_freed_second = 0;

    // into the cache
    testrun(0 == rb->free(rb));
    testrun(5 == g_check_freed_first);

    ov_ringbuffer *cached = ov_ringbuffer_create(3, 0, 0);
    testrun(cached == rb);
    testrun(3 == cached->capacity(cached));

    ov_ringbuffer_statistics stats = cached->get_statistics(cached);
    testrun(0 == stats.elements_inserted);
    testrun(0 == stats.elements_dropped);

    testrun(0 == cached->pop(cached));

    // 3 elements fit, the fourth drops the oldest - with the dummy free
    testrun(cached->insert(cached, &a));
    testrun(cached->insert(cached, &b));
    testrun(cached->insert(cached, &c));
    testrun(cached->insert(cached, &d));
    testrun(5 == g_check_freed_first);

    testrun(&b == cached->pop(cached));
    testrun(&c == cached->pop(cached));
    testrun(&d == cached->pop(cached));
    testrun(0 == cached->pop(cached));

    testrun(0 == cached->free(cached));

    // a bigger one out of the cache, with its own free function
    cached = ov_ringbuffer_create(40, check_free_second, 0);
    testrun(cached == rb);
    testrun(40 == cached->capacity(cached));

    for (size_t i = 0; i < 40; i++)
        testrun(cached->insert(cached, &a));

    testrun(0 == g_check_freed_second);
    testrun(cached->insert(cached, &b));
    testrun(1 == g_check_freed_second);

    testrun(0 == cached->free(cached));
    testrun(41 == g_check_freed_second);
    testrun(5 == g_check_freed_first);

    ov_registered_cache_free_all();

    // after the caches are gone
    rb = ov_ringbuffer_create(4, 0, 0);
    testrun(rb);
    testrun(rb->insert(rb, &a));
    testrun(&a == rb->pop(rb));
    testrun(0 == rb->free(rb));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_is_full(void) {

    /* Regression (97174b16): is_full cast whatever it got to a ringbuffer
     * and read capacity, write and read of it. Without the magic bytes of
     * a ringbuffer the answer is false. */

    int a = 0;

    testrun(!ov_ringbuffer_is_full(0));

    ov_ringbuffer *rb = ov_ringbuffer_create(3, 0, 0);
    testrun(rb);

    testrun(!ov_ringbuffer_is_full(rb));
    testrun(ov_ringbuffer_insert(rb, &a));
    testrun(!ov_ringbuffer_is_full(rb));
    testrun(ov_ringbuffer_insert(rb, &a));
    testrun(!ov_ringbuffer_is_full(rb));
    testrun(ov_ringbuffer_insert(rb, &a));
    testrun(ov_ringbuffer_is_full(rb));

    /* The very same full buffer without magic bytes is no ringbuffer:
     * not 'full' (false). */
    uint32_t magic = rb->magic_bytes;
    testrun(OV_RINGBUFFER_MAGIC_BYTES == magic);
    rb->magic_bytes = magic + 1;
    testrun(!ov_ringbuffer_is_full(rb));
    rb->magic_bytes = magic;
    testrun(ov_ringbuffer_is_full(rb));

    // full stays full when the oldest element is overwritten
    testrun(ov_ringbuffer_insert(rb, &a));
    testrun(ov_ringbuffer_is_full(rb));
    testrun(&a == ov_ringbuffer_pop(rb));
    testrun(!ov_ringbuffer_is_full(rb));
    testrun(&a == ov_ringbuffer_pop(rb));
    testrun(&a == ov_ringbuffer_pop(rb));
    testrun(0 == ov_ringbuffer_pop(rb));
    testrun(!ov_ringbuffer_is_full(rb));

    /* Something which only looks like a ringbuffer with one slot: 'full'
     * with the magic bytes (nothing fits in), not full without. */
    struct internal_ringbuffer fake = {0};
    fake.capacity = 1;
    testrun(!ov_ringbuffer_is_full(&fake.public_stuff));
    fake.public_stuff.magic_bytes = OV_RINGBUFFER_MAGIC_BYTES;
    testrun(ov_ringbuffer_is_full(&fake.public_stuff));
    fake.capacity = 0;
    testrun(ov_ringbuffer_is_full(&fake.public_stuff));

    /* The wrappers refuse a buffer without methods. */
    testrun(!ov_ringbuffer_insert(0, &a));
    testrun(0 == ov_ringbuffer_pop(0));
    testrun(!ov_ringbuffer_insert(&fake.public_stuff, &a));
    testrun(0 == ov_ringbuffer_pop(&fake.public_stuff));
    testrun(&fake.public_stuff == ov_ringbuffer_free(&fake.public_stuff));
    testrun(0 == ov_ringbuffer_free(0));

    // 0 is no element: it marks an empty slot
    testrun(!ov_ringbuffer_insert(rb, 0));
    testrun(0 == ov_ringbuffer_pop(rb));

    ov_ringbuffer_statistics stats = rb->get_statistics(rb);
    testrun(4 == stats.elements_inserted);
    stats = ringbuffer_get_statistics(0);
    testrun(0 == stats.elements_inserted);

    testrun(0 == ov_ringbuffer_free(rb));

    // no buffer without capacity, none which cannot be allocated
    testrun(0 == ov_ringbuffer_create(0, 0, 0));
    testrun(0 == ov_ringbuffer_create(SIZE_MAX, 0, 0));
    testrun(0 == new_buffer_create(0));
    testrun(0 == new_buffer_create(SIZE_MAX / sizeof(void *)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_ringbuffer", test_ov_ringbuffer_create,
            test_impl_ringbuffer_capacity, test_impl_ringbuffer_pop,
            test_impl_ringbuffer_insert, test_impl_ringbuffer_clear,
            test_impl_ringbuffer_free, test_impl_ringbuffer_get_statistics,
            test_ov_ringbuffer_enable_caching, tear_down, check_clear_and_cached_buffer,
            check_is_full);

/*----------------------------------------------------------------------------*/
