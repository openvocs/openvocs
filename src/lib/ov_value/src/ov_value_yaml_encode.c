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
        @file           ov_value_yaml_encode.c
        @author         Markus Töpfer

        @date           2026-12-09

        @ingroup        ov_value

        @brief          Fast YAML 1.2 block and flow encoder directly targeting ov_value.

        ------------------------------------------------------------------------
*/
#include "ov_value_internal.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define YAML_ENCODE_MAX_DEPTH OV_VALUE_MAX_DEPTH_LIMIT

static inline bool is_flow_ind(uint8_t c) {
    return c == ',' || c == '[' || c == ']' || c == '{' || c == '}';
}

/*
 *      ------------------------------------------------------------------------
 *
 *      FAST YAML SERIALIZER (DIRECT ENTRY ITERATION, ZERO SORT OVERHEAD)
 *
 *      ------------------------------------------------------------------------
 */

static bool ybuf_push(ov_buffer *buf, const void *d, size_t n) {
    return (0 == n) ? true : ov_buffer_push(buf, (void *)d, n);
}

static bool ybuf_char(ov_buffer *buf, char c) {
    return ov_buffer_push(buf, &c, 1);
}

static bool ybuf_indent(ov_buffer *buf, size_t n) {
    static const char spaces[] = "                                ";
    const size_t block = sizeof(spaces) - 1;
    while (n > 0) {
        size_t chunk = (n > block) ? block : n;
        if (!ov_buffer_push(buf, (void *)spaces, chunk))
            return false;
        n -= chunk;
    }
    return true;
}

/* The infinities and NaN of the Core Schema. We read them as strings (a
 * value has no such double), another reader reads a float: written quoted,
 * they are strings for both. */
static bool is_inf_or_nan(const char *s, size_t len) {

    if (len > 0 && (s[0] == '+' || s[0] == '-')) {
        s++;
        len--;
        if (4 == len)
            return 0 == memcmp(s, ".inf", 4) || 0 == memcmp(s, ".Inf", 4) ||
                   0 == memcmp(s, ".INF", 4);
        return false;
    }

    return (4 == len) &&
           (0 == memcmp(s, ".inf", 4) || 0 == memcmp(s, ".Inf", 4) ||
            0 == memcmp(s, ".INF", 4) || 0 == memcmp(s, ".nan", 4) ||
            0 == memcmp(s, ".NaN", 4) || 0 == memcmp(s, ".NAN", 4));
}

/* Characters of more than one byte a YAML stream MUST NOT have as they are
 * (YAML 1.2.2 5.1): the controls U+0080 - U+009F, U+FFFE, U+FFFF. U+0085,
 * U+2028 and U+2029 may be, but are line breaks to a YAML 1.1 reader.
 *
 * @returns the bytes of the one at s, 0 if it is another one */
static size_t not_printable(const char *s, size_t len, uint32_t *code) {

    const uint8_t *c = (const uint8_t *)s;

    if ((2 <= len) && (0xC2 == c[0]) && (0x80 <= c[1]) && (0x9F >= c[1])) {
        *code = c[1];
        return 2;
    }

    if ((3 <= len) && (0xE2 == c[0]) && (0x80 == c[1]) &&
        ((0xA8 == c[2]) || (0xA9 == c[2]))) {
        *code = 0x1F80u + c[2];
        return 3;
    }

    if ((3 <= len) && (0xEF == c[0]) && (0xBF == c[1]) &&
        ((0xBE == c[2]) || (0xBF == c[2]))) {
        *code = 0xFF40u + c[2];
        return 3;
    }

    return 0;
}

/* Whether another reader (YAML 1.2 core schema) takes it for a number: by its
 * form, whatever the range is. "0x1234567890abcdef12" is no number to ours, as
 * it is beyond 64 bit, and was an integer to others. */
static bool looks_like_number(const char *s, size_t len) {

    if (2 < len && '0' == s[0] && ('x' == s[1] || 'o' == s[1])) {

        for (size_t i = 2; i < len; i++) {
            const bool octal = ('0' <= s[i] && '7' >= s[i]);
            if (!octal && ('o' == s[1] || !isxdigit((unsigned char)s[i])))
                return false;
        }
        return true;
    }

    size_t i = ('-' == s[0] || '+' == s[0]) ? 1 : 0;
    size_t digits = 0;

    for (; i < len && '0' <= s[i] && '9' >= s[i]; i++)
        digits++;

    if (i < len && '.' == s[i])
        for (i++; i < len && '0' <= s[i] && '9' >= s[i]; i++)
            digits++;

    if (0 == digits)
        return false;

    if (i < len && ('e' == s[i] || 'E' == s[i])) {

        i++;
        if (i < len && ('-' == s[i] || '+' == s[i]))
            i++;
        if (i == len)
            return false;
        while (i < len && '0' <= s[i] && '9' >= s[i])
            i++;
    }

    return i == len;
}

