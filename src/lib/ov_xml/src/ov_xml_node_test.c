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
        @file           ov_xml_node_test.c
        @author         Markus Töpfer

        @date           2026-12-10

        @ingroup        ov_xml

        @brief          Unit tests of the XML tree: character classes,
                        creation and validation of nodes, the links between
                        parent, children and siblings, ownership, attributes,
                        queries, deep copy and the release of deep trees.

        ------------------------------------------------------------------------
*/
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>

/* The allocations of ov_xml_node.c, to let the n-th one from now fail
 * (0: none) */
static size_t calloc_fails_at = 0;
static size_t calloc_calls = 0;

static void *test_calloc(size_t count, size_t size) {

    ++calloc_calls;

    if ((0 < calloc_fails_at) && (calloc_calls == calloc_fails_at)) {
        // errno is left alone: nobody may depend on it
        return NULL;
    }

    return calloc(count, size);
}

#define calloc test_calloc

/* The index of the attributes of an element is a dict: its allocations
 * count as the ones of ov_xml_node.c */

#include <ov_base/ov_dict.h>

static bool alloc_fails_now(void) {
    ++calloc_calls;
    return (0 < calloc_fails_at) && (calloc_calls == calloc_fails_at);
}

static ov_dict *test_dict_create(ov_dict_config config) {
    return alloc_fails_now() ? NULL : ov_dict_create(config);
}

static bool test_dict_set(ov_dict *dict, void *key, void *value,
                          void **replaced) {
    return alloc_fails_now() ? false
                             : ov_dict_set(dict, key, value, replaced);
}

#define ov_dict_create test_dict_create
#define ov_dict_set test_dict_set

#include "ov_xml_node.c"

#undef calloc
#undef ov_dict_create
#undef ov_dict_set

#include <ov_test/testrun.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER                                                     #HELPER
 *
 *      ------------------------------------------------------------------------
 */

static bool string_equal(const char *a, const char *b) {

    if (!a || !b)
        return a == b;
    return 0 == strcmp(a, b);
}

/*----------------------------------------------------------------------------*/

/* Type, name, value, declaration and attributes (with their order) */
static bool node_equal(const ov_xml_node *a, const ov_xml_node *b) {

    if (!a || !b)
        return false;

    if (a->type != b->type || a->child_count != b->child_count ||
        a->attr_count != b->attr_count)
        return false;

    if (!string_equal(a->name, b->name) || !string_equal(a->value, b->value))
        return false;

    if (a->doc.has_declaration != b->doc.has_declaration ||
        a->doc.standalone != b->doc.standalone ||
        !string_equal(a->doc.version, b->doc.version) ||
        !string_equal(a->doc.encoding, b->doc.encoding))
        return false;

    XmlAttrEntry *x = a->attr_head;
    XmlAttrEntry *y = b->attr_head;
    while (x && y) {
        if (!string_equal(x->name, y->name) ||
            !string_equal(x->value, y->value))
            return false;
        x = ov_node_next(x);
        y = ov_node_next(y);
    }

    return !x && !y;
}

/*----------------------------------------------------------------------------*/

/* Both trees have the same nodes in the same order, and share none.
 * Without recursion: used for deep trees as well. */
static bool tree_equal(const ov_xml_node *a, const ov_xml_node *b) {

    const ov_xml_node *x = a;
    const ov_xml_node *y = b;

    while (true) {

        if (x == y || !node_equal(x, y))
            return false;

        if (x->first_child || y->first_child) {
            if (!x->first_child || !y->first_child)
                return false;
            if (x->first_child->parent != x || y->first_child->parent != y)
                return false;
            x = x->first_child;
            y = y->first_child;
            continue;
        }

        while (x != a && !ov_node_next((void *)x)) {
            if (ov_node_next((void *)y))
                return false;
            x = x->parent;
            y = y->parent;
        }

        if (x == a)
            return y == b;

        x = ov_node_next((void *)x);
        y = ov_node_next((void *)y);
        if (!y)
            return false;
    }
}

/*----------------------------------------------------------------------------*/

