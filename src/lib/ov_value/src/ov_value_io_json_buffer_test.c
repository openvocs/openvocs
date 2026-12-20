/***
        ------------------------------------------------------------------------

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
        @file           ov_value_io_json_buffer_test.c
        @author         Markus Töpfer

        @date           2026-12-09

        ------------------------------------------------------------------------
*/
#include "ov_value_io_json_buffer.c"
#include <ov_test/testrun.h>
#include <time.h>

typedef struct test_ctx {
    ov_value_io_json_buffer *buf;
    size_t success_count;
    size_t failure_count;
    int last_socket;
    bool drop_in_callback;
    ov_value *last_val;
} test_ctx;

static void on_success(void *userdata, int socket, ov_value *val) {
    test_ctx *ctx = userdata;
    ctx->success_count++;
    ctx->last_socket = socket;
    ctx->last_val = ov_value_free(ctx->last_val);
    ctx->last_val = val;
    if (ctx->drop_in_callback)
        ov_value_io_json_buffer_drop(ctx->buf, socket);
}

static void on_failure(void *userdata, int socket) {
    test_ctx *ctx = userdata;
    ctx->failure_count++;
    ctx->last_socket = socket;
}

static int test_basic_framing(void) {

    test_ctx ctx = {0};
    ov_value_io_json_buffer *buf = ov_value_io_json_buffer_create(
        (ov_value_io_json_buffer_config){.objects_only = true,
                                    .max_bytes = 256,
                                    .callback.userdata = &ctx,
                                    .callback.success = on_success,
                                    .callback.failure = on_failure});
    testrun(buf);
    ctx.buf = buf;

    /* Partial chunks */
    const char *p1 = "{\"a\":";
    const char *p2 = "1}{\"b\":\"hi\"}\n";
    testrun(ov_value_io_json_buffer_push(
        buf, 7,
        (ov_memory_pointer){.start = (uint8_t *)p1, .length = strlen(p1)}));
    testrun(0 == ctx.success_count);

    testrun(ov_value_io_json_buffer_push(
        buf, 7,
        (ov_memory_pointer){.start = (uint8_t *)p2, .length = strlen(p2)}));
    testrun(2 == ctx.success_count);
    testrun(7 == ctx.last_socket);
    testrun(ctx.last_val);
    testrun(0 ==
            strcmp("hi", ov_value_get_string(
                             ov_value_object_get(ctx.last_val, "b"))));

    /* Non-object rejected when objects_only = true */
    const char *arr = "[1,2,3]";
    testrun(!ov_value_io_json_buffer_push(
        buf, 7,
        (ov_memory_pointer){.start = (uint8_t *)arr, .length = strlen(arr)}));
    testrun(1 == ctx.failure_count);

    /* Drop inside callback (re-entrancy safety) */
    ctx.drop_in_callback = true;
    const char *two = "{\"x\":1}{\"y\":2}";
    testrun(ov_value_io_json_buffer_push(
        buf, 8,
        (ov_memory_pointer){.start = (uint8_t *)two, .length = strlen(two)}));
    testrun(3 == ctx.success_count);

    /* Max bytes limit */
    ctx.drop_in_callback = false;
    char big[300];
    memset(big, 'a', sizeof(big));
    big[0] = '{';
    testrun(!ov_value_io_json_buffer_push(
        buf, 9,
        (ov_memory_pointer){.start = (uint8_t *)big, .length = sizeof(big)}));
    testrun(2 == ctx.failure_count);

    ctx.last_val = ov_value_free(ctx.last_val);
    testrun(NULL == ov_value_io_json_buffer_free(buf));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static const char *frame_inputs[] = {
    "{\"a\":1}",
    "[1,[2,[3,{\"b\":[]}]]]",
    "{\"s\":\"}]{[\"}",
    "{\"e\":\"\\\"}\\\\\"}",
    "{\"u\":\"\\u007d\"}",
    "[\"a\\\\\",\"]\"]",
    "\"text with } and ]\"",
    "\"esc \\\" quote\"",
    "-12.5e+3 ",
    "123,",
    "true",
    "false",
    "null",
    "{\"a\":1}{\"b\":2}",
    "{\"bad\":\"\x01\"}",
    "}",
    "x",
    "tru!",
    "{\"open\":[1,2",
    "\"open",
    NULL,
};

static int test_frame_resume_matches_frame(void) {

    /* Every input, split at every position and also fed byte by byte, is
     * framed exactly as in one piece */
    for (size_t k = 0; frame_inputs[k]; k++) {

        const uint8_t *in = (const uint8_t *)frame_inputs[k];
        size_t len = strlen(frame_inputs[k]);

        for (int objects_only = 0; objects_only < 2; objects_only++) {

            size_t end_once = 0;
            ov_value_json_frame_status once =
                ov_value_json_frame(in, len, objects_only, &end_once);

            for (size_t split = 1; split <= len; split++) {

                /* first piece: decided as the prefix alone */
                ov_value_json_framer state = {0};
                size_t end = 0;
                size_t direct_end = 0;
                ov_value_json_frame_status st = ov_value_json_frame_resume(
                    &state, in, split, objects_only, &end);
                ov_value_json_frame_status direct =
                    ov_value_json_frame(in, split, objects_only, &direct_end);

                testrun(direct == st);
                if (OV_VALUE_JSON_FRAME_COMPLETE == st)
                    testrun(direct_end == end);

                if (OV_VALUE_JSON_FRAME_INCOMPLETE != st || split == len)
                    continue;

                /* the rest: decided as the whole input in one piece */
                st = ov_value_json_frame_resume(&state, in, len, objects_only,
                                                &end);
                testrun(once == st);
                if (OV_VALUE_JSON_FRAME_COMPLETE == once)
                    testrun(end_once == end);
            }

            ov_value_json_framer state = {0};
            ov_value_json_frame_status st = OV_VALUE_JSON_FRAME_INCOMPLETE;
            size_t end = 0;
            for (size_t n = 1; n <= len; n++) {
                st = ov_value_json_frame_resume(&state, in, n, objects_only,
                                                &end);
                if (OV_VALUE_JSON_FRAME_INCOMPLETE != st)
                    break;
            }

            /* byte by byte decides as soon as a prefix decides */
            size_t first_decision = 0;
            ov_value_json_frame_status expect = OV_VALUE_JSON_FRAME_INCOMPLETE;
            for (size_t n = 1; n <= len; n++) {
                expect = ov_value_json_frame(in, n, objects_only,
                                             &first_decision);
                if (OV_VALUE_JSON_FRAME_INCOMPLETE != expect)
                    break;
            }
            testrun(expect == st);
            if (OV_VALUE_JSON_FRAME_COMPLETE == st)
                testrun(first_decision == end);
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_push_byte_by_byte(void) {

    test_ctx ctx = {0};
    ov_value_io_json_buffer *buf = ov_value_io_json_buffer_create(
        (ov_value_io_json_buffer_config){.callback.userdata = &ctx,
                                    .callback.success = on_success,
                                    .callback.failure = on_failure});
    testrun(buf);
    ctx.buf = buf;

    const char *in = " {\"a\":\"}\\\"{\",\"b\":[1,{\"c\":\"]\"}]}\n"
                     "[\"x\"] \"str\" 42 {\"last\":true}";

    for (size_t i = 0; in[i]; i++) {
        testrun(ov_value_io_json_buffer_push(
            buf, 3, (ov_memory_pointer){.start = (uint8_t *)in + i, .length = 1}));
    }

    /* the number is delivered at its delimiter, the last object at its end */
    testrun(5 == ctx.success_count);
    testrun(0 == ctx.failure_count);
    testrun(ov_value_get_bool(ov_value_object_get(ctx.last_val, "last")));

    /* the scan state is kept between pieces */
    const char *open = "{\"k\":\"0123456789\"";
    testrun(ov_value_io_json_buffer_push(
        buf, 4,
        (ov_memory_pointer){.start = (uint8_t *)open, .length = strlen(open)}));
    BufferEntry *entry = ov_dict_get(buf->dict, (void *)(intptr_t)4);
    testrun(entry);
    const ov_value_json_framer *framer =
        ov_value_json_stream_framer(entry->stream);
    testrun(framer);
    testrun(strlen(open) == framer->pos);
    testrun(1 == framer->depth);
    testrun(!framer->in_string);

    testrun(ov_value_io_json_buffer_push(
        buf, 4, (ov_memory_pointer){.start = (uint8_t *)"}", .length = 1}));
    testrun(6 == ctx.success_count);
    testrun(0 == ov_value_json_stream_framer(entry->stream)->pos);

    ctx.last_val = ov_value_free(ctx.last_val);
    testrun(NULL == ov_value_io_json_buffer_free(buf));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_large_value_in_small_pieces(void) {

    /* 16 MiB in pieces of a network packet: scanning the whole buffered
     * value again for each piece took about a minute (quadratic), each byte
     * is scanned once now */

    size_t size = 16u * 1024u * 1024u;
    char *json = malloc(size);
    testrun(json);

    size_t p = 0;
    json[p++] = '[';
    while (p < size - 300) {
        json[p++] = '"';
        memset(json + p, 'a', 250);
        p += 250;
        json[p++] = '"';
        json[p++] = ',';
    }
    json[p++] = '1';
    json[p++] = ']';

    test_ctx ctx = {0};
    ov_value_io_json_buffer *buf = ov_value_io_json_buffer_create(
        (ov_value_io_json_buffer_config){.max_bytes = size,
                                    .callback.userdata = &ctx,
                                    .callback.success = on_success,
                                    .callback.failure = on_failure});
    testrun(buf);
    ctx.buf = buf;

    struct timespec start, stop;
    clock_gettime(CLOCK_MONOTONIC, &start);

    const size_t piece = 1400;
    for (size_t o = 0; o < p; o += piece) {
        size_t n = (p - o < piece) ? p - o : piece;
        testrun(ov_value_io_json_buffer_push(
            buf, 5, (ov_memory_pointer){.start = (uint8_t *)json + o, .length = n}));
    }

    clock_gettime(CLOCK_MONOTONIC, &stop);
    double seconds = (double)(stop.tv_sec - start.tv_sec) +
                     (double)(stop.tv_nsec - start.tv_nsec) * 1e-9;

    testrun(1 == ctx.success_count);
    testrun(0 == ctx.failure_count);
    testrun(ov_value_is_array(ctx.last_val));

    fprintf(stderr, "16 MiB in %zu byte pieces: %.2f s\n", piece, seconds);
    testrun(seconds < 10.0);

    ctx.last_val = ov_value_free(ctx.last_val);
    testrun(NULL == ov_value_io_json_buffer_free(buf));
    free(json);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct stream_test_ctx {
    ov_value_json_stream *stream;
    size_t count;
    bool stop_after_first;
    bool free_in_cb;
} stream_test_ctx;

static bool stream_test_cb(void *userdata, ov_value *val) {
    stream_test_ctx *ctx = userdata;
    ctx->count++;
    ov_value_free(val);
    if (ctx->free_in_cb) {
        ctx->stream = ov_value_json_stream_free(ctx->stream);
        return true;
    }
    return !ctx->stop_after_first;
}

static bool keep_value(void *userdata, ov_value *value) {

    ov_value **slot = userdata;
    *slot = ov_value_free(*slot);
    *slot = value;
    return true;
}

static int test_stream_releases_large_buffer(void) {

    /* A large message grows the buffer of the stream. Once it is
     * delivered, the stream does not keep that memory. */

    for (int wipe = 0; wipe < 2; wipe++) {

        ov_value_json_stream *stream = ov_value_json_stream_create(
            (ov_value_json_stream_config){.wipe_on_clear = (1 == wipe)});
        testrun(stream);

        const size_t large = 1024 * 1024;
        char *msg = calloc(1, large + 64);
        testrun(msg);

        size_t len = (size_t)snprintf(msg, large + 64, "{\"k\":\"");
        memset(msg + len, 'a', large);
        len += large;

        ov_value *got = NULL;

        // without its end: all of it is buffered
        testrun(OV_VALUE_JSON_STREAM_OK ==
                ov_value_json_stream_push(stream, (uint8_t *)msg, len,
                                          keep_value, &got));
        testrun(NULL == got);
        testrun(len == ov_value_json_stream_pending(stream));
        testrun(stream->cap >= len);

        // the end, and the start of the next message
        const char *end = "\"}{\"next\":";
        testrun(OV_VALUE_JSON_STREAM_OK ==
                ov_value_json_stream_push(stream, (const uint8_t *)end,
                                          strlen(end), keep_value, &got));
        testrun(got);
        testrun(large == strlen(ov_value_get_string(
                             ov_value_object_get(got, "k"))));

        testrun(8 == ov_value_json_stream_pending(stream));
        testrun(stream->cap <= STREAM_KEEP_BYTES);

        // what was buffered of the next message is still there
        testrun(OV_VALUE_JSON_STREAM_OK ==
                ov_value_json_stream_push(stream, (const uint8_t *)"17}", 3,
                                          keep_value, &got));
        testrun(17 == ov_value_get_int(ov_value_object_get(got, "next")));
        testrun(0 == ov_value_json_stream_pending(stream));

        // a reset releases a large buffer as well
        testrun(OV_VALUE_JSON_STREAM_OK ==
                ov_value_json_stream_push(stream, (uint8_t *)msg, len,
                                          keep_value, &got));
        testrun(stream->cap >= len);
        ov_value_json_stream_reset(stream);
        testrun(0 == ov_value_json_stream_pending(stream));
        testrun(stream->cap <= STREAM_KEEP_BYTES);

        // and the stream is usable afterwards
        testrun(OV_VALUE_JSON_STREAM_OK ==
                ov_value_json_stream_push(stream, (const uint8_t *)"{\"a\":1}",
                                          7, keep_value, &got));
        testrun(1 == ov_value_get_int(ov_value_object_get(got, "a")));

        // a small buffer is kept as it is
        size_t cap = stream->cap;
        testrun(0 < cap);
        testrun(OV_VALUE_JSON_STREAM_OK ==
                ov_value_json_stream_push(stream, (const uint8_t *)"{\"a\":2}",
                                          7, keep_value, &got));
        testrun(cap == stream->cap);

        got = ov_value_free(got);
        free(msg);
        stream = ov_value_json_stream_free(stream);
    }

    return testrun_log_success();
}

static int test_json_stream_api(void) {

    stream_test_ctx ctx = {0};
    ov_value_json_stream *s = ov_value_json_stream_create(
        (ov_value_json_stream_config){
            .max_bytes = 64,
            .mode = OV_VALUE_JSON_STREAM_CONTAINERS,
            .wipe_on_clear = true,
        });
    testrun(s);
    ctx.stream = s;

    /* Containers mode accepts both {} and [], rejects scalars */
    const char *both = " {\"a\":1} [1,2] ";
    testrun(OV_VALUE_JSON_STREAM_OK ==
            ov_value_json_stream_push(s, (const uint8_t *)both, strlen(both),
                                      stream_test_cb, &ctx));
    testrun(2 == ctx.count);
    testrun(0 == ov_value_json_stream_pending(s));

    const char *scalar = "42 ";
    testrun(OV_VALUE_JSON_STREAM_INVALID ==
            ov_value_json_stream_push(s, (const uint8_t *)scalar,
                                      strlen(scalar), stream_test_cb, &ctx));
    testrun(0 == ov_value_json_stream_pending(s));

    /* Pending tracks incomplete bytes; overflow resets */
    const char *part = "{\"x\":";
    testrun(OV_VALUE_JSON_STREAM_OK ==
            ov_value_json_stream_push(s, (const uint8_t *)part, strlen(part),
                                      stream_test_cb, &ctx));
    testrun(strlen(part) == ov_value_json_stream_pending(s));

    char big[80];
    memset(big, 'a', sizeof(big));
    testrun(OV_VALUE_JSON_STREAM_OVERFLOW ==
            ov_value_json_stream_push(s, (const uint8_t *)big, sizeof(big),
                                      stream_test_cb, &ctx));
    testrun(0 == ov_value_json_stream_pending(s));

    /* Early stop via callback returning false */
    ctx.stop_after_first = true;
    const char *two = "{\"a\":1}{\"b\":2}";
    testrun(OV_VALUE_JSON_STREAM_STOPPED ==
            ov_value_json_stream_push(s, (const uint8_t *)two, strlen(two),
                                      stream_test_cb, &ctx));
    testrun(3 == ctx.count);
    testrun(0 == ov_value_json_stream_pending(s));

    /* Re-entrant free from inside callback */
    ctx.stop_after_first = false;
    ctx.free_in_cb = true;
    testrun(OV_VALUE_JSON_STREAM_STOPPED ==
            ov_value_json_stream_push(s, (const uint8_t *)two, strlen(two),
                                      stream_test_cb, &ctx));
    testrun(4 == ctx.count);
    testrun(NULL == ctx.stream);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool count_items(void *userdata, ov_value *value) {

    *(size_t *)userdata = ov_value_array_count(value);
    ov_value_free(value);
    return true;
}

/* The number of nodes is limited by max_bytes: the users, roles and loops of
 * a large DB are more than the default of 100000 */
int test_stream_many_nodes(void) {

    const size_t items = 3 * OV_VALUE_DEFAULT_MAX_NODES;
    const size_t size = 10 * items;

    char *text = malloc(size + 1);
    testrun(text);
    for (size_t i = 0; i < items; i++)
        memcpy(text + 10 * i, "    true ,", 10);
    text[0] = '[';
    text[size - 1] = ']';

    size_t count = 0;
    ov_value_json_stream *stream = ov_value_json_stream_create(
        (ov_value_json_stream_config){.max_bytes = size});
    testrun(OV_VALUE_JSON_STREAM_OK ==
            ov_value_json_stream_push(stream, (uint8_t *)text, size,
                                      count_items, &count));
    testrun(items == count);
    testrun(!ov_value_json_stream_free(stream));

    // but not without any limit
    memset(text, ' ', size);
    text[0] = '[';
    for (size_t i = 0; i < items; i++) memcpy(text + 1 + 2 * i, "1,", 2);
    text[2 * items] = ']';

    stream = ov_value_json_stream_create(
        (ov_value_json_stream_config){.max_bytes = 2 * items + 1});
    testrun(OV_VALUE_JSON_STREAM_INVALID ==
            ov_value_json_stream_push(stream, (uint8_t *)text, 2 * items + 1,
                                      count_items, &count));
    testrun(!ov_value_json_stream_free(stream));

    free(text);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {
    testrun_init();
    testrun_test(test_basic_framing);
    testrun_test(test_frame_resume_matches_frame);
    testrun_test(test_push_byte_by_byte);
    testrun_test(test_large_value_in_small_pieces);
    testrun_test(test_json_stream_api);
    testrun_test(test_stream_releases_large_buffer);
    testrun_test(test_stream_many_nodes);
    return testrun_counter;
}

testrun_run(all_tests);
