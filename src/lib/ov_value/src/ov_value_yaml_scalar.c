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
*//**
        @file           ov_value_yaml_scalar.c
        @author         Markus Töpfer

        @date           2026-12-09

        @ingroup        ov_value

        @brief          YAML 1.2 Core Schema scalar classification and quoted/block/plain scalar parsers.

        ------------------------------------------------------------------------
*/
#include "ov_value_yaml_internal.h"

#include <ctype.h>
#include <ov_log/ov_log.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      CORE SCHEMA SCALAR CLASSIFICATION (INT64 + DOUBLE + BOOL + NULL)
 *
 *      ------------------------------------------------------------------------
 */

bool ov_value_yaml_is_null(const char *s, size_t len) {

    if (0 == len)
        return true;
    if (1 == len && s[0] == '~')
        return true;
    if (4 == len &&
        (0 == memcmp(s, "null", 4) || 0 == memcmp(s, "Null", 4) ||
         0 == memcmp(s, "NULL", 4)))
        return true;
    return false;
}

bool ov_value_yaml_is_bool(const char *s, size_t len, bool *out_val) {

    if (4 == len &&
        (0 == memcmp(s, "true", 4) || 0 == memcmp(s, "True", 4) ||
         0 == memcmp(s, "TRUE", 4))) {
        if (out_val)
            *out_val = true;
        return true;
    }

    if (5 == len &&
        (0 == memcmp(s, "false", 5) || 0 == memcmp(s, "False", 5) ||
         0 == memcmp(s, "FALSE", 5))) {
        if (out_val)
            *out_val = false;
        return true;
    }

    return false;
}

bool ov_value_yaml_is_yaml11_bool(const char *s, size_t len) {

    static const char *words[] = {"yes", "no", "on", "off", "y", "n"};

    if (!s || 0 == len || 3 < len)
        return false;

    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {

        if (len != strlen(words[i]))
            continue;

        size_t k = 0;
        while (k < len && tolower((unsigned char)s[k]) == words[i][k])
            k++;

        if (k == len)
            return true;
    }

    return false;
}

bool ov_value_yaml_parse_int(const char *s, size_t len, int64_t *out_val) {

    if (!s || 0 == len || len > 64)
        return false;

    /* Octal: 0o[0-7]+ */
    if (len >= 3 && s[0] == '0' && s[1] == 'o') {
        uint64_t acc = 0;
        for (size_t i = 2; i < len; i++) {
            if (s[i] < '0' || s[i] > '7')
                return false;
            uint64_t d = (uint64_t)(s[i] - '0');
            if (acc > ((uint64_t)INT64_MAX - d) / 8ULL)
                return false;
            acc = acc * 8ULL + d;
        }
        if (out_val)
            *out_val = (int64_t)acc;
        return true;
    }

    /* Hex: 0x[0-9a-fA-F]+ */
    if (len >= 3 && s[0] == '0' && s[1] == 'x') {
        uint64_t acc = 0;
        for (size_t i = 2; i < len; i++) {
            uint64_t d = 0;
            if (s[i] >= '0' && s[i] <= '9')
                d = (uint64_t)(s[i] - '0');
            else if (s[i] >= 'a' && s[i] <= 'f')
                d = (uint64_t)(10 + s[i] - 'a');
            else if (s[i] >= 'A' && s[i] <= 'F')
                d = (uint64_t)(10 + s[i] - 'A');
            else
                return false;
            if (acc > ((uint64_t)INT64_MAX - d) / 16ULL)
                return false;
            acc = acc * 16ULL + d;
        }
        if (out_val)
            *out_val = (int64_t)acc;
        return true;
    }

    /* Decimal: [+-]?[0-9]+ */
    size_t i = 0;
    bool neg = false;
    if (s[i] == '-') {
        neg = true;
        i++;
    } else if (s[i] == '+') {
        i++;
    }

    if (i >= len)
        return false;

    uint64_t limit = neg ? ((uint64_t)INT64_MAX + 1ULL) : (uint64_t)INT64_MAX;
    uint64_t acc = 0;

    for (; i < len; i++) {
        if (s[i] < '0' || s[i] > '9')
            return false;
        uint64_t d = (uint64_t)(s[i] - '0');
        if (acc > (limit - d) / 10ULL)
            return false;
        acc = acc * 10ULL + d;
    }

    if (out_val) {
        *out_val =
            neg ? (acc == (uint64_t)INT64_MAX + 1ULL ? INT64_MIN
                                                     : -(int64_t)acc)
                : (int64_t)acc;
    }
    return true;
}

