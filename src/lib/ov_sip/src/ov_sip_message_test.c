/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_sip_message_test.c
        @author         Markus Töpfer

        @date           2022-03-04

        Unit tests for ov_sip_message.c.

        ------------------------------------------------------------------------
*/
#include "ov_sip_message.c"
#include <ov_test/testrun.h>

int test_ov_sip_message_cast(void) {

    for (uint16_t i = 0; i < 0xFFFF; i++) {

        if (i == OV_SIP_MESSAGE_MAGIC_BYTE) {
            testrun(ov_sip_message_cast(&i));
        } else {
            testrun(!ov_sip_message_cast(&i));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_message_create(void){

    ov_sip_message *msg = ov_sip_message_create((ov_sip_message_config){0});
    testrun(msg);
    testrun(ov_sip_message_cast(msg));
    testrun(msg->buffer);
    testrun(msg->config.header.capacity == IMPL_DEFAULT_HEADER_CAPACITY);
    testrun(msg->config.buffer.default_size == IMPL_DEFAULT_BUFFER_SIZE);
    testrun(msg->body.start == NULL);
    testrun(msg->body.length == 0);
    testrun(msg->version.major == 0);
    testrun(msg->version.minor == 0);
    testrun(msg->request.method.start == NULL);
    testrun(msg->request.method.length == 0);
    testrun(msg->request.uri.start == NULL);
    testrun(msg->request.uri.length == 0);
    testrun(msg->status.phrase.start == NULL);
    testrun(msg->status.phrase.length == 0);
    testrun(msg->status.code == 0);
    for (size_t i = 0; i < msg->config.header.capacity; i++) {
        testrun(msg->header[i].name.start == NULL);
        testrun(msg->header[i].name.length == 0);
        testrun(msg->header[i].value.start == NULL);
        testrun(msg->header[i].value.length == 0);
    }
    testrun(msg->buffer->capacity == msg->config.buffer.default_size);
    testrun(msg->buffer->length == 0);
    msg = ov_sip_message_free(msg);

    ov_sip_message_config config = { .header.capacity = 10,
                                     .buffer.default_size = 100};

    msg = ov_sip_message_create(config);
    testrun(ov_sip_message_cast(msg));
    testrun(msg->buffer);
    testrun(msg->config.header.capacity == 10);
    testrun(msg->config.buffer.default_size == 100);
    testrun(msg->buffer->capacity == 100);
    msg = ov_sip_message_free(msg);

    // check with caching
    ov_sip_enable_caching(1);
    testrun(g_cache != NULL);

    msg = ov_sip_message_create((ov_sip_message_config){0});
    testrun(msg);
    testrun(ov_sip_message_cast(msg));
    ov_sip_message *msg2 = ov_sip_message_create((ov_sip_message_config){0});
    testrun(msg2);
    testrun(ov_sip_message_cast(msg2));

    ov_sip_message_free(msg);
    ov_sip_message *msg3 = ov_sip_message_create((ov_sip_message_config){0});
    testrun(msg3);
    testrun(ov_sip_message_cast(msg3));
    testrun(msg3 == msg);

    ov_sip_message_free(msg2);
    ov_sip_message *msg4 = ov_sip_message_create((ov_sip_message_config){0});
    testrun(msg4);
    testrun(ov_sip_message_cast(msg4));
    testrun(msg4 == msg2);

    ov_sip_message_free(msg3);
    ov_sip_message_free(msg4);

    // we check what we get from cache
    msg3 = ov_registered_cache_get(g_cache);
    testrun(msg3);
    testrun(msg == msg3);
    msg4 = ov_registered_cache_get(g_cache);
    testrun(!msg4);

    msg3 = ov_sip_message_free_uncached(msg3);
    testrun(!ov_registered_cache_get(g_cache));

    msg = NULL;
    msg2 = NULL;
    msg3 = NULL;
    msg4 = NULL;

    config = (ov_sip_message_config){ .header.capacity = 10,
                                      .buffer.default_size = 100};

    msg = ov_sip_message_create(config);
    testrun(msg);
    testrun(msg->config.header.capacity == 10);
    ov_sip_message_free(msg);

    // we request a message with a bigger header size
    msg2 = ov_sip_message_create(
        (ov_sip_message_config){.header.capacity = 100});
    testrun(msg2 != msg);
    // msg will point to the message wihin the cache
    testrun(msg->config.header.capacity == 10);
    testrun(msg2->config.header.capacity == 100);

    // we request a message with the same header size
    msg3 = ov_sip_message_create(config);
    testrun(msg);
    testrun(msg->config.header.capacity == 10);
    testrun(msg == msg3);

    // order for free is import! (cache size 1)
    ov_sip_message_free(msg3);
    ov_sip_message_free(msg2);

    // we request a bigger buffer size
    msg4 = ov_sip_message_create((ov_sip_message_config){
        .header.capacity = 10, .buffer.default_size = 1000});
    testrun(msg4);
    testrun(msg == msg4);
    testrun(msg4->buffer->capacity == 1000);

    // we request a smaller buffer size
    ov_sip_message_free(msg);
    msg4 = ov_sip_message_create((ov_sip_message_config){
        .header.capacity = 10, .buffer.default_size = 100});
    testrun(msg4);
    testrun(msg == msg4);
    testrun(msg4->buffer->capacity == 1000);

    // we request a smaller buffer size and bigger header size
    // this will calloc a new msg
    ov_sip_message_free(msg);
    msg4 = ov_sip_message_create((ov_sip_message_config){
        .header.capacity = 100, .buffer.default_size = 100});
    testrun(msg4);
    testrun(msg != msg4);
    testrun(msg4->buffer->capacity == 100);

    // one of the cache with more headers keeps the limit asked for
    // (the cache of size 1 holds msg: taken out first)
    testrun(msg == ov_registered_cache_get(g_cache));
    ov_sip_message_free_uncached(msg);
    ov_sip_message_free(msg4);
    ov_sip_message *small = ov_sip_message_create((ov_sip_message_config){
        .header.capacity = 10, .buffer.default_size = 100});
    testrun(small == msg4);
    testrun(10 == small->config.header.capacity);
    testrun(100 == small->header_allocated);
    msg4 = ov_sip_message_free(small);

    ov_registered_cache_free_all();
    g_cache = NULL;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_message_clear(void) {

    ov_sip_message *msg = ov_sip_message_create((ov_sip_message_config){0});
    testrun(msg);
    testrun(ov_sip_message_cast(msg));
    testrun(msg->buffer);
    testrun(msg->config.header.capacity == IMPL_DEFAULT_HEADER_CAPACITY);
    testrun(msg->config.buffer.default_size == IMPL_DEFAULT_BUFFER_SIZE);
    testrun(msg->body.start == NULL);
    testrun(msg->body.length == 0);
    testrun(msg->version.major == 0);
    testrun(msg->version.minor == 0);
    testrun(msg->request.method.start == NULL);
    testrun(msg->request.method.length == 0);
    testrun(msg->request.uri.start == NULL);
    testrun(msg->request.uri.length == 0);
    testrun(msg->status.phrase.start == NULL);
    testrun(msg->status.phrase.length == 0);
    testrun(msg->status.code == 0);
    for (size_t i = 0; i < msg->config.header.capacity; i++) {
        testrun(msg->header[i].name.start == NULL);
        testrun(msg->header[i].name.length == 0);
        testrun(msg->header[i].value.start == NULL);
        testrun(msg->header[i].value.length == 0);
    }
    testrun(msg->buffer->capacity == msg->config.buffer.default_size);
    testrun(msg->buffer->length == 0);

    char *string = "OPTIONS sip:b SIP/2.0\r\nfield:value\r\n\r\n";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_SIP_PARSER_SUCCESS == ov_sip_parse_message(msg, NULL));

    testrun(msg->body.start == NULL);
    testrun(msg->version.major == 2);
    testrun(msg->version.minor == 0);
    testrun(0 == strncmp("OPTIONS", (char *)msg->request.method.start,
                         msg->request.method.length));
    testrun(0 == strncmp("sip:b", (char *)msg->request.uri.start,
                         msg->request.uri.length));
    testrun(msg->status.phrase.start == NULL);
    testrun(msg->status.phrase.length == 0);
    testrun(msg->status.code == 0);
    testrun(0 == strncmp("field", (char *)msg->header[0].name.start,
                         msg->header[0].name.length));
    testrun(0 == strncmp("value", (char *)msg->header[0].value.start,
                         msg->header[0].value.length));
    testrun(0 == msg->header[1].name.start);
    testrun(0 == msg->header[1].value.start);
    testrun(msg->buffer->capacity == msg->config.buffer.default_size);
    testrun(msg->buffer->length == strlen(string));

    testrun(!ov_sip_message_clear(NULL));

    testrun(ov_sip_message_clear(msg));
    testrun(ov_sip_message_cast(msg));
    testrun(msg->buffer);
    testrun(msg->config.header.capacity == IMPL_DEFAULT_HEADER_CAPACITY);
    testrun(msg->config.buffer.default_size == IMPL_DEFAULT_BUFFER_SIZE);
    testrun(msg->body.start == NULL);
    testrun(msg->body.length == 0);
    testrun(msg->version.major == 0);
    testrun(msg->version.minor == 0);
    testrun(msg->request.method.start == NULL);
    testrun(msg->request.method.length == 0);
    testrun(msg->request.uri.start == NULL);
    testrun(msg->request.uri.length == 0);
    testrun(msg->status.phrase.start == NULL);
    testrun(msg->status.phrase.length == 0);
    testrun(msg->status.code == 0);
    for (size_t i = 0; i < msg->config.header.capacity; i++) {
        testrun(msg->header[i].name.start == NULL);
        testrun(msg->header[i].name.length == 0);
        testrun(msg->header[i].value.start == NULL);
        testrun(msg->header[i].value.length == 0);
    }
    testrun(msg->buffer->capacity == msg->config.buffer.default_size);
    testrun(msg->buffer->length == 0);

    msg = ov_sip_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_message_free(void) {

    ov_sip_message *msg = ov_sip_message_create((ov_sip_message_config){0});
    testrun(msg);

    testrun(NULL == ov_sip_message_free(NULL));
    testrun(NULL == ov_sip_message_free(msg));

    msg = ov_sip_message_create((ov_sip_message_config){0});

    testrun(g_cache == NULL);
    ov_sip_enable_caching(1);
    testrun(g_cache != NULL);

    testrun(NULL == ov_sip_message_free(msg));

    ov_sip_message *msg2 = ov_registered_cache_get(g_cache);
    testrun(msg == msg2);

    testrun(NULL == ov_sip_message_free(msg2));
    msg2 = ov_sip_message_create((ov_sip_message_config){0});
    testrun(msg == msg2);
    testrun(NULL == ov_registered_cache_get(g_cache));

    testrun(NULL == ov_sip_message_free(msg2));

    ov_registered_cache_free_all();
    g_cache = NULL;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_message_free_uncached(void) {

    ov_sip_message *msg = ov_sip_message_create((ov_sip_message_config){0});
    testrun(msg);

    testrun(NULL == ov_sip_message_free_uncached(NULL));
    testrun(NULL == ov_sip_message_free_uncached(msg));

    msg = ov_sip_message_create((ov_sip_message_config){0});

    testrun(g_cache == NULL);
    ov_sip_enable_caching(1);
    testrun(g_cache != NULL);

    testrun(NULL == ov_sip_message_free_uncached(msg));
    testrun(NULL == ov_registered_cache_get(g_cache));

    ov_registered_cache_free_all();
    g_cache = NULL;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_enable_caching(void) {

    ov_sip_message *msg = ov_sip_message_create((ov_sip_message_config){0});
    testrun(msg);

    testrun(g_cache == NULL);
    ov_sip_enable_caching(1);
    testrun(g_cache != NULL);

    testrun(NULL == ov_sip_message_free(msg));

    ov_sip_message *msg2 = ov_registered_cache_get(g_cache);
    testrun(msg == msg2);

    ov_registered_cache_free_all();
    g_cache = NULL;

    ov_sip_message_free(msg2);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_message_config_init(void) {

    ov_sip_message_config config =
        ov_sip_message_config_init((ov_sip_message_config){0});

    testrun(config.header.capacity == IMPL_DEFAULT_HEADER_CAPACITY);
    testrun(config.header.max_bytes_method_name ==
            IMPL_DEFAULT_MAX_METHOD_NAME);
    testrun(config.header.max_bytes_line == IMPL_DEFAULT_MAX_HEADER_LINE);
    testrun(config.buffer.default_size == IMPL_DEFAULT_BUFFER_SIZE);
    testrun(config.buffer.max_size == IMPL_DEFAULT_MAX_MESSAGE_SIZE);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_shift_trailing_bytes(void) {

    ov_sip_message *msg = ov_sip_message_invite("a@b");
    ov_sip_message *dest = NULL;
    testrun(msg);

    size_t length = msg->buffer->length;
    uint8_t *start = msg->buffer->start;

    /* next out of the buffer */

    testrun(!ov_sip_message_shift_trailing_bytes(msg, start - 1, &dest));
    testrun(!ov_sip_message_shift_trailing_bytes(msg, start + length + 1,
                                                 &dest));
    testrun(!dest);
    testrun(length == msg->buffer->length);

    testrun(ov_sip_message_shift_trailing_bytes(msg, start + length, &dest));
    testrun(!dest);

    testrun(ov_sip_message_shift_trailing_bytes(msg, start + length - 2,
                                                &dest));
    testrun(dest);
    testrun(length - 2 == msg->buffer->length);
    testrun(ov_buffer_equals(dest->buffer, "\r\n"));

    dest = ov_sip_message_free(dest);
    msg = ov_sip_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_message_limits(void) {

    /* some header capacity which is no size of memory */

    ov_sip_message_config config = {.header.capacity = SIZE_MAX};
    testrun(!ov_sip_message_create(config));

    config.header.capacity = SIZE_MAX / sizeof(ov_sip_header);
    testrun(!ov_sip_message_create(config));

    config.header.capacity = 3;
    ov_sip_message *msg = ov_sip_message_create(config);
    testrun(msg);
    testrun(3 == msg->config.header.capacity);
    testrun(IMPL_DEFAULT_BUFFER_SIZE == msg->config.buffer.default_size);

    /* open capacity */

    testrun(!ov_sip_message_ensure_open_capacity(NULL, 10));
    testrun(!ov_sip_message_ensure_open_capacity(msg, 0));

    size_t capacity = msg->buffer->capacity;
    testrun(capacity >= IMPL_DEFAULT_BUFFER_SIZE);

    // there already
    testrun(ov_sip_message_ensure_open_capacity(msg, 1));
    testrun(ov_sip_message_ensure_open_capacity(msg, capacity));
    testrun(capacity == msg->buffer->capacity);

    testrun(ov_buffer_set(msg->buffer, "0123456789", 10));
    testrun(ov_sip_message_ensure_open_capacity(msg, capacity - 10));
    testrun(capacity == msg->buffer->capacity);

    // one byte more: the buffer grows, the content is kept
    testrun(ov_sip_message_ensure_open_capacity(msg, capacity - 9));
    testrun(capacity + 1 == msg->buffer->capacity);
    testrun(10 == msg->buffer->length);
    testrun(0 == memcmp(msg->buffer->start, "0123456789", 10));

    // what was parsed does not point to the former buffer
    const uint8_t *former = msg->buffer->start;
    msg->body = (ov_memory_pointer){.start = former, .length = 1};
    msg->header[0].name = msg->body;
    testrun(ov_sip_message_ensure_open_capacity(msg, 3 * capacity));
    testrun((former == msg->buffer->start) == (NULL != msg->body.start));
    testrun((former == msg->buffer->start) ==
            (NULL != msg->header[0].name.start));
    testrun(3 * capacity + 10 == msg->buffer->capacity);
    testrun(ov_buffer_equals(msg->buffer, "0123456789"));

    uint8_t *start = msg->buffer->start;
    msg->buffer->start = NULL;
    testrun(!ov_sip_message_ensure_open_capacity(msg, 10));
    msg->buffer->start = start;

    /* trailing bytes */

    ov_sip_message *dest = NULL;

    testrun(!ov_sip_message_shift_trailing_bytes(NULL, start, &dest));
    testrun(!ov_sip_message_shift_trailing_bytes(msg, NULL, &dest));
    testrun(!ov_sip_message_shift_trailing_bytes(msg, start, NULL));

    msg->buffer->start = NULL;
    testrun(!ov_sip_message_shift_trailing_bytes(msg, start, &dest));
    msg->buffer->start = start;
    testrun(!dest);

    testrun(ov_sip_message_shift_trailing_bytes(msg, start + 4, &dest));
    testrun(dest);
    testrun(ov_buffer_equals(msg->buffer, "0123"));
    testrun(ov_buffer_equals(dest->buffer, "456789"));
    testrun(3 == dest->config.header.capacity);
    testrun(0 == msg->buffer->start[4]);

    dest = ov_sip_message_free(dest);

    // all bytes
    testrun(ov_sip_message_shift_trailing_bytes(msg, start, &dest));
    testrun(dest);
    testrun(0 == msg->buffer->length);
    testrun(ov_buffer_equals(dest->buffer, "0123"));
    dest = ov_sip_message_free(dest);

    /* a message without buffer */

    ov_buffer *buffer = msg->buffer;
    msg->buffer = NULL;

    testrun(!ov_sip_message_ensure_open_capacity(msg, 10));
    testrun(!ov_sip_message_shift_trailing_bytes(msg, start, &dest));

    msg->header[0].name.start = start;
    msg->status.code = 200;
    testrun(ov_sip_message_clear(msg));
    testrun(NULL == msg->header[0].name.start);
    testrun(0 == msg->status.code);
    testrun(NULL == msg->buffer);

    msg->buffer = buffer;
    msg = ov_sip_message_free(msg);
    testrun(NULL == msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_popped_message_reused_from_cache(void) {

    /* A message of ov_sip_message_pop knows its header slots: once freed
     * into the cache, it is handed out again (before, header_allocated was
     * 0 and each one of the cache was thrown away) */

    ov_sip_enable_caching(1);
    testrun(g_cache != NULL);

    ov_sip_message_config config = {0};
    ov_sip_parser_state state = OV_SIP_PARSER_ERROR;

    const char *one = "BYE sip:a@b SIP/2.0\r\n\r\n";
    ov_buffer *input = ov_buffer_from_string(one);
    testrun(input);

    ov_sip_message *msg = ov_sip_message_pop(&input, &config, &state);
    testrun(msg);
    testrun(OV_SIP_PARSER_SUCCESS == state);
    testrun(NULL == input);
    testrun(msg->header_allocated == msg->config.header.capacity);

    ov_sip_message *popped = msg;
    msg = ov_sip_message_free(msg);
    testrun(NULL == msg);

    msg = ov_sip_message_create((ov_sip_message_config){0});
    testrun(msg);
    testrun(msg == popped);
    testrun(msg->header_allocated >= msg->config.header.capacity);

    msg = ov_sip_message_free(msg);

    ov_registered_cache_free_all();
    g_cache = NULL;

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_sip_message_cast);
    testrun_test(test_ov_sip_message_create);
    testrun_test(test_ov_sip_message_clear);
    testrun_test(test_ov_sip_message_free);
    testrun_test(test_ov_sip_message_free_uncached);
    testrun_test(test_ov_sip_enable_caching);
    testrun_test(test_ov_sip_message_config_init);
    testrun_test(test_regression_shift_trailing_bytes);
    testrun_test(test_message_limits);
    testrun_test(test_popped_message_reused_from_cache);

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
