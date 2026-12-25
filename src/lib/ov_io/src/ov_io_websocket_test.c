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
        @file           ov_io_websocket_test.c

        @date           2026-12-10

        Tests of the functions of ov_io_websocket.c, in addition to what
        ov_io_test.c tests of them.

        The input is given to a connection of the io at one end of a
        socketpair, which is one without TLS: what the io sends is read as
        it is from the other end. Nothing waits for time to pass.

        ------------------------------------------------------------------------
*/
#include "ov_io_websocket.c"
#include <ov_test/testrun.h>

#include <ov_test/ov_test.h>

#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>

#define TEST_DOMAIN "openvocs.test"
#define TEST_URI "/events"

#define UPGRADE_KEY "dGhlIHNhbXBsZSBub25jZQ=="
#define UPGRADE_ACCEPT "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER
 *
 *      ------------------------------------------------------------------------
 */

typedef struct record {

    ov_io *io;

    // JSON events
    int events;
    int socket;
    int64_t number;
    char text[512];

    // raw input
    int inputs;
    size_t input_size;
    uint8_t input[4096];
    bool input_result;

    int closed;
    int closed_socket;

    bool close_connection;

} record;

/*----------------------------------------------------------------------------*/

/* Gets JSON of the form {"n":<number>,"s":"<text>"} */
static void record_event(void *userdata, int socket, ov_value *msg) {

    record *r = (record *)userdata;

    r->events++;
    r->socket = socket;
    r->number = ov_value_get_int(ov_value_object_get(msg, "n"));

    const char *text = ov_value_get_string(ov_value_object_get(msg, "s"));
    snprintf(r->text, sizeof(r->text), "%s", text ? text : "");

    ov_value_free(msg);

    if (r->close_connection)
        ov_io_close(r->io, socket);
}

/*----------------------------------------------------------------------------*/

static void other_event(void *userdata, int socket, ov_value *msg) {

    record *r = (record *)userdata;

    r->events += 100;
    r->socket = socket;
    ov_value_free(msg);
}

/*----------------------------------------------------------------------------*/

static bool record_input(void *userdata, int socket,
                         const ov_memory_pointer content) {

    record *r = (record *)userdata;

    r->inputs++;
    r->socket = socket;
    r->input_size = content.length;

    memset(r->input, 0, sizeof(r->input));
    memcpy(r->input, content.start,
           (content.length < sizeof(r->input)) ? content.length
                                               : sizeof(r->input));

    return r->input_result;
}

/*----------------------------------------------------------------------------*/

static void record_close(void *userdata, int socket) {

    record *r = (record *)userdata;

    r->closed++;
    r->closed_socket = socket;
}

/*----------------------------------------------------------------------------*/

/* A domain of the io without certificate: no TLS is done in this test */
static bool add_domain(ov_io *io, const char *name) {

    const size_t size = io->domain.size;

    ov_domain *array = calloc(size + 1, sizeof(ov_domain));
    if (!array)
        return false;

    if (0 != size)
        memcpy(array, io->domain.array, size * sizeof(ov_domain));

    ov_domain *domain = &array[size];

    if (!ov_domain_init(domain)) {
        free(array);
        return false;
    }

    domain->config.name.length = strlen(name);
    memcpy(domain->config.name.start, name, strlen(name));
    strncpy(domain->config.path, "/nowhere", PATH_MAX - 1);

    free(io->domain.array);
    io->domain.array = array;
    io->domain.size = size + 1;
    return true;
}

/*----------------------------------------------------------------------------*/

/* An io with the domain, and events of data at the URI */
static ov_io *io_open(ov_event_loop **loop, record *data, ov_io_config config) {

    signal(SIGPIPE, SIG_IGN);

    *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    if (!*loop)
        return NULL;

    config.loop = *loop;

    ov_io *io = ov_io_create(config);
    if (!io)
        return NULL;

    *data = (record){.io = io, .input_result = true, .closed_socket = -1};

    if (!add_domain(io, TEST_DOMAIN) ||
        !ov_io_enable_websocket_events(io, TEST_DOMAIN, TEST_URI, data,
                                       record_event) ||
        !ov_io_set_websocket_close(io, TEST_DOMAIN, TEST_URI, data,
                                   record_close))
        io = ov_io_free(io);

    return io;
}

/*----------------------------------------------------------------------------*/

/* A connection as accept_https creates it, but without TLS */
static Connection *web_connection(ov_io *io, int *peer) {

    int sp[2] = {-1, -1};

    if (0 != socketpair(AF_UNIX, SOCK_STREAM, 0, sp))
        return NULL;

    Connection *conn = NULL;

    if (ov_socket_ensure_nonblocking(sp[0]) &&
        ov_socket_ensure_nonblocking(sp[1]))
        conn = connection_create(io, sp[0], io_stream);

    if (!conn) {
        close(sp[0]);
        close(sp[1]);
        return NULL;
    }

    conn->type = OV_IO_WEB_CONNECTION;
    conn->listener = 999;
    snprintf(conn->domain, sizeof(conn->domain), "%s", TEST_DOMAIN);
    // (a client without Origin, as the tests send most upgrades)
    conn->https.allow_missing_origin = true;

    *peer = sp[1];
    return conn;
}

/*----------------------------------------------------------------------------*/

/* A connection which was upgraded to websocket at the URI */
static Connection *websocket_connection(ov_io *io, int *peer) {

    Connection *conn = web_connection(io, peer);
    if (!conn)
        return NULL;

    conn->type = OV_IO_WEBSOCKET_CONNECTION;
    conn->established = true;
    snprintf(conn->uri, sizeof(conn->uri), "%s", TEST_URI);
    return conn;
}

/*----------------------------------------------------------------------------*/

static bool has_connection(ov_io *io, int socket) {

    return NULL != ov_dict_get(io->connections, (void *)(intptr_t)socket);
}

/*----------------------------------------------------------------------------*/

/* The connection of a message which was too large: the peer has time to read the
 * Close frame, what it sends is dropped (linger_start). Closed here. */
static bool refused_with_time(ov_io *io, Connection *conn) {

    const int socket = conn->socket;

    return conn->lingering && has_connection(io, socket) &&
           ov_io_close(io, socket) && !has_connection(io, socket);
}

/*----------------------------------------------------------------------------*/

/* What the io sent to the peer of a connection */

static uint8_t sent[70000] = {0};
static size_t sent_size = 0;

static size_t read_sent(int peer) {

    memset(sent, 0, sizeof(sent));
    sent_size = 0;

    while (sent_size < sizeof(sent) - 1) {

        ssize_t bytes = recv(peer, sent + sent_size,
                             sizeof(sent) - 1 - sent_size, MSG_DONTWAIT);

        if (bytes <= 0)
            break;

        sent_size += (size_t)bytes;
    }

    return sent_size;
}

/*----------------------------------------------------------------------------*/

static bool peer_closed(int peer) {

    char buf[16] = {0};
    return 0 == recv(peer, buf, sizeof(buf), MSG_DONTWAIT);
}

/*----------------------------------------------------------------------------*/

/* A frame of a client: masked, unless mask is NULL.
 *
 * @returns the bytes of the frame */
static size_t make_frame(uint8_t *out, uint8_t first, const uint8_t *mask,
                         const void *payload, size_t len) {

    size_t pos = 0;

    out[pos++] = first;

    if (len < 126) {

        out[pos++] = (uint8_t)len;

    } else {

        out[pos++] = 126;
        out[pos++] = (uint8_t)(len >> 8);
        out[pos++] = (uint8_t)(len & 0xff);
    }

    if (!mask) {
        memcpy(out + pos, payload, len);
        return pos + len;
    }

    out[1] |= 0x80;
    memcpy(out + pos, mask, 4);
    pos += 4;

    for (size_t i = 0; i < len; i++)
        out[pos + i] = ((const uint8_t *)payload)[i] ^ mask[i % 4];

    return pos + len;
}

/*----------------------------------------------------------------------------*/

static const uint8_t test_mask[4] = {0x37, 0xfa, 0x21, 0x3d};

/* A masked frame with text as payload */
static size_t text_frame(uint8_t *out, uint8_t first, const char *text) {

    return make_frame(out, first, test_mask, text, strlen(text));
}

/*----------------------------------------------------------------------------*/

/* Input of a connection: one masked frame with text as payload */
static bool input_frame(ov_io *io, Connection *conn, uint8_t first,
                        const char *text) {

    uint8_t frame[1024] = {0};

    if (strlen(text) > 1000)
        return false;

    size_t len = text_frame(frame, first, text);
    return process_https_io(io, conn->socket, conn->id, frame, len);
}

/*----------------------------------------------------------------------------*/

/* The frame of the server at sent[*pos], which is behind the frame at
 * return.
 *
 * @returns false if there is no complete frame without mask */
