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
        @file           ov_http_header.c
        @author         Markus Töpfer

        @date           2020-12-10

        HTTP version, request/status line and header parsing and lookup.

        ------------------------------------------------------------------------
*/
#include "ov_http_pointer_internal.h"


ov_http_parser_state ov_http_pointer_parse_version(const uint8_t *buffer,
                                                   size_t length,
                                                   ov_http_version *version) {

    //                   0123   4  5        6  7
    // HTTP-Version   = "HTTP" "/" 1*DIGIT "." 1*DIGIT

    if (!buffer || !version)
        goto error;

    if (0 == length)
        return OV_HTTP_PARSER_PROGRESS;

    const uint8_t *ptr = buffer;
    size_t size = length;

    /* RFC 9112 Section 2.3: HTTP-version = "HTTP/" DIGIT "." DIGIT
     * Case-sensitive "HTTP/" with no leading whitespace. */
    size_t len = 5;
    if (len > size)
        len = size;

    if (0 != memcmp(ptr, "HTTP/", len))
        goto error;

    if (size < 6)
        return OV_HTTP_PARSER_PROGRESS;

    if (!isdigit(ptr[5]))
        goto error;

    if (size < 7)
        return OV_HTTP_PARSER_PROGRESS;

    if ('.' != ptr[6])
        goto error;

    if (size < 8)
        return OV_HTTP_PARSER_PROGRESS;

    if (!isdigit(ptr[7]))
        goto error;

    version->major = ptr[5] - 48;
    version->minor = ptr[7] - 48;

    return OV_HTTP_PARSER_SUCCESS;

error:
    return OV_HTTP_PARSER_ERROR;
}

/*----------------------------------------------------------------------------*/

ov_http_parser_state ov_http_pointer_parse_status_line(const uint8_t *buffer,
                                                       size_t length,
                                                       ov_http_status *status,
                                                       ov_http_version *version,
                                                       uint8_t **next) {

    //                            8  9 10 11     12
    // Status-Line = HTTP-Version SP Status-Code SP Reason-Phrase CRLF

    if (!buffer || !status || !version)
        goto error;

    if (0 == length)
        return OV_HTTP_PARSER_PROGRESS;

    const uint8_t *ptr = buffer;
    size_t size = length;

    ov_http_parser_state state =
        ov_http_pointer_parse_version(ptr, size, version);

    switch (state) {

    case OV_HTTP_PARSER_PROGRESS:
        return OV_HTTP_PARSER_PROGRESS;

    case OV_HTTP_PARSER_SUCCESS:
        break;

    default:
        goto error;
    }

    if (8 == size)
        return OV_HTTP_PARSER_PROGRESS;

    if (' ' != ptr[8])
        goto error;

    if (9 == size)
        return OV_HTTP_PARSER_PROGRESS;

    size_t len = 3;
    if (len > size - 9)
        len = size - 9;

    for (size_t i = 0; i < len; i++) {

        if (!isdigit(ptr[9 + i]))
            goto error;
    }

    if (size < 13)
        return OV_HTTP_PARSER_PROGRESS;

    if (' ' != ptr[12])
        goto error;

    if (size == 13)
        return OV_HTTP_PARSER_PROGRESS;

    // parse code
    const uint8_t *start = ptr + 9;
    uint8_t *end = NULL;

    status->code = (uint32_t)strtol((char *)start, (char **)&end, 10);
    if (!end)
        goto error;

    if (3 != (end - start))
        goto error;

    // parse phrase (RFC 9112 §4: reason-phrase may be empty)
    start = ptr + 13;
    end = (uint8_t *)ov_string_find((char *)start, size - ((size_t)(start - ptr)),
                                    "\r\n", 2);
    if (!end)
        return OV_HTTP_PARSER_PROGRESS;

    len = ((size_t)(end - start));

    if ((len > 0) && !ov_http_i_is_reason_phrase(start, len))
        goto error;

    status->phrase.start = (len > 0) ? start : NULL;
    status->phrase.length = len;

    if (next)
        *next = end + 2;

    return OV_HTTP_PARSER_SUCCESS;

error:
    return OV_HTTP_PARSER_ERROR;
}

/*----------------------------------------------------------------------------*/

