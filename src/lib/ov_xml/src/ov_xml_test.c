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
        @file           ov_xml_test.c
        @author         Markus Töpfer

        @date           2026-12-09

        @ingroup        ov_xml

        @brief          Unit tests for ov_xml parser, DOM, SAX, serializer,
                        and security limits.

        ------------------------------------------------------------------------
*/
#include "../include/ov_xml.h"
#include <ov_base/ov_utils.h>
#include <ov_test/testrun.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

int test_basic_parse_and_dom(void) {

    const char *xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<config version=\"2\">\n"
        "  <server host=\"127.0.0.1\" port='8443'>\n"
        "    <name>openvocs</name>\n"
        "    <enabled/>\n"
        "  </server>\n"
        "</config>\n";

    ov_xml_error err = {0};
    ov_xml_node *doc =
        ov_xml_parse(xml, strlen(xml), ov_xml_config_default(), &err);
    testrun(doc);
    testrun(OV_XML_OK == err.code);
    testrun(ov_xml_node_is_document(doc));
    testrun(0 == strcmp("1.0", ov_xml_document_get_version(doc)));
    testrun(0 == strcmp("UTF-8", ov_xml_document_get_encoding(doc)));
    testrun(1 == ov_xml_document_get_standalone(doc));

    ov_xml_node *root = ov_xml_document_root(doc);
    testrun(root);
    testrun(ov_xml_node_is_element(root));
    testrun(0 == strcmp("config", ov_xml_node_get_name(root)));
    testrun(0 == strcmp("2", ov_xml_element_get_attribute(root, "version")));
    testrun(1 == ov_xml_element_attribute_count(root));

    ov_xml_node *server = ov_xml_element_find_child(root, "server");
    testrun(server);
    testrun(root == ov_xml_node_parent(server));
    testrun(0 == strcmp("127.0.0.1", ov_xml_element_get_attribute(server, "host")));
    testrun(0 == strcmp("8443", ov_xml_element_get_attribute(server, "port")));
    testrun(ov_xml_element_has_attribute(server, "host"));
    testrun(!ov_xml_element_has_attribute(server, "missing"));

    ov_xml_node *name = ov_xml_element_find_path(doc, "config/server/name");
    testrun(name);
    char *txt = ov_xml_element_text(name);
    testrun(txt);
    testrun(0 == strcmp("openvocs", txt));
    free(txt);

    ov_xml_node *enabled = ov_xml_element_find_path(root, "server/enabled");
    testrun(enabled);
    testrun(0 == ov_xml_node_child_count(enabled));

    doc = ov_xml_node_free(doc);
    testrun(NULL == doc);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_entities_charrefs_and_utf8(void) {

    const char *xml =
        "\xEF\xBB\xBF" /* UTF-8 BOM */
        "<msg attr=\"a&amp;b &lt;&gt; &quot;q&quot; &apos;s&apos; &#65; "
        "&#x42; &#x20AC; &#x1F600;\">"
        "1 &lt; 2 &amp;&amp; 3 &gt; 2 &quot;ok&quot; &apos;yes&apos; "
        "&#8364; &#x00FC; Gr\xC3\xBC\xC3\x9F"
        "e</msg>";

    ov_xml_error err = {0};
    ov_xml_node *doc =
        ov_xml_parse(xml, strlen(xml), ov_xml_config_default(), &err);
    testrun(doc);

    ov_xml_node *root = ov_xml_document_root(doc);
    testrun(root);

    const char *attr = ov_xml_element_get_attribute(root, "attr");
    testrun(attr);
    testrun(0 == strcmp("a&b <> \"q\" 's' A B \xE2\x82\xAC \xF0\x9F\x98\x80",
                        attr));

    char *text = ov_xml_element_text(root);
    testrun(text);
    testrun(0 == strcmp("1 < 2 && 3 > 2 \"ok\" 'yes' \xE2\x82\xAC \xC3\xBC "
                        "Gr\xC3\xBC\xC3\x9F"
                        "e",
                        text));
    free(text);

    /* Unicode element and attribute names */
    const char *u_xml = "<\xC3\xBC"
                        "ber \xC3\xA4=\"1\">ok</\xC3\xBC"
                        "ber>";
    ov_xml_node *udoc = ov_xml_decode(u_xml);
    testrun(udoc);
    ov_xml_node *uroot = ov_xml_document_root(udoc);
    testrun(0 == strcmp("\xC3\xBC"
                        "ber",
                        ov_xml_node_get_name(uroot)));
    testrun(0 == strcmp("1", ov_xml_element_get_attribute(uroot, "\xC3\xA4")));

    udoc = ov_xml_node_free(udoc);
    doc = ov_xml_node_free(doc);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_line_endings_and_attr_normalization(void) {

    const char *xml = "<r a=\"x\r\ny\rz\tw&#xA;&#x9;\">line1\r\nline2\rline3</r>";

    ov_xml_node *doc = ov_xml_decode(xml);
    testrun(doc);
    ov_xml_node *root = ov_xml_document_root(doc);
    testrun(root);

    /* Raw CR/LF/CRLF/TAB normalize to space; numeric refs keep exact char */
    const char *a = ov_xml_element_get_attribute(root, "a");
    testrun(a);
    testrun(0 == strcmp("x y z w\n\t", a));

    char *t = ov_xml_element_text(root);
    testrun(t);
    testrun(0 == strcmp("line1\nline2\nline3", t));
    free(t);

    doc = ov_xml_node_free(doc);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_cdata_comments_pi_and_whitespace(void) {

    const char *xml =
        "<?xml version=\"1.0\"?>\n"
        "<!-- prolog comment -->\n"
        "<?app mode=\"fast\"?>\n"
        "<doc>\n"
        "  <!-- inner -->\n"
        "  <raw><![CDATA[<tag>&amp;not-an-entity]]></raw>\n"
        "  <?target?>\n"
        "</doc>\n"
        "<!-- epilog -->\n";

    ov_xml_config cfg = ov_xml_config_default();
    cfg.options.include_comments = true;
    cfg.options.include_pi = true;
    cfg.options.preserve_whitespace = false;

    ov_xml_error err = {0};
    ov_xml_node *doc = ov_xml_parse(xml, strlen(xml), cfg, &err);
    testrun(doc);

    /* Document children: comment, pi, element(doc), comment */
    testrun(4 == ov_xml_node_child_count(doc));
    ov_xml_node *c1 = ov_xml_node_first_child(doc);
    testrun(ov_xml_node_is_comment(c1));
    testrun(0 == strcmp(" prolog comment ", ov_xml_node_get_value(c1)));

    ov_xml_node *pi1 = ov_xml_node_next_sibling(c1);
    testrun(ov_xml_node_is_pi(pi1));
    testrun(0 == strcmp("app", ov_xml_node_get_name(pi1)));
    testrun(0 == strcmp("mode=\"fast\"", ov_xml_node_get_value(pi1)));

    ov_xml_node *root = ov_xml_node_next_sibling(pi1);
    testrun(ov_xml_node_is_element(root));
    testrun(3 == ov_xml_node_child_count(root));

    ov_xml_node *raw = ov_xml_element_find_child(root, "raw");
    testrun(raw);
    ov_xml_node *cd = ov_xml_node_first_child(raw);
    testrun(ov_xml_node_is_cdata(cd));
    testrun(0 == strcmp("<tag>&amp;not-an-entity", ov_xml_node_get_value(cd)));

    char *raw_txt = ov_xml_element_text(raw);
    testrun(raw_txt);
    testrun(0 == strcmp("<tag>&amp;not-an-entity", raw_txt));
    free(raw_txt);

    /* preserve_whitespace = true retains indentation text nodes */
    cfg.options.preserve_whitespace = true;
    ov_xml_node *doc_ws = ov_xml_parse(xml, strlen(xml), cfg, &err);
    testrun(doc_ws);
    ov_xml_node *root_ws = ov_xml_document_root(doc_ws);
    testrun(ov_xml_node_child_count(root_ws) > 3);

    doc_ws = ov_xml_node_free(doc_ws);
    doc = ov_xml_node_free(doc);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_namespaces_and_queries(void) {

    const char *xml =
        "<root xmlns=\"urn:default\" xmlns:ov=\"urn:openvocs\">\n"
        "  <ov:item id=\"1\">one</ov:item>\n"
        "  <ov:item id=\"2\" xmlns:ov=\"urn:override\">\n"
        "    <child/>\n"
        "  </ov:item>\n"
        "  <ov:item id=\"3\">three</ov:item>\n"
        "</root>";

    ov_xml_node *doc = ov_xml_decode(xml);
    testrun(doc);
    ov_xml_node *root = ov_xml_document_root(doc);
    testrun(root);

    ov_list *items = ov_xml_element_find_children(root, "ov:item");
    testrun(items);
    testrun(3 == ov_list_count(items));

    ov_xml_node *item1 = ov_list_get(items, 1);
    ov_xml_node *item2 = ov_list_get(items, 2);
    testrun(item1 && item2);

    testrun(0 == strcmp("item", ov_xml_element_local_name(item1)));
    char prefix[16] = {0};
    testrun(ov_xml_element_prefix(item1, prefix, sizeof(prefix)));
    testrun(0 == strcmp("ov", prefix));
    testrun(!ov_xml_element_prefix(root, prefix, sizeof(prefix)));

    testrun(0 ==
            strcmp("urn:openvocs", ov_xml_element_resolve_namespace(item1, "ov")));
    testrun(0 ==
            strcmp("urn:default", ov_xml_element_resolve_namespace(item1, NULL)));
    testrun(0 ==
            strcmp("urn:override", ov_xml_element_resolve_namespace(item2, "ov")));

    ov_xml_node *child = ov_xml_element_find_child(item2, "child");
    testrun(child);
    testrun(0 ==
            strcmp("urn:override", ov_xml_element_resolve_namespace(child, "ov")));
    testrun(0 ==
            strcmp("urn:default", ov_xml_element_resolve_namespace(child, "")));
    testrun(NULL == ov_xml_element_resolve_namespace(child, "unknown"));

    items = ov_list_free(items);
    doc = ov_xml_node_free(doc);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct AttrCollector {
    char names[64];
    size_t count;
} AttrCollector;

static bool collect_attr(const char *name, const char *value, void *ud) {
    UNUSED(value);
    AttrCollector *c = (AttrCollector *)ud;
    if (c->count > 0)
        strcat(c->names, ",");
    strcat(c->names, name);
    c->count++;
    return true;
}

int test_dom_manipulation_and_copy(void) {

    ov_xml_node *doc = ov_xml_document_create();
    testrun(doc);
    testrun(ov_xml_document_set_declaration(doc, "1.0", "UTF-8", 0));

    ov_xml_node *root = ov_xml_element_create("root");
    testrun(root);
    testrun(ov_xml_node_append_child(doc, root));

    /* Second root element on document must be rejected */
    ov_xml_node *root2 = ov_xml_element_create("root2");
    testrun(!ov_xml_node_append_child(doc, root2));
    root2 = ov_xml_node_free(root2);

    /* Ordered attributes + update + delete */
    testrun(ov_xml_element_set_attribute(root, "b", "2"));
    testrun(ov_xml_element_set_attribute(root, "a", "1"));
    testrun(ov_xml_element_set_attribute(root, "c", "3"));
    testrun(ov_xml_element_set_attribute(root, "a", "10"));
    testrun(3 == ov_xml_element_attribute_count(root));
    testrun(0 == strcmp("10", ov_xml_element_get_attribute(root, "a")));

    AttrCollector col = {0};
    testrun(ov_xml_element_for_each_attribute(root, &col, collect_attr));
    testrun(3 == col.count);
    testrun(0 == strcmp("b,a,c", col.names));

    testrun(ov_xml_element_del_attribute(root, "a"));
    testrun(2 == ov_xml_element_attribute_count(root));
    testrun(!ov_xml_element_has_attribute(root, "a"));

    ov_xml_node *child = ov_xml_element_create("item");
    ov_xml_node *txt = ov_xml_text_create("hello");
    testrun(ov_xml_node_append_child(child, txt));
    testrun(ov_xml_node_append_child(root, child));

    /* Deep copy */
    ov_xml_node *copy = ov_xml_node_copy(doc);
    testrun(copy);
    char *s1 = ov_xml_encode(doc);
    char *s2 = ov_xml_encode(copy);
    testrun(s1 && s2);
    testrun(0 == strcmp(s1, s2));
    free(s1);
    free(s2);

    /* Modify value & detach */
    testrun(ov_xml_node_set_value(txt, "world"));
    testrun(0 == strcmp("world", ov_xml_node_get_value(txt)));
    testrun(ov_xml_node_remove_child(root, child));
    testrun(0 == ov_xml_node_child_count(root));
    testrun(NULL == ov_xml_node_parent(child));
    child = ov_xml_node_free(child);

    copy = ov_xml_node_free(copy);
    doc = ov_xml_node_free(doc);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_serializer_roundtrip_and_file_io(void) {

    const char *xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<root a=\"1&amp;2 &quot;q&quot;\n\t\">\n"
        "  <mixed>before<b>bold</b>after</mixed>\n"
        "  <escaped>a &lt; b &amp; c &gt; d</escaped>\n"
        "  <cdata><![CDATA[raw <xml> & stuff]]></cdata>\n"
        "  <empty/>\n"
        "</root>";

    ov_xml_config cfg = ov_xml_config_default();
    cfg.options.include_comments = true;
    cfg.options.include_pi = true;

    ov_xml_node *doc = ov_xml_parse(xml, strlen(xml), cfg, NULL);
    testrun(doc);

    /* Set attribute containing explicit newline & tab to verify round-trip */
    ov_xml_node *root = ov_xml_document_root(doc);
    testrun(ov_xml_element_set_attribute(root, "ws", "a\nb\tc"));

    char *compact = ov_xml_encode(doc);
    testrun(compact);

    char *pretty = ov_xml_encode_pretty(doc, 2);
    testrun(pretty);

    /* Mixed content must NOT gain newlines around <b>bold</b> */
    testrun(NULL != strstr(pretty, "<mixed>before<b>bold</b>after</mixed>"));

    /* Round-trip compact */
    ov_xml_node *doc2 = ov_xml_parse(compact, strlen(compact), cfg, NULL);
    testrun(doc2);
    char *compact2 = ov_xml_encode(doc2);
    testrun(compact2);
    testrun(0 == strcmp(compact, compact2));
    testrun(0 == strcmp("a\nb\tc", ov_xml_element_get_attribute(
                                       ov_xml_document_root(doc2), "ws")));

    /* Round-trip pretty */
    ov_xml_node *doc3 = ov_xml_parse(pretty, strlen(pretty), cfg, NULL);
    testrun(doc3);
    char *compact3 = ov_xml_encode(doc3);
    testrun(compact3);
    testrun(0 == strcmp(compact, compact3));

    /* File I/O */
    char path[] = "/tmp/ov_xml_test_XXXXXX";
    int fd = mkstemp(path);
    testrun(fd >= 0);
    close(fd);

    testrun(ov_xml_write_file(path, doc, true));
    ov_xml_error err = {0};
    ov_xml_node *from_file = ov_xml_read_file(path, cfg, &err);
    testrun(from_file);
    char *compact_file = ov_xml_encode(from_file);
    testrun(compact_file);
    testrun(0 == strcmp(compact, compact_file));
    unlink(path);

    /* Non-existent file returns IO error */
    testrun(NULL == ov_xml_read_file("/nonexistent/ov_xml_missing.xml", cfg, &err));
    testrun(OV_XML_ERR_IO == err.code);

    free(compact);
    free(pretty);
    free(compact2);
    free(compact3);
    free(compact_file);
    from_file = ov_xml_node_free(from_file);
    doc3 = ov_xml_node_free(doc3);
    doc2 = ov_xml_node_free(doc2);
    doc = ov_xml_node_free(doc);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct SaxLog {
    int decls;
    int starts;
    int ends;
    int texts;
    int cdatas;
    int comments;
    int pis;
    int abort_on_start;
} SaxLog;

static bool sax_decl(const char *v, const char *e, int s, void *ud) {
    UNUSED(v);
    UNUSED(e);
    UNUSED(s);
    ((SaxLog *)ud)->decls++;
    return true;
}

static bool sax_start(const char *name, const ov_xml_attribute *attrs, size_t n,
                      void *ud) {
    UNUSED(name);
    UNUSED(attrs);
    UNUSED(n);
    SaxLog *l = (SaxLog *)ud;
    l->starts++;
    if (l->abort_on_start > 0 && l->starts >= l->abort_on_start)
        return false;
    return true;
}

static bool sax_end(const char *name, void *ud) {
    UNUSED(name);
    ((SaxLog *)ud)->ends++;
    return true;
}

static bool sax_text(const char *t, size_t len, void *ud) {
    UNUSED(t);
    UNUSED(len);
    ((SaxLog *)ud)->texts++;
    return true;
}

static bool sax_cdata(const char *t, size_t len, void *ud) {
    UNUSED(t);
    UNUSED(len);
    ((SaxLog *)ud)->cdatas++;
    return true;
}

static bool sax_comment(const char *t, size_t len, void *ud) {
    UNUSED(t);
    UNUSED(len);
    ((SaxLog *)ud)->comments++;
    return true;
}

static bool sax_pi(const char *t, const char *d, void *ud) {
    UNUSED(t);
    UNUSED(d);
    ((SaxLog *)ud)->pis++;
    return true;
}

int test_sax_streaming(void) {

    const char *xml =
        "<?xml version=\"1.0\"?>"
        "<!-- c -->"
        "<?p d?>"
        "<a><b>hi</b><c/><![CDATA[x]]></a>";

    ov_xml_config cfg = ov_xml_config_default();
    cfg.options.include_comments = true;
    cfg.options.include_pi = true;

    ov_xml_sax_callbacks cb = {
        .on_declaration = sax_decl,
        .on_start_element = sax_start,
        .on_end_element = sax_end,
        .on_text = sax_text,
        .on_cdata = sax_cdata,
        .on_comment = sax_comment,
        .on_pi = sax_pi,
    };

    SaxLog log = {0};
    ov_xml_error err = {0};
    testrun(ov_xml_sax_parse(xml, strlen(xml), cfg, cb, &log, &err));
    testrun(1 == log.decls);
    testrun(3 == log.starts);
    testrun(3 == log.ends);
    testrun(1 == log.texts);
    testrun(1 == log.cdatas);
    testrun(1 == log.comments);
    testrun(1 == log.pis);

    /* Early abort from callback cleans up stack cleanly */
    SaxLog abort_log = {.abort_on_start = 2};
    testrun(!ov_xml_sax_parse(xml, strlen(xml), cfg, cb, &abort_log, &err));
    testrun(2 == abort_log.starts);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_security_and_well_formedness_errors(void) {

    ov_xml_config cfg = ov_xml_config_default();
    ov_xml_error err = {0};

    /* XXE / DOCTYPE / Billion Laughs MUST be rejected */
    const char *xxe =
        "<?xml version=\"1.0\"?>"
        "<!DOCTYPE foo [<!ENTITY xxe SYSTEM \"file:///etc/passwd\">]>"
        "<root>&xxe;</root>";
    testrun(NULL == ov_xml_parse(xxe, strlen(xxe), cfg, &err));
    testrun(OV_XML_ERR_DOCTYPE_FORBIDDEN == err.code);

    /* Tag mismatch */
    const char *mismatch = "<a><b></a></b>";
    testrun(NULL == ov_xml_parse(mismatch, strlen(mismatch), cfg, &err));
    testrun(OV_XML_ERR_TAG_MISMATCH == err.code);

    /* Unclosed tag */
    const char *unclosed = "<a><b>";
    testrun(NULL == ov_xml_parse(unclosed, strlen(unclosed), cfg, &err));
    testrun(OV_XML_ERR_UNEXPECTED_EOF == err.code);

    /* Duplicate attribute */
    const char *dup_attr = "<a x=\"1\" x=\"2\"/>";
    testrun(NULL == ov_xml_parse(dup_attr, strlen(dup_attr), cfg, &err));
    testrun(OV_XML_ERR_DUPLICATE_ATTRIBUTE == err.code);

    /* Multiple root elements */
    const char *two_roots = "<a/><b/>";
    testrun(NULL == ov_xml_parse(two_roots, strlen(two_roots), cfg, &err));
    testrun(OV_XML_ERR_SYNTAX == err.code);

    /* Forbidden '<' in attribute */
    const char *lt_attr = "<a x=\"1<2\"/>";
    testrun(NULL == ov_xml_parse(lt_attr, strlen(lt_attr), cfg, &err));
    testrun(OV_XML_ERR_SYNTAX == err.code);

    /* Forbidden '--' in comment */
    const char *bad_comment = "<a><!-- bad -- comment --></a>";
    testrun(NULL == ov_xml_parse(bad_comment, strlen(bad_comment), cfg, &err));
    testrun(OV_XML_ERR_SYNTAX == err.code);

    /* Forbidden ']]>' in text */
    const char *bad_text = "<a>hello]]>world</a>";
    testrun(NULL == ov_xml_parse(bad_text, strlen(bad_text), cfg, &err));
    testrun(OV_XML_ERR_SYNTAX == err.code);

    /* Illegal character references (NUL, surrogate, control char) */
    const char *nul_ref = "<a>&#0;</a>";
    testrun(NULL == ov_xml_parse(nul_ref, strlen(nul_ref), cfg, &err));
    testrun(OV_XML_ERR_INVALID_CHAR == err.code);

    const char *surr_ref = "<a>&#xD800;</a>";
    testrun(NULL == ov_xml_parse(surr_ref, strlen(surr_ref), cfg, &err));
    testrun(OV_XML_ERR_INVALID_CHAR == err.code);

    const char *ctrl_ref = "<a>&#x1F;</a>";
    testrun(NULL == ov_xml_parse(ctrl_ref, strlen(ctrl_ref), cfg, &err));
    testrun(OV_XML_ERR_INVALID_CHAR == err.code);

    /* Unknown entity */
    const char *unk_ent = "<a>&unknown;</a>";
    testrun(NULL == ov_xml_parse(unk_ent, strlen(unk_ent), cfg, &err));
    testrun(OV_XML_ERR_INVALID_ENTITY == err.code);

    /* Invalid UTF-8 */
    const char bad_utf8[] = {'<', 'a', '>', (char)0xFF, '<', '/', 'a', '>'};
    testrun(NULL == ov_xml_parse(bad_utf8, sizeof(bad_utf8), cfg, &err));
    testrun(OV_XML_ERR_UTF8 == err.code);

    /* Embedded NUL byte */
    const char nul_byte[] = {'<', 'a', '>', '\0', '<', '/', 'a', '>'};
    testrun(NULL == ov_xml_parse(nul_byte, sizeof(nul_byte), cfg, &err));
    testrun(OV_XML_ERR_INVALID_CHAR == err.code);

    /* XML declaration not at beginning */
    const char *late_decl = " <?xml version=\"1.0\"?><a/>";
    testrun(NULL == ov_xml_parse(late_decl, strlen(late_decl), cfg, &err));
    testrun(OV_XML_ERR_SYNTAX == err.code);

    /* Unsupported encoding */
    const char *bad_enc = "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><a/>";
    testrun(NULL == ov_xml_parse(bad_enc, strlen(bad_enc), cfg, &err));
    testrun(OV_XML_ERR_SYNTAX == err.code);

    /* Nesting depth limit */
    ov_xml_config tight = ov_xml_config_default();
    tight.limits.max_depth = 3;
    const char *deep = "<a><b><c><d/></c></b></a>";
    testrun(NULL == ov_xml_parse(deep, strlen(deep), tight, &err));
    testrun(OV_XML_ERR_LIMIT_EXCEEDED == err.code);

    /* Node count limit */
    tight = ov_xml_config_default();
    tight.limits.max_nodes = 2;
    const char *many = "<a><b/><c/></a>";
    testrun(NULL == ov_xml_parse(many, strlen(many), tight, &err));
    testrun(OV_XML_ERR_LIMIT_EXCEEDED == err.code);

    /* Attribute limit */
    tight = ov_xml_config_default();
    tight.limits.max_attributes = 2;
    const char *attrs = "<a x=\"1\" y=\"2\" z=\"3\"/>";
    testrun(NULL == ov_xml_parse(attrs, strlen(attrs), tight, &err));
    testrun(OV_XML_ERR_LIMIT_EXCEEDED == err.code);

    /* Truncated start tag after trailing whitespace (ASan regression) */
    const char *trunc_ws = "<a ";
    testrun(NULL == ov_xml_parse(trunc_ws, strlen(trunc_ws), cfg, &err));
    testrun(OV_XML_ERR_UNEXPECTED_EOF == err.code);

    /* Line and column tracking */
    const char *multiline = "<root>\n  <ok/>\n  <bad></wrong>\n</root>";
    testrun(NULL == ov_xml_parse(multiline, strlen(multiline), cfg, &err));
    testrun(OV_XML_ERR_TAG_MISMATCH == err.code);
    testrun(3 == err.line);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_long_strings_copy(void) {

    /* Values and names longer than OV_STRING_DEFAULT_SIZE (255) must survive
     * ov_xml_node_copy and ov_xml_element_text */
    char text[2000];
    memset(text, 'x', sizeof(text) - 1);
    text[sizeof(text) - 1] = 0;

    char name[400];
    memset(name, 'n', sizeof(name) - 1);
    name[sizeof(name) - 1] = 0;

    static char xml[16384];
    snprintf(xml, sizeof(xml),
             "<%s a='%s'><t>%s</t><![CDATA[%s]]><!--%s--><?p %s?></%s>",
             name, text, text, text, text, text, name);

    ov_xml_config cfg = ov_xml_config_default();
    cfg.options.include_comments = true;
    cfg.options.include_pi = true;

    ov_xml_error err = {0};
    ov_xml_node *doc = ov_xml_parse(xml, strlen(xml), cfg, &err);
    testrun(doc);

    ov_xml_node *copy = ov_xml_node_copy(doc);
    testrun(copy);

    char *a = ov_xml_encode(doc);
    char *b = ov_xml_encode(copy);
    testrun(a && b);
    testrun(0 == strcmp(a, b));
    free(a);
    free(b);

    ov_xml_node *root = ov_xml_document_root(copy);
    testrun(0 == strcmp(name, ov_xml_node_get_name(root)));
    testrun(0 == strcmp(text, ov_xml_element_get_attribute(root, "a")));

    ov_xml_node *t = ov_xml_element_find_child(root, "t");
    char *txt = ov_xml_element_text(ov_xml_node_first_child(t));
    testrun(txt);
    testrun(0 == strcmp(text, txt));
    free(txt);

    copy = ov_xml_node_free(copy);
    doc = ov_xml_node_free(doc);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_whitespace_handling(void) {

    const char *xml = "<p><b>a</b> <i>b</i><c> </c><d>&#32;</d>"
                      "<e>\n  <f/>\n</e></p>";

    /* Default: all whitespace is kept (XML 1.0 2.10) */
    ov_xml_config cfg = ov_xml_config_default();
    testrun(cfg.options.preserve_whitespace);

    ov_xml_node *doc = ov_xml_parse(xml, strlen(xml), cfg, NULL);
    testrun(doc);
    char *out = ov_xml_encode(doc);
    testrun(out);
    testrun(0 == strcmp("<p><b>a</b> <i>b</i><c> </c><d> </d>"
                        "<e>\n  <f/>\n</e></p>",
                        out));
    free(out);
    doc = ov_xml_node_free(doc);

    /* Stripping drops indentation only: the whole content of an element
     * and whitespace from character references stay */
    cfg.options.preserve_whitespace = false;
    doc = ov_xml_parse(xml, strlen(xml), cfg, NULL);
    testrun(doc);
    out = ov_xml_encode(doc);
    testrun(out);
    testrun(0 ==
            strcmp("<p><b>a</b><i>b</i><c> </c><d> </d><e><f/></e></p>", out));
    free(out);
    doc = ov_xml_node_free(doc);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool count_attr_cb(const char *n, const char *v, void *data) {
    (void)n;
    (void)v;
    ++*(size_t *)data;
    return true;
}

int test_attribute_limits_and_index(void) {

    /* Attributes count against max_nodes */
    ov_xml_config cfg = ov_xml_config_default();
    cfg.limits.max_nodes = 10;

    ov_xml_error err = {0};
    const char *small = "<r a='1' b='2' c='3'/>";
    ov_xml_node *doc = ov_xml_parse(small, strlen(small), cfg, &err);
    testrun(doc);
    doc = ov_xml_node_free(doc);

    const char *many = "<r a='' b='' c='' d='' e='' f='' g='' h='' i='' "
                       "j='' k=''/>";
    testrun(NULL == ov_xml_parse(many, strlen(many), cfg, &err));
    testrun(OV_XML_ERR_LIMIT_EXCEEDED == err.code);

    /* Lookup, replace and delete below and above the hash index threshold */
    ov_xml_node *e = ov_xml_element_create("e");
    testrun(e);

    char name[16];
    char value[16];
    for (size_t i = 0; i < 40; i++) {
        snprintf(name, sizeof(name), "a%zu", i);
        snprintf(value, sizeof(value), "%zu", i);
        testrun(ov_xml_element_set_attribute(e, name, value));

        for (size_t j = 0; j <= i; j++) {
            snprintf(name, sizeof(name), "a%zu", j);
            snprintf(value, sizeof(value), "%zu", j);
            testrun(0 == strcmp(value, ov_xml_element_get_attribute(e, name)));
        }
    }

    testrun(40 == ov_xml_element_attribute_count(e));
    testrun(ov_xml_element_set_attribute(e, "a3", "x"));
    testrun(0 == strcmp("x", ov_xml_element_get_attribute(e, "a3")));
    testrun(40 == ov_xml_element_attribute_count(e));
    testrun(ov_xml_element_del_attribute(e, "a3"));
    testrun(!ov_xml_element_has_attribute(e, "a3"));
    testrun(!ov_xml_element_del_attribute(e, "a3"));
    testrun(39 == ov_xml_element_attribute_count(e));

    size_t counted = 0;
    testrun(ov_xml_element_for_each_attribute(e, &counted, count_attr_cb));
    testrun(39 == counted);

    ov_xml_node *small_e = ov_xml_element_create("s");
    testrun(ov_xml_element_set_attribute(small_e, "x", "1"));
    testrun(ov_xml_element_set_attribute(small_e, "y", "2"));
    testrun(ov_xml_element_del_attribute(small_e, "x"));
    testrun(NULL == ov_xml_element_get_attribute(small_e, "x"));
    testrun(0 == strcmp("2", ov_xml_element_get_attribute(small_e, "y")));

    small_e = ov_xml_node_free(small_e);
    e = ov_xml_node_free(e);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_api_cannot_break_wellformedness(void) {

    ov_xml_node *doc = ov_xml_document_create();
    testrun(doc);
    testrun(ov_xml_node_append_child(doc, ov_xml_element_create("r")));

    /* The declaration is serialized verbatim, so it is validated */
    testrun(!ov_xml_document_set_declaration(doc, "1.0\"?><evil/><!--",
                                             "UTF-8", -1));
    testrun(!ov_xml_document_set_declaration(doc, "2.0", NULL, -1));
    testrun(!ov_xml_document_set_declaration(doc, "1.", NULL, -1));
    testrun(!ov_xml_document_set_declaration(doc, "1.0", "x\"?><e/>", -1));
    testrun(!ov_xml_document_set_declaration(doc, "1.0", "ISO-8859-1", -1));
    testrun(ov_xml_document_set_declaration(doc, "1.0", "UTF-8", 1));
    testrun(ov_xml_document_set_declaration(doc, "1.1", NULL, -1));

    /* No character data or CDATA outside the root element */
    ov_xml_node *text = ov_xml_text_create("x<y");
    testrun(!ov_xml_node_append_child(doc, text));
    text = ov_xml_node_free(text);
    ov_xml_node *cdata = ov_xml_cdata_create("c");
    testrun(!ov_xml_node_append_child(doc, cdata));
    cdata = ov_xml_node_free(cdata);
    testrun(ov_xml_node_append_child(doc, ov_xml_comment_create("c")));
    testrun(ov_xml_node_append_child(doc, ov_xml_pi_create("p", "d")));

    char *out = ov_xml_encode(doc);
    testrun(out);
    ov_xml_node *again = ov_xml_decode(out);
    testrun(again);
    again = ov_xml_node_free(again);
    free(out);

    doc = ov_xml_node_free(doc);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_large_text_linear(void) {

    /* Byte-wise appends must not reallocate per byte */
    size_t size = 4u * 1024u * 1024u;
    char *xml = calloc(1, size + 16);
    testrun(xml);
    memcpy(xml, "<r>", 3);
    memset(xml + 3, 'x', size);
    memcpy(xml + 3 + size, "</r>", 4);

    ov_xml_node *doc = ov_xml_parse(xml, size + 7, ov_xml_config_default(),
                                    NULL);
    testrun(doc);
    char *txt = ov_xml_element_text(ov_xml_document_root(doc));
    testrun(txt);
    testrun(size == strlen(txt));
    free(txt);

    char *out = ov_xml_encode(doc);
    testrun(out);
    testrun(size + 7 == strlen(out));
    free(out);

    doc = ov_xml_node_free(doc);
    free(xml);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_edge_cases_and_limits(void) {

    /* Deep nesting beyond max_depth must fail cleanly */
    ov_xml_config cfg = ov_xml_config_default();
    cfg.limits.max_depth = 4;
    ov_xml_error err = {0};

    const char *too_deep = "<a><b><c><d><e/></d></c></b></a>";
    testrun(NULL == ov_xml_parse(too_deep, strlen(too_deep), cfg, &err));
    testrun(OV_XML_ERR_LIMIT_EXCEEDED == err.code);

    const char *ok_depth = "<a><b><c><d/></c></b></a>";
    ov_xml_node *doc = ov_xml_parse(ok_depth, strlen(ok_depth), cfg, &err);
    testrun(doc);
    doc = ov_xml_node_free(doc);

    /* max_nodes limit enforced */
    cfg = ov_xml_config_default();
    cfg.limits.max_nodes = 3;
    const char *too_many = "<r><a/><b/><c/><d/></r>";
    testrun(NULL == ov_xml_parse(too_many, strlen(too_many), cfg, &err));
    testrun(OV_XML_ERR_LIMIT_EXCEEDED == err.code);

    /* Serializer roundtrip preserving comments, PI, CDATA, and special chars */
    cfg = ov_xml_config_default();
    cfg.options.include_comments = true;
    cfg.options.include_pi = true;
    const char *rich =
        "<?pi data?><!-- note --><root a=\"1&amp;2&lt;3\"><![CDATA[x<y>z]]>a&amp;b</root>";
    doc = ov_xml_parse(rich, strlen(rich), cfg, &err);
    testrun(doc);
    char *encoded = ov_xml_encode(doc);
    testrun(encoded);
    ov_xml_node *reparsed = ov_xml_parse(encoded, strlen(encoded), cfg, &err);
    testrun(reparsed);
    char *t1 = ov_xml_element_text(ov_xml_document_root(doc));
    char *t2 = ov_xml_element_text(ov_xml_document_root(reparsed));
    testrun(t1 && t2 && 0 == strcmp(t1, t2));
    free(t1);
    free(t2);
    free(encoded);
    doc = ov_xml_node_free(doc);
    reparsed = ov_xml_node_free(reparsed);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_pretty_and_stream_serializer(void) {

    ov_xml_config cfg = ov_xml_config_default();
    ov_xml_error err = {0};

    const char *src =
        "<root xmlns:a=\"urn:a\" id=\"1\"><a:item k=\"v&amp;1\">hello &lt;world&gt;</a:item>"
        "<empty/><mixed>pre<b>mid</b>post</mixed></root>";

    ov_xml_node *doc = ov_xml_parse(src, strlen(src), cfg, &err);
    testrun(doc);
    testrun(ov_xml_document_set_declaration(doc, "1.0", "UTF-8", 1));

    char *pretty = ov_xml_encode_pretty(doc, 4);
    testrun(pretty);
    testrun(NULL != strstr(pretty, "<?xml version=\"1.0\" encoding=\"UTF-8\""));
    testrun(NULL != strstr(pretty, "    <a:item"));

    /* Pretty-printed XML must re-parse cleanly with identical root/child names */
    ov_xml_node *doc2 = ov_xml_parse(pretty, strlen(pretty), cfg, &err);
    testrun(doc2);
    ov_xml_node *r1 = ov_xml_document_root(doc);
    ov_xml_node *r2 = ov_xml_document_root(doc2);
    testrun(r1 && r2);
    testrun(0 == strcmp(ov_xml_node_get_name(r1), ov_xml_node_get_name(r2)));
    testrun(0 == strcmp("1", ov_xml_element_get_attribute(r2, "id")));

    /* Clone + subtree equality */
    ov_xml_node *cloned = ov_xml_node_copy(doc);
    testrun(cloned);
    char *enc1 = ov_xml_encode(doc);
    char *enc2 = ov_xml_encode(cloned);
    testrun(enc1 && enc2 && 0 == strcmp(enc1, enc2));

    free(enc1);
    free(enc2);
    free(pretty);
    ov_xml_node_free(cloned);
    ov_xml_node_free(doc2);
    ov_xml_node_free(doc);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_error_locations_and_rejections(void) {

    ov_xml_config cfg = ov_xml_config_default();
    ov_xml_error err = {0};

    /* Multiline error must report accurate line > 1 */
    const char *bad_multiline = "<root>\n  <a>\n    <b>\n  </a>\n</root>";
    testrun(NULL == ov_xml_parse(bad_multiline, strlen(bad_multiline), cfg, &err));
    testrun(OV_XML_OK != err.code);
    testrun(err.line >= 3);

    /* DOCTYPE / XXE forbidden */
    const char *xxe = "<!DOCTYPE r [<!ENTITY x SYSTEM \"file:///etc/passwd\">]><r>&x;</r>";
    testrun(NULL == ov_xml_parse(xxe, strlen(xxe), cfg, &err));
    testrun(OV_XML_ERR_DOCTYPE_FORBIDDEN == err.code);

    /* Attribute value containing raw '<' or '&' must fail */
    const char *bad_attr1 = "<r a=\"x<y\"/>";
    const char *bad_attr2 = "<r a=\"x&y\"/>";
    testrun(NULL == ov_xml_parse(bad_attr1, strlen(bad_attr1), cfg, &err));
    testrun(NULL == ov_xml_parse(bad_attr2, strlen(bad_attr2), cfg, &err));

    /* Invalid surrogate / out-of-range char refs */
    const char *bad_ref1 = "<r>&#xD800;</r>";
    const char *bad_ref2 = "<r>&#x110000;</r>";
    const char *bad_ref3 = "<r>&#0;</r>";
    testrun(NULL == ov_xml_parse(bad_ref1, strlen(bad_ref1), cfg, &err));
    testrun(NULL == ov_xml_parse(bad_ref2, strlen(bad_ref2), cfg, &err));
    testrun(NULL == ov_xml_parse(bad_ref3, strlen(bad_ref3), cfg, &err));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_basic_parse_and_dom);
    testrun_test(test_entities_charrefs_and_utf8);
    testrun_test(test_line_endings_and_attr_normalization);
    testrun_test(test_cdata_comments_pi_and_whitespace);
    testrun_test(test_namespaces_and_queries);
    testrun_test(test_dom_manipulation_and_copy);
    testrun_test(test_serializer_roundtrip_and_file_io);
    testrun_test(test_sax_streaming);
    testrun_test(test_security_and_well_formedness_errors);
    testrun_test(test_long_strings_copy);
    testrun_test(test_whitespace_handling);
    testrun_test(test_attribute_limits_and_index);
    testrun_test(test_api_cannot_break_wellformedness);
    testrun_test(test_large_text_linear);
    testrun_test(test_edge_cases_and_limits);
    testrun_test(test_pretty_and_stream_serializer);
    testrun_test(test_error_locations_and_rejections);

    return testrun_counter;
}

testrun_run(all_tests);
