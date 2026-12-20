/***
        ------------------------------------------------------------------------

        Copyright 2018 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_stun_grammar.c
        @author         Markus Toepfer

        @date           2018-06-21

        @ingroup        ov_stun

        @brief          Implementation of basic STUN grammar


        ------------------------------------------------------------------------
*/
#include "../include/ov_stun_grammar.h"

static bool is_whitespace(uint8_t c) {

    // (not isspace: that one depends on the locale, and takes no char)
    return (' ' == c) || ('\t' == c) || ('\r' == c) || ('\n' == c) ||
           ('\v' == c) || ('\f' == c);
}

/*----------------------------------------------------------------------------*/

bool ov_stun_grammar_offset_linear_whitespace(const char *start, size_t length,
                                              char **next) {

    if (!start || !next || length < 1)
        return false;

    /* Something behind the whitespace is required. Nothing behind the
     * input is read to find it. */

    size_t i = 0;

    while ((i < length) && is_whitespace((uint8_t)start[i]))
        i++;

    if (i == length)
        return false;

    *next = (char *)start + i;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool is_qdtext_slice(const uint8_t *start, size_t length,
                            bool *has_content) {

    if (!start || length < 1)
        return false;

    // MUST be UTF8
    if (!ov_utf8_validate_sequence(start, length))
        return false;

    for (size_t i = 0; i < length; i++) {

        uint8_t c = start[i];

        // part of a UTF8 character, each of its octets
        if (c > 0x7F) {
            if (has_content)
                *has_content = true;
            continue;
        }

        if ((' ' == c) || ('\t' == c))
            continue;

        // a folded line: CRLF with whitespace behind it
        if (('\r' == c) && (i + 2 < length) && ('\n' == start[i + 1]) &&
            ((' ' == start[i + 2]) || ('\t' == start[i + 2]))) {
            i += 2;
            continue;
        }

        if ((c < 0x21) || (c > 0x7E) || (0x5C == c) || (0x22 == c))
            return false;

        if (has_content)
            *has_content = true;
    }

    return true;
}

bool ov_stun_grammar_is_qdtext(const uint8_t *start, size_t length) {

    /* qdtext = LWS / %x21 / %x23-5B / %x5D-7E / UTF8-NONASCII (RFC 3261)
     *
     * Whitespace is part of it, at each position: a realm is "some realm".
     * What is not is the quote, the backslash and control characters. */

    bool content = false;
    if (!is_qdtext_slice(start, length, &content))
        return false;

    // whitespace alone is no text
    return content;
}

/*----------------------------------------------------------------------------*/

bool ov_stun_grammar_is_quoted_pair(const uint8_t *start, size_t length) {

    if (!start || length != 2)
        return false;

    if (start[0] != 0x5C)
        return false;

    if (start[1] > 0x7F)
        return false;

    if (start[1] == 0x0A)
        return false;

    if (start[1] == 0x0D)
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_stun_grammar_is_quoted_string_content(const uint8_t *start,
                                              size_t length) {

    if (!start || length < 1)
        return false;

    const uint8_t *ptr = start;
    const uint8_t *slash = NULL;
    size_t open = length;
    bool has_content = false;

    while (open > 0) {

        slash = memchr(ptr, 0x5C, open);

        if (!slash) {
            if (!is_qdtext_slice(ptr, open, &has_content))
                return false;
            return has_content;
        }

        size_t prefix = (size_t)(slash - ptr);
        if ((open - prefix) < 2)
            return false;

        if (!ov_stun_grammar_is_quoted_pair(slash, 2))
            return false;

        if (prefix > 0) {
            if (!is_qdtext_slice(ptr, prefix, &has_content))
                return false;
        }

        has_content = true;
        ptr = slash + 2;
        open = length - (size_t)(ptr - start);
    }

    return has_content;
}

/*----------------------------------------------------------------------------*/

static bool is_wsp(uint8_t c) { return (' ' == c) || ('\t' == c); }

/*----------------------------------------------------------------------------*/

/* Length of the SWS at start: [*WSP CRLF] 1*WSP, or nothing. A CRLF must be
 * followed by WSP (a folded line), bare CR, LF, VT or FF are no SWS. */
static size_t sws_length(const uint8_t *start, size_t length) {

    size_t i = 0;

    while ((i < length) && is_wsp(start[i]))
        i++;

    if ((i + 2 < length) && ('\r' == start[i]) && ('\n' == start[i + 1]) &&
        is_wsp(start[i + 2])) {

        i += 2;
        while ((i < length) && is_wsp(start[i]))
            i++;
    }

    return i;
}

/*----------------------------------------------------------------------------*/

bool ov_stun_grammar_is_quoted_string(const uint8_t *start, size_t length) {

    /* quoted-string = SWS DQUOTE *(qdtext / quoted-pair ) DQUOTE
     *
     * SWS = [LWS], LWS = [*WSP CRLF] 1*WSP (RFC 3261 Section 25.1). */

    if (!start || length < 2)
        return false;

    size_t i = sws_length(start, length);

    if (length - i < 2)
        return false;

    if ((start[i] != 0x22) || (start[length - 1] != 0x22))
        return false;

    // empty quoted string
    if (length - i == 2)
        return true;

    return ov_stun_grammar_is_quoted_string_content(start + i + 1,
                                                    length - i - 2);
}
