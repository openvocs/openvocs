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
        @file           ov_value_toml_encode.c
        @author         Markus Töpfer

        @date           2026-12-09

        @ingroup        ov_value

        @brief          TOML 1.0 encoder directly serializing ov_value.

        ------------------------------------------------------------------------
*/
#include "ov_value_internal.h"

#include <inttypes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TOML_ENCODE_MAX_DEPTH OV_VALUE_MAX_DEPTH_LIMIT

static inline bool is_bare_key_char(uint8_t c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '-';
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TOML ENCODER
 *
 *      ------------------------------------------------------------------------
 */

static bool tbuf_push(ov_buffer *buf, const void *d, size_t n) {
    return (0 == n) ? true : ov_buffer_push(buf, (void *)d, n);
}

static bool tbuf_char(ov_buffer *buf, char c) {
    return ov_buffer_push(buf, &c, 1);
}

static bool encode_toml_text(ov_buffer *buf, const char *s, size_t len) {

    if (!tbuf_char(buf, '"'))
        return false;

    for (size_t i = 0; i < len; i++) {
        uint8_t c = (uint8_t)s[i];
        switch (c) {
        case '"':
            if (!tbuf_push(buf, "\\\"", 2))
                return false;
            break;
        case '\\':
            if (!tbuf_push(buf, "\\\\", 2))
                return false;
            break;
        case '\b':
            if (!tbuf_push(buf, "\\b", 2))
                return false;
            break;
        case '\t':
            if (!tbuf_push(buf, "\\t", 2))
                return false;
            break;
        case '\n':
            if (!tbuf_push(buf, "\\n", 2))
                return false;
            break;
        case '\f':
            if (!tbuf_push(buf, "\\f", 2))
                return false;
            break;
        case '\r':
            if (!tbuf_push(buf, "\\r", 2))
                return false;
            break;
        default:
            if (c < 0x20 || c == 0x7F) {
                char u[7];
                snprintf(u, sizeof(u), "\\u%04x", c);
                if (!tbuf_push(buf, u, 6))
                    return false;
            } else {
                if (!tbuf_char(buf, (char)c))
                    return false;
            }
            break;
        }
    }

    return tbuf_char(buf, '"');
}

static bool encode_toml_string(ov_buffer *buf, const char *s, size_t len) {

    char *copy = NULL;
    size_t size = 0;

    bool ok = ov_value_text_to_write(s, len, &copy, &size) &&
              encode_toml_text(buf, copy ? copy : s, size);

    free(copy);
    return ok;
}

static bool encode_toml_key(ov_buffer *buf, const char *key, size_t len) {

    bool bare = (len > 0);
    for (size_t i = 0; i < len && bare; i++) {
        if (!is_bare_key_char((uint8_t)key[i]))
            bare = false;
    }
    if (bare)
        return tbuf_push(buf, key, len);
    return encode_toml_string(buf, key, len);
}

static bool is_array_of_tables(const ov_value *v) {

    if (!v || OV_VALUE_ARRAY != v->type || 0 == v->size)
        return false;
    for (uint32_t i = 0; i < v->size; i++) {
        if (OV_VALUE_OBJECT != v->as.arr.items[i]->type)
            return false;
    }
    return true;
}

static bool encode_toml_inline_value(const ov_value *v, ov_buffer *buf,
                                     size_t depth) {

    if (!ov_value_cast(v) || depth > TOML_ENCODE_MAX_DEPTH)
        return false;

    switch (v->type) {

    case OV_VALUE_NULL:
        /* TOML 1.0 has no null type */
        return false;

    case OV_VALUE_BOOL:
        return v->as.boolean ? tbuf_push(buf, "true", 4)
                             : tbuf_push(buf, "false", 5);

    case OV_VALUE_INT: {
        char num[32];
        int n = snprintf(num, sizeof(num), "%" PRId64, v->as.i64);
        return n > 0 && tbuf_push(buf, num, (size_t)n);
    }

    case OV_VALUE_DOUBLE: {
        if (isnan(v->as.f64))
            return tbuf_push(buf, "nan", 3);
        if (isinf(v->as.f64))
            return v->as.f64 < 0 ? tbuf_push(buf, "-inf", 4)
                                 : tbuf_push(buf, "inf", 3);
        char num[64];
        int n = ov_value_format_double(num, sizeof(num), v->as.f64);
        if (n <= 0)
            return false;
        bool has_dot_or_e = false;
        for (int i = 0; i < n; i++) {
            if (num[i] == '.' || num[i] == 'e' || num[i] == 'E') {
                has_dot_or_e = true;
                break;
            }
        }
        if (!tbuf_push(buf, num, (size_t)n))
            return false;
        if (!has_dot_or_e && !tbuf_push(buf, ".0", 2))
            return false;
        return true;
    }

    case OV_VALUE_STRING:
        return encode_toml_string(buf, ov_value_get_string(v), v->size);

    case OV_VALUE_BYTES: {
        if (0 == v->size)
            return tbuf_push(buf, "\"\"", 2);
        uint8_t *b64 = NULL;
        size_t b64_len = 0;
        if (!ov_base64_encode(v->as.heap.data, v->size, &b64, &b64_len) || !b64)
            return false;
        bool ok =
            tbuf_char(buf, '"') && tbuf_push(buf, b64, b64_len) && tbuf_char(buf, '"');
        free(b64);
        return ok;
    }

    case OV_VALUE_ARRAY: {
        if (!tbuf_char(buf, '['))
            return false;
        for (uint32_t i = 0; i < v->size; i++) {
            if (i > 0 && !tbuf_push(buf, ", ", 2))
                return false;
            if (!encode_toml_inline_value(v->as.arr.items[i], buf, depth + 1))
                return false;
        }
        return tbuf_char(buf, ']');
    }

    case OV_VALUE_OBJECT: {
        if (!ov_value_keys_differ(v) || !tbuf_char(buf, '{'))
            return false;
        for (uint32_t i = 0; i < v->size; i++) {
            const OvValueEntry *e = &v->as.obj.entries[i];
            if (i > 0 && !tbuf_push(buf, ", ", 2))
                return false;
            if (!encode_toml_key(buf, e->key, e->key_len) ||
                !tbuf_push(buf, " = ", 3) ||
                !encode_toml_inline_value(e->val, buf, depth + 1))
                return false;
        }
        return tbuf_char(buf, '}');
    }

    default:
        return false;
    }
}

static bool encode_toml_table(const ov_value *obj, ov_buffer *buf,
                              const char *prefix, size_t prefix_len,
                              size_t depth) {

    if (!ov_value_is_object(obj) || depth > TOML_ENCODE_MAX_DEPTH ||
        !ov_value_keys_differ(obj))
        return false;

    /* Pass 1: emit direct key = value entries (scalars, non-AoT arrays,
     * empty sub-tables) */
    for (uint32_t i = 0; i < obj->size; i++) {
        const OvValueEntry *e = &obj->as.obj.entries[i];
        if (OV_VALUE_OBJECT == e->val->type && e->val->size > 0)
            continue;
        if (is_array_of_tables(e->val))
            continue;

        if (!encode_toml_key(buf, e->key, e->key_len) ||
            !tbuf_push(buf, " = ", 3) ||
            !encode_toml_inline_value(e->val, buf, depth + 1) ||
            !tbuf_char(buf, '\n'))
            return false;
    }

    /* Pass 2: emit non-empty sub-tables [prefix.key] and AoTs [[prefix.key]] */
    ov_buffer *path_buf = ov_buffer_create(prefix_len + 32);
    if (!path_buf)
        return false;

    for (uint32_t i = 0; i < obj->size; i++) {
        const OvValueEntry *e = &obj->as.obj.entries[i];
        bool sub_table = (OV_VALUE_OBJECT == e->val->type && e->val->size > 0);
        bool aot = is_array_of_tables(e->val);
        if (!sub_table && !aot)
            continue;

        path_buf->length = 0;
        if (prefix_len > 0) {
            if (!tbuf_push(path_buf, prefix, prefix_len) ||
                !tbuf_char(path_buf, '.')) {
                ov_buffer_free(path_buf);
                return false;
            }
        }
        if (!encode_toml_key(path_buf, e->key, e->key_len)) {
            ov_buffer_free(path_buf);
            return false;
        }

        if (sub_table) {
            if (buf->length > 0 && !tbuf_char(buf, '\n')) {
                ov_buffer_free(path_buf);
                return false;
            }
            if (!tbuf_char(buf, '[') ||
                !tbuf_push(buf, path_buf->start, path_buf->length) ||
                !tbuf_push(buf, "]\n", 2)) {
                ov_buffer_free(path_buf);
                return false;
            }
            if (!encode_toml_table(e->val, buf, (const char *)path_buf->start,
                                   path_buf->length, depth + 1)) {
                ov_buffer_free(path_buf);
                return false;
            }
        } else {
            for (uint32_t j = 0; j < e->val->size; j++) {
                if (buf->length > 0 && !tbuf_char(buf, '\n')) {
                    ov_buffer_free(path_buf);
                    return false;
                }
                if (!tbuf_push(buf, "[[", 2) ||
                    !tbuf_push(buf, path_buf->start, path_buf->length) ||
                    !tbuf_push(buf, "]]\n", 3)) {
                    ov_buffer_free(path_buf);
                    return false;
                }
                if (!encode_toml_table(e->val->as.arr.items[j], buf,
                                       (const char *)path_buf->start,
                                       path_buf->length, depth + 1)) {
                    ov_buffer_free(path_buf);
                    return false;
                }
            }
        }
    }

    ov_buffer_free(path_buf);
    return true;
}


char *ov_value_toml_encode(const ov_value *value) {

    if (!ov_value_is_object(value))
        return NULL;

    ov_buffer *buf = ov_buffer_create(256);
    if (!buf)
        return NULL;

    if (!encode_toml_table(value, buf, "", 0, 0)) {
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

bool ov_value_toml_write_file(const char *path, const ov_value *value) {

    if (!path || 0 == path[0] || !ov_value_is_object(value))
        return false;

    char *toml = ov_value_toml_encode(value);
    if (!toml)
        return false;

    /* An empty TOML object encodes to "", which ov_file_write_atomic refuses
     * (size < 1). A single newline is a valid empty TOML 1.0 document and
     * preserves atomic replacement semantics. */
    size_t len = strlen(toml);
    const uint8_t *bytes =
        (0 == len) ? (const uint8_t *)"\n" : (const uint8_t *)toml;
    size_t out_len = (0 == len) ? 1 : len;

    ov_file_handle_state state = ov_file_write_atomic(path, bytes, out_len);
    free(toml);
    return OV_FILE_SUCCESS == state;
}
