/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_http_message_test.c
        @author         Markus Töpfer

        @date           2020-12-10

        Unit tests for ov_http_message.c.

        ------------------------------------------------------------------------
*/
#include "ov_http_message.c"
#include <ov_test/testrun.h>

int test_ov_http_message_cast(void) {

    for (uint16_t i = 0; i < 0xFFFF; i++) {

        if (i == OV_HTTP_MESSAGE_MAGIC_BYTE) {
            testrun(ov_http_message_cast(&i));
        } else {
            testrun(!ov_http_message_cast(&i));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_create(void) {

    ov_http_message *msg = ov_http_message_create((ov_http_message_config){0});
    testrun(msg);
    testrun(ov_http_message_cast(msg));
    testrun(msg->buffer);
    testrun(msg->config.header.capacity == IMPL_DEFAULT_HEADER_CAPACITY);
    testrun(msg->config.buffer.default_size == IMPL_DEFAULT_BUFFER_SIZE);
    testrun(msg->config.buffer.max_bytes_recache ==
            IMPL_DEFAULT_MAX_BUFFER_RECACHE);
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
    msg = ov_http_message_free(msg);

    ov_http_message_config config = {.header.capacity = 10,
                                     .buffer.default_size = 100,
                                     .buffer.max_bytes_recache = 90};

    msg = ov_http_message_create(config);
    testrun(ov_http_message_cast(msg));
    testrun(msg->buffer);
    testrun(msg->config.header.capacity == 10);
    testrun(msg->config.buffer.default_size == 100);
    testrun(msg->config.buffer.max_bytes_recache == 90);
    testrun(msg->buffer->capacity == 100);
    msg = ov_http_message_free(msg);

    // check with caching
    ov_http_message_enable_caching(1);
    testrun(g_cache != NULL);

    msg = ov_http_message_create((ov_http_message_config){0});
    testrun(msg);
    testrun(ov_http_message_cast(msg));
    ov_http_message *msg2 = ov_http_message_create((ov_http_message_config){0});
    testrun(msg2);
    testrun(ov_http_message_cast(msg2));

    ov_http_message_free(msg);
    ov_http_message *msg3 = ov_http_message_create((ov_http_message_config){0});
    testrun(msg3);
    testrun(ov_http_message_cast(msg3));
    testrun(msg3 == msg);

    ov_http_message_free(msg2);
    ov_http_message *msg4 = ov_http_message_create((ov_http_message_config){0});
    testrun(msg4);
    testrun(ov_http_message_cast(msg4));
    testrun(msg4 == msg2);

    ov_http_message_free(msg3);
    ov_http_message_free(msg4);

    // we check what we get from cache
    msg3 = ov_registered_cache_get(g_cache);
    testrun(msg3);
    testrun(msg == msg3);
    msg4 = ov_registered_cache_get(g_cache);
    testrun(!msg4);

    msg3 = ov_http_message_free_uncached(msg3);
    testrun(!ov_registered_cache_get(g_cache));

    msg = NULL;
    msg2 = NULL;
    msg3 = NULL;
    msg4 = NULL;

    config = (ov_http_message_config){.header.capacity = 10,
                                      .buffer.default_size = 100};

    msg = ov_http_message_create(config);
    testrun(msg);
    testrun(msg->config.header.capacity == 10);
    testrun(msg->header_allocated == 10);
    ov_http_message_free(msg);

    /* we request a message with a bigger header size: the one of the
     * cache is too small, it is freed and not put back into the cache */
    msg2 = ov_http_message_create(
        (ov_http_message_config){.header.capacity = 100});
    testrun(msg2);
    testrun(msg2->config.header.capacity == 100);
    testrun(msg2->header_allocated == 100);
    testrun(!ov_registered_cache_get(g_cache));

    /* a message of the cache with more headers than asked for: it is
     * taken, and keeps what it has */
    ov_http_message_free(msg2);
    msg3 = ov_http_message_create(config);
    testrun(msg3 == msg2);
    testrun(msg3->config.header.capacity == 10);
    testrun(msg3->header_allocated == 100);

    // taken again for a config with up to that many
    ov_http_message_free(msg3);
    msg3 =
        ov_http_message_create((ov_http_message_config){.header.capacity = 50});
    testrun(msg3 == msg2);
    testrun(msg3->config.header.capacity == 50);
    testrun(msg3->header_allocated == 100);
    for (size_t i = 0; i < 100; i++)
        msg3->header[i] = (ov_http_header){0};
    ov_http_message_free(msg3);

    msg3 = ov_registered_cache_get(g_cache);
    testrun(msg3 == msg2);
    msg3 = ov_http_message_free_uncached(msg3);
    msg2 = NULL;

    // as before: the one with 10 headers in the cache
    msg = ov_http_message_create(config);
    testrun(msg);
    testrun(msg->config.header.capacity == 10);
    ov_http_message_free(msg);

    // we request a bigger buffer size
    msg4 = ov_http_message_create((ov_http_message_config){
        .header.capacity = 10, .buffer.default_size = 1000});
    testrun(msg4);
    testrun(msg == msg4);
    testrun(msg4->buffer->capacity == 1000);

    // we request a smaller buffer size
    ov_http_message_free(msg);
    msg4 = ov_http_message_create((ov_http_message_config){
        .header.capacity = 10, .buffer.default_size = 100});
    testrun(msg4);
    testrun(msg == msg4);
    testrun(msg4->buffer->capacity == 1000);

    /* we request a smaller buffer size and bigger header size: this will
     * calloc a new msg (MAY be at the address of the one freed) */
    ov_http_message_free(msg);
    msg4 = ov_http_message_create((ov_http_message_config){
        .header.capacity = 100, .buffer.default_size = 100});
    testrun(msg4);
    testrun(100 == msg4->header_allocated);
    testrun(msg4->buffer->capacity == 100);
    testrun(!ov_registered_cache_get(g_cache));
    msg4 = ov_http_message_free(msg4);

    ov_registered_cache_free_all();
    g_cache = NULL;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_clear(void) {

    ov_http_message *msg = ov_http_message_create((ov_http_message_config){0});
    testrun(msg);
    testrun(ov_http_message_cast(msg));
    testrun(msg->buffer);
    testrun(msg->config.header.capacity == IMPL_DEFAULT_HEADER_CAPACITY);
    testrun(msg->config.buffer.default_size == IMPL_DEFAULT_BUFFER_SIZE);
    testrun(msg->config.buffer.max_bytes_recache ==
            IMPL_DEFAULT_MAX_BUFFER_RECACHE);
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

    char *string = "GET / HTTP/1.1\r\nfield:value\r\n\r\n";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(msg, NULL));

    testrun(msg->body.start == NULL);
    testrun(msg->version.major == 1);
    testrun(msg->version.minor == 1);
    testrun(0 == strncmp("GET", (char *)msg->request.method.start,
                         msg->request.method.length));
    testrun(0 == strncmp("/", (char *)msg->request.uri.start,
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

    testrun(!ov_http_message_clear(NULL));

    testrun(ov_http_message_clear(msg));
    testrun(ov_http_message_cast(msg));
    testrun(msg->buffer);
    testrun(msg->config.header.capacity == IMPL_DEFAULT_HEADER_CAPACITY);
    testrun(msg->config.buffer.default_size == IMPL_DEFAULT_BUFFER_SIZE);
    testrun(msg->config.buffer.max_bytes_recache ==
            IMPL_DEFAULT_MAX_BUFFER_RECACHE);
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

    msg = ov_http_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_free(void) {

    ov_http_message *msg = ov_http_message_create((ov_http_message_config){0});
    testrun(msg);

    testrun(NULL == ov_http_message_free(NULL));
    testrun(NULL == ov_http_message_free(msg));

    msg = ov_http_message_create((ov_http_message_config){0});

    testrun(g_cache == NULL);
    ov_http_message_enable_caching(1);
    testrun(g_cache != NULL);

    testrun(NULL == ov_http_message_free(msg));

    ov_http_message *msg2 = ov_registered_cache_get(g_cache);
    testrun(msg == msg2);

    testrun(NULL == ov_http_message_free(msg2));
    msg2 = ov_http_message_create((ov_http_message_config){0});
    testrun(msg == msg2);
    testrun(NULL == ov_registered_cache_get(g_cache));

    testrun(NULL == ov_http_message_free(msg2));

    ov_registered_cache_free_all();
    g_cache = NULL;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_free_uncached(void) {

    ov_http_message *msg = ov_http_message_create((ov_http_message_config){0});
    testrun(msg);

    testrun(NULL == ov_http_message_free_uncached(NULL));
    testrun(NULL == ov_http_message_free_uncached(msg));

    msg = ov_http_message_create((ov_http_message_config){0});

    testrun(g_cache == NULL);
    ov_http_message_enable_caching(1);
    testrun(g_cache != NULL);

    testrun(NULL == ov_http_message_free_uncached(msg));
    testrun(NULL == ov_registered_cache_get(g_cache));

    ov_registered_cache_free_all();
    g_cache = NULL;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_enable_caching(void) {

    ov_http_message *msg = ov_http_message_create((ov_http_message_config){0});
    testrun(msg);

    testrun(g_cache == NULL);
    ov_http_message_enable_caching(1);
    testrun(g_cache != NULL);

    testrun(NULL == ov_http_message_free(msg));

    ov_http_message *msg2 = ov_registered_cache_get(g_cache);
    testrun(msg == msg2);

    ov_registered_cache_free_all();
    g_cache = NULL;

    ov_http_message_free(msg2);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_config_init(void) {

    ov_http_message_config config =
        ov_http_message_config_init((ov_http_message_config){0});

    testrun(config.header.capacity == IMPL_DEFAULT_HEADER_CAPACITY);
    testrun(config.header.max_bytes_method_name ==
            IMPL_DEFAULT_MAX_METHOD_NAME);
    testrun(config.header.max_bytes_line == IMPL_DEFAULT_MAX_HEADER_LINE);

    testrun(config.buffer.default_size == IMPL_DEFAULT_BUFFER_SIZE);
    testrun(config.buffer.max_bytes_recache == IMPL_DEFAULT_MAX_BUFFER_RECACHE);

    testrun(config.transfer.max == IMPL_DEFAULT_MAX_TRANSFER);

    // a body is limited by default, a chunk by the limit of the body
    testrun(config.body.max_bytes == OV_HTTP_DEFAULT_MAX_BODY_BYTES);
    testrun(config.chunk.max_bytes == OV_HTTP_DEFAULT_MAX_BODY_BYTES);

    // configured values are kept, larger ones than the default too
    config = ov_http_message_config_init((ov_http_message_config){
        .body.max_bytes = 3 * OV_HTTP_DEFAULT_MAX_BODY_BYTES,
        .chunk.max_bytes = 2 * OV_HTTP_DEFAULT_MAX_BODY_BYTES});
    testrun(config.body.max_bytes == 3 * OV_HTTP_DEFAULT_MAX_BODY_BYTES);
    testrun(config.chunk.max_bytes == 2 * OV_HTTP_DEFAULT_MAX_BODY_BYTES);

    // the chunk limit follows a configured body limit
    config = ov_http_message_config_init(
        (ov_http_message_config){.body.max_bytes = 100});
    testrun(config.body.max_bytes == 100);
    testrun(config.chunk.max_bytes == 100);

    // a chunk is never larger than the body
    config = ov_http_message_config_init((ov_http_message_config){
        .body.max_bytes = 100, .chunk.max_bytes = 1000});
    testrun(config.chunk.max_bytes == 100);

    // idempotent
    ov_http_message_config again = ov_http_message_config_init(config);
    testrun(again.body.max_bytes == config.body.max_bytes);
    testrun(again.chunk.max_bytes == config.chunk.max_bytes);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_shift_trailing_bytes(void) {

    ov_http_message *msg = ov_http_message_create((ov_http_message_config){0});

    ov_http_message *dest = NULL;

    //              012345678901234-5-6-7-890123456789012-3-4-5-
    char *string = "GET / HTTP/1.1\r\n\r\nPUT / HTTP/2.3\r\n\r\n";
    uint8_t *next = NULL;
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));

    testrun(!ov_http_message_shift_trailing_bytes(NULL, NULL, NULL));
    testrun(!ov_http_message_shift_trailing_bytes(msg, next, NULL));
    testrun(!ov_http_message_shift_trailing_bytes(NULL, next, &dest));
    testrun(!ov_http_message_shift_trailing_bytes(msg, NULL, &dest));

    testrun(!dest);
    testrun(ov_http_message_shift_trailing_bytes(msg, next, &dest));
    testrun(dest);
    testrun(msg->buffer->start[0] == 'G');
    testrun(msg->buffer->length == 18);
    testrun(dest->buffer->start[0] == 'P');
    testrun(dest->buffer->length == 18);

    // check dest
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(dest, &next));
    testrun(dest->body.start == NULL);
    testrun(dest->body.length == 0);
    testrun(dest->chunk.start == NULL);
    testrun(dest->chunk.length == 0);
    testrun(dest->version.major == 2);
    testrun(dest->version.minor == 3);
    testrun(0 == strncasecmp("put", (char *)dest->request.method.start,
                             dest->request.method.length));
    testrun(0 == strncmp("/", (char *)dest->request.uri.start,
                         dest->request.uri.length));
    testrun(dest->status.code == 0);
    testrun(dest->status.phrase.start == NULL);
    testrun(dest->status.phrase.length == 0);
    testrun(NULL == dest->header[0].name.start);
    testrun(NULL == dest->header[0].value.start);
    testrun(next == dest->buffer->start + 18);
    dest = ov_http_message_free(dest);

    // check shift without trailing bytes
    string = "GET / HTTP/1.1\r\n\r\n";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));

    testrun(!dest);
    testrun(ov_http_message_shift_trailing_bytes(msg, next, &dest));
    testrun(dest);
    testrun(msg->buffer->start[0] == 'G');
    testrun(msg->buffer->length == 18);
    testrun(dest->buffer->start[0] == 0);
    testrun(dest->buffer->length == 0);
    dest = ov_http_message_free(dest);

    // check shift with non http trailing bytes
    //        012345678901234-5-6-7-
    string = "GET / HTTP/1.1\r\n\r\nunspec";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next));

    testrun(!dest);
    testrun(ov_http_message_shift_trailing_bytes(msg, next, &dest));
    testrun(dest);
    testrun(msg->buffer->start[0] == 'G');
    testrun(msg->buffer->length == 18);
    testrun(dest->buffer->start[0] == 'u');
    testrun(dest->buffer->length == strlen("unspec"));
    testrun(OV_HTTP_PARSER_PROGRESS ==
            ov_http_pointer_parse_message(dest, &next));
    // longer method than default max_method used here to force the parsing to
    // complete
    strcat((char *)dest->buffer->start, "ified");
    dest->buffer->length = strlen("unspecified");
    testrun(0 == strncmp("unspecified", (char *)dest->buffer->start,
                         dest->buffer->length));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(dest, &next));

    size_t len = dest->buffer->length;
    for (size_t i = 1; i < len; i++) {
        dest->buffer->length = i;
        if (i <= IMPL_DEFAULT_MAX_METHOD_NAME) {
            testrun(OV_HTTP_PARSER_PROGRESS ==
                    ov_http_pointer_parse_message(dest, &next));
        } else {
            testrun(OV_HTTP_PARSER_ERROR ==
                    ov_http_pointer_parse_message(dest, &next));
        }
    }

    dest->buffer->length = len;

    dest = ov_http_message_free(dest);
    msg = ov_http_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_config_to_value(void) {

    ov_http_message_config config = {0};
    ov_value *out = ov_http_message_config_to_value(config);
    testrun(out);
    testrun(ov_value_pointer_get(out, "/" OV_KEY_BUFFER));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_BUFFER "/" OV_KEY_SIZE));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_BUFFER "/" OV_KEY_MAX_CACHE));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_CHUNK));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_CHUNK "/" OV_KEY_MAX));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_BODY "/" OV_KEY_MAX));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_TRANSFER "/" OV_KEY_MAX));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_HEADER));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_HEADER "/" OV_KEY_CAPACITY));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_HEADER "/" OV_KEY_METHOD));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_HEADER "/" OV_KEY_LINES));

    testrun(0 == ov_value_get_number(
                     ov_value_pointer_get(out, "/" OV_KEY_BUFFER "/" OV_KEY_SIZE)));
    testrun(0 == ov_value_get_number(
                     ov_value_pointer_get(out, "/" OV_KEY_BUFFER "/" OV_KEY_MAX_CACHE)));
    testrun(0 == ov_value_get_number(
                     ov_value_pointer_get(out, "/" OV_KEY_CHUNK "/" OV_KEY_MAX)));
    testrun(0 == ov_value_get_number(
                     ov_value_pointer_get(out, "/" OV_KEY_TRANSFER "/" OV_KEY_MAX)));
    testrun(0 == ov_value_get_number(
                     ov_value_pointer_get(out, "/" OV_KEY_HEADER "/" OV_KEY_CAPACITY)));
    testrun(0 == ov_value_get_number(
                     ov_value_pointer_get(out, "/" OV_KEY_HEADER "/" OV_KEY_METHOD)));
    testrun(0 == ov_value_get_number(
                     ov_value_pointer_get(out, "/" OV_KEY_HEADER "/" OV_KEY_LINES)));
    out = ov_value_free(out);

    config.header.capacity = 1;
    config.header.max_bytes_method_name = 2;
    config.header.max_bytes_line = 3;
    config.buffer.default_size = 4;
    config.buffer.max_bytes_recache = 5;
    config.transfer.max = 6;
    config.chunk.max_bytes = 7;
    config.body.max_bytes = 8;
    out = ov_http_message_config_to_value(config);
    testrun(out);
    testrun(1 == ov_value_get_number(
                     ov_value_pointer_get(out, "/" OV_KEY_HEADER "/" OV_KEY_CAPACITY)));
    testrun(2 == ov_value_get_number(
                     ov_value_pointer_get(out, "/" OV_KEY_HEADER "/" OV_KEY_METHOD)));
    testrun(3 == ov_value_get_number(
                     ov_value_pointer_get(out, "/" OV_KEY_HEADER "/" OV_KEY_LINES)));
    testrun(4 == ov_value_get_number(
                     ov_value_pointer_get(out, "/" OV_KEY_BUFFER "/" OV_KEY_SIZE)));
    testrun(5 == ov_value_get_number(
                     ov_value_pointer_get(out, "/" OV_KEY_BUFFER "/" OV_KEY_MAX_CACHE)));
    testrun(6 == ov_value_get_number(
                     ov_value_pointer_get(out, "/" OV_KEY_TRANSFER "/" OV_KEY_MAX)));
    testrun(7 == ov_value_get_number(
                     ov_value_pointer_get(out, "/" OV_KEY_CHUNK "/" OV_KEY_MAX)));
    testrun(8 == ov_value_get_number(
                     ov_value_pointer_get(out, "/" OV_KEY_BODY "/" OV_KEY_MAX)));
    out = ov_value_free(out);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_config_from_value(void) {

    ov_http_message_config in = {0};
    ov_http_message_config out = {0};
    ov_value *value = ov_http_message_config_to_value(in);
    testrun(value);
    out = ov_http_message_config_from_value(NULL);
    testrun(0 == out.header.capacity);
    testrun(0 == out.header.max_bytes_method_name);
    testrun(0 == out.header.max_bytes_line);
    testrun(0 == out.buffer.default_size);
    testrun(0 == out.buffer.max_bytes_recache);
    testrun(0 == out.transfer.max);
    testrun(0 == out.chunk.max_bytes);
    testrun(0 == out.body.max_bytes);
    out = ov_http_message_config_from_value(value);
    testrun(0 == out.header.capacity);
    testrun(0 == out.header.max_bytes_method_name);
    testrun(0 == out.header.max_bytes_line);
    testrun(0 == out.buffer.default_size);
    testrun(0 == out.buffer.max_bytes_recache);
    testrun(0 == out.transfer.max);
    testrun(0 == out.chunk.max_bytes);
    testrun(0 == out.body.max_bytes);
    value = ov_value_free(value);

    in.header.capacity = 1;
    in.header.max_bytes_method_name = 2;
    in.header.max_bytes_line = 3;
    in.buffer.default_size = 4;
    in.buffer.max_bytes_recache = 5;
    in.transfer.max = 6;
    in.chunk.max_bytes = 7;
    in.body.max_bytes = 8;

    value = ov_http_message_config_to_value(in);
    out = ov_http_message_config_from_value(value);
    testrun(1 == out.header.capacity);
    testrun(2 == out.header.max_bytes_method_name);
    testrun(3 == out.header.max_bytes_line);
    testrun(4 == out.buffer.default_size);
    testrun(5 == out.buffer.max_bytes_recache);
    testrun(6 == out.transfer.max);
    testrun(7 == out.chunk.max_bytes);
    testrun(8 == out.body.max_bytes);

    ov_value *obj = ov_value_object();
    testrun(ov_value_object_set(obj, OV_KEY_HTTP_MESSAGE, value));
    out = ov_http_message_config_from_value(obj);
    testrun(1 == out.header.capacity);
    testrun(2 == out.header.max_bytes_method_name);
    testrun(3 == out.header.max_bytes_line);
    testrun(4 == out.buffer.default_size);
    testrun(5 == out.buffer.max_bytes_recache);
    testrun(6 == out.transfer.max);
    testrun(7 == out.chunk.max_bytes);
    testrun(8 == out.body.max_bytes);
    obj = ov_value_free(obj);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_ensure_open_capacity(void) {

    ov_http_message *msg = ov_http_message_create(
        (ov_http_message_config){.buffer.default_size = 100});

    testrun(msg);
    testrun(msg->buffer->capacity == 100);

    testrun(!ov_http_message_ensure_open_capacity(NULL, 0));
    testrun(!ov_http_message_ensure_open_capacity(msg, 0));
    testrun(!ov_http_message_ensure_open_capacity(NULL, 10));
    testrun(ov_http_message_ensure_open_capacity(msg, 10));
    testrun(msg->buffer->start[0] == 0);
    testrun(msg->buffer->length == 0);
    testrun(msg->buffer->capacity == 100);
    for (size_t i = 0; i < msg->buffer->capacity; i++) {
        testrun(msg->buffer->start[i] == 0);
    }

    testrun(ov_http_message_ensure_open_capacity(msg, 110));
    testrun(msg->buffer->start[0] == 0);
    testrun(msg->buffer->length == 0);
    testrun(msg->buffer->capacity == 110);
    for (size_t i = 0; i < msg->buffer->capacity; i++) {
        testrun(msg->buffer->start[i] == 0);
    }

    // extend with content
    char *string = "some content";
    testrun(ov_buffer_set(msg->buffer, string, strlen(string)));
    testrun(0 ==
            strncmp(string, (char *)msg->buffer->start, msg->buffer->length));

    testrun(ov_http_message_ensure_open_capacity(msg, 10));
    testrun(0 ==
            strncmp(string, (char *)msg->buffer->start, msg->buffer->length));
    testrun(msg->buffer->length == strlen(string));
    testrun(msg->buffer->capacity == 110);
    for (size_t i = 0; i < msg->buffer->capacity; i++) {
        if (i > strlen(string)) {
            testrun(msg->buffer->start[i] == 0);
        }
    }

    testrun(ov_http_message_ensure_open_capacity(msg, 200));
    testrun(0 ==
            strncmp(string, (char *)msg->buffer->start, msg->buffer->length));
    testrun(msg->buffer->length == strlen(string));
    testrun(msg->buffer->capacity == strlen(string) + 200);
    for (size_t i = 0; i < msg->buffer->capacity; i++) {
        if (i > strlen(string)) {
            testrun(msg->buffer->start[i] == 0);
        }
    }
    msg = ov_http_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_http_parser_state regression_parse(ov_http_message *msg,
                                             const char *string,
                                             uint8_t **next) {

    if (!ov_buffer_set(msg->buffer, string, strlen(string)))
        return OV_HTTP_PARSER_ERROR;

    return ov_http_pointer_parse_message(msg, next);
}

/*----------------------------------------------------------------------------*/

int test_regression_shift_trailing_bytes_bounds(void) {

    ov_http_message *msg = ov_http_message_create((ov_http_message_config){0});
    testrun(msg);

    ov_http_message *dest = NULL;
    uint8_t *next = NULL;

    testrun(OV_HTTP_PARSER_SUCCESS ==
            regression_parse(msg, "GET / HTTP/1.1\r\n\r\n", &next));

    /* next behind the content or in front of the buffer: the length to
     * shift was computed below 0 */

    testrun(!ov_http_message_shift_trailing_bytes(
        msg, msg->buffer->start + msg->buffer->length + 1, &dest));
    testrun(NULL == dest);

    testrun(!ov_http_message_shift_trailing_bytes(msg, msg->buffer->start - 1,
                                                  &dest));
    testrun(NULL == dest);

    testrun(msg->buffer->length == 18);

    // no trailing bytes: an empty message
    testrun(ov_http_message_shift_trailing_bytes(msg, next, &dest));
    testrun(dest);
    testrun(dest->buffer);
    testrun(0 == dest->buffer->length);
    testrun(msg->buffer->length == 18);

    testrun(NULL == ov_http_message_free(dest));
    testrun(NULL == ov_http_message_free(msg));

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

    testrun_test(test_ov_http_message_cast);
    testrun_test(test_ov_http_message_create);
    testrun_test(test_ov_http_message_clear);
    testrun_test(test_ov_http_message_free);
    testrun_test(test_ov_http_message_free_uncached);
    testrun_test(test_ov_http_message_enable_caching);
    testrun_test(test_ov_http_message_config_init);
    testrun_test(test_ov_http_message_shift_trailing_bytes);
    testrun_test(test_ov_http_message_config_to_value);
    testrun_test(test_ov_http_message_config_from_value);
    testrun_test(test_ov_http_message_ensure_open_capacity);
    testrun_test(test_regression_shift_trailing_bytes_bounds);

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
