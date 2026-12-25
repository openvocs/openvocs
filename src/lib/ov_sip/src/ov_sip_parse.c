/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_sip_parse.c
        @author         Markus Töpfer

        @date           2022-03-04

        SIP version, request/status line, header, body, message and stream buffer parser.

        ------------------------------------------------------------------------
*/
#include "ov_sip_pointer_internal.h"
#include "../include/ov_sip_header.h"

#include <ctype.h>


static ov_sip_parser_state parse_version(const uint8_t *buffer,
                                                   size_t length,
                                                   ov_sip_version *version) {

    if (!buffer || !version)
        goto error;

    if (0 == length)
        return OV_SIP_PARSER_PROGRESS;

    size_t size = length;

    // remove leading whitespace
    const uint8_t *ptr = ov_sip_i_skip_whitespace(buffer, &size);

    if (0 == size)
        return OV_SIP_PARSER_PROGRESS;

    /* size is what is left behind ptr, each byte is checked against size
     * before it is read. */

    size_t len = 4;
    if (len > size)
        len = size;

    if (0 != strncasecmp((char *)ptr, "SIP/", len))
        goto error;

    if (size < 5)
        return OV_SIP_PARSER_PROGRESS;

    if (!isdigit(ptr[4]))
        goto error;

    if (size < 6)
        return OV_SIP_PARSER_PROGRESS;

    if ('.' != ptr[5])
        goto error;

    if (size < 7)
        return OV_SIP_PARSER_PROGRESS;

    if (!isdigit(ptr[6]))
        goto error;

    version->major = ptr[4] - 48;
    version->minor = ptr[6] - 48;

    return OV_SIP_PARSER_SUCCESS;

error:
    return OV_SIP_PARSER_ERROR;
}

/*----------------------------------------------------------------------------*/

ov_sip_parser_state ov_sip_i_parse_status_line(const uint8_t *buffer,
                                                       size_t length,
                                                       ov_sip_status *status,
                                                       ov_sip_version *version,
                                                       uint8_t **next) {

    if (!buffer || !status || !version)
        goto error;

    const uint8_t *ptr = (uint8_t *)buffer;
    size_t size = length;

    // remove leading whitespace
    ptr = ov_sip_i_skip_whitespace(ptr, &size);

    ov_sip_parser_state state = parse_version(ptr, size, version);

    switch (state) {

    case OV_SIP_PARSER_PROGRESS:
        return OV_SIP_PARSER_PROGRESS;

    case OV_SIP_PARSER_SUCCESS:
        break;

    default:
        goto error;
    }

    if (7 == size)
        return OV_SIP_PARSER_PROGRESS;

    if (' ' != ptr[7])
        goto error;

    if (8 == size)
        return OV_SIP_PARSER_PROGRESS;

    size_t len = 3;
    if (len > size - 8)
        len = size - 8;

    for (size_t i = 0; i < len; i++) {

        if (!isdigit(ptr[8 + i]))
            goto error;
    }

    if (size < 12)
        return OV_SIP_PARSER_PROGRESS;

    if (' ' != ptr[11])
        goto error;

    if (size == 12)
        return OV_SIP_PARSER_PROGRESS;

    // parse code
    const uint8_t *start = ptr + 8;
    uint8_t *end = NULL;

    status->code = (uint32_t)(strtol((char *)start, (char **)&end, 10));
    if (!end)
        goto error;

    if (3 != (end - start))
        goto error;

    /* Status-Code = 3DIGIT (RFC 3261 25.1): 000 or the like would be a
     * response of code 0, which is taken for a request. 7xx .. 9xx are
     * parsed (the framing of the message is intact, a stream transport
     * skips just that message) and refused by ov_sip_message_validate
     * (RFC 3261 7.2, 21: 1xx .. 6xx). */
    if ((!isdigit(start[0])) || (!isdigit(start[1])) || (!isdigit(start[2])) ||
        (status->code < 100))
        goto error;

    // parse phrase
    start = ptr + 12;
    end = (uint8_t *)ov_string_find((char *)start, size - ((size_t)(start - ptr)),
                                    "\r\n", 2);
    if (!end)
        return OV_SIP_PARSER_PROGRESS;

    /* Reason-Phrase = *( ... ), it MAY be empty (RFC 3261 25.1) */

    if (end < start)
        goto error;

    len = ((size_t)(end - start));

    if (!ov_sip_i_is_reason_phrase(start, len))
        goto error;

    status->phrase.start = start;
    status->phrase.length = len;

    if (next)
        *next = end + 2;

    return OV_SIP_PARSER_SUCCESS;

error:
    return OV_SIP_PARSER_ERROR;
}


