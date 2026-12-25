/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_value_toml_decode.c
        @author         Markus Töpfer

        @date           2026-12-09

        @ingroup        ov_value

        @brief          TOML 1.0 decoder directly targeting ov_value.

        ------------------------------------------------------------------------
*/
#include "ov_value_internal.h"

#include <errno.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define TOML_ENCODE_MAX_DEPTH 256

/*
 *      ------------------------------------------------------------------------
 *
 *      PARSER STATE & HELPERS
 *
 *      ------------------------------------------------------------------------
 */

typedef struct TomlParser {

    const uint8_t *buf;
    size_t len;
    size_t pos;

    size_t line;
    size_t col;

    ov_value_config cfg;
    ov_value_error *err;
    bool failed;

    size_t depth;
    size_t node_count;

    /* Pointer-keyed sets (ov_dict_intptr_key_config) tracking TOML 1.0 table
     * redefinition rules:
     * - explicit_tables: tables opened by [table] or [[aot]]: no dotted
     *                    key adds to them
     * - dotted_tables:   tables defined by dotted keys: no [table] header
     *                    defines them again
     * - sealed_tables:   inline tables, with all their sub-tables, once
     *                    closed (immutable)
     * - aot_arrays:      arrays created by [[array_of_tables]] */
    ov_dict *explicit_tables;
    ov_dict *dotted_tables;
    ov_dict *sealed_tables;
    ov_dict *aot_arrays;

} TomlParser;

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 4)))
#endif
static void toml_error(TomlParser *p, ov_value_error_code code, const char *fmt,
                       ...) {

    if (!p || p->failed)
        return;

    p->failed = true;
    if (!p->err)
        return;

    p->err->code = code;
    p->err->offset = p->pos;
    p->err->line = p->line;
    p->err->column = p->col;

    va_list ap;
    va_start(ap, fmt);
    vsnprintf(p->err->message, sizeof(p->err->message), fmt, ap);
    va_end(ap);
}

static inline bool at_end(const TomlParser *p) { return p->pos >= p->len; }
static inline uint8_t peek(const TomlParser *p) {
    return (p->pos < p->len) ? p->buf[p->pos] : 0;
}
static inline uint8_t peek_at(const TomlParser *p, size_t off) {
    return (p->pos + off < p->len) ? p->buf[p->pos + off] : 0;
}
static inline bool is_ws(uint8_t c) { return c == ' ' || c == '\t'; }
static inline bool is_bare_key_char(uint8_t c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '-';
}
static inline bool is_digit(uint8_t c) { return c >= '0' && c <= '9'; }

static void advance(TomlParser *p) {
    if (p->pos >= p->len)
        return;
    uint8_t c = p->buf[p->pos++];
    if (c == '\r') {
        if (p->pos < p->len && p->buf[p->pos] == '\n')
            p->pos++;
        p->line++;
        p->col = 1;
    } else if (c == '\n') {
        p->line++;
        p->col = 1;
    } else {
        p->col++;
    }
}

static bool is_newline(const TomlParser *p) {
    if (at_end(p))
        return false;
    uint8_t c = peek(p);
    if (c == '\n')
        return true;
    if (c == '\r' && peek_at(p, 1) == '\n')
        return true;
    return false;
}

static bool consume_newline(TomlParser *p) {
    if (at_end(p))
        return false;
    if (peek(p) == '\n') {
        advance(p);
        return true;
    }
    if (peek(p) == '\r' && peek_at(p, 1) == '\n') {
        advance(p);
        return true;
    }
    return false;
}

static void skip_ws(TomlParser *p) {
    while (!at_end(p) && is_ws(peek(p)))
        advance(p);
}

static bool skip_comment(TomlParser *p) {
    if (at_end(p) || peek(p) != '#')
        return true;
    advance(p);
    while (!at_end(p) && !is_newline(p)) {
        uint8_t c = peek(p);
        if ((c < 0x20 && c != '\t') || c == 0x7F) {
            toml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Illegal control character in TOML comment");
            return false;
        }
        advance(p);
    }
    return true;
}

static bool skip_ws_and_newlines(TomlParser *p) {
    while (!at_end(p)) {
        skip_ws(p);
        if (at_end(p))
            return true;
        if (peek(p) == '#') {
            if (!skip_comment(p))
                return false;
        }
        if (is_newline(p)) {
            consume_newline(p);
            continue;
        }
        break;
    }
    return true;
}

static inline bool count_node(TomlParser *p) {
    if (p->node_count >= p->cfg.limits.max_nodes) {
        toml_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                   "Maximum TOML node count (%zu) exceeded",
                   p->cfg.limits.max_nodes);
        return false;
    }
    p->node_count++;
    return true;
}

static inline bool enter_depth(TomlParser *p) {
    if (p->depth >= p->cfg.limits.max_depth) {
        toml_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                   "Maximum TOML nesting depth (%zu) exceeded",
                   p->cfg.limits.max_depth);
        return false;
    }
    p->depth++;
    return true;
}

static inline void leave_depth(TomlParser *p) {
    if (p->depth > 0)
        p->depth--;
}

static bool set_has(ov_dict *set, const ov_value *ptr) {
    return set && ov_dict_is_set(set, (const void *)ptr);
}

static bool set_add(TomlParser *p, ov_dict **set, const ov_value *ptr) {
    if (!*set) {
        *set = ov_dict_create(ov_dict_intptr_key_config(32));
        if (!*set) {
            toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
            return false;
        }
    }
    if (!ov_dict_set(*set, (void *)ptr, (void *)1, NULL)) {
        toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return false;
    }
    return true;
}

static bool buf_byte(ov_buffer *b, uint8_t c, TomlParser *p) {
    if (b->length + 1 > p->cfg.limits.max_string_length) {
        toml_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                   "TOML string exceeds max length (%zu)",
                   p->cfg.limits.max_string_length);
        return false;
    }
    if (!ov_buffer_push(b, &c, 1)) {
        toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return false;
    }
    return true;
}

static bool buf_bytes(ov_buffer *b, const void *d, size_t n, TomlParser *p) {
    if (0 == n)
        return true;
    if (n > p->cfg.limits.max_string_length ||
        b->length > p->cfg.limits.max_string_length - n) {
        toml_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                   "TOML string exceeds max length (%zu)",
                   p->cfg.limits.max_string_length);
        return false;
    }
    if (!ov_buffer_push(b, (void *)d, n)) {
        toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return false;
    }
    return true;
}

