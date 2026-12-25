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
        @file           ov_xml_serializer.c
        @author         Markus Töpfer

        @date           2026-12-09

        @ingroup        ov_xml

        @brief          Iterative XML 1.0 serializer and file I/O using
                        ov_buffer and ov_file.

        ------------------------------------------------------------------------
*/
#include "ov_xml_internal.h"

#include <ov_base/ov_file.h>
#include <string.h>
#include <strings.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      ESCAPING & BUFFER HELPERS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_XML_MAX_SERIALIZE_BYTES (64u * 1024u * 1024u)

static bool serializer_append(ov_buffer *buf, const void *data, size_t len) {

    if (!buf || (len > OV_XML_MAX_SERIALIZE_BYTES) ||
        (buf->length > OV_XML_MAX_SERIALIZE_BYTES - len))
        return false;

    return ov_xml_buffer_append(buf, data, len);
}

/*----------------------------------------------------------------------------*/

static bool append_str(ov_buffer *buf, const char *s) {

    if (!s)
        return true;
    size_t len = strlen(s);
    if (0 == len)
        return true;
    return serializer_append(buf, (void *)s, len);
}

/*----------------------------------------------------------------------------*/

static bool append_char(ov_buffer *buf, char c) {

    return serializer_append(buf, &c, 1);
}

/*----------------------------------------------------------------------------*/

static bool append_indent(ov_buffer *buf, size_t depth, size_t spaces) {

    if (0 == depth || 0 == spaces)
        return true;

    if (!buf || (depth > SIZE_MAX / spaces))
        return false;

    size_t total = depth * spaces;
    if ((total > OV_XML_MAX_SERIALIZE_BYTES) ||
        (buf->length > OV_XML_MAX_SERIALIZE_BYTES - total))
        return false;

    static const char pad[] =
        "                                                                ";
    const size_t pad_len = sizeof(pad) - 1;

    while (total > 0) {
        size_t chunk = total < pad_len ? total : pad_len;
        if (!serializer_append(buf, pad, chunk))
            return false;
        total -= chunk;
    }
    return true;
}

/*----------------------------------------------------------------------------*/