/*----------------------------------------------------------------------------*/

ov_sip_parser_state ov_sip_i_parse_request_line(
    const uint8_t *buffer, size_t length, ov_sip_request *request,
    ov_sip_version *version, uint32_t max_method_name, uint8_t **next) {

    // Request-Line   = Method SP Request-URI SP SIP-Version CRLF

    if (!buffer || !request)
        goto error;

    const uint8_t *ptr = buffer;
    uint8_t *end = NULL;
    const uint8_t *lineend =
        (uint8_t *)ov_string_find((char *)buffer, length, "\r", 1);

    size_t size = length;

    // remove leading whitespace
    ptr = ov_sip_i_skip_whitespace(ptr, &size);

    end = memchr(ptr, ' ', size);
    if (!end) {

        if (0 != max_method_name)
            if (size > max_method_name)
                goto error;

        if (lineend)
            goto error;

        return OV_SIP_PARSER_PROGRESS;

    } else {

        if (0 != max_method_name)
            if ((end - ptr) > max_method_name)
                goto error;

        if (lineend && ((lineend - buffer) < (end - buffer)))
            goto error;
    }

    if (end[0] != ' ')
        goto error;

    request->method.start = (uint8_t *)ptr;
    request->method.length = ((size_t)(end - ptr));

    if (!ov_sip_i_is_token_string(request->method.start, request->method.length))
        goto error;

    size = size - request->method.length - 1;
    ptr = end + 1;

    if (size < 1)
        return OV_SIP_PARSER_PROGRESS;

    end = memchr(ptr, ' ', size);
    if (!end) {

        if (size > PATH_MAX)
            goto error;

        if (lineend)
            goto error;

        return OV_SIP_PARSER_PROGRESS;

    } else {

        if ((end - ptr) > PATH_MAX)
            goto error;

        if (lineend && ((lineend - buffer) < (end - buffer)))
            goto error;
    }

    if (end[0] != ' ')
        goto error;

    request->uri.start = (uint8_t *)ptr;
    request->uri.length = ((size_t)(end - ptr));

    /* Request-URI = SIP-URI / SIPS-URI / absoluteURI (RFC 3261 25.1) */

    ov_sip_uri check_uri = {0};

    if (!ov_sip_uri_parse(request->uri, &check_uri))
        goto error;

    size = size - request->uri.length - 1;
    ptr = end + 1;

    if (size < 1)
        return OV_SIP_PARSER_PROGRESS;

    switch (parse_version(ptr, size, version)) {

    case OV_SIP_PARSER_PROGRESS:
        return OV_SIP_PARSER_PROGRESS;

    case OV_SIP_PARSER_SUCCESS:
        break;

    default:
        goto error;
    }

    if (size < 9)
        return OV_SIP_PARSER_PROGRESS;

    if (ptr[7] != '\r')
        goto error;

    if (ptr[8] != '\n')
        goto error;

    if (next)
        *next = (uint8_t *)ptr + 9;

    return OV_SIP_PARSER_SUCCESS;

error:
    return OV_SIP_PARSER_ERROR;
}



