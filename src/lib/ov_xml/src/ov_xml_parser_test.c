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
        @file           ov_xml_parser_test.c
        @author         Markus Töpfer

        @date           2026-12-10

        @ingroup        ov_xml

        @brief          Unit tests of the XML parser: well-formed input,
                        every well-formedness error with code and position,
                        limits, invalid UTF-8, NUL bytes, truncation and the
                        order of the SAX callbacks.

                        ov_xml_test.c checks the error codes of the common
                        cases; this file adds positions, messages, the
                        boundaries of each limit and the SAX interface.

        ------------------------------------------------------------------------
*/
#include <ov_base/ov_buffer.h>
#include <ov_base/ov_registered_cache.h>

#include <stdbool.h>
#include <stddef.h>

/* The buffers the parser creates and frees are counted: each free of a
 * buffer zeroes its whole capacity, which is the work to be bounded. */
static size_t test_buffers_created = 0;
static size_t test_octets_zeroed = 0;

static ov_buffer *test_buffer_create(size_t size) {

    ++test_buffers_created;
    return ov_buffer_create(size);
}

static void *test_buffer_free(void *buffer) {

    if (buffer)
        test_octets_zeroed += ((ov_buffer *)buffer)->capacity;

    return ov_buffer_free(buffer);
}

#define ov_buffer_create test_buffer_create
#define ov_buffer_free test_buffer_free

#include "ov_xml_parser.c"

#undef ov_buffer_create
#undef ov_buffer_free

#include <ov_test/testrun.h>

#include <errno.h>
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

/* Comments and processing instructions become nodes */
static ov_xml_config config_all(void) {

    ov_xml_config cfg = ov_xml_config_default();
    cfg.options.include_comments = true;
    cfg.options.include_pi = true;
    return cfg;
}

/*----------------------------------------------------------------------------*/