ov_http_parser_state ov_http_pointer_parse_request_line(
    const uint8_t *buffer, size_t length, ov_http_request *request,
    ov_http_version *version, uint32_t max_method_name, uint8_t **next) {

    // Request-Line   = Method SP Request-URI SP HTTP-Version CRLF

    if (!buffer || !request)
        goto error;

    const uint8_t *ptr = buffer;
    uint8_t *end = NULL;
    const uint8_t *lineend =
        (uint8_t *)ov_string_find((char *)buffer, length, "\r", 1);

    size_t size = length;

    /* RFC 9112 Section 2.2: reject leading SP/HTAB before the request method. */
    if ((size > 0) && ov_http_i_is_whitespace(*ptr))
        goto error;

    end = memchr(ptr, ' ', size);
    if (!end) {

        if (0 != max_method_name)
            if (size > max_method_name)
                goto error;

        if (lineend)
            goto error;

        if ((size > 0) && !ov_http_i_is_token_string(ptr, size))
            goto error;

        return OV_HTTP_PARSER_PROGRESS;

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

    if (!ov_http_i_is_token_string(request->method.start, request->method.length))
        goto error;

    size = size - request->method.length - 1;
    ptr = end + 1;

    if (size < 1)
        return OV_HTTP_PARSER_PROGRESS;

    end = memchr(ptr, ' ', size);
    if (!end) {

        if (size > OV_HTTP_MAX_URI_BYTES)
            goto error;

        if (lineend)
            goto error;

        return OV_HTTP_PARSER_PROGRESS;

    } else {

        if ((end - ptr) > OV_HTTP_MAX_URI_BYTES)
            goto error;

        if (lineend && ((lineend - buffer) < (end - buffer)))
            goto error;
    }

    if (end[0] != ' ')
        goto error;

    request->uri.start = (uint8_t *)ptr;
    request->uri.length = ((size_t)(end - ptr));

    if (!ov_uri_string_is_valid((char *)request->uri.start,
                                request->uri.length))
        goto error;

    size = size - request->uri.length - 1;
    ptr = end + 1;

    if (size < 1)
        return OV_HTTP_PARSER_PROGRESS;

    switch (ov_http_pointer_parse_version(ptr, size, version)) {

    case OV_HTTP_PARSER_PROGRESS:
        return OV_HTTP_PARSER_PROGRESS;

    case OV_HTTP_PARSER_SUCCESS:
        break;

    default:
        goto error;
    }

    if (size < 10)
        return OV_HTTP_PARSER_PROGRESS;

    if (ptr[8] != '\r')
        goto error;

    if (ptr[9] != '\n')
        goto error;

    if (next)
        *next = (uint8_t *)ptr + 10;

    return OV_HTTP_PARSER_SUCCESS;

error:
    return OV_HTTP_PARSER_ERROR;
}

/*----------------------------------------------------------------------------*/

ov_http_parser_state
ov_http_pointer_parse_header(const uint8_t *buffer, size_t length,
                             ov_http_header *array, size_t array_size,
                             uint32_t max, uint8_t **next) {

    if (!buffer || !array)
        goto error;

    size_t size = length;
    const uint8_t *ptr = buffer;
    uint8_t *nxt = NULL;

    if (next)
        *next = (uint8_t *)buffer;

    size_t i = 0;
    ov_http_parser_state state = OV_HTTP_PARSER_ERROR;

    /* An array which is used again holds the headers of the message
     * before: ov_http_header_get looks at each slot, and found the ones
     * behind the headers of this message. */
    for (i = 0; i < array_size; i++)
        array[i] = (ov_http_header){0};

    for (i = 0; i < array_size; i++) {

        state =
            ov_http_pointer_parse_header_line(ptr, size, &array[i], max, &nxt);

        switch (state) {

        case OV_HTTP_PARSER_SUCCESS:
            size -= (size_t)(nxt - ptr);
            ptr = nxt;
            continue;

        case OV_HTTP_PARSER_PROGRESS:
            return state;

        default:
            break;
        }

        /* No more header line, check for \r\n
         * (nothing of a line which is no header stays in the array) */

        array[i] = (ov_http_header){0};
        nxt = (uint8_t *)ptr;

        if (size == 0)
            return OV_HTTP_PARSER_PROGRESS;

        if (size > 0)
            if (ptr[0] != '\r')
                goto error;

        if (size > 1) {

            if (ptr[1] != '\n')
                goto error;

            if (next)
                *next = nxt + 2;

            return OV_HTTP_PARSER_SUCCESS;

        } else {

            return OV_HTTP_PARSER_PROGRESS;
        }
    }

    // the array is full: nothing but the end may follow
    if (0 == size)
        return OV_HTTP_PARSER_PROGRESS;

    if ('\r' != ptr[0])
        return OV_HTTP_PARSER_OOB;

    if (1 == size)
        return OV_HTTP_PARSER_PROGRESS;

    if ('\n' != ptr[1])
        goto error;

    if (next)
        *next = (uint8_t *)ptr + 2;

    return OV_HTTP_PARSER_SUCCESS;
error:
    if (next)
        *next = (uint8_t *)buffer;
    return OV_HTTP_PARSER_ERROR;
}

/*----------------------------------------------------------------------------*/

ov_http_parser_state ov_http_pointer_parse_header_line(const uint8_t *buffer,
                                                       size_t length,
                                                       ov_http_header *line,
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

    const uint8_t *ptr = buffer;
    uint8_t *end = NULL;
    const uint8_t *lineend =
        (uint8_t *)ov_string_find((char *)buffer, length, "\r", 1);

    if (lineend && (0 != max))
        if ((lineend - buffer) > max)
            goto error;

    size_t size = length;

    /* RFC 9112 Section 5.1: no whitespace is allowed before field-name
     * (this also rejects obs-fold continuation lines starting with SP/HTAB). */
    if ((size > 0) && ov_http_i_is_whitespace(*ptr))
        goto error;

    end = memchr(ptr, ':', size);
    if (!end) {

        if (lineend)
            goto error;

        if ((max != 0) && length > max)
            goto error;

        return OV_HTTP_PARSER_PROGRESS;

    } else {

        if (lineend && ((lineend - buffer) < (end - buffer)))
            goto error;
    }

    if (end[0] != ':')
        goto error;

    line->name.start = ptr;
    line->name.length = ((size_t)(end - ptr));

    if (!ov_http_i_is_token_string(line->name.start, line->name.length))
        goto error;

    /* The bytes left are counted from the buffer: size was reduced by 2 for
     * each line end only, so it counted from the start of the value and the
     * search for the end of a folded line read behind the buffer. */

    ptr = end + 1;
    size = length - (size_t)(ptr - buffer);

    // remove optional whitespace
    while ((size > 0) && ov_http_i_is_whitespace(*ptr)) {

        ptr++;
        size--;
    }

    line->value.start = ptr;
    line->value.length = 0;

    lineend = (uint8_t *)ov_string_find((char *)ptr, size, "\r\n", 2);
    if (!lineend) {

        /* (a CR which arrived ahead of its LF is no part of the line: one
         * of max bytes was refused, depending on how it was sent) */

        const size_t line = ('\r' == buffer[length - 1]) ? length - 1 : length;

        if ((max != 0) && (max < line))
            goto error;

        return OV_HTTP_PARSER_PROGRESS;
    }

    if ((max != 0) && ((size_t)(lineend - buffer) > max))
        goto error;

    /* Reject RFC 9112 forbidden obs-fold immediately if the continuation
     * whitespace is already present in the buffer. */
    {
        size_t after = length - (size_t)((lineend + 2) - buffer);
        if ((after > 0) && ov_http_i_is_whitespace(lineend[2]))
            goto error;
    }

    OV_ASSERT(lineend);

    /* Remove whitespace at the end, down to the start of the value at most.
     * A value of whitespace only is an empty value (length 0), the search
     * went in front of the start of the value before. */

    ptr = lineend;

    while ((ptr > line->value.start) && ov_http_i_is_whitespace(ptr[-1]))
        ptr--;

    line->value.length = (size_t)(ptr - line->value.start);

    if (!ov_http_i_is_field_content(line->value.start, line->value.length))
        goto error;

    if (next)
        *next = (uint8_t *)lineend + 2;

    return OV_HTTP_PARSER_SUCCESS;

error:
    if (next)
        *next = (uint8_t *)buffer;
    return OV_HTTP_PARSER_ERROR;
}

/*----------------------------------------------------------------------------*/

const ov_http_header *ov_http_header_get_next(const ov_http_header *array,
                                              size_t size, size_t *index,
                                              const char *name) {

    if (!array || !name || (size == 0) || !index)
        goto error;

    const ov_http_header *header = NULL;

    size_t len = strlen(name);

    for (size_t i = *index; i < size; i++) {

        header = &array[i];
        if (!header)
            continue;

        if (!header->name.start)
            continue;

        if (len != header->name.length)
            continue;

        if (0 == strncasecmp(name, (char *)header->name.start,
                             header->name.length)) {
            *index = i + 1;
            return header;
        }
    }

error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

const ov_http_header *ov_http_header_get_unique(const ov_http_header *array,
                                                size_t size, const char *name) {

    const ov_http_header *header = NULL;

    if (!array || !name || (size == 0))
        goto error;

    size_t index = 0;
    header = ov_http_header_get_next(array, size, &index, name);
    if (!header)
        goto error;

    if (ov_http_header_get_next(array, size, &index, name))
        goto error;

    return header;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

const ov_http_header *ov_http_header_get(const ov_http_header *array,
                                         size_t size, const char *name) {

    size_t index = 0;
    return ov_http_header_get_next(array, size, &index, name);
}

/*----------------------------------------------------------------------------*/
