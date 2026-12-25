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
        @file           ov_value_json.c
        @author         Markus Töpfer

        @date           2026-12-09

        @ingroup        ov_value

        @brief          High-performance RFC 8259 JSON decoder and encoder
                        for ov_value (zero-copy fast path for unescaped strings,
                        exact int64/double parsing, lookup-table escaping).

        ------------------------------------------------------------------------
*/
#include "ov_value_internal.h"

#include <ov_arch/ov_arch_memory.h>

#include <errno.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define JSON_ENCODE_MAX_DEPTH OV_VALUE_MAX_DEPTH_LIMIT

/*----------------------------------------------------------------------------*/

/* ov_buffer_push, but nothing of the text is left in memory which is freed: a
 * realloc which moves the buffer leaves a copy behind. The buffers are wiped
 * as they are freed (ov_buffer_free), JSON may hold secrets: passwords, or a
 * record of ov_worm.
 * @param data  not within buf */
static bool text_buf_push(ov_buffer *buf, const void *data, size_t len) {

    if (len > SIZE_MAX / 4 - buf->length)
        return false;

    const size_t needed = buf->length + len;

    if (needed > buf->capacity) {

        size_t capacity = (0 < buf->capacity) ? buf->capacity : 64;
        while (capacity < needed)
            capacity *= 2;

        uint8_t *grown = malloc(capacity + 1);
        if (!grown)
            return false;

        if (0 < buf->length)
            memcpy(grown, buf->start, buf->length);
        grown[buf->length] = 0;
        grown[capacity] = 0;

        // (without capacity it is memory of somebody else)
        if (0 < buf->capacity) {
            ov_arch_explicit_bzero(buf->start, buf->capacity);
            free(buf->start);
        }

        buf->start = grown;
        buf->capacity = capacity;
    }

    return ov_buffer_push(buf, (void *)data, len);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      FAST JSON PARSER
 *
 *      ------------------------------------------------------------------------
 */

typedef struct JsonParser {

    const uint8_t *buf;
    size_t len;
    size_t pos;

    ov_value_config cfg;
    ov_value_error *err;
    bool failed;

    size_t depth;
    size_t node_count;

} JsonParser;

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 4)))
#endif
static void json_error(JsonParser *p, ov_value_error_code code, const char *fmt,
                       ...) {

    if (!p || p->failed)
        return;

    p->failed = true;
    if (!p->err)
        return;

    p->err->code = code;
    p->err->offset = p->pos;
    ov_value_position(p->buf, p->pos, &p->err->line, &p->err->column);

    va_list ap;
    va_start(ap, fmt);
    vsnprintf(p->err->message, sizeof(p->err->message), fmt, ap);
    va_end(ap);
}

/*----------------------------------------------------------------------------*/

static inline void skip_ws(JsonParser *p) {

    const uint8_t *b = p->buf;
    size_t i = p->pos;
    size_t n = p->len;

    while (i < n) {
        uint8_t c = b[i];
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t')
            i++;
        else
            break;
    }
    p->pos = i;
}

/*----------------------------------------------------------------------------*/