bool ov_value_yaml_parse_double(const char *s, size_t len, double *out_val) {

    if (!s || 0 == len || len > 128)
        return false;

    size_t i = 0;
    if (s[i] == '+' || s[i] == '-')
        i++;
    if (i >= len)
        return false;

    size_t int_digits = 0;
    while (i < len && s[i] >= '0' && s[i] <= '9') {
        int_digits++;
        i++;
    }

    bool has_dot = false;
    size_t frac_digits = 0;
    if (i < len && s[i] == '.') {
        has_dot = true;
        i++;
        while (i < len && s[i] >= '0' && s[i] <= '9') {
            frac_digits++;
            i++;
        }
    }

    if (0 == int_digits && 0 == frac_digits)
        return false;

    bool has_exp = false;
    if (i < len && (s[i] == 'e' || s[i] == 'E')) {
        has_exp = true;
        i++;
        if (i < len && (s[i] == '+' || s[i] == '-'))
            i++;
        size_t exp_digits = 0;
        while (i < len && s[i] >= '0' && s[i] <= '9') {
            exp_digits++;
            i++;
        }
        if (0 == exp_digits)
            return false;
    }

    if (i != len)
        return false;

    UNUSED(has_dot);
    UNUSED(has_exp);

    char tmp[130];
    memcpy(tmp, s, len);
    tmp[len] = '\0';

    char *end = NULL;
    double d = ov_value_strtod(tmp, &end);
    /* Overflow is refused. Underflow (ERANGE with a finite result) keeps
     * what strtod returned: 0 or a subnormal of the right sign */
    if (!end || end != tmp + len || !isfinite(d) ||
        (errno == ERANGE && fabs(d) > DBL_MIN))
        return false;

    if (out_val)
        *out_val = d;
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      SCALARS
 *
 *      ------------------------------------------------------------------------
 */

static bool parse_hex_n(YamlParser *p, size_t n, uint64_t *out) {

    uint64_t cp = 0;
    for (size_t i = 0; i < n; i++) {
        if (at_end(p)) {
            yaml_error(p, OV_VALUE_ERR_INVALID_ESCAPE, "Truncated hex escape");
            return false;
        }
        uint8_t c = peek(p);
        uint64_t d = 0;
        if (c >= '0' && c <= '9')
            d = (uint64_t)(c - '0');
        else if (c >= 'a' && c <= 'f')
            d = (uint64_t)(10 + c - 'a');
        else if (c >= 'A' && c <= 'F')
            d = (uint64_t)(10 + c - 'A');
        else {
            yaml_error(p, OV_VALUE_ERR_INVALID_ESCAPE,
                       "Invalid hex digit in escape");
            return false;
        }
        cp = (cp << 4) | d;
        advance(p);
    }
    *out = cp;
    return true;
}

static bool push_utf8(ov_buffer *out, uint64_t cp, YamlParser *p) {

    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        yaml_error(p, OV_VALUE_ERR_INVALID_ESCAPE,
                   "Invalid Unicode escape U+%04" PRIX64, cp);
        return false;
    }
    uint8_t enc[4] = {0};
    uint8_t *ep = enc;
    uint64_t used = 0;
    if (!ov_utf8_encode_code_point(cp, &ep, sizeof(enc), &used) || 0 == used) {
        yaml_error(p, OV_VALUE_ERR_UTF8, "UTF-8 encode failed");
        return false;
    }
    return buf_bytes(out, enc, (size_t)used, p);
}

static bool check_quoted_cont_line(YamlParser *p, int min_indent) {

    if (at_doc_boundary(p)) {
        yaml_error(p, OV_VALUE_ERR_SYNTAX,
                   "Document marker inside multiline quoted scalar");
        return false;
    }

    size_t spaces = 0;
    while (p->pos + spaces < p->len && p->buf[p->pos + spaces] == ' ')
        spaces++;
    size_t blanks = spaces;
    while (p->pos + blanks < p->len && is_blank(p->buf[p->pos + blanks]))
        blanks++;
    size_t after = p->pos + blanks;

    /* Empty/whitespace-only line does not need indentation check */
    if (after >= p->len || is_break(p->buf[after])) {
        advance_n(p, blanks);
        return true;
    }

    if (min_indent >= 0 && (int)spaces <= min_indent) {
        yaml_error(p, OV_VALUE_ERR_INDENTATION,
                   "Insufficient indentation in multiline quoted scalar");
        return false;
    }

    advance_n(p, blanks);
    return true;
}