static ov_sip_parser_state parse_header_line(const uint8_t *buffer,
                                                       size_t length,
                                                       ov_sip_header *line,
                                                       uint32_t max,
                                                       uint8_t **next) {

    /*
     *      header-field   = field-name ":" OWS field-value OWS
     *
     *      field-name     = token
     *      field-value    = *( field-content / obs-fold )
     *      field-content  = field-vchar [ 1*( SP / HTAB ) field-vchar ]
     *      field-vchar    = VCHAR / obs-text
     *
     *      obs-fold       = CRLF 1*( SP / HTAB )
     *                     ; obsolete line folding
     *                     ; see Section 3.2.4
     *
     */

    if (!buffer || !line)
        goto error;

    const uint8_t *bufend = buffer + length;
    const uint8_t *ptr = buffer;
    uint8_t *end = NULL;
    const uint8_t *lineend =
        (uint8_t *)ov_string_find((char *)buffer, length, "\r", 1);

    if (lineend && (0 != max))
        if ((lineend - buffer) > max)
            goto error;

    size_t size = length;

    // remove leading whitespace
    ptr = ov_sip_i_skip_whitespace(ptr, &size);

    end = memchr(ptr, ':', size);
    if (!end) {

        if (lineend)
            goto error;

        if ((max != 0) && size > max)
            goto error;

        return OV_SIP_PARSER_PROGRESS;

    } else {

        if (lineend && ((lineend - buffer) < (end - buffer)))
            goto error;
    }

    if (end[0] != ':')
        goto error;

    line->name.start = ptr;
    line->name.length = ((size_t)(end - ptr));

    /* HCOLON = *( SP / HTAB ) ":" SWS, whitespace between the name and
     * the colon is no part of the name (RFC 3261 7.3.1, 25.1) */

    while ((line->name.length > 0) &&
           ov_sip_i_is_whitespace(line->name.start[line->name.length - 1]))
        line->name.length--;

    if (!ov_sip_i_is_token_string(line->name.start, line->name.length))
        goto error;

    /* size is ALWAYS what is left of the buffer behind ptr */

    ptr = end + 1;
    size = (size_t)(bufend - ptr);

    // remove optional whitespace
    ptr = ov_sip_i_skip_whitespace(ptr, &size);

    line->value.start = ptr;

    lineend = (uint8_t *)ov_string_find((char *)ptr, size, "\r\n", 2);
    if (!lineend) {

        if ((max != 0) && max < length)
            goto error;

        return OV_SIP_PARSER_PROGRESS;
    }

    while (true) {

        ptr = lineend + 2;
        size = (size_t)(bufend - ptr);

        /* The byte behind the lineend decides about obs-fold,
         * it MUST be received before it is read. */

        if (0 == size)
            return OV_SIP_PARSER_PROGRESS;

        if (!ov_sip_i_is_whitespace(*ptr))
            break;

        lineend = (uint8_t *)ov_string_find((char *)ptr, size, "\r\n", 2);
        if (!lineend) {
            if ((max != 0) && (max < length))
                goto error;
            return OV_SIP_PARSER_PROGRESS;
        }

        if ((max != 0) && ((size_t)(lineend - buffer) > max))
            goto error;
    }

    OV_ASSERT(lineend);

    /* Cut trailing whitespace, a value may be empty
     * (e.g. "Subject: \r\n"). LWS: a fold of whitespace only at the end
     * ("Subject: a\r\n \r\n") is cut as well, its CRLF is no field
     * content. Each CRLF within the value is one of a fold. */

    size_t value_length = (size_t)(lineend - line->value.start);

    while (value_length > 0) {

        const uint8_t c = line->value.start[value_length - 1];

        if (ov_sip_i_is_whitespace(c)) {
            value_length--;
        } else if (('\n' == c) && (value_length > 1) &&
                   ('\r' == line->value.start[value_length - 2])) {
            value_length -= 2;
        } else {
            break;
        }
    }

    line->value.length = value_length;

    if (!ov_sip_i_is_field_content(line->value.start, line->value.length))
        goto error;

    if (next)
        *next = (uint8_t *)lineend + 2;

    return OV_SIP_PARSER_SUCCESS;

error:
    if (next)
        *next = (uint8_t *)buffer;
    return OV_SIP_PARSER_ERROR;
}