static char *buf_cstr(const ov_buffer *b, TomlParser *p) {
    char *s = malloc(b->length + 1u);
    if (!s) {
        toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }
    if (b->length > 0 && b->start)
        memcpy(s, b->start, b->length);
    s[b->length] = '\0';
    return s;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      STRING PARSERS (BASIC, MULTILINE BASIC, LITERAL, MULTILINE LITERAL)
 *
 *      ------------------------------------------------------------------------
 */

static bool parse_hex_n(TomlParser *p, size_t n, uint64_t *out) {

    uint64_t cp = 0;
    for (size_t i = 0; i < n; i++) {
        if (at_end(p)) {
            toml_error(p, OV_VALUE_ERR_INVALID_ESCAPE, "Truncated \\u/\\U");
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
            toml_error(p, OV_VALUE_ERR_INVALID_ESCAPE,
                       "Invalid hex digit in Unicode escape");
            return false;
        }
        cp = (cp << 4) | d;
        advance(p);
    }
    *out = cp;
    return true;
}

static bool push_escape(TomlParser *p, ov_buffer *out, bool multiline) {

    advance(p); /* consume '\\' */
    if (at_end(p)) {
        toml_error(p, OV_VALUE_ERR_UNEXPECTED_EOF, "Unterminated escape");
        return false;
    }

    uint8_t esc = peek(p);

    /* Line-ending backslash in multiline basic string */
    if (multiline && (is_ws(esc) || is_newline(p))) {
        while (!at_end(p) && is_ws(peek(p)))
            advance(p);
        if (!consume_newline(p)) {
            toml_error(p, OV_VALUE_ERR_INVALID_ESCAPE,
                       "Expected newline after line-ending backslash");
            return false;
        }
        while (!at_end(p)) {
            if (is_ws(peek(p)))
                advance(p);
            else if (is_newline(p))
                consume_newline(p);
            else
                break;
        }
        return true;
    }

    advance(p);
    switch (esc) {
    case 'b':
        return buf_byte(out, '\b', p);
    case 't':
        return buf_byte(out, '\t', p);
    case 'n':
        return buf_byte(out, '\n', p);
    case 'f':
        return buf_byte(out, '\f', p);
    case 'r':
        return buf_byte(out, '\r', p);
    case '"':
        return buf_byte(out, '"', p);
    case '\\':
        return buf_byte(out, '\\', p);
    case 'u':
    case 'U': {
        uint64_t cp = 0;
        size_t digits = (esc == 'u') ? 4 : 8;
        if (!parse_hex_n(p, digits, &cp))
            return false;
        /* U+0000 is refused, like the JSON and YAML decoders do: a
         * string with it is cut for everybody who reads it as a C string
         * (ov_value_get_string()), and one document was accepted as TOML
         * and refused in the other notations. */
        if (0 == cp) {
            toml_error(p, OV_VALUE_ERR_INVALID_ESCAPE,
                       "Embedded NUL (\\u0000) not permitted");
            return false;
        }
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
            toml_error(p, OV_VALUE_ERR_INVALID_ESCAPE,
                       "Invalid Unicode scalar value U+%04" PRIX64, cp);
            return false;
        }
        uint8_t enc[4] = {0};
        uint8_t *ep = enc;
        uint64_t used = 0;
        if (!ov_utf8_encode_code_point(cp, &ep, sizeof(enc), &used) ||
            0 == used) {
            toml_error(p, OV_VALUE_ERR_UTF8, "UTF-8 encode failed");
            return false;
        }
        return buf_bytes(out, enc, (size_t)used, p);
    }
    default:
        toml_error(p, OV_VALUE_ERR_INVALID_ESCAPE,
                   "Invalid TOML escape '\\%c'", esc);
        return false;
    }
}

static char *parse_basic_string(TomlParser *p, bool allow_multiline,
                                size_t *out_len) {

    bool multiline =
        allow_multiline && (peek_at(p, 1) == '"' && peek_at(p, 2) == '"');

    if (multiline) {
        advance(p);
        advance(p);
        advance(p);
        /* Trim immediate newline after opening """ */
        consume_newline(p);
    } else {
        advance(p);
    }

    ov_buffer *out = ov_buffer_create(64);
    if (!out) {
        toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }

    while (!at_end(p)) {
        uint8_t c = peek(p);

        if (multiline && c == '"' && peek_at(p, 1) == '"' &&
            peek_at(p, 2) == '"') {
            /* Up to 5 consecutive quotes: 1 or 2 extra quotes belong to body */
            size_t qcount = 0;
            while (!at_end(p) && peek(p) == '"') {
                qcount++;
                advance(p);
            }
            if (qcount > 5) {
                toml_error(p, OV_VALUE_ERR_SYNTAX,
                           "Too many consecutive quotes in multiline string");
                goto fail;
            }
            for (size_t i = 0; i < qcount - 3; i++) {
                if (!buf_byte(out, '"', p))
                    goto fail;
            }
            *out_len = out->length;
            char *s = buf_cstr(out, p);
            ov_buffer_free(out);
            return s;
        }

        if (!multiline && c == '"') {
            advance(p);
            *out_len = out->length;
            char *s = buf_cstr(out, p);
            ov_buffer_free(out);
            return s;
        }

        if (c == '\\') {
            if (!push_escape(p, out, multiline))
                goto fail;
            continue;
        }

        if (is_newline(p)) {
            if (!multiline) {
                toml_error(p, OV_VALUE_ERR_SYNTAX,
                           "Newline inside single-line basic string");
                goto fail;
            }
            consume_newline(p);
            if (!buf_byte(out, '\n', p))
                goto fail;
            continue;
        }

        if ((c < 0x20 && c != '\t') || c == 0x7F) {
            toml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Illegal control character in TOML basic string");
            goto fail;
        }

        if (!buf_byte(out, c, p))
            goto fail;
        advance(p);
    }

    toml_error(p, OV_VALUE_ERR_UNEXPECTED_EOF, "Unterminated TOML string");

fail:
    ov_buffer_free(out);
    return NULL;
}

