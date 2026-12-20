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
        @file           fuzz_json_io.c

        Streaming JSON framing: ov_value_io_json_buffer_push in both single-shot and
        chunked delivery, with objects_only false and true.

        Every value delivered via the success callback must encode cleanly and
        not leak; failures must leave the buffer reusable.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <ov_value/ov_value_io_json_buffer.h>

struct io_ctx {
    bool objects_only;
    size_t successes;
    size_t failures;
};

static void on_success(void *userdata, int socket, ov_value *value) {

    (void)socket;
    struct io_ctx *ctx = (struct io_ctx *)userdata;
    FUZZ_CHECK(0 != ctx);
    FUZZ_CHECK(0 != value);

    if (ctx->objects_only)
        FUZZ_CHECK(ov_value_is_object(value));

    char *encoded = ov_value_json_encode(value);
    FUZZ_CHECK(0 != encoded);
    free(encoded);

    ov_value_free(value);
    ctx->successes++;
}

static void on_failure(void *userdata, int socket) {

    (void)socket;
    struct io_ctx *ctx = (struct io_ctx *)userdata;
    FUZZ_CHECK(0 != ctx);
    ctx->failures++;
}

static void run_mode(const uint8_t *data, size_t size, bool objects_only) {

    struct io_ctx ctx = {.objects_only = objects_only};

    ov_value_io_json_buffer *buf = ov_value_io_json_buffer_create(
        (ov_value_io_json_buffer_config){.objects_only = objects_only,
                                    .max_bytes = 64 * 1024,
                                    .callback = {.userdata = &ctx,
                                                 .success = on_success,
                                                 .failure = on_failure}});
    FUZZ_CHECK(0 != buf);

    /* Single-shot push */
    uint8_t *copy = fuzz_copy(data, size);
    ov_value_io_json_buffer_push(buf, 1,
                            (ov_memory_pointer){.start = copy, .length = size});
    ov_value_io_json_buffer_drop(buf, 1);
    free(copy);

    /* Chunked push: split into small chunks to exercise partial buffering
     * (partial UTF-8 sequences, split escapes, split objects, etc.). */
    size_t offset = 0;
    size_t step = 1;
    while (offset < size) {

        size_t chunk = size - offset;
        if (chunk > step)
            chunk = step;

        uint8_t *slice = fuzz_copy(data + offset, chunk);
        ov_value_io_json_buffer_push(
            buf, 2, (ov_memory_pointer){.start = slice, .length = chunk});
        free(slice);

        offset += chunk;
        step = (step % 7) + 1;
    }

    ov_value_io_json_buffer_drop(buf, 2);
    ov_value_io_json_buffer_free(buf);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    run_mode(data, size, false);
    run_mode(data, size, true);

    return 0;
}
