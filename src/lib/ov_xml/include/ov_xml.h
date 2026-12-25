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
        @file           ov_xml.h
        @author         Markus Töpfer

        @date           2026-12-09

        @ingroup        ov_xml

        @brief          XML 1.0 parser, DOM tree, SAX streaming parser and
                        serializer built on openvocs standard libraries.

                        Security by design:
                        - DOCTYPE / DTD / external entity declarations are
                          rejected to prevent XXE and entity-expansion attacks.
                        - Iterative parsing and iterative destruction prevent
                          stack overflows on deeply nested documents.
                        - Configurable resource limits (depth, node count,
                          attributes, name length, text length, input size).
                        - Strict UTF-8 and XML 1.0 character validation.

                        Thread safety / re-entrancy:
                        The library keeps no state of its own between calls
                        (scratch buffers come from the ov_buffer cache of
                        ov_base, if that is enabled, with its rules). The
                        parsers and the serializer are re-entrant: different
                        threads may work on different documents at the same
                        time, and a SAX callback may parse another document.
                        A node tree is NOT synchronised: it may be read by
                        several threads as long as nobody changes or frees
                        it, anything else needs a lock of the caller.

        ------------------------------------------------------------------------
*/
#ifndef ov_xml_h
#define ov_xml_h

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include <ov_base/ov_list.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*----------------------------------------------------------------------------*/

#define OV_XML_DEFAULT_MAX_DEPTH 128 /**< Default maximum XML element nesting depth. */
#define OV_XML_DEFAULT_MAX_NODES 100000 /**< Default maximum XML nodes and attributes. */
#define OV_XML_DEFAULT_MAX_ATTRIBUTES 256 /**< Default maximum attributes per element. */
#define OV_XML_DEFAULT_MAX_NAME_LENGTH 1024 /**< Default maximum XML tag/attribute name length. */
#define OV_XML_DEFAULT_MAX_TEXT_LENGTH (16u * 1024u * 1024u) /**< Default maximum XML text/CDATA node length (16 MiB). */
#define OV_XML_DEFAULT_MAX_INPUT_SIZE (64u * 1024u * 1024u) /**< Default maximum XML input buffer size (64 MiB). */

/*----------------------------------------------------------------------------*/

/** Kind of DOM node in an ov_xml tree. */
typedef enum ov_xml_node_type {

    OV_XML_INVALID = 0, /**< Uninitialized or invalid node. */
    OV_XML_DOCUMENT,    /**< Root document container. */
    OV_XML_ELEMENT,     /**< XML element with optional attributes and children. */
    OV_XML_TEXT,        /**< Character data node. */
    OV_XML_CDATA,       /**< CDATA section node. */
    OV_XML_COMMENT,     /**< XML comment node. */
    OV_XML_PI           /**< Processing instruction node. */

} ov_xml_node_type;

/*----------------------------------------------------------------------------*/

/** Error code reported by the XML 1.0 parser and serializer. */
typedef enum ov_xml_error_code {

    OV_XML_OK = 0,                  /**< No error. */
    OV_XML_ERR_INVALID_ARG,         /**< Invalid function argument. */
    OV_XML_ERR_MEMORY,              /**< Memory allocation failure. */
    OV_XML_ERR_SYNTAX,              /**< Malformed XML syntax. */
    OV_XML_ERR_UTF8,                /**< Invalid UTF-8 byte sequence. */
    OV_XML_ERR_UNEXPECTED_EOF,      /**< Premature end of input. */
    OV_XML_ERR_TAG_MISMATCH,        /**< Closing tag does not match opening tag. */
    OV_XML_ERR_DUPLICATE_ATTRIBUTE, /**< Duplicate attribute name on same element. */
    OV_XML_ERR_INVALID_NAME,        /**< Invalid XML 1.0 Name production. */
    OV_XML_ERR_INVALID_ENTITY,      /**< Unknown or malformed entity reference. */
    OV_XML_ERR_INVALID_CHAR,        /**< Forbidden XML 1.0 character code point. */
    OV_XML_ERR_DOCTYPE_FORBIDDEN,   /**< Rejected DOCTYPE / DTD declaration. */
    OV_XML_ERR_LIMIT_EXCEEDED,      /**< Configured resource limit exceeded. */
    OV_XML_ERR_IO,                  /**< File I/O failure. */
    OV_XML_ERR_ABORTED              /**< A SAX callback returned false. */

} ov_xml_error_code;