static inline bool count_node(JsonParser *p) {

    if (p->node_count >= p->cfg.limits.max_nodes) {
        json_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                   "Maximum JSON node count (%zu) exceeded",
                   p->cfg.limits.max_nodes);
        return false;
    }
    p->node_count++;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool parse_hex4(JsonParser *p, uint32_t *out) {

    if (p->pos + 4 > p->len) {
        json_error(p, OV_VALUE_ERR_INVALID_ESCAPE, "Truncated \\u escape");
        return false;
    }

    uint32_t cp = 0;
    for (size_t i = 0; i < 4; i++) {
        uint8_t c = p->buf[p->pos + i];
        uint32_t d = 0;
        if (c >= '0' && c <= '9')
            d = (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f')
            d = (uint32_t)(10 + c - 'a');
        else if (c >= 'A' && c <= 'F')
            d = (uint32_t)(10 + c - 'A');
        else {
            json_error(p, OV_VALUE_ERR_INVALID_ESCAPE,
                       "Invalid hex digit in \\u escape");
            return false;
        }
        cp = (cp << 4) | d;
    }

    p->pos += 4;
    *out = cp;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Frees what parse_string_raw returned as owned, wiped: a value is one of a
 * secret maybe, and so is a key (a map of tokens or of passwords) */
static void free_owned(const char *text, size_t len, bool owned) {

    if (!owned)
        return;

    ov_arch_explicit_bzero((void *)text, len);
    free((void *)text);
}

/*----------------------------------------------------------------------------*/

/* Parse a JSON string.
 * Fast path: if no escapes are present, returns a direct slice pointer into
 * p->buf with *out_owned = false (zero allocation!).
 * Slow path: allocates unescaped string, sets *out_owned = true. */
static const char *parse_string_raw(JsonParser *p, size_t *out_len,
                                    bool *out_owned) {

    *out_owned = false;
    *out_len = 0;

    if (p->pos >= p->len || p->buf[p->pos] != '"') {
        json_error(p, OV_VALUE_ERR_SYNTAX, "Expected '\"'");
        return NULL;
    }

    p->pos++; /* skip opening '"' */
    size_t start = p->pos;
    const uint8_t *b = p->buf;
    size_t n = p->len;

    /* Fast path: scan directly until '"', '\\', or control char */
    while (p->pos < n) {
        uint8_t c = b[p->pos];
        if (c == '"') {
            size_t slen = p->pos - start;
            if (slen > p->cfg.limits.max_string_length) {
                json_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                           "JSON string exceeds max length (%zu)",
                           p->cfg.limits.max_string_length);
                return NULL;
            }
            p->pos++; /* skip closing '"' */
            *out_len = slen;
            return (const char *)(b + start);
        }
        if (c == '\\')
            break;
        if (c < 0x20) {
            json_error(p, OV_VALUE_ERR_SYNTAX,
                       "Unescaped control character in JSON string");
            return NULL;
        }
        p->pos++;
    }

    if (p->pos >= n) {
        json_error(p, OV_VALUE_ERR_UNEXPECTED_EOF, "Unterminated JSON string");
        return NULL;
    }

    /* Slow path: string contains escape sequences */
    size_t prefix_len = p->pos - start;
    if (prefix_len > p->cfg.limits.max_string_length) {
        json_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                   "JSON string limit exceeded");
        return NULL;
    }

    ov_buffer *out = ov_buffer_create(prefix_len + 32);
    if (!out) {
        json_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }

    if (prefix_len > 0) {
        if (!text_buf_push(out, (void *)(b + start), prefix_len)) {
            ov_buffer_free(out);
            json_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                       "JSON string limit or memory exceeded");
            return NULL;
        }
    }

    while (p->pos < n) {
        uint8_t c = b[p->pos];

        if (c == '"') {
            p->pos++;
            char *res = malloc(out->length + 1u);
            if (!res) {
                ov_buffer_free(out);
                json_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                return NULL;
            }
            if (out->length > 0)
                memcpy(res, out->start, out->length);
            res[out->length] = '\0';
            *out_len = out->length;
            *out_owned = true;
            ov_buffer_free(out);
            return res;
        }

        if (c < 0x20) {
            ov_buffer_free(out);
            json_error(p, OV_VALUE_ERR_SYNTAX,
                       "Unescaped control character in JSON string");
            return NULL;
        }

        if (c != '\\') {
            size_t span = p->pos;
            while (p->pos < n && b[p->pos] != '"' && b[p->pos] != '\\' &&
                   b[p->pos] >= 0x20)
                p->pos++;
            size_t slen = p->pos - span;
            if (slen > p->cfg.limits.max_string_length ||
                out->length > p->cfg.limits.max_string_length - slen) {
                ov_buffer_free(out);
                json_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                           "JSON string exceeds max length");
                return NULL;
            }
            if (!text_buf_push(out, (void *)(b + span), slen)) {
                ov_buffer_free(out);
                json_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                return NULL;
            }
            continue;
        }

        /* Handle backslash escape */
        p->pos++;
        if (p->pos >= n) {
            ov_buffer_free(out);
            json_error(p, OV_VALUE_ERR_UNEXPECTED_EOF,
                       "Unterminated escape sequence");
            return NULL;
        }

        uint8_t esc = b[p->pos++];
        uint8_t single = 0;

        switch (esc) {
        case '"':
            single = '"';
            break;
        case '\\':
            single = '\\';
            break;
        case '/':
            single = '/';
            break;
        case 'b':
            single = '\b';
            break;
        case 'f':
            single = '\f';
            break;
        case 'n':
            single = '\n';
            break;
        case 'r':
            single = '\r';
            break;
        case 't':
            single = '\t';
            break;
        case 'u': {
            uint32_t cp = 0;
            if (!parse_hex4(p, &cp)) {
                ov_buffer_free(out);
                return NULL;
            }
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                if (p->pos + 2 > n || b[p->pos] != '\\' ||
                    b[p->pos + 1] != 'u') {
                    ov_buffer_free(out);
                    json_error(p, OV_VALUE_ERR_INVALID_ESCAPE,
                               "Unpaired high UTF-16 surrogate");
                    return NULL;
                }
                p->pos += 2;
                uint32_t low = 0;
                if (!parse_hex4(p, &low) || low < 0xDC00 || low > 0xDFFF) {
                    ov_buffer_free(out);
                    json_error(p, OV_VALUE_ERR_INVALID_ESCAPE,
                               "Invalid low UTF-16 surrogate");
                    return NULL;
                }
                cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                ov_buffer_free(out);
                json_error(p, OV_VALUE_ERR_INVALID_ESCAPE,
                           "Unexpected lone low UTF-16 surrogate");
                return NULL;
            }

            if (0 == cp) {
                ov_buffer_free(out);
                json_error(p, OV_VALUE_ERR_INVALID_ESCAPE,
                           "Embedded NUL (\\u0000) not permitted");
                return NULL;
            }

            uint8_t enc[4] = {0};
            uint8_t *eptr = enc;
            uint64_t used = 0;
            if (!ov_utf8_encode_code_point(cp, &eptr, sizeof(enc), &used) ||
                0 == used) {
                ov_buffer_free(out);
                json_error(p, OV_VALUE_ERR_UTF8, "UTF-8 encode failed");
                return NULL;
            }
            if (out->length + (size_t)used > p->cfg.limits.max_string_length ||
                !text_buf_push(out, enc, (size_t)used)) {
                ov_buffer_free(out);
                json_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                           "JSON string limit or memory exceeded");
                return NULL;
            }
            continue;
        }
        default:
            ov_buffer_free(out);
            json_error(p, OV_VALUE_ERR_INVALID_ESCAPE,
                       "Invalid JSON escape '\\%c'", esc);
            return NULL;
        }

        if (out->length + 1 > p->cfg.limits.max_string_length ||
            !text_buf_push(out, &single, 1)) {
            ov_buffer_free(out);
            json_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                       "JSON string limit or memory exceeded");
            return NULL;
        }
    }

    ov_buffer_free(out);
    json_error(p, OV_VALUE_ERR_UNEXPECTED_EOF, "Unterminated JSON string");
    return NULL;
}