static bool next_sent_frame(size_t *pos, uint8_t *first,
                            const uint8_t **payload, size_t *len) {

    size_t at = *pos;

    if (at + 2 > sent_size)
        return false;

    *first = sent[at];

    // the server does not mask
    if (sent[at + 1] & 0x80)
        return false;

    size_t size = sent[at + 1];
    at += 2;

    if (126 == size) {

        if (at + 2 > sent_size)
            return false;

        size = ((size_t)sent[at] << 8) | sent[at + 1];
        at += 2;

    } else if (127 == size) {

        return false;
    }

    if (at + size > sent_size)
        return false;

    *payload = sent + at;
    *len = size;
    *pos = at + size;
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_send_websocket_frames(void) {

    /* What is sent to a websocket is the payload of text frames: one frame
     * for less than 1000 bytes, fragments of 1000 bytes for more */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, &data, (ov_io_config){0});
    testrun(io);

    int peer = -1;
    Connection *conn = websocket_connection(io, &peer);
    testrun(conn);

    static uint8_t message[5000] = {0};
    static uint8_t received[5000] = {0};

    for (size_t i = 0; i < sizeof(message); i++)
        message[i] = (uint8_t)('A' + (i % 26));

    struct {

        size_t size;
        size_t frames;

    } cases[] = {
        {1, 1},    {5, 1},    {125, 1},  {126, 1},  {999, 1},
        {1000, 1}, {1001, 2}, {1999, 2}, {2000, 2}, {2001, 3},
        {3000, 3}, {4321, 5}, {5000, 5},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        const size_t size = cases[i].size;

        // by the function, and over the interface of the io
        if (0 == (i % 2))
            testrun(send_websocket_frames(
                io, conn, (ov_memory_pointer){.start = message, .length = size}));
        else
            testrun(ov_io_send(
                io, conn->socket,
                (ov_memory_pointer){.start = message, .length = size}));

        testrun(read_sent(peer));

        size_t pos = 0;
        size_t frames = 0;
        size_t got = 0;

        while (pos < sent_size) {

            uint8_t first = 0;
            const uint8_t *payload = NULL;
            size_t len = 0;

            testrun(next_sent_frame(&pos, &first, &payload, &len));
            frames++;

            const bool is_first = (1 == frames);
            const bool is_last = (frames == cases[i].frames);

            // text, then continuations, FIN with the last one only
            uint8_t expect = is_first ? 0x01 : 0x00;
            if (is_last)
                expect |= 0x80;

            testrun(expect == first);

            // each fragment but the last one has 1000 bytes
            if (!is_last)
                testrun(1000 == len);

            testrun(got + len <= sizeof(received));
            memcpy(received + got, payload, len);
            got += len;
        }

        testrun(frames == cases[i].frames);
        testrun(pos == sent_size);
        testrun(got == size);
        testrun(0 == memcmp(message, received, size));
    }

    /* A message larger than the limit of what may wait is one send, as it is
     * for a plain connection: it closed the connection. The next one is
     * refused. */
    const uint64_t limit = io->config.limits.max_send_queue_bytes;
    io->config.limits.max_send_queue_bytes = 1500;
    const size_t large = 8 * 1000 * 1000;
    uint8_t *much = calloc(1, large);
    testrun(much);
    memset(much, 'x', large);
    testrun(send_websocket_frames(
        io, conn, (ov_memory_pointer){.start = much, .length = large}));
    testrun(!conn->closing);
    testrun(1500 < conn->io_data.out.bytes);
    free(much);

    for (size_t i = 0; (i < 10000) && (0 < conn->io_data.out.bytes); i++) {
        static uint8_t drop[65536];
        while (0 < recv(peer, drop, sizeof(drop), MSG_DONTWAIT)) {
        }
        loop->run(loop, 1000);
    }
    testrun(0 == conn->io_data.out.bytes);
    while (0 < recv(peer, received, sizeof(received), MSG_DONTWAIT)) {
    }
    io->config.limits.max_send_queue_bytes = limit;

    // a frame without payload
    testrun(send_websocket_frames(
        io, conn, (ov_memory_pointer){.start = message, .length = 0}));
    testrun(2 == read_sent(peer));
    testrun(0x81 == sent[0]);
    testrun(0x00 == sent[1]);

    // a connection which is no websocket: sent as it is
    conn->type = OV_IO_WEB_CONNECTION;
    testrun(ov_io_send(io, conn->socket,
                       (ov_memory_pointer){.start = message, .length = 5}));
    testrun(5 == read_sent(peer));
    testrun(0 == memcmp(message, sent, 5));
    conn->type = OV_IO_WEBSOCKET_CONNECTION;

    // nobody to send to: closing, nothing is sent
    close(peer);
    testrun(!send_websocket_frames(
        io, conn, (ov_memory_pointer){.start = message, .length = 3000}));
    testrun(conn->closing);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define REQUEST_LINE "GET " TEST_URI " HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n"

int test_upgrade(void) {

    /* The upgrade of a HTTPS connection to websocket. (ov_io_test.c: an
     * URI nobody registered for, origins, an invalid key and version;
     * ov_io_http_test.c: host and URI of the upgrade) */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, &data, (ov_io_config){0});
    testrun(io);

    // (1) upgraded

    const char *upgrades[] = {

        REQUEST_LINE "Upgrade: websocket\r\n"
                     "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Key: " UPGRADE_KEY "\r\n"
                     "Sec-WebSocket-Version: 13\r\n\r\n",

        // names and tokens in any case, as a browser sends them
        REQUEST_LINE "upgrade: WebSocket\r\n"
                     "connection: keep-alive, Upgrade\r\n"
                     "sec-websocket-key: " UPGRADE_KEY "\r\n"
                     "sec-websocket-version: 13\r\n"
                     "Origin: https://" TEST_DOMAIN "\r\n\r\n",

        // extensions and protocols are not used, but no failure
        REQUEST_LINE "Upgrade: websocket\r\n"
                     "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Key: " UPGRADE_KEY "\r\n"
                     "Sec-WebSocket-Version: 13\r\n"
                     "Sec-WebSocket-Extensions: permessage-deflate\r\n"
                     "Sec-WebSocket-Protocol: chat\r\n\r\n",
    };

    for (size_t i = 0; i < sizeof(upgrades) / sizeof(upgrades[0]); i++) {

        int peer = -1;
        Connection *conn = web_connection(io, &peer);
        testrun(conn);

        testrun(process_https_io(io, conn->socket, conn->id,
                                 (const uint8_t *)upgrades[i],
                                 strlen(upgrades[i])));

        testrun(OV_IO_WEBSOCKET_CONNECTION == conn->type);
        testrun(0 == strcmp(TEST_URI, conn->uri));
        testrun(conn->established);
        testrun(!conn->closing);
        testrun(NULL == conn->io_data.in.buffer);

        testrun(read_sent(peer));

        const char *answer = (const char *)sent;
        testrun(0 ==
                strncmp(answer, "HTTP/1.1 101 Switching Protocols\r\n", 34));
        testrun(strstr(answer, "\r\nUpgrade:websocket\r\n") ||
                strstr(answer, "\r\nUpgrade: websocket\r\n"));
        testrun(strstr(answer, "\r\nConnection:Upgrade\r\n") ||
                strstr(answer, "\r\nConnection: Upgrade\r\n"));
        testrun(strstr(answer, UPGRADE_ACCEPT "\r\n"));
        testrun(strstr(answer, "Sec-WebSocket-Accept"));
        testrun(NULL == strstr(answer, "Sec-WebSocket-Extensions"));
        testrun(NULL == strstr(answer, "Sec-WebSocket-Protocol"));

        // nothing behind the answer
        const char *end = strstr(answer, "\r\n\r\n");
        testrun(end);
        testrun((size_t)(end + 4 - answer) == sent_size);

        // a websocket from here on
        testrun(input_frame(io, conn, 0x81, "{\"n\":7,\"s\":\"first\"}"));
        testrun((int)i + 1 == data.events);
        testrun(conn->socket == data.socket);
        testrun(7 == data.number);
        testrun(0 == strcmp("first", data.text));

        testrun(ov_io_send(io, conn->socket,
                           (ov_memory_pointer){.start = (uint8_t *)"{}",
                                               .length = 2}));
        testrun(4 == read_sent(peer));
        testrun(0 == memcmp("\x81\x02{}", sent, 4));

        testrun(ov_io_close(io, conn->socket));
        testrun((int)i + 1 == data.closed);
        close(peer);
    }

    data.events = 0;
    data.closed = 0;

    // (2) frames which arrive with the upgrade are processed

    int peer = -1;
    Connection *conn = web_connection(io, &peer);
    testrun(conn);

    static uint8_t input[2048] = {0};
    size_t len = strlen(upgrades[0]);
    memcpy(input, upgrades[0], len);
    len += text_frame(input + len, 0x81, "{\"n\":1,\"s\":\"with upgrade\"}");
    len += text_frame(input + len, 0x89, "now");
    len += text_frame(input + len, 0x81, "{\"n\":2,\"s\":\"second\"}");

    // (and the start of one more)
    input[len++] = 0x81;

    testrun(process_https_io(io, conn->socket, conn->id, input, len));
    testrun(OV_IO_WEBSOCKET_CONNECTION == conn->type);
    testrun(2 == data.events);
    testrun(2 == data.number);
    testrun(0 == strcmp("second", data.text));

    testrun(conn->io_data.in.buffer);
    testrun(1 == conn->io_data.in.buffer->length);
    testrun(0 == conn->io_data.in.offset);

    // the answer, and the pong behind it
    testrun(read_sent(peer));
    const char *end = strstr((const char *)sent, "\r\n\r\n");
    testrun(end);
    testrun((size_t)(end + 4 - (const char *)sent) + 5 == sent_size);
    testrun(0 == memcmp("\x8a\x03now", end + 4, 5));

    testrun(ov_io_close(io, conn->socket));
    close(peer);
    testrun(1 == data.closed);

    /* (3) no upgrade: a request for a file (which is not there), the
     * connection stays one for HTTPS */

    const char *requests[] = {

        // non-websocket Upgrade without Sec-WebSocket-* headers
        REQUEST_LINE "Upgrade: h2c\r\n"
                     "Connection: Upgrade\r\n\r\n",

        // no upgrade at all
        REQUEST_LINE "\r\n",
    };

    for (size_t i = 0; i < sizeof(requests) / sizeof(requests[0]); i++) {

        conn = web_connection(io, &peer);
        testrun(conn);

        testrun(process_https_io(io, conn->socket, conn->id,
                                 (const uint8_t *)requests[i],
                                 strlen(requests[i])));

        testrun(OV_IO_WEB_CONNECTION == conn->type);
        testrun(0 == conn->uri[0]);
        testrun(!conn->closing);

        testrun(read_sent(peer));
        testrun(0 == strncmp((const char *)sent, "HTTP/1.1 404 Not Found\r\n", 24));
        testrun(NULL == strstr((const char *)sent, "Sec-WebSocket-Accept"));

        // frames are no input of it: closed
        testrun(!input_frame(io, conn, 0x81, "{\"n\":1,\"s\":\"no websocket\"}"));
        testrun(peer_closed(peer));
        close(peer);
    }

    testrun(2 == data.events);

    /* (4) malformed WebSocket upgrade requests (missing/invalid/duplicate
     * upgrade headers, HTTP/1.0, bad key): never fall back to static GET;
     * respond 400 with Connection: close and close once sent */

    const char *invalid[] = {

        // no Upgrade, none to websocket (but carries Sec-WebSocket-*)
        REQUEST_LINE "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Key: " UPGRADE_KEY "\r\n"
                     "Sec-WebSocket-Version: 13\r\n\r\n",
        REQUEST_LINE "Upgrade: h2c\r\n"
                     "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Key: " UPGRADE_KEY "\r\n"
                     "Sec-WebSocket-Version: 13\r\n\r\n",
        REQUEST_LINE "Upgrade: websocket2\r\n"
                     "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Key: " UPGRADE_KEY "\r\n"
                     "Sec-WebSocket-Version: 13\r\n\r\n",
        // (Upgrade as several lines, a list: none of them websocket)
        REQUEST_LINE "Upgrade: h2c\r\n"
                     "Upgrade: websocket2\r\n"
                     "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Key: " UPGRADE_KEY "\r\n"
                     "Sec-WebSocket-Version: 13\r\n\r\n",

        // no Connection, none which is to be upgraded
        REQUEST_LINE "Upgrade: websocket\r\n"
                     "Sec-WebSocket-Key: " UPGRADE_KEY "\r\n"
                     "Sec-WebSocket-Version: 13\r\n\r\n",
        REQUEST_LINE "Upgrade: websocket\r\n"
                     "Connection: keep-alive\r\n"
                     "Sec-WebSocket-Key: " UPGRADE_KEY "\r\n"
                     "Sec-WebSocket-Version: 13\r\n\r\n",
        REQUEST_LINE "Upgrade: websocket\r\n"
                     "Connection: close\r\n"
                     "Sec-WebSocket-Key: " UPGRADE_KEY "\r\n"
                     "Sec-WebSocket-Version: 13\r\n\r\n",
        REQUEST_LINE "Upgrade: websocket\r\n"
                     "Connection: Upgrades\r\n"
                     "Sec-WebSocket-Key: " UPGRADE_KEY "\r\n"
                     "Sec-WebSocket-Version: 13\r\n\r\n",

        // no key, no version, duplicate key
        REQUEST_LINE "Upgrade: websocket\r\n"
                     "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Version: 13\r\n\r\n",
        REQUEST_LINE "Upgrade: websocket\r\n"
                     "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Key: " UPGRADE_KEY "\r\n\r\n",
        REQUEST_LINE "Upgrade: websocket\r\n"
                     "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Key: " UPGRADE_KEY "\r\n"
                     "Sec-WebSocket-Key: " UPGRADE_KEY "\r\n"
                     "Sec-WebSocket-Version: 13\r\n\r\n",

        // HTTP/1.0
        "GET " TEST_URI " HTTP/1.0\r\nHost: " TEST_DOMAIN "\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: " UPGRADE_KEY "\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n",

        // a key of 15 and of 17 bytes
        REQUEST_LINE "Upgrade: websocket\r\n"
                     "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25j\r\n"
                     "Sec-WebSocket-Version: 13\r\n\r\n",
        REQUEST_LINE "Upgrade: websocket\r\n"
                     "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZWU=\r\n"
                     "Sec-WebSocket-Version: 13\r\n\r\n",
        REQUEST_LINE "Upgrade: websocket\r\n"
                     "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Key: \r\n"
                     "Sec-WebSocket-Version: 13\r\n\r\n",
    };

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        conn = web_connection(io, &peer);
        testrun(conn);
        int socket = conn->socket;

        process_https_io(io, socket, conn->id, (const uint8_t *)invalid[i],
                         strlen(invalid[i]));

        // not upgraded, and of no use any more
        conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
        testrun(!conn || conn->closing);
        testrun(!conn || (OV_IO_WEB_CONNECTION == conn->type));

        testrun(read_sent(peer));
        testrun(0 == strncmp((const char *)sent, "HTTP/1.", 7));
        testrun(0 == strncmp((const char *)sent + 8, " 400 ", 5));
        testrun(NULL == strstr((const char *)sent, "Sec-WebSocket-Accept"));

        if (conn)
            testrun(ov_io_close(io, socket));

        close(peer);
    }

    // versions other than 13: 426 with the version of the server

    const char *versions[] = {"12", "14", "1", "130", "13, 8", "", "x"};

    for (size_t i = 0; i < sizeof(versions) / sizeof(versions[0]); i++) {

        char request[1024] = {0};
        snprintf(request, sizeof(request),
                 REQUEST_LINE "Upgrade: websocket\r\n"
                              "Connection: Upgrade\r\n"
                              "Sec-WebSocket-Key: " UPGRADE_KEY "\r\n"
                              "Sec-WebSocket-Version: %s\r\n\r\n",
                 versions[i]);

        conn = web_connection(io, &peer);
        testrun(conn);
        int socket = conn->socket;

        process_https_io(io, socket, conn->id, (const uint8_t *)request,
                         strlen(request));

        conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
        testrun(!conn || conn->closing);
        testrun(!conn || (OV_IO_WEB_CONNECTION == conn->type));

        testrun(read_sent(peer));
        testrun(0 == strncmp((const char *)sent, "HTTP/1.1 426 ", 13));
        testrun(strstr((const char *)sent, "Sec-WebSocket-Version"));
        testrun(strstr((const char *)sent, "13\r\n"));
        testrun(NULL == strstr((const char *)sent, "Sec-WebSocket-Accept"));

        if (conn)
            testrun(ov_io_close(io, socket));

        close(peer);
    }

    testrun(2 == data.events);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_masking(void) {

    /* The frames of a client are masked: the payload is delivered without
     * the mask, a frame without mask is a failure */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, &data, (ov_io_config){0});
    testrun(io);

    int peer = -1;
    Connection *conn = websocket_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;

    static uint8_t frame[4096] = {0};

    const char *json = "{\"n\":42,\"s\":\"masked\"}";

    const uint8_t masks[][4] = {{0x00, 0x00, 0x00, 0x00},
                                {0xff, 0xff, 0xff, 0xff},
                                {0x37, 0xfa, 0x21, 0x3d},
                                {0x7b, 0x22, 0x6e, 0x22}};

    for (size_t i = 0; i < 4; i++) {

        size_t len = make_frame(frame, 0x81, masks[i], json, strlen(json));

        // (the payload on the wire is not the JSON, but for the mask of 0)
        if (i > 0)
            testrun(0 != memcmp(frame + 6, json, strlen(json)));

        data.number = 0;
        testrun(process_https_io(io, socket, conn->id, frame, len));
        testrun((int)i + 1 == data.events);
        testrun(socket == data.socket);
        testrun(42 == data.number);
        testrun(0 == strcmp("masked", data.text));
    }

    // a payload whose length has two bytes

    static char long_json[600] = {0};
    static char long_text[400] = {0};
    memset(long_text, 'x', sizeof(long_text) - 1);
    snprintf(long_json, sizeof(long_json), "{\"n\":300,\"s\":\"%s\"}", long_text);

    size_t len =
        make_frame(frame, 0x81, test_mask, long_json, strlen(long_json));
    testrun(126 == (frame[1] & 0x7f));

    testrun(process_https_io(io, socket, conn->id, frame, len));
    testrun(5 == data.events);
    testrun(300 == data.number);
    testrun(0 == strcmp(long_text, data.text));

    // nothing was sent, nothing was closed
    testrun(0 == read_sent(peer));
    testrun(0 == data.closed);
    testrun(5 == conn->messages || 0 == conn->messages);

    // without mask: closed, nothing is delivered

    len = make_frame(frame, 0x81, NULL, json, strlen(json));
    testrun(0 == (frame[1] & 0x80));

    testrun(!process_https_io(io, socket, conn->id, frame, len));
    testrun(5 == data.events);
    testrun(!has_connection(io, socket));
    testrun(1 == data.closed);
    testrun(socket == data.closed_socket);
    testrun(4 == read_sent(peer));
    testrun(0 == memcmp("\x88\x02\x03\xea", sent, 4));
    testrun(peer_closed(peer));
    close(peer);

    // the same for control frames, and fragments

    const uint8_t first_bytes[] = {0x89, 0x8a, 0x88, 0x82, 0x01};

    for (size_t i = 0; i < sizeof(first_bytes); i++) {

        conn = websocket_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;

        len = make_frame(frame, first_bytes[i], NULL, "abc", 3);
        testrun(!process_https_io(io, socket, conn->id, frame, len));
        testrun(!has_connection(io, socket));
        testrun(2 + (int)i == data.closed);

        // Close 1002 (Protocol Error) sent, never a pong for unmasked ping
        testrun(4 == read_sent(peer));
        testrun(0 == memcmp("\x88\x02\x03\xea", sent, 4));
        close(peer);
    }

    // a frame without mask behind valid ones: these are delivered

    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;

    len = text_frame(frame, 0x81, "{\"n\":1,\"s\":\"valid\"}");
    len += make_frame(frame + len, 0x81, NULL, json, strlen(json));
    len += text_frame(frame + len, 0x81, "{\"n\":3,\"s\":\"behind\"}");

    testrun(!process_https_io(io, socket, conn->id, frame, len));
    testrun(6 == data.events);
    testrun(1 == data.number);
    testrun(0 == strcmp("valid", data.text));
    testrun(!has_connection(io, socket));
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_opcodes(void) {

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, &data, (ov_io_config){0});
    testrun(io);

    int peer = -1;
    Connection *conn = websocket_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;

    // text and binary frames are delivered alike

    testrun(input_frame(io, conn, 0x81, "{\"n\":1,\"s\":\"text\"}"));
    testrun(1 == data.events);
    testrun(0 == strcmp("text", data.text));

    testrun(input_frame(io, conn, 0x82, "{\"n\":2,\"s\":\"binary\"}"));
    testrun(2 == data.events);
    testrun(2 == data.number);
    testrun(0 == strcmp("binary", data.text));

    // a binary message in fragments
    testrun(input_frame(io, conn, 0x02, "{\"n\":3,"));
    testrun(input_frame(io, conn, 0x80, "\"s\":\"parts\"}"));
    testrun(3 == data.events);
    testrun(0 == strcmp("parts", data.text));

    // a frame without payload is no message
    testrun(input_frame(io, conn, 0x81, ""));
    testrun(input_frame(io, conn, 0x82, ""));
    testrun(3 == data.events);
    testrun(has_connection(io, socket));
    testrun(0 == read_sent(peer));
    testrun(0 == data.closed);

    testrun(ov_io_close(io, socket));
    close(peer);
    testrun(1 == data.closed);

    /* Opcodes which are none of RFC 6455, and frames with a reserved bit:
     * closed, nothing is delivered */

    const uint8_t invalid[] = {0x83, 0x84, 0x85, 0x86, 0x87, 0x8b, 0x8c, 0x8d,
                               0x8e, 0x8f, 0x03, 0x07, 0xc1, 0xa1, 0x91, 0xf1};

    for (size_t i = 0; i < sizeof(invalid); i++) {

        conn = websocket_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;

        testrun(!input_frame(io, conn, invalid[i], "{\"n\":9,\"s\":\"invalid\"}"));
        testrun(!has_connection(io, socket));
        testrun(3 == data.events);
        testrun(2 + (int)i == data.closed);
        testrun(socket == data.closed_socket);
        testrun(4 == read_sent(peer));
        testrun(0 == memcmp("\x88\x02\x03\xea", sent, 4));
        close(peer);
    }

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_unauthenticated_values(void) {

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, &data, (ov_io_config){0});
    testrun(io);

    char many[1000] = {0};
    for (int i = 0; i < OV_IO_UNAUTHENTICATED_VALUES_MAX; i++)
        strcat(many, "{}");

    int peer = -1;

    // as many values in one message as there may be, in each message
    Connection *conn = websocket_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;
    testrun(input_frame(io, conn, 0x81, many));
    testrun(input_frame(io, conn, 0x81, many));
    testrun(2 * OV_IO_UNAUTHENTICATED_VALUES_MAX == data.events);
    testrun(has_connection(io, socket) && !conn->closing);

    // more: closed, the rest is not told
    strcat(many, "{}{}{}");
    input_frame(io, conn, 0x81, many);
    testrun(3 * OV_IO_UNAUTHENTICATED_VALUES_MAX == data.events);
    testrun(!has_connection(io, socket) || conn->closing);
    if (has_connection(io, socket)) testrun(ov_io_close(io, socket));
    close(peer);

    // logged in: any number
    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;
    conn->authenticated = true;
    data.events = 0;
    testrun(input_frame(io, conn, 0x81, many));
    testrun(OV_IO_UNAUTHENTICATED_VALUES_MAX + 3 == data.events);
    testrun(has_connection(io, socket) && !conn->closing);
    testrun(ov_io_close(io, socket));
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_unauthenticated_limit(void) {

    record data = {0};
    ov_event_loop *loop = NULL;

    // the default: 64 KiB, at most the limit of a message
    ov_io *io = io_open(&loop, &data, (ov_io_config){0});
    testrun(io);
    testrun(OV_IO_DEFAULT_MAX_UNAUTHENTICATED_BYTES ==
            io->config.limits.max_unauthenticated_bytes);
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    io = io_open(&loop, &data,
                 (ov_io_config){.limits.max_websocket_message_bytes = 100});
    testrun(io);
    testrun(100 == io->config.limits.max_unauthenticated_bytes);
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    io = io_open(&loop, &data,
                 (ov_io_config){.limits.max_unauthenticated_bytes = 20});
    testrun(io);
    testrun(20 == io->config.limits.max_unauthenticated_bytes);

    const char *large = "{\"n\":1,\"s\":\"more than 20\"}";
    int peer = -1;

    // not logged in: a message of more than 20 bytes closes it
    Connection *conn = websocket_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;
    testrun(input_frame(io, conn, 0x81, "{\"n\":1}"));
    testrun(1 == data.events);
    testrun(input_frame(io, conn, 0x81, large));
    testrun(refused_with_time(io, conn));
    testrun(1 == data.events);
    close(peer);

    // the same in fragments
    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;
    testrun(input_frame(io, conn, 0x01, "{\"n\":2,\"s\":"));
    testrun(input_frame(io, conn, 0x80, "\"more than 20\"}"));
    testrun(refused_with_time(io, conn));
    close(peer);

    // a JSON value over several messages
    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;
    testrun(input_frame(io, conn, 0x81, "{\"n\":3,"));
    testrun(input_frame(io, conn, 0x81, "\"s\":\"0123"));
    testrun(has_connection(io, socket));
    testrun(input_frame(io, conn, 0x81, "456789\"}"));
    testrun(refused_with_time(io, conn));
    testrun(1 == data.events);
    close(peer);

    // logged in, with a client certificate, or connected by us: the limit
    // of a message
    for (int i = 0; i < 3; i++) {

        conn = websocket_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;

        if (0 == i) conn->authenticated = true;
        if (1 == i) conn->tls.peer_verified = true;
        if (2 == i) conn->listener = -1;

        testrun(input_frame(io, conn, 0x81, large));
        testrun(has_connection(io, socket));
        testrun(2 + i == data.events);
        testrun(ov_io_close(io, socket));
        close(peer);
    }

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_fragmentation(void) {

    /* (ov_io_test.c: a message of two fragments, fragments without
     * payload, more than 1024 fragments, a message too large) */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, &data, (ov_io_config){0});
    testrun(io);

    int peer = -1;
    Connection *conn = websocket_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;

    // (1) the state of a message in fragments

    testrun(OV_WEBSOCKET_FRAGMENTATION_NONE == conn->websocket.last);
    testrun(NULL == conn->websocket.fragments);

    testrun(input_frame(io, conn, 0x01, "{\"n\":"));
    testrun(OV_WEBSOCKET_FRAGMENTATION_START == conn->websocket.last);
    testrun(conn->websocket.fragments);
    testrun(5 == conn->websocket.fragments->length);
    testrun(1 == conn->websocket.counter);

    testrun(input_frame(io, conn, 0x00, "5,"));
    testrun(OV_WEBSOCKET_FRAGMENTATION_CONTINUE == conn->websocket.last);
    testrun(7 == conn->websocket.fragments->length);
    testrun(2 == conn->websocket.counter);

    testrun(input_frame(io, conn, 0x00, ""));
    testrun(input_frame(io, conn, 0x00, "\"s\":"));
    testrun(4 == conn->websocket.counter);
    testrun(11 == conn->websocket.fragments->length);
    testrun(0 == memcmp("{\"n\":5,\"s\":", conn->websocket.fragments->start, 11));
    testrun(0 == data.events);

    testrun(input_frame(io, conn, 0x80, "\"five\"}"));
    testrun(1 == data.events);
    testrun(5 == data.number);
    testrun(0 == strcmp("five", data.text));
    testrun(OV_WEBSOCKET_FRAGMENTATION_LAST == conn->websocket.last);
    testrun(NULL == conn->websocket.fragments);
    testrun(0 == conn->websocket.counter);

    // (2) the next message, in fragments or not

    testrun(input_frame(io, conn, 0x81, "{\"n\":6,\"s\":\"whole\"}"));
    testrun(2 == data.events);
    testrun(0 == strcmp("whole", data.text));

    testrun(input_frame(io, conn, 0x01, "{\"n\":7,\"s\":"));
    testrun(input_frame(io, conn, 0x80, "\"again\"}"));
    testrun(3 == data.events);
    testrun(7 == data.number);
    testrun(0 == strcmp("again", data.text));

    testrun(input_frame(io, conn, 0x01, "{\"n\":8,\"s\":"));
    testrun(input_frame(io, conn, 0x80, "\"direct\"}"));
    testrun(4 == data.events);
    testrun(0 == strcmp("direct", data.text));

    /* (3) control frames between the fragments of a message: answered,
     * the message is not affected */

    testrun(0 == read_sent(peer));

    testrun(input_frame(io, conn, 0x01, "{\"n\":9,"));
    testrun(input_frame(io, conn, 0x89, "one"));
    testrun(5 == read_sent(peer));
    testrun(0 == memcmp("\x8a\x03one", sent, 5));
    testrun(OV_WEBSOCKET_FRAGMENTATION_START == conn->websocket.last);
    testrun(1 == conn->websocket.counter);

    testrun(input_frame(io, conn, 0x00, "\"s\":\"inter"));
    testrun(input_frame(io, conn, 0x8a, "unsolicited"));
    testrun(0 == read_sent(peer));
    testrun(input_frame(io, conn, 0x89, ""));
    testrun(2 == read_sent(peer));
    testrun(0 == memcmp("\x8a\x00", sent, 2));
    testrun(OV_WEBSOCKET_FRAGMENTATION_CONTINUE == conn->websocket.last);
    testrun(2 == conn->websocket.counter);
    testrun(4 == data.events);

    testrun(input_frame(io, conn, 0x80, "leaved\"}"));
    testrun(5 == data.events);
    testrun(9 == data.number);
    testrun(0 == strcmp("interleaved", data.text));

    // all of it in one read
    static uint8_t frames[1024] = {0};
    size_t len = text_frame(frames, 0x01, "{\"n\":10,");
    len += text_frame(frames + len, 0x89, "a");
    len += text_frame(frames + len, 0x00, "\"s\":");
    len += text_frame(frames + len, 0x8a, "b");
    len += text_frame(frames + len, 0x89, "c");
    len += text_frame(frames + len, 0x80, "\"at once\"}");
    len += text_frame(frames + len, 0x81, "{\"n\":11,\"s\":\"behind\"}");

    testrun(process_https_io(io, socket, conn->id, frames, len));
    testrun(7 == data.events);
    testrun(11 == data.number);
    testrun(0 == strcmp("behind", data.text));
    testrun(6 == read_sent(peer));
    testrun(0 == memcmp("\x8a\x01"
                        "a"
                        "\x8a\x01"
                        "c",
                        sent, 6));

    // byte by byte
    len = text_frame(frames, 0x01, "{\"n\":12,");
    len += text_frame(frames + len, 0x80, "\"s\":\"bytes\"}");

    for (size_t i = 0; i < len; i++) {

        testrun(7 == data.events);
        testrun(process_https_io(io, socket, conn->id, frames + i, 1));
    }

    testrun(8 == data.events);
    testrun(12 == data.number);
    testrun(0 == strcmp("bytes", data.text));
    testrun(NULL == conn->io_data.in.buffer);

    // a message in fragments without any payload is none
    testrun(input_frame(io, conn, 0x01, ""));
    testrun(input_frame(io, conn, 0x00, ""));
    testrun(input_frame(io, conn, 0x80, ""));
    testrun(8 == data.events);
    testrun(NULL == conn->websocket.fragments);
    testrun(has_connection(io, socket));
    testrun(0 == data.closed);

    testrun(ov_io_close(io, socket));
    close(peer);
    testrun(1 == data.closed);

    // (4) fragments which are out of order: closed, nothing is delivered

    struct {

        uint8_t first[3];
        size_t frames;

    } invalid[] = {

        // a continuation, or an end, of nothing
        {{0x00}, 1},
        {{0x80}, 1},
        {{0x81, 0x80}, 2},
        {{0x81, 0x00}, 2},
        {{0x01, 0x80, 0x80}, 3},
        {{0x01, 0x80, 0x00}, 3},

        // a new message within a message
        {{0x01, 0x01}, 2},
        {{0x01, 0x81}, 2},
        {{0x01, 0x82}, 2},
        {{0x01, 0x02}, 2},
        {{0x01, 0x00, 0x81}, 3},
        {{0x01, 0x00, 0x01}, 3},
    };

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        conn = websocket_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;

        for (size_t f = 0; f < invalid[i].frames; f++) {

            bool result =
                input_frame(io, conn, invalid[i].first[f], (0 == f) ? "{}" : " ");

            if (f + 1 < invalid[i].frames) {

                testrun(result);
                testrun(has_connection(io, socket));

            } else {

                testrun(!result);
                testrun(!has_connection(io, socket));
            }
        }

        testrun(2 + (int)i == data.closed);
        testrun(4 == read_sent(peer));
        testrun(0 == memcmp("\x88\x02\x03\xea", sent, 4));
        testrun(peer_closed(peer));
        close(peer);
    }

    // the 4 complete messages before an out-of-order continuation were
    // delivered (8 + 4 = 12), nothing of the interrupted ones
    testrun(12 == data.events);

    // (5) a message of more than the limit, with the fragment which exceeds

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    io = io_open(&loop, &data,
                 (ov_io_config){.limits.max_websocket_message_bytes = 20});
    testrun(io);
    testrun(20 == io->config.limits.max_websocket_message_bytes);

    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;

    // exactly the limit
    testrun(input_frame(io, conn, 0x01, "{\"n\":13,\"s"));
    testrun(input_frame(io, conn, 0x80, "\":\"limit\"}"));
    testrun(1 == data.events);
    testrun(13 == data.number);
    testrun(0 == strcmp("limit", data.text));

    testrun(input_frame(io, conn, 0x01, "{\"n\":14,\"s"));
    testrun(input_frame(io, conn, 0x00, "\":\"limit+"));
    testrun(19 == conn->websocket.fragments->length);
    testrun(input_frame(io, conn, 0x00, "1"));
    testrun(input_frame(io, conn, 0x00, ""));
    testrun(has_connection(io, socket));

    testrun(input_frame(io, conn, 0x80, "\"}"));
    testrun(refused_with_time(io, conn));
    testrun(1 == data.events);
    testrun(1 == data.closed);
    close(peer);

    // a first fragment of more than the limit
    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;
    testrun(input_frame(io, conn, 0x01, "{\"n\":15,\"s\":\"too large"));
    testrun(refused_with_time(io, conn));
    testrun(2 == data.closed);
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    /* 0 is no limit, for a message in fragments as for one in one frame
     * (ov_io_create sets the default for 0: only set here) */
    io = io_open(&loop, &data, (ov_io_config){0});
    testrun(io);
    io->config.limits.max_websocket_message_bytes = 0;
    data.events = 0;

    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;
    testrun(input_frame(io, conn, 0x01, "{\"n\":16,\"s\":\"no limit"));
    testrun(input_frame(io, conn, 0x80, " at all\"}"));
    testrun(has_connection(io, socket));
    testrun(1 == data.events);
    testrun(16 == data.number);
    testrun(0 == strcmp("no limit at all", data.text));
    testrun(ov_io_close(io, socket));
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_control_frames(void) {

    /* (ov_io_test.c: a pong for a ping, more than 16 pings in one read,
     * a close frame) */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, &data, (ov_io_config){0});
    testrun(io);

    int peer = -1;
    Connection *conn = websocket_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;

    static uint8_t frames[8192] = {0};

    // (1) a pong with the payload of the ping, without mask

    testrun(input_frame(io, conn, 0x89, ""));
    testrun(2 == read_sent(peer));
    testrun(0x8a == sent[0]);
    testrun(0x00 == sent[1]);

    testrun(input_frame(io, conn, 0x89, "x"));
    testrun(3 == read_sent(peer));
    testrun(0 == memcmp("\x8a\x01x", sent, 3));

    // the biggest payload of a control frame, which is no text
    uint8_t payload[125] = {0};
    for (size_t i = 0; i < sizeof(payload); i++)
        payload[i] = (uint8_t)(255 - i);

    size_t len = make_frame(frames, 0x89, test_mask, payload, sizeof(payload));
    testrun(process_https_io(io, socket, conn->id, frames, len));
    testrun(127 == read_sent(peer));
    testrun(0x8a == sent[0]);
    testrun(125 == sent[1]);
    testrun(0 == memcmp(payload, sent + 2, 125));

    // a ping is no message
    testrun(0 == data.events);
    testrun(0 == data.inputs);

    // (2) a pong is not answered

    testrun(input_frame(io, conn, 0x8a, ""));
    testrun(input_frame(io, conn, 0x8a, "x"));
    testrun(0 == read_sent(peer));
    testrun(has_connection(io, socket));

    // (3) 16 pings in one read are answered, each one, in order

    len = 0;
    for (size_t i = 0; i < IMPL_MAX_PINGS_PER_READ; i++) {

        char text[8] = {0};
        snprintf(text, sizeof(text), "p%02zu", i);
        len += text_frame(frames + len, 0x89, text);
    }

    testrun(process_https_io(io, socket, conn->id, frames, len));
    testrun(IMPL_MAX_PINGS_PER_READ * 5 == read_sent(peer));

    for (size_t i = 0; i < IMPL_MAX_PINGS_PER_READ; i++) {

        char text[8] = {0};
        snprintf(text, sizeof(text), "p%02zu", i);

        testrun(0x8a == sent[i * 5]);
        testrun(0x03 == sent[i * 5 + 1]);
        testrun(0 == memcmp(text, sent + i * 5 + 2, 3));
    }

    /* A peer which does not read gets no pong in addition to what waits for
     * it. (All of them were queued before.) */
    conn->websocket.ping_window_start_usec = 0;
    conn->websocket.ping_window_count = 0;
    const size_t waiting = conn->io_data.out.bytes;
    conn->io_data.out.bytes = IMPL_MAX_OUT_BYTES_FOR_PONG + 1;
    testrun(process_https_io(io, socket, conn->id, frames, len));
    testrun(IMPL_MAX_OUT_BYTES_FOR_PONG + 1 == conn->io_data.out.bytes);
    conn->io_data.out.bytes = waiting;
    testrun(0 == read_sent(peer));

    // and so are the ones of the next read (within the per-window budget)
    testrun(process_https_io(io, socket, conn->id, frames, len));
    testrun(IMPL_MAX_PINGS_PER_READ * 5 == read_sent(peer));
    testrun(has_connection(io, socket));

    // pongs and messages do not count
    conn->websocket.ping_window_start_usec = 0;
    conn->websocket.ping_window_count = 0;
    len = 0;
    for (size_t i = 0; i < 40; i++)
        len += text_frame(frames + len, 0x8a, "pong");
    for (size_t i = 0; i < 40; i++)
        len += text_frame(frames + len, 0x81, "{\"n\":1,\"s\":\"m\"}");
    for (size_t i = 0; i < IMPL_MAX_PINGS_PER_READ; i++)
        len += text_frame(frames + len, 0x89, "");

    testrun(process_https_io(io, socket, conn->id, frames, len));
    testrun(40 == data.events);
    testrun(IMPL_MAX_PINGS_PER_READ * 2 == read_sent(peer));
    testrun(has_connection(io, socket));
    testrun(0 == data.closed);

    // one ping more: closed with 1008, the pings before it were answered
    conn->websocket.ping_window_start_usec = 0;
    conn->websocket.ping_window_count = 0;
    len = 0;
    for (size_t i = 0; i < IMPL_MAX_PINGS_PER_READ + 1; i++)
        len += text_frame(frames + len, 0x89, "");
    len += text_frame(frames + len, 0x81, "{\"n\":2,\"s\":\"behind\"}");

    testrun(!process_https_io(io, socket, conn->id, frames, len));
    testrun(!has_connection(io, socket));
    testrun(1 == data.closed);
    testrun(40 == data.events);
    testrun(IMPL_MAX_PINGS_PER_READ * 2 + 4 == read_sent(peer));
    testrun(0 == memcmp("\x88\x02\x03\xf0",
                        sent + IMPL_MAX_PINGS_PER_READ * 2, 4));
    close(peer);

    // (4) a close frame closes, with or without a reason

    const char *reasons[] = {"", "\x03\xe8", "\x03\xe9going away"};
    const uint16_t expected_codes[] = {1000, 1000, 1001};

    for (size_t i = 0; i < 3; i++) {

        conn = websocket_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;

        testrun(!input_frame(io, conn, 0x88, reasons[i]));
        testrun(!has_connection(io, socket));
        testrun(2 + (int)i == data.closed);
        testrun(socket == data.closed_socket);
        testrun(4 == read_sent(peer));
        testrun(0x88 == sent[0]);
        testrun(0x02 == sent[1]);
        testrun((uint8_t)(expected_codes[i] >> 8) == sent[2]);
        testrun((uint8_t)(expected_codes[i] & 0xff) == sent[3]);
        testrun(peer_closed(peer));
        close(peer);
    }

    // within a message in fragments as well, which is dropped
    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;

    testrun(input_frame(io, conn, 0x01, "{\"n\":3,"));
    testrun(!input_frame(io, conn, 0x88, ""));
    testrun(!has_connection(io, socket));
    testrun(5 == data.closed);
    testrun(40 == data.events);
    close(peer);

    // what is behind the close frame is not processed
    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;

    len = text_frame(frames, 0x81, "{\"n\":4,\"s\":\"before\"}");
    len += text_frame(frames + len, 0x88, "");
    len += text_frame(frames + len, 0x81, "{\"n\":5,\"s\":\"behind\"}");
    len += text_frame(frames + len, 0x89, "ping");

    testrun(!process_https_io(io, socket, conn->id, frames, len));
    testrun(41 == data.events);
    testrun(4 == data.number);
    testrun(0 == strcmp("before", data.text));
    testrun(6 == data.closed);
    /* Only the 4-byte Close-Echo (1000) is sent; trailing PING is ignored. */
    testrun(4 == read_sent(peer));
    testrun(0x88 == sent[0]);
    testrun(0x02 == sent[1]);
    testrun(0x03 == sent[2]);
    testrun(0xe8 == sent[3]);
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(6 == data.closed);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_callbacks(void) {

    /* What the callbacks of an URI get. (ov_io_test.c: JSON, what is no
     * JSON, a callback which closes the connection, the callback for the
     * input as it is) */

    record data = {0};
    record other = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, &data, (ov_io_config){0});
    testrun(io);

    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN, "/other", &other,
                                          other_event));
    testrun(ov_io_set_websocket_close(io, TEST_DOMAIN, "/other", &other,
                                      record_close));

    // (1) the callbacks of the URI of the connection, with its socket

    int peer = -1;
    int other_peer = -1;

    Connection *conn = websocket_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;

    Connection *other_conn = websocket_connection(io, &other_peer);
    testrun(other_conn);
    snprintf(other_conn->uri, sizeof(other_conn->uri), "/other");
    int other_socket = other_conn->socket;

    testrun(input_frame(io, conn, 0x81, "{\"n\":1,\"s\":\"mine\"}"));
    testrun(1 == data.events);
    testrun(socket == data.socket);
    testrun(0 == other.events);

    testrun(input_frame(io, other_conn, 0x81, "{\"n\":2,\"s\":\"other\"}"));
    testrun(1 == data.events);
    testrun(100 == other.events);
    testrun(other_socket == other.socket);

    // one message for each JSON value, also when a frame has several
    testrun(input_frame(io, conn, 0x81,
                        "{\"n\":3,\"s\":\"a\"}{\"n\":4,\"s\":\"b\"}"));
    testrun(3 == data.events);
    testrun(4 == data.number);
    testrun(0 == strcmp("b", data.text));

    // and when a value is spread over messages
    testrun(input_frame(io, conn, 0x81, "{\"n\":5,\"s\":"));
    testrun(3 == data.events);
    testrun(input_frame(io, conn, 0x81, "\"spread\"}"));
    testrun(4 == data.events);
    testrun(5 == data.number);
    testrun(0 == strcmp("spread", data.text));

    // UTF-8, as it is
    testrun(input_frame(io, conn, 0x81,
                        "{\"n\":6,\"s\":\"gr\xc3\xbc\xc3\x9f"
                        "e\"}"));
    testrun(5 == data.events);
    testrun(0 == strcmp("gr\xc3\xbc\xc3\x9f"
                        "e",
                        data.text));

    // (2) each connection is closed with the callback of its URI

    testrun(ov_io_close(io, other_socket));
    testrun(1 == other.closed);
    testrun(other_socket == other.closed_socket);
    testrun(0 == data.closed);
    close(other_peer);

    // (3) the callback closes the connection: the rest of the input is dropped

    static uint8_t frames[1024] = {0};
    size_t len = text_frame(frames, 0x81, "{\"n\":7,\"s\":\"closing\"}");
    len += text_frame(frames + len, 0x81, "{\"n\":8,\"s\":\"dropped\"}");
    len += text_frame(frames + len, 0x89, "ping");

    data.close_connection = true;
    process_https_io(io, socket, conn->id, frames, len);
    data.close_connection = false;

    testrun(6 == data.events);
    testrun(7 == data.number);
    testrun(!has_connection(io, socket));
    testrun(1 == data.closed);
    testrun(socket == data.closed_socket);
    testrun(0 == read_sent(peer));
    close(peer);

    // (4) the input as it is, instead of JSON

    testrun(ov_io_set_websocket_input(io, TEST_DOMAIN, TEST_URI, &data,
                                      record_input));

    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;
    uint64_t messages = conn->messages;

    testrun(input_frame(io, conn, 0x81, "not JSON at all"));
    testrun(1 == data.inputs);
    testrun(socket == data.socket);
    testrun(15 == data.input_size);
    testrun(0 == memcmp("not JSON at all", data.input, 15));
    testrun(messages + 1 == conn->messages);

    // bytes, with zeros
    const uint8_t bytes[] = {0x00, 0xff, 0x00, 0x7b, 0x80, 0x00};
    len = make_frame(frames, 0x82, test_mask, bytes, sizeof(bytes));
    testrun(process_https_io(io, socket, conn->id, frames, len));
    testrun(2 == data.inputs);
    testrun(sizeof(bytes) == data.input_size);
    testrun(0 == memcmp(bytes, data.input, sizeof(bytes)));

    // one call for a message in fragments, with all of it
    testrun(input_frame(io, conn, 0x01, "frag"));
    testrun(input_frame(io, conn, 0x89, "ping"));
    testrun(input_frame(io, conn, 0x00, "men"));
    testrun(2 == data.inputs);
    testrun(input_frame(io, conn, 0x80, "ted"));
    testrun(3 == data.inputs);
    testrun(10 == data.input_size);
    testrun(0 == memcmp("fragmented", data.input, 10));
    testrun(messages + 3 == conn->messages);

    // none for a message without payload, and for control frames
    testrun(input_frame(io, conn, 0x81, ""));
    testrun(input_frame(io, conn, 0x01, ""));
    testrun(input_frame(io, conn, 0x80, ""));
    testrun(input_frame(io, conn, 0x8a, "pong"));
    testrun(3 == data.inputs);
    testrun(messages + 3 == conn->messages);

    // the JSON callback is not called
    testrun(input_frame(io, conn, 0x81, "{\"n\":9,\"s\":\"raw\"}"));
    testrun(4 == data.inputs);
    testrun(6 == data.events);
    testrun(0 == memcmp("{\"n\":9,\"s\":\"raw\"}", data.input, 17));

    // the callback refuses the input: closed
    data.input_result = false;
    testrun(!input_frame(io, conn, 0x81, "refused"));
    testrun(5 == data.inputs);
    testrun(0 == memcmp("refused", data.input, 7));
    testrun(!has_connection(io, socket));
    testrun(2 == data.closed);
    close(peer);
    data.input_result = true;

    // unset: JSON again
    testrun(ov_io_set_websocket_input(io, TEST_DOMAIN, TEST_URI, &data, NULL));

    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;

    testrun(input_frame(io, conn, 0x81, "{\"n\":10,\"s\":\"json\"}"));
    testrun(5 == data.inputs);
    testrun(7 == data.events);
    testrun(10 == data.number);

    // (5) no callbacks at the URI any more: the events are disabled

    testrun(ov_io_disable_websocket_events(io, &data));
    testrun(input_frame(io, conn, 0x81, "{\"n\":11,\"s\":\"nobody\"}") ||
            !has_connection(io, socket));
    testrun(7 == data.events);
    testrun(5 == data.inputs);

    if (has_connection(io, socket))
        testrun(ov_io_close(io, socket));

    // nobody is told about the close
    testrun(2 == data.closed);
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_process_https_io(void) {

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, &data, (ov_io_config){0});
    testrun(io);

    static uint8_t frame[1024] = {0};
    size_t len = text_frame(frame, 0x81, "{\"n\":1,\"s\":\"io\"}");

    int peer = -1;
    Connection *conn = websocket_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;
    uint64_t id = conn->id;

    // (1) not the connection: nothing is done, nothing is closed

    testrun(!process_https_io(NULL, socket, id, frame, len));
    testrun(!process_https_io(io, socket, id + 1, frame, len));
    testrun(!process_https_io(io, socket + 1000, id, frame, len));
    testrun(!process_https_io(io, -1, id, frame, len));
    testrun(has_connection(io, socket));
    testrun(0 == data.events);
    testrun(0 == data.closed);
    testrun(NULL == conn->io_data.in.buffer);

    // (2) input is activity of the connection

    conn->last_update_usec = 1;
    testrun(process_https_io(io, socket, id, frame, len));
    testrun(1 == data.events);
    testrun(conn->last_update_usec > 1);

    // also when it is no complete frame
    conn->last_update_usec = 1;
    testrun(process_https_io(io, socket, id, frame, 3));
    testrun(conn->last_update_usec > 1);
    testrun(1 == data.events);
    testrun(conn->io_data.in.buffer);
    testrun(3 == conn->io_data.in.buffer->length);

    testrun(process_https_io(io, socket, id, frame + 3, len - 3));
    testrun(2 == data.events);
    testrun(NULL == conn->io_data.in.buffer);

    // (3) no input: closed

    testrun(!process_https_io(io, socket, id, NULL, len));
    testrun(!has_connection(io, socket));
    testrun(1 == data.closed);
    close(peer);

    // (4) a connection which is neither HTTPS nor websocket: closed

    const ConnectionType types[] = {OV_IO_CONNECTION, OV_IO_CLIENT_CONNECTION,
                                    OV_IO_LISTENER};

    for (size_t i = 0; i < 3; i++) {

        conn = websocket_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;
        conn->type = types[i];

        testrun(!process_https_io(io, socket, conn->id, frame, len));
        testrun(!has_connection(io, socket));
        testrun(2 == data.events);
        close(peer);
    }

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    // (5) input which waits for its end is limited

    io = io_open(&loop, &data, (ov_io_config){.limits.max_recv_buffer_bytes = 100});
    testrun(io);

    static uint8_t large[70000] = {0};
    memset(large, 'a', sizeof(large));

    // a frame of 102 wire bytes (2 header + 4 mask + 96 payload <= 100 max
    // payload), of which 100 arrive in two pieces
    large[0] = 0x81;
    large[1] = 0x80 | 96;

    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;

    testrun(process_https_io(io, socket, conn->id, large, 60));
    testrun(process_https_io(io, socket, conn->id, large + 60, 40));
    testrun(has_connection(io, socket));
    testrun(100 == conn->io_data.in.buffer->length);

    // one byte more
    testrun(process_https_io(io, socket, conn->id, large + 100, 1));
    testrun(refused_with_time(io, conn));
    testrun(1 == data.closed);
    close(peer);

    // more than the limit at once
    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;

    testrun(process_https_io(io, socket, conn->id, large, 101));
    testrun(refused_with_time(io, conn));
    testrun(2 == data.closed);
    close(peer);

    // the limit is one for requests as well
    conn = web_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;

    // (answered, then closed)
    char answer[100] = {0};
    memset(large, 'a', 8);
    testrun(process_https_io(io, socket, conn->id, large, 101));
    testrun(conn->closing);
    testrun(0 < recv(peer, answer, sizeof(answer) - 1, 0));
    testrun(0 == strncmp(answer, "HTTP/1.1 431 ", 13));
    testrun(ov_io_close(io, socket));
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    /* (6) requests to the file server are limited to 64k, whatever the
     * limit for the messages of a websocket is */

    io = io_open(&loop, &data, (ov_io_config){0});
    testrun(io);
    testrun(io->config.limits.max_recv_buffer_bytes >
            IMPL_MAX_REQUEST_BYTES_FILES);

    conn = web_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;

    memcpy(large, "GET /", 5);

    testrun(process_https_io(io, socket, conn->id, large,
                             IMPL_MAX_REQUEST_BYTES_FILES + 1));
    testrun(conn->closing);
    testrun(0 < recv(peer, answer, sizeof(answer) - 1, 0));
    testrun(0 == strncmp(answer, "HTTP/1.1 431 ", 13));
    testrun(ov_io_close(io, socket));
    close(peer);

    // a body which is too large
    conn = web_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;

    const char *post = "POST / HTTP/1.1\r\nHost: a\r\n"
                       "Content-Length: 100000\r\n\r\n";
    memset(large, 'a', sizeof(large));
    memcpy(large, post, strlen(post));

    for (size_t i = 0; i < 5; i++)
        testrun(process_https_io(io, socket, conn->id,
                                 large + ((0 == i) ? 0 : 16000), 16000));

    testrun(conn->closing);
    testrun(0 < recv(peer, answer, sizeof(answer) - 1, 0));
    testrun(0 == strncmp(answer, "HTTP/1.1 413 ", 13));
    testrun(ov_io_close(io, socket));
    close(peer);

    memset(large, 0, sizeof(large));
    memcpy(large, "GET /", 5);

    // in parts
    conn = web_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;

    bool open = true;
    size_t given = 0;

    while (open && (given < sizeof(large))) {

        open = process_https_io(io, socket, conn->id, large + given, 1000) &&
               !conn->closing;
        given += 1000;
    }

    testrun(!open);
    testrun(given <= IMPL_MAX_REQUEST_BYTES_FILES + 1000);
    if (has_connection(io, socket))
        testrun(ov_io_close(io, socket));
    close(peer);

    // not logged in: a frame larger than a message of it is refused at once
    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;
    testrun(!conn->authenticated);

    large[0] = 0x81;
    large[1] = 0x80 | 127;
    memset(large + 2, 0, 8);
    large[7] = 0x01;
    large[8] = 0x86;
    large[9] = 0xa0;

    process_https_io(io, socket, conn->id, large, 14);
    testrun(!has_connection(io, socket) || conn->closing);
    if (has_connection(io, socket))
        testrun(ov_io_close(io, socket));
    close(peer);

    // not the input of a websocket (logged in)
    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;
    conn->authenticated = true;

    large[0] = 0x81;
    large[1] = 0x80 | 127;
    memset(large + 2, 0, 8);
    large[7] = 0x01;
    large[8] = 0x86;
    large[9] = 0xa0;

    testrun(process_https_io(io, socket, conn->id, large,
                             IMPL_MAX_REQUEST_BYTES_FILES + 1));
    testrun(has_connection(io, socket));
    testrun(IMPL_MAX_REQUEST_BYTES_FILES + 1 == conn->io_data.in.buffer->length);

    testrun(ov_io_close(io, socket));
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_websocket_events_registration(void) {

    /* (ov_io_test.c: the events of one userdata are disabled, the ones of
     * another one are not) */

    record data = {0};
    record other = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, &data, (ov_io_config){0});
    testrun(io);
    testrun(add_domain(io, "second.test"));

    // (1) ov_io_enable_websocket_events

    testrun(!ov_io_enable_websocket_events(NULL, TEST_DOMAIN, "/a", &data,
                                           record_event));
    testrun(!ov_io_enable_websocket_events(io, NULL, "/a", &data,
                                           record_event));
    testrun(!ov_io_enable_websocket_events(io, TEST_DOMAIN, NULL, &data,
                                           record_event));
    testrun(!ov_io_enable_websocket_events(io, TEST_DOMAIN, "/a", NULL,
                                           record_event));
    testrun(!ov_io_enable_websocket_events(io, TEST_DOMAIN, "/a", &data, NULL));
    testrun(!ov_io_enable_websocket_events(io, "unknown.test", "/a", &data,
                                           record_event));

    ov_domain *domain = ov_io_get_domain(io, TEST_DOMAIN);
    testrun(domain);
    testrun(domain->event_handler.uri);
    testrun(1 == ov_dict_count(domain->event_handler.uri));
    testrun(NULL == ov_dict_get(domain->event_handler.uri, "/a"));

    Callback *cb = ov_dict_get(domain->event_handler.uri, TEST_URI);
    testrun(cb);
    testrun(&data == cb->userdata);
    testrun(record_event == cb->callback);
    testrun(record_close == cb->close);
    testrun(NULL == cb->input);

    // the name of the domain in any case
    testrun(ov_io_enable_websocket_events(io, "OPENVOCS.Test", "/a", &data,
                                          record_event));
    testrun(2 == ov_dict_count(domain->event_handler.uri));

    cb = ov_dict_get(domain->event_handler.uri, "/a");
    testrun(cb);
    testrun(&data == cb->userdata);
    testrun(record_event == cb->callback);
    testrun(NULL == cb->close);
    testrun(NULL == cb->input);

    // the dict of a domain is created with its first URI
    ov_domain *second = ov_io_get_domain(io, "second.test");
    testrun(second);
    testrun(NULL == second->event_handler.uri);
    testrun(ov_io_enable_websocket_events(io, "second.test", "/a", &other,
                                          other_event));
    testrun(second->event_handler.uri);
    testrun(1 == ov_dict_count(second->event_handler.uri));

    // an URI which is enabled again is the one of the new callback
    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN, "/a", &other,
                                          other_event));
    testrun(2 == ov_dict_count(domain->event_handler.uri));

    cb = ov_dict_get(domain->event_handler.uri, "/a");
    testrun(cb);
    testrun(&other == cb->userdata);
    testrun(other_event == cb->callback);
    testrun(NULL == cb->close);

    // (2) ov_io_set_websocket_close

    testrun(!ov_io_set_websocket_close(NULL, TEST_DOMAIN, "/a", &other,
                                       record_close));
    testrun(!ov_io_set_websocket_close(io, NULL, "/a", &other, record_close));
    testrun(!ov_io_set_websocket_close(io, TEST_DOMAIN, NULL, &other,
                                       record_close));
    testrun(!ov_io_set_websocket_close(io, TEST_DOMAIN, "/a", NULL,
                                       record_close));
    testrun(!ov_io_set_websocket_close(io, "unknown.test", "/a", &other,
                                       record_close));
    testrun(!ov_io_set_websocket_close(io, TEST_DOMAIN, "/unknown", &other,
                                       record_close));

    // not by somebody else
    testrun(!ov_io_set_websocket_close(io, TEST_DOMAIN, "/a", &data,
                                       record_close));
    testrun(NULL == cb->close);

    testrun(ov_io_set_websocket_close(io, TEST_DOMAIN, "/a", &other,
                                      record_close));
    testrun(record_close == cb->close);
    testrun(other_event == cb->callback);

    testrun(ov_io_set_websocket_close(io, TEST_DOMAIN, "/a", &other, NULL));
    testrun(NULL == cb->close);

    // (3) ov_io_set_websocket_input

    testrun(!ov_io_set_websocket_input(NULL, TEST_DOMAIN, "/a", &other,
                                       record_input));
    testrun(!ov_io_set_websocket_input(io, NULL, "/a", &other, record_input));
    testrun(!ov_io_set_websocket_input(io, TEST_DOMAIN, NULL, &other,
                                       record_input));
    testrun(!ov_io_set_websocket_input(io, TEST_DOMAIN, "/a", NULL,
                                       record_input));
    testrun(!ov_io_set_websocket_input(io, "unknown.test", "/a", &other,
                                       record_input));
    testrun(!ov_io_set_websocket_input(io, TEST_DOMAIN, "/unknown", &other,
                                       record_input));
    testrun(!ov_io_set_websocket_input(io, TEST_DOMAIN, "/a", &data,
                                       record_input));
    testrun(NULL == cb->input);

    testrun(ov_io_set_websocket_input(io, TEST_DOMAIN, "/a", &other,
                                      record_input));
    testrun(record_input == cb->input);
    testrun(other_event == cb->callback);
    testrun(NULL == cb->close);

    testrun(ov_io_set_websocket_input(io, TEST_DOMAIN, "/a", &other, NULL));
    testrun(NULL == cb->input);

    // a domain without events
    testrun(add_domain(io, "third.test"));
    testrun(!ov_io_set_websocket_close(io, "third.test", "/a", &other,
                                       record_close));
    testrun(!ov_io_set_websocket_input(io, "third.test", "/a", &other,
                                       record_input));

    // (4) ov_io_disable_websocket_events

    domain = ov_io_get_domain(io, TEST_DOMAIN);
    second = ov_io_get_domain(io, "second.test");
    testrun(domain && second);

    testrun(!ov_io_disable_websocket_events(NULL, &other));
    testrun(!ov_io_disable_websocket_events(io, NULL));
    testrun(2 == ov_dict_count(domain->event_handler.uri));

    // of nobody
    int nobody = 0;
    testrun(ov_io_disable_websocket_events(io, &nobody));
    testrun(2 == ov_dict_count(domain->event_handler.uri));
    testrun(1 == ov_dict_count(second->event_handler.uri));

    // each URI of the userdata, at each domain
    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN, "/b", &other,
                                          other_event));
    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN, "/c", &other,
                                          other_event));
    testrun(4 == ov_dict_count(domain->event_handler.uri));

    testrun(ov_io_disable_websocket_events(io, &other));
    testrun(1 == ov_dict_count(domain->event_handler.uri));
    testrun(0 == ov_dict_count(second->event_handler.uri));
    testrun(NULL == ov_dict_get(domain->event_handler.uri, "/a"));

    cb = ov_dict_get(domain->event_handler.uri, TEST_URI);
    testrun(cb);
    testrun(&data == cb->userdata);

    // again: nothing to disable
    testrun(ov_io_disable_websocket_events(io, &other));
    testrun(1 == ov_dict_count(domain->event_handler.uri));

    // (5) enabled again by its owner: close and input stay
    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN, "/k", &other,
                                          record_event));
    testrun(ov_io_set_websocket_close(io, TEST_DOMAIN, "/k", &other,
                                      record_close));
    testrun(ov_io_set_websocket_input(io, TEST_DOMAIN, "/k", &other,
                                      record_input));
    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN, "/k", &other,
                                          other_event));
    cb = ov_dict_get(domain->event_handler.uri, "/k");
    testrun(cb);
    testrun(&other == cb->userdata);
    testrun(other_event == cb->callback);
    testrun(record_close == cb->close);
    testrun(record_input == cb->input);

    // by another one: its own, without the ones of the former owner
    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN, "/k", &data,
                                          record_event));
    cb = ov_dict_get(domain->event_handler.uri, "/k");
    testrun(cb);
    testrun(&data == cb->userdata);
    testrun(record_event == cb->callback);
    testrun(NULL == cb->close);
    testrun(NULL == cb->input);
    testrun(2 == ov_dict_count(domain->event_handler.uri));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The descriptors of /dev/null which are not handed on to a process: the
 * one kept in reserve (see ov_event_loop_reserve_spare_fd) */
