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
        @file           ov_value_yaml_decode_test.c
        @author         Markus Töpfer

        @date           2026-12-10

        @ingroup        ov_value

        @brief          Unit tests of the YAML 1.2 decoder
                        (ov_value_yaml_decode.c): block and flow
                        collections, anchors, aliases, merge keys, tags,
                        directives, documents and streams, limits and error
                        reports.

                        Decoded trees are compared as text which carries the
                        type of every node (see sig). The forms of the
                        scalars themselves are covered in
                        ov_value_yaml_scalar_test.c.

        ------------------------------------------------------------------------
*/
#include "ov_value_yaml_decode.c"

#include <ov_test/testrun.h>

#include <fcntl.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

/* Exact text of a value tree, types included (ov_value_equals takes 1 and
 * 1.0 as equal, JSON writes both as 1):
 *   ~ null, T/F bool, i<n> int, d<%.17g> double (dinf, d-inf, dnan),
 *   "..." string (\" \\ and \xHH for bytes outside 0x20..0x7e),
 *   b<hex> bytes, [a,b] array, {"k":v} object in insertion order */
static bool sig_bytes(ov_buffer *b, const char *s, size_t n) {
    return (0 == n) || ov_buffer_push(b, (void *)s, n);
}

static bool sig_text(ov_buffer *b, const char *s, size_t n) {
    if (!sig_bytes(b, "\"", 1))
        return false;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = (uint8_t)s[i];
        char esc[8] = {0};
        if (c == '"' || c == '\\')
            snprintf(esc, sizeof(esc), "\\%c", c);
        else if (c < 0x20 || c > 0x7e)
            snprintf(esc, sizeof(esc), "\\x%02X", c);
        else
            snprintf(esc, sizeof(esc), "%c", c);
        if (!sig_bytes(b, esc, strlen(esc)))
            return false;
    }
    return sig_bytes(b, "\"", 1);
}

static bool sig_value(ov_buffer *b, const ov_value *v) {
    char num[64] = {0};
    if (!ov_value_cast(v))
        return sig_bytes(b, "?", 1);
    switch (v->type) {
    case OV_VALUE_NULL:
        return sig_bytes(b, "~", 1);
    case OV_VALUE_BOOL:
        return sig_bytes(b, v->as.boolean ? "T" : "F", 1);
    case OV_VALUE_INT:
        snprintf(num, sizeof(num), "i%" PRId64, v->as.i64);
        return sig_bytes(b, num, strlen(num));
    case OV_VALUE_DOUBLE:
        if (isnan(v->as.f64))
            snprintf(num, sizeof(num), "dnan");
        else if (isinf(v->as.f64))
            snprintf(num, sizeof(num), "%s", v->as.f64 < 0 ? "d-inf" : "dinf");
        else
            snprintf(num, sizeof(num), "d%.17g", v->as.f64);
        return sig_bytes(b, num, strlen(num));
    case OV_VALUE_STRING:
        return sig_text(b, ov_value_get_string(v), v->size);
    case OV_VALUE_BYTES:
        if (!sig_bytes(b, "b", 1))
            return false;
        for (uint32_t i = 0; i < v->size; i++) {
            snprintf(num, sizeof(num), "%02x", v->as.heap.data[i]);
            if (!sig_bytes(b, num, 2))
                return false;
        }
        return true;
    case OV_VALUE_ARRAY:
        if (!sig_bytes(b, "[", 1))
            return false;
        for (uint32_t i = 0; i < v->size; i++) {
            if (i > 0 && !sig_bytes(b, ",", 1))
                return false;
            if (!sig_value(b, v->as.arr.items[i]))
                return false;
        }
        return sig_bytes(b, "]", 1);
    case OV_VALUE_OBJECT:
        if (!sig_bytes(b, "{", 1))
            return false;
        for (uint32_t i = 0; i < v->size; i++) {
            const OvValueEntry *e = &v->as.obj.entries[i];
            if (i > 0 && !sig_bytes(b, ",", 1))
                return false;
            if (!sig_text(b, e->key, e->key_len) || !sig_bytes(b, ":", 1) ||
                !sig_value(b, e->val))
                return false;
        }
        return sig_bytes(b, "}", 1);
    default:
        return sig_bytes(b, "?", 1);
    }
}

/* caller frees */
static char *sig(const ov_value *v) {
    ov_buffer *b = ov_buffer_create(128);
    char *out = NULL;
    if (b && sig_value(b, v) && (out = calloc(1, b->length + 1u)))
        memcpy(out, b->start, b->length);
    ov_buffer_free(b);
    return out;
}

/*----------------------------------------------------------------------------*/

#define COUNT(table) (sizeof(table) / sizeof(table[0]))

typedef struct yaml_good {
    const char *in;
    const char *out;
} yaml_good;

typedef struct yaml_bad {
    const char *in;
    ov_value_error_code code;
} yaml_bad;

typedef ov_value *(*yaml_parse_function)(const char *, size_t, ov_value_config,
                                         ov_value_error *);

static bool decodes_with(yaml_parse_function parse, const char *in, size_t n,
                         ov_value_config cfg, const char *out) {

    ov_value_error err = {0};
    ov_value *v = parse(in, n, cfg, &err);
    char *s = v ? sig(v) : NULL;
    bool ok = (NULL != s) && (0 == strcmp(s, out)) && (OV_VALUE_OK == err.code);
    if (!ok)
        fprintf(stderr, "\tinput <%.*s>\n\texpect %s\n\tgot    %s (%d: %s)\n",
                (int)n, in, out, s ? s : "(null)", (int)err.code, err.message);
    free(s);
    ov_value_free(v);
    return ok;
}

static bool fails_with(yaml_parse_function parse, const char *in, size_t n,
                       ov_value_config cfg, ov_value_error_code code,
                       size_t line, size_t column) {

    ov_value_error err = {0};
    ov_value *v = parse(in, n, cfg, &err);
    bool ok = (NULL == v) && (code == err.code) && (0 != err.message[0]) &&
              (err.line >= 1) && (err.column >= 1) && (err.offset <= n) &&
              (0 == line || line == err.line) &&
              (0 == column || column == err.column);
    if (!ok)
        fprintf(stderr,
                "\tinput <%.*s>\n\texpect error %d at %zu:%zu\n"
                "\tgot    %s %d at %zu:%zu (%s)\n",
                (int)n, in, (int)code, line, column, v ? "a value," : "error",
                (int)err.code, err.line, err.column, err.message);
    ov_value_free(v);
    return ok;
}

/* one document */
static bool decodes(const char *in, const char *out) {
    return decodes_with(ov_value_yaml_parse, in, strlen(in),
                        ov_value_config_default(), out);
}

static bool decodes_cfg(const char *in, ov_value_config cfg, const char *out) {
    return decodes_with(ov_value_yaml_parse, in, strlen(in), cfg, out);
}

static bool fails(const char *in, ov_value_error_code code) {
    return fails_with(ov_value_yaml_parse, in, strlen(in),
                      ov_value_config_default(), code, 0, 0);
}

static bool fails_at(const char *in, ov_value_error_code code, size_t line,
                     size_t column) {
    return fails_with(ov_value_yaml_parse, in, strlen(in),
                      ov_value_config_default(), code, line, column);
}

static bool limit_hit(const char *in, ov_value_config cfg) {
    return fails_with(ov_value_yaml_parse, in, strlen(in), cfg,
                      OV_VALUE_ERR_LIMIT_EXCEEDED, 0, 0);
}

/* a stream of documents */
static bool stream_decodes(const char *in, const char *out) {
    return decodes_with(ov_value_yaml_parse_stream, in, strlen(in),
                        ov_value_config_default(), out);
}

static bool stream_fails(const char *in, ov_value_error_code code) {
    return fails_with(ov_value_yaml_parse_stream, in, strlen(in),
                      ov_value_config_default(), code, 0, 0);
}

static bool all_decode(const yaml_good *t, size_t count) {
    bool ok = true;
    for (size_t i = 0; i < count; i++)
        if (!decodes(t[i].in, t[i].out))
            ok = false;
    return ok;
}