/*----------------------------------------------------------------------------*/

static ov_value *parse_number(JsonParser *p) {

    if (!count_node(p))
        return NULL;

    const uint8_t *b = p->buf;
    size_t n = p->len;
    size_t start = p->pos;
    size_t i = start;

    bool neg = false;
    if (i < n && b[i] == '-') {
        neg = true;
        i++;
    }

    if (i >= n || b[i] < '0' || b[i] > '9') {
        json_error(p, OV_VALUE_ERR_SYNTAX, "Invalid JSON number");
        return NULL;
    }

    /* Fast exact int64 accumulation while validating RFC 8259 grammar */
    uint64_t acc = 0;
    bool int_overflow = false;

    if (b[i] == '0') {
        i++;
        if (i < n && b[i] >= '0' && b[i] <= '9') {
            json_error(p, OV_VALUE_ERR_SYNTAX,
                       "Leading zeros are not allowed in JSON numbers");
            return NULL;
        }
    } else {
        uint64_t limit = neg ? ((uint64_t)INT64_MAX + 1ULL) : (uint64_t)INT64_MAX;
        while (i < n && b[i] >= '0' && b[i] <= '9') {
            uint64_t d = (uint64_t)(b[i] - '0');
            if (!int_overflow) {
                if (acc > (limit - d) / 10ULL)
                    int_overflow = true;
                else
                    acc = acc * 10ULL + d;
            }
            i++;
        }
    }

    bool is_float = false;

    if (i < n && b[i] == '.') {
        is_float = true;
        i++;
        if (i >= n || b[i] < '0' || b[i] > '9') {
            json_error(p, OV_VALUE_ERR_SYNTAX,
                       "Expected digit after decimal point");
            return NULL;
        }
        while (i < n && b[i] >= '0' && b[i] <= '9')
            i++;
    }

    if (i < n && (b[i] == 'e' || b[i] == 'E')) {
        is_float = true;
        i++;
        if (i < n && (b[i] == '+' || b[i] == '-'))
            i++;
        if (i >= n || b[i] < '0' || b[i] > '9') {
            json_error(p, OV_VALUE_ERR_SYNTAX, "Expected digit in exponent");
            return NULL;
        }
        while (i < n && b[i] >= '0' && b[i] <= '9')
            i++;
    }

    size_t num_len = i - start;
    p->pos = i;

    if (!is_float && !int_overflow) {
        int64_t val =
            neg ? (acc == (uint64_t)INT64_MAX + 1ULL ? INT64_MIN
                                                     : -(int64_t)acc)
                : (int64_t)acc;
        ov_value *v = ov_value_int(val);
        if (!v)
            json_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return v;
    }

    /* Double conversion (stack buffer for typical numbers) */
    char stack_tmp[128];
    char *tmp = stack_tmp;
    if (num_len >= sizeof(stack_tmp)) {
        tmp = malloc(num_len + 1u);
        if (!tmp) {
            json_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
            return NULL;
        }
    }
    memcpy(tmp, b + start, num_len);
    tmp[num_len] = '\0';

    char *end = NULL;
    double d = ov_value_strtod(tmp, &end);
    bool complete = (end == tmp + num_len);
    if (tmp != stack_tmp)
        free(tmp);

    if (!complete) {
        json_error(p, OV_VALUE_ERR_SYNTAX, "Invalid JSON number");
        return NULL;
    }

    /* Overflow is refused. Underflow (ERANGE with a finite result) keeps
     * what strtod returned: 0 or a subnormal of the right sign, as
     * JavaScript and ov_json do (1e-400 is 0). */
    if (!isfinite(d) || (errno == ERANGE && fabs(d) > DBL_MIN)) {
        json_error(p, OV_VALUE_ERR_SYNTAX, "JSON number out of double range");
        return NULL;
    }

    ov_value *v = ov_value_double(d);
    if (!v)
        json_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
    return v;
}

