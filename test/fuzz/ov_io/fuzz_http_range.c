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
*/
#include "fuzz.h"
#include "ov_io_internal.h"

#include <ov_base/ov_uri.h>
#include <ov_http/ov_http_pointer.h>
#include <ov_http/ov_websocket_pointer.h>
#include <sys/socket.h>
#include <unistd.h>

static ov_event_loop *g_loop = NULL;
static ov_io *g_io = NULL;
static int g_dummy_ud = 1;

static void fuzz_ws_cb(void *userdata, int socket, ov_value *msg) {
    UNUSED(userdata);
    UNUSED(socket);
    ov_value_free(msg);
}

static bool fuzz_dummy_io(int socket, uint8_t events, void *userdata) {
    UNUSED(socket);
    UNUSED(events);
    UNUSED(userdata);
    return true;
}

static void init_env(void) {

    if (g_io)
        return;

    fuzz_setup();

    g_loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 64, .max.timers = 64});
    FUZZ_CHECK(g_loop);

    g_io = ov_io_create((ov_io_config){
        .loop = g_loop,
        .limits.max_recv_buffer_bytes = 16384,
        .limits.max_websocket_message_bytes = 16384,
        .limits.max_send_queue_bytes = 65536,
    });
    FUZZ_CHECK(g_io);

    /* Register an in-memory domain (no cert files needed for direct
     * process_https_io() fuzzing) with /events WebSocket URI enabled. */
    g_io->domain.array = calloc(1, sizeof(ov_domain));
    FUZZ_CHECK(g_io->domain.array);
    g_io->domain.size = 1;
    g_io->domain.default_domain = 0;
    FUZZ_CHECK(ov_domain_init(&g_io->domain.array[0]));
    memcpy(g_io->domain.array[0].config.name.start, "openvocs.test",
           strlen("openvocs.test"));
    g_io->domain.array[0].config.name.length = strlen("openvocs.test");
    strncpy(g_io->domain.array[0].config.path, "/tmp", PATH_MAX - 1);

    FUZZ_CHECK(ov_io_enable_websocket_events(g_io, "openvocs.test", "/events",
                                             &g_dummy_ud, fuzz_ws_cb));
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    init_env();

    if (size < 4 || size > 4096)
        return 0;

    /* 1. Direct fuzzing of ov_io_http.c: parse_range() on exact heap slices */
    static const size_t sizes[] = {0, 1, 10, 100, 16 * 1024 * 1024, SIZE_MAX};
    size_t file_size = sizes[data[0] % (sizeof(sizes) / sizeof(sizes[0]))];
    size_t slice_len = size - 1;
    uint8_t *exact = fuzz_copy(data + 1, slice_len);
    if (exact) {
        ov_http_header hdr = {.value = {.start = exact, .length = slice_len}};
        size_t from = 0;
        size_t last = 0;
        RangeState st = parse_range(&hdr, file_size, &from, &last);
        if (RANGE_VALID == st) {
            FUZZ_CHECK(file_size > 0);
            FUZZ_CHECK(from <= last);
            FUZZ_CHECK(last < file_size);
        }
        free(exact);
    }

    /* 2. Direct fuzzing of ov_io_http.c: extract_file_extension() + dot-segments */
    char *raw_path = fuzz_copy_string(data, size > 512 ? 512 : size);
    if (raw_path) {
        const char *ext = extract_file_extension(raw_path);
        if (ext) {
            FUZZ_CHECK(ext[0] != '\0');
            FUZZ_CHECK(NULL == strchr(ext, '/'));
        }
        char cleaned[PATH_MAX + 1] = {0};
        if (ov_uri_path_remove_dot_segments(raw_path, cleaned)) {
            FUZZ_CHECK(cleaned[PATH_MAX] == '\0');
            FUZZ_CHECK(NULL == strstr(cleaned, "/../"));
        }
        free(raw_path);
    }

    /* 3. Direct fuzzing of ov_io_http.c + ov_io_websocket.c via process_https_io()
     *    exercising Host-vs-SNI, Origin validation, URI gating, HTTP version
     *    checks, 426 handling, and WebSocket framing/PING limits. */
    int sp[2] = {-1, -1};
    if (0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sp)) {
        ov_socket_ensure_nonblocking(sp[0]);
        ov_socket_ensure_nonblocking(sp[1]);

        Connection *conn = connection_create(g_io, sp[0], fuzz_dummy_io);
        if (conn) {
            conn->type = (data[0] & 0x80) ? OV_IO_WEBSOCKET_CONNECTION
                                          : OV_IO_WEB_CONNECTION;
            conn->https.allow_missing_origin = (0 == (data[0] & 0x40));
            snprintf(conn->domain, PATH_MAX, "openvocs.test");
            snprintf(conn->uri, PATH_MAX, "/events");

            int sock = conn->socket;
            uint64_t id = conn->id;

            /* Feed input in 2 chunks to exercise incremental parser & offset pop */
            size_t split = (size - 1) / 2;
            if (process_https_io(g_io, sock, id, data + 1, split)) {
                (void)process_https_io(g_io, sock, id, data + 1 + split,
                                       (size - 1) - split);
            }

            /* Ensure connection is cleaned up (closes sp[0]) */
            ov_io_close(g_io, sock);
        } else {
            close(sp[0]);
        }
        close(sp[1]);
    }

    return 0;
}