static size_t count_spare_fds(void) {

    struct stat null = {0};
    size_t count = 0;

    if (0 != stat("/dev/null", &null))
        return 0;

    for (int fd = 0; fd < 1024; fd++) {

        struct stat st = {0};
        int flags = fcntl(fd, F_GETFD);

        if ((-1 != flags) && (flags & FD_CLOEXEC) && (0 == fstat(fd, &st)) &&
            S_ISCHR(st.st_mode) && (st.st_rdev == null.st_rdev))
            count++;
    }

    return count;
}

/*----------------------------------------------------------------------------*/

int check_https_listener_reserves_descriptor(void) {

    /* Without a descriptor left a connection is accepted with the one in
     * reserve, and closed. Without one in reserve it stays in the queue of
     * the listener (Linux), which is readable all the time.
     *
     * (the first listener of this process) */

    record data = {0};
    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop, &data, (ov_io_config){0});
    testrun(io);

    testrun(0 == count_spare_fds());

    ov_io_https_config config = {
        .socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"}),
        .callbacks.userdata = &data};

    testrun(-1 != ov_io_open_https(io, config));
    testrun(1 == count_spare_fds());

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_io_open_https(void) {

    /* (ov_io_test.c and ov_io_tls_test.c: connections of the listener) */

    record data = {0};
    ov_event_loop *loop = NULL;

    // an io without domains serves nothing

    loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_io_https_config config = {
        .socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"}),
        .callbacks.userdata = &data,
        .allow_missing_origin = false};

    testrun(-1 == ov_io_open_https(NULL, config));
    testrun(-1 == ov_io_open_https(io, config));
    testrun(0 == ov_dict_count(io->connections));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    io = io_open(&loop, &data, (ov_io_config){0});
    testrun(io);

    // no host
    ov_io_https_config no_host = config;
    no_host.socket.host[0] = 0;
    testrun(-1 == ov_io_open_https(io, no_host));

    // a host which is none of this one
    ov_io_https_config no_address = config;
    snprintf(no_address.socket.host, sizeof(no_address.socket.host),
             "192.0.2.1");
    testrun(-1 == ov_io_open_https(io, no_address));
    testrun(0 == ov_dict_count(io->connections));

    int listener = ov_io_open_https(io, config);
    testrun(-1 != listener);
    testrun(1 == ov_dict_count(io->connections));

    Connection *conn = ov_dict_get(io->connections, (void *)(intptr_t)listener);
    testrun(conn);
    testrun(OV_IO_LISTENER == conn->type);
    testrun(conn->established);
    testrun(accept_https == conn->io_data.callback);
    testrun(conn->io_data.registered);
    testrun(NULL == conn->tls.ctx);
    testrun(NULL == conn->tls.ssl);

    // TLS, whatever the type of the config is
    testrun(TLS == conn->https.socket.type);
    testrun(config.socket.port == conn->https.socket.port);
    testrun(&data == conn->https.callbacks.userdata);
    testrun(!conn->https.allow_missing_origin);

    // listening (SO_ACCEPTCONN is not supported on macOS/BSD -> ENOPROTOOPT)
    int listening = 0;
    socklen_t size = sizeof(listening);
    if (0 == getsockopt(listener, SOL_SOCKET, SO_ACCEPTCONN, &listening,
                        &size)) {
        testrun(0 != listening);
    } else {
        testrun(ENOPROTOOPT == errno);
        struct sockaddr_storage sa = {0};
        socklen_t salen = sizeof(sa);
        testrun(0 == getsockname(listener, (struct sockaddr *)&sa, &salen));
        testrun(AF_INET == sa.ss_family);
        testrun(htons(config.socket.port) ==
                ((struct sockaddr_in *)&sa)->sin_port);
    }

    // the port is in use
    testrun(-1 == ov_io_open_https(io, config));
    testrun(1 == ov_dict_count(io->connections));

    testrun(ov_io_close(io, listener));
    testrun(0 == ov_dict_count(io->connections));
    testrun(-1 == fcntl(listener, F_GETFD));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_close_codes_and_utf8(void) {

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, &data, (ov_io_config){0});
    testrun(io);

    int peer = -1;
    Connection *conn = NULL;
    int socket = -1;
    int closed = 0;

    static uint8_t frames[8192] = {0};
    size_t len = 0;

    /* (1) the code of a close frame is answered with the same code, if it
     * is one a peer MAY send (RFC 6455 7.4), with 1002 otherwise, and with
     * 1007 if the reason is no UTF-8 */

    struct {

        const char *payload;
        size_t size;
        uint16_t answer;

    } closes[] = {
        // one byte is no code
        {"\x03", 1, 1002},
        // 999
        {"\x03\xe7", 2, 1002},
        // 1000 .. 1003
        {"\x03\xe8", 2, 1000},
        {"\x03\xe9", 2, 1001},
        {"\x03\xea", 2, 1002},
        {"\x03\xeb", 2, 1003},
        // 1004 .. 1006 are reserved
        {"\x03\xec", 2, 1002},
        {"\x03\xed", 2, 1002},
        {"\x03\xee", 2, 1002},
        // 1007 .. 1014 (1012 .. 1014: IANA registry of RFC 6455)
        {"\x03\xef", 2, 1007},
        {"\x03\xf0", 2, 1008},
        {"\x03\xf3", 2, 1011},
        {"\x03\xf4", 2, 1012},
        {"\x03\xf5", 2, 1013},
        {"\x03\xf6", 2, 1014},
        // 1015 (never sent), 1016, 2999
        {"\x03\xf7", 2, 1002},
        {"\x03\xf8", 2, 1002},
        {"\x0b\xb7", 2, 1002},
        // 3000 .. 4999
        {"\x0b\xb8", 2, 3000},
        {"\x13\x87", 2, 4999},
        // 5000, 0, 65535
        {"\x13\x88", 2, 1002},
        {"\x00\x00", 2, 1002},
        {"\xff\xff", 2, 1002},
        // with a reason
        {"\x03\xe8" "bye", 5, 1000},
        {"\x0f\xa0" "gr\xc3\xbc\xc3\x9f" "e", 9, 4000},
        // which is no UTF-8
        {"\x03\xe8" "\xff\xfe", 4, 1007},
        {"\x03\xe9" "gr\xc3", 5, 1007},
        // the code is checked first
        {"\x03\xec" "\xff\xfe", 4, 1002},
    };

    for (size_t i = 0; i < sizeof(closes) / sizeof(closes[0]); i++) {

        conn = websocket_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;

        len = make_frame(frames, 0x88, test_mask, closes[i].payload,
                         closes[i].size);

        testrun(!process_https_io(io, socket, conn->id, frames, len));
        testrun(!has_connection(io, socket));
        testrun(++closed == data.closed);
        testrun(socket == data.closed_socket);

        // the code only, never the reason of the peer
        testrun(4 == read_sent(peer));
        testrun(0x88 == sent[0]);
        testrun(0x02 == sent[1]);
        testrun(closes[i].answer == (((uint16_t)sent[2] << 8) | sent[3]));
        testrun(peer_closed(peer));
        close(peer);
    }

    /* (2) a close frame while output is waiting for a peer which does not
     * read: the output and the answer are sent, then it is closed */

    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;

    const size_t total = 1024 * 1024;
    uint8_t *message = calloc(1, total);
    testrun(message);
    memset(message, 'm', total);

    testrun(io_send(io, conn,
                    (ov_memory_pointer){.start = message, .length = total}));
    testrun(out_pending(conn));

    len = text_frame(frames, 0x88, "\x03\xe9");
    len += text_frame(frames + len, 0x81, "{\"n\":1,\"s\":\"behind\"}");

    // no failure: the connection is not to be closed now
    testrun(process_https_io(io, socket, conn->id, frames, len));
    testrun(has_connection(io, socket));
    testrun(conn->closing);
    testrun(conn->close_after_flush);
    testrun(closed == data.closed);
    testrun(0 == data.events);

    // nothing is taken from the peer any more
    testrun(input_frame(io, conn, 0x81, "{\"n\":2,\"s\":\"late\"}"));
    testrun(input_frame(io, conn, 0x89, "ping"));
    testrun(0 == data.events);
    testrun(has_connection(io, socket));

    size_t got = 0;
    uint8_t last[4] = {0};

    for (size_t i = 0; i < 100000; i++) {

        uint8_t in[4096] = {0};
        ssize_t bytes = recv(peer, in, sizeof(in), MSG_DONTWAIT);

        if (bytes > 0) {

            for (ssize_t k = 0; k < bytes; k++) {
                last[0] = last[1];
                last[1] = last[2];
                last[2] = last[3];
                last[3] = in[k];
            }

            got += (size_t)bytes;
            continue;
        }

        if (0 == bytes)
            break;

        if (!has_connection(io, socket))
            continue;

        testrun(io_stream(socket, OV_EVENT_IO_OUT, io));
    }

    // all of the output, the close frame behind it, and nothing else
    testrun(total + 4 == got);
    testrun(0 == memcmp("\x88\x02\x03\xe9", last, 4));
    testrun(!has_connection(io, socket));
    testrun(++closed == data.closed);
    testrun(0 == data.events);
    close(peer);

    /* (3) text MUST be UTF-8, in one frame or in fragments */

    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;

    // a character of two bytes, one in each fragment
    testrun(input_frame(io, conn, 0x01, "{\"n\":3,\"s\":\"\xc3"));
    testrun(0 == data.events);
    testrun(input_frame(io, conn, 0x80, "\xa4\"}"));
    testrun(1 == data.events);
    testrun(3 == data.number);
    testrun(0 == strcmp("\xc3\xa4", data.text));

    // a message of fragments without content is none
    testrun(input_frame(io, conn, 0x01, ""));
    testrun(input_frame(io, conn, 0x00, ""));
    testrun(input_frame(io, conn, 0x80, ""));
    testrun(1 == data.events);
    testrun(has_connection(io, socket));
    testrun(NULL == conn->websocket.fragments);
    testrun(0 == conn->websocket.counter);

    // and the next message is processed
    testrun(input_frame(io, conn, 0x81, "{\"n\":4,\"s\":\"next\"}"));
    testrun(2 == data.events);
    testrun(4 == data.number);

    // the half of a character at the end of a frame -> Close 1007
    testrun(!input_frame(io, conn, 0x81, "{\"n\":5,\"s\":\"\xc3"));
    testrun(!has_connection(io, socket));
    testrun(++closed == data.closed);
    testrun(2 == data.events);
    testrun(4 == read_sent(peer));
    testrun(0 == memcmp("\x88\x02\x03\xef", sent, 4));
    close(peer);

    const char *invalid[][2] = {
        {"{\"n\":6,\"s\":\"\xff", "\"}"},
        {"{\"n\":6,\"s\":\"\xc3", "\"}"},
        {"{\"n\":6,\"s\":\"", "\xa4\"}"},
        {"{\"n\":6,\"s\":\"\xed\xa0", "\x80\"}"}, // a surrogate
    };

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        conn = websocket_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;

        testrun(input_frame(io, conn, 0x01, invalid[i][0]));
        testrun(has_connection(io, socket));
        testrun(!input_frame(io, conn, 0x80, invalid[i][1]));
        testrun(!has_connection(io, socket));
        testrun(++closed == data.closed);
        testrun(2 == data.events);
        close(peer);
    }

    /* (4) a message of more fragments than are gathered */

    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;

    testrun(input_frame(io, conn, 0x01, "{\"n\":7,\"s\":\""));

    for (size_t i = 1; i < IMPL_MAX_WEBSOCKET_FRAGMENTS; i++) {
        testrun(input_frame(io, conn, 0x00, "a"));
        testrun(i + 1 == conn->websocket.counter);
    }

    testrun(has_connection(io, socket));
    testrun(conn->websocket.fragments);
    testrun(12 + IMPL_MAX_WEBSOCKET_FRAGMENTS - 1 ==
            conn->websocket.fragments->length);

    testrun(input_frame(io, conn, 0x80, "\"}"));
    testrun(refused_with_time(io, conn));
    testrun(++closed == data.closed);
    testrun(2 == data.events);
    close(peer);

    // one less is a message
    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;

    testrun(input_frame(io, conn, 0x01, "{\"n\":8,\"s\":\""));

    for (size_t i = 2; i < IMPL_MAX_WEBSOCKET_FRAGMENTS; i++)
        testrun(input_frame(io, conn, 0x00, ""));

    testrun(input_frame(io, conn, 0x80, "last\"}"));
    testrun(has_connection(io, socket));
    testrun(3 == data.events);
    testrun(8 == data.number);
    testrun(0 == strcmp("last", data.text));

    /* (5) frames to a connection which takes no output */

    static uint8_t large[3500] = {0};
    memset(large, 'x', sizeof(large));

    conn->closing = true;
    testrun(!send_websocket_frames(
        io, conn, (ov_memory_pointer){.start = large, .length = 10}));
    testrun(!send_websocket_frames(
        io, conn, (ov_memory_pointer){.start = large, .length = 3500}));
    testrun(0 == read_sent(peer));
    conn->closing = false;

    testrun(send_websocket_frames(
        io, conn, (ov_memory_pointer){.start = large, .length = 3500}));
    testrun(3500 + 4 * 4 == read_sent(peer));

    testrun(ov_io_close(io, socket));
    testrun(++closed == data.closed);
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    /* (6) the peer does not read: a message is refused once more than the
     * limit is waiting, and the connection is to be closed. The frames of one
     * message are one send, whatever its size. */

    io = io_open(&loop, &data,
                 (ov_io_config){.limits.max_send_queue_bytes = 4096});
    testrun(io);

    conn = websocket_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;

    testrun(send_websocket_frames(
        io, conn, (ov_memory_pointer){.start = message, .length = total}));
    testrun(!conn->closing);
    const size_t waiting = conn->io_data.out.bytes;
    testrun(4096 < waiting);

    testrun(!send_websocket_frames(
        io, conn, (ov_memory_pointer){.start = message, .length = 1}));
    testrun(has_connection(io, socket));
    testrun(conn->closing);
    testrun(!conn->close_after_flush);
    testrun(conn->io_data.out.bytes <= waiting);

    // the first frame is the start of a text message in fragments
    testrun(read_sent(peer) >= 1004);
    testrun(0x01 == sent[0]);
    testrun(126 == sent[1]);
    testrun(0x03 == sent[2]);
    testrun(0xe8 == sent[3]);
    testrun('m' == sent[4]);
    testrun(0x00 == sent[1004]);

    testrun(ov_io_close(io, socket));
    close(peer);

    message = ov_data_pointer_free(message);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

