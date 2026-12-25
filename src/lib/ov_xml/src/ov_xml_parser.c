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
        @file           ov_xml_parser.c
        @author         Markus Töpfer

        @date           2026-12-09

        @ingroup        ov_xml

        @brief          Iterative XML 1.0 SAX & DOM parser implementation.

        ------------------------------------------------------------------------
*/
#include "ov_xml_internal.h"

#include <stdarg.h>
#include <string.h>
#include <strings.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      SCANNER STATE & HELPERS
 *
 *      ------------------------------------------------------------------------
 */

typedef struct Parser {

    const uint8_t *buf;
    size_t len;
    size_t pos;

    size_t line;
    size_t col;

    ov_xml_config cfg;
    ov_xml_sax_callbacks cb;
    void *userdata;
    ov_xml_error *err;
    bool failed;

    /* Iterative element name stack (grows lazily up to cfg.limits.max_depth) */
    char **tag_stack;
    size_t tag_stack_cap;
    size_t depth;

    size_t node_count;
    bool has_root;

    /* The last markup was the start tag of a not yet closed element */
    bool after_start_tag;

    /* One buffer for the content of the node which is parsed, created with
     * the first node which needs it and freed with the parser. A buffer
     * for each node was created and freed: each free zeroes the whole
     * capacity, and with cached buffers each small node got the buffer of
     * the largest node before it. */
    ov_buffer *scratch;

} Parser;

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 4)))
#endif
static void parser_error(Parser *p, ov_xml_error_code code, const char *fmt,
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

/*----------------------------------------------------------------------------*/

/* The scratch buffer without content. Only one user at a time: the content
 * of a node is handed to its callback as a copy before the next node is
 * parsed. */
static ov_buffer *scratch_get(Parser *p) {

    if (!p->scratch)
        p->scratch = ov_buffer_create(64);

    if (!p->scratch) {
        parser_error(p, OV_XML_ERR_MEMORY, "Out of memory");
        return NULL;
    }

    p->scratch->length = 0;
    return p->scratch;
}

/*----------------------------------------------------------------------------*/

/* Hard upper bounds on caller-supplied depth and numeric character reference
 * digit length (including leading zeros). */
#define OV_XML_MAX_DEPTH_LIMIT 100000u
#define OV_XML_MAX_NODES_LIMIT (16u * 1024u * 1024u)
#define OV_XML_MAX_ATTRIBUTES_LIMIT (16u * 1024u)
#define OV_XML_MAX_NAME_LIMIT (64u * 1024u)
#define OV_XML_MAX_TEXT_LIMIT (64u * 1024u * 1024u)
#define OV_XML_MAX_INPUT_LIMIT (128u * 1024u * 1024u)
#define OV_XML_MAX_CHARREF_DIGITS 128u

ov_xml_config ov_xml_i_normalize_config(ov_xml_config cfg) {

    if (0 == cfg.limits.max_depth)
        cfg.limits.max_depth = OV_XML_DEFAULT_MAX_DEPTH;
    else if (cfg.limits.max_depth > OV_XML_MAX_DEPTH_LIMIT)
        cfg.limits.max_depth = OV_XML_MAX_DEPTH_LIMIT;
    if (0 == cfg.limits.max_nodes)
        cfg.limits.max_nodes = OV_XML_DEFAULT_MAX_NODES;
    else if (cfg.limits.max_nodes > OV_XML_MAX_NODES_LIMIT)
        cfg.limits.max_nodes = OV_XML_MAX_NODES_LIMIT;
    if (0 == cfg.limits.max_attributes)
        cfg.limits.max_attributes = OV_XML_DEFAULT_MAX_ATTRIBUTES;
    else if (cfg.limits.max_attributes > OV_XML_MAX_ATTRIBUTES_LIMIT)
        cfg.limits.max_attributes = OV_XML_MAX_ATTRIBUTES_LIMIT;
    if (0 == cfg.limits.max_name_length)
        cfg.limits.max_name_length = OV_XML_DEFAULT_MAX_NAME_LENGTH;
    else if (cfg.limits.max_name_length > OV_XML_MAX_NAME_LIMIT)
        cfg.limits.max_name_length = OV_XML_MAX_NAME_LIMIT;
    if (0 == cfg.limits.max_text_length)
        cfg.limits.max_text_length = OV_XML_DEFAULT_MAX_TEXT_LENGTH;
    else if (cfg.limits.max_text_length > OV_XML_MAX_TEXT_LIMIT)
        cfg.limits.max_text_length = OV_XML_MAX_TEXT_LIMIT;
    if (0 == cfg.limits.max_input_size)
        cfg.limits.max_input_size = OV_XML_DEFAULT_MAX_INPUT_SIZE;
    else if (cfg.limits.max_input_size > OV_XML_MAX_INPUT_LIMIT)
        cfg.limits.max_input_size = OV_XML_MAX_INPUT_LIMIT;

    return cfg;
}

/*----------------------------------------------------------------------------*/

static inline bool is_xml_space(uint8_t c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/*----------------------------------------------------------------------------*/

static inline bool at_end(const Parser *p) { return p->pos >= p->len; }

/*----------------------------------------------------------------------------*/

static inline bool starts_with(const Parser *p, const char *lit, size_t n) {
    return (p->pos + n <= p->len) && (0 == memcmp(p->buf + p->pos, lit, n));
}

/*----------------------------------------------------------------------------*/

static void advance_bytes(Parser *p, size_t count) {

    for (size_t i = 0; i < count && p->pos < p->len; i++) {
        uint8_t c = p->buf[p->pos++];
        if (c == '\n') {
            p->line++;
            p->col = 1;
        } else if (c == '\r') {
            if (p->pos < p->len && p->buf[p->pos] == '\n') {
                p->pos++;
                i++;
            }
            p->line++;
            p->col = 1;
        } else {
            p->col++;
        }
    }
}

/*----------------------------------------------------------------------------*/

static size_t skip_ws(Parser *p) {

    size_t start = p->pos;
    while (!at_end(p) && is_xml_space(p->buf[p->pos])) {
        advance_bytes(p, 1);
    }
    return p->pos - start;
}

/*----------------------------------------------------------------------------*/

static bool count_node(Parser *p) {

    if (p->node_count >= p->cfg.limits.max_nodes) {
        parser_error(p, OV_XML_ERR_LIMIT_EXCEEDED,
                     "Maximum XML node count (%zu) exceeded",
                     p->cfg.limits.max_nodes);
        return false;
    }
    p->node_count++;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool push_char(ov_buffer *out, uint8_t c, Parser *p) {

    if (out->length + 1 > p->cfg.limits.max_text_length) {
        parser_error(p, OV_XML_ERR_LIMIT_EXCEEDED,
                     "Maximum XML text length (%zu) exceeded",
                     p->cfg.limits.max_text_length);
        return false;
    }

    if (!ov_xml_buffer_append(out, &c, 1)) {
        parser_error(p, OV_XML_ERR_MEMORY, "Out of memory growing text buffer");
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool push_bytes(ov_buffer *out, const uint8_t *data, size_t n,
                       Parser *p) {

    if (0 == n)
        return true;

    if (n > p->cfg.limits.max_text_length ||
        out->length > p->cfg.limits.max_text_length - n) {
        parser_error(p, OV_XML_ERR_LIMIT_EXCEEDED,
                     "Maximum XML text length (%zu) exceeded",
                     p->cfg.limits.max_text_length);
        return false;
    }

    if (!ov_xml_buffer_append(out, (void *)data, n)) {
        parser_error(p, OV_XML_ERR_MEMORY, "Out of memory growing text buffer");
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Read next validated UTF-8 codepoint at p->pos without advancing past invalid
 * characters. Returns bytes consumed (>0) or 0 on error (sets parser_error). */
static size_t decode_next_xml_char(Parser *p, uint64_t *out_cp) {

    if (at_end(p)) {
        parser_error(p, OV_XML_ERR_UNEXPECTED_EOF, "Unexpected end of input");
        return 0;
    }

    uint64_t bytes = 0;
    uint64_t cp =
        ov_utf8_decode_code_point(p->buf + p->pos, p->len - p->pos, &bytes);
    if (0 == bytes) {
        parser_error(p, OV_XML_ERR_UTF8, "Invalid UTF-8 byte sequence");
        return 0;
    }

    if (!ov_xml_is_valid_char(cp)) {
        parser_error(p, OV_XML_ERR_INVALID_CHAR,
                     "Illegal XML 1.0 character U+%04" PRIX64, cp);
        return 0;
    }

    *out_cp = cp;
    return (size_t)bytes;
}

/*----------------------------------------------------------------------------*/

static bool parse_name(Parser *p, const char **out_start, size_t *out_len) {

    size_t start = p->pos;
    if (at_end(p)) {
        parser_error(p, OV_XML_ERR_INVALID_NAME, "Expected XML name");
        return false;
    }

    uint64_t bytes = 0;
    uint64_t cp =
        ov_utf8_decode_code_point(p->buf + p->pos, p->len - p->pos, &bytes);
    if (0 == bytes || !ov_xml_is_name_start_char(cp)) {
        parser_error(p, OV_XML_ERR_INVALID_NAME,
                     "Invalid XML name start character");
        return false;
    }

    p->pos += (size_t)bytes;
    p->col++;

    while (!at_end(p)) {
        bytes = 0;
        cp = ov_utf8_decode_code_point(p->buf + p->pos, p->len - p->pos,
                                       &bytes);
        if (0 == bytes) {
            parser_error(p, OV_XML_ERR_UTF8, "Invalid UTF-8 in XML name");
            return false;
        }
        if (!ov_xml_is_name_char(cp))
            break;

        p->pos += (size_t)bytes;
        p->col++;

        if (p->pos - start > p->cfg.limits.max_name_length) {
            parser_error(p, OV_XML_ERR_LIMIT_EXCEEDED,
                         "XML name exceeds max length (%zu)",
                         p->cfg.limits.max_name_length);
            return false;
        }
    }

    size_t name_len = p->pos - start;
    if (name_len > p->cfg.limits.max_name_length) {
        parser_error(p, OV_XML_ERR_LIMIT_EXCEEDED,
                     "XML name exceeds max length (%zu)",
                     p->cfg.limits.max_name_length);
        return false;
    }

    *out_start = (const char *)(p->buf + start);
    *out_len = name_len;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Parse &amp; &lt; &gt; &quot; &apos; &#dec; &#xhex; starting at '&' */
static bool parse_reference(Parser *p, ov_buffer *out) {

    /* Consume '&' */
    advance_bytes(p, 1);

    size_t start = p->pos;

    /* Leading zeros of a character reference (&#0000065; or &#x0041;) are
     * allowed up to OV_XML_MAX_CHARREF_DIGITS total digits so adversarial
     * inputs with huge runs of zeros are rejected cleanly in O(1) time. */
    size_t zeros = 0;
    size_t digits = 0;
    bool leading = true;

    while (!at_end(p) && p->buf[p->pos] != ';') {
        uint8_t c = p->buf[p->pos];
        size_t at = p->pos - start;
        bool numeric = (at > 0) && (p->buf[start] == '#');
        bool prefix = (0 == at) || (numeric && (1 == at) && (c == 'x'));

        if (!prefix) {
            if (numeric)
                digits++;
            if (numeric && leading && (c == '0'))
                zeros++;
            else
                leading = false;
        }

        if (c == '&' || c == '<' || is_xml_space(c) || (at - zeros) > 32 ||
            digits > OV_XML_MAX_CHARREF_DIGITS) {
            parser_error(p, OV_XML_ERR_INVALID_ENTITY,
                         "Unterminated or malformed entity reference");
            return false;
        }
        advance_bytes(p, 1);
    }

    if (at_end(p) || p->buf[p->pos] != ';') {
        parser_error(p, OV_XML_ERR_INVALID_ENTITY,
                     "Unterminated entity reference");
        return false;
    }

    const uint8_t *ref = p->buf + start;
    size_t rlen = p->pos - start;

    /* Consume ';' */
    advance_bytes(p, 1);

    if (0 == rlen) {
        parser_error(p, OV_XML_ERR_INVALID_ENTITY, "Empty entity reference");
        return false;
    }

    if (ref[0] == '#') {
        uint64_t cp = 0;
        size_t i = 1;
        bool hex = false;

        if (rlen > 1 && ref[1] == 'x') {
            hex = true;
            i = 2;
        }

        if (i >= rlen) {
            parser_error(p, OV_XML_ERR_INVALID_ENTITY,
                         "Empty numeric character reference");
            return false;
        }

        for (; i < rlen; i++) {
            uint8_t ch = ref[i];
            uint64_t digit = 0;
            if (hex) {
                if (ch >= '0' && ch <= '9')
                    digit = (uint64_t)(ch - '0');
                else if (ch >= 'a' && ch <= 'f')
                    digit = (uint64_t)(10 + ch - 'a');
                else if (ch >= 'A' && ch <= 'F')
                    digit = (uint64_t)(10 + ch - 'A');
                else {
                    parser_error(p, OV_XML_ERR_INVALID_ENTITY,
                                 "Invalid hex digit in character reference");
                    return false;
                }
                cp = cp * 16 + digit;
            } else {
                if (ch >= '0' && ch <= '9')
                    digit = (uint64_t)(ch - '0');
                else {
                    parser_error(p, OV_XML_ERR_INVALID_ENTITY,
                                 "Invalid decimal digit in character "
                                 "reference");
                    return false;
                }
                cp = cp * 10 + digit;
            }

            if (cp > 0x10FFFF) {
                parser_error(p, OV_XML_ERR_INVALID_CHAR,
                             "Character reference out of Unicode range");
                return false;
            }
        }

        if (!ov_xml_is_valid_char(cp)) {
            parser_error(p, OV_XML_ERR_INVALID_CHAR,
                         "Character reference U+%04" PRIX64
                         " is illegal in XML 1.0",
                         cp);
            return false;
        }

        uint8_t encoded[4] = {0};
        uint8_t *enc_ptr = encoded;
        uint64_t used = 0;
        if (!ov_utf8_encode_code_point(cp, &enc_ptr, sizeof(encoded), &used) ||
            0 == used) {
            parser_error(p, OV_XML_ERR_UTF8,
                         "Failed to encode character reference to UTF-8");
            return false;
        }

        return push_bytes(out, encoded, (size_t)used, p);
    }

    if (3 == rlen && 0 == memcmp(ref, "amp", 3))
        return push_char(out, '&', p);
    if (2 == rlen && 0 == memcmp(ref, "lt", 2))
        return push_char(out, '<', p);
    if (2 == rlen && 0 == memcmp(ref, "gt", 2))
        return push_char(out, '>', p);
    if (4 == rlen && 0 == memcmp(ref, "quot", 4))
        return push_char(out, '"', p);
    if (4 == rlen && 0 == memcmp(ref, "apos", 4))
        return push_char(out, '\'', p);

    parser_error(p, OV_XML_ERR_INVALID_ENTITY,
                 "Unknown or unsupported entity reference '&%.*s;'", (int)rlen,
                 (const char *)ref);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool parse_quoted_value(Parser *p, ov_buffer *out, bool resolve_refs) {

    if (at_end(p) || (p->buf[p->pos] != '"' && p->buf[p->pos] != '\'')) {
        parser_error(p, OV_XML_ERR_SYNTAX, "Expected quoted attribute value");
        return false;
    }

    uint8_t quote = p->buf[p->pos];
    advance_bytes(p, 1);

    while (!at_end(p)) {
        uint8_t c = p->buf[p->pos];

        if (c == quote) {
            advance_bytes(p, 1);
            return true;
        }

        if (c == '<') {
            parser_error(p, OV_XML_ERR_SYNTAX,
                         "Unescaped '<' is forbidden in attribute values");
            return false;
        }

        if (resolve_refs && c == '&') {
            if (!parse_reference(p, out))
                return false;
            continue;
        }

        /* XML 1.0 §3.3.3 Attribute-Value Normalization:
         * raw CR/LF/CRLF/TAB become space (0x20). */
        if (c == '\r') {
            advance_bytes(p, 1);
            if (!push_char(out, ' ', p))
                return false;
            continue;
        }
        if (c == '\n' || c == '\t') {
            advance_bytes(p, 1);
            if (!push_char(out, ' ', p))
                return false;
            continue;
        }

        uint64_t cp = 0;
        size_t n = decode_next_xml_char(p, &cp);
        if (0 == n)
            return false;

        if (!push_bytes(out, p->buf + p->pos, n, p))
            return false;

        p->pos += n;
        p->col++;
    }

    parser_error(p, OV_XML_ERR_UNEXPECTED_EOF, "Unterminated attribute value");
    return false;
}

/*----------------------------------------------------------------------------*/

static bool parse_xml_declaration(Parser *p) {

    /* Consume "<?xml" */
    advance_bytes(p, 5);

    if (0 == skip_ws(p)) {
        parser_error(p, OV_XML_ERR_SYNTAX,
                     "Expected whitespace after '<?xml'");
        return false;
    }

    char *version = NULL;
    char *encoding = NULL;
    int standalone = -1;

    ov_buffer *val = ov_buffer_create(32);
    if (!val) {
        parser_error(p, OV_XML_ERR_MEMORY, "Out of memory");
        return false;
    }

    int stage = 0; /* 0: version, 1: encoding, 2: standalone, 3: done */
    bool ok = false;

    while (!at_end(p)) {
        if (starts_with(p, "?>", 2)) {
            advance_bytes(p, 2);
            ok = true;
            break;
        }

        const char *aname = NULL;
        size_t alen = 0;
        if (!parse_name(p, &aname, &alen))
            goto cleanup;

        skip_ws(p);
        if (at_end(p) || p->buf[p->pos] != '=') {
            parser_error(p, OV_XML_ERR_SYNTAX,
                         "Expected '=' in XML declaration");
            goto cleanup;
        }
        advance_bytes(p, 1);
        skip_ws(p);

        val->length = 0;
        if (!parse_quoted_value(p, val, false))
            goto cleanup;

        char *vstr = calloc(1, val->length + 1);
        if (!vstr) {
            parser_error(p, OV_XML_ERR_MEMORY, "Out of memory");
            goto cleanup;
        }
        if (val->length > 0)
            memcpy(vstr, val->start, val->length);

        if (stage == 0 && alen == 7 && 0 == memcmp(aname, "version", 7)) {
            if (!ov_xml_is_valid_version(vstr)) {
                free(vstr);
                parser_error(p, OV_XML_ERR_SYNTAX,
                             "Invalid XML version number");
                goto cleanup;
            }
            version = vstr;
            stage = 1;
        } else if (stage <= 1 && alen == 8 &&
                   0 == memcmp(aname, "encoding", 8)) {
            if (!ov_xml_is_supported_encoding(vstr)) {
                free(vstr);
                parser_error(p, OV_XML_ERR_SYNTAX,
                             "Unsupported XML encoding (UTF-8/ASCII required)");
                goto cleanup;
            }
            encoding = vstr;
            stage = 2;
        } else if (stage <= 2 && alen == 10 &&
                   0 == memcmp(aname, "standalone", 10)) {
            if (0 == strcmp(vstr, "yes")) {
                standalone = 1;
            } else if (0 == strcmp(vstr, "no")) {
                standalone = 0;
            } else {
                free(vstr);
                parser_error(p, OV_XML_ERR_SYNTAX,
                             "standalone must be 'yes' or 'no'");
                goto cleanup;
            }
            free(vstr);
            stage = 3;
        } else {
            free(vstr);
            parser_error(p, OV_XML_ERR_SYNTAX,
                         "Unexpected attribute or order in XML declaration");
            goto cleanup;
        }

        size_t ws = skip_ws(p);
        if (!starts_with(p, "?>", 2) && 0 == ws) {
            parser_error(p, OV_XML_ERR_SYNTAX,
                         "Expected whitespace between XML declaration "
                         "attributes");
            goto cleanup;
        }
    }

    if (!ok) {
        parser_error(p, OV_XML_ERR_UNEXPECTED_EOF,
                     "Unterminated XML declaration");
        goto cleanup;
    }

    if (!version) {
        parser_error(p, OV_XML_ERR_SYNTAX,
                     "XML declaration missing required 'version' attribute");
        ok = false;
        goto cleanup;
    }

    if (p->cb.on_declaration) {
        if (!p->cb.on_declaration(version, encoding, standalone, p->userdata)) {
            parser_error(p, OV_XML_ERR_ABORTED,
                         "Aborted by declaration callback");
            ok = false;
            goto cleanup;
        }
    }

cleanup:
    ov_buffer_free(val);
    free(version);
    free(encoding);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool parse_comment(Parser *p) {

    /* Consume "<!--" */
    advance_bytes(p, 4);

    ov_buffer *buf = NULL;
    if (p->cfg.options.include_comments && p->cb.on_comment) {
        buf = scratch_get(p);
        if (!buf)
            return false;
    }

    bool ok = false;
    size_t content_len = 0;

    while (!at_end(p)) {
        if (starts_with(p, "-->", 3)) {
            advance_bytes(p, 3);
            ok = true;
            break;
        }

        /* XML 1.0 §2.5: "--" is forbidden inside comments (including "--->") */
        if (starts_with(p, "--", 2)) {
            parser_error(p, OV_XML_ERR_SYNTAX,
                         "'--' is forbidden inside XML comments");
            goto cleanup;
        }

        if (p->buf[p->pos] == '\r') {
            advance_bytes(p, 1);
            content_len++;
            if (content_len > p->cfg.limits.max_text_length) {
                parser_error(p, OV_XML_ERR_LIMIT_EXCEEDED,
                             "Comment exceeds max text length");
                goto cleanup;
            }
            if (buf && !push_char(buf, '\n', p))
                goto cleanup;
            continue;
        }

        uint64_t cp = 0;
        size_t n = decode_next_xml_char(p, &cp);
        if (0 == n)
            goto cleanup;

        content_len += n;
        if (content_len > p->cfg.limits.max_text_length) {
            parser_error(p, OV_XML_ERR_LIMIT_EXCEEDED,
                         "Comment exceeds max text length");
            goto cleanup;
        }

        if (buf && !push_bytes(buf, p->buf + p->pos, n, p))
            goto cleanup;

        if (p->buf[p->pos] == '\n') {
            p->pos++;
            p->line++;
            p->col = 1;
        } else {
            p->pos += n;
            p->col++;
        }
    }

    if (!ok) {
        parser_error(p, OV_XML_ERR_UNEXPECTED_EOF, "Unterminated XML comment");
        goto cleanup;
    }

    if (p->cfg.options.include_comments && p->cb.on_comment && buf) {
        if (!count_node(p)) {
            ok = false;
            goto cleanup;
        }
        const char *text = buf->start ? (const char *)buf->start : "";
        char *nul_copy = calloc(1, buf->length + 1);
        if (!nul_copy) {
            parser_error(p, OV_XML_ERR_MEMORY, "Out of memory");
            ok = false;
            goto cleanup;
        }
        if (buf->length > 0)
            memcpy(nul_copy, text, buf->length);

        bool cb_ok = p->cb.on_comment(nul_copy, buf->length, p->userdata);
        free(nul_copy);
        if (!cb_ok) {
            parser_error(p, OV_XML_ERR_ABORTED, "Aborted by comment callback");
            ok = false;
            goto cleanup;
        }
    }

cleanup:
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool parse_pi(Parser *p) {

    /* Consume "<?" */
    advance_bytes(p, 2);

    const char *target_ptr = NULL;
    size_t target_len = 0;
    if (!parse_name(p, &target_ptr, &target_len))
        return false;

    /* XML 1.0 §2.6: "xml" (any case) is reserved for the XML declaration */
    if (3 == target_len && 0 == strncasecmp(target_ptr, "xml", 3)) {
        parser_error(p, OV_XML_ERR_SYNTAX,
                     "Processing instruction target 'xml' is reserved");
        return false;
    }

    char *target = calloc(1, target_len + 1);
    if (!target) {
        parser_error(p, OV_XML_ERR_MEMORY, "Out of memory");
        return false;
    }
    memcpy(target, target_ptr, target_len);

    bool ok = false;
    ov_buffer *data = NULL;

    size_t ws = skip_ws(p);
    if (!starts_with(p, "?>", 2) && 0 == ws) {
        parser_error(p, OV_XML_ERR_SYNTAX,
                     "Expected whitespace or '?>' after PI target");
        goto cleanup;
    }

    if (p->cfg.options.include_pi && p->cb.on_pi) {
        data = scratch_get(p);
        if (!data)
            goto cleanup;
    }

    size_t content_len = 0;
    while (!at_end(p)) {
        if (starts_with(p, "?>", 2)) {
            advance_bytes(p, 2);
            ok = true;
            break;
        }

        if (p->buf[p->pos] == '\r') {
            advance_bytes(p, 1);
            content_len++;
            if (content_len > p->cfg.limits.max_text_length) {
                parser_error(p, OV_XML_ERR_LIMIT_EXCEEDED,
                             "PI data exceeds max text length");
                goto cleanup;
            }
            if (data && !push_char(data, '\n', p))
                goto cleanup;
            continue;
        }

        uint64_t cp = 0;
        size_t n = decode_next_xml_char(p, &cp);
        if (0 == n)
            goto cleanup;

        content_len += n;
        if (content_len > p->cfg.limits.max_text_length) {
            parser_error(p, OV_XML_ERR_LIMIT_EXCEEDED,
                         "PI data exceeds max text length");
            goto cleanup;
        }

        if (data && !push_bytes(data, p->buf + p->pos, n, p))
            goto cleanup;

        if (p->buf[p->pos] == '\n') {
            p->pos++;
            p->line++;
            p->col = 1;
        } else {
            p->pos += n;
            p->col++;
        }
    }

    if (!ok) {
        parser_error(p, OV_XML_ERR_UNEXPECTED_EOF,
                     "Unterminated processing instruction");
        goto cleanup;
    }

    if (p->cfg.options.include_pi && p->cb.on_pi && data) {
        if (!count_node(p)) {
            ok = false;
            goto cleanup;
        }
        char *nul_data = calloc(1, data->length + 1);
        if (!nul_data) {
            parser_error(p, OV_XML_ERR_MEMORY, "Out of memory");
            ok = false;
            goto cleanup;
        }
        if (data->length > 0)
            memcpy(nul_data, data->start, data->length);

        bool cb_ok = p->cb.on_pi(target, nul_data, p->userdata);
        free(nul_data);
        if (!cb_ok) {
            parser_error(p, OV_XML_ERR_ABORTED, "Aborted by PI callback");
            ok = false;
            goto cleanup;
        }
    }

cleanup:
    free(target);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool parse_cdata(Parser *p) {

    /* Consume "<![CDATA[" */
    advance_bytes(p, 9);

    ov_buffer *buf = scratch_get(p);
    if (!buf)
        return false;

    bool ok = false;

    while (!at_end(p)) {
        if (starts_with(p, "]]>", 3)) {
            advance_bytes(p, 3);
            ok = true;
            break;
        }

        if (p->buf[p->pos] == '\r') {
            advance_bytes(p, 1);
            if (!push_char(buf, '\n', p))
                goto cleanup;
            continue;
        }

        uint64_t cp = 0;
        size_t n = decode_next_xml_char(p, &cp);
        if (0 == n)
            goto cleanup;

        if (!push_bytes(buf, p->buf + p->pos, n, p))
            goto cleanup;

        if (p->buf[p->pos] == '\n') {
            p->pos++;
            p->line++;
            p->col = 1;
        } else {
            p->pos += n;
            p->col++;
        }
    }

    if (!ok) {
        parser_error(p, OV_XML_ERR_UNEXPECTED_EOF,
                     "Unterminated CDATA section");
        goto cleanup;
    }

    if (!count_node(p)) {
        ok = false;
        goto cleanup;
    }

    if (p->cb.on_cdata) {
        char *nul_copy = calloc(1, buf->length + 1);
        if (!nul_copy) {
            parser_error(p, OV_XML_ERR_MEMORY, "Out of memory");
            ok = false;
            goto cleanup;
        }
        if (buf->length > 0)
            memcpy(nul_copy, buf->start, buf->length);

        bool cb_ok = p->cb.on_cdata(nul_copy, buf->length, p->userdata);
        free(nul_copy);
        if (!cb_ok) {
            parser_error(p, OV_XML_ERR_ABORTED, "Aborted by CDATA callback");
            ok = false;
            goto cleanup;
        }
    }

cleanup:
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool parse_text(Parser *p) {

    ov_buffer *buf = scratch_get(p);
    if (!buf)
        return false;

    bool ok = true;
    bool all_ws = true;

    /* Text directly after a start tag that ends at the matching end tag is
     * the whole content of the element, e.g. <a> </a> */
    bool after_start_tag = p->after_start_tag;
    p->after_start_tag = false;

    while (!at_end(p) && p->buf[p->pos] != '<') {
        uint8_t c = p->buf[p->pos];

        /* XML 1.0 §2.4: "]]>" must not appear in character data */
        if (c == ']' && starts_with(p, "]]>", 3)) {
            parser_error(p, OV_XML_ERR_SYNTAX,
                         "']]>' is forbidden inside character data");
            ok = false;
            goto cleanup;
        }

        if (c == '&') {
            if (!parse_reference(p, buf)) {
                ok = false;
                goto cleanup;
            }
            /* Whitespace written as a reference is content, never
             * formatting, so it is always kept */
            all_ws = false;
            continue;
        }

        if (c == '\r') {
            advance_bytes(p, 1);
            if (!push_char(buf, '\n', p)) {
                ok = false;
                goto cleanup;
            }
            continue;
        }

        uint64_t cp = 0;
        size_t n = decode_next_xml_char(p, &cp);
        if (0 == n) {
            ok = false;
            goto cleanup;
        }

        if (n > 1 || !is_xml_space(c))
            all_ws = false;

        if (!push_bytes(buf, p->buf + p->pos, n, p)) {
            ok = false;
            goto cleanup;
        }

        if (c == '\n') {
            p->pos++;
            p->line++;
            p->col = 1;
        } else {
            p->pos += n;
            p->col++;
        }
    }

    bool whole_content = after_start_tag && starts_with(p, "</", 2);

    if (buf->length > 0 &&
        (p->cfg.options.preserve_whitespace || !all_ws || whole_content)) {
        if (!count_node(p)) {
            ok = false;
            goto cleanup;
        }
        if (p->cb.on_text) {
            char *nul_copy = calloc(1, buf->length + 1);
            if (!nul_copy) {
                parser_error(p, OV_XML_ERR_MEMORY, "Out of memory");
                ok = false;
                goto cleanup;
            }
            memcpy(nul_copy, buf->start, buf->length);
            bool cb_ok = p->cb.on_text(nul_copy, buf->length, p->userdata);
            free(nul_copy);
            if (!cb_ok) {
                parser_error(p, OV_XML_ERR_ABORTED, "Aborted by text callback");
                ok = false;
                goto cleanup;
            }
        }
    }

cleanup:
    return ok;
}

/*----------------------------------------------------------------------------*/

typedef struct ParsedAttr {
    char *name;
    char *value;
} ParsedAttr;

static bool parse_start_tag(Parser *p) {

    /* Consume '<' */
    advance_bytes(p, 1);

    if (0 == p->depth) {
        if (p->has_root) {
            parser_error(p, OV_XML_ERR_SYNTAX,
                         "Multiple root elements are not allowed in XML 1.0");
            return false;
        }
        p->has_root = true;
    }

    if (p->depth >= p->cfg.limits.max_depth) {
        parser_error(p, OV_XML_ERR_LIMIT_EXCEEDED,
                     "Maximum XML nesting depth (%zu) exceeded",
                     p->cfg.limits.max_depth);
        return false;
    }

    if (!count_node(p))
        return false;

    const char *name_ptr = NULL;
    size_t name_len = 0;
    if (!parse_name(p, &name_ptr, &name_len))
        return false;

    char *tag_name = calloc(1, name_len + 1);
    if (!tag_name) {
        parser_error(p, OV_XML_ERR_MEMORY, "Out of memory");
        return false;
    }
    memcpy(tag_name, name_ptr, name_len);

    ParsedAttr *raw_attrs = NULL;
    ov_xml_attribute *cb_attrs = NULL;
    size_t attr_count = 0;
    size_t attr_cap = 0;
    ov_dict *seen = NULL;
    ov_buffer *val_buf = NULL;
    bool self_closing = false;
    bool ok = false;

    while (!at_end(p)) {
        size_t ws = skip_ws(p);
        if (at_end(p))
            break;

        if (starts_with(p, "/>", 2)) {
            advance_bytes(p, 2);
            self_closing = true;
            ok = true;
            break;
        }

        if (p->buf[p->pos] == '>') {
            advance_bytes(p, 1);
            ok = true;
            break;
        }

        if (0 == ws) {
            parser_error(p, OV_XML_ERR_SYNTAX,
                         "Expected whitespace before attribute in <%s>",
                         tag_name);
            goto cleanup;
        }

        if (attr_count >= p->cfg.limits.max_attributes) {
            parser_error(p, OV_XML_ERR_LIMIT_EXCEEDED,
                         "Maximum attribute count (%zu) exceeded on <%s>",
                         p->cfg.limits.max_attributes, tag_name);
            goto cleanup;
        }

        /* Attributes cost about as much memory as nodes, so they count
         * against max_nodes as well */
        if (!count_node(p))
            goto cleanup;

        const char *aname_ptr = NULL;
        size_t aname_len = 0;
        if (!parse_name(p, &aname_ptr, &aname_len))
            goto cleanup;

        skip_ws(p);
        if (at_end(p) || p->buf[p->pos] != '=') {
            parser_error(p, OV_XML_ERR_SYNTAX,
                         "Expected '=' after attribute name in <%s>", tag_name);
            goto cleanup;
        }
        advance_bytes(p, 1);
        skip_ws(p);

        val_buf = scratch_get(p);
        if (!val_buf)
            goto cleanup;

        if (!parse_quoted_value(p, val_buf, true))
            goto cleanup;

        char *aname = calloc(1, aname_len + 1);
        char *aval = calloc(1, val_buf->length + 1);
        if (!aname || !aval) {
            free(aname);
            free(aval);
            parser_error(p, OV_XML_ERR_MEMORY, "Out of memory");
            goto cleanup;
        }
        memcpy(aname, aname_ptr, aname_len);
        if (val_buf->length > 0)
            memcpy(aval, val_buf->start, val_buf->length);

        if (!seen) {
            ov_dict_config dcfg = ov_dict_string_key_config(16);
            dcfg.key.data_function.free = NULL;
            dcfg.key.data_function.clear = NULL;
            dcfg.key.data_function.copy = NULL;
            seen = ov_dict_create(dcfg);
            if (!seen) {
                free(aname);
                free(aval);
                parser_error(p, OV_XML_ERR_MEMORY, "Out of memory");
                goto cleanup;
            }
        }

        if (ov_dict_is_set(seen, aname)) {
            parser_error(p, OV_XML_ERR_DUPLICATE_ATTRIBUTE,
                         "Duplicate attribute '%s' on <%s>", aname, tag_name);
            free(aname);
            free(aval);
            goto cleanup;
        }

        if (attr_count == attr_cap) {
            size_t new_cap = (0 == attr_cap) ? 8 : attr_cap * 2;
            if (new_cap > p->cfg.limits.max_attributes)
                new_cap = p->cfg.limits.max_attributes;
            if ((new_cap <= attr_count) ||
                (new_cap > SIZE_MAX / sizeof(ParsedAttr)) ||
                (new_cap > SIZE_MAX / sizeof(ov_xml_attribute))) {
                free(aname);
                free(aval);
                parser_error(p, OV_XML_ERR_MEMORY, "Out of memory");
                goto cleanup;
            }

            ParsedAttr *nr = realloc(raw_attrs, new_cap * sizeof(ParsedAttr));
            ov_xml_attribute *nc =
                realloc(cb_attrs, new_cap * sizeof(ov_xml_attribute));
            if (!nr || !nc) {
                if (nr)
                    raw_attrs = nr;
                if (nc)
                    cb_attrs = nc;
                free(aname);
                free(aval);
                parser_error(p, OV_XML_ERR_MEMORY, "Out of memory");
                goto cleanup;
            }
            raw_attrs = nr;
            cb_attrs = nc;
            attr_cap = new_cap;
        }

        if (!ov_dict_set(seen, aname, (void *)1, NULL)) {
            free(aname);
            free(aval);
            parser_error(p, OV_XML_ERR_MEMORY, "Out of memory");
            goto cleanup;
        }

        raw_attrs[attr_count].name = aname;
        raw_attrs[attr_count].value = aval;
        cb_attrs[attr_count].name = aname;
        cb_attrs[attr_count].value = aval;
        attr_count++;
    }

    if (!ok) {
        parser_error(p, OV_XML_ERR_UNEXPECTED_EOF, "Unterminated start tag <%s",
                     tag_name);
        goto cleanup;
    }

    if (p->cb.on_start_element) {
        if (!p->cb.on_start_element(tag_name, cb_attrs, attr_count,
                                    p->userdata)) {
            parser_error(p, OV_XML_ERR_ABORTED,
                         "Aborted by start_element callback");
            ok = false;
            goto cleanup;
        }
    }

    if (self_closing) {
        if (p->cb.on_end_element) {
            if (!p->cb.on_end_element(tag_name, p->userdata)) {
                parser_error(p, OV_XML_ERR_ABORTED,
                             "Aborted by end_element callback");
                ok = false;
                goto cleanup;
            }
        }
    } else {
        if (p->depth >= p->tag_stack_cap) {
            size_t new_cap = (0 == p->tag_stack_cap) ? 32 : (p->tag_stack_cap * 2);
            if (new_cap > p->cfg.limits.max_depth)
                new_cap = p->cfg.limits.max_depth;
            if ((new_cap <= p->depth) || (new_cap > SIZE_MAX / sizeof(char *))) {
                parser_error(p, OV_XML_ERR_MEMORY, "Out of memory growing stack");
                ok = false;
                goto cleanup;
            }
            char **ns = realloc(p->tag_stack, new_cap * sizeof(char *));
            if (!ns) {
                parser_error(p, OV_XML_ERR_MEMORY, "Out of memory growing stack");
                ok = false;
                goto cleanup;
            }
            p->tag_stack = ns;
            p->tag_stack_cap = new_cap;
        }
        /* Transfer tag_name ownership to tag_stack */
        p->tag_stack[p->depth++] = tag_name;
        tag_name = NULL;
        p->after_start_tag = true;
    }

cleanup:
    if (seen)
        ov_dict_free(seen);
    for (size_t i = 0; i < attr_count; i++) {
        free(raw_attrs[i].name);
        free(raw_attrs[i].value);
    }
    free(raw_attrs);
    free(cb_attrs);
    free(tag_name);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool parse_end_tag(Parser *p) {

    /* Consume "</" */
    advance_bytes(p, 2);

    if (0 == p->depth) {
        parser_error(p, OV_XML_ERR_TAG_MISMATCH,
                     "Unexpected closing tag at document root");
        return false;
    }

    const char *name_ptr = NULL;
    size_t name_len = 0;
    if (!parse_name(p, &name_ptr, &name_len))
        return false;

    skip_ws(p);

    if (at_end(p) || p->buf[p->pos] != '>') {
        parser_error(p, OV_XML_ERR_SYNTAX, "Expected '>' in closing tag");
        return false;
    }
    advance_bytes(p, 1);

    char *expected = p->tag_stack[p->depth - 1];
    if (strlen(expected) != name_len || 0 != memcmp(expected, name_ptr, name_len)) {
        int show_len = (name_len > 128) ? 128 : (int)name_len;
        parser_error(p, OV_XML_ERR_TAG_MISMATCH,
                     "Mismatched closing tag '</%.*s>', expected '</%s>'",
                     show_len, name_ptr, expected);
        return false;
    }

    p->depth--;
    p->tag_stack[p->depth] = NULL;

    bool cb_ok = true;
    if (p->cb.on_end_element) {
        cb_ok = p->cb.on_end_element(expected, p->userdata);
    }
    free(expected);

    if (!cb_ok) {
        parser_error(p, OV_XML_ERR_ABORTED, "Aborted by end_element callback");
        return false;
    }

    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      SAX STREAMING PARSER ENTRY POINT
 *
 *      ------------------------------------------------------------------------
 */

bool ov_xml_sax_parse(const char *buffer, size_t size, ov_xml_config config,
                      ov_xml_sax_callbacks callbacks, void *userdata,
                      ov_xml_error *err) {

    if (err)
        memset(err, 0, sizeof(ov_xml_error));

    if (!buffer || 0 == size) {
        if (err) {
            err->code = OV_XML_ERR_INVALID_ARG;
            err->line = 1;
            err->column = 1;
            snprintf(err->message, sizeof(err->message),
                     "Empty or NULL XML input buffer");
        }
        return false;
    }

    ov_xml_config cfg = ov_xml_i_normalize_config(config);
    if (size > cfg.limits.max_input_size) {
        if (err) {
            err->code = OV_XML_ERR_LIMIT_EXCEEDED;
            err->line = 1;
            err->column = 1;
            snprintf(err->message, sizeof(err->message),
                     "XML input size (%zu) exceeds limit (%zu)", size,
                     cfg.limits.max_input_size);
        }
        return false;
    }

    /* Upfront strict UTF-8 validation using ov_utf8 */
    if (!ov_utf8_validate_sequence((const uint8_t *)buffer, size)) {
        if (err) {
            const uint8_t *last =
                ov_utf8_last_valid((const uint8_t *)buffer, size, false);
            err->code = OV_XML_ERR_UTF8;
            err->offset = last ? (size_t)(last - (const uint8_t *)buffer) : 0;

            // as the parser counts them (all in front of it is valid)
            Parser at = {.buf = (const uint8_t *)buffer,
                         .len = err->offset,
                         .line = 1,
                         .col = 1};
            advance_bytes(&at, at.len);

            err->line = at.line;
            err->column = at.col;
            snprintf(err->message, sizeof(err->message),
                     "Input is not valid UTF-8");
        }
        return false;
    }

    Parser p = {
        .buf = (const uint8_t *)buffer,
        .len = size,
        .pos = 0,
        .line = 1,
        .col = 1,
        .cfg = cfg,
        .cb = callbacks,
        .userdata = userdata,
        .err = err,
        .failed = false,
        .tag_stack = NULL,
        .tag_stack_cap = 0,
        .depth = 0,
        .node_count = 0,
        .has_root = false,
    };

    /* Skip optional UTF-8 BOM (EF BB BF) */
    if (size >= 3 && p.buf[0] == 0xEF && p.buf[1] == 0xBB && p.buf[2] == 0xBF) {
        p.pos = 3;
    }

    /* Optional XML declaration MUST appear at the very start (after BOM) */
    if (starts_with(&p, "<?xml", 5) &&
        (p.pos + 5 == p.len || is_xml_space(p.buf[p.pos + 5]) ||
         p.buf[p.pos + 5] == '?')) {
        if (!parse_xml_declaration(&p))
            goto cleanup;
    }

    /* Main iterative parse loop */
    while (!at_end(&p)) {

        if (0 == p.depth) {
            skip_ws(&p);
            if (at_end(&p))
                break;

            if (p.buf[p.pos] != '<') {
                parser_error(&p, OV_XML_ERR_SYNTAX,
                             "Unexpected character data outside root element");
                goto cleanup;
            }
        }

        if (p.buf[p.pos] != '<') {
            if (!parse_text(&p))
                goto cleanup;
            continue;
        }

        /* Any markup ends the "directly after a start tag" state; a start
         * tag sets it again */
        p.after_start_tag = false;

        if (starts_with(&p, "<!--", 4)) {
            if (!parse_comment(&p))
                goto cleanup;
        } else if (starts_with(&p, "<![CDATA[", 9)) {
            if (0 == p.depth) {
                parser_error(&p, OV_XML_ERR_SYNTAX,
                             "CDATA section not allowed outside root element");
                goto cleanup;
            }
            if (!parse_cdata(&p))
                goto cleanup;
        } else if (starts_with(&p, "<!", 2)) {
            /* Security: reject DOCTYPE / ENTITY / DTD declarations */
            parser_error(&p, OV_XML_ERR_DOCTYPE_FORBIDDEN,
                         "DOCTYPE and DTD declarations are forbidden for "
                         "security (XXE protection)");
            goto cleanup;
        } else if (starts_with(&p, "<?", 2)) {
            if (!parse_pi(&p))
                goto cleanup;
        } else if (starts_with(&p, "</", 2)) {
            if (!parse_end_tag(&p))
                goto cleanup;
        } else {
            if (!parse_start_tag(&p))
                goto cleanup;
        }
    }

    if (p.depth > 0) {
        parser_error(&p, OV_XML_ERR_UNEXPECTED_EOF,
                     "Unclosed element <%s> at end of document",
                     p.tag_stack[p.depth - 1]);
        goto cleanup;
    }

    if (!p.has_root) {
        parser_error(&p, OV_XML_ERR_SYNTAX,
                     "XML document contains no root element");
        goto cleanup;
    }

cleanup:
    for (size_t i = 0; i < p.depth; i++) {
        free(p.tag_stack[i]);
    }
    free(p.tag_stack);
    ov_buffer_free(p.scratch);

    return !p.failed;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      DOM BUILDER (ON TOP OF SAX)
 *
 *      ------------------------------------------------------------------------
 */

typedef struct DomBuilder {
    ov_xml_node *doc;
    ov_xml_node *current;

    /* Why a callback refused: OV_XML_ERR_MEMORY, or OV_XML_ERR_ABORTED if
     * the tree refused what the parser had accepted. */
    ov_xml_error_code reason;
    const char *what;
} DomBuilder;

/* A callback of the builder fails. Every failure was reported as "out of
 * memory", also a node the tree refused, which no memory would have cured.
 *
 * @param memory an allocation failed, see dom_out_of_memory(). */
static bool dom_fail(DomBuilder *b, bool memory, const char *what) {

    b->reason = memory ? OV_XML_ERR_MEMORY : OV_XML_ERR_ABORTED;
    b->what = what;
    return false;
}

/* Asked where the allocation failed: errno was read here, after the
 * constructor had returned. Whatever it called after the allocation could
 * have changed it, and an ENOMEM left from before a refusal made "out of
 * memory" of it. Reset before each call which is asked about. */
static bool dom_out_of_memory(void) { return ov_xml_i_alloc_failed(); }

/* The reason of the builder for a parse which was aborted */
static void dom_report(const DomBuilder *b, ov_xml_error *err) {

    if ((0 == err) || (OV_XML_ERR_ABORTED != err->code))
        return;

    if (OV_XML_ERR_MEMORY == b->reason) {
        err->code = OV_XML_ERR_MEMORY;
        snprintf(err->message, sizeof(err->message),
                 "Out of memory building XML document (%s)",
                 b->what ? b->what : "node");
    } else {
        // stays OV_XML_ERR_ABORTED: the document is not malformed
        snprintf(err->message, sizeof(err->message),
                 "XML document tree refused %s the parser accepted",
                 b->what ? b->what : "a node");
    }
}

static bool dom_on_declaration(const char *version, const char *encoding,
                               int standalone, void *userdata) {

    DomBuilder *b = (DomBuilder *)userdata;
    ov_xml_i_alloc_failed_reset();
    if (!ov_xml_document_set_declaration(b->doc, version, encoding,
                                         standalone))
        return dom_fail(b, dom_out_of_memory(), "the XML declaration");
    return true;
}

static bool dom_on_start_element(const char *name,
                                 const ov_xml_attribute *attrs,
                                 size_t attr_count, void *userdata) {

    DomBuilder *b = (DomBuilder *)userdata;
    ov_xml_i_alloc_failed_reset();
    ov_xml_node *elem = ov_xml_element_create(name);
    if (!elem)
        return dom_fail(b, dom_out_of_memory(), "an element");

    for (size_t i = 0; i < attr_count; i++) {
        ov_xml_i_alloc_failed_reset();
        if (!ov_xml_element_set_attribute_raw(
                elem, attrs[i].name, strlen(attrs[i].name), attrs[i].value,
                strlen(attrs[i].value))) {
            bool memory = dom_out_of_memory();
            ov_xml_node_free(elem);
            return dom_fail(b, memory, "an attribute");
        }
    }

    // nothing is allocated to append a node
    if (!ov_xml_node_append_child(b->current, elem)) {
        ov_xml_node_free(elem);
        return dom_fail(b, false, "an element");
    }

    b->current = elem;
    return true;
}

static bool dom_on_end_element(const char *name, void *userdata) {

    UNUSED(name);
    DomBuilder *b = (DomBuilder *)userdata;
    if (!b->current || !b->current->parent)
        return dom_fail(b, false, "an end tag");

    b->current = b->current->parent;
    return true;
}

/* Takes over node (0 if it could not be created: whether for lack of memory
 * is known by then, see dom_out_of_memory()) */
static bool dom_append(DomBuilder *b, ov_xml_node *node, const char *what) {

    if (!node)
        return dom_fail(b, dom_out_of_memory(), what);

    if (!ov_xml_node_append_child(b->current, node)) {
        ov_xml_node_free(node);
        return dom_fail(b, false, what);
    }
    return true;
}

static bool dom_on_text(const char *text, size_t length, void *userdata) {

    UNUSED(length);
    ov_xml_i_alloc_failed_reset();
    return dom_append(userdata, ov_xml_text_create(text), "text");
}

static bool dom_on_cdata(const char *text, size_t length, void *userdata) {

    UNUSED(length);
    ov_xml_i_alloc_failed_reset();
    return dom_append(userdata, ov_xml_cdata_create(text), "a CDATA section");
}

static bool dom_on_comment(const char *text, size_t length, void *userdata) {

    UNUSED(length);
    ov_xml_i_alloc_failed_reset();
    return dom_append(userdata, ov_xml_comment_create(text), "a comment");
}

static bool dom_on_pi(const char *target, const char *data, void *userdata) {

    ov_xml_i_alloc_failed_reset();
    return dom_append(userdata, ov_xml_pi_create(target, data),
                      "a processing instruction");
}

/*----------------------------------------------------------------------------*/

ov_xml_node *ov_xml_parse(const char *buffer, size_t size,
                          ov_xml_config config, ov_xml_error *err) {

    ov_xml_node *doc = ov_xml_document_create();
    if (!doc) {
        if (err) {
            memset(err, 0, sizeof(ov_xml_error));
            err->code = OV_XML_ERR_MEMORY;
            snprintf(err->message, sizeof(err->message),
                     "Out of memory creating XML document");
        }
        return NULL;
    }

    DomBuilder builder = {.doc = doc, .current = doc};

    ov_xml_sax_callbacks cb = {
        .on_declaration = dom_on_declaration,
        .on_start_element = dom_on_start_element,
        .on_end_element = dom_on_end_element,
        .on_text = dom_on_text,
        .on_cdata = dom_on_cdata,
        .on_comment = dom_on_comment,
        .on_pi = dom_on_pi,
    };

    if (!ov_xml_sax_parse(buffer, size, config, cb, &builder, err)) {

        /* A callback of the builder failed: no error of the document.
         * The builder knows whether memory was short. */
        dom_report(&builder, err);

        return ov_xml_node_free(doc);
    }

    return doc;
}

/*----------------------------------------------------------------------------*/

ov_xml_node *ov_xml_decode(const char *string) {

    if (!string)
        return NULL;

    return ov_xml_parse(string, strlen(string), ov_xml_config_default(), NULL);
}
