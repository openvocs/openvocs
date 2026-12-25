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
        @file           ov_xml_serializer_test.c
        @author         Markus Töpfer

        @date           2026-12-10

        @ingroup        ov_xml

        @brief          Unit tests of the XML serializer: the exact output
                        for each kind of node, escaping of text and attribute
                        values, the declaration, indentation, round trips
                        through the parser, large and deep trees, files and
                        streams.

        ------------------------------------------------------------------------
*/
#include "ov_xml_serializer.c"
#include <ov_test/testrun.h>

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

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

/* The same nodes in the same order, without recursion */
static bool tree_equal(const ov_xml_node *a, const ov_xml_node *b) {

    const ov_xml_node *x = a;
    const ov_xml_node *y = b;

    while (true) {

        if (!node_equal(x, y))
            return false;

        if (x->first_child || y->first_child) {
            if (!x->first_child || !y->first_child)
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

/* Comments and processing instructions become nodes */
static ov_xml_config config_all(void) {

    ov_xml_config cfg = ov_xml_config_default();
    cfg.options.include_comments = true;
    cfg.options.include_pi = true;
    return cfg;
}

/*----------------------------------------------------------------------------*/

static ov_xml_node *parse_all(const char *xml) {

    ov_xml_error err = {0};
    ov_xml_node *doc = ov_xml_parse(xml, strlen(xml), config_all(), &err);
    if (!doc)
        fprintf(stderr, "\tparse of '%s' failed: %s\n", xml, err.message);
    return doc;
}

/*----------------------------------------------------------------------------*/

static bool report(const char *out, const char *expected) {

    if (out && 0 == strcmp(out, expected))
        return true;

    fprintf(stderr, "\tgot      '%s'\n\texpected '%s'\n", out ? out : "(null)",
            expected);
    return false;
}

/* The compact serialization of node is expected */
static bool encodes_to(const ov_xml_node *node, const char *expected) {

    char *out = ov_xml_encode(node);
    bool ok = report(out, expected);
    free(out);
    return ok;
}

/* The indented serialization of node is expected */
static bool encodes_pretty_to(const ov_xml_node *node, size_t indent,
                              const char *expected) {

    char *out = ov_xml_encode_pretty(node, indent);
    bool ok = report(out, expected);
    free(out);
    return ok;
}

/* The content of a buffer the helpers of the serializer wrote to */
static bool buffer_is(const ov_buffer *buf, const char *expected) {

    size_t len = strlen(expected);
    if (buf->length == len && 0 == memcmp(buf->start, expected, len))
        return true;

    fprintf(stderr, "\tgot      '%.*s'\n\texpected '%s'\n", (int)buf->length,
            (const char *)buf->start, expected);
    return false;
}

/*----------------------------------------------------------------------------*/

/* Takes child, also if it is not appended: the test fails then anyway */
static ov_xml_node *add(ov_xml_node *parent, ov_xml_node *child) {

    if (!child)
        return NULL;

    if (!ov_xml_node_append_child(parent, child))
        return ov_xml_node_free(child);

    return child;
}

static ov_xml_node *add_element(ov_xml_node *parent, const char *name) {

    return add(parent, ov_xml_element_create(name));
}

static ov_xml_node *add_text(ov_xml_node *parent, const char *text) {

    return add(parent, ov_xml_text_create(text));
}

/*----------------------------------------------------------------------------*/

static bool make_temp_dir(char *dir, size_t size) {

    const char *tmp = getenv("TMPDIR");
    if (!tmp || !tmp[0])
        tmp = "/tmp";

    int n = snprintf(dir, size, "%s/ov_xml_serializer_test_XXXXXX", tmp);
    if (n < 0 || (size_t)n >= size)
        return false;

    return NULL != mkdtemp(dir);
}

/*----------------------------------------------------------------------------*/

static bool write_raw(const char *path, const char *content, size_t len) {

    FILE *f = fopen(path, "wb");
    if (!f)
        return false;

    bool ok = (len == fwrite(content, 1, len, f));
    return (0 == fclose(f)) && ok;
}

/*----------------------------------------------------------------------------*/

/* The file at path contains exactly expected */
static bool file_is(const char *path, const char *expected) {

    FILE *f = fopen(path, "rb");
    if (!f)
        return false;

    size_t len = strlen(expected);
    char *content = calloc(1, len + 2);
    if (!content) {
        fclose(f);
        return false;
    }

    /* One byte more than expected shows a file which is longer */
    size_t n = fread(content, 1, len + 1, f);
    fclose(f);

    bool ok = (n == len) && (0 == memcmp(content, expected, len));
    if (!ok)
        fprintf(stderr, "\tfile '%s'\n\texpected '%s'\n", content, expected);

    free(content);
    return ok;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_append_helpers(void) {

    ov_buffer *buf = ov_buffer_create(8);
    testrun(buf);

    /* Nothing to append is no failure */
    testrun(append_str(buf, NULL));
    testrun(append_str(buf, ""));
    testrun(0 == buf->length);

    testrun(append_str(buf, "abc"));
    testrun(append_char(buf, 'd'));
    testrun(append_str(buf, "efghijklmnopqrstuvwxyz"));
    testrun(buffer_is(buf, "abcdefghijklmnopqrstuvwxyz"));

    testrun(!append_str(NULL, "abc"));
    testrun(!append_char(NULL, 'a'));

    /* depth times spaces */
    buf->length = 0;
    testrun(append_indent(buf, 0, 4));
    testrun(append_indent(buf, 4, 0));
    testrun(0 == buf->length);
    testrun(append_indent(buf, 1, 1));
    testrun(buffer_is(buf, " "));
    testrun(append_indent(buf, 3, 2));
    testrun(buffer_is(buf, "       "));
    testrun(!append_indent(NULL, 1, 1));

    buf = ov_buffer_free(buf);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_append_escaped(void) {

    ov_buffer *buf = ov_buffer_create(8);
    testrun(buf);

    struct {
        const char *in;
        const char *text;
        const char *attr;
    } cases[] = {
        {"", "", ""},
        {"plain", "plain", "plain"},
        {"&", "&amp;", "&amp;"},
        {"<", "&lt;", "&lt;"},
        {">", "&gt;", "&gt;"},
        {"\"", "\"", "&quot;"},
        {"'", "'", "'"},
        {"\r", "&#xD;", "&#xD;"},
        {"\n", "\n", "&#xA;"},
        {"\t", "\t", "&#x9;"},
        {" ", " ", " "},

        /* At the start, at the end, one behind the other */
        {"&a", "&amp;a", "&amp;a"},
        {"a&", "a&amp;", "a&amp;"},
        {"a&b", "a&amp;b", "a&amp;b"},
        {"&&", "&amp;&amp;", "&amp;&amp;"},
        {"<<>>", "&lt;&lt;&gt;&gt;", "&lt;&lt;&gt;&gt;"},
        {"a<b>c&d\"e'f\rg\nh\ti", "a&lt;b&gt;c&amp;d\"e'f&#xD;g\nh\ti",
         "a&lt;b&gt;c&amp;d&quot;e'f&#xD;g&#xA;h&#x9;i"},

        /* What looks like a reference is text and escaped as text */
        {"&amp;", "&amp;amp;", "&amp;amp;"},
        {"&lt;&#65;", "&amp;lt;&amp;#65;", "&amp;lt;&amp;#65;"},

        /* The end of a CDATA section cannot appear in text */
        {"]]>", "]]&gt;", "]]&gt;"},
        {"<![CDATA[x]]>", "&lt;![CDATA[x]]&gt;", "&lt;![CDATA[x]]&gt;"},
        {"<!-- c --><?p?>", "&lt;!-- c --&gt;&lt;?p?&gt;",
         "&lt;!-- c --&gt;&lt;?p?&gt;"},
        {"\r\n", "&#xD;\n", "&#xD;&#xA;"},

        /* UTF-8 is written as it is */
        {"\xC3\xBC\xE2\x82\xAC\xF0\x9F\x98\x80", "\xC3\xBC\xE2\x82\xAC\xF0\x9F\x98\x80",
         "\xC3\xBC\xE2\x82\xAC\xF0\x9F\x98\x80"},
        {"\xC3\xBC<\xE2\x82\xAC", "\xC3\xBC&lt;\xE2\x82\xAC",
         "\xC3\xBC&lt;\xE2\x82\xAC"},
        {"\x7F", "\x7F", "\x7F"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        buf->length = 0;
        testrun(append_escaped(buf, cases[i].in, false));
        testrun(buffer_is(buf, cases[i].text));

        buf->length = 0;
        testrun(append_escaped(buf, cases[i].in, true));
        testrun(buffer_is(buf, cases[i].attr));
    }

    /* Appended behind what is there, nothing for no text */
    buf->length = 0;
    testrun(append_str(buf, "x="));
    testrun(append_escaped(buf, NULL, true));
    testrun(append_escaped(buf, NULL, false));
    testrun(buffer_is(buf, "x="));
    testrun(append_escaped(buf, "<", false));
    testrun(append_escaped(buf, "\"", true));
    testrun(buffer_is(buf, "x=&lt;&quot;"));

    testrun(!append_escaped(NULL, "a", false));
    testrun(!append_escaped(NULL, "<", true));

    buf = ov_buffer_free(buf);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_child_kind_helpers(void) {

    ov_xml_node *elem = ov_xml_element_create("e");
    testrun(elem);

    testrun(!has_element_child(elem));
    testrun(!has_text_or_cdata_child(elem));

    ov_xml_node *text = add_text(elem, "t");
    testrun(text);
    testrun(!has_element_child(elem));
    testrun(has_text_or_cdata_child(elem));
    text = ov_xml_node_free(text);

    ov_xml_node *cdata = add(elem, ov_xml_cdata_create("c"));
    testrun(cdata);
    testrun(!has_element_child(elem));
    testrun(has_text_or_cdata_child(elem));
    cdata = ov_xml_node_free(cdata);

    /* Comments and instructions are laid out like elements */
    ov_xml_node *comment = add(elem, ov_xml_comment_create("c"));
    testrun(comment);
    testrun(has_element_child(elem));
    testrun(!has_text_or_cdata_child(elem));
    comment = ov_xml_node_free(comment);

    ov_xml_node *pi = add(elem, ov_xml_pi_create("p", NULL));
    testrun(pi);
    testrun(has_element_child(elem));
    testrun(!has_text_or_cdata_child(elem));
    pi = ov_xml_node_free(pi);

    testrun(add_element(elem, "child"));
    testrun(has_element_child(elem));
    testrun(!has_text_or_cdata_child(elem));

    /* Behind other children */
    testrun(add_text(elem, "t"));
    testrun(has_element_child(elem));
    testrun(has_text_or_cdata_child(elem));

    /* Children of children do not count */
    ov_xml_node *outer = ov_xml_element_create("outer");
    testrun(outer);
    ov_xml_node *only_text = add_element(outer, "only_text");
    testrun(add_text(only_text, "t"));
    testrun(has_element_child(outer));
    testrun(!has_text_or_cdata_child(outer));
    testrun(!has_element_child(only_text));

    outer = ov_xml_node_free(outer);
    elem = ov_xml_node_free(elem);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_stack_push(void) {

    SerFrame *stack = NULL;
    size_t len = 0;
    size_t cap = 0;

    ov_xml_node *node = ov_xml_element_create("e");
    testrun(node);

    for (size_t i = 0; i < 1000; i++) {

        testrun(stack_push(&stack, &len, &cap,
                           (SerFrame){.node = node,
                                      .closing = (0 == i % 2),
                                      .depth = i,
                                      .pretty_self = (0 == i % 3),
                                      .pretty_children = (0 == i % 5)}));
        testrun(stack);
        testrun(i + 1 == len);
        testrun(cap >= len);
    }

    /* Doubled from 32 on */
    testrun(1024 == cap);

    for (size_t i = 0; i < 1000; i++) {
        testrun(node == stack[i].node);
        testrun(i == stack[i].depth);
        testrun((0 == i % 2) == stack[i].closing);
        testrun((0 == i % 3) == stack[i].pretty_self);
        testrun((0 == i % 5) == stack[i].pretty_children);
    }

    free(stack);
    node = ov_xml_node_free(node);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_encode_arguments(void) {

    testrun(NULL == ov_xml_encode(NULL));
    testrun(NULL == ov_xml_encode_pretty(NULL, 2));
    testrun(NULL == ov_xml_encode_pretty(NULL, 0));

    /* Memory which is no node */
    ov_xml_node fake;
    memset(&fake, 0, sizeof(fake));
    testrun(NULL == ov_xml_encode(&fake));
    testrun(NULL == ov_xml_encode_pretty(&fake, 2));

    /* A node of a type the serializer does not know */
    ov_xml_node *broken = ov_xml_element_create("e");
    testrun(broken);
    broken->type = OV_XML_INVALID;
    testrun(NULL == ov_xml_encode(broken));
    testrun(NULL == ov_xml_encode_pretty(broken, 2));
    broken->type = (ov_xml_node_type)99;
    testrun(NULL == ov_xml_encode(broken));
    broken->type = OV_XML_ELEMENT;
    testrun(encodes_to(broken, "<e/>"));
    broken = ov_xml_node_free(broken);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_encode_each_kind_of_node(void) {

    /* An empty document is an empty string */
    ov_xml_node *node = ov_xml_document_create();
    testrun(encodes_to(node, ""));
    testrun(encodes_pretty_to(node, 2, ""));
    node = ov_xml_node_free(node);

    node = ov_xml_element_create("ns:e-1.x_y");
    testrun(encodes_to(node, "<ns:e-1.x_y/>"));
    testrun(encodes_pretty_to(node, 2, "<ns:e-1.x_y/>"));
    node = ov_xml_node_free(node);

    node = ov_xml_element_create("\xC3\xBC");
    testrun(ov_xml_element_set_attribute(node, "\xC3\xA4", "\xE2\x82\xAC"));
    testrun(encodes_to(node, "<\xC3\xBC \xC3\xA4=\"\xE2\x82\xAC\"/>"));
    node = ov_xml_node_free(node);

    /* Text alone: escaped, no element around it */
    node = ov_xml_text_create("a < b & c > d \"e\" 'f'");
    testrun(encodes_to(node, "a &lt; b &amp; c &gt; d \"e\" 'f'"));
    testrun(encodes_pretty_to(node, 2, "a &lt; b &amp; c &gt; d \"e\" 'f'"));
    node = ov_xml_node_free(node);

    node = ov_xml_text_create("");
    testrun(encodes_to(node, ""));
    node = ov_xml_node_free(node);

    /* CDATA: nothing is escaped */
    node = ov_xml_cdata_create("a < b & c > d \"e\" 'f' ]] > \n\t");
    testrun(encodes_to(node,
                       "<![CDATA[a < b & c > d \"e\" 'f' ]] > \n\t]]>"));
    testrun(encodes_pretty_to(
        node, 2, "<![CDATA[a < b & c > d \"e\" 'f' ]] > \n\t]]>"));
    node = ov_xml_node_free(node);

    node = ov_xml_cdata_create("");
    testrun(encodes_to(node, "<![CDATA[]]>"));
    node = ov_xml_node_free(node);

    /* Comments: nothing is escaped */
    node = ov_xml_comment_create(" a < b & c > d - e ");
    testrun(encodes_to(node, "<!-- a < b & c > d - e -->"));
    node = ov_xml_node_free(node);

    node = ov_xml_comment_create("");
    testrun(encodes_to(node, "<!---->"));
    node = ov_xml_node_free(node);

    /* Instructions: a space between target and data, if there is data */
    node = ov_xml_pi_create("target", "a=\"1\" <b> & ? >");
    testrun(encodes_to(node, "<?target a=\"1\" <b> & ? >?>"));
    node = ov_xml_node_free(node);

    node = ov_xml_pi_create("target", NULL);
    testrun(encodes_to(node, "<?target?>"));
    node = ov_xml_node_free(node);

    node = ov_xml_pi_create("target", "");
    testrun(encodes_to(node, "<?target?>"));
    node = ov_xml_node_free(node);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_encode_text_escaping(void) {

    ov_xml_node *root = ov_xml_element_create("r");
    testrun(root);

    ov_xml_node *text = add_text(root, "");
    testrun(text);

    struct {
        const char *value;
        const char *encoded;
    } cases[] = {
        {"plain text", "<r>plain text</r>"},
        {"1 < 2 && 3 > 2", "<r>1 &lt; 2 &amp;&amp; 3 &gt; 2</r>"},
        {"\"double\" 'single'", "<r>\"double\" 'single'</r>"},
        {"</r><evil/>", "<r>&lt;/r&gt;&lt;evil/&gt;</r>"},
        {"&lt;", "<r>&amp;lt;</r>"},
        {"]]>", "<r>]]&gt;</r>"},
        {"<![CDATA[x]]>", "<r>&lt;![CDATA[x]]&gt;</r>"},
        {"<!--x-->", "<r>&lt;!--x--&gt;</r>"},
        {"line1\nline2\ttab", "<r>line1\nline2\ttab</r>"},
        {"cr\rcrlf\r\n", "<r>cr&#xD;crlf&#xD;\n</r>"},
        {"  spaces  ", "<r>  spaces  </r>"},
        {" ", "<r> </r>"},
        {"\n", "<r>\n</r>"},
        {"\xC3\xBC\xE2\x82\xAC\xF0\x9F\x98\x80",
         "<r>\xC3\xBC\xE2\x82\xAC\xF0\x9F\x98\x80</r>"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        testrun(ov_xml_node_set_value(text, cases[i].value));
        testrun(encodes_to(root, cases[i].encoded));

        /* Text is never laid out: the same with indentation */
        testrun(encodes_pretty_to(root, 4, cases[i].encoded));

        /* What was written is read as the same text */
        ov_xml_node *doc = parse_all(cases[i].encoded);
        testrun(doc);
        testrun(tree_equal(root, ov_xml_document_root(doc)));
        doc = ov_xml_node_free(doc);
    }

    root = ov_xml_node_free(root);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_encode_attribute_escaping(void) {

    ov_xml_node *root = ov_xml_element_create("r");
    testrun(root);

    struct {
        const char *value;
        const char *encoded;
    } cases[] = {
        {"", "<r a=\"\"/>"},
        {"plain value", "<r a=\"plain value\"/>"},
        {"1 < 2 && 3 > 2", "<r a=\"1 &lt; 2 &amp;&amp; 3 &gt; 2\"/>"},
        {"\"double\" 'single'", "<r a=\"&quot;double&quot; 'single'\"/>"},
        {"\"", "<r a=\"&quot;\"/>"},
        {"'", "<r a=\"'\"/>"},
        {"\"/><evil b=\"", "<r a=\"&quot;/&gt;&lt;evil b=&quot;\"/>"},
        {"&quot;", "<r a=\"&amp;quot;\"/>"},

        /* Whitespace which the parser would turn into a space */
        {"line1\nline2", "<r a=\"line1&#xA;line2\"/>"},
        {"a\tb", "<r a=\"a&#x9;b\"/>"},
        {"a\rb", "<r a=\"a&#xD;b\"/>"},
        {"\r\n\t", "<r a=\"&#xD;&#xA;&#x9;\"/>"},
        {"  spaces  ", "<r a=\"  spaces  \"/>"},
        {" ", "<r a=\" \"/>"},
        {"\xC3\xBC\xE2\x82\xAC\xF0\x9F\x98\x80",
         "<r a=\"\xC3\xBC\xE2\x82\xAC\xF0\x9F\x98\x80\"/>"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        testrun(ov_xml_element_set_attribute(root, "a", cases[i].value));
        testrun(encodes_to(root, cases[i].encoded));
        testrun(encodes_pretty_to(root, 4, cases[i].encoded));

        /* What was written is read as the same value */
        ov_xml_node *doc = parse_all(cases[i].encoded);
        testrun(doc);
        testrun(tree_equal(root, ov_xml_document_root(doc)));
        testrun(0 == strcmp(cases[i].value,
                            ov_xml_element_get_attribute(
                                ov_xml_document_root(doc), "a")));
        doc = ov_xml_node_free(doc);
    }

    /* Several attributes: in their order, one space in front of each */
    testrun(ov_xml_element_set_attribute(root, "a", "1"));
    testrun(ov_xml_element_set_attribute(root, "z", "<"));
    testrun(ov_xml_element_set_attribute(root, "ns:b", "\""));
    testrun(ov_xml_element_set_attribute(root, "xmlns:ns", "urn:x"));
    testrun(encodes_to(root, "<r a=\"1\" z=\"&lt;\" ns:b=\"&quot;\" "
                             "xmlns:ns=\"urn:x\"/>"));

    /* With children the attributes are part of the start tag only */
    testrun(add_text(root, "t"));
    testrun(encodes_to(root, "<r a=\"1\" z=\"&lt;\" ns:b=\"&quot;\" "
                             "xmlns:ns=\"urn:x\">t</r>"));

    root = ov_xml_node_free(root);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_encode_empty_elements(void) {

    ov_xml_node *root = ov_xml_element_create("r");
    testrun(root);
    testrun(encodes_to(root, "<r/>"));

    testrun(ov_xml_element_set_attribute(root, "a", ""));
    testrun(encodes_to(root, "<r a=\"\"/>"));
    testrun(ov_xml_element_del_attribute(root, "a"));

    /* Empty children, empty children of children */
    ov_xml_node *a = add_element(root, "a");
    ov_xml_node *b = add_element(root, "b");
    testrun(a && b);
    testrun(encodes_to(root, "<r><a/><b/></r>"));

    ov_xml_node *c = add_element(a, "c");
    testrun(c);
    testrun(ov_xml_element_set_attribute(c, "k", "v"));
    testrun(encodes_to(root, "<r><a><c k=\"v\"/></a><b/></r>"));

    /* A child which is empty text: the element is written with both tags */
    ov_xml_node *empty = add_text(b, "");
    testrun(empty);
    testrun(encodes_to(root, "<r><a><c k=\"v\"/></a><b></b></r>"));

    /* Without any child it is an empty element tag again */
    empty = ov_xml_node_free(empty);
    testrun(encodes_to(root, "<r><a><c k=\"v\"/></a><b/></r>"));

    /* Empty CDATA, an empty comment and an instruction without data */
    testrun(add(b, ov_xml_cdata_create("")));
    testrun(add(b, ov_xml_comment_create("")));
    testrun(add(b, ov_xml_pi_create("p", "")));
    testrun(encodes_to(root, "<r><a><c k=\"v\"/></a>"
                             "<b><![CDATA[]]><!----><?p?></b></r>"));

    root = ov_xml_node_free(root);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_encode_declaration(void) {

    ov_xml_node *doc = ov_xml_document_create();
    ov_xml_node *root = add_element(doc, "r");
    testrun(doc && root);

    /* No declaration set: none written */
    testrun(encodes_to(doc, "<r/>"));
    testrun(encodes_pretty_to(doc, 2, "<r/>"));

    struct {
        const char *version;
        const char *encoding;
        int standalone;
        const char *declaration;
    } cases[] = {
        {"1.0", NULL, -1, "<?xml version=\"1.0\"?>"},
        {"1.1", NULL, -1, "<?xml version=\"1.1\"?>"},
        {"1.0", "", -1, "<?xml version=\"1.0\"?>"},
        {"1.0", "UTF-8", -1, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"},
        {"1.0", "utf-8", -1, "<?xml version=\"1.0\" encoding=\"utf-8\"?>"},
        {"1.0", NULL, 1, "<?xml version=\"1.0\" standalone=\"yes\"?>"},
        {"1.0", NULL, 0, "<?xml version=\"1.0\" standalone=\"no\"?>"},
        {"1.0", "UTF-8", 1,
         "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"},
        {"1.10", "UTF-8", 0,
         "<?xml version=\"1.10\" encoding=\"UTF-8\" standalone=\"no\"?>"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        testrun(ov_xml_document_set_declaration(
            doc, cases[i].version, cases[i].encoding, cases[i].standalone));

        char expected[256];

        /* Compact: the root directly behind the declaration */
        snprintf(expected, sizeof(expected), "%s<r/>", cases[i].declaration);
        testrun(encodes_to(doc, expected));

        /* What was written is read as the same declaration */
        ov_xml_node *again = parse_all(expected);
        testrun(again);
        testrun(tree_equal(doc, again));
        again = ov_xml_node_free(again);

        /* Indented: the declaration on a line of its own */
        snprintf(expected, sizeof(expected), "%s\n<r/>", cases[i].declaration);
        testrun(encodes_pretty_to(doc, 2, expected));

        again = parse_all(expected);
        testrun(again);
        testrun(tree_equal(doc, again));
        again = ov_xml_node_free(again);
    }

    /* Written is UTF-8, whatever the document was read from */
    const char *other[] = {"US-ASCII", "ascii", "utf8"};

    for (size_t i = 0; i < 3; i++) {
        testrun(ov_xml_document_set_declaration(doc, "1.0", other[i], -1));
        testrun(encodes_to(
            doc, "<?xml version=\"1.0\" encoding=\"UTF-8\"?><r/>"));
        testrun(0 == strcmp(other[i], ov_xml_document_get_encoding(doc)));
    }

    /* The declaration belongs to the document: not written with the root */
    testrun(encodes_to(root, "<r/>"));
    testrun(encodes_pretty_to(root, 2, "<r/>"));

    /* A document with a declaration and nothing else */
    testrun(ov_xml_node_remove_child(doc, root));
    testrun(ov_xml_document_set_declaration(doc, "1.0", "UTF-8", -1));
    testrun(encodes_to(doc, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"));
    testrun(encodes_pretty_to(doc, 2,
                              "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"));

    root = ov_xml_node_free(root);
    doc = ov_xml_node_free(doc);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* <r id="1"><a>x</a><b k="v"/><c><d><e/></d></c><!-- note --><?p d?>
 *  <m>t<i/>u</m><n><![CDATA[c]]><j/></n></r> */
static ov_xml_node *layout_document(void) {

    ov_xml_node *doc = ov_xml_document_create();
    ov_xml_node *r = add_element(doc, "r");
    if (!doc || !r || !ov_xml_element_set_attribute(r, "id", "1"))
        goto error;

    ov_xml_node *a = add_element(r, "a");
    ov_xml_node *b = add_element(r, "b");
    ov_xml_node *c = add_element(r, "c");
    if (!a || !b || !c || !add_text(a, "x") ||
        !ov_xml_element_set_attribute(b, "k", "v"))
        goto error;

    ov_xml_node *d = add_element(c, "d");
    if (!d || !add_element(d, "e"))
        goto error;

    if (!add(r, ov_xml_comment_create(" note ")) ||
        !add(r, ov_xml_pi_create("p", "d")))
        goto error;

    ov_xml_node *m = add_element(r, "m");
    if (!m || !add_text(m, "t") || !add_element(m, "i") || !add_text(m, "u"))
        goto error;

    ov_xml_node *n = add_element(r, "n");
    if (!n || !add(n, ov_xml_cdata_create("c")) || !add_element(n, "j"))
        goto error;

    return doc;

error:
    ov_xml_node_free(doc);
    return NULL;
}

/*----------------------------------------------------------------------------*/

int test_encode_pretty_layout(void) {

    ov_xml_node *doc = layout_document();
    testrun(doc);

    const char *compact = "<r id=\"1\"><a>x</a><b k=\"v\"/><c><d><e/></d></c>"
                          "<!-- note --><?p d?><m>t<i/>u</m>"
                          "<n><![CDATA[c]]><j/></n></r>";
    testrun(encodes_to(doc, compact));

    /* Each element, comment and instruction on a line of its own, one
     * level deeper than its parent. An element with text or CDATA is
     * written as it is, with everything in it: whitespace there would be
     * content. No line end behind the root. */
    const char *two = "<r id=\"1\">\n"
                      "  <a>x</a>\n"
                      "  <b k=\"v\"/>\n"
                      "  <c>\n"
                      "    <d>\n"
                      "      <e/>\n"
                      "    </d>\n"
                      "  </c>\n"
                      "  <!-- note -->\n"
                      "  <?p d?>\n"
                      "  <m>t<i/>u</m>\n"
                      "  <n><![CDATA[c]]><j/></n>\n"
                      "</r>";
    testrun(encodes_pretty_to(doc, 2, two));

    /* No width given: two spaces */
    testrun(encodes_pretty_to(doc, 0, two));

    testrun(encodes_pretty_to(doc, 1,
                              "<r id=\"1\">\n"
                              " <a>x</a>\n"
                              " <b k=\"v\"/>\n"
                              " <c>\n"
                              "  <d>\n"
                              "   <e/>\n"
                              "  </d>\n"
                              " </c>\n"
                              " <!-- note -->\n"
                              " <?p d?>\n"
                              " <m>t<i/>u</m>\n"
                              " <n><![CDATA[c]]><j/></n>\n"
                              "</r>"));

    testrun(encodes_pretty_to(doc, 4,
                              "<r id=\"1\">\n"
                              "    <a>x</a>\n"
                              "    <b k=\"v\"/>\n"
                              "    <c>\n"
                              "        <d>\n"
                              "            <e/>\n"
                              "        </d>\n"
                              "    </c>\n"
                              "    <!-- note -->\n"
                              "    <?p d?>\n"
                              "    <m>t<i/>u</m>\n"
                              "    <n><![CDATA[c]]><j/></n>\n"
                              "</r>"));

    testrun(encodes_pretty_to(doc, 7,
                              "<r id=\"1\">\n"
                              "       <a>x</a>\n"
                              "       <b k=\"v\"/>\n"
                              "       <c>\n"
                              "              <d>\n"
                              "                     <e/>\n"
                              "              </d>\n"
                              "       </c>\n"
                              "       <!-- note -->\n"
                              "       <?p d?>\n"
                              "       <m>t<i/>u</m>\n"
                              "       <n><![CDATA[c]]><j/></n>\n"
                              "</r>"));

    /* With a declaration: on the first line */
    testrun(ov_xml_document_set_declaration(doc, "1.0", "UTF-8", -1));

    const char *declaration = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";

    char *pretty = ov_xml_encode_pretty(doc, 2);
    testrun(pretty);
    testrun(0 == strncmp(declaration, pretty, strlen(declaration)));
    testrun(0 == strcmp(two, pretty + strlen(declaration)));
    free(pretty);

    /* A subtree starts at level zero wherever it is in its tree */
    ov_xml_node *c = ov_xml_element_find_path(doc, "r/c");
    testrun(c);
    testrun(encodes_pretty_to(c, 2,
                              "<c>\n"
                              "  <d>\n"
                              "    <e/>\n"
                              "  </d>\n"
                              "</c>"));
    testrun(encodes_to(c, "<c><d><e/></d></c>"));

    ov_xml_node *m = ov_xml_element_find_path(doc, "r/m");
    testrun(m);
    testrun(encodes_pretty_to(m, 2, "<m>t<i/>u</m>"));

    /* Read with the whitespace kept and written compact, the layout is
     * what was written: indentation is not added twice */
    ov_xml_node *root = ov_xml_document_root(doc);
    for (size_t indent = 1; indent <= 8; indent++) {

        pretty = ov_xml_encode_pretty(root, indent);
        testrun(pretty);

        ov_xml_node *again = parse_all(pretty);
        testrun(again);
        testrun(encodes_to(again, pretty));
        testrun(encodes_pretty_to(again, 3, pretty));
        again = ov_xml_node_free(again);

        /* Read without the whitespace of the layout: the same tree */
        ov_xml_config cfg = config_all();
        cfg.options.preserve_whitespace = false;
        again = ov_xml_parse(pretty, strlen(pretty), cfg, NULL);
        testrun(again);
        testrun(tree_equal(root, ov_xml_document_root(again)));
        testrun(encodes_to(again, compact));
        again = ov_xml_node_free(again);

        free(pretty);
    }

    doc = ov_xml_node_free(doc);

    /* Below an element with text nothing is indented, at any depth: the line
     * ends and spaces were part of that text */
    static const char *const mixed[] = {
        "<p>text<b><i/><u/></b>tail</p>",
        "<p>text<b><i><u/><!--c--><?p d?></i></b></p>",
        "<p><b><i/></b><![CDATA[c]]></p>",
        "<p>a<b>b<c><d/></c></b></p>"};

    for (size_t i = 0; i < sizeof(mixed) / sizeof(mixed[0]); i++) {

        ov_xml_node *node = parse_all(mixed[i]);
        testrun(node);
        testrun(encodes_pretty_to(node, 2, mixed[i]));
        node = ov_xml_node_free(node);

        // the ones next to it are
        char text[200] = {0};
        char expected[200] = {0};
        snprintf(text, sizeof(text), "<r>%s<q><s/></q></r>", mixed[i]);
        snprintf(expected, sizeof(expected),
                 "<r>\n  %s\n  <q>\n    <s/>\n  </q>\n</r>", mixed[i]);
        node = parse_all(text);
        testrun(node);
        testrun(encodes_pretty_to(node, 2, expected));
        node = ov_xml_node_free(node);
    }

    /* Comments and instructions of the document around the root: each on
     * a line of its own, also behind the root (they followed '</r>' on its
     * line) */
    doc = ov_xml_document_create();
    testrun(doc);
    testrun(add(doc, ov_xml_comment_create(" a ")));
    ov_xml_node *r = add_element(doc, "r");
    testrun(r && add_element(r, "x"));
    testrun(add(doc, ov_xml_comment_create(" b ")));
    testrun(add(doc, ov_xml_pi_create("p", "q")));

    testrun(encodes_pretty_to(doc, 2,
                              "<!-- a -->\n"
                              "<r>\n"
                              "  <x/>\n"
                              "</r>\n"
                              "<!-- b -->\n"
                              "<?p q?>\n"));
    testrun(encodes_to(doc, "<!-- a --><r><x/></r><!-- b --><?p q?>"));

    // an empty root the same
    ov_xml_node *x = ov_xml_element_find_path(doc, "r/x");
    testrun(x);
    x = ov_xml_node_free(x);
    testrun(encodes_pretty_to(doc, 2,
                              "<!-- a -->\n"
                              "<r/>\n"
                              "<!-- b -->\n"
                              "<?p q?>\n"));

    // read again: the same tree
    char *text = ov_xml_encode_pretty(doc, 2);
    testrun(text);
    ov_xml_node *again = ov_xml_parse(text, strlen(text), config_all(), NULL);
    testrun(again);
    testrun(encodes_to(again, "<!-- a --><r/><!-- b --><?p q?>"));
    again = ov_xml_node_free(again);
    free(text);

    doc = ov_xml_node_free(doc);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_encode_pretty_content_is_kept(void) {

    /* Whitespace is never added to an element which has text or CDATA,
     * whatever else it contains and wherever the text is.
     *
     * Not checked here: an element WITHIN such an element which has child
     * elements but no text of its own. It is laid out although it is part
     * of mixed content, e.g. "<r>t<a><b/></a></r>" is written as
     * "<r>t<a>\n    <b/>\n  </a></r>" (ov_xml_serializer.c, serialize_node:
     * child_pretty is derived from the option, not from the frame of the
     * parent). */
    const char *mixed[] = {
        "<r>t</r>",
        "<r> </r>",
        "<r>\n</r>",
        "<r>t<a/></r>",
        "<r><a/>t</r>",
        "<r><a/>t<b/></r>",
        "<r><a/><b/> </r>",
        "<r><![CDATA[c]]></r>",
        "<r><a/><![CDATA[]]><b/></r>",
        "<r>t<!--c--></r>",
        "<r><?p?>t</r>",
        "<r>t<a>u<b>v</b></a></r>",
        "<r>&lt;<a>&amp;</a>&gt;</r>",
    };

    for (size_t i = 0; i < sizeof(mixed) / sizeof(mixed[0]); i++) {

        ov_xml_node *doc = parse_all(mixed[i]);
        testrun(doc);
        testrun(encodes_to(doc, mixed[i]));
        testrun(encodes_pretty_to(doc, 2, mixed[i]));
        testrun(encodes_pretty_to(doc, 8, mixed[i]));
        doc = ov_xml_node_free(doc);
    }

    /* Below an element which is laid out, an element with text is not */
    ov_xml_node *doc = parse_all("<r><a><b>t<c>u</c></b></a><e><f/></e></r>");
    testrun(doc);
    testrun(encodes_pretty_to(doc, 2,
                              "<r>\n"
                              "  <a>\n"
                              "    <b>t<c>u</c></b>\n"
                              "  </a>\n"
                              "  <e>\n"
                              "    <f/>\n"
                              "  </e>\n"
                              "</r>"));
    doc = ov_xml_node_free(doc);

    /* Comments and instructions only: laid out like elements */
    doc = parse_all("<r><!--c1--><?p1?><a><!--c2--></a><b><?p2 d?></b></r>");
    testrun(doc);
    testrun(encodes_pretty_to(doc, 2,
                              "<r>\n"
                              "  <!--c1-->\n"
                              "  <?p1?>\n"
                              "  <a>\n"
                              "    <!--c2-->\n"
                              "  </a>\n"
                              "  <b>\n"
                              "    <?p2 d?>\n"
                              "  </b>\n"
                              "</r>"));
    doc = ov_xml_node_free(doc);

    /* Attributes stay on the line of the start tag, values are escaped */
    doc = parse_all("<r a='1' b='&#xA;'><c d='&lt;' e='&quot;'/></r>");
    testrun(doc);
    testrun(encodes_pretty_to(doc, 2,
                              "<r a=\"1\" b=\"&#xA;\">\n"
                              "  <c d=\"&lt;\" e=\"&quot;\"/>\n"
                              "</r>"));
    doc = ov_xml_node_free(doc);

    /* Comments and instructions in front of the root: a line each.
     *
     * The layout behind the root is not checked here: a comment or
     * instruction there is written directly behind the end tag,
     * "<r/><!--c-->\n", without the line end which separates every other
     * node of the document level (ov_xml_serializer.c, serialize_node:
     * the root element at depth 0 never writes a line end). */
    doc = parse_all("<?xml version='1.0'?><!--c1--><?p1 d?><!--c2--><r><a/></r>");
    testrun(doc);
    testrun(encodes_pretty_to(doc, 2,
                              "<?xml version=\"1.0\"?>\n"
                              "<!--c1-->\n"
                              "<?p1 d?>\n"
                              "<!--c2-->\n"
                              "<r>\n"
                              "  <a/>\n"
                              "</r>"));
    doc = ov_xml_node_free(doc);

    /* It is well-formed and the same document at least */
    doc = parse_all("<!--c1--><r><a/></r><!--c2--><?p2 d?><!--c3-->");
    testrun(doc);
    char *pretty = ov_xml_encode_pretty(doc, 2);
    testrun(pretty);

    ov_xml_config cfg = config_all();
    cfg.options.preserve_whitespace = false;
    ov_xml_node *again = ov_xml_parse(pretty, strlen(pretty), cfg, NULL);
    testrun(again);
    testrun(tree_equal(doc, again));
    again = ov_xml_node_free(again);
    free(pretty);
    doc = ov_xml_node_free(doc);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_roundtrip_parse_encode(void) {

    /* Documents in the form the serializer writes: parse and encode give
     * the very same bytes */
    const char *canonical[] = {
        "<a/>",
        "<a b=\"1\"/>",
        "<a>text</a>",
        "<a><b/><c/></a>",
        "<?xml version=\"1.0\"?><a/>",
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><a/>",
        "<?xml version=\"1.1\" standalone=\"no\"?><a/>",
        "<!--c--><a/>",
        "<?p d?><a/>",
        "<a/><!--c--><?p d?>",
        "<?xml version=\"1.0\"?><!--c1--><?p1?><a><!--c2--><?p2 d?></a>"
        "<!--c3--><?p3?>",
        "<a>&lt;&gt;&amp;\"'</a>",
        "<a b=\"&lt;&gt;&amp;&quot;'\"/>",
        "<a b=\"&#xD;&#xA;&#x9;\">&#xD;\n\t</a>",
        "<a>]]&gt;</a>",
        "<a><![CDATA[<b>&amp;]] >]]></a>",
        "<a><![CDATA[]]></a>",
        "<a><!----><!-- - --><?p?></a>",
        "<a> <b> </b> </a>",
        "<a>\n  <b>\n    <c/>\n  </b>\n</a>",
        "<a>t1<b>t2</b>t3<![CDATA[c]]>t4<!--c-->t5<?p?>t6</a>",
        "<ns:a xmlns:ns=\"urn:x\" ns:b=\"1\"><ns:c/><d xmlns=\"urn:y\"/></ns:a>",
        "<\xC3\xBC \xC3\xA4=\"\xC3\xB6\">\xE2\x82\xAC\xF0\x9F\x98\x80</\xC3\xBC>",
        "<a z=\"1\" y=\"2\" x=\"3\" w=\"4\" v=\"5\" u=\"6\" t=\"7\" s=\"8\" "
        "r=\"9\" q=\"10\" p=\"11\"/>",
        "<a><b><c><d><e><f><g><h>deep</h></g></f></e></d></c></b></a>",
    };

    for (size_t i = 0; i < sizeof(canonical) / sizeof(canonical[0]); i++) {

        ov_xml_node *doc = parse_all(canonical[i]);
        testrun(doc);
        testrun(encodes_to(doc, canonical[i]));

        /* The same tree from what was written */
        char *out = ov_xml_encode(doc);
        testrun(out);
        ov_xml_node *again = parse_all(out);
        testrun(again);
        testrun(tree_equal(doc, again));
        again = ov_xml_node_free(again);
        free(out);

        /* The copy of the tree is written the same */
        ov_xml_node *copy = ov_xml_node_copy(doc);
        testrun(copy);
        testrun(encodes_to(copy, canonical[i]));
        copy = ov_xml_node_free(copy);

        doc = ov_xml_node_free(doc);
    }

    /* Other forms of the same document are written in that one form */
    struct {
        const char *xml;
        const char *encoded;
    } normalized[] = {
        {"<a></a>", "<a/>"},
        {"<a ></a >", "<a/>"},
        {"<a b='1' c = \"2\"\n/>", "<a b=\"1\" c=\"2\"/>"},
        {"<a b='\"'/>", "<a b=\"&quot;\"/>"},
        {"<a b=\"'\"/>", "<a b=\"'\"/>"},
        {"<a b='&apos;&#39;&#x27;'>&apos;&quot;</a>", "<a b=\"'''\">'\"</a>"},
        {"<a>&#65;&#x42;&#x20AC;</a>", "<a>AB\xE2\x82\xAC</a>"},
        {"<a>&#60;&#62;&#38;</a>", "<a>&lt;&gt;&amp;</a>"},
        {"<a>></a>", "<a>&gt;</a>"},
        {"<a b='>'/>", "<a b=\"&gt;\"/>"},
        {"<a>\r\n\r</a>", "<a>\n\n</a>"},
        {"<a b='\r\n\t'/>", "<a b=\"  \"/>"},
        {"\xEF\xBB\xBF<a/>", "<a/>"},
        {" \n<a/>\n ", "<a/>"},
        {"<?xml version='1.0' encoding='UTF-8' ?>\n<a/>\n",
         "<?xml version=\"1.0\" encoding=\"UTF-8\"?><a/>"},
        {"<?p   d ?><a/>", "<?p d ?><a/>"},
    };

    for (size_t i = 0; i < sizeof(normalized) / sizeof(normalized[0]); i++) {

        ov_xml_node *doc = parse_all(normalized[i].xml);
        testrun(doc);
        testrun(encodes_to(doc, normalized[i].encoded));

        /* Stable from there on */
        ov_xml_node *again = parse_all(normalized[i].encoded);
        testrun(again);
        testrun(tree_equal(doc, again));
        testrun(encodes_to(again, normalized[i].encoded));
        again = ov_xml_node_free(again);

        doc = ov_xml_node_free(doc);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_roundtrip_encode_parse(void) {

    /* A tree built with content which is markup if it is written
     * unescaped: the parser reads the same tree from what was written.
     *
     * Not part of this tree, as they cannot be told apart in a document:
     * - empty text nodes and text nodes next to each other
     * - carriage returns in CDATA, comments and instructions (read as
     *   line feed, there is no way to escape them there)
     * - whitespace in front of the data of an instruction */
    ov_xml_node *doc = ov_xml_document_create();
    testrun(doc);
    testrun(ov_xml_document_set_declaration(doc, "1.0", "UTF-8", 1));

    testrun(add(doc, ov_xml_comment_create(" <not-an-element/> &amp; ")));
    testrun(add(doc, ov_xml_pi_create("pi", "<x> &y; \"z\"")));

    ov_xml_node *root = add_element(doc, "root");
    testrun(root);
    testrun(ov_xml_element_set_attribute(root, "markup",
                                         "\"><injected a=\"1\"/><x y=\""));
    testrun(ov_xml_element_set_attribute(root, "reference", "&amp;&#65;&x;"));
    testrun(ov_xml_element_set_attribute(root, "whitespace",
                                         " \t\r\n a \r\n\t "));
    testrun(ov_xml_element_set_attribute(root, "quotes", "'\"'\""));
    testrun(ov_xml_element_set_attribute(root, "empty", ""));
    testrun(ov_xml_element_set_attribute(root, "utf8",
                                         "\xC3\xBC\xE2\x82\xAC\xF0\x9F\x98\x80"));

    testrun(add_text(root, "</root><injected/><root>"));
    testrun(add_element(root, "sep"));
    testrun(add_text(root, "&amp; &lt; &#65; &unknown; & <"));
    testrun(add_element(root, "sep"));
    testrun(add_text(root, "]]> <![CDATA[ not cdata ]]>"));
    testrun(add_element(root, "sep"));
    testrun(add_text(root, "<!-- no comment --> <?no pi?>"));
    testrun(add_element(root, "sep"));
    testrun(add_text(root, " \t\r\n leading and trailing \r\n\t "));
    testrun(add_element(root, "sep"));
    testrun(add_text(root, "\r"));
    testrun(add_element(root, "sep"));
    testrun(add(root, ov_xml_cdata_create("</root> & <![CDATA[ ]] > \n\t")));
    testrun(add(root, ov_xml_comment_create(" </root> - -> ]]> ?> \n\t")));
    testrun(add(root, ov_xml_pi_create("t", "</root> --> ]]> ? > \n\t")));

    ov_xml_node *child = add_element(root, "ns:child");
    testrun(child);
    testrun(ov_xml_element_set_attribute(child, "xmlns:ns", "urn:<&>"));
    testrun(add_text(child, " "));

    testrun(add(doc, ov_xml_comment_create("")));
    testrun(add(doc, ov_xml_pi_create("end", NULL)));

    char *compact = ov_xml_encode(doc);
    testrun(compact);

    /* Nothing of the content became markup */
    testrun(NULL == strstr(compact, "<injected"));

    ov_xml_node *again = parse_all(compact);
    testrun(again);
    testrun(tree_equal(doc, again));
    testrun(encodes_to(again, compact));
    again = ov_xml_node_free(again);

    /* The root has text: indentation changes the document level only */
    for (size_t indent = 0; indent <= 4; indent++) {

        char *pretty = ov_xml_encode_pretty(doc, indent);
        testrun(pretty);

        again = parse_all(pretty);
        testrun(again);
        testrun(tree_equal(doc, again));
        testrun(encodes_to(again, compact));
        again = ov_xml_node_free(again);

        free(pretty);
    }

    free(compact);
    doc = ov_xml_node_free(doc);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_encode_large_output(void) {

    /* Far more than the first allocation of the serializer, each byte of
     * the content five bytes of the output */
    const size_t size = 1024 * 1024;

    char *value = malloc(size + 1);
    testrun(value);
    memset(value, '&', size);
    value[size] = 0;

    ov_xml_node *root = ov_xml_element_create("r");
    testrun(root);
    testrun(ov_xml_element_set_attribute(root, "a", value));
    testrun(add_text(root, value));

    char *out = ov_xml_encode(root);
    testrun(out);

    /* <r a="..."> ... </r> */
    size_t expected = 6 + size * 5 + 2 + size * 5 + 4;
    testrun(expected == strlen(out));
    testrun(0 == memcmp(out, "<r a=\"", 6));
    for (size_t i = 0; i < size; i++)
        testrun(0 == memcmp(out + 6 + i * 5, "&amp;", 5));
    testrun(0 == memcmp(out + 6 + size * 5, "\">", 2));
    for (size_t i = 0; i < size; i++)
        testrun(0 == memcmp(out + 8 + size * 5 + i * 5, "&amp;", 5));
    testrun(0 == strcmp(out + 8 + size * 10, "</r>"));

    /* Read again: the content as it was */
    ov_xml_node *doc = ov_xml_decode(out);
    testrun(doc);
    testrun(tree_equal(root, ov_xml_document_root(doc)));
    doc = ov_xml_node_free(doc);

    free(out);
    free(value);
    root = ov_xml_node_free(root);

    /* Many nodes, many attributes */
    const size_t count = 50000;

    root = ov_xml_element_create("r");
    testrun(root);

    /* <c i="00000">00000</c> */
    const size_t item = 22;
    char *all = malloc(3 + count * item + 4 + 1);
    testrun(all);
    char *p = all;
    p += sprintf(p, "<r>");

    for (size_t i = 0; i < count; i++) {

        char number[8];
        snprintf(number, sizeof(number), "%05zu", i);

        ov_xml_node *child = add_element(root, "c");
        testrun(child);
        testrun(ov_xml_element_set_attribute(child, "i", number));
        testrun(add_text(child, number));

        p += sprintf(p, "<c i=\"%s\">%s</c>", number, number);
    }
    sprintf(p, "</r>");

    out = ov_xml_encode(root);
    testrun(out);
    testrun(3 + count * item + 4 == strlen(out));
    testrun(0 == strcmp(all, out));
    free(out);

    /* Indented: two spaces and a line end more for each child */
    out = ov_xml_encode_pretty(root, 2);
    testrun(out);
    testrun(4 + count * (item + 3) + 4 == strlen(out));

    const char *head = "<r>\n  <c i=\"00000\">00000</c>\n  <c i=\"00001\">";
    const char *tail = "  <c i=\"49999\">49999</c>\n</r>";
    testrun(0 == strncmp(out, head, strlen(head)));
    testrun(0 == strcmp(out + strlen(out) - strlen(tail), tail));
    free(out);

    free(all);
    root = ov_xml_node_free(root);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_encode_deep_tree(void) {

    /* Deeper than any recursion could go: built from the leaf up, the
     * serializer keeps its own stack */
    const size_t depth = 100000;

    ov_xml_node *top = ov_xml_text_create("x");
    testrun(top);

    for (size_t i = 0; i < depth; i++) {
        ov_xml_node *parent = ov_xml_element_create("a");
        testrun(parent);
        testrun(ov_xml_node_append_child(parent, top));
        top = parent;
    }

    char *expected = malloc(depth * 7 + 2);
    testrun(expected);
    char *p = expected;
    for (size_t i = 0; i < depth; i++) {
        memcpy(p, "<a>", 3);
        p += 3;
    }
    *p++ = 'x';
    for (size_t i = 0; i < depth; i++) {
        memcpy(p, "</a>", 4);
        p += 4;
    }
    *p = 0;

    char *out = ov_xml_encode(top);
    testrun(out);
    testrun(depth * 7 + 1 == strlen(out));
    testrun(0 == strcmp(expected, out));
    free(out);
    free(expected);

    top = ov_xml_node_free(top);

    /* Indented, at a depth which keeps the indentation small:
     * level i is written with i * 2 spaces in front */
    const size_t levels = 200;

    top = ov_xml_element_create("a");
    testrun(top);
    testrun(add_text(top, "x"));

    for (size_t i = 1; i < levels; i++) {
        ov_xml_node *parent = ov_xml_element_create("a");
        testrun(parent);
        testrun(ov_xml_node_append_child(parent, top));
        top = parent;
    }

    expected = calloc(1, 2 * levels * (2 * levels + 8));
    testrun(expected);
    p = expected;

    for (size_t i = 0; i + 1 < levels; i++) {
        memset(p, ' ', i * 2);
        p += i * 2;
        p += sprintf(p, "<a>\n");
    }

    memset(p, ' ', (levels - 1) * 2);
    p += (levels - 1) * 2;
    p += sprintf(p, "<a>x</a>\n");

    for (size_t i = levels - 1; i-- > 0;) {
        memset(p, ' ', i * 2);
        p += i * 2;
        p += sprintf(p, "%s", (0 == i) ? "</a>" : "</a>\n");
    }

    out = ov_xml_encode_pretty(top, 2);
    testrun(out);
    testrun(0 == strcmp(expected, out));

    /* Read again without the layout: the same tree */
    ov_xml_config cfg = ov_xml_config_default();
    cfg.limits.max_depth = levels;
    cfg.options.preserve_whitespace = false;
    ov_xml_node *doc = ov_xml_parse(out, strlen(out), cfg, NULL);
    testrun(doc);
    testrun(tree_equal(top, ov_xml_document_root(doc)));
    doc = ov_xml_node_free(doc);

    free(out);
    free(expected);
    top = ov_xml_node_free(top);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_write_file(void) {

    char dir[PATH_MAX];
    testrun(make_temp_dir(dir, sizeof(dir)));

    char path[PATH_MAX + 32];
    snprintf(path, sizeof(path), "%s/document.xml", dir);

    ov_xml_node *doc = layout_document();
    testrun(doc);
    testrun(ov_xml_document_set_declaration(doc, "1.0", "UTF-8", -1));

    char *compact = ov_xml_encode(doc);
    char *pretty = ov_xml_encode_pretty(doc, 2);
    testrun(compact && pretty);

    /* The file is the string the encoder returns: nothing added */
    testrun(ov_xml_write_file(path, doc, false));
    testrun(file_is(path, compact));

    /* An existing file is replaced, also by a shorter one */
    testrun(ov_xml_write_file(path, doc, true));
    testrun(file_is(path, pretty));
    testrun(ov_xml_write_file(path, doc, false));
    testrun(file_is(path, compact));

    /* A subtree */
    ov_xml_node *c = ov_xml_element_find_path(doc, "r/c");
    testrun(c);
    testrun(ov_xml_write_file(path, c, false));
    testrun(file_is(path, "<c><d><e/></d></c>"));
    testrun(ov_xml_write_file(path, c, true));
    testrun(file_is(path, "<c>\n  <d>\n    <e/>\n  </d>\n</c>"));

    /* Nothing written, the file stays as it is */
    ov_xml_node fake;
    memset(&fake, 0, sizeof(fake));

    testrun(!ov_xml_write_file(NULL, doc, false));
    testrun(!ov_xml_write_file("", doc, false));
    testrun(!ov_xml_write_file(path, NULL, false));
    testrun(!ov_xml_write_file(path, &fake, true));
    testrun(!ov_xml_write_file(NULL, NULL, true));
    testrun(file_is(path, "<c>\n  <d>\n    <e/>\n  </d>\n</c>"));

    /* Replaced atomically: a new file (inode) takes the place of the old
     * one, a reader never sees a part of the document. The mode is kept. */
    testrun(0 == chmod(path, 0600));
    struct stat before = {0};
    testrun(0 == stat(path, &before));

    testrun(ov_xml_write_file(path, doc, false));
    testrun(file_is(path, compact));

    struct stat after = {0};
    testrun(0 == stat(path, &after));
    testrun(before.st_ino != after.st_ino);
    testrun(0600 == (after.st_mode & 0777));

    /* A directory which does not exist, a directory as file */
    char missing[PATH_MAX + 64];
    snprintf(missing, sizeof(missing), "%s/missing/document.xml", dir);
    testrun(!ov_xml_write_file(missing, doc, false));
    testrun(0 != access(missing, F_OK));
    testrun(!ov_xml_write_file(dir, doc, false));

    struct stat st = {0};
    testrun(0 == stat(dir, &st));
    testrun(S_ISDIR(st.st_mode));

    free(compact);
    free(pretty);
    doc = ov_xml_node_free(doc);

    testrun(0 == unlink(path));
    testrun(0 == rmdir(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_read_file(void) {

    char dir[PATH_MAX];
    testrun(make_temp_dir(dir, sizeof(dir)));

    char path[PATH_MAX + 32];
    snprintf(path, sizeof(path), "%s/document.xml", dir);

    ov_xml_config cfg = config_all();
    ov_xml_error err;

    /* No path */
    memset(&err, 0xAA, sizeof(err));
    testrun(NULL == ov_xml_read_file(NULL, cfg, &err));
    testrun(OV_XML_ERR_INVALID_ARG == err.code);
    testrun(0 == strcmp("Invalid file path", err.message));
    testrun(0 == err.offset && 0 == err.line && 0 == err.column);

    memset(&err, 0xAA, sizeof(err));
    testrun(NULL == ov_xml_read_file("", cfg, &err));
    testrun(OV_XML_ERR_INVALID_ARG == err.code);

    testrun(NULL == ov_xml_read_file(NULL, cfg, NULL));
    testrun(NULL == ov_xml_read_file("", cfg, NULL));

    /* No file, a directory */
    memset(&err, 0xAA, sizeof(err));
    testrun(NULL == ov_xml_read_file(path, cfg, &err));
    testrun(OV_XML_ERR_IO == err.code);
    testrun(NULL != strstr(err.message, path));
    testrun(NULL == ov_xml_read_file(path, cfg, NULL));

    memset(&err, 0xAA, sizeof(err));
    testrun(NULL == ov_xml_read_file(dir, cfg, &err));
    testrun(OV_XML_ERR_IO == err.code);

    /* A file as it was written by somebody else: every byte counts */
    const char *xml = "\xEF\xBB\xBF<?xml version=\"1.0\"?>\r\n"
                      "<!-- c -->\r\n"
                      "<r a='1'>\r\n"
                      "  <t>text &amp; \xE2\x82\xAC</t>\r\n"
                      "</r>\r\n";
    testrun(write_raw(path, xml, strlen(xml)));

    memset(&err, 0xAA, sizeof(err));
    ov_xml_node *doc = ov_xml_read_file(path, cfg, &err);
    testrun(doc);
    testrun(OV_XML_OK == err.code);
    testrun(encodes_to(doc, "<?xml version=\"1.0\"?><!-- c -->"
                            "<r a=\"1\">\n  <t>text &amp; \xE2\x82\xAC</t>\n</r>"));

    /* The same tree as from memory */
    ov_xml_node *memory = ov_xml_parse(xml, strlen(xml), cfg, NULL);
    testrun(memory);
    testrun(tree_equal(doc, memory));
    memory = ov_xml_node_free(memory);
    doc = ov_xml_node_free(doc);

    /* The config is used: comments not included */
    doc = ov_xml_read_file(path, ov_xml_config_default(), NULL);
    testrun(doc);
    testrun(encodes_to(doc, "<?xml version=\"1.0\"?>"
                            "<r a=\"1\">\n  <t>text &amp; \xE2\x82\xAC</t>\n</r>"));
    doc = ov_xml_node_free(doc);

    /* A file of exactly the allowed size, and of one byte more */
    cfg.limits.max_input_size = strlen(xml);
    doc = ov_xml_read_file(path, cfg, &err);
    testrun(doc);
    doc = ov_xml_node_free(doc);

    cfg.limits.max_input_size = strlen(xml) - 1;
    memset(&err, 0xAA, sizeof(err));
    testrun(NULL == ov_xml_read_file(path, cfg, &err));
    testrun(OV_XML_ERR_IO == err.code);

    /* Zero selects the default size */
    cfg.limits.max_input_size = 0;
    doc = ov_xml_read_file(path, cfg, &err);
    testrun(doc);
    doc = ov_xml_node_free(doc);

    /* A file which is malformed: code and position of the parser */
    cfg = config_all();
    xml = "<r>\n  <a>\n  </b>\n</r>\n";
    testrun(write_raw(path, xml, strlen(xml)));

    memset(&err, 0xAA, sizeof(err));
    testrun(NULL == ov_xml_read_file(path, cfg, &err));
    testrun(OV_XML_ERR_TAG_MISMATCH == err.code);
    testrun(16 == err.offset);
    testrun(3 == err.line);
    testrun(7 == err.column);
    testrun(0 == strcmp("Mismatched closing tag '</b>', expected '</a>'",
                        err.message));
    testrun(NULL == ov_xml_read_file(path, cfg, NULL));

    /* A file with a zero byte: not cut there */
    testrun(write_raw(path, "<r/>\0<x>", 8));
    memset(&err, 0xAA, sizeof(err));
    testrun(NULL == ov_xml_read_file(path, cfg, &err));
    testrun(OV_XML_ERR_SYNTAX == err.code);
    testrun(4 == err.offset);

    /* A file which is no UTF-8 */
    testrun(write_raw(path, "<r>\xFF</r>", 8));
    memset(&err, 0xAA, sizeof(err));
    testrun(NULL == ov_xml_read_file(path, cfg, &err));
    testrun(OV_XML_ERR_UTF8 == err.code);
    testrun(3 == err.offset);

    /* An empty file is no document - and no wrong argument: the same
     * error as a file of whitespace only */
    testrun(write_raw(path, "", 0));
    memset(&err, 0xAA, sizeof(err));
    testrun(NULL == ov_xml_read_file(path, cfg, &err));
    testrun(OV_XML_ERR_SYNTAX == err.code);
    testrun(0 == err.offset && 1 == err.line && 1 == err.column);
    testrun(0 == strcmp("XML document contains no root element", err.message));

    testrun(write_raw(path, " ", 1));
    memset(&err, 0xAA, sizeof(err));
    testrun(NULL == ov_xml_read_file(path, cfg, &err));
    testrun(OV_XML_ERR_SYNTAX == err.code);
    testrun(0 == strcmp("XML document contains no root element", err.message));

    testrun(write_raw(path, "", 0));
    testrun(NULL == ov_xml_read_file(path, cfg, NULL));

    testrun(0 == unlink(path));
    testrun(0 == rmdir(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_write_and_read_file_roundtrip(void) {

    char dir[PATH_MAX];
    testrun(make_temp_dir(dir, sizeof(dir)));

    char path[PATH_MAX + 32];
    snprintf(path, sizeof(path), "%s/roundtrip.xml", dir);

    ov_xml_node *doc = ov_xml_document_create();
    testrun(doc);
    testrun(ov_xml_document_set_declaration(doc, "1.0", "UTF-8", 0));
    testrun(add(doc, ov_xml_comment_create(" written by the test ")));

    ov_xml_node *root = add_element(doc, "config");
    testrun(root);
    testrun(ov_xml_element_set_attribute(root, "name", "a \"quoted\" <name>"));

    for (size_t i = 0; i < 100; i++) {

        char value[32];
        snprintf(value, sizeof(value), "value & %zu\r\n", i);

        ov_xml_node *item = add_element(root, "item");
        testrun(item);
        testrun(ov_xml_element_set_attribute(item, "value", value));
        testrun(add_text(item, value));
    }

    ov_xml_config cfg = config_all();

    /* Compact: the tree read is the tree written */
    testrun(ov_xml_write_file(path, doc, false));
    ov_xml_node *again = ov_xml_read_file(path, cfg, NULL);
    testrun(again);
    testrun(tree_equal(doc, again));
    again = ov_xml_node_free(again);

    /* Indented: the same without the whitespace of the layout */
    testrun(ov_xml_write_file(path, doc, true));

    cfg.options.preserve_whitespace = false;
    again = ov_xml_read_file(path, cfg, NULL);
    testrun(again);
    testrun(tree_equal(doc, again));
    again = ov_xml_node_free(again);

    doc = ov_xml_node_free(doc);

    testrun(0 == unlink(path));
    testrun(0 == rmdir(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_dump(void) {

    ov_xml_node *doc = layout_document();
    testrun(doc);

    FILE *stream = tmpfile();
    testrun(stream);

    testrun(!ov_xml_dump(NULL, doc));
    testrun(!ov_xml_dump(stream, NULL));
    testrun(!ov_xml_dump(NULL, NULL));

    ov_xml_node fake;
    memset(&fake, 0, sizeof(fake));
    testrun(!ov_xml_dump(stream, &fake));

    /* Nothing was written so far */
    testrun(0 == ftell(stream));

    /* Indented with two spaces, and a line end behind it */
    testrun(ov_xml_dump(stream, doc));

    char *pretty = ov_xml_encode_pretty(doc, 2);
    testrun(pretty);
    size_t len = strlen(pretty);

    testrun((long)len + 1 == ftell(stream));
    rewind(stream);

    char *content = calloc(1, len + 3);
    testrun(content);
    testrun(len + 1 == fread(content, 1, len + 2, stream));
    testrun(0 == strncmp(pretty, content, len));
    testrun('\n' == content[len]);

    /* A second dump is appended */
    testrun(0 == fseek(stream, 0, SEEK_END));
    ov_xml_node *text = ov_xml_text_create("a < b");
    testrun(text);
    testrun(ov_xml_dump(stream, text));
    testrun((long)len + 1 + 9 == ftell(stream));

    char tail[16] = {0};
    testrun(0 == fseek(stream, (long)len + 1, SEEK_SET));
    testrun(9 == fread(tail, 1, sizeof(tail) - 1, stream));
    testrun(0 == strcmp("a &lt; b\n", tail));

    text = ov_xml_node_free(text);
    free(content);
    free(pretty);
    testrun(0 == fclose(stream));

    doc = ov_xml_node_free(doc);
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

    testrun_test(test_append_helpers);
    testrun_test(test_append_escaped);
    testrun_test(test_child_kind_helpers);
    testrun_test(test_stack_push);

    testrun_test(test_encode_arguments);
    testrun_test(test_encode_each_kind_of_node);
    testrun_test(test_encode_text_escaping);
    testrun_test(test_encode_attribute_escaping);
    testrun_test(test_encode_empty_elements);
    testrun_test(test_encode_declaration);
    testrun_test(test_encode_pretty_layout);
    testrun_test(test_encode_pretty_content_is_kept);

    testrun_test(test_roundtrip_parse_encode);
    testrun_test(test_roundtrip_encode_parse);
    testrun_test(test_encode_large_output);
    testrun_test(test_encode_deep_tree);

    testrun_test(test_ov_xml_write_file);
    testrun_test(test_ov_xml_read_file);
    testrun_test(test_write_and_read_file_roundtrip);
    testrun_test(test_ov_xml_dump);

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
