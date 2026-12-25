/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_sip_io_buffer_test.c
        @author         Töpfer, Markus

        @date           2026-06-30


        ------------------------------------------------------------------------
*/
#include <ov_test/testrun.h>
#include "ov_sip_io_buffer.c"

#include <unistd.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

struct userdata {

    ov_sip_io_buffer *io;

    int success;
    int failure;

    int socket;
    size_t body;
    char method[32];

    bool drop;
};

/*----------------------------------------------------------------------------*/

static void cb_success(void *userdata, int socket, ov_sip_message *msg) {

    struct userdata *data = userdata;

    data->success++;
    data->socket = socket;
    data->body = msg->body.length;

    memset(data->method, 0, sizeof(data->method));
    if (msg->request.method.start &&
        (msg->request.method.length < sizeof(data->method)))
        memcpy(data->method, msg->request.method.start,
               msg->request.method.length);

    ov_sip_message_free(msg);

    if (data->drop)
        ov_sip_io_buffer_drop(data->io, socket);
}

/*----------------------------------------------------------------------------*/

static void cb_failure(void *userdata, int socket) {

    struct userdata *data = userdata;

    data->failure++;
    data->socket = socket;
}

/*----------------------------------------------------------------------------*/

static bool push(ov_sip_io_buffer *io, int socket, const char *string) {

    return ov_sip_io_buffer_push(
        io, socket,
        (ov_memory_pointer){.start = (uint8_t *)string,
                            .length = strlen(string)});
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_io_buffer_create(void) {

    struct userdata data = {0};

    testrun(!ov_sip_io_buffer_create((ov_sip_io_buffer_config){0}));

    ov_sip_io_buffer *io = ov_sip_io_buffer_create((ov_sip_io_buffer_config){
        .callback.userdata = &data,
        .callback.success = cb_success,
        .callback.failure = cb_failure});

    testrun(io);
    testrun(ov_sip_io_buffer_cast(io));
    testrun(NULL == ov_sip_io_buffer_free(io));
    testrun(NULL == ov_sip_io_buffer_free(NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_io_buffer_push(void) {

    /* Some endless loop MUST fail the test instead of blocking it */
    alarm(30);

    struct userdata data = {0};

    ov_sip_io_buffer *io = ov_sip_io_buffer_create((ov_sip_io_buffer_config){
        .callback.userdata = &data,
        .callback.success = cb_success,
        .callback.failure = cb_failure});

    testrun(io);
    data.io = io;

    testrun(!ov_sip_io_buffer_push(NULL, 1,
                                   (ov_memory_pointer){
                                       .start = (uint8_t *)"x", .length = 1}));
    testrun(!ov_sip_io_buffer_push(io, 1, (ov_memory_pointer){0}));
    testrun(1 == data.failure);
    data.failure = 0;

    /* one message */

    testrun(push(io, 1, "INVITE sip:a@b SIP/2.0\r\nVia: x\r\n\r\n"));
    testrun(1 == data.success);
    testrun(0 == data.failure);
    testrun(1 == data.socket);
    testrun(0 == strcmp("INVITE", data.method));

    /* a message in parts: the part is kept, the push returns */

    testrun(push(io, 1, "BYE sip:a@b SIP/2.0\r\nVia: x\r\n"));
    testrun(1 == data.success);
    testrun(0 == data.failure);

    testrun(push(io, 1, "Content-Length: 3\r\n"));
    testrun(1 == data.success);
    testrun(push(io, 1, "\r\nxy"));
    testrun(1 == data.success);
    testrun(push(io, 1, "z"));
    testrun(2 == data.success);
    testrun(0 == data.failure);
    testrun(0 == strcmp("BYE", data.method));
    testrun(3 == data.body);

    /* the buffers of different sockets are independent */

    testrun(push(io, 2, "ACK sip:a@b SIP/2.0\r\n"));
    testrun(push(io, 3, "CANCEL sip:a@b SIP/2.0\r\n\r\n"));
    testrun(3 == data.success);
    testrun(3 == data.socket);
    testrun(0 == strcmp("CANCEL", data.method));
    testrun(push(io, 2, "\r\n"));
    testrun(4 == data.success);
    testrun(2 == data.socket);
    testrun(0 == strcmp("ACK", data.method));

    /* socket 0 is some id as any other */

    testrun(push(io, 0, "ACK sip:a@b SIP/2.0\r\n\r\n"));
    testrun(5 == data.success);
    testrun(0 == data.socket);

    /* two messages and the start of a third one in one push */

    testrun(push(io, 1,
                 "INVITE sip:a@b SIP/2.0\r\nl: 2\r\n\r\nab"
                 "ACK sip:a@b SIP/2.0\r\n\r\n"
                 "BYE sip:a@b SIP"));
    testrun(7 == data.success);
    testrun(0 == strcmp("ACK", data.method));
    testrun(push(io, 1, "/2.0\r\n\r\n"));
    testrun(8 == data.success);
    testrun(0 == strcmp("BYE", data.method));
    testrun(0 == data.failure);

    /* no SIP: failure, the buffer is dropped */

    testrun(!push(io, 1, "some nonsense\r\n\r\n"));
    testrun(8 == data.success);
    testrun(1 == data.failure);
    testrun(1 == data.socket);

    testrun(push(io, 1, "ACK sip:a@b SIP/2.0\r\n\r\n"));
    testrun(9 == data.success);
    testrun(1 == data.failure);

    /* negative Content-Length: no message, and no endless delivery of
     * a message which consumes nothing */

    testrun(!push(io, 1, "INVITE sip:a@b SIP/2.0\r\nContent-Length: -47\r\n\r\n"));
    testrun(9 == data.success);
    testrun(2 == data.failure);

    testrun(!push(io, 1, "INVITE sip:a@b SIP/2.0\r\nContent-Length: -1\r\n\r\n"));
    testrun(9 == data.success);
    testrun(3 == data.failure);

    /* valid message followed by empty lines: delivered, the empty lines
     * are ignored (RFC 3261 7.5) and not kept in the buffer */

    testrun(push(io, 1, "ACK sip:a@b SIP/2.0\r\n\r\n\r\n\r\n"));
    testrun(10 == data.success);
    testrun(3 == data.failure);

    /* a keep alive (RFC 5626 3.5.1) between two messages */

    testrun(push(io, 1, "\r\n\r\n"));
    testrun(push(io, 1, "\r"));
    testrun(push(io, 1, "\n\r\nACK sip:a@b SIP/2.0\r\n\r\n"));
    testrun(11 == data.success);
    testrun(3 == data.failure);

    /* valid message followed by nonsense: delivered, then failure */

    testrun(!push(io, 1, "ACK sip:a@b SIP/2.0\r\n\r\nnonsense\r\n\r\n"));
    testrun(12 == data.success);
    testrun(4 == data.failure);

    testrun(NULL == ov_sip_io_buffer_free(io));

    alarm(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_io_buffer_drop(void) {

    alarm(30);

    struct userdata data = {0};

    ov_sip_io_buffer *io = ov_sip_io_buffer_create((ov_sip_io_buffer_config){
        .callback.userdata = &data,
        .callback.success = cb_success,
        .callback.failure = cb_failure});

    testrun(io);
    data.io = io;

    testrun(!ov_sip_io_buffer_drop(NULL, 1));

    /* The rest of some closed connection is not the start of a new one */

    testrun(push(io, 1, "BYE sip:a@b SIP/2.0\r\nVia: x"));
    testrun(0 == data.success);
    testrun(ov_sip_io_buffer_drop(io, 1));

    testrun(push(io, 1, "ACK sip:a@b SIP/2.0\r\n\r\n"));
    testrun(1 == data.success);
    testrun(0 == data.failure);
    testrun(0 == strcmp("ACK", data.method));

    /* Drop within the success callback: the rest of the buffer is gone,
     * but that is no failure of the input */

    data.drop = true;

    testrun(push(io, 1,
                 "INVITE sip:a@b SIP/2.0\r\n\r\n"
                 "ACK sip:a@b SIP/2.0\r\n\r\n"
                 "BYE sip:a@b SIP"));

    testrun(2 == data.success);
    testrun(0 == data.failure);
    testrun(0 == strcmp("INVITE", data.method));

    data.drop = false;

    testrun(push(io, 1, "CANCEL sip:a@b SIP/2.0\r\n\r\n"));
    testrun(3 == data.success);
    testrun(0 == data.failure);
    testrun(0 == strcmp("CANCEL", data.method));

    testrun(NULL == ov_sip_io_buffer_free(io));

    alarm(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* No more than max_size bytes are buffered for a socket, also with a
 * message which is not complete in front of a large input; a drop within
 * the callback stops the parsing of the rest of a large input */
int test_ov_sip_io_buffer_bound_and_stop(void) {

    alarm(30);

    struct userdata data = {0};
    const size_t max = 256;

    ov_sip_io_buffer *io = ov_sip_io_buffer_create((ov_sip_io_buffer_config){
        .callback.userdata = &data,
        .callback.success = cb_success,
        .callback.failure = cb_failure,
        .message.buffer.max_size = max});

    testrun(io);
    data.io = io;

    const char *ack = "ACK sip:a@b SIP/2.0\r\n\r\n";
    const size_t ack_len = strlen(ack);
    const size_t count = 100;

    char *many = calloc(1, count * ack_len + 64);
    testrun(many);

    // the start of a message, then a lot of them at once
    testrun(push(io, 1, "ACK sip:a@b "));
    for (size_t i = 0; i < count; i++)
        strcat(many, i ? ack : "SIP/2.0\r\n\r\n");
    strcat(many, "ACK sip:a@b SIP/2.0\r\n");

    testrun(push(io, 1, many));
    testrun(count == (size_t)data.success);
    testrun(0 == data.failure);

    intptr_t key = 1;
    sip_conn_buf *conn = ov_dict_get(io->dict, (void *)key);
    testrun(conn);
    testrun(conn->buf->length <= max);
    testrun(conn->buf->capacity <= max);

    testrun(push(io, 1, "\r\n"));
    testrun(count + 1 == (size_t)data.success);

    /* a drop within the callback: nothing of the rest is parsed, there is
     * no buffer of the socket afterwards */

    data.success = 0;
    data.drop = true;
    many[0] = 0;
    for (size_t i = 0; i < count; i++)
        strcat(many, ack);

    testrun(push(io, 1, many));
    testrun(1 == data.success);
    testrun(0 == data.failure);
    testrun(NULL == ov_dict_get(io->dict, (void *)key));

    free(many);
    testrun(NULL == ov_sip_io_buffer_free(io));

    alarm(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A body which is bigger than what is parsed with its header, and messages
 * behind it: each one once */
int test_ov_sip_io_buffer_big_body(void) {

    struct userdata data = {0};

    ov_sip_io_buffer *io = ov_sip_io_buffer_create((ov_sip_io_buffer_config){
        .callback.userdata = &data,
        .callback.success = cb_success,
        .callback.failure = cb_failure});
    testrun(io);
    data.io = io;

    const size_t body = 3 * IMPL_BODY_BYTES;
    char *text = calloc(1, 2 * body);
    testrun(text);

    int size = sprintf(text, "INVITE sip:a@b SIP/2.0\r\nl: %zu\r\n\r\n", body);
    memset(text + size, 'B', body);
    strcat(text, "ACK sip:a@b SIP/2.0\r\n\r\nACK sip:a@b SIP/2.0\r\n\r\n");

    testrun(push(io, 1, text));
    testrun(3 == data.success);
    testrun(0 == data.failure);
    // the header, the whole message, and two others
    testrun(4 == io->parser_runs);

    free(text);
    testrun(NULL == ov_sip_io_buffer_free(io));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_io_buffer_max_size(void) {

    alarm(30);

    struct userdata data = {0};

    ov_sip_io_buffer *io = ov_sip_io_buffer_create((ov_sip_io_buffer_config){
        .callback.userdata = &data,
        .callback.success = cb_success,
        .callback.failure = cb_failure,
        .message.buffer.max_size = 128});

    testrun(io);
    data.io = io;

    /* Some line which never ends does not grow the buffer forever */

    testrun(push(io, 1, "SIP/2.0 200 "));

    char part[41] = {0};
    memset(part, 'A', 40);

    testrun(push(io, 1, part));
    testrun(push(io, 1, part));
    testrun(0 == data.failure);
    testrun(!push(io, 1, part));
    testrun(1 == data.failure);
    testrun(0 == data.success);

    /* the buffer was dropped */

    testrun(push(io, 1, "ACK sip:a@b SIP/2.0\r\n\r\n"));
    testrun(1 == data.success);

    /* some body which will never fit */

    testrun(!push(io, 1, "INVITE sip:a@b SIP/2.0\r\nl: 1000\r\n\r\n"));
    testrun(2 == data.failure);
    testrun(1 == data.success);

    testrun(push(io, 1, "INVITE sip:a@b SIP/2.0\r\nl: 50\r\n\r\n"));
    testrun(push(io, 1, part));
    testrun(1 == data.success);
    testrun(push(io, 1, "0123456789"));
    testrun(2 == data.success);
    testrun(50 == data.body);
    testrun(2 == data.failure);

    /* the limit is the one of a message, a push may have a lot of them */

    data.success = 0;
    char many[24 * 20 + 41] = {0};
    for (size_t i = 0; i < 20; i++)
        strcat(many, "ACK sip:a@b SIP/2.0\r\n\r\n");
    testrun(push(io, 1, many));
    testrun(20 == data.success);

    // ... in front of one without end
    strcat(many, part);
    memcpy(many + strlen(many) - 40, "SIP/2.0 200 ", 12);
    testrun(push(io, 1, many));
    testrun(40 == data.success);
    testrun(2 == data.failure);
    testrun(push(io, 1, part));
    testrun(push(io, 1, part));
    testrun(!push(io, 1, part));
    testrun(3 == data.failure);

    testrun(NULL == ov_sip_io_buffer_free(io));

    /* default limit */

    data = (struct userdata){0};

    io = ov_sip_io_buffer_create((ov_sip_io_buffer_config){
        .callback.userdata = &data,
        .callback.success = cb_success,
        .callback.failure = cb_failure});

    testrun(io);
    data.io = io;

    size_t size = 512 * 1024;
    char *big = calloc(1, size + 1);
    testrun(big);
    memset(big, 'A', size);

    testrun(push(io, 1, "SIP/2.0 200 "));
    testrun(push(io, 1, big));
    testrun(0 == data.failure);
    testrun(!push(io, 1, big));
    testrun(1 == data.failure);

    free(big);

    testrun(NULL == ov_sip_io_buffer_free(io));

    alarm(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_sip_conn_buf(void) {

    testrun(NULL == sip_conn_buf_free(NULL));

    sip_conn_buf *c = calloc(1, sizeof(sip_conn_buf));
    testrun(c);

    /* nothing to compact, nothing to append to */

    testrun(sip_conn_buf_compact(NULL));
    testrun(sip_conn_buf_compact(c));

    testrun(!sip_conn_buf_append(NULL, (const uint8_t *)"abc", 3, 0));
    testrun(!sip_conn_buf_append(c, (const uint8_t *)"abc", 3, 0));

    c->buf = ov_buffer_create(16);
    testrun(c->buf);
    testrun(16 == c->buf->capacity);

    testrun(!sip_conn_buf_append(c, NULL, 3, 0));
    testrun(!sip_conn_buf_append(c, (const uint8_t *)"abc", 0, 0));
    testrun(0 == c->buf->length);

    testrun(sip_conn_buf_append(c, (const uint8_t *)"abcdef", 6, 0));
    testrun(ov_buffer_equals(c->buf, "abcdef"));
    testrun(16 == c->buf->capacity);

    /* compact: the bytes in front of the offset are dropped */

    testrun(sip_conn_buf_compact(c));
    testrun(ov_buffer_equals(c->buf, "abcdef"));

    c->offset = 2;
    testrun(sip_conn_buf_compact(c));
    testrun(0 == c->offset);
    testrun(ov_buffer_equals(c->buf, "cdef"));

    c->offset = 4;
    testrun(sip_conn_buf_compact(c));
    testrun(0 == c->offset);
    testrun(0 == c->buf->length);

    testrun(sip_conn_buf_append(c, (const uint8_t *)"abcdef", 6, 0));
    c->offset = 7;
    testrun(sip_conn_buf_compact(c));
    testrun(0 == c->offset);
    testrun(0 == c->buf->length);

    /* append with an offset: no compaction as long as the bytes fit */

    testrun(sip_conn_buf_append(c, (const uint8_t *)"0123456789", 10, 0));
    c->offset = 8;
    testrun(sip_conn_buf_append(c, (const uint8_t *)"abcdef", 6, 0));
    testrun(8 == c->offset);
    testrun(ov_buffer_equals(c->buf, "0123456789abcdef"));
    testrun(16 == c->buf->capacity);

    // compaction makes the room which is required
    testrun(sip_conn_buf_append(c, (const uint8_t *)"ghij", 4, 0));
    testrun(0 == c->offset);
    testrun(ov_buffer_equals(c->buf, "89abcdefghij"));
    testrun(16 == c->buf->capacity);

    /* growth: at least the default size, then doubled */

    char data[2001] = {0};
    memset(data, 'x', 2000);

    testrun(sip_conn_buf_append(c, (const uint8_t *)data, 100, 0));
    testrun(112 == c->buf->length);
    testrun(IMPL_DEFAULT_SIZE == c->buf->capacity);
    testrun(0 == memcmp(c->buf->start, "89abcdefghijxxxx", 16));

    testrun(sip_conn_buf_append(c, (const uint8_t *)data, 1000, 0));
    testrun(1112 == c->buf->length);
    testrun(2 * IMPL_DEFAULT_SIZE == c->buf->capacity);

    // compaction is not enough, the buffer grows too
    c->offset = 12;
    testrun(sip_conn_buf_append(c, (const uint8_t *)data, 2000, 0));
    testrun(0 == c->offset);
    testrun(3100 == c->buf->length);
    testrun(4 * IMPL_DEFAULT_SIZE == c->buf->capacity);
    testrun('x' == c->buf->start[0]);
    testrun('x' == c->buf->start[3099]);

    /* growth is cut at the max size, if the bytes fit into it */

    c->buf = ov_buffer_free(c->buf);
    c->buf = ov_buffer_create(IMPL_DEFAULT_SIZE);
    testrun(c->buf);
    c->offset = 0;

    testrun(sip_conn_buf_append(c, (const uint8_t *)data, 1000, 1100));
    testrun(IMPL_DEFAULT_SIZE == c->buf->capacity);
    testrun(sip_conn_buf_append(c, (const uint8_t *)data, 100, 1100));
    testrun(1100 == c->buf->length);
    testrun(1100 == c->buf->capacity);

    // no more than the max size is ever buffered
    testrun(!sip_conn_buf_append(c, (const uint8_t *)data, 1, 1100));
    testrun(1100 == c->buf->length);

    // consumed bytes are compacted to make room
    c->offset = 100;
    testrun(sip_conn_buf_append(c, (const uint8_t *)data, 100, 1100));
    testrun(0 == c->offset);
    testrun(1100 == c->buf->length);
    testrun(1100 == c->buf->capacity);

    testrun(NULL == sip_conn_buf_free(c));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_io_buffer_push_input(void) {

    alarm(30);

    struct userdata data = {0};

    ov_sip_io_buffer *io = ov_sip_io_buffer_create((ov_sip_io_buffer_config){
        .callback.userdata = &data,
        .callback.success = cb_success,
        .callback.failure = cb_failure,
        .message.buffer.max_size = 128});

    testrun(io);
    data.io = io;

    testrun(!ov_sip_io_buffer_cast(NULL));
    testrun(!ov_sip_io_buffer_cast(&data));

    /* bytes without start, no dict */

    testrun(!ov_sip_io_buffer_push(
        io, 7, (ov_memory_pointer){.start = NULL, .length = 5}));
    testrun(1 == data.failure);
    testrun(7 == data.socket);

    ov_dict *dict = io->dict;
    io->dict = NULL;
    testrun(!push(io, 8, "ACK sip:a@b SIP/2.0\r\n\r\n"));
    testrun(2 == data.failure);
    testrun(8 == data.socket);
    testrun(0 == data.success);
    testrun(!ov_sip_io_buffer_drop(io, 8));
    io->dict = dict;

    /* one push of more than a message may be */

    char big[201] = {0};
    memset(big, 'A', 200);

    testrun(!push(io, 1, big));
    testrun(3 == data.failure);
    testrun(1 == data.socket);
    testrun(NULL == ov_dict_get(io->dict, (void *)(intptr_t)1));

    // a message which is not complete within the max size never will be
    big[128] = 0;
    memcpy(big, "SIP/2.0 200 ", 12);
    testrun(!push(io, 1, big));
    testrun(4 == data.failure);
    testrun(NULL == ov_dict_get(io->dict, (void *)(intptr_t)1));
    data.failure = 3;

    // one byte less is kept, the buffer is not bigger than the max size
    big[127] = 0;
    testrun(push(io, 1, big));
    testrun(3 == data.failure);

    sip_conn_buf *conn = ov_dict_get(io->dict, (void *)(intptr_t)1);
    testrun(conn);
    testrun(127 == conn->buf->length);
    testrun(128 == conn->buf->capacity);

    // more than the max size with the bytes kept
    testrun(!push(io, 1, "AA"));
    testrun(4 == data.failure);
    testrun(NULL == ov_dict_get(io->dict, (void *)(intptr_t)1));

    /* a buffer which lost its memory: failure, dropped, and usable again */

    testrun(push(io, 5, "BYE sip:a@b SIP"));
    conn = ov_dict_get(io->dict, (void *)(intptr_t)5);
    testrun(conn);
    testrun(15 == conn->buf->length);
    conn->buf = ov_buffer_free(conn->buf);

    testrun(!push(io, 5, "/2.0\r\n\r\n"));
    testrun(5 == data.failure);
    testrun(5 == data.socket);
    testrun(0 == data.success);
    testrun(NULL == ov_dict_get(io->dict, (void *)(intptr_t)5));

    testrun(push(io, 5, "BYE sip:a@b SIP/2.0\r\n\r\n"));
    testrun(1 == data.success);
    testrun(0 == strcmp("BYE", data.method));

    // all bytes consumed: the buffer is kept, empty
    conn = ov_dict_get(io->dict, (void *)(intptr_t)5);
    testrun(conn);
    testrun(0 == conn->buf->length);
    testrun(0 == conn->offset);

    testrun(NULL == ov_sip_io_buffer_free(io));

    /* without failure callback: the push fails all the same */

    data = (struct userdata){0};

    io = ov_sip_io_buffer_create((ov_sip_io_buffer_config){
        .callback.userdata = &data, .callback.success = cb_success});

    testrun(io);
    data.io = io;

    testrun(push(io, 1, "BYE sip:a@b SIP"));
    testrun(!push(io, 1, "nonsense\r\n\r\n"));
    testrun(0 == data.failure);
    testrun(0 == data.success);
    testrun(NULL == ov_dict_get(io->dict, (void *)(intptr_t)1));

    testrun(NULL == ov_sip_io_buffer_free(io));

    alarm(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_io_buffer_push_growth(void) {

    alarm(30);

    struct userdata data = {0};

    ov_sip_io_buffer *io = ov_sip_io_buffer_create((ov_sip_io_buffer_config){
        .callback.userdata = &data,
        .callback.success = cb_success,
        .callback.failure = cb_failure});

    testrun(io);
    data.io = io;

    char body[3001] = {0};
    memset(body, 'B', 3000);

    /* a first push of more than the default size of a buffer */

    char *big = calloc(1, 4000);
    testrun(big);
    snprintf(big, 4000, "INVITE sip:a@b SIP/2.0\r\nl: 3000\r\n\r\n%s", body);

    testrun(push(io, 1, big));
    testrun(1 == data.success);
    testrun(3000 == data.body);
    testrun(0 == strcmp("INVITE", data.method));

    sip_conn_buf *conn = ov_dict_get(io->dict, (void *)(intptr_t)1);
    testrun(conn);
    testrun(strlen(big) == conn->buf->capacity);
    testrun(0 == conn->buf->length);

    /* a message and the start of the next one: the consumed bytes are
     * dropped when the room is required, the rest is kept in order */

    snprintf(big, 4000,
             "ACK sip:a@b SIP/2.0\r\n\r\n"
             "BYE sip:a@b SIP/2.0\r\nl: 1100\r\n\r\n%.*s",
             900, body);

    testrun(push(io, 2, big));
    testrun(2 == data.success);
    testrun(0 == strcmp("ACK", data.method));

    conn = ov_dict_get(io->dict, (void *)(intptr_t)2);
    testrun(conn);
    testrun(23 == conn->offset);
    testrun(strlen(big) == conn->buf->length);
    testrun(IMPL_DEFAULT_SIZE == conn->buf->capacity);

    snprintf(big, 4000, "%.*s", 80, body);
    testrun(push(io, 2, big));
    testrun(2 == data.success);
    testrun(0 == conn->offset);
    testrun(IMPL_DEFAULT_SIZE == conn->buf->capacity);
    testrun(32 + 980 == conn->buf->length);
    testrun(0 == memcmp(conn->buf->start, "BYE sip:a@b SIP/2.0\r\nl: 1100", 28));

    // more than the buffer has: it grows
    snprintf(big, 4000, "%.*s", 120, body);
    testrun(push(io, 2, big));
    testrun(3 == data.success);
    testrun(0 == strcmp("BYE", data.method));
    testrun(1100 == data.body);
    testrun(2 * IMPL_DEFAULT_SIZE == conn->buf->capacity);
    testrun(0 == conn->buf->length);
    testrun(0 == data.failure);

    free(big);

    testrun(NULL == ov_sip_io_buffer_free(io));

    alarm(0);

    return testrun_log_success();
}

/* A body which arrives in small segments: the bytes which are buffered are
 * not copied and parsed again for each segment once the header said how
 * many bytes the message has. */
int test_ov_sip_io_buffer_push_trickled_body(void) {

    alarm(30);

    struct userdata data = {0};

    ov_sip_io_buffer *io = ov_sip_io_buffer_create((ov_sip_io_buffer_config){
        .callback.userdata = &data,
        .callback.success = cb_success,
        .callback.failure = cb_failure});

    testrun(io);
    data.io = io;

    const size_t body_size = 20000;

    char *body = calloc(1, body_size + 1);
    testrun(body);
    memset(body, 'B', body_size);

    /* 1. The header in two segments, the body in segments of 10 bytes */

    testrun(push(io, 1, "INVITE sip:a@b SIP/2.0\r\nContent-"));
    testrun(1 == io->parser_runs);
    testrun(push(io, 1, "Length: 20000\r\n\r\n"));
    testrun(2 == io->parser_runs);
    testrun(0 == data.success);

    sip_conn_buf *conn = ov_dict_get(io->dict, (void *)(intptr_t)1);
    testrun(conn);
    testrun(conn->buf->length + body_size == conn->need);

    for (size_t sent = 0; sent < body_size - 10; sent += 10) {

        testrun(ov_sip_io_buffer_push(
            io, 1,
            (ov_memory_pointer){.start = (uint8_t *)body + sent,
                                .length = 10}));
        testrun(0 == data.success);
    }

    testrun(2 == io->parser_runs);

    /* The last segment carries the start of the next message, which is
     * without a body and not complete */

    testrun(push(io, 1, "BBBBBBBBBBOPTIONS sip:a@b SIP/2.0\r\n"));
    testrun(1 == data.success);
    testrun(body_size == data.body);
    testrun(0 == strcmp("INVITE", data.method));
    testrun(4 == io->parser_runs);

    conn = ov_dict_get(io->dict, (void *)(intptr_t)1);
    testrun(conn);
    testrun(0 == conn->need);

    testrun(push(io, 1, "\r\n"));
    testrun(2 == data.success);
    testrun(0 == data.body);
    testrun(0 == strcmp("OPTIONS", data.method));
    testrun(5 == io->parser_runs);

    /* 2. The compact form, empty lines in front, all of the body at once,
     * and a message behind it in the same segment */

    io->parser_runs = 0;

    testrun(push(io, 2, "\r\n\r\nBYE sip:a@b SIP/2.0\r\nl: 20\r\n\r\nBBBBB"));
    testrun(1 == io->parser_runs);
    testrun(push(io, 2, "BBBBB"));
    testrun(push(io, 2, "BBBBB"));
    testrun(1 == io->parser_runs);
    testrun(2 == data.success);
    testrun(push(io, 2, "BBBBBACK sip:a@b SIP/2.0\r\n\r\n"));
    testrun(4 == data.success);
    testrun(0 == strcmp("ACK", data.method));
    testrun(3 == io->parser_runs);

    /* 3. A connection which is dropped while a body is awaited starts
     * with the next message as a new one */

    io->parser_runs = 0;

    testrun(push(io, 3, "BYE sip:a@b SIP/2.0\r\nl: 20\r\n\r\nBBBBB"));
    testrun(ov_sip_io_buffer_drop(io, 3));
    testrun(push(io, 3, "ACK sip:a@b SIP/2.0\r\n\r\n"));
    testrun(5 == data.success);
    testrun(0 == strcmp("ACK", data.method));
    testrun(2 == io->parser_runs);
    testrun(0 == data.failure);

    free(body);

    testrun(NULL == ov_sip_io_buffer_free(io));

    alarm(0);

    return testrun_log_success();
}

/* A header which arrives in small segments: as long as its end is not
 * buffered, the bytes are not copied and parsed again for each segment. */
int test_ov_sip_io_buffer_push_trickled_header(void) {

    alarm(30);

    struct userdata data = {0};

    ov_sip_io_buffer *io = ov_sip_io_buffer_create((ov_sip_io_buffer_config){
        .callback.userdata = &data,
        .callback.success = cb_success,
        .callback.failure = cb_failure});

    testrun(io);
    data.io = io;

    /* 1. Byte by byte, the end of the header split at each position */

    const char *msg = "OPTIONS sip:a@b SIP/2.0\r\n"
                      "Via: SIP/2.0/TCP h;branch=z9hG4bK1\r\n"
                      "Call-ID: 1\r\n"
                      "CSeq: 1 OPTIONS\r\n"
                      "\r\n";

    const size_t len = strlen(msg);

    for (size_t i = 0; i < len; i++) {

        testrun(0 == data.success);

        testrun(ov_sip_io_buffer_push(
            io, 1,
            (ov_memory_pointer){.start = (uint8_t *)msg + i, .length = 1}));

        // parsed once to see it is the start of a message, and once at
        // the end of the header
        if (i + 1 < len)
            testrun(1 == io->parser_runs);
    }

    testrun(2 == io->parser_runs);
    testrun(1 == data.success);
    testrun(0 == strcmp("OPTIONS", data.method));
    testrun(0 == data.failure);

    /* 2. The end of the header arrives along with the body and the next
     * message, which is trickled again */

    io->parser_runs = 0;

    testrun(push(io, 1, "BYE sip:a@b SIP/2.0\r\nl:"));
    testrun(push(io, 1, " 4\r"));
    testrun(push(io, 1, "\n\r"));
    testrun(1 == io->parser_runs);
    testrun(push(io, 1, "\nBBBBACK sip:a@b SIP/2.0\r\n\r"));
    testrun(2 == data.success);
    testrun(0 == strcmp("BYE", data.method));
    testrun(4 == data.body);
    // BYE, and ACK which is not complete
    testrun(3 == io->parser_runs);
    testrun(push(io, 1, "\n"));
    testrun(3 == data.success);
    testrun(0 == strcmp("ACK", data.method));
    testrun(4 == io->parser_runs);

    /* 3. What is no SIP is still refused with its first segment ... */

    io->parser_runs = 0;

    testrun(!push(io, 2, "no sip at all\r\n"));
    testrun(1 == data.failure);
    testrun(1 == io->parser_runs);

    /* ... and a header which is no header at its end */

    testrun(push(io, 2, "OPTIONS sip:a@b SIP/2.0\r\n"));
    testrun(push(io, 2, "no header"));
    testrun(push(io, 2, " line\r\n"));
    testrun(1 == data.failure);
    testrun(!push(io, 2, "\r\n"));
    testrun(2 == data.failure);
    testrun(3 == data.success);

    /* 4. A header without end is refused at the max size as before */

    testrun(NULL == ov_sip_io_buffer_free(io));

    io = ov_sip_io_buffer_create((ov_sip_io_buffer_config){
        .message.buffer.max_size = 100,
        .callback.userdata = &data,
        .callback.success = cb_success,
        .callback.failure = cb_failure});

    testrun(io);
    data.io = io;
    data.failure = 0;

    testrun(push(io, 3, "OPTIONS sip:a@b SIP/2.0\r\n"));

    bool refused = false;

    for (size_t i = 0; (i < 20) && !refused; i++)
        refused = !push(io, 3, "X: 12345\r\n");

    testrun(refused);
    testrun(1 == data.failure);
    // 26 + 7 * 10 bytes are below the limit, the next 10 are not
    testrun(NULL == ov_dict_get(io->dict, (void *)(intptr_t)3));

    testrun(NULL == ov_sip_io_buffer_free(io));

    alarm(0);

    return testrun_log_success();
}

int test_ov_sip_io_buffer_push_split_empty_line(void) {

    /* A "\r" alone is parsed (it may be anything), and was remembered as
     * 1 byte without the end of a header. With its "\n" it is an empty
     * line and skipped - what was known of it is not known of the bytes
     * behind it: they were not parsed before the end of a header arrived,
     * also if they are no SIP at all. */

    struct userdata data = {0};

    ov_sip_io_buffer *io = ov_sip_io_buffer_create((ov_sip_io_buffer_config){
        .callback.userdata = &data,
        .callback.success = cb_success,
        .callback.failure = cb_failure});

    testrun(io);
    data.io = io;

    /* 1. the empty line split, the next segment starts a message */

    testrun(push(io, 1, "\r"));
    testrun(1 == io->parser_runs);

    sip_conn_buf *conn = ov_dict_get(io->dict, (void *)(intptr_t)1);
    testrun(conn);
    testrun(1 == conn->no_header_end);

    testrun(push(io, 1, "\n"));
    testrun(1 == io->parser_runs);
    testrun(0 == conn->no_header_end);
    testrun(0 == conn->need);

    testrun(push(io, 1, "OPTIONS"));
    testrun(2 == io->parser_runs);
    testrun(7 == conn->no_header_end);

    testrun(push(io, 1, " sip:a@b SIP/2.0\r\nCall-ID: 1\r\n\r\n"));
    testrun(1 == data.success);
    testrun(0 == strcmp("OPTIONS", data.method));
    testrun(0 == data.failure);

    /* 2. the same with the rest of the empty line and the next bytes in
     * one segment, of 1, 2 and 3 bytes behind the empty line */

    const char *rest[] = {"\nO", "\nOP", "\nOPT"};
    const char *tail[] = {"PTIONS sip:a@b SIP/2.0\r\nCall-ID: 1\r\n\r\n",
                          "TIONS sip:a@b SIP/2.0\r\nCall-ID: 1\r\n\r\n",
                          "IONS sip:a@b SIP/2.0\r\nCall-ID: 1\r\n\r\n"};

    for (size_t i = 0; i < sizeof(rest) / sizeof(rest[0]); i++) {

        io->parser_runs = 0;
        data.success = 0;

        testrun(push(io, 1, "\r"));
        testrun(1 == io->parser_runs);

        testrun(push(io, 1, rest[i]));
        testrun(2 == io->parser_runs);

        conn = ov_dict_get(io->dict, (void *)(intptr_t)1);
        testrun(conn);
        testrun(i + 1 == conn->no_header_end);

        testrun(push(io, 1, tail[i]));
        testrun(3 == io->parser_runs);
        testrun(1 == data.success);
        testrun(0 == strcmp("OPTIONS", data.method));
    }

    testrun(0 == data.failure);
    testrun(ov_sip_io_buffer_drop(io, 1));

    /* 3. what is no SIP is refused with its first segment behind a split
     * empty line as well */

    data.failure = 0;

    testrun(push(io, 2, "\r"));
    testrun(push(io, 2, "\n"));
    testrun(!push(io, 2, "no sip at all\r\n"));
    testrun(1 == data.failure);
    testrun(2 == data.socket);

    testrun(push(io, 3, "\r"));
    testrun(!push(io, 3, "\nno sip at all\r\n"));
    testrun(2 == data.failure);

    /* 4. a "\r" which is no empty line stays what it was: parsed, and
     * without the end of a header */

    io->parser_runs = 0;

    testrun(push(io, 4, "\r"));
    testrun(1 == io->parser_runs);
    conn = ov_dict_get(io->dict, (void *)(intptr_t)4);
    testrun(conn);
    testrun(1 == conn->no_header_end);
    testrun(push(io, 4, "\r"));
    testrun(1 == io->parser_runs);
    testrun(2 == conn->no_header_end);

    testrun(NULL == ov_sip_io_buffer_free(io));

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
        testrun_test(test_ov_sip_io_buffer_create);
        testrun_test(test_ov_sip_io_buffer_push);
        testrun_test(test_ov_sip_io_buffer_drop);
        testrun_test(test_ov_sip_io_buffer_max_size);
        testrun_test(test_ov_sip_io_buffer_bound_and_stop);
        testrun_test(test_ov_sip_io_buffer_big_body);
        testrun_test(test_sip_conn_buf);
        testrun_test(test_ov_sip_io_buffer_push_input);
        testrun_test(test_ov_sip_io_buffer_push_growth);
        testrun_test(test_ov_sip_io_buffer_push_trickled_body);
    testrun_test(test_ov_sip_io_buffer_push_trickled_header);
    testrun_test(test_ov_sip_io_buffer_push_split_empty_line);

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