char *ov_value_yaml_i_parse_double_quoted(YamlParser *p, int min_indent,
                                          size_t *out_len) {

    advance(p); /* '"' */
    ov_buffer *out = ov_buffer_create(64);
    if (!out) {
        yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }

    /* what escapes wrote ("\t", "\ ") stays at the end of a line, only
     * blanks of the line itself are cut */
    size_t escaped = 0;

    bool closed = false;
    while (!at_end(p)) {
        uint8_t c = peek(p);
        if (c == '"') {
            advance(p);
            closed = true;
            break;
        }
        if (c == '\\') {
            advance(p);
            if (at_end(p)) {
                yaml_error(p, OV_VALUE_ERR_UNEXPECTED_EOF,
                           "Unterminated escape");
                goto fail;
            }
            uint8_t esc = peek(p);
            if (is_break(esc)) {
                advance(p);
                if (!check_quoted_cont_line(p, min_indent))
                    goto fail;
                continue;
            }
            advance(p);
            switch (esc) {
            case 'a':
                if (!buf_byte(out, '\a', p))
                    goto fail;
                break;
            case 'b':
                if (!buf_byte(out, '\b', p))
                    goto fail;
                break;
            case 't':
            case '\t':
                if (!buf_byte(out, '\t', p))
                    goto fail;
                break;
            case 'n':
                if (!buf_byte(out, '\n', p))
                    goto fail;
                break;
            case 'v':
                if (!buf_byte(out, '\v', p))
                    goto fail;
                break;
            case 'f':
                if (!buf_byte(out, '\f', p))
                    goto fail;
                break;
            case 'r':
                if (!buf_byte(out, '\r', p))
                    goto fail;
                break;
            case 'e':
                if (!buf_byte(out, 0x1B, p))
                    goto fail;
                break;
            case ' ':
                if (!buf_byte(out, ' ', p))
                    goto fail;
                break;
            case '"':
                if (!buf_byte(out, '"', p))
                    goto fail;
                break;
            case '/':
                if (!buf_byte(out, '/', p))
                    goto fail;
                break;
            case '\\':
                if (!buf_byte(out, '\\', p))
                    goto fail;
                break;
            case 'N':
                if (!push_utf8(out, 0x85, p))
                    goto fail;
                break;
            case '_':
                if (!push_utf8(out, 0xA0, p))
                    goto fail;
                break;
            case 'L':
                if (!push_utf8(out, 0x2028, p))
                    goto fail;
                break;
            case 'P':
                if (!push_utf8(out, 0x2029, p))
                    goto fail;
                break;
            case 'x': {
                uint64_t cp = 0;
                if (!parse_hex_n(p, 2, &cp) || !push_utf8(out, cp, p))
                    goto fail;
                break;
            }
            case 'u': {
                uint64_t cp = 0;
                if (!parse_hex_n(p, 4, &cp))
                    goto fail;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    if (peek(p) != '\\' || peek_at(p, 1) != 'u') {
                        yaml_error(p, OV_VALUE_ERR_INVALID_ESCAPE,
                                   "Unpaired high UTF-16 surrogate");
                        goto fail;
                    }
                    advance_n(p, 2);
                    uint64_t low = 0;
                    if (!parse_hex_n(p, 4, &low) || low < 0xDC00 ||
                        low > 0xDFFF) {
                        yaml_error(p, OV_VALUE_ERR_INVALID_ESCAPE,
                                   "Invalid low UTF-16 surrogate");
                        goto fail;
                    }
                    cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                }
                if (!push_utf8(out, cp, p))
                    goto fail;
                break;
            }
            case 'U': {
                uint64_t cp = 0;
                if (!parse_hex_n(p, 8, &cp) || !push_utf8(out, cp, p))
                    goto fail;
                break;
            }
            default:
                yaml_error(p, OV_VALUE_ERR_INVALID_ESCAPE,
                           "Invalid escape '\\%c'", esc);
                goto fail;
            }
            escaped = out->length;
            continue;
        }
        if (is_break(c)) {
            while (out->length > escaped &&
                   is_blank(out->start[out->length - 1]))
                out->length--;
            size_t breaks = 0;
            while (!at_end(p) && is_break(peek(p))) {
                advance(p);
                breaks++;
                if (!check_quoted_cont_line(p, min_indent))
                    goto fail;
            }
            if (breaks == 1) {
                if (!buf_byte(out, ' ', p))
                    goto fail;
            } else {
                for (size_t i = 1; i < breaks; i++)
                    if (!buf_byte(out, '\n', p))
                        goto fail;
            }
            continue;
        }
        if (c == '\0') {
            yaml_error(p, OV_VALUE_ERR_SYNTAX, "NUL byte in string");
            goto fail;
        }
        if (!buf_byte(out, c, p))
            goto fail;
        advance(p);
    }

    if (!closed) {
        yaml_error(p, OV_VALUE_ERR_UNEXPECTED_EOF,
                   "Unterminated double-quoted string");
        goto fail;
    }

    *out_len = out->length;
    char *s = buf_cstr(out, p);
    ov_buffer_free(out);
    return s;