/*----------------------------------------------------------------------------*/

/** Detailed diagnostic populated on XML parse error. */
typedef struct ov_xml_error {

    ov_xml_error_code code; /**< Machine-readable error code. */
    size_t offset;          /**< Byte offset in input where error occurred. */
    size_t line;            /**< 1-based line number of error. */
    size_t column;          /**< 1-based column number of error. */
    char message[256];      /**< Human-readable error description. */

} ov_xml_error;
/* The layout is frozen: no member is added to it. */

/*----------------------------------------------------------------------------*/

/** XML 1.0 parser resource limits and behavior options. */
typedef struct ov_xml_config {

    /** Resource bounds (0 selects OV_XML_DEFAULT_*). Larger ones than these
     * are reduced to them: depth 100000, 16 Mi nodes, 16 Ki attributes, names
     * of 64 KiB, text of 64 MiB, input of 128 MiB. */
    struct {

        size_t max_depth;       /**< Maximum element nesting depth. */
        size_t max_nodes;       /**< Maximum total nodes and attributes. */
        size_t max_attributes;  /**< Maximum attributes per element. */
        size_t max_name_length; /**< Maximum element/attribute name length. */
        size_t max_text_length; /**< Maximum text/CDATA node byte length. */
        size_t max_input_size;  /**< Maximum input buffer size in bytes. */

    } limits; /**< Resource bounds (0 selects OV_XML_DEFAULT_*). */

    struct {

        bool preserve_whitespace; /**< Keep whitespace-only text nodes (default: true). */
        bool include_comments;    /**< Include comment nodes in DOM/SAX output. */
        bool include_pi;          /**< Include processing instruction nodes in DOM/SAX output. */

    } options; /**< Parsing behavior flags. */

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
} ov_xml_config;

/*----------------------------------------------------------------------------*/

/** Opaque XML DOM node handle. */
typedef struct ov_xml_node ov_xml_node;

/*----------------------------------------------------------------------------*/

/** Borrowed name/value pair passed to SAX start-element callbacks. */
typedef struct ov_xml_attribute {

    const char *name;  /**< Attribute name. */
    const char *value; /**< Decoded attribute value. */

} ov_xml_attribute;
/* The layout is frozen: no member is added to it. */

/*----------------------------------------------------------------------------*/

/**
 *  Return a default XML parser configuration.
 */
ov_xml_config ov_xml_config_default(void);

/*
 *      ------------------------------------------------------------------------
 *
 *      NODE LIFECYCLE & TYPE CHECKS
 *
 *      ------------------------------------------------------------------------
 */

/** Create an empty OV_XML_DOCUMENT node. */
ov_xml_node *ov_xml_document_create(void);
/** Create an OV_XML_ELEMENT node with tag name. */
ov_xml_node *ov_xml_element_create(const char *name);
/** Create an OV_XML_TEXT node. */
ov_xml_node *ov_xml_text_create(const char *text);
/** Create an OV_XML_CDATA node. A CR within it is a LF once it was written and
 *  read again: XML has no way to write one there (as in comments and
 *  instructions). Use OV_XML_TEXT for it. */
ov_xml_node *ov_xml_cdata_create(const char *text);
/** Create an OV_XML_COMMENT node. */
ov_xml_node *ov_xml_comment_create(const char *text);
/** Create an OV_XML_PI node with target and optional data. */
ov_xml_node *ov_xml_pi_create(const char *target, const char *data);

