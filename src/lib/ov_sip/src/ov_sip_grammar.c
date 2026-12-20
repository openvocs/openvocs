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
        @file           ov_sip_grammar.c
        @author         Markus Töpfer

        @date           2022-03-04

        RFC 3261 character classes, token/text predicates and header lookup.

        ------------------------------------------------------------------------
*/
#include "ov_sip_pointer_internal.h"

/*----------------------------------------------------------------------------*/

bool ov_sip_i_is_whitespace(uint8_t item) {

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

const uint8_t *ov_sip_i_skip_whitespace(const uint8_t *ptr, size_t *size) {

    /* The bound is checked BEFORE the byte is read, size is what is left
     * behind ptr. */

    while ((*size > 0) && ov_sip_i_is_whitespace(*ptr)) {

        ptr++;
        (*size)--;
    }

    return ptr;
}

/*----------------------------------------------------------------------------*/

static bool is_control(uint8_t item) {

    if (item < 32)
        return true;

    if (item == 127)
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

static bool is_token(uint8_t item) {

    /* RFC 3261 25.1:
     *
     * token = 1*(alphanum / "-" / "." / "!" / "%" / "*" / "_" / "+" / "`"
     *           / "'" / "~" )
     *
     * This is less than the token of HTTP (any CHAR except CTLs and
     * separators): "#", "$", "&", "^" and "|" are no part of it. */

    if ((item >= 'a') && (item <= 'z'))
        return true;

    if ((item >= 'A') && (item <= 'Z'))
        return true;

    if ((item >= '0') && (item <= '9'))
        return true;

    switch (item) {

    case '-':
    case '.':
    case '!':
    case '%':
    case '*':
    case '_':
    case '+':
    case '`':
    case '\'':
    case '~':
        return true;

    default:
        break;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_i_is_token_string(const uint8_t *start, size_t length) {

    if (!start || length == 0)
        return false;

    for (size_t i = 0; i < length; i++) {

        if (!is_token(start[i]))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool is_linear_whitespace(const uint8_t *start, size_t length) {

    if (!start || length < 3)
        return false;

    if ((start[0] == '\r') && (start[1] == '\n') &&
        ov_sip_i_is_whitespace(start[2]))
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

static const uint8_t *offset_linear_whitespace(const uint8_t *start,
                                                    size_t length) {

    if (!start || length < 3)
        return start;

    if (is_linear_whitespace(start, length))
        return start + 3;

    return start;
}

/*----------------------------------------------------------------------------*/

/*
static uint8_t *offset_whitespace_front(uint8_t *start, size_t size) {

    if (!start)
        goto error;

    if (size == 0)
        goto error;

    uint8_t *ptr = start;

    for (size_t i = 0; i < size; i++) {

        if (!ov_sip_i_is_whitespace(*ptr))
            break;

        ptr++;
    }

    return ptr;
error:
    return NULL;
}
*/
/*----------------------------------------------------------------------------*/
/*
static uint8_t *offset_whitespace_end(uint8_t *start, size_t size) {

    if (!start)
        goto error;

    if (size == 0)
        goto error;

    uint8_t *ptr = start + size - 1;
    if (*ptr == 0) {
        ptr--;
        size--;
    }

    for (size_t i = size; i > 0; i--) {

        if (!ov_sip_i_is_whitespace(*ptr))
            break;

        if (ptr == start)
            break;

        ptr--;
    }

    return ptr;
error:
    return NULL;
}
*/
/*----------------------------------------------------------------------------*/

bool ov_sip_i_is_reason_phrase(const uint8_t *start, size_t length) {

    for (size_t i = 0; i < length; i++) {

        switch (start[i]) {

        case ' ':
            continue;
        case '\t':
            continue;

        default:
            break;
        }

        if (is_control(start[i]))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

static bool is_text(const uint8_t *start, size_t length) {

    const uint8_t *ptr = start;
    const uint8_t *nxt = NULL;
    size_t size = length;

    while (size > 0) {

        if (size >= 3) {

            nxt = ptr;
            nxt = offset_linear_whitespace(ptr, size);

            if (ptr != nxt) {
                ptr = nxt;
                size -= 3;
                continue;
            }
        }

        if (ov_sip_i_is_whitespace(*ptr)) {

            ptr++;
            size--;
            continue;
        }

        if (is_control(*ptr))
            return false;

        ptr++;
        size--;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_i_is_field_content(const uint8_t *start, size_t length) {

    return is_text(start, length);
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

const ov_sip_header *ov_sip_header_get_next(const ov_sip_header *array,
                                              size_t size, size_t *index,
                                              const char *name) {

    if (!array || !name || (size == 0) || !index)
        goto error;

    const ov_sip_header *header = NULL;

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

const ov_sip_header *ov_sip_header_get_unique(const ov_sip_header *array,
                                                size_t size, const char *name) {

    const ov_sip_header *header = NULL;

    if (!array || !name || (size == 0))
        goto error;

    size_t index = 0;
    header = ov_sip_header_get_next(array, size, &index, name);
    if (!header)
        goto error;

    if (ov_sip_header_get_next(array, size, &index, name))
        goto error;

    return header;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

const ov_sip_header *ov_sip_header_get(const ov_sip_header *array,
                                         size_t size, const char *name) {

    size_t index = 0;
    return ov_sip_header_get_next(array, size, &index, name);
}

/*----------------------------------------------------------------------------*/
