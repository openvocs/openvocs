/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_http_body.c
        @author         Markus Töpfer

        @date           2020-12-10

        Transfer-Encoding, chunked body, Content-Length, full message parsing and stream pop.

        ------------------------------------------------------------------------
*/
#include "ov_http_pointer_internal.h"

#include <inttypes.h>

#define OV_HTTP_MAX_TRAILERS 64

/*----------------------------------------------------------------------------*/

static bool validate_tranfer_encoding_grammar(const uint8_t *start,
                                              size_t length,
                                              ov_memory_pointer *transfer) {

    /*
     *  This function will parse the transfer encoding and check if the
     *  transfer encoding is valid for the grammar.
     *
     *  If transfer is handover, the transfer encoding will be set.
     *  If the transfer encoding is a transfer extension, the grammar will be
     *  checked, but any transfer-parameter MUST be parsed using some other
     *  function. (Grammar check only)
     *
     *  transfer-extension = token *( OWS ";" OWS transfer-parameter )
     *  transfer-parameter = token BWS "=" BWS ( token / quoted-string )
     *
     *  All lengths are counted from start and nothing behind length is
     *  read: the name, the keys and the values followed by some other
     *  parameter were taken one byte too short before, so a key of one
     *  byte was refused and "gzip;a=b" had the name "gzi".
     */

    if (!start || (0 == length))
        goto error;

    const uint8_t *end = start + length;
    const uint8_t *delimiter = memchr(start, ';', length);

    if (!delimiter) {

        if (!ov_http_i_is_token_string(start, length))
            goto error;

        if (transfer) {
            transfer->start = start;
            transfer->length = length;
        }

        return true;
    }

    if (delimiter == start)
        goto error;

    const uint8_t *ptr = NULL;
    const uint8_t *last = delimiter;

    while ((last > start) && ov_http_i_is_whitespace(last[-1]))
        last--;

    if (!ov_http_i_is_token_string(start, (size_t)(last - start)))
        goto error;

    if (transfer) {
        transfer->start = start;
        transfer->length = (size_t)(last - start);
    }

    while (delimiter) {

        // offset intro whitespace

        ptr = delimiter + 1;

        while ((ptr < end) && ov_http_i_is_whitespace(*ptr))
            ptr++;

        if (ptr == end)
            goto error;

        // find key value delimiter

        delimiter = memchr(ptr, '=', (size_t)(end - ptr));
        if (!delimiter)
            goto error;

        // offset key outro BWS

        last = delimiter;
        while ((last > ptr) && ov_http_i_is_whitespace(last[-1]))
            last--;

        // key MUST be token
        if (!ov_http_i_is_token_string(ptr, (size_t)(last - ptr)))
            goto error;

        ptr = delimiter + 1;

        // offset value intro BWS

        while ((ptr < end) && ov_http_i_is_whitespace(*ptr))
            ptr++;

        if (ptr == end)
            goto error;

        delimiter = memchr(ptr, ';', (size_t)(end - ptr));

        last = end;

        if (delimiter) {

            // offset outro white space of the value in front of ;

            last = delimiter;
            while ((last > ptr) && ov_http_i_is_whitespace(last[-1]))
                last--;
        }

        // val MUST be token or quoted string
        if (!ov_http_i_is_token_string(ptr, (size_t)(last - ptr)))
            if (!ov_http_i_is_quoted_string(ptr, (size_t)(last - ptr)))
                goto error;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_http_parser_state ov_http_pointer_parse_transfer_encodings(
    const ov_http_message *msg, ov_memory_pointer *array, size_t array_size) {

    if (!msg || !array)
        goto error;

    size_t index_header = 0;
    size_t index_array = 0;

    // clear the array
    for (size_t i = 0; i < array_size; i++) {
        array[i] = (ov_memory_pointer){0};
    }

    const ov_http_header *header =
        ov_http_header_get_next(msg->header, msg->config.header.capacity,
                                &index_header, OV_HTTP_KEY_TRANSFER_ENCODING);

    if (!header)
        return OV_HTTP_PARSER_ABSENT;

    /* Each item is set with its whole length, without the whitespace
     * around it. The items were set one byte too short ("gzip, chunked"
     * gave "gzi" and "chunke"), and the byte behind the value was read. */

    const uint8_t *ptr = NULL;
    const uint8_t *end = NULL;
    const uint8_t *comma = NULL;
    const uint8_t *last = NULL;

    while (header) {

        ptr = header->value.start;
        end = ptr + header->value.length;

        if (!ptr || (ptr == end))
            goto error;

        while (true) {

            // offset intro whitespace
            while ((ptr < end) && ov_http_i_is_whitespace(*ptr))
                ptr++;

            // nothing, or nothing behind some comma ?
            if (ptr == end)
                goto error;

            comma = memchr(ptr, ',', (size_t)(end - ptr));

            last = end;
            if (comma)
                last = comma;

            // offset outro whitespace
            while ((last > ptr) && ov_http_i_is_whitespace(last[-1]))
                last--;

            // comma only ?
            if (last == ptr)
                goto error;

            if (index_array >= array_size)
                return OV_HTTP_PARSER_OOB;

            array[index_array].start = ptr;
            array[index_array].length = (size_t)(last - ptr);

            if (!validate_tranfer_encoding_grammar(
                    array[index_array].start, array[index_array].length, NULL))
                goto error;

            index_array++;

            if (!comma)
                break;

            ptr = comma + 1;
        }

        header =
            ov_http_header_get_next(msg->header, msg->config.header.capacity,
                                    &index_header,
                                    OV_HTTP_KEY_TRANSFER_ENCODING);
    }

    return OV_HTTP_PARSER_SUCCESS;

error:
    return OV_HTTP_PARSER_ERROR;
}

/*----------------------------------------------------------------------------*/

static const uint8_t *skip_bad_whitespace(const uint8_t *ptr,
                                          const uint8_t *end) {

    while ((ptr < end) && ov_http_i_is_whitespace(*ptr))
        ptr++;

    return ptr;
}

/*----------------------------------------------------------------------------*/

static const uint8_t *chunk_extension_token_end(const uint8_t *ptr,
                                                const uint8_t *end) {

    /* A token ends at one of the delimiters of the chunk extension, what
     * is in front of it is checked as token by the caller. */

    while (ptr < end) {

        if ((';' == *ptr) || ('=' == *ptr) || ov_http_i_is_whitespace(*ptr))
            break;

        ptr++;
    }

    return ptr;
}

/*----------------------------------------------------------------------------*/

static bool check_chunk_extension_grammar(const uint8_t *start, size_t size) {

    /*
     *  Here we do have some chunk extension in use and check if they
     *  are valid in terms of grammar.
     *
     *  RFC 9112 7.1.1
     *
     *  chunk-ext      = *( BWS ";" BWS chunk-ext-name
     *                      [ BWS "=" BWS chunk-ext-val ] )
     *  chunk-ext-name = token
     *  chunk-ext-val  = token / quoted-string
     *
     *  The value is optional. BWS is whitespace a sender MUST NOT
     *  generate, but a recipient MUST accept. A quoted string may contain
     *  ; and =, so the extensions cannot be split at these in advance.
     */

    if (!start)
        goto error;

    if (size < 1)
        goto error;

    const uint8_t *end = start + size;
    const uint8_t *ptr = start;
    const uint8_t *item = NULL;

    while (ptr < end) {

        ptr = skip_bad_whitespace(ptr, end);

        if ((ptr == end) || (*ptr != ';'))
            goto error;

        item = skip_bad_whitespace(ptr + 1, end);
        ptr = chunk_extension_token_end(item, end);

        if (!ov_http_i_is_token_string(item, (size_t)(ptr - item)))
            goto error;

        /* Whitespace behind the name belongs to the = of this extension
         * or to the ; of the next one, the loop takes it in the latter
         * case (and refuses it at the end of the line). */

        item = skip_bad_whitespace(ptr, end);

        if ((item == end) || (*item != '='))
            continue;

        item = skip_bad_whitespace(item + 1, end);

        if (item == end)
            goto error;

        if ('"' != *item) {

            ptr = chunk_extension_token_end(item, end);

            if (!ov_http_i_is_token_string(item, (size_t)(ptr - item)))
                goto error;

            continue;
        }

        // closing quote, which is not the one of a quoted-pair
        ptr = item + 1;

        while ((ptr < end) && ('"' != *ptr)) {

            if ('\\' == *ptr)
                ptr++;

            ptr++;
        }

        if (ptr >= end)
            goto error;

        ptr++;

        if (!ov_http_i_is_quoted_string(item, (size_t)(ptr - item)))
            goto error;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static ov_http_parser_state parse_chunk_size_line(const ov_http_message *msg,
                                                  const uint8_t *start,
                                                  size_t length,
                                                  uint64_t *chunk_size,
                                                  const uint8_t **next) {

    /*
     *  chunk-size [ chunk-ext ] CRLF
     *
     *  On success *next points behind the CRLF, which is within length.
     */

    OV_ASSERT(msg);
    OV_ASSERT(start);
    OV_ASSERT(chunk_size);
    OV_ASSERT(next);

    size_t max = msg->config.header.max_bytes_line;

    if (0 == length)
        return OV_HTTP_PARSER_PROGRESS;

    const uint8_t *lineend = memchr(start, '\r', length);

    if (!lineend) {

        // a line without end MUST NOT grow without limit
        if ((0 != max) && (length > max))
            goto error;

        // nothing but hex digits and extensions may come up to here
        if (!isxdigit(start[0]))
            goto error;

        return OV_HTTP_PARSER_PROGRESS;
    }

    if ((0 != max) && ((size_t)(lineend - start) > max))
        goto error;

    uint8_t *end = NULL;

    int64_t size = ov_string_parse_hex_digits(
        (char *)start, (uint64_t)(lineend - start), (char **)&end);

    if (size < 0)
        goto error;

    // 1*HEXDIG
    if (!end || (end == start))
        goto error;

    /* Whatever follows the size is the chunk extension, which may start
     * with whitespace in front of its ; */

    if (end != lineend) {

        if (!check_chunk_extension_grammar(end, ((size_t)(lineend - end))))
            goto error;
    }

    // check for full lineend \r\n
    if (length - (size_t)(lineend - start) < 2)
        return OV_HTTP_PARSER_PROGRESS;

    if (lineend[1] != '\n')
        goto error;

    *chunk_size = (uint64_t)size;
    *next = lineend + 2;

    return OV_HTTP_PARSER_SUCCESS;
error:
    return OV_HTTP_PARSER_ERROR;
}

/*----------------------------------------------------------------------------*/

static size_t body_limit(const ov_http_message *msg) {

    if (0 == msg->config.body.max_bytes)
        return OV_HTTP_DEFAULT_MAX_BODY_BYTES;

    return msg->config.body.max_bytes;
}

/*----------------------------------------------------------------------------*/

static size_t chunk_limit(const ov_http_message *msg) {

    size_t max = body_limit(msg);

    if ((0 != msg->config.chunk.max_bytes) &&
        (msg->config.chunk.max_bytes < max))
        max = msg->config.chunk.max_bytes;

    return max;
}

/*----------------------------------------------------------------------------*/

static bool progress_valid(const ov_http_message *msg,
                           const ov_http_parser_progress *progress) {

    /* The progress is used for the buffer and body it was made for only,
     * and never points behind the content of the buffer. */

    if (!progress || !progress->buffer || (progress->buffer != msg->buffer))
        return false;

    size_t body_offset = (size_t)(msg->body.start - msg->buffer->start);

    if ((0 == progress->body_offset) || (progress->body_offset != body_offset))
        return false;

    size_t open = msg->buffer->length - body_offset;

    if (progress->offset > open)
        return false;

    if (progress->first_set &&
        ((progress->first_offset > progress->offset) ||
         (progress->first_length > progress->offset - progress->first_offset)))
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

static ov_http_parser_state parse_chunked(ov_http_message *msg,
                                          uint8_t **next,
                                          ov_http_parser_progress *progress) {

    if (!msg || !next || !msg->body.start || !msg->buffer ||
        !msg->buffer->start)
        goto error;

    if (msg->body.start < msg->buffer->start)
        goto error;

    if ((size_t)(msg->body.start - msg->buffer->start) > msg->buffer->length)
        goto error;

    /*
        chunked-body   = *chunk
                          last-chunk
                          trailer-part
                          CRLF

         chunk          = chunk-size [ chunk-ext ] CRLF
                          chunk-data CRLF
         chunk-size     = 1*HEXDIG
         last-chunk     = 1*("0") [ chunk-ext ] CRLF

         chunk-data     = 1*OCTET ; a sequence of chunk-size octets

         trailer-part   = *( header-field CRLF )

        The whole chunked body belongs to ONE message: all chunks up to the
        last chunk, the trailer part and the final CRLF are parsed here.
        SUCCESS is returned once the final CRLF is contained in the buffer,
        PROGRESS as long as some byte of it is missing.

        One chunk was parsed only: the chunks behind the first one were
        handed out as the next message (and refused as such), and the two
        bytes behind the last chunk were skipped without a look at them,
        even if they were not received yet, so next pointed behind the
        buffer.

        The body (as received) is limited to config.body.max_bytes, each
        chunk to config.chunk.max_bytes. A body beyond is an error once it
        is announced by some chunk size line or received, so a peer cannot
        keep the parser in PROGRESS without limit.

        With progress (of ov_http_message_pop_resume) the parsing goes on
        where it ended with PROGRESS for the same buffer: the chunks before
        were parsed already. Without, each call parsed all chunks from the
        start again, quadratic for many small chunks in many reads.

        On success:

        msg->body   covers the whole chunked body as received
                    (chunk size lines, chunk data, trailer and final CRLF)
        msg->chunk  covers the data of the first chunk
                    (length 0 if the body consists of the last chunk only)
        *next       points behind the final CRLF, never behind the content
                    of the buffer
    */

    const uint8_t *end = msg->buffer->start + msg->buffer->length;
    const uint8_t *ptr = msg->body.start;

    const size_t max_body = body_limit(msg);
    const size_t max_chunk = chunk_limit(msg);

    ov_memory_pointer first = {0};
    bool first_set = false;
    bool trailer = false;
    size_t trailer_lines = 0;

    // progress_valid() refuses NULL too: said here for the analyzer
    if (progress && progress_valid(msg, progress)) {

        ptr = msg->body.start + progress->offset;
        trailer = progress->trailer;
        trailer_lines = progress->trailer_lines;
        first_set = progress->first_set;

        if (first_set) {
            first.start = msg->body.start + progress->first_offset;
            first.length = progress->first_length;
        }

    } else if (progress) {

        *progress = (ov_http_parser_progress){0};
    }

    uint64_t chunk_size = 0;
    size_t need = 0;
    ov_http_parser_state state = OV_HTTP_PARSER_ERROR;

    while (!trailer) {

        const uint8_t *data = NULL;

        state = parse_chunk_size_line(msg, ptr, (size_t)(end - ptr),
                                      &chunk_size, &data);

        if (OV_HTTP_PARSER_PROGRESS == state)
            goto progress;

        if (OV_HTTP_PARSER_SUCCESS != state)
            return state;

        OV_ASSERT(data);
        OV_ASSERT(data <= end);

        if (!first_set) {
            first.start = data;
            first.length = (size_t)chunk_size;
            first_set = true;
        }

        if (0 == chunk_size) {
            ptr = data;
            trailer = true;
            break;
        }

        if (chunk_size > max_chunk) {
            ov_log_error("HTTP chunk of %" PRIu64 " bytes above the max of "
                         "%zu bytes",
                         chunk_size, max_chunk);
            goto beyond;
        }

        /* Refused with the size line: the chunk data and its CRLF would
         * exceed the max of the body. (chunk size <= max_chunk, no wrap) */

        size_t used = (size_t)(data - msg->body.start);

        if ((used > max_body) || (chunk_size + 2 > max_body - used)) {
            ov_log_error("HTTP chunked body above the max of %zu bytes",
                         max_body);
            goto beyond;
        }

        // chunk-data CRLF
        if ((uint64_t)(end - data) < chunk_size + 2) {

            // (below max_body, see above)
            need = (size_t)(data - msg->buffer->start) + (size_t)chunk_size + 2;
            goto progress;
        }

        if (data[chunk_size] != '\r')
            goto error;

        if (data[chunk_size + 1] != '\n')
            goto error;

        // chunk complete, continue behind it the next time
        ptr = data + chunk_size + 2;
    }

    /* Last chunk done, trailer-part and final CRLF */

    while (true) {

        size_t open = (size_t)(end - ptr);

        if (0 == open)
            goto progress;

        if ('\r' == ptr[0]) {

            if (open < 2)
                goto progress;

            if ('\n' != ptr[1])
                goto error;

            ptr += 2;
            break;
        }

        ov_http_header field = {0};
        uint8_t *nxt = NULL;

        state = ov_http_pointer_parse_header_line(
            ptr, open, &field, (uint32_t)msg->config.header.max_bytes_line, &nxt);

        if (OV_HTTP_PARSER_PROGRESS == state)
            goto progress;

        if (OV_HTTP_PARSER_SUCCESS != state)
            return state;

        if (!nxt || (nxt <= ptr) || (nxt > end))
            goto error;

        if (++trailer_lines > OV_HTTP_MAX_TRAILERS) {
            ov_log_error("HTTP chunked trailer lines exceed limit of %d",
                         OV_HTTP_MAX_TRAILERS);
            goto error;
        }

        ptr = nxt;

        if ((size_t)(ptr - msg->body.start) > max_body)
            goto too_large;
    }

    OV_ASSERT(ptr <= end);

    if ((size_t)(ptr - msg->body.start) > max_body)
        goto too_large;

    if (progress)
        *progress = (ov_http_parser_progress){0};

    msg->chunk = first;
    msg->body.length = (size_t)(ptr - msg->body.start);
    *next = (uint8_t *)ptr;

    return OV_HTTP_PARSER_SUCCESS;

progress:

    /* All bytes behind the header belong to the body as long as it is not
     * complete. */

    if ((size_t)(end - msg->body.start) > max_body)
        goto too_large;

    if (progress) {

        *progress = (ov_http_parser_progress){
            .buffer = msg->buffer,
            .body_offset = (size_t)(msg->body.start - msg->buffer->start),
            .offset = (size_t)(ptr - msg->body.start),
            .first_set = first_set,
            .trailer = trailer,
            .trailer_lines = trailer_lines,

            /* Nothing to be parsed before the chunk is there, or a line is
             * completed: with each byte of it the whole head was parsed */
            .need = need,
            .line_start = (size_t)(ptr - msg->buffer->start),
            .scanned = msg->buffer->length,
        };

        if (first_set) {
            progress->first_offset =
                (size_t)(first.start - msg->body.start);
            progress->first_length = first.length;
        }
    }

    return OV_HTTP_PARSER_PROGRESS;

too_large:
    ov_log_error("HTTP chunked body above the max of %zu bytes", max_body);
beyond:
    if (progress)
        *progress = (ov_http_parser_progress){.limit = OV_HTTP_LIMIT_BODY};
    return OV_HTTP_PARSER_ERROR;
error:
    if (progress)
        *progress = (ov_http_parser_progress){0};
    return OV_HTTP_PARSER_ERROR;
}

/*----------------------------------------------------------------------------*/

static bool is_chunked(const ov_memory_pointer *name) {

    /* Exact match without case. The length of the input was used for the
     * compare, so "c" or "chunke" was chunked too. */

    static const char *chunked = OV_HTTP_CHUNKED;

    if (!name || !name->start)
        return false;

    if (name->length != strlen(chunked))
        return false;

    return (0 == strncasecmp(chunked, (char *)name->start, name->length));
}

/*----------------------------------------------------------------------------*/

static ov_http_parser_state
parse_with_transfer(ov_http_message *msg, uint8_t **next,
                    ov_http_parser_progress *progress) {

    OV_ASSERT(msg);
    OV_ASSERT(next);

    /* The array is of some size which is not 0 and has a limit, whatever
     * the config says. */

    size_t max = msg->config.transfer.max;

    if (0 == max)
        max = IMPL_DEFAULT_MAX_TRANSFER;

    if (max > IMPL_MAX_TRANSFER_LIMIT)
        max = IMPL_MAX_TRANSFER_LIMIT;

    ov_memory_pointer array[max];
    memset(array, 0, max * sizeof(ov_memory_pointer));

    ov_http_parser_state state =
        ov_http_pointer_parse_transfer_encodings(msg, array, max);

    switch (state) {

    case OV_HTTP_PARSER_SUCCESS:
        break;

    case OV_HTTP_PARSER_OOB:

        ov_log_error("HTTP header with more than %zu transfer "
                     "encodings is not supported",
                     max);

        goto error;

    default:
        goto error;
    }

    /* RFC 9112 Section 6.3: only "chunked" transfer coding is implemented;
     * reject any unsupported transfer coding (including prefixes such as
     * "gzip, chunked") rather than silently ignoring them. */

    size_t items = 0;
    ov_memory_pointer name = {0};

    for (items = 0; items < max; items++) {

        if (0 == array[items].start)
            break;
    }

    if (1 != items)
        goto error;

    if (!validate_tranfer_encoding_grammar(array[0].start, array[0].length,
                                           &name))
        goto error;

    if (!is_chunked(&name) || (array[0].length != name.length))
        goto error;

    /*
     *  We do have at least one transfer encoding parsed,
     *  and the last applied encoding is chunked.
     */

    return parse_chunked(msg, next, progress);
error:
    return OV_HTTP_PARSER_ERROR;
}

/*----------------------------------------------------------------------------*/

static bool parse_content_length(const ov_http_header *header, size_t *out) {

    /*
     *  Content-Length = 1*DIGIT
     *
     *  Digits only, with optional whitespace around them, and of a value a
     *  size_t holds. strtol was used: it took a sign ("-5" became a body of
     *  nearly SIZE_MAX bytes with next in front of the body), and it took
     *  the digits of the body for an empty value, as the line ends in front
     *  of them are whitespace to it.
     */

    if (!header || !header->value.start || !out)
        return false;

    const uint8_t *ptr = header->value.start;
    const uint8_t *end = ptr + header->value.length;

    while ((ptr < end) && ov_http_i_is_whitespace(*ptr))
        ptr++;

    while ((end > ptr) && ov_http_i_is_whitespace(end[-1]))
        end--;

    if (ptr == end)
        return false;

    size_t number = 0;

    for (; ptr < end; ptr++) {

        if ((*ptr < '0') || (*ptr > '9'))
            return false;

        size_t digit = (size_t)(*ptr - '0');

        if (number > (SIZE_MAX - digit) / 10)
            return false;

        number = number * 10 + digit;
    }

    *out = number;
    return true;
}

/*----------------------------------------------------------------------------*/

static ov_http_parser_state parse_body(ov_http_message *msg, uint8_t **next,
                                       ov_http_parser_progress *progress) {

    if (!msg || !next || !*next || !msg->buffer || !msg->buffer->start)
        goto error;

    if (*next < msg->buffer->start)
        goto error;

    if ((size_t)(*next - msg->buffer->start) > msg->buffer->length)
        goto error;

    msg->body.start = *next;
    msg->body.length = 0;
    msg->chunk = (ov_memory_pointer){0};

    const ov_http_header *content_length = NULL;
    const ov_http_header *transfer_encoding = NULL;

    size_t index_content = 0;
    size_t index_transfer = 0;

    content_length =
        ov_http_header_get_next(msg->header, msg->config.header.capacity,
                                &index_content, OV_HTTP_KEY_CONTENT_LENGTH);
    transfer_encoding =
        ov_http_header_get_next(msg->header, msg->config.header.capacity,
                                &index_transfer, OV_HTTP_KEY_TRANSFER_ENCODING);

    if (transfer_encoding) {

        /* RFC 9112 §6.1 / §6.3: Transfer-Encoding is not defined for HTTP/1.0
         * (or earlier); reject to prevent HTTP request smuggling. */
        if ((msg->version.major < 1) ||
            ((1 == msg->version.major) && (0 == msg->version.minor)))
            goto error;

        // content_length and transfer_encoding in parallel is not allowed
        if (content_length)
            goto error;

        return parse_with_transfer(msg, next, progress);

    } else if (content_length) {

        // We do not support multiple content_length header
        if (ov_http_header_get_next(msg->header, msg->config.header.capacity,
                                    &index_content, OV_HTTP_KEY_CONTENT_LENGTH))
            goto error;

        size_t length = 0;

        if (!parse_content_length(content_length, &length))
            goto error;

        // refused at once, the body is not waited for
        if (length > body_limit(msg)) {
            ov_log_error("HTTP Content-Length %zu above the max of %zu bytes",
                         length, body_limit(msg));
            if (progress)
                progress->limit = OV_HTTP_LIMIT_BODY;
            goto error;
        }

        msg->body.length = length;

        // check if the buffer contains enough unparsed bytes
        size_t offset = (size_t)(msg->body.start - msg->buffer->start);
        size_t open = msg->buffer->length - offset;

        if (open < length) {
            // not parsed again before all of it is there
            if (progress)
                progress->need = offset + length;
            return OV_HTTP_PARSER_PROGRESS;
        }

        *next = (uint8_t *)msg->body.start + length;

    } else {

        // No length or transfer header present
        msg->body.start = NULL;
        msg->body.length = 0;
    }

    return OV_HTTP_PARSER_SUCCESS;
error:
    return OV_HTTP_PARSER_ERROR;
}

/*----------------------------------------------------------------------------*/

/* A request whose line is no valid one: is it the URI which is too long? */
/* Length of a complete status line without its CRLF, next as returned by
 * ov_http_pointer_parse_status_line (after the CRLF) */
static size_t status_line_length(const uint8_t *start, const uint8_t *next) {

    size_t len = (size_t)(next - start);
    return (len >= 2) ? (len - 2) : 0;
}

/*----------------------------------------------------------------------------*/

static bool is_uri_too_long(const ov_buffer *buffer, size_t max_method) {

    const uint8_t *end = buffer->start + buffer->length;
    const uint8_t *ptr = memchr(buffer->start, ' ', buffer->length);

    if (!ptr || ((0 != max_method) &&
                 ((size_t)(ptr - buffer->start) > max_method)) ||
        !ov_http_i_is_token_string(buffer->start,
                                   (size_t)(ptr - buffer->start)))
        return false;

    const uint8_t *uri = ++ptr;

    while ((ptr < end) && (' ' != *ptr) && ('\r' != *ptr) && ('\n' != *ptr))
        ptr++;

    return (ptr - uri) > OV_HTTP_MAX_URI_BYTES;
}

/*----------------------------------------------------------------------------*/

/* Is the body with chunks, which was parsed in part already, still not
 * complete? The head was parsed again with each chunk which arrived. */
static bool is_chunked_body_open(const ov_buffer *buffer,
                                 const ov_http_message_config *config,
                                 ov_http_parser_progress *progress) {

    if (!progress || (buffer != progress->buffer) ||
        (0 == progress->body_offset) ||
        (progress->body_offset > buffer->length))
        return false;

    ov_http_message msg = {.magic_byte = OV_HTTP_MESSAGE_MAGIC_BYTE,
                           .config = ov_http_message_config_init(*config),
                           .buffer = (ov_buffer *)buffer,
                           .body.start = buffer->start + progress->body_offset};

    ov_http_parser_progress next_progress = *progress;
    uint8_t *next = NULL;

    // (complete or wrong: to be parsed with its head)
    if (OV_HTTP_PARSER_PROGRESS != parse_chunked(&msg, &next, &next_progress))
        return false;

    *progress = next_progress;
    return true;
}

/*----------------------------------------------------------------------------*/

/* A start line of HTTP/1.x with a status code of 100 to 599 (RFC 9110 15).
 * Messages received (strict) are checked, the ones built are not: the
 * builder makes any version, and any code of 3 digits. */
static bool start_line_valid(const ov_http_message *msg) {

    if (1 != msg->version.major)
        return false;

    // (a status line of code 000 has a code of 0 too, as a request)
    if (msg->request.method.start)
        return true;

    return (msg->status.code >= 100) && (msg->status.code <= 599);
}

/*----------------------------------------------------------------------------*/

static ov_http_parser_state parse_message(ov_http_message *msg, uint8_t **next,
                                          ov_http_parser_progress *progress,
                                          bool strict) {

    if (!msg)
        goto error;

    if (!msg->buffer)
        goto error;

    uint8_t *nxt = NULL;

    if (!msg->buffer->start)
        goto error;

    if (msg->buffer->length == 0)
        goto error;

    /* A message of a caller, with a config which was not initialised (the
     * create and pop functions do): limits of 0 are the defaults here as
     * well, without them a line had no limit. The capacity is the size of
     * the header array of the message and stays as it is. */
    {
        const size_t capacity = msg->config.header.capacity;
        msg->config = ov_http_message_config_init(msg->config);
        msg->config.header.capacity = capacity;
    }

    // try to parse the startline and switch between state and request
    ov_http_parser_state state = ov_http_pointer_parse_status_line(
        msg->buffer->start, msg->buffer->length, &msg->status, &msg->version,
        &nxt);

    bool request_line = false;

    switch (state) {

    case OV_HTTP_PARSER_PROGRESS:
        break;

    case OV_HTTP_PARSER_SUCCESS:
        break;

    default:

        request_line = true;
        state = ov_http_pointer_parse_request_line(
            msg->buffer->start, msg->buffer->length, &msg->request,
            &msg->version, (uint32_t)msg->config.header.max_bytes_method_name, &nxt);

        if (progress && (OV_HTTP_PARSER_ERROR == state) &&
            is_uri_too_long(msg->buffer,
                            msg->config.header.max_bytes_method_name))
            progress->limit = OV_HTTP_LIMIT_URI;
    }

    switch (state) {

    case OV_HTTP_PARSER_PROGRESS:
        /* An incomplete request line is bounded by the parser itself (the
         * method by max_bytes_method_name, the URI by OV_HTTP_MAX_URI_BYTES,
         * answered with 414, then the version): the line limit is not applied
         * to it, as it is not to a complete one. Otherwise a URI close to
         * the limit was accepted or refused (431) depending on how the line
         * was split by TCP. */
        if (!request_line && (msg->config.header.max_bytes_line > 0) &&
            (msg->buffer->length >
             msg->config.header.max_bytes_line +
                 (('\r' == msg->buffer->start[msg->buffer->length - 1]) ? 1
                                                                        : 0)))
            goto error;
        return OV_HTTP_PARSER_PROGRESS;

    case OV_HTTP_PARSER_SUCCESS:
        /* A complete status line has the same limit as an incomplete one
         * (above): else a line beyond it was accepted or refused depending
         * on how it was split by TCP. */
        if (!request_line && (msg->config.header.max_bytes_line > 0) && nxt &&
            (status_line_length(msg->buffer->start, nxt) >
             msg->config.header.max_bytes_line))
            goto error;
        break;

    default:
        goto error;
    }

    if (strict && !start_line_valid(msg))
        goto error;

    OV_ASSERT(nxt);

    state = ov_http_pointer_parse_header(
        nxt, msg->buffer->length - ((size_t)(nxt - msg->buffer->start)), msg->header,
        msg->config.header.capacity, (uint32_t)msg->config.header.max_bytes_line, &nxt);

    /* It is parsed again with each line (and each chunk) which arrives */

    const size_t head = (OV_HTTP_PARSER_SUCCESS == state)
                            ? (size_t)(nxt - msg->buffer->start)
                            : msg->buffer->length;

    if (((OV_HTTP_PARSER_SUCCESS == state) ||
         (OV_HTTP_PARSER_PROGRESS == state)) &&
        (head > msg->config.header.max_bytes)) {
        ov_log_error("HTTP head of more than %zu bytes",
                     msg->config.header.max_bytes);
        goto error;
    }

    switch (state) {

    case OV_HTTP_PARSER_PROGRESS:
        return OV_HTTP_PARSER_PROGRESS;

    case OV_HTTP_PARSER_SUCCESS:
        break;

    case OV_HTTP_PARSER_OOB:

        ov_log_error("HTTP header OOB with %zu max config header fields,"
                     " cannot parse header",
                     msg->config.header.capacity);
        goto error;

    default:
        goto error;
    }

    /* HEADER COMPLETE */

    state = parse_body(msg, &nxt, progress);

    switch (state) {

    case OV_HTTP_PARSER_PROGRESS:
        break;

    case OV_HTTP_PARSER_SUCCESS:
        break;

    default:
        goto error;
    }

    if (next)
        *next = nxt;

    return state;

error:
    if (next && msg && msg->buffer)
        *next = msg->buffer->start;

    return OV_HTTP_PARSER_ERROR;
}

/*----------------------------------------------------------------------------*/

ov_http_parser_state ov_http_pointer_parse_message(ov_http_message *msg,
                                                   uint8_t **next) {

    return parse_message(msg, next, NULL, false);
}

/*----------------------------------------------------------------------------*/

bool ov_http_message_body_until_close(const ov_http_message *msg) {

    if (!msg || (OV_HTTP_MESSAGE_MAGIC_BYTE != msg->magic_byte))
        return false;

    const uint32_t code = msg->status.code;

    // (requests, and responses which never have a body)
    if ((code < 200) || (204 == code) || (304 == code))
        return false;

    size_t index = 0;
    if (ov_http_header_get_next(msg->header, msg->config.header.capacity,
                                &index, OV_HTTP_KEY_CONTENT_LENGTH))
        return false;

    index = 0;
    if (ov_http_header_get_next(msg->header, msg->config.header.capacity,
                                &index, OV_HTTP_KEY_TRANSFER_ENCODING))
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

ov_http_message *ov_http_message_pop(ov_buffer **input,
                                     const ov_http_message_config *config,
                                     ov_http_parser_state *state) {

    return ov_http_message_pop_resume(input, config, NULL, state);
}

/*----------------------------------------------------------------------------*/

ov_http_message *
ov_http_message_pop_resume(ov_buffer **input,
                           const ov_http_message_config *config,
                           ov_http_parser_progress *progress,
                           ov_http_parser_state *state) {

    ov_http_message *msg = NULL;
    ov_buffer *new_buffer = NULL;
    ov_http_parser_state s = OV_HTTP_PARSER_ERROR;

    if (!input || !state || !config)
        goto error;

    /*
     *  On SUCCESS  the message returned owns the buffer of *input,
     *              *input is a new buffer with the trailing bytes or NULL.
     *  On PROGRESS *input is unchanged, the message returned (if any) has
     *              no buffer and is to be freed by the caller.
     *  On ERROR    NULL is returned, *state is set to ERROR and *input is
     *              unchanged and still owned by the caller.
     *
     *  *state was not set on error, so the state of some message before
     *  was seen by the caller, and a failure behind a parsed message freed
     *  the buffer *input still pointed to.
     */

    ov_buffer *buffer = *input;
    if (!ov_buffer_cast(buffer))
        goto error;

    if (!buffer->start || (0 == buffer->length)) {
        s = OV_HTTP_PARSER_PROGRESS;
        new_buffer = buffer;
        goto done;
    }

    if (progress)
        progress->limit = OV_HTTP_LIMIT_NONE;

    if (is_chunked_body_open(buffer, config, progress)) {
        s = OV_HTTP_PARSER_PROGRESS;
        new_buffer = buffer;
        goto done;
    }

    ov_http_message_config conf = ov_http_message_config_init(*config);

    if (conf.header.capacity >
        (SIZE_MAX - sizeof(ov_http_message)) / sizeof(ov_http_header))
        goto error;

    msg = calloc(1, sizeof(ov_http_message) +
                        conf.header.capacity * sizeof(ov_http_header));

    if (!msg)
        goto error;

    msg->magic_byte = OV_HTTP_MESSAGE_MAGIC_BYTE;
    msg->config = conf;
    msg->buffer = buffer;

    uint8_t *next = NULL;

    s = parse_message(msg, &next, progress, true);

    switch (s) {

    case OV_HTTP_PARSER_PROGRESS:
        msg->buffer = NULL;
        new_buffer = buffer;
        goto done;

    case OV_HTTP_PARSER_SUCCESS:
        /* The buffer goes with the message, a progress of it is done
         * (it is reset by a chunked body, but not by some other one). */
        if (progress)
            *progress = (ov_http_parser_progress){0};
        break;

    default:
        goto error;
    }

    if (!next || (next < buffer->start) ||
        ((size_t)(next - buffer->start) > buffer->length))
        goto error;

    if (next == buffer->start + buffer->length)
        goto done;

    size_t len = buffer->length - (size_t)(next - buffer->start);
    new_buffer = ov_buffer_create(len);

    if (!new_buffer)
        goto error;

    if (!ov_buffer_set(new_buffer, next, len))
        goto error;

    memset(next, 0, len);

    msg->buffer->length = ((size_t)(next - msg->buffer->start));

done:
    *state = s;
    *input = new_buffer;

    return msg;
error:
    if (state)
        *state = OV_HTTP_PARSER_ERROR;

    if (progress)
        *progress = (ov_http_parser_progress){.limit = progress->limit};

    // the buffer of the caller stays the buffer of the caller
    if (msg)
        msg->buffer = NULL;

    new_buffer = ov_buffer_free(new_buffer);
    msg = ov_http_message_free(msg);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static ov_http_message *message_alloc(const ov_http_message_config *config) {

    ov_http_message_config conf = ov_http_message_config_init(*config);

    if (conf.header.capacity >
        (SIZE_MAX - sizeof(ov_http_message)) / sizeof(ov_http_header))
        return NULL;

    ov_http_message *msg = calloc(1, sizeof(ov_http_message) +
                                         conf.header.capacity *
                                             sizeof(ov_http_header));
    if (!msg)
        return NULL;

    msg->magic_byte = OV_HTTP_MESSAGE_MAGIC_BYTE;
    msg->config = conf;
    return msg;
}

/*----------------------------------------------------------------------------*/

ov_http_message *ov_http_message_pop_at(const ov_buffer *input, size_t *offset,
                                        const ov_http_message_config *config,
                                        ov_http_parser_progress *progress,
                                        ov_http_parser_state *state) {

    ov_http_message *msg = NULL;
    ov_buffer *own = NULL;

    if (progress)
        progress->limit = OV_HTTP_LIMIT_NONE;

    if (state)
        *state = OV_HTTP_PARSER_ERROR;

    if (!ov_buffer_cast(input) || !input->start || !offset || !config ||
        !state || (*offset > input->length))
        goto error;

    if (*offset == input->length) {
        *state = OV_HTTP_PARSER_PROGRESS;
        return NULL;
    }

    /* At offset 0 the input itself, for the progress of a chunked body
     * (which belongs to the buffer), behind a view of the rest */

    ov_buffer view = {.magic_byte = OV_BUFFER_MAGIC_BYTE,
                      .start = input->start + *offset,
                      .length = input->length - *offset,
                      .capacity = 0};

    const ov_buffer *parsed = (0 == *offset) ? input : &view;

    if ((0 != *offset) && progress)
        *progress = (ov_http_parser_progress){0};

    /* A message is parsed from its start: parsed with each byte of an
     * incomplete one, a peer sending it byte by byte made that quadratic
     * (a request of 64 kB: 2 * 10^9 bytes parsed). It is parsed again
     * when all of a body of known length arrived, or - within the head -
     * a line was completed (or became too long, which is an error). */

    if ((0 == *offset) && progress) {

        if (0 != progress->need) {

            if (input->length < progress->need) {
                *state = OV_HTTP_PARSER_PROGRESS;
                return NULL;
            }

        } else if ((0 != progress->scanned) &&
                   (progress->scanned <= input->length) &&
                   (progress->line_start <= progress->scanned)) {

            const uint8_t *nl =
                memchr(input->start + progress->scanned, '\n',
                       input->length - progress->scanned);

            ov_http_message_config cfg = ov_http_message_config_init(*config);
            size_t max_line = cfg.header.max_bytes_line;

            if (!nl && !((0 != max_line) &&
                         (input->length - progress->line_start > max_line))) {

                progress->scanned = input->length;
                *state = OV_HTTP_PARSER_PROGRESS;
                return NULL;
            }

            /* Lines of the header completed: parsed again only with the
             * first line (the start line), the empty line which ends the
             * head, or a head larger than allowed. Else each line sent on
             * its own made the head parsed as often as it has lines. */
            if (nl && (0 != progress->line_start) &&
                (0 == progress->body_offset) &&
                !((0 != cfg.header.max_bytes) &&
                  (input->length > cfg.header.max_bytes))) {

                size_t start = progress->line_start;
                size_t lines = progress->head_lines;
                bool end = false;

                for (size_t i = progress->scanned; !end && (i < input->length);
                     i++) {

                    if ('\n' != input->start[i]) continue;

                    end = (i == start) ||
                          ((i == start + 1) && ('\r' == input->start[start])) ||
                          ((0 != max_line) && ((i - start + 1) > max_line));
                    start = i + 1;
                    lines++;
                }

                // (more lines than headers may be, or trailing incomplete line
                // exceeds max_line: parsed, which refuses it)
                if (!end && (0 != max_line) &&
                    ((input->length - start) > max_line))
                    end = true;

                if (!end && (0 != cfg.header.capacity) &&
                    (lines >= cfg.header.capacity))
                    end = true;

                if (!end) {
                    progress->head_lines = lines;
                    progress->line_start = start;
                    progress->scanned = input->length;
                    *state = OV_HTTP_PARSER_PROGRESS;
                    return NULL;
                }
            }
        }
    }

    if ((0 == *offset) && is_chunked_body_open(input, config, progress)) {
        *state = OV_HTTP_PARSER_PROGRESS;
        return NULL;
    }

    msg = message_alloc(config);
    if (!msg)
        goto error;

    msg->buffer = (ov_buffer *)parsed;

    uint8_t *next = NULL;
    ov_http_parser_progress behind = {0}; // not kept, but for limit
    ov_http_parser_state s =
        parse_message(msg, &next, (0 == *offset) ? progress : &behind, true);

    msg->buffer = NULL;

    if (OV_HTTP_PARSER_PROGRESS == s) {

        /* within the head (no chunked body in work, no length known):
         * where the line starts which is to be completed */
        if ((0 == *offset) && progress && (0 == progress->need) &&
            (0 == progress->body_offset)) {

            size_t i = input->length;
            size_t stop = (progress->scanned <= input->length)
                              ? progress->line_start
                              : 0;

            while ((i > stop) && ('\n' != input->start[i - 1]))
                i--;

            // (parsed with a line completed only: rarely counted)
            size_t lines = 0;
            for (size_t k = 0; k < i; k++)
                if ('\n' == input->start[k]) lines++;

            progress->line_start = i;
            progress->head_lines = lines;
            progress->scanned = input->length;
        }

        *state = s;
        return msg;
    }

    if (progress)
        *progress = (ov_http_parser_progress){
            .limit = (0 == *offset) ? progress->limit : behind.limit};

    if ((OV_HTTP_PARSER_SUCCESS != s) || !next || (next <= parsed->start) ||
        ((size_t)(next - parsed->start) > parsed->length))
        goto error;

    size_t length = (size_t)(next - parsed->start);

    /* The message within a buffer of its own, parsed again (from the
     * start) for the pointers of the message into it */

    own = ov_buffer_create(length);
    if (!own || !ov_buffer_set(own, parsed->start, length))
        goto error;

    msg->buffer = own;
    own = NULL;

    next = NULL;
    s = parse_message(msg, &next, NULL, true);

    if ((OV_HTTP_PARSER_SUCCESS != s) || (next != msg->buffer->start + length))
        goto error;

    *offset += length;
    *state = OV_HTTP_PARSER_SUCCESS;
    return msg;

error:
    if (progress)
        *progress = (ov_http_parser_progress){.limit = progress->limit};
    own = ov_buffer_free(own);
    msg = ov_http_message_free(msg);
    return NULL;
}
