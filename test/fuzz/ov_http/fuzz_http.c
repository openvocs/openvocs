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
#include <ov_http/ov_websocket_pointer.h>
#include <ov_log/ov_log.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    static bool muted = false;
    if (!muted) {
        ov_log_mute();
        muted = true;
    }

    if (0 == size)
        return 0;

    /* 1) HTTP/1.1 parser + trailing-bytes shift */
    ov_http_message_config hcfg =
        ov_http_message_config_init((ov_http_message_config){0});
    hcfg.buffer.default_size = size + 1;
    hcfg.buffer.max_bytes_recache = size + 64;
    ov_http_message *msg = ov_http_message_create(hcfg);
    if (msg && msg->buffer && (msg->buffer->capacity >= size)) {
        memcpy(msg->buffer->start, data, size);
        msg->buffer->length = size;
        uint8_t *next = NULL;
        if (OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_message(msg, &next)) {
            ov_http_message *trailing = NULL;
            (void)ov_http_message_shift_trailing_bytes(msg, next, &trailing);
            ov_http_message_free(trailing);
        }
    }
    ov_http_message_free(msg);

    /* 2) WebSocket RFC 6455 frame parser + unmask */
    ov_websocket_frame_config wcfg = {0};
    wcfg.buffer.default_size = size + 1;
    wcfg.buffer.max_bytes_recache = size + 64;
    ov_websocket_frame *frame = ov_websocket_frame_create(wcfg);
    if (frame && frame->buffer && (frame->buffer->capacity >= size)) {
        memcpy(frame->buffer->start, data, size);
        frame->buffer->length = size;
        uint8_t *next = NULL;
        if (OV_WEBSOCKET_PARSER_SUCCESS ==
            ov_websocket_parse_frame(frame, &next)) {
            (void)ov_websocket_frame_unmask(frame);
        }
    }
    ov_websocket_frame_free(frame);

    return 0;
}
