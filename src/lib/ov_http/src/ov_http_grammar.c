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
        @file           ov_http_grammar.c
        @author         Markus Töpfer

        @date           2020-12-10

        RFC 7230/9110 grammar predicates, whitespace trimming and comma-list parsing.

        ------------------------------------------------------------------------
*/
#include "ov_http_pointer_internal.h"

/*----------------------------------------------------------------------------*/

static bool http_is_separator(uint8_t item) {

    /* separators     = "(" | ")" | "<" | ">" | "@"
                      | "," | ";" | ":" | "\" | <">
                      | "/" | "[" | "]" | "?" | "="
                      | "{" | "}" | SP | HT
    */

    switch (item) {

    case 0x28:
        return true; // "("
    case 0x29:
        return true; // ")"
    case 0x3C:
        return true; // "<"
    case 0x3E:
        return true; // ">"
    case 0x40:
        return true; // "@"
    case 0x2C:
        return true; // ","
    case 0x3B:
        return true; // ";"
    case 0x3A:
        return true; // ":"
    case 0x5C:
        return true; // "\"
    case 0x22:
        return true; // """
    case 0x2F:
        return true; // "/"
    case 0x5B:
        return true; // "["
    case 0x5D:
        return true; // "]"
    case 0x3F:
        return true; // "?"
    case 0x3D:
        return true; // "="
    case 0x7B:
        return true; // "{"
    case 0x7D:
        return true; // "}"
    case 0x20:
        return true; // single space
    case 0x09:
        return true; // horizontal tab
    default:
        break;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_http_i_is_whitespace(uint8_t item) {

    // single space and htab

    switch (item) {

    case 0x20: // single space
        return true;

    case 0x09: // horizontal tab
        return true;

    default:
        break;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool http_is_control(uint8_t item) {

    if (item < 32)
        return true;

    if (item == 127)
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

static bool http_is_token(uint8_t item) {

    // token          = 1*<any CHAR except CTLs or separators>

    if (http_is_control(item))
        return false;

    if (http_is_separator(item))
        return false;

    if (item < 127)
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_http_i_is_token_string(const uint8_t *start, size_t length) {

    if (!start || length == 0)
        return false;

    for (size_t i = 0; i < length; i++) {

        if (!http_is_token(start[i]))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool http_is_linear_whitespace(const uint8_t *start, size_t length) {

    if (!start || length < 3)
        return false;

    if ((start[0] == '\r') && (start[1] == '\n') &&
        ov_http_i_is_whitespace(start[2]))
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

static const uint8_t *http_offset_linear_whitespace(const uint8_t *start,
                                                    size_t length) {

    if (!start || length < 3)
        return start;

    if (http_is_linear_whitespace(start, length))
        return start + 3;

    return start;
}

/*----------------------------------------------------------------------------*/

static bool http_is_text(const uint8_t *start, size_t length) {

    const uint8_t *ptr = start;
    const uint8_t *nxt = NULL;
    size_t size = length;

    while (size > 0) {

        if (size >= 3) {

            nxt = ptr;
            nxt = http_offset_linear_whitespace(ptr, size);

            if (ptr != nxt) {
                ptr = nxt;
                size -= 3;
                continue;
            }
        }

        if (ov_http_i_is_whitespace(*ptr)) {

            ptr++;
            size--;
            continue;
        }

        if (http_is_control(*ptr))
            return false;

        ptr++;
        size--;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_http_i_is_reason_phrase(const uint8_t *start, size_t length) {

    for (size_t i = 0; i < length; i++) {

        switch (start[i]) {

        case ' ':
            continue;
        case '\t':
            continue;

        default:
            break;
        }

        if (http_is_control(start[i]))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool http_is_quoted_pair(const uint8_t *start, size_t length) {

    if (!start)
        goto error;

    if (2 > length)
        goto error;

    // quoted-pair = "\" ( HTAB / SP / VCHAR / obs-text )
    // obs-text = %x80-FF

    if (start[0] != 0x5C)
        goto error;

    if (ov_http_i_is_whitespace(start[1]))
        return true;

    if (http_is_control(start[1]))
        return false;

    // VCHAR 32 (space -> 0xff without 127 (DEL))

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool http_is_qd_char(const uint8_t item) {

    /*
        qdtext = HTAB / SP / "!" / %x23-5B ; '#'-'['
        / %x5D-7E ; ']'-'~'
        / obs-text
    */

    // obs text
    if (item >= 0x80)
        return true;

    if (item == 0x5C)
        return false;

    if ((item >= 0x23) && (item <= 0x7E))
        return true;

    if (ov_http_i_is_whitespace(item))
        return true;

    switch (item) {

    case '!':
    case '#':
    case '-':
    case '[':
    case ']':
    case '~':
        return true;
    default:
        break;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_http_i_is_quoted_string(const uint8_t *start, size_t length) {

    if (!start)
        return false;

    if (length < 2)
        return false;

    // quoted-string = DQUOTE *( qdtext / quoted-pair ) DQUOTE

    if (start[0] != 0x22)
        return false;

    if (start[length - 1] != 0x22)
        return false;

    // empty quoted string
    if (length == 2)
        return true;

    size_t open = length - 2;
    uint8_t *ptr = (uint8_t *)start + 1;

    while (open > 0) {

        if (http_is_qd_char(ptr[0])) {
            ptr++;
            open--;
            continue;
        }

        if (open < 2)
            goto error;

        if (!http_is_quoted_pair(ptr, open))
            goto error;

        ptr += 2;
        open -= 2;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_http_i_is_field_content(const uint8_t *start, size_t length) {

    return http_is_text(start, length);
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

static uint8_t *offset_http_whitespace_front(uint8_t *start, size_t size) {

    if (!start)
        goto error;

    if (size == 0)
        goto error;

    uint8_t *ptr = start;

    for (size_t i = 0; i < size; i++) {

        if (!ov_http_i_is_whitespace(*ptr))
            break;

        ptr++;
    }

    return ptr;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

static uint8_t *offset_http_whitespace_end(uint8_t *start, size_t size) {

    if (!start)
        goto error;

    if (size == 0)
        goto error;

    uint8_t *ptr = start + size - 1;
    if (*ptr == 0) {
        if (size == 1)
            return NULL;
        ptr--;
        size--;
    }

    for (size_t i = size; i > 0; i--) {

        if (!ov_http_i_is_whitespace(*ptr))
            break;

        if (ptr == start)
            break;

        ptr--;
    }

    return ptr;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_http_pointer_parse_comma_list_item(const uint8_t *start, size_t length,
                                           uint8_t **item, size_t *item_len,
                                           uint8_t **next) {

    if (!start || (length == 0) || !item || !item_len || !next)
        goto error;

    uint8_t *ptr = NULL;
    uint8_t *comma = NULL;

    /* offset intro whitespace */
    ptr = offset_http_whitespace_front((uint8_t *)start, length);

    /* Whitespace only without comma ? */
    if ((ssize_t)length == (ptr - start))
        goto error;

    comma = memchr(ptr, ',', length - ((size_t)(ptr - start)));

    if (!comma) {

        *item = ptr;
        ptr = offset_http_whitespace_end(ptr, (length - ((size_t)(ptr - start))));

        if (ptr == NULL)
            goto error;

        *item_len = (size_t)((ptr - *item) + 1);

        *next = NULL;
        goto done;
    }

    /* Comma found */

    if (comma == start)
        goto error;

    /* Whitespace only ? */

    if (comma == ptr)
        goto error;

    *next = comma + 1;
    *item = ptr;

    ptr = offset_http_whitespace_end(ptr, ((size_t)(comma - ptr)));
    if (ptr == NULL)
        goto error;

    *item_len = (size_t)((ptr - *item) + 1);

done:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

const uint8_t *ov_http_pointer_find_item_in_comma_list(const uint8_t *start,
                                                       size_t length,
                                                       const uint8_t *string,
                                                       size_t string_length,
                                                       bool case_ignore) {

    if (!start || (length == 0) || !string || (string_length == 0))
        goto error;

    uint8_t *next = (uint8_t *)start;
    uint8_t *item = NULL;
    size_t len = 0;
    const uint8_t *end = start + length;

    while (next) {

        /* RFC 9110 5.6.1: empty elements ("a,, b", "a, ,b", "a,") are
         * no error of the list, they are skipped */
        while ((next < end) &&
               ((',' == *next) || ov_http_i_is_whitespace(*next)))
            next++;

        if (next == end)
            break;

        if (!ov_http_pointer_parse_comma_list_item(
                next, length - ((size_t)(next - start)), &item, &len, &next))
            goto error;

        OV_ASSERT(item);

        if (string_length != len)
            continue;

        if (case_ignore) {

            if (0 == strncasecmp((char *)item, (char *)string, len))
                return item;

        } else {

            /* Here we do support byte instead of char! */
            if (0 == memcmp(item, string, len))
                return item;
        }
    }

error:
    return NULL;
}

/*----------------------------------------------------------------------------*/