/*----------------------------------------------------------------------------*/

static ov_sip_parser_state parse_header(const uint8_t *buffer, size_t length,
                             ov_sip_header *array, size_t array_size,
                             uint32_t max, uint8_t **next) {

    if (!buffer || !array)
        goto error;

    size_t size = length;
    const uint8_t *ptr = buffer;
    uint8_t *nxt = NULL;

    if (next)
        *next = (uint8_t *)buffer;

    size_t i = 0;
    ov_sip_parser_state state = OV_SIP_PARSER_ERROR;

    for (i = 0; i < array_size; i++) {

        state = parse_header_line(ptr, size, &array[i], max, &nxt);

        switch (state) {

        case OV_SIP_PARSER_SUCCESS:
            size -= (size_t)(nxt - ptr);
            ptr = nxt;
            continue;

        case OV_SIP_PARSER_PROGRESS:
            return state;

        default:
            break;
        }

        /* No more header line, check for \r\n */

        if (size == 0)
            return OV_SIP_PARSER_PROGRESS;

        if (size > 0)
            if (ptr[0] != '\r')
                goto error;

        if (size > 1) {

            if (ptr[1] != '\n')
                goto error;

            if (next)
                *next = nxt + 2;

            return OV_SIP_PARSER_SUCCESS;

        } else {

            return OV_SIP_PARSER_PROGRESS;
        }
    }

    /* All header fields are used. The header is complete (and not OOB),
     * if the empty line follows. */

    if (size == 0)
        return OV_SIP_PARSER_PROGRESS;

    if (ptr[0] != '\r')
        return OV_SIP_PARSER_OOB;

    if (size == 1)
        return OV_SIP_PARSER_PROGRESS;

    if (ptr[1] != '\n')
        goto error;

    if (next)
        *next = (uint8_t *)ptr + 2;

    return OV_SIP_PARSER_SUCCESS;

error:
    if (next)
        *next = (uint8_t *)buffer;
    return OV_SIP_PARSER_ERROR;
}

/*----------------------------------------------------------------------------*/

static size_t max_message_size(const ov_sip_message *msg) {

    if (0 == msg->config.buffer.max_size)
        return IMPL_DEFAULT_MAX_MESSAGE_SIZE;

    return msg->config.buffer.max_size;
}

/*----------------------------------------------------------------------------*/

static bool parse_content_length(const ov_sip_header *header, size_t max,
                                 size_t *out) {

    /* Content-Length = 1*DIGIT, no sign, no whitespace, not empty and
     * nothing read behind the value. */

    if (!header || !out)
        return false;

    if (!header->value.start || (0 == header->value.length))
        return false;

    size_t value = 0;

    for (size_t i = 0; i < header->value.length; i++) {

        uint8_t c = header->value.start[i];

        if ((c < '0') || (c > '9'))
            return false;

        size_t digit = c - '0';

        if (value > (SIZE_MAX - digit) / 10)
            return false;

        value = value * 10 + digit;

        if (value > max)
            return false;
    }

    *out = value;
    return true;
}

/*----------------------------------------------------------------------------*/