static char *parse_literal_string(TomlParser *p, bool allow_multiline,
                                  size_t *out_len) {

    bool multiline =
        allow_multiline && (peek_at(p, 1) == '\'' && peek_at(p, 2) == '\'');

    if (multiline) {
        advance(p);
        advance(p);
        advance(p);
        consume_newline(p);
    } else {
        advance(p);
    }

    ov_buffer *out = ov_buffer_create(64);
    if (!out) {
        toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }

    while (!at_end(p)) {
        uint8_t c = peek(p);

        if (multiline && c == '\'' && peek_at(p, 1) == '\'' &&
            peek_at(p, 2) == '\'') {
            size_t qcount = 0;
            while (!at_end(p) && peek(p) == '\'') {
                qcount++;
                advance(p);
            }
            if (qcount > 5) {
                toml_error(p, OV_VALUE_ERR_SYNTAX,
                           "Too many consecutive quotes in multiline literal");
                goto fail;
            }
            for (size_t i = 0; i < qcount - 3; i++) {
                if (!buf_byte(out, '\'', p))
                    goto fail;
            }
            *out_len = out->length;
            char *s = buf_cstr(out, p);
            ov_buffer_free(out);
            return s;
        }

        if (!multiline && c == '\'') {
            advance(p);
            *out_len = out->length;
            char *s = buf_cstr(out, p);
            ov_buffer_free(out);
            return s;
        }

        if (is_newline(p)) {
            if (!multiline) {
                toml_error(p, OV_VALUE_ERR_SYNTAX,
                           "Newline inside single-line literal string");
                goto fail;
            }
            consume_newline(p);
            if (!buf_byte(out, '\n', p))
                goto fail;
            continue;
        }

        if ((c < 0x20 && c != '\t') || c == 0x7F) {
            toml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Illegal control character in TOML literal string");
            goto fail;
        }

        if (!buf_byte(out, c, p))
            goto fail;
        advance(p);
    }

    toml_error(p, OV_VALUE_ERR_UNEXPECTED_EOF,
               "Unterminated TOML literal string");

fail:
    ov_buffer_free(out);
    return NULL;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      KEY PATHS (BARE, QUOTED, DOTTED)
 *
 *      ------------------------------------------------------------------------
 */

typedef struct KeyPath {
    char **parts;
    size_t *lens;
    size_t count;
    size_t cap;
} KeyPath;

static void key_path_free(KeyPath *kp) {
    for (size_t i = 0; i < kp->count; i++)
        free(kp->parts[i]);
    free(kp->parts);
    free(kp->lens);
    memset(kp, 0, sizeof(KeyPath));
}

static bool key_path_push(TomlParser *p, KeyPath *kp, char *seg, size_t len) {
    if (kp->count > 0 && (kp->count > p->cfg.limits.max_depth ||
                          p->depth > p->cfg.limits.max_depth - kp->count)) {
        free(seg);
        toml_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                   "TOML key path exceeds max depth (%zu)",
                   p->cfg.limits.max_depth);
        return false;
    }
    if (kp->count == kp->cap) {
        size_t nc = (0 == kp->cap) ? 4 : kp->cap * 2;
        char **np = realloc(kp->parts, nc * sizeof(char *));
        size_t *nl = realloc(kp->lens, nc * sizeof(size_t));
        if (!np || !nl) {
            if (np)
                kp->parts = np;
            if (nl)
                kp->lens = nl;
            free(seg);
            toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
            return false;
        }
        kp->parts = np;
        kp->lens = nl;
        kp->cap = nc;
    }
    kp->parts[kp->count] = seg;
    kp->lens[kp->count] = len;
    kp->count++;
    return true;
}

static bool parse_single_key(TomlParser *p, char **out_key, size_t *out_len) {

    skip_ws(p);
    if (at_end(p)) {
        toml_error(p, OV_VALUE_ERR_SYNTAX, "Expected TOML key");
        return false;
    }

    uint8_t c = peek(p);
    if (c == '"') {
        *out_key = parse_basic_string(p, false, out_len);
        if (*out_key && memchr(*out_key, 0, *out_len)) {
            /* keys are C strings of the API (ov_value_object_for_each) */
            free(*out_key);
            *out_key = NULL;
            toml_error(p, OV_VALUE_ERR_INVALID_ESCAPE,
                       "U+0000 in a TOML key is not supported");
            return false;
        }
        return NULL != *out_key;
    }
    if (c == '\'') {
        *out_key = parse_literal_string(p, false, out_len);
        return NULL != *out_key;
    }

    size_t start = p->pos;
    while (!at_end(p) && is_bare_key_char(peek(p)))
        advance(p);

    size_t n = p->pos - start;
    if (0 == n) {
        toml_error(p, OV_VALUE_ERR_SYNTAX, "Invalid TOML key character");
        return false;
    }
    if (n > p->cfg.limits.max_string_length) {
        toml_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED, "TOML key too long");
        return false;
    }

    char *k = malloc(n + 1u);
    if (!k) {
        toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return false;
    }
    memcpy(k, p->buf + start, n);
    k[n] = '\0';
    *out_key = k;
    *out_len = n;
    return true;
}

