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

#include <ov_http/ov_http_pointer.h>
#include <ov_http/ov_websocket_message.h>
#include <ov_http/ov_websocket_pointer.h>
#include <ov_value/ov_value.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    ov_websocket_frame_config fcfg = {
        .buffer.default_size = 512,
        .buffer.max_bytes_recache = 4096,
    };

    // 1. Whole-buffer WebSocket frame pop + unmask
    ov_buffer *buf = ov_buffer_create(size ? size : 1);
    if (buf) {
        if (size) {
            memcpy(buf->start, data, size);
            buf->length = size;
        }

        for (size_t i = 0; i < 8; i++) {
            ov_websocket_parser_state st = OV_WEBSOCKET_PARSER_ERROR;
            ov_websocket_frame *frame =
                ov_websocket_frame_pop(&buf, &fcfg, &st);
            if (OV_WEBSOCKET_PARSER_SUCCESS == st) {
                FUZZ_CHECK(frame != NULL);
                (void)ov_websocket_frame_unmask(frame);
                frame = ov_websocket_frame_free(frame);
                if (!buf || (0 == buf->length))
                    break;
            } else {
                frame = ov_websocket_frame_free(frame);
                break;
            }
        }
        buf = ov_buffer_free(buf);
    }

    // 2. Streaming chunked frame pop
    if (size > 0 && size <= 1024) {
        size_t step = (data[0] % 13) + 1;
        ov_buffer *stream = ov_buffer_create(64);
        if (stream) {
            for (size_t off = 0; off < size; off += step) {
                size_t chunk = (size - off < step) ? (size - off) : step;
                if (!ov_buffer_push(stream, (uint8_t *)(data + off), chunk))
                    break;

                ov_websocket_parser_state st = OV_WEBSOCKET_PARSER_ERROR;
                ov_websocket_frame *frame =
                    ov_websocket_frame_pop(&stream, &fcfg, &st);
                if (OV_WEBSOCKET_PARSER_SUCCESS == st) {
                    (void)ov_websocket_frame_unmask(frame);
                    frame = ov_websocket_frame_free(frame);
                    if (!stream)
                        stream = ov_buffer_create(64);
                    if (!stream)
                        break;
                } else {
                    frame = ov_websocket_frame_free(frame);
                    if (OV_WEBSOCKET_PARSER_PROGRESS != st)
                        break;
                }
            }
            stream = ov_buffer_free(stream);
        }
    }

    // 3. WebSocket HTTP upgrade handshake request & response processing
    if (size > 0 && size <= 2048) {
        ov_http_message_config hcfg = {
            .header.capacity = 32,
            .header.max_bytes_method_name = 32,
            .header.max_bytes_line = 2048,
            .buffer.default_size = 512,
        };
        ov_buffer *hbuf = ov_buffer_create(size);
        if (hbuf) {
            memcpy(hbuf->start, data, size);
            hbuf->length = size;
            ov_http_parser_state st = OV_HTTP_PARSER_ERROR;
            ov_http_message *msg = ov_http_message_pop(&hbuf, &hcfg, &st);
            if (OV_HTTP_PARSER_SUCCESS == st && msg) {
                ov_http_message *out = NULL;
                bool is_handshake = false;
                (void)ov_websocket_process_handshake_request(
                    msg, &out, &is_handshake);
                out = ov_http_message_free(out);

                const char *sec_key = "dGhlIHNhbXBsZSBub25jZQ==";
                (void)ov_websocket_is_upgrade_response(
                    msg, (ov_memory_pointer){.start = (uint8_t *)sec_key,
                                             .length = strlen(sec_key)});
            }
            msg = ov_http_message_free(msg);
            hbuf = ov_buffer_free(hbuf);
        }
    }

    // 4. WebSocket frame config JSON parsing
    if (size > 0 && size <= 512) {
        ov_value *json = ov_value_json_parse(
            (const char *)data, size, ov_value_config_default(), NULL);
        if (json) {
            (void)ov_websocket_frame_config_from_value(json);
            json = ov_value_free(json);
        }
    }

    return 0;
}
