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
        @file           ov_value_yaml_encode_test.c
        @author         Markus Töpfer

        @date           2026-12-10

        @ingroup        ov_value

        @brief          Unit tests of the YAML 1.2 block and flow encoder
                        (ov_value_yaml_encode.c).

                        The text the encoder writes is compared exactly in both
                        block and flow styles, and every value written must be
                        read back as the same tree by ov_value_yaml_parse
                        (types and key order preserved).

        ------------------------------------------------------------------------
*/
#include "ov_value_yaml_encode.c"

#include <float.h>
#include <ov_test/testrun.h>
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

/* Same tree, same types, same key order. */
static bool same_tree(const ov_value *a, const ov_value *b) {

    if (!ov_value_cast(a) || !ov_value_cast(b) || a->type != b->type)
        return false;

    switch (a->type) {
    case OV_VALUE_NULL:
        return true;
    case OV_VALUE_BOOL:
        return a->as.boolean == b->as.boolean;
    case OV_VALUE_INT:
        return a->as.i64 == b->as.i64;
    case OV_VALUE_DOUBLE:
        if (isnan(a->as.f64) || isnan(b->as.f64))
            return isnan(a->as.f64) && isnan(b->as.f64);
        return a->as.f64 == b->as.f64 &&
               signbit(a->as.f64) == signbit(b->as.f64);
    case OV_VALUE_STRING:
        return a->size == b->size &&
               0 == memcmp(ov_value_get_string(a), ov_value_get_string(b),
                           a->size);
    case OV_VALUE_BYTES:
        return a->size == b->size &&
               (0 == a->size ||
                0 == memcmp(a->as.heap.data, b->as.heap.data, a->size));
    case OV_VALUE_ARRAY:
        if (a->size != b->size)
            return false;
        for (uint32_t i = 0; i < a->size; i++)
            if (!same_tree(a->as.arr.items[i], b->as.arr.items[i]))
                return false;
        return true;
    case OV_VALUE_OBJECT:
        if (a->size != b->size)
            return false;
        for (uint32_t i = 0; i < a->size; i++) {
            const OvValueEntry *ea = &a->as.obj.entries[i];
            const OvValueEntry *eb = &b->as.obj.entries[i];
            if (ea->key_len != eb->key_len ||
                (ea->key_len > 0 && 0 != memcmp(ea->key, eb->key, ea->key_len)))
                return false;
            if (!same_tree(ea->val, eb->val))
                return false;
        }
        return true;
    default:
        return false;
    }
}

/* v is written in block style (exact text if given) and read back as v */
static bool encodes_block(const ov_value *v, const char *text) {

    char *yaml = ov_value_yaml_encode(v);
    ov_value_error err = {0};
    ov_value *back =
        yaml ? ov_value_yaml_parse(yaml, strlen(yaml),
                                   ov_value_config_default(), &err)
             : NULL;
    bool ok = (NULL != yaml) && (!text || 0 == strcmp(yaml, text)) &&
              same_tree(v, back);
    if (!ok) {
        char *s = sig(v);
        char *t = sig(back);
        fprintf(stderr,
                "\t[block]\n\tvalue  %s\n\texpect <%s>\n\tgot    <%s>\n\tback   "
                "%s (%d: %s)\n",
                s ? s : "?", text ? text : "(any)", yaml ? yaml : "(null)",
                t ? t : "?", (int)err.code, err.message);
        free(s);
        free(t);
    }
    free(yaml);
    ov_value_free(back);
    return ok;
}

/* v is written in flow style (exact text if given) and read back as v */
static bool encodes_flow(const ov_value *v, const char *text) {

    char *yaml = ov_value_yaml_encode_flow(v);
    ov_value_error err = {0};
    ov_value *back =
        yaml ? ov_value_yaml_parse(yaml, strlen(yaml),
                                   ov_value_config_default(), &err)
             : NULL;
    bool ok = (NULL != yaml) && (!text || 0 == strcmp(yaml, text)) &&
              same_tree(v, back);
    if (!ok) {
        char *s = sig(v);
        char *t = sig(back);
        fprintf(stderr,
                "\t[flow]\n\tvalue  %s\n\texpect <%s>\n\tgot    <%s>\n\tback   "
                "%s (%d: %s)\n",
                s ? s : "?", text ? text : "(any)", yaml ? yaml : "(null)",
                t ? t : "?", (int)err.code, err.message);
        free(s);
        free(t);
    }
    free(yaml);
    ov_value_free(back);
    return ok;
}

/* v is written in both block and flow styles and read back as v; takes v */
static bool encodes_both_take(ov_value *v, const char *block_text,
                              const char *flow_text) {
    bool ok = v && encodes_block(v, block_text) && encodes_flow(v, flow_text);
    ov_value_free(v);
    return ok;
}

/* the tree of a JSON text, to build test values */
static ov_value *tree(const char *json) {
    ov_value *v = ov_value_json_decode(json);
    if (!v)
        fprintf(stderr, "\tno JSON: %s\n", json);
    return v;
}

static bool encodes_json(const char *json, const char *block_text,
                         const char *flow_text) {
    ov_value *v = tree(json);
    bool ok = v && encodes_block(v, block_text) && encodes_flow(v, flow_text);
    ov_value_free(v);
    return ok;
}

/* Build a nested array of `depth` arrays with `leaf` (or empty innermost). */
static ov_value *nested_arrays(size_t depth, ov_value *leaf) {
    ov_value *root = ov_value_array();
    if (!root) {
        ov_value_free(leaf);
        return NULL;
    }
    ov_value *cur = root;
    for (size_t i = 1; i < depth; i++) {
        ov_value *child = ov_value_array();
        if (!child || !ov_value_array_push(cur, child)) {
            ov_value_free(child);
            ov_value_free(leaf);
            return ov_value_free(root);
        }
        cur = child;
    }
    if (leaf && !ov_value_array_push(cur, leaf)) {
        ov_value_free(leaf);
        return ov_value_free(root);
    }
    return root;
}

