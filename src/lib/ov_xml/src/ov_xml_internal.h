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
        @file           ov_xml_internal.h
        @author         Markus Töpfer

        @date           2026-12-09

        @ingroup        ov_xml

        @brief          Internal structures and helpers for ov_xml.

        ------------------------------------------------------------------------
*/
#ifndef ov_xml_internal_h
#define ov_xml_internal_h

#include "../include/ov_xml.h"

#include <ov_base/ov_buffer.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_node.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_utf8.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

#define OV_XML_MAGIC_BYTE 0x786D /* 'xm' */

typedef struct XmlAttrEntry {

    ov_node node;
    char *name;
    char *value;

} XmlAttrEntry;

struct ov_xml_node {

    ov_node sibling; /* sibling.type holds OV_XML_MAGIC_BYTE at offset 0 */

    ov_xml_node_type type;

    ov_xml_node *parent;
    ov_xml_node *first_child;
    ov_xml_node *last_child;
    size_t child_count;

    /* ELEMENT tag name or PI target */
    char *name;

    /* TEXT / CDATA / COMMENT text or PI data */
    char *value;

    /* ELEMENT attributes: ordered doubly-linked list + O(1) ov_dict lookup */
    XmlAttrEntry *attr_head;
    XmlAttrEntry *attr_tail;
    ov_dict *attr_index;
    size_t attr_count;

    /* DOCUMENT XML declaration metadata */
    struct {
        bool has_declaration;
        char *version;
        char *encoding;
        int standalone; /* -1 unspecified, 0 no, 1 yes */
    } doc;
};

/* XML 1.0 character classification helpers (ov_xml_node.c) */
bool ov_xml_is_valid_char(uint64_t cp);
bool ov_xml_is_name_start_char(uint64_t cp);
bool ov_xml_is_name_char(uint64_t cp);
bool ov_xml_is_valid_name(const char *name, size_t len);
bool ov_xml_is_valid_text(const char *text, size_t len);
bool ov_xml_is_valid_version(const char *version);
bool ov_xml_is_supported_encoding(const char *encoding);

/* Append to a buffer with geometric growth (ov_xml_node.c) */
bool ov_xml_buffer_append(ov_buffer *buf, const void *data, size_t len);

/* Internal fast append without re-validating already-parsed attribute names */
bool ov_xml_element_set_attribute_raw(ov_xml_node *elem, const char *name,
                                      size_t name_len, const char *value,
                                      size_t value_len);

/* Whether an allocation of ov_xml_node.c failed in this thread since the
 * last reset: tells "out of memory" from "refused" for a constructor which
 * returned nothing (ov_xml_node.c) */
void ov_xml_i_alloc_failed_reset(void);
bool ov_xml_i_alloc_failed(void);

/* The config with each limit of 0 set to its default (ov_xml_parser.c) */
ov_xml_config ov_xml_i_normalize_config(ov_xml_config cfg);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_xml_internal_h */