/**
 *  Iteratively free a node and its entire subtree.
 *  If attached to a parent, detaches it first.
 *  @returns NULL always (safe for self = ov_xml_node_free(self)).
 */
ov_xml_node *ov_xml_node_free(ov_xml_node *self);

/**
 *  Deep-copy a node and its subtree.
 */
ov_xml_node *ov_xml_node_copy(const ov_xml_node *self);

/** Cast an untyped pointer to ov_xml_node if magic bytes match. */
ov_xml_node *ov_xml_node_cast(const void *data);
/** Return the node type of self. */
ov_xml_node_type ov_xml_node_get_type(const ov_xml_node *self);

/** Return true if self is an OV_XML_DOCUMENT node. */
bool ov_xml_node_is_document(const ov_xml_node *self);
/** Return true if self is an OV_XML_ELEMENT node. */
bool ov_xml_node_is_element(const ov_xml_node *self);
/** Return true if self is an OV_XML_TEXT node. */
bool ov_xml_node_is_text(const ov_xml_node *self);
/** Return true if self is an OV_XML_CDATA node. */
bool ov_xml_node_is_cdata(const ov_xml_node *self);
/** Return true if self is an OV_XML_COMMENT node. */
bool ov_xml_node_is_comment(const ov_xml_node *self);
/** Return true if self is an OV_XML_PI node. */
bool ov_xml_node_is_pi(const ov_xml_node *self);

/**
 *  Element tag name or PI target (NULL for other node types).
 */
const char *ov_xml_node_get_name(const ov_xml_node *self);

/**
 *  Text content (TEXT, CDATA, COMMENT) or PI data (NULL for DOCUMENT/ELEMENT).
 */
const char *ov_xml_node_get_value(const ov_xml_node *self);

/**
 *  Replace value on TEXT, CDATA, COMMENT, or PI nodes.
 */
bool ov_xml_node_set_value(ov_xml_node *self, const char *value);

/*
 *      ------------------------------------------------------------------------
 *
 *      DOCUMENT METADATA
 *
 *      ------------------------------------------------------------------------
 */

/**
 *  Set the XML declaration of a document.
 *  version must be an XML 1.0 VersionNum ("1." followed by digits),
 *  encoding NULL/"" or a supported encoding (UTF-8, ASCII). The document is
 *  written as UTF-8 in any case, and declared so, if an encoding was given.
 *  standalone: -1 unspecified, 0 no, 1 yes.
 */
bool ov_xml_document_set_declaration(ov_xml_node *doc, const char *version,
                                     const char *encoding, int standalone);

/** Return XML declaration version string (e.g. "1.0"), or NULL. */
const char *ov_xml_document_get_version(const ov_xml_node *doc);
/** Return XML declaration encoding string (e.g. "UTF-8"), or NULL. */
const char *ov_xml_document_get_encoding(const ov_xml_node *doc);

/**
 *  @returns -1 if unspecified, 0 for "no", 1 for "yes".
 */
int ov_xml_document_get_standalone(const ov_xml_node *doc);

/**
 *  Return the root element of a document (first OV_XML_ELEMENT child).
 */
ov_xml_node *ov_xml_document_root(const ov_xml_node *doc);

/*
 *      ------------------------------------------------------------------------
 *
 *      TREE NAVIGATION & MANIPULATION
 *
 *      ------------------------------------------------------------------------
 */

/**
 *  Append child to parent (DOCUMENT or ELEMENT).
 *  Child must not already have a parent and must not be a DOCUMENT.
 *  A DOCUMENT accepts one ELEMENT and any COMMENT or PI children, but no
 *  TEXT or CDATA (XML 1.0 §2.1).
 *  Transfers ownership of child to parent on success.
 */
bool ov_xml_node_append_child(ov_xml_node *parent, ov_xml_node *child);

/**
 *  Detach child from parent without freeing it.
 *  Caller regains ownership of child.
 */
bool ov_xml_node_remove_child(ov_xml_node *parent, ov_xml_node *child);