/* Whether a YAML 1.1 reader takes it for a number or a date, which is a string
 * in YAML 1.2: 0b101, 1_000, 1,000, 1_0.5e+3, 12:30 (base 60), 2020-01-01 */
static bool is_yaml11_number(const char *s, size_t len) {

    size_t i = ('-' == s[0] || '+' == s[0]) ? 1 : 0;

    // (after a sign some readers skip ',' and '_': +,950)
    if (i >= len || (!isdigit((unsigned char)s[i]) && '.' != s[i] &&
                     (0 == i || (',' != s[i] && '_' != s[i]))))
        return false;

    if ('0' == s[i] && i + 2 < len && ('b' == s[i + 1] || 'x' == s[i + 1]))
        return strspn(s + i + 2, "0123456789abcdefABCDEF_,") >= len - i - 2;

    bool special = false;

    for (size_t n = i; n < len; n++) {

        const char c = s[n];

        if ('_' == c || ',' == c || ':' == c || (4 == n && 0 == i && '-' == c))
            special = true;
        else if (!isdigit((unsigned char)c) && !strchr("-+. TtZzeE", c))
            return false;
    }

    return special;
}

/*----------------------------------------------------------------------------*/

static bool yaml_needs_quoting(const char *s, size_t len, bool is_key,
                               bool in_flow) {

    if (!s || 0 == len)
        return true;
    // (the value of a mapping to a YAML 1.1 reader)
    if (1 == len && '=' == s[0])
        return true;
    if ((uint8_t)s[0] <= 0x20 || (uint8_t)s[len - 1] <= 0x20)
        return true;
    /* at the start of a document it is the byte order mark, not content */
    if (len >= 3 && 0 == memcmp(s, "\xEF\xBB\xBF", 3))
        return true;
    /* a document marker: "---" or "..." alone or before a blank, which a
     * key at the start of a line would be read as */
    if ((len >= 3 && (0 == memcmp(s, "---", 3) || 0 == memcmp(s, "...", 3)) &&
         (len == 3 || (uint8_t)s[3] <= 0x20)) ||
        (is_key && len == 2 && 0 == memcmp(s, "<<", 2)))
        return true;

    switch (s[0]) {
    case '-':
    case '?':
    case ':':
    case ',':
    case '[':
    case ']':
    case '{':
    case '}':
    case '#':
    case '&':
    case '*':
    case '!':
    case '|':
    case '>':
    case '\'':
    case '"':
    case '%':
    case '@':
    case '`':
        return true;
    default:
        break;
    }

    /* Keys too: ours are strings whatever they look like, to another
     * reader `null:` or `123:` is a key of another type. yes, no, on, off,
     * y and n are booleans to a YAML 1.1 reader. */
    if (ov_value_yaml_is_null(s, len) || ov_value_yaml_is_bool(s, len, NULL) ||
        ov_value_yaml_is_yaml11_bool(s, len) ||
        ov_value_yaml_parse_int(s, len, NULL) ||
        ov_value_yaml_parse_double(s, len, NULL) || is_inf_or_nan(s, len) ||
        looks_like_number(s, len) || is_yaml11_number(s, len))
        return true;

    uint32_t code = 0;

    for (size_t i = 0; i < len; i++) {
        uint8_t c = (uint8_t)s[i];
        if (c < 0x20 || c == 0x7F)
            return true;
        if (c >= 0x80 && 0 != not_printable(s + i, len - i, &code))
            return true;
        if (c == ':' && (i + 1 == len || (uint8_t)s[i + 1] <= 0x20 ||
                         in_flow))
            return true;
        // (refused within a flow by older versions of libyaml, as ':' is)
        if (c == '?' && in_flow)
            return true;
        if (c == '#' && i > 0 && (s[i - 1] == ' ' || s[i - 1] == '\t'))
            return true;
        if ((in_flow || is_key) && is_flow_ind(c))
            return true;
    }
    return false;
}