int check_debug_and_frames_without_parser(void) {

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, &data, (ov_io_config){0});
    testrun(io);

    /* (1) with the debug log of websockets the frames are the same */

    testrun(ov_io_debug_websocket(io, true));
    testrun(io->debug.websocket);

    int peer = -1;
    Connection *conn = websocket_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;

    testrun(ov_io_send(io, socket,
                       (ov_memory_pointer){(uint8_t *)"{\"a\":1}", 7}));

    testrun(9 == read_sent(peer));
    size_t pos = 0;
    uint8_t first = 0;
    const uint8_t *payload = NULL;
    size_t len = 0;
    testrun(next_sent_frame(&pos, &first, &payload, &len));
    testrun(0x81 == first);
    testrun(7 == len);
    testrun(0 == memcmp(payload, "{\"a\":1}", 7));

    testrun(input_frame(io, conn, 0x81, "{\"n\":1,\"s\":\"one\"}"));
    testrun(1 == data.events);
    testrun(1 == data.number);
    testrun(0 == strcmp("one", data.text));

    testrun(input_frame(io, conn, 0x01, "{\"n\":2,"));
    testrun(input_frame(io, conn, 0x80, "\"s\":\"two\"}"));
    testrun(2 == data.events);
    testrun(2 == data.number);
    testrun(0 == strcmp("two", data.text));
    testrun(socket == data.socket);

    /* (2) frames as no parser returns them: a data opcode which is none,
     * a control opcode which is none. Not processed, and freed. */

    ov_websocket_frame *frame = ov_websocket_frame_create(io->config.frame);
    testrun(frame);
    frame->opcode = (ov_websocket_opcode)0x03;
    frame->mask = test_mask;
    testrun(!process_websocket(io, conn, frame));

    frame = ov_websocket_frame_create(io->config.frame);
    testrun(frame);
    frame->opcode = (ov_websocket_opcode)0x0b;
    frame->mask = test_mask;
    testrun(!process_websocket(io, conn, frame));

    // a frame of a client without mask
    frame = ov_websocket_frame_create(io->config.frame);
    testrun(frame);
    frame->opcode = OV_WEBSOCKET_OPCODE_TEXT;
    frame->mask = NULL;
    testrun(!process_websocket(io, conn, frame));

    testrun(2 == data.events);
    testrun(has_connection(io, socket));
    // Each of the 3 rejected frames above sent a 4-byte Close 1002 frame
    testrun(12 == read_sent(peer));
    for (size_t i = 0; i < 3; i++)
        testrun(0 == memcmp("\x88\x02\x03\xea", sent + i * 4, 4));

    // a pong is taken, nothing is sent for it
    frame = ov_websocket_frame_create(io->config.frame);
    testrun(frame);
    frame->opcode = OV_WEBSOCKET_OPCODE_PONG;
    frame->mask = test_mask;
    testrun(process_websocket(io, conn, frame));
    testrun(0 == read_sent(peer));
    testrun(has_connection(io, socket));

    /* (3) an input callback gets no empty message */

    testrun(ov_io_set_websocket_input(io, TEST_DOMAIN, TEST_URI, &data,
                                      record_input));

    testrun(websocket_deliver(
        io, conn, (ov_memory_pointer){(uint8_t *)"x", 0}));
    testrun(0 == data.inputs);
    testrun(2 == conn->messages);

    testrun(websocket_deliver(
        io, conn, (ov_memory_pointer){(uint8_t *)"xyz", 3}));
    testrun(1 == data.inputs);
    testrun(3 == data.input_size);
    testrun(0 == memcmp(data.input, "xyz", 3));
    testrun(2 == data.events);

    testrun(ov_io_set_websocket_input(io, TEST_DOMAIN, TEST_URI, &data, NULL));

    /* (4) a connection of a domain which is none: its JSON is read, but
     * given to nobody */

    snprintf(conn->domain, sizeof(conn->domain), "unknown.test");
    testrun(input_frame(io, conn, 0x81, "{\"n\":3,\"s\":\"three\"}"));
    testrun(2 == data.events);
    testrun(1 == data.inputs);
    testrun(has_connection(io, socket));

    /* (5) a connection of a domain without events: closed with its
     * first message */

    testrun(add_domain(io, "second.test"));
    ov_domain *second = ov_io_get_domain(io, "second.test");
    testrun(second);
    testrun(NULL == second->event_handler.uri);

    snprintf(conn->domain, sizeof(conn->domain), "second.test");
    input_frame(io, conn, 0x81, "{\"n\":4,\"s\":\"four\"}");
    testrun(2 == data.events);
    testrun(1 == data.inputs);
    testrun(!has_connection(io, socket));
    testrun(peer_closed(peer));
    close(peer);

    // the close is told to the callback of domain and uri only
    testrun(0 == data.closed);

    /* (6) the search for the callbacks of some userdata */

    Callback cb = {.userdata = &data};
    struct find_callback find = {.userdata = &data};

    testrun(find_callback_of_userdata(NULL, &cb, &find));
    testrun(NULL == find.key);
    testrun(find_callback_of_userdata("/key", NULL, &find));
    testrun(NULL == find.key);

    cb.userdata = io;
    testrun(find_callback_of_userdata("/key", &cb, &find));
    testrun(NULL == find.key);

    // found: the search is stopped
    const char *key = "/key";
    cb.userdata = &data;
    testrun(!find_callback_of_userdata(key, &cb, &find));
    testrun(key == find.key);

    testrun(!ov_io_disable_websocket_events(NULL, &data));
    testrun(!ov_io_disable_websocket_events(io, NULL));

    ov_domain *domain = ov_io_get_domain(io, TEST_DOMAIN);
    testrun(domain);
    testrun(1 == ov_dict_count(domain->event_handler.uri));
    testrun(ov_io_disable_websocket_events(io, io));
    testrun(1 == ov_dict_count(domain->event_handler.uri));
    testrun(ov_io_disable_websocket_events(io, &data));
    testrun(0 == ov_dict_count(domain->event_handler.uri));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_websocket_security_hardening(void) {

    record data = {0};
    ov_event_loop *loop = NULL;

    // (1) Unfragmented single WS frame exceeding max_websocket_message_bytes -> Close 1009
    {
        ov_io *io = io_open(
            &loop, &data,
            (ov_io_config){.limits.max_websocket_message_bytes = 24});
        testrun(io);

        int peer = -1;
        Connection *conn = websocket_connection(io, &peer);
        testrun(conn);
        int socket = conn->socket;

        // Within limit (19 bytes <= 24) succeeds
        testrun(input_frame(io, conn, 0x81, "{\"n\":1,\"s\":\"small\"}"));
        testrun(1 == data.events);
        testrun(has_connection(io, socket));

        // Exceeding limit (28 bytes > 24) in a single unfragmented frame -> Close 1009
        testrun(input_frame(io, conn, 0x81,
                            "{\"n\":2,\"s\":\"too_big_single\"}"));
        testrun(conn->lingering);
        testrun(1 == data.events);

        // the peer sends the rest: it gets the code, and no reset
        char rest[1000] = {0};
        testrun((ssize_t)sizeof(rest) == send(peer, rest, sizeof(rest), 0));
        ov_event_loop_run(loop, 50 * 1000);
        testrun(has_connection(io, socket));
        testrun(4 == read_sent(peer));
        testrun(0 == memcmp("\x88\x02\x03\xf1", sent, 4));
        testrun(0 == recv(peer, rest, sizeof(rest), MSG_DONTWAIT));
        testrun(ov_io_close(io, socket));
        testrun(!has_connection(io, socket));
        close(peer);

        // Direct process_websocket() with oversized unfragmented frame also sends Close 1009
        conn = websocket_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;
        ov_websocket_frame *frame = ov_websocket_frame_create(io->config.frame);
        testrun(frame);
        frame->buffer->start[0] = 0x81;
        const char *big = "{\"n\":3,\"s\":\"direct_oversized_frame\"}";
        testrun(ov_websocket_set_data(frame, (const uint8_t *)big, strlen(big),
                                      true));
        testrun(process_websocket(io, conn, frame));
        testrun(conn->lingering);
        testrun(4 == read_sent(peer));
        testrun(0 == memcmp("\x88\x02\x03\xf1", sent, 4));
        testrun(ov_io_close(io, socket));
        close(peer);

        testrun(NULL == ov_io_free(io));
        testrun(NULL == ov_event_loop_free(loop));
    }

    // (2) Per-connection windowed PING flood (>32 PINGs across multiple reads in 1s) -> Close 1008
    {
        memset(&data, 0, sizeof(data));
        ov_io *io = io_open(&loop, &data, (ov_io_config){0});
        testrun(io);

        int peer = -1;
        Connection *conn = websocket_connection(io, &peer);
        testrun(conn);
        int socket = conn->socket;

        // Send 32 PINGs across 4 separate reads of 8 (each <= IMPL_MAX_PINGS_PER_READ)
        uint8_t batch[512] = {0};
        size_t len = 0;
        for (size_t i = 0; i < 8; i++)
            len += text_frame(batch + len, 0x89, "x");

        for (size_t r = 0; r < 4; r++) {
            testrun(process_https_io(io, socket, conn->id, batch, len));
            testrun(has_connection(io, socket));
            testrun(8 * 3 == read_sent(peer));
        }

        // 33rd PING within the same 1-second window triggers Close 1008
        testrun(!input_frame(io, conn, 0x89, "x"));
        testrun(!has_connection(io, socket));
        testrun(4 == read_sent(peer));
        testrun(0 == memcmp("\x88\x02\x03\xf0", sent, 4));
        close(peer);

        // (3) Invalid UTF-8 in fragmented TEXT message sends Close 1007
        conn = websocket_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;
        testrun(input_frame(io, conn, 0x01, "{\"n\":1,\"s\":\"\xff"));
        testrun(!input_frame(io, conn, 0x80, "\"}"));
        testrun(!has_connection(io, socket));
        testrun(4 == read_sent(peer));
        testrun(0 == memcmp("\x88\x02\x03\xef", sent, 4));
        close(peer);

        // (4) Fragmentation state violation sends Close 1002
        conn = websocket_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;
        testrun(!input_frame(io, conn, 0x80, "orphan"));
        testrun(!has_connection(io, socket));
        testrun(4 == read_sent(peer));
        testrun(0 == memcmp("\x88\x02\x03\xea", sent, 4));
        close(peer);

        testrun(NULL == ov_io_free(io));
        testrun(NULL == ov_event_loop_free(loop));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_io_websocket", check_https_listener_reserves_descriptor,
            test_send_websocket_frames, test_upgrade,
            test_masking, test_opcodes, test_fragmentation,
            test_unauthenticated_limit, test_unauthenticated_values,
            test_control_frames,
            test_callbacks, test_process_https_io,
            test_websocket_events_registration, test_ov_io_open_https,
            check_close_codes_and_utf8,
            check_debug_and_frames_without_parser,
            test_websocket_security_hardening);
