/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)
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
#include "ov_io_internal.h"
#include <ov_base/ov_utf8.h>

/* Cap synchronous PONG replies per single read event to prevent PING floods. */
#define IMPL_MAX_PINGS_PER_READ 16

/* Per-connection windowed PING rate limit (at most 32 PINGs per 1 second). */
#define IMPL_MAX_PINGS_PER_WINDOW 32
#define IMPL_PING_WINDOW_USEC (1000ULL * 1000ULL)

// output waiting for the peer, with more of it no ping is answered
#define IMPL_MAX_OUT_BYTES_FOR_PONG (64 * 1024)

/* Cap fragments per single WebSocket message to prevent 0-byte continuation DoS. */
#define IMPL_MAX_WEBSOCKET_FRAGMENTS 1024

/* Requests to the file server (GET, HEAD, websocket upgrade) */
#define IMPL_MAX_REQUEST_BYTES_FILES 65536

/*----------------------------------------------------------------------------*/

/* Send a 4-byte unmasked RFC 6455 Close frame with status code.
 * If outbound data remains queued (socket buffer full), or the peer is to have
 * time to read it (conn->linger), schedules close_after_flush() and returns true
 * so the Close frame arrives before teardown; otherwise returns false so the
 * caller closes immediately. */
static bool send_ws_close_frame(ov_io *self, Connection *conn,
                                uint16_t code);

/* A close of ours for an error of the peer: its reason is told to the
 * subscribers of ov_io_subscribe_peers, see send_ws_close_frame */
static bool send_ws_close_code(ov_io *self, Connection *conn, uint16_t code) {

    peer_reason(conn, (1009 == code) ? OV_IO_PEER_REASON_TOO_LARGE
                                     : OV_IO_PEER_REASON_PROTOCOL);

    /* It is likely to be sending the rest: closed with input which is not read
     * it would be reset, and the peer had 1006 instead of the code */
    if (1009 == code) conn->linger = true;
    return send_ws_close_frame(self, conn, code);
}

