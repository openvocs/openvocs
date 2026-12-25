/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_sip_io_buffer.c
        @author         Töpfer, Markus

        @date           2026-06-30


        ------------------------------------------------------------------------
*/
#include "../include/ov_sip_io_buffer.h"
#include "ov_sip_pointer_internal.h"


#include <ov_base/ov_buffer.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_utils.h>

#define IMPL_DEFAULT_SIZE 1024
#define OV_SIP_IO_BUFFER_MAGIC_BYTE 0x7532

/* Bytes of a body which are parsed together with its header at once */
#define IMPL_BODY_BYTES 4096

/*----------------------------------------------------------------------------*/

typedef struct sip_conn_buf {

    ov_buffer *buf;
    size_t offset;

    /* The bytes the message at offset has, known once its header was
     * parsed and said so, 0 otherwise. With less bytes behind offset the
     * message is not complete: nothing is parsed. */
    size_t need;

    /* The bytes behind offset which were parsed without the end of a
     * header ("\r\n\r\n") in them, 0 if unknown. Nothing is parsed
     * again before the end of the header arrived. */
    size_t no_header_end;

} sip_conn_buf;

/* The bytes up to the end of the empty line which ends a header within the
 * length bytes at start, searched from the offset from on. 0 without one. */
static size_t header_end(const uint8_t *start, size_t length, size_t from) {

    for (size_t i = from; i + 4 <= length; i++) {

        if (('\r' == start[i]) && ('\n' == start[i + 1]) &&
            ('\r' == start[i + 2]) && ('\n' == start[i + 3]))
            return i + 4;
    }

    return 0;
}

/* The parser copies what it gets: with all that is buffered for each of a lot
 * of small messages it was the square of them. It gets what the message needs
 * if that is known, and the header with the start of a body otherwise. */
static size_t bytes_to_parse(size_t avail, size_t need, size_t header,
                             size_t max_size) {

    size_t take = avail;

    if (0 != need)
        take = need;
    else if ((0 != header) && (take - header > IMPL_BODY_BYTES))
        take = header + IMPL_BODY_BYTES;

    return ((0 < max_size) && (take > max_size)) ? max_size : take;
}

static void *sip_conn_buf_free(void *data) {

    sip_conn_buf *c = data;
    if (!c)
        return NULL;

    c->buf = ov_buffer_free(c->buf);
    free(c);
    return NULL;
}

static bool sip_conn_buf_compact(sip_conn_buf *c) {

    if (!c || !c->buf || (0 == c->offset))
        return true;

    if (c->offset >= c->buf->length) {
        c->buf->length = 0;
        c->offset = 0;
        return true;
    }

    if (!ov_buffer_shift(c->buf, c->buf->start + c->offset))
        return false;

    c->offset = 0;
    return true;
}

static bool sip_conn_buf_append(sip_conn_buf *c, const uint8_t *data,
                                size_t len, size_t max_size) {

    if (!c || !c->buf || !data || (0 == len))
        return false;

    if (len > SIZE_MAX - c->buf->length)
        return false;

    if ((c->offset > 0) &&
        ((c->buf->length + len > c->buf->capacity) ||
         ((max_size > 0) && (c->buf->length + len > max_size)))) {
        if (!sip_conn_buf_compact(c))
            return false;
    }

    size_t need = c->buf->length + len;
    /* Hard memory ceiling: callers slice pushes to what is left of max_size
     * besides the bytes buffered (ov_sip_io_buffer_push), so no more than
     * max_size bytes are ever buffered for a socket. */
    if ((max_size > 0) && (need > max_size))
        return false;

    if (need > c->buf->capacity) {
        size_t grow = c->buf->capacity;
        if (grow < IMPL_DEFAULT_SIZE)
            grow = IMPL_DEFAULT_SIZE;
        while ((grow < need) && (grow <= SIZE_MAX / 2))
            grow *= 2;
        if (grow < need)
            grow = need;
        if ((max_size > 0) && (grow > max_size) && (need <= max_size))
            grow = max_size;
        if (!ov_buffer_extend(c->buf, grow - c->buf->capacity))
            return false;
    }

    return ov_buffer_push(c->buf, (uint8_t *)data, len);
}

/*----------------------------------------------------------------------------*/

struct ov_sip_io_buffer {

    uint16_t magic_byte;
    ov_sip_io_buffer_config config;
    ov_dict *dict;

    /* The runs of the parser over buffered bytes, each one copies and
     * parses whatever is buffered for the connection. */
    uint64_t parser_runs;
};