static bool parse_key_path(TomlParser *p, KeyPath *kp) {

    memset(kp, 0, sizeof(KeyPath));

    while (true) {
        char *seg = NULL;
        size_t slen = 0;
        if (!parse_single_key(p, &seg, &slen)) {
            key_path_free(kp);
            return false;
        }
        if (!key_path_push(p, kp, seg, slen)) {
            key_path_free(kp);
            return false;
        }

        skip_ws(p);
        if (!at_end(p) && peek(p) == '.') {
            advance(p);
            continue;
        }
        break;
    }

    return kp->count > 0;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      NUMBER, BOOLEAN & RFC 3339 DATE-TIME PARSERS
 *
 *      ------------------------------------------------------------------------
 */

static bool is_valid_rfc3339_datetime(const char *s, size_t len) {

    /* Local time: HH:MM:SS(.frac)? */
    if (len >= 8 && is_digit((uint8_t)s[0]) && is_digit((uint8_t)s[1]) &&
        s[2] == ':' && is_digit((uint8_t)s[3]) && is_digit((uint8_t)s[4]) &&
        s[5] == ':' && is_digit((uint8_t)s[6]) && is_digit((uint8_t)s[7])) {
        int hh = (s[0] - '0') * 10 + (s[1] - '0');
        int mm = (s[3] - '0') * 10 + (s[4] - '0');
        int ss = (s[6] - '0') * 10 + (s[7] - '0');
        if (hh > 23 || mm > 59 || ss > 60)
            return false;
        size_t i = 8;
        if (i < len && s[i] == '.') {
            i++;
            if (i >= len || !is_digit((uint8_t)s[i]))
                return false;
            while (i < len && is_digit((uint8_t)s[i]))
                i++;
        }
        return i == len;
    }

    /* Date: YYYY-MM-DD */
    if (len < 10)
        return false;
    if (!is_digit((uint8_t)s[0]) || !is_digit((uint8_t)s[1]) ||
        !is_digit((uint8_t)s[2]) || !is_digit((uint8_t)s[3]) || s[4] != '-' ||
        !is_digit((uint8_t)s[5]) || !is_digit((uint8_t)s[6]) || s[7] != '-' ||
        !is_digit((uint8_t)s[8]) || !is_digit((uint8_t)s[9]))
        return false;

    int year = (s[0] - '0') * 1000 + (s[1] - '0') * 100 + (s[2] - '0') * 10 +
               (s[3] - '0');
    int mon = (s[5] - '0') * 10 + (s[6] - '0');
    int day = (s[8] - '0') * 10 + (s[9] - '0');
    if (mon < 1 || mon > 12 || day < 1)
        return false;

    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    bool leap = (0 == year % 4) && ((0 != year % 100) || (0 == year % 400));
    if (day > days[mon - 1] + ((2 == mon && leap) ? 1 : 0))
        return false;

    if (len == 10)
        return true;

    /* Date-Time separator: 'T', 't', or ' ' */
    if (s[10] != 'T' && s[10] != 't' && s[10] != ' ')
        return false;

    if (len < 19)
        return false;
    if (!is_digit((uint8_t)s[11]) || !is_digit((uint8_t)s[12]) ||
        s[13] != ':' || !is_digit((uint8_t)s[14]) ||
        !is_digit((uint8_t)s[15]) || s[16] != ':' ||
        !is_digit((uint8_t)s[17]) || !is_digit((uint8_t)s[18]))
        return false;

    int hh = (s[11] - '0') * 10 + (s[12] - '0');
    int mm = (s[14] - '0') * 10 + (s[15] - '0');
    int ss = (s[17] - '0') * 10 + (s[18] - '0');
    if (hh > 23 || mm > 59 || ss > 60)
        return false;

    size_t i = 19;
    if (i < len && s[i] == '.') {
        i++;
        if (i >= len || !is_digit((uint8_t)s[i]))
            return false;
        while (i < len && is_digit((uint8_t)s[i]))
            i++;
    }

    if (i == len)
        return true;

    /* Optional timezone: Z/z or (+|-)HH:MM */
    if (i + 1 == len && (s[i] == 'Z' || s[i] == 'z'))
        return true;

    if (i + 6 == len && (s[i] == '+' || s[i] == '-') &&
        is_digit((uint8_t)s[i + 1]) && is_digit((uint8_t)s[i + 2]) &&
        s[i + 3] == ':' && is_digit((uint8_t)s[i + 4]) &&
        is_digit((uint8_t)s[i + 5])) {
        int oh = (s[i + 1] - '0') * 10 + (s[i + 2] - '0');
        int om = (s[i + 4] - '0') * 10 + (s[i + 5] - '0');
        return oh <= 23 && om <= 59;
    }

    return false;
}

static bool parse_based_int(const char *s, size_t len, unsigned base,
                            int64_t *out) {

    if (len < 3)
        return false;
    uint64_t acc = 0;
    bool prev_us = true; /* disallow leading '_' after prefix */

    for (size_t i = 2; i < len; i++) {
        uint8_t c = (uint8_t)s[i];
        if (c == '_') {
            if (prev_us || i + 1 == len)
                return false;
            prev_us = true;
            continue;
        }
        prev_us = false;
        uint64_t d = 0;
        if (c >= '0' && c <= '9')
            d = (uint64_t)(c - '0');
        else if (c >= 'a' && c <= 'f')
            d = (uint64_t)(10 + c - 'a');
        else if (c >= 'A' && c <= 'F')
            d = (uint64_t)(10 + c - 'A');
        else
            return false;

        if (d >= base)
            return false;
        if (acc > ((uint64_t)INT64_MAX - d) / base)
            return false;
        acc = acc * base + d;
    }

    *out = (int64_t)acc;
    return true;
}

static ov_value *parse_bare_value(TomlParser *p) {

    if (!count_node(p))
        return NULL;

    size_t start = p->pos;
    while (!at_end(p)) {
        uint8_t c = peek(p);
        if (c == '#' || c == ',' || c == ']' || c == '}' || is_newline(p))
            break;
        /* Allow single space inside RFC 3339 "YYYY-MM-DD HH:MM:SS" */
        if (is_ws(c)) {
            if (c == ' ' && (p->pos - start) == 10 && p->pos + 8 < p->len &&
                is_digit(peek_at(p, 1)) && is_digit(peek_at(p, 2)) &&
                peek_at(p, 3) == ':') {
                advance(p);
                continue;
            }
            break;
        }
        advance(p);
    }

    size_t len = p->pos - start;
    if (0 == len) {
        toml_error(p, OV_VALUE_ERR_SYNTAX, "Expected TOML value");
        return NULL;
    }

    const char *tok = (const char *)(p->buf + start);

    /* Booleans */
    if (4 == len && 0 == memcmp(tok, "true", 4))
        return ov_value_true();
    if (5 == len && 0 == memcmp(tok, "false", 5))
        return ov_value_false();

    /* Special floats */
    if ((3 == len && 0 == memcmp(tok, "inf", 3)) ||
        (4 == len && 0 == memcmp(tok, "+inf", 4)))
        return ov_value_double((double)INFINITY);
    if (4 == len && 0 == memcmp(tok, "-inf", 4))
        return ov_value_double(-(double)INFINITY);
    if ((3 == len && 0 == memcmp(tok, "nan", 3)) ||
        (4 == len &&
         (0 == memcmp(tok, "+nan", 4) || 0 == memcmp(tok, "-nan", 4))))
        return ov_value_double((double)NAN);

    /* RFC 3339 Date-Time / Local Date / Local Time -> stored as string */
    if (is_valid_rfc3339_datetime(tok, len)) {
        /* a string like any other: the digits of a fraction have no bound
         * of their own */
        if (len > p->cfg.limits.max_string_length) {
            toml_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                       "TOML date-time exceeds max_string_length (%zu)",
                       p->cfg.limits.max_string_length);
            return NULL;
        }
        ov_value *v = ov_value_string_len(tok, len);
        if (!v)
            toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return v;
    }

    /* Hex / Octal / Binary integers (unsigned, no leading +/-) */
    if (len >= 3 && tok[0] == '0') {
        int64_t v = 0;
        if (tok[1] == 'x' && parse_based_int(tok, len, 16, &v))
            return ov_value_int(v);
        if (tok[1] == 'o' && parse_based_int(tok, len, 8, &v))
            return ov_value_int(v);
        if (tok[1] == 'b' && parse_based_int(tok, len, 2, &v))
            return ov_value_int(v);
        if (tok[1] == 'x' || tok[1] == 'o' || tok[1] == 'b') {
            toml_error(p, OV_VALUE_ERR_SYNTAX, "Invalid TOML integer literal");
            return NULL;
        }
    }

    /* Decimal integer or float (with TOML underscore validation) */
    if (len > 128) {
        toml_error(p, OV_VALUE_ERR_SYNTAX, "TOML numeric literal too long");
        return NULL;
    }

    char clean[130];
    size_t clen = 0;
    size_t i = 0;
    bool neg = false;

    if (tok[i] == '+' || tok[i] == '-') {
        neg = (tok[i] == '-');
        clean[clen++] = tok[i++];
    }

    if (i >= len || !is_digit((uint8_t)tok[i])) {
        toml_error(p, OV_VALUE_ERR_SYNTAX, "Invalid TOML value '%.*s'",
                   (int)len, tok);
        return NULL;
    }

    /* Leading zero rule: '0' cannot be followed by digit or '_' */
    if (tok[i] == '0' && i + 1 < len &&
        (is_digit((uint8_t)tok[i + 1]) || tok[i + 1] == '_')) {
        toml_error(p, OV_VALUE_ERR_SYNTAX,
                   "Leading zeros are forbidden in TOML numbers");
        return NULL;
    }

    bool prev_us = false;
    while (i < len && (is_digit((uint8_t)tok[i]) || tok[i] == '_')) {
        if (tok[i] == '_') {
            if (prev_us || i + 1 >= len || !is_digit((uint8_t)tok[i + 1])) {
                toml_error(p, OV_VALUE_ERR_SYNTAX,
                           "Invalid underscore placement in TOML number");
                return NULL;
            }
            prev_us = true;
        } else {
            prev_us = false;
            clean[clen++] = tok[i];
        }
        i++;
    }

    bool is_float = false;

    if (i < len && tok[i] == '.') {
        is_float = true;
        clean[clen++] = tok[i++];
        if (i >= len || !is_digit((uint8_t)tok[i])) {
            toml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Expected digit after '.' in TOML float");
            return NULL;
        }
        prev_us = false;
        while (i < len && (is_digit((uint8_t)tok[i]) || tok[i] == '_')) {
            if (tok[i] == '_') {
                if (prev_us || i + 1 >= len || !is_digit((uint8_t)tok[i + 1])) {
                    toml_error(p, OV_VALUE_ERR_SYNTAX,
                               "Invalid underscore in TOML float fraction");
                    return NULL;
                }
                prev_us = true;
            } else {
                prev_us = false;
                clean[clen++] = tok[i];
            }
            i++;
        }
    }

    if (i < len && (tok[i] == 'e' || tok[i] == 'E')) {
        is_float = true;
        clean[clen++] = tok[i++];
        if (i < len && (tok[i] == '+' || tok[i] == '-'))
            clean[clen++] = tok[i++];
        if (i >= len || !is_digit((uint8_t)tok[i])) {
            toml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Expected digit in TOML float exponent");
            return NULL;
        }
        prev_us = false;
        while (i < len && (is_digit((uint8_t)tok[i]) || tok[i] == '_')) {
            if (tok[i] == '_') {
                if (prev_us || i + 1 >= len || !is_digit((uint8_t)tok[i + 1])) {
                    toml_error(p, OV_VALUE_ERR_SYNTAX,
                               "Invalid underscore in TOML float exponent");
                    return NULL;
                }
                prev_us = true;
            } else {
                prev_us = false;
                clean[clen++] = tok[i];
            }
            i++;
        }
    }

    if (i != len) {
        toml_error(p, OV_VALUE_ERR_SYNTAX, "Invalid TOML value '%.*s'",
                   (int)len, tok);
        return NULL;
    }

    clean[clen] = '\0';

    if (!is_float) {
        size_t pos = (clean[0] == '+' || clean[0] == '-') ? 1 : 0;
        uint64_t limit =
            neg ? ((uint64_t)INT64_MAX + 1ULL) : (uint64_t)INT64_MAX;
        uint64_t acc = 0;
        for (; pos < clen; pos++) {
            uint64_t d = (uint64_t)(clean[pos] - '0');
            if (acc > (limit - d) / 10ULL) {
                toml_error(p, OV_VALUE_ERR_SYNTAX,
                           "TOML integer out of int64 range");
                return NULL;
            }
            acc = acc * 10ULL + d;
        }
        int64_t val =
            neg ? (acc == (uint64_t)INT64_MAX + 1ULL ? INT64_MIN
                                                     : -(int64_t)acc)
                : (int64_t)acc;
        return ov_value_int(val);
    }

    char *end = NULL;
    double d = ov_value_strtod(clean, &end);
    /* Overflow is refused. Underflow (ERANGE with a finite result) keeps
     * what strtod returned: 0 or a subnormal of the right sign */
    if (!end || end != clean + clen || !isfinite(d) ||
        (errno == ERANGE && fabs(d) > DBL_MIN)) {
        toml_error(p, OV_VALUE_ERR_SYNTAX, "TOML float out of double range");
        return NULL;
    }

    return ov_value_double(d);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      VALUES, ARRAYS, INLINE TABLES & TABLE NAVIGATION
 *
 *      ------------------------------------------------------------------------
 */

static ov_value *parse_value(TomlParser *p);

static bool assign_dotted_key(TomlParser *p, ov_value *table,
                              const KeyPath *kp, ov_value *val,
                              bool in_inline) {

    ov_value *cur = table;

    for (size_t i = 0; i + 1 < kp->count; i++) {
        if (set_has(p->sealed_tables, cur)) {
            toml_error(p, OV_VALUE_ERR_DUPLICATE_KEY,
                       "Cannot modify immutable inline table");
            ov_value_free(val);
            return false;
        }

        ov_value *next = ov_value_object_get_len(cur, kp->parts[i], kp->lens[i]);
        if (!next) {
            if (!count_node(p)) {
                ov_value_free(val);
                return false;
            }
            next = ov_value_object();
            if (!next || !ov_value_object_set_len(cur, kp->parts[i],
                                                  kp->lens[i], next)) {
                ov_value_free(next);
                ov_value_free(val);
                toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                return false;
            }
            /* sealed with its inline table when that closes */
            if (!in_inline && !set_add(p, &p->dotted_tables, next)) {
                ov_value_free(val);
                return false;
            }
        } else if (OV_VALUE_OBJECT != next->type) {
            ov_value_free(val);
            toml_error(p, OV_VALUE_ERR_DUPLICATE_KEY,
                       "Key '%s' already defined as non-table", kp->parts[i]);
            return false;
        } else if (set_has(p->sealed_tables, next)) {
            ov_value_free(val);
            toml_error(p, OV_VALUE_ERR_DUPLICATE_KEY,
                       "Cannot extend inline table '%s' via dotted key",
                       kp->parts[i]);
            return false;
        } else if (set_has(p->explicit_tables, next)) {
            ov_value_free(val);
            toml_error(p, OV_VALUE_ERR_DUPLICATE_KEY,
                       "Cannot add to table '%s' of a [header] via dotted key",
                       kp->parts[i]);
            return false;
        } else if (!in_inline && !set_has(p->dotted_tables, next) &&
                   !set_add(p, &p->dotted_tables, next)) {
            /* (a table of a [header] below it only, until now) */
            ov_value_free(val);
            return false;
        }
        cur = next;
    }

    const char *leaf = kp->parts[kp->count - 1];
    size_t leaf_len = kp->lens[kp->count - 1];

    if (ov_value_object_get_len(cur, leaf, leaf_len)) {
        ov_value_free(val);
        toml_error(p, OV_VALUE_ERR_DUPLICATE_KEY, "Duplicate TOML key '%s'",
                   leaf);
        return false;
    }

    if (!ov_value_object_set_len(cur, leaf, leaf_len, val)) {
        ov_value_free(val);
        toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return false;
    }

    return true;
}

static ov_value *parse_array(TomlParser *p) {

    if (!enter_depth(p))
        return NULL;
    if (!count_node(p)) {
        leave_depth(p);
        return NULL;
    }

    advance(p); /* '[' */

    ov_value *arr = ov_value_array();
    if (!arr) {
        leave_depth(p);
        toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }

    if (!skip_ws_and_newlines(p))
        goto fail;

    if (!at_end(p) && peek(p) == ']') {
        advance(p);
        leave_depth(p);
        return arr;
    }

    while (!at_end(p)) {
        ov_value *item = parse_value(p);
        if (!item)
            goto fail;
        if (!ov_value_array_push(arr, item)) {
            ov_value_free(item);
            toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
            goto fail;
        }

        if (!skip_ws_and_newlines(p))
            goto fail;

        if (at_end(p)) {
            toml_error(p, OV_VALUE_ERR_UNEXPECTED_EOF,
                       "Unterminated TOML array");
            goto fail;
        }
        if (peek(p) == ']') {
            advance(p);
            leave_depth(p);
            return arr;
        }
        if (peek(p) != ',') {
            toml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Expected ',' or ']' in TOML array");
            goto fail;
        }
        advance(p);
        if (!skip_ws_and_newlines(p))
            goto fail;
        if (!at_end(p) && peek(p) == ']') {
            advance(p);
            leave_depth(p);
            return arr;
        }
    }

    toml_error(p, OV_VALUE_ERR_UNEXPECTED_EOF, "Unterminated TOML array");

fail:
    leave_depth(p);
    return ov_value_free(arr);
}

/* An inline table and its sub-tables (of dotted keys) are immutable.
 * Iterative and skips sub-tables already sealed when their own inline
 * table closed, preventing both recursion stack overflow and quadratic
 * re-sealing. */
static bool seal_tree(TomlParser *p, const ov_value *table) {

    if (!table || set_has(p->sealed_tables, table))
        return true;

    const ov_value *small_stack[64];
    const ov_value **stack = small_stack;
    size_t sp = 0;
    size_t cap = 64;
    bool ok = true;

    stack[sp++] = table;

    while (sp > 0) {
        const ov_value *cur = stack[--sp];
        if (set_has(p->sealed_tables, cur))
            continue;
        if (!set_add(p, &p->sealed_tables, cur)) {
            ok = false;
            break;
        }
        if (OV_VALUE_OBJECT != cur->type)
            continue;
        for (size_t i = 0; i < cur->size; i++) {
            const ov_value *child = cur->as.obj.entries[i].val;
            if (!child || OV_VALUE_OBJECT != child->type ||
                set_has(p->sealed_tables, child))
                continue;
            if (sp == cap) {
                size_t new_cap = cap * 2;
                const ov_value **ns = NULL;
                if (stack == small_stack) {
                    ns = malloc(new_cap * sizeof(const ov_value *));
                    if (ns)
                        memcpy(ns, small_stack, sp * sizeof(const ov_value *));
                } else {
                    ns = realloc(stack, new_cap * sizeof(const ov_value *));
                }
                if (!ns) {
                    toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                    ok = false;
                    break;
                }
                stack = ns;
                cap = new_cap;
            }
            stack[sp++] = child;
        }
        if (!ok)
            break;
    }

    if (stack != small_stack)
        free(stack);
    return ok;
}

static ov_value *parse_inline_table(TomlParser *p) {

    if (!enter_depth(p))
        return NULL;
    if (!count_node(p)) {
        leave_depth(p);
        return NULL;
    }

    advance(p); /* '{' */

    ov_value *obj = ov_value_object();
    if (!obj) {
        leave_depth(p);
        toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }

    skip_ws(p);
    if (!at_end(p) && peek(p) == '}') {
        advance(p);
        if (!seal_tree(p, obj))
            goto fail;
        leave_depth(p);
        return obj;
    }

    while (!at_end(p)) {
        KeyPath kp = {0};
        if (!parse_key_path(p, &kp))
            goto fail;

        skip_ws(p);
        if (at_end(p) || peek(p) != '=') {
            key_path_free(&kp);
            toml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Expected '=' in TOML inline table");
            goto fail;
        }
        advance(p);
        skip_ws(p);

        size_t extra_depth = kp.count - 1;
        if (extra_depth > p->cfg.limits.max_depth - p->depth) {
            key_path_free(&kp);
            toml_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                       "Maximum TOML nesting depth (%zu) exceeded",
                       p->cfg.limits.max_depth);
            goto fail;
        }
        p->depth += extra_depth;
        ov_value *val = parse_value(p);
        p->depth -= extra_depth;
        if (!val) {
            key_path_free(&kp);
            goto fail;
        }

        if (!assign_dotted_key(p, obj, &kp, val, true)) {
            key_path_free(&kp);
            goto fail;
        }
        key_path_free(&kp);

        skip_ws(p);
        if (at_end(p)) {
            toml_error(p, OV_VALUE_ERR_UNEXPECTED_EOF,
                       "Unterminated TOML inline table");
            goto fail;
        }
        if (peek(p) == '}') {
            advance(p);
            if (!seal_tree(p, obj))
                goto fail;
            leave_depth(p);
            return obj;
        }
        if (peek(p) != ',') {
            toml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Expected ',' or '}' in TOML inline table");
            goto fail;
        }
        advance(p);
        skip_ws(p);
        /* TOML 1.0 forbids trailing comma in inline table */
        if (!at_end(p) && peek(p) == '}') {
            toml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Trailing comma is forbidden in TOML 1.0 inline tables");
            goto fail;
        }
    }

    toml_error(p, OV_VALUE_ERR_UNEXPECTED_EOF,
               "Unterminated TOML inline table");

fail:
    leave_depth(p);
    return ov_value_free(obj);
}