/*----------------------------------------------------------------------------*/

static ov_value *parse_value(JsonParser *p);

static ov_value *parse_array(JsonParser *p) {

    if (p->depth >= p->cfg.limits.max_depth) {
        json_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                   "Maximum JSON nesting depth (%zu) exceeded",
                   p->cfg.limits.max_depth);
        return NULL;
    }
    if (!count_node(p))
        return NULL;

    p->depth++;
    p->pos++; /* skip '[' */

    ov_value *arr = ov_value_array();
    if (!arr) {
        p->depth--;
        json_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }

    skip_ws(p);
    if (p->pos < p->len && p->buf[p->pos] == ']') {
        p->pos++;
        p->depth--;
        return arr;
    }

    while (p->pos < p->len) {
        ov_value *item = parse_value(p);
        if (!item)
            goto fail;

        if (!ov_value_array_push(arr, item)) {
            ov_value_free(item);
            json_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
            goto fail;
        }

        skip_ws(p);
        if (p->pos >= p->len) {
            json_error(p, OV_VALUE_ERR_UNEXPECTED_EOF,
                       "Unterminated JSON array");
            goto fail;
        }

        if (p->buf[p->pos] == ']') {
            p->pos++;
            p->depth--;
            return arr;
        }

        if (p->buf[p->pos] != ',') {
            json_error(p, OV_VALUE_ERR_SYNTAX,
                       "Expected ',' or ']' in JSON array");
            goto fail;
        }
        p->pos++;
        skip_ws(p);
    }

    json_error(p, OV_VALUE_ERR_UNEXPECTED_EOF, "Unterminated JSON array");

