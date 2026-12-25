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
        @file           ov_xml_node.c
        @author         Markus Töpfer

        @date           2026-12-09

        @ingroup        ov_xml

        @brief          DOM tree node, attribute, navigation, and query
                        implementation for ov_xml.

        ------------------------------------------------------------------------
*/
#include "ov_xml_internal.h"

#include <string.h>
#include <strings.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      CONFIG
 *
 *      ------------------------------------------------------------------------
 */

ov_xml_config ov_xml_config_default(void) {

    ov_xml_config cfg = {
        .limits =
            {
                .max_depth = OV_XML_DEFAULT_MAX_DEPTH,
                .max_nodes = OV_XML_DEFAULT_MAX_NODES,
                .max_attributes = OV_XML_DEFAULT_MAX_ATTRIBUTES,
                .max_name_length = OV_XML_DEFAULT_MAX_NAME_LENGTH,
                .max_text_length = OV_XML_DEFAULT_MAX_TEXT_LENGTH,
                .max_input_size = OV_XML_DEFAULT_MAX_INPUT_SIZE,
            },
        .options =
            {
                .preserve_whitespace = true,
                .include_comments = false,
                .include_pi = false,
            },
    };
    return cfg;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      XML 1.0 CHARACTER CLASSIFICATION (5th Edition)
 *
 *      ------------------------------------------------------------------------
 */

bool ov_xml_is_valid_char(uint64_t cp) {

    /* XML 1.0 §2.2:
     * Char ::= #x9 | #xA | #xD | [#x20-#xD7FF] | [#xE000-#xFFFD]
     *        | [#x10000-#x10FFFF]
     */
    if (cp == 0x09 || cp == 0x0A || cp == 0x0D)
        return true;

    if (cp >= 0x20 && cp <= 0xD7FF)
        return true;

    if (cp >= 0xE000 && cp <= 0xFFFD)
        return true;

    if (cp >= 0x10000 && cp <= 0x10FFFF)
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_xml_is_name_start_char(uint64_t cp) {

    /* XML 1.0 §2.3 NameStartChar */
    if ((cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || cp == ':' ||
        cp == '_')
        return true;

    if (cp < 0x80)
        return false;

    if ((cp >= 0xC0 && cp <= 0xD6) || (cp >= 0xD8 && cp <= 0xF6) ||
        (cp >= 0xF8 && cp <= 0x2FF) || (cp >= 0x370 && cp <= 0x37D) ||
        (cp >= 0x37F && cp <= 0x1FFF) || (cp >= 0x200C && cp <= 0x200D) ||
        (cp >= 0x2070 && cp <= 0x218F) || (cp >= 0x2C00 && cp <= 0x2FEF) ||
        (cp >= 0x3001 && cp <= 0xD7FF) || (cp >= 0xF900 && cp <= 0xFDCF) ||
        (cp >= 0xFDF0 && cp <= 0xFFFD) || (cp >= 0x10000 && cp <= 0xEFFFF))
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_xml_is_name_char(uint64_t cp) {

    if (ov_xml_is_name_start_char(cp))
        return true;

    if (cp == '-' || cp == '.' || (cp >= '0' && cp <= '9'))
        return true;

    if (cp == 0xB7 || (cp >= 0x0300 && cp <= 0x036F) ||
        (cp >= 0x203F && cp <= 0x2040))
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_xml_is_valid_name(const char *name, size_t len) {

    if (!name || 0 == len)
        return false;

    const uint8_t *p = (const uint8_t *)name;
    size_t pos = 0;

    uint64_t bytes = 0;
    uint64_t cp = ov_utf8_decode_code_point(p, len, &bytes);
    if (0 == bytes || !ov_xml_is_name_start_char(cp))
        return false;

    pos += (size_t)bytes;

    while (pos < len) {
        bytes = 0;
        cp = ov_utf8_decode_code_point(p + pos, len - pos, &bytes);
        if (0 == bytes || !ov_xml_is_name_char(cp))
            return false;
        pos += (size_t)bytes;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_xml_is_valid_text(const char *text, size_t len) {

    if (!text && len > 0)
        return false;

    if (0 == len)
        return true;

    const uint8_t *p = (const uint8_t *)text;
    size_t pos = 0;

    while (pos < len) {
        uint64_t bytes = 0;
        uint64_t cp = ov_utf8_decode_code_point(p + pos, len - pos, &bytes);
        if (0 == bytes || !ov_xml_is_valid_char(cp))
            return false;
        pos += (size_t)bytes;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_xml_is_valid_version(const char *version) {

    /* XML 1.0 VersionNum ::= '1.' [0-9]+ */
    if (!version || '1' != version[0] || '.' != version[1] ||
        0 == version[2])
        return false;

    for (size_t i = 2; version[i]; i++) {
        if (version[i] < '0' || version[i] > '9')
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_xml_is_supported_encoding(const char *encoding) {

    if (!encoding || 0 == encoding[0])
        return false;

    return (0 == strcasecmp(encoding, "UTF-8")) ||
           (0 == strcasecmp(encoding, "UTF8")) ||
           (0 == strcasecmp(encoding, "US-ASCII")) ||
           (0 == strcasecmp(encoding, "ASCII"));
}

/*
 *      ------------------------------------------------------------------------
 *
 *      INTERNAL HELPERS
 *
 *      ------------------------------------------------------------------------
 */

/* Whether an allocation failed in here since the last reset, per thread.
 * Whoever gets "no node" or "false" back cannot tell a refusal from a
 * lack of memory otherwise: the parser read errno for it after the call
 * had returned, which anything in between may have changed, and which an
 * allocator need not set. */
static _Thread_local bool t_alloc_failed = false;

void ov_xml_i_alloc_failed_reset(void) { t_alloc_failed = false; }

bool ov_xml_i_alloc_failed(void) { return t_alloc_failed; }

static void *xml_calloc(size_t size) {

    void *mem = calloc(1, size);
    if (!mem)
        t_alloc_failed = true;
    return mem;
}

/*----------------------------------------------------------------------------*/

static char *xml_strndup(const char *src, size_t len) {

    char *out = xml_calloc(len + 1);
    if (!out)
        return NULL;

    if (len > 0 && src)
        memcpy(out, src, len);

    out[len] = '\0';
    return out;
}

/*----------------------------------------------------------------------------*/

static ov_xml_node *node_alloc(ov_xml_node_type type) {

    ov_xml_node *node = xml_calloc(sizeof(ov_xml_node));
    if (!node)
        return NULL;

    node->sibling.type = OV_XML_MAGIC_BYTE;
    node->type = type;
    node->doc.standalone = -1;
    return node;
}

/*----------------------------------------------------------------------------*/

static void free_attributes(ov_xml_node *elem) {

    if (!elem)
        return;

    if (elem->attr_index) {
        elem->attr_index = ov_dict_free(elem->attr_index);
    }

    XmlAttrEntry *cur = elem->attr_head;
    while (cur) {
        XmlAttrEntry *next = ov_node_next(cur);
        cur->name = ov_data_pointer_free(cur->name);
        cur->value = ov_data_pointer_free(cur->value);
        cur = ov_data_pointer_free(cur);
        cur = next;
    }

    elem->attr_head = NULL;
    elem->attr_tail = NULL;
    elem->attr_count = 0;
}

/*----------------------------------------------------------------------------*/

static void node_free_single(ov_xml_node *node) {

    if (!node)
        return;

    free_attributes(node);

    node->name = ov_data_pointer_free(node->name);
    node->value = ov_data_pointer_free(node->value);
    node->doc.version = ov_data_pointer_free(node->doc.version);
    node->doc.encoding = ov_data_pointer_free(node->doc.encoding);
    node->sibling.type = 0;

    free(node);
}

/*----------------------------------------------------------------------------*/

bool ov_xml_buffer_append(ov_buffer *buf, const void *data, size_t len) {

    if (!buf || (!data && len > 0))
        return false;

    if (0 == len)
        return true;

    if (buf->length > SIZE_MAX - len)
        return false;

    size_t needed = buf->length + len;

    if (buf->capacity < needed) {

        /* Grow geometrically: ov_buffer_push alone grows to the exact
         * length, which makes appending byte by byte quadratic whenever
         * realloc has to move the block. */
        size_t grow = buf->capacity < 64 ? 64 : buf->capacity;
        if (grow < needed - buf->capacity)
            grow = needed - buf->capacity;

        if (buf->capacity > SIZE_MAX - grow)
            return false;

        if (!ov_buffer_extend(buf, grow))
            return false;
    }

    return ov_buffer_push(buf, data, len);
}

/*----------------------------------------------------------------------------*/

/* Elements with few attributes are searched linearly; the hash index costs
 * more memory than it saves time there */
#define IMPL_ATTR_INDEX_THRESHOLD 8

static bool build_attr_index(ov_xml_node *elem) {

    if (elem->attr_index)
        return true;

    ov_dict_config cfg = ov_dict_string_key_config(32);
    /* Keys point to XmlAttrEntry->name, owned by the entry itself */
    cfg.key.data_function.free = NULL;
    cfg.key.data_function.clear = NULL;
    cfg.key.data_function.copy = NULL;

    /* The dictionary fails for lack of memory only */
    ov_dict *index = ov_dict_create(cfg);
    if (!index) {
        t_alloc_failed = true;
        return false;
    }

    for (XmlAttrEntry *e = elem->attr_head; e; e = ov_node_next(e)) {
        if (!ov_dict_set(index, e->name, e, NULL)) {
            ov_dict_free(index);
            t_alloc_failed = true;
            return false;
        }
    }

    elem->attr_index = index;
    return true;
}

/*----------------------------------------------------------------------------*/

static XmlAttrEntry *find_attr(const ov_xml_node *elem, const char *name) {

    if (elem->attr_index)
        return ov_dict_get(elem->attr_index, name);

    for (XmlAttrEntry *e = elem->attr_head; e; e = ov_node_next(e)) {
        if (0 == strcmp(e->name, name))
            return e;
    }

    return NULL;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      NODE LIFECYCLE & TYPE CHECKS
 *
 *      ------------------------------------------------------------------------
 */

ov_xml_node *ov_xml_node_cast(const void *data) {

    if (!data)
        return NULL;

    if (OV_XML_MAGIC_BYTE != ov_magic_u16(data))
        return NULL;

    return (ov_xml_node *)data;
}

/*----------------------------------------------------------------------------*/

static ov_xml_node *node_free(ov_xml_node *self);

/*----------------------------------------------------------------------------*/

ov_xml_node *ov_xml_document_create(void) {

    return node_alloc(OV_XML_DOCUMENT);
}

/*----------------------------------------------------------------------------*/

ov_xml_node *ov_xml_element_create(const char *name) {

    if (!name)
        return NULL;

    size_t len = strlen(name);
    if (!ov_xml_is_valid_name(name, len))
        return NULL;

    ov_xml_node *node = node_alloc(OV_XML_ELEMENT);
    if (!node)
        return NULL;

    node->name = xml_strndup(name, len);
    if (!node->name)
        return node_free(node);

    return node;
}

/*----------------------------------------------------------------------------*/

ov_xml_node *ov_xml_text_create(const char *text) {

    if (!text)
        text = "";

    size_t len = strlen(text);
    if (!ov_xml_is_valid_text(text, len))
        return NULL;

    ov_xml_node *node = node_alloc(OV_XML_TEXT);
    if (!node)
        return NULL;

    node->value = xml_strndup(text, len);
    if (!node->value)
        return node_free(node);

    return node;
}

/*----------------------------------------------------------------------------*/

ov_xml_node *ov_xml_cdata_create(const char *text) {

    if (!text)
        text = "";

    size_t len = strlen(text);
    if (!ov_xml_is_valid_text(text, len))
        return NULL;

    /* XML 1.0 §2.7: CDATA sections cannot contain "]]>" */
    if (strstr(text, "]]>"))
        return NULL;

    ov_xml_node *node = node_alloc(OV_XML_CDATA);
    if (!node)
        return NULL;

    node->value = xml_strndup(text, len);
    if (!node->value)
        return node_free(node);

    return node;
}

/*----------------------------------------------------------------------------*/

ov_xml_node *ov_xml_comment_create(const char *text) {

    if (!text)
        text = "";

    size_t len = strlen(text);
    if (!ov_xml_is_valid_text(text, len))
        return NULL;

    /* XML 1.0 §2.5: Comments cannot contain "--" or end with "-" */
    if (strstr(text, "--") || (len > 0 && text[len - 1] == '-'))
        return NULL;

    ov_xml_node *node = node_alloc(OV_XML_COMMENT);
    if (!node)
        return NULL;

    node->value = xml_strndup(text, len);
    if (!node->value)
        return node_free(node);

    return node;
}

/*----------------------------------------------------------------------------*/

ov_xml_node *ov_xml_pi_create(const char *target, const char *data) {

    if (!target)
        return NULL;

    size_t tlen = strlen(target);
    if (!ov_xml_is_valid_name(target, tlen))
        return NULL;

    /* XML 1.0 §2.6: PI target must not be "xml" in any case */
    if (3 == tlen && 0 == strncasecmp(target, "xml", 3))
        return NULL;

    if (!data)
        data = "";

    size_t dlen = strlen(data);
    if (!ov_xml_is_valid_text(data, dlen))
        return NULL;

    if (strstr(data, "?>"))
        return NULL;

    ov_xml_node *node = node_alloc(OV_XML_PI);
    if (!node)
        return NULL;

    node->name = xml_strndup(target, tlen);
    node->value = xml_strndup(data, dlen);
    if (!node->name || !node->value)
        return node_free(node);

    return node;
}

/*----------------------------------------------------------------------------*/

/* Free a pointer known to be a node, without the magic byte check of
 * ov_xml_node_free: used for the nodes made in this file, whose release
 * clang-analyzer otherwise cannot follow (the magic byte is read by memcpy). */
static ov_xml_node *node_free(ov_xml_node *self) {

    if (!self)
        return NULL;

    /* Detach from parent if attached */
    if (self->parent) {
        ov_xml_node_remove_child(self->parent, self);
    }

    /* Iterative post-order traversal to avoid stack overflow on deep trees */
    ov_xml_node *cur = self;

    while (cur) {
        if (cur->first_child) {
            cur = cur->first_child;
            continue;
        }

        ov_xml_node *parent = cur->parent;
        ov_xml_node *next = (cur == self) ? NULL : ov_node_next(cur);

        if (parent) {
            parent->first_child = next;
            if (!next)
                parent->last_child = NULL;
            if (parent->child_count > 0)
                parent->child_count--;
        }

        node_free_single(cur);

        if (cur == self)
            break;

        cur = next ? next : parent;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_xml_node *ov_xml_node_free(ov_xml_node *self) {

    if (!ov_xml_node_cast(self))
        return NULL;

    return node_free(self);
}

/*----------------------------------------------------------------------------*/

static ov_xml_node *copy_shallow(const ov_xml_node *src) {

    ov_xml_node *dst = node_alloc(src->type);
    if (!dst)
        return NULL;

    if (src->name) {
        dst->name = xml_strndup(src->name, strlen(src->name));
        if (!dst->name)
            return node_free(dst);
    }

    if (src->value) {
        dst->value = xml_strndup(src->value, strlen(src->value));
        if (!dst->value)
            return node_free(dst);
    }

    if (OV_XML_DOCUMENT == src->type && src->doc.has_declaration) {
        if (!ov_xml_document_set_declaration(dst, src->doc.version,
                                             src->doc.encoding,
                                             src->doc.standalone))
            return node_free(dst);
    }

    if (OV_XML_ELEMENT == src->type) {
        XmlAttrEntry *attr = src->attr_head;
        while (attr) {
            if (!ov_xml_element_set_attribute_raw(
                    dst, attr->name, strlen(attr->name), attr->value,
                    strlen(attr->value)))
                return node_free(dst);
            attr = ov_node_next(attr);
        }
    }

    return dst;
}

/*----------------------------------------------------------------------------*/

ov_xml_node *ov_xml_node_copy(const ov_xml_node *self) {

    if (!ov_xml_node_cast(self))
        return NULL;

    ov_xml_node *root_copy = copy_shallow(self);
    if (!root_copy)
        return NULL;

    /* Iterative pre-order tree copy */
    const ov_xml_node *src = self;
    ov_xml_node *dst = root_copy;

    while (src) {
        if (src->first_child) {
            const ov_xml_node *child_src = src->first_child;
            ov_xml_node *child_dst = copy_shallow(child_src);
            if (!child_dst || !ov_xml_node_append_child(dst, child_dst)) {
                node_free(child_dst);
                return node_free(root_copy);
            }
            src = child_src;
            dst = child_dst;
            continue;
        }

        while (src && src != self) {
            const ov_xml_node *sib_src = ov_node_next((void *)src);
            if (sib_src) {
                ov_xml_node *sib_dst = copy_shallow(sib_src);
                if (!sib_dst ||
                    !ov_xml_node_append_child(dst->parent, sib_dst)) {
                    node_free(sib_dst);
                    return node_free(root_copy);
                }
                src = sib_src;
                dst = sib_dst;
                break;
            }
            src = src->parent;
            dst = dst->parent;

            /* The copy mirrors the source, dst reaches root_copy with src
             * reaching self: no parent here cannot happen */
            if (!dst)
                return node_free(root_copy);
        }

        if (src == self)
            break;
    }

    return root_copy;
}

/*----------------------------------------------------------------------------*/

ov_xml_node_type ov_xml_node_get_type(const ov_xml_node *self) {

    if (!ov_xml_node_cast(self))
        return OV_XML_INVALID;
    return self->type;
}

bool ov_xml_node_is_document(const ov_xml_node *self) {
    return OV_XML_DOCUMENT == ov_xml_node_get_type(self);
}

bool ov_xml_node_is_element(const ov_xml_node *self) {
    return OV_XML_ELEMENT == ov_xml_node_get_type(self);
}

bool ov_xml_node_is_text(const ov_xml_node *self) {
    return OV_XML_TEXT == ov_xml_node_get_type(self);
}

bool ov_xml_node_is_cdata(const ov_xml_node *self) {
    return OV_XML_CDATA == ov_xml_node_get_type(self);
}

bool ov_xml_node_is_comment(const ov_xml_node *self) {
    return OV_XML_COMMENT == ov_xml_node_get_type(self);
}

bool ov_xml_node_is_pi(const ov_xml_node *self) {
    return OV_XML_PI == ov_xml_node_get_type(self);
}

/*----------------------------------------------------------------------------*/

const char *ov_xml_node_get_name(const ov_xml_node *self) {

    if (!ov_xml_node_cast(self))
        return NULL;
    return self->name;
}

/*----------------------------------------------------------------------------*/

const char *ov_xml_node_get_value(const ov_xml_node *self) {

    if (!ov_xml_node_cast(self))
        return NULL;
    return self->value;
}

/*----------------------------------------------------------------------------*/

bool ov_xml_node_set_value(ov_xml_node *self, const char *value) {

    if (!ov_xml_node_cast(self))
        return false;

    if (OV_XML_DOCUMENT == self->type || OV_XML_ELEMENT == self->type)
        return false;

    if (!value)
        value = "";

    size_t len = strlen(value);
    if (!ov_xml_is_valid_text(value, len))
        return false;

    if (OV_XML_CDATA == self->type && strstr(value, "]]>"))
        return false;

    if (OV_XML_COMMENT == self->type &&
        (strstr(value, "--") || (len > 0 && value[len - 1] == '-')))
        return false;

    if (OV_XML_PI == self->type && strstr(value, "?>"))
        return false;

    char *dup = xml_strndup(value, len);
    if (!dup)
        return false;

    self->value = ov_data_pointer_free(self->value);
    self->value = dup;
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      DOCUMENT METADATA
 *
 *      ------------------------------------------------------------------------
 */

bool ov_xml_document_set_declaration(ov_xml_node *doc, const char *version,
                                     const char *encoding, int standalone) {

    if (!ov_xml_node_is_document(doc) || !version || 0 == version[0])
        return false;

    if (standalone < -1 || standalone > 1)
        return false;

    /* The serializer writes both values verbatim into the declaration,
     * so they must satisfy the same rules the parser enforces. */
    if (!ov_xml_is_valid_version(version))
        return false;

    if (encoding && 0 != encoding[0] &&
        !ov_xml_is_supported_encoding(encoding))
        return false;

    char *ver_dup = xml_strndup(version, strlen(version));
    if (!ver_dup)
        return false;

    char *enc_dup = NULL;
    if (encoding && 0 != encoding[0]) {
        enc_dup = xml_strndup(encoding, strlen(encoding));
        if (!enc_dup) {
            free(ver_dup);
            return false;
        }
    }

    doc->doc.version = ov_data_pointer_free(doc->doc.version);
    doc->doc.encoding = ov_data_pointer_free(doc->doc.encoding);
    doc->doc.version = ver_dup;
    doc->doc.encoding = enc_dup;
    doc->doc.standalone = standalone;
    doc->doc.has_declaration = true;
    return true;
}

/*----------------------------------------------------------------------------*/

const char *ov_xml_document_get_version(const ov_xml_node *doc) {

    if (!ov_xml_node_is_document(doc))
        return NULL;
    return doc->doc.version;
}

const char *ov_xml_document_get_encoding(const ov_xml_node *doc) {

    if (!ov_xml_node_is_document(doc))
        return NULL;
    return doc->doc.encoding;
}

int ov_xml_document_get_standalone(const ov_xml_node *doc) {

    if (!ov_xml_node_is_document(doc))
        return -1;
    return doc->doc.standalone;
}

ov_xml_node *ov_xml_document_root(const ov_xml_node *doc) {

    if (!ov_xml_node_is_document(doc))
        return NULL;

    ov_xml_node *cur = doc->first_child;
    while (cur) {
        if (OV_XML_ELEMENT == cur->type)
            return cur;
        cur = ov_node_next(cur);
    }

    return NULL;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TREE NAVIGATION & MANIPULATION
 *
 *      ------------------------------------------------------------------------
 */

bool ov_xml_node_append_child(ov_xml_node *parent, ov_xml_node *child) {

    if (!ov_xml_node_cast(parent) || !ov_xml_node_cast(child))
        return false;

    if (OV_XML_DOCUMENT != parent->type && OV_XML_ELEMENT != parent->type)
        return false;

    if (OV_XML_DOCUMENT == child->type || child->parent != NULL ||
        child == parent)
        return false;

    /* Prevent cycles (parent cannot be a descendant of child) */
    for (ov_xml_node *p = parent->parent; p; p = p->parent) {
        if (p == child)
            return false;
    }

    /* XML 1.0 §2.1: outside the root element only comments and processing
     * instructions (Misc) are allowed - no character data or CDATA */
    if (OV_XML_DOCUMENT == parent->type && OV_XML_ELEMENT != child->type &&
        OV_XML_COMMENT != child->type && OV_XML_PI != child->type)
        return false;

    /* A DOCUMENT may only contain at most one root ELEMENT */
    if (OV_XML_DOCUMENT == parent->type && OV_XML_ELEMENT == child->type &&
        NULL != ov_xml_document_root(parent))
        return false;

    child->sibling.prev = (ov_node *)parent->last_child;
    child->sibling.next = NULL;

    if (parent->last_child) {
        parent->last_child->sibling.next = (ov_node *)child;
    } else {
        parent->first_child = child;
    }

    parent->last_child = child;
    child->parent = parent;
    parent->child_count++;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_xml_node_remove_child(ov_xml_node *parent, ov_xml_node *child) {

    if (!ov_xml_node_cast(parent) || !ov_xml_node_cast(child))
        return false;

    if (child->parent != parent)
        return false;

    ov_xml_node *prev = ov_node_prev(child);
    ov_xml_node *next = ov_node_next(child);

    if (prev)
        prev->sibling.next = (ov_node *)next;
    else
        parent->first_child = next;

    if (next)
        next->sibling.prev = (ov_node *)prev;
    else
        parent->last_child = prev;

    child->sibling.prev = NULL;
    child->sibling.next = NULL;
    child->parent = NULL;

    if (parent->child_count > 0)
        parent->child_count--;

    return true;
}

/*----------------------------------------------------------------------------*/

ov_xml_node *ov_xml_node_parent(const ov_xml_node *self) {

    if (!ov_xml_node_cast(self))
        return NULL;
    return self->parent;
}

ov_xml_node *ov_xml_node_first_child(const ov_xml_node *self) {

    if (!ov_xml_node_cast(self))
        return NULL;
    return self->first_child;
}

ov_xml_node *ov_xml_node_last_child(const ov_xml_node *self) {

    if (!ov_xml_node_cast(self))
        return NULL;
    return self->last_child;
}

ov_xml_node *ov_xml_node_next_sibling(const ov_xml_node *self) {

    if (!ov_xml_node_cast(self))
        return NULL;
    return ov_node_next((void *)self);
}

ov_xml_node *ov_xml_node_prev_sibling(const ov_xml_node *self) {

    if (!ov_xml_node_cast(self))
        return NULL;
    return ov_node_prev((void *)self);
}

size_t ov_xml_node_child_count(const ov_xml_node *self) {

    if (!ov_xml_node_cast(self))
        return 0;
    return self->child_count;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ATTRIBUTES
 *
 *      ------------------------------------------------------------------------
 */

bool ov_xml_element_set_attribute_raw(ov_xml_node *elem, const char *name,
                                      size_t name_len, const char *value,
                                      size_t value_len) {

    if (!ov_xml_node_is_element(elem) || !name || 0 == name_len)
        return false;

    char *name_copy = xml_strndup(name, name_len);
    char *val_copy = xml_strndup(value ? value : "", value_len);
    if (!name_copy || !val_copy) {
        free(name_copy);
        free(val_copy);
        return false;
    }

    XmlAttrEntry *existing = find_attr(elem, name_copy);
    if (existing) {
        free(name_copy);
        existing->value = ov_data_pointer_free(existing->value);
        existing->value = val_copy;
        return true;
    }

    XmlAttrEntry *entry = xml_calloc(sizeof(XmlAttrEntry));
    if (!entry) {
        free(name_copy);
        free(val_copy);
        return false;
    }

    entry->name = name_copy;
    entry->value = val_copy;

    if (!elem->attr_index && elem->attr_count >= IMPL_ATTR_INDEX_THRESHOLD &&
        !build_attr_index(elem)) {
        free(entry->name);
        free(entry->value);
        free(entry);
        return false;
    }

    if (elem->attr_index &&
        !ov_dict_set(elem->attr_index, entry->name, entry, NULL)) {
        t_alloc_failed = true;
        free(entry->name);
        free(entry->value);
        free(entry);
        return false;
    }

    entry->node.prev = (ov_node *)elem->attr_tail;
    entry->node.next = NULL;

    if (elem->attr_tail)
        elem->attr_tail->node.next = (ov_node *)entry;
    else
        elem->attr_head = entry;

    elem->attr_tail = entry;
    elem->attr_count++;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_xml_element_set_attribute(ov_xml_node *elem, const char *name,
                                  const char *value) {

    if (!ov_xml_node_is_element(elem) || !name)
        return false;

    size_t name_len = strlen(name);
    if (!ov_xml_is_valid_name(name, name_len))
        return false;

    if (!value)
        value = "";

    size_t val_len = strlen(value);
    if (!ov_xml_is_valid_text(value, val_len))
        return false;

    return ov_xml_element_set_attribute_raw(elem, name, name_len, value,
                                            val_len);
}

/*----------------------------------------------------------------------------*/

const char *ov_xml_element_get_attribute(const ov_xml_node *elem,
                                         const char *name) {

    if (!ov_xml_node_is_element(elem) || !name)
        return NULL;

    XmlAttrEntry *entry = find_attr(elem, name);
    return entry ? entry->value : NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_xml_element_has_attribute(const ov_xml_node *elem, const char *name) {

    return NULL != ov_xml_element_get_attribute(elem, name);
}

/*----------------------------------------------------------------------------*/

bool ov_xml_element_del_attribute(ov_xml_node *elem, const char *name) {

    if (!ov_xml_node_is_element(elem) || !name)
        return false;

    XmlAttrEntry *entry = NULL;
    if (elem->attr_index) {
        entry = ov_dict_remove(elem->attr_index, name);
    } else {
        entry = find_attr(elem, name);
    }

    if (!entry)
        return false;

    XmlAttrEntry *prev = ov_node_prev(entry);
    XmlAttrEntry *next = ov_node_next(entry);

    if (prev)
        prev->node.next = (ov_node *)next;
    else
        elem->attr_head = next;

    if (next)
        next->node.prev = (ov_node *)prev;
    else
        elem->attr_tail = prev;

    entry->name = ov_data_pointer_free(entry->name);
    entry->value = ov_data_pointer_free(entry->value);
    free(entry);

    if (elem->attr_count > 0)
        elem->attr_count--;

    return true;
}

/*----------------------------------------------------------------------------*/

size_t ov_xml_element_attribute_count(const ov_xml_node *elem) {

    if (!ov_xml_node_is_element(elem))
        return 0;
    return elem->attr_count;
}

/*----------------------------------------------------------------------------*/

bool ov_xml_element_for_each_attribute(
    const ov_xml_node *elem, void *userdata,
    bool (*callback)(const char *name, const char *value, void *userdata)) {

    if (!ov_xml_node_is_element(elem) || !callback)
        return false;

    XmlAttrEntry *cur = elem->attr_head;
    while (cur) {
        // before the callback, which may delete cur
        XmlAttrEntry *next = ov_node_next(cur);
        if (!callback(cur->name, cur->value, userdata))
            return false;
        cur = next;
    }

    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      QUERIES & NAMESPACES
 *
 *      ------------------------------------------------------------------------
 */

ov_xml_node *ov_xml_element_find_child(const ov_xml_node *parent,
                                       const char *name) {

    if (!ov_xml_node_cast(parent) || !name || 0 == name[0])
        return NULL;

    if (OV_XML_DOCUMENT != parent->type && OV_XML_ELEMENT != parent->type)
        return NULL;

    ov_xml_node *cur = parent->first_child;
    while (cur) {
        if (OV_XML_ELEMENT == cur->type && cur->name &&
            0 == strcmp(cur->name, name))
            return cur;
        cur = ov_node_next(cur);
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_list *ov_xml_element_find_children(const ov_xml_node *parent,
                                      const char *name) {

    if (!ov_xml_node_cast(parent) || !name || 0 == name[0])
        return NULL;

    if (OV_XML_DOCUMENT != parent->type && OV_XML_ELEMENT != parent->type)
        return NULL;

    ov_list *list = ov_list_create((ov_list_config){0});
    if (!list)
        return NULL;

    ov_xml_node *cur = parent->first_child;
    while (cur) {
        if (OV_XML_ELEMENT == cur->type && cur->name &&
            0 == strcmp(cur->name, name)) {
            if (!ov_list_push(list, cur)) {
                return ov_list_free(list);
            }
        }
        cur = ov_node_next(cur);
    }

    return list;
}

/*----------------------------------------------------------------------------*/

ov_xml_node *ov_xml_element_find_path(const ov_xml_node *node,
                                      const char *path) {

    if (!ov_xml_node_cast(node) || !path || 0 == path[0])
        return NULL;

    const ov_xml_node *cur = node;
    const char *p = path;

    /* Skip optional leading '/' */
    while (*p == '/')
        p++;

    if (*p == '\0')
        return NULL;

    while (*p) {
        const char *slash = strchr(p, '/');
        size_t seg_len = slash ? (size_t)(slash - p) : strlen(p);

        if (0 == seg_len)
            return NULL;

        ov_xml_node *found = NULL;
        ov_xml_node *child = cur->first_child;
        while (child) {
            if (OV_XML_ELEMENT == child->type && child->name &&
                strlen(child->name) == seg_len &&
                0 == memcmp(child->name, p, seg_len)) {
                found = child;
                break;
            }
            child = ov_node_next(child);
        }

        if (!found)
            return NULL;

        cur = found;
        if (!slash)
            break;

        p = slash + 1;
        if (*p == '\0')
            break;
    }

    return (ov_xml_node *)cur;
}

/*----------------------------------------------------------------------------*/

char *ov_xml_element_text(const ov_xml_node *elem) {

    if (!ov_xml_node_cast(elem))
        return NULL;

    if (OV_XML_TEXT == elem->type || OV_XML_CDATA == elem->type)
        return elem->value ? xml_strndup(elem->value, strlen(elem->value))
                           : xml_strndup("", 0);

    if (OV_XML_ELEMENT != elem->type)
        return NULL;

    ov_buffer *buf = ov_buffer_create(64);
    if (!buf)
        return NULL;

    ov_xml_node *cur = elem->first_child;
    while (cur) {
        if ((OV_XML_TEXT == cur->type || OV_XML_CDATA == cur->type) &&
            cur->value) {
            size_t len = strlen(cur->value);
            if (len > 0 && !ov_xml_buffer_append(buf, cur->value, len)) {
                ov_buffer_free(buf);
                return NULL;
            }
        }
        cur = ov_node_next(cur);
    }

    char *out = xml_strndup((const char *)buf->start, buf->length);
    ov_buffer_free(buf);
    return out;
}

/*----------------------------------------------------------------------------*/

const char *ov_xml_element_local_name(const ov_xml_node *elem) {

    if (!ov_xml_node_is_element(elem) || !elem->name)
        return NULL;

    const char *colon = strchr(elem->name, ':');
    return colon ? (colon + 1) : elem->name;
}

/*----------------------------------------------------------------------------*/

bool ov_xml_element_prefix(const ov_xml_node *elem, char *out,
                           size_t out_size) {

    if (!ov_xml_node_is_element(elem) || !elem->name || !out || 0 == out_size)
        return false;

    const char *colon = strchr(elem->name, ':');
    if (!colon || colon == elem->name)
        return false;

    size_t len = (size_t)(colon - elem->name);
    if (len + 1 > out_size)
        return false;

    memcpy(out, elem->name, len);
    out[len] = '\0';
    return true;
}

/*----------------------------------------------------------------------------*/

const char *ov_xml_element_resolve_namespace(const ov_xml_node *elem,
                                             const char *prefix) {

    if (!ov_xml_node_is_element(elem))
        return NULL;

    char attr_name[OV_XML_DEFAULT_MAX_NAME_LENGTH + 7];
    if (!prefix || 0 == prefix[0]) {
        snprintf(attr_name, sizeof(attr_name), "xmlns");
    } else {
        int written = snprintf(attr_name, sizeof(attr_name), "xmlns:%s", prefix);
        if (written < 0 || (size_t)written >= sizeof(attr_name))
            return NULL;
    }

    const ov_xml_node *cur = elem;
    while (cur && OV_XML_ELEMENT == cur->type) {
        const char *uri = ov_xml_element_get_attribute(cur, attr_name);
        if (uri)
            return uri;
        cur = cur->parent;
    }

    return NULL;
}