static ov_value *parse_value_of_kind(TomlParser *p) {

    skip_ws(p);
    if (at_end(p)) {
        toml_error(p, OV_VALUE_ERR_UNEXPECTED_EOF, "Expected TOML value");
        return NULL;
    }

    uint8_t c = peek(p);
    if (c == '"') {
        if (!count_node(p))
            return NULL;
        size_t slen = 0;
        char *s = parse_basic_string(p, true, &slen);
        if (!s)
            return NULL;
        ov_value *v = ov_value_string_len(s, slen);
        free(s);
        return v;
    }
    if (c == '\'') {
        if (!count_node(p))
            return NULL;
        size_t slen = 0;
        char *s = parse_literal_string(p, true, &slen);
        if (!s)
            return NULL;
        ov_value *v = ov_value_string_len(s, slen);
        free(s);
        return v;
    }
    if (c == '[')
        return parse_array(p);
    if (c == '{')
        return parse_inline_table(p);

    return parse_bare_value(p);
}

/*----------------------------------------------------------------------------*/

static ov_value *parse_value(TomlParser *p) {

    ov_value *v = parse_value_of_kind(p);

    /* Each refusal sets its error, a value which could not be allocated
     * did not: the caller got NULL and an error without code. The first
     * error stays, this one is for the allocations only. */
    if (!v)
        toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");

    return v;
}