fail:
    p->depth--;
    return ov_value_free(arr);
}

/*----------------------------------------------------------------------------*/

static ov_value *parse_object(JsonParser *p) {

    if (p->depth >= p->cfg.limits.max_depth) {
        json_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                   "Maximum JSON nesting depth (%zu) exceeded",
                   p->cfg.limits.max_depth);
        return NULL;
    }
    if (!count_node(p))
        return NULL;

    p->depth++;
    p->pos++; /* skip '{' */

    ov_value *obj = ov_value_object();
    if (!obj) {
        p->depth--;
        json_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }

    skip_ws(p);
    if (p->pos < p->len && p->buf[p->pos] == '}') {
        p->pos++;
        p->depth--;
        return obj;
    }

    while (p->pos < p->len) {
        size_t klen = 0;
        bool kowned = false;
        const char *key = parse_string_raw(p, &klen, &kowned);
        if (!key)
            goto fail;

        skip_ws(p);
        if (p->pos >= p->len || p->buf[p->pos] != ':') {
            free_owned(key, klen, kowned);
            json_error(p, OV_VALUE_ERR_SYNTAX,
                       "Expected ':' after object key");
            goto fail;
        }
        p->pos++;
        skip_ws(p);

        ov_value *val = parse_value(p);
        if (!val) {
            free_owned(key, klen, kowned);
            goto fail;
        }

        bool exists = false;
        bool set_ok =
            p->cfg.options.reject_duplicate_keys
                ? ov_value_object_add_len(obj, key, klen, val, &exists)
                : ov_value_object_set_len(obj, key, klen, val);

        if (exists) {
            json_error(p, OV_VALUE_ERR_DUPLICATE_KEY,
                       "Duplicate JSON object key '%.*s'", (int)klen, key);
            free_owned(key, klen, kowned);
            ov_value_free(val);
            goto fail;
        }

        free_owned(key, klen, kowned);
        if (!set_ok) {
            ov_value_free(val);
            json_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
            goto fail;
        }

        skip_ws(p);
        if (p->pos >= p->len) {
            json_error(p, OV_VALUE_ERR_UNEXPECTED_EOF,
                       "Unterminated JSON object");
            goto fail;
        }

        if (p->buf[p->pos] == '}') {
            p->pos++;
            p->depth--;
            return obj;
        }

        if (p->buf[p->pos] != ',') {
            json_error(p, OV_VALUE_ERR_SYNTAX,
                       "Expected ',' or '}' in JSON object");
            goto fail;
        }
        p->pos++;
        skip_ws(p);
    }

    json_error(p, OV_VALUE_ERR_UNEXPECTED_EOF, "Unterminated JSON object");

fail:
    p->depth--;
    return ov_value_free(obj);
}

/*----------------------------------------------------------------------------*/

static ov_value *parse_value(JsonParser *p) {

    skip_ws(p);
    if (p->pos >= p->len) {
        json_error(p, OV_VALUE_ERR_UNEXPECTED_EOF, "Unexpected end of JSON");
        return NULL;
    }

    uint8_t c = p->buf[p->pos];

    switch (c) {
    case '{':
        return parse_object(p);
    case '[':
        return parse_array(p);
    case '"': {
        if (!count_node(p))
            return NULL;
        size_t slen = 0;
        bool owned = false;
        const char *s = parse_string_raw(p, &slen, &owned);
        if (!s)
            return NULL;
        ov_value *v = ov_value_string_len(s, slen);
        free_owned(s, slen, owned);
        if (!v)
            json_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return v;
    }
    case 't':
        if (p->pos + 4 <= p->len && 0 == memcmp(p->buf + p->pos, "true", 4)) {
            if (!count_node(p))
                return NULL;
            p->pos += 4;
            return ov_value_true();
        }
        json_error(p, OV_VALUE_ERR_SYNTAX, "Invalid JSON literal");
        return NULL;
    case 'f':
        if (p->pos + 5 <= p->len && 0 == memcmp(p->buf + p->pos, "false", 5)) {
            if (!count_node(p))
                return NULL;
            p->pos += 5;
            return ov_value_false();
        }
        json_error(p, OV_VALUE_ERR_SYNTAX, "Invalid JSON literal");
        return NULL;
    case 'n':
        if (p->pos + 4 <= p->len && 0 == memcmp(p->buf + p->pos, "null", 4)) {
            if (!count_node(p))
                return NULL;
            p->pos += 4;
            return ov_value_null();
        }
        json_error(p, OV_VALUE_ERR_SYNTAX, "Invalid JSON literal");
        return NULL;
    default:
        if (c == '-' || (c >= '0' && c <= '9'))
            return parse_number(p);
        json_error(p, OV_VALUE_ERR_SYNTAX, "Unexpected character '%c' in JSON",
                   c >= 0x20 && c < 0x7F ? (char)c : '?');
        return NULL;
    }
}

