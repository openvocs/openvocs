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
#include <ov_value/ov_value.h>

/* The streaming differential runs for inputs up to this size: above the
 * max_len of the fuzz runs (FUZZ_MAX_LEN, 8192), i.e. for each input. */
#define FUZZ_STREAM_MAX 65536

static void exercise_message_helpers(ov_http_message *msg) {

    if (!msg)
        return;

    (void)ov_http_is_request(msg, "GET");
    (void)ov_http_is_request(msg, "POST");

    ov_memory_pointer array[8] = {0};
    (void)ov_http_pointer_parse_transfer_encodings(msg, array, 8);

    const ov_http_header *conn =
        ov_http_header_get(msg->header, msg->config.header.capacity,
                           OV_HTTP_KEY_CONNECTION);
    if (conn) {
        (void)ov_http_pointer_find_item_in_comma_list(
            conn->value.start, conn->value.length, (const uint8_t *)"upgrade",
            7, true);
    }

    size_t idx = 0;
    while (ov_http_header_get_next(msg->header, msg->config.header.capacity,
                                   &idx, OV_HTTP_KEY_CONTENT_LENGTH)) {
        if (idx >= msg->config.header.capacity)
            break;
    }

    (void)ov_http_header_get_unique(msg->header, msg->config.header.capacity,
                                    OV_HTTP_KEY_HOST);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    ov_http_message_config cfg = {
        .header.capacity = 32,
        .header.max_bytes_method_name = 32,
        .header.max_bytes_line = 2048,
        .chunk.max_bytes = 8192,
        .transfer.max = 65536,
        .buffer.default_size = 512,
        .buffer.max_bytes_recache = 4096,
    };

    /* How a parse of the input ended: all of it consumed by complete
     * messages, waiting for more (PROGRESS), refused (ERROR), or stopped at
     * the cap of messages parsed (FUZZ_POP_MAX). */
    enum { END_CONSUMED, END_PROGRESS, END_ERROR, END_CAP };

    // 1. Direct message pop on whole input (may contain multiple pipelined msgs)
    size_t pop_count = 0;
    size_t pop_body_lens[8] = {0};
    int pop_end = END_CAP;
    if (0 == size)
        pop_end = END_CONSUMED;
    ov_buffer *buf = ov_buffer_create(size ? size : 1);
    const bool buf_ok = (NULL != buf);
    if (buf) {
        if (size) {
            memcpy(buf->start, data, size);
            buf->length = size;
        }

        for (size_t i = 0; i < 8; i++) {
            ov_http_parser_state st = OV_HTTP_PARSER_ERROR;
            ov_http_message *msg = ov_http_message_pop(&buf, &cfg, &st);
            if (OV_HTTP_PARSER_SUCCESS == st) {
                FUZZ_CHECK(msg != NULL);
                pop_body_lens[pop_count++] = msg->body.length;
                exercise_message_helpers(msg);
                msg = ov_http_message_free(msg);
                if (!buf || (0 == buf->length)) {
                    pop_end = END_CONSUMED;
                    break;
                }
            } else {
                msg = ov_http_message_free(msg);
                pop_end = (OV_HTTP_PARSER_PROGRESS == st) ? END_PROGRESS
                                                          : END_ERROR;
                break;
            }
        }
        buf = ov_buffer_free(buf);
    }

    // 1b. Differential check: ov_http_message_pop_at must match pop()
    ov_buffer *at_buf = ov_buffer_create(size ? size : 1);
    if (at_buf) {
        if (size) {
            memcpy(at_buf->start, data, size);
            at_buf->length = size;
        }
        size_t offset = 0;
        size_t at_count = 0;
        ov_http_parser_progress prog = {0};
        for (size_t i = 0; i < 8 && offset < at_buf->length; i++) {
            ov_http_parser_state st = OV_HTTP_PARSER_ERROR;
            ov_http_message *msg =
                ov_http_message_pop_at(at_buf, &offset, &cfg, &prog, &st);
            if (OV_HTTP_PARSER_SUCCESS == st) {
                FUZZ_CHECK(msg != NULL);
                FUZZ_CHECK(at_count < pop_count);
                FUZZ_CHECK(msg->body.length == pop_body_lens[at_count]);
                at_count++;
                exercise_message_helpers(msg);
                msg = ov_http_message_free(msg);
            } else {
                msg = ov_http_message_free(msg);
                break;
            }
        }
        FUZZ_CHECK(at_count == pop_count);
        at_buf = ov_buffer_free(at_buf);
    }

    /* 2. Streaming pop_resume, differential against the whole-buffer pop:
     * the same input fed in slices MUST give the same messages and end the
     * same way (refused where the whole input is refused, not elsewhere).
     * The only limit is the cap of 8 messages of both. */
    if (buf_ok && (size > 0) && (size <= FUZZ_STREAM_MAX)) {
        size_t step = (data[0] % 17) + 1;
        ov_buffer *stream = ov_buffer_create(64);
        FUZZ_CHECK(stream != NULL);

        ov_http_parser_progress prog = {0};
        size_t stream_count = 0;
        int stream_end = END_CONSUMED;

        for (size_t off = 0; (off < size) && (END_CONSUMED == stream_end ||
                                              END_PROGRESS == stream_end);
             off += step) {

            size_t chunk = (size - off < step) ? (size - off) : step;
            FUZZ_CHECK(ov_buffer_push(stream, (uint8_t *)(data + off), chunk));

            stream_end = END_CONSUMED;
            while (stream->length > 0) {

                if (stream_count >= 8) {
                    stream_end = END_CAP;
                    break;
                }

                ov_http_parser_state st = OV_HTTP_PARSER_ERROR;
                ov_http_message *msg =
                    ov_http_message_pop_resume(&stream, &cfg, &prog, &st);

                if (OV_HTTP_PARSER_SUCCESS == st) {
                    FUZZ_CHECK(msg != NULL);
                    if (stream_count < pop_count)
                        FUZZ_CHECK(msg->body.length ==
                                   pop_body_lens[stream_count]);
                    stream_count++;
                    exercise_message_helpers(msg);
                    msg = ov_http_message_free(msg);
                    if (!stream)
                        stream = ov_buffer_create(64);
                    FUZZ_CHECK(stream != NULL);
                } else {
                    msg = ov_http_message_free(msg);
                    stream_end = (OV_HTTP_PARSER_PROGRESS == st) ? END_PROGRESS
                                                                 : END_ERROR;
                    break;
                }
            }
        }

        if ((END_CAP != pop_end) && (END_CAP != stream_end)) {
            FUZZ_CHECK(stream_count == pop_count);
            FUZZ_CHECK(stream_end == pop_end);
        } else {
            FUZZ_CHECK(stream_count == 8);
            FUZZ_CHECK(pop_count == 8);
        }

        stream = ov_buffer_free(stream);
    }

    // 3. Fuzz builder hardening on short slices (no CRLF injection / overflow)
    if (size > 0 && size <= 512) {
        char *str = fuzz_copy_string(data, size);
        ov_http_message *built = ov_http_create_request_string(
            cfg, (ov_http_version){.major = 1, .minor = 1}, "GET", str);
        if (built) {
            // If accepted, input (up to first NUL) must not contain CR or LF
            size_t slen = strlen(str);
            FUZZ_CHECK(NULL == memchr(str, '\r', slen));
            FUZZ_CHECK(NULL == memchr(str, '\n', slen));
            (void)ov_http_message_add_header_string(built, "X-Fuzz", str);
            built = ov_http_message_free(built);
        }
        free(str);
    }

    // 4. Fuzz JSON config deserialization
    if (size > 0 && size <= 1024) {
        ov_value *json = ov_value_json_parse(
            (const char *)data, size, ov_value_config_default(), NULL);
        if (json) {
            (void)ov_http_message_config_from_value(json);
            json = ov_value_free(json);
        }
    }

    return 0;
}
