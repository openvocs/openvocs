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
        @file           fuzz_stream.c
        @brief          Fuzz target for SIP stream framing (ov_sip_io_buffer,
                        ov_sip_message_pop, ov_sip_message_copy, RFC 5626).
*/
#include "fuzz.h"

#include <ov_sip/ov_sip_header.h>
#include <ov_sip/ov_sip_io_buffer.h>
#include <ov_sip/ov_sip_pointer.h>

static void stream_cb_success(void *userdata, int socket, ov_sip_message *msg) {

    (void)userdata;
    (void)socket;

    if (msg) {
        uint16_t code = 0;
        (void)ov_sip_message_validate(msg, &code);

        ov_sip_message *dup = ov_sip_message_copy(msg);
        if (dup) {
            FUZZ_CHECK(ov_sip_message_is_response(dup) ==
                       ov_sip_message_is_response(msg));
            ov_sip_message_free(dup);
        }

        ov_sip_message_free(msg);
    }
}

static void stream_cb_failure(void *userdata, int socket) {
    (void)userdata;
    (void)socket;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (size > 8192)
        return 0;

    ov_sip_message_config cfg = {
        .header.capacity = 32,
        .header.max_bytes_method_name = 32,
        .header.max_bytes_line = 2048,
        .buffer.default_size = 256,
        .buffer.max_size = 4096,
    };

    /* 1. Streaming ov_sip_io_buffer with fuzzer-driven chunk sizes */
    ov_sip_io_buffer *iobuf = ov_sip_io_buffer_create((ov_sip_io_buffer_config){
        .message = cfg,
        .callback.success = stream_cb_success,
        .callback.failure = stream_cb_failure,
    });
    if (iobuf) {
        size_t step = (size > 0) ? ((data[0] % 31) + 1) : 1;
        for (size_t off = 0; off < size; off += step) {
            size_t chunk = (size - off < step) ? (size - off) : step;
            uint8_t *slice = fuzz_copy(data + off, chunk);
            (void)ov_sip_io_buffer_push(
                iobuf, 42,
                (ov_memory_pointer){.start = slice, .length = chunk});
            free(slice);
        }
        ov_sip_io_buffer_drop(iobuf, 42);
        ov_sip_io_buffer_free(iobuf);
    }

    /* 2. Pipelined ov_sip_message_pop */
    ov_buffer *buf = ov_buffer_create(size ? size : 1);
    if (buf) {
        if (size) {
            memcpy(buf->start, data, size);
            buf->length = size;
        }
        for (size_t i = 0; i < 16; i++) {
            ov_sip_parser_state st = OV_SIP_PARSER_ERROR;
            ov_sip_message *msg = ov_sip_message_pop(&buf, &cfg, &st);
            if (OV_SIP_PARSER_SUCCESS == st) {
                FUZZ_CHECK(NULL != msg);
                (void)ov_sip_message_validate(msg, NULL);
                ov_sip_message_free(msg);
                if (!buf || (0 == buf->length))
                    break;
            } else {
                ov_sip_message_free(msg);
                break;
            }
        }
        ov_buffer_free(buf);
    }

    return 0;
}