/* Build a nested object of `depth` objects with `leaf` under key "a". */
static ov_value *nested_objects(size_t depth, ov_value *leaf) {
    ov_value *root = ov_value_object();
    if (!root) {
        ov_value_free(leaf);
        return NULL;
    }
    ov_value *cur = root;
    for (size_t i = 1; i < depth; i++) {
        ov_value *child = ov_value_object();
        if (!child || !ov_value_object_set(cur, "a", child)) {
            ov_value_free(child);
            ov_value_free(leaf);
            return ov_value_free(root);
        }
        cur = child;
    }
    if (leaf && !ov_value_object_set(cur, "a", leaf)) {
        ov_value_free(leaf);
        return ov_value_free(root);
    }
    return root;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ARGUMENTS & INDENTATION
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_value_yaml_encode_arguments(void) {

    testrun(NULL == ov_value_yaml_encode(NULL));
    testrun(NULL == ov_value_yaml_encode_indent(NULL, 2));
    testrun(NULL == ov_value_yaml_encode_indent(NULL, 0));
    testrun(NULL == ov_value_yaml_encode_flow(NULL));

    /* forged value with wrong magic is refused */
    ov_value bad = {0};
    bad.type = OV_VALUE_INT;
    testrun(NULL == ov_value_yaml_encode(&bad));
    testrun(NULL == ov_value_yaml_encode_indent(&bad, 4));
    testrun(NULL == ov_value_yaml_encode_flow(&bad));

    /* corrupted type tag on an otherwise valid value is refused */
    ov_value *corrupt = ov_value_null();
    testrun(corrupt);
    corrupt->type = (ov_value_type)99;
    testrun(NULL == ov_value_yaml_encode(corrupt));
    testrun(NULL == ov_value_yaml_encode_flow(corrupt));
    corrupt->type = OV_VALUE_NULL;
    corrupt = ov_value_free(corrupt);

    /* indent_spaces clamping: 0 -> 2, 1..16 kept, >16 -> 16 */
    ov_value *v = tree("{\"a\":{\"b\":[1,2]}}");
    testrun(v);

    char *s0 = ov_value_yaml_encode_indent(v, 0);
    testrun(s0 && 0 == strcmp(s0, "a:\n  b:\n    - 1\n    - 2\n"));
    free(s0);

    char *s1 = ov_value_yaml_encode_indent(v, 1);
    testrun(s1 && 0 == strcmp(s1, "a:\n b:\n  - 1\n  - 2\n"));
    ov_value *back = ov_value_yaml_decode(s1);
    testrun(same_tree(v, back));
    back = ov_value_free(back);
    free(s1);

    char *s4 = ov_value_yaml_encode_indent(v, 4);
    testrun(s4 && 0 == strcmp(s4, "a:\n    b:\n        - 1\n        - 2\n"));
    back = ov_value_yaml_decode(s4);
    testrun(same_tree(v, back));
    back = ov_value_free(back);
    free(s4);

    char *s16 = ov_value_yaml_encode_indent(v, 16);
    char *s99 = ov_value_yaml_encode_indent(v, 99);
    testrun(s16 && s99 && 0 == strcmp(s16, s99));
    back = ov_value_yaml_decode(s16);
    testrun(same_tree(v, back));
    back = ov_value_free(back);
    free(s16);
    free(s99);

    /* deep indentation exceeding the 32-space chunk size of ybuf_indent */
    ov_value *deep = nested_objects(5, ov_value_int(7));
    testrun(deep);
    char *sdeep = ov_value_yaml_encode_indent(deep, 16);
    testrun(sdeep);
    /* level 4 has 4 * 16 = 64 spaces (2 full 32-byte chunks) */
    testrun(NULL != strstr(sdeep, "\n"
                                  "                                "
                                  "                                "
                                  "a: 7\n"));
    back = ov_value_yaml_decode(sdeep);
    testrun(same_tree(deep, back));
    back = ov_value_free(back);
    free(sdeep);
    deep = ov_value_free(deep);

    v = ov_value_free(v);
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      NULL, BOOLEANS, INTEGERS
 *
 *      ------------------------------------------------------------------------
 */

int test_yaml_encode_null_bool_int(void) {

    testrun(encodes_both_take(ov_value_null(), "null\n", "null"));
    testrun(encodes_both_take(ov_value_true(), "true\n", "true"));
    testrun(encodes_both_take(ov_value_false(), "false\n", "false"));

    testrun(encodes_both_take(ov_value_int(0), "0\n", "0"));
    testrun(encodes_both_take(ov_value_int(1), "1\n", "1"));
    testrun(encodes_both_take(ov_value_int(-1), "-1\n", "-1"));
    testrun(encodes_both_take(ov_value_int(42), "42\n", "42"));
    testrun(encodes_both_take(ov_value_int(-9876543210LL), "-9876543210\n",
                              "-9876543210"));
    testrun(encodes_both_take(ov_value_int(INT64_MAX),
                              "9223372036854775807\n",
                              "9223372036854775807"));
    testrun(encodes_both_take(ov_value_int(INT64_MIN),
                              "-9223372036854775808\n",
                              "-9223372036854775808"));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      FLOATS
 *
 *      ------------------------------------------------------------------------
 */

int test_yaml_encode_floats(void) {

    /* Integer-valued doubles get ".0" appended so YAML round-trips them as
     * OV_VALUE_DOUBLE instead of OV_VALUE_INT */
    testrun(encodes_both_take(ov_value_double(0.0), "0.0\n", "0.0"));
    testrun(encodes_both_take(ov_value_double(-0.0), "-0.0\n", "-0.0"));
    testrun(encodes_both_take(ov_value_double(1.0), "1.0\n", "1.0"));
    testrun(encodes_both_take(ov_value_double(-1.0), "-1.0\n", "-1.0"));
    testrun(encodes_both_take(ov_value_double(42.0), "42.0\n", "42.0"));
    testrun(encodes_both_take(ov_value_double(0.5), "0.5\n", "0.5"));
    testrun(encodes_both_take(ov_value_double(-0.25), "-0.25\n", "-0.25"));
    testrun(encodes_both_take(ov_value_double(3.141592653589793), NULL, NULL));
    testrun(encodes_both_take(ov_value_double(0.1), NULL, NULL));
    testrun(encodes_both_take(ov_value_double(1e22), "1.0e+22\n", "1.0e+22"));
    testrun(encodes_both_take(ov_value_double(1.5e-7), "1.5e-07\n", "1.5e-07"));
    testrun(encodes_both_take(ov_value_double(-1e-5), "-1.0e-05\n", "-1.0e-05"));
    testrun(encodes_both_take(ov_value_double(-1e22), NULL, NULL));
    testrun(encodes_both_take(ov_value_double(1e-7), NULL, NULL));
    testrun(encodes_both_take(ov_value_double(DBL_MAX), NULL, NULL));
    testrun(encodes_both_take(ov_value_double(-DBL_MAX), NULL, NULL));
    testrun(encodes_both_take(ov_value_double(DBL_MIN), NULL, NULL));
    testrun(encodes_both_take(ov_value_double(DBL_TRUE_MIN), NULL, NULL));

    /* Non-finite doubles are encoded as null (JSON-compatible) */
    const double nonfin[] = {(double)INFINITY, -(double)INFINITY, (double)NAN};
    for (size_t i = 0; i < sizeof(nonfin) / sizeof(nonfin[0]); i++) {
        ov_value *d = ov_value_double(nonfin[i]);
        testrun(d);

        char *yb = ov_value_yaml_encode(d);
        testrun(yb && 0 == strcmp(yb, "null\n"));
        ov_value *bb = ov_value_yaml_decode(yb);
        testrun(bb && OV_VALUE_NULL == bb->type);
        free(yb);
        ov_value_free(bb);

        char *yf = ov_value_yaml_encode_flow(d);
        testrun(yf && 0 == strcmp(yf, "null"));
        ov_value *bf = ov_value_yaml_decode(yf);
        testrun(bf && OV_VALUE_NULL == bf->type);
        free(yf);
        ov_value_free(bf);

        ov_value_free(d);
    }

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      STRINGS
 *
 *      ------------------------------------------------------------------------
 */

int test_yaml_encode_strings(void) {

    /* Plain safe strings: emitted unquoted in both block and flow */
    static const char *const plain_both[] = {
        "a",
        "hello",
        "hello world",
        "foo_bar-baz.123",
        "foo#bar",
        "http://example.com/a/b?x=1&y=2",
        "a:b",
        "a:1",
        "...more",
        "1.2.3",
        "0x",
        "0o",
        "0x12g",
        "0o78",
        "1e",
        "1e+",
        "1e5x",
        "e5",
        "123abc",
        "true_story",
        "nullish",
        ".infinity",
        "inf",
        "nan",
        "caf\xc3\xa9",
        "\xe2\x82\xac\xf0\x9f\x98\x80",
    };

    for (size_t i = 0; i < sizeof(plain_both) / sizeof(plain_both[0]); i++) {
        const char *s = plain_both[i];
        char block_exp[128] = {0};
        snprintf(block_exp, sizeof(block_exp), "%s\n", s);
        // (a ':' within a flow is refused by older versions of libyaml)
        char flow_exp[128] = {0};
        const char *quote = strchr(s, ':') ? "\"" : "";
        snprintf(flow_exp, sizeof(flow_exp), "%s%s%s", quote, s, quote);
        testrun(encodes_both_take(ov_value_string(s), block_exp, flow_exp));
    }

    /* Empty string and leading/trailing whitespace must be quoted */
    testrun(encodes_both_take(ov_value_string(""), "\"\"\n", "\"\""));
    testrun(encodes_both_take(ov_value_string(" "), "\" \"\n", "\" \""));
    testrun(encodes_both_take(ov_value_string(" lead"), "\" lead\"\n",
                              "\" lead\""));
    testrun(encodes_both_take(ov_value_string("trail "), "\"trail \"\n",
                              "\"trail \""));
    testrun(encodes_both_take(ov_value_string(" both "), "\" both \"\n",
                              "\" both \""));

    /* Document markers must be quoted when standalone or followed by blank */
    testrun(encodes_both_take(ov_value_string("---"), "\"---\"\n", "\"---\""));
    testrun(encodes_both_take(ov_value_string("..."), "\"...\"\n", "\"...\""));
    testrun(encodes_both_take(ov_value_string("--- doc"), "\"--- doc\"\n",
                              "\"--- doc\""));
    testrun(encodes_both_take(ov_value_string("... end"), "\"... end\"\n",
                              "\"... end\""));

    /* Every YAML leading indicator character forces quoting */
    static const char leading_indicators[] = "-?:,[]{}#&*!|>'\"%@`";
    for (size_t i = 0; i < sizeof(leading_indicators) - 1; i++) {
        char raw[4] = {leading_indicators[i], 'x', '\0', '\0'};
        ov_value *v = ov_value_string(raw);
        testrun(v);
        char *yb = ov_value_yaml_encode(v);
        char *yf = ov_value_yaml_encode_flow(v);
        testrun(yb && yb[0] == '"');
        testrun(yf && yf[0] == '"');
        free(yb);
        free(yf);
        testrun(encodes_block(v, NULL));
        testrun(encodes_flow(v, NULL));
        ov_value_free(v);
    }

    /* YAML 1.2 Core Schema typed scalars must be quoted when stored as string
     * so they do not decode back as null, bool, int, or double */
    static const char *const typed_scalars[] = {
        "~",     "null",  "Null",  "NULL", "true",  "True",   "TRUE",  "false",
        "False", "FALSE", "0",     "42",   "-42",   "+42",    "0x1a",  "0o77",
        "0.0",   "-0.0",  "3.14",  "1e5",  "1.5e-3",
        /* we read these as strings, another reader as floats */
        ".inf",  "+.inf", "-.inf", ".Inf", "-.INF", ".nan",  ".NaN",  ".NAN",
        /* booleans to a YAML 1.1 reader */
        "yes",   "Yes",   "YES",   "no",   "No",    "NO",     "on",    "On",
        "ON",    "off",   "Off",   "OFF",  "y",     "Y",      "n",     "N",
        /* numbers to a YAML 1.1 reader */
        "1_0.5e+3", ".5_0", "685.230_15e+03",
    };

    for (size_t i = 0; i < sizeof(typed_scalars) / sizeof(typed_scalars[0]);
         i++) {
        const char *s = typed_scalars[i];
        char block_exp[64] = {0};
        char flow_exp[64] = {0};
        snprintf(block_exp, sizeof(block_exp), "\"%s\"\n", s);
        snprintf(flow_exp, sizeof(flow_exp), "\"%s\"", s);
        testrun(encodes_both_take(ov_value_string(s), block_exp, flow_exp));
    }

    /* Only the words themselves */
    testrun(encodes_both_take(ov_value_string("yesterday"), "yesterday\n",
                              "yesterday"));
    testrun(encodes_both_take(ov_value_string("nope"), "nope\n", "nope"));

    /* Interior ':' and '#' triggers */
    testrun(encodes_both_take(ov_value_string("a:"), "\"a:\"\n", "\"a:\""));
    testrun(
        encodes_both_take(ov_value_string("a: b"), "\"a: b\"\n", "\"a: b\""));
    testrun(
        encodes_both_take(ov_value_string("a #b"), "\"a #b\"\n", "\"a #b\""));
    testrun(encodes_both_take(ov_value_string("a\t#b"), "\"a\\t#b\"\n",
                              "\"a\\t#b\""));

    /* Flow indicators inside a string: unquoted in block, quoted in flow */
    static const char *const flow_only_quoted[] = {
        "a,b", "a[b", "a]b", "a{b", "a}b", "a:,", "a:]", "a:}", "a:[", "a:{",
    };
    for (size_t i = 0;
         i < sizeof(flow_only_quoted) / sizeof(flow_only_quoted[0]); i++) {
        const char *s = flow_only_quoted[i];
        char block_exp[64] = {0};
        char flow_exp[64] = {0};
        snprintf(block_exp, sizeof(block_exp), "%s\n", s);
        snprintf(flow_exp, sizeof(flow_exp), "\"%s\"", s);
        testrun(encodes_both_take(ov_value_string(s), block_exp, flow_exp));
    }

    /* Interior '"' and '\\' do not force quoting on their own */
    testrun(encodes_both_take(ov_value_string("a\"b\\c"), "a\"b\\c\n",
                              "a\"b\\c"));

    /* All double-quoted escape sequences (triggered by leading '"' or ctrl) */
    testrun(encodes_both_take(ov_value_string("\"a\"b\\c"),
                              "\"\\\"a\\\"b\\\\c\"\n",
                              "\"\\\"a\\\"b\\\\c\""));
    testrun(encodes_both_take(ov_value_string("\a\b\t\n\v\f\r\x1b"),
                              "\"\\a\\b\\t\\n\\v\\f\\r\\e\"\n",
                              "\"\\a\\b\\t\\n\\v\\f\\r\\e\""));
    testrun(encodes_both_take(ov_value_string("\x01\x02\x1f\x7f"),
                              "\"\\x01\\x02\\x1F\\x7F\"\n",
                              "\"\\x01\\x02\\x1F\\x7F\""));

    /* Embedded NUL bytes via ov_value_string_len are escaped as \x00 by the
     * encoder (note: ov_value_yaml_parse deliberately refuses U+0000 escapes) */
    ov_value *with_nul = ov_value_string_len("a\0b\0", 4);
    testrun(with_nul);
    char *nb = ov_value_yaml_encode(with_nul);
    char *nf = ov_value_yaml_encode_flow(with_nul);
    testrun(nb && 0 == strcmp(nb, "\"a\\x00b\\x00\"\n"));
    testrun(nf && 0 == strcmp(nf, "\"a\\x00b\\x00\""));
    free(nb);
    free(nf);
    ov_value_free(with_nul);

    /* Merge indicator "<<" as a VALUE (not a key) does not need quoting */
    testrun(encodes_both_take(ov_value_string("<<"), "<<\n", "<<"));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      BYTES
 *
 *      ------------------------------------------------------------------------
 */

int test_yaml_encode_bytes(void) {

    /* Empty bytes -> quoted empty string */
    ov_value *empty = ov_value_bytes(NULL, 0);
    testrun(empty);
    char *yb = ov_value_yaml_encode(empty);
    char *yf = ov_value_yaml_encode_flow(empty);
    testrun(yb && 0 == strcmp(yb, "\"\"\n"));
    testrun(yf && 0 == strcmp(yf, "\"\""));
    ov_value *back = ov_value_yaml_decode(yb);
    testrun(back && OV_VALUE_STRING == back->type && 0 == back->size);
    ov_value_free(back);
    free(yb);
    free(yf);
    ov_value_free(empty);

    /* Non-empty bytes -> base64 double-quoted string */
    const uint8_t raw[] = {0x00, 0x01, 0x02, 'A', 'B', 'C', 0xfe, 0xff};
    ov_value *bin = ov_value_bytes(raw, sizeof(raw));
    testrun(bin);
    /* Base64 of {00 01 02 41 42 43 fe ff} is "AAECQUJD/v8=" */
    yb = ov_value_yaml_encode(bin);
    yf = ov_value_yaml_encode_flow(bin);
    testrun(yb && 0 == strcmp(yb, "\"AAECQUJD/v8=\"\n"));
    testrun(yf && 0 == strcmp(yf, "\"AAECQUJD/v8=\""));
    back = ov_value_yaml_decode(yb);
    testrun(back && OV_VALUE_STRING == back->type &&
            0 == strcmp(ov_value_get_string(back), "AAECQUJD/v8="));
    ov_value_free(back);
    free(yb);
    free(yf);
    ov_value_free(bin);

    /* Bytes inside an object */
    const uint8_t hi[] = {'h', 'i'};
    ov_value *obj = ov_value_object();
    testrun(obj && ov_value_object_set(obj, "data", ov_value_bytes(hi, 2)));
    yb = ov_value_yaml_encode(obj);
    yf = ov_value_yaml_encode_flow(obj);
    testrun(yb && 0 == strcmp(yb, "data: \"aGk=\"\n"));
    testrun(yf && 0 == strcmp(yf, "{data: \"aGk=\"}"));
    free(yb);
    free(yf);
    ov_value_free(obj);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      KEYS
 *
 *      ------------------------------------------------------------------------
 */

int test_yaml_encode_keys(void) {

    /* Keys that do NOT need quoting in block or flow */
    static const char *const bare_keys[] = {
        "a",   "foo_bar", "a:b",  "a#b",     "a b",
        "123abc", "nullish", "yesno", "caf\xc3\xa9",
    };

    for (size_t i = 0; i < sizeof(bare_keys) / sizeof(bare_keys[0]); i++) {
        const char *k = bare_keys[i];
        ov_value *obj = ov_value_object();
        testrun(obj && ov_value_object_set(obj, k, ov_value_int(1)));
        char block_exp[128] = {0};
        char flow_exp[128] = {0};
        snprintf(block_exp, sizeof(block_exp), "%s: 1\n", k);
        const char *quote = strchr(k, ':') ? "\"" : "";
        snprintf(flow_exp, sizeof(flow_exp), "{%s%s%s: 1}", quote, k, quote);
        testrun(encodes_both_take(obj, block_exp, flow_exp));
    }

    /* Keys that MUST be quoted in both block and flow */
    static const struct {
        const char *key;
        size_t len;
        const char *quoted;
    } quoted_keys[] = {
        {"", 0, "\"\""},
        {"<<", 2, "\"<<\""},
        {"---", 3, "\"---\""},
        {"...", 3, "\"...\""},
        {" a", 2, "\" a\""},
        {"a ", 2, "\"a \""},
        {"-a", 2, "\"-a\""},
        {"?a", 2, "\"?a\""},
        {":a", 2, "\":a\""},
        {"#a", 2, "\"#a\""},
        {"&a", 2, "\"&a\""},
        {"*a", 2, "\"*a\""},
        {"!a", 2, "\"!a\""},
        {"|a", 2, "\"|a\""},
        {">a", 2, "\">a\""},
        {"'a", 2, "\"'a\""},
        {"\"a", 2, "\"\\\"a\""},
        {"%a", 2, "\"%a\""},
        {"@a", 2, "\"@a\""},
        {"`a", 2, "\"`a\""},
        {"a: b", 4, "\"a: b\""},
        {"a:", 2, "\"a:\""},
        {"a #b", 4, "\"a #b\""},
        {"a,b", 3, "\"a,b\""},
        {"a[b", 3, "\"a[b\""},
        {"a]b", 3, "\"a]b\""},
        {"a{b", 3, "\"a{b\""},
        {"a}b", 3, "\"a}b\""},
        {"a\nb", 3, "\"a\\nb\""},
        {"a\tb", 3, "\"a\\tb\""},
        {"\"a\\b", 4, "\"\\\"a\\\\b\""},
        {"a\x01" "b", 3, "\"a\\x01b\""},
        /* keys of ov_value are strings whatever they look like: to another
         * reader these bare were keys of null, bool, int or float */
        {"null", 4, "\"null\""},
        {"~", 1, "\"~\""},
        {"true", 4, "\"true\""},
        {"False", 5, "\"False\""},
        {"yes", 3, "\"yes\""},
        {"Off", 3, "\"Off\""},
        {"n", 1, "\"n\""},
        {"123", 3, "\"123\""},
        {"-1", 2, "\"-1\""},
        {"0x1F", 4, "\"0x1F\""},
        /* ... whatever the range: no numbers to ours, but to others */
        {"0x1234567890abcdef12", 20, "\"0x1234567890abcdef12\""},
        {"0o7777777777777777777777777", 27, "\"0o7777777777777777777777777\""},
        {"1e999", 5, "\"1e999\""},
        {"-1.5E+999", 9, "\"-1.5E+999\""},
        {"1.5", 3, "\"1.5\""},
        {".inf", 4, "\".inf\""},
        {".nan", 4, "\".nan\""},
    };

    for (size_t i = 0; i < sizeof(quoted_keys) / sizeof(quoted_keys[0]); i++) {
        ov_value *obj = ov_value_object();
        testrun(obj && ov_value_object_set_len(obj, quoted_keys[i].key,
                                               quoted_keys[i].len,
                                               ov_value_int(1)));
        char block_exp[128] = {0};
        char flow_exp[128] = {0};
        snprintf(block_exp, sizeof(block_exp), "%s: 1\n",
                 quoted_keys[i].quoted);
        snprintf(flow_exp, sizeof(flow_exp), "{%s: 1}", quoted_keys[i].quoted);
        testrun(encodes_both_take(obj, block_exp, flow_exp));
    }

    /* and they come back as the very keys */
    ov_value *obj = tree("{\"null\":null,\"123\":123,\"true\":true,"
                         "\".inf\":\".inf\"}");
    testrun(obj);
    char *yb = ov_value_yaml_encode(obj);
    char *yf = ov_value_yaml_encode_flow(obj);
    testrun(yb && yf);
    ov_value *back_b = ov_value_yaml_decode(yb);
    ov_value *back_f = ov_value_yaml_decode(yf);
    testrun(ov_value_equals(obj, back_b) && ov_value_equals(obj, back_f));
    testrun(ov_value_is_string(ov_value_object_get(back_b, ".inf")));
    free(yb);
    free(yf);
    ov_value_free(back_b);
    ov_value_free(back_f);
    ov_value_free(obj);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ARRAYS
 *
 *      ------------------------------------------------------------------------
 */

int test_yaml_encode_arrays(void) {

    testrun(encodes_json("[]", "[]\n", "[]"));
    testrun(encodes_json("[1]", "- 1\n", "[1]"));
    testrun(encodes_json("[1,2,3]", "- 1\n- 2\n- 3\n", "[1, 2, 3]"));
    testrun(encodes_json("[null,true,false,1,1.5,\"x\"]",
                         "- null\n- true\n- false\n- 1\n- 1.5\n- x\n",
                         "[null, true, false, 1, 1.5, x]"));

    /* Empty containers inside an array stay inline */
    testrun(encodes_json("[[]]", "- []\n", "[[]]"));
    testrun(encodes_json("[{}]", "- {}\n", "[{}]"));
    testrun(encodes_json("[[],{}]", "- []\n- {}\n", "[[], {}]"));

    /* Non-empty containers inside an array start on a new indented line */
    testrun(encodes_json("[[1,2],[3]]",
                         "-\n  - 1\n  - 2\n-\n  - 3\n",
                         "[[1, 2], [3]]"));
    testrun(encodes_json("[{\"a\":1,\"b\":2},{\"c\":3}]",
                         "-\n  a: 1\n  b: 2\n-\n  c: 3\n",
                         "[{a: 1, b: 2}, {c: 3}]"));
    testrun(encodes_json("[1,[2,{\"k\":[3,4]}],{},[]]",
                         "- 1\n"
                         "-\n"
                         "  - 2\n"
                         "  -\n"
                         "    k:\n"
                         "      - 3\n"
                         "      - 4\n"
                         "- {}\n"
                         "- []\n",
                         "[1, [2, {k: [3, 4]}], {}, []]"));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      OBJECTS
 *
 *      ------------------------------------------------------------------------
 */

int test_yaml_encode_objects(void) {

    testrun(encodes_json("{}", "{}\n", "{}"));
    testrun(encodes_json("{\"a\":1}", "a: 1\n", "{a: 1}"));
    testrun(encodes_json("{\"z\":1,\"a\":2,\"m\":3}",
                         "z: 1\na: 2\nm: 3\n",
                         "{z: 1, a: 2, m: 3}"));

    /* Empty container values stay inline */
    testrun(encodes_json("{\"a\":[],\"b\":{}}",
                         "a: []\nb: {}\n",
                         "{a: [], b: {}}"));

    /* Non-empty container values start on a new indented line */
    testrun(encodes_json("{\"a\":[1,2],\"b\":{\"c\":3,\"d\":4}}",
                         "a:\n  - 1\n  - 2\nb:\n  c: 3\n  d: 4\n",
                         "{a: [1, 2], b: {c: 3, d: 4}}"));

    /* Mixed scalars, empty containers, and nested containers */
    testrun(encodes_json(
        "{\"title\":\"demo\",\"empty_a\":[],\"empty_o\":{},\"nested\":{\"x\":"
        "[{\"y\":true}],\"z\":null}}",
        "title: demo\n"
        "empty_a: []\n"
        "empty_o: {}\n"
        "nested:\n"
        "  x:\n"
        "    -\n"
        "      \"y\": true\n"
        "  z: null\n",
        "{title: demo, empty_a: [], empty_o: {}, nested: {x: [{\"y\": true}], "
        "z: "
        "null}}"));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      DEPTH LIMIT
 *
 *      ------------------------------------------------------------------------
 */

int test_yaml_encode_depth(void) {

    /* Root container is at depth 0, so YAML_ENCODE_MAX_DEPTH nested containers
     * holding a scalar reach depth == YAML_ENCODE_MAX_DEPTH (allowed), while
     * YAML_ENCODE_MAX_DEPTH + 1 nested containers holding a scalar reach
     * depth == YAML_ENCODE_MAX_DEPTH + 1 (refused). */
    const size_t max_d = YAML_ENCODE_MAX_DEPTH;

    ov_value *ok_arr = nested_arrays(max_d, ov_value_int(1));
    testrun(ok_arr);
    char *yb = ov_value_yaml_encode(ok_arr);
    char *yf = ov_value_yaml_encode_flow(ok_arr);
    testrun(yb && yf);

    ov_value_config cfg = ov_value_config_default();
    cfg.limits.max_depth = max_d;
    ov_value *back_b = ov_value_yaml_parse(yb, strlen(yb), cfg, NULL);
    ov_value *back_f = ov_value_yaml_parse(yf, strlen(yf), cfg, NULL);
    testrun(same_tree(ok_arr, back_b));
    testrun(same_tree(ok_arr, back_f));
    ov_value_free(back_b);
    ov_value_free(back_f);
    free(yb);
    free(yf);
    ov_value_free(ok_arr);

    ov_value *too_deep_arr = nested_arrays(max_d + 1, ov_value_int(1));
    testrun(too_deep_arr);
    testrun(NULL == ov_value_yaml_encode(too_deep_arr));
    testrun(NULL == ov_value_yaml_encode_flow(too_deep_arr));
    ov_value_free(too_deep_arr);

    ov_value *ok_obj = nested_objects(max_d, ov_value_int(1));
    testrun(ok_obj);
    yb = ov_value_yaml_encode(ok_obj);
    yf = ov_value_yaml_encode_flow(ok_obj);
    testrun(yb && yf);
    back_b = ov_value_yaml_parse(yb, strlen(yb), cfg, NULL);
    back_f = ov_value_yaml_parse(yf, strlen(yf), cfg, NULL);
    testrun(same_tree(ok_obj, back_b));
    testrun(same_tree(ok_obj, back_f));
    ov_value_free(back_b);
    ov_value_free(back_f);
    free(yb);
    free(yf);
    ov_value_free(ok_obj);

    ov_value *too_deep_obj = nested_objects(max_d + 1, ov_value_int(1));
    testrun(too_deep_obj);
    testrun(NULL == ov_value_yaml_encode(too_deep_obj));
    testrun(NULL == ov_value_yaml_encode_flow(too_deep_obj));
    ov_value_free(too_deep_obj);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ROUND TRIPS & IDEMPOTENCE
 *
 *      ------------------------------------------------------------------------
 */

int test_yaml_encode_round_trip(void) {

    static const char *const docs[] = {
        "null",
        "true",
        "false",
        "0",
        "-42",
        "1.5",
        "\"\"",
        "\"plain text\"",
        "\"---\"",
        "\"...\"",
        "\"true\"",
        "\"null\"",
        "\"123\"",
        "[]",
        "{}",
        "[[],[{}],{\"a\":[]}]",
        "{\"a\":-1,\"b\":1.5,\"c\":true,\"d\":false,\"e\":null,\"f\":\"\"}",
        "{\"s\":\"q\\\"b\\\\s\\b\\t\\n\\f\\r\\u0001\\u001f\\u007f "
        "\\u00e9 \\ud83d\\ude00\"}",
        "{\"k 1\":{\"k: 2\":{\"k\\\"3\":{\"\":{\"k\\n5\":1,\"<<\":2}}}}}",
        "{\"servers\":{\"alpha\":{\"ip\":\"10.0.0.1\",\"role\":\"frontend\"},"
        "\"beta\":{\"ip\":\"10.0.0.2\",\"role\":\"backend\"}},"
        "\"enabled\":true,\"ports\":[8000,8001,8002],"
        "\"data\":[[\"delta\",\"phi\"],[3.14],[\"a,b\",\"c: d\",\"e #f\"]],"
        "\"temp\":{\"cpu\":79.5,\"case\":72.0,\"zero\":0.0}}",
        "{\"i\":[0,1,-1,9223372036854775807,-9223372036854775808],"
        "\"d\":[0.0,-0.0,1.0,0.1,1e22,1e-7,1e300,5e-324]}",
        // U+FEFF in front, which is a byte order mark if it is not quoted
        "\"\\ufeff\"",
        "\"\\ufefftext\"",
        "{\"\\ufeffkey\":1,\"a\":\"b\\ufeff\"}",
        "[{\"\\ufeffkey\":\"\\ufeff\"}]",
    };

    for (size_t i = 0; i < sizeof(docs) / sizeof(docs[0]); i++) {
        ov_value *v = tree(docs[i]);
        testrun(v);
        testrun(encodes_block(v, NULL));
        testrun(encodes_flow(v, NULL));

        /* Block idempotence: encode(decode(encode(v))) == encode(v) */
        char *b1 = ov_value_yaml_encode(v);
        testrun(b1);
        ov_value *vb = ov_value_yaml_decode(b1);
        testrun(same_tree(v, vb));
        char *b2 = ov_value_yaml_encode(vb);
        testrun(b2 && 0 == strcmp(b1, b2));

        /* Flow idempotence: flow(decode(flow(v))) == flow(v) */
        char *f1 = ov_value_yaml_encode_flow(v);
        testrun(f1);
        ov_value *vf = ov_value_yaml_decode(f1);
        testrun(same_tree(v, vf));
        char *f2 = ov_value_yaml_encode_flow(vf);
        testrun(f2 && 0 == strcmp(f1, f2));

        /* Cross-style equivalence: decode(block) == decode(flow) */
        testrun(same_tree(vb, vf));

        free(b1);
        free(b2);
        free(f1);
        free(f2);
        ov_value_free(vb);
        ov_value_free(vf);
        ov_value_free(v);
    }

    /* Tree with control bytes in both key and value */
    ov_value *root = ov_value_object();
    testrun(root);
    testrun(ov_value_object_set_len(root, "k\x01x", 3,
                                    ov_value_string_len("v\x1by\x7f", 4)));
    testrun(encodes_block(root, "\"k\\x01x\": \"v\\ey\\x7F\"\n"));
    testrun(encodes_flow(root, "{\"k\\x01x\": \"v\\ey\\x7F\"}"));
    ov_value_free(root);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      FILES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_value_yaml_write_file(void) {

    char path[] = "/tmp/ov_value_yaml_encode_XXXXXX";
    int fd = mkstemp(path);
    testrun(fd >= 0);
    close(fd);

    ov_value *v =
        tree("{\"a\":1,\"t\":{\"b\":[\"x\",2.5,null]},\"l\":[{\"c\":true}]}");
    ov_value *too_deep = nested_arrays(YAML_ENCODE_MAX_DEPTH + 1,
                                       ov_value_int(1));
    testrun(v && too_deep);

    testrun(!ov_value_yaml_write_file(NULL, v));
    testrun(!ov_value_yaml_write_file("", v));
    testrun(!ov_value_yaml_write_file(path, NULL));
    testrun(!ov_value_yaml_write_file(NULL, NULL));
    testrun(!ov_value_yaml_write_file(path, too_deep));
    testrun(!ov_value_yaml_write_file("/nonexistent_ov_value_dir/x.yaml", v));

    /* Nothing was written so far */
    FILE *f = fopen(path, "rb");
    testrun(f);
    testrun(EOF == fgetc(f));
    fclose(f);

    testrun(ov_value_yaml_write_file(path, v));

    static const char expect[] = "a: 1\n"
                                 "t:\n"
                                 "  b:\n"
                                 "    - x\n"
                                 "    - 2.5\n"
                                 "    - null\n"
                                 "l:\n"
                                 "  -\n"
                                 "    c: true\n";
    char content[256] = {0};
    f = fopen(path, "rb");
    testrun(f);
    size_t n = fread(content, 1, sizeof(content) - 1, f);
    fclose(f);
    testrun(sizeof(expect) - 1 == n);
    testrun(0 == memcmp(content, expect, n));

    ov_value *back =
        ov_value_yaml_read_file(path, ov_value_config_default(), NULL);
    testrun(same_tree(v, back));
    back = ov_value_free(back);

    /* Writing again replaces the file, does not append */
    ov_value *small = tree("{\"z\":0}");
    testrun(small);
    testrun(ov_value_yaml_write_file(path, small));
    memset(content, 0, sizeof(content));
    f = fopen(path, "rb");
    testrun(f);
    n = fread(content, 1, sizeof(content) - 1, f);
    fclose(f);
    testrun(5 == n && 0 == strcmp(content, "z: 0\n"));

    testrun(0 == unlink(path));

    small = ov_value_free(small);
    too_deep = ov_value_free(too_deep);
    v = ov_value_free(v);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_yaml_encode_not_printable(void) {

    struct {
        const char *in;
        const char *out;
    } cases[] = {
        {"a\xC2\x80", "\"a\\x80\"\n"},
        {"\xC2\x9F" "b", "\"\\x9Fb\"\n"},
        {"a\xEF\xBF\xBE" "b\xEF\xBF\xBF", "\"a\\uFFFEb\\uFFFF\"\n"},
        // a line break to a YAML 1.1 reader
        {"a\xC2\x85z", "\"a\\x85z\"\n"},
        // others are written as they are
        {"\xC2\xA0z", "\xC2\xA0z\n"},
        {"M\xC3\xBCller \xEF\xBF\xBD", "M\xC3\xBCller \xEF\xBF\xBD\n"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        ov_value *value = ov_value_string(cases[i].in);
        char *yaml = ov_value_yaml_encode(value);
        testrun(yaml);
        testrun(0 == strncmp(yaml, cases[i].out, strlen(cases[i].out) - 1));

        ov_value *again = ov_value_yaml_decode(yaml);
        testrun(same_tree(value, again));
        free(yaml);
        ov_value_free(again);
        ov_value_free(value);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Numbers, dates and line breaks to a YAML 1.1 reader are quoted, and nothing
 * which only looks a bit like them */
int test_yaml11_reader(void) {

    const char *quoted[] = {"12:30",      "-1_000", "+1,", "+,950", "-_1", "007,", "=", "0b101", "0x1_f",
                            "0x91,", "0x9,1", "0b1,0",
                            "2020-01-01", "2020-01-01T10:00:00Z",
                            "a\xC2\x85z", "a\xE2\x80\xA8z", "a\xE2\x80\xA9z"};
    const char *plain[] = {"10.0.0.1", "4.8.0", "a=b", "1, 2 and 3", "12:30 Uhr", "0bx", "a_b",
                           "49-89-123", "1a:2"};

    for (size_t i = 0; i < sizeof(quoted) / sizeof(quoted[0]); i++) {

        testrun(yaml_needs_quoting(quoted[i], strlen(quoted[i]), false, false));

        ov_value *v = ov_value_string(quoted[i]);
        char *yaml = ov_value_yaml_encode(v);
        testrun(yaml && ('"' == yaml[0]));
        testrun(!strstr(yaml, "\xC2\x85") && !strstr(yaml, "\xE2\x80"));
        ov_value *back = ov_value_yaml_decode(yaml);
        testrun(ov_value_equals(v, back));
        free(yaml);
        ov_value_free(back);
        ov_value_free(v);
    }

    for (size_t i = 0; i < sizeof(plain) / sizeof(plain[0]); i++)
        testrun(!yaml_needs_quoting(plain[i], strlen(plain[i]), false, false));

    // refused within a flow by older versions of libyaml
    testrun(yaml_needs_quoting("E?a", 3, false, true));
    testrun(!yaml_needs_quoting("E?a", 3, false, false));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_yaml11_reader);
    testrun_test(test_ov_value_yaml_encode_arguments);
    testrun_test(test_yaml_encode_null_bool_int);
    testrun_test(test_yaml_encode_floats);
    testrun_test(test_yaml_encode_strings);
    testrun_test(test_yaml_encode_not_printable);
    testrun_test(test_yaml_encode_bytes);
    testrun_test(test_yaml_encode_keys);
    testrun_test(test_yaml_encode_arrays);
    testrun_test(test_yaml_encode_objects);
    testrun_test(test_yaml_encode_depth);
    testrun_test(test_yaml_encode_round_trip);
    testrun_test(test_ov_value_yaml_write_file);
    return testrun_counter;
}

testrun_run(all_tests);