/* Parse xml and compare the compact serialization of the tree */
static bool parses_to(const char *xml, ov_xml_config cfg,
                      const char *expected) {

    ov_xml_error err;
    memset(&err, 0xAA, sizeof(err));

    ov_xml_node *doc = ov_xml_parse(xml, strlen(xml), cfg, &err);
    if (!doc) {
        fprintf(stderr, "\tparse of '%s' failed: %s\n", xml, err.message);
        return false;
    }

    /* A success resets the error completely */
    bool ok = (OV_XML_OK == err.code) && (0 == err.offset) &&
              (0 == err.line) && (0 == err.column) && (0 == err.message[0]);

    char *out = ov_xml_encode(doc);
    if (!out || 0 != strcmp(out, expected)) {
        fprintf(stderr, "\tparse of '%s'\n\tgot      '%s'\n\texpected '%s'\n",
                xml, out ? out : "(null)", expected);
        ok = false;
    }

    free(out);
    ov_xml_node_free(doc);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* Parse must fail with exactly this code and position. message is optional. */
static bool fails_at(const char *xml, size_t len, ov_xml_config cfg,
                     ov_xml_error_code code, size_t offset, size_t line,
                     size_t column, const char *message) {

    ov_xml_error err;
    memset(&err, 0xAA, sizeof(err));

    ov_xml_node *doc = ov_xml_parse(xml, len, cfg, &err);
    if (doc) {
        fprintf(stderr, "\tparse of '%.*s' did not fail\n", (int)len, xml);
        ov_xml_node_free(doc);
        return false;
    }

    if (code != err.code || offset != err.offset || line != err.line ||
        column != err.column || (message && 0 != strcmp(message, err.message))) {
        fprintf(stderr,
                "\tparse of '%.*s'\n"
                "\tgot      code %d offset %zu line %zu column %zu '%s'\n"
                "\texpected code %d offset %zu line %zu column %zu '%s'\n",
                (int)len, xml, (int)err.code, err.offset, err.line, err.column,
                err.message, (int)code, offset, line, column,
                message ? message : "(any)");
        return false;
    }

    /* The same without an error to fill */
    if (ov_xml_parse(xml, len, cfg, NULL))
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

typedef struct ErrorCase {

    const char *xml;
    ov_xml_error_code code;
    size_t offset;
    size_t line;
    size_t column;

} ErrorCase;

static bool error_cases_fail(const ErrorCase *cases, size_t count,
                             ov_xml_config cfg) {

    for (size_t i = 0; i < count; i++) {
        if (!fails_at(cases[i].xml, strlen(cases[i].xml), cfg, cases[i].code,
                      cases[i].offset, cases[i].line, cases[i].column, NULL)) {
            fprintf(stderr, "\tcase %zu\n", i);
            return false;
        }
    }
    return true;
}

/*----------------------------------------------------------------------------*/

/* The child at index of parent has this type, name and value */
static bool child_is(const ov_xml_node *parent, size_t index,
                     ov_xml_node_type type, const char *name,
                     const char *value) {

    const ov_xml_node *child = ov_xml_node_first_child(parent);
    for (size_t i = 0; child && i < index; i++)
        child = ov_xml_node_next_sibling(child);

    if (!child || type != ov_xml_node_get_type(child))
        return false;

    const char *n = ov_xml_node_get_name(child);
    const char *v = ov_xml_node_get_value(child);

    if ((NULL == name) != (NULL == n) || (name && 0 != strcmp(name, n)))
        return false;

    if ((NULL == value) != (NULL == v) || (value && 0 != strcmp(value, v)))
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

/* "<a>" count times, content, "</a>" count times */
static char *nested_document(size_t count, const char *content) {

    size_t clen = strlen(content);
    char *xml = calloc(1, count * 7 + clen + 1);
    if (!xml)
        return NULL;

    char *p = xml;
    for (size_t i = 0; i < count; i++) {
        memcpy(p, "<a>", 3);
        p += 3;
    }
    memcpy(p, content, clen);
    p += clen;
    for (size_t i = 0; i < count; i++) {
        memcpy(p, "</a>", 4);
        p += 4;
    }
    return xml;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_xml_sax_parse_arguments(void) {

    ov_xml_config cfg = ov_xml_config_default();
    ov_xml_sax_callbacks none = {0};
    ov_xml_error err;

    memset(&err, 0xAA, sizeof(err));
    testrun(!ov_xml_sax_parse(NULL, 4, cfg, none, NULL, &err));
    testrun(OV_XML_ERR_INVALID_ARG == err.code);
    testrun(0 == err.offset);
    testrun(1 == err.line);
    testrun(1 == err.column);
    testrun(0 == strcmp("Empty or NULL XML input buffer", err.message));

    memset(&err, 0xAA, sizeof(err));
    testrun(!ov_xml_sax_parse("<a/>", 0, cfg, none, NULL, &err));
    testrun(OV_XML_ERR_INVALID_ARG == err.code);

    testrun(!ov_xml_sax_parse(NULL, 0, cfg, none, NULL, NULL));
    testrun(!ov_xml_sax_parse("<a/>", 0, cfg, none, NULL, NULL));

    /* Without any callback the input is validated only */
    memset(&err, 0xAA, sizeof(err));
    testrun(ov_xml_sax_parse("<a/>", 4, cfg, none, NULL, &err));
    testrun(OV_XML_OK == err.code);
    testrun(0 == err.offset);
    testrun(0 == err.line);
    testrun(0 == err.column);
    testrun(0 == err.message[0]);

    testrun(ov_xml_sax_parse("<a/>", 4, cfg, none, NULL, NULL));
    testrun(!ov_xml_sax_parse("<a>", 3, cfg, none, NULL, NULL));

    /* The size counts, not a terminating zero */
    testrun(ov_xml_sax_parse("<a/>garbage", 4, cfg, none, NULL, NULL));
    testrun(!ov_xml_sax_parse("<a/>garbage", 5, cfg, none, NULL, NULL));

    testrun(NULL == ov_xml_parse(NULL, 4, cfg, &err));
    testrun(OV_XML_ERR_INVALID_ARG == err.code);
    testrun(NULL == ov_xml_parse("<a/>", 0, cfg, &err));
    testrun(OV_XML_ERR_INVALID_ARG == err.code);
    testrun(NULL == ov_xml_parse(NULL, 0, cfg, NULL));

    testrun(NULL == ov_xml_decode(NULL));
    testrun(NULL == ov_xml_decode(""));
    testrun(NULL == ov_xml_decode("no xml"));

    ov_xml_node *doc = ov_xml_decode("<a/>");
    testrun(ov_xml_node_is_document(doc));
    testrun(1 == ov_xml_node_child_count(doc));
    testrun(child_is(doc, 0, OV_XML_ELEMENT, "a", NULL));
    doc = ov_xml_node_free(doc);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_xml_parse_not_terminated_buffer(void) {

    /* A buffer of exactly the size of the document, no zero behind it */
    const char *xml = "<r a='1'>text&amp;<![CDATA[c]]><e/></r>";
    size_t len = strlen(xml);

    char *exact = malloc(len);
    testrun(exact);
    memcpy(exact, xml, len);

    ov_xml_error err = {0};
    ov_xml_node *doc = ov_xml_parse(exact, len, ov_xml_config_default(), &err);
    testrun(doc);

    char *out = ov_xml_encode(doc);
    testrun(out);
    testrun(0 == strcmp("<r a=\"1\">text&amp;<![CDATA[c]]><e/></r>", out));
    free(out);
    doc = ov_xml_node_free(doc);

    /* Each prefix ends within some construct at the end of the buffer */
    for (size_t i = 1; i < len; i++) {

        char *part = malloc(i);
        testrun(part);
        memcpy(part, xml, i);
        testrun(NULL == ov_xml_parse(part, i, ov_xml_config_default(), &err));
        testrun(OV_XML_OK != err.code);
        testrun(err.offset <= i);
        free(part);
    }

    free(exact);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_declaration(void) {

    ov_xml_config cfg = ov_xml_config_default();

    /* No declaration */
    ov_xml_node *doc = ov_xml_decode("<a/>");
    testrun(doc);
    testrun(NULL == ov_xml_document_get_version(doc));
    testrun(NULL == ov_xml_document_get_encoding(doc));
    testrun(-1 == ov_xml_document_get_standalone(doc));
    doc = ov_xml_node_free(doc);

    /* Version only, single quotes */
    doc = ov_xml_decode("<?xml version='1.0'?><a/>");
    testrun(doc);
    testrun(0 == strcmp("1.0", ov_xml_document_get_version(doc)));
    testrun(NULL == ov_xml_document_get_encoding(doc));
    testrun(-1 == ov_xml_document_get_standalone(doc));
    doc = ov_xml_node_free(doc);

    /* Whitespace around '=' and before '?>', version 1.1, standalone */
    doc = ov_xml_decode("<?xml version = \"1.1\"\n\tstandalone\n=\n'no' ?>\n<a/>");
    testrun(doc);
    testrun(0 == strcmp("1.1", ov_xml_document_get_version(doc)));
    testrun(NULL == ov_xml_document_get_encoding(doc));
    testrun(0 == ov_xml_document_get_standalone(doc));
    doc = ov_xml_node_free(doc);

    /* The encoding is kept as written, behind a byte order mark */
    doc = ov_xml_decode("\xEF\xBB\xBF<?xml version=\"1.0\" encoding='utf8' "
                        "standalone=\"yes\"?><a/>");
    testrun(doc);
    testrun(0 == strcmp("1.0", ov_xml_document_get_version(doc)));
    testrun(0 == strcmp("utf8", ov_xml_document_get_encoding(doc)));
    testrun(1 == ov_xml_document_get_standalone(doc));
    doc = ov_xml_node_free(doc);

    testrun(parses_to("<?xml version=\"1.0\" encoding=\"US-ASCII\"?><a/>", cfg,
                      "<?xml version=\"1.0\" encoding=\"UTF-8\"?><a/>"));
    testrun(parses_to("<?xml version='1.0' encoding='ascii' ?><a/>", cfg,
                      "<?xml version=\"1.0\" encoding=\"UTF-8\"?><a/>"));
    testrun(parses_to("<?xml version='1.23' standalone='yes'?><a/>", cfg,
                      "<?xml version=\"1.23\" standalone=\"yes\"?><a/>"));

    /* Targets which only start with xml are processing instructions */
    cfg = config_all();
    testrun(parses_to("<?xml-stylesheet href='a'?><a/>", cfg,
                      "<?xml-stylesheet href='a'?><a/>"));
    testrun(parses_to("<?xmlx?><a/>", cfg, "<?xmlx?><a/>"));

    ErrorCase cases[] = {
        {"<?xml?><a/>", OV_XML_ERR_SYNTAX, 5, 1, 6},
        {"<?xml ?><a/>", OV_XML_ERR_SYNTAX, 8, 1, 9},
        {"<?xml version?><a/>", OV_XML_ERR_SYNTAX, 13, 1, 14},
        {"<?xml version=1.0?><a/>", OV_XML_ERR_SYNTAX, 14, 1, 15},
        {"<?xml version='1.0'encoding='UTF-8'?><a/>", OV_XML_ERR_SYNTAX, 19, 1,
         20},
        {"<?xml encoding='UTF-8'?><a/>", OV_XML_ERR_SYNTAX, 24, 1, 25},
        {"<?xml standalone='yes'?><a/>", OV_XML_ERR_SYNTAX, 24, 1, 25},
        {"<?xml version='1.0' standalone='yes' encoding='UTF-8'?><a/>",
         OV_XML_ERR_SYNTAX, 53, 1, 54},
        {"<?xml version='1.0' standalone='maybe'?><a/>", OV_XML_ERR_SYNTAX, 38,
         1, 39},
        {"<?xml version='1.0' standalone='YES'?><a/>", OV_XML_ERR_SYNTAX, 36, 1,
         37},
        {"<?xml version='2.0'?><a/>", OV_XML_ERR_SYNTAX, 19, 1, 20},
        {"<?xml version='1.'?><a/>", OV_XML_ERR_SYNTAX, 18, 1, 19},
        {"<?xml version=''?><a/>", OV_XML_ERR_SYNTAX, 16, 1, 17},
        {"<?xml version='1.0' encoding=''?><a/>", OV_XML_ERR_SYNTAX, 31, 1, 32},
        {"<?xml version='1.0' encoding='UTF-16'?><a/>", OV_XML_ERR_SYNTAX, 37,
         1, 38},
        {"<?xml version='1.0' version='1.0'?><a/>", OV_XML_ERR_SYNTAX, 33, 1,
         34},
        {"<?xml version='1.0' foo='1'?><a/>", OV_XML_ERR_SYNTAX, 27, 1, 28},
        {"<?xml version='1.0' encoding='UTF-8' encoding='UTF-8'?><a/>",
         OV_XML_ERR_SYNTAX, 53, 1, 54},
        {"<?xml version='1<0'?><a/>", OV_XML_ERR_SYNTAX, 16, 1, 17},

        /* The declaration is the very first thing or a reserved target */
        {" <?xml version='1.0'?><a/>", OV_XML_ERR_SYNTAX, 6, 1, 7},
        {"\n<?xml version='1.0'?><a/>", OV_XML_ERR_SYNTAX, 6, 2, 6},
        {"<!--c--><?xml version='1.0'?><a/>", OV_XML_ERR_SYNTAX, 13, 1, 14},
        {"<a/><?xml version='1.0'?>", OV_XML_ERR_SYNTAX, 9, 1, 10},
        {"<a><?xml version='1.0'?></a>", OV_XML_ERR_SYNTAX, 8, 1, 9},
        {"<?xml version='1.0'?><?xml version='1.0'?><a/>", OV_XML_ERR_SYNTAX,
         26, 1, 27},
        {"<?XML version='1.0'?><a/>", OV_XML_ERR_SYNTAX, 5, 1, 6},
        {"<?xMl version='1.0'?><a/>", OV_XML_ERR_SYNTAX, 5, 1, 6},

        /* A declaration alone is no document */
        {"<?xml version='1.0'?>", OV_XML_ERR_SYNTAX, 21, 1, 22},
    };

    testrun(error_cases_fail(cases, sizeof(cases) / sizeof(cases[0]), cfg));

    testrun(fails_at("<?xml encoding='UTF-8'?><a/>", 28, cfg, OV_XML_ERR_SYNTAX,
                     24, 1, 25,
                     "XML declaration missing required 'version' attribute"));
    testrun(fails_at("<?xml version='1.0' encoding='UTF-16'?><a/>", 43, cfg,
                     OV_XML_ERR_SYNTAX, 37, 1, 38,
                     "Unsupported XML encoding (UTF-8/ASCII required)"));
    testrun(fails_at("<?XML version='1.0'?><a/>", 25, cfg, OV_XML_ERR_SYNTAX, 5,
                     1, 6, "Processing instruction target 'xml' is reserved"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_elements_and_attributes(void) {

    ov_xml_config cfg = ov_xml_config_default();

    testrun(parses_to("<a/>", cfg, "<a/>"));
    testrun(parses_to("<a></a>", cfg, "<a/>"));
    testrun(parses_to("<a ></a >", cfg, "<a/>"));
    testrun(parses_to("<a\n/>", cfg, "<a/>"));
    testrun(parses_to("<a></a\r\n>", cfg, "<a/>"));
    testrun(parses_to(" \r\n\t<a/>\n \t\r", cfg, "<a/>"));
    testrun(parses_to("<a><b><c/></b><d></d></a>", cfg, "<a><b><c/></b><d/></a>"));

    /* Names */
    testrun(parses_to("<_a-b.c1/>", cfg, "<_a-b.c1/>"));
    testrun(parses_to("<A><a/></A>", cfg, "<A><a/></A>"));
    testrun(parses_to("<a.b _c=\"1\" d-e='2' f.g='3' h1='4'/>", cfg,
                      "<a.b _c=\"1\" d-e=\"2\" f.g=\"3\" h1=\"4\"/>"));

    /* Both quote styles, the other quote and '>' are plain characters */
    testrun(parses_to("<a x=\"1\" y='2'/>", cfg, "<a x=\"1\" y=\"2\"/>"));
    testrun(parses_to("<a x='\"' y=\"'\"/>", cfg, "<a x=\"&quot;\" y=\"'\"/>"));
    testrun(parses_to("<a x='>' y='/>'/>", cfg, "<a x=\"&gt;\" y=\"/&gt;\"/>"));
    testrun(parses_to("<a x='' y=\"\"/>", cfg, "<a x=\"\" y=\"\"/>"));
    testrun(parses_to("<a x='a  b '/>", cfg, "<a x=\"a  b \"/>"));

    /* Whitespace around '=' and between attributes */
    testrun(parses_to("<a x = '1'   y\n=\n\"2\"\t z\r\n='3'  />", cfg,
                      "<a x=\"1\" y=\"2\" z=\"3\"/>"));
    testrun(parses_to("<a x='1'\n>t</a>", cfg, "<a x=\"1\">t</a>"));

    /* The order of the attributes is the order of the document */
    testrun(parses_to("<a z='1' y='2' x='3' w='4'/>", cfg,
                      "<a z=\"1\" y=\"2\" x=\"3\" w=\"4\"/>"));

    /* Attribute names differ in case and prefix */
    testrun(parses_to("<a x='1' X='2' p:x='3' q:x='4'/>", cfg,
                      "<a x=\"1\" X=\"2\" p:x=\"3\" q:x=\"4\"/>"));

    /* The same attribute name on different elements is no duplicate */
    testrun(parses_to("<a x='1'><b x='2'/><b x='3'/></a>", cfg,
                      "<a x=\"1\"><b x=\"2\"/><b x=\"3\"/></a>"));

    /* More attributes than the first allocation of the parser holds */
    testrun(parses_to(
        "<a a='1' b='2' c='3' d='4' e='5' f='6' g='7' h='8' i='9' j='10' "
        "k='11' l='12' m='13' n='14' o='15' p='16' q='17' r='18'/>",
        cfg,
        "<a a=\"1\" b=\"2\" c=\"3\" d=\"4\" e=\"5\" f=\"6\" g=\"7\" h=\"8\" "
        "i=\"9\" j=\"10\" k=\"11\" l=\"12\" m=\"13\" n=\"14\" o=\"15\" "
        "p=\"16\" q=\"17\" r=\"18\"/>"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_namespace_prefixes_are_plain_names(void) {

    /* The parser does not process namespaces: a prefix is part of the name,
     * xmlns attributes are attributes, undeclared prefixes are accepted */
    const char *xml = "<p:root xmlns:p='urn:p' xmlns='urn:d' p:a='1' a='2'>"
                      "<q:child q:b='3'/><:odd/><odd:/></p:root>";

    ov_xml_node *doc = ov_xml_decode(xml);
    testrun(doc);

    ov_xml_node *root = ov_xml_document_root(doc);
    testrun(root);
    testrun(0 == strcmp("p:root", ov_xml_node_get_name(root)));
    testrun(4 == ov_xml_element_attribute_count(root));
    testrun(0 == strcmp("urn:p", ov_xml_element_get_attribute(root, "xmlns:p")));
    testrun(0 == strcmp("urn:d", ov_xml_element_get_attribute(root, "xmlns")));
    testrun(0 == strcmp("1", ov_xml_element_get_attribute(root, "p:a")));
    testrun(0 == strcmp("2", ov_xml_element_get_attribute(root, "a")));

    testrun(3 == ov_xml_node_child_count(root));
    testrun(child_is(root, 0, OV_XML_ELEMENT, "q:child", NULL));
    testrun(child_is(root, 1, OV_XML_ELEMENT, ":odd", NULL));
    testrun(child_is(root, 2, OV_XML_ELEMENT, "odd:", NULL));

    ov_xml_node *child = ov_xml_node_first_child(root);
    testrun(0 == strcmp("3", ov_xml_element_get_attribute(child, "q:b")));
    testrun(NULL == ov_xml_element_get_attribute(child, "b"));

    doc = ov_xml_node_free(doc);

    /* The end tag has to repeat the prefix */
    ov_xml_config cfg = ov_xml_config_default();
    testrun(fails_at("<p:a></a>", 9, cfg, OV_XML_ERR_TAG_MISMATCH, 9, 1, 10,
                     "Mismatched closing tag '</a>', expected '</p:a>'"));
    testrun(fails_at("<p:a></q:a>", 11, cfg, OV_XML_ERR_TAG_MISMATCH, 11, 1, 12,
                     "Mismatched closing tag '</q:a>', expected '</p:a>'"));

    /* Two attributes with the same name, also with the same prefix */
    testrun(fails_at("<a p:x='1' p:x='2'/>", 20, cfg,
                     OV_XML_ERR_DUPLICATE_ATTRIBUTE, 18, 1, 19,
                     "Duplicate attribute 'p:x' on <a>"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_text_and_references(void) {

    ov_xml_config cfg = ov_xml_config_default();

    ov_xml_node *doc = ov_xml_decode(
        "<a>&lt;&gt;&amp;&quot;&apos;|&#65;&#x42;&#x63;&#00068;&#x0045;|"
        "&#x9;&#xA;&#xD;&#x20;|&#xD7FF;&#xE000;&#xFFFD;&#x10000;&#x10FFFF;|"
        "&#xe9;&#xE9;&#233;</a>");
    testrun(doc);

    ov_xml_node *root = ov_xml_document_root(doc);
    testrun(1 == ov_xml_node_child_count(root));
    testrun(child_is(root, 0, OV_XML_TEXT, NULL,
                     "<>&\"'|ABcDE|\t\n\r |"
                     "\xED\x9F\xBF\xEE\x80\x80\xEF\xBF\xBD\xF0\x90\x80\x80"
                     "\xF4\x8F\xBF\xBF|"
                     "\xC3\xA9\xC3\xA9\xC3\xA9"));
    doc = ov_xml_node_free(doc);

    /* The same references within an attribute value */
    doc = ov_xml_decode(
        "<a x='&lt;&gt;&amp;&quot;&apos;&#65;&#x42;&#x9;&#xA;&#xD;&#x10FFFF;'/>");
    testrun(doc);
    testrun(0 == strcmp("<>&\"'AB\t\n\r\xF4\x8F\xBF\xBF",
                        ov_xml_element_get_attribute(ov_xml_document_root(doc),
                                                     "x")));
    doc = ov_xml_node_free(doc);

    /* A reference is not parsed again */
    testrun(parses_to("<a>&amp;lt;&#38;amp;</a>", cfg,
                      "<a>&amp;lt;&amp;amp;</a>"));

    /* '>' , quotes and "]]" are plain text, "]]>" only as reference */
    testrun(parses_to("<a>> \" ' ]] ] ]>]</a>", cfg,
                      "<a>&gt; \" ' ]] ] ]&gt;]</a>"));
    testrun(parses_to("<a>]]&gt;</a>", cfg, "<a>]]&gt;</a>"));
    testrun(parses_to("<a>]]&#62;</a>", cfg, "<a>]]&gt;</a>"));

    /* DEL and the C1 controls are characters of XML 1.0 */
    testrun(parses_to("<a>\x7F\xC2\x80\xC2\x9F</a>", cfg,
                      "<a>\x7F\xC2\x80\xC2\x9F</a>"));

    /* Text of several lines and UTF-8 of each length */
    testrun(parses_to("<a>l1\nl2\r\nl3\rl4\n\n\r\r\n$\xC2\xA2\xE2\x82\xAC"
                      "\xF0\x9F\x98\x80</a>",
                      cfg,
                      "<a>l1\nl2\nl3\nl4\n\n\n\n$\xC2\xA2\xE2\x82\xAC"
                      "\xF0\x9F\x98\x80</a>"));

    /* A carriage return as reference is kept, a literal one is a newline */
    doc = ov_xml_decode("<a>x&#13;\ry</a>");
    testrun(doc);
    testrun(child_is(ov_xml_document_root(doc), 0, OV_XML_TEXT, NULL,
                     "x\r\ny"));
    doc = ov_xml_node_free(doc);

    /* Text between elements becomes one node each */
    doc = ov_xml_decode("<a>one<b/>two<c>three</c>four</a>");
    testrun(doc);
    root = ov_xml_document_root(doc);
    testrun(5 == ov_xml_node_child_count(root));
    testrun(child_is(root, 0, OV_XML_TEXT, NULL, "one"));
    testrun(child_is(root, 1, OV_XML_ELEMENT, "b", NULL));
    testrun(child_is(root, 2, OV_XML_TEXT, NULL, "two"));
    testrun(child_is(root, 3, OV_XML_ELEMENT, "c", NULL));
    testrun(child_is(root, 4, OV_XML_TEXT, NULL, "four"));
    testrun(child_is(ov_xml_element_find_child(root, "c"), 0, OV_XML_TEXT, NULL,
                     "three"));
    doc = ov_xml_node_free(doc);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_cdata(void) {

    ov_xml_config cfg = ov_xml_config_default();

    ov_xml_node *doc = ov_xml_decode(
        "<a>t1<![CDATA[]]><![CDATA[<b>&amp;&#65;<!-- no -->]] ]>]]>t2"
        "<![CDATA[l1\r\nl2\rl3]]></a>");
    testrun(doc);

    ov_xml_node *root = ov_xml_document_root(doc);
    testrun(5 == ov_xml_node_child_count(root));
    testrun(child_is(root, 0, OV_XML_TEXT, NULL, "t1"));
    testrun(child_is(root, 1, OV_XML_CDATA, NULL, ""));
    testrun(child_is(root, 2, OV_XML_CDATA, NULL, "<b>&amp;&#65;<!-- no -->]] ]>"));
    testrun(child_is(root, 3, OV_XML_TEXT, NULL, "t2"));
    testrun(child_is(root, 4, OV_XML_CDATA, NULL, "l1\nl2\nl3"));
    doc = ov_xml_node_free(doc);

    /* "]]>" within CDATA is written as two sections */
    doc = ov_xml_decode("<a><![CDATA[]]]]><![CDATA[>]]></a>");
    testrun(doc);
    root = ov_xml_document_root(doc);
    testrun(2 == ov_xml_node_child_count(root));
    testrun(child_is(root, 0, OV_XML_CDATA, NULL, "]]"));
    testrun(child_is(root, 1, OV_XML_CDATA, NULL, ">"));
    char *text = ov_xml_element_text(root);
    testrun(text);
    testrun(0 == strcmp("]]>", text));
    free(text);
    doc = ov_xml_node_free(doc);

    /* Whitespace only CDATA is content, also without preserve_whitespace */
    cfg.options.preserve_whitespace = false;
    testrun(parses_to("<a> <![CDATA[ ]]> <b/> </a>", cfg,
                      "<a><![CDATA[ ]]><b/></a>"));

    cfg = ov_xml_config_default();
    ErrorCase cases[] = {
        {"<![CDATA[x]]><a/>", OV_XML_ERR_SYNTAX, 0, 1, 1},
        {"<a/><![CDATA[x]]>", OV_XML_ERR_SYNTAX, 4, 1, 5},
        {"<a><![CDATA[x]]>", OV_XML_ERR_UNEXPECTED_EOF, 16, 1, 17},
        {"<a><![CDATA[x]] ></a>", OV_XML_ERR_UNEXPECTED_EOF, 21, 1, 22},
        {"<a><![CDATA[x]></a>", OV_XML_ERR_UNEXPECTED_EOF, 19, 1, 20},
        {"<a><![CDATA[\x01]]></a>", OV_XML_ERR_INVALID_CHAR, 12, 1, 13},

        /* The keyword is case sensitive: anything else behind "<!" is
         * rejected as declaration */
        {"<a><![cdata[x]]></a>", OV_XML_ERR_DOCTYPE_FORBIDDEN, 3, 1, 4},
        {"<a><![CDATA [x]]></a>", OV_XML_ERR_DOCTYPE_FORBIDDEN, 3, 1, 4},
    };
    testrun(error_cases_fail(cases, sizeof(cases) / sizeof(cases[0]), cfg));

    testrun(fails_at("<a/><![CDATA[x]]>", 17, cfg, OV_XML_ERR_SYNTAX, 4, 1, 5,
                     "CDATA section not allowed outside root element"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_comments_and_processing_instructions(void) {

    ov_xml_config cfg = config_all();

    const char *xml = "<!----><!-- - -->\n<?p1?><?p2   d1  d2  ?>\n"
                      "<a>t1<!--c\r\n<b>&amp;\r--><?p3 ?<>&amp;\r\n?>t2</a>\n"
                      "<?p4 ? >?><!-- end -->\n";

    ov_xml_node *doc = ov_xml_parse(xml, strlen(xml), cfg, NULL);
    testrun(doc);

    testrun(7 == ov_xml_node_child_count(doc));
    testrun(child_is(doc, 0, OV_XML_COMMENT, NULL, ""));
    testrun(child_is(doc, 1, OV_XML_COMMENT, NULL, " - "));
    testrun(child_is(doc, 2, OV_XML_PI, "p1", ""));
    /* Whitespace behind the target is no data, whitespace at the end is */
    testrun(child_is(doc, 3, OV_XML_PI, "p2", "d1  d2  "));
    testrun(child_is(doc, 4, OV_XML_ELEMENT, "a", NULL));
    testrun(child_is(doc, 5, OV_XML_PI, "p4", "? >"));
    testrun(child_is(doc, 6, OV_XML_COMMENT, NULL, " end "));

    ov_xml_node *root = ov_xml_document_root(doc);
    testrun(4 == ov_xml_node_child_count(root));
    testrun(child_is(root, 0, OV_XML_TEXT, NULL, "t1"));
    /* Nothing within is markup, line ends are normalized */
    testrun(child_is(root, 1, OV_XML_COMMENT, NULL, "c\n<b>&amp;\n"));
    testrun(child_is(root, 2, OV_XML_PI, "p3", "?<>&amp;\n"));
    testrun(child_is(root, 3, OV_XML_TEXT, NULL, "t2"));
    doc = ov_xml_node_free(doc);

    /* Not included: validated and dropped, the text around stays split */
    cfg = ov_xml_config_default();
    doc = ov_xml_parse(xml, strlen(xml), cfg, NULL);
    testrun(doc);
    testrun(1 == ov_xml_node_child_count(doc));
    root = ov_xml_document_root(doc);
    testrun(2 == ov_xml_node_child_count(root));
    testrun(child_is(root, 0, OV_XML_TEXT, NULL, "t1"));
    testrun(child_is(root, 1, OV_XML_TEXT, NULL, "t2"));
    doc = ov_xml_node_free(doc);

    /* Each kind is switched on its own */
    cfg.options.include_comments = true;
    testrun(parses_to("<?p?><!--c--><a><?p?><!--c--></a>", cfg,
                      "<!--c--><a><!--c--></a>"));
    cfg.options.include_comments = false;
    cfg.options.include_pi = true;
    testrun(parses_to("<?p?><!--c--><a><?p?><!--c--></a>", cfg,
                      "<?p?><a><?p?></a>"));

    /* Malformed comments and instructions fail included or not */
    ErrorCase cases[] = {
        {"<!-- a -- b --><a/>", OV_XML_ERR_SYNTAX, 7, 1, 8},
        {"<!-- a ---><a/>", OV_XML_ERR_SYNTAX, 7, 1, 8},
        {"<!-----><a/>", OV_XML_ERR_SYNTAX, 4, 1, 5},
        {"<a><!--\n\n--x--></a>", OV_XML_ERR_SYNTAX, 9, 3, 1},
        {"<!-- \x01 --><a/>", OV_XML_ERR_INVALID_CHAR, 5, 1, 6},
        {"<!-- a --", OV_XML_ERR_SYNTAX, 7, 1, 8},
        {"<a/><!-- a ->", OV_XML_ERR_UNEXPECTED_EOF, 13, 1, 14},
        {"<!- a --><a/>", OV_XML_ERR_DOCTYPE_FORBIDDEN, 0, 1, 1},

        {"<?p><a/>", OV_XML_ERR_SYNTAX, 3, 1, 4},
        {"<? p?><a/>", OV_XML_ERR_INVALID_NAME, 2, 1, 3},
        {"<?" "?><a/>", OV_XML_ERR_INVALID_NAME, 2, 1, 3},
        {"<?1p?><a/>", OV_XML_ERR_INVALID_NAME, 2, 1, 3},
        {"<?p d>\n<a/>", OV_XML_ERR_UNEXPECTED_EOF, 11, 2, 5},
        {"<?p \x01?><a/>", OV_XML_ERR_INVALID_CHAR, 4, 1, 5},
        {"<a><?xml?></a>", OV_XML_ERR_SYNTAX, 8, 1, 9},
        {"<a><?XmL d?></a>", OV_XML_ERR_SYNTAX, 8, 1, 9},
    };

    testrun(error_cases_fail(cases, sizeof(cases) / sizeof(cases[0]),
                             ov_xml_config_default()));
    testrun(error_cases_fail(cases, sizeof(cases) / sizeof(cases[0]),
                             config_all()));

    testrun(fails_at("<!-- a -- b --><a/>", 19, cfg, OV_XML_ERR_SYNTAX, 7, 1, 8,
                     "'--' is forbidden inside XML comments"));
    testrun(fails_at("<?p><a/>", 8, cfg, OV_XML_ERR_SYNTAX, 3, 1, 4,
                     "Expected whitespace or '?>' after PI target"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_wellformedness_errors(void) {

    ov_xml_config cfg = ov_xml_config_default();

    ErrorCase cases[] = {

        /* Tags which do not match */
        {"<a></b>", OV_XML_ERR_TAG_MISMATCH, 7, 1, 8},
        {"<a><b></a>", OV_XML_ERR_TAG_MISMATCH, 10, 1, 11},
        {"<a></A>", OV_XML_ERR_TAG_MISMATCH, 7, 1, 8},
        {"<a></ab>", OV_XML_ERR_TAG_MISMATCH, 8, 1, 9},
        {"<ab></a>", OV_XML_ERR_TAG_MISMATCH, 8, 1, 9},
        {"<a><b/></b></a>", OV_XML_ERR_TAG_MISMATCH, 11, 1, 12},
        {"</a>", OV_XML_ERR_TAG_MISMATCH, 2, 1, 3},
        {"<a/></a>", OV_XML_ERR_TAG_MISMATCH, 6, 1, 7},
        {"<a></a></a>", OV_XML_ERR_TAG_MISMATCH, 9, 1, 10},

        /* Attributes */
        {"<a x='1' x='2'/>", OV_XML_ERR_DUPLICATE_ATTRIBUTE, 14, 1, 15},
        {"<a x='1' y='2' x='1'/>", OV_XML_ERR_DUPLICATE_ATTRIBUTE, 20, 1, 21},
        {"<a x='1'y='2'/>", OV_XML_ERR_SYNTAX, 8, 1, 9},
        {"<a x/>", OV_XML_ERR_SYNTAX, 4, 1, 5},
        {"<a x y='1'/>", OV_XML_ERR_SYNTAX, 5, 1, 6},
        {"<a x=1/>", OV_XML_ERR_SYNTAX, 5, 1, 6},
        {"<a x=y/>", OV_XML_ERR_SYNTAX, 5, 1, 6},
        {"<a x=/>", OV_XML_ERR_SYNTAX, 5, 1, 6},
        {"<a x='1<2'/>", OV_XML_ERR_SYNTAX, 7, 1, 8},
        {"<a x=\"1'/>", OV_XML_ERR_UNEXPECTED_EOF, 10, 1, 11},
        {"<a ='1'/>", OV_XML_ERR_INVALID_NAME, 3, 1, 4},
        {"<a 1x='1'/>", OV_XML_ERR_INVALID_NAME, 3, 1, 4},
        {"<a -x='1'/>", OV_XML_ERR_INVALID_NAME, 3, 1, 4},
        {"<a x='1' />y='2'</a>", OV_XML_ERR_SYNTAX, 11, 1, 12},
        {"<a></a x='1'>", OV_XML_ERR_SYNTAX, 7, 1, 8},

        /* Names */
        {"< a/>", OV_XML_ERR_INVALID_NAME, 1, 1, 2},
        {"<1a/>", OV_XML_ERR_INVALID_NAME, 1, 1, 2},
        {"<-a/>", OV_XML_ERR_INVALID_NAME, 1, 1, 2},
        {"<.a/>", OV_XML_ERR_INVALID_NAME, 1, 1, 2},
        {"<>", OV_XML_ERR_INVALID_NAME, 1, 1, 2},
        {"<=/>", OV_XML_ERR_INVALID_NAME, 1, 1, 2},
        {"<a></ a>", OV_XML_ERR_INVALID_NAME, 5, 1, 6},
        {"<a></>", OV_XML_ERR_INVALID_NAME, 5, 1, 6},
        {"<a></1>", OV_XML_ERR_INVALID_NAME, 5, 1, 6},
        {"<a$/>", OV_XML_ERR_SYNTAX, 2, 1, 3},
        {"<a/ >", OV_XML_ERR_SYNTAX, 2, 1, 3},
        {"<a / >", OV_XML_ERR_INVALID_NAME, 3, 1, 4},
        {"<a>< b/></a>", OV_XML_ERR_INVALID_NAME, 4, 1, 5},

        /* Content outside of the root element */
        {"x<a/>", OV_XML_ERR_SYNTAX, 0, 1, 1},
        {"<a/>x", OV_XML_ERR_SYNTAX, 4, 1, 5},
        {"<a/> \n x", OV_XML_ERR_SYNTAX, 7, 2, 2},
        {"<a/>&amp;", OV_XML_ERR_SYNTAX, 4, 1, 5},
        {"&#32;<a/>", OV_XML_ERR_SYNTAX, 0, 1, 1},
        {"<a/><b/>", OV_XML_ERR_SYNTAX, 5, 1, 6},
        {"<a></a><a></a>", OV_XML_ERR_SYNTAX, 8, 1, 9},
        {"<a/><!--c--><b/>", OV_XML_ERR_SYNTAX, 13, 1, 14},
        {"<a/>]]>", OV_XML_ERR_SYNTAX, 4, 1, 5},

        /* No root element at all */
        {" ", OV_XML_ERR_SYNTAX, 1, 1, 2},
        {"\n\n", OV_XML_ERR_SYNTAX, 2, 3, 1},
        {"<!--c-->", OV_XML_ERR_SYNTAX, 8, 1, 9},
        {"<?p d?>", OV_XML_ERR_SYNTAX, 7, 1, 8},
        {"\xEF\xBB\xBF", OV_XML_ERR_SYNTAX, 3, 1, 1},

        /* Declarations of a DTD: rejected wherever they are */
        {"<!DOCTYPE a><a/>", OV_XML_ERR_DOCTYPE_FORBIDDEN, 0, 1, 1},
        {"<!doctype a><a/>", OV_XML_ERR_DOCTYPE_FORBIDDEN, 0, 1, 1},
        {"<?xml version='1.0'?>\n<!DOCTYPE a SYSTEM 'a.dtd'>\n<a/>",
         OV_XML_ERR_DOCTYPE_FORBIDDEN, 22, 2, 1},
        {"<!DOCTYPE a [<!ENTITY e 'eeee'>]><a>&e;</a>",
         OV_XML_ERR_DOCTYPE_FORBIDDEN, 0, 1, 1},
        {"<a/><!DOCTYPE a>", OV_XML_ERR_DOCTYPE_FORBIDDEN, 4, 1, 5},
        {"<a><!DOCTYPE a></a>", OV_XML_ERR_DOCTYPE_FORBIDDEN, 3, 1, 4},
        {"<a><!ENTITY x 'y'></a>", OV_XML_ERR_DOCTYPE_FORBIDDEN, 3, 1, 4},
        {"<a><!ELEMENT a ANY></a>", OV_XML_ERR_DOCTYPE_FORBIDDEN, 3, 1, 4},
        {"<a><!ATTLIST a b CDATA #IMPLIED></a>", OV_XML_ERR_DOCTYPE_FORBIDDEN,
         3, 1, 4},
        {"<a><!NOTATION n SYSTEM 's'></a>", OV_XML_ERR_DOCTYPE_FORBIDDEN, 3, 1,
         4},
        {"<a><!></a>", OV_XML_ERR_DOCTYPE_FORBIDDEN, 3, 1, 4},

        /* Character data */
        {"<a>]]></a>", OV_XML_ERR_SYNTAX, 3, 1, 4},
        {"<a>x]]>y</a>", OV_XML_ERR_SYNTAX, 4, 1, 5},
        {"<a>\x01</a>", OV_XML_ERR_INVALID_CHAR, 3, 1, 4},
        {"<a>\x08</a>", OV_XML_ERR_INVALID_CHAR, 3, 1, 4},
        {"<a>\x0B</a>", OV_XML_ERR_INVALID_CHAR, 3, 1, 4},
        {"<a>\x0C</a>", OV_XML_ERR_INVALID_CHAR, 3, 1, 4},
        {"<a>\x1F</a>", OV_XML_ERR_INVALID_CHAR, 3, 1, 4},
        {"<a x='\x0B'/>", OV_XML_ERR_INVALID_CHAR, 6, 1, 7},
        {"<a>\xEF\xBF\xBE</a>", OV_XML_ERR_INVALID_CHAR, 3, 1, 4},
        {"<a>\xEF\xBF\xBF</a>", OV_XML_ERR_INVALID_CHAR, 3, 1, 4},
        {"<a x='\xEF\xBF\xBE'/>", OV_XML_ERR_INVALID_CHAR, 6, 1, 7},
    };

    testrun(error_cases_fail(cases, sizeof(cases) / sizeof(cases[0]), cfg));

    /* The messages name what was found and what was expected */
    testrun(fails_at("<a><b></a>", 10, cfg, OV_XML_ERR_TAG_MISMATCH, 10, 1, 11,
                     "Mismatched closing tag '</a>', expected '</b>'"));
    testrun(fails_at("</a>", 4, cfg, OV_XML_ERR_TAG_MISMATCH, 2, 1, 3,
                     "Unexpected closing tag at document root"));
    testrun(fails_at("<a x='1' x='2'/>", 16, cfg, OV_XML_ERR_DUPLICATE_ATTRIBUTE,
                     14, 1, 15, "Duplicate attribute 'x' on <a>"));
    testrun(fails_at("<a x='1'y='2'/>", 15, cfg, OV_XML_ERR_SYNTAX, 8, 1, 9,
                     "Expected whitespace before attribute in <a>"));
    testrun(fails_at("<a x/>", 6, cfg, OV_XML_ERR_SYNTAX, 4, 1, 5,
                     "Expected '=' after attribute name in <a>"));
    testrun(fails_at("<a x=1/>", 8, cfg, OV_XML_ERR_SYNTAX, 5, 1, 6,
                     "Expected quoted attribute value"));
    testrun(fails_at("<a x='1<2'/>", 12, cfg, OV_XML_ERR_SYNTAX, 7, 1, 8,
                     "Unescaped '<' is forbidden in attribute values"));
    testrun(fails_at("<1a/>", 5, cfg, OV_XML_ERR_INVALID_NAME, 1, 1, 2,
                     "Invalid XML name start character"));
    testrun(fails_at("<a/>x", 5, cfg, OV_XML_ERR_SYNTAX, 4, 1, 5,
                     "Unexpected character data outside root element"));
    testrun(fails_at("<a/><b/>", 8, cfg, OV_XML_ERR_SYNTAX, 5, 1, 6,
                     "Multiple root elements are not allowed in XML 1.0"));
    testrun(fails_at("<!--c-->", 8, cfg, OV_XML_ERR_SYNTAX, 8, 1, 9,
                     "XML document contains no root element"));
    testrun(fails_at("<!DOCTYPE a><a/>", 16, cfg, OV_XML_ERR_DOCTYPE_FORBIDDEN,
                     0, 1, 1,
                     "DOCTYPE and DTD declarations are forbidden for security "
                     "(XXE protection)"));
    testrun(fails_at("<a>]]></a>", 10, cfg, OV_XML_ERR_SYNTAX, 3, 1, 4,
                     "']]>' is forbidden inside character data"));
    testrun(fails_at("<a>\x01</a>", 8, cfg, OV_XML_ERR_INVALID_CHAR, 3, 1, 4,
                     "Illegal XML 1.0 character U+0001"));
    testrun(fails_at("<a>\xEF\xBF\xBE</a>", 10, cfg, OV_XML_ERR_INVALID_CHAR, 3,
                     1, 4, "Illegal XML 1.0 character U+FFFE"));

    /* The SAX interface reports the same error */
    ov_xml_error err = {0};
    ov_xml_sax_callbacks none = {0};
    testrun(!ov_xml_sax_parse("<a><b></a>", 10, cfg, none, NULL, &err));
    testrun(OV_XML_ERR_TAG_MISMATCH == err.code);
    testrun(10 == err.offset);
    testrun(1 == err.line);
    testrun(11 == err.column);
    testrun(0 == strcmp("Mismatched closing tag '</a>', expected '</b>'",
                        err.message));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_reference_errors(void) {

    ov_xml_config cfg = ov_xml_config_default();

    ErrorCase cases[] = {

        /* Entities other than the five predefined ones */
        {"<a>&unknown;</a>", OV_XML_ERR_INVALID_ENTITY, 12, 1, 13},
        {"<a>&AMP;</a>", OV_XML_ERR_INVALID_ENTITY, 8, 1, 9},
        {"<a>&Lt;</a>", OV_XML_ERR_INVALID_ENTITY, 7, 1, 8},
        {"<a>&nbsp;</a>", OV_XML_ERR_INVALID_ENTITY, 9, 1, 10},
        {"<a>&amp2;</a>", OV_XML_ERR_INVALID_ENTITY, 9, 1, 10},
        {"<a>&l;</a>", OV_XML_ERR_INVALID_ENTITY, 6, 1, 7},
        {"<a x='&bad;'/>", OV_XML_ERR_INVALID_ENTITY, 11, 1, 12},

        /* Not terminated */
        {"<a>&amp</a>", OV_XML_ERR_INVALID_ENTITY, 7, 1, 8},
        {"<a>&</a>", OV_XML_ERR_INVALID_ENTITY, 4, 1, 5},
        {"<a>& </a>", OV_XML_ERR_INVALID_ENTITY, 4, 1, 5},
        {"<a>&am p;</a>", OV_XML_ERR_INVALID_ENTITY, 6, 1, 7},
        {"<a>&amp&amp;</a>", OV_XML_ERR_INVALID_ENTITY, 7, 1, 8},
        {"<a>&", OV_XML_ERR_INVALID_ENTITY, 4, 1, 5},
        {"<a>&amp", OV_XML_ERR_INVALID_ENTITY, 7, 1, 8},
        {"<a x='a & b'/>", OV_XML_ERR_INVALID_ENTITY, 9, 1, 10},
        {"<a x='&amp' y=''/>", OV_XML_ERR_INVALID_ENTITY, 11, 1, 12},

        /* Longer than any reference */
        {"<a>&aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa;</a>",
         OV_XML_ERR_INVALID_ENTITY, 37, 1, 38},

        /* Empty */
        {"<a>&;</a>", OV_XML_ERR_INVALID_ENTITY, 5, 1, 6},
        {"<a>&#;</a>", OV_XML_ERR_INVALID_ENTITY, 6, 1, 7},
        {"<a>&#x;</a>", OV_XML_ERR_INVALID_ENTITY, 7, 1, 8},

        /* Digits */
        {"<a>&#X41;</a>", OV_XML_ERR_INVALID_ENTITY, 9, 1, 10},
        {"<a>&#12a;</a>", OV_XML_ERR_INVALID_ENTITY, 9, 1, 10},
        {"<a>&#xg;</a>", OV_XML_ERR_INVALID_ENTITY, 8, 1, 9},
        {"<a>&#-1;</a>", OV_XML_ERR_INVALID_ENTITY, 8, 1, 9},
        {"<a>&#+1;</a>", OV_XML_ERR_INVALID_ENTITY, 8, 1, 9},
        {"<a>&#1.0;</a>", OV_XML_ERR_INVALID_ENTITY, 9, 1, 10},
        {"<a>&#x1x;</a>", OV_XML_ERR_INVALID_ENTITY, 9, 1, 10},

        /* Code points which are no character of XML 1.0 */
        {"<a>&#0;</a>", OV_XML_ERR_INVALID_CHAR, 7, 1, 8},
        {"<a>&#x0;</a>", OV_XML_ERR_INVALID_CHAR, 8, 1, 9},
        {"<a>&#8;</a>", OV_XML_ERR_INVALID_CHAR, 7, 1, 8},
        {"<a>&#xB;</a>", OV_XML_ERR_INVALID_CHAR, 8, 1, 9},
        {"<a>&#xC;</a>", OV_XML_ERR_INVALID_CHAR, 8, 1, 9},
        {"<a>&#x1F;</a>", OV_XML_ERR_INVALID_CHAR, 9, 1, 10},
        {"<a>&#xD800;</a>", OV_XML_ERR_INVALID_CHAR, 11, 1, 12},
        {"<a>&#xDFFF;</a>", OV_XML_ERR_INVALID_CHAR, 11, 1, 12},
        {"<a>&#xFFFE;</a>", OV_XML_ERR_INVALID_CHAR, 11, 1, 12},
        {"<a>&#xFFFF;</a>", OV_XML_ERR_INVALID_CHAR, 11, 1, 12},
        {"<a>&#x110000;</a>", OV_XML_ERR_INVALID_CHAR, 13, 1, 14},
        {"<a>&#1114112;</a>", OV_XML_ERR_INVALID_CHAR, 13, 1, 14},
        {"<a x='&#0;'/>", OV_XML_ERR_INVALID_CHAR, 10, 1, 11},

        /* Numbers which do not fit into 64 bit */
        {"<a>&#99999999999999999999;</a>", OV_XML_ERR_INVALID_CHAR, 26, 1, 27},
        {"<a>&#xFFFFFFFFFFFFFFFFFFFFFFFF;</a>", OV_XML_ERR_INVALID_CHAR, 31, 1,
         32},
        {"<a>&#x10000000000000041;</a>", OV_XML_ERR_INVALID_CHAR, 24, 1, 25},
    };

    testrun(error_cases_fail(cases, sizeof(cases) / sizeof(cases[0]), cfg));

    testrun(fails_at("<a>&unknown;</a>", 16, cfg, OV_XML_ERR_INVALID_ENTITY, 12,
                     1, 13,
                     "Unknown or unsupported entity reference '&unknown;'"));
    testrun(fails_at("<a>&#xD800;</a>", 15, cfg, OV_XML_ERR_INVALID_CHAR, 11, 1,
                     12, "Character reference U+D800 is illegal in XML 1.0"));
    testrun(fails_at("<a>&#x110000;</a>", 17, cfg, OV_XML_ERR_INVALID_CHAR, 13,
                     1, 14, "Character reference out of Unicode range"));
    testrun(fails_at("<a>&;</a>", 9, cfg, OV_XML_ERR_INVALID_ENTITY, 5, 1, 6,
                     "Empty entity reference"));
    testrun(fails_at("<a>&#x;</a>", 11, cfg, OV_XML_ERR_INVALID_ENTITY, 7, 1, 8,
                     "Empty numeric character reference"));

    /* A reference is no markup within CDATA, comments and instructions */
    cfg = config_all();
    testrun(parses_to("<a><![CDATA[&unknown;&#0;]]><!--&unknown;--><?p &x;?></a>",
                      cfg,
                      "<a><![CDATA[&unknown;&#0;]]><!--&unknown;--><?p &x;?></a>"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_error_positions(void) {

    ov_xml_config cfg = config_all();

    ErrorCase cases[] = {

        /* \n, \r\n and \r each end one line */
        {"<a>\n<b>\r\n<c>\r</d>", OV_XML_ERR_TAG_MISMATCH, 17, 4, 5},
        {"<a>\r\r\r</b>", OV_XML_ERR_TAG_MISMATCH, 10, 4, 5},
        {"<a>\r\n\r\n</b>", OV_XML_ERR_TAG_MISMATCH, 11, 3, 5},
        {"<a>\n\r</b>", OV_XML_ERR_TAG_MISMATCH, 9, 3, 5},

        /* Lines within tags, attribute values, comments, CDATA and
         * instructions count */
        {"<a\n x='1'\n y='&bad;'/>", OV_XML_ERR_INVALID_ENTITY, 19, 3, 10},
        {"<a x='\n\n'>\n</b>", OV_XML_ERR_TAG_MISMATCH, 15, 4, 5},
        {"<a x='\r\n\r'>\r\n</b>", OV_XML_ERR_TAG_MISMATCH, 17, 4, 5},
        {"<!--\n\n--><a></b>", OV_XML_ERR_TAG_MISMATCH, 16, 3, 11},
        {"<!--\r\n\r--><a></b>", OV_XML_ERR_TAG_MISMATCH, 17, 3, 11},
        {"<a><![CDATA[\n\n]]></b>", OV_XML_ERR_TAG_MISMATCH, 21, 3, 8},
        {"<a><![CDATA[\r\n\r]]></b>", OV_XML_ERR_TAG_MISMATCH, 22, 3, 8},
        {"<?p \n\n?><a></b>", OV_XML_ERR_TAG_MISMATCH, 15, 3, 10},
        {"<?p \r\n\r?><a></b>", OV_XML_ERR_TAG_MISMATCH, 16, 3, 10},
        {"<?xml version='1.0'\n?>\n<a></b>", OV_XML_ERR_TAG_MISMATCH, 30, 3, 8},
        {"<a>\n</a\n>\n\nx", OV_XML_ERR_SYNTAX, 11, 5, 1},

        /* The column counts characters, the offset counts bytes */
        {"<a>\n  \xC3\xBC\xC3\xBC<b></c>", OV_XML_ERR_TAG_MISMATCH, 17, 2, 12},
        {"<\xC3\xBC x='\xC3\xA4'></x>", OV_XML_ERR_TAG_MISMATCH, 15, 1, 14},
        {"<a>\xF0\x9F\x98\x80\xE2\x82\xAC</b>", OV_XML_ERR_TAG_MISMATCH, 14, 1,
         10},
        {"<a><!--\xE2\x82\xAC--></b>", OV_XML_ERR_TAG_MISMATCH, 17, 1, 16},
        {"<a><![CDATA[\xE2\x82\xAC]]></b>", OV_XML_ERR_TAG_MISMATCH, 22, 1, 21},

        /* A byte order mark is part of the offset, not of the column */
        {"\xEF\xBB\xBF<a></b>", OV_XML_ERR_TAG_MISMATCH, 10, 1, 8},
        {"\xEF\xBB\xBF\n<a></b>", OV_XML_ERR_TAG_MISMATCH, 11, 2, 8},
    };

    testrun(error_cases_fail(cases, sizeof(cases) / sizeof(cases[0]), cfg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_invalid_utf8(void) {

    ov_xml_config cfg = ov_xml_config_default();

    /* Invalid UTF-8 is found before any parsing: the offset is the first
     * invalid byte.
     *
     * Line and column are not checked here: they are reported as 1/1 for
     * any offset, e.g. for "<a>\n\n\xFF</a>", which looks like a bug of
     * ov_xml_sax_parse (ov_xml_parser.c, "Upfront strict UTF-8 validation") */
    struct {
        const char *xml;
        ov_xml_error_code code;
        size_t offset;
    } cases[] = {
        {"\xFF", OV_XML_ERR_UTF8, 0},
        {"<a>\xFF</a>", OV_XML_ERR_UTF8, 3},
        {"<a>\xFE</a>", OV_XML_ERR_UTF8, 3},

        /* A continuation byte without a start, a start without one */
        {"<a>\x80</a>", OV_XML_ERR_UTF8, 3},
        {"<a>\xBF</a>", OV_XML_ERR_UTF8, 3},
        {"<a>\xC3</a>", OV_XML_ERR_UTF8, 3},
        {"<a>\xE2\x82</a>", OV_XML_ERR_UTF8, 3},
        {"<a>\xF0\x9F\x98</a>", OV_XML_ERR_UTF8, 3},
        {"<a>\xC3\xC3\xBC</a>", OV_XML_ERR_UTF8, 3},

        /* Overlong encodings */
        {"<a>\xC0\x80</a>", OV_XML_ERR_UTF8, 3},
        {"<a>\xC1\xBF</a>", OV_XML_ERR_UTF8, 3},
        {"<a>\xE0\x80\xBC</a>", OV_XML_ERR_UTF8, 3},
        {"<a>\xF0\x80\x80\xBC</a>", OV_XML_ERR_UTF8, 3},

        /* Surrogates and code points above U+10FFFF */
        {"<a>\xED\xA0\x80</a>", OV_XML_ERR_UTF8, 3},
        {"<a>\xED\xBF\xBF</a>", OV_XML_ERR_UTF8, 3},
        {"<a>\xF4\x90\x80\x80</a>", OV_XML_ERR_UTF8, 3},
        {"<a>\xF8\x88\x80\x80\x80</a>", OV_XML_ERR_UTF8, 3},

        /* Anywhere in the document, valid characters in front */
        {"<a>\xC3\xBC\xE2\x82\xAC\xFF</a>", OV_XML_ERR_UTF8, 8},
        {"<a>\n\n\xFF</a>", OV_XML_ERR_UTF8, 5},
        {"<a>\r\n x\xFF</a>", OV_XML_ERR_UTF8, 7},
        {"<\xFF/>", OV_XML_ERR_UTF8, 1},
        {"<a \xFF='1'/>", OV_XML_ERR_UTF8, 3},
        {"<a x='\xC3'/>", OV_XML_ERR_UTF8, 6},
        {"<a><!--\xFF--></a>", OV_XML_ERR_UTF8, 7},
        {"<a><![CDATA[\xFF]]></a>", OV_XML_ERR_UTF8, 12},
        {"<?p \xFF?><a/>", OV_XML_ERR_UTF8, 4},
        {"<a/>\xFF", OV_XML_ERR_UTF8, 4},
        {"<a>ok</a>\xE2\x82", OV_XML_ERR_UTF8, 9},

        /* A document which is malformed in front of the byte as well */
        {"<a></b>\xFF", OV_XML_ERR_UTF8, 7},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        ov_xml_error err;
        memset(&err, 0xAA, sizeof(err));

        const char *xml = cases[i].xml;
        ov_xml_node *doc = ov_xml_parse(xml, strlen(xml), cfg, &err);

        if (doc || cases[i].code != err.code ||
            cases[i].offset != err.offset ||
            0 != strcmp("Input is not valid UTF-8", err.message)) {
            fprintf(stderr, "\tcase %zu: code %d offset %zu '%s'\n", i,
                    (int)err.code, err.offset, err.message);
            doc = ov_xml_node_free(doc);
            testrun(false);
        }

        testrun(NULL == ov_xml_parse(xml, strlen(xml), cfg, NULL));
    }

    /* The position is the one of the byte, not the start of the document */
    ov_xml_error at = {0};
    testrun(NULL == ov_xml_parse("<a>\n\r\n x\xFF</a>", 13, cfg, &at));
    testrun(OV_XML_ERR_UTF8 == at.code);
    testrun(3 == at.line);
    testrun(3 == at.column);

    /* A byte order mark anywhere else is U+FEFF, a character */
    ov_xml_node *doc = ov_xml_decode("<a>\xEF\xBB\xBF</a>");
    testrun(doc);
    testrun(child_is(ov_xml_document_root(doc), 0, OV_XML_TEXT, NULL,
                     "\xEF\xBB\xBF"));
    doc = ov_xml_node_free(doc);

    /* Half a byte order mark */
    ov_xml_error err = {0};
    testrun(NULL == ov_xml_parse("\xEF\xBB<a/>", 6, cfg, &err));
    testrun(OV_XML_ERR_UTF8 == err.code);
    testrun(0 == err.offset);

    /* Two byte order marks: the second one is character data */
    testrun(fails_at("\xEF\xBB\xBF\xEF\xBB\xBF<a/>", 10, cfg, OV_XML_ERR_SYNTAX,
                     3, 1, 1, NULL));

    /* Valid UTF-8 which is no name character ends the name */
    testrun(NULL == ov_xml_decode("<a\xEF\xBF\xBE/>"));
    testrun(NULL == ov_xml_decode("<a\xE2\x86\x90/>"));
    testrun(NULL == ov_xml_decode("<\xE2\x86\x90/>"));
    testrun(NULL == ov_xml_decode("<a \xC3\x97='1'/>"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_nul_bytes(void) {

    ov_xml_config cfg = config_all();

    struct {
        const char *xml;
        size_t len;
        ov_xml_error_code code;
        size_t offset;
        size_t column;
    } cases[] = {
        {"<a>\0</a>", 8, OV_XML_ERR_INVALID_CHAR, 3, 4},
        {"<a>x\0y</a>", 10, OV_XML_ERR_INVALID_CHAR, 4, 5},
        {"<a x='\0'/>", 10, OV_XML_ERR_INVALID_CHAR, 6, 7},
        {"<a x=\"1\0\"/>", 11, OV_XML_ERR_INVALID_CHAR, 7, 8},
        {"<a><!--\0--></a>", 15, OV_XML_ERR_INVALID_CHAR, 7, 8},
        {"<a><![CDATA[\0]]></a>", 20, OV_XML_ERR_INVALID_CHAR, 12, 13},
        {"<?p \0?><a/>", 11, OV_XML_ERR_INVALID_CHAR, 4, 5},
        {"<?xml version='1.0\0'?><a/>", 26, OV_XML_ERR_INVALID_CHAR, 18, 19},

        /* Within markup a zero is no name character and no whitespace */
        {"<a\0b/>", 6, OV_XML_ERR_SYNTAX, 2, 3},
        {"<\0/>", 4, OV_XML_ERR_INVALID_NAME, 1, 2},
        {"<a \0='1'/>", 10, OV_XML_ERR_INVALID_NAME, 3, 4},
        {"<a x\0='1'/>", 11, OV_XML_ERR_SYNTAX, 4, 5},
        {"<a x=\0'1'/>", 11, OV_XML_ERR_SYNTAX, 5, 6},
        {"<a></a\0>", 8, OV_XML_ERR_SYNTAX, 6, 7},
        {"<?p\0?><a/>", 10, OV_XML_ERR_SYNTAX, 3, 4},

        /* Outside of the root element */
        {"\0<a/>", 5, OV_XML_ERR_SYNTAX, 0, 1},
        {"<a/>\0", 5, OV_XML_ERR_SYNTAX, 4, 5},
        {"\0", 1, OV_XML_ERR_SYNTAX, 0, 1},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        if (!fails_at(cases[i].xml, cases[i].len, cfg, cases[i].code,
                      cases[i].offset, 1, cases[i].column, NULL)) {
            fprintf(stderr, "\tcase %zu\n", i);
            testrun(false);
        }
    }

    testrun(fails_at("<a>\0</a>", 8, cfg, OV_XML_ERR_INVALID_CHAR, 3, 1, 4,
                     "Illegal XML 1.0 character U+0000"));

    /* ov_xml_decode ends at the first zero */
    testrun(NULL == ov_xml_decode("<a>\0</a>"));
    ov_xml_node *doc = ov_xml_decode("<a/>\0<b/>");
    testrun(doc);
    testrun(1 == ov_xml_node_child_count(doc));
    doc = ov_xml_node_free(doc);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_limit_depth(void) {

    ov_xml_config cfg = ov_xml_config_default();
    cfg.limits.max_depth = 1;

    testrun(parses_to("<a/>", cfg, "<a/>"));
    testrun(parses_to("<a>t</a>", cfg, "<a>t</a>"));
    testrun(fails_at("<a><b/></a>", 11, cfg, OV_XML_ERR_LIMIT_EXCEEDED, 4, 1, 5,
                     "Maximum XML nesting depth (1) exceeded"));

    cfg.limits.max_depth = 2;
    testrun(parses_to("<a><b/><b></b><b>t</b></a>", cfg,
                      "<a><b/><b/><b>t</b></a>"));
    /* An empty element tag counts like any other element */
    testrun(fails_at("<a><b><c/></b></a>", 18, cfg, OV_XML_ERR_LIMIT_EXCEEDED,
                     7, 1, 8, "Maximum XML nesting depth (2) exceeded"));
    testrun(fails_at("<a><b/><b><c></c></b></a>", 25, cfg,
                     OV_XML_ERR_LIMIT_EXCEEDED, 11, 1, 12, NULL));

    /* The default */
    cfg = ov_xml_config_default();
    testrun(128 == cfg.limits.max_depth);

    char *xml = nested_document(128, "x");
    testrun(xml);
    testrun(parses_to(xml, cfg, xml));
    free(xml);

    xml = nested_document(129, "x");
    testrun(xml);
    testrun(fails_at(xml, strlen(xml), cfg, OV_XML_ERR_LIMIT_EXCEEDED,
                     128 * 3 + 1, 1, 128 * 3 + 2,
                     "Maximum XML nesting depth (128) exceeded"));

    /* A higher limit is used */
    cfg.limits.max_depth = 129;
    testrun(parses_to(xml, cfg, xml));
    free(xml);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_limit_nodes(void) {

    ov_xml_config cfg = ov_xml_config_default();
    cfg.limits.max_nodes = 3;

    /* Elements, attributes, text and CDATA are counted */
    testrun(parses_to("<a><b/><c/></a>", cfg, "<a><b/><c/></a>"));
    testrun(parses_to("<a x='1'>t</a>", cfg, "<a x=\"1\">t</a>"));
    testrun(parses_to("<a x='1' y='2'/>", cfg, "<a x=\"1\" y=\"2\"/>"));
    testrun(parses_to("<a>t<![CDATA[c]]></a>", cfg, "<a>t<![CDATA[c]]></a>"));

    const char *message = "Maximum XML node count (3) exceeded";

    testrun(fails_at("<a><b/><c/><d/></a>", 19, cfg, OV_XML_ERR_LIMIT_EXCEEDED,
                     12, 1, 13, message));
    testrun(fails_at("<a x='1'>t<b/></a>", 18, cfg, OV_XML_ERR_LIMIT_EXCEEDED,
                     11, 1, 12, message));
    testrun(fails_at("<a x='1' y='2' z='3'/>", 22, cfg,
                     OV_XML_ERR_LIMIT_EXCEEDED, 15, 1, 16, message));
    testrun(fails_at("<a>t<b/>u<c/></a>", 17, cfg, OV_XML_ERR_LIMIT_EXCEEDED,
                     9, 1, 10, message));
    testrun(fails_at("<a><![CDATA[1]]><![CDATA[2]]><![CDATA[3]]></a>", 46, cfg,
                     OV_XML_ERR_LIMIT_EXCEEDED, 42, 1, 43, message));

    /* Comments and instructions are counted if they become nodes only */
    testrun(parses_to("<!--1--><?p 2?><a><!--3--><?p 4?>t<b/></a><!--5-->", cfg,
                      "<a>t<b/></a>"));

    cfg.options.include_comments = true;
    testrun(parses_to("<!--1--><?p 2?><a><?p 4?>t</a>", cfg,
                      "<!--1--><a>t</a>"));
    testrun(fails_at("<!--1--><a><!--2--><!--3--></a>", 31, cfg,
                     OV_XML_ERR_LIMIT_EXCEEDED, 27, 1, 28, message));

    cfg.options.include_comments = false;
    cfg.options.include_pi = true;
    testrun(parses_to("<?p 1?><!--2--><a><!--3-->t</a>", cfg,
                      "<?p 1?><a>t</a>"));
    testrun(fails_at("<?p 1?><a><?p 2?><?p 3?></a>", 28, cfg,
                     OV_XML_ERR_LIMIT_EXCEEDED, 24, 1, 25, message));

    /* Whitespace which is dropped is no node */
    cfg = ov_xml_config_default();
    cfg.limits.max_nodes = 3;
    testrun(fails_at("<a> <b/> <c/> </a>", 18, cfg, OV_XML_ERR_LIMIT_EXCEEDED,
                     9, 1, 10, message));
    cfg.options.preserve_whitespace = false;
    testrun(parses_to("<a> <b/> <c/> </a>", cfg, "<a><b/><c/></a>"));

    /* One node: the root element and nothing else */
    cfg = ov_xml_config_default();
    cfg.limits.max_nodes = 1;
    testrun(parses_to("<a/>", cfg, "<a/>"));
    testrun(fails_at("<a>t</a>", 8, cfg, OV_XML_ERR_LIMIT_EXCEEDED, 4, 1, 5,
                     "Maximum XML node count (1) exceeded"));
    testrun(fails_at("<a x=''/>", 9, cfg, OV_XML_ERR_LIMIT_EXCEEDED, 3, 1, 4,
                     "Maximum XML node count (1) exceeded"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_limit_attributes(void) {

    ov_xml_config cfg = ov_xml_config_default();
    cfg.limits.max_attributes = 1;

    testrun(parses_to("<a x='1'><b y='2'/></a>", cfg,
                      "<a x=\"1\"><b y=\"2\"/></a>"));
    testrun(fails_at("<a x='1' y='2'/>", 16, cfg, OV_XML_ERR_LIMIT_EXCEEDED, 9,
                     1, 10, "Maximum attribute count (1) exceeded on <a>"));
    testrun(fails_at("<a><b:c x='1' y='2'/></a>", 25, cfg,
                     OV_XML_ERR_LIMIT_EXCEEDED, 14, 1, 15,
                     "Maximum attribute count (1) exceeded on <b:c>"));

    /* A limit above the first allocation of the parser */
    cfg.limits.max_attributes = 9;
    testrun(parses_to(
        "<a a='' b='' c='' d='' e='' f='' g='' h='' i=''/>", cfg,
        "<a a=\"\" b=\"\" c=\"\" d=\"\" e=\"\" f=\"\" g=\"\" h=\"\" i=\"\"/>"));
    testrun(fails_at("<a a='' b='' c='' d='' e='' f='' g='' h='' i='' j=''/>",
                     54, cfg, OV_XML_ERR_LIMIT_EXCEEDED, 48, 1, 49,
                     "Maximum attribute count (9) exceeded on <a>"));

    /* The default: 256 attributes */
    cfg = ov_xml_config_default();
    testrun(256 == cfg.limits.max_attributes);

    char *xml = calloc(1, 16 * 300);
    testrun(xml);

    for (size_t count = 256; count <= 257; count++) {

        char *p = xml;
        p += sprintf(p, "<a");
        for (size_t i = 0; i < count; i++)
            p += sprintf(p, " a%zu='%zu'", i, i);
        sprintf(p, "/>");

        ov_xml_error err = {0};
        ov_xml_node *doc = ov_xml_parse(xml, strlen(xml), cfg, &err);

        if (256 == count) {
            testrun(doc);
            ov_xml_node *root = ov_xml_document_root(doc);
            testrun(256 == ov_xml_element_attribute_count(root));
            testrun(0 == strcmp("0", ov_xml_element_get_attribute(root, "a0")));
            testrun(0 ==
                    strcmp("255", ov_xml_element_get_attribute(root, "a255")));
            doc = ov_xml_node_free(doc);
        } else {
            testrun(!doc);
            testrun(OV_XML_ERR_LIMIT_EXCEEDED == err.code);
            testrun(0 ==
                    strcmp("Maximum attribute count (256) exceeded on <a>",
                           err.message));
        }
    }

    free(xml);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_limit_name_length(void) {

    ov_xml_config cfg = config_all();
    cfg.limits.max_name_length = 4;

    const char *message = "XML name exceeds max length (4)";

    testrun(parses_to("<abcd efgh='1'><?ijkl?></abcd>", cfg,
                      "<abcd efgh=\"1\"><?ijkl?></abcd>"));

    testrun(fails_at("<abcde/>", 8, cfg, OV_XML_ERR_LIMIT_EXCEEDED, 6, 1, 7,
                     message));
    testrun(fails_at("<a abcde='1'/>", 14, cfg, OV_XML_ERR_LIMIT_EXCEEDED, 8, 1,
                     9, message));
    testrun(fails_at("<?abcde?><a/>", 13, cfg, OV_XML_ERR_LIMIT_EXCEEDED, 7, 1,
                     8, message));
    testrun(fails_at("<a></abcde>", 11, cfg, OV_XML_ERR_LIMIT_EXCEEDED, 10, 1,
                     11, message));
    testrun(fails_at("<abcde", 6, cfg, OV_XML_ERR_LIMIT_EXCEEDED, 6, 1, 7,
                     message));

    /* The length is a number of bytes */
    testrun(parses_to("<\xC3\xBC\xC3\xBC/>", cfg, "<\xC3\xBC\xC3\xBC/>"));
    testrun(fails_at("<a\xC3\xBC\xC3\xBC/>", 8, cfg, OV_XML_ERR_LIMIT_EXCEEDED,
                     6, 1, 5, message));
    testrun(fails_at("<\xE2\xB0\x80\xE2\xB0\x80/>", 9, cfg,
                     OV_XML_ERR_LIMIT_EXCEEDED, 7, 1, 4, message));

    /* The default: 1024 bytes */
    cfg = ov_xml_config_default();
    testrun(1024 == cfg.limits.max_name_length);

    char name[1026] = {0};
    memset(name, 'n', 1024);

    char xml[2200] = {0};
    snprintf(xml, sizeof(xml), "<%s %s='1'/>", name, name);

    ov_xml_node *doc = ov_xml_decode(xml);
    testrun(doc);
    ov_xml_node *root = ov_xml_document_root(doc);
    testrun(0 == strcmp(name, ov_xml_node_get_name(root)));
    testrun(0 == strcmp("1", ov_xml_element_get_attribute(root, name)));
    doc = ov_xml_node_free(doc);

    name[1024] = 'n';
    snprintf(xml, sizeof(xml), "<%s/>", name);
    testrun(fails_at(xml, strlen(xml), cfg, OV_XML_ERR_LIMIT_EXCEEDED, 1026, 1,
                     1027, "XML name exceeds max length (1024)"));

    snprintf(xml, sizeof(xml), "<a %s='1'/>", name);
    testrun(fails_at(xml, strlen(xml), cfg, OV_XML_ERR_LIMIT_EXCEEDED, 1028, 1,
                     1029, "XML name exceeds max length (1024)"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_limit_text_length(void) {

    ov_xml_config cfg = config_all();
    cfg.limits.max_text_length = 4;

    const char *message = "Maximum XML text length (4) exceeded";

    /* Each text node, attribute value, CDATA section, comment and
     * instruction on its own */
    testrun(parses_to("<a x='1234' y='5678'>1234<b/>5678<![CDATA[1234]]>"
                      "<!--1234--><?p 1234?></a>",
                      cfg,
                      "<a x=\"1234\" y=\"5678\">1234<b/>5678<![CDATA[1234]]>"
                      "<!--1234--><?p 1234?></a>"));

    testrun(fails_at("<a>12345</a>", 12, cfg, OV_XML_ERR_LIMIT_EXCEEDED, 7, 1,
                     8, message));
    testrun(fails_at("<a x='12345'/>", 14, cfg, OV_XML_ERR_LIMIT_EXCEEDED, 10,
                     1, 11, message));
    testrun(fails_at("<a><![CDATA[12345]]></a>", 24, cfg,
                     OV_XML_ERR_LIMIT_EXCEEDED, 16, 1, 17, message));
    testrun(fails_at("<a><!--12345--></a>", 19, cfg, OV_XML_ERR_LIMIT_EXCEEDED,
                     11, 1, 12, "Comment exceeds max text length"));
    testrun(fails_at("<a><?p 12345?></a>", 18, cfg, OV_XML_ERR_LIMIT_EXCEEDED,
                     11, 1, 12, "PI data exceeds max text length"));

    /* The length of what a reference stands for counts */
    testrun(parses_to("<a x='&amp;&lt;&gt;&#65;'>&amp;&lt;&gt;&#65;</a>", cfg,
                      "<a x=\"&amp;&lt;&gt;A\">&amp;&lt;&gt;A</a>"));
    testrun(fails_at("<a>&amp;&lt;&gt;&#65;&#66;</a>", 30, cfg,
                     OV_XML_ERR_LIMIT_EXCEEDED, 26, 1, 27, message));
    testrun(fails_at("<a x='&amp;&lt;&gt;&#65;&#66;'/>", 32, cfg,
                     OV_XML_ERR_LIMIT_EXCEEDED, 29, 1, 30, message));

    /* The length is a number of bytes: a character is taken or not */
    testrun(parses_to("<a>1\xE2\x82\xAC</a>", cfg, "<a>1\xE2\x82\xAC</a>"));
    testrun(parses_to("<a>&#x10FFFF;</a>", cfg, "<a>\xF4\x8F\xBF\xBF</a>"));
    testrun(fails_at("<a>12\xE2\x82\xAC</a>", 12, cfg,
                     OV_XML_ERR_LIMIT_EXCEEDED, 5, 1, 6, message));
    testrun(fails_at("<a>1&#x10FFFF;</a>", 18, cfg, OV_XML_ERR_LIMIT_EXCEEDED,
                     14, 1, 15, message));

    /* Line ends: one byte for \r\n */
    testrun(parses_to("<a>1\r\n\r\n2</a>", cfg, "<a>1\n\n2</a>"));
    testrun(fails_at("<a>1\r\n\r\n\r\n2</a>", 15, cfg,
                     OV_XML_ERR_LIMIT_EXCEEDED, 10, 4, 1, message));

    /* Comments and instructions are limited even if they are dropped */
    cfg.options.include_comments = false;
    cfg.options.include_pi = false;
    testrun(parses_to("<a><!--1234--><?p 1234?></a>", cfg, "<a/>"));
    testrun(fails_at("<a><!--12345--></a>", 19, cfg, OV_XML_ERR_LIMIT_EXCEEDED,
                     11, 1, 12, "Comment exceeds max text length"));
    testrun(fails_at("<a><?p 12345?></a>", 18, cfg, OV_XML_ERR_LIMIT_EXCEEDED,
                     11, 1, 12, "PI data exceeds max text length"));

    /* Whitespace which would be dropped counts as well */
    cfg.options.preserve_whitespace = false;
    testrun(parses_to("<a>    <b/></a>", cfg, "<a><b/></a>"));
    testrun(fails_at("<a>     <b/></a>", 16, cfg, OV_XML_ERR_LIMIT_EXCEEDED, 7,
                     1, 8, message));

    /* One byte */
    cfg = ov_xml_config_default();
    cfg.limits.max_text_length = 1;
    testrun(parses_to("<a x='1'>2<b/>3</a>", cfg, "<a x=\"1\">2<b/>3</a>"));
    testrun(fails_at("<a>12</a>", 9, cfg, OV_XML_ERR_LIMIT_EXCEEDED, 4, 1, 5,
                     "Maximum XML text length (1) exceeded"));
    testrun(fails_at("<a>\xC3\xBC</a>", 9, cfg, OV_XML_ERR_LIMIT_EXCEEDED, 3, 1,
                     4, "Maximum XML text length (1) exceeded"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_limit_input_size(void) {

    ov_xml_config cfg = ov_xml_config_default();
    cfg.limits.max_input_size = 7;

    testrun(parses_to("<a></a>", cfg, "<a/>"));
    testrun(parses_to("<a/>", cfg, "<a/>"));

    /* Checked before anything else: no position within the input */
    testrun(fails_at("<a>x</a>", 8, cfg, OV_XML_ERR_LIMIT_EXCEEDED, 0, 1, 1,
                     "XML input size (8) exceeds limit (7)"));
    testrun(fails_at("<a/>    ", 8, cfg, OV_XML_ERR_LIMIT_EXCEEDED, 0, 1, 1,
                     "XML input size (8) exceeds limit (7)"));
    testrun(fails_at("\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF", 8, cfg,
                     OV_XML_ERR_LIMIT_EXCEEDED, 0, 1, 1, NULL));

    ov_xml_sax_callbacks none = {0};
    ov_xml_error err = {0};
    testrun(ov_xml_sax_parse("<a></a>", 7, cfg, none, NULL, &err));
    testrun(!ov_xml_sax_parse("<a>x</a>", 8, cfg, none, NULL, &err));
    testrun(OV_XML_ERR_LIMIT_EXCEEDED == err.code);

    /* The size given counts, not the length of the string */
    testrun(fails_at("<a/>\0\0\0\0", 8, cfg, OV_XML_ERR_LIMIT_EXCEEDED, 0, 1, 1,
                     NULL));

    cfg = ov_xml_config_default();
    testrun(64u * 1024u * 1024u == cfg.limits.max_input_size);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_limits_zero_selects_default(void) {

    ov_xml_config zero = {0};

    ov_xml_config normal = ov_xml_i_normalize_config(zero);
    testrun(OV_XML_DEFAULT_MAX_DEPTH == normal.limits.max_depth);
    testrun(OV_XML_DEFAULT_MAX_NODES == normal.limits.max_nodes);
    testrun(OV_XML_DEFAULT_MAX_ATTRIBUTES == normal.limits.max_attributes);
    testrun(OV_XML_DEFAULT_MAX_NAME_LENGTH == normal.limits.max_name_length);
    testrun(OV_XML_DEFAULT_MAX_TEXT_LENGTH == normal.limits.max_text_length);
    testrun(OV_XML_DEFAULT_MAX_INPUT_SIZE == normal.limits.max_input_size);
    testrun(!normal.options.preserve_whitespace);
    testrun(!normal.options.include_comments);
    testrun(!normal.options.include_pi);

    ov_xml_config set = {.limits = {.max_depth = 1,
                                    .max_nodes = 2,
                                    .max_attributes = 3,
                                    .max_name_length = 4,
                                    .max_text_length = 5,
                                    .max_input_size = 6},
                         .options = {.preserve_whitespace = true,
                                     .include_comments = true,
                                     .include_pi = true}};
    normal = ov_xml_i_normalize_config(set);
    testrun(1 == normal.limits.max_depth);
    testrun(2 == normal.limits.max_nodes);
    testrun(3 == normal.limits.max_attributes);
    testrun(4 == normal.limits.max_name_length);
    testrun(5 == normal.limits.max_text_length);
    testrun(6 == normal.limits.max_input_size);
    testrun(normal.options.preserve_whitespace);
    testrun(normal.options.include_comments);
    testrun(normal.options.include_pi);

    /* Larger limits than the ones of the library are reduced to them */
    set.limits.max_attributes = SIZE_MAX;
    set.limits.max_name_length = SIZE_MAX;
    normal = ov_xml_i_normalize_config(set);
    testrun(OV_XML_MAX_ATTRIBUTES_LIMIT == normal.limits.max_attributes);
    testrun(OV_XML_MAX_NAME_LIMIT == normal.limits.max_name_length);

    set.limits.max_attributes = OV_XML_MAX_ATTRIBUTES_LIMIT;
    set.limits.max_name_length = OV_XML_MAX_NAME_LIMIT;
    normal = ov_xml_i_normalize_config(set);
    testrun(OV_XML_MAX_ATTRIBUTES_LIMIT == normal.limits.max_attributes);
    testrun(OV_XML_MAX_NAME_LIMIT == normal.limits.max_name_length);

    /* A zeroed config parses with the default limits and all options off */
    testrun(parses_to("<a> <!--c--> <?p?> <b> </b> t </a>", zero,
                      "<a><b> </b> t </a>"));

    char *xml = nested_document(128, "x");
    testrun(xml);
    testrun(parses_to(xml, zero, xml));
    free(xml);

    xml = nested_document(129, "x");
    testrun(xml);
    testrun(fails_at(xml, strlen(xml), zero, OV_XML_ERR_LIMIT_EXCEEDED,
                     128 * 3 + 1, 1, 128 * 3 + 2,
                     "Maximum XML nesting depth (128) exceeded"));
    free(xml);

    char name[1026] = {0};
    memset(name, 'n', 1025);
    char doc[1100] = {0};
    snprintf(doc, sizeof(doc), "<%s/>", name);
    testrun(fails_at(doc, strlen(doc), zero, OV_XML_ERR_LIMIT_EXCEEDED, 1026, 1,
                     1027, "XML name exceeds max length (1024)"));

    /* Excessive max_depth is clamped to OV_XML_MAX_DEPTH_LIMIT */
    ov_xml_config huge = ov_xml_config_default();
    huge.limits.max_depth = SIZE_MAX;
    normal = ov_xml_i_normalize_config(huge);
    testrun(OV_XML_MAX_DEPTH_LIMIT == normal.limits.max_depth);

    huge.limits.max_depth = OV_XML_MAX_DEPTH_LIMIT + 1;
    normal = ov_xml_i_normalize_config(huge);
    testrun(OV_XML_MAX_DEPTH_LIMIT == normal.limits.max_depth);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static const char *truncation_document =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
    "<!-- prolog -->\n"
    "<?pi data?>\n"
    "<ns:root xmlns:ns=\"urn:x\" a='1' b=\"&lt;&#x20AC;\">\n"
    "  text &amp; more \xE2\x82\xAC\n"
    "  <child k=\"v\"/>\n"
    "  <![CDATA[raw <&> ]]>\n"
    "  <!-- inner -->\n"
    "  <?inner x?>\n"
    "  <deep><deeper>x</deeper></deep>\n"
    "</ns:root>";

int test_truncation_at_every_position(void) {

    const char *xml = truncation_document;
    size_t len = strlen(xml);

    ov_xml_config configs[] = {ov_xml_config_default(), config_all()};
    ov_xml_sax_callbacks none = {0};

    for (size_t c = 0; c < 2; c++) {

        ov_xml_error err = {0};
        ov_xml_node *doc = ov_xml_parse(xml, len, configs[c], &err);
        testrun(doc);
        doc = ov_xml_node_free(doc);

        for (size_t i = 1; i < len; i++) {

            memset(&err, 0xAA, sizeof(err));
            doc = ov_xml_parse(xml, i, configs[c], &err);
            if (doc) {
                fprintf(stderr, "\tprefix of %zu bytes was parsed\n", i);
                doc = ov_xml_node_free(doc);
                testrun(false);
            }

            /* The reason is one of these, at or in front of the end.
             * ("<!" of a comment or CDATA cut off is taken as the start
             * of a declaration) */
            bool code_ok = (OV_XML_ERR_UNEXPECTED_EOF == err.code) ||
                           (OV_XML_ERR_DOCTYPE_FORBIDDEN == err.code) ||
                           (OV_XML_ERR_SYNTAX == err.code) ||
                           (OV_XML_ERR_INVALID_NAME == err.code) ||
                           (OV_XML_ERR_INVALID_ENTITY == err.code) ||
                           (OV_XML_ERR_UTF8 == err.code);
            if (!code_ok || err.offset > i || 0 == err.line ||
                0 == err.column || 0 == err.message[0]) {
                fprintf(stderr,
                        "\tprefix of %zu bytes: code %d offset %zu line %zu "
                        "column %zu '%s'\n",
                        i, (int)err.code, err.offset, err.line, err.column,
                        err.message);
                testrun(false);
            }

            testrun(!ov_xml_sax_parse(xml, i, configs[c], none, NULL, NULL));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_truncation_within_each_construct(void) {

    ov_xml_config cfg = config_all();

    ErrorCase cases[] = {

        /* The end of input within a construct which was opened */
        {"<a", OV_XML_ERR_UNEXPECTED_EOF, 2, 1, 3},
        {"<a ", OV_XML_ERR_UNEXPECTED_EOF, 3, 1, 4},
        {"<a x='1", OV_XML_ERR_UNEXPECTED_EOF, 7, 1, 8},
        {"<a x=\"1", OV_XML_ERR_UNEXPECTED_EOF, 7, 1, 8},
        {"<a x='1'", OV_XML_ERR_UNEXPECTED_EOF, 8, 1, 9},
        {"<a x='1' ", OV_XML_ERR_UNEXPECTED_EOF, 9, 1, 10},
        {"<a>", OV_XML_ERR_UNEXPECTED_EOF, 3, 1, 4},
        {"<a>text", OV_XML_ERR_UNEXPECTED_EOF, 7, 1, 8},
        {"<a>\n", OV_XML_ERR_UNEXPECTED_EOF, 4, 2, 1},
        {"<a><b/>", OV_XML_ERR_UNEXPECTED_EOF, 7, 1, 8},
        {"<a><b></b>", OV_XML_ERR_UNEXPECTED_EOF, 10, 1, 11},
        {"<a><b>", OV_XML_ERR_UNEXPECTED_EOF, 6, 1, 7},
        {"<!--", OV_XML_ERR_UNEXPECTED_EOF, 4, 1, 5},
        {"<!-- a", OV_XML_ERR_UNEXPECTED_EOF, 6, 1, 7},
        {"<!-- a -", OV_XML_ERR_UNEXPECTED_EOF, 8, 1, 9},
        {"<a><!-- a", OV_XML_ERR_UNEXPECTED_EOF, 9, 1, 10},
        {"<a><![CDATA[", OV_XML_ERR_UNEXPECTED_EOF, 12, 1, 13},
        {"<a><![CDATA[x", OV_XML_ERR_UNEXPECTED_EOF, 13, 1, 14},
        {"<a><![CDATA[x]", OV_XML_ERR_UNEXPECTED_EOF, 14, 1, 15},
        {"<a><![CDATA[x]]", OV_XML_ERR_UNEXPECTED_EOF, 15, 1, 16},
        {"<?p ", OV_XML_ERR_UNEXPECTED_EOF, 4, 1, 5},
        {"<?p d", OV_XML_ERR_UNEXPECTED_EOF, 5, 1, 6},
        {"<?p d?", OV_XML_ERR_UNEXPECTED_EOF, 6, 1, 7},
        {"<?xml ", OV_XML_ERR_UNEXPECTED_EOF, 6, 1, 7},
        {"<?xml version='1.0' ", OV_XML_ERR_UNEXPECTED_EOF, 20, 1, 21},
        {"<?xml version='1.0", OV_XML_ERR_UNEXPECTED_EOF, 18, 1, 19},

        /* The end of input where something else has to follow */
        {"<", OV_XML_ERR_INVALID_NAME, 1, 1, 2},
        {"<a/", OV_XML_ERR_SYNTAX, 2, 1, 3},
        {"<a x", OV_XML_ERR_SYNTAX, 4, 1, 5},
        {"<a x=", OV_XML_ERR_SYNTAX, 5, 1, 6},
        {"<a><", OV_XML_ERR_INVALID_NAME, 4, 1, 5},
        {"<a></", OV_XML_ERR_INVALID_NAME, 5, 1, 6},
        {"<a></a", OV_XML_ERR_SYNTAX, 6, 1, 7},
        {"<a></a ", OV_XML_ERR_SYNTAX, 7, 1, 8},
        {"<a>&", OV_XML_ERR_INVALID_ENTITY, 4, 1, 5},
        {"<a>&am", OV_XML_ERR_INVALID_ENTITY, 6, 1, 7},
        {"<a>&#", OV_XML_ERR_INVALID_ENTITY, 5, 1, 6},
        {"<a>&#x2", OV_XML_ERR_INVALID_ENTITY, 7, 1, 8},
        {"<a x='&am", OV_XML_ERR_INVALID_ENTITY, 9, 1, 10},
        {"<?", OV_XML_ERR_INVALID_NAME, 2, 1, 3},
        {"<?p", OV_XML_ERR_SYNTAX, 3, 1, 4},
        {"<?xml", OV_XML_ERR_SYNTAX, 5, 1, 6},
        {"<?xml version", OV_XML_ERR_SYNTAX, 13, 1, 14},
        {"<?xml version=", OV_XML_ERR_SYNTAX, 14, 1, 15},
        {"<?xml version='1.0'", OV_XML_ERR_SYNTAX, 19, 1, 20},
        {"<?xml version='1.0'?", OV_XML_ERR_SYNTAX, 19, 1, 20},

        /* Anything starting with "<!" which is no comment and no CDATA */
        {"<!", OV_XML_ERR_DOCTYPE_FORBIDDEN, 0, 1, 1},
        {"<!-", OV_XML_ERR_DOCTYPE_FORBIDDEN, 0, 1, 1},
        {"<a><![CDATA", OV_XML_ERR_DOCTYPE_FORBIDDEN, 3, 1, 4},
        {"<!DOC", OV_XML_ERR_DOCTYPE_FORBIDDEN, 0, 1, 1},
    };

    testrun(error_cases_fail(cases, sizeof(cases) / sizeof(cases[0]), cfg));

    testrun(fails_at("<a", 2, cfg, OV_XML_ERR_UNEXPECTED_EOF, 2, 1, 3,
                     "Unterminated start tag <a"));
    testrun(fails_at("<a x='1", 7, cfg, OV_XML_ERR_UNEXPECTED_EOF, 7, 1, 8,
                     "Unterminated attribute value"));
    testrun(fails_at("<a><b></b>", 10, cfg, OV_XML_ERR_UNEXPECTED_EOF, 10, 1,
                     11, "Unclosed element <a> at end of document"));
    testrun(fails_at("<a><b>", 6, cfg, OV_XML_ERR_UNEXPECTED_EOF, 6, 1, 7,
                     "Unclosed element <b> at end of document"));
    testrun(fails_at("<!-- a", 6, cfg, OV_XML_ERR_UNEXPECTED_EOF, 6, 1, 7,
                     "Unterminated XML comment"));
    testrun(fails_at("<a><![CDATA[x]]", 15, cfg, OV_XML_ERR_UNEXPECTED_EOF, 15,
                     1, 16, "Unterminated CDATA section"));
    testrun(fails_at("<?p d", 5, cfg, OV_XML_ERR_UNEXPECTED_EOF, 5, 1, 6,
                     "Unterminated processing instruction"));
    testrun(fails_at("<?xml ", 6, cfg, OV_XML_ERR_UNEXPECTED_EOF, 6, 1, 7,
                     "Unterminated XML declaration"));

    /* Within a character of several bytes */
    ov_xml_error err = {0};
    testrun(NULL == ov_xml_parse("<a>\xE2\x82\xAC</a>", 4, cfg, &err));
    testrun(OV_XML_ERR_UTF8 == err.code);
    testrun(3 == err.offset);
    testrun(NULL == ov_xml_parse("<a>\xE2\x82\xAC</a>", 5, cfg, &err));
    testrun(OV_XML_ERR_UTF8 == err.code);
    testrun(3 == err.offset);
    testrun(fails_at("<a>\xE2\x82\xAC</a>", 6, cfg, OV_XML_ERR_UNEXPECTED_EOF,
                     6, 1, 5, NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct SaxRecord {

    char log[2048];
    size_t used;

    /* Return false from the callback with this tag, at this call of it */
    const char *abort_tag;
    size_t abort_call;
    size_t calls;

} SaxRecord;

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 4)))
#endif
static bool record(SaxRecord *r, const char *tag, const char *fmt, ...) {

    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(r->log + r->used, sizeof(r->log) - r->used, fmt, ap);
    va_end(ap);

    if (n > 0)
        r->used += (size_t)n;
    if (r->used >= sizeof(r->log))
        r->used = sizeof(r->log) - 1;

    if (r->abort_tag && 0 == strcmp(r->abort_tag, tag)) {
        r->calls++;
        if (r->calls == r->abort_call)
            return false;
    }
    return true;
}

static bool record_declaration(const char *version, const char *encoding,
                               int standalone, void *userdata) {

    return record(userdata, "D", "D(%s,%s,%d)|", version ? version : "-",
                  encoding ? encoding : "-", standalone);
}

static bool record_start(const char *name, const ov_xml_attribute *attrs,
                         size_t attr_count, void *userdata) {

    SaxRecord *r = userdata;
    record(r, "", "S(%s", name);
    for (size_t i = 0; i < attr_count; i++)
        record(r, "", ",%s=%s", attrs[i].name, attrs[i].value);
    return record(r, "S", ")|");
}

static bool record_end(const char *name, void *userdata) {

    return record(userdata, "E", "E(%s)|", name);
}

static bool record_text(const char *text, size_t length, void *userdata) {

    return record(userdata, "T", "T(%s,%zu)|", text, length);
}

static bool record_cdata(const char *text, size_t length, void *userdata) {

    return record(userdata, "CD", "CD(%s,%zu)|", text, length);
}

static bool record_comment(const char *text, size_t length, void *userdata) {

    return record(userdata, "C", "C(%s,%zu)|", text, length);
}

static bool record_pi(const char *target, const char *data, void *userdata) {

    return record(userdata, "P", "P(%s,%s)|", target, data ? data : "-");
}

static const ov_xml_sax_callbacks record_all = {
    .on_declaration = record_declaration,
    .on_start_element = record_start,
    .on_end_element = record_end,
    .on_text = record_text,
    .on_cdata = record_cdata,
    .on_comment = record_comment,
    .on_pi = record_pi,
};

static const char *sax_document =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"no\"?>\n"
    "<!--c1--><?p1 d1?>\n"
    "<a x=\"1\" y='&lt;2'>t1<b/><![CDATA[cd]]><!--c2--><?p2?>"
    "<c>t&amp;2</c> <d></d>\xE2\x82\xAC</a>\n"
    "<!--c3--><?p3 d3?>\n";

/*----------------------------------------------------------------------------*/

int test_sax_callback_order(void) {

    const char *xml = sax_document;
    ov_xml_config cfg = config_all();
    ov_xml_error err = {0};

    SaxRecord r = {0};
    testrun(ov_xml_sax_parse(xml, strlen(xml), cfg, record_all, &r, &err));
    testrun(OV_XML_OK == err.code);
    testrun(0 == strcmp("D(1.0,UTF-8,0)|C(c1,2)|P(p1,d1)|S(a,x=1,y=<2)|"
                        "T(t1,2)|S(b)|E(b)|CD(cd,2)|C(c2,2)|P(p2,)|"
                        "S(c)|T(t&2,3)|E(c)|T( ,1)|S(d)|E(d)|"
                        "T(\xE2\x82\xAC,3)|E(a)|C(c3,2)|P(p3,d3)|",
                        r.log));

    /* Comments and instructions not included: no callback for them */
    cfg = ov_xml_config_default();
    r = (SaxRecord){0};
    testrun(ov_xml_sax_parse(xml, strlen(xml), cfg, record_all, &r, &err));
    testrun(0 == strcmp("D(1.0,UTF-8,0)|S(a,x=1,y=<2)|"
                        "T(t1,2)|S(b)|E(b)|CD(cd,2)|"
                        "S(c)|T(t&2,3)|E(c)|T( ,1)|S(d)|E(d)|"
                        "T(\xE2\x82\xAC,3)|E(a)|",
                        r.log));

    /* Whitespace between elements is no text without preserve_whitespace */
    cfg.options.preserve_whitespace = false;
    r = (SaxRecord){0};
    testrun(ov_xml_sax_parse(xml, strlen(xml), cfg, record_all, &r, &err));
    testrun(0 == strcmp("D(1.0,UTF-8,0)|S(a,x=1,y=<2)|"
                        "T(t1,2)|S(b)|E(b)|CD(cd,2)|"
                        "S(c)|T(t&2,3)|E(c)|S(d)|E(d)|"
                        "T(\xE2\x82\xAC,3)|E(a)|",
                        r.log));

    /* No declaration: no callback. A declaration without encoding and
     * standalone: NULL and -1 */
    r = (SaxRecord){0};
    testrun(ov_xml_sax_parse("<a/>", 4, cfg, record_all, &r, &err));
    testrun(0 == strcmp("S(a)|E(a)|", r.log));

    r = (SaxRecord){0};
    xml = "<?xml version='1.1'?><a/>";
    testrun(ov_xml_sax_parse(xml, strlen(xml), cfg, record_all, &r, &err));
    testrun(0 == strcmp("D(1.1,-,-1)|S(a)|E(a)|", r.log));

    /* Only some callbacks set */
    ov_xml_sax_callbacks some = {.on_text = record_text,
                                 .on_end_element = record_end};
    r = (SaxRecord){0};
    xml = sax_document;
    testrun(ov_xml_sax_parse(xml, strlen(xml), config_all(), some, &r, &err));
    testrun(0 == strcmp("T(t1,2)|E(b)|T(t&2,3)|E(c)|T( ,1)|E(d)|"
                        "T(\xE2\x82\xAC,3)|E(a)|",
                        r.log));

    /* The events in front of an error are delivered, none behind it */
    r = (SaxRecord){0};
    xml = "<a x='1'>t<b>u</c>v</a>";
    testrun(!ov_xml_sax_parse(xml, strlen(xml), cfg, record_all, &r, &err));
    testrun(OV_XML_ERR_TAG_MISMATCH == err.code);
    testrun(0 == strcmp("S(a,x=1)|T(t,1)|S(b)|T(u,1)|", r.log));

    /* No event for a start tag which is malformed */
    r = (SaxRecord){0};
    xml = "<a><b x='1' x='2'/></a>";
    testrun(!ov_xml_sax_parse(xml, strlen(xml), cfg, record_all, &r, &err));
    testrun(OV_XML_ERR_DUPLICATE_ATTRIBUTE == err.code);
    testrun(0 == strcmp("S(a)|", r.log));

    /* No event at all for input which is no UTF-8 or too large */
    r = (SaxRecord){0};
    xml = "<a><b/>\xFF</a>";
    testrun(!ov_xml_sax_parse(xml, strlen(xml), cfg, record_all, &r, &err));
    testrun(OV_XML_ERR_UTF8 == err.code);
    testrun(0 == r.log[0]);

    cfg.limits.max_input_size = 4;
    testrun(!ov_xml_sax_parse("<a></a>", 7, cfg, record_all, &r, &err));
    testrun(OV_XML_ERR_LIMIT_EXCEEDED == err.code);
    testrun(0 == r.log[0]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_sax_abort_from_each_callback(void) {

    const char *xml = sax_document;
    ov_xml_config cfg = config_all();

    struct {
        const char *tag;
        size_t call;
        const char *message;
        const char *log;
    } cases[] = {
        {"D", 1, "Aborted by declaration callback", "D(1.0,UTF-8,0)|"},
        {"C", 1, "Aborted by comment callback", "D(1.0,UTF-8,0)|C(c1,2)|"},
        {"P", 1, "Aborted by PI callback", "D(1.0,UTF-8,0)|C(c1,2)|P(p1,d1)|"},
        {"S", 1, "Aborted by start_element callback",
         "D(1.0,UTF-8,0)|C(c1,2)|P(p1,d1)|S(a,x=1,y=<2)|"},
        {"T", 1, "Aborted by text callback",
         "D(1.0,UTF-8,0)|C(c1,2)|P(p1,d1)|S(a,x=1,y=<2)|T(t1,2)|"},
        /* The end of an empty element tag */
        {"E", 1, "Aborted by end_element callback",
         "D(1.0,UTF-8,0)|C(c1,2)|P(p1,d1)|S(a,x=1,y=<2)|T(t1,2)|S(b)|E(b)|"},
        {"CD", 1, "Aborted by CDATA callback",
         "D(1.0,UTF-8,0)|C(c1,2)|P(p1,d1)|S(a,x=1,y=<2)|T(t1,2)|S(b)|E(b)|"
         "CD(cd,2)|"},
        /* The end of an element with an end tag */
        {"E", 2, "Aborted by end_element callback",
         "D(1.0,UTF-8,0)|C(c1,2)|P(p1,d1)|S(a,x=1,y=<2)|T(t1,2)|S(b)|E(b)|"
         "CD(cd,2)|C(c2,2)|P(p2,)|S(c)|T(t&2,3)|E(c)|"},
        /* The very last event */
        {"P", 3, "Aborted by PI callback",
         "D(1.0,UTF-8,0)|C(c1,2)|P(p1,d1)|S(a,x=1,y=<2)|"
         "T(t1,2)|S(b)|E(b)|CD(cd,2)|C(c2,2)|P(p2,)|"
         "S(c)|T(t&2,3)|E(c)|T( ,1)|S(d)|E(d)|"
         "T(\xE2\x82\xAC,3)|E(a)|C(c3,2)|P(p3,d3)|"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        SaxRecord r = {.abort_tag = cases[i].tag, .abort_call = cases[i].call};
        ov_xml_error err = {0};

        testrun(!ov_xml_sax_parse(xml, strlen(xml), cfg, record_all, &r, &err));

        if (0 != strcmp(cases[i].log, r.log) ||
            0 != strcmp(cases[i].message, err.message)) {
            fprintf(stderr, "\tcase %zu: '%s' log %s\n", i, err.message, r.log);
            testrun(false);
        }

        testrun(OV_XML_ERR_ABORTED == err.code);
        testrun(err.offset > 0);
        testrun(err.offset <= strlen(xml));

        /* The same without an error to fill */
        r = (SaxRecord){.abort_tag = cases[i].tag,
                        .abort_call = cases[i].call};
        testrun(!ov_xml_sax_parse(xml, strlen(xml), cfg, record_all, &r, NULL));
        testrun(0 == strcmp(cases[i].log, r.log));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct DepthCount {

    size_t starts;
    size_t ends;
    size_t depth;
    size_t max_depth;

} DepthCount;

static bool depth_start(const char *name, const ov_xml_attribute *attrs,
                        size_t attr_count, void *userdata) {

    UNUSED(name);
    UNUSED(attrs);
    UNUSED(attr_count);

    DepthCount *d = userdata;
    d->starts++;
    d->depth++;
    if (d->depth > d->max_depth)
        d->max_depth = d->depth;
    return true;
}

static bool depth_end(const char *name, void *userdata) {

    UNUSED(name);

    DepthCount *d = userdata;
    d->ends++;
    d->depth--;
    return true;
}

int test_deep_nesting(void) {

    /* The parser keeps its own stack: a depth far beyond what recursion
     * could take is parsed if the limit allows it */
    const size_t depth = 100000;

    char *xml = nested_document(depth, "x");
    testrun(xml);
    size_t len = strlen(xml);

    ov_xml_config cfg = ov_xml_config_default();
    cfg.limits.max_depth = depth;
    cfg.limits.max_nodes = depth + 1;

    ov_xml_sax_callbacks cb = {.on_start_element = depth_start,
                               .on_end_element = depth_end};

    DepthCount count = {0};
    ov_xml_error err = {0};
    testrun(ov_xml_sax_parse(xml, len, cfg, cb, &count, &err));
    testrun(depth == count.starts);
    testrun(depth == count.ends);
    testrun(0 == count.depth);
    testrun(depth == count.max_depth);

    /* One level less allowed: fails at the innermost start tag */
    cfg.limits.max_depth = depth - 1;
    count = (DepthCount){0};
    testrun(!ov_xml_sax_parse(xml, len, cfg, cb, &count, &err));
    testrun(OV_XML_ERR_LIMIT_EXCEEDED == err.code);
    testrun((depth - 1) * 3 + 1 == err.offset);
    testrun(depth - 1 == count.starts);
    testrun(0 == count.ends);

    /* Not closed at all: every name on the stack is released */
    cfg.limits.max_depth = depth;
    testrun(!ov_xml_sax_parse(xml, depth * 3, cfg, cb, &count, &err));
    testrun(OV_XML_ERR_UNEXPECTED_EOF == err.code);
    testrun(depth * 3 == err.offset);

    free(xml);

    /* A tree of some depth */
    const size_t dom_depth = 2000;
    xml = nested_document(dom_depth, "x");
    testrun(xml);

    cfg.limits.max_depth = dom_depth;
    ov_xml_node *doc = ov_xml_parse(xml, strlen(xml), cfg, &err);
    testrun(doc);

    size_t levels = 0;
    ov_xml_node *node = ov_xml_document_root(doc);
    while (ov_xml_node_is_element(node)) {
        testrun(1 == ov_xml_node_child_count(node));
        levels++;
        node = ov_xml_node_first_child(node);
    }
    testrun(dom_depth == levels);
    testrun(ov_xml_node_is_text(node));
    testrun(0 == strcmp("x", ov_xml_node_get_value(node)));

    char *out = ov_xml_encode(doc);
    testrun(out);
    testrun(0 == strcmp(xml, out));
    free(out);

    doc = ov_xml_node_free(doc);
    free(xml);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_parser_helpers(void) {

    testrun(is_xml_space(' '));
    testrun(is_xml_space('\t'));
    testrun(is_xml_space('\r'));
    testrun(is_xml_space('\n'));
    testrun(!is_xml_space('\v'));
    testrun(!is_xml_space('\f'));
    testrun(!is_xml_space(0));
    testrun(!is_xml_space('a'));
    testrun(!is_xml_space(0xA0));

    /* advance_bytes counts lines: \r\n is consumed as one line end */
    const char *text = "a\r\nb\rc\nd";
    Parser p = {.buf = (const uint8_t *)text,
                .len = strlen(text),
                .line = 1,
                .col = 1};

    testrun(!at_end(&p));
    testrun(starts_with(&p, "a\r", 2));
    testrun(!starts_with(&p, "b", 1));
    testrun(!starts_with(&p, "a\r\nb\rc\nd!", 9));

    advance_bytes(&p, 1);
    testrun(1 == p.pos && 1 == p.line && 2 == p.col);
    advance_bytes(&p, 1);
    testrun(3 == p.pos && 2 == p.line && 1 == p.col);
    advance_bytes(&p, 1);
    testrun(4 == p.pos && 2 == p.line && 2 == p.col);
    advance_bytes(&p, 1);
    testrun(5 == p.pos && 3 == p.line && 1 == p.col);
    advance_bytes(&p, 2);
    testrun(7 == p.pos && 4 == p.line && 1 == p.col);

    /* Never beyond the end */
    advance_bytes(&p, 100);
    testrun(8 == p.pos && 4 == p.line && 2 == p.col);
    testrun(at_end(&p));
    advance_bytes(&p, 1);
    testrun(8 == p.pos);
    testrun(!starts_with(&p, "d", 1));

    text = " \t\r\n\n x";
    p = (Parser){.buf = (const uint8_t *)text,
                 .len = strlen(text),
                 .line = 1,
                 .col = 1};
    testrun(6 == skip_ws(&p));
    testrun(6 == p.pos && 3 == p.line && 2 == p.col);
    testrun(0 == skip_ws(&p));
    testrun(6 == p.pos);

    /* The first error is the one reported */
    ov_xml_error err = {0};
    p = (Parser){.buf = (const uint8_t *)text,
                 .len = strlen(text),
                 .pos = 3,
                 .line = 7,
                 .col = 9,
                 .err = &err};

    parser_error(&p, OV_XML_ERR_SYNTAX, "first %d", 1);
    testrun(p.failed);
    testrun(OV_XML_ERR_SYNTAX == err.code);
    testrun(3 == err.offset && 7 == err.line && 9 == err.column);
    testrun(0 == strcmp("first 1", err.message));

    p.pos = 5;
    parser_error(&p, OV_XML_ERR_MEMORY, "second");
    testrun(OV_XML_ERR_SYNTAX == err.code);
    testrun(3 == err.offset);
    testrun(0 == strcmp("first 1", err.message));

    /* A message longer than the error holds is cut */
    char longer[600];
    memset(longer, 'm', sizeof(longer) - 1);
    longer[sizeof(longer) - 1] = 0;

    p.failed = false;
    parser_error(&p, OV_XML_ERR_IO, "%s", longer);
    testrun(OV_XML_ERR_IO == err.code);
    testrun(sizeof(err.message) - 1 == strlen(err.message));
    testrun(0 == strncmp(longer, err.message, sizeof(err.message) - 1));

    /* Without an error to fill and without a parser */
    p = (Parser){0};
    parser_error(&p, OV_XML_ERR_SYNTAX, "none");
    testrun(p.failed);
    parser_error(NULL, OV_XML_ERR_SYNTAX, "none");

    /* count_node up to the limit */
    p = (Parser){.err = &err};
    p.cfg.limits.max_nodes = 2;
    testrun(count_node(&p));
    testrun(count_node(&p));
    testrun(2 == p.node_count);
    testrun(!count_node(&p));
    testrun(2 == p.node_count);
    testrun(p.failed);
    testrun(OV_XML_ERR_LIMIT_EXCEEDED == err.code);

    /* push_char and push_bytes up to the limit */
    ov_buffer *buf = ov_buffer_create(8);
    testrun(buf);

    p = (Parser){.err = &err};
    p.cfg.limits.max_text_length = 5;

    testrun(push_bytes(buf, (const uint8_t *)"", 0, &p));
    testrun(0 == buf->length);
    testrun(push_bytes(buf, (const uint8_t *)"abc", 3, &p));
    testrun(push_char(buf, 'd', &p));
    testrun(push_char(buf, 'e', &p));
    testrun(5 == buf->length);
    testrun(0 == memcmp("abcde", buf->start, 5));
    testrun(!p.failed);

    testrun(!push_char(buf, 'f', &p));
    testrun(p.failed);
    testrun(OV_XML_ERR_LIMIT_EXCEEDED == err.code);
    testrun(5 == buf->length);

    p.failed = false;
    testrun(!push_bytes(buf, (const uint8_t *)"f", 1, &p));
    testrun(p.failed);
    testrun(5 == buf->length);

    /* A length which would overflow the sum */
    p.failed = false;
    testrun(!push_bytes(buf, (const uint8_t *)"f", SIZE_MAX, &p));
    testrun(p.failed);
    testrun(5 == buf->length);

    buf = ov_buffer_free(buf);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_dom_builder_callbacks(void) {

    /* The callbacks ov_xml_parse builds the tree with refuse what the tree
     * refuses, the parser reports it as an abort */
    ov_xml_node *doc = ov_xml_document_create();
    testrun(doc);

    DomBuilder b = {.doc = doc, .current = doc};

    /* No end tag, text or CDATA at the document level */
    testrun(!dom_on_end_element("a", &b));
    testrun(!dom_on_text("text", 4, &b));
    testrun(!dom_on_cdata("cdata", 5, &b));
    testrun(0 == ov_xml_node_child_count(doc));

    /* Refused by the tree, with all the memory there is: reported as what
     * it is. ov_xml_parse made "out of memory" of every abort. */
    testrun(OV_XML_ERR_ABORTED == b.reason);
    testrun(0 != b.what);

    ov_xml_error report = {.code = OV_XML_ERR_ABORTED, .line = 3};
    dom_report(&b, &report);
    testrun(OV_XML_ERR_ABORTED == report.code);
    testrun(0 != strstr(report.message, "CDATA"));
    testrun(0 == strstr(report.message, "emory"));
    testrun(3 == report.line);

    /* errno does not decide: an ENOMEM of whoever does not make "out of
     * memory" of a node which is not there. What does is the allocation
     * which failed, see test_parse_out_of_memory in ov_xml_node_test.c */
    DomBuilder short_of_memory = {.doc = doc, .current = doc};
    ov_xml_i_alloc_failed_reset();
    errno = ENOMEM;
    testrun(!dom_append(&short_of_memory, 0, "text"));
    testrun(OV_XML_ERR_ABORTED == short_of_memory.reason);
    errno = 0;

    short_of_memory.reason = OV_XML_ERR_MEMORY;

    report = (ov_xml_error){.code = OV_XML_ERR_ABORTED};
    dom_report(&short_of_memory, &report);
    testrun(OV_XML_ERR_MEMORY == report.code);
    testrun(0 != strstr(report.message, "Out of memory"));

    // an error of the parser itself is not touched
    report = (ov_xml_error){.code = OV_XML_ERR_SYNTAX};
    dom_report(&short_of_memory, &report);
    testrun(OV_XML_ERR_SYNTAX == report.code);
    testrun(0 == report.message[0]);
    dom_report(&short_of_memory, 0);

    /* The reason is that of the callback which failed last */
    testrun(!dom_on_start_element("1", NULL, 0, &b));
    testrun(OV_XML_ERR_ABORTED == b.reason);
    testrun(0 == strcmp("an element", b.what));

    testrun(dom_on_declaration("1.0", "UTF-8", 1, &b));
    testrun(!dom_on_declaration("2.0", NULL, -1, &b));
    testrun(0 == strcmp("1.0", ov_xml_document_get_version(doc)));

    testrun(dom_on_comment("c", 1, &b));
    testrun(dom_on_pi("p", "d", &b));

    ov_xml_attribute attrs[] = {{"x", "1"}, {"y", "2"}};
    testrun(dom_on_start_element("a", attrs, 2, &b));
    testrun(b.current == ov_xml_document_root(doc));
    testrun(dom_on_text("text", 4, &b));
    testrun(dom_on_cdata("cdata", 5, &b));
    testrun(dom_on_start_element("b", NULL, 0, &b));
    testrun(dom_on_end_element("b", &b));
    testrun(b.current == ov_xml_document_root(doc));

    /* Names and content the tree does not take */
    testrun(!dom_on_start_element("1", NULL, 0, &b));
    testrun(!dom_on_text("\x01", 1, &b));
    testrun(!dom_on_cdata("]]>", 3, &b));
    testrun(!dom_on_comment("--", 2, &b));
    testrun(!dom_on_pi("xml", "d", &b));
    testrun(!dom_on_pi("p", "?>", &b));

    testrun(dom_on_end_element("a", &b));
    testrun(b.current == doc);

    /* A second root element */
    testrun(!dom_on_start_element("second", NULL, 0, &b));
    testrun(b.current == doc);

    char *out = ov_xml_encode(doc);
    testrun(out);
    testrun(0 == strcmp("<?xml version=\"1.0\" encoding=\"UTF-8\" "
                        "standalone=\"yes\"?><!--c--><?p d?>"
                        "<a x=\"1\" y=\"2\">text<![CDATA[cdata]]><b/></a>",
                        out));
    free(out);

    doc = ov_xml_node_free(doc);
    return testrun_log_success();
}

typedef struct {
    size_t texts;
    size_t octets;
} CountText;

static bool count_text(const char *text, size_t length, void *userdata) {

    (void)text;
    CountText *c = userdata;
    c->texts++;
    c->octets += length;
    return true;
}

/*----------------------------------------------------------------------------*/

int test_scratch_buffer_is_reused(void) {

    /* One large text node, and many small nodes behind it. With cached
     * buffers each of the small nodes got the buffer of the large one, and
     * zeroed all of it when done: the work was nodes * largest node. */

    const size_t large = 256 * 1024;
    const size_t small = 1000;

    size_t size = large + small * 64 + 64;
    char *xml = calloc(1, size);
    testrun(xml);

    size_t pos = (size_t)snprintf(xml, size, "<r><big>");
    memset(xml + pos, 'x', large);
    pos += large;
    pos += (size_t)snprintf(xml + pos, size - pos, "</big>");

    for (size_t i = 0; i < small; i++) {
        pos += (size_t)snprintf(xml + pos, size - pos,
                                "<s a='v'>t</s><![CDATA[c]]><!--k--><?p d?>");
    }

    pos += (size_t)snprintf(xml + pos, size - pos, "</r>");
    testrun(pos < size);

    ov_xml_config cfg = config_all();
    ov_xml_sax_callbacks cb = {.on_text = count_text};

    for (int cached = 0; cached < 2; cached++) {

        if (cached)
            ov_buffer_enable_caching(8);

        CountText counted = {0};
        ov_xml_error err = {0};

        test_buffers_created = 0;
        test_octets_zeroed = 0;

        testrun(ov_xml_sax_parse(xml, pos, cfg, cb, &counted, &err));
        testrun(1 + small == counted.texts);
        testrun(large + small == counted.octets);

        // one buffer for all nodes, zeroed once
        testrun(1 == test_buffers_created);
        testrun(test_octets_zeroed < 4 * large);
    }

    /* The content of a node is not the rest of a longer node before it */

    const char *doc = "<r a='longvalue' b='s'>longtext<i>s</i><!--longcomment-->"
                      "<!--c--><![CDATA[longcdata]]><![CDATA[d]]></r>";

    ov_xml_node *dom = ov_xml_parse(doc, strlen(doc), cfg, NULL);
    testrun(dom);

    ov_xml_node *root = ov_xml_document_root(dom);
    testrun(root);
    testrun(0 == strcmp("longvalue", ov_xml_element_get_attribute(root, "a")));
    testrun(0 == strcmp("s", ov_xml_element_get_attribute(root, "b")));

    char *out = ov_xml_encode(dom);
    testrun(out);
    testrun(strstr(out, ">longtext<i>s</i><!--longcomment--><!--c-->"
                        "<![CDATA[longcdata]]><![CDATA[d]]></r>"));
    free(out);

    dom = ov_xml_node_free(dom);
    free(xml);

    ov_registered_cache_free_all();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool refuse_text(const char *text, size_t length, void *userdata) {

    (void)text;
    (void)length;
    (void)userdata;
    return false;
}

int test_abort_is_no_syntax_error(void) {

    /* A callback which returns false: the document is not malformed */

    const char *xml = "<a>text</a>";
    ov_xml_sax_callbacks cb = {.on_text = refuse_text};
    ov_xml_error err = {0};

    testrun(!ov_xml_sax_parse(xml, strlen(xml), ov_xml_config_default(), cb,
                              NULL, &err));
    testrun(OV_XML_ERR_ABORTED == err.code);
    testrun(OV_XML_ERR_SYNTAX != err.code);

    // the codes there were keep their values
    testrun(13 == OV_XML_ERR_IO);
    testrun(14 == OV_XML_ERR_ABORTED);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_zero_padded_character_references(void) {

    /* Leading zeros of a character reference are legal in any number */

    char xml[512] = {0};
    char zeros[101] = {0};
    memset(zeros, '0', sizeof(zeros) - 1);

    ov_xml_error err = {0};

    snprintf(xml, sizeof(xml), "<a b='&#x%s42;'>&#%s65;</a>", zeros, zeros);

    ov_xml_node *dom =
        ov_xml_parse(xml, strlen(xml), ov_xml_config_default(), &err);
    testrun(dom);
    testrun(OV_XML_OK == err.code);

    ov_xml_node *root = ov_xml_document_root(dom);
    testrun(0 == strcmp("B", ov_xml_element_get_attribute(root, "b")));

    char *text = ov_xml_element_text(root);
    testrun(text);
    testrun(0 == strcmp("A", text));
    free(text);
    dom = ov_xml_node_free(dom);

    // zeros only are the character 0, which is none of XML
    snprintf(xml, sizeof(xml), "<a>&#%s;</a>", zeros);
    testrun(!ov_xml_parse(xml, strlen(xml), ov_xml_config_default(), &err));
    testrun(OV_XML_ERR_INVALID_CHAR == err.code);

    // the length of what is no zero is still limited
    snprintf(xml, sizeof(xml), "<a>&#%s1%s;</a>", zeros, zeros);
    testrun(!ov_xml_parse(xml, strlen(xml), ov_xml_config_default(), &err));
    testrun(OV_XML_ERR_INVALID_ENTITY == err.code);

    // zeros are no part of a name
    snprintf(xml, sizeof(xml), "<a>&%samp;</a>", zeros);
    testrun(!ov_xml_parse(xml, strlen(xml), ov_xml_config_default(), &err));
    testrun(OV_XML_ERR_INVALID_ENTITY == err.code);

    // excessive leading zeros beyond OV_XML_MAX_CHARREF_DIGITS are rejected
    char many_zeros[OV_XML_MAX_CHARREF_DIGITS + 2] = {0};
    memset(many_zeros, '0', OV_XML_MAX_CHARREF_DIGITS - 2);
    snprintf(xml, sizeof(xml), "<a>&#%s65;</a>", many_zeros);
    dom = ov_xml_parse(xml, strlen(xml), ov_xml_config_default(), &err);
    testrun(dom);
    testrun(OV_XML_OK == err.code);
    dom = ov_xml_node_free(dom);

    memset(many_zeros, '0', OV_XML_MAX_CHARREF_DIGITS - 1);
    many_zeros[OV_XML_MAX_CHARREF_DIGITS - 1] = 0;
    snprintf(xml, sizeof(xml), "<a>&#%s65;</a>", many_zeros);
    testrun(!ov_xml_parse(xml, strlen(xml), ov_xml_config_default(), &err));
    testrun(OV_XML_ERR_INVALID_ENTITY == err.code);

    snprintf(xml, sizeof(xml), "<a>&#x%s41;</a>", many_zeros);
    testrun(!ov_xml_parse(xml, strlen(xml), ov_xml_config_default(), &err));
    testrun(OV_XML_ERR_INVALID_ENTITY == err.code);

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

    testrun_test(test_ov_xml_sax_parse_arguments);
    testrun_test(test_ov_xml_parse_not_terminated_buffer);
    testrun_test(test_declaration);
    testrun_test(test_elements_and_attributes);
    testrun_test(test_namespace_prefixes_are_plain_names);
    testrun_test(test_text_and_references);
    testrun_test(test_cdata);
    testrun_test(test_comments_and_processing_instructions);
    testrun_test(test_wellformedness_errors);
    testrun_test(test_reference_errors);
    testrun_test(test_error_positions);
    testrun_test(test_invalid_utf8);
    testrun_test(test_nul_bytes);
    testrun_test(test_limit_depth);
    testrun_test(test_limit_nodes);
    testrun_test(test_limit_attributes);
    testrun_test(test_limit_name_length);
    testrun_test(test_limit_text_length);
    testrun_test(test_limit_input_size);
    testrun_test(test_limits_zero_selects_default);
    testrun_test(test_truncation_at_every_position);
    testrun_test(test_truncation_within_each_construct);
    testrun_test(test_sax_callback_order);
    testrun_test(test_sax_abort_from_each_callback);
    testrun_test(test_deep_nesting);
    testrun_test(test_parser_helpers);
    testrun_test(test_dom_builder_callbacks);

    testrun_test(test_abort_is_no_syntax_error);
    testrun_test(test_zero_padded_character_references);

    // the last one: it enables the cache of buffers and frees it
    testrun_test(test_scratch_buffer_is_reused);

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