static ov_sip_parser_state parse_body(ov_sip_message *msg, uint8_t **next) {

    if (!msg || !next || !*next)
        goto error;

    msg->body.start = *next;

    const ov_sip_header *content_length = NULL;
    const ov_sip_header *compact = NULL;

    size_t index_content = 0;

    content_length =
        ov_sip_header_get_next(msg->header, msg->config.header.capacity,
                                &index_content, OV_SIP_CONTENT_LENGTH);

    // We do not support multiple content_length header
    if (content_length &&
        ov_sip_header_get_next(msg->header, msg->config.header.capacity,
                                &index_content, OV_SIP_CONTENT_LENGTH))
        goto error;

    index_content = 0;

    compact =
        ov_sip_header_get_next(msg->header, msg->config.header.capacity,
                                &index_content, OV_SIP_CONTENT_LENGTH_COMPACT);

    if (compact) {

        if (content_length)
            goto error;

        if (ov_sip_header_get_next(msg->header, msg->config.header.capacity,
                                    &index_content,
                                    OV_SIP_CONTENT_LENGTH_COMPACT))
            goto error;

        content_length = compact;
    }

    if (content_length) {

        size_t offset = (size_t)(msg->body.start - msg->buffer->start);
        size_t max = max_message_size(msg);

        if (offset > max)
            goto error;

        // the whole message MUST fit into the max message size
        size_t length = 0;

        if (!parse_content_length(content_length, max - offset, &length))
            goto error;

        msg->body.length = length;

        // check if the buffer contains enough unparsed bytes
        if (msg->buffer->length < (offset + length))
            return OV_SIP_PARSER_PROGRESS;

        *next = (uint8_t *)msg->body.start + msg->body.length;

    } else {

        // No length or transfer header present
        msg->body.start = NULL;
        msg->body.length = 0;
    }

    return OV_SIP_PARSER_SUCCESS;
error:
    return OV_SIP_PARSER_ERROR;
}

/*----------------------------------------------------------------------------*/