static bool encode_yaml_text(ov_buffer *buf, const char *s, size_t len,
                             bool is_key, bool in_flow) {

    if (!yaml_needs_quoting(s, len, is_key, in_flow))
        return ybuf_push(buf, s, len);

    if (!ybuf_char(buf, '"'))
        return false;

    for (size_t i = 0; i < len; i++) {
        uint8_t c = (uint8_t)s[i];
        switch (c) {
        case '"':
            if (!ybuf_push(buf, "\\\"", 2))
                return false;
            break;
        case '\\':
            if (!ybuf_push(buf, "\\\\", 2))
                return false;
            break;
        case '\a':
            if (!ybuf_push(buf, "\\a", 2))
                return false;
            break;
        case '\b':
            if (!ybuf_push(buf, "\\b", 2))
                return false;
            break;
        case '\t':
            if (!ybuf_push(buf, "\\t", 2))
                return false;
            break;
        case '\n':
            if (!ybuf_push(buf, "\\n", 2))
                return false;
            break;
        case '\v':
            if (!ybuf_push(buf, "\\v", 2))
                return false;
            break;
        case '\f':
            if (!ybuf_push(buf, "\\f", 2))
                return false;
            break;
        case '\r':
            if (!ybuf_push(buf, "\\r", 2))
                return false;
            break;
        case 0x1B:
            if (!ybuf_push(buf, "\\e", 2))
                return false;
            break;
        default:
            if (c < 0x20 || c == 0x7F) {
                char esc[6];
                snprintf(esc, sizeof(esc), "\\x%02X", c);
                if (!ybuf_push(buf, esc, 4))
                    return false;
            } else {

                uint32_t code = 0;
                const size_t bytes =
                    (c < 0x80) ? 0 : not_printable(s + i, len - i, &code);

                if (0 == bytes) {
                    if (!ybuf_char(buf, (char)c))
                        return false;
                    break;
                }

                char esc[16];
                int n = snprintf(esc, sizeof(esc),
                                 (code < 0x100) ? "\\x%02X" : "\\u%04X",
                                 (unsigned)code);

                if (!ybuf_push(buf, esc, (size_t)n))
                    return false;

                i += bytes - 1;
            }
            break;
        }
    }
    return ybuf_char(buf, '"');
}

static bool encode_yaml_string(ov_buffer *buf, const char *s, size_t len,
                               bool is_key, bool in_flow) {

    char *copy = NULL;
    size_t size = 0;

    bool ok = ov_value_text_to_write(s, len, &copy, &size) &&
              encode_yaml_text(buf, copy ? copy : s, size, is_key, in_flow);

    free(copy);
    return ok;
}

static bool encode_yaml_scalar(const ov_value *v, ov_buffer *buf,
                               bool in_flow) {

    switch (v->type) {
    case OV_VALUE_NULL:
        return ybuf_push(buf, "null", 4);
    case OV_VALUE_BOOL:
        return v->as.boolean ? ybuf_push(buf, "true", 4)
                             : ybuf_push(buf, "false", 5);
    case OV_VALUE_INT: {
        char num[32];
        int n = snprintf(num, sizeof(num), "%" PRId64, v->as.i64);
        return n > 0 && ybuf_push(buf, num, (size_t)n);
    }
    case OV_VALUE_DOUBLE: {
        if (!isfinite(v->as.f64))
            return ybuf_push(buf, "null", 4);
        char num[64];
        int n = ov_value_format_double(num, sizeof(num), v->as.f64);
        if (n <= 0)
            return false;
        /* Ensure double stays typed as float on YAML round-trip */
        const size_t digits = strcspn(num, ".eE");
        if ('.' == num[digits])
            return ybuf_push(buf, num, (size_t)n);
        /* 8.0e+17: without the dot it is a string to a YAML 1.1 reader */
        return ybuf_push(buf, num, digits) && ybuf_push(buf, ".0", 2) &&
               ybuf_push(buf, num + digits, (size_t)n - digits);
    }
    case OV_VALUE_STRING:
        return encode_yaml_string(buf, ov_value_get_string(v), v->size, false,
                                  in_flow);
    case OV_VALUE_BYTES: {
        if (0 == v->size)
            return ybuf_push(buf, "\"\"", 2);
        uint8_t *b64 = NULL;
        size_t b64_len = 0;
        if (!ov_base64_encode(v->as.heap.data, v->size, &b64, &b64_len) || !b64)
            return false;
        bool ok =
            ybuf_char(buf, '"') && ybuf_push(buf, b64, b64_len) && ybuf_char(buf, '"');
        free(b64);
        return ok;
    }
    default:
        return false;
    }
}

