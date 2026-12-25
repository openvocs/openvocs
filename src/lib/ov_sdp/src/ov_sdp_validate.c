/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_sdp_validate.c
        @author         Markus Töpfer

        @ingroup        ov_sdp

        @brief          SDP RFC 4566/8866 pointer-based validation and line framing.

        ------------------------------------------------------------------------
*/
#include "ov_sdp_internal.h"

/*
 *      ------------------------------------------------------------------------
 *
 *      #PRIVATE
 *
 *      ------------------------------------------------------------------------
 */

/*
        Parse a line frame.

        EXAMPLE
                        x=line\r\nwhatever
                        ^ ^  ^    ^      ^
        start   ________| |  |    |      |
        next    __________|  |    |      |
        last    _____________|    |      |
        outer   __________________|      |
        size    _________________________|

        @param start    ... of the buffer to check
        @param size     ... of the buffer to check
        @param next     ... first byte of line content
        @param inner    ... last  byte of line content
        @param outer    ... next byte after line
        @param in       if true intro must be present "[intro]="
        @param out      if true \r\n will be checked (last != outer)
        @param intro    char of the intro start
*/
static bool parse_line_frame(const char *start, size_t size, char **next,
                             char **inner, char **outer, bool in, bool out,
                             char intro) {

    char *last = NULL;

    if (!start || !inner)
        return false;

    if (in && out)
        if (size < 4)
            return false;

    if (in) {

        if (size < 2)
            return false;

        if (start[0] != intro)
            return false;

        if (start[1] != '=')
            return false;

        if (next)
            *next = (char *)start + 2;

    } else {

        if (next)
            *next = (char *)start;
    }

    if (out) {

        if (size < 2)
            return false;

        last = memchr(start, '\n', size);
        if (!last || (last < start + 2))
            return false;

        if (last[-1] != '\r')
            return false;

        *inner = last - 2;
        if (outer)
            *outer = last + 1;

    } else {

        *inner = (char *)start + size - 1;
        if (outer)
            *outer = (char *)start + size;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sdp_parse_number(const char *start, size_t size, uint64_t *number) {

    if (!start || size < 1 || !number)
        return false;

    /* The digits of a number of 64 bit. strtoll was used: a number above
     * INT64_MAX was INT64_MAX (as each origin id of 64 bit with the
     * highest bit set), "-5" was 18446744073709551611, and "+5" and
     * " 5" were numbers. */

    // no number of 64 bit has more than 20 digits, leading zeros counted
    if ((size < 64) && ov_convert_string_to_uint64(start, size, number) &&
        (0 != start[size - 1]))
        return true;

    *number = 0;
    return false;
}

/*----------------------------------------------------------------------------*/

/* The port and the optional number of ports of a media line: "5000" or
 * "5000/2", of length bytes.
 *
 * strtol was used and its result stored to 16 bit, whatever it was:
 * "99999" was port 34463, "-1" port 65535 and "+5" port 5. */
bool ov_sdp_parse_media_port(const char *start, size_t length, uint16_t *port,
                             uint16_t *ports) {

    uint64_t nbr = 0;

    *port = 0;
    *ports = 0;

    const char *slash = memchr(start, '/', length);
    size_t port_length = slash ? (size_t)(slash - start) : length;

    if ((port_length < 1) || (port_length > 5))
        return false;

    if (!ov_sdp_is_digit(start, port_length) ||
        !ov_sdp_parse_number(start, port_length, &nbr) || (nbr > UINT16_MAX))
        return false;

    *port = (uint16_t)nbr;

    if (!slash)
        return true;

    // the number of ports, an integer (no 0, no leading 0)
    size_t ports_length = length - port_length - 1;

    if ((ports_length < 1) || (ports_length > 5))
        return false;

    if (!ov_sdp_is_integer(slash + 1, ports_length) ||
        !ov_sdp_parse_number(slash + 1, ports_length, &nbr) || (nbr > UINT16_MAX))
        return false;

    *ports = (uint16_t)nbr;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sdp_parse_content_line(const char *start, size_t size,
                               char **content_start, size_t *content_length,
                               char **next, char intro,
                               bool (*match)(const char *, uint64_t)) {

    if (!start || size < 5 || !intro)
        return false;

    if (!content_start || !content_length)
        goto error;

    if (*start != intro)
        goto error;

    char *ptr = NULL;
    char *last = NULL;

    if (!parse_line_frame(start, size, &ptr, &last, next, true, true, intro))
        goto error;

    if (match)
        if (!match(ptr, (size_t)(last + 1 - ptr)))
            goto error;

    *content_start = ptr;
    *content_length = ((size_t)(last + 1 - ptr));

    return true;
error:
    if (content_start)
        *content_start = NULL;

    if (content_length)
        *content_length = 0;

    if (next)
        *next = (char *)start;

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_sdp_parse_information(const char *start, size_t size, char **content,
                              size_t *length) {

    if (!start || size < 5 || !content || !length)
        return false;

    char *next = NULL;

    return ov_sdp_parse_content_line(start, size, content, length, &next, 'i',
                              ov_sdp_is_text);
}

/*----------------------------------------------------------------------------*/

bool ov_sdp_parse_uri(const char *start, size_t size, char **content,
                      size_t *length) {

    if (!start || size < 5 || !content || !length)
        return false;

    char *next = NULL;
    char *ptr = (char *)start;
    char *last = NULL;

    if (!parse_line_frame(start, size, &next, &last, &ptr, true, true, 'u'))
        goto error;

    *content = next;
    *length = ((size_t)(last + 1 - next));

    /* No URI has a space (RFC 3986). An uri line with one was parsed to a
     * session which ov_sdp_stringify refuses to write (found by
     * fuzz_sdp). */

    if (0 != memchr(next, ' ', *length))
        goto error;

    // ... and it is part of one line: no CR within it
    if (!ov_sdp_is_byte_string(next, *length))
        goto error;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool validate_content_list(const char *start, size_t size, char **next,
                                  char intro,
                                  bool (*match)(const char *, uint64_t)) {
    // input MAY end after any line, never read beyond it
    const char *end = start ? start + size : NULL;


    if (!next || !start || !match || size < 1)
        goto error;

    if (*start != intro)
        goto error;

    char *ptr = (char *)start;
    char *content = NULL;
    size_t length = 0;
    size_t count = 0;

    while ((ptr < end) && (*ptr == intro)) {

        if (++count > OV_SDP_MAX_LIST_ITEMS)
            goto error;

        content = NULL;
        length = 0;

        if (!ov_sdp_parse_content_line(ptr, size - ((size_t)(ptr - start)), &content, &length,
                                &ptr, intro, match))
            goto error;

        if (!content || length < 1)
            goto error;
    }

    if (next)
        *next = ptr;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_sdp_validate_line(const char *start, size_t size, char **next) {

    if (!start || !next)
        return false;

    if (size < 5)
        goto error;
    if (start[1] != '=')
        goto error;

    char *last = memchr(start, '\n', size);
    if (!last)
        goto error;

    // a line feed as first byte has nothing in front of it
    if ((last == start) || (last[-1] != '\r'))
        goto error;

    *next = last + 1;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool validate_version(const char *line, size_t length) {

    if (!line || length < 5)
        goto error;

    if (0 != strncmp(line, "v=0\r\n", length))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool validate_session_name(const char *line, size_t length) {

    if (!line || length < 5)
        goto error;

    if (line[0] != 's')
        goto error;
    if (line[length - 2] != '\r')
        goto error;
    if (line[length - 1] != '\n')
        goto error;

    /* The name of a session is text (RFC 8866 5.3), as it is parsed. A
     * token was required here: "s=SDP Seminar" was no valid SDP, but
     * parsed. */

    if (length < 5)
        goto error;

    return ov_sdp_is_text(line + 2, length - 4);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool validate_key(const char *line, size_t length) {

    if (!line || length < 5)
        goto error;

    if (line[0] != 'k')
        goto error;
    if (line[length - 2] != '\r')
        goto error;
    if (line[length - 1] != '\n')
        goto error;

    return ov_sdp_is_key(line + 2, length - 4);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool validate_connection(const char *line, size_t length, bool intro,
                                bool outro) {

    if (!line || length < 5)
        goto error;

    char *space = NULL;
    char *ptr = (char *)line;

    if (intro) {
        if (ptr[0] != 'c')
            goto error;
        if (ptr[1] != '=')
            goto error;
        ptr += 2;
    }

    if (outro) {
        if (line[length - 2] != '\r')
            goto error;
        if (line[length - 1] != '\n')
            goto error;
        length -= 2;
    }

    // what is left of the line, ptr may be behind its "c="
    space = memchr(ptr, 0x20, length - ((size_t)(ptr - line)));
    if (!space)
        goto error;
    if (!ov_sdp_is_token(ptr, (size_t)(space - ptr)))
        goto error;

    // what is left of the line, not its whole length again
    ptr = space + 1;
    space = memchr(ptr, 0x20, length - ((size_t)(ptr - line)));
    if (!space)
        goto error;
    if (!ov_sdp_is_token(ptr, (size_t)(space - ptr)))
        goto error;

    ptr = space + 1;
    if (!ov_sdp_is_address(ptr, length - ((size_t)(ptr - line))))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* A number as ov_sdp_parse reads it: digits which fit 64 bit.
 *
 * Any run of digits was valid here, "18446744073709551616" or 64 digits
 * and more are refused by ov_sdp_parse: what is valid MUST be parsed. */
static bool is_number_parsed(const char *start, size_t length) {

    uint64_t number = 0;

    return ov_sdp_is_digit(start, length) &&
           ov_sdp_parse_number(start, length, &number);
}

/*----------------------------------------------------------------------------*/

/* A time of t= as ov_sdp_parse reads it */
static bool is_time_parsed(const char *start, size_t length) {

    uint64_t number = 0;

    return ov_sdp_is_time(start, length) &&
           ov_sdp_parse_number(start, length, &number);
}

/*----------------------------------------------------------------------------*/

/* The content of b= as ov_sdp_parse reads it: the value is stored as
 * intptr_t, a number above INTPTR_MAX is refused there. */
static bool is_bandwidth_parsed(const char *start, uint64_t length) {

    uint64_t number = 0;

    if (!start || !ov_sdp_is_bandwidth(start, length))
        return false;

    // ov_sdp_is_bandwidth: there is a colon, and digits behind it
    const char *colon = memchr(start, ':', (size_t)length);
    if (!colon)
        return false;

    const char *digits = colon + 1;
    const char *end = start + length;

    return ov_sdp_parse_number(digits, (size_t)(end - digits), &number) &&
           (number <= (uint64_t)INTPTR_MAX);
}

/*----------------------------------------------------------------------------*/

/* The type of a b= line, with its "b=" */
typedef struct {

    const char *start;
    size_t length;

} bandwidth_type;

static int compare_bandwidth_types(const void *a, const void *b) {

    const bandwidth_type *x = a;
    const bandwidth_type *y = b;

    if (x->length != y->length)
        return (x->length < y->length) ? -1 : 1;

    return memcmp(x->start, y->start, x->length);
}

/*----------------------------------------------------------------------------*/

/* The b= lines of start .. end, each of a type of its own: ov_sdp_parse
 * keeps one value per type.
 *
 * Sorted, so that equal ones are next to each other: each was compared
 * with all others, for each media description of the peer. */
static bool bandwidth_types_unique(const char *start, const char *end) {

    // (validate_content_list accepts no more lines)
    bandwidth_type types[OV_SDP_MAX_LIST_ITEMS];
    size_t count = 0;

    for (const char *line = start; line < end;) {

        const char *colon = memchr(line, ':', (size_t)(end - line));
        const char *line_end = memchr(line, '\n', (size_t)(end - line));

        if (!colon || !line_end || (colon > line_end) ||
            (count >= OV_SDP_MAX_LIST_ITEMS))
            return false;

        types[count++] = (bandwidth_type){.start = line,
                                          .length = (size_t)(colon - line)};
        line = line_end + 1;
    }

    if (count < 2)
        return true;

    qsort(types, count, sizeof(types[0]), compare_bandwidth_types);

    for (size_t i = 1; i < count; i++) {
        if (0 == compare_bandwidth_types(&types[i - 1], &types[i]))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool validate_bandwidth_list(const char *start, size_t size,
                                    char **next) {

    return validate_content_list(start, size, next, 'b',
                                 is_bandwidth_parsed) &&
           bandwidth_types_unique(start, *next);
}

/*----------------------------------------------------------------------------*/

static bool validate_origin(const char *line, size_t length) {

    if (!line || length < 13)
        goto error;

    if ((line[0] != 'o') || (line[1] != '='))
        goto error;

    char *space = NULL;
    char *ptr = (char *)line + 2;

    space = memchr(ptr, 0x20, length - 2);
    if (!space)
        goto error;

    if (!ov_sdp_is_username(ptr, (size_t)(space - ptr)))
        goto error;

    // what is left of the line, not its whole length again
    ptr = space + 1;
    space = memchr(ptr, 0x20, length - ((size_t)(ptr - line)));
    if (!space)
        goto error;

    if (!is_number_parsed(ptr, (size_t)(space - ptr)))
        goto error;

    ptr = space + 1;
    space = memchr(ptr, 0x20, length - ((size_t)(ptr - line)));
    if (!space)
        goto error;

    if (!is_number_parsed(ptr, (size_t)(space - ptr)))
        goto error;

    ptr = space + 1;

    if (!validate_connection(ptr, length - ((size_t)(ptr - line)), false, true))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool validate_information(const char *line, size_t length) {

    if (!line || length < 5)
        goto error;

    char *content = NULL;
    size_t clength = 0;

    if (!ov_sdp_parse_information(line, length, &content, &clength))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool validate_uri(const char *line, size_t length) {

    if (!line || length < 5)
        goto error;

    char *content = NULL;
    size_t clength = 0;

    if (!ov_sdp_parse_uri(line, length, &content, &clength))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* RFC 8866 time = POS-DIGIT 9*DIGIT, used for z= adjustment times
 * (unlike t= start / stop, which MAY also be "0") */
bool ov_sdp_is_adjustment_time(const char *buffer, size_t length) {

    if (!buffer || (length < 10))
        return false;

    if ((buffer[0] < '1') || (buffer[0] > '9'))
        return false;

    return ov_sdp_is_digit(buffer, length);
}

/*----------------------------------------------------------------------------*/

static bool validate_time(const char *line, size_t length, char **next) {

    if (!line || !next || length < 5)
        goto error;

    /*
     *  "t=0 0\r\n
     *
     *  time-fields =  1*( %x74 "=" start-time SP stop-time
     *          *(CRLF repeat-fields) CRLF)
     *           [zone-adjustments CRLF]
     */

    char *space = NULL;
    char *out = (char *)line;
    char *ptr = NULL;
    char *last = NULL;

    // input MAY end right after the time fields
    const char *end = line + length;

    if (out[0] != 't')
        goto error;

    size_t time_count = 0;

    while ((out < end) && (out[0] == 't')) {

        if (++time_count > OV_SDP_MAX_LIST_ITEMS)
            goto error;

        ptr = out;
        if (!ov_sdp_validate_line(ptr, length - ((size_t)(ptr - line)), &out))
            goto error;

        ptr += 2;
        space = memchr(ptr, 0x20, ((size_t)(out - ptr)));
        if (!space)
            goto error;

        if (!is_time_parsed(ptr, ((size_t)(space - ptr))))
            goto error;

        ptr = space + 1;

        if (!is_time_parsed(ptr, ((size_t)(out - 2 - ptr))))
            goto error;

        size_t repeat_count = 0;
        while ((out < end) && (out[0] == 'r')) {

            if (++repeat_count > OV_SDP_MAX_LIST_ITEMS)
                goto error;

            /*
             *  "r=repeat-interval SP typed-time 1*(SP
             * typed-time)\r\n"
             *
             *  All array elements in separate lines:
             *
             *  EXAMPLES:
             *      (1) "r=1 1d 1\r\n"
             *      (2) "r=12345678 1d 1h 1m 1s\r\n"
             */

            ptr = out;

            if (!ov_sdp_validate_line(ptr, length - ((size_t)(ptr - line)), &out))
                goto error;

            // end of this r= line (CRLF), known after ov_sdp_validate_line only
            last = out - 2;

            ptr += 2;

            space = memchr(ptr, 0x20, ((size_t)(last - ptr)));
            if (!space)
                goto error;

            if (!ov_sdp_is_typed_time(ptr, ((size_t)(space - ptr)), false))
                goto error;

            ptr = space + 1;

            space = memchr(ptr, 0x20, ((size_t)(last - ptr)));
            if (!space)
                goto error;

            while (space) {

                if (!ov_sdp_is_typed_time(ptr, ((size_t)(space - ptr)), false))
                    goto error;

                ptr = space + 1;
                space = memchr(ptr, 0x20, ((size_t)(out - ptr)));
            }

            if (!ov_sdp_is_typed_time(ptr, (size_t)((out - ptr) - 2), false))
                goto error;
        }

        if ((out < end) && (out[0] == 'z')) {

            /*
             *  zone-adjustments = %x7a "="
             *      time SP ["-"] typed-time
             * *(SP time SP ["-"] typed-time)
             *
             *  All array elements in one line:
             *
             *  EXAMPLES:
             *      (1) "z=1 -1d\r\n"
             *      (2) "z=1 1d 2 2d 3 3\r\n"
             */
            ptr = out + 2;

            if (!ov_sdp_validate_line(out, length - ((size_t)(out - line)), &out))
                goto error;

            size_t zone_count = 0;

            do {
                if (++zone_count > OV_SDP_MAX_LIST_ITEMS)
                    goto error;

                space = memchr(ptr, 0x20, ((size_t)(out - ptr)));
                if (!space)
                    goto error;

                if (!ov_sdp_is_adjustment_time(ptr, ((size_t)(space - ptr))))
                    goto error;

                ptr = space + 1;
                space = memchr(ptr, 0x20, ((size_t)(out - ptr)));

                /* the offset MAY be negative (RFC 8866 5.11), as accepted by
                 * the parser and validate_time_write */
                if (!space) {

                    if (!ov_sdp_is_typed_time(ptr, (size_t)((out - ptr) - 2), true))
                        goto error;

                } else {

                    if (!ov_sdp_is_typed_time(ptr, ((size_t)(space - ptr)), true))
                        goto error;

                    ptr = space + 1;
                }

            } while (space);

            /* z= ends the time fields, it follows the last t= block only
             * (RFC 8866 5: time-fields = 1*(t= *r=) [z=]) */
            break;
        }
    }

    *next = out;

    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool validate_attributes_bounded(const char *line, size_t length,
                                        char **next, size_t *total_attrs) {
    // input MAY end after any line, never read beyond it
    const char *end = line ? line + length : NULL;


    if (!line || !next || length < 5)
        goto error;

    /*
     *  EXAMPLES:
     *      (1) "a=attribute\r\n"
     *      (2) "a=attribute\r\na=attribute\r\na=attribute\r\n"
     *
     * SPECIFICATION:
     *
     *  attribute-fields =    *(%x61 "=" attribute CRLF)
     *
     *  ; sub-rules of 'a='
     *  attribute =           (att-field ":" att-value) / att-field
     *
     *  att-field =           token
     *
     *  att-value =           byte-string
     */

    char *out = (char *)line;
    char *ptr = NULL;
    char *col = NULL;
    if (out[0] != 'a')
        goto error;

    size_t count = 0;

    while ((out < end) && (out[0] == 'a')) {

        if (++count > OV_SDP_MAX_ATTRIBUTES)
            goto error;
        if (total_attrs && (++(*total_attrs) > OV_SDP_MAX_TOTAL_ATTRIBUTES))
            goto error;

        ptr = out + 2;
        if (!ov_sdp_validate_line(out, length - ((size_t)(out - line)), &out))
            goto error;

        col = memchr(ptr, ':', (size_t)(out - ptr));

        if (col) {

            if (!ov_sdp_is_token(ptr, ((size_t)(col - ptr))))
                goto error;

            ptr = col + 1;
            if (!ov_sdp_is_byte_string(ptr, (size_t)((out - ptr) - 2)))
                goto error;

        } else {

            if (!ov_sdp_is_token(ptr, (size_t)((out - ptr) - 2)))
                goto error;
        }
    }

    *next = out;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool validate_media(const char *start, size_t size, char **next) {

    if (!start || size < 11 || !next)
        goto error;

    if (start[0] != 'm')
        goto error;

    /*
     *  EXAMPLES:
     *      (1) "m=1 0 1 1\r\n"
     *
     * SPECIFICATION:
     *
     *   media-field =      %x6d "=" media SP port ["/" integer]
     *                      SP proto 1*(SP fmt) CRLF
     */

    char *ptr = (char *)start;
    char *space = NULL;
    char *nxt = NULL;
    uint16_t port = 0;
    uint16_t port2 = 0;

    if (!ov_sdp_validate_line(ptr, size - ((size_t)(ptr - start)), &nxt))
        goto error;

    ptr += 2;

    *next = nxt;

    space = memchr(ptr, ' ', ((size_t)(nxt - ptr)));
    if (!space)
        goto error;

    if (!ov_sdp_is_token(ptr, (size_t)(space - ptr)))
        goto error;

    ptr = space + 1;

    space = memchr(ptr, ' ', ((size_t)(nxt - ptr)));
    if (!space)
        goto error;

    if (!ov_sdp_parse_media_port(ptr, (size_t)(space - ptr), &port, &port2))
        goto error;

    ptr = space + 1;
    space = memchr(ptr, ' ', ((size_t)(nxt - ptr)));
    if (!space)
        goto error;

    if (!ov_sdp_is_proto(ptr, ((size_t)(space - ptr))))
        goto error;

    ptr = space + 1;

    space = memchr(ptr, ' ', ((size_t)(nxt - ptr)));
    size_t fmt_count = 0;

    while (space) {

        if (++fmt_count >= OV_SDP_MAX_LIST_ITEMS)
            goto error;

        if (!ov_sdp_is_token(ptr, ((size_t)(space - ptr))))
            goto error;

        ptr = space + 1;
        space = memchr(ptr, ' ', ((size_t)(nxt - ptr)));
    }

    if (!ov_sdp_is_token(ptr, ((size_t)(nxt - 2 - ptr))))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool validate_media_descriptions_bounded(const char *line, size_t length,
                                                char **next,
                                                size_t *total_attrs) {
    // input MAY end after any line, never read beyond it
    const char *end = line ? line + length : NULL;


    if (!line || !next || length < 11)
        goto error;

    char *ptr = NULL;
    char *out = (char *)line;

    if (out[0] != 'm')
        goto error;

    size_t count = 0;

    while ((out < end) && (out[0] == 'm')) {

        if (++count > OV_SDP_MAX_MEDIA)
            goto error;

        ptr = out;
        if (!ov_sdp_validate_line(out, length - ((size_t)(out - line)), &out))
            goto error;

        if (!validate_media(ptr, ((size_t)(out - ptr)), &ptr))
            goto error;

        // OPTIONAL INFO

        if ((ptr < end) && (*ptr == 'i')) {

            if (!ov_sdp_validate_line(ptr, length - ((size_t)(ptr - line)), &out))
                goto error;

            if (!validate_information(ptr, ((size_t)(out - ptr))))
                goto error;

            ptr = out;
        }

        // OPTIONAL CONNECTIONS

        size_t conn_count = 0;
        while ((ptr < end) && (*ptr == 'c')) {

            if (++conn_count > OV_SDP_MAX_LIST_ITEMS)
                goto error;

            if (!ov_sdp_validate_line(ptr, length - ((size_t)(ptr - line)), &out))
                goto error;

            if (!validate_connection(ptr, ((size_t)(out - ptr)), true, true))
                goto error;

            ptr = out;
        }

        // OPTIONAL BANDWIDTH

        if ((ptr < end) && (*ptr == 'b')) {

            if (!validate_bandwidth_list(
                    ptr, length - ((size_t)(ptr - line)), &out))
                goto error;

            ptr = out;
        }

        // OPTIONAL KEY

        if ((ptr < end) && (*ptr == 'k')) {

            if (!ov_sdp_validate_line(ptr, length - ((size_t)(ptr - line)), &out))
                goto error;

            if (!validate_key(ptr, ((size_t)(out - ptr))))
                goto error;

            ptr = out;
        }

        // OPTIONAL ATTRIBUTES

        if ((ptr < end) && (*ptr == 'a')) {

            if (!validate_attributes_bounded(
                    ptr, length - ((size_t)(ptr - line)), &out, total_attrs))
                goto error;

            ptr = out;
        }
    }

    *next = ptr;

    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

char *ov_sdp_create_crlf(const char *start, size_t size, size_t *out) {

    size_t bare = 0;

    if (!start || !out || (size > OV_SDP_MAX_INPUT_BYTES))
        return NULL;

    for (size_t i = 0; i < size; i++)
        if (('\n' == start[i]) && ((0 == i) || ('\r' != start[i - 1])))
            bare++;

    if (0 == bare)
        return NULL;

    char *copy = malloc(size + bare);
    if (!copy)
        return NULL;

    size_t used = 0;

    for (size_t i = 0; i < size; i++) {
        if (('\n' == start[i]) && ((0 == i) || ('\r' != start[i - 1])))
            copy[used++] = '\r';
        copy[used++] = start[i];
    }

    *out = used;
    return copy;
}

/*----------------------------------------------------------------------------*/

static bool validate_lines(const char *start, size_t size);

bool ov_sdp_validate(const char *start, size_t size) {

    size_t length = 0;
    char *copy = ov_sdp_create_crlf(start, size, &length);
    if (!copy)
        return validate_lines(start, size);

    bool result = validate_lines(copy, length);
    ov_arch_explicit_bzero(copy, length);
    free(copy);
    return result;
}

/*----------------------------------------------------------------------------*/

static bool validate_lines(const char *start, size_t size) {

    char *ptr = (char *)start;

    /* (the size ov_sdp_parse reads: what is valid MUST be parsed) */

    if (!start || (size < 32) || (size > OV_SDP_MAX_INPUT_BYTES))
        goto error;

    char *next = NULL;

    /*
     *      Parse the session head,
     *      which MUST start with "v=0\r\n"
     */

    if (!ov_sdp_validate_line(ptr, size - ((size_t)(ptr - start)), &next))
        goto error;
    if (!validate_version(ptr, ((size_t)(next - ptr))))
        goto error;

    ptr = next;
    if (!ov_sdp_validate_line(ptr, size - ((size_t)(ptr - start)), &next))
        goto error;
    if (!validate_origin(ptr, ((size_t)(next - ptr))))
        goto error;

    ptr = next;
    if (!ov_sdp_validate_line(ptr, size - ((size_t)(ptr - start)), &next))
        goto error;
    if (!validate_session_name(ptr, ((size_t)(next - ptr))))
        goto error;

    ptr = next;
    if (!ov_sdp_validate_line(ptr, size - ((size_t)(ptr - start)), &next))
        goto error;

    // OPTIONAL INFO

    if (*ptr == 'i') {

        if (!validate_information(ptr, ((size_t)(next - ptr))))
            goto error;

        ptr = next;
        if (!ov_sdp_validate_line(ptr, size - ((size_t)(ptr - start)), &next))
            goto error;
    }

    // OPTIONAL URI

    if (*ptr == 'u') {

        if (!validate_uri(ptr, ((size_t)(next - ptr))))
            goto error;

        ptr = next;
        if (!ov_sdp_validate_line(ptr, size - ((size_t)(ptr - start)), &next))
            goto error;
    }

    // OPTIONAL EMAIL

    if (*ptr == 'e') {

        if (!validate_content_list(ptr, size - ((size_t)(ptr - start)), &ptr, 'e',
                                   ov_sdp_is_email))
            goto error;

        if (!ov_sdp_validate_line(ptr, size - ((size_t)(ptr - start)), &next))
            goto error;
    }

    // OPTIONAL PHONE

    if (*ptr == 'p') {

        if (!validate_content_list(ptr, size - ((size_t)(ptr - start)), &ptr, 'p',
                                   ov_sdp_is_phone))
            goto error;

        if (!ov_sdp_validate_line(ptr, size - ((size_t)(ptr - start)), &next))
            goto error;
    }

    // OPTIONAL CONNECTION

    if (*ptr == 'c') {

        if (!validate_connection(ptr, ((size_t)(next - ptr)), true, true))
            goto error;

        ptr = next;
        if (!ov_sdp_validate_line(ptr, size - ((size_t)(ptr - start)), &next))
            goto error;
    }

    // OPTIONAL BANDWIDTH

    if (*ptr == 'b') {

        if (!validate_bandwidth_list(ptr, size - ((size_t)(ptr - start)),
                                     &ptr))
            goto error;

        if (!ov_sdp_validate_line(ptr, size - ((size_t)(ptr - start)), &next))
            goto error;
    }

    // MANDATORY TIME

    if (!validate_time(ptr, size - ((size_t)(ptr - start)), &ptr))
        goto error;

    if (!ov_sdp_validate_line(ptr, size - ((size_t)(ptr - start)), &next)) {
        // validate_time advanced ptr past r= / z= lines, next is stale
        next = ptr;
        goto done;
    }

    // OPTIONAL KEY

    if (*ptr == 'k') {

        if (!validate_key(ptr, ((size_t)(next - ptr))))
            goto error;

        ptr = next;
        if (!ov_sdp_validate_line(ptr, size - ((size_t)(ptr - start)), &next))
            goto done;
    }

    // OPTIONAL ATTRIBUTES

    size_t total_attrs = 0;

    if (*ptr == 'a') {

        if (!validate_attributes_bounded(ptr, size - ((size_t)(ptr - start)),
                                         &next, &total_attrs))
            goto error;

        ptr = next;
        if (!ov_sdp_validate_line(ptr, size - ((size_t)(ptr - start)), &next))
            goto done;
    }

    // OPTIONAL MEDIA DESCRIPTIONS

    if (*ptr == 'm') {

        if (!validate_media_descriptions_bounded(
                ptr, size - ((size_t)(ptr - start)), &next, &total_attrs))
            goto error;

    } else {

        /* next is the end of a line nothing above accepted (e.g. x= or a
         * t= after z=), it used to be counted as consumed */
        next = ptr;
    }

done:
    if ((ssize_t)size != next - start) {
        // (never the content: it has the keys of the media, and passwords)
        ov_log_debug("SDP unparsed content at offset %zi of %zu",
                     (ssize_t)(next - start), size);
        goto error;
    }

    return true;
error:
    // (never the content: it has the keys of the media, and passwords)
    if (ptr && (size > (size_t)(ptr - start)))
        ov_log_debug("SDP refused at the line at offset %zu of %zu",
                     (size_t)(ptr - start), size);
    return false;
}