/*----------------------------------------------------------------------------*/

static ov_value *open_table_header(TomlParser *p, ov_value *root, bool is_aot) {

    p->depth = 0;

    advance(p); /* '[' */
    if (is_aot)
        advance(p); /* second '[' */

    KeyPath kp = {0};
    if (!parse_key_path(p, &kp))
        return NULL;

    skip_ws(p);
    if (at_end(p) || peek(p) != ']') {
        key_path_free(&kp);
        toml_error(p, OV_VALUE_ERR_SYNTAX, "Expected ']' in table header");
        return NULL;
    }
    advance(p);
    if (is_aot) {
        if (at_end(p) || peek(p) != ']') {
            key_path_free(&kp);
            toml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Expected ']]' in array-of-tables header");
            return NULL;
        }
        advance(p);
    }

    ov_value *cur = root;
    size_t table_depth = 0;

    /* Navigate / create intermediate path segments */
    for (size_t i = 0; i + 1 < kp.count; i++) {
        if (table_depth >= p->cfg.limits.max_depth) {
            key_path_free(&kp);
            toml_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                       "Maximum TOML nesting depth (%zu) exceeded",
                       p->cfg.limits.max_depth);
            return NULL;
        }
        ov_value *next = ov_value_object_get_len(cur, kp.parts[i], kp.lens[i]);
        if (!next) {
            if (!count_node(p)) {
                key_path_free(&kp);
                return NULL;
            }
            next = ov_value_object();
            if (!next || !ov_value_object_set_len(cur, kp.parts[i], kp.lens[i],
                                                  next)) {
                ov_value_free(next);
                key_path_free(&kp);
                toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                return NULL;
            }
            table_depth++;
        } else if (OV_VALUE_ARRAY == next->type && set_has(p->aot_arrays, next) &&
                   next->size > 0) {
            /* Subsequent sub-tables attach to the last table in the AoT */
            if (table_depth + 2 > p->cfg.limits.max_depth) {
                key_path_free(&kp);
                toml_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                           "Maximum TOML nesting depth (%zu) exceeded",
                           p->cfg.limits.max_depth);
                return NULL;
            }
            next = next->as.arr.items[next->size - 1];
            table_depth += 2;
        } else if (OV_VALUE_OBJECT != next->type ||
                   set_has(p->sealed_tables, next)) {
            key_path_free(&kp);
            toml_error(p, OV_VALUE_ERR_DUPLICATE_KEY,
                       "Cannot reopen non-table or inline table");
            return NULL;
        } else {
            table_depth++;
        }
        cur = next;
    }

    size_t leaf_depth_inc = is_aot ? 2 : 1;
    if (leaf_depth_inc > p->cfg.limits.max_depth - table_depth) {
        key_path_free(&kp);
        toml_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                   "Maximum TOML nesting depth (%zu) exceeded",
                   p->cfg.limits.max_depth);
        return NULL;
    }
    table_depth += leaf_depth_inc;

    const char *leaf = kp.parts[kp.count - 1];
    size_t leaf_len = kp.lens[kp.count - 1];
    ov_value *target = NULL;

    if (is_aot) {
        ov_value *arr = ov_value_object_get_len(cur, leaf, leaf_len);
        if (!arr) {
            if (!count_node(p)) {
                key_path_free(&kp);
                return NULL;
            }
            arr = ov_value_array();
            if (!arr || !ov_value_object_set_len(cur, leaf, leaf_len, arr)) {
                ov_value_free(arr);
                key_path_free(&kp);
                toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                return NULL;
            }
            if (!set_add(p, &p->aot_arrays, arr)) {
                key_path_free(&kp);
                return NULL;
            }
        } else if (OV_VALUE_ARRAY != arr->type ||
                   !set_has(p->aot_arrays, arr)) {
            /* leaf points into kp: report before freeing it */
            toml_error(p, OV_VALUE_ERR_DUPLICATE_KEY,
                       "Cannot append [[%s]] to non-AoT value", leaf);
            key_path_free(&kp);
            return NULL;
        }

        if (!count_node(p)) {
            key_path_free(&kp);
            return NULL;
        }
        target = ov_value_object();
        if (!target || !ov_value_array_push(arr, target)) {
            ov_value_free(target);
            key_path_free(&kp);
            toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
            return NULL;
        }
        if (!set_add(p, &p->explicit_tables, target)) {
            key_path_free(&kp);
            return NULL;
        }
    } else {
        target = ov_value_object_get_len(cur, leaf, leaf_len);
        if (!target) {
            if (!count_node(p)) {
                key_path_free(&kp);
                return NULL;
            }
            target = ov_value_object();
            if (!target ||
                !ov_value_object_set_len(cur, leaf, leaf_len, target)) {
                ov_value_free(target);
                key_path_free(&kp);
                toml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                return NULL;
            }
        } else if (OV_VALUE_OBJECT != target->type ||
                   set_has(p->explicit_tables, target) ||
                   set_has(p->dotted_tables, target) ||
                   set_has(p->sealed_tables, target)) {
            /* leaf points into kp: report before freeing it */
            toml_error(p, OV_VALUE_ERR_DUPLICATE_KEY,
                       "Duplicate or invalid TOML table '[%s]'", leaf);
            key_path_free(&kp);
            return NULL;
        }

        if (!set_add(p, &p->explicit_tables, target)) {
            key_path_free(&kp);
            return NULL;
        }
    }

    p->depth = table_depth;
    key_path_free(&kp);
    return target;
}