static bool encode_yaml_flow(const ov_value *v, ov_buffer *buf, size_t depth) {

    if (!ov_value_cast(v) || depth > YAML_ENCODE_MAX_DEPTH)
        return false;

    if (OV_VALUE_OBJECT == v->type && !ov_value_keys_differ(v))
        return false;

    if (OV_VALUE_ARRAY == v->type) {
        if (!ybuf_char(buf, '['))
            return false;
        for (uint32_t i = 0; i < v->size; i++) {
            if (i > 0 && !ybuf_push(buf, ", ", 2))
                return false;
            if (!encode_yaml_flow(v->as.arr.items[i], buf, depth + 1))
                return false;
        }
        return ybuf_char(buf, ']');
    }

    if (OV_VALUE_OBJECT == v->type) {
        if (!ybuf_char(buf, '{'))
            return false;
        for (uint32_t i = 0; i < v->size; i++) {
            const OvValueEntry *e = &v->as.obj.entries[i];
            if (i > 0 && !ybuf_push(buf, ", ", 2))
                return false;
            if (!encode_yaml_string(buf, e->key, e->key_len, true, true) ||
                !ybuf_push(buf, ": ", 2) ||
                !encode_yaml_flow(e->val, buf, depth + 1))
                return false;
        }
        return ybuf_char(buf, '}');
    }

    return encode_yaml_scalar(v, buf, true);
}

static inline bool is_non_empty_container(const ov_value *v) {
    return v && (OV_VALUE_ARRAY == v->type || OV_VALUE_OBJECT == v->type) &&
           v->size > 0;
}

static bool encode_yaml_block(const ov_value *v, ov_buffer *buf, size_t indent,
                              size_t step, size_t depth) {

    if (!ov_value_cast(v) || depth > YAML_ENCODE_MAX_DEPTH)
        return false;

    if (OV_VALUE_OBJECT == v->type && !ov_value_keys_differ(v))
        return false;

    if (OV_VALUE_ARRAY == v->type) {
        if (0 == v->size)
            return ybuf_push(buf, "[]", 2);
        for (uint32_t i = 0; i < v->size; i++) {
            if (i > 0 && (!ybuf_char(buf, '\n') || !ybuf_indent(buf, indent)))
                return false;
            const ov_value *item = v->as.arr.items[i];
            if (is_non_empty_container(item)) {
                if (!ybuf_push(buf, "-\n", 2) ||
                    !ybuf_indent(buf, indent + step) ||
                    !encode_yaml_block(item, buf, indent + step, step,
                                       depth + 1))
                    return false;
            } else {
                if (!ybuf_push(buf, "- ", 2) ||
                    !encode_yaml_block(item, buf, indent + step, step,
                                       depth + 1))
                    return false;
            }
        }
        return true;
    }

    if (OV_VALUE_OBJECT == v->type) {
        if (0 == v->size)
            return ybuf_push(buf, "{}", 2);
        for (uint32_t i = 0; i < v->size; i++) {
            const OvValueEntry *e = &v->as.obj.entries[i];
            if (i > 0 && (!ybuf_char(buf, '\n') || !ybuf_indent(buf, indent)))
                return false;
            if (!encode_yaml_string(buf, e->key, e->key_len, true, false))
                return false;
            if (is_non_empty_container(e->val)) {
                if (!ybuf_push(buf, ":\n", 2) ||
                    !ybuf_indent(buf, indent + step) ||
                    !encode_yaml_block(e->val, buf, indent + step, step,
                                       depth + 1))
                    return false;
            } else {
                if (!ybuf_push(buf, ": ", 2) ||
                    !encode_yaml_block(e->val, buf, indent + step, step,
                                       depth + 1))
                    return false;
            }
        }
        return true;
    }

    return encode_yaml_scalar(v, buf, false);
}


char *ov_value_yaml_encode_indent(const ov_value *value, size_t indent_spaces) {

    if (!ov_value_cast(value))
        return NULL;

    if (0 == indent_spaces)
        indent_spaces = 2;
    if (indent_spaces > 16)
        indent_spaces = 16;

    ov_buffer *buf = ov_buffer_create(256);
    if (!buf)
        return NULL;

    if (!encode_yaml_block(value, buf, 0, indent_spaces, 0) ||
        !ybuf_char(buf, '\n')) {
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

char *ov_value_yaml_encode(const ov_value *value) {
    return ov_value_yaml_encode_indent(value, 2);
}

char *ov_value_yaml_encode_flow(const ov_value *value) {

    if (!ov_value_cast(value))
        return NULL;

    ov_buffer *buf = ov_buffer_create(256);
    if (!buf)
        return NULL;

    if (!encode_yaml_flow(value, buf, 0)) {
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

bool ov_value_yaml_write_file(const char *path, const ov_value *value) {

    if (!path || 0 == path[0] || !ov_value_cast(value))
        return false;

    char *yaml = ov_value_yaml_encode(value);
    if (!yaml)
        return false;

    ov_file_handle_state state =
        ov_file_write_atomic(path, (const uint8_t *)yaml, strlen(yaml));
    free(yaml);
    return OV_FILE_SUCCESS == state;
}
