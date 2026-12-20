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

#include <ov_sip/ov_sip_io_buffer.h>
#include <ov_sip/ov_sip_pointer.h>

static void sip_cb_success(void *userdata, int socket, ov_sip_message *msg) {
    (void)userdata;
    (void)socket;
    if (msg) {
        (void)ov_sip_header_get(msg->header, msg->config.header.capacity,
                                "Call-ID");
        (void)ov_sip_header_get(msg->header, msg->config.header.capacity,
                                "CSeq");
        (void)ov_sip_header_get(msg->header, msg->config.header.capacity,
                                "Via");
        ov_sip_message_free(msg);
    }
}

static void sip_cb_failure(void *userdata, int socket) {
    (void)userdata;
    (void)socket;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    ov_sip_message_config cfg = {
        .header.capacity = 32,
        .header.max_bytes_method_name = 32,
        .header.max_bytes_line = 2048,
        .buffer.default_size = 512,
        .buffer.max_size = 65536,
    };

    // 1. Whole-buffer SIP pop
    ov_buffer *buf = ov_buffer_create(size ? size : 1);
    if (buf) {
        if (size) {
            memcpy(buf->start, data, size);
            buf->length = size;
        }

        for (size_t i = 0; i < 8; i++) {
            ov_sip_parser_state st = OV_SIP_PARSER_ERROR;
            ov_sip_message *msg = ov_sip_message_pop(&buf, &cfg, &st);
            if (OV_SIP_PARSER_SUCCESS == st) {
                FUZZ_CHECK(msg != NULL);
                (void)ov_sip_header_get(msg->header, msg->config.header.capacity,
                                        "From");
                (void)ov_sip_header_get(msg->header, msg->config.header.capacity,
                                        "To");
                msg = ov_sip_message_free(msg);
                if (!buf || (0 == buf->length))
                    break;
            } else {
                msg = ov_sip_message_free(msg);
                break;
            }
        }
        buf = ov_buffer_free(buf);
    }

    // 2. ov_sip_io_buffer streaming push (exercises max_size cap + failure drop)
    if (size > 0 && size <= 4096) {
        ov_sip_message_config io_msg_cfg = cfg;
        io_msg_cfg.buffer.max_size = 2048;
        ov_sip_io_buffer *iobuf = ov_sip_io_buffer_create(
            (ov_sip_io_buffer_config){
                .message = io_msg_cfg,
                .callback.success = sip_cb_success,
                .callback.failure = sip_cb_failure,
            });
        if (iobuf) {
            size_t step = (data[0] % 23) + 1;
            for (size_t off = 0; off < size; off += step) {
                size_t chunk = (size - off < step) ? (size - off) : step;
                uint8_t *slice = fuzz_copy(data + off, chunk);
                (void)ov_sip_io_buffer_push(
                    iobuf, 1,
                    (ov_memory_pointer){.start = slice, .length = chunk});
                free(slice);
            }
            iobuf = ov_sip_io_buffer_free(iobuf);
        }
    }

    return 0;
}