/** Return parent node, or NULL if root/detached. */
ov_xml_node *ov_xml_node_parent(const ov_xml_node *self);
/** Return first child node, or NULL. */
ov_xml_node *ov_xml_node_first_child(const ov_xml_node *self);
/** Return last child node, or NULL. */
ov_xml_node *ov_xml_node_last_child(const ov_xml_node *self);
/** Return next sibling node, or NULL. */
ov_xml_node *ov_xml_node_next_sibling(const ov_xml_node *self);
/** Return previous sibling node, or NULL. */
ov_xml_node *ov_xml_node_prev_sibling(const ov_xml_node *self);
/** Return number of direct child nodes. */
size_t ov_xml_node_child_count(const ov_xml_node *self);

/*
 *      ------------------------------------------------------------------------
 *
 *      ATTRIBUTES (OV_XML_ELEMENT)
 *
 *      ------------------------------------------------------------------------
 */

/** Set or replace attribute name=value on elem. */
bool ov_xml_element_set_attribute(ov_xml_node *elem, const char *name,
                                  const char *value);

/** Return value of attribute name on elem, or NULL. */
const char *ov_xml_element_get_attribute(const ov_xml_node *elem,
                                         const char *name);

/** Return true if attribute name exists on elem. */
bool ov_xml_element_has_attribute(const ov_xml_node *elem, const char *name);

/** Delete attribute name from elem. */
bool ov_xml_element_del_attribute(ov_xml_node *elem, const char *name);

/** Return number of attributes on elem. */
size_t ov_xml_element_attribute_count(const ov_xml_node *elem);

/**
 *  Iterate attributes in insertion order.
 *  Stops early and returns false if callback returns false.
 *  The callback may delete the attribute it was called for, no other one;
 *  name and value are not valid any more then.
 */
bool ov_xml_element_for_each_attribute(
    const ov_xml_node *elem, void *userdata,
    bool (*callback)(const char *name, const char *value, void *userdata));

/*
 *      ------------------------------------------------------------------------
 *
 *      QUERIES & NAMESPACES
 *
 *      ------------------------------------------------------------------------
 */

/**
 *  Find the first direct child element with the given name.
 */
ov_xml_node *ov_xml_element_find_child(const ov_xml_node *parent,
                                       const char *name);

/**
 *  Return an ov_list of all direct child elements (ov_xml_node *) matching
 *  name. Caller must free the returned list with ov_list_free() (the nodes
 *  remain owned by the tree).
 */
ov_list *ov_xml_element_find_children(const ov_xml_node *parent,
                                      const char *name);

/**
 *  Navigate a '/'-separated path of element names starting from node
 *  (DOCUMENT or ELEMENT). E.g. "config/server/port".
 */
ov_xml_node *ov_xml_element_find_path(const ov_xml_node *node,
                                      const char *path);

/**
 *  Concatenate direct TEXT and CDATA children of an element into a newly
 *  allocated string (caller must free). Returns empty string "" if no text.
 */
char *ov_xml_element_text(const ov_xml_node *elem);

/**
 *  Return the local part of an element name (after ':', or full name if none).
 */
const char *ov_xml_element_local_name(const ov_xml_node *elem);

/**
 *  Write the namespace prefix of an element (before ':') into out.
 *  @returns true if element has a prefix that fit into out, false otherwise.
 */
bool ov_xml_element_prefix(const ov_xml_node *elem, char *out, size_t out_size);

/**
 *  Resolve a namespace URI by walking up the ancestor chain for
 *  `xmlns="<uri>"` (when prefix is NULL or "") or `xmlns:<prefix>="<uri>"`.
 */
const char *ov_xml_element_resolve_namespace(const ov_xml_node *elem,
                                             const char *prefix);

/*
 *      ------------------------------------------------------------------------
 *
 *      DOM PARSER & SERIALIZER
 *
 *      ------------------------------------------------------------------------
 */