/*
 *      ------------------------------------------------------------------------
 *
 *      FAST JSON ENCODER
 *
 *      ------------------------------------------------------------------------
 */

/* Lookup table: 1 if byte needs escaping in JSON string */
static const uint8_t JSON_NEEDS_ESC[256] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, /* 0x00-0x0F */
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, /* 0x10-0x1F */
    0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* '"' at 0x22 */
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, /* '\\' at 0x5C */
};

static bool json_buf_push(ov_buffer *buf, const void *data, size_t len) {
    return (0 == len) ? true : text_buf_push(buf, (void *)data, len);
}

static bool json_buf_char(ov_buffer *buf, char c) {
    return text_buf_push(buf, &c, 1);
}

static bool json_buf_indent(ov_buffer *buf, size_t n) {
    static const char spaces[] = "                                ";
    const size_t block = sizeof(spaces) - 1;
    while (n > 0) {
        size_t chunk = (n > block) ? block : n;
        if (!text_buf_push(buf, (void *)spaces, chunk))
            return false;
        n -= chunk;
    }
    return true;
}

static bool encode_json_chars(ov_buffer *buf, const char *s, size_t len) {

    const uint8_t *p = (const uint8_t *)s;
    size_t seg = 0;

    for (size_t i = 0; i < len; i++) {
        uint8_t c = p[i];
        if (!JSON_NEEDS_ESC[c])
            continue;

        if (i > seg && !json_buf_push(buf, p + seg, i - seg))
            return false;

        switch (c) {
        case '"':
            if (!json_buf_push(buf, "\\\"", 2))
                return false;
            break;
        case '\\':
            if (!json_buf_push(buf, "\\\\", 2))
                return false;
            break;
        case '\b':
            if (!json_buf_push(buf, "\\b", 2))
                return false;
            break;
        case '\f':
            if (!json_buf_push(buf, "\\f", 2))
                return false;
            break;
        case '\n':
            if (!json_buf_push(buf, "\\n", 2))
                return false;
            break;
        case '\r':
            if (!json_buf_push(buf, "\\r", 2))
                return false;
            break;
        case '\t':
            if (!json_buf_push(buf, "\\t", 2))
                return false;
            break;
        default: {
            char u[7];
            snprintf(u, sizeof(u), "\\u%04x", c);
            if (!json_buf_push(buf, u, 6))
                return false;
            break;
        }
        }
        seg = i + 1;
    }

    return (len <= seg) || json_buf_push(buf, p + seg, len - seg);
}

/* A value may hold bytes which are no UTF-8. No reader takes these, neither
 * the one of here: each is written as U+FFFD. */
static bool encode_json_string(ov_buffer *buf, const char *s, size_t len) {

    if (!json_buf_char(buf, '"'))
        return false;

    while (0 < len) {

        const uint8_t *end =
            ov_utf8_last_valid((const uint8_t *)s, len, false);
        if (!end)
            return false;

        const size_t valid = (size_t)(end - (const uint8_t *)s);

        if (!encode_json_chars(buf, s, valid))
            return false;

        s += valid;
        len -= valid;

        if (0 == len)
            break;

        if (!json_buf_push(buf, "\xef\xbf\xbd", 3))
            return false;

        s++;
        len--;
    }

    return json_buf_char(buf, '"');
}