static bool append_escaped(ov_buffer *buf, const char *text, bool is_attr) {

    if (!text)
        return true;

    const char *seg = text;
    for (const char *p = text; *p; p++) {
        const char *esc = NULL;

        switch (*p) {
        case '&':
            esc = "&amp;";
            break;
        case '<':
            esc = "&lt;";
            break;
        case '>':
            esc = "&gt;";
            break;
        case '"':
            if (is_attr)
                esc = "&quot;";
            break;
        case '\r':
            esc = "&#xD;";
            break;
        case '\n':
            if (is_attr)
                esc = "&#xA;";
            break;
        case '\t':
            if (is_attr)
                esc = "&#x9;";
            break;
        default:
            break;
        }

        if (esc) {
            if (p > seg &&
                !serializer_append(buf, (void *)seg, (size_t)(p - seg)))
                return false;
            if (!append_str(buf, esc))
                return false;
            seg = p + 1;
        }
    }

    size_t rem = strlen(seg);
    if (rem > 0 && !serializer_append(buf, (void *)seg, rem))
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

static bool has_element_child(const ov_xml_node *elem) {

    const ov_xml_node *cur = elem->first_child;
    while (cur) {
        if (OV_XML_ELEMENT == cur->type || OV_XML_COMMENT == cur->type ||
            OV_XML_PI == cur->type)
            return true;
        cur = ov_node_next((void *)cur);
    }
    return false;
}

/*----------------------------------------------------------------------------*/

static bool has_text_or_cdata_child(const ov_xml_node *elem) {

    const ov_xml_node *cur = elem->first_child;
    while (cur) {
        if (OV_XML_TEXT == cur->type || OV_XML_CDATA == cur->type)
            return true;
        cur = ov_node_next((void *)cur);
    }
    return false;
}

/*----------------------------------------------------------------------------*/

typedef struct SerFrame {
    const ov_xml_node *node;
    bool closing;
    size_t depth;
    bool pretty_self;
    bool pretty_children;
} SerFrame;

static bool stack_push(SerFrame **stack, size_t *len, size_t *cap,
                       SerFrame frame) {

    if (*len == *cap) {
        if (*cap > SIZE_MAX / (2 * sizeof(SerFrame)))
            return false;
        size_t new_cap = (*cap == 0) ? 32 : (*cap * 2);
        SerFrame *ns = realloc(*stack, new_cap * sizeof(SerFrame));
        if (!ns)
            return false;
        *stack = ns;
        *cap = new_cap;
    }

    (*stack)[(*len)++] = frame;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Pretty: a node of the document (depth 0) behind another one starts a
 * line of its own. The root ends without a line end, a comment or
 * instruction behind it followed '</root>' on its line. */
static bool start_line(ov_buffer *out) {

    if ((0 == out->length) || ('\n' == out->start[out->length - 1]))
        return true;

    return append_char(out, '\n');
}

/*----------------------------------------------------------------------------*/

static bool serialize_node(const ov_xml_node *root, ov_buffer *out,
                           bool pretty, size_t indent_spaces) {

    SerFrame *stack = NULL;
    size_t stack_len = 0;
    size_t stack_cap = 0;
    bool ok = false;

    if (!stack_push(&stack, &stack_len, &stack_cap,
                    (SerFrame){.node = root,
                               .closing = false,
                               .depth = 0,
                               .pretty_self = pretty,
                               .pretty_children = pretty}))
        goto cleanup;

    while (stack_len > 0) {
        SerFrame f = stack[--stack_len];
        const ov_xml_node *n = f.node;

        if (f.closing) {
            if (OV_XML_ELEMENT == n->type) {
                if (f.pretty_children) {
                    if (!append_indent(out, f.depth, indent_spaces))
                        goto cleanup;
                }
                if (!append_str(out, "</") || !append_str(out, n->name) ||
                    !append_char(out, '>'))
                    goto cleanup;
                if (f.pretty_self && f.depth > 0) {
                    if (!append_char(out, '\n'))
                        goto cleanup;
                }
            }
            continue;
        }

        switch (n->type) {

        case OV_XML_DOCUMENT: {
            if (n->doc.has_declaration) {
                if (!append_str(out, "<?xml version=\"") ||
                    !append_str(out, n->doc.version ? n->doc.version : "1.0") ||
                    !append_char(out, '"'))
                    goto cleanup;

                /* What is written is UTF-8, declared as ASCII (or with a
                 * name nobody else knows) it was no valid document with
                 * other characters in it */

                const char *encoding = n->doc.encoding;
                if (encoding && (0 != strcasecmp(encoding, "UTF-8")))
                    encoding = "UTF-8";

                if (encoding) {
                    if (!append_str(out, " encoding=\"") ||
                        !append_str(out, encoding) ||
                        !append_char(out, '"'))
                        goto cleanup;
                }

                if (n->doc.standalone >= 0) {
                    if (!append_str(out, " standalone=\"") ||
                        !append_str(out, n->doc.standalone ? "yes" : "no") ||
                        !append_char(out, '"'))
                        goto cleanup;
                }

                if (!append_str(out, "?>"))
                    goto cleanup;
                if (pretty && !append_char(out, '\n'))
                    goto cleanup;
            }

            /* Push children in reverse so first_child is emitted first */
            for (const ov_xml_node *c = n->last_child; c;
                 c = ov_node_prev((void *)c)) {
                if (!stack_push(&stack, &stack_len, &stack_cap,
                                (SerFrame){.node = c,
                                           .closing = false,
                                           .depth = 0,
                                           .pretty_self = pretty,
                                           .pretty_children = pretty}))
                    goto cleanup;
            }
            break;
        }

        case OV_XML_ELEMENT: {
            if (f.pretty_self && f.depth > 0) {
                if (!append_indent(out, f.depth, indent_spaces))
                    goto cleanup;
            } else if (f.pretty_self && !start_line(out)) {
                goto cleanup;
            }

            if (!append_char(out, '<') || !append_str(out, n->name))
                goto cleanup;

            XmlAttrEntry *attr = n->attr_head;
            while (attr) {
                if (!append_char(out, ' ') || !append_str(out, attr->name) ||
                    !append_str(out, "=\"") ||
                    !append_escaped(out, attr->value, true) ||
                    !append_char(out, '"'))
                    goto cleanup;
                attr = ov_node_next(attr);
            }

            if (!n->first_child) {
                if (!append_str(out, "/>"))
                    goto cleanup;
                if (f.pretty_self && f.depth > 0 && !append_char(out, '\n'))
                    goto cleanup;
                break;
            }

            if (!append_char(out, '>'))
                goto cleanup;

            /* Children are indented unless there is text or CDATA next to
             * them, or next to an element above: whatever is written in there
             * is part of that text ("text<b><i/></b>"). f.pretty_self is the
             * state of the parent. */
            bool child_pretty = f.pretty_self && has_element_child(n) &&
                                !has_text_or_cdata_child(n);

            if (child_pretty && !append_char(out, '\n'))
                goto cleanup;

            /* Push closing tag frame first (executed after all children) */
            if (!stack_push(&stack, &stack_len, &stack_cap,
                            (SerFrame){.node = n,
                                       .closing = true,
                                       .depth = f.depth,
                                       .pretty_self = f.pretty_self,
                                       .pretty_children = child_pretty}))
                goto cleanup;

            /* Push children in reverse order */
            for (const ov_xml_node *c = n->last_child; c;
                 c = ov_node_prev((void *)c)) {
                if (!stack_push(&stack, &stack_len, &stack_cap,
                                (SerFrame){.node = c,
                                           .closing = false,
                                           .depth = f.depth + 1,
                                           .pretty_self = child_pretty,
                                           .pretty_children = child_pretty}))
                    goto cleanup;
            }
            break;
        }

        case OV_XML_TEXT: {
            if (!append_escaped(out, n->value, false))
                goto cleanup;
            break;
        }

        case OV_XML_CDATA: {
            if (!append_str(out, "<![CDATA[") || !append_str(out, n->value) ||
                !append_str(out, "]]>"))
                goto cleanup;
            break;
        }

        case OV_XML_COMMENT: {
            if (f.pretty_self && f.depth > 0) {
                if (!append_indent(out, f.depth, indent_spaces))
                    goto cleanup;
            } else if (f.pretty_self && !start_line(out)) {
                goto cleanup;
            }
            if (!append_str(out, "<!--") || !append_str(out, n->value) ||
                !append_str(out, "-->"))
                goto cleanup;
            if (f.pretty_self && !append_char(out, '\n'))
                goto cleanup;
            break;
        }

        case OV_XML_PI: {
            if (f.pretty_self && f.depth > 0) {
                if (!append_indent(out, f.depth, indent_spaces))
                    goto cleanup;
            } else if (f.pretty_self && !start_line(out)) {
                goto cleanup;
            }
            if (!append_str(out, "<?") || !append_str(out, n->name))
                goto cleanup;
            if (n->value && n->value[0] != '\0') {
                if (!append_char(out, ' ') || !append_str(out, n->value))
                    goto cleanup;
            }
            if (!append_str(out, "?>"))
                goto cleanup;
            if (f.pretty_self && !append_char(out, '\n'))
                goto cleanup;
            break;
        }

        default:
            goto cleanup;
        }
    }

    ok = true;

cleanup:
    free(stack);
    return ok;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      PUBLIC SERIALIZATION & FILE I/O API
 *
 *      ------------------------------------------------------------------------
 */

char *ov_xml_encode(const ov_xml_node *node) {

    if (!ov_xml_node_cast(node))
        return NULL;

    ov_buffer *buf = ov_buffer_create(256);
    if (!buf)
        return NULL;

    if (!serialize_node(node, buf, false, 0)) {
        ov_buffer_free(buf);
        return NULL;
    }

    char *out = calloc(1, buf->length + 1);
    if (out && buf->length > 0)
        memcpy(out, buf->start, buf->length);

    ov_buffer_free(buf);
    return out;
}

/*----------------------------------------------------------------------------*/

char *ov_xml_encode_pretty(const ov_xml_node *node, size_t indent_spaces) {

    if (!ov_xml_node_cast(node))
        return NULL;

    if (0 == indent_spaces)
        indent_spaces = 2;

    ov_buffer *buf = ov_buffer_create(256);
    if (!buf)
        return NULL;

    if (!serialize_node(node, buf, true, indent_spaces)) {
        ov_buffer_free(buf);
        return NULL;
    }

    char *out = calloc(1, buf->length + 1);
    if (out && buf->length > 0)
        memcpy(out, buf->start, buf->length);

    ov_buffer_free(buf);
    return out;
}

/*----------------------------------------------------------------------------*/

ov_xml_node *ov_xml_read_file(const char *path, ov_xml_config config,
                              ov_xml_error *err) {

    if (err)
        memset(err, 0, sizeof(ov_xml_error));

    if (!path || 0 == path[0]) {
        if (err) {
            err->code = OV_XML_ERR_INVALID_ARG;
            snprintf(err->message, sizeof(err->message), "Invalid file path");
        }
        return NULL;
    }

    // the limit of the parser, before the file is read in whole
    size_t max_bytes = ov_xml_i_normalize_config(config).limits.max_input_size;
    uint8_t *raw = NULL;
    size_t raw_size = 0;

    ov_file_handle_state state =
        ov_file_read_max(path, &raw, &raw_size, max_bytes);
    if (OV_FILE_SUCCESS != state || !raw) {
        free(raw);
        if (err) {
            err->code = OV_XML_ERR_IO;
            snprintf(err->message, sizeof(err->message),
                     "Failed to read XML file '%s'", path);
        }
        return NULL;
    }

    /* The parser refuses an empty buffer as a wrong argument: an empty
     * file is a document without root, as one of whitespace only is */
    if (0 == raw_size) {
        free(raw);
        if (err) {
            err->code = OV_XML_ERR_SYNTAX;
            err->line = 1;
            err->column = 1;
            snprintf(err->message, sizeof(err->message),
                     "XML document contains no root element");
        }
        return NULL;
    }

    ov_xml_node *doc = ov_xml_parse((const char *)raw, raw_size, config, err);
    free(raw);
    return doc;
}

/*----------------------------------------------------------------------------*/

bool ov_xml_write_file(const char *path, const ov_xml_node *node, bool pretty) {

    if (!path || 0 == path[0] || !ov_xml_node_cast(node))
        return false;

    char *xml = pretty ? ov_xml_encode_pretty(node, 2) : ov_xml_encode(node);
    if (!xml)
        return false;

    /* A reader, or a crash, sees the former document or the new one, never
     * a part of it - unless ov_file_write_atomic falls back to writing in
     * place (see ov_file.h) */
    ov_file_handle_state state =
        ov_file_write_atomic(path, (const uint8_t *)xml, strlen(xml));
    free(xml);

    return OV_FILE_SUCCESS == state;
}

/*----------------------------------------------------------------------------*/

bool ov_xml_dump(FILE *stream, const ov_xml_node *node) {

    if (!stream || !ov_xml_node_cast(node))
        return false;

    char *xml = ov_xml_encode_pretty(node, 2);
    if (!xml)
        return false;

    int res = fprintf(stream, "%s\n", xml);
    free(xml);
    return res >= 0;
}