fail:
    ov_buffer_free(out);
    return NULL;
}

char *ov_value_yaml_i_parse_single_quoted(YamlParser *p, int min_indent,
                                          size_t *out_len) {

    advance(p); /* '\'' */
    ov_buffer *out = ov_buffer_create(64);
    if (!out) {
        yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }

    bool closed = false;
    while (!at_end(p)) {
        uint8_t c = peek(p);
        if (c == '\'') {
            if (peek_at(p, 1) == '\'') {
                if (!buf_byte(out, '\'', p))
                    goto fail;
                advance_n(p, 2);
                continue;
            }
            advance(p);
            closed = true;
            break;
        }
        if (is_break(c)) {
            while (out->length > 0 && is_blank(out->start[out->length - 1]))
                out->length--;
            size_t breaks = 0;
            while (!at_end(p) && is_break(peek(p))) {
                advance(p);
                breaks++;
                if (!check_quoted_cont_line(p, min_indent))
                    goto fail;
            }
            if (breaks == 1) {
                if (!buf_byte(out, ' ', p))
                    goto fail;
            } else {
                for (size_t i = 1; i < breaks; i++)
                    if (!buf_byte(out, '\n', p))
                        goto fail;
            }
            continue;
        }
        if (c == '\0') {
            yaml_error(p, OV_VALUE_ERR_SYNTAX, "NUL byte in string");
            goto fail;
        }
        if (!buf_byte(out, c, p))
            goto fail;
        advance(p);
    }

    if (!closed) {
        yaml_error(p, OV_VALUE_ERR_UNEXPECTED_EOF,
                   "Unterminated single-quoted string");
        goto fail;
    }

    *out_len = out->length;
    char *s = buf_cstr(out, p);
    ov_buffer_free(out);
    return s;

fail:
    ov_buffer_free(out);
    return NULL;
}