static bool send_ws_close_frame(ov_io *self, Connection *conn,
                                uint16_t code) {

    OV_ASSERT(self);
    OV_ASSERT(conn);

    uint8_t close_frame[4] = {0x88, 0x02, (uint8_t)(code >> 8),
                              (uint8_t)(code & 0xff)};
    bool sent = io_send(self, conn,
                        (ov_memory_pointer){.start = close_frame,
                                            .length = sizeof(close_frame)});
    if (sent && (conn->linger || out_pending(conn))) {
        close_after_flush(self, conn);
        return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* Classify a WebSocket frame header parse failure into RFC 6455 Close status
 * 1009 (Message Too Big) vs 1002 (Protocol Error). */
static uint16_t ws_parse_error_close_code(const uint8_t *hdr, size_t len,
                                          size_t max_payload) {

    if (!hdr || (len < 2) || (0 == max_payload))
        return 1002;

    const uint8_t byte0 = hdr[0];
    if (byte0 & 0x70)
        return 1002;

    switch (0x0F & byte0) {
    case OV_WEBSOCKET_OPCODE_CONTINUATION:
    case OV_WEBSOCKET_OPCODE_TEXT:
    case OV_WEBSOCKET_OPCODE_BINARY:
    case OV_WEBSOCKET_OPCODE_CLOSE:
    case OV_WEBSOCKET_OPCODE_PING:
    case OV_WEBSOCKET_OPCODE_PONG:
        break;
    default:
        return 1002;
    }

    if (byte0 & 0x08) {
        if (!(byte0 & 0x80) || ((hdr[1] & 0x7F) > 125))
            return 1002;
    }

    uint64_t payload_len = hdr[1] & 0x7F;
    if (126 == payload_len) {
        if (len < 4)
            return 1002;
        payload_len = ((uint64_t)hdr[2] << 8) | (uint64_t)hdr[3];
        if (payload_len < 126)
            return 1002;
    } else if (127 == payload_len) {
        if ((len < 10) || (hdr[2] & 0x80))
            return 1002;
        payload_len = 0;
        for (size_t i = 2; i < 10; i++)
            payload_len = (payload_len << 8) | (uint64_t)hdr[i];
        if ((payload_len < 0x10000) || (payload_len > (uint64_t)INT64_MAX))
            return 1002;
    }

    return (payload_len > max_payload) ? 1009 : 1002;
}

/* buffer as one TEXT message (each user of ov_io_send sends JSON), in frames
 * of at most 1000 bytes of payload: the first one TEXT, the others
 * CONTINUATION, FIN with the last one. There is no binary send path. */
OV_IO_INTERNAL bool send_websocket_frames(ov_io *self, Connection *conn, ov_memory_pointer buffer){

    OV_ASSERT(self);
    OV_ASSERT(conn);

    const size_t chunk = 1000;
    const size_t header = 4; // at most, for a frame of a chunk

    size_t counter = 0;

    ov_buffer *out = NULL;
    ov_websocket_frame *frame = ov_websocket_frame_create(self->config.frame);
    if (!frame)
        goto error;

    ov_websocket_frame_clear(frame);

    if (buffer.length > SIZE_MAX - (buffer.length / chunk + 1) * header)
        goto error;

    /* All the frames are one send: each one was sent for itself, and a message
     * larger than max_send_queue_bytes closed the connection by its own first
     * frames. */

    out = ov_buffer_create(buffer.length + (buffer.length / chunk + 1) * header);
    if (!out)
        goto error;

    const uint8_t *ptr = buffer.start;
    size_t open = buffer.length;

    do {

        const size_t len = (open > chunk) ? chunk : open;

        frame->buffer->start[0] =
            ((0 == counter) ? OV_WEBSOCKET_OPCODE_TEXT : 0x00) |
            ((len == open) ? 0x80 : 0x00);

        if (!ov_websocket_set_data(frame, (uint8_t *)ptr, len, false))
            goto error;

        if (!ov_buffer_push(out, frame->buffer->start, frame->buffer->length))
            goto error;

        open -= len;
        if (0 < open)
            ptr += len;

        counter++;

    } while (0 < open);

    if (!io_send(self, conn,
                 (ov_memory_pointer){.start = out->start,
                                     .length = out->length}))
        goto error;

    if (self->debug.websocket)
        ov_log_debug("Send %zu websocket frames at %i", (size_t)counter,
                     conn->socket);

    ov_buffer_free(out);
    ov_websocket_frame_free(frame);
    return true;
error:
    ov_buffer_free(out);
    ov_websocket_frame_free(frame);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool process_wss_control_frame(ov_io *self, Connection *conn,
                                      ov_websocket_frame *frame) {

    OV_ASSERT(self);
    OV_ASSERT(conn);
    OV_ASSERT(frame);

    ov_websocket_frame *response = NULL;

    switch (frame->opcode) {

    case OV_WEBSOCKET_OPCODE_PONG:
        break;

    case OV_WEBSOCKET_OPCODE_PING:

        /* The peer does not read what it got up to now: no pong in addition,
         * not each ping needs one of its own (RFC 6455 5.5.3) */
        if (conn->io_data.out.bytes > IMPL_MAX_OUT_BYTES_FOR_PONG)
            break;

        response = ov_websocket_frame_create(frame->config);

        if (!response)
            goto error;

        // set fin and OV_WEBSOCKET_OPCODE_PONG
        response->buffer->start[0] = 0x8A;

        if (frame->content.start) {

            if (!ov_websocket_frame_unmask(frame))
                goto error;

            if (!ov_websocket_set_data(response, frame->content.start,
                                       frame->content.length, false))
                goto error;

        } else {

            response->buffer->length = 2;
        }

        /* The frame is sent as it is: ov_io_send made it the content of a
         * text frame, the peer never got a pong. */

        if (!io_send(self, conn,
                     (ov_memory_pointer){.start = response->buffer->start,
                                         .length = response->buffer->length}))
            goto error;

        break;

    case OV_WEBSOCKET_OPCODE_CLOSE: {
        /* RFC 6455 §5.5.1 / §7.4: validate peer close payload and send a
         * 2-byte Close-Echo frame before tearing down the connection. */
        uint16_t status_code = 1000;
        // the close of the peer is valid, it is answered with its code
        bool valid = true;

        if (frame->content.start && (frame->content.length > 0)) {
            if (!ov_websocket_frame_unmask(frame)) {
                status_code = 1002;
                valid = false;
            } else if (1 == frame->content.length) {
                status_code = 1002;
                valid = false;
            } else {
                uint16_t peer_code =
                    (uint16_t)(((uint16_t)frame->content.start[0] << 8) |
                               (uint16_t)frame->content.start[1]);
                bool code_valid =
                    ((peer_code >= 1000) && (peer_code <= 1003)) ||
                    ((peer_code >= 1007) && (peer_code <= 1014)) ||
                    ((peer_code >= 3000) && (peer_code <= 4999));

                if (!code_valid) {
                    status_code = 1002;
                    valid = false;
                } else if ((frame->content.length > 2) &&
                           !ov_utf8_validate_sequence(
                               frame->content.start + 2,
                               frame->content.length - 2)) {
                    status_code = 1007;
                    valid = false;
                } else {
                    status_code = peer_code;
                }
            }
        }

        // the close of the peer answered, an invalid one is an error
        if (valid ? send_ws_close_frame(self, conn, status_code)
                  : send_ws_close_code(self, conn, status_code))
            break;
        goto error;
    }

    default:
        if (send_ws_close_code(self, conn, 1002))
            break;
        goto error;
    }

    frame = ov_websocket_frame_free(frame);
    response = ov_websocket_frame_free(response);
    return true;
error:
    frame = ov_websocket_frame_free(frame);
    response = ov_websocket_frame_free(response);
    return false;
}

/*----------------------------------------------------------------------------*/

/* Whether conn is an accepted connection whose peer is not authenticated
 * (no login, no client certificate): it holds max_unauthenticated_bytes of a
 * message at most. Else each of max_connections held about three times
 * max_websocket_message_bytes (frame, fragments, JSON) before any login. */
static bool unauthenticated(const Connection *conn) {

    return (-1 != conn->listener) && !conn->authenticated &&
           !conn->tls.peer_verified;
}

/* The limit of a websocket message (and of a JSON value) of conn */
static uint64_t message_limit(const ov_io *self, const Connection *conn) {

    uint64_t limit = self->config.limits.max_websocket_message_bytes;
    uint64_t unauth = self->config.limits.max_unauthenticated_bytes;

    if (unauthenticated(conn) && (0 != unauth) && (unauth < limit))
        return unauth;

    return limit;
}

/*----------------------------------------------------------------------------*/

static bool websocket_fragment_add(ov_io *self, Connection *conn,
                                   const ov_websocket_frame *frame,
                                   uint16_t *close_code) {

    if (close_code)
        *close_code = 0;

    /* The payload of the fragments is gathered in one buffer of limited
     * size. Each frame was kept in a queue without limit, the peer decided
     * how much memory is used for it. */

    if (!conn->websocket.fragments)
        conn->websocket.fragments = ov_buffer_create(2048);

    ov_buffer *buffer = conn->websocket.fragments;
    if (!buffer)
        return false;

    if (conn->websocket.counter >= IMPL_MAX_WEBSOCKET_FRAGMENTS) {
        ov_log_error("websocket message of more than %u fragments at socket %i"
                     " - closing",
                     IMPL_MAX_WEBSOCKET_FRAGMENTS, conn->socket);
        if (close_code)
            *close_code = 1009;
        return false;
    }

    /* There is always a limit: ov_io sets its default for 0 (init_config) */
    const uint64_t limit = message_limit(self, conn);

    if ((0 != limit) && ((frame->content.length > limit) ||
                         (buffer->length > limit - frame->content.length))) {

        ov_log_error("websocket message of more than %" PRIu64
                     " bytes at socket %i%s - closing",
                     limit, conn->socket,
                     unauthenticated(conn) ? " (not authenticated)" : "");
        if (close_code)
            *close_code = 1009;
        return false;
    }

    if ((0 != frame->content.length) && frame->content.start) {

        if (!ov_buffer_push(buffer, (void *)frame->content.start,
                            frame->content.length))
            return false;
    }

    conn->websocket.counter++;
    conn->websocket.last = frame->state;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Deliver a complete message. conn MAY be closed (and freed) when this function
 * returns. */
static bool websocket_deliver(ov_io *self, Connection *conn,
                              const ov_memory_pointer content) {

    ov_domain *domain = ov_io_get_domain(self, conn->domain);

    Callback *cb = (domain && domain->event_handler.uri)
                       ? ov_dict_get(domain->event_handler.uri, conn->uri)
                       : NULL;

    if (cb && cb->input && (0 < content.length)) {
        // see check_connection_timeout
        conn->messages++;
        return cb->input(cb->userdata, conn->socket, content);
    }

    /* A JSON value open over several messages: within the limit of a
     * message of the connection as well (the JSON stream has the one of an
     * authenticated one) */
    const uint64_t limit = message_limit(self, conn);
    const size_t pending =
        io_json_buffer_pending_bytes(self->json_io_buffer, conn->socket);

    if ((0 != limit) &&
        ((content.length > limit) || (pending > limit - content.length))) {
        ov_log_error("JSON value of more than %" PRIu64 " bytes at socket %i"
                     "%s - closing",
                     limit, conn->socket,
                     unauthenticated(conn) ? " (not authenticated)" : "");
        return send_ws_close_code(self, conn, 1009);
    }

    // (counted by json_success, per message)
    conn->message_values = 0;
    return io_json_buffer_push(self->json_io_buffer, conn->socket, content);
}

/*----------------------------------------------------------------------------*/

/* Process an unmasked data frame. The frame is NOT freed. conn MAY be closed
 * (and freed) when this function returns: the JSON callbacks are called. */
static bool defragmented_wss_delivery(ov_io *self, Connection *conn,
                                      const ov_websocket_frame *frame) {

    OV_ASSERT(self);
    OV_ASSERT(conn);
    OV_ASSERT(frame);

    const int socket = conn->socket;

    ov_buffer *message = NULL;
    bool result = false;
    uint16_t close_code = 0;

    switch (frame->state) {

    case OV_WEBSOCKET_FRAGMENTATION_NONE:

        switch (conn->websocket.last) {

        case OV_WEBSOCKET_FRAGMENTATION_NONE:
        case OV_WEBSOCKET_FRAGMENTATION_LAST:
            break;

        default:
            close_code = 1002;
            goto error;
        }

        if ((0 != message_limit(self, conn)) &&
            (frame->content.length > message_limit(self, conn))) {
            ov_log_error("websocket message of %zu bytes exceeds max %" PRIu64
                         " at socket %i - closing",
                         frame->content.length, message_limit(self, conn),
                         socket);
            close_code = 1009;
            goto error;
        }

        if (self->debug.websocket)
            ov_log_debug("IO websocket push to JSON at %i", socket);

        // an empty frame is valid, it carries no JSON
        if (0 == frame->content.length)
            return true;

        /* RFC 6455 §8.1: TEXT frames MUST carry valid UTF-8. */
        if ((OV_WEBSOCKET_OPCODE_TEXT == frame->opcode) &&
            !ov_utf8_validate_sequence(frame->content.start,
                                       frame->content.length)) {
            close_code = 1007;
            goto error;
        }

        // we expect only JSON websocket frames
        // conn is not to be used behind this call
        return websocket_deliver(
            self, conn,
            (ov_memory_pointer){.start = frame->content.start,
                                .length = frame->content.length});

    case OV_WEBSOCKET_FRAGMENTATION_START:

        switch (conn->websocket.last) {

        case OV_WEBSOCKET_FRAGMENTATION_NONE:
        case OV_WEBSOCKET_FRAGMENTATION_LAST:
            break;

        default:
            close_code = 1002;
            goto error;
        }

        // at fragmentation start nothing is gathered
        conn->websocket.fragments = ov_buffer_free(conn->websocket.fragments);
        conn->websocket.counter = 0;
        conn->websocket.opcode = (uint8_t)frame->opcode;

        if (!websocket_fragment_add(self, conn, frame, &close_code))
            goto error;

        return true;

    case OV_WEBSOCKET_FRAGMENTATION_CONTINUE:
    case OV_WEBSOCKET_FRAGMENTATION_LAST:

        switch (conn->websocket.last) {

        case OV_WEBSOCKET_FRAGMENTATION_START:
        case OV_WEBSOCKET_FRAGMENTATION_CONTINUE:
            break;

        default:
            close_code = 1002;
            goto error;
        }

        if (!websocket_fragment_add(self, conn, frame, &close_code))
            goto error;

        if (OV_WEBSOCKET_FRAGMENTATION_LAST != frame->state)
            return true;

        break;

    default:
        // fragmentation mismatch
        close_code = 1002;
        goto error;
    }

    /* The message is complete. The state of the connection is set before
     * the message is delivered. */

    message = conn->websocket.fragments;
    conn->websocket.fragments = NULL;
    conn->websocket.counter = 0;

    /* An RFC 6455 fragmented message with 0 total payload bytes is valid
     * and carries no JSON payload (consistent with unfragmented empty frames). */
    if (!message || (0 == message->length)) {
        message = ov_buffer_free(message);
        return true;
    }

    /* RFC 6455 §8.1: fragmented TEXT messages MUST be valid UTF-8. */
    if ((OV_WEBSOCKET_OPCODE_TEXT == conn->websocket.opcode) &&
        !ov_utf8_validate_sequence(message->start, message->length)) {
        message = ov_buffer_free(message);
        close_code = 1007;
        goto error;
    }

    if (self->debug.websocket)
        ov_log_debug("IO websocket push to JSON at %i", socket);

    // we expect only JSON websocket frames
    // conn is not to be used behind this call
    result = websocket_deliver(
        self, conn,
        (ov_memory_pointer){.start = message->start,
                            .length = message->length});

    message = ov_buffer_free(message);
    return result;
error:
    if (0 != close_code)
        return send_ws_close_code(self, conn, close_code);
    return false;
}

/*----------------------------------------------------------------------------*/

/* Process a frame, which is freed. conn MAY be closed (and freed) when this
 * function returns. */
static bool process_websocket(ov_io *self, Connection *conn,
                              ov_websocket_frame *frame) {

    OV_ASSERT(self);
    OV_ASSERT(conn);
    OV_ASSERT(frame);

    bool result = false;

    if (self->debug.websocket)
        ov_log_debug("IO websocket at %i", conn->socket);

    /* This is the server side of each websocket: a client MUST mask its
     * frames (RFC 6455 5.1), a frame without mask is a failure. */

    if (!frame->mask) {
        result = send_ws_close_code(self, conn, 1002);
        goto error;
    }

    if (frame->opcode >= 0x08) {
        return process_wss_control_frame(self, conn, frame);
    }

    switch (frame->opcode) {

    case OV_WEBSOCKET_OPCODE_CONTINUATION:
    case OV_WEBSOCKET_OPCODE_TEXT:
    case OV_WEBSOCKET_OPCODE_BINARY:
        break;
    default:
        result = send_ws_close_code(self, conn, 1002);
        goto error;
    }

    if (!ov_websocket_frame_unmask(frame)) {
        result = send_ws_close_code(self, conn, 1002);
        goto error;
    }

    result = defragmented_wss_delivery(self, conn, frame);

error:
    frame = ov_websocket_frame_free(frame);
    return result;
}

/*----------------------------------------------------------------------------*/

/* @returns false if the connection is to be closed (if it still exists) */
OV_IO_INTERNAL bool process_websocket_input(ov_io *self, int socket, uint64_t id) {

    OV_ASSERT(self);

    size_t pings = 0;

    while (true) {

        /* Looked up for each frame: the connection MAY have been closed by
         * what was called for the last one. */

        Connection *conn = connection_get(self, socket, id);
        if (!conn)
            return true;

        if (conn->closing) {
            connection_input_compact(conn);
            return true;
        }

        if (!conn->io_data.in.buffer)
            return true;

        /* Frames are taken from the input at an offset: a copy of the rest
         * of the input for each frame made many small frames quadratic. */

        ov_websocket_frame_config frame_cfg = self->config.frame;
        if (0 != self->config.limits.max_websocket_message_bytes) {
            if ((0 == frame_cfg.buffer.max_payload_bytes) ||
                (frame_cfg.buffer.max_payload_bytes >
                 self->config.limits.max_websocket_message_bytes))
                frame_cfg.buffer.max_payload_bytes =
                    (size_t)self->config.limits.max_websocket_message_bytes;
        }
        if (0 != self->config.limits.max_recv_buffer_bytes) {
            if ((0 == frame_cfg.buffer.max_payload_bytes) ||
                (frame_cfg.buffer.max_payload_bytes >
                 self->config.limits.max_recv_buffer_bytes))
                frame_cfg.buffer.max_payload_bytes =
                    (size_t)self->config.limits.max_recv_buffer_bytes;
        }

        /* Not logged in: a frame announced larger than a message may be is
         * refused with its header, not once it was received in part */
        const uint64_t own_limit = message_limit(self, conn);
        if ((0 != own_limit) &&
            ((0 == frame_cfg.buffer.max_payload_bytes) ||
             (frame_cfg.buffer.max_payload_bytes > own_limit)))
            frame_cfg.buffer.max_payload_bytes = (size_t)own_limit;

        uint8_t hdr_peek[10] = {0};
        size_t hdr_peek_len = 0;
        if (conn->io_data.in.buffer->start &&
            (conn->io_data.in.offset < conn->io_data.in.buffer->length)) {
            size_t avail =
                conn->io_data.in.buffer->length - conn->io_data.in.offset;
            hdr_peek_len = (avail < sizeof(hdr_peek)) ? avail : sizeof(hdr_peek);
            memcpy(hdr_peek,
                   conn->io_data.in.buffer->start + conn->io_data.in.offset,
                   hdr_peek_len);
        }

        ov_websocket_parser_state state = OV_WEBSOCKET_PARSER_ERROR;

        ov_websocket_frame *msg = ov_websocket_frame_pop_at(
            conn->io_data.in.buffer, &conn->io_data.in.offset,
            &frame_cfg, &state);

        if ((OV_WEBSOCKET_PARSER_SUCCESS != state) ||
            (conn->io_data.in.offset >= conn->io_data.in.buffer->length))
            connection_input_compact(conn);

        switch (state) {

        case OV_WEBSOCKET_PARSER_SUCCESS:

            if (!msg)
                return false;

            /* The frame is freed by process_websocket: its opcode was read
             * from the freed frame for the log. */

            {
                const unsigned opcode = msg->opcode;

                if (OV_WEBSOCKET_OPCODE_PING == opcode) {
                    pings++;
                    uint64_t now_usec = ov_time_get_current_time_usecs();
                    if ((0 == conn->websocket.ping_window_start_usec) ||
                        (now_usec < conn->websocket.ping_window_start_usec) ||
                        ((now_usec - conn->websocket.ping_window_start_usec) >=
                         IMPL_PING_WINDOW_USEC)) {
                        conn->websocket.ping_window_start_usec = now_usec;
                        conn->websocket.ping_window_count = 0;
                    }
                    conn->websocket.ping_window_count++;

                    if ((pings > IMPL_MAX_PINGS_PER_READ) ||
                        (conn->websocket.ping_window_count >
                         IMPL_MAX_PINGS_PER_WINDOW)) {
                        ov_log_warning("WSS PING flood at socket %i - closing",
                                       socket);
                        msg = ov_websocket_frame_free(msg);
                        return send_ws_close_code(self, conn, 1008);
                    }
                }

                if (!process_websocket(self, conn, msg)) {

                    // closed by a callback, which is no failure
                    if (!connection_get(self, socket, id))
                        return true;

                    if (opcode != OV_WEBSOCKET_OPCODE_CLOSE)
                        ov_log_error(
                            "WSS frame rejected socket=%i opcode=0x%x", socket,
                            opcode);

                    return false;
                }
            }

            break;

        case OV_WEBSOCKET_PARSER_PROGRESS:

            if (msg) msg = ov_websocket_frame_free(msg);
            return true;

        default: {
            if (msg) msg = ov_websocket_frame_free(msg);
            uint16_t code = ws_parse_error_close_code(
                hdr_peek, hdr_peek_len, frame_cfg.buffer.max_payload_bytes);
            return send_ws_close_code(self, conn, code);
        }
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool process_https_held(ov_io *self, int socket, uint64_t id) {

    if (process_https_input(self, socket, id))
        return true;

    // closed, unless what was called closed it already
    if (self && connection_get(self, socket, id))
        ov_dict_del(self->connections, (void *)(intptr_t)socket);

    return false;
}

/*----------------------------------------------------------------------------*/

/* Input of a HTTPS or websocket connection, called by tls_event. The
 * connection MAY be closed when this function returns. */
OV_IO_INTERNAL bool process_https_io(ov_io *self, int socket, uint64_t id,
                             const uint8_t *buffer, size_t size) {

    bool result = false;

    Connection *conn = connection_get(self, socket, id);

    if (!conn || !buffer)
        goto error;

    conn->last_update_usec = ov_time_get_current_time_usecs();

    if (0 == conn->io_data.in.buffer){
        conn->io_data.in.buffer = ov_buffer_create(size);
    }

    if (!conn->io_data.in.buffer)
        goto error;

    /* What is no complete message or frame yet waits in the buffer: a peer
     * which never completed it was buffered without limit. */

    uint64_t limit = self->config.limits.max_recv_buffer_bytes;

    /* Without a callback of the user GET and HEAD are served, and the
     * upgrade to websocket: requests without body. A request (chunked) was
     * parsed again from its start with each read, up to the limit of a
     * websocket message (16 MB): quadratic. */

    if ((OV_IO_WEB_CONNECTION == conn->type) &&
        !conn->https.callbacks.callback &&
        (limit > IMPL_MAX_REQUEST_BYTES_FILES))
        limit = IMPL_MAX_REQUEST_BYTES_FILES;

    /* A frame of a peer not logged in: its message is limited (with its
     * header, and a part of the next frame) */
    if ((OV_IO_WEBSOCKET_CONNECTION == conn->type) && unauthenticated(conn) &&
        (0 != message_limit(self, conn)) &&
        (message_limit(self, conn) < limit / 2))
        limit = 2 * message_limit(self, conn);

    if ((size > limit) || (conn->io_data.in.buffer->length > limit - size)) {

        ov_log_error("message or frame of more than %" PRIu64
                     " bytes at socket %i - closing",
                     limit, socket);

        peer_reason(conn, OV_IO_PEER_REASON_TOO_LARGE);

        // (some kB more, to tell whether the head is complete)
        if ((OV_IO_WEB_CONNECTION == conn->type) &&
            ov_buffer_push(conn->io_data.in.buffer, (uint8_t *)buffer, size) &&
            refuse_too_large(self, conn))
            return true;

        if ((OV_IO_WEBSOCKET_CONNECTION == conn->type) &&
            send_ws_close_code(self, conn, 1009))
            return true;

        goto error;
    }

    if (!ov_buffer_push(conn->io_data.in.buffer, (uint8_t*)buffer, size))
        goto error;

    switch(conn->type){

        case OV_IO_WEB_CONNECTION:
            result = process_https_input(self, socket, id);
            break;
        case OV_IO_WEBSOCKET_CONNECTION:
            result = process_websocket_input(self, socket, id);
            break;
        default:
            goto error;
    }

    if (!result) goto error;
    return result;

error:

    /* Closed, unless what was called closed it already: conn (freed by the
     * failure callback of the JSON buffer) was used here to find the
     * socket to close. */

    if (self && connection_get(self, socket, id))
        ov_dict_del(self->connections, (void*)(intptr_t)socket);
    return false;
}

/*----------------------------------------------------------------------------*/

int ov_io_open_https(ov_io *self, ov_io_https_config config){

    int listener = -1;

    if (!self) goto error;

    if (0 == self->domain.size){
        ov_log_error("Cannot open HTTPs port without domains.");
        goto error;
    }

    if (0 == config.socket.host[0])
        goto error;

    config.socket.type = TLS;

    bool (*accept_handler)(int socket, uint8_t events, void *data) = accept_https;

    ov_event_loop_reserve_spare_fd();

    listener = ov_socket_create(config.socket, false, NULL);
    if (listener < 0)
        goto error;

    if (!ov_socket_ensure_nonblocking(listener))
        goto error;

    Connection *conn = connection_create(self, listener, accept_handler);
    if (!conn) goto error;

    // closed with the connection from here on
    int socket = listener;
    listener = -1;

    conn->type = OV_IO_LISTENER;
    conn->established = true;
    conn->https = config;

    if (!open_listener_ctx(self, conn) || !set_events(self, conn, false)) {

        // never open: the close callback is not called (within this call)
        memset(&conn->https.callbacks, 0, sizeof(conn->https.callbacks));
        ov_dict_del(self->connections, (void *)(intptr_t)socket);
        goto error;
    }

    ov_log_debug("created HTTPS listener %s:%i", config.socket.host,
                 config.socket.port);

    return socket;

error:
    if (-1 != listener)
        close(listener);
    return -1;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      URI FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

bool ov_io_enable_websocket_events(ov_io *self,
                                       const char *domain,
                                       const char *uri,
                                       void *userdata,
                                       void(*callback)(
                                            void *userdata,
                                            int socket,
                                            ov_value *msg)){

    Callback *cb = NULL;
    char *key = NULL;

    if (!self || !domain || !uri || !userdata || !callback) goto error;

    ov_domain *dom = ov_io_get_domain(self, domain);
    if (!dom) goto error;

    ov_dict_config d_config = ov_dict_string_key_config(255);
    d_config.value.data_function.free = ov_data_pointer_free;

    if (0 == dom->event_handler.uri)
        dom->event_handler.uri = ov_dict_create(d_config);

    Callback *old = dom->event_handler.uri
                        ? ov_dict_get(dom->event_handler.uri, uri)
                        : NULL;

    /* Enabled again by its owner: the hooks set for it (input, close) stay */
    if (old && (old->userdata == userdata)) {
        old->callback = callback;
        ov_log_debug("websocket enabled again at %s%s", domain, uri);
        return true;
    }

    /* The hooks of another owner were called with its userdata */
    if (old && (old->input || old->close))
        ov_log_warning("websocket %s%s taken over by another owner, its "
                       "input and close callbacks are dropped",
                       domain, uri);

    key = ov_string_dup(uri);
    cb = calloc(1, sizeof(Callback));

    if (!key || !cb) goto error;

    if (!ov_dict_set(dom->event_handler.uri, key, cb, NULL)) goto error;

    cb->callback = callback;
    cb->userdata = userdata;

    ov_log_debug("websocket enabled at %s%s", domain, uri);

    return true;
error:
    key = ov_data_pointer_free(key);
    cb = ov_data_pointer_free(cb);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_io_set_websocket_close(ov_io *self,
                               const char *domain,
                               const char *uri,
                               void *userdata,
                               void (*close)(void *userdata, int socket)) {

    if (!self || !domain || !uri || !userdata) goto error;

    ov_domain *dom = ov_io_get_domain(self, domain);
    if (!dom || !dom->event_handler.uri) goto error;

    Callback *cb = ov_dict_get(dom->event_handler.uri, uri);
    if (!cb || (cb->userdata != userdata)) goto error;

    cb->close = close;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_io_set_websocket_input(ov_io *self,
                               const char *domain,
                               const char *uri,
                               void *userdata,
                               bool (*input)(void *userdata,
                                             int socket,
                                             const ov_memory_pointer content)) {

    if (!self || !domain || !uri || !userdata) goto error;

    ov_domain *dom = ov_io_get_domain(self, domain);
    if (!dom || !dom->event_handler.uri) goto error;

    Callback *cb = ov_dict_get(dom->event_handler.uri, uri);
    if (!cb || (cb->userdata != userdata)) goto error;

    cb->input = input;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

struct find_callback {

    const void *userdata;
    const void *key;
};

static bool find_callback_of_userdata(const void *key, void *val, void *data) {

    struct find_callback *find = data;
    Callback *cb = val;

    if (!key || !cb || (cb->userdata != find->userdata)) return true;

    // stop at the first
    find->key = key;
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_io_disable_websocket_events(ov_io *self, const void *userdata) {

    if (!self || !userdata) goto error;

    for (size_t i = 0; i < self->domain.size; i++) {

        ov_dict *dict = self->domain.array[i].event_handler.uri;
        if (!dict) continue;

        struct find_callback find = {.userdata = userdata};
        ov_dict_for_each(dict, &find, find_callback_of_userdata);

        while (find.key) {

            if (!ov_dict_del(dict, find.key)) goto error;

            find.key = NULL;
            ov_dict_for_each(dict, &find, find_callback_of_userdata);
        }
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