/**
 *  Parse an XML 1.0 document from a UTF-8 buffer into a DOM tree.
 *  @returns OV_XML_DOCUMENT node on success, NULL on error.
 *
 *  Besides the errors of the document: OV_XML_ERR_MEMORY if memory was
 *  short while the tree was built, OV_XML_ERR_ABORTED if the tree refused
 *  a node the parser had accepted (the message names it). The latter is
 *  not expected for any document - parser and tree apply the same rules -
 *  and no error of the document.
 */
ov_xml_node *ov_xml_parse(const char *buffer, size_t size,
                          ov_xml_config config, ov_xml_error *err);

/**
 *  Convenience wrapper for NUL-terminated XML strings with default config.
 */
ov_xml_node *ov_xml_decode(const char *string);

/**
 *  Read and parse an XML file using ov_file_read().
 */
ov_xml_node *ov_xml_read_file(const char *path, ov_xml_config config,
                              ov_xml_error *err);

/**
 *  Serialize a node (document or subtree) to compact UTF-8 XML.
 *  Caller must free the returned string.
 */
char *ov_xml_encode(const ov_xml_node *node);

/**
 *  Serialize a node to indented UTF-8 XML.
 *  Caller must free the returned string.
 */
char *ov_xml_encode_pretty(const ov_xml_node *node, size_t indent_spaces);

/**
 *  Serialize and write a node to a file using ov_file_write_atomic(): the
 *  file is replaced atomically, an existing file keeps its mode, owner and
 *  group. Where that is not possible (directory not writable, more hard
 *  links, owner or mode not to be kept) it is written in place, not atomic:
 *  a reader or a crash may see the file empty or in part then.
 */
bool ov_xml_write_file(const char *path, const ov_xml_node *node, bool pretty);

/**
 *  Dump serialized XML to a stream.
 */
bool ov_xml_dump(FILE *stream, const ov_xml_node *node);

/*
 *      ------------------------------------------------------------------------
 *
 *      SAX / STREAMING PARSER
 *
 *      ------------------------------------------------------------------------
 */

/** Callback table for streaming ov_xml_sax_parse(). */
typedef struct ov_xml_sax_callbacks {

    /** Invoked on XML declaration. */
    bool (*on_declaration)(const char *version, const char *encoding,
                           int standalone, void *userdata);

    /** Invoked on opening or self-closing element tag. */
    bool (*on_start_element)(const char *name, const ov_xml_attribute *attrs,
                             size_t attr_count, void *userdata);

    /** Invoked on closing element tag. */
    bool (*on_end_element)(const char *name, void *userdata);

    /** Invoked on decoded character data segment. */
    bool (*on_text)(const char *text, size_t length, void *userdata);

    /** Invoked on CDATA section payload. */
    bool (*on_cdata)(const char *text, size_t length, void *userdata);

    /** Invoked on comment payload (when include_comments is enabled). */
    bool (*on_comment)(const char *text, size_t length, void *userdata);

    /** Invoked on processing instruction (when include_pi is enabled). */
    bool (*on_pi)(const char *target, const char *data, void *userdata);

    void (*reserved[4])(void); /**< For later versions, MUST be 0. */
} ov_xml_sax_callbacks;

/**
 *  Parse an XML 1.0 document in streaming mode, invoking callbacks for each
 *  event without building a DOM tree.
 *  Returning false from any callback aborts parsing cleanly.
 *
 *  Abort contract: after a callback returned false no further callback is
 *  invoked, ov_xml_sax_parse returns false and err has OV_XML_ERR_ABORTED
 *  with the position of the construct the callback refused. That is no
 *  statement about the document: what was read up to there was well
 *  formed, the rest was not looked at. Why it refused is known to the
 *  callback only (keep it in userdata). Strings handed to a callback are
 *  valid during the callback only. A callback must not free userdata or
 *  the buffer which is parsed.
 */
bool ov_xml_sax_parse(const char *buffer, size_t size, ov_xml_config config,
                      ov_xml_sax_callbacks callbacks, void *userdata,
                      ov_xml_error *err);

#ifdef __cplusplus
}
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_xml_h */