char *ov_value_yaml_i_parse_block_scalar(YamlParser *p, int parent_indent,
                                size_t *out_len) {

    bool folded = (peek(p) == '>');
    advance(p);

    enum { CHOMP_CLIP = 0, CHOMP_STRIP = 1, CHOMP_KEEP = 2 } chomp = CHOMP_CLIP;
    int explicit_indent = 0;

    for (int i = 0; i < 2 && !at_end(p); i++) {
        uint8_t c = peek(p);
        if (c == '-' && chomp == CHOMP_CLIP) {
            chomp = CHOMP_STRIP;
            advance(p);
        } else if (c == '+' && chomp == CHOMP_CLIP) {
            chomp = CHOMP_KEEP;
            advance(p);
        } else if (c >= '1' && c <= '9' && explicit_indent == 0) {
            explicit_indent = (int)(c - '0');
            advance(p);
        } else {
            break;
        }
    }

    bool saw_blank = (!at_end(p) && is_blank(peek(p)));
    skip_blanks(p);
    if (!at_end(p) && peek(p) == '#') {
        if (!saw_blank) {
            yaml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Comment after block scalar indicator requires whitespace");
            return NULL;
        }
        skip_to_eol(p);
    }
    if (!at_end(p) && !is_break(peek(p))) {
        yaml_error(p, OV_VALUE_ERR_SYNTAX,
                   "Trailing content in block scalar header");
        return NULL;
    }
    if (!at_end(p))
        advance(p);

    /* YAML 1.2.2, 8.1.1.1: n + the indicator, n is the indentation of the
     * parent node, which is -1 for the root ([211] l-bare-document): "|2" at the
     * root is an indentation of 1, and "  ab" below it is " ab". (libyaml
     * takes n as 0 there. An encoder which wants to be read the same by all
     * of them writes no indicator at the root, as this one.) */
    int content_indent =
        (explicit_indent > 0) ? (parent_indent + explicit_indent) : -1;

    ov_buffer *out = ov_buffer_create(128);
    if (!out) {
        yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }

    size_t leading_empty = 0;
    size_t max_empty_spaces = 0;
    size_t pending_empty = 0;
    bool have_content = false;
    bool prev_more_indented = false;

    while (!at_end(p)) {
        size_t line_start = p->pos;
        size_t spaces = 0;
        while (p->pos + spaces < p->len && p->buf[p->pos + spaces] == ' ')
            spaces++;

        size_t after = p->pos + spaces;

        /* a line of spaces only is empty up to the indentation of the
         * content, the spaces beyond it are content */
        if ((after >= p->len || is_break(p->buf[after])) &&
            (content_indent < 0 || (int)spaces <= content_indent)) {
            if (content_indent < 0) {
                if (spaces > max_empty_spaces)
                    max_empty_spaces = spaces;
                leading_empty++;
            } else {
                pending_empty++;
            }
            advance_n(p, spaces);
            if (!at_end(p))
                advance(p);
            continue;
        }

        if (spaces == 0 && (is_doc_start_at(p, line_start, 0) ||
                            is_doc_end_at(p, line_start, 0)))
            break;

        if (content_indent < 0) {
            if (after < p->len && p->buf[after] == '\t' &&
                (int)spaces <= parent_indent) {
                yaml_error(p, OV_VALUE_ERR_INDENTATION,
                           "Tab character cannot indent block scalar");
                goto fail;
            }
            if ((int)spaces <= parent_indent)
                break;
            if (max_empty_spaces > spaces) {
                yaml_error(p, OV_VALUE_ERR_INDENTATION,
                           "Over-indented leading blank line in block scalar");
                goto fail;
            }
            content_indent = (int)spaces;
            for (size_t i = 0; i < leading_empty; i++)
                if (!buf_byte(out, '\n', p))
                    goto fail;
        } else if ((int)spaces < content_indent) {
            break;
        }

        advance_n(p, (size_t)content_indent);
        bool more_indented =
            ((int)spaces > content_indent || peek(p) == '\t');

        if (have_content) {
            if (!folded || prev_more_indented || more_indented) {
                for (size_t i = 0; i <= pending_empty; i++)
                    if (!buf_byte(out, '\n', p))
                        goto fail;
            } else if (pending_empty == 0) {
                if (!buf_byte(out, ' ', p))
                    goto fail;
            } else {
                for (size_t i = 0; i < pending_empty; i++)
                    if (!buf_byte(out, '\n', p))
                        goto fail;
            }
        } else {
            /* empty lines before the first content of an explicit
             * indentation (|2, >2): no others counted them */
            for (size_t i = 0; i < pending_empty; i++)
                if (!buf_byte(out, '\n', p))
                    goto fail;
        }

        pending_empty = 0;
        have_content = true;
        prev_more_indented = more_indented;

        while (!at_end(p) && !is_break(peek(p))) {
            uint8_t c = peek(p);
            if (c == '\0') {
                yaml_error(p, OV_VALUE_ERR_SYNTAX, "NUL byte in block scalar");
                goto fail;
            }
            if (!buf_byte(out, c, p))
                goto fail;
            advance(p);
        }
        if (!at_end(p))
            advance(p);
    }

    if (!have_content) {
        if (chomp == CHOMP_KEEP) {
            for (size_t i = 0; i < leading_empty + pending_empty; i++)
                if (!buf_byte(out, '\n', p))
                    goto fail;
        }
    } else if (chomp == CHOMP_CLIP) {
        if (!buf_byte(out, '\n', p))
            goto fail;
    } else if (chomp == CHOMP_KEEP) {
        for (size_t i = 0; i <= pending_empty; i++)
            if (!buf_byte(out, '\n', p))
                goto fail;
    }

    *out_len = out->length;
    char *s = buf_cstr(out, p);
    ov_buffer_free(out);
    return s;

fail:
    ov_buffer_free(out);
    return NULL;
}