/*
 *      ------------------------------------------------------------------------
 *
 *      PUBLIC TOML API
 *
 *      ------------------------------------------------------------------------
 */

ov_value *ov_value_toml_parse(const char *buffer, size_t size,
                              ov_value_config config, ov_value_error *err) {

    if (err)
        memset(err, 0, sizeof(ov_value_error));

    if (!buffer && size > 0) {
        if (err) {
            err->code = OV_VALUE_ERR_INVALID_ARG;
            err->line = 1;
            err->column = 1;
            snprintf(err->message, sizeof(err->message),
                     "NULL TOML buffer with non-zero size");
        }
        return NULL;
    }

    ov_value_config cfg = ov_value_normalize_config(config);
    if (size > cfg.limits.max_input_size) {
        if (err) {
            err->code = OV_VALUE_ERR_LIMIT_EXCEEDED;
            err->line = 1;
            err->column = 1;
            snprintf(err->message, sizeof(err->message),
                     "TOML input size (%zu) exceeds limit (%zu)", size,
                     cfg.limits.max_input_size);
        }
        return NULL;
    }

    if (size > 0 && NULL != memchr(buffer, '\0', size)) {
        if (err) {
            err->code = OV_VALUE_ERR_SYNTAX;
            err->offset =
                (size_t)((const char *)memchr(buffer, '\0', size) - buffer);
            ov_value_position((const uint8_t *)buffer, err->offset, &err->line,
                              &err->column);
            snprintf(err->message, sizeof(err->message),
                     "Embedded NUL byte is forbidden in TOML");
        }
        return NULL;
    }

    if (size > 0 && !ov_utf8_validate_sequence((const uint8_t *)buffer, size)) {
        if (err) {
            const uint8_t *last =
                ov_utf8_last_valid((const uint8_t *)buffer, size, false);
            err->code = OV_VALUE_ERR_UTF8;
            err->offset = last ? (size_t)(last - (const uint8_t *)buffer) : 0;
            ov_value_position((const uint8_t *)buffer, err->offset, &err->line,
                              &err->column);
            snprintf(err->message, sizeof(err->message),
                     "TOML input is not valid UTF-8");
        }
        return NULL;
    }

    TomlParser p = {
        .buf = (const uint8_t *)buffer,
        .len = size,
        .pos = 0,
        .line = 1,
        .col = 1,
        .cfg = cfg,
        .err = err,
        .failed = false,
        .depth = 0,
        .node_count = 0,
    };

    /* Skip optional UTF-8 BOM */
    if (size >= 3 && p.buf[0] == 0xEF && p.buf[1] == 0xBB && p.buf[2] == 0xBF)
        p.pos = 3;

    ov_value *root = ov_value_object();
    if (!root) {
        toml_error(&p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }
    p.node_count = 1;

    ov_value *current = root;

    while (!at_end(&p)) {
        if (!skip_ws_and_newlines(&p))
            goto fail;
        if (at_end(&p))
            break;

        if (peek(&p) == '[') {
            bool is_aot = (peek_at(&p, 1) == '[');
            current = open_table_header(&p, root, is_aot);
            if (!current)
                goto fail;
        } else {
            KeyPath kp = {0};
            if (!parse_key_path(&p, &kp))
                goto fail;

            skip_ws(&p);
            if (at_end(&p) || peek(&p) != '=') {
                key_path_free(&kp);
                toml_error(&p, OV_VALUE_ERR_SYNTAX,
                           "Expected '=' after TOML key");
                goto fail;
            }
            advance(&p);
            skip_ws(&p);

            size_t extra_depth = kp.count - 1;
            if (extra_depth > p.cfg.limits.max_depth - p.depth) {
                key_path_free(&kp);
                toml_error(&p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                           "Maximum TOML nesting depth (%zu) exceeded",
                           p.cfg.limits.max_depth);
                goto fail;
            }
            p.depth += extra_depth;
            ov_value *val = parse_value(&p);
            p.depth -= extra_depth;
            if (!val) {
                key_path_free(&kp);
                goto fail;
            }

            if (!assign_dotted_key(&p, current, &kp, val, false)) {
                key_path_free(&kp);
                goto fail;
            }
            key_path_free(&kp);
        }

        /* Must end line with optional ws + optional comment + newline or EOF */
        skip_ws(&p);
        if (!skip_comment(&p))
            goto fail;
        if (!at_end(&p) && !consume_newline(&p)) {
            toml_error(&p, OV_VALUE_ERR_SYNTAX,
                       "Expected newline after TOML expression");
            goto fail;
        }
    }

    p.explicit_tables = ov_dict_free(p.explicit_tables);
    p.dotted_tables = ov_dict_free(p.dotted_tables);
    p.sealed_tables = ov_dict_free(p.sealed_tables);
    p.aot_arrays = ov_dict_free(p.aot_arrays);
    return root;

fail:
    p.explicit_tables = ov_dict_free(p.explicit_tables);
    p.dotted_tables = ov_dict_free(p.dotted_tables);
    p.sealed_tables = ov_dict_free(p.sealed_tables);
    p.aot_arrays = ov_dict_free(p.aot_arrays);
    return ov_value_free(root);
}

ov_value *ov_value_toml_decode(const char *string) {
    if (!string)
        return NULL;
    return ov_value_toml_parse(string, strlen(string),
                               ov_value_config_default(), NULL);
}

ov_value *ov_value_toml_read_file(const char *path, ov_value_config config,
                                  ov_value_error *err) {

    if (err)
        memset(err, 0, sizeof(ov_value_error));

    if (!path || 0 == path[0]) {
        if (err) {
            err->code = OV_VALUE_ERR_INVALID_ARG;
            snprintf(err->message, sizeof(err->message), "Invalid file path");
        }
        return NULL;
    }

    ov_value_config cfg = ov_value_normalize_config(config);
    uint8_t *raw = NULL;
    size_t raw_size = 0;
    if (OV_FILE_SUCCESS !=
        ov_file_read_max(path, &raw, &raw_size, cfg.limits.max_input_size)) {
        free(raw);
        if (err) {
            err->code = OV_VALUE_ERR_IO;
            snprintf(err->message, sizeof(err->message),
                     "Failed to read TOML file '%s'", path);
        }
        return NULL;
    }

    ov_value *v = ov_value_toml_parse(raw ? (const char *)raw : "", raw_size,
                                      config, err);
    free(raw);
    return v;
}