static bool all_fail(const yaml_bad *t, size_t count) {
    bool ok = true;
    for (size_t i = 0; i < count; i++)
        if (!fails(t[i].in, t[i].code))
            ok = false;
    return ok;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ARGUMENTS
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_value_yaml_parse_arguments(void) {

    ov_value_config cfg = ov_value_config_default();
    ov_value_error err;

    static const yaml_parse_function parse[] = {ov_value_yaml_parse,
                                                ov_value_yaml_parse_stream};

    for (size_t i = 0; i < COUNT(parse); i++) {

        /* no buffer */
        memset(&err, 0xff, sizeof(err));
        testrun(NULL == parse[i](NULL, 5, cfg, &err));
        testrun(OV_VALUE_ERR_INVALID_ARG == err.code);
        testrun(1 == err.line && 1 == err.column && 0 == err.offset);
        testrun(0 != err.message[0]);
        testrun(NULL == parse[i](NULL, 5, cfg, NULL));

        /* err is optional, and reset when given */
        testrun(NULL == parse[i]("[", 1, cfg, NULL));
        memset(&err, 0xff, sizeof(err));
        ov_value *v = parse[i]("a: 1", 4, cfg, &err);
        testrun(v);
        testrun(OV_VALUE_OK == err.code && 0 == err.offset && 0 == err.line &&
                0 == err.column && 0 == err.message[0]);
        v = ov_value_free(v);
    }

    /* nothing to read: the document is null, the stream has no document */
    testrun(decodes_with(ov_value_yaml_parse, NULL, 0, cfg, "~"));
    testrun(decodes_with(ov_value_yaml_parse, "a: 1", 0, cfg, "~"));
    testrun(decodes_with(ov_value_yaml_parse_stream, NULL, 0, cfg, "[]"));
    testrun(decodes_with(ov_value_yaml_parse_stream, "a: 1", 0, cfg, "[]"));

    /* the size counts, not a terminating zero */
    testrun(
        decodes_with(ov_value_yaml_parse, "a: 12345", 5, cfg, "{\"a\":i12}"));

    /* a config of zeros selects the default limits; its options are off */
    testrun(decodes_with(ov_value_yaml_parse, "a: [[1]]", 8,
                         (ov_value_config){0}, "{\"a\":[[i1]]}"));

    /* ov_value_yaml_decode */
    testrun(NULL == ov_value_yaml_decode(NULL));
    testrun(NULL == ov_value_yaml_decode("["));
    testrun(NULL == ov_value_yaml_decode("a: 1\na: 2"));
    ov_value *v = ov_value_yaml_decode("");
    testrun(ov_value_is_null(v));
    v = ov_value_free(v);
    v = ov_value_yaml_decode("a: 1\nb:\n  - x\n  - <<: {c: 2}\n");
    char *s = sig(v);
    testrun(s && 0 == strcmp(s, "{\"a\":i1,\"b\":[\"x\",{\"c\":i2}]}"));
    free(s);
    v = ov_value_free(v);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      SCALAR DOCUMENTS
 *
 *      ------------------------------------------------------------------------
 */

int test_yaml_scalar_documents(void) {

    static const yaml_good good[] = {
        {"", "~"},
        {"\n\n", "~"},
        {"   ", "~"},
        {"# comment", "~"},
        {"~", "~"},
        {"null", "~"},
        {"true", "T"},
        {"False", "F"},
        {"42", "i42"},
        {"-17", "i-17"},
        {"0x1F", "i31"},
        {"0o17", "i15"},
        {"1.5", "d1.5"},
        {"1e3", "d1000"},
        {"abc", "\"abc\""},
        {"a b c", "\"a b c\""},
        {"yes", "\"yes\""},
        {"\"42\"", "\"42\""},
        {"'true'", "\"true\""},
        {"\"\"", "\"\""},
        {"''", "\"\""},
        {"\"a\\tb\\u00e9\"", "\"a\\x09b\\xC3\\xA9\""},
        {"'it''s'", "\"it's\""},
        {"abc\n", "\"abc\""},
        {"  abc  \n", "\"abc\""},
        {"abc # comment\n", "\"abc\""},
        {"\"abc\" # comment\n", "\"abc\""},
        {"# c\n\nabc\n\n# c\n", "\"abc\""},
        /* multi-line scalars */
        {"word1\nword2\n", "\"word1 word2\""},
        {"word1\n\nword2\n", "\"word1\\x0Aword2\""},
        {"\"a\n  b\"", "\"a b\""},
        {"'a\n\n  b'", "\"a\\x0Ab\""},
        {"|\n a\n b\n", "\"a\\x0Ab\\x0A\""},
        {"|-\n a\n b\n", "\"a\\x0Ab\""},
        {"|+\n a\n\n", "\"a\\x0A\\x0A\""},
        {">\n a\n b\n", "\"a b\\x0A\""},
        {"|\nx\n", "\"x\\x0A\""},
        /* at the top the content needs no indentation: the tab is text */
        {"|\n\ta\n", "\"\\x09a\\x0A\""},
        {"--- |\n text\n", "\"text\\x0A\""},
        /* an indentation indicator counts from the parent, -1 at the top
         * (YAML 1.2.2: 8.1.1.1 and [211] l-bare-document) */
        {"|1\n ab\n", "\" ab\\x0A\""},
        {"|2\n  ab\n", "\" ab\\x0A\""},
        {"--- |2\n ab\n", "\"ab\\x0A\""},
        {"--- >-\n a\n b\n", "\"a b\""},
        /* block scalars are strings, whatever they hold */
        {"|\n 42\n", "\"42\\x0A\""},
        {"|-\n 42\n", "\"42\""},
        {"|-\n true\n", "\"true\""},
        {">-\n ~\n", "\"~\""},
        /* CR and CRLF are line breaks */
        {"a: 1\r\nb: 2\r\n", "{\"a\":i1,\"b\":i2}"},
        {"a: 1\rb: 2\r", "{\"a\":i1,\"b\":i2}"},
        {"- |\r\n  x\r\n- y\r\n", "[\"x\\x0A\",\"y\"]"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const yaml_bad bad[] = {
        {"\"abc", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"'abc", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"\"a\\qb\"", OV_VALUE_ERR_INVALID_ESCAPE},
        {"\"a\"b\"", OV_VALUE_ERR_SYNTAX},
        {"'a'b'", OV_VALUE_ERR_SYNTAX},
        {"\"a\" b", OV_VALUE_ERR_SYNTAX},
        {"\"a\"#c", OV_VALUE_ERR_SYNTAX},
        {"\"a\n---\nb\"", OV_VALUE_ERR_SYNTAX},
        {"@abc", OV_VALUE_ERR_SYNTAX},
        {"`abc", OV_VALUE_ERR_SYNTAX},
        {"%abc", OV_VALUE_ERR_SYNTAX},
        {"|x\n a\n", OV_VALUE_ERR_SYNTAX},
        {">0\n a\n", OV_VALUE_ERR_SYNTAX},
    };
    testrun(all_fail(bad, COUNT(bad)));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      BLOCK COLLECTIONS
 *
 *      ------------------------------------------------------------------------
 */

int test_yaml_block_mappings(void) {

    static const yaml_good good[] = {
        {"a: 1", "{\"a\":i1}"},
        {"a: 1\n", "{\"a\":i1}"},
        {"a: 1\nb: two\nc: 3.5\nd: true\ne: ~\nf:",
         "{\"a\":i1,\"b\":\"two\",\"c\":d3.5,\"d\":T,\"e\":~,\"f\":~}"},
        {"a:\n  b: 1\n  c:\n    d: 2\ne: 3",
         "{\"a\":{\"b\":i1,\"c\":{\"d\":i2}},\"e\":i3}"},
        {"a:\n b:\n  c:\n   d: 1\n", "{\"a\":{\"b\":{\"c\":{\"d\":i1}}}}"},
        {"a:\n        b: 1\n        c: 2\n", "{\"a\":{\"b\":i1,\"c\":i2}}"},
        /* the whole document may be indented */
        {"  a: 1\n  b: 2\n", "{\"a\":i1,\"b\":i2}"},
        /* values which are omitted are null */
        {"a:\nb:\n", "{\"a\":~,\"b\":~}"},
        {"a:\n  b:\n  c:\nd:\n", "{\"a\":{\"b\":~,\"c\":~},\"d\":~}"},
        {"a: # comment\nb: 1\n", "{\"a\":~,\"b\":i1}"},
        /* the value on the next line */
        {"a:\n  1\nb:\n  text\n", "{\"a\":i1,\"b\":\"text\"}"},
        {"a:\n  \"q\"\nb:\n  [1]\nc:\n  {d: 1}\n",
         "{\"a\":\"q\",\"b\":[i1],\"c\":{\"d\":i1}}"},
        {"a:  \n\n\n  b\n", "{\"a\":\"b\"}"},
        /* keys are strings, whatever they look like */
        {"1: a\n2.5: b\ntrue: c\n~: d\nnull: e\n",
         "{\"1\":\"a\",\"2.5\":\"b\",\"true\":\"c\",\"~\":\"d\",\"null\":"
         "\"e\"}"},
        {"key with spaces: v\n", "{\"key with spaces\":\"v\"}"},
        {"a.b-c_d/e: v\n", "{\"a.b-c_d/e\":\"v\"}"},
        {"\xc3\xa4: \xe2\x82\xac\n", "{\"\\xC3\\xA4\":\"\\xE2\\x82\\xAC\"}"},
        /* ':' is a part of a key if no blank follows it */
        {"a:b: c\n", "{\"a:b\":\"c\"}"},
        {"a::b: c\n", "{\"a::b\":\"c\"}"},
        {"http://x/y: z\n", "{\"http://x/y\":\"z\"}"},
        {"a: b:c\n", "{\"a\":\"b:c\"}"},
        {"a   : 1\n", "{\"a\":i1}"},
        {"a:\t1\n", "{\"a\":i1}"},
        {"a:    1\n", "{\"a\":i1}"},
        {"a#b: 1\n", "{\"a#b\":i1}"},
        /* quoted keys */
        {"\"a\": 1\n'b': 2\n", "{\"a\":i1,\"b\":i2}"},
        {"\"a b\": 1\n", "{\"a b\":i1}"},
        {"\"a: b\": 1\n", "{\"a: b\":i1}"},
        {"\"a\\nb\": 1\n", "{\"a\\x0Ab\":i1}"},
        {"'it''s': 1\n", "{\"it's\":i1}"},
        {"\"a\" : 1\n", "{\"a\":i1}"},
        {"\"\": 1\n", "{\"\":i1}"},
        {"'': 1\n", "{\"\":i1}"},
        {"\"# no comment\": 1\n", "{\"# no comment\":i1}"},
        /* an omitted key is the empty string */
        {": 1\n", "{\"\":i1}"},
        {"a: 1\n: 2\n", "{\"a\":i1,\"\":i2}"},
        /* values */
        {"a: b c d\n", "{\"a\":\"b c d\"}"},
        {"a: 'b: c'\n", "{\"a\":\"b: c\"}"},
        {"a: \"b # c\"\n", "{\"a\":\"b # c\"}"},
        {"a: b#c\n", "{\"a\":\"b#c\"}"},
        {"a: -1\nb: -x\nc: :x\nd: ?x\n",
         "{\"a\":i-1,\"b\":\"-x\",\"c\":\":x\",\"d\":\"?x\"}"},
        {"a: [1, 2]\nb: {c: 3}\n", "{\"a\":[i1,i2],\"b\":{\"c\":i3}}"},
        {"a: |\n  x\nb: >\n  y\n  z\nc: 1\n",
         "{\"a\":\"x\\x0A\",\"b\":\"y z\\x0A\",\"c\":i1}"},
        {"a: |\n  x\n\n\nb: 1\n", "{\"a\":\"x\\x0A\",\"b\":i1}"},
        {"a: |+\n  x\n\nb: 1\n", "{\"a\":\"x\\x0A\\x0A\",\"b\":i1}"},
        {"a: |\nb: 1\n", "{\"a\":\"\",\"b\":i1}"},
        {"a: |2\n   x\n  y\n", "{\"a\":\" x\\x0Ay\\x0A\"}"},
        {"a:\n  b: |\n    x\n  c: 1\n", "{\"a\":{\"b\":\"x\\x0A\",\"c\":i1}}"},
        /* multi-line plain and quoted values */
        {"a: word1\n  word2\nb: 1\n", "{\"a\":\"word1 word2\",\"b\":i1}"},
        {"a: word1\n  word2\n\n  word3\n", "{\"a\":\"word1 word2\\x0Aword3\"}"},
        {"a: \"x\n  y\"\nb: 'x\n\n  y'\n", "{\"a\":\"x y\",\"b\":\"x\\x0Ay\"}"},
        /* the order of the keys is kept */
        {"z: 1\ny: 2\nx: 3\na: 4\n", "{\"z\":i1,\"y\":i2,\"x\":i3,\"a\":i4}"},
        /* blank lines and comments between the entries */
        {"a: 1\n\n\nb: 2\n", "{\"a\":i1,\"b\":i2}"},
        {"# c1\na: 1 # c2\n# c3\n  # c4\nb: 2\n     # c5\n",
         "{\"a\":i1,\"b\":i2}"},
        {"a:\n  # c\n  b: 1\n# c\n  c: 2\n", "{\"a\":{\"b\":i1,\"c\":i2}}"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const yaml_bad bad[] = {
        /* a mapping cannot start behind a key */
        {"a: b: c\n", OV_VALUE_ERR_SYNTAX},
        {"a: b:\n", OV_VALUE_ERR_SYNTAX},
        {"- a: b: c\n", OV_VALUE_ERR_SYNTAX},
        {"a: - b\n", OV_VALUE_ERR_SYNTAX},
        /* wrong indentation */
        {"a: 1\n b: 2\n", OV_VALUE_ERR_SYNTAX},
        {"a: 1\n  b: 2\n", OV_VALUE_ERR_SYNTAX},
        {"  a: 1\nb: 2\n", OV_VALUE_ERR_SYNTAX},
        {"a:\n    b: 1\n  c: 2\n", OV_VALUE_ERR_INDENTATION},
        {"a:\n  b: 1\n    c: 2\n", OV_VALUE_ERR_SYNTAX},
        {"a:\n  b: 1\n c: 2\n", OV_VALUE_ERR_INDENTATION},
        /* no mapping entry */
        {"a: 1\nb\n", OV_VALUE_ERR_SYNTAX},
        {"a: 1\n- 2\n", OV_VALUE_ERR_SYNTAX},
        {"a: 1\n[b]\n", OV_VALUE_ERR_SYNTAX},
        {"a: w1\nw2\n", OV_VALUE_ERR_SYNTAX},
        /* a value is one node */
        {"a: 'x' 'y'\n", OV_VALUE_ERR_SYNTAX},
        {"a: \"x\" y\n", OV_VALUE_ERR_SYNTAX},
        {"a: [1] 2\n", OV_VALUE_ERR_SYNTAX},
        {"a: {b: 1} c\n", OV_VALUE_ERR_SYNTAX},
        /* a blank separates a quoted key from its value in block context */
        {"\"a\":1\n", OV_VALUE_ERR_SYNTAX},
        /* keys are scalars */
        {"[a]: 1\n", OV_VALUE_ERR_SYNTAX},
        {"{a: 1}: 2\n", OV_VALUE_ERR_SYNTAX},
        /* explicit keys are not supported */
        {"? a\n: 1\n", OV_VALUE_ERR_SYNTAX},
        {"? a\n", OV_VALUE_ERR_SYNTAX},
        {"? a: b\n", OV_VALUE_ERR_SYNTAX},
        {"?\ta: b\n", OV_VALUE_ERR_SYNTAX},
        {"- ? a: 1\n", OV_VALUE_ERR_SYNTAX},
        {"x:\n  ? a: 1\n", OV_VALUE_ERR_SYNTAX},
        {"x: 1\n? a: 1\n", OV_VALUE_ERR_SYNTAX},
        {"a: ? b\n", OV_VALUE_ERR_SYNTAX},
        /* comments inside of a multi-line plain scalar end it */
        {"a: word1 # c\n  word2\n", OV_VALUE_ERR_INDENTATION},
        {"a: word1\n  # c\n  word2\n", OV_VALUE_ERR_INDENTATION},
        /* quoted scalars continue on lines indented more than their key */
        {"a: \"x\ny\"\n", OV_VALUE_ERR_INDENTATION},
        {"a: 'x\ny'\n", OV_VALUE_ERR_INDENTATION},
        {"a: |\n  x\n y\n", OV_VALUE_ERR_INDENTATION},
        {"a: 'x\n", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a: @x\n", OV_VALUE_ERR_SYNTAX},
        {"a: `x\n", OV_VALUE_ERR_SYNTAX},
        {"a: %x\n", OV_VALUE_ERR_SYNTAX},
    };
    testrun(all_fail(bad, COUNT(bad)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_yaml_block_sequences(void) {

    static const yaml_good good[] = {
        {"- 1", "[i1]"},
        {"- 1\n- two\n- 3.5\n- true\n- ~\n- \"q\"\n",
         "[i1,\"two\",d3.5,T,~,\"q\"]"},
        {"  - 1\n  - 2\n", "[i1,i2]"},
        /* entries which are omitted are null */
        {"-", "[~]"},
        {"-\n", "[~]"},
        {"- \n-\n- # c\n", "[~,~,~]"},
        {"- 1\n-\n- 3\n", "[i1,~,i3]"},
        /* sequences in sequences */
        {"- - 1\n  - 2\n- - 3\n", "[[i1,i2],[i3]]"},
        {"-\n  - 1\n  - 2\n-\n  - 3\n", "[[i1,i2],[i3]]"},
        {"- - - - 1\n", "[[[[i1]]]]"},
        {"- - 1\n  - - 2\n    - 3\n  - 4\n- 5\n", "[[i1,[i2,i3],i4],i5]"},
        /* mappings in sequences */
        {"- a: 1\n  b: 2\n- c: 3\n", "[{\"a\":i1,\"b\":i2},{\"c\":i3}]"},
        {"-\n  a: 1\n  b: 2\n-\n  c: 3\n", "[{\"a\":i1,\"b\":i2},{\"c\":i3}]"},
        {"- a:\n    b: 1\n  c: 2\n", "[{\"a\":{\"b\":i1},\"c\":i2}]"},
        {"- a:\n  - 1\n  - 2\n", "[{\"a\":[i1,i2]}]"},
        {"-   a: 1\n    b: 2\n", "[{\"a\":i1,\"b\":i2}]"},
        /* sequences in mappings: indented or at the column of the key */
        {"a:\n  - 1\n  - 2\nb: 3\n", "{\"a\":[i1,i2],\"b\":i3}"},
        {"a:\n- 1\n- 2\nb: 3\n", "{\"a\":[i1,i2],\"b\":i3}"},
        {"a:\n- 1\nb:\n- 2\n", "{\"a\":[i1],\"b\":[i2]}"},
        {"a:\n  - b: 1\n    c: 2\n  - d\n",
         "{\"a\":[{\"b\":i1,\"c\":i2},\"d\"]}"},
        {"a:\n  b:\n  - 1\n  c: 2\n", "{\"a\":{\"b\":[i1],\"c\":i2}}"},
        /* other values as entries */
        {"- [1, 2]\n- {a: 1}\n- 'x'\n", "[[i1,i2],{\"a\":i1},\"x\"]"},
        {"- |\n  x\n- >\n  y\n  z\n- 1\n", "[\"x\\x0A\",\"y z\\x0A\",i1]"},
        {"- |\n x\n- 1\n", "[\"x\\x0A\",i1]"},
        {"- a\n  b\n- c\n", "[\"a b\",\"c\"]"},
        {"- -1\n- -x\n- --\n", "[i-1,\"-x\",\"--\"]"},
        {"-\t1\n", "[i1]"},
        {"-    1\n", "[i1]"},
        /* "- " on a line which continues a plain scalar is text */
        {"- 1\n - 2\n", "[\"1 - 2\"]"},
        {"- a\n\n- b\n# c\n- c\n", "[\"a\",\"b\",\"c\"]"},
        {"- 1 # c\n- 2\n", "[i1,i2]"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const yaml_bad bad[] = {
        {"- 1\na: 2\n", OV_VALUE_ERR_SYNTAX},
        {"- 1\n2\n", OV_VALUE_ERR_SYNTAX},
        {"  - 1\n- 2\n", OV_VALUE_ERR_SYNTAX},
        {"- a: 1\n b: 2\n", OV_VALUE_ERR_SYNTAX},
        {"a:\n  - 1\n - 2\n", OV_VALUE_ERR_INDENTATION},
        {"- [1] 2\n", OV_VALUE_ERR_SYNTAX},
        {"- 'x' y\n", OV_VALUE_ERR_SYNTAX},
        {"- a: - b\n", OV_VALUE_ERR_SYNTAX},
        {"- ? a\n", OV_VALUE_ERR_SYNTAX},
    };
    testrun(all_fail(bad, COUNT(bad)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_yaml_tabs_and_indentation(void) {

    /* tabs separate, they never indent */
    static const yaml_good good[] = {
        {"a:\t1\n", "{\"a\":i1}"},
        {"a: 1\t# c\n", "{\"a\":i1}"},
        {"a: \tx\t\n", "{\"a\":\"x\"}"},
        {"a: x\ty\n", "{\"a\":\"x\\x09y\"}"},
        {"-\t1\n", "[i1]"},
        {"a: \"x\ty\"\n", "{\"a\":\"x\\x09y\"}"},
        {"a: |\n  x\n  \ty\n", "{\"a\":\"x\\x0A\\x09y\\x0A\"}"},
        {"a: 1\n\t\nb: 2\n", "{\"a\":i1,\"b\":i2}"},
        {"a: 1\n\t# comment\nb: 2\n", "{\"a\":i1,\"b\":i2}"},
        {"[1,\t2]\t\n", "[i1,i2]"},
    };
    testrun(all_decode(good, COUNT(good)));

    testrun(fails_at("\ta: 1\n", OV_VALUE_ERR_INDENTATION, 1, 1));
    testrun(fails_at("a:\n\tb: 1\n", OV_VALUE_ERR_INDENTATION, 2, 1));
    testrun(fails_at("a:\n  b: 1\n\tc: 2\n", OV_VALUE_ERR_INDENTATION, 3, 1));
    testrun(fails_at("- a\n\t- b\n", OV_VALUE_ERR_INDENTATION, 2, 1));
    testrun(fails_at("a: |\n  x\n\ty\n", OV_VALUE_ERR_INDENTATION, 3, 1));
    testrun(fails_at("a: |\n\tx\n", OV_VALUE_ERR_INDENTATION, 2, 1));
    /* a tab between an indicator and a block collection */
    testrun(fails_at("-\t- 1\n", OV_VALUE_ERR_INDENTATION, 1, 3));
    testrun(fails_at("-\ta: 1\n", OV_VALUE_ERR_INDENTATION, 1, 3));
    testrun(fails_at("a:\t- 1\n", OV_VALUE_ERR_INDENTATION, 1, 4));
    testrun(fails_at("a:\tb: 1\n", OV_VALUE_ERR_INDENTATION, 1, 4));

    /* indentation of the lines of flow collections and quoted scalars */
    testrun(decodes("a: [1,\n 2]\n", "{\"a\":[i1,i2]}"));
    testrun(decodes("a: {b: 1,\n  c: 2}\n", "{\"a\":{\"b\":i1,\"c\":i2}}"));
    testrun(decodes("a:\n  b: [1,\n   2]\n", "{\"a\":{\"b\":[i1,i2]}}"));
    testrun(decodes("[\n1,\n2\n]\n", "[i1,i2]"));
    testrun(fails("a: [1,\n2]\n", OV_VALUE_ERR_INDENTATION));
    testrun(fails("a:\n  b: [1,\n  2]\n", OV_VALUE_ERR_INDENTATION));
    testrun(fails("a: {b: 1,\nc: 2}\n", OV_VALUE_ERR_INDENTATION));
    testrun(fails("- [1,\n2]\n", OV_VALUE_ERR_INDENTATION));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_yaml_comments(void) {

    static const yaml_good good[] = {
        {"# only a comment\n", "~"},
        {"#\n#\n", "~"},
        {"a: 1 # comment\n", "{\"a\":i1}"},
        {"a: 1 #\n", "{\"a\":i1}"},
        {"a: 1  \t # comment: with [indicators] {x} \"q\n", "{\"a\":i1}"},
        {"a: # comment\n  1\n", "{\"a\":i1}"},
        {"a: #c\n", "{\"a\":~}"},
        {"- # comment\n  1\n", "[i1]"},
        {"a: [1, 2] # c\n", "{\"a\":[i1,i2]}"},
        {"a: {b: 1} # c\n", "{\"a\":{\"b\":i1}}"},
        {"a: \"x\" # c\n", "{\"a\":\"x\"}"},
        {"a: 'x' # c\n", "{\"a\":\"x\"}"},
        {"a: | # c\n  x\n", "{\"a\":\"x\\x0A\"}"},
        {"[1, # c\n 2]\n", "[i1,i2]"},
        {"{a: 1, # c\n b: 2}\n", "{\"a\":i1,\"b\":i2}"},
        {"[ # c\n 1 # d\n , 2 # e\n ] # f\n", "[i1,i2]"},
        /* '#' without a blank before it is text */
        {"a: 1# no comment\n", "{\"a\":\"1# no comment\"}"},
        {"a: b#c\n", "{\"a\":\"b#c\"}"},
        {"a#b: c#d\n", "{\"a#b\":\"c#d\"}"},
        {"a: \"#x\"\nb: '#y'\n", "{\"a\":\"#x\",\"b\":\"#y\"}"},
        {"- a#b\n- '# c'\n", "[\"a#b\",\"# c\"]"},
        {"[a#b, c]\n", "[\"a#b\",\"c\"]"},
        /* inside of a block scalar '#' is text */
        {"a: |\n  x\n  # no comment\n", "{\"a\":\"x\\x0A# no comment\\x0A\"}"},
        {"a: |\n  x\n# comment\nb: 1\n", "{\"a\":\"x\\x0A\",\"b\":i1}"},
        {"# \xc3\xa4\na: 1\n", "{\"a\":i1}"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const yaml_bad bad[] = {
        {"a: [1, 2]#c\n", OV_VALUE_ERR_SYNTAX},
        {"a: {b: 1}#c\n", OV_VALUE_ERR_SYNTAX},
        {"a: \"x\"#c\n", OV_VALUE_ERR_SYNTAX},
        {"a: 'x'#c\n", OV_VALUE_ERR_SYNTAX},
        {"a: |# c\n  x\n", OV_VALUE_ERR_SYNTAX},
        {"[1,#c\n 2]\n", OV_VALUE_ERR_SYNTAX},
    };
    testrun(all_fail(bad, COUNT(bad)));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      FLOW COLLECTIONS
 *
 *      ------------------------------------------------------------------------
 */

int test_yaml_flow_sequences(void) {

    static const yaml_good good[] = {
        {"[]", "[]"},
        {"[ ]", "[]"},
        {"[\n]", "[]"},
        {"[1]", "[i1]"},
        {"[1, two, 3.5, true, null, ~, \"q\", 'r']",
         "[i1,\"two\",d3.5,T,~,~,\"q\",\"r\"]"},
        {"[1,2,3]", "[i1,i2,i3]"},
        {"[ 1 , 2 ]", "[i1,i2]"},
        {"[1, 2,]", "[i1,i2]"},
        {"[[1, 2], [3], []]", "[[i1,i2],[i3],[]]"},
        {"[[[[1]]]]", "[[[[i1]]]]"},
        {"[{a: 1}, {b: 2}, {}]", "[{\"a\":i1},{\"b\":i2},{}]"},
        {"[null, Null, ~, 0x1F, 0o17, 1e3, \"1\", -1, -a]",
         "[~,~,~,i31,i15,d1000,\"1\",i-1,\"-a\"]"},
        /* plain scalars with blanks and indicators inside */
        {"[a b, c d]", "[\"a b\",\"c d\"]"},
        {"[a-b, a:b, a#b, a?b, ?x, :x]",
         "[\"a-b\",\"a:b\",\"a#b\",\"a?b\",\"?x\",\":x\"]"},
        {"[1 2]", "[\"1 2\"]"},
        {"[http://x.y/z, a]", "[\"http://x.y/z\",\"a\"]"},
        {"[\"a, b\", 'c] d', \"{\"]", "[\"a, b\",\"c] d\",\"{\"]"},
        /* over several lines */
        {"[\n  1,\n  2\n]\n", "[i1,i2]"},
        {"[1,\n\n 2,\n\n 3]", "[i1,i2,i3]"},
        {"[a\n b, c]", "[\"a b\",\"c\"]"},
        {"[\"a\n b\", 'c\n\n d']", "[\"a b\",\"c\\x0Ad\"]"},
        /* a pair is a mapping of one entry */
        {"[a: 1]", "[{\"a\":i1}]"},
        {"[a: 1, b: 2]", "[{\"a\":i1},{\"b\":i2}]"},
        {"[a: ]", "[{\"a\":~}]"},
        {"[a: , b]", "[{\"a\":~},\"b\"]"},
        {"[: 1]", "[{\"\":i1}]"},
        /* the text of a plain key, as in a flow mapping */
        {"[1: one]", "[{\"1\":\"one\"}]"},
        {"[true: x, ~: y]", "[{\"true\":\"x\"},{\"~\":\"y\"}]"},
        {"[0x1F : a, 1.5: b]", "[{\"0x1F\":\"a\"},{\"1.5\":\"b\"}]"},
        {"[null: , 2]", "[{\"null\":~},i2]"},
        {"[\"a\": 1, 'b': 2]", "[{\"a\":i1},{\"b\":i2}]"},
        {"[\"a\":1]", "[{\"a\":i1}]"},
        {"[a: [1, 2], b: {c: 3}]", "[{\"a\":[i1,i2]},{\"b\":{\"c\":i3}}]"},
        /* ':' without a blank is no pair behind a plain scalar */
        {"[a:1]", "[\"a:1\"]"},
        {"[1, 2] # c\n", "[i1,i2]"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const yaml_bad bad[] = {
        {"[", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"[1", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"[1,", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"[1, 2", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"[[1]", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"[1, [2, [3", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"[\"a", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"[a:", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"[,]", OV_VALUE_ERR_SYNTAX},
        {"[,1]", OV_VALUE_ERR_SYNTAX},
        {"[1,,2]", OV_VALUE_ERR_SYNTAX},
        {"[1,,]", OV_VALUE_ERR_SYNTAX},
        {"[1}", OV_VALUE_ERR_SYNTAX},
        {"[1, 2]]", OV_VALUE_ERR_SYNTAX},
        {"[1,2]x", OV_VALUE_ERR_SYNTAX},
        {"[1,2] x", OV_VALUE_ERR_SYNTAX},
        {"[1] [2]", OV_VALUE_ERR_SYNTAX},
        {"[\"a\" \"b\"]", OV_VALUE_ERR_SYNTAX},
        {"[[1] 2]", OV_VALUE_ERR_SYNTAX},
        /* no block collections inside */
        {"[-]", OV_VALUE_ERR_SYNTAX},
        {"[- a]", OV_VALUE_ERR_SYNTAX},
        {"[? a]", OV_VALUE_ERR_SYNTAX},
        /* NOT CHECKED: "[|]" and "[>]". '|' and '>' cannot start a plain
         * scalar (YAML 1.2, 7.3.3), in a flow collection they are taken as
         * the text "|" and ">" */
        /* no document marker inside */
        {"[1,\n---\n2]", OV_VALUE_ERR_SYNTAX},
        {"[1,\n...\n2]", OV_VALUE_ERR_SYNTAX},
        {"[1\n---\n]", OV_VALUE_ERR_SYNTAX},
        {"[@a]", OV_VALUE_ERR_SYNTAX},
        {"[{]", OV_VALUE_ERR_SYNTAX},
    };
    testrun(all_fail(bad, COUNT(bad)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_yaml_flow_mappings(void) {

    static const yaml_good good[] = {
        {"{}", "{}"},
        {"{ }", "{}"},
        {"{\n}", "{}"},
        {"{a: 1}", "{\"a\":i1}"},
        {"{a: 1, b: two, c: 3.5, d: true, e: ~}",
         "{\"a\":i1,\"b\":\"two\",\"c\":d3.5,\"d\":T,\"e\":~}"},
        {"{a: 1,b: 2}", "{\"a\":i1,\"b\":i2}"},
        {"{ a : 1 , b : 2 }", "{\"a\":i1,\"b\":i2}"},
        {"{a: 1,}", "{\"a\":i1}"},
        {"{a: [1, {b: 2}], c: {d: e}}",
         "{\"a\":[i1,{\"b\":i2}],\"c\":{\"d\":\"e\"}}"},
        {"{a: {b: {c: {}}}}", "{\"a\":{\"b\":{\"c\":{}}}}"},
        /* omitted values are null */
        {"{a, b: 1}", "{\"a\":~,\"b\":i1}"},
        {"{a: , b: }", "{\"a\":~,\"b\":~}"},
        {"{a:, b:}", "{\"a\":~,\"b\":~}"},
        {"{a}", "{\"a\":~}"},
        {"{\"a\"}", "{\"a\":~}"},
        /* quoted keys take their value without a blank (JSON) */
        {"{\"a\":1, 'b':2}", "{\"a\":i1,\"b\":i2}"},
        {"{\"a\":\"b\",\"c\":[1],\"d\":{\"e\":null}}",
         "{\"a\":\"b\",\"c\":[i1],\"d\":{\"e\":~}}"},
        {"{\"a\" : 1}", "{\"a\":i1}"},
        {"{\"a b\": 1, 'c, d': 2, \"e: f\": 3}",
         "{\"a b\":i1,\"c, d\":i2,\"e: f\":i3}"},
        /* plain keys need the blank */
        {"{a:1}", "{\"a:1\":~}"},
        {"{a:b: 1}", "{\"a:b\":i1}"},
        {"{a b: c d}", "{\"a b\":\"c d\"}"},
        {"{1: a, true: b, ~: c}", "{\"1\":\"a\",\"true\":\"b\",\"~\":\"c\"}"},
        /* the empty key */
        {"{: 1}", "{\"\":i1}"},
        {"{\"\": 1}", "{\"\":i1}"},
        /* over several lines */
        {"{\n  a: 1,\n  b: 2\n}\n", "{\"a\":i1,\"b\":i2}"},
        {"{a:\n  1, b\n  : 2}", "{\"a\":i1,\"b\":i2}"},
        {"{a: 1} # c\n", "{\"a\":i1}"},
        {"{z: 1, y: 2, x: 3}", "{\"z\":i1,\"y\":i2,\"x\":i3}"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const yaml_bad bad[] = {
        {"{", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"{a: 1", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"{a: 1,", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"{a:", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"{a: {b: 1}", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"{\"a", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"{a", OV_VALUE_ERR_SYNTAX},
        {"{,}", OV_VALUE_ERR_SYNTAX},
        {"{,a: 1}", OV_VALUE_ERR_SYNTAX},
        {"{a: 1,, b: 2}", OV_VALUE_ERR_SYNTAX},
        {"{a: 1 b: 2}", OV_VALUE_ERR_SYNTAX},
        {"{a: 1]", OV_VALUE_ERR_SYNTAX},
        {"{a: 1}}", OV_VALUE_ERR_SYNTAX},
        {"{a: 1} b", OV_VALUE_ERR_SYNTAX},
        {"{a: [}", OV_VALUE_ERR_SYNTAX},
        {"{a: 1}#c", OV_VALUE_ERR_SYNTAX},
        /* keys are scalars */
        {"{[a]: 1}", OV_VALUE_ERR_SYNTAX},
        {"{{a: 1}: 2}", OV_VALUE_ERR_SYNTAX},
        {"{? a: 1}", OV_VALUE_ERR_SYNTAX},
        {"{a: 1,\n---\nb: 2}", OV_VALUE_ERR_SYNTAX},
        /* keys take neither tag nor anchor */
        {"{!!str a: 1}", OV_VALUE_ERR_SYNTAX},
        {"{&x a: 1}", OV_VALUE_ERR_SYNTAX},
    };
    testrun(all_fail(bad, COUNT(bad)));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      DUPLICATE KEYS
 *
 *      ------------------------------------------------------------------------
 */

int test_yaml_duplicate_keys(void) {

    testrun(fails_at("a: 1\na: 2\n", OV_VALUE_ERR_DUPLICATE_KEY, 2, 0));
    testrun(
        fails_at("a: 1\nb: 2\nc: 3\na: 4\n", OV_VALUE_ERR_DUPLICATE_KEY, 4, 0));
    testrun(fails_at("a: 1\n\"a\": 2\n", OV_VALUE_ERR_DUPLICATE_KEY, 2, 0));
    testrun(fails_at("a: 1\n'a': 2\n", OV_VALUE_ERR_DUPLICATE_KEY, 2, 0));
    testrun(
        fails_at("\"a\\u0062\": 1\nab: 2\n", OV_VALUE_ERR_DUPLICATE_KEY, 2, 0));
    testrun(fails_at(": 1\n\"\": 2\n", OV_VALUE_ERR_DUPLICATE_KEY, 2, 0));
    /* the position is the end of the value of the duplicate: behind an
     * omitted value it is the start of the next line */
    testrun(fails_at("a:\na:\n", OV_VALUE_ERR_DUPLICATE_KEY, 3, 1));
    testrun(fails_at("a: 1\na: 22\nb: 3\n", OV_VALUE_ERR_DUPLICATE_KEY, 2, 6));
    testrun(fails_at("x:\n  a: 1\n  b: 2\n  a: 3\n", OV_VALUE_ERR_DUPLICATE_KEY,
                     4, 0));
    testrun(fails_at("- a: 1\n  a: 2\n", OV_VALUE_ERR_DUPLICATE_KEY, 2, 0));
    testrun(fails_at("{a: 1, a: 2}", OV_VALUE_ERR_DUPLICATE_KEY, 1, 0));
    testrun(fails_at("{a, a}", OV_VALUE_ERR_DUPLICATE_KEY, 1, 0));
    testrun(fails_at("{a: 1, \"a\": 2}", OV_VALUE_ERR_DUPLICATE_KEY, 1, 0));
    testrun(fails_at("x: {b: 1, b: 2}\n", OV_VALUE_ERR_DUPLICATE_KEY, 1, 0));
    testrun(fails_at("[{a: 1, b: 2, a: 3}]", OV_VALUE_ERR_DUPLICATE_KEY, 1, 0));
    /* keys are strings: 1 and "1" are the same key */
    testrun(fails("1: a\n\"1\": b\n", OV_VALUE_ERR_DUPLICATE_KEY));

    /* the same key in different mappings is no duplicate, nor are keys
     * which differ by case */
    testrun(decodes("a: 1\nb:\n  a: 2\nc: {a: 3}\nd:\n- a: 4\n- a: 5\n",
                    "{\"a\":i1,\"b\":{\"a\":i2},\"c\":{\"a\":i3},"
                    "\"d\":[{\"a\":i4},{\"a\":i5}]}"));
    testrun(decodes("a: 1\nA: 2\n", "{\"a\":i1,\"A\":i2}"));
    /* pairs of a flow sequence are mappings of their own */
    testrun(decodes("[a: 1, a: 2]", "[{\"a\":i1},{\"a\":i2}]"));

    /* more keys than the small object layout holds */
    char doc[1024] = {0};
    size_t used = 0;
    for (int i = 0; i < 40; i++)
        used +=
            (size_t)snprintf(doc + used, sizeof(doc) - used, "k%d: %d\n", i, i);
    snprintf(doc + used, sizeof(doc) - used, "k17: 0\n");
    testrun(fails_at(doc, OV_VALUE_ERR_DUPLICATE_KEY, 41, 0));

    /* reject_duplicate_keys = false: the last value is taken, at the place
     * of the first */
    ov_value_config cfg = ov_value_config_default();
    cfg.options.reject_duplicate_keys = false;
    testrun(decodes_cfg("a: 1\na: 2\n", cfg, "{\"a\":i2}"));
    testrun(decodes_cfg("a: 1\nb: 2\na: [3]\n", cfg, "{\"a\":[i3],\"b\":i2}"));
    testrun(decodes_cfg("{a: 1, a: 2, a: 3}", cfg, "{\"a\":i3}"));
    testrun(decodes_cfg("x:\n  a: {b: 1}\n  a: ~\n", cfg, "{\"x\":{\"a\":~}}"));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ANCHORS, ALIASES, MERGE KEYS, TAGS
 *
 *      ------------------------------------------------------------------------
 */

int test_yaml_anchors_and_aliases(void) {

    static const yaml_good good[] = {
        {"a: &x 1\nb: *x\n", "{\"a\":i1,\"b\":i1}"},
        {"a: &x text\nb: *x\nc: *x\n",
         "{\"a\":\"text\",\"b\":\"text\",\"c\":\"text\"}"},
        {"a: &x \"q\"\nb: *x\n", "{\"a\":\"q\",\"b\":\"q\"}"},

        /* on the line of the first key: the anchor of the key */
        {"- &x k: v\n- *x\n", "[{\"k\":\"v\"},\"k\"]"},
        {"&x a: b\nc: *x\n", "{\"a\":\"b\",\"c\":\"a\"}"},
        {"&x a: *x\n", "{\"a\":\"a\"}"},
        {"- &x 1: v\n- *x\n", "[{\"1\":\"v\"},i1]"},
        {"- &x \"1\": v\n- *x\n", "[{\"1\":\"v\"},\"1\"]"},
        {"- a:\n    &x k: v\n- *x\n", "[{\"a\":{\"k\":\"v\"}},\"k\"]"},

        /* on a line before: the one of the mapping */
        {"- &x\n  k: v\n- *x\n", "[{\"k\":\"v\"},{\"k\":\"v\"}]"},
        {"a: &x\n  k: v\nb: *x\n",
         "{\"a\":{\"k\":\"v\"},\"b\":{\"k\":\"v\"}}"},
        {"a: &x |\n  lit\nb: *x\n", "{\"a\":\"lit\\x0A\",\"b\":\"lit\\x0A\"}"},
        {"a: &x [1, 2]\nb: *x\n", "{\"a\":[i1,i2],\"b\":[i1,i2]}"},
        {"a: &x {k: v}\nb: *x\n", "{\"a\":{\"k\":\"v\"},\"b\":{\"k\":\"v\"}}"},
        /* the anchor of a block collection stands on the line before it */
        {"a: &x\n  k: v\nb: *x\n", "{\"a\":{\"k\":\"v\"},\"b\":{\"k\":\"v\"}}"},
        {"a: &x\n- 1\n- 2\nb: *x\n", "{\"a\":[i1,i2],\"b\":[i1,i2]}"},
        {"a: &x\n  - 1\nb: *x\n", "{\"a\":[i1],\"b\":[i1]}"},
        {"- &x a\n- *x\n- *x\n", "[\"a\",\"a\",\"a\"]"},
        {"- &x\n  k: 1\n- *x\n", "[{\"k\":i1},{\"k\":i1}]"},
        {"- &x\n  - 1\n- *x\n", "[[i1],[i1]]"},
        {"[&x a, *x, *x]", "[\"a\",\"a\",\"a\"]"},
        {"[&x [1], *x]", "[[i1],[i1]]"},
        {"{a: &x 1, b: *x}", "{\"a\":i1,\"b\":i1}"},
        {"{a: &x {b: 1}, c: *x}", "{\"a\":{\"b\":i1},\"c\":{\"b\":i1}}"},
        {"[a: &x 1, b: *x]", "[{\"a\":i1},{\"b\":i1}]"},
        /* an anchor without a node is null */
        {"a: &x\nb: *x\n", "{\"a\":~,\"b\":~}"},
        {"[&x , *x]", "[~,~]"},
        {"&x\n", "~"},
        /* an alias is a copy of the value at its place */
        {"a: &x 1\nb: &x 2\nc: *x\n", "{\"a\":i1,\"b\":i2,\"c\":i2}"},
        {"a: &x 1\nb: *x\nc: &x 2\nd: *x\n",
         "{\"a\":i1,\"b\":i1,\"c\":i2,\"d\":i2}"},
        /* several anchors, nested */
        {"a: &x 1\nb: &y [*x, *x]\nc: &z {k: *y}\nd: *z\n",
         "{\"a\":i1,\"b\":[i1,i1],\"c\":{\"k\":[i1,i1]},"
         "\"d\":{\"k\":[i1,i1]}}"},
        {"a: &x {k: &y [1]}\nb: *y\nc: *x\n",
         "{\"a\":{\"k\":[i1]},\"b\":[i1],\"c\":{\"k\":[i1]}}"},
        /* names */
        {"a: &a-b_c.d/1 1\nb: *a-b_c.d/1\n", "{\"a\":i1,\"b\":i1}"},
        {"a: &\xc3\xa4 1\nb: *\xc3\xa4\n", "{\"a\":i1,\"b\":i1}"},
        {"a: &x 1\nb: &X 2\nc: *x\nd: *X\n",
         "{\"a\":i1,\"b\":i2,\"c\":i1,\"d\":i2}"},
        {"a: &x 1\nb: *x # comment\n", "{\"a\":i1,\"b\":i1}"},
        {"&x\na: 1\n", "{\"a\":i1}"},
        {"&x\n- 1\n", "[i1]"},
        {"--- &x\na: 1\n", "{\"a\":i1}"},
        {"&x [1, 2]\n", "[i1,i2]"},
        /* with a tag, in any order */
        {"a: &x !!str 1\nb: *x\n", "{\"a\":\"1\",\"b\":\"1\"}"},
        {"a: !!str &x 1\nb: *x\n", "{\"a\":\"1\",\"b\":\"1\"}"},
        {"[&x !!int \"7\", *x]", "[i7,i7]"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const yaml_bad bad[] = {
        /* not defined, or defined later */
        {"a: *x\n", OV_VALUE_ERR_UNKNOWN_ANCHOR},
        {"*x\n", OV_VALUE_ERR_UNKNOWN_ANCHOR},
        {"[*x]", OV_VALUE_ERR_UNKNOWN_ANCHOR},
        {"{a: *x}", OV_VALUE_ERR_UNKNOWN_ANCHOR},
        {"a: *x\nb: &x 1\n", OV_VALUE_ERR_UNKNOWN_ANCHOR},
        {"a: &x 1\nb: *y\n", OV_VALUE_ERR_UNKNOWN_ANCHOR},
        {"a: &x 1\nb: *X\n", OV_VALUE_ERR_UNKNOWN_ANCHOR},
        {"a: &x 1\nb: *xy\n", OV_VALUE_ERR_UNKNOWN_ANCHOR},
        /* a node cannot hold an alias of itself */
        {"a: &x [*x]\n", OV_VALUE_ERR_UNKNOWN_ANCHOR},
        {"&x\na: *x\n", OV_VALUE_ERR_UNKNOWN_ANCHOR},
        {"&x\n- *x\n", OV_VALUE_ERR_UNKNOWN_ANCHOR},
        /* names */
        {"a: & 1\n", OV_VALUE_ERR_SYNTAX},
        {"a: &\n", OV_VALUE_ERR_SYNTAX},
        {"a: &x 1\nb: * \n", OV_VALUE_ERR_SYNTAX},
        {"[& 1]", OV_VALUE_ERR_SYNTAX},
        {"[*]", OV_VALUE_ERR_SYNTAX},
        /* an alias is a complete node */
        {"a: &x 1\nb: *x y\n", OV_VALUE_ERR_SYNTAX},
        {"a: &x 1\nb: &y *x\n", OV_VALUE_ERR_SYNTAX},
        {"a: &x 1\nb: !!str *x\n", OV_VALUE_ERR_SYNTAX},
        {"[&x 1, &y *x]", OV_VALUE_ERR_SYNTAX},
        {"[&x 1, !!str *x]", OV_VALUE_ERR_SYNTAX},
        /* one anchor per node */
        {"a: &x &y 1\n", OV_VALUE_ERR_SYNTAX},
        /* a block collection does not start behind its anchor */
        {"&x - 1\n", OV_VALUE_ERR_SYNTAX},
        {"a: &x - 1\n", OV_VALUE_ERR_SYNTAX},
    };
    testrun(all_fail(bad, COUNT(bad)));

    /* NOT CHECKED: "&x a: 1" anchors the key "a" in YAML 1.2. Here the
     * anchor is bound to the mapping, so "&x a: 1\nb: *x\n" fails with
     * OV_VALUE_ERR_UNKNOWN_ANCHOR instead of giving {a: 1, b: a} */

    /* aliases are copies: the values are independent of each other */
    ov_value *v = ov_value_yaml_decode("a: &x [1, 2]\nb: *x\n");
    ov_value *a = ov_value_object_get(v, "a");
    ov_value *b = ov_value_object_get(v, "b");
    testrun(ov_value_is_array(a) && ov_value_is_array(b) && a != b);
    testrun(ov_value_array_get(a, 0) != ov_value_array_get(b, 0));
    testrun(ov_value_array_push(a, ov_value_int(3)));
    testrun(3 == ov_value_array_count(a) && 2 == ov_value_array_count(b));
    v = ov_value_free(v);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_yaml_merge_keys(void) {

    static const yaml_good good[] = {
        /* the keys of the merged mapping are added behind the own keys */
        {"base: &b\n  x: 1\n  y: 2\nd:\n  <<: *b\n  z: 3\n",
         "{\"base\":{\"x\":i1,\"y\":i2},\"d\":{\"z\":i3,\"x\":i1,\"y\":i2}}"},
        /* own keys win, wherever the merge key stands */
        {"base: &b\n  x: 1\n  y: 2\nd:\n  <<: *b\n  y: 3\n  z: 4\n",
         "{\"base\":{\"x\":i1,\"y\":i2},\"d\":{\"y\":i3,\"z\":i4,\"x\":i1}}"},
        {"base: &b\n  x: 1\n  y: 2\nd:\n  y: 3\n  <<: *b\n",
         "{\"base\":{\"x\":i1,\"y\":i2},\"d\":{\"y\":i3,\"x\":i1}}"},
        {"base: &b\n  x: 1\nd:\n  w: 0\n  <<: *b\n  z: 4\n",
         "{\"base\":{\"x\":i1},\"d\":{\"w\":i0,\"z\":i4,\"x\":i1}}"},
        /* a sequence of mappings: the earlier mapping wins */
        {"a: &a {x: 1}\nb: &b {x: 2, y: 2}\nc:\n  <<: [*a, *b]\n  z: 3\n",
         "{\"a\":{\"x\":i1},\"b\":{\"x\":i2,\"y\":i2},"
         "\"c\":{\"z\":i3,\"x\":i1,\"y\":i2}}"},
        {"a: &a {x: 1}\nb: &b {x: 2, y: 2}\nc:\n  <<: [*b, *a]\n",
         "{\"a\":{\"x\":i1},\"b\":{\"x\":i2,\"y\":i2},"
         "\"c\":{\"x\":i2,\"y\":i2}}"},
        {"c:\n  <<: []\n  z: 3\n", "{\"c\":{\"z\":i3}}"},
        /* a mapping written in place */
        {"c:\n  <<: {x: 1}\n  y: 2\n", "{\"c\":{\"y\":i2,\"x\":i1}}"},
        {"c:\n  <<:\n    x: 1\n  y: 2\n", "{\"c\":{\"y\":i2,\"x\":i1}}"},
        {"c:\n  <<: [{x: 1}, {x: 2, y: 2}]\n", "{\"c\":{\"x\":i1,\"y\":i2}}"},
        {"<<: {a: 1}\nb: 2\n", "{\"b\":i2,\"a\":i1}"},
        {"c:\n  <<: {}\n", "{\"c\":{}}"},
        /* flow mappings */
        {"{<<: {a: 1}, b: 2}", "{\"b\":i2,\"a\":i1}"},
        {"a: &x {k: 1}\nb: {<<: *x, j: 2}\n",
         "{\"a\":{\"k\":i1},\"b\":{\"j\":i2,\"k\":i1}}"},
        {"[&x {k: 1}, {<<: *x, k: 2, j: 3}]",
         "[{\"k\":i1},{\"k\":i2,\"j\":i3}]"},
        /* merged values are copies, nested ones too */
        {"a: &x {k: {n: 1}}\nb:\n  <<: *x\nc: *x\n",
         "{\"a\":{\"k\":{\"n\":i1}},\"b\":{\"k\":{\"n\":i1}},"
         "\"c\":{\"k\":{\"n\":i1}}}"},
        /* merges of merges */
        {"a: &a {x: 1}\nb: &b\n  <<: *a\n  y: 2\nc:\n  <<: *b\n  z: 3\n",
         "{\"a\":{\"x\":i1},\"b\":{\"y\":i2,\"x\":i1},"
         "\"c\":{\"z\":i3,\"y\":i2,\"x\":i1}}"},
        /* a quoted "<<" is a key like any other, as is "<<" as a value */
        {"c:\n  \"<<\": 1\n", "{\"c\":{\"<<\":i1}}"},
        {"c:\n  '<<': {a: 1}\n", "{\"c\":{\"<<\":{\"a\":i1}}}"},
        {"{\"<<\": {a: 1}}", "{\"<<\":{\"a\":i1}}"},
        {"a: <<\n", "{\"a\":\"<<\"}"},
        {"- <<\n", "[\"<<\"]"},
        {"<<<: 1\n", "{\"<<<\":i1}"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const yaml_bad bad[] = {
        /* only mappings can be merged */
        {"c:\n  <<: 1\n", OV_VALUE_ERR_SYNTAX},
        {"c:\n  <<: text\n", OV_VALUE_ERR_SYNTAX},
        {"c:\n  <<:\n", OV_VALUE_ERR_SYNTAX},
        {"c:\n  <<: ~\n", OV_VALUE_ERR_SYNTAX},
        {"c:\n  <<: [1]\n", OV_VALUE_ERR_SYNTAX},
        {"c:\n  <<: [{a: 1}, 2]\n", OV_VALUE_ERR_SYNTAX},
        {"c:\n  <<: [[{a: 1}]]\n", OV_VALUE_ERR_SYNTAX},
        {"a: &x 1\nc:\n  <<: *x\n", OV_VALUE_ERR_SYNTAX},
        {"a: &x [1]\nc:\n  <<: *x\n", OV_VALUE_ERR_SYNTAX},
        {"{<<: 1}", OV_VALUE_ERR_SYNTAX},
        {"c:\n  <<: *x\n", OV_VALUE_ERR_UNKNOWN_ANCHOR},
    };
    testrun(all_fail(bad, COUNT(bad)));

    /* enable_merge_key = false: "<<" is a key like any other */
    ov_value_config cfg = ov_value_config_default();
    cfg.options.enable_merge_key = false;
    testrun(decodes_cfg("c:\n  <<: {a: 1}\n  b: 2\n", cfg,
                        "{\"c\":{\"<<\":{\"a\":i1},\"b\":i2}}"));
    testrun(decodes_cfg("{<<: 1}", cfg, "{\"<<\":i1}"));
    testrun(decodes_cfg("a: &x {k: 1}\nb:\n  <<: *x\n", cfg,
                        "{\"a\":{\"k\":i1},\"b\":{\"<<\":{\"k\":i1}}}"));
    testrun(fails_with(ov_value_yaml_parse, "c:\n  <<: 1\n  <<: 2\n", 19, cfg,
                       OV_VALUE_ERR_DUPLICATE_KEY, 3, 0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_yaml_tags(void) {

    static const yaml_good good[] = {
        {"!!str 42", "\"42\""},
        {"!!str true", "\"true\""},
        {"!!str ~", "\"~\""},
        {"!!str", "\"\""},
        {"!!str \"q\"", "\"q\""},
        {"!!str |\n 1\n", "\"1\\x0A\""},
        {"!!int 42", "i42"},
        {"!!int \"42\"", "i42"},
        {"!!int '0x1F'", "i31"},
        {"!!float 1", "d1"},
        {"!!float 1.5", "d1.5"},
        {"!!float \"1e3\"", "d1000"},
        {"!!bool true", "T"},
        {"!!bool \"FALSE\"", "F"},
        {"!!null ~", "~"},
        {"!!null", "~"},
        {"!!null \"\"", "~"},
        {"!!map {}", "{}"},
        {"!!map {a: 1}", "{\"a\":i1}"},
        {"!!seq []", "[]"},
        {"!!seq [1]", "[i1]"},
        /* before a block collection the tag stands on the line before it */
        {"!!map\na: 1\n", "{\"a\":i1}"},
        {"!!seq\n- 1\n", "[i1]"},
        {"a: !!map\n  b: 1\n", "{\"a\":{\"b\":i1}}"},
        {"a: !!seq\n- 1\n", "{\"a\":[i1]}"},
        {"!!str\n  text\n", "\"text\""},
        {"--- !!str 1\n", "\"1\""},
        /* as value and as entry */
        {"a: !!str 1\nb: !!int \"2\"\nc: !!float 3\n",
         "{\"a\":\"1\",\"b\":i2,\"c\":d3}"},
        {"- !!str 1\n- !!null\n- !!str\n", "[\"1\",~,\"\"]"},
        {"- !!seq\n  - 1\n- &empty\n- *empty\n", "[[i1],~,~]"},
        {"[!!str 1, !!int \"2\", !!float 3]", "[\"1\",i2,d3]"},
        {"[!!str , 1]", "[\"\",i1]"},
        {"{a: !!str 1, b: !!seq [], c: !!map {}}",
         "{\"a\":\"1\",\"b\":[],\"c\":{}}"},
        {"a: !!str\nb: 1\n", "{\"a\":\"\",\"b\":i1}"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const yaml_bad bad[] = {
        /* the scalar is not of the type of its tag */
        {"!!int 4.5", OV_VALUE_ERR_SYNTAX},
        {"!!int abc", OV_VALUE_ERR_SYNTAX},
        {"!!int", OV_VALUE_ERR_SYNTAX},
        {"!!int 9223372036854775808", OV_VALUE_ERR_SYNTAX},
        {"!!float abc", OV_VALUE_ERR_SYNTAX},
        {"!!float 1e400", OV_VALUE_ERR_SYNTAX},
        {"!!bool yes", OV_VALUE_ERR_SYNTAX},
        {"!!bool 1", OV_VALUE_ERR_SYNTAX},
        {"!!null x", OV_VALUE_ERR_SYNTAX},
        {"!!int |\n 1\n", OV_VALUE_ERR_SYNTAX},
        /* scalars and collections */
        {"!!map 1", OV_VALUE_ERR_SYNTAX},
        {"!!seq a", OV_VALUE_ERR_SYNTAX},
        {"!!map", OV_VALUE_ERR_SYNTAX},
        {"!!map []", OV_VALUE_ERR_SYNTAX},
        {"!!seq {}", OV_VALUE_ERR_SYNTAX},
        {"!!str []", OV_VALUE_ERR_SYNTAX},
        {"!!str {}", OV_VALUE_ERR_SYNTAX},
        {"!!int [1]", OV_VALUE_ERR_SYNTAX},
        {"!!seq\na: 1\n", OV_VALUE_ERR_SYNTAX},
        {"!!map\n- 1\n", OV_VALUE_ERR_SYNTAX},
        {"!!str\na: 1\n", OV_VALUE_ERR_SYNTAX},
        {"a: !!seq\n  b: 1\n", OV_VALUE_ERR_SYNTAX},
        {"- !!seq\n- 1\n", OV_VALUE_ERR_SYNTAX},
        {"[!!map [1]]", OV_VALUE_ERR_SYNTAX},
        /* one tag per node */
        {"!!str !!str a", OV_VALUE_ERR_SYNTAX},
        /* tags which are not of the Core Schema */
        {"!!binary abcd", OV_VALUE_ERR_UNSUPPORTED_TAG},
        {"!!timestamp 2001-12-14", OV_VALUE_ERR_UNSUPPORTED_TAG},
        {"!!set {a, b}", OV_VALUE_ERR_UNSUPPORTED_TAG},
        {"!!omap []", OV_VALUE_ERR_UNSUPPORTED_TAG},
        {"!!STR a", OV_VALUE_ERR_UNSUPPORTED_TAG},
        {"!!strx a", OV_VALUE_ERR_UNSUPPORTED_TAG},
        {"!foo bar", OV_VALUE_ERR_UNSUPPORTED_TAG},
        {"! bar", OV_VALUE_ERR_UNSUPPORTED_TAG},
        {"!e!tag bar", OV_VALUE_ERR_UNSUPPORTED_TAG},
        {"a: !x 1\n", OV_VALUE_ERR_UNSUPPORTED_TAG},
        {"- !x\n", OV_VALUE_ERR_UNSUPPORTED_TAG},
        {"[!x 1]", OV_VALUE_ERR_UNSUPPORTED_TAG},
        {"{a: !x 1}", OV_VALUE_ERR_UNSUPPORTED_TAG},
    };
    testrun(all_fail(bad, COUNT(bad)));

    /* NOT CHECKED: the verbatim form of the tags of the Core Schema,
     * "!<tag:yaml.org,2002:str> x", is refused with
     * OV_VALUE_ERR_UNSUPPORTED_TAG */

    testrun(fails_at("a: 1\nb: !!binary abcd\n", OV_VALUE_ERR_UNSUPPORTED_TAG,
                     2, 0));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      DIRECTIVES, DOCUMENTS, STREAMS
 *
 *      ------------------------------------------------------------------------
 */

int test_yaml_documents(void) {

    static const yaml_good good[] = {
        {"---\na: 1\n", "{\"a\":i1}"},
        {"---\na: 1\n...\n", "{\"a\":i1}"},
        {"a: 1\n...\n", "{\"a\":i1}"},
        {"a: x\n...", "{\"a\":\"x\"}"},
        {"--- # comment\na: 1\n... # comment\n", "{\"a\":i1}"},
        {"# c\n---\n# c\na: 1\n# c\n...\n# c\n", "{\"a\":i1}"},
        {"---\n- 1\n- 2\n", "[i1,i2]"},
        /* a node on the line of the marker: no block collection */
        {"--- a\n", "\"a\""},
        {"--- 42\n", "i42"},
        {"--- \"x\"\n", "\"x\""},
        {"--- [1, 2]\n", "[i1,i2]"},
        {"--- {a: 1}\n", "{\"a\":i1}"},
        {"---\ttext\n", "\"text\""},
        /* a document without content is null */
        {"---", "~"},
        {"---\n", "~"},
        {"---\n...\n", "~"},
        {"...\n", "~"},
        {"--- # c\n", "~"},
        /* markers need a blank or a line break behind them, and column 0 */
        {"---a\n", "\"---a\""},
        {"...a\n", "\"...a\""},
        {"----\n", "\"----\""},
        {"a: ---\n", "{\"a\":\"---\"}"},
        {"a: ...\n", "{\"a\":\"...\"}"},
        {"- ---\n- ...\n", "[\"---\",\"...\"]"},
        {" ---\n", "\"---\""},
        {"a: |\n  ---\n  ...\n", "{\"a\":\"---\\x0A...\\x0A\"}"},
        /* directives */
        {"%YAML 1.2\n---\na: 1\n", "{\"a\":i1}"},
        {"%YAML 1.1\n---\na: 1\n", "{\"a\":i1}"},
        {"%YAML 1.2 # comment\n---\na\n", "\"a\""},
        {"%YAML   1.2  \n--- a\n", "\"a\""},
        {"# c\n%YAML 1.2\n# c\n---\na\n", "\"a\""},
        /* directives which are not known are skipped */
        {"%FOO bar baz\n---\na\n", "\"a\""},
        {"%TAG ! tag:example.com,2000:\n---\na\n", "\"a\""},
        {"%FOO\n%BAR x\n%YAML 1.2\n---\na\n", "\"a\""},
        /* '%' elsewhere is text */
        {"a: b%c\n", "{\"a\":\"b%c\"}"},
        {"a: \"%YAML\"\n", "{\"a\":\"%YAML\"}"},
        {"--- a\n%YAML 1.2\n", "\"a %YAML 1.2\""},
    };
    testrun(all_decode(good, COUNT(good)));

    static const yaml_bad bad[] = {
        /* ov_value_yaml_parse reads one document */
        {"a\n---\nb\n", OV_VALUE_ERR_SYNTAX},
        {"---\na\n---\nb\n", OV_VALUE_ERR_SYNTAX},
        {"a: 1\n---\n", OV_VALUE_ERR_SYNTAX},
        {"a: 1\n...\nb: 2\n", OV_VALUE_ERR_SYNTAX},
        {"a: 1\n...\n---\nb: 2\n", OV_VALUE_ERR_SYNTAX},
        {"a: 1\n...\n...\n", OV_VALUE_ERR_SYNTAX},
        {"a: 1\n... x\n", OV_VALUE_ERR_SYNTAX},
        /* a block collection does not start on the line of the marker */
        {"--- a: 1\n", OV_VALUE_ERR_SYNTAX},
        {"--- - 1\n", OV_VALUE_ERR_SYNTAX},
        /* directives */
        {"%YAML 2.0\n---\na\n", OV_VALUE_ERR_SYNTAX},
        {"%YAML 12\n---\na\n", OV_VALUE_ERR_SYNTAX},
        {"%YAML\n---\na\n", OV_VALUE_ERR_SYNTAX},
        {"%YAML 1.x\n---\na\n", OV_VALUE_ERR_SYNTAX},
        {"%YAML 1.2 x\n---\na\n", OV_VALUE_ERR_SYNTAX},
        {"%YAML 1.2\n%YAML 1.2\n---\na\n", OV_VALUE_ERR_SYNTAX},
        /* a directive needs the start of a document */
        {"%YAML 1.2\na: 1\n", OV_VALUE_ERR_SYNTAX},
        {"%YAML 1.2\n", OV_VALUE_ERR_SYNTAX},
        {"%FOO\n", OV_VALUE_ERR_SYNTAX},
        {"%FOO\na\n", OV_VALUE_ERR_SYNTAX},
    };
    testrun(all_fail(bad, COUNT(bad)));

    testrun(fails_at("a: x\n...\ntrail\n", OV_VALUE_ERR_SYNTAX, 3, 1));
    testrun(fails_at("a\n---\nb\n", OV_VALUE_ERR_SYNTAX, 2, 1));
    testrun(fails_at("%YAML 1.2\na: 1\n", OV_VALUE_ERR_SYNTAX, 2, 1));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_value_yaml_parse_stream(void) {

    static const yaml_good good[] = {
        /* no document */
        {"", "[]"},
        {"\n\n", "[]"},
        {"# comment\n", "[]"},
        {"...\n", "[]"},
        {"...\n...\n", "[]"},
        /* one */
        {"a", "[\"a\"]"},
        {"a: 1\n", "[{\"a\":i1}]"},
        {"---\na: 1\n", "[{\"a\":i1}]"},
        {"---\na: 1\n...\n", "[{\"a\":i1}]"},
        {"...\na\n", "[\"a\"]"},
        /* several */
        {"---\na\n---\nb\n", "[\"a\",\"b\"]"},
        {"a\n---\nb\n", "[\"a\",\"b\"]"},
        {"a\n---\nb\n---\nc\n", "[\"a\",\"b\",\"c\"]"},
        {"--- a\n--- b\n", "[\"a\",\"b\"]"},
        {"---\na: 1\n...\n---\n- 2\n...\n", "[{\"a\":i1},[i2]]"},
        {"a: 1\n--- \nb: 2\n", "[{\"a\":i1},{\"b\":i2}]"},
        {"- 1\n---\n- 2\n", "[[i1],[i2]]"},
        {"--- |\n x\n--- >\n y\n", "[\"x\\x0A\",\"y\\x0A\"]"},
        {"--- [1]\n--- {a: 1}\n--- \"q\"\n", "[[i1],{\"a\":i1},\"q\"]"},
        /* behind "..." a document needs no "---" */
        {"a\n...\nb\n", "[\"a\",\"b\"]"},
        {"a\n...\n---\nb\n", "[\"a\",\"b\"]"},
        {"a\n...\n...\nb\n", "[\"a\",\"b\"]"},
        {"a\n--- b\n... # c\n", "[\"a\",\"b\"]"},
        /* empty documents are null */
        {"---\n---\n---\n", "[~,~,~]"},
        {"---\n...\n---\n...\n", "[~,~]"},
        {"---\na\n---\n---\nb\n", "[\"a\",~,\"b\"]"},
        {"---\n# c\n--- a\n", "[~,\"a\"]"},
        /* a line which is no marker continues the scalar */
        {"a\nb\n---\nc\n", "[\"a b\",\"c\"]"},
        /* directives of every document */
        {"%YAML 1.2\n---\na\n...\n%YAML 1.2\n---\nb\n", "[\"a\",\"b\"]"},
        {"%YAML 1.2\n---\na\n...\n%FOO\n--- b\n", "[\"a\",\"b\"]"},
        {"--- a\n%YAML 1.2\n---\nb\n", "[\"a %YAML 1.2\",\"b\"]"},
        /* anchors of the same name in different documents */
        {"a: &x 1\nb: *x\n---\na: &x 2\nb: *x\n",
         "[{\"a\":i1,\"b\":i1},{\"a\":i2,\"b\":i2}]"},
        /* the same key in different documents */
        {"a: 1\n---\na: 2\n", "[{\"a\":i1},{\"a\":i2}]"},
    };
    for (size_t i = 0; i < COUNT(good); i++)
        testrun(stream_decodes(good[i].in, good[i].out));

    /* an error in any document: no stream */
    testrun(stream_fails("[", OV_VALUE_ERR_UNEXPECTED_EOF));
    testrun(stream_fails("a\n---\n[\n", OV_VALUE_ERR_UNEXPECTED_EOF));
    testrun(stream_fails("a\n---\nb\n---\n\"c", OV_VALUE_ERR_UNEXPECTED_EOF));
    testrun(stream_fails("a\n... x\n", OV_VALUE_ERR_SYNTAX));
    testrun(
        stream_fails("a: 1\n---\na: 1\na: 2\n", OV_VALUE_ERR_DUPLICATE_KEY));
    testrun(stream_fails("--- a: 1\n", OV_VALUE_ERR_SYNTAX));
    testrun(stream_fails("---\n- 1\na: 2\n", OV_VALUE_ERR_SYNTAX));
    testrun(stream_fails("a\n---\n\tb: 1\n", OV_VALUE_ERR_INDENTATION));
    testrun(stream_fails("a\n---\n!x b\n", OV_VALUE_ERR_UNSUPPORTED_TAG));
    /* anchors end with their document */
    testrun(stream_fails("a: &x 1\n---\nb: *x\n", OV_VALUE_ERR_UNKNOWN_ANCHOR));
    testrun(stream_fails("a: &x 1\n...\nb: *x\n", OV_VALUE_ERR_UNKNOWN_ANCHOR));
    /* a directive behind a document needs "..." before it */
    testrun(stream_fails("%YAML 1.2\n---\na\n...\n%YAML 2.0\n---\nb\n",
                         OV_VALUE_ERR_SYNTAX));
    testrun(stream_fails("%YAML 1.2\n---\na\n...\n%YAML 1.2\nb\n",
                         OV_VALUE_ERR_SYNTAX));

    testrun(fails_with(ov_value_yaml_parse_stream, "a\n---\nb: 1\nb: 2\n", 16,
                       ov_value_config_default(), OV_VALUE_ERR_DUPLICATE_KEY, 4,
                       0));

    /* the limits hold for the whole stream */
    ov_value_config cfg = ov_value_config_default();
    cfg.limits.max_nodes = 3;
    testrun(decodes_with(ov_value_yaml_parse_stream, "1\n---\n2\n---\n3\n", 14,
                         cfg, "[i1,i2,i3]"));
    testrun(fails_with(ov_value_yaml_parse_stream,
                       "1\n---\n2\n---\n3\n---\n4\n", 20, cfg,
                       OV_VALUE_ERR_LIMIT_EXCEEDED, 7, 0));
    cfg = ov_value_config_default();
    cfg.limits.max_alias_expansions = 2;
    testrun(decodes_with(ov_value_yaml_parse_stream,
                         "[&x 1, *x]\n---\n[&x 2, *x]\n", 26, cfg,
                         "[[i1,i1],[i2,i2]]"));
    testrun(fails_with(ov_value_yaml_parse_stream,
                       "[&x 1, *x]\n---\n[&x 2, *x]\n---\n[&x 3, *x]\n", 41,
                       cfg, OV_VALUE_ERR_LIMIT_EXCEEDED, 5, 0));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      LIMITS
 *
 *      ------------------------------------------------------------------------
 */

int test_yaml_limit_depth(void) {

    /* max_depth is the number of nested collections, the root included */
    ov_value_config cfg = ov_value_config_default();

    cfg.limits.max_depth = 1;
    testrun(decodes_cfg("1", cfg, "i1"));
    testrun(decodes_cfg("[1]", cfg, "[i1]"));
    testrun(decodes_cfg("{a: 1}", cfg, "{\"a\":i1}"));
    testrun(decodes_cfg("a: 1\n", cfg, "{\"a\":i1}"));
    testrun(decodes_cfg("- 1\n", cfg, "[i1]"));
    testrun(limit_hit("[[1]]", cfg));
    testrun(limit_hit("[{}]", cfg));
    testrun(limit_hit("{a: []}", cfg));
    testrun(limit_hit("[a: 1]", cfg));
    testrun(limit_hit("[: 1]", cfg));
    testrun(limit_hit("a:\n  b: 1\n", cfg));
    testrun(limit_hit("a: [1]\n", cfg));
    testrun(limit_hit("a:\n- 1\n", cfg));
    testrun(limit_hit("- - 1\n", cfg));
    testrun(limit_hit("- a: 1\n", cfg));

    cfg.limits.max_depth = 2;
    testrun(decodes_cfg("[[1]]", cfg, "[[i1]]"));
    testrun(decodes_cfg("a:\n  b: 1\n", cfg, "{\"a\":{\"b\":i1}}"));
    testrun(decodes_cfg("a: [1]\n", cfg, "{\"a\":[i1]}"));
    testrun(decodes_cfg("- - 1\n", cfg, "[[i1]]"));
    testrun(decodes_cfg("- a: 1\n", cfg, "[{\"a\":i1}]"));
    testrun(decodes_cfg("[a: 1]", cfg, "[{\"a\":i1}]"));
    testrun(decodes_cfg("[: 1]", cfg, "[{\"\":i1}]"));
    testrun(limit_hit("[[[1]]]", cfg));
    testrun(limit_hit("[a: [1]]", cfg));
    testrun(limit_hit("[: [1]]", cfg));
    testrun(limit_hit("a:\n  b:\n    c: 1\n", cfg));
    testrun(limit_hit("a: {b: [1]}\n", cfg));
    testrun(limit_hit("- - - 1\n", cfg));
    testrun(limit_hit("- a:\n  - 1\n", cfg));
    /* siblings do not add up */
    testrun(decodes_cfg("[[1], [2], {a: 3}]", cfg, "[[i1],[i2],{\"a\":i3}]"));
    testrun(decodes_cfg("a: [1]\nb: [2]\nc:\n  d: 3\n", cfg,
                        "{\"a\":[i1],\"b\":[i2],\"c\":{\"d\":i3}}"));

    /* aliases and merges are copies at the depth of their place */
    testrun(decodes_cfg("a: &x [1]\nb: *x\n", cfg, "{\"a\":[i1],\"b\":[i1]}"));
    testrun(decodes_cfg("a: &x 1\nb: [*x]\n", cfg, "{\"a\":i1,\"b\":[i1]}"));
    testrun(limit_hit("a: &x [1]\nb: [*x]\n", cfg));
    testrun(limit_hit("a: &x {k: 1}\nb:\n  <<: *x\n", cfg) ||
            decodes_cfg("a: &x {k: 1}\nb:\n  <<: *x\n", cfg,
                        "{\"a\":{\"k\":i1},\"b\":{\"k\":i1}}"));
    testrun(limit_hit("a: &x {k: [1]}\nb:\n  <<: *x\n", cfg));
    cfg.limits.max_depth = 3;
    testrun(
        decodes_cfg("a: &x [1]\nb: [*x]\n", cfg, "{\"a\":[i1],\"b\":[[i1]]}"));
    testrun(limit_hit("a: &x [[1]]\nb: [*x]\n", cfg));
    testrun(limit_hit("- &x [[1]]\n- - *x\n", cfg));

    /* the default limit, in block and in flow style */
    char deep[2 * 300 + 8] = {0};
    size_t n = OV_VALUE_DEFAULT_MAX_DEPTH;
    memset(deep, '[', n);
    memset(deep + n, ']', n);
    ov_value *v = ov_value_yaml_decode(deep);
    testrun(v);
    const ov_value *cur = v;
    size_t levels = 0;
    while (ov_value_is_array(cur) && ov_value_array_count(cur) > 0) {
        levels++;
        cur = ov_value_array_get(cur, 0);
    }
    testrun(n == levels + 1);
    v = ov_value_free(v);
    memset(deep, '[', n + 1);
    memset(deep + n + 1, ']', n + 1);
    testrun(fails(deep, OV_VALUE_ERR_LIMIT_EXCEEDED));

    memset(deep, 0, sizeof(deep));
    for (size_t i = 0; i < n; i++)
        memcpy(deep + 2 * i, "- ", 2);
    deep[2 * n] = '1';
    v = ov_value_yaml_decode(deep);
    testrun(v);
    v = ov_value_free(v);
    memcpy(deep + 2 * n, "- 1", 3);
    testrun(fails(deep, OV_VALUE_ERR_LIMIT_EXCEEDED));

    /* no config gets more than OV_VALUE_MAX_DEPTH_LIMIT */
    cfg.limits.max_depth = 100000;
    n = OV_VALUE_MAX_DEPTH_LIMIT;
    memset(deep, 0, sizeof(deep));
    memset(deep, '[', n);
    memset(deep + n, ']', n);
    v = ov_value_yaml_parse(deep, strlen(deep), cfg, NULL);
    testrun(v);
    v = ov_value_free(v);
    memset(deep, '[', n + 1);
    memset(deep + n + 1, ']', n + 1);
    testrun(limit_hit(deep, cfg));

    /* deeply nested and never closed */
    char open[5000] = {0};
    memset(open, '[', sizeof(open) - 1);
    testrun(limit_hit(open, cfg));
    memset(open, 0, sizeof(open));
    for (size_t i = 0; i + 3 < sizeof(open); i += 3)
        memcpy(open + i, "{a:", 3);
    testrun(limit_hit(open, cfg));
    memset(open, 0, sizeof(open));
    for (size_t i = 0; i + 2 < sizeof(open); i += 2)
        memcpy(open + i, "- ", 2);
    testrun(limit_hit(open, cfg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_yaml_limit_nodes(void) {

    /* every scalar and every collection is a node */
    ov_value_config cfg = ov_value_config_default();

    cfg.limits.max_nodes = 1;
    testrun(decodes_cfg("", cfg, "~"));
    testrun(decodes_cfg("1", cfg, "i1"));
    testrun(decodes_cfg("text", cfg, "\"text\""));
    testrun(decodes_cfg("\"q\"", cfg, "\"q\""));
    testrun(decodes_cfg("|\n x\n", cfg, "\"x\\x0A\""));
    testrun(decodes_cfg("[]", cfg, "[]"));
    testrun(decodes_cfg("{}", cfg, "{}"));
    testrun(limit_hit("[1]", cfg));
    testrun(limit_hit("- 1\n", cfg));
    testrun(limit_hit("-\n", cfg));
    testrun(limit_hit("a: 1\n", cfg));
    testrun(limit_hit("a:\n", cfg));
    testrun(limit_hit("{a: 1}", cfg));
    testrun(limit_hit("{a}", cfg));

    cfg.limits.max_nodes = 3;
    testrun(decodes_cfg("[1, 2]", cfg, "[i1,i2]"));
    testrun(decodes_cfg("- 1\n- 2\n", cfg, "[i1,i2]"));
    testrun(decodes_cfg("a: 1\nb: 2\n", cfg, "{\"a\":i1,\"b\":i2}"));
    testrun(decodes_cfg("a:\nb:\n", cfg, "{\"a\":~,\"b\":~}"));
    testrun(decodes_cfg("a: [1]\n", cfg, "{\"a\":[i1]}"));
    testrun(decodes_cfg("[[[]]]", cfg, "[[[]]]"));
    testrun(limit_hit("[1, 2, 3]", cfg));
    testrun(limit_hit("- 1\n- 2\n- 3\n", cfg));
    testrun(limit_hit("a: 1\nb: 2\nc: 3\n", cfg));
    testrun(limit_hit("a: [1, 2]\n", cfg));
    testrun(limit_hit("[[[[]]]]", cfg));
    testrun(limit_hit("[a: 1]", cfg));
    testrun(limit_hit("{a, b, c}", cfg));

    /* the copies of aliases and merges are nodes too: 5 nodes written,
     * 3 more with every alias of the sequence */
    cfg.limits.max_nodes = 20;
    testrun(decodes_cfg("- &x [1, 2]\n- *x\n- *x\n- *x\n", cfg,
                        "[[i1,i2],[i1,i2],[i1,i2],[i1,i2]]"));
    cfg.limits.max_nodes = 12;
    testrun(limit_hit("- &x [1, 2]\n- *x\n- *x\n- *x\n", cfg));
    cfg.limits.max_nodes = 20;
    testrun(limit_hit("- &x [1, 2]\n- *x\n- *x\n- *x\n- *x\n- *x\n- *x\n- *x\n",
                      cfg));
    testrun(
        limit_hit("a: &a [1, 2, 3, 4]\nb: &b [*a, *a]\nc: [*b, *b]\n", cfg));
    testrun(limit_hit("a: &a {k1: 1, k2: 2, k3: 3, k4: 4}\n"
                      "b: {<<: *a}\nc: {<<: *a}\nd: {<<: *a}\ne: {<<: *a}\n",
                      cfg));

    /* the classic expansion bomb: 9 levels of 9 aliases each */
    static const char bomb[] =
        "a: &a [\"lol\",\"lol\",\"lol\",\"lol\",\"lol\",\"lol\",\"lol\"]\n"
        "b: &b [*a,*a,*a,*a,*a,*a,*a,*a,*a]\n"
        "c: &c [*b,*b,*b,*b,*b,*b,*b,*b,*b]\n"
        "d: &d [*c,*c,*c,*c,*c,*c,*c,*c,*c]\n"
        "e: &e [*d,*d,*d,*d,*d,*d,*d,*d,*d]\n"
        "f: &f [*e,*e,*e,*e,*e,*e,*e,*e,*e]\n"
        "g: &g [*f,*f,*f,*f,*f,*f,*f,*f,*f]\n"
        "h: &h [*g,*g,*g,*g,*g,*g,*g,*g,*g]\n"
        "i: &i [*h,*h,*h,*h,*h,*h,*h,*h,*h]\n";
    testrun(fails(bomb, OV_VALUE_ERR_LIMIT_EXCEEDED));
    cfg = ov_value_config_default();
    cfg.limits.max_alias_expansions = 100000;
    testrun(limit_hit(bomb, cfg));
    cfg.limits.max_nodes = SIZE_MAX;
    cfg.limits.max_input_size = 4096;
    testrun(limit_hit(bomb, cfg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_yaml_limit_aliases(void) {

    ov_value_config cfg = ov_value_config_default();

    /* max_alias_expansions: the number of aliases of a parse */
    cfg.limits.max_alias_expansions = 1;
    testrun(decodes_cfg("- &x 1\n- *x\n", cfg, "[i1,i1]"));
    testrun(decodes_cfg("- &x 1\n- &y 2\n- &z 3\n", cfg, "[i1,i2,i3]"));
    testrun(limit_hit("- &x 1\n- *x\n- *x\n", cfg));
    testrun(limit_hit("- &x 1\n- &y 2\n- *x\n- *y\n", cfg));
    testrun(limit_hit("[&x 1, *x, *x]", cfg));
    testrun(fails_with(ov_value_yaml_parse, "- &x 1\n- *x\n- *x\n", 17, cfg,
                       OV_VALUE_ERR_LIMIT_EXCEEDED, 3, 0));

    cfg.limits.max_alias_expansions = 2;
    testrun(decodes_cfg("- &x 1\n- *x\n- *x\n", cfg, "[i1,i1,i1]"));
    testrun(decodes_cfg("{a: &x 1, b: *x, c: *x}", cfg,
                        "{\"a\":i1,\"b\":i1,\"c\":i1}"));
    testrun(limit_hit("- &x 1\n- *x\n- *x\n- *x\n", cfg));
    /* the aliases of merge keys count */
    testrun(decodes_cfg("- &x {a: 1}\n- <<: *x\n- <<: *x\n", cfg,
                        "[{\"a\":i1},{\"a\":i1},{\"a\":i1}]"));
    testrun(limit_hit("- &x {a: 1}\n- <<: *x\n- <<: *x\n- <<: *x\n", cfg));
    testrun(limit_hit("- &x {a: 1}\n- <<: [*x, *x, *x]\n", cfg));
    /* an alias which is not known counts before it is looked up */
    testrun(fails_with(ov_value_yaml_parse, "- *y\n", 5, cfg,
                       OV_VALUE_ERR_UNKNOWN_ANCHOR, 1, 0));

    /* the default */
    char doc[2048] = "- &x 1\n";
    size_t used = strlen(doc);
    for (size_t i = 0; i < OV_VALUE_DEFAULT_MAX_ALIAS_EXPANSIONS; i++) {
        memcpy(doc + used, "- *x\n", 5);
        used += 5;
    }
    ov_value *v = ov_value_yaml_decode(doc);
    testrun(ov_value_is_array(v));
    testrun(OV_VALUE_DEFAULT_MAX_ALIAS_EXPANSIONS + 1 ==
            ov_value_array_count(v));
    v = ov_value_free(v);
    memcpy(doc + used, "- *x\n", 6);
    testrun(fails(doc, OV_VALUE_ERR_LIMIT_EXCEEDED));

    /* the bytes of all copies (strings and keys of anchors, aliases and
     * merges) are bound by max_input_size: an anchor of 20 bytes is copied
     * once for the anchor and once for every alias */
    cfg = ov_value_config_default();
    cfg.limits.max_input_size = 64;
    testrun(decodes_cfg("[&x aaaaaaaaaaaaaaaaaaaa,*x,*x]", cfg,
                        "[\"aaaaaaaaaaaaaaaaaaaa\",\"aaaaaaaaaaaaaaaaaaaa\","
                        "\"aaaaaaaaaaaaaaaaaaaa\"]"));
    testrun(limit_hit("[&x aaaaaaaaaaaaaaaaaaaa,*x,*x,*x]", cfg));
    testrun(limit_hit("[&x aaaaaaaaaaaaaaaaaaaa,*x,*x,*x,*x,*x]", cfg));
    /* the keys count */
    testrun(decodes_cfg("[&x {aaaaaaaaaaaaaaaaaaaa: 1},*x,*x]", cfg,
                        "[{\"aaaaaaaaaaaaaaaaaaaa\":i1},"
                        "{\"aaaaaaaaaaaaaaaaaaaa\":i1},"
                        "{\"aaaaaaaaaaaaaaaaaaaa\":i1}]"));
    testrun(limit_hit("[&x {aaaaaaaaaaaaaaaaaaaa: 1},*x,*x,*x]", cfg));
    testrun(limit_hit("[&x {aaaaaaaaaaaaaaaaaaaa: 1},{<<: *x},{<<: *x},"
                      "{<<: *x}]",
                      cfg));
    /* numbers carry no bytes of data */
    testrun(decodes_cfg("[&x 12345678901234567,*x,*x,*x,*x,*x,*x,*x,*x,*x,*x]",
                        cfg,
                        "[i12345678901234567,i12345678901234567,"
                        "i12345678901234567,i12345678901234567,"
                        "i12345678901234567,i12345678901234567,"
                        "i12345678901234567,i12345678901234567,"
                        "i12345678901234567,i12345678901234567,"
                        "i12345678901234567]"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_yaml_limit_string_length_and_input_size(void) {

    ov_value_config cfg = ov_value_config_default();
    cfg.limits.max_string_length = 5;

    testrun(decodes_cfg("abcde", cfg, "\"abcde\""));
    testrun(decodes_cfg("\"abcde\"", cfg, "\"abcde\""));
    testrun(decodes_cfg("'abcde'", cfg, "\"abcde\""));
    testrun(decodes_cfg("|-\n abcde\n", cfg, "\"abcde\""));
    testrun(decodes_cfg("|\n abcd\n", cfg, "\"abcd\\x0A\""));
    testrun(decodes_cfg("abcde: 1\n", cfg, "{\"abcde\":i1}"));
    testrun(decodes_cfg("{abcde: fghij, \"klmno\": 'pqrst'}", cfg,
                        "{\"abcde\":\"fghij\",\"klmno\":\"pqrst\"}"));
    testrun(decodes_cfg("12345", cfg, "i12345"));
    testrun(decodes_cfg("ab\n cd\n", cfg, "\"ab cd\""));
    testrun(
        decodes_cfg("\"\\x41\\u0042\\t\\n\\\\\"", cfg, "\"AB\\x09\\x0A\\\\\""));

    testrun(limit_hit("abcdef", cfg));
    testrun(limit_hit("\"abcdef\"", cfg));
    testrun(limit_hit("'abcdef'", cfg));
    testrun(limit_hit("|\n abcde\n", cfg));
    testrun(limit_hit("|-\n abcdef\n", cfg));
    testrun(limit_hit(">\n abc\n def\n", cfg));
    testrun(limit_hit("abc\n def\n", cfg));
    testrun(limit_hit("abcdef: 1\n", cfg));
    testrun(limit_hit("\"abcdef\": 1\n", cfg));
    testrun(limit_hit("'abcdef': 1\n", cfg));
    testrun(limit_hit("{abcdef: 1}", cfg));
    testrun(limit_hit("[abcdef]", cfg));
    testrun(limit_hit("- a\n- abcdef\n", cfg));
    /* the text of a number is a scalar as well */
    testrun(limit_hit("123456", cfg));
    /* bytes count, not characters */
    testrun(limit_hit("\"\\u00e9\\u00e9\\u00e9\"", cfg));
    testrun(limit_hit("\xc3\xa9\xc3\xa9\xc3\xa9", cfg));
    testrun(fails_with(ov_value_yaml_parse, "a: 1\nb: abcdef\n", 15, cfg,
                       OV_VALUE_ERR_LIMIT_EXCEEDED, 2, 9));

    cfg = ov_value_config_default();
    cfg.limits.max_input_size = 5;
    testrun(decodes_with(ov_value_yaml_parse, "a: 12", 5, cfg, "{\"a\":i12}"));
    testrun(fails_with(ov_value_yaml_parse, "a: 123", 6, cfg,
                       OV_VALUE_ERR_LIMIT_EXCEEDED, 1, 1));
    testrun(decodes_with(ov_value_yaml_parse_stream, "a\n---", 5, cfg,
                         "[\"a\",~]"));
    testrun(fails_with(ov_value_yaml_parse_stream, "a\n---\n", 6, cfg,
                       OV_VALUE_ERR_LIMIT_EXCEEDED, 1, 1));
    /* checked before anything is read */
    testrun(fails_with(ov_value_yaml_parse, "\0\0\0\0\0\0", 6, cfg,
                       OV_VALUE_ERR_LIMIT_EXCEEDED, 1, 1));
    testrun(fails_with(ov_value_yaml_parse, NULL, 6, cfg,
                       OV_VALUE_ERR_INVALID_ARG, 1, 1));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ERROR REPORTS
 *
 *      ------------------------------------------------------------------------
 */

int test_yaml_error_position(void) {

    /* line and column count from 1 */
    testrun(fails_at("@", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(fails_at("a: @", OV_VALUE_ERR_SYNTAX, 1, 4));
    testrun(fails_at("[", OV_VALUE_ERR_UNEXPECTED_EOF, 1, 2));
    testrun(fails_at("[1", OV_VALUE_ERR_UNEXPECTED_EOF, 1, 3));
    testrun(fails_at("[1,,2]", OV_VALUE_ERR_SYNTAX, 1, 4));
    testrun(fails_at("{a: 1 b: 2}", OV_VALUE_ERR_SYNTAX, 1, 8));
    testrun(fails_at("\"abc", OV_VALUE_ERR_UNEXPECTED_EOF, 1, 5));
    testrun(fails_at("\"ab\\q\"", OV_VALUE_ERR_INVALID_ESCAPE, 1, 6));
    testrun(fails_at("a: \"x\" y", OV_VALUE_ERR_SYNTAX, 1, 8));
    testrun(fails_at("a: b: c", OV_VALUE_ERR_SYNTAX, 1, 4));
    testrun(fails_at("a: *x", OV_VALUE_ERR_UNKNOWN_ANCHOR, 1, 6));
    testrun(fails_at("a: !x 1", OV_VALUE_ERR_UNSUPPORTED_TAG, 1, 6));
    testrun(fails_at("a: |x", OV_VALUE_ERR_SYNTAX, 1, 5));

    /* lines are counted over LF, CRLF and CR, comments, blank lines and
     * the lines of multi-line scalars */
    testrun(fails_at("a: 1\nb: 2\nc: @\n", OV_VALUE_ERR_SYNTAX, 3, 4));
    testrun(fails_at("a: 1\r\nb: 2\r\nc: @\r\n", OV_VALUE_ERR_SYNTAX, 3, 4));
    testrun(fails_at("a: 1\rb: 2\rc: @\r", OV_VALUE_ERR_SYNTAX, 3, 4));
    testrun(fails_at("# c\n\n\n  a: @\n", OV_VALUE_ERR_SYNTAX, 4, 6));
    testrun(fails_at("a: |\n  x\n  y\n\nb: @\n", OV_VALUE_ERR_SYNTAX, 5, 4));
    testrun(fails_at("a: \"x\n  y\n  z\"\nb: @\n", OV_VALUE_ERR_SYNTAX, 4, 4));
    testrun(fails_at("a: w1\n  w2\n  w3\nb: @\n", OV_VALUE_ERR_SYNTAX, 4, 4));
    testrun(fails_at("a: [1,\n  2,\n  @]\n", OV_VALUE_ERR_SYNTAX, 3, 3));
    testrun(
        fails_at("a:\n  b:\n    - 1\n    - @\n", OV_VALUE_ERR_SYNTAX, 4, 7));
    testrun(fails_at("a: 1\na: 2\n", OV_VALUE_ERR_DUPLICATE_KEY, 2, 5));
    testrun(fails_at("a: 1\n b: 2\n", OV_VALUE_ERR_SYNTAX, 2, 3));
    testrun(fails_at("a:\n    b: 1\n  c: 2\n", OV_VALUE_ERR_INDENTATION, 3, 3));

    /* no text "*a" within a flow collection */
    testrun(fails_at("a: {*b: 1}\n", OV_VALUE_ERR_SYNTAX, 1, 5));
    testrun(fails_at("a: {b: |}\n", OV_VALUE_ERR_SYNTAX, 1, 8));
    testrun(fails_at("a: [1, >]\n", OV_VALUE_ERR_SYNTAX, 1, 8));

    /* a character of several bytes is several columns */
    testrun(fails_at("\xc3\xa4: @", OV_VALUE_ERR_SYNTAX, 1, 5));

    /* the offset is the byte the decoder stopped at */
    ov_value_error err = {0};
    testrun(NULL == ov_value_yaml_parse("a: 1\nb: @x\n", 11,
                                        ov_value_config_default(), &err));
    testrun(OV_VALUE_ERR_SYNTAX == err.code);
    testrun(8 == err.offset && 2 == err.line && 4 == err.column);
    testrun(0 == strcmp(err.message,
                        "Reserved indicator '@' cannot start a plain scalar"));

    /* in a stream the position is of the stream, not of the document */
    testrun(NULL == ov_value_yaml_parse_stream("a\n---\nb\n---\nc: @\n", 17,
                                               ov_value_config_default(),
                                               &err));
    testrun(OV_VALUE_ERR_SYNTAX == err.code);
    testrun(15 == err.offset && 5 == err.line && 4 == err.column);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_yaml_utf8_nul_bom(void) {

    ov_value_config cfg = ov_value_config_default();
    ov_value_error err = {0};

    static const yaml_parse_function parse[] = {ov_value_yaml_parse,
                                                ov_value_yaml_parse_stream};

    /* a byte order mark is skipped at the start */
    testrun(decodes("\xef\xbb\xbf"
                    "a: 1\n",
                    "{\"a\":i1}"));
    testrun(decodes("\xef\xbb\xbf", "~"));
    testrun(decodes("\xef\xbb\xbf---\na\n", "\"a\""));
    testrun(stream_decodes("\xef\xbb\xbf"
                           "a\n---\nb\n",
                           "[\"a\",\"b\"]"));

    /* UTF-8 is kept as it is */
    testrun(decodes("\xc3\xa4: [\xe2\x82\xac, \"\xf0\x9f\x98\x80\"]\n",
                    "{\"\\xC3\\xA4\":[\"\\xE2\\x82\\xAC\","
                    "\"\\xF0\\x9F\\x98\\x80\"]}"));

    /* invalid UTF-8 is refused wherever it stands, the offset is the first
     * invalid byte */
    static const struct {
        const char *in;
        size_t offset;
    } utf8[] = {
        {"a: \"\xff\"", 4},       {"a: \xc3", 3},
        {"a: \xc3(", 3},          {"a: \xe2\x82", 3},
        {"a: 1 # \x80", 7},       {"\xc0\xaf: 1", 0},
        {"a: '\xed\xa0\x80'", 4}, {"a: \xf4\x90\x80\x80", 3},
        {"a: |\n  \xfe\n", 7},    {"a: 1\n\"\xf8\x88\x80\x80\x80\": 2", 6},
        {"[a, \xe2\x28\xa1]", 4},
    };
    for (size_t i = 0; i < COUNT(utf8); i++) {
        for (size_t k = 0; k < COUNT(parse); k++) {
            testrun(NULL ==
                    parse[k](utf8[i].in, strlen(utf8[i].in), cfg, &err));
            testrun(OV_VALUE_ERR_UTF8 == err.code);
            testrun(utf8[i].offset == err.offset);

            // the place of the offset
            size_t line = 1;
            size_t column = 1;
            for (size_t c = 0; c < utf8[i].offset; c++) {
                column++;
                if ('\n' == utf8[i].in[c]) {
                    line++;
                    column = 1;
                }
            }
            testrun((line == err.line) && (column == err.column));
            testrun(0 != err.message[0]);
        }
    }

    /* a document cut inside of a character */
    testrun(fails_with(ov_value_yaml_parse, "a: \xe2\x82\xac", 5, cfg,
                       OV_VALUE_ERR_UTF8, 1, 4));
    testrun(decodes_with(ov_value_yaml_parse, "a: \xe2\x82\xac", 6, cfg,
                         "{\"a\":\"\\xE2\\x82\\xAC\"}"));

    /* a zero byte is refused wherever it stands, the offset is its place */
    static const struct {
        const char *in;
        size_t size;
        size_t offset;
    } nul[] = {
        {"\0", 1, 0},
        {"a\0: 1", 5, 1},
        {"a: \0", 4, 3},
        {"a: 1\0", 5, 4},
        {"a: \"x\0y\"", 8, 5},
        {"a: 'x\0y'", 8, 5},
        {"a: |\n  x\0y\n", 11, 8},
        {"a: 1 # c\0", 9, 8},
        {"[1,\0 2]", 7, 3},
        {"a: 1\nb: 2\n\0", 11, 10},
        {"a\n---\n\0", 7, 6},
    };
    for (size_t i = 0; i < COUNT(nul); i++) {
        for (size_t k = 0; k < COUNT(parse); k++) {
            testrun(NULL == parse[k](nul[i].in, nul[i].size, cfg, &err));
            testrun(OV_VALUE_ERR_SYNTAX == err.code);
            testrun(nul[i].offset == err.offset);

            // the place of the offset
            size_t line = 1;
            size_t column = 1;
            for (size_t c = 0; c < nul[i].offset; c++) {
                column++;
                if ('\n' == nul[i].in[c]) {
                    line++;
                    column = 1;
                }
            }
            testrun((line == err.line) && (column == err.column));
            testrun(0 != err.message[0]);
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_yaml_truncated_input(void) {

    /* the end of the input inside of a node */
    static const yaml_bad bad[] = {
        {"\"", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"\"x", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"\"x\\", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"\"x\\u", OV_VALUE_ERR_INVALID_ESCAPE},
        {"\"x\\u00", OV_VALUE_ERR_INVALID_ESCAPE},
        {"\"x\\x4", OV_VALUE_ERR_INVALID_ESCAPE},
        {"\"x\\U0001F6", OV_VALUE_ERR_INVALID_ESCAPE},
        {"\"x\n", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"'", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"'x", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"'x''", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a: \"x", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"- 'x", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"[", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"[1", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"[1,", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"[1, ", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"[1,\n", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"[1, # c", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"[[", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"[\"x", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"[a:", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"[a: 1", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"{", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"{a:", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"{a: ", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"{a: 1", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"{a: 1,", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"{a: [", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"{\"a", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a: [1,\n  2", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a: &", OV_VALUE_ERR_SYNTAX},
        {"a: *", OV_VALUE_ERR_SYNTAX},
        {"a: !", OV_VALUE_ERR_UNSUPPORTED_TAG},
        {"a: !!", OV_VALUE_ERR_UNSUPPORTED_TAG},
        {"a: !!st", OV_VALUE_ERR_UNSUPPORTED_TAG},
        {"%YAML", OV_VALUE_ERR_SYNTAX},
        {"%YAML 1.", OV_VALUE_ERR_SYNTAX},
        {"%YAML 1.2", OV_VALUE_ERR_SYNTAX},
        {"%YAML 1.2\n", OV_VALUE_ERR_SYNTAX},
    };
    testrun(all_fail(bad, COUNT(bad)));

    /* block nodes are complete at every end of the input */
    static const yaml_good good[] = {
        {"a", "\"a\""},
        {"a:", "{\"a\":~}"},
        {"a: ", "{\"a\":~}"},
        {"a: b", "{\"a\":\"b\"}"},
        {"a:\n  b:", "{\"a\":{\"b\":~}}"},
        {"a:\n  ", "{\"a\":~}"},
        {"-", "[~]"},
        {"- ", "[~]"},
        {"- a\n-", "[\"a\",~]"},
        {"- - ", "[[~]]"},
        {"a: |", "{\"a\":\"\"}"},
        {"a: |\n", "{\"a\":\"\"}"},
        {"a: |\n  x", "{\"a\":\"x\\x0A\"}"},
        {"a: >-\n  x\n  y", "{\"a\":\"x y\"}"},
        {"a: &x", "{\"a\":~}"},
        {"a: !!str", "{\"a\":\"\"}"},
        {"--", "\"--\""},
        {"---", "~"},
        {"..", "\"..\""},
        {"...", "~"},
        {"%YAML 1.2\n---", "~"},
        {"a: 1 #", "{\"a\":i1}"},
    };
    testrun(all_decode(good, COUNT(good)));

    /* every prefix of a document of all constructs: a value, or an error
     * with a code, a message and a position inside of the prefix */
    static const char doc[] = "%YAML 1.2\n"
                              "--- # comment\n"
                              "plain: text with spaces # c\n"
                              "numbers: [1, -2, 0x1f, 0o7, 1.5e-3, true, ~]\n"
                              "dq: \"a\\tb\\u00e9 \\\"q\\\"\"\n"
                              "sq: 'it''s'\n"
                              "lit: |-\n"
                              "  line1\n"
                              "    line2\n"
                              "\n"
                              "fold: >+\n"
                              "  a\n"
                              "  b\n"
                              "\n"
                              "base: &base\n"
                              "  k1: v1\n"
                              "  k2: {x: 1, \"y\": [2, 3]}\n"
                              "derived:\n"
                              "  <<: *base\n"
                              "  k3: !!str 42\n"
                              "seq:\n"
                              "- a\n"
                              "- - b\n"
                              "  - c: d\n"
                              "    e: *base\n"
                              "-\n"
                              "  multi\n"
                              "  line\n"
                              "\"quoted key\": [\n"
                              "  1, # one\n"
                              "  2\n"
                              " ]\n"
                              "...\n";
    const size_t size = sizeof(doc) - 1;
    ov_value_config cfg = ov_value_config_default();
    size_t complete = 0;

    for (size_t n = 0; n <= size; n++) {
        ov_value_error err;
        memset(&err, 0xff, sizeof(err));
        ov_value *v = ov_value_yaml_parse(doc, n, cfg, &err);
        if (v) {
            testrun(OV_VALUE_OK == err.code);
            complete++;
        } else {
            testrun(OV_VALUE_ERR_SYNTAX == err.code ||
                    OV_VALUE_ERR_UNEXPECTED_EOF == err.code ||
                    OV_VALUE_ERR_INVALID_ESCAPE == err.code ||
                    OV_VALUE_ERR_INDENTATION == err.code ||
                    OV_VALUE_ERR_UNKNOWN_ANCHOR == err.code ||
                    OV_VALUE_ERR_UNSUPPORTED_TAG == err.code ||
                    OV_VALUE_ERR_UTF8 == err.code);
            testrun(err.offset <= n);
            testrun(err.line >= 1 && err.column >= 1);
            testrun(0 != err.message[0]);
        }
        v = ov_value_free(v);

        memset(&err, 0xff, sizeof(err));
        v = ov_value_yaml_parse_stream(doc, n, cfg, &err);
        if (v) {
            testrun(ov_value_is_array(v));
            testrun(OV_VALUE_OK == err.code);
        } else {
            testrun(OV_VALUE_OK != err.code);
            testrun(err.offset <= n);
            testrun(0 != err.message[0]);
        }
        v = ov_value_free(v);
    }
    testrun(complete > 50 && complete < size);

    testrun(decodes(doc,
                    "{\"plain\":\"text with spaces\","
                    "\"numbers\":[i1,i-2,i31,i7,d0.0015,T,~],"
                    "\"dq\":\"a\\x09b\\xC3\\xA9 \\\"q\\\"\",\"sq\":\"it's\","
                    "\"lit\":\"line1\\x0A  line2\",\"fold\":\"a b\\x0A\\x0A\","
                    "\"base\":{\"k1\":\"v1\",\"k2\":{\"x\":i1,\"y\":[i2,i3]}},"
                    "\"derived\":{\"k3\":\"42\",\"k1\":\"v1\","
                    "\"k2\":{\"x\":i1,\"y\":[i2,i3]}},"
                    "\"seq\":[\"a\",[\"b\",{\"c\":\"d\",\"e\":{\"k1\":\"v1\","
                    "\"k2\":{\"x\":i1,\"y\":[i2,i3]}}}],\"multi line\"],"
                    "\"quoted key\":[i1,i2]}"));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      FILES
 *
 *      ------------------------------------------------------------------------
 */

static bool write_file(const char *path, const char *data, size_t size) {
    FILE *f = fopen(path, "wb");
    if (!f)
        return false;
    bool ok = (size == fwrite(data, 1, size, f));
    return (0 == fclose(f)) && ok;
}

/*----------------------------------------------------------------------------*/

/* The log output of parsing in, to stdout by default */
static char *log_of_parse(const char *in, ov_value **out) {

    char path[] = "/tmp/ov_yaml_warn_XXXXXX";
    int fd = mkstemp(path);
    if (0 > fd)
        return NULL;

    fflush(stdout);
    int saved = dup(STDOUT_FILENO);
    dup2(fd, STDOUT_FILENO);

    *out = ov_value_yaml_parse(in, strlen(in), ov_value_config_default(),
                               NULL);

    fflush(stdout);
    dup2(saved, STDOUT_FILENO);
    close(saved);

    char *text = calloc(1, 4096);
    if (text) {
        lseek(fd, 0, SEEK_SET);
        ssize_t n = read(fd, text, 4095);
        if (0 > n)
            text[0] = 0;
    }

    close(fd);
    unlink(path);
    return text;
}

int test_yaml_yaml11_bool_warning(void) {

    ov_value *v = NULL;
    char *log = log_of_parse("a: yes\nb: \"no\"\nc: yesterday\nd: true\n"
                             "e: Off\n",
                             &v);
    testrun(log && v);

    /* still strings, as YAML 1.2 says */
    testrun(ov_value_is_string(ov_value_object_get(v, "a")));
    testrun(ov_value_is_string(ov_value_object_get(v, "b")));
    testrun(ov_value_is_string(ov_value_object_get(v, "e")));
    testrun(ov_value_is_true(ov_value_object_get(v, "d")));

    /* told for the plain ones only */
    testrun(0 != strstr(log, "yes is a string"));
    testrun(0 != strstr(log, "Off is a string"));
    testrun(0 == strstr(log, "no is a string"));
    testrun(0 == strstr(log, "yesterday is a string"));

    free(log);
    ov_value_free(v);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_value_yaml_read_file(void) {

    ov_value_config cfg = ov_value_config_default();
    ov_value_error err;

    memset(&err, 0xff, sizeof(err));
    testrun(NULL == ov_value_yaml_read_file(NULL, cfg, &err));
    testrun(OV_VALUE_ERR_INVALID_ARG == err.code && 0 != err.message[0]);
    memset(&err, 0xff, sizeof(err));
    testrun(NULL == ov_value_yaml_read_file("", cfg, &err));
    testrun(OV_VALUE_ERR_INVALID_ARG == err.code);
    testrun(NULL == ov_value_yaml_read_file(NULL, cfg, NULL));

    char path[] = "/tmp/ov_value_yaml_decode_XXXXXX";
    int fd = mkstemp(path);
    testrun(fd >= 0);
    close(fd);

    /* an empty file is the null document */
    ov_value *v = ov_value_yaml_read_file(path, cfg, &err);
    testrun(ov_value_is_null(v));
    testrun(OV_VALUE_OK == err.code);
    v = ov_value_free(v);

    static const char good[] = "a: 1\nt:\n  b: [x, 2.5]\n";
    testrun(write_file(path, good, sizeof(good) - 1));
    memset(&err, 0xff, sizeof(err));
    v = ov_value_yaml_read_file(path, cfg, &err);
    char *s = sig(v);
    testrun(s && 0 == strcmp(s, "{\"a\":i1,\"t\":{\"b\":[\"x\",d2.5]}}"));
    testrun(OV_VALUE_OK == err.code);
    free(s);
    v = ov_value_free(v);
    v = ov_value_yaml_read_file(path, cfg, NULL);
    testrun(v);
    v = ov_value_free(v);

    /* the limits of the config hold for files */
    cfg.limits.max_input_size = sizeof(good) - 2;
    testrun(NULL == ov_value_yaml_read_file(path, cfg, &err));
    testrun(OV_VALUE_ERR_IO == err.code ||
            OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);
    cfg.limits.max_input_size = sizeof(good) - 1;
    v = ov_value_yaml_read_file(path, cfg, &err);
    testrun(v);
    v = ov_value_free(v);
    cfg = ov_value_config_default();
    cfg.limits.max_depth = 2;
    testrun(NULL == ov_value_yaml_read_file(path, cfg, &err));
    testrun(OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);
    cfg = ov_value_config_default();

    /* errors of the content come with their position */
    static const char bad[] = "a: 1\nb: [1,\n";
    testrun(write_file(path, bad, sizeof(bad) - 1));
    testrun(NULL == ov_value_yaml_read_file(path, cfg, &err));
    testrun(OV_VALUE_ERR_UNEXPECTED_EOF == err.code);
    testrun(3 == err.line && 1 == err.column);

    /* a file is one document */
    static const char two[] = "a: 1\n---\nb: 2\n";
    testrun(write_file(path, two, sizeof(two) - 1));
    testrun(NULL == ov_value_yaml_read_file(path, cfg, &err));
    testrun(OV_VALUE_ERR_SYNTAX == err.code && 2 == err.line);

    /* a zero byte in a file */
    static const char nul[] = "a: 1\n\0b: 2\n";
    testrun(write_file(path, nul, sizeof(nul) - 1));
    testrun(NULL == ov_value_yaml_read_file(path, cfg, &err));
    testrun(OV_VALUE_ERR_SYNTAX == err.code && 5 == err.offset);

    testrun(0 == unlink(path));

    /* no file */
    memset(&err, 0xff, sizeof(err));
    testrun(NULL == ov_value_yaml_read_file(path, cfg, &err));
    testrun(OV_VALUE_ERR_IO == err.code && 0 != err.message[0]);
    testrun(NULL == ov_value_yaml_read_file(path, cfg, NULL));
    testrun(NULL == ov_value_yaml_read_file("/tmp", cfg, &err));
    testrun(OV_VALUE_ERR_IO == err.code);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_value_yaml_parse_arguments);
    testrun_test(test_yaml_scalar_documents);
    testrun_test(test_yaml_block_mappings);
    testrun_test(test_yaml_block_sequences);
    testrun_test(test_yaml_tabs_and_indentation);
    testrun_test(test_yaml_comments);
    testrun_test(test_yaml_flow_sequences);
    testrun_test(test_yaml_flow_mappings);
    testrun_test(test_yaml_duplicate_keys);
    testrun_test(test_yaml_anchors_and_aliases);
    testrun_test(test_yaml_merge_keys);
    testrun_test(test_yaml_tags);
    testrun_test(test_yaml_documents);
    testrun_test(test_ov_value_yaml_parse_stream);
    testrun_test(test_yaml_limit_depth);
    testrun_test(test_yaml_limit_nodes);
    testrun_test(test_yaml_limit_aliases);
    testrun_test(test_yaml_limit_string_length_and_input_size);
    testrun_test(test_yaml_error_position);
    testrun_test(test_yaml_utf8_nul_bom);
    testrun_test(test_yaml_truncated_input);
    testrun_test(test_ov_value_yaml_read_file);
    testrun_test(test_yaml_yaml11_bool_warning);
    return testrun_counter;
}

testrun_run(all_tests);