static ov_sip_parser_state parse_message(ov_sip_message *msg,
                                         uint8_t **next) {

    if (!msg)
        goto error;

    if (!msg->buffer)
        goto error;

    uint8_t *nxt = NULL;

    if (!msg->buffer->start)
        goto error;

    if (msg->buffer->length == 0)
        goto error;

    /* Empty lines in front of the start line are ignored
     * (RFC 3261 7.5), a CRLF of a keep alive (RFC 5626 3.5.1) is one */

    const uint8_t *begin = msg->buffer->start;
    size_t length = msg->buffer->length;

    while ((length >= 2) && ('\r' == begin[0]) && ('\n' == begin[1])) {
        begin += 2;
        length -= 2;
    }

    if ((0 == length) || ((1 == length) && ('\r' == begin[0])))
        return OV_SIP_PARSER_PROGRESS;

    // try to parse the startline and switch between state and request
    ov_sip_parser_state state = ov_sip_i_parse_status_line(
        begin, length, &msg->status, &msg->version, &nxt);

    switch (state) {

    case OV_SIP_PARSER_PROGRESS:
        break;

    case OV_SIP_PARSER_SUCCESS:
        break;

    default:

        msg->status = (ov_sip_status){0};

        state = ov_sip_i_parse_request_line(
            begin, length, &msg->request, &msg->version,
            (uint32_t)msg->config.header.max_bytes_method_name, &nxt);
    }

    switch (state) {

    case OV_SIP_PARSER_PROGRESS:
        return OV_SIP_PARSER_PROGRESS;

    case OV_SIP_PARSER_SUCCESS:
        break;

    default:
        goto error;
    }

    OV_ASSERT(nxt);

    /* No header of an earlier parsing is left in the array */

    for (size_t i = 0; i < msg->config.header.capacity; i++) {
        msg->header[i] = (ov_sip_header){0};
    }

    state = parse_header(
        nxt, msg->buffer->length - ((size_t)(nxt - msg->buffer->start)), msg->header,
        msg->config.header.capacity, (uint32_t)msg->config.header.max_bytes_line, &nxt);

    switch (state) {

    case OV_SIP_PARSER_PROGRESS:
        return OV_SIP_PARSER_PROGRESS;

    case OV_SIP_PARSER_SUCCESS:
        break;

    case OV_SIP_PARSER_OOB:

        ov_log_error("SIP header OOB with %zu max config header fields,"
                     " cannot parse header",
                     msg->config.header.capacity);
        goto error;

    default:
        goto error;
    }

    /* HEADER COMPLETE */

    state = parse_body(msg, &nxt);

    switch (state) {

    case OV_SIP_PARSER_PROGRESS:
        break;

    case OV_SIP_PARSER_SUCCESS:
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

    return OV_SIP_PARSER_ERROR;
}

/*----------------------------------------------------------------------------*/

ov_sip_parser_state ov_sip_parse_message(ov_sip_message *msg,
                                                   uint8_t **next) {

    uint8_t *nxt = NULL;

    ov_sip_parser_state state = parse_message(msg, &nxt);

    switch (state) {

    case OV_SIP_PARSER_PROGRESS:

        /* A message which is not complete within the max message size
         * will never be complete. */

        if (msg->buffer->length >= max_message_size(msg))
            goto error;

        nxt = msg->buffer->start;
        break;

    case OV_SIP_PARSER_SUCCESS:

        if (!nxt || (nxt < msg->buffer->start) ||
            (nxt > msg->buffer->start + msg->buffer->length))
            goto error;

        if ((size_t)(nxt - msg->buffer->start) > max_message_size(msg))
            goto error;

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

    return OV_SIP_PARSER_ERROR;
}


/*----------------------------------------------------------------------------*/

ov_sip_message *ov_sip_message_pop(ov_buffer **input,
                                     const ov_sip_message_config *config,
                                     ov_sip_parser_state *state) {

    /*  On PROGRESS and on ERROR *input is left as it is: it still belongs
     *  to the caller and is not changed, nothing is returned.
     *
     *  On SUCCESS the returned message owns the buffer of *input, *input
     *  becomes a new buffer with the bytes behind the message, or NULL if
     *  there are none. */

    ov_sip_message *msg = NULL;
    ov_buffer *new_buffer = NULL;
    ov_sip_parser_state s = OV_SIP_PARSER_ERROR;

    if (!input || !state || !config)
        goto error;

    ov_buffer *buffer = *input;
    if (!ov_buffer_cast(buffer))
        goto error;

    if (!buffer->start || (0 == buffer->length)) {
        *state = OV_SIP_PARSER_PROGRESS;
        return NULL;
    }

    ov_sip_message_config cfg = ov_sip_message_config_init(*config);

    if (cfg.header.capacity >
        (SIZE_MAX - sizeof(ov_sip_message)) / sizeof(ov_sip_header))
        goto error;

    msg = calloc(1, sizeof(ov_sip_message) +
                        cfg.header.capacity * sizeof(ov_sip_header));

    if (!msg)
        goto error;

    msg->magic_byte = OV_SIP_MESSAGE_MAGIC_BYTE;
    msg->config = cfg;
    msg->header_allocated = cfg.header.capacity;
    msg->buffer = buffer;

    uint8_t *next = NULL;

    s = ov_sip_parse_message(msg, &next);

    switch (s) {

    case OV_SIP_PARSER_PROGRESS:

        msg->buffer = NULL;
        msg = ov_sip_message_free(msg);
        *state = OV_SIP_PARSER_PROGRESS;
        return NULL;

    case OV_SIP_PARSER_SUCCESS:
        break;

    default:
        goto error;
    }

    if (next == msg->buffer->start + msg->buffer->length)
        goto done;

    size_t len = msg->buffer->length - ((size_t)(next - msg->buffer->start));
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

    /* The buffer of the caller is NOT freed with the message */

    if (msg)
        msg->buffer = NULL;

    new_buffer = ov_buffer_free(new_buffer);
    msg = ov_sip_message_free(msg);

    if (state)
        *state = OV_SIP_PARSER_ERROR;

    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_sip_parser_state ov_sip_i_parse_message_buffer(
        const uint8_t *start,
        size_t len,
        ov_sip_message_config config,
        uint8_t **next,
        ov_sip_message **out,
        size_t *need){

    ov_sip_message *msg = NULL;
    ov_sip_parser_state state = OV_SIP_PARSER_ERROR;

    if (next) *next = (uint8_t*) start;
    if (out) *out = NULL;
    if (need) *need = 0;

    if (!start || (0 == len) || !next || !out) goto error;

    ov_sip_message_config cfg = ov_sip_message_config_init(config);
    if ((cfg.buffer.max_size > 0) && (len > cfg.buffer.max_size))
        goto error;

    msg = ov_sip_message_create(cfg);
    if (!msg) goto error;

    if (!ov_buffer_push(msg->buffer, (uint8_t*) start, len)) goto error;

    uint8_t *nxt = NULL;

    state = ov_sip_parse_message(msg, &nxt);

    switch (state) {

        case OV_SIP_PARSER_SUCCESS:

            /* A message of no bytes is no message */

            if (!nxt || (nxt <= msg->buffer->start)) goto error;
            if (nxt > msg->buffer->start + msg->buffer->length) goto error;

            *next = (uint8_t*) start + (nxt - msg->buffer->start);

            memset(nxt, 0,
               msg->buffer->length - (size_t)(nxt - msg->buffer->start));
            msg->buffer->length = (size_t)(nxt - msg->buffer->start);

            *out = msg;

            return state;

        case OV_SIP_PARSER_PROGRESS:

            /* The header is complete and valid, the body is not: the
             * bytes of the message are known. */

            if (need && msg->body.start && (msg->body.length > 0) &&
                (msg->body.start >= msg->buffer->start) &&
                (msg->body.start <= msg->buffer->start + msg->buffer->length))
                *need = (size_t)(msg->body.start - msg->buffer->start) +
                        msg->body.length;

            break;

        default:
            break;
    }

    msg = ov_sip_message_free(msg);
    return state;
error:
    ov_sip_message_free(msg);
    return OV_SIP_PARSER_ERROR;
}

/*----------------------------------------------------------------------------*/

ov_sip_parser_state ov_sip_parse_message_buffer_config(
        const uint8_t *start,
        size_t len,
        ov_sip_message_config config,
        uint8_t **next,
        ov_sip_message **out){

    return ov_sip_i_parse_message_buffer(start, len, config, next, out, NULL);
}

/*----------------------------------------------------------------------------*/

ov_sip_parser_state ov_sip_parse_message_buffer(
        const uint8_t *start,
        size_t len,
        uint8_t **next,
        ov_sip_message **out){

    return ov_sip_parse_message_buffer_config(
        start, len, (ov_sip_message_config){0}, next, out);
}

/*----------------------------------------------------------------------------*/

ov_sip_message *ov_sip_parse_datagram(const uint8_t *start, size_t length,
                                      ov_sip_message_config config) {

    ov_sip_message *msg = NULL;

    if (!start || (0 == length))
        goto error;

    ov_sip_message_config cfg = ov_sip_message_config_init(config);

    if (length > cfg.buffer.max_size)
        goto error;

    msg = ov_sip_message_create(cfg);
    if (!msg)
        goto error;

    if (!ov_buffer_push(msg->buffer, (uint8_t *)start, length))
        goto error;

    uint8_t *next = NULL;

    /* PROGRESS is an error: a datagram which announces more than it
     * contains, or which does not contain the end of the header. */

    if (OV_SIP_PARSER_SUCCESS != ov_sip_parse_message(msg, &next))
        goto error;

    if (!next || (next <= msg->buffer->start) ||
        (next > msg->buffer->start + msg->buffer->length))
        goto error;

    size_t left = msg->buffer->length - ((size_t)(next - msg->buffer->start));

    if (left > 0) {

        if (ov_sip_message_header(msg, OV_SIP_CONTENT_LENGTH)) {

            /* Bytes behind the body are discarded (RFC 3261 18.3) */

            memset(next, 0, left);
            msg->buffer->length -= left;

        } else {

            /* Without Content-Length the body ends with the datagram */

            msg->body.start = next;
            msg->body.length = left;
        }
    }

    return msg;

error:
    ov_sip_message_free(msg);
    return NULL;
}

/*----------------------------------------------------------------------------*/