/*----------------------------------------------------------------------------*/

ov_sip_io_buffer *ov_sip_io_buffer_cast(const void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) == OV_SIP_IO_BUFFER_MAGIC_BYTE)
        return (ov_sip_io_buffer *)data;

    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_sip_io_buffer *ov_sip_io_buffer_create(ov_sip_io_buffer_config config) {

    if (!config.callback.success)
        return NULL;

    ov_sip_io_buffer *self = calloc(1, sizeof(ov_sip_io_buffer));
    if (!self)
        goto error;

    self->magic_byte = OV_SIP_IO_BUFFER_MAGIC_BYTE;

    ov_dict_config d_config = ov_dict_intptr_key_config(IMPL_DEFAULT_SIZE);
    d_config.value.data_function.free = sip_conn_buf_free;

    self->dict = ov_dict_create(d_config);
    self->config = config;

    if (!self->dict)
        goto error;

    return self;
error:
    return ov_sip_io_buffer_free(self);
};

/*----------------------------------------------------------------------------*/

ov_sip_io_buffer *ov_sip_io_buffer_free(ov_sip_io_buffer *self) {

    if (!self)
        return NULL;

    self->dict = ov_dict_free(self->dict);
    self->magic_byte = 0;
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_io_buffer_drop(ov_sip_io_buffer *self, int socket) {

    if (!self || !self->dict)
        return false;

    intptr_t key = socket;
    return ov_dict_del(self->dict, (void *)key);
}

/*----------------------------------------------------------------------------*/

static bool sip_io_buffer_push_chunk(ov_sip_io_buffer *self, int socket,
                                     const ov_memory_pointer input,
                                     size_t max_size) {

    ov_sip_message *out = NULL;

    intptr_t key = socket;

    sip_conn_buf *conn = ov_dict_get(self->dict, (void *)key);

    if (!conn) {

        conn = calloc(1, sizeof(sip_conn_buf));
        if (!conn)
            goto error;

        size_t init_cap =
            (input.length > IMPL_DEFAULT_SIZE) ? input.length : IMPL_DEFAULT_SIZE;
        if ((max_size > 0) && (init_cap > max_size))
            init_cap = max_size;

        conn->buf = ov_buffer_create(init_cap);
        if (!conn->buf) {
            sip_conn_buf_free(conn);
            goto error;
        }

        if (!ov_dict_set(self->dict, (void *)key, conn, NULL)) {
            sip_conn_buf_free(conn);
            goto error;
        }
    }

    if (!sip_conn_buf_append(conn, input.start, input.length, max_size)) {
        ov_log_error("Failed to push to buffer.");
        goto error;
    }

    while (conn->buf->length > conn->offset) {

        uint8_t *cur = conn->buf->start + conn->offset;
        size_t avail = conn->buf->length - conn->offset;
        uint8_t *next = NULL;
        out = NULL;

        /* Empty lines in front of a message are ignored (RFC 3261 7.5),
         * the CRLF of a keep alive (RFC 5626 3.5.1) is one: advance the
         * cursor in O(1) instead of shifting on every pipelined frame. */

        size_t empty = 0;

        while ((avail - empty >= 2) && ('\r' == cur[empty]) &&
               ('\n' == cur[empty + 1]))
            empty += 2;

        if (empty > 0) {

            /* What is known of the bytes at the old offset is not known
             * of the bytes behind the empty lines. A "\r" alone was
             * parsed and remembered as 1 byte without the end of a
             * header: with its "\n" it is skipped here, and the bytes
             * behind it were not parsed before the end of a header
             * arrived, whatever they are. */

            conn->offset += empty;
            conn->no_header_end = 0;
            conn->need = 0;
            continue;
        }

        /* The header of the message was parsed and said how many bytes
         * the message has: with less there is nothing to parse. A body
         * which arrives in small segments would be copied and parsed
         * for each of them otherwise. */

        if (avail < conn->need)
            return true;

        /* The same for a header which arrives in small segments: the
         * bytes buffered were parsed and are without the end of the
         * header, so only the new ones are searched for it (and the 3
         * bytes in front, the end might be split). Without it the parser
         * has nothing to say - but at the max size, which is its limit
         * for a message without end. */

        const bool known =
            (conn->no_header_end > 0) && (conn->no_header_end <= avail);
        const size_t header = header_end(
            cur, avail,
            (known && (conn->no_header_end > 3)) ? conn->no_header_end - 3 : 0);

        if (known) {

            if ((0 == header) && ((0 == max_size) || (avail < max_size))) {

                conn->no_header_end = avail;
                return true;
            }
        }

        const size_t take =
            bytes_to_parse(avail, conn->need, header, max_size);

        conn->need = 0;
        conn->no_header_end = 0;
        self->parser_runs++;

        ov_sip_parser_state state = ov_sip_i_parse_message_buffer(
            cur, take, self->config.message, &next, &out, &conn->need);

        switch (state) {

        case OV_SIP_PARSER_SUCCESS:

            /* A message MUST consume some bytes of the buffer,
             * the same bytes would be parsed forever otherwise. */

            if (!out || !next || (next <= cur))
                goto error;

            /* Advance cursor BEFORE the callback: the callback may drop the
             * socket or push to it again. */

            conn->offset = (size_t)(next - conn->buf->start);
            if (conn->offset >= conn->buf->length) {
                conn->buf->length = 0;
                conn->offset = 0;
            }

            self->config.callback.success(self->config.callback.userdata,
                                          socket, out);

            out = NULL;

            /* Dropped over the callback? That is the decision of the
             * callback, not a failure of the input. */

            conn = ov_dict_get(self->dict, (void *)key);

            if (!conn || !conn->buf)
                return true;

            break;

        case OV_SIP_PARSER_PROGRESS:

            // all of it is there, but was not given to the parser
            if ((take < conn->need) && (conn->need <= avail))
                continue;

            // a message which is not complete within the limit never will be
            if ((0 == conn->need) && (0 < max_size) && (avail >= max_size))
                goto error;

            /* Not complete and no size known: if the end of the header
             * is not there, it is what the parser waits for. */

            if ((0 == conn->need) && (0 == header))
                conn->no_header_end = avail;

            /* Compact only when more than half of capacity was consumed. */
            if (conn->offset > (conn->buf->capacity / 2))
                (void)sip_conn_buf_compact(conn);

            return true;

        default:
            goto error;
        }
    }

    conn->buf->length = 0;
    conn->offset = 0;

    return true;

error:
    out = ov_sip_message_free(out);
    ov_sip_io_buffer_drop(self, socket);
    if (self && self->config.callback.failure)
        self->config.callback.failure(self->config.callback.userdata, socket);
    return false;
}

/*----------------------------------------------------------------------------*/

/* The bytes buffered for socket which are not parsed into a message yet,
 * -1 if the socket has no buffer (none yet, or dropped) */
static int64_t buffered(ov_sip_io_buffer *self, int socket) {

    intptr_t key = socket;
    const sip_conn_buf *conn = ov_dict_get(self->dict, (void *)key);

    if (!conn || !conn->buf)
        return -1;

    if (conn->offset >= conn->buf->length)
        return 0;

    return (int64_t)(conn->buf->length - conn->offset);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_io_buffer_push(ov_sip_io_buffer *self, int socket,
                           const ov_memory_pointer input) {

    if (!self || !self->dict || !input.start || (input.length == 0)) {
        if (self && self->config.callback.failure) {
            ov_sip_io_buffer_drop(self, socket);
            self->config.callback.failure(self->config.callback.userdata,
                                          socket);
        }
        return false;
    }

    /* Slice bursts to what is left of max_size besides the bytes buffered
     * so pipelined messages still stream through while no more than
     * max_size bytes are buffered for a socket. */
    const size_t max_size =
        ov_sip_message_config_init(self->config.message).buffer.max_size;

    if (0 == max_size)
        return sip_io_buffer_push_chunk(self, socket, input, max_size);

    size_t pos = 0;
    while (pos < input.length) {

        int64_t held = buffered(self, socket);

        /* Dropped by a callback (it found an error, or closed the
         * connection): the rest of the input is not parsed, it would go
         * to a new buffer of the socket. */
        if ((pos > 0) && (held < 0))
            return true;

        if (held < 0)
            held = 0;

        /* (A message without end at max_size is an error of the parser,
         * the buffer is dropped then: there is always some room.) */
        if ((uint64_t)held >= max_size) {
            ov_sip_io_buffer_drop(self, socket);
            if (self->config.callback.failure)
                self->config.callback.failure(self->config.callback.userdata,
                                              socket);
            return false;
        }

        size_t chunk = input.length - pos;
        if (chunk > max_size - (size_t)held)
            chunk = max_size - (size_t)held;

        ov_memory_pointer slice = {
            .start = input.start + pos,
            .length = chunk,
        };
        if (!sip_io_buffer_push_chunk(self, socket, slice, max_size))
            return false;

        pos += chunk;
    }

    return true;
}