/* The children of parent are exactly these, linked in both directions */
static bool children_are(const ov_xml_node *parent, size_t count,
                         ov_xml_node **expected) {

    if (count != ov_xml_node_child_count(parent))
        return false;

    if (0 == count)
        return (NULL == ov_xml_node_first_child(parent)) &&
               (NULL == ov_xml_node_last_child(parent));

    if (expected[0] != ov_xml_node_first_child(parent) ||
        expected[count - 1] != ov_xml_node_last_child(parent))
        return false;

    for (size_t i = 0; i < count; i++) {

        if (parent != ov_xml_node_parent(expected[i]))
            return false;

        ov_xml_node *prev = (0 == i) ? NULL : expected[i - 1];
        ov_xml_node *next = (count - 1 == i) ? NULL : expected[i + 1];

        if (prev != ov_xml_node_prev_sibling(expected[i]) ||
            next != ov_xml_node_next_sibling(expected[i]))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool is_detached(const ov_xml_node *node) {

    return (NULL == ov_xml_node_parent(node)) &&
           (NULL == ov_xml_node_next_sibling(node)) &&
           (NULL == ov_xml_node_prev_sibling(node));
}

/*----------------------------------------------------------------------------*/

typedef struct AttrLog {

    char text[512];
    size_t calls;
    size_t stop_at;

} AttrLog;

static bool log_attribute(const char *name, const char *value, void *userdata) {

    AttrLog *log = userdata;
    log->calls++;

    size_t used = strlen(log->text);
    snprintf(log->text + used, sizeof(log->text) - used, "%s=%s;", name, value);

    return log->calls != log->stop_at;
}

/* The attributes of elem in order, as "name=value;name=value;" */
static bool attributes_are(const ov_xml_node *elem, const char *expected) {

    AttrLog log = {0};
    if (!ov_xml_element_for_each_attribute(elem, &log, log_attribute))
        return false;

    if (0 != strcmp(expected, log.text)) {
        fprintf(stderr, "\tattributes '%s' expected '%s'\n", log.text,
                expected);
        return false;
    }

    return log.calls == ov_xml_element_attribute_count(elem);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_xml_config_default(void) {

    ov_xml_config cfg = ov_xml_config_default();

    testrun(128 == cfg.limits.max_depth);
    testrun(100000 == cfg.limits.max_nodes);
    testrun(256 == cfg.limits.max_attributes);
    testrun(1024 == cfg.limits.max_name_length);
    testrun(16u * 1024u * 1024u == cfg.limits.max_text_length);
    testrun(64u * 1024u * 1024u == cfg.limits.max_input_size);

    testrun(cfg.options.preserve_whitespace);
    testrun(!cfg.options.include_comments);
    testrun(!cfg.options.include_pi);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_is_valid_char(void) {

    /* Char ::= #x9 | #xA | #xD | [#x20-#xD7FF] | [#xE000-#xFFFD]
     *        | [#x10000-#x10FFFF] */
    for (uint64_t cp = 0; cp < 0x20; cp++) {
        bool valid = (0x9 == cp) || (0xA == cp) || (0xD == cp);
        testrun(valid == ov_xml_is_valid_char(cp));
    }

    testrun(ov_xml_is_valid_char(0x20));
    testrun(ov_xml_is_valid_char(0x7F));
    testrun(ov_xml_is_valid_char(0x80));
    testrun(ov_xml_is_valid_char(0xD7FF));
    testrun(!ov_xml_is_valid_char(0xD800));
    testrun(!ov_xml_is_valid_char(0xDBFF));
    testrun(!ov_xml_is_valid_char(0xDC00));
    testrun(!ov_xml_is_valid_char(0xDFFF));
    testrun(ov_xml_is_valid_char(0xE000));
    testrun(ov_xml_is_valid_char(0xFEFF));
    testrun(ov_xml_is_valid_char(0xFFFD));
    testrun(!ov_xml_is_valid_char(0xFFFE));
    testrun(!ov_xml_is_valid_char(0xFFFF));
    testrun(ov_xml_is_valid_char(0x10000));
    testrun(ov_xml_is_valid_char(0x10FFFF));
    testrun(!ov_xml_is_valid_char(0x110000));
    testrun(!ov_xml_is_valid_char(UINT32_MAX));
    testrun(!ov_xml_is_valid_char(UINT64_MAX));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_is_name_char(void) {

    /* ASCII: NameStartChar is a letter, ':' or '_'. NameChar adds digits,
     * '-' and '.' */
    for (uint64_t cp = 0; cp < 0x80; cp++) {

        bool start = (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') ||
                     (':' == cp) || ('_' == cp);
        bool name = start || (cp >= '0' && cp <= '9') || ('-' == cp) ||
                    ('.' == cp);

        testrun(start == ov_xml_is_name_start_char(cp));
        testrun(name == ov_xml_is_name_char(cp));
    }

    /* The ranges of NameStartChar (XML 1.0 fifth edition): first and last
     * code point of each range, and the code points around it */
    struct {
        uint64_t first;
        uint64_t last;
    } start_ranges[] = {
        {0xC0, 0xD6},       {0xD8, 0xF6},     {0xF8, 0x2FF},
        {0x370, 0x37D},     {0x37F, 0x1FFF},  {0x200C, 0x200D},
        {0x2070, 0x218F},   {0x2C00, 0x2FEF}, {0x3001, 0xD7FF},
        {0xF900, 0xFDCF},   {0xFDF0, 0xFFFD}, {0x10000, 0xEFFFF},
    };

    for (size_t i = 0; i < sizeof(start_ranges) / sizeof(start_ranges[0]);
         i++) {
        testrun(ov_xml_is_name_start_char(start_ranges[i].first));
        testrun(ov_xml_is_name_start_char(start_ranges[i].last));
        testrun(ov_xml_is_name_char(start_ranges[i].first));
        testrun(ov_xml_is_name_char(start_ranges[i].last));
    }

    uint64_t no_start[] = {0x80,   0xA0,   0xB7,   0xBF,    0xD7,    0xF7,
                           0x300,  0x36F,  0x37E,  0x2000,  0x200B,  0x200E,
                           0x203F, 0x2040, 0x206F, 0x2190,  0x2BFF,  0x2FF0,
                           0x3000, 0xD800, 0xDFFF, 0xE000,  0xF8FF,  0xFDD0,
                           0xFDEF, 0xFFFE, 0xFFFF, 0xF0000, 0x10FFFF};

    for (size_t i = 0; i < sizeof(no_start) / sizeof(no_start[0]); i++)
        testrun(!ov_xml_is_name_start_char(no_start[i]));

    /* NameChar adds #xB7, [#x0300-#x036F] and [#x203F-#x2040] */
    testrun(ov_xml_is_name_char(0xB7));
    testrun(ov_xml_is_name_char(0x300));
    testrun(ov_xml_is_name_char(0x36F));
    testrun(ov_xml_is_name_char(0x203F));
    testrun(ov_xml_is_name_char(0x2040));

    uint64_t no_name[] = {0x80,   0xA0,   0xB6,   0xB8,   0xBF,   0xD7,
                          0xF7,   0x37E,  0x2000, 0x200B, 0x200E, 0x203E,
                          0x2041, 0x206F, 0x2190, 0x2BFF, 0x2FF0, 0x3000,
                          0xD800, 0xDFFF, 0xE000, 0xF8FF, 0xFDD0, 0xFDEF,
                          0xFFFE, 0xFFFF, 0xF0000, 0x10FFFF};

    for (size_t i = 0; i < sizeof(no_name) / sizeof(no_name[0]); i++)
        testrun(!ov_xml_is_name_char(no_name[i]));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_is_valid_name(void) {

    const char *valid[] = {"a",
                           "A",
                           "_",
                           ":",
                           "a1",
                           "a-b",
                           "a.b",
                           "a_b",
                           "a:b",
                           ":a",
                           "a:",
                           "a:b:c",
                           "_-.",
                           "xml",
                           "\xC3\xBCr",
                           "a\xC2\xB7",
                           "a\xCC\x80",
                           "\xE2\x82\xAC",
                           "\xF0\x90\x80\x80"};

    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++)
        testrun(ov_xml_is_valid_name(valid[i], strlen(valid[i])));

    const char *invalid[] = {"1a",
                             "-a",
                             ".a",
                             " a",
                             "a ",
                             "a b",
                             "a\tb",
                             "a\nb",
                             "a<",
                             "a>",
                             "a&b",
                             "a=b",
                             "a\"",
                             "a'",
                             "a/b",
                             "a!",
                             "a?",
                             "a;",
                             "a,b",
                             "a#",
                             "a$",
                             "a(b)",
                             "a[0]",
                             "a\x01",
                             "a\x7F",
                             /* U+00B7 and U+0300 only behind the start */
                             "\xC2\xB7x",
                             "\xCC\x80x",
                             /* U+00D7 is no letter */
                             "a\xC3\x97",
                             /* no UTF-8 */
                             "a\xFF",
                             "\xFF",
                             "a\xC3",
                             "a\xED\xA0\x80",
                             "a\xC0\x80"};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
        testrun(!ov_xml_is_valid_name(invalid[i], strlen(invalid[i])));

    testrun(!ov_xml_is_valid_name(NULL, 0));
    testrun(!ov_xml_is_valid_name(NULL, 1));
    testrun(!ov_xml_is_valid_name("", 0));
    testrun(!ov_xml_is_valid_name("a", 0));

    /* The length counts, not the end of the string */
    testrun(ov_xml_is_valid_name("ab cd", 2));
    testrun(!ov_xml_is_valid_name("ab cd", 3));
    testrun(!ov_xml_is_valid_name("ab\0cd", 5));
    testrun(!ov_xml_is_valid_name("a\0", 2));

    /* A character cut by the length */
    testrun(ov_xml_is_valid_name("a\xC3\xBC", 3));
    testrun(!ov_xml_is_valid_name("a\xC3\xBC", 2));
    testrun(!ov_xml_is_valid_name("\xC3\xBC", 1));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_is_valid_text(void) {

    testrun(ov_xml_is_valid_text(NULL, 0));
    testrun(ov_xml_is_valid_text("", 0));
    testrun(ov_xml_is_valid_text("abc", 0));
    testrun(!ov_xml_is_valid_text(NULL, 1));

    const char *valid[] = {"a", " ", "\t\n\r", "<>&\"'", "]]>", "--", "?>",
                           "\x7F", "\xC2\x80", "\xC3\xBC", "\xE2\x82\xAC",
                           "\xED\x9F\xBF", "\xEE\x80\x80", "\xEF\xBF\xBD",
                           "\xF0\x90\x80\x80", "\xF4\x8F\xBF\xBF"};

    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++)
        testrun(ov_xml_is_valid_text(valid[i], strlen(valid[i])));

    const char *invalid[] = {"\x01",         "\x08",         "\x0B",
                             "\x0C",         "\x0E",         "\x1F",
                             "a\x1B[0m",     "\xEF\xBF\xBE", "\xEF\xBF\xBF",
                             "\xFF",         "\x80",         "a\xC3",
                             "\xE2\x82",     "\xC0\x80",     "\xED\xA0\x80",
                             "\xF4\x90\x80\x80"};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
        testrun(!ov_xml_is_valid_text(invalid[i], strlen(invalid[i])));

    /* The length counts: a zero byte within is no character of XML */
    testrun(ov_xml_is_valid_text("ab\x01", 2));
    testrun(!ov_xml_is_valid_text("ab\x01", 3));
    testrun(!ov_xml_is_valid_text("a\0b", 3));
    testrun(!ov_xml_is_valid_text("\0", 1));
    testrun(ov_xml_is_valid_text("\xE2\x82\xAC", 3));
    testrun(!ov_xml_is_valid_text("\xE2\x82\xAC", 2));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_is_valid_version(void) {

    testrun(ov_xml_is_valid_version("1.0"));
    testrun(ov_xml_is_valid_version("1.1"));
    testrun(ov_xml_is_valid_version("1.9"));
    testrun(ov_xml_is_valid_version("1.10"));
    testrun(ov_xml_is_valid_version("1.0123456789"));

    testrun(!ov_xml_is_valid_version(NULL));
    testrun(!ov_xml_is_valid_version(""));
    testrun(!ov_xml_is_valid_version("1"));
    testrun(!ov_xml_is_valid_version("1."));
    testrun(!ov_xml_is_valid_version(".0"));
    testrun(!ov_xml_is_valid_version("0.1"));
    testrun(!ov_xml_is_valid_version("2.0"));
    testrun(!ov_xml_is_valid_version("10.0"));
    testrun(!ov_xml_is_valid_version("1,0"));
    testrun(!ov_xml_is_valid_version("1.a"));
    testrun(!ov_xml_is_valid_version("1.0a"));
    testrun(!ov_xml_is_valid_version("1.0 "));
    testrun(!ov_xml_is_valid_version(" 1.0"));
    testrun(!ov_xml_is_valid_version("1.0.0"));
    testrun(!ov_xml_is_valid_version("1.-1"));
    testrun(!ov_xml_is_valid_version("1.0\"?><x/>"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_is_supported_encoding(void) {

    testrun(ov_xml_is_supported_encoding("UTF-8"));
    testrun(ov_xml_is_supported_encoding("utf-8"));
    testrun(ov_xml_is_supported_encoding("Utf-8"));
    testrun(ov_xml_is_supported_encoding("UTF8"));
    testrun(ov_xml_is_supported_encoding("utf8"));
    testrun(ov_xml_is_supported_encoding("US-ASCII"));
    testrun(ov_xml_is_supported_encoding("us-ascii"));
    testrun(ov_xml_is_supported_encoding("ASCII"));
    testrun(ov_xml_is_supported_encoding("ascii"));

    testrun(!ov_xml_is_supported_encoding(NULL));
    testrun(!ov_xml_is_supported_encoding(""));
    testrun(!ov_xml_is_supported_encoding("UTF-16"));
    testrun(!ov_xml_is_supported_encoding("UTF-80"));
    testrun(!ov_xml_is_supported_encoding("UTF"));
    testrun(!ov_xml_is_supported_encoding("UTF_8"));
    testrun(!ov_xml_is_supported_encoding(" UTF-8"));
    testrun(!ov_xml_is_supported_encoding("UTF-8 "));
    testrun(!ov_xml_is_supported_encoding("ISO-8859-1"));
    testrun(!ov_xml_is_supported_encoding("latin1"));
    testrun(!ov_xml_is_supported_encoding("UTF-8\"?><x/>"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_buffer_append(void) {

    ov_buffer *buf = ov_buffer_create(4);
    testrun(buf);
    testrun(0 == buf->length);

    testrun(!ov_xml_buffer_append(NULL, "a", 1));
    testrun(!ov_xml_buffer_append(NULL, NULL, 0));
    testrun(!ov_xml_buffer_append(buf, NULL, 1));
    testrun(0 == buf->length);

    /* Nothing to append */
    size_t capacity = buf->capacity;
    testrun(ov_xml_buffer_append(buf, NULL, 0));
    testrun(ov_xml_buffer_append(buf, "abc", 0));
    testrun(0 == buf->length);
    testrun(capacity == buf->capacity);

    /* Within the capacity: no growth */
    testrun(ov_xml_buffer_append(buf, "abcd", 4));
    testrun(4 == buf->length);
    testrun(capacity == buf->capacity);
    testrun(0 == memcmp("abcd", buf->start, 4));

    /* Beyond: grows by more than the byte asked for */
    testrun(ov_xml_buffer_append(buf, "e", 1));
    testrun(5 == buf->length);
    testrun(buf->capacity >= capacity + 64);
    testrun(0 == memcmp("abcde", buf->start, 5));

    /* More than the buffer doubles to */
    char big[1000];
    memset(big, 'x', sizeof(big));
    testrun(ov_xml_buffer_append(buf, big, sizeof(big)));
    testrun(1005 == buf->length);
    testrun(buf->capacity >= 1005);
    testrun(0 == memcmp("abcde", buf->start, 5));
    testrun(0 == memcmp(big, buf->start + 5, sizeof(big)));

    /* A length which overflows the size of the buffer */
    testrun(!ov_xml_buffer_append(buf, big, SIZE_MAX));
    testrun(!ov_xml_buffer_append(buf, big, SIZE_MAX - 1004));
    testrun(1005 == buf->length);

    buf = ov_buffer_free(buf);

    /* Byte by byte: the capacity grows geometric, a few times only */
    buf = ov_buffer_create(1);
    testrun(buf);

    size_t growths = 0;
    capacity = buf->capacity;

    for (size_t i = 0; i < 100000; i++) {

        char c = (char)('a' + (i % 26));
        testrun(ov_xml_buffer_append(buf, &c, 1));

        if (buf->capacity != capacity) {
            testrun(buf->capacity > capacity);
            capacity = buf->capacity;
            growths++;
        }
    }

    testrun(100000 == buf->length);
    testrun(buf->capacity >= buf->length);
    testrun(growths > 0);
    testrun(growths <= 20);

    for (size_t i = 0; i < 100000; i++)
        testrun(buf->start[i] == (uint8_t)('a' + (i % 26)));

    buf = ov_buffer_free(buf);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_node_cast(void) {

    testrun(NULL == ov_xml_node_cast(NULL));

    /* Memory of the size of a node which is none */
    ov_xml_node fake;
    memset(&fake, 0, sizeof(fake));
    testrun(NULL == ov_xml_node_cast(&fake));
    fake.sibling.type = OV_XML_MAGIC_BYTE + 1;
    testrun(NULL == ov_xml_node_cast(&fake));
    fake.sibling.type = OV_BUFFER_MAGIC_BYTE;
    testrun(NULL == ov_xml_node_cast(&fake));

    /* Small 2-byte non-node object must not OOB-read past offset 0 */
    uint16_t short_obj = OV_XML_MAGIC_BYTE + 1;
    testrun(NULL == ov_xml_node_cast(&short_obj));

    /* Nothing which is no node is used as one */
    testrun(OV_XML_INVALID == ov_xml_node_get_type(&fake));
    testrun(OV_XML_INVALID == ov_xml_node_get_type(NULL));
    testrun(!ov_xml_node_is_document(&fake));
    testrun(!ov_xml_node_is_element(&fake));
    testrun(!ov_xml_node_is_text(&fake));
    testrun(!ov_xml_node_is_cdata(&fake));
    testrun(!ov_xml_node_is_comment(&fake));
    testrun(!ov_xml_node_is_pi(&fake));
    testrun(!ov_xml_node_is_document(NULL));
    testrun(!ov_xml_node_is_element(NULL));
    testrun(!ov_xml_node_is_text(NULL));
    testrun(!ov_xml_node_is_cdata(NULL));
    testrun(!ov_xml_node_is_comment(NULL));
    testrun(!ov_xml_node_is_pi(NULL));
    testrun(NULL == ov_xml_node_get_name(&fake));
    testrun(NULL == ov_xml_node_get_value(&fake));
    testrun(NULL == ov_xml_node_get_name(NULL));
    testrun(NULL == ov_xml_node_get_value(NULL));
    testrun(!ov_xml_node_set_value(&fake, "x"));
    testrun(!ov_xml_node_set_value(NULL, "x"));
    testrun(NULL == ov_xml_node_parent(&fake));
    testrun(NULL == ov_xml_node_first_child(&fake));
    testrun(NULL == ov_xml_node_last_child(&fake));
    testrun(NULL == ov_xml_node_next_sibling(&fake));
    testrun(NULL == ov_xml_node_prev_sibling(&fake));
    testrun(0 == ov_xml_node_child_count(&fake));
    testrun(NULL == ov_xml_node_parent(NULL));
    testrun(NULL == ov_xml_node_first_child(NULL));
    testrun(NULL == ov_xml_node_last_child(NULL));
    testrun(NULL == ov_xml_node_next_sibling(NULL));
    testrun(NULL == ov_xml_node_prev_sibling(NULL));
    testrun(0 == ov_xml_node_child_count(NULL));
    testrun(NULL == ov_xml_node_copy(&fake));
    testrun(NULL == ov_xml_node_copy(NULL));
    testrun(NULL == ov_xml_element_text(&fake));
    testrun(NULL == ov_xml_element_text(NULL));

    /* Not released as node either: fake is memory of the stack */
    testrun(NULL == ov_xml_node_free(&fake));
    testrun(NULL == ov_xml_node_free(NULL));

    ov_xml_node *elem = ov_xml_element_create("e");
    testrun(elem);
    testrun(elem == ov_xml_node_cast(elem));
    testrun(!ov_xml_node_append_child(elem, &fake));
    testrun(!ov_xml_node_append_child(&fake, elem));
    testrun(!ov_xml_node_remove_child(elem, &fake));
    testrun(!ov_xml_node_remove_child(&fake, elem));
    testrun(0 == ov_xml_node_child_count(elem));
    testrun(is_detached(elem));
    elem = ov_xml_node_free(elem);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_document_create(void) {

    ov_xml_node *doc = ov_xml_document_create();
    testrun(doc);
    testrun(doc == ov_xml_node_cast(doc));
    testrun(OV_XML_DOCUMENT == ov_xml_node_get_type(doc));
    testrun(ov_xml_node_is_document(doc));
    testrun(!ov_xml_node_is_element(doc));
    testrun(!ov_xml_node_is_text(doc));
    testrun(!ov_xml_node_is_cdata(doc));
    testrun(!ov_xml_node_is_comment(doc));
    testrun(!ov_xml_node_is_pi(doc));

    testrun(NULL == ov_xml_node_get_name(doc));
    testrun(NULL == ov_xml_node_get_value(doc));
    testrun(is_detached(doc));
    testrun(children_are(doc, 0, NULL));
    testrun(NULL == ov_xml_document_root(doc));
    testrun(NULL == ov_xml_document_get_version(doc));
    testrun(NULL == ov_xml_document_get_encoding(doc));
    testrun(-1 == ov_xml_document_get_standalone(doc));

    /* A document has no value and no attributes */
    testrun(!ov_xml_node_set_value(doc, "x"));
    testrun(NULL == ov_xml_node_get_value(doc));
    testrun(!ov_xml_element_set_attribute(doc, "a", "1"));
    testrun(0 == ov_xml_element_attribute_count(doc));

    testrun(NULL == ov_xml_node_free(doc));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_parse_out_of_memory(void) {

    /* Each allocation of the tree fails once while a document is parsed
     * which the tree accepts: "out of memory" each time, whatever errno
     * says. It was taken from errno after the constructor had returned. */

    /* <b> has attributes enough to get an index of them: its dict is
     * created and filled while the document is parsed */
    const char *xml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                      "<a x=\"1\" y=\"2\">text<!--c--><?p d?>"
                      "<![CDATA[x]]><b a1=\"1\" a2=\"2\" a3=\"3\" a4=\"4\" "
                      "a5=\"5\" a6=\"6\" a7=\"7\" a8=\"8\" a9=\"9\" "
                      "a10=\"10\"/></a>";

    // how many allocations it takes
    calloc_fails_at = 0;
    calloc_calls = 0;

    ov_xml_error err = {0};
    ov_xml_node *doc =
        ov_xml_parse(xml, strlen(xml), ov_xml_config_default(), &err);
    testrun(doc);
    testrun(!ov_xml_i_alloc_failed());

    ov_xml_node *b = ov_xml_element_find_path(doc, "a/b");
    testrun(b && b->attr_index);
    testrun(10 == ov_dict_count(b->attr_index));

    doc = ov_xml_node_free(doc);

    size_t allocations = calloc_calls;
    testrun(40 < allocations);

    for (size_t n = 1; n <= allocations; n++) {

        calloc_fails_at = n;
        calloc_calls = 0;
        errno = (0 == (n % 2)) ? 0 : EINVAL;

        memset(&err, 0, sizeof(err));
        doc = ov_xml_parse(xml, strlen(xml), ov_xml_config_default(), &err);

        calloc_fails_at = 0;

        testrun(NULL == doc);
        testrun(OV_XML_ERR_MEMORY == err.code);
        testrun(0 != strstr(err.message, "emory"));
    }

    // one more than it takes: nothing fails
    calloc_fails_at = allocations + 1;
    calloc_calls = 0;
    doc = ov_xml_parse(xml, strlen(xml), ov_xml_config_default(), &err);
    calloc_fails_at = 0;
    testrun(doc);
    doc = ov_xml_node_free(doc);

    /* Refused by the tree, not for lack of memory, with an ENOMEM left by
     * whoever: no allocation failed */
    ov_xml_i_alloc_failed_reset();
    errno = ENOMEM;
    testrun(NULL == ov_xml_element_create("1"));
    testrun(NULL == ov_xml_pi_create("xml", "d"));
    testrun(!ov_xml_i_alloc_failed());
    errno = 0;

    // and the flag stays until it is reset
    calloc_fails_at = 1;
    calloc_calls = 0;
    testrun(NULL == ov_xml_text_create("t"));
    calloc_fails_at = 0;
    testrun(ov_xml_i_alloc_failed());

    ov_xml_node *text = ov_xml_text_create("t");
    testrun(text);
    testrun(ov_xml_i_alloc_failed());
    text = ov_xml_node_free(text);

    ov_xml_i_alloc_failed_reset();
    testrun(!ov_xml_i_alloc_failed());

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_element_create(void) {

    ov_xml_node *elem = ov_xml_element_create("name");
    testrun(elem);
    testrun(OV_XML_ELEMENT == ov_xml_node_get_type(elem));
    testrun(ov_xml_node_is_element(elem));
    testrun(!ov_xml_node_is_document(elem));
    testrun(!ov_xml_node_is_text(elem));
    testrun(0 == strcmp("name", ov_xml_node_get_name(elem)));
    testrun(NULL == ov_xml_node_get_value(elem));
    testrun(is_detached(elem));
    testrun(children_are(elem, 0, NULL));
    testrun(0 == ov_xml_element_attribute_count(elem));

    /* An element has no value */
    testrun(!ov_xml_node_set_value(elem, "x"));
    testrun(NULL == ov_xml_node_get_value(elem));
    elem = ov_xml_node_free(elem);

    /* The name is copied */
    char name[] = "copied";
    elem = ov_xml_element_create(name);
    testrun(elem);
    name[0] = 'X';
    testrun(0 == strcmp("copied", ov_xml_node_get_name(elem)));
    testrun(name != ov_xml_node_get_name(elem));
    elem = ov_xml_node_free(elem);

    const char *valid[] = {"a", "_a", ":a", "a:b", "a-b.c_d1", "xml", "XML",
                           "\xC3\xBCr",
                           "\xE4\xB8\xAD\xE6\x96\x87"};

    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {
        elem = ov_xml_element_create(valid[i]);
        testrun(elem);
        testrun(0 == strcmp(valid[i], ov_xml_node_get_name(elem)));
        elem = ov_xml_node_free(elem);
    }

    /* Whatever would break the tag written by the serializer */
    const char *invalid[] = {"",        " ",      "1a",       "-a",
                             ".a",      "a b",    "a>",       "a/",
                             "a><b",    "a x='1'", "a\n",     "<a",
                             "a&amp;",  "a\x01",  "a\xFF",    "\xC3",
                             "a\xED\xA0\x80"};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
        testrun(NULL == ov_xml_element_create(invalid[i]));

    testrun(NULL == ov_xml_element_create(NULL));

    /* A long name: no limit at this interface */
    char longer[5001];
    memset(longer, 'n', sizeof(longer) - 1);
    longer[sizeof(longer) - 1] = 0;
    elem = ov_xml_element_create(longer);
    testrun(elem);
    testrun(0 == strcmp(longer, ov_xml_node_get_name(elem)));
    elem = ov_xml_node_free(elem);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_text_create(void) {

    ov_xml_node *text = ov_xml_text_create("some <text> & \"more\"\n");
    testrun(text);
    testrun(OV_XML_TEXT == ov_xml_node_get_type(text));
    testrun(ov_xml_node_is_text(text));
    testrun(!ov_xml_node_is_cdata(text));
    testrun(NULL == ov_xml_node_get_name(text));
    testrun(0 == strcmp("some <text> & \"more\"\n", ov_xml_node_get_value(text)));
    testrun(is_detached(text));
    testrun(children_are(text, 0, NULL));

    /* Text has no attributes and no children */
    testrun(!ov_xml_element_set_attribute(text, "a", "1"));
    testrun(NULL == ov_xml_element_get_attribute(text, "a"));
    testrun(0 == ov_xml_element_attribute_count(text));
    text = ov_xml_node_free(text);

    /* No text is empty text. "]]>", "--" and "?>" are escaped or plain */
    const char *valid[] = {NULL, "", " ", "]]>", "--", "-", "?>", "\t\r\n",
                           "\xE2\x82\xAC", "\xF4\x8F\xBF\xBF"};

    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {
        text = ov_xml_text_create(valid[i]);
        testrun(text);
        testrun(0 ==
                strcmp(valid[i] ? valid[i] : "", ov_xml_node_get_value(text)));
        text = ov_xml_node_free(text);
    }

    testrun(NULL == ov_xml_text_create("\x01"));
    testrun(NULL == ov_xml_text_create("a\x0B"));
    testrun(NULL == ov_xml_text_create("a\x1F" "b"));
    testrun(NULL == ov_xml_text_create("\xEF\xBF\xBE"));
    testrun(NULL == ov_xml_text_create("\xFF"));
    testrun(NULL == ov_xml_text_create("a\xC3"));
    testrun(NULL == ov_xml_text_create("\xED\xA0\x80"));

    /* The value is copied */
    char value[] = "copied";
    text = ov_xml_text_create(value);
    testrun(text);
    value[0] = 'X';
    testrun(0 == strcmp("copied", ov_xml_node_get_value(text)));
    text = ov_xml_node_free(text);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_cdata_create(void) {

    ov_xml_node *cdata = ov_xml_cdata_create("<raw> & ]] > ]>");
    testrun(cdata);
    testrun(OV_XML_CDATA == ov_xml_node_get_type(cdata));
    testrun(ov_xml_node_is_cdata(cdata));
    testrun(!ov_xml_node_is_text(cdata));
    testrun(NULL == ov_xml_node_get_name(cdata));
    testrun(0 == strcmp("<raw> & ]] > ]>", ov_xml_node_get_value(cdata)));
    testrun(is_detached(cdata));
    cdata = ov_xml_node_free(cdata);

    cdata = ov_xml_cdata_create(NULL);
    testrun(cdata);
    testrun(0 == strcmp("", ov_xml_node_get_value(cdata)));
    cdata = ov_xml_node_free(cdata);

    cdata = ov_xml_cdata_create("");
    testrun(cdata);
    testrun(0 == strcmp("", ov_xml_node_get_value(cdata)));
    cdata = ov_xml_node_free(cdata);

    /* The end of a section cannot be content of it */
    testrun(NULL == ov_xml_cdata_create("]]>"));
    testrun(NULL == ov_xml_cdata_create("a]]>b"));
    testrun(NULL == ov_xml_cdata_create("]]]>"));
    testrun(NULL == ov_xml_cdata_create("\x01"));
    testrun(NULL == ov_xml_cdata_create("\xFF"));
    testrun(NULL == ov_xml_cdata_create("\xEF\xBF\xBF"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_comment_create(void) {

    ov_xml_node *comment = ov_xml_comment_create(" a - b <c> & ]]> ?> ");
    testrun(comment);
    testrun(OV_XML_COMMENT == ov_xml_node_get_type(comment));
    testrun(ov_xml_node_is_comment(comment));
    testrun(NULL == ov_xml_node_get_name(comment));
    testrun(0 == strcmp(" a - b <c> & ]]> ?> ", ov_xml_node_get_value(comment)));
    testrun(is_detached(comment));
    comment = ov_xml_node_free(comment);

    const char *valid[] = {NULL, "", "-a", "a-b", "- - ", " - ", ">", "->"};

    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {
        comment = ov_xml_comment_create(valid[i]);
        testrun(comment);
        testrun(0 == strcmp(valid[i] ? valid[i] : "",
                            ov_xml_node_get_value(comment)));
        comment = ov_xml_node_free(comment);
    }

    /* No "--" within and no '-' at the end: "--->" */
    testrun(NULL == ov_xml_comment_create("--"));
    testrun(NULL == ov_xml_comment_create("a--b"));
    testrun(NULL == ov_xml_comment_create("-->"));
    testrun(NULL == ov_xml_comment_create("--><x/><!--"));
    testrun(NULL == ov_xml_comment_create("-"));
    testrun(NULL == ov_xml_comment_create("a-"));
    testrun(NULL == ov_xml_comment_create("\x01"));
    testrun(NULL == ov_xml_comment_create("\xFF"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_pi_create(void) {

    ov_xml_node *pi = ov_xml_pi_create("target", "some data ? > <x> &");
    testrun(pi);
    testrun(OV_XML_PI == ov_xml_node_get_type(pi));
    testrun(ov_xml_node_is_pi(pi));
    testrun(0 == strcmp("target", ov_xml_node_get_name(pi)));
    testrun(0 == strcmp("some data ? > <x> &", ov_xml_node_get_value(pi)));
    testrun(is_detached(pi));
    testrun(children_are(pi, 0, NULL));
    pi = ov_xml_node_free(pi);

    /* No data is empty data */
    pi = ov_xml_pi_create("t", NULL);
    testrun(pi);
    testrun(0 == strcmp("t", ov_xml_node_get_name(pi)));
    testrun(0 == strcmp("", ov_xml_node_get_value(pi)));
    pi = ov_xml_node_free(pi);

    pi = ov_xml_pi_create("xml-stylesheet", "");
    testrun(pi);
    testrun(0 == strcmp("xml-stylesheet", ov_xml_node_get_name(pi)));
    testrun(0 == strcmp("", ov_xml_node_get_value(pi)));
    pi = ov_xml_node_free(pi);

    pi = ov_xml_pi_create("xmlx", "?");
    testrun(pi);
    pi = ov_xml_node_free(pi);

    /* The target is a name, but not "xml" in any case */
    testrun(NULL == ov_xml_pi_create(NULL, "d"));
    testrun(NULL == ov_xml_pi_create(NULL, NULL));
    testrun(NULL == ov_xml_pi_create("", "d"));
    testrun(NULL == ov_xml_pi_create("1t", "d"));
    testrun(NULL == ov_xml_pi_create("t t", "d"));
    testrun(NULL == ov_xml_pi_create("t?>", "d"));
    testrun(NULL == ov_xml_pi_create("xml", "d"));
    testrun(NULL == ov_xml_pi_create("XML", "d"));
    testrun(NULL == ov_xml_pi_create("xMl", NULL));

    /* The data does not end the instruction */
    testrun(NULL == ov_xml_pi_create("t", "?>"));
    testrun(NULL == ov_xml_pi_create("t", "a?>b"));
    testrun(NULL == ov_xml_pi_create("t", "\x01"));
    testrun(NULL == ov_xml_pi_create("t", "\xFF"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_node_set_value(void) {

    ov_xml_node *text = ov_xml_text_create("old");
    ov_xml_node *cdata = ov_xml_cdata_create("old");
    ov_xml_node *comment = ov_xml_comment_create("old");
    ov_xml_node *pi = ov_xml_pi_create("t", "old");
    testrun(text && cdata && comment && pi);

    ov_xml_node *nodes[] = {text, cdata, comment, pi};

    for (size_t i = 0; i < 4; i++) {

        testrun(ov_xml_node_set_value(nodes[i], "new value"));
        testrun(0 == strcmp("new value", ov_xml_node_get_value(nodes[i])));

        /* The value is copied */
        char value[] = "copied";
        testrun(ov_xml_node_set_value(nodes[i], value));
        value[0] = 'X';
        testrun(0 == strcmp("copied", ov_xml_node_get_value(nodes[i])));

        /* Its own value */
        testrun(ov_xml_node_set_value(nodes[i], "same"));
        testrun(ov_xml_node_set_value(nodes[i], "same"));
        testrun(0 == strcmp("same", ov_xml_node_get_value(nodes[i])));

        /* Refused: the value stays */
        testrun(!ov_xml_node_set_value(nodes[i], "\x01"));
        testrun(!ov_xml_node_set_value(nodes[i], "\xFF"));
        testrun(!ov_xml_node_set_value(nodes[i], "a\xEF\xBF\xBE"));
        testrun(0 == strcmp("same", ov_xml_node_get_value(nodes[i])));

        /* No value is an empty value */
        testrun(ov_xml_node_set_value(nodes[i], NULL));
        testrun(0 == strcmp("", ov_xml_node_get_value(nodes[i])));
        testrun(ov_xml_node_set_value(nodes[i], "kept"));
        testrun(ov_xml_node_set_value(nodes[i], ""));
        testrun(0 == strcmp("", ov_xml_node_get_value(nodes[i])));
        testrun(ov_xml_node_set_value(nodes[i], "kept"));
    }

    /* What each kind cannot contain, the other kinds can */
    testrun(ov_xml_node_set_value(text, "]]> -- ?> -"));
    testrun(0 == strcmp("]]> -- ?> -", ov_xml_node_get_value(text)));

    testrun(!ov_xml_node_set_value(cdata, "a]]>b"));
    testrun(0 == strcmp("kept", ov_xml_node_get_value(cdata)));
    testrun(ov_xml_node_set_value(cdata, "-- ?> ]] > -"));

    testrun(!ov_xml_node_set_value(comment, "a--b"));
    testrun(!ov_xml_node_set_value(comment, "a-"));
    testrun(!ov_xml_node_set_value(comment, "-"));
    testrun(0 == strcmp("kept", ov_xml_node_get_value(comment)));
    testrun(ov_xml_node_set_value(comment, "]]> ?> - a"));

    testrun(!ov_xml_node_set_value(pi, "a?>b"));
    testrun(0 == strcmp("kept", ov_xml_node_get_value(pi)));
    testrun(ov_xml_node_set_value(pi, "]]> -- ? > -"));
    testrun(0 == strcmp("t", ov_xml_node_get_name(pi)));

    /* Documents and elements have no value */
    ov_xml_node *doc = ov_xml_document_create();
    ov_xml_node *elem = ov_xml_element_create("e");
    testrun(!ov_xml_node_set_value(doc, "x"));
    testrun(!ov_xml_node_set_value(elem, "x"));
    testrun(!ov_xml_node_set_value(doc, NULL));
    testrun(!ov_xml_node_set_value(elem, NULL));
    testrun(NULL == ov_xml_node_get_value(doc));
    testrun(NULL == ov_xml_node_get_value(elem));
    testrun(0 == strcmp("e", ov_xml_node_get_name(elem)));

    /* The value of a node within a tree: the tree stays as it is */
    testrun(ov_xml_node_append_child(elem, text));
    testrun(ov_xml_node_append_child(elem, cdata));
    testrun(ov_xml_node_set_value(text, "in tree"));
    testrun(children_are(elem, 2, (ov_xml_node *[]){text, cdata}));
    testrun(0 == strcmp("in tree", ov_xml_node_get_value(text)));

    doc = ov_xml_node_free(doc);
    elem = ov_xml_node_free(elem);
    comment = ov_xml_node_free(comment);
    pi = ov_xml_node_free(pi);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_document_set_declaration(void) {

    ov_xml_node *doc = ov_xml_document_create();
    testrun(doc);

    testrun(ov_xml_document_set_declaration(doc, "1.0", "UTF-8", 1));
    testrun(0 == strcmp("1.0", ov_xml_document_get_version(doc)));
    testrun(0 == strcmp("UTF-8", ov_xml_document_get_encoding(doc)));
    testrun(1 == ov_xml_document_get_standalone(doc));
    testrun(doc->doc.has_declaration);

    /* Replaced as a whole: no encoding, standalone not given */
    testrun(ov_xml_document_set_declaration(doc, "1.1", NULL, -1));
    testrun(0 == strcmp("1.1", ov_xml_document_get_version(doc)));
    testrun(NULL == ov_xml_document_get_encoding(doc));
    testrun(-1 == ov_xml_document_get_standalone(doc));

    /* An empty encoding is no encoding */
    testrun(ov_xml_document_set_declaration(doc, "1.0", "", 0));
    testrun(0 == strcmp("1.0", ov_xml_document_get_version(doc)));
    testrun(NULL == ov_xml_document_get_encoding(doc));
    testrun(0 == ov_xml_document_get_standalone(doc));

    /* The encoding is kept as given */
    const char *encodings[] = {"UTF-8", "utf-8", "UTF8", "utf8",
                               "US-ASCII", "ascii"};
    for (size_t i = 0; i < sizeof(encodings) / sizeof(encodings[0]); i++) {
        testrun(ov_xml_document_set_declaration(doc, "1.0", encodings[i], -1));
        testrun(0 == strcmp(encodings[i], ov_xml_document_get_encoding(doc)));
    }

    /* The strings are copied */
    char version[] = "1.0";
    char encoding[] = "UTF-8";
    testrun(ov_xml_document_set_declaration(doc, version, encoding, 1));
    version[2] = '9';
    encoding[0] = 'X';
    testrun(0 == strcmp("1.0", ov_xml_document_get_version(doc)));
    testrun(0 == strcmp("UTF-8", ov_xml_document_get_encoding(doc)));

    /* Refused: the declaration set before stays as it is */
    testrun(!ov_xml_document_set_declaration(doc, NULL, "ASCII", 0));
    testrun(!ov_xml_document_set_declaration(doc, "", "ASCII", 0));
    testrun(!ov_xml_document_set_declaration(doc, "1", "ASCII", 0));
    testrun(!ov_xml_document_set_declaration(doc, "1.x", "ASCII", 0));
    testrun(!ov_xml_document_set_declaration(doc, "3.0", "ASCII", 0));
    testrun(!ov_xml_document_set_declaration(doc, "1.1", "UTF-16", 0));
    testrun(!ov_xml_document_set_declaration(doc, "1.1", " ", 0));
    testrun(!ov_xml_document_set_declaration(doc, "1.1", "ASCII", 2));
    testrun(!ov_xml_document_set_declaration(doc, "1.1", "ASCII", -2));
    testrun(!ov_xml_document_set_declaration(doc, "1.1", "ASCII", INT32_MAX));
    testrun(!ov_xml_document_set_declaration(doc, "1.1", "ASCII", INT32_MIN));
    testrun(0 == strcmp("1.0", ov_xml_document_get_version(doc)));
    testrun(0 == strcmp("UTF-8", ov_xml_document_get_encoding(doc)));
    testrun(1 == ov_xml_document_get_standalone(doc));

    /* Only a document has a declaration */
    ov_xml_node *elem = ov_xml_element_create("e");
    ov_xml_node *text = ov_xml_text_create("t");
    testrun(!ov_xml_document_set_declaration(elem, "1.0", "UTF-8", 1));
    testrun(!ov_xml_document_set_declaration(text, "1.0", "UTF-8", 1));
    testrun(!ov_xml_document_set_declaration(NULL, "1.0", "UTF-8", 1));
    testrun(NULL == ov_xml_document_get_version(elem));
    testrun(NULL == ov_xml_document_get_encoding(elem));
    testrun(-1 == ov_xml_document_get_standalone(elem));
    testrun(NULL == ov_xml_document_get_version(NULL));
    testrun(NULL == ov_xml_document_get_encoding(NULL));
    testrun(-1 == ov_xml_document_get_standalone(NULL));
    testrun(NULL == ov_xml_document_root(elem));
    testrun(NULL == ov_xml_document_root(NULL));

    elem = ov_xml_node_free(elem);
    text = ov_xml_node_free(text);
    doc = ov_xml_node_free(doc);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_node_append_child(void) {

    ov_xml_node *root = ov_xml_element_create("root");
    ov_xml_node *a = ov_xml_element_create("a");
    ov_xml_node *b = ov_xml_text_create("b");
    ov_xml_node *c = ov_xml_cdata_create("c");
    ov_xml_node *d = ov_xml_comment_create("d");
    ov_xml_node *e = ov_xml_pi_create("e", NULL);
    testrun(root && a && b && c && d && e);

    /* An element takes every kind of node but a document, in order */
    testrun(ov_xml_node_append_child(root, a));
    testrun(children_are(root, 1, (ov_xml_node *[]){a}));

    testrun(ov_xml_node_append_child(root, b));
    testrun(children_are(root, 2, (ov_xml_node *[]){a, b}));

    testrun(ov_xml_node_append_child(root, c));
    testrun(ov_xml_node_append_child(root, d));
    testrun(ov_xml_node_append_child(root, e));
    testrun(children_are(root, 5, (ov_xml_node *[]){a, b, c, d, e}));
    testrun(is_detached(root));

    /* A node which has a parent is not taken: not by its own parent, not
     * by another one. It stays where it is */
    ov_xml_node *other = ov_xml_element_create("other");
    testrun(other);
    testrun(!ov_xml_node_append_child(root, c));
    testrun(!ov_xml_node_append_child(other, c));
    testrun(!ov_xml_node_append_child(a, c));
    testrun(children_are(root, 5, (ov_xml_node *[]){a, b, c, d, e}));
    testrun(children_are(other, 0, NULL));
    testrun(children_are(a, 0, NULL));

    /* No node is its own child, no ancestor the child of a descendant */
    ov_xml_node *deep = ov_xml_element_create("deep");
    ov_xml_node *deeper = ov_xml_element_create("deeper");
    testrun(ov_xml_node_append_child(a, deep));
    testrun(ov_xml_node_append_child(deep, deeper));

    testrun(!ov_xml_node_append_child(root, root));
    testrun(!ov_xml_node_append_child(a, a));
    testrun(!ov_xml_node_append_child(a, root));
    testrun(!ov_xml_node_append_child(deep, root));
    testrun(!ov_xml_node_append_child(deeper, root));
    testrun(!ov_xml_node_append_child(deeper, a));
    testrun(!ov_xml_node_append_child(deeper, deep));
    testrun(is_detached(root));
    testrun(children_are(root, 5, (ov_xml_node *[]){a, b, c, d, e}));
    testrun(children_are(a, 1, (ov_xml_node *[]){deep}));
    testrun(children_are(deep, 1, (ov_xml_node *[]){deeper}));
    testrun(children_are(deeper, 0, NULL));

    /* The root of another tree is taken with its tree */
    testrun(ov_xml_node_append_child(other, root));
    testrun(children_are(other, 1, (ov_xml_node *[]){root}));
    testrun(children_are(root, 5, (ov_xml_node *[]){a, b, c, d, e}));
    testrun(!ov_xml_node_append_child(deeper, other));

    /* Only documents and elements have children */
    ov_xml_node *leafs[] = {b, c, d, e};
    for (size_t i = 0; i < 4; i++) {
        ov_xml_node *child = ov_xml_element_create("child");
        testrun(child);
        testrun(!ov_xml_node_append_child(leafs[i], child));
        testrun(is_detached(child));
        testrun(children_are(leafs[i], 0, NULL));
        child = ov_xml_node_free(child);
    }

    /* A document is no child */
    ov_xml_node *doc = ov_xml_document_create();
    testrun(doc);
    testrun(!ov_xml_node_append_child(other, doc));
    testrun(!ov_xml_node_append_child(doc, doc));
    testrun(is_detached(doc));

    testrun(!ov_xml_node_append_child(NULL, NULL));
    testrun(!ov_xml_node_append_child(other, NULL));
    testrun(!ov_xml_node_append_child(NULL, doc));

    /* Nothing was changed by what was refused */
    testrun(children_are(other, 1, (ov_xml_node *[]){root}));
    testrun(children_are(doc, 0, NULL));

    /* The document takes the whole tree: everything is released with it */
    testrun(ov_xml_node_append_child(doc, other));
    testrun(other == ov_xml_document_root(doc));
    testrun(doc == ov_xml_node_parent(other));

    doc = ov_xml_node_free(doc);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_document_children(void) {

    ov_xml_node *doc = ov_xml_document_create();
    testrun(doc);

    /* Comments and instructions in front of and behind the one root */
    ov_xml_node *c1 = ov_xml_comment_create("c1");
    ov_xml_node *p1 = ov_xml_pi_create("p1", NULL);
    ov_xml_node *root = ov_xml_element_create("root");
    ov_xml_node *c2 = ov_xml_comment_create("c2");
    ov_xml_node *p2 = ov_xml_pi_create("p2", NULL);

    testrun(NULL == ov_xml_document_root(doc));
    testrun(ov_xml_node_append_child(doc, c1));
    testrun(ov_xml_node_append_child(doc, p1));
    testrun(NULL == ov_xml_document_root(doc));
    testrun(ov_xml_node_append_child(doc, root));
    testrun(root == ov_xml_document_root(doc));
    testrun(ov_xml_node_append_child(doc, c2));
    testrun(ov_xml_node_append_child(doc, p2));
    testrun(children_are(doc, 5, (ov_xml_node *[]){c1, p1, root, c2, p2}));
    testrun(root == ov_xml_document_root(doc));

    /* No second element, no text, no CDATA */
    ov_xml_node *second = ov_xml_element_create("second");
    ov_xml_node *text = ov_xml_text_create(" ");
    ov_xml_node *cdata = ov_xml_cdata_create("c");

    testrun(!ov_xml_node_append_child(doc, second));
    testrun(!ov_xml_node_append_child(doc, text));
    testrun(!ov_xml_node_append_child(doc, cdata));
    testrun(is_detached(second));
    testrun(is_detached(text));
    testrun(is_detached(cdata));
    testrun(children_are(doc, 5, (ov_xml_node *[]){c1, p1, root, c2, p2}));

    /* The root takes them */
    testrun(ov_xml_node_append_child(root, second));
    testrun(ov_xml_node_append_child(root, text));
    testrun(ov_xml_node_append_child(root, cdata));
    testrun(children_are(root, 3, (ov_xml_node *[]){second, text, cdata}));

    /* Without its root the document takes another one, at the end */
    testrun(ov_xml_node_remove_child(doc, root));
    testrun(NULL == ov_xml_document_root(doc));
    testrun(children_are(doc, 4, (ov_xml_node *[]){c1, p1, c2, p2}));

    ov_xml_node *replacement = ov_xml_element_create("replacement");
    testrun(ov_xml_node_append_child(doc, replacement));
    testrun(replacement == ov_xml_document_root(doc));
    testrun(children_are(doc, 5,
                         (ov_xml_node *[]){c1, p1, c2, p2, replacement}));
    testrun(!ov_xml_node_append_child(doc, root));
    testrun(is_detached(root));

    root = ov_xml_node_free(root);
    doc = ov_xml_node_free(doc);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_node_remove_child(void) {

    ov_xml_node *root = ov_xml_element_create("root");
    ov_xml_node *n[5] = {0};

    for (size_t i = 0; i < 5; i++) {
        char name[8];
        snprintf(name, sizeof(name), "n%zu", i);
        n[i] = ov_xml_element_create(name);
        testrun(n[i]);
        testrun(ov_xml_node_append_child(root, n[i]));
    }

    ov_xml_node *grandchild = ov_xml_text_create("grandchild");
    testrun(ov_xml_node_append_child(n[2], grandchild));

    /* Not a child of this parent */
    ov_xml_node *stranger = ov_xml_element_create("stranger");
    testrun(!ov_xml_node_remove_child(root, stranger));
    testrun(!ov_xml_node_remove_child(root, grandchild));
    testrun(!ov_xml_node_remove_child(n[0], n[1]));
    testrun(!ov_xml_node_remove_child(n[2], root));
    testrun(!ov_xml_node_remove_child(root, root));
    testrun(!ov_xml_node_remove_child(NULL, n[0]));
    testrun(!ov_xml_node_remove_child(root, NULL));
    testrun(!ov_xml_node_remove_child(NULL, NULL));
    testrun(children_are(root, 5,
                         (ov_xml_node *[]){n[0], n[1], n[2], n[3], n[4]}));
    testrun(children_are(n[2], 1, (ov_xml_node *[]){grandchild}));

    /* From the middle: the child keeps its own children */
    testrun(ov_xml_node_remove_child(root, n[2]));
    testrun(is_detached(n[2]));
    testrun(children_are(n[2], 1, (ov_xml_node *[]){grandchild}));
    testrun(children_are(root, 4, (ov_xml_node *[]){n[0], n[1], n[3], n[4]}));

    /* Not twice */
    testrun(!ov_xml_node_remove_child(root, n[2]));
    testrun(children_are(root, 4, (ov_xml_node *[]){n[0], n[1], n[3], n[4]}));

    /* The first, the last */
    testrun(ov_xml_node_remove_child(root, n[0]));
    testrun(is_detached(n[0]));
    testrun(children_are(root, 3, (ov_xml_node *[]){n[1], n[3], n[4]}));

    testrun(ov_xml_node_remove_child(root, n[4]));
    testrun(is_detached(n[4]));
    testrun(children_are(root, 2, (ov_xml_node *[]){n[1], n[3]}));

    /* What was removed is appended again, at the end or somewhere else */
    testrun(ov_xml_node_append_child(root, n[0]));
    testrun(children_are(root, 3, (ov_xml_node *[]){n[1], n[3], n[0]}));
    testrun(ov_xml_node_append_child(n[3], n[4]));
    testrun(children_are(n[3], 1, (ov_xml_node *[]){n[4]}));
    testrun(ov_xml_node_append_child(n[4], n[2]));
    testrun(children_are(n[4], 1, (ov_xml_node *[]){n[2]}));
    testrun(children_are(n[2], 1, (ov_xml_node *[]){grandchild}));

    /* Up to the last one */
    testrun(ov_xml_node_remove_child(root, n[3]));
    testrun(ov_xml_node_remove_child(root, n[1]));
    testrun(children_are(root, 1, (ov_xml_node *[]){n[0]}));
    testrun(ov_xml_node_remove_child(root, n[0]));
    testrun(children_are(root, 0, NULL));
    testrun(!ov_xml_node_remove_child(root, n[0]));

    /* An empty parent takes children again */
    testrun(ov_xml_node_append_child(root, n[1]));
    testrun(children_are(root, 1, (ov_xml_node *[]){n[1]}));

    /* Whoever removed a node owns it */
    n[0] = ov_xml_node_free(n[0]);
    n[3] = ov_xml_node_free(n[3]);
    stranger = ov_xml_node_free(stranger);
    root = ov_xml_node_free(root);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_node_free(void) {

    testrun(NULL == ov_xml_node_free(NULL));

    /* Each kind of node on its own */
    testrun(NULL == ov_xml_node_free(ov_xml_document_create()));
    testrun(NULL == ov_xml_node_free(ov_xml_element_create("e")));
    testrun(NULL == ov_xml_node_free(ov_xml_text_create("t")));
    testrun(NULL == ov_xml_node_free(ov_xml_cdata_create("c")));
    testrun(NULL == ov_xml_node_free(ov_xml_comment_create("c")));
    testrun(NULL == ov_xml_node_free(ov_xml_pi_create("p", "d")));

    /* A node within a tree is taken out of it, with its subtree */
    ov_xml_node *root = ov_xml_element_create("root");
    ov_xml_node *n[5] = {0};

    for (size_t i = 0; i < 5; i++) {
        n[i] = ov_xml_element_create("n");
        testrun(n[i]);
        testrun(ov_xml_element_set_attribute(n[i], "a", "1"));
        testrun(ov_xml_node_append_child(n[i], ov_xml_text_create("text")));
        testrun(ov_xml_node_append_child(n[i], ov_xml_element_create("sub")));
        testrun(ov_xml_node_append_child(ov_xml_node_last_child(n[i]),
                                         ov_xml_cdata_create("deeper")));
        testrun(ov_xml_node_append_child(root, n[i]));
    }

    testrun(NULL == ov_xml_node_free(n[2]));
    testrun(children_are(root, 4, (ov_xml_node *[]){n[0], n[1], n[3], n[4]}));

    testrun(NULL == ov_xml_node_free(n[0]));
    testrun(children_are(root, 3, (ov_xml_node *[]){n[1], n[3], n[4]}));

    testrun(NULL == ov_xml_node_free(n[4]));
    testrun(children_are(root, 2, (ov_xml_node *[]){n[1], n[3]}));

    /* A leaf of a subtree */
    ov_xml_node *sub = ov_xml_node_last_child(n[1]);
    ov_xml_node *text = ov_xml_node_first_child(n[1]);
    testrun(NULL == ov_xml_node_free(ov_xml_node_first_child(sub)));
    testrun(children_are(sub, 0, NULL));
    testrun(children_are(n[1], 2, (ov_xml_node *[]){text, sub}));

    testrun(NULL == ov_xml_node_free(n[1]));
    testrun(NULL == ov_xml_node_free(n[3]));
    testrun(children_are(root, 0, NULL));

    /* The root of a document: the document takes another one then */
    ov_xml_node *doc = ov_xml_document_create();
    testrun(ov_xml_node_append_child(doc, root));
    testrun(NULL == ov_xml_node_free(root));
    testrun(children_are(doc, 0, NULL));
    testrun(NULL == ov_xml_document_root(doc));
    testrun(ov_xml_node_append_child(doc, ov_xml_element_create("again")));
    testrun(1 == ov_xml_node_child_count(doc));

    testrun(NULL == ov_xml_node_free(doc));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_node_free_deep_and_wide(void) {

    /* Deeper than any recursion could go: the tree is built from the leaf
     * up, each new element takes the tree so far as its only child */
    const size_t depth = 100000;

    ov_xml_node *top = ov_xml_text_create("leaf");
    testrun(top);

    ov_xml_node *middle = NULL;

    for (size_t i = 0; i < depth; i++) {

        ov_xml_node *parent = ov_xml_element_create("e");
        testrun(parent);
        testrun(ov_xml_element_set_attribute(parent, "a", "1"));
        testrun(ov_xml_node_append_child(parent, top));
        top = parent;

        if (depth / 2 == i)
            middle = parent;
    }

    size_t levels = 0;
    const ov_xml_node *node = top;
    while (ov_xml_node_is_element(node)) {
        levels++;
        node = ov_xml_node_first_child(node);
    }
    testrun(depth == levels);
    testrun(ov_xml_node_is_text(node));

    /* The lower half first, as subtree of a tree */
    ov_xml_node *above = ov_xml_node_parent(middle);
    testrun(above);
    testrun(NULL == ov_xml_node_free(middle));
    testrun(children_are(above, 0, NULL));

    levels = 0;
    node = top;
    while (ov_xml_node_is_element(node)) {
        levels++;
        node = ov_xml_node_first_child(node);
    }
    testrun(depth - (depth / 2 + 1) == levels);

    testrun(NULL == ov_xml_node_free(top));

    /* Wide: one parent, many children with children */
    const size_t width = 100000;

    ov_xml_node *doc = ov_xml_document_create();
    ov_xml_node *root = ov_xml_element_create("root");
    testrun(ov_xml_node_append_child(doc, root));

    for (size_t i = 0; i < width; i++) {

        ov_xml_node *child = ov_xml_element_create("child");
        testrun(child);
        testrun(ov_xml_element_set_attribute(child, "a", "1"));
        testrun(ov_xml_node_append_child(child, ov_xml_text_create("text")));
        testrun(ov_xml_node_append_child(root, child));
    }

    testrun(width == ov_xml_node_child_count(root));
    testrun(NULL == ov_xml_node_free(doc));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_attributes(void) {

    ov_xml_node *elem = ov_xml_element_create("e");
    testrun(elem);

    testrun(0 == ov_xml_element_attribute_count(elem));
    testrun(NULL == ov_xml_element_get_attribute(elem, "a"));
    testrun(!ov_xml_element_has_attribute(elem, "a"));
    testrun(!ov_xml_element_del_attribute(elem, "a"));
    testrun(attributes_are(elem, ""));

    /* Any text is a value: it is escaped when written */
    testrun(ov_xml_element_set_attribute(elem, "first", "1"));
    testrun(ov_xml_element_set_attribute(elem, "ns:second", "<\"'&>\n\t"));
    testrun(ov_xml_element_set_attribute(elem, "third", ""));
    testrun(ov_xml_element_set_attribute(elem, "fourth", NULL));
    testrun(ov_xml_element_set_attribute(elem, "\xC3\xBC", "\xE2\x82\xAC"));
    testrun(5 == ov_xml_element_attribute_count(elem));

    testrun(0 == strcmp("1", ov_xml_element_get_attribute(elem, "first")));
    testrun(0 == strcmp("<\"'&>\n\t",
                        ov_xml_element_get_attribute(elem, "ns:second")));
    testrun(0 == strcmp("", ov_xml_element_get_attribute(elem, "third")));
    testrun(0 == strcmp("", ov_xml_element_get_attribute(elem, "fourth")));
    testrun(0 == strcmp("\xE2\x82\xAC",
                        ov_xml_element_get_attribute(elem, "\xC3\xBC")));
    testrun(ov_xml_element_has_attribute(elem, "third"));
    testrun(ov_xml_element_has_attribute(elem, "fourth"));
    testrun(attributes_are(elem, "first=1;ns:second=<\"'&>\n\t;third=;"
                                 "fourth=;\xC3\xBC=\xE2\x82\xAC;"));

    /* Names are compared as a whole and with case */
    testrun(NULL == ov_xml_element_get_attribute(elem, "First"));
    testrun(NULL == ov_xml_element_get_attribute(elem, "firs"));
    testrun(NULL == ov_xml_element_get_attribute(elem, "first1"));
    testrun(NULL == ov_xml_element_get_attribute(elem, "second"));
    testrun(NULL == ov_xml_element_get_attribute(elem, ""));
    testrun(!ov_xml_element_has_attribute(elem, "FIRST"));
    testrun(!ov_xml_element_del_attribute(elem, "First"));
    testrun(!ov_xml_element_del_attribute(elem, ""));

    /* A new value keeps the place of the attribute */
    testrun(ov_xml_element_set_attribute(elem, "ns:second", "2"));
    testrun(ov_xml_element_set_attribute(elem, "first", "one"));
    testrun(ov_xml_element_set_attribute(elem, "third", NULL));
    testrun(5 == ov_xml_element_attribute_count(elem));
    testrun(attributes_are(elem, "first=one;ns:second=2;third=;fourth=;"
                                 "\xC3\xBC=\xE2\x82\xAC;"));

    /* Name and value are copied */
    char name[] = "copied";
    char value[] = "value";
    testrun(ov_xml_element_set_attribute(elem, name, value));
    name[0] = 'X';
    value[0] = 'X';
    testrun(0 == strcmp("value", ov_xml_element_get_attribute(elem, "copied")));
    testrun(NULL == ov_xml_element_get_attribute(elem, "Xopied"));
    testrun(ov_xml_element_del_attribute(elem, "copied"));

    /* Refused: nothing is added, nothing is changed */
    testrun(!ov_xml_element_set_attribute(elem, NULL, "v"));
    testrun(!ov_xml_element_set_attribute(elem, "", "v"));
    testrun(!ov_xml_element_set_attribute(elem, "1a", "v"));
    testrun(!ov_xml_element_set_attribute(elem, "a b", "v"));
    testrun(!ov_xml_element_set_attribute(elem, "a=", "v"));
    testrun(!ov_xml_element_set_attribute(elem, "a='1' b", "v"));
    testrun(!ov_xml_element_set_attribute(elem, "a\xFF", "v"));
    testrun(!ov_xml_element_set_attribute(elem, "new", "\x01"));
    testrun(!ov_xml_element_set_attribute(elem, "new", "\xFF"));
    testrun(!ov_xml_element_set_attribute(elem, "new", "\xEF\xBF\xBE"));
    testrun(!ov_xml_element_set_attribute(elem, "first", "\x01"));
    testrun(!ov_xml_element_set_attribute(NULL, "a", "v"));
    testrun(5 == ov_xml_element_attribute_count(elem));
    testrun(!ov_xml_element_has_attribute(elem, "new"));
    testrun(attributes_are(elem, "first=one;ns:second=2;third=;fourth=;"
                                 "\xC3\xBC=\xE2\x82\xAC;"));

    testrun(NULL == ov_xml_element_get_attribute(elem, NULL));
    testrun(NULL == ov_xml_element_get_attribute(NULL, "first"));
    testrun(!ov_xml_element_has_attribute(elem, NULL));
    testrun(!ov_xml_element_has_attribute(NULL, "first"));
    testrun(!ov_xml_element_del_attribute(elem, NULL));
    testrun(!ov_xml_element_del_attribute(NULL, "first"));
    testrun(0 == ov_xml_element_attribute_count(NULL));

    /* Delete from the middle, the head and the tail */
    testrun(ov_xml_element_del_attribute(elem, "third"));
    testrun(attributes_are(elem, "first=one;ns:second=2;fourth=;"
                                 "\xC3\xBC=\xE2\x82\xAC;"));
    testrun(!ov_xml_element_del_attribute(elem, "third"));

    testrun(ov_xml_element_del_attribute(elem, "first"));
    testrun(attributes_are(elem, "ns:second=2;fourth=;\xC3\xBC=\xE2\x82\xAC;"));

    testrun(ov_xml_element_del_attribute(elem, "\xC3\xBC"));
    testrun(attributes_are(elem, "ns:second=2;fourth=;"));

    /* What was deleted is added at the end */
    testrun(ov_xml_element_set_attribute(elem, "first", "again"));
    testrun(attributes_are(elem, "ns:second=2;fourth=;first=again;"));

    testrun(ov_xml_element_del_attribute(elem, "fourth"));
    testrun(ov_xml_element_del_attribute(elem, "ns:second"));
    testrun(ov_xml_element_del_attribute(elem, "first"));
    testrun(0 == ov_xml_element_attribute_count(elem));
    testrun(attributes_are(elem, ""));
    testrun(NULL == elem->attr_head);
    testrun(NULL == elem->attr_tail);

    /* An empty element takes attributes again */
    testrun(ov_xml_element_set_attribute(elem, "z", "26"));
    testrun(attributes_are(elem, "z=26;"));

    /* Only elements have attributes */
    ov_xml_node *others[] = {ov_xml_document_create(), ov_xml_text_create("t"),
                             ov_xml_cdata_create("c"),
                             ov_xml_comment_create("c"),
                             ov_xml_pi_create("p", "a='1'")};

    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {

        AttrLog log = {0};

        testrun(others[i]);
        testrun(!ov_xml_element_set_attribute(others[i], "a", "1"));
        testrun(NULL == ov_xml_element_get_attribute(others[i], "a"));
        testrun(!ov_xml_element_has_attribute(others[i], "a"));
        testrun(!ov_xml_element_del_attribute(others[i], "a"));
        testrun(0 == ov_xml_element_attribute_count(others[i]));
        testrun(!ov_xml_element_for_each_attribute(others[i], &log,
                                                   log_attribute));
        testrun(0 == log.calls);
        testrun(!ov_xml_element_set_attribute_raw(others[i], "a", 1, "1", 1));

        others[i] = ov_xml_node_free(others[i]);
    }

    elem = ov_xml_node_free(elem);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool delete_attribute(const char *name, const char *value,
                             void *userdata) {

    // b stays
    return ('b' == value[0]) || ov_xml_element_del_attribute(userdata, name);
}

/* The next attribute was read from the one which the callback had deleted */
int test_ov_xml_element_for_each_attribute_delete(void) {

    ov_xml_node *elem = ov_xml_element_create("e");
    testrun(ov_xml_element_set_attribute(elem, "k1", "a"));
    testrun(ov_xml_element_set_attribute(elem, "k2", "b"));
    testrun(ov_xml_element_set_attribute(elem, "k3", "c"));
    testrun(ov_xml_element_set_attribute(elem, "k4", "d"));

    testrun(ov_xml_element_for_each_attribute(elem, elem, delete_attribute));
    testrun(1 == ov_xml_element_attribute_count(elem));
    testrun(ov_xml_element_has_attribute(elem, "k2"));

    elem = ov_xml_node_free(elem);
    testrun(NULL == elem);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_element_for_each_attribute(void) {

    ov_xml_node *elem = ov_xml_element_create("e");
    testrun(elem);

    /* No attribute: no call, and that is no failure */
    AttrLog log = {0};
    testrun(ov_xml_element_for_each_attribute(elem, &log, log_attribute));
    testrun(0 == log.calls);

    testrun(ov_xml_element_set_attribute(elem, "a", "1"));
    testrun(ov_xml_element_set_attribute(elem, "b", "2"));
    testrun(ov_xml_element_set_attribute(elem, "c", "3"));
    testrun(ov_xml_element_set_attribute(elem, "d", "4"));

    log = (AttrLog){0};
    testrun(ov_xml_element_for_each_attribute(elem, &log, log_attribute));
    testrun(4 == log.calls);
    testrun(0 == strcmp("a=1;b=2;c=3;d=4;", log.text));

    /* Stopped by the callback: false, no call behind it */
    log = (AttrLog){.stop_at = 2};
    testrun(!ov_xml_element_for_each_attribute(elem, &log, log_attribute));
    testrun(2 == log.calls);
    testrun(0 == strcmp("a=1;b=2;", log.text));

    log = (AttrLog){.stop_at = 1};
    testrun(!ov_xml_element_for_each_attribute(elem, &log, log_attribute));
    testrun(1 == log.calls);

    /* Stopped at the last one is stopped */
    log = (AttrLog){.stop_at = 4};
    testrun(!ov_xml_element_for_each_attribute(elem, &log, log_attribute));
    testrun(4 == log.calls);

    testrun(!ov_xml_element_for_each_attribute(elem, &log, NULL));
    testrun(!ov_xml_element_for_each_attribute(NULL, &log, log_attribute));
    testrun(!ov_xml_element_for_each_attribute(NULL, NULL, NULL));

    elem = ov_xml_node_free(elem);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_attribute_index(void) {

    /* Up to IMPL_ATTR_INDEX_THRESHOLD attributes are searched in the list,
     * the index is built when one more is added. Everything behaves the
     * same with and without it. */
    ov_xml_node *elem = ov_xml_element_create("e");
    testrun(elem);

    char name[16];
    char value[16];
    char expected[512] = {0};

    for (size_t i = 0; i < IMPL_ATTR_INDEX_THRESHOLD; i++) {
        snprintf(name, sizeof(name), "a%zu", i);
        snprintf(value, sizeof(value), "%zu", i);
        testrun(ov_xml_element_set_attribute(elem, name, value));
        snprintf(expected + strlen(expected),
                 sizeof(expected) - strlen(expected), "%s=%s;", name, value);
    }

    testrun(IMPL_ATTR_INDEX_THRESHOLD == ov_xml_element_attribute_count(elem));
    testrun(NULL == elem->attr_index);
    testrun(attributes_are(elem, expected));

    /* A new value for an attribute which exists builds no index */
    testrun(ov_xml_element_set_attribute(elem, "a0", "0"));
    testrun(NULL == elem->attr_index);

    testrun(ov_xml_element_set_attribute(elem, "a8", "8"));
    testrun(NULL != elem->attr_index);
    testrun(9 == ov_xml_element_attribute_count(elem));
    testrun(9 == ov_dict_count(elem->attr_index));
    testrun(attributes_are(elem, "a0=0;a1=1;a2=2;a3=3;a4=4;a5=5;a6=6;a7=7;"
                                 "a8=8;"));

    for (size_t i = 0; i < 9; i++) {
        snprintf(name, sizeof(name), "a%zu", i);
        snprintf(value, sizeof(value), "%zu", i);
        testrun(0 == strcmp(value, ov_xml_element_get_attribute(elem, name)));
    }
    testrun(NULL == ov_xml_element_get_attribute(elem, "a9"));
    testrun(NULL == ov_xml_element_get_attribute(elem, "a"));
    testrun(NULL == ov_xml_element_get_attribute(elem, ""));

    /* A new value keeps the place, list and index show the same */
    testrun(ov_xml_element_set_attribute(elem, "a4", "four"));
    testrun(ov_xml_element_set_attribute(elem, "a0", "zero"));
    testrun(ov_xml_element_set_attribute(elem, "a8", "eight"));
    testrun(9 == ov_xml_element_attribute_count(elem));
    testrun(9 == ov_dict_count(elem->attr_index));
    testrun(0 == strcmp("four", ov_xml_element_get_attribute(elem, "a4")));
    testrun(attributes_are(elem, "a0=zero;a1=1;a2=2;a3=3;a4=four;a5=5;a6=6;"
                                 "a7=7;a8=eight;"));

    /* Delete from the middle, the head and the tail */
    testrun(ov_xml_element_del_attribute(elem, "a4"));
    testrun(!ov_xml_element_del_attribute(elem, "a4"));
    testrun(NULL == ov_xml_element_get_attribute(elem, "a4"));
    testrun(ov_xml_element_del_attribute(elem, "a0"));
    testrun(ov_xml_element_del_attribute(elem, "a8"));
    testrun(!ov_xml_element_del_attribute(elem, "unknown"));
    testrun(6 == ov_xml_element_attribute_count(elem));
    testrun(6 == ov_dict_count(elem->attr_index));
    testrun(attributes_are(elem, "a1=1;a2=2;a3=3;a5=5;a6=6;a7=7;"));

    /* Below the threshold again the index is kept and kept up to date */
    testrun(ov_xml_element_set_attribute(elem, "a4", "again"));
    testrun(7 == ov_dict_count(elem->attr_index));
    testrun(0 == strcmp("again", ov_xml_element_get_attribute(elem, "a4")));
    testrun(attributes_are(elem, "a1=1;a2=2;a3=3;a5=5;a6=6;a7=7;a4=again;"));

    /* Down to none and up again */
    const char *rest[] = {"a1", "a2", "a3", "a5", "a6", "a7", "a4"};
    for (size_t i = 0; i < 7; i++)
        testrun(ov_xml_element_del_attribute(elem, rest[i]));

    testrun(0 == ov_xml_element_attribute_count(elem));
    testrun(0 == ov_dict_count(elem->attr_index));
    testrun(NULL == elem->attr_head);
    testrun(NULL == elem->attr_tail);
    testrun(attributes_are(elem, ""));
    testrun(NULL == ov_xml_element_get_attribute(elem, "a1"));

    testrun(ov_xml_element_set_attribute(elem, "b", "2"));
    testrun(ov_xml_element_set_attribute(elem, "a", "1"));
    testrun(attributes_are(elem, "b=2;a=1;"));
    testrun(2 == ov_dict_count(elem->attr_index));

    elem = ov_xml_node_free(elem);

    /* Many attributes, each one found, the order kept */
    elem = ov_xml_element_create("e");
    testrun(elem);

    const size_t many = 2000;

    for (size_t i = 0; i < many; i++) {
        snprintf(name, sizeof(name), "n%zu", i);
        snprintf(value, sizeof(value), "v%zu", i);
        testrun(ov_xml_element_set_attribute(elem, name, value));
    }
    testrun(many == ov_xml_element_attribute_count(elem));

    size_t index = 0;
    for (XmlAttrEntry *e = elem->attr_head; e; e = ov_node_next(e)) {
        snprintf(name, sizeof(name), "n%zu", index);
        snprintf(value, sizeof(value), "v%zu", index);
        testrun(0 == strcmp(name, e->name));
        testrun(0 == strcmp(value, e->value));
        testrun(e->value == ov_xml_element_get_attribute(elem, name));
        index++;
    }
    testrun(many == index);

    /* Every second one deleted */
    for (size_t i = 0; i < many; i += 2) {
        snprintf(name, sizeof(name), "n%zu", i);
        testrun(ov_xml_element_del_attribute(elem, name));
    }
    testrun(many / 2 == ov_xml_element_attribute_count(elem));

    index = 1;
    for (XmlAttrEntry *e = elem->attr_head; e; e = ov_node_next(e)) {
        snprintf(name, sizeof(name), "n%zu", index);
        testrun(0 == strcmp(name, e->name));
        index += 2;
    }
    testrun(many + 1 == index);

    elem = ov_xml_node_free(elem);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_element_set_attribute_raw(void) {

    ov_xml_node *elem = ov_xml_element_create("e");
    testrun(elem);

    /* Name and value are taken by length, not up to a zero */
    testrun(ov_xml_element_set_attribute_raw(elem, "name-and-more", 4,
                                             "value-and-more", 5));
    testrun(1 == ov_xml_element_attribute_count(elem));
    testrun(0 == strcmp("value", ov_xml_element_get_attribute(elem, "name")));
    testrun(NULL == ov_xml_element_get_attribute(elem, "name-and-more"));

    /* The same name by length is the same attribute */
    testrun(ov_xml_element_set_attribute_raw(elem, "name!", 4, "other", 5));
    testrun(1 == ov_xml_element_attribute_count(elem));
    testrun(0 == strcmp("other", ov_xml_element_get_attribute(elem, "name")));

    /* No value and no length of it: an empty value */
    testrun(ov_xml_element_set_attribute_raw(elem, "empty", 5, NULL, 0));
    testrun(0 == strcmp("", ov_xml_element_get_attribute(elem, "empty")));
    testrun(ov_xml_element_set_attribute_raw(elem, "name", 4, "ignored", 0));
    testrun(0 == strcmp("", ov_xml_element_get_attribute(elem, "name")));
    testrun(attributes_are(elem, "name=;empty=;"));

    testrun(!ov_xml_element_set_attribute_raw(elem, NULL, 4, "v", 1));
    testrun(!ov_xml_element_set_attribute_raw(elem, "name", 0, "v", 1));
    testrun(!ov_xml_element_set_attribute_raw(NULL, "name", 4, "v", 1));
    testrun(attributes_are(elem, "name=;empty=;"));

    elem = ov_xml_node_free(elem);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_element_find_child(void) {

    ov_xml_node *doc = ov_xml_document_create();
    ov_xml_node *root = ov_xml_element_create("root");
    ov_xml_node *comment = ov_xml_comment_create("item");
    ov_xml_node *text = ov_xml_text_create("item");
    ov_xml_node *pi = ov_xml_pi_create("item", NULL);
    ov_xml_node *item1 = ov_xml_element_create("item");
    ov_xml_node *other = ov_xml_element_create("other");
    ov_xml_node *item2 = ov_xml_element_create("item");
    ov_xml_node *prefixed = ov_xml_element_create("ns:item");
    ov_xml_node *nested = ov_xml_element_create("nested");

    testrun(ov_xml_node_append_child(doc, ov_xml_comment_create("root")));
    testrun(ov_xml_node_append_child(doc, root));
    testrun(ov_xml_node_append_child(root, comment));
    testrun(ov_xml_node_append_child(root, text));
    testrun(ov_xml_node_append_child(root, pi));
    testrun(ov_xml_node_append_child(root, item1));
    testrun(ov_xml_node_append_child(root, other));
    testrun(ov_xml_node_append_child(root, item2));
    testrun(ov_xml_node_append_child(root, prefixed));
    testrun(ov_xml_node_append_child(item2, nested));

    /* The first element of that name: no text, comment or instruction */
    testrun(item1 == ov_xml_element_find_child(root, "item"));
    testrun(other == ov_xml_element_find_child(root, "other"));
    testrun(prefixed == ov_xml_element_find_child(root, "ns:item"));
    testrun(root == ov_xml_element_find_child(doc, "root"));
    testrun(nested == ov_xml_element_find_child(item2, "nested"));

    /* Direct children only, the whole name with case */
    testrun(NULL == ov_xml_element_find_child(root, "nested"));
    testrun(NULL == ov_xml_element_find_child(doc, "item"));
    testrun(NULL == ov_xml_element_find_child(root, "root"));
    testrun(NULL == ov_xml_element_find_child(root, "Item"));
    testrun(NULL == ov_xml_element_find_child(root, "ite"));
    testrun(NULL == ov_xml_element_find_child(root, "items"));
    testrun(NULL == ov_xml_element_find_child(root, "s:item"));
    testrun(NULL == ov_xml_element_find_child(root, ""));
    testrun(NULL == ov_xml_element_find_child(root, NULL));
    testrun(NULL == ov_xml_element_find_child(NULL, "item"));
    testrun(NULL == ov_xml_element_find_child(item1, "item"));
    testrun(NULL == ov_xml_element_find_child(text, "item"));
    testrun(NULL == ov_xml_element_find_child(comment, "item"));
    testrun(NULL == ov_xml_element_find_child(pi, "item"));

    /* All of them, in order */
    ov_list *list = ov_xml_element_find_children(root, "item");
    testrun(list);
    testrun(2 == ov_list_count(list));
    testrun(item1 == ov_list_get(list, 1));
    testrun(item2 == ov_list_get(list, 2));
    list = ov_list_free(list);

    /* The list holds the nodes, it does not own them */
    testrun(children_are(root, 7,
                         (ov_xml_node *[]){comment, text, pi, item1, other,
                                           item2, prefixed}));

    list = ov_xml_element_find_children(doc, "root");
    testrun(list);
    testrun(1 == ov_list_count(list));
    testrun(root == ov_list_get(list, 1));
    list = ov_list_free(list);

    /* None found: an empty list */
    list = ov_xml_element_find_children(root, "nested");
    testrun(list);
    testrun(0 == ov_list_count(list));
    list = ov_list_free(list);

    list = ov_xml_element_find_children(item1, "item");
    testrun(list);
    testrun(0 == ov_list_count(list));
    list = ov_list_free(list);

    testrun(NULL == ov_xml_element_find_children(root, ""));
    testrun(NULL == ov_xml_element_find_children(root, NULL));
    testrun(NULL == ov_xml_element_find_children(NULL, "item"));
    testrun(NULL == ov_xml_element_find_children(text, "item"));
    testrun(NULL == ov_xml_element_find_children(comment, "item"));
    testrun(NULL == ov_xml_element_find_children(pi, "item"));

    doc = ov_xml_node_free(doc);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_element_find_path(void) {

    /* <a><b><c/><c><d/></c></b><b><e/></b><bb/></a> */
    ov_xml_node *doc = ov_xml_document_create();
    ov_xml_node *a = ov_xml_element_create("a");
    ov_xml_node *b1 = ov_xml_element_create("b");
    ov_xml_node *b2 = ov_xml_element_create("b");
    ov_xml_node *bb = ov_xml_element_create("bb");
    ov_xml_node *c1 = ov_xml_element_create("c");
    ov_xml_node *c2 = ov_xml_element_create("c");
    ov_xml_node *d = ov_xml_element_create("d");
    ov_xml_node *e = ov_xml_element_create("e");
    ov_xml_node *text = ov_xml_text_create("b");

    testrun(ov_xml_node_append_child(doc, a));
    testrun(ov_xml_node_append_child(a, text));
    testrun(ov_xml_node_append_child(a, b1));
    testrun(ov_xml_node_append_child(a, b2));
    testrun(ov_xml_node_append_child(a, bb));
    testrun(ov_xml_node_append_child(b1, c1));
    testrun(ov_xml_node_append_child(b1, c2));
    testrun(ov_xml_node_append_child(c2, d));
    testrun(ov_xml_node_append_child(b2, e));

    testrun(a == ov_xml_element_find_path(doc, "a"));
    testrun(b1 == ov_xml_element_find_path(doc, "a/b"));
    testrun(c1 == ov_xml_element_find_path(doc, "a/b/c"));
    testrun(bb == ov_xml_element_find_path(doc, "a/bb"));

    /* From any element, relative to it */
    testrun(b1 == ov_xml_element_find_path(a, "b"));
    testrun(c1 == ov_xml_element_find_path(a, "b/c"));
    testrun(c1 == ov_xml_element_find_path(b1, "c"));
    testrun(d == ov_xml_element_find_path(c2, "d"));
    testrun(e == ov_xml_element_find_path(b2, "e"));

    /* Slashes in front and one at the end are ignored */
    testrun(a == ov_xml_element_find_path(doc, "/a"));
    testrun(b1 == ov_xml_element_find_path(doc, "///a/b"));
    testrun(b1 == ov_xml_element_find_path(doc, "a/b/"));
    testrun(c1 == ov_xml_element_find_path(a, "/b/c/"));

    /* Each step takes the first element of the name: no way into the
     * second "c" and the second "b" */
    testrun(NULL == ov_xml_element_find_path(doc, "a/b/c/d"));
    testrun(NULL == ov_xml_element_find_path(doc, "a/b/e"));

    /* Whole names with case, no step missing, nothing behind the end */
    testrun(NULL == ov_xml_element_find_path(doc, "b"));
    testrun(NULL == ov_xml_element_find_path(doc, "a/c"));
    testrun(NULL == ov_xml_element_find_path(doc, "A/b"));
    testrun(NULL == ov_xml_element_find_path(doc, "a/B"));
    testrun(NULL == ov_xml_element_find_path(doc, "a/b/c/x"));
    testrun(NULL == ov_xml_element_find_path(doc, "a/b/cc"));
    testrun(NULL == ov_xml_element_find_path(doc, "a/bbb"));
    testrun(NULL == ov_xml_element_find_path(a, "a"));
    testrun(NULL == ov_xml_element_find_path(a, "a/b"));

    /* No empty step, no path */
    testrun(NULL == ov_xml_element_find_path(doc, "a//b"));
    testrun(NULL == ov_xml_element_find_path(doc, "a/b//"));
    testrun(NULL == ov_xml_element_find_path(doc, ""));
    testrun(NULL == ov_xml_element_find_path(doc, "/"));
    testrun(NULL == ov_xml_element_find_path(doc, "//"));
    testrun(NULL == ov_xml_element_find_path(doc, NULL));
    testrun(NULL == ov_xml_element_find_path(NULL, "a"));

    /* Nothing below nodes without children */
    testrun(NULL == ov_xml_element_find_path(text, "b"));
    testrun(NULL == ov_xml_element_find_path(e, "e"));

    doc = ov_xml_node_free(doc);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_element_text(void) {

    ov_xml_node *elem = ov_xml_element_create("e");
    testrun(elem);

    /* No text: an empty string, not NULL */
    char *text = ov_xml_element_text(elem);
    testrun(text);
    testrun(0 == strcmp("", text));
    free(text);

    /* Text and CDATA of the direct children in order: nothing of comments,
     * instructions and child elements */
    ov_xml_node *child = ov_xml_element_create("child");
    testrun(ov_xml_node_append_child(child, ov_xml_text_create("NOT THIS")));

    testrun(ov_xml_node_append_child(elem, ov_xml_text_create("one ")));
    testrun(ov_xml_node_append_child(elem, ov_xml_comment_create("NOR THIS")));
    testrun(ov_xml_node_append_child(elem, ov_xml_cdata_create("<two> ")));
    testrun(ov_xml_node_append_child(elem, child));
    testrun(ov_xml_node_append_child(elem, ov_xml_pi_create("p", "NOR THIS")));
    testrun(ov_xml_node_append_child(elem, ov_xml_text_create("")));
    testrun(ov_xml_node_append_child(elem, ov_xml_text_create("&three")));

    text = ov_xml_element_text(elem);
    testrun(text);
    testrun(0 == strcmp("one <two> &three", text));

    /* The string is a copy of the caller */
    text[0] = 'X';
    free(text);
    testrun(0 == strcmp("one ", ov_xml_node_get_value(ov_xml_node_first_child(elem))));

    text = ov_xml_element_text(child);
    testrun(text);
    testrun(0 == strcmp("NOT THIS", text));
    free(text);

    /* A text or CDATA node itself */
    text = ov_xml_element_text(ov_xml_node_first_child(elem));
    testrun(text);
    testrun(0 == strcmp("one ", text));
    free(text);

    ov_xml_node *cdata = ov_xml_cdata_create("");
    text = ov_xml_element_text(cdata);
    testrun(text);
    testrun(0 == strcmp("", text));
    free(text);
    cdata = ov_xml_node_free(cdata);

    /* No text of documents, comments and instructions */
    ov_xml_node *doc = ov_xml_document_create();
    ov_xml_node *comment = ov_xml_comment_create("c");
    ov_xml_node *pi = ov_xml_pi_create("p", "d");

    testrun(ov_xml_node_append_child(doc, elem));
    testrun(NULL == ov_xml_element_text(doc));
    testrun(NULL == ov_xml_element_text(comment));
    testrun(NULL == ov_xml_element_text(pi));
    testrun(NULL == ov_xml_element_text(NULL));

    /* More text than the first allocation holds */
    ov_xml_node *big = ov_xml_element_create("big");
    testrun(big);

    char part[101];
    memset(part, 'p', sizeof(part) - 1);
    part[sizeof(part) - 1] = 0;

    for (size_t i = 0; i < 1000; i++)
        testrun(ov_xml_node_append_child(
            big, (i % 2) ? ov_xml_text_create(part) : ov_xml_cdata_create(part)));

    text = ov_xml_element_text(big);
    testrun(text);
    testrun(100000 == strlen(text));
    for (size_t i = 0; i < 100000; i++)
        testrun('p' == text[i]);
    free(text);

    big = ov_xml_node_free(big);
    comment = ov_xml_node_free(comment);
    pi = ov_xml_node_free(pi);
    doc = ov_xml_node_free(doc);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_names_and_namespaces(void) {

    struct {
        const char *name;
        const char *local;
        const char *prefix;
    } cases[] = {
        {"plain", "plain", NULL},
        {"p:local", "local", "p"},
        {"prefix:l", "l", "prefix"},
        /* Split at the first colon */
        {"a:b:c", "b:c", "a"},
        /* A colon at the start: no prefix */
        {":local", "local", NULL},
        /* A colon at the end: an empty local name */
        {"p:", "", "p"},
        {":", "", NULL},
        {"\xC3\xBC:\xC3\xA4", "\xC3\xA4", "\xC3\xBC"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        ov_xml_node *elem = ov_xml_element_create(cases[i].name);
        testrun(elem);

        const char *local = ov_xml_element_local_name(elem);
        testrun(local);
        testrun(0 == strcmp(cases[i].local, local));

        /* The local name is a part of the name, no copy */
        testrun(local >= ov_xml_node_get_name(elem));
        testrun(local <= ov_xml_node_get_name(elem) + strlen(cases[i].name));

        char prefix[32];
        memset(prefix, 'x', sizeof(prefix));

        if (cases[i].prefix) {
            testrun(ov_xml_element_prefix(elem, prefix, sizeof(prefix)));
            testrun(0 == strcmp(cases[i].prefix, prefix));
        } else {
            testrun(!ov_xml_element_prefix(elem, prefix, sizeof(prefix)));
            /* Nothing written */
            testrun('x' == prefix[0]);
        }

        elem = ov_xml_node_free(elem);
    }

    /* The buffer for the prefix: the prefix and its zero have to fit */
    ov_xml_node *elem = ov_xml_element_create("prefix:local");
    testrun(elem);

    char out[8];
    memset(out, 'x', sizeof(out));
    testrun(ov_xml_element_prefix(elem, out, 7));
    testrun(0 == strcmp("prefix", out));
    testrun('x' == out[7]);

    memset(out, 'x', sizeof(out));
    testrun(!ov_xml_element_prefix(elem, out, 6));
    testrun(!ov_xml_element_prefix(elem, out, 1));
    testrun(!ov_xml_element_prefix(elem, out, 0));
    testrun(!ov_xml_element_prefix(elem, NULL, 8));
    testrun(!ov_xml_element_prefix(NULL, out, 8));
    for (size_t i = 0; i < sizeof(out); i++)
        testrun('x' == out[i]);

    /* Only elements have a name with prefix */
    ov_xml_node *pi = ov_xml_pi_create("p:target", NULL);
    ov_xml_node *text = ov_xml_text_create("p:text");
    testrun(NULL == ov_xml_element_local_name(pi));
    testrun(NULL == ov_xml_element_local_name(text));
    testrun(NULL == ov_xml_element_local_name(NULL));
    testrun(!ov_xml_element_prefix(pi, out, sizeof(out)));
    testrun(!ov_xml_element_prefix(text, out, sizeof(out)));
    testrun(NULL == ov_xml_element_resolve_namespace(pi, NULL));
    testrun(NULL == ov_xml_element_resolve_namespace(text, "p"));
    testrun(NULL == ov_xml_element_resolve_namespace(NULL, NULL));

    pi = ov_xml_node_free(pi);
    text = ov_xml_node_free(text);
    elem = ov_xml_node_free(elem);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_element_resolve_namespace(void) {

    /* <root xmlns="urn:d" xmlns:a="urn:a">
     *   <mid xmlns:b="urn:b" xmlns:a="urn:a2">
     *     <leaf xmlns=""/>
     *   </mid>
     *   <side/>
     * </root> */
    ov_xml_node *doc = ov_xml_document_create();
    ov_xml_node *root = ov_xml_element_create("root");
    ov_xml_node *mid = ov_xml_element_create("mid");
    ov_xml_node *leaf = ov_xml_element_create("leaf");
    ov_xml_node *side = ov_xml_element_create("side");

    testrun(ov_xml_node_append_child(doc, root));
    testrun(ov_xml_node_append_child(root, mid));
    testrun(ov_xml_node_append_child(mid, leaf));
    testrun(ov_xml_node_append_child(root, side));

    /* Nothing declared */
    testrun(NULL == ov_xml_element_resolve_namespace(leaf, NULL));
    testrun(NULL == ov_xml_element_resolve_namespace(leaf, ""));
    testrun(NULL == ov_xml_element_resolve_namespace(leaf, "a"));

    testrun(ov_xml_element_set_attribute(root, "xmlns", "urn:d"));
    testrun(ov_xml_element_set_attribute(root, "xmlns:a", "urn:a"));
    testrun(ov_xml_element_set_attribute(mid, "xmlns:b", "urn:b"));
    testrun(ov_xml_element_set_attribute(mid, "xmlns:a", "urn:a2"));

    /* Declared at the element itself */
    testrun(0 == strcmp("urn:d", ov_xml_element_resolve_namespace(root, NULL)));
    testrun(0 == strcmp("urn:d", ov_xml_element_resolve_namespace(root, "")));
    testrun(0 == strcmp("urn:a", ov_xml_element_resolve_namespace(root, "a")));

    /* The value returned is the value of the attribute, no copy */
    testrun(ov_xml_element_get_attribute(root, "xmlns") ==
            ov_xml_element_resolve_namespace(leaf, NULL));

    /* Declared above, the nearest declaration counts */
    testrun(0 == strcmp("urn:d", ov_xml_element_resolve_namespace(leaf, NULL)));
    testrun(0 == strcmp("urn:b", ov_xml_element_resolve_namespace(leaf, "b")));
    testrun(0 == strcmp("urn:a2", ov_xml_element_resolve_namespace(leaf, "a")));
    testrun(0 == strcmp("urn:a2", ov_xml_element_resolve_namespace(mid, "a")));
    testrun(0 == strcmp("urn:a", ov_xml_element_resolve_namespace(side, "a")));

    /* Not declared below or beside */
    testrun(NULL == ov_xml_element_resolve_namespace(root, "b"));
    testrun(NULL == ov_xml_element_resolve_namespace(side, "b"));

    /* The prefix as a whole, with case. An attribute is no declaration */
    testrun(ov_xml_element_set_attribute(leaf, "a", "attribute"));
    testrun(ov_xml_element_set_attribute(leaf, "x:xmlns", "attribute"));
    testrun(NULL == ov_xml_element_resolve_namespace(leaf, "A"));
    testrun(NULL == ov_xml_element_resolve_namespace(leaf, "aa"));
    testrun(NULL == ov_xml_element_resolve_namespace(leaf, "x"));
    testrun(NULL == ov_xml_element_resolve_namespace(leaf, "xmlns"));
    testrun(0 == strcmp("urn:a2", ov_xml_element_resolve_namespace(leaf, "a")));

    /* The default namespace declared as none */
    testrun(ov_xml_element_set_attribute(leaf, "xmlns", ""));
    testrun(0 == strcmp("", ov_xml_element_resolve_namespace(leaf, NULL)));
    testrun(0 == strcmp("urn:d", ov_xml_element_resolve_namespace(mid, NULL)));

    /* A prefix as long as a name can be, and one byte more */
    char prefix[OV_XML_DEFAULT_MAX_NAME_LENGTH + 2] = {0};
    char attribute[OV_XML_DEFAULT_MAX_NAME_LENGTH + 8] = {0};

    memset(prefix, 'p', OV_XML_DEFAULT_MAX_NAME_LENGTH);
    snprintf(attribute, sizeof(attribute), "xmlns:%s", prefix);
    testrun(ov_xml_element_set_attribute(root, attribute, "urn:long"));
    testrun(0 == strcmp("urn:long",
                        ov_xml_element_resolve_namespace(leaf, prefix)));

    prefix[OV_XML_DEFAULT_MAX_NAME_LENGTH] = 'p';
    snprintf(attribute, sizeof(attribute), "xmlns:%s", prefix);
    testrun(ov_xml_element_set_attribute(root, attribute, "urn:longer"));
    testrun(NULL == ov_xml_element_resolve_namespace(leaf, prefix));

    /* Without the tree above: only its own declarations */
    testrun(ov_xml_node_remove_child(root, mid));
    testrun(NULL == ov_xml_element_resolve_namespace(mid, NULL));
    testrun(0 == strcmp("urn:a2", ov_xml_element_resolve_namespace(leaf, "a")));
    testrun(0 == strcmp("urn:b", ov_xml_element_resolve_namespace(leaf, "b")));

    mid = ov_xml_node_free(mid);
    doc = ov_xml_node_free(doc);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A document with each kind of node, attributes below and above the index
 * threshold, empty values and nesting */
static ov_xml_node *sample_document(void) {

    ov_xml_node *doc = ov_xml_document_create();
    ov_xml_node *root = ov_xml_element_create("ns:root");
    ov_xml_node *many = ov_xml_element_create("many");
    ov_xml_node *deep = ov_xml_element_create("deep");
    ov_xml_node *deeper = ov_xml_element_create("deeper");

    if (!doc || !root || !many || !deep || !deeper)
        goto error;

    if (!ov_xml_document_set_declaration(doc, "1.1", "utf-8", 0))
        goto error;

    if (!ov_xml_node_append_child(doc, ov_xml_comment_create(" prolog ")) ||
        !ov_xml_node_append_child(doc, ov_xml_pi_create("pi", "data")) ||
        !ov_xml_node_append_child(doc, root) ||
        !ov_xml_node_append_child(doc, ov_xml_comment_create("")) ||
        !ov_xml_node_append_child(doc, ov_xml_pi_create("empty", NULL)))
        goto error;

    if (!ov_xml_element_set_attribute(root, "xmlns:ns", "urn:ns") ||
        !ov_xml_element_set_attribute(root, "b", "<\"&'>\n") ||
        !ov_xml_element_set_attribute(root, "a", ""))
        goto error;

    for (size_t i = 0; i < 20; i++) {
        char name[8];
        char value[8];
        snprintf(name, sizeof(name), "k%zu", 19 - i);
        snprintf(value, sizeof(value), "%zu", i);
        if (!ov_xml_element_set_attribute(many, name, value))
            goto error;
    }

    if (!ov_xml_node_append_child(root, ov_xml_text_create("text & <more>")) ||
        !ov_xml_node_append_child(root, many) ||
        !ov_xml_node_append_child(root, ov_xml_cdata_create("<cdata>")) ||
        !ov_xml_node_append_child(root, ov_xml_text_create("")) ||
        !ov_xml_node_append_child(root, deep) ||
        !ov_xml_node_append_child(root, ov_xml_comment_create(" inner ")) ||
        !ov_xml_node_append_child(root, ov_xml_pi_create("inner", "x y")) ||
        !ov_xml_node_append_child(root, ov_xml_element_create("empty")) ||
        !ov_xml_node_append_child(root, ov_xml_text_create("\xE2\x82\xAC")))
        goto error;

    if (!ov_xml_node_append_child(deep, deeper) ||
        !ov_xml_node_append_child(deep, ov_xml_element_create("sibling")) ||
        !ov_xml_node_append_child(deeper, ov_xml_text_create("deepest")) ||
        !ov_xml_node_append_child(deeper, ov_xml_element_create("leaf")))
        goto error;

    return doc;

error:
    /* Whatever was not appended is lost: the test fails anyway */
    ov_xml_node_free(doc);
    return NULL;
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_node_copy(void) {

    testrun(NULL == ov_xml_node_copy(NULL));

    /* Each kind of node on its own */
    ov_xml_node *singles[] = {ov_xml_document_create(),
                              ov_xml_element_create("e"),
                              ov_xml_text_create("text"),
                              ov_xml_text_create(""),
                              ov_xml_cdata_create("cdata"),
                              ov_xml_comment_create("comment"),
                              ov_xml_pi_create("target", "data"),
                              ov_xml_pi_create("target", NULL)};

    for (size_t i = 0; i < sizeof(singles) / sizeof(singles[0]); i++) {

        testrun(singles[i]);
        ov_xml_node *copy = ov_xml_node_copy(singles[i]);
        testrun(copy);
        testrun(copy != singles[i]);
        testrun(tree_equal(singles[i], copy));
        testrun(is_detached(copy));

        /* The strings are copies as well */
        if (singles[i]->name)
            testrun(singles[i]->name != copy->name);
        if (singles[i]->value)
            testrun(singles[i]->value != copy->value);

        copy = ov_xml_node_free(copy);
        singles[i] = ov_xml_node_free(singles[i]);
    }

    /* A whole document */
    ov_xml_node *doc = sample_document();
    testrun(doc);

    ov_xml_node *copy = ov_xml_node_copy(doc);
    testrun(copy);
    testrun(tree_equal(doc, copy));
    testrun(is_detached(copy));

    testrun(0 == strcmp("1.1", ov_xml_document_get_version(copy)));
    testrun(0 == strcmp("utf-8", ov_xml_document_get_encoding(copy)));
    testrun(0 == ov_xml_document_get_standalone(copy));
    testrun(doc->doc.version != copy->doc.version);
    testrun(doc->doc.encoding != copy->doc.encoding);

    ov_xml_node *root = ov_xml_document_root(doc);
    ov_xml_node *root_copy = ov_xml_document_root(copy);
    testrun(root_copy);
    testrun(root != root_copy);
    testrun(copy == ov_xml_node_parent(root_copy));
    testrun(attributes_are(root_copy, "xmlns:ns=urn:ns;b=<\"&'>\n;a=;"));

    /* The attributes above the threshold are found in the copy */
    ov_xml_node *many = ov_xml_element_find_child(root, "many");
    ov_xml_node *many_copy = ov_xml_element_find_child(root_copy, "many");
    testrun(many && many_copy && many != many_copy);
    testrun(20 == ov_xml_element_attribute_count(many_copy));
    testrun(NULL != many_copy->attr_index);
    testrun(many->attr_index != many_copy->attr_index);
    testrun(0 == strcmp("0", ov_xml_element_get_attribute(many_copy, "k19")));
    testrun(0 == strcmp("19", ov_xml_element_get_attribute(many_copy, "k0")));
    testrun(ov_xml_element_get_attribute(many, "k7") !=
            ov_xml_element_get_attribute(many_copy, "k7"));

    /* Changes of the copy do not reach the original, and the other way */
    ov_xml_node *reference = ov_xml_node_copy(doc);
    testrun(reference);

    testrun(ov_xml_element_set_attribute(many_copy, "k7", "changed"));
    testrun(ov_xml_element_del_attribute(many_copy, "k0"));
    testrun(ov_xml_element_set_attribute(root_copy, "new", "attribute"));
    testrun(ov_xml_node_set_value(ov_xml_node_first_child(root_copy),
                                  "changed"));
    testrun(ov_xml_node_append_child(root_copy, ov_xml_element_create("new")));
    testrun(NULL == ov_xml_node_free(ov_xml_element_find_child(root_copy,
                                                               "deep")));
    testrun(ov_xml_document_set_declaration(copy, "1.0", NULL, -1));

    testrun(tree_equal(doc, reference));
    testrun(!tree_equal(doc, copy));

    copy = ov_xml_node_free(copy);
    testrun(tree_equal(doc, reference));

    copy = ov_xml_node_copy(doc);
    testrun(copy);
    testrun(ov_xml_element_set_attribute(many, "k7", "changed"));
    testrun(ov_xml_node_set_value(ov_xml_node_first_child(root), "changed"));
    testrun(NULL == ov_xml_node_free(ov_xml_element_find_child(root, "deep")));
    testrun(tree_equal(copy, reference));
    testrun(!tree_equal(doc, copy));

    /* The original released: the copy is complete on its own */
    doc = ov_xml_node_free(doc);
    testrun(tree_equal(copy, reference));

    /* The copy of a copy */
    ov_xml_node *second = ov_xml_node_copy(copy);
    testrun(second);
    testrun(tree_equal(copy, second));
    second = ov_xml_node_free(second);

    reference = ov_xml_node_free(reference);
    copy = ov_xml_node_free(copy);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_node_copy_subtree(void) {

    ov_xml_node *doc = sample_document();
    testrun(doc);

    ov_xml_node *reference = ov_xml_node_copy(doc);
    testrun(reference);

    ov_xml_node *root = ov_xml_document_root(doc);
    ov_xml_node *deep = ov_xml_element_find_child(root, "deep");
    ov_xml_node *deeper = ov_xml_element_find_child(deep, "deeper");
    testrun(root && deep && deeper);

    /* A node within a tree: the copy is the subtree only, without parent
     * and without the siblings beside it */
    ov_xml_node *copy = ov_xml_node_copy(deep);
    testrun(copy);
    testrun(tree_equal(deep, copy));
    testrun(is_detached(copy));
    testrun(2 == ov_xml_node_child_count(copy));
    testrun(0 == strcmp("deeper", ov_xml_node_get_name(
                                      ov_xml_node_first_child(copy))));
    testrun(0 == strcmp("sibling", ov_xml_node_get_name(
                                       ov_xml_node_last_child(copy))));

    /* The tree copied from is as it was */
    testrun(tree_equal(doc, reference));
    testrun(root == ov_xml_node_parent(deep));

    /* The copy is appended like any node which has no parent */
    testrun(ov_xml_node_append_child(deeper, copy));
    testrun(deeper == ov_xml_node_parent(copy));
    testrun(3 == ov_xml_node_child_count(deeper));
    testrun(!tree_equal(doc, reference));

    /* A subtree which contains its own copy */
    ov_xml_node *again = ov_xml_node_copy(deep);
    testrun(again);
    testrun(tree_equal(deep, again));
    again = ov_xml_node_free(again);

    /* A leaf with siblings on both sides */
    ov_xml_node *cdata = ov_xml_node_next_sibling(
        ov_xml_element_find_child(root, "many"));
    testrun(ov_xml_node_is_cdata(cdata));
    testrun(ov_xml_node_next_sibling(cdata));
    testrun(ov_xml_node_prev_sibling(cdata));

    copy = ov_xml_node_copy(cdata);
    testrun(copy);
    testrun(ov_xml_node_is_cdata(copy));
    testrun(0 == strcmp("<cdata>", ov_xml_node_get_value(copy)));
    testrun(is_detached(copy));
    testrun(0 == ov_xml_node_child_count(copy));
    copy = ov_xml_node_free(copy);

    /* An empty element with siblings: none of them is copied */
    ov_xml_node *empty = ov_xml_element_find_child(root, "empty");
    testrun(empty);
    copy = ov_xml_node_copy(empty);
    testrun(copy);
    testrun(is_detached(copy));
    testrun(0 == ov_xml_node_child_count(copy));
    testrun(0 == strcmp("empty", ov_xml_node_get_name(copy)));
    copy = ov_xml_node_free(copy);

    /* The root element without the document: no declaration, no prolog */
    copy = ov_xml_node_copy(root);
    testrun(copy);
    testrun(ov_xml_node_is_element(copy));
    testrun(tree_equal(root, copy));
    testrun(is_detached(copy));
    copy = ov_xml_node_free(copy);

    reference = ov_xml_node_free(reference);
    doc = ov_xml_node_free(doc);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_node_copy_deep_and_wide(void) {

    /* Deep: built from the leaf up, see the release of deep trees.
     * (Each append of the copy walks up to the root to exclude a cycle:
     * the depth is chosen to keep that fast.) */
    const size_t depth = 5000;

    ov_xml_node *top = ov_xml_text_create("leaf");
    testrun(top);

    for (size_t i = 0; i < depth; i++) {

        char value[16];
        snprintf(value, sizeof(value), "%zu", i);

        ov_xml_node *parent = ov_xml_element_create("e");
        testrun(parent);
        testrun(ov_xml_element_set_attribute(parent, "level", value));
        testrun(ov_xml_node_append_child(parent, top));
        top = parent;
    }

    ov_xml_node *copy = ov_xml_node_copy(top);
    testrun(copy);
    testrun(tree_equal(top, copy));

    size_t levels = 0;
    const ov_xml_node *node = copy;
    while (ov_xml_node_is_element(node)) {
        levels++;
        node = ov_xml_node_first_child(node);
    }
    testrun(depth == levels);
    testrun(0 == strcmp("leaf", ov_xml_node_get_value(node)));

    top = ov_xml_node_free(top);
    testrun(0 == strcmp("leaf", ov_xml_node_get_value(node)));
    copy = ov_xml_node_free(copy);

    /* Wide: children with children, the last one with a subtree */
    const size_t width = 20000;

    ov_xml_node *root = ov_xml_element_create("root");
    testrun(root);

    for (size_t i = 0; i < width; i++) {

        char value[16];
        snprintf(value, sizeof(value), "%zu", i);

        ov_xml_node *child = ov_xml_element_create("child");
        testrun(child);
        testrun(ov_xml_element_set_attribute(child, "index", value));
        testrun(ov_xml_node_append_child(child, ov_xml_text_create(value)));
        testrun(ov_xml_node_append_child(root, child));
    }

    ov_xml_node *last = ov_xml_node_last_child(root);
    testrun(ov_xml_node_append_child(last, ov_xml_element_create("a")));
    testrun(ov_xml_node_append_child(ov_xml_node_last_child(last),
                                     ov_xml_element_create("b")));

    copy = ov_xml_node_copy(root);
    testrun(copy);
    testrun(width == ov_xml_node_child_count(copy));
    testrun(tree_equal(root, copy));

    root = ov_xml_node_free(root);
    copy = ov_xml_node_free(copy);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_xml_config_default);
    testrun_test(test_ov_xml_is_valid_char);
    testrun_test(test_ov_xml_is_name_char);
    testrun_test(test_ov_xml_is_valid_name);
    testrun_test(test_ov_xml_is_valid_text);
    testrun_test(test_ov_xml_is_valid_version);
    testrun_test(test_ov_xml_is_supported_encoding);
    testrun_test(test_ov_xml_buffer_append);

    testrun_test(test_ov_xml_node_cast);
    testrun_test(test_ov_xml_document_create);
    testrun_test(test_ov_xml_element_create);
    testrun_test(test_parse_out_of_memory);
    testrun_test(test_ov_xml_text_create);
    testrun_test(test_ov_xml_cdata_create);
    testrun_test(test_ov_xml_comment_create);
    testrun_test(test_ov_xml_pi_create);
    testrun_test(test_ov_xml_node_set_value);
    testrun_test(test_ov_xml_document_set_declaration);

    testrun_test(test_ov_xml_node_append_child);
    testrun_test(test_document_children);
    testrun_test(test_ov_xml_node_remove_child);
    testrun_test(test_ov_xml_node_free);
    testrun_test(test_ov_xml_node_free_deep_and_wide);

    testrun_test(test_attributes);
    testrun_test(test_ov_xml_element_for_each_attribute);
    testrun_test(test_ov_xml_element_for_each_attribute_delete);
    testrun_test(test_attribute_index);
    testrun_test(test_ov_xml_element_set_attribute_raw);

    testrun_test(test_ov_xml_element_find_child);
    testrun_test(test_ov_xml_element_find_path);
    testrun_test(test_ov_xml_element_text);
    testrun_test(test_names_and_namespaces);
    testrun_test(test_ov_xml_element_resolve_namespace);

    testrun_test(test_ov_xml_node_copy);
    testrun_test(test_ov_xml_node_copy_subtree);
    testrun_test(test_ov_xml_node_copy_deep_and_wide);

    return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

testrun_run(all_tests);