/*----------------------------------------------------------------------------*/

static bool encode_json_node(const ov_value *v, ov_buffer *buf, bool pretty,
                             size_t indent, size_t step, size_t depth) {

    if (!ov_value_cast(v) || depth > JSON_ENCODE_MAX_DEPTH)
        return false;

    switch (v->type) {

    case OV_VALUE_NULL:
        return json_buf_push(buf, "null", 4);

    case OV_VALUE_BOOL:
        return v->as.boolean ? json_buf_push(buf, "true", 4)
                             : json_buf_push(buf, "false", 5);

    case OV_VALUE_INT: {
        char num[32];
        int n = snprintf(num, sizeof(num), "%" PRId64, v->as.i64);
        return n > 0 && json_buf_push(buf, num, (size_t)n);
    }

    case OV_VALUE_DOUBLE: {
        if (!isfinite(v->as.f64))
            return json_buf_push(buf, "null", 4);
        char num[64];
        int n = ov_value_format_double(num, sizeof(num), v->as.f64);
        return n > 0 && json_buf_push(buf, num, (size_t)n);
    }

    case OV_VALUE_STRING:
        return encode_json_string(buf, ov_value_get_string(v), v->size);

    case OV_VALUE_BYTES: {
        if (0 == v->size)
            return json_buf_push(buf, "\"\"", 2);
        uint8_t *b64 = NULL;
        size_t b64_len = 0;
        if (!ov_base64_encode(v->as.heap.data, v->size, &b64, &b64_len) || !b64)
            return false;
        bool ok = json_buf_char(buf, '"') && json_buf_push(buf, b64, b64_len) &&
                  json_buf_char(buf, '"');
        ov_arch_explicit_bzero(b64, b64_len);
        free(b64);
        return ok;
    }

    case OV_VALUE_ARRAY: {
        if (0 == v->size)
            return json_buf_push(buf, "[]", 2);

        if (!json_buf_char(buf, '['))
            return false;

        for (uint32_t i = 0; i < v->size; i++) {
            if (i > 0 && !json_buf_char(buf, ','))
                return false;
            if (pretty) {
                if (!json_buf_char(buf, '\n') ||
                    !json_buf_indent(buf, indent + step))
                    return false;
            }
            if (!encode_json_node(v->as.arr.items[i], buf, pretty,
                                  indent + step, step, depth + 1))
                return false;
        }

        if (pretty) {
            if (!json_buf_char(buf, '\n') || !json_buf_indent(buf, indent))
                return false;
        }
        return json_buf_char(buf, ']');
    }

    case OV_VALUE_OBJECT: {
        if (0 == v->size)
            return json_buf_push(buf, "{}", 2);

        if (!ov_value_keys_differ(v) || !json_buf_char(buf, '{'))
            return false;

        for (uint32_t i = 0; i < v->size; i++) {
            const OvValueEntry *e = &v->as.obj.entries[i];
            if (i > 0 && !json_buf_char(buf, ','))
                return false;
            if (pretty) {
                if (!json_buf_char(buf, '\n') ||
                    !json_buf_indent(buf, indent + step))
                    return false;
            }
            if (!encode_json_string(buf, e->key, e->key_len))
                return false;
            if (pretty) {
                if (!json_buf_push(buf, ": ", 2))
                    return false;
            } else {
                if (!json_buf_char(buf, ':'))
                    return false;
            }
            if (!encode_json_node(e->val, buf, pretty, indent + step, step,
                                  depth + 1))
                return false;
        }

        if (pretty) {
            if (!json_buf_char(buf, '\n') || !json_buf_indent(buf, indent))
                return false;
        }
        return json_buf_char(buf, '}');
    }

    default:
        return false;
    }
}

/*
 *      ------------------------------------------------------------------------
 *
 *      PUBLIC JSON API
 *
 *      ------------------------------------------------------------------------
 */