char *ov_value_yaml_i_parse_plain_scalar(YamlParser *p, int min_indent, bool in_flow,
                                size_t *out_len) {

    ov_buffer *out = ov_buffer_create(64);
    if (!out) {
        yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }

    /* "? " starts an explicit mapping key, never a plain scalar: refused,
     * not read as the text "? key" */
    if (!at_end(p) && peek(p) == '?' && is_ws_or_eof(p, 1)) {
        yaml_error(p, OV_VALUE_ERR_SYNTAX,
                   "Explicit mapping keys ('? ') are not supported");
        goto fail;
    }

    /* a tag or an anchor where this parser reads none (keys of flow
     * mappings): refused, not read as the text "!!str" */
    if (!at_end(p) && (peek(p) == '!' || peek(p) == '&')) {
        yaml_error(p, OV_VALUE_ERR_SYNTAX,
                   "A tag or an anchor is not supported here");
        goto fail;
    }

    /* YAML 1.2 reserved/directive indicators cannot start a plain scalar */
    if (!at_end(p) &&
        (peek(p) == '%' || peek(p) == '@' || peek(p) == '`')) {
        yaml_error(p, OV_VALUE_ERR_SYNTAX,
                   "Reserved indicator '%c' cannot start a plain scalar",
                   peek(p));
        goto fail;
    }

    /* An alias or a block scalar within a flow collection: refused, not read
     * as the text "*name" */
    if (in_flow && !at_end(p) &&
        (peek(p) == '*' || peek(p) == '|' || peek(p) == '>')) {
        yaml_error(p, OV_VALUE_ERR_SYNTAX,
                   "'%c' cannot start a plain scalar within [] or {}",
                   peek(p));
        goto fail;
    }

    /* YAML 1.2 ns-plain-first: '-', '?', ':' may only start a plain scalar
     * when immediately followed by a non-blank, non-break (and in flow
     * context, non-flow-indicator) character. */
    if (!at_end(p) && (peek(p) == '-' || peek(p) == '?' || peek(p) == ':')) {
        if (is_ws_or_eof(p, 1) || (in_flow && is_flow_ind(peek_at(p, 1)))) {
            yaml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Invalid plain scalar starting with '%c'", peek(p));
            goto fail;
        }
    }

    while (!at_end(p)) {
        uint8_t c = peek(p);
        if (c == '\0') {
            yaml_error(p, OV_VALUE_ERR_SYNTAX, "NUL byte in plain scalar");
            goto fail;
        }
        if (in_flow && is_flow_ind(c))
            break;
        if (c == ':' && (is_ws_or_eof(p, 1) ||
                         (in_flow && is_flow_ind(peek_at(p, 1)))))
            break;
        if (c == '#' && out->length > 0 && is_blank(out->start[out->length - 1]))
            break;

        if (is_break(c)) {
            while (out->length > 0 && is_blank(out->start[out->length - 1]))
                out->length--;

            size_t sp = p->pos, sl = p->line, sc = p->col;
            size_t breaks = 0;
            bool cont = false;

            while (!at_end(p)) {
                if (is_break(peek(p))) {
                    advance(p);
                    breaks++;
                    continue;
                }
                /* indentation: spaces only; then blanks (tabs too)
                 * which separate, a line of blanks only is empty */
                size_t spaces = 0;
                while (p->pos + spaces < p->len &&
                       p->buf[p->pos + spaces] == ' ')
                    spaces++;
                size_t blanks = spaces;
                while (p->pos + blanks < p->len &&
                       is_blank(p->buf[p->pos + blanks]))
                    blanks++;
                size_t after = p->pos + blanks;
                if (after >= p->len)
                    break;
                if (is_break(p->buf[after])) {
                    advance_n(p, blanks);
                    continue;
                }
                if (p->buf[after] == '#')
                    break;
                if (spaces == 0 && (is_doc_start_at(p, p->pos, 0) ||
                                    is_doc_end_at(p, p->pos, 0))) {
                    if (in_flow) {
                        yaml_error(p, OV_VALUE_ERR_SYNTAX,
                                   "Document marker inside flow scalar");
                        goto fail;
                    }
                    break;
                }
                if (min_indent >= 0 && (int)spaces <= min_indent) {
                    if (in_flow) {
                        yaml_error(p, OV_VALUE_ERR_INDENTATION,
                                   "Insufficient indentation in flow scalar");
                        goto fail;
                    }
                    break;
                }
                if (in_flow && is_flow_ind(p->buf[after]))
                    break;

                /* more indented than the node: "- " is text of the
                 * scalar, no sequence entry */
                advance_n(p, blanks);
                cont = true;
                break;
            }

            if (!cont) {
                p->pos = sp;
                p->line = sl;
                p->col = sc;
                break;
            }

            if (breaks == 1) {
                if (!buf_byte(out, ' ', p))
                    goto fail;
            } else {
                for (size_t i = 1; i < breaks; i++)
                    if (!buf_byte(out, '\n', p))
                        goto fail;
            }
            continue;
        }

        if (!buf_byte(out, c, p))
            goto fail;
        advance(p);
    }

    while (out->length > 0 && is_blank(out->start[out->length - 1]))
        out->length--;

    *out_len = out->length;
    char *s = buf_cstr(out, p);
    ov_buffer_free(out);
    return s;

fail:
    ov_buffer_free(out);
    return NULL;
}

