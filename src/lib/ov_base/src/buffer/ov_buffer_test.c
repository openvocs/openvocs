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
        @file           ov_buffer_test.c
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2019-01-25

        @ingroup        ov_buffer

        @brief          Unit tests of


        ------------------------------------------------------------------------
*/
#include "ov_buffer.c"
#include "../../include/ov_string.h"
#include <ov_test/ov_test.h>
#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

int test_ov_buffer_create(void) {

    ov_buffer *buffer = NULL;

    buffer = ov_buffer_create(0);
    testrun(buffer);
    testrun(ov_buffer_cast(buffer));
    testrun(NULL == buffer->start);
    testrun(0 == buffer->length);
    testrun(0 == buffer->capacity);
    testrun(NULL == ov_buffer_free(buffer));

    buffer = ov_buffer_create(100);
    testrun(buffer);
    testrun(ov_buffer_cast(buffer));
    testrun(NULL != buffer->start);
    testrun(0 == buffer->length);
    testrun(100 == buffer->capacity);
    testrun(NULL == ov_buffer_free(buffer));

    buffer = ov_buffer_create(1000);
    testrun(buffer);
    testrun(ov_buffer_cast(buffer));
    testrun(NULL != buffer->start);
    testrun(0 == buffer->length);
    testrun(1000 == buffer->capacity);
    testrun(NULL == ov_buffer_free(buffer));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_buffer_from_string(void) {

    ov_buffer *buffer = NULL;

    testrun(NULL == ov_buffer_from_string(NULL));

    buffer = ov_buffer_from_string("ab");
    testrun(buffer);
    testrun(ov_buffer_cast(buffer));
    testrun(NULL != buffer->start);
    testrun(2 == buffer->length);
    testrun(3 == buffer->capacity);
    testrun(0 == strncmp("ab", (char *)buffer->start, buffer->length));

    // The content of the buffer should still be 0 - terminated
    testrun(0 == buffer->start[buffer->length]);

    testrun(NULL == ov_buffer_free(buffer));

    buffer = ov_buffer_from_string("abcd");
    testrun(buffer);
    testrun(ov_buffer_cast(buffer));
    testrun(NULL != buffer->start);
    testrun(4 == buffer->length);
    testrun(5 == buffer->capacity);
    testrun(0 == strncmp("abcd", (char *)buffer->start, buffer->length));
    // The content of the buffer should still be 0 - terminated
    testrun(0 == buffer->start[buffer->length]);

    testrun(NULL == ov_buffer_free(buffer));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_buffer_concat(void) {

    testrun(0 == ov_buffer_concat(0, 0));

    ov_buffer *b1 = ov_buffer_from_string("123");
    testrun(3 == b1->length);

    testrun(b1 == ov_buffer_concat(b1, 0));
    ov_buffer *result = ov_buffer_concat(0, b1);

    testrun(result != b1);

    testrun(0 != result);
    testrun(result->length = b1->length);
    testrun(0 == memcmp(result->start, b1->start, b1->length));

    result = ov_buffer_free(result);

    ov_buffer *empty = ov_buffer_create(1);
    empty->length = 0;

    testrun(b1 == ov_buffer_concat(b1, empty));
    testrun(3 == b1->length);

    empty = ov_buffer_free(empty);

    ov_buffer *b2 = ov_buffer_from_string("4567");
    testrun(4 == b2->length);

    // Force target buffer too small
    b1->capacity = 4;

    b1 = ov_buffer_concat(b1, b2);
    testrun(7 == b1->length);

    testrun(0 == ov_string_compare((char *)b1->start, "1234567"));

    b1 = ov_buffer_free(b1);

    // Target buffer with sufficient mem
    b1 = ov_buffer_create(7);
    strcpy((char *)b1->start, "ab");
    b1->length = 2;

    result = ov_buffer_concat(b1, b2);
    testrun(b1 == result);
    result = 0;
    testrun(6 == b1->length);

    testrun(0 == ov_string_compare((char *)b1->start, "ab4567"));

    result = ov_buffer_free(result);

    b2 = ov_buffer_free(b2);
    b1 = ov_buffer_free(b1);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_buffer_cast(void) {

    ov_buffer *buffer = ov_buffer_create(0);

    testrun(buffer);
    testrun(ov_buffer_cast(buffer));

    for (size_t i = 0; i < 0xffff; i++) {

        buffer->magic_byte = i;

        if (i == OV_BUFFER_MAGIC_BYTE) {
            testrun(ov_buffer_cast(buffer));
        } else {
            testrun(!ov_buffer_cast(buffer));
        }
    }

    buffer->magic_byte = OV_BUFFER_MAGIC_BYTE;
    testrun(NULL == ov_buffer_free(buffer));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_buffer_set(void) {

    ov_buffer *buffer = ov_buffer_create(0);

    testrun(buffer);
    testrun(ov_buffer_cast(buffer));

    char *data = "test";
    testrun(!ov_buffer_set(NULL, NULL, 0));
    testrun(!ov_buffer_set(NULL, data, strlen(data)));
    testrun(!ov_buffer_set(buffer, NULL, strlen(data)));
    testrun(!ov_buffer_set(buffer, data, 0));

    testrun(ov_buffer_set(buffer, data, strlen(data)));
    testrun(NULL != buffer->start);
    testrun(4 == buffer->length);
    testrun(4 == buffer->capacity);
    testrun(0 == strncmp(data, (char *)buffer->start, buffer->length));
    // check independent copy
    testrun(data != (char *)buffer->start);
    // check additional zero termination byte
    testrun(4 == strlen((char *)buffer->start));

    // set some longer data
    data = "abcd1234";
    testrun(ov_buffer_set(buffer, data, strlen(data)));
    testrun(NULL != buffer->start);
    testrun(8 == buffer->length);
    testrun(8 == buffer->capacity);
    testrun(0 == strncmp(data, (char *)buffer->start, buffer->length));

    // set some smaller data
    data = "1234";
    testrun(ov_buffer_set(buffer, data, strlen(data)));
    testrun(NULL != buffer->start);
    testrun(4 == buffer->length);
    testrun(8 == buffer->capacity);
    testrun(0 == strncmp(data, (char *)buffer->start, buffer->length));

    testrun(NULL == ov_buffer_free(buffer));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_buffer_clear(void) {

    ov_buffer *buffer = ov_buffer_create(0);

    testrun(buffer);
    testrun(ov_buffer_cast(buffer));

    testrun(!ov_buffer_clear(NULL));

    char *data = "test";

    // clear pointer buffer (empty)
    testrun(NULL == buffer->start);
    testrun(0 == buffer->length);
    testrun(0 == buffer->capacity);
    testrun(ov_buffer_clear(buffer));
    testrun(NULL == buffer->start);
    testrun(0 == buffer->length);
    testrun(0 == buffer->capacity);

    // clear pointer buffer (set)
    buffer->start = (uint8_t *)data;
    buffer->length = 3;
    testrun(ov_buffer_clear(buffer));
    testrun(NULL == buffer->start);
    testrun(0 == buffer->length);
    testrun(0 == buffer->capacity);

    // clear allocated buffer (set)
    testrun(ov_buffer_set(buffer, data, strlen(data)));
    testrun(ov_buffer_clear(buffer));
    testrun(NULL != buffer->start);
    testrun(0 == buffer->length);
    testrun(4 == buffer->capacity);
    for (size_t i = 0; i <= buffer->capacity; i++) {
        testrun(buffer->start[i] == 0);
    }

    // clear allocate buffer (empty)
    testrun(ov_buffer_clear(buffer));
    testrun(NULL != buffer->start);
    testrun(0 == buffer->length);
    testrun(4 == buffer->capacity);
    for (size_t i = 0; i <= buffer->capacity; i++) {
        testrun(buffer->start[i] == 0);
    }

    testrun(NULL == ov_buffer_free(buffer));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_buffer_free(void) {

    ov_buffer *buffer = ov_buffer_create(0);

    testrun(NULL == ov_buffer_free(NULL));
    testrun(NULL == ov_buffer_free(buffer));

    char *data = "test";

    // free pointer buffer (empty)
    buffer = ov_buffer_create(0);
    testrun(NULL == ov_buffer_free(buffer));

    // clear pointer buffer (set)
    buffer = ov_buffer_create(0);
    testrun(0 != buffer);

    buffer->start = (uint8_t *)data;
    buffer->length = 3;
    testrun(NULL == ov_buffer_free(buffer));

    // clear allocated buffer (set)
    buffer = ov_buffer_from_string(data);
    testrun(NULL == ov_buffer_free(buffer));

    // clear allocate buffer (empty)
    buffer = ov_buffer_from_string(data);
    testrun(ov_buffer_clear(buffer));
    testrun(NULL == ov_buffer_free(buffer));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_buffer_copy(void) {

    ov_buffer *buffer = ov_buffer_create(0);
    ov_buffer *copy = NULL;

    testrun(NULL == ov_buffer_copy(NULL, NULL));

    copy = ov_buffer_copy(NULL, buffer);
    testrun(copy != NULL);
    testrun(NULL == copy->start);
    testrun(0 == copy->length);
    testrun(0 == copy->capacity);
    copy = ov_buffer_free(copy);
    testrun(0 == copy);

    testrun(NULL == ov_buffer_copy((void **)&copy, NULL));
    testrun(copy == NULL);

    // copy empty pointer buffer
    testrun(ov_buffer_copy((void **)&copy, buffer));
    testrun(copy != NULL);
    testrun(NULL == copy->start);
    testrun(0 == copy->length);
    testrun(0 == copy->capacity);

    copy = ov_buffer_free(copy);
    testrun(0 == copy);

    char *data = "test";
    buffer->start = (uint8_t *)data;
    buffer->length = 3;

    copy = ov_buffer_copy(0, buffer);
    testrun(NULL != copy->start);
    testrun(3 == copy->length);
    testrun(3 == copy->capacity);
    testrun(0 == strncmp(data, (char *)copy->start, copy->length));

    copy = ov_buffer_free(copy);
    testrun(0 == copy);

    // copy non empty pointer buffer
    testrun(NULL != ov_buffer_copy((void **)&copy, buffer));
    testrun(copy);
    testrun(NULL != copy->start);
    testrun(3 == copy->length);
    testrun(3 == copy->capacity);
    testrun(0 == strncmp(data, (char *)copy->start, copy->length));

    // copy from allocated to pointer buffer
    testrun(buffer == ov_buffer_copy((void **)&buffer, copy));
    testrun(NULL != buffer->start);
    testrun(3 == buffer->length);
    testrun(3 == buffer->capacity);
    testrun(0 == strncmp(data, (char *)buffer->start, buffer->length));
    testrun(copy->start != buffer->start);

    // copy with longer data
    data = "12345678";
    testrun(ov_buffer_set(buffer, data, strlen(data)));
    testrun(copy == ov_buffer_copy((void **)&copy, buffer));
    testrun(NULL != copy->start);
    testrun(8 == copy->length);
    testrun(8 == copy->capacity);
    testrun(0 == strncmp(data, (char *)copy->start, copy->length));

    testrun(NULL == ov_buffer_free(buffer));
    testrun(NULL == ov_buffer_free(copy));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_buffer_dump(void) {

    ov_buffer *buffer = ov_buffer_create(0);

    testrun(!ov_buffer_dump(NULL, NULL));
    testrun(!ov_buffer_dump(NULL, buffer));
    testrun(!ov_buffer_dump(stdout, NULL));

    // dump empty pointer buffer
    testrun(ov_buffer_dump(stdout, buffer));

    char *data = "test";
    buffer->start = (uint8_t *)data;
    buffer->length = 3;
    // dump non empty pointer buffer
    testrun(ov_buffer_dump(stdout, buffer));

    testrun(ov_buffer_set(buffer, data, strlen(data)));
    testrun(ov_buffer_dump(stdout, buffer));

    testrun(NULL == ov_buffer_free(buffer));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_buffer_push(void) {

    ov_buffer *buffer = ov_buffer_create(0);
    testrun(buffer);
    testrun(buffer->capacity == 0);

    testrun(!ov_buffer_push(NULL, NULL, 0));
    testrun(!ov_buffer_push(NULL, "test", 4));
    testrun(!ov_buffer_push(buffer, NULL, 4));
    testrun(!ov_buffer_push(buffer, "test", 0));

    testrun(NULL == buffer->start);
    testrun(0 == buffer->length);
    testrun(0 == buffer->capacity);

    testrun(ov_buffer_push(buffer, "test", 4));
    testrun(NULL != buffer->start);
    testrun(4 == buffer->length);
    testrun(4 <= buffer->capacity);
    testrun(0 == strncmp((char *)buffer->start, "test", 4));

    // data is read only
    static const char abcd[] = "abcd";
    testrun(ov_buffer_push(buffer, abcd, 2));
    testrun(NULL != buffer->start);
    testrun(6 == buffer->length);
    testrun(6 <= buffer->capacity);
    testrun(0 == strncmp((char *)buffer->start, "testab", 6));

    testrun(ov_buffer_push(buffer, "abcd", 4));
    testrun(NULL != buffer->start);
    testrun(10 == buffer->length);
    testrun(10 <= buffer->capacity);
    testrun(0 == strncmp((char *)buffer->start, "testababcd", 10));

    testrun(NULL == ov_buffer_free(buffer));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_push_own_data(void) {

    // a part of the buffer, which moves as it grows
    ov_buffer *buffer = ov_buffer_create(16);
    testrun(buffer);
    testrun(ov_buffer_push(buffer, "0123456789", 10));

    for (int i = 0; i < 10; i++)
        testrun(ov_buffer_push(buffer, buffer->start + 2, 8));

    testrun(90 == buffer->length);
    testrun(0 == memcmp(buffer->start, "0123456789", 10));
    for (int i = 0; i < 10; i++)
        testrun(0 == memcmp(buffer->start + 10 + 8 * i, "23456789", 8));

    // all of it
    testrun(ov_buffer_push(buffer, buffer->start, buffer->length));
    testrun(180 == buffer->length);
    testrun(0 == memcmp(buffer->start, buffer->start + 90, 90));

    testrun(NULL == ov_buffer_free(buffer));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_allocation_failure_and_push_overflow(void) {

    /* OV_ASSERT only logs in release builds: create and copy must not
     * dereference a buffer which failed to be allocated, push checks
     * length + size (+ 1 excess byte) for overflow. */

    testrun(NULL == ov_buffer_create(SIZE_MAX));

    ov_buffer *buffer = ov_buffer_create(10);
    testrun(buffer);

    /* A length which cannot be allocated for the copy. */
    size_t length = buffer->length;
    buffer->length = SIZE_MAX;
    testrun(NULL == ov_buffer_copy(NULL, buffer));

    buffer->length = SIZE_MAX - 4;
    testrun(!ov_buffer_push(buffer, "test", 4));
    testrun(SIZE_MAX - 4 == buffer->length);
    testrun(10 <= buffer->capacity);

    buffer->length = length;
    testrun(ov_buffer_push(buffer, "test", 4));
    testrun(4 == buffer->length);

    testrun(NULL == ov_buffer_free(buffer));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_buffer_data_functions(void) {

    ov_data_function func = ov_buffer_data_functions();
    testrun(func.clear == ov_buffer_clear);
    testrun(func.free == ov_buffer_free);
    testrun(func.copy == ov_buffer_copy);
    testrun(func.dump == ov_buffer_dump);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_large_buffer_not_cached(void) {

    /* The capacity is cleared with each free: a large buffer does not come
     * back for a small request, a cached one comes back cleared. */

    ov_buffer_enable_caching(1);

    ov_buffer *buffer = ov_buffer_create(MAX_CACHED_CAPACITY + 1);
    testrun(buffer);
    testrun(MAX_CACHED_CAPACITY + 1 == buffer->capacity);
    testrun(0 == ov_buffer_free(buffer));

    buffer = ov_buffer_create(8);
    testrun(buffer);
    testrun(8 == buffer->capacity);
    testrun(0 == ov_buffer_free(buffer));

    buffer = ov_buffer_create(MAX_CACHED_CAPACITY);
    testrun(buffer);
    testrun(MAX_CACHED_CAPACITY == buffer->capacity);

    // content behind length, as after a direct write or a shortened buffer
    memset(buffer->start, 's', buffer->capacity);
    buffer->length = 1;

    ov_buffer const *cached = buffer;
    testrun(0 == ov_buffer_free(buffer));

    buffer = ov_buffer_create(8);
    testrun(cached == buffer);
    testrun(MAX_CACHED_CAPACITY == buffer->capacity);

    for (size_t i = 0; i < buffer->capacity; i++) {
        testrun(0 == buffer->start[i]);
    }

    testrun(0 == ov_buffer_free(buffer));

    ov_registered_cache_free_all();
    g_cache = NULL;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_buffer_enable_caching(void) {

    ov_buffer_enable_caching(1);

    ov_buffer *buffer = ov_buffer_create(3);

    testrun(0 != buffer);
    testrun(3 <= buffer->capacity);

    testrun(0 == ov_buffer_free(buffer));

    ov_buffer *buffer_2 = ov_buffer_create(2);

    /*
     * Since we cache, and `buffer` was only freed, `buffer_2` should actually
     * be `buffer`
     *
     * BEWARE:
     * This actually tests implementation details,
     * but the only way I see to test anything reasonable in here...
     */

    testrun(buffer == buffer_2);
    testrun(2 <= buffer_2->capacity);

    testrun(0 == ov_buffer_free(buffer_2));

    buffer_2 = ov_buffer_create(7);

    testrun(buffer == buffer_2);

    /* Don't need `buffer` as reference any more */
    buffer = 0;

    testrun(7 <= buffer_2->capacity);

    buffer_2 = ov_buffer_free(buffer_2);
    testrun(0 == buffer_2);

    /* A cache which cannot be extended stays as it is */
    ov_registered_cache *cache = g_cache;
    testrun(0 != cache);
    ov_buffer_enable_caching(SIZE_MAX / sizeof(void *));
    testrun(cache == g_cache);

    /* Should enable default cache size */
    ov_buffer_enable_caching(0);

    buffer = ov_buffer_create(3);

    testrun(0 != buffer);
    testrun(3 <= buffer->capacity);

    testrun(0 == ov_buffer_free(buffer));

    /* Now check if we get the same buffer again ... */
    /* See note further up */

    buffer_2 = ov_buffer_create(2);

    testrun(buffer == buffer_2);
    testrun(2 <= buffer_2->capacity);

    testrun(0 == ov_buffer_free(buffer_2));

    buffer_2 = ov_buffer_create(7);

    testrun(buffer == buffer_2);
    testrun(7 <= buffer_2->capacity);

    buffer_2 = ov_buffer_free(buffer_2);

    testrun(0 == buffer_2);

    ov_registered_cache_free_all();
    g_cache = NULL;
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_buffer_shift(void) {

    ov_buffer *buffer = ov_buffer_create(100);

    testrun(buffer);
    testrun(NULL != buffer->start);
    testrun(0 == buffer->length);
    testrun(100 == buffer->capacity);

    for (size_t i = 0; i < 100; i++) {
        buffer->start[i] = i;
    }
    buffer->length = 100;

    uint8_t *ptr = buffer->start + 10;

    testrun(!ov_buffer_shift(NULL, NULL));
    testrun(!ov_buffer_shift(buffer, NULL));
    testrun(!ov_buffer_shift(NULL, ptr));

    testrun(ov_buffer_shift(buffer, ptr));
    // ov_buffer_dump(stdout, buffer);
    testrun(buffer->start[0] == 10);
    testrun(buffer->length == 90);
    testrun(buffer->capacity == 100);

    for (size_t i = 0; i < 100; i++) {

        if (i < 90) {
            testrun(buffer->start[i] == i + 10);
        } else {
            testrun(buffer->start[i] == 0);
        }
    }

    // try to shift > length
    ptr = buffer->start + buffer->length + 1;
    testrun(!ov_buffer_shift(buffer, ptr));
    testrun(buffer->start[0] == 10);
    testrun(buffer->length == 90);
    testrun(buffer->capacity == 100);

    // try to shift by length
    ptr = buffer->start + buffer->length;
    testrun(ov_buffer_shift(buffer, ptr));
    testrun(buffer->start[0] == 0);
    testrun(buffer->length == 0);
    testrun(buffer->capacity == 100);

    char *somewhere = "somewhere";

    ptr = (uint8_t *)somewhere;
    testrun(!ov_buffer_shift(buffer, ptr));

    testrun(NULL == ov_buffer_free(buffer));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_buffer_shift_length(void) {

    ov_buffer *buffer = ov_buffer_create(100);

    testrun(buffer);
    testrun(NULL != buffer->start);
    testrun(0 == buffer->length);
    testrun(100 == buffer->capacity);

    for (size_t i = 0; i < 100; i++) {
        buffer->start[i] = i;
    }
    buffer->length = 100;

    testrun(!ov_buffer_shift_length(NULL, 0));
    testrun(!ov_buffer_shift_length(NULL, 10));

    testrun(ov_buffer_shift_length(buffer, 0));

    testrun(ov_buffer_shift_length(buffer, 10));
    testrun(buffer->start[0] == 10);
    testrun(buffer->length == 90);
    testrun(buffer->capacity == 100);

    for (size_t i = 0; i < 100; i++) {

        if (i < 90) {
            testrun(buffer->start[i] == i + 10);
        } else {
            testrun(buffer->start[i] == 0);
        }
    }

    // try to shift > length
    testrun(!ov_buffer_shift_length(buffer, buffer->length + 1));
    testrun(buffer->start[0] == 10);
    testrun(buffer->length == 90);
    testrun(buffer->capacity == 100);

    // try to shift by length
    testrun(ov_buffer_shift_length(buffer, buffer->length));
    testrun(buffer->start[0] == 0);
    testrun(buffer->length == 0);
    testrun(buffer->capacity == 100);

    testrun(!ov_buffer_shift_length(buffer, 1000));

    testrun(NULL == ov_buffer_free(buffer));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_buffer_extend(void) {

    ov_buffer *buffer = ov_buffer_create(1);

    testrun(buffer);
    testrun(NULL != buffer->start);
    testrun(0 == buffer->length);
    testrun(1 == buffer->capacity);

    buffer->start[0] = 'a';
    buffer->length = 1;

    testrun(!ov_buffer_extend(NULL, 0));
    testrun(!ov_buffer_extend(buffer, 0));
    testrun(!ov_buffer_extend(NULL, 1));

    testrun(ov_buffer_extend(buffer, 1));
    testrun(buffer->length == 1);
    testrun(buffer->capacity == 2);
    testrun(buffer->start[0] == 'a');

    testrun(ov_buffer_extend(buffer, 100));
    testrun(buffer->length == 1);
    testrun(buffer->capacity == 102);
    testrun(buffer->start[0] == 'a');

    testrun(ov_buffer_extend(buffer, 10));
    testrun(buffer->length == 1);
    testrun(buffer->capacity == 112);
    testrun(buffer->start[0] == 'a');

    testrun(ov_buffer_extend(buffer, 8));
    testrun(buffer->length == 1);
    testrun(buffer->capacity == 120);
    testrun(buffer->start[0] == 'a');

    testrun(NULL == ov_buffer_free(buffer));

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

int check_shift_large_buffer(void) {

    /* The payload left is moved within the buffer, not copied to an array
     * on the stack: a buffer of 32 MiB is no stack overflow. */

    const size_t size = 32 * 1024 * 1024;

    ov_buffer *buffer = ov_buffer_create(size);
    testrun(buffer);
    testrun(buffer->capacity >= size);

    for (size_t i = 0; i < size; i++)
        buffer->start[i] = (uint8_t)(1 + (i % 251));

    buffer->length = size;

    testrun(ov_buffer_shift_length(buffer, 3));
    testrun(size - 3 == buffer->length);

    for (size_t i = 0; i < buffer->length; i += 4099)
        testrun(buffer->start[i] == (uint8_t)(1 + ((i + 3) % 251)));

    // the bytes behind the payload are cleared
    testrun(0 == buffer->start[size - 1]);
    testrun(0 == buffer->start[size - 2]);
    testrun(0 == buffer->start[size - 3]);

    testrun(ov_buffer_shift(buffer, buffer->start + buffer->length - 2));
    testrun(2 == buffer->length);
    testrun(buffer->start[0] == (uint8_t)(1 + ((size - 2) % 251)));
    testrun(buffer->start[1] == (uint8_t)(1 + ((size - 1) % 251)));
    testrun(0 == buffer->start[2]);
    testrun(0 == buffer->start[size - 4]);

    testrun(!ov_buffer_shift_length(buffer, 3));
    testrun(ov_buffer_shift_length(buffer, 2));
    testrun(0 == buffer->length);

    testrun(NULL == ov_buffer_free(buffer));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_pointer_buffer_and_overlap(void) {

    /* A buffer with capacity 0 points to memory of somebody else: extend
     * does not hand it to realloc, concat checks the result of extend,
     * push does not copy from NULL for an empty buffer. */

    char foreign[] = "0123456789";

    ov_buffer pointer = {.magic_byte = OV_BUFFER_MAGIC_BYTE,
                         .start = (uint8_t *)foreign,
                         .length = 4,
                         .capacity = 0};

    testrun(ov_buffer_extend(&pointer, 6));
    testrun(pointer.start != (uint8_t *)foreign);
    testrun(10 == pointer.capacity);
    testrun(4 == pointer.length);
    testrun(0 == memcmp(pointer.start, "0123", 4));
    testrun(0 == strcmp(foreign, "0123456789"));
    free(pointer.start);

    pointer = (ov_buffer){.magic_byte = OV_BUFFER_MAGIC_BYTE,
                          .start = (uint8_t *)foreign,
                          .length = 4,
                          .capacity = 0};

    ov_buffer *other = ov_buffer_from_string("abcdef");
    testrun(&pointer == ov_buffer_concat(&pointer, other));
    testrun(10 == pointer.length);
    testrun(pointer.capacity >= 10);
    testrun(0 == memcmp(pointer.start, "0123abcdef", 10));
    testrun(0 == strcmp(foreign, "0123456789"));
    free(pointer.start);

    // an empty buffer
    ov_buffer empty = {.magic_byte = OV_BUFFER_MAGIC_BYTE};
    testrun(ov_buffer_push(&empty, "xyz", 3));
    testrun(3 == empty.length);
    testrun(0 == memcmp(empty.start, "xyz", 3));
    testrun(&empty == ov_buffer_concat(&empty, other));
    testrun(9 == empty.length);
    testrun(0 == memcmp(empty.start, "xyzabcdef", 9));
    free(empty.start);

    // concat of an empty buffer changes nothing
    ov_buffer nothing = {.magic_byte = OV_BUFFER_MAGIC_BYTE};
    testrun(other == ov_buffer_concat(other, &nothing));
    testrun(6 == other->length);

    /* ov_buffer_set with data of the buffer itself: the areas overlap,
     * and a buffer which has to grow must not free the data first. */

    ov_buffer *buffer = ov_buffer_create(16);
    testrun(buffer);
    testrun(ov_buffer_set(buffer, "0123456789", 10));

    testrun(ov_buffer_set(buffer, buffer->start + 2, 8));
    testrun(8 == buffer->length);
    testrun(0 == memcmp(buffer->start, "23456789", 8));

    testrun(ov_buffer_set(buffer, buffer->start + 1, 7));
    testrun(0 == memcmp(buffer->start, "3456789", 7));

    // more than the buffer holds behind data
    testrun(!ov_buffer_set(buffer, buffer->start + 1, buffer->capacity + 10));
    testrun(7 == buffer->length);
    testrun(0 == memcmp(buffer->start, "3456789", 7));

    buffer = ov_buffer_free(buffer);
    other = ov_buffer_free(other);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_empty_string_and_dump(void) {

    /* The buffer of an empty string is an empty buffer, not NULL as the
     * one of no string. */

    testrun(NULL == ov_buffer_from_string(NULL));

    ov_buffer *buffer = ov_buffer_from_string("");
    testrun(buffer);
    testrun(buffer->start);
    testrun(0 == buffer->length);
    testrun(0 == buffer->start[0]);
    buffer = ov_buffer_free(buffer);

    buffer = ov_buffer_from_string("abc");
    testrun(buffer);
    testrun(3 == buffer->length);
    testrun(0 == strcmp((char *)buffer->start, "abc"));
    buffer = ov_buffer_free(buffer);

    /* The content of a buffer has no terminator: the dump printed it
     * with %s (reported by AddressSanitizer for a block of the exact
     * size, here the bytes behind the length are printed). */

    uint8_t *block = malloc(8);
    testrun(block);
    memcpy(block, "abcdWXYZ", 8);

    ov_buffer view = {.magic_byte = OV_BUFFER_MAGIC_BYTE,
                      .start = block,
                      .length = 4,
                      .capacity = 0};

    char *text = NULL;
    size_t text_size = 0;

    FILE *stream = open_memstream(&text, &text_size);
    testrun(stream);
    testrun(ov_buffer_dump(stream, &view));
    fclose(stream);

    testrun(text);
    testrun(strstr(text, "content  abcd\n"));
    testrun(!strstr(text, "abcdW"));
    free(text);
    text = NULL;

    // exactly the content, nothing behind it to stop the read
    view.length = 8;
    stream = open_memstream(&text, &text_size);
    testrun(stream);
    testrun(ov_buffer_dump(stream, &view));
    fclose(stream);
    testrun(strstr(text, "content  abcdWXYZ\n"));
    free(text);
    text = NULL;
    free(block);

    // no content at all
    view.start = NULL;
    view.length = 0;
    stream = open_memstream(&text, &text_size);
    testrun(stream);
    testrun(ov_buffer_dump(stream, &view));
    fclose(stream);
    testrun(strstr(text, "content  \n"));
    free(text);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_buffer_decisions(void) {

    char text[] = "0123456789";

    /* extend */

    testrun(!ov_buffer_extend(NULL, 10));

    ov_buffer *buffer = ov_buffer_create(8);
    testrun(buffer);
    testrun(!ov_buffer_extend(buffer, 0));
    testrun(8 == buffer->capacity);
    testrun(ov_buffer_set(buffer, "abcd", 4));
    // a size nobody can count
    testrun(!ov_buffer_extend(buffer, SIZE_MAX));
    testrun(!ov_buffer_extend(buffer, SIZE_MAX - 8));
    testrun(8 == buffer->capacity);
    testrun(ov_buffer_extend(buffer, 10));
    testrun(18 == buffer->capacity);
    testrun(4 == buffer->length);
    testrun(0 == memcmp(buffer->start, "abcd", 4));
    // the new room is zeroed, with one byte behind the capacity
    for (size_t i = 4; i <= 18; i++)
        testrun(0 == buffer->start[i]);
    buffer = ov_buffer_free(buffer);

    // a pointer buffer gets a copy of its content
    ov_buffer view = {.magic_byte = OV_BUFFER_MAGIC_BYTE,
                      .start = (uint8_t *)text,
                      .length = 4};

    testrun(!ov_buffer_extend(&view, SIZE_MAX));
    testrun(!ov_buffer_extend(&view, SIZE_MAX - 4));
    testrun((uint8_t *)text == view.start);
    testrun(ov_buffer_extend(&view, 6));
    testrun((uint8_t *)text != view.start);
    testrun(10 == view.capacity);
    testrun(4 == view.length);
    testrun(0 == memcmp(view.start, "0123", 4));
    testrun(0 == view.start[4]);
    testrun(0 == view.start[10]);
    testrun(0 == strcmp(text, "0123456789"));
    free(view.start);

    // ... one without content just memory
    view = (ov_buffer){.magic_byte = OV_BUFFER_MAGIC_BYTE};
    testrun(ov_buffer_extend(&view, 3));
    testrun(view.start);
    testrun(3 == view.capacity);
    testrun(0 == view.length);
    free(view.start);

    /* concat */

    ov_buffer *b1 = ov_buffer_from_string("abc");
    ov_buffer *b2 = ov_buffer_from_string("defgh");
    testrun(b1 && b2);
    testrun(3 == b1->length);

    testrun(b1 == ov_buffer_concat(b1, NULL));
    testrun(3 == b1->length);

    // nothing in b2, or a length without content
    view = (ov_buffer){.magic_byte = OV_BUFFER_MAGIC_BYTE,
                       .start = (uint8_t *)text};
    testrun(b1 == ov_buffer_concat(b1, &view));
    testrun(3 == b1->length);
    view = (ov_buffer){.magic_byte = OV_BUFFER_MAGIC_BYTE, .length = 4};
    testrun(b1 == ov_buffer_concat(b1, &view));
    testrun(3 == b1->length);

    // fits: one octet of room in b1 (the terminator of the string)
    view = (ov_buffer){.magic_byte = OV_BUFFER_MAGIC_BYTE,
                       .start = (uint8_t *)text,
                       .length = 1};
    size_t capacity = b1->capacity;
    testrun(4 == capacity);
    testrun(b1 == ov_buffer_concat(b1, &view));
    testrun(capacity == b1->capacity);
    testrun(4 == b1->length);
    testrun(0 == memcmp(b1->start, "abc0", 4));

    // does not fit: b1 grows
    testrun(b1 == ov_buffer_concat(b1, b2));
    testrun(9 == b1->length);
    testrun(b1->capacity >= 9);
    testrun(0 == memcmp(b1->start, "abc0defgh", 9));
    testrun(5 == b2->length);

    // no b1: a copy of b2
    ov_buffer *copy = ov_buffer_concat(NULL, b2);
    testrun(copy);
    testrun(copy != b2);
    testrun(5 == copy->length);
    testrun(0 == memcmp(copy->start, "defgh", 5));
    copy = ov_buffer_free(copy);
    testrun(NULL == ov_buffer_concat(NULL, NULL));

    // lengths which cannot be added: refused before anything is copied
    view = (ov_buffer){.magic_byte = OV_BUFFER_MAGIC_BYTE,
                       .start = (uint8_t *)text,
                       .length = SIZE_MAX - 1};
    testrun(NULL == ov_buffer_concat(&view, b2));
    view.length = SIZE_MAX - 5;
    testrun(NULL == ov_buffer_concat(&view, b2));
    testrun((uint8_t *)text == view.start);

    b1 = ov_buffer_free(b1);
    b2 = ov_buffer_free(b2);

    /* strlist */

    testrun(NULL == ov_buffer_from_strlist_internal(NULL));
    {
        char const *empty_list[] = {NULL};
        buffer = ov_buffer_from_strlist_internal(empty_list);
        testrun(buffer);
        testrun(1 == buffer->length);
        testrun(0 == buffer->start[0]);
        buffer = ov_buffer_free(buffer);

        size_t total = 0;
        char const *ok_list[] = {"ab", NULL};
        char const *exact_max[] = {"abc", NULL};
        char const *overflow_list[] = {"ab", "cd", NULL};
        testrun(strlist_total_length(ok_list, SIZE_MAX - 3, &total));
        testrun(SIZE_MAX - 1 == total);
        testrun(!strlist_total_length(exact_max, SIZE_MAX - 3, &total));
        testrun(!strlist_total_length(overflow_list, SIZE_MAX - 3, &total));
        testrun(!strlist_total_length(ok_list, SIZE_MAX, &total));
    }
    buffer = ov_buffer_from_strlist("ab", "", "cde");
    testrun(buffer);
    testrun(0 == strcmp((char *)buffer->start, "abcde"));
    // the terminator is part of the content
    testrun(6 == buffer->length);
    buffer = ov_buffer_free(buffer);

    /* set */

    buffer = ov_buffer_create(8);
    testrun(buffer);
    testrun(!ov_buffer_set(NULL, text, 4));
    testrun(!ov_buffer_set(buffer, NULL, 4));
    testrun(!ov_buffer_set(buffer, text, 0));
    testrun(!ov_buffer_set((ov_buffer *)(void *)text, text, 4));
    testrun(0 == buffer->length);

    testrun(ov_buffer_set(buffer, text, 8));
    testrun(8 == buffer->length);
    testrun(8 == buffer->capacity);
    // the rest of the content moved to the front (overlapping)
    testrun(ov_buffer_set(buffer, buffer->start + 2, 6));
    testrun(6 == buffer->length);
    testrun(0 == memcmp(buffer->start, "234567", 6));
    // more than there is behind a pointer into the buffer
    testrun(!ov_buffer_set(buffer, buffer->start + 4, 9));
    testrun(6 == buffer->length);
    testrun(8 == buffer->capacity);
    testrun(0 == memcmp(buffer->start, "234567", 6));
    // more than the capacity from elsewhere: the buffer grows
    testrun(ov_buffer_set(buffer, text, 10));
    testrun(10 == buffer->length);
    testrun(10 == buffer->capacity);
    testrun(0 == memcmp(buffer->start, text, 10));
    buffer = ov_buffer_free(buffer);

    /* push */

    char chunk[100] = {0};
    memset(chunk, 'c', sizeof(chunk));

    testrun(!ov_buffer_push(NULL, text, 4));
    testrun(!ov_buffer_push((ov_buffer *)(void *)text, text, 4));

    // a pointer buffer gets a copy of its content, of 64 octets at least
    view = (ov_buffer){.magic_byte = OV_BUFFER_MAGIC_BYTE,
                       .start = (uint8_t *)text,
                       .length = 4};
    testrun(!ov_buffer_push(&view, NULL, 4));
    testrun(!ov_buffer_push(&view, text, 0));
    testrun(!ov_buffer_push(&view, text, SIZE_MAX - 4));
    testrun(!ov_buffer_push(&view, text, SIZE_MAX));
    testrun((uint8_t *)text == view.start);

    testrun(ov_buffer_push(&view, "ab", 2));
    testrun((uint8_t *)text != view.start);
    testrun(64 == view.capacity);
    testrun(6 == view.length);
    testrun(0 == strcmp((char *)view.start, "0123ab"));
    testrun(0 == strcmp(text, "0123456789"));

    // filled exactly: no growth
    testrun(ov_buffer_push(&view, chunk, 58));
    testrun(64 == view.capacity);
    testrun(64 == view.length);
    // one octet more: doubled
    testrun(ov_buffer_push(&view, "z", 1));
    testrun(128 == view.capacity);
    testrun(65 == view.length);
    testrun('z' == view.start[64]);
    testrun(0 == view.start[65]);
    // doubled as often as required
    testrun(ov_buffer_push(&view, chunk, 100));
    testrun(ov_buffer_push(&view, chunk, 100));
    testrun(ov_buffer_push(&view, chunk, 100));
    testrun(512 == view.capacity);
    testrun(365 == view.length);
    testrun(0 == memcmp(view.start, "0123ab", 6));
    testrun('c' == view.start[364]);
    free(view.start);

    // an empty pointer buffer: more than 64 octets at once
    view = (ov_buffer){.magic_byte = OV_BUFFER_MAGIC_BYTE};
    testrun(ov_buffer_push(&view, chunk, 100));
    testrun(100 == view.capacity);
    testrun(100 == view.length);
    testrun(0 == memcmp(view.start, chunk, 100));
    free(view.start);

    /* equals */

    buffer = ov_buffer_from_string("abc");
    testrun(buffer);
    testrun(ov_buffer_equals(NULL, NULL));
    testrun(!ov_buffer_equals(buffer, NULL));
    testrun(!ov_buffer_equals(NULL, "abc"));
    testrun(ov_buffer_equals(buffer, "abc"));
    testrun(!ov_buffer_equals(buffer, "abd"));
    testrun(!ov_buffer_equals(buffer, "ab"));
    testrun(!ov_buffer_equals(buffer, "abcd"));
    testrun(!ov_buffer_equals(buffer, ""));
    view = (ov_buffer){.magic_byte = OV_BUFFER_MAGIC_BYTE};
    testrun(ov_buffer_equals(&view, ""));
    testrun(!ov_buffer_equals(&view, "a"));
    // a length without content
    view.length = 3;
    testrun(!ov_buffer_equals(&view, "abc"));

    /* shift */

    testrun(!ov_buffer_shift_length(NULL, 1));
    testrun(!ov_buffer_shift_length(&view, 1));
    testrun(ov_buffer_shift_length(buffer, 0));
    testrun(ov_buffer_equals(buffer, "abc"));
    testrun(!ov_buffer_shift_length(buffer, 4));
    testrun(ov_buffer_equals(buffer, "abc"));
    testrun(ov_buffer_shift_length(buffer, 1));
    testrun(ov_buffer_equals(buffer, "bc"));
    testrun(0 == buffer->start[2]);
    testrun(ov_buffer_shift_length(buffer, 2));
    testrun(0 == buffer->length);
    testrun(0 == buffer->start[0]);

    testrun(ov_buffer_set(buffer, "abc", 3));
    testrun(!ov_buffer_shift(NULL, buffer->start));
    testrun(!ov_buffer_shift(buffer, NULL));
    testrun(!ov_buffer_shift(&view, (uint8_t *)text));
    // in front of the content, behind the content
    testrun(!ov_buffer_shift(buffer, buffer->start - 1));
    testrun(!ov_buffer_shift(buffer, buffer->start + 4));
    testrun(ov_buffer_equals(buffer, "abc"));
    testrun(ov_buffer_shift(buffer, buffer->start + 2));
    testrun(ov_buffer_equals(buffer, "c"));
    testrun(ov_buffer_shift(buffer, buffer->start + 1));
    testrun(0 == buffer->length);
    buffer = ov_buffer_free(buffer);

    // a pointer buffer: the rest becomes a copy of its own
    view = (ov_buffer){.magic_byte = OV_BUFFER_MAGIC_BYTE,
                       .start = (uint8_t *)text,
                       .length = 10};
    testrun(ov_buffer_shift_length(&view, 7));
    testrun((uint8_t *)text != view.start);
    testrun(3 == view.length);
    testrun(view.capacity >= 3);
    testrun(0 == memcmp(view.start, "789", 3));
    testrun(0 == strcmp(text, "0123456789"));
    free(view.start);

    /* dump */

    testrun(!ov_buffer_dump(NULL, &view));
    testrun(!ov_buffer_dump(stdout, NULL));
    testrun(!ov_buffer_dump(stdout, text));

    /* copy */

    testrun(NULL == ov_buffer_copy(NULL, NULL));
    testrun(NULL == ov_buffer_copy(NULL, text));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_buffer", test_ov_buffer_create, test_ov_buffer_from_string,
            test_ov_buffer_concat, test_ov_buffer_cast, test_ov_buffer_set,
            test_ov_buffer_clear, test_ov_buffer_free, test_ov_buffer_copy,
            test_ov_buffer_dump, test_ov_buffer_push,
            check_push_own_data, check_allocation_failure_and_push_overflow,
            test_ov_buffer_data_functions, test_ov_buffer_enable_caching,
            check_large_buffer_not_cached,
            test_ov_buffer_shift, test_ov_buffer_shift_length,
            test_ov_buffer_extend, check_shift_large_buffer, check_pointer_buffer_and_overlap,
            check_empty_string_and_dump, check_buffer_decisions);