ov_value *ov_value_json_parse(const char *buffer, size_t size,
                              ov_value_config config, ov_value_error *err) {

    if (err)
        memset(err, 0, sizeof(ov_value_error));

    if (!buffer || 0 == size) {
        if (err) {
            err->code = OV_VALUE_ERR_INVALID_ARG;
            err->line = 1;
            err->column = 1;
            snprintf(err->message, sizeof(err->message),
                     "Empty or NULL JSON input");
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
                     "JSON input size (%zu) exceeds limit (%zu)", size,
                     cfg.limits.max_input_size);
        }
        return NULL;
    }

    if (!ov_utf8_validate_sequence((const uint8_t *)buffer, size)) {
        if (err) {
            const uint8_t *last =
                ov_utf8_last_valid((const uint8_t *)buffer, size, false);
            err->code = OV_VALUE_ERR_UTF8;
            err->offset = last ? (size_t)(last - (const uint8_t *)buffer) : 0;
            ov_value_position((const uint8_t *)buffer, err->offset, &err->line,
                             &err->column);
            snprintf(err->message, sizeof(err->message),
                     "JSON input is not valid UTF-8");
        }
        return NULL;
    }

    JsonParser p = {
        .buf = (const uint8_t *)buffer,
        .len = size,
        .pos = 0,
        .cfg = cfg,
        .err = err,
        .failed = false,
        .depth = 0,
        .node_count = 0,
    };

    /* Skip optional UTF-8 BOM */
    if (size >= 3 && p.buf[0] == 0xEF && p.buf[1] == 0xBB && p.buf[2] == 0xBF)
        p.pos = 3;

    ov_value *val = parse_value(&p);
    if (!val) {
        /* No value and no error: a scalar could not be allocated. Changes
         * nothing if an error is set. */
        json_error(&p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }

    skip_ws(&p);
    if (p.pos < p.len) {
        json_error(&p, OV_VALUE_ERR_SYNTAX,
                   "Unexpected trailing content after JSON value");
        return ov_value_free(val);
    }

    return val;
}

ov_value *ov_value_json_decode(const char *string) {
    if (!string)
        return NULL;
    return ov_value_json_parse(string, strlen(string),
                               ov_value_config_default(), NULL);
}

ov_value *ov_value_json_read_file(const char *path, ov_value_config config,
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
            ov_file_read_max(path, &raw, &raw_size, cfg.limits.max_input_size) ||
        !raw) {
        free(raw);
        if (err) {
            err->code = OV_VALUE_ERR_IO;
            snprintf(err->message, sizeof(err->message),
                     "Failed to read JSON file '%s'", path);
        }
        return NULL;
    }

    ov_value *v = ov_value_json_parse((const char *)raw, raw_size, config, err);
    ov_arch_explicit_bzero(raw, raw_size);
    free(raw);
    return v;
}

/*----------------------------------------------------------------------------*/

static char *encode_json_common(const ov_value *value, bool pretty,
                                size_t indent_spaces) {

    if (!ov_value_cast(value))
        return NULL;

    ov_buffer *buf = ov_buffer_create(256);
    if (!buf)
        return NULL;

    if (!encode_json_node(value, buf, pretty, 0, indent_spaces, 0)) {
        ov_buffer_free(buf);
        return NULL;
    }

    char *out = malloc(buf->length + 1u);
    if (out) {
        if (buf->length > 0)
            memcpy(out, buf->start, buf->length);
        out[buf->length] = '\0';
    }
    ov_buffer_free(buf);
    return out;
}

char *ov_value_json_encode(const ov_value *value) {
    return encode_json_common(value, false, 0);
}

char *ov_value_json_encode_pretty(const ov_value *value, size_t indent_spaces) {
    if (0 == indent_spaces)
        indent_spaces = 2;
    if (indent_spaces > 16)
        indent_spaces = 16;
    return encode_json_common(value, true, indent_spaces);
}

bool ov_value_json_write_file(const char *path, const ov_value *value,
                              bool pretty) {

    if (!path || 0 == path[0] || !ov_value_cast(value))
        return false;

    char *json =
        pretty ? ov_value_json_encode_pretty(value, 2)
               : ov_value_json_encode(value);
    if (!json)
        return false;

    const size_t length = strlen(json);
    ov_file_handle_state state =
        ov_file_write_atomic(path, (const uint8_t *)json, length);
    ov_arch_explicit_bzero(json, length);
    free(json);
    return OV_FILE_SUCCESS == state;
}