static ov_value *resolve_scalar(YamlParser *p, const char *s, size_t len,
                                bool quoted, YamlTag tag) {

    if (!count_node(p))
        return NULL;

    /* The readers of scalars bound what they collect already: this one
     * bounds whatever comes here, by any path */
    if (len > p->cfg.limits.max_string_length) {
        yaml_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                   "YAML scalar exceeds max_string_length (%zu)",
                   p->cfg.limits.max_string_length);
        return NULL;
    }

    if (tag == TAG_STR)
        return ov_value_string_len(s, len);

    if (tag == TAG_NULL) {
        if (!ov_value_yaml_is_null(s, len)) {
            yaml_error(p, OV_VALUE_ERR_SYNTAX, "Invalid !!null scalar");
            return NULL;
        }
        return ov_value_null();
    }

    if (tag == TAG_BOOL) {
        bool b = false;
        if (!ov_value_yaml_is_bool(s, len, &b)) {
            yaml_error(p, OV_VALUE_ERR_SYNTAX, "Invalid !!bool scalar");
            return NULL;
        }
        return ov_value_bool(b);
    }

    if (tag == TAG_INT) {
        int64_t i64 = 0;
        if (!ov_value_yaml_parse_int(s, len, &i64)) {
            yaml_error(p, OV_VALUE_ERR_SYNTAX, "Invalid !!int scalar");
            return NULL;
        }
        return ov_value_int(i64);
    }

    if (tag == TAG_FLOAT) {
        double d = 0.0;
        if (!ov_value_yaml_parse_double(s, len, &d)) {
            yaml_error(p, OV_VALUE_ERR_SYNTAX, "Invalid !!float scalar");
            return NULL;
        }
        return ov_value_double(d);
    }

    if (tag == TAG_MAP || tag == TAG_SEQ) {
        yaml_error(p, OV_VALUE_ERR_SYNTAX,
                   "Scalar cannot carry !!map or !!seq tag");
        return NULL;
    }

    if (quoted)
        return ov_value_string_len(s, len);

    if (ov_value_yaml_is_null(s, len))
        return ov_value_null();

    bool b = false;
    if (ov_value_yaml_is_bool(s, len, &b))
        return ov_value_bool(b);

    int64_t i64 = 0;
    if (ov_value_yaml_parse_int(s, len, &i64))
        return ov_value_int(i64);

    double d = 0.0;
    if (ov_value_yaml_parse_double(s, len, &d))
        return ov_value_double(d);

    /* Written as a bool most of the time, but a string in YAML 1.2: a
     * setting which wants a bool would take it as not set */
    if (ov_value_yaml_is_yaml11_bool(s, len))
        ov_log_warning("YAML: %.*s is a string, not a boolean - write "
                       "true or false for a boolean",
                       (int)len, s);

    return ov_value_string_len(s, len);
}

/*----------------------------------------------------------------------------*/

ov_value *ov_value_yaml_i_resolve_scalar(YamlParser *p, const char *s, size_t len,
                                bool quoted, YamlTag tag) {

    ov_value *v = resolve_scalar(p, s, len, quoted, tag);

    /* Each refusal above sets its error, a value which could not be
     * allocated did not: the caller got NULL and an error without code.
     * The first error stays, this one is for the allocations only. */
    if (!v)
        yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");

    return v;
}
