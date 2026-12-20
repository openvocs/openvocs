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
        @file           ov_value_yaml_internal.h
        @author         Markus Töpfer

        @date           2026-12-09

        Private internal declarations shared between ov_value_yaml_scalar.c
        and ov_value_yaml_decode.c. Not installed publicly.

        ------------------------------------------------------------------------
*/
#ifndef ov_value_yaml_internal_h
#define ov_value_yaml_internal_h

#include "ov_value_internal.h"

#include <errno.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

typedef enum YamlTag {
    TAG_NONE = 0,
    TAG_STR,
    TAG_INT,
    TAG_FLOAT,
    TAG_BOOL,
    TAG_NULL,
    TAG_MAP,
    TAG_SEQ
} YamlTag;

typedef struct YamlProps {
    char *anchor;
    YamlTag tag;
} YamlProps;

typedef struct YamlParser {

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
    size_t alias_expansions;
    size_t cloned_bytes;

    ov_dict *anchors; /* char* -> ov_value* */

} YamlParser;

/*----------------------------------------------------------------------------*/

static inline bool has_preceding_ws(const YamlParser *p) {
    if (p->pos == 0)
        return true;
    uint8_t prev = p->buf[p->pos - 1];
    return prev == ' ' || prev == '\t' || prev == '\n' || prev == '\r';
}

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 4)))
#endif
static inline void yaml_error(YamlParser *p, ov_value_error_code code, const char *fmt,
                       ...) {

    if (!p || p->failed)
        return;

    p->failed = true;
    if (!p->err)
        return;

    p->err->code = code;
    p->err->offset = p->pos;
    p->err->line = p->line;
    p->err->column = p->col + 1;

    va_list ap;
    va_start(ap, fmt);
    vsnprintf(p->err->message, sizeof(p->err->message), fmt, ap);
    va_end(ap);
}

static inline bool at_end(const YamlParser *p) { return p->pos >= p->len; }
static inline uint8_t peek(const YamlParser *p) {
    return (p->pos < p->len) ? p->buf[p->pos] : 0;
}
static inline uint8_t peek_at(const YamlParser *p, size_t off) {
    return (p->pos + off < p->len) ? p->buf[p->pos + off] : 0;
}
static inline bool is_break(uint8_t c) { return c == '\n' || c == '\r'; }
static inline bool is_blank(uint8_t c) { return c == ' ' || c == '\t'; }
static inline bool is_flow_ind(uint8_t c) {
    return c == ',' || c == '[' || c == ']' || c == '{' || c == '}';
}
static inline bool is_ws_or_eof(const YamlParser *p, size_t off) {
    if (p->pos + off >= p->len)
        return true;
    uint8_t c = p->buf[p->pos + off];
    return is_blank(c) || is_break(c);
}

static inline void advance(YamlParser *p) {
    if (p->pos >= p->len)
        return;
    uint8_t c = p->buf[p->pos++];
    if (c == '\r') {
        if (p->pos < p->len && p->buf[p->pos] == '\n')
            p->pos++;
        p->line++;
        p->col = 0;
    } else if (c == '\n') {
        p->line++;
        p->col = 0;
    } else {
        p->col++;
    }
}

static inline void advance_n(YamlParser *p, size_t n) {
    for (size_t i = 0; i < n && p->pos < p->len; i++)
        advance(p);
}

static inline void skip_blanks(YamlParser *p) {
    while (!at_end(p) && is_blank(peek(p)))
        advance(p);
}

static inline void skip_to_eol(YamlParser *p) {
    while (!at_end(p) && !is_break(peek(p)))
        advance(p);
}

static inline bool is_doc_marker_at(const YamlParser *p, size_t pos, size_t col,
                             const char *m) {
    if (col != 0 || pos + 3 > p->len)
        return false;
    if (0 != memcmp(p->buf + pos, m, 3))
        return false;
    if (pos + 3 == p->len)
        return true;
    uint8_t next = p->buf[pos + 3];
    return is_blank(next) || is_break(next);
}

static inline bool is_doc_start_at(const YamlParser *p, size_t pos, size_t col) {
    return is_doc_marker_at(p, pos, col, "---");
}

static inline bool is_doc_end_at(const YamlParser *p, size_t pos, size_t col) {
    return is_doc_marker_at(p, pos, col, "...");
}

static inline bool at_doc_boundary(const YamlParser *p) {
    return is_doc_start_at(p, p->pos, p->col) ||
           is_doc_end_at(p, p->pos, p->col);
}


static inline bool count_node(YamlParser *p) {
    if (p->node_count >= p->cfg.limits.max_nodes) {
        yaml_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                   "Maximum YAML node count (%zu) exceeded",
                   p->cfg.limits.max_nodes);
        return false;
    }
    p->node_count++;
    return true;
}

static inline bool enter_depth(YamlParser *p) {
    if (p->depth >= p->cfg.limits.max_depth) {
        yaml_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                   "Maximum YAML nesting depth (%zu) exceeded",
                   p->cfg.limits.max_depth);
        return false;
    }
    p->depth++;
    return true;
}

static inline void leave_depth(YamlParser *p) {
    if (p->depth > 0)
        p->depth--;
}

static inline bool buf_byte(ov_buffer *b, uint8_t c, YamlParser *p) {
    if (b->length + 1 > p->cfg.limits.max_string_length) {
        yaml_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                   "Maximum YAML scalar length (%zu) exceeded",
                   p->cfg.limits.max_string_length);
        return false;
    }
    if (!ov_buffer_push(b, &c, 1)) {
        yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return false;
    }
    return true;
}

static inline bool buf_bytes(ov_buffer *b, const void *d, size_t n, YamlParser *p) {
    if (0 == n)
        return true;
    if (n > p->cfg.limits.max_string_length ||
        b->length > p->cfg.limits.max_string_length - n) {
        yaml_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                   "Maximum YAML scalar length (%zu) exceeded",
                   p->cfg.limits.max_string_length);
        return false;
    }
    if (!ov_buffer_push(b, (void *)d, n)) {
        yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return false;
    }
    return true;
}

static inline char *buf_cstr(const ov_buffer *b, YamlParser *p) {
    char *s = malloc(b->length + 1u);
    if (!s) {
        yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }
    if (b->length > 0 && b->start)
        memcpy(s, b->start, b->length);
    s[b->length] = '\0';
    return s;
}


/*----------------------------------------------------------------------------*/
/* Internal scalar parser API (ov_value_yaml_scalar.c)                        */
/*----------------------------------------------------------------------------*/

char *ov_value_yaml_i_parse_double_quoted(YamlParser *p, int min_indent,
                                          size_t *out_len);
char *ov_value_yaml_i_parse_single_quoted(YamlParser *p, int min_indent,
                                          size_t *out_len);
char *ov_value_yaml_i_parse_block_scalar(YamlParser *p, int parent_indent,
                                         size_t *out_len);
char *ov_value_yaml_i_parse_plain_scalar(YamlParser *p, int min_indent,
                                         bool in_flow, size_t *out_len);
ov_value *ov_value_yaml_i_resolve_scalar(YamlParser *p, const char *s,
                                         size_t len, bool quoted, YamlTag tag);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_value_yaml_internal_h */
