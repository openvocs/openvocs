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
        @file           ov_value_toml_encode_test.c
        @author         Markus Töpfer

        @date           2026-12-10

        @ingroup        ov_value

        @brief          Unit tests of the TOML 1.0 encoder
                        (ov_value_toml_encode.c).

                        The text the encoder writes is compared exactly, and
                        every tree written must be read back as the same
                        tree by ov_value_toml_parse (types included, the
                        order of the keys of a table excluded: values are
                        written before the sub-tables of a table).

        ------------------------------------------------------------------------
*/
#include "ov_value_toml_encode.c"

#include <float.h>
#include <ov_test/testrun.h>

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

/* Same tree, same types (ov_value_equals takes 1 and 1.0 as equal). The
 * order of the keys of an object is not compared. */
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
            const OvValueEntry *e = &a->as.obj.entries[i];
            if (!same_tree(e->val,
                           ov_value_object_get_len(b, e->key, e->key_len)))
                return false;
        }
        return true;
    default:
        return false;
    }
}

/* v is written as text (if text is given) and read back as the same tree */
static bool encodes(const ov_value *v, const char *text) {

    char *toml = ov_value_toml_encode(v);
    ov_value_error err = {0};
    ov_value *back = toml ? ov_value_toml_parse(toml, strlen(toml),
                                                ov_value_config_default(), &err)
                          : NULL;
    bool ok = (NULL != toml) && (!text || 0 == strcmp(toml, text)) &&
              same_tree(v, back);
    if (!ok) {
        char *s = sig(v);
        char *t = sig(back);
        fprintf(stderr,
                "\tvalue  %s\n\texpect <%s>\n\tgot    <%s>\n\tback   %s "
                "(%d: %s)\n",
                s ? s : "?", text ? text : "(any)", toml ? toml : "(null)",
                t ? t : "?", (int)err.code, err.message);
        free(s);
        free(t);
    }
    free(toml);
    ov_value_free(back);
    return ok;
}

/* {"k": item} is written as text; takes item over */
static bool encodes_item(ov_value *item, const char *text) {

    ov_value *root = ov_value_object();
    if (!root || !item || !ov_value_object_set(root, "k", item)) {
        ov_value_free(item);
        ov_value_free(root);
        return false;
    }
    bool ok = encodes(root, text);
    ov_value_free(root);
    return ok;
}

/* the tree of a JSON text, to build test values */
static ov_value *tree(const char *json) {
    ov_value *v = ov_value_json_decode(json);
    if (!v)
        fprintf(stderr, "\tno JSON: %s\n", json);
    return v;
}

static bool encodes_json(const char *json, const char *text) {
    ov_value *v = tree(json);
    bool ok = v && encodes(v, text);
    ov_value_free(v);
    return ok;
}

/* nothing is written for the tree of the JSON text */
static bool refuses_json(const char *json) {
    ov_value *v = tree(json);
    char *toml = ov_value_toml_encode(v);
    bool ok = (NULL != v) && (NULL == toml);
    if (toml)
        fprintf(stderr, "\tunexpected output for %s: <%s>\n", json, toml);
    free(toml);
    ov_value_free(v);
    return ok;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ARGUMENTS
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_value_toml_encode_arguments(void) {

    testrun(NULL == ov_value_toml_encode(NULL));

    /* a TOML document is a table */
    testrun(refuses_json("[]"));
    testrun(refuses_json("[{\"a\":1}]"));
    testrun(refuses_json("1"));
    testrun(refuses_json("1.5"));
    testrun(refuses_json("true"));
    testrun(refuses_json("\"a = 1\""));
    testrun(refuses_json("null"));

    ov_value *bytes = ov_value_bytes((const uint8_t *)"a = 1", 5);
    testrun(bytes);
    testrun(NULL == ov_value_toml_encode(bytes));
    bytes = ov_value_free(bytes);

    /* no ov_value at all */
    char no_value[64] = "a = 1";
    testrun(NULL == ov_value_toml_encode((const ov_value *)no_value));

    /* the empty table is the empty document */
    testrun(encodes_json("{}", ""));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      VALUES
 *
 *      ------------------------------------------------------------------------
 */

int test_toml_encode_booleans_and_integers(void) {

    testrun(encodes_item(ov_value_true(), "k = true\n"));
    testrun(encodes_item(ov_value_false(), "k = false\n"));
    testrun(encodes_item(ov_value_bool(true), "k = true\n"));

    testrun(encodes_item(ov_value_int(0), "k = 0\n"));
    testrun(encodes_item(ov_value_int(1), "k = 1\n"));
    testrun(encodes_item(ov_value_int(-1), "k = -1\n"));
    testrun(encodes_item(ov_value_int(1000000), "k = 1000000\n"));
    testrun(encodes_item(ov_value_int(INT32_MAX), "k = 2147483647\n"));
    testrun(encodes_item(ov_value_int(INT32_MIN), "k = -2147483648\n"));
    testrun(encodes_item(ov_value_int(INT64_MAX), "k = 9223372036854775807\n"));
    testrun(
        encodes_item(ov_value_int(INT64_MIN), "k = -9223372036854775808\n"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_encode_floats(void) {

    /* a float is written so that it is read as a float again */
    testrun(encodes_item(ov_value_double(0.0), "k = 0.0\n"));
    testrun(encodes_item(ov_value_double(-0.0), "k = -0.0\n"));
    testrun(encodes_item(ov_value_double(1.0), "k = 1.0\n"));
    testrun(encodes_item(ov_value_double(-1.0), "k = -1.0\n"));
    testrun(encodes_item(ov_value_double(1.5), "k = 1.5\n"));
    testrun(encodes_item(ov_value_double(-0.25), "k = -0.25\n"));
    testrun(encodes_item(ov_value_double(123456789.0), "k = 123456789.0\n"));
    testrun(encodes_item(ov_value_double(1e15), "k = 1000000000000000.0\n"));
    testrun(encodes_item(ov_value_double(1e22), "k = 1e+22\n"));
    testrun(encodes_item(ov_value_double(-1e-7), "k = -1e-07\n"));
    testrun(encodes_item(ov_value_double(0.1), "k = 0.1\n"));
    testrun(encodes_item(ov_value_double(9223372036854775808.0),
                         "k = 9.223372036854776e+18\n"));
    testrun(encodes_item(ov_value_number(3.0), "k = 3.0\n"));

    /* every double comes back as the same double */
    static const double values[] = {
        0.1,
        1.0 / 3.0,
        -2.0 / 3.0,
        3.141592653589793,
        2.718281828459045e100,
        1e300,
        -1e300,
        1e-300,
        DBL_MAX,
        -DBL_MAX,
        DBL_MIN,
        -DBL_MIN,
        DBL_EPSILON,
        4.9406564584124654e-324, /* smallest subnormal */
        2.2250738585072009e-308, /* largest subnormal */
        9007199254740992.0,      /* 2^53 */
        9007199254740993.0,
        4503599627370496.5,
        0.30000000000000004,
        123456789012345680000.0,
    };
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++)
        testrun(encodes_item(ov_value_double(values[i]), NULL));

    /* TOML has infinity and not a number */
    testrun(encodes_item(ov_value_double((double)INFINITY), "k = inf\n"));
    testrun(encodes_item(ov_value_double(-(double)INFINITY), "k = -inf\n"));
    testrun(encodes_item(ov_value_double((double)NAN), "k = nan\n"));
    testrun(encodes_item(ov_value_double(-(double)NAN), "k = nan\n"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_encode_strings(void) {

    testrun(encodes_item(ov_value_string(""), "k = \"\"\n"));
    testrun(encodes_item(ov_value_string("abc"), "k = \"abc\"\n"));
    testrun(encodes_item(ov_value_string(" a b "), "k = \" a b \"\n"));
    testrun(encodes_item(ov_value_string("it's"), "k = \"it's\"\n"));
    testrun(encodes_item(ov_value_string("# x"), "k = \"# x\"\n"));
    testrun(encodes_item(ov_value_string("a = 1"), "k = \"a = 1\"\n"));
    testrun(encodes_item(ov_value_string("[t]"), "k = \"[t]\"\n"));

    /* what must be escaped */
    testrun(encodes_item(ov_value_string("a\"b"), "k = \"a\\\"b\"\n"));
    testrun(encodes_item(ov_value_string("a\\b"), "k = \"a\\\\b\"\n"));
    testrun(encodes_item(ov_value_string("\"\"\""), "k = \"\\\"\\\"\\\"\"\n"));
    testrun(encodes_item(ov_value_string("\b\t\n\f\r"),
                         "k = \"\\b\\t\\n\\f\\r\"\n"));
    testrun(encodes_item(ov_value_string("line1\nline2\r\n"),
                         "k = \"line1\\nline2\\r\\n\"\n"));
    testrun(encodes_item(ov_value_string("\x01\x02\x1f"),
                         "k = \"\\u0001\\u0002\\u001f\"\n"));
    testrun(encodes_item(ov_value_string("\x0b\x0e\x1b"),
                         "k = \"\\u000b\\u000e\\u001b\"\n"));
    testrun(encodes_item(ov_value_string("a\x7f"
                                         "b"),
                         "k = \"a\\u007fb\"\n"));
    /* A zero byte inside of the string is written as its escape, as the
     * YAML encoder does. It is not read back: the decoders refuse U+0000
     * (ov_value_toml_parse too, it was the only one which took it). */
    ov_value *with_nul = ov_value_object();
    testrun(ov_value_object_set(with_nul, "k", ov_value_string_len("a\0b", 3)));
    char *nul_toml = ov_value_toml_encode(with_nul);
    testrun(nul_toml && (0 == strcmp(nul_toml, "k = \"a\\u0000b\"\n")));
    ov_value_error nul_err = {0};
    testrun(NULL == ov_value_toml_parse(nul_toml, strlen(nul_toml),
                                        ov_value_config_default(), &nul_err));
    testrun(OV_VALUE_ERR_INVALID_ESCAPE == nul_err.code);
    free(nul_toml);
    with_nul = ov_value_free(with_nul);

    /* UTF-8 is written as it is */
    testrun(
        encodes_item(ov_value_string("\xc3\xa4\xe2\x82\xac\xf0\x9f\x98\x80"),
                     "k = \"\xc3\xa4\xe2\x82\xac\xf0\x9f\x98\x80\"\n"));
    testrun(encodes_item(ov_value_string("\xc2\x80\xc2\x85\xe2\x80\xa8"),
                         "k = \"\xc2\x80\xc2\x85\xe2\x80\xa8\"\n"));

    /* strings which look like other values stay strings */
    static const char *const look_alike[] = {
        "true",      "false",     "1",
        "-1",        "1.5",       "1e3",
        "inf",       "nan",       "0x1F",
        "0o17",      "0b1",       "1979-05-27",
        "07:32:00",  "[1, 2]",    "{}",
        "null",      "~",         "1979-05-27T07:32:00Z",
        "'literal'", "\"basic\"", "\\n",
        "\\u0041",
    };
    for (size_t i = 0; i < sizeof(look_alike) / sizeof(look_alike[0]); i++)
        testrun(encodes_item(ov_value_string(look_alike[i]), NULL));

    /* longer than the inline storage of ov_value */
    char big[5000] = {0};
    for (size_t i = 0; i + 1 < sizeof(big); i++)
        big[i] = (char)('a' + (i % 26));
    char expect[5100] = {0};
    snprintf(expect, sizeof(expect), "k = \"%s\"\n", big);
    testrun(encodes_item(ov_value_string(big), expect));

    /* every byte below 0x80 in one string */
    char all[128] = {0};
    for (int i = 1; i < 128; i++)
        all[i - 1] = (char)i;
    testrun(encodes_item(ov_value_string_len(all, 127), NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* What is written can be read again by our own readers, by each encoder */
int check_encode_invalid_text(void) {

    ov_value *v = ov_value_object();
    testrun(ov_value_object_set(v, "text",
                                ov_value_string_len("x\xff\xfey\xc3", 5)));
    testrun(ov_value_object_set(v, "k\xff", ov_value_int(1)));

    for (int i = 0; i < 3; i++) {

        char *text = NULL;
        uint8_t *cbor = NULL;
        size_t size = 0;
        ov_value *back = NULL;

        if (0 == i) {
            text = ov_value_toml_encode(v);
            back = text ? ov_value_toml_decode(text) : NULL;
        } else if (1 == i) {
            text = ov_value_yaml_encode(v);
            back = text ? ov_value_yaml_decode(text) : NULL;
        } else if (ov_value_cbor_encode(v, &cbor, &size)) {
            back = ov_value_cbor_decode(cbor, size);
        }

        testrun(back);
        const char *got = ov_value_get_string(ov_value_object_get(back, "text"));
        testrun(got);
        testrun(0 == strcmp("x\xef\xbf\xbd\xef\xbf\xbdy\xef\xbf\xbd", got));
        testrun(1 == ov_value_get_int(
                         ov_value_object_get(back, "k\xef\xbf\xbd")));

        ov_value_free(back);
        free(text);
        free(cbor);
    }

    /* Two keys which would be the same: no reader takes them */
    testrun(ov_value_object_set(v, "k\xfe", ov_value_int(2)));
    uint8_t *cbor = NULL;
    size_t size = 0;
    testrun(NULL == ov_value_toml_encode(v));
    testrun(NULL == ov_value_yaml_encode(v));
    testrun(NULL == ov_value_yaml_encode_flow(v));
    testrun(NULL == ov_value_json_encode(v));
    testrun(!ov_value_cbor_encode(v, &cbor, &size));
    testrun(NULL == cbor);
    testrun(ov_value_object_del(v, "k\xff"));
    testrun(ov_value_object_set(v, "k\xef\xbf\xbd", ov_value_int(3)));
    testrun(NULL == ov_value_json_encode(v));
    testrun(ov_value_object_del(v, "k\xfe"));
    char *json = ov_value_json_encode(v);
    testrun(json);
    free(json);

    /* Where it is, for whoever has to correct a file */
    ov_value_error err = {0};
    testrun(!ov_value_toml_parse("a = 1\nb = \"x\xfc\"", 14,
                                 ov_value_config_default(), &err));
    testrun((OV_VALUE_ERR_UTF8 == err.code) && (2 == err.line) &&
            (7 == err.column));
    testrun(!ov_value_yaml_parse("a: 1\nb: \xfc", 9,
                                 ov_value_config_default(), &err));
    testrun((OV_VALUE_ERR_UTF8 == err.code) && (2 == err.line) &&
            (4 == err.column));
    testrun(!ov_value_yaml_parse("a: 1\n\nb\0", 8, ov_value_config_default(),
                                 &err));
    testrun((3 == err.line) && (2 == err.column));

    ov_value_free(v);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_encode_bytes(void) {

    /* TOML has no bytes: written as a string of their base64 text, which is
     * what a decoder gets back */
    static const struct {
        const char *data;
        size_t size;
        const char *text;
    } tests[] = {
        {"", 0, "k = \"\"\n"},
        {"f", 1, "k = \"Zg==\"\n"},
        {"fo", 2, "k = \"Zm8=\"\n"},
        {"foo", 3, "k = \"Zm9v\"\n"},
        {"foobar", 6, "k = \"Zm9vYmFy\"\n"},
        {"\x00\xff\xfe", 3, "k = \"AP/+\"\n"},
    };

    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        ov_value *root = ov_value_object();
        ov_value *b =
            ov_value_bytes((const uint8_t *)tests[i].data, tests[i].size);
        testrun(root && b && ov_value_object_set(root, "k", b));
        char *toml = ov_value_toml_encode(root);
        testrun(toml);
        testrun(0 == strcmp(toml, tests[i].text));
        ov_value *back = ov_value_toml_decode(toml);
        const ov_value *k = ov_value_object_get(back, "k");
        testrun(ov_value_is_string(k));
        testrun(strlen(tests[i].text) - 7 == ov_value_get_string_len(k));
        testrun(0 == strncmp(ov_value_get_string(k), tests[i].text + 5,
                             ov_value_get_string_len(k)));
        free(toml);
        back = ov_value_free(back);
        root = ov_value_free(root);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_encode_null(void) {

    /* TOML has no null: nothing is written, wherever the null stands */
    testrun(refuses_json("{\"a\":null}"));
    testrun(refuses_json("{\"a\":1,\"b\":null}"));
    testrun(refuses_json("{\"a\":null,\"b\":1}"));
    testrun(refuses_json("{\"a\":[null]}"));
    testrun(refuses_json("{\"a\":[1,2,null]}"));
    testrun(refuses_json("{\"a\":[[null]]}"));
    testrun(refuses_json("{\"a\":[1,{\"b\":null}]}"));
    testrun(refuses_json("{\"a\":{\"b\":null}}"));
    testrun(refuses_json("{\"a\":{\"b\":{\"c\":{\"d\":null}}}}"));
    testrun(refuses_json("{\"a\":{\"b\":1,\"c\":{\"d\":[null]}}}"));
    testrun(refuses_json("{\"a\":[{\"b\":null}]}"));
    testrun(refuses_json("{\"a\":[{\"b\":1},{\"b\":null}]}"));
    testrun(refuses_json("{\"a\":[{\"b\":[{\"c\":null}]}]}"));
    testrun(refuses_json("{\"a\":[{\"b\":{\"c\":null}}]}"));

    /* the same trees without the null are written */
    testrun(encodes_json("{\"a\":[1,{\"b\":2}]}", "a = [1, {b = 2}]\n"));
    testrun(encodes_json("{\"a\":[{\"b\":1},{\"b\":2}]}",
                         "[[a]]\nb = 1\n\n[[a]]\nb = 2\n"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_encode_keys(void) {

    /* bare where TOML allows it */
    testrun(encodes_json("{\"key\":1}", "key = 1\n"));
    testrun(encodes_json("{\"A-Z_a-z_0-9\":1}", "A-Z_a-z_0-9 = 1\n"));
    testrun(encodes_json("{\"123\":1}", "123 = 1\n"));
    testrun(encodes_json("{\"-\":1,\"_\":2}", "- = 1\n_ = 2\n"));
    testrun(encodes_json("{\"true\":1,\"inf\":2}", "true = 1\ninf = 2\n"));

    /* quoted otherwise */
    testrun(encodes_json("{\"\":1}", "\"\" = 1\n"));
    testrun(encodes_json("{\"a b\":1}", "\"a b\" = 1\n"));
    testrun(encodes_json("{\" \":1}", "\" \" = 1\n"));
    testrun(encodes_json("{\"a.b\":1}", "\"a.b\" = 1\n"));
    testrun(encodes_json("{\"a=b\":1}", "\"a=b\" = 1\n"));
    testrun(encodes_json("{\"a#b\":1}", "\"a#b\" = 1\n"));
    testrun(encodes_json("{\"[a]\":1}", "\"[a]\" = 1\n"));
    testrun(encodes_json("{\"a:b\":1}", "\"a:b\" = 1\n"));
    testrun(encodes_json("{\"a'b\":1}", "\"a'b\" = 1\n"));
    testrun(encodes_json("{\"a\\\"b\":1}", "\"a\\\"b\" = 1\n"));
    testrun(encodes_json("{\"a\\\\b\":1}", "\"a\\\\b\" = 1\n"));
    testrun(encodes_json("{\"a\\nb\\tc\":1}", "\"a\\nb\\tc\" = 1\n"));
    testrun(encodes_json("{\"a\\u0001\":1}", "\"a\\u0001\" = 1\n"));
    testrun(encodes_json("{\"a\\u007f\":1}", "\"a\\u007f\" = 1\n"));
    testrun(encodes_json("{\"\\u00e9\":1}", "\"\xc3\xa9\" = 1\n"));
    testrun(encodes_json("{\"\\u20ac\\ud83d\\ude00\":1}",
                         "\"\xe2\x82\xac\xf0\x9f\x98\x80\" = 1\n"));

    /* in headers and in inline tables too */
    testrun(encodes_json("{\"a.b\":{\"c d\":{\"x\":1}}}",
                         "[\"a.b\"]\n\n[\"a.b\".\"c d\"]\nx = 1\n"));
    testrun(encodes_json("{\"\":{\"\":{\"\":1}}}",
                         "[\"\"]\n\n[\"\".\"\"]\n\"\" = 1\n"));
    testrun(
        encodes_json("{\"a b\":[{\"x y\":1}]}", "[[\"a b\"]]\n\"x y\" = 1\n"));
    testrun(encodes_json("{\"t\":{\"a]\":{\"x\":1},\"b\\\"\":{\"y\":2}}}",
                         "[t]\n\n[t.\"a]\"]\nx = 1\n\n[t.\"b\\\"\"]\ny = 2\n"));
    testrun(encodes_json("{\"a\":[1,{\"x y\":1,\"z.z\":{\"\":2}}]}",
                         "a = [1, {\"x y\" = 1, \"z.z\" = {\"\" = 2}}]\n"));

    /* the order of the keys is kept */
    testrun(encodes_json("{\"z\":1,\"y\":2,\"x\":3,\"a\":4}",
                         "z = 1\ny = 2\nx = 3\na = 4\n"));

    /* more keys than the small object layout holds */
    ov_value *root = ov_value_object();
    testrun(root);
    char expect[2048] = {0};
    size_t used = 0;
    for (int i = 0; i < 100; i++) {
        char key[16] = {0};
        snprintf(key, sizeof(key), "k%d", i);
        testrun(ov_value_object_set(root, key, ov_value_int(i)));
        used += (size_t)snprintf(expect + used, sizeof(expect) - used,
                                 "k%d = %d\n", i, i);
    }
    testrun(encodes(root, expect));
    root = ov_value_free(root);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ARRAYS, TABLES
 *
 *      ------------------------------------------------------------------------
 */

int test_toml_encode_arrays(void) {

    testrun(encodes_json("{\"a\":[]}", "a = []\n"));
    testrun(encodes_json("{\"a\":[1]}", "a = [1]\n"));
    testrun(encodes_json("{\"a\":[1,2,3]}", "a = [1, 2, 3]\n"));
    testrun(encodes_json("{\"a\":[\"x\",\"y\"]}", "a = [\"x\", \"y\"]\n"));
    /* TOML 1.0 allows values of different types in an array */
    testrun(encodes_json("{\"a\":[1,\"x\",2.5,true,false,[1],{\"k\":1}]}",
                         "a = [1, \"x\", 2.5, true, false, [1], {k = 1}]\n"));
    testrun(encodes_json("{\"a\":[[],[[]],[[1,2],[3]]]}",
                         "a = [[], [[]], [[1, 2], [3]]]\n"));
    testrun(encodes_json("{\"a\":[\"]\",\",\",\"[\"]}",
                         "a = [\"]\", \",\", \"[\"]\n"));

    /* tables which are no array of tables are written inline: mixed with
     * other values, or below another array */
    testrun(encodes_json("{\"a\":[{\"x\":1},2]}", "a = [{x = 1}, 2]\n"));
    testrun(encodes_json("{\"a\":[2,{\"x\":1}]}", "a = [2, {x = 1}]\n"));
    testrun(encodes_json("{\"a\":[[{\"x\":1}]]}", "a = [[{x = 1}]]\n"));
    testrun(encodes_json("{\"a\":[[{\"x\":1},{\"y\":2}],[{}]]}",
                         "a = [[{x = 1}, {y = 2}], [{}]]\n"));
    testrun(encodes_json("{\"a\":[1,{\"x\":{\"y\":{\"z\":[{}]}},\"w\":[]}]}",
                         "a = [1, {x = {y = {z = [{}]}}, w = []}]\n"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_encode_tables(void) {

    /* an empty table is a value */
    testrun(encodes_json("{\"a\":{}}", "a = {}\n"));
    testrun(encodes_json("{\"a\":{\"b\":{}}}", "[a]\nb = {}\n"));

    testrun(encodes_json("{\"a\":{\"x\":1}}", "[a]\nx = 1\n"));
    testrun(encodes_json("{\"a\":{\"x\":1,\"y\":\"s\",\"z\":[1,2]}}",
                         "[a]\nx = 1\ny = \"s\"\nz = [1, 2]\n"));

    /* values first, tables after them: a value after a header would
     * belong to that table */
    testrun(encodes_json("{\"t\":{\"x\":1},\"s\":2}", "s = 2\n\n[t]\nx = 1\n"));
    testrun(encodes_json("{\"a\":{\"x\":1,\"t\":{\"y\":2},\"z\":3}}",
                         "[a]\nx = 1\nz = 3\n\n[a.t]\ny = 2\n"));
    testrun(encodes_json("{\"a\":{\"x\":1},\"b\":{\"y\":2},\"c\":3}",
                         "c = 3\n\n[a]\nx = 1\n\n[b]\ny = 2\n"));

    /* nested tables carry the whole path */
    testrun(encodes_json("{\"a\":{\"b\":{\"c\":{\"d\":1}}}}",
                         "[a]\n\n[a.b]\n\n[a.b.c]\nd = 1\n"));
    testrun(encodes_json(
        "{\"a\":{\"x\":1,\"b\":{\"y\":2,\"c\":{\"z\":3}}},\"d\":{\"w\":4}}",
        "[a]\nx = 1\n\n[a.b]\ny = 2\n\n[a.b.c]\nz = 3\n\n[d]\nw = 4\n"));
    testrun(encodes_json("{\"a\":{\"b\":{\"x\":1},\"c\":{\"y\":2}}}",
                         "[a]\n\n[a.b]\nx = 1\n\n[a.c]\ny = 2\n"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_encode_arrays_of_tables(void) {

    testrun(encodes_json("{\"a\":[{}]}", "[[a]]\n"));
    testrun(encodes_json("{\"a\":[{},{}]}", "[[a]]\n\n[[a]]\n"));
    testrun(encodes_json("{\"a\":[{\"x\":1}]}", "[[a]]\nx = 1\n"));
    testrun(encodes_json("{\"a\":[{\"x\":1},{\"x\":2},{}]}",
                         "[[a]]\nx = 1\n\n[[a]]\nx = 2\n\n[[a]]\n"));
    testrun(encodes_json("{\"v\":1,\"a\":[{\"x\":1}],\"w\":2}",
                         "v = 1\nw = 2\n\n[[a]]\nx = 1\n"));

    /* tables and arrays of tables inside */
    testrun(encodes_json("{\"a\":[{\"x\":{\"y\":1}},{\"x\":{\"y\":2}}]}",
                         "[[a]]\n\n[a.x]\ny = 1\n\n[[a]]\n\n[a.x]\ny = 2\n"));
    testrun(encodes_json(
        "{\"a\":[{\"b\":[{\"c\":1},{\"c\":2}],\"n\":1},{\"b\":[{\"c\":3}]}]}",
        "[[a]]\nn = 1\n\n[[a.b]]\nc = 1\n\n[[a.b]]\nc = 2\n\n[[a]]\n\n"
        "[[a.b]]\nc = 3\n"));
    testrun(
        encodes_json("{\"t\":{\"a\":[{\"x\":1},{\"y\":{\"z\":2}}]}}",
                     "[t]\n\n[[t.a]]\nx = 1\n\n[[t.a]]\n\n[t.a.y]\nz = 2\n"));
    testrun(encodes_json("{\"x\":{\"a\":1},\"y\":[{\"b\":1}],\"z\":{\"c\":1}}",
                         "[x]\na = 1\n\n[[y]]\nb = 1\n\n[z]\nc = 1\n"));

    /* the example of the specification */
    testrun(encodes_json(
        "{\"fruits\":[{\"name\":\"apple\",\"physical\":{\"color\":\"red\","
        "\"shape\":\"round\"},\"varieties\":[{\"name\":\"red delicious\"},"
        "{\"name\":\"granny smith\"}]},{\"name\":\"banana\","
        "\"varieties\":[{\"name\":\"plantain\"}]}]}",
        "[[fruits]]\nname = \"apple\"\n\n[fruits.physical]\n"
        "color = \"red\"\nshape = \"round\"\n\n[[fruits.varieties]]\n"
        "name = \"red delicious\"\n\n[[fruits.varieties]]\n"
        "name = \"granny smith\"\n\n[[fruits]]\nname = \"banana\"\n\n"
        "[[fruits.varieties]]\nname = \"plantain\"\n"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* depth empty containers below the root: {"k":[[[]]]} or {"k":{"k":{}}} */
static ov_value *nested(size_t depth, bool tables) {

    ov_value *inner = tables ? ov_value_object() : ov_value_array();

    for (size_t i = 1; inner && i < depth; i++) {
        ov_value *outer = tables ? ov_value_object() : ov_value_array();
        bool ok = outer && (tables ? ov_value_object_set(outer, "k", inner)
                                   : ov_value_array_push(outer, inner));
        if (!ok) {
            ov_value_free(outer);
            return ov_value_free(inner);
        }
        inner = outer;
    }

    ov_value *root = ov_value_object();
    if (!root || !inner || !ov_value_object_set(root, "k", inner)) {
        ov_value_free(inner);
        return ov_value_free(root);
    }
    return root;
}

int test_toml_encode_depth(void) {

    /* what the decoder reads with its default limit */
    ov_value *v = nested(OV_VALUE_DEFAULT_MAX_DEPTH, false);
    testrun(v);
    testrun(encodes(v, NULL));
    v = ov_value_free(v);

    v = nested(OV_VALUE_DEFAULT_MAX_DEPTH, true);
    testrun(v);
    testrun(encodes(v, NULL));
    v = ov_value_free(v);

    /* up to OV_VALUE_MAX_DEPTH_LIMIT is written, and read with a config
     * which allows it */
    ov_value_config cfg = ov_value_config_default();
    cfg.limits.max_depth = OV_VALUE_MAX_DEPTH_LIMIT;

    for (int tables = 0; tables < 2; tables++) {
        v = nested(OV_VALUE_MAX_DEPTH_LIMIT, 1 == tables);
        testrun(v);
        char *toml = ov_value_toml_encode(v);
        testrun(toml);
        ov_value *back = ov_value_toml_parse(toml, strlen(toml), cfg, NULL);
        testrun(same_tree(v, back));
        back = ov_value_free(back);
        free(toml);
        v = ov_value_free(v);

        /* deeper trees are refused, not cut */
        v = nested(OV_VALUE_MAX_DEPTH_LIMIT + 1, 1 == tables);
        testrun(v);
        testrun(NULL == ov_value_toml_encode(v));
        v = ov_value_free(v);

        v = nested(2000, 1 == tables);
        testrun(v);
        testrun(NULL == ov_value_toml_encode(v));
        v = ov_value_free(v);
    }

    /* NOT CHECKED: the limit of the encoder counts the values inside of the
     * innermost container too. OV_VALUE_MAX_DEPTH_LIMIT nested arrays which
     * hold a value ("k = [[...[1]...]]") are read with max_depth =
     * OV_VALUE_MAX_DEPTH_LIMIT, but not written again. */

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ROUND TRIPS
 *
 *      ------------------------------------------------------------------------
 */

int test_toml_encode_round_trip(void) {

    static const char *const docs[] = {
        "{}",
        "{\"a\":1}",
        "{\"a\":-1,\"b\":1.5,\"c\":true,\"d\":false,\"e\":\"s\",\"f\":\"\"}",
        "{\"a\":[],\"b\":{},\"c\":[[]],\"d\":[{}],\"e\":{\"f\":{}},"
        "\"g\":[[],{}],\"h\":[{},[]]}",
        "{\"a\":{\"b\":{\"c\":{\"d\":{\"e\":{\"f\":[1,[2,[3,[4]]]]}}}}}}",
        "{\"s\":\"q\\\"b\\\\s\\b\\t\\n\\f\\r\\u0001\\u001f\\u007f "
        "\\u00e9 \\ud83d\\ude00\"}",
        "{\"k 1\":{\"k.2\":{\"k\\\"3\":{\"\":{\"k\\n5\":1}}}}}",
        "{\"a\":[{\"b\":[{\"c\":[{\"d\":[{\"e\":1},{\"e\":2}]}]}]},{}]}",
        "{\"a\":[{\"t\":{\"u\":{\"v\":1}},\"l\":[1,2]},{\"t\":{\"u\":{}}}]}",
        "{\"a\":[1,[2,{\"b\":[3,{\"c\":[{\"d\":4}]}]}]]}",
        "{\"servers\":{\"alpha\":{\"ip\":\"10.0.0.1\",\"role\":\"frontend\"},"
        "\"beta\":{\"ip\":\"10.0.0.2\",\"role\":\"backend\"}},"
        "\"title\":\"TOML Example\",\"owner\":{\"name\":\"Tom\"},"
        "\"database\":{\"enabled\":true,\"ports\":[8000,8001,8002],"
        "\"data\":[[\"delta\",\"phi\"],[3.14]],"
        "\"temp_targets\":{\"cpu\":79.5,\"case\":72.0}}}",
        "{\"i\":[0,1,-1,9223372036854775807,-9223372036854775808],"
        "\"d\":[0.0,-0.0,1.0,0.1,1e22,1e-7,1e300,5e-324]}",
        "{\"dates\":[\"1979-05-27\",\"07:32:00\",\"1979-05-27T07:32:00Z\"]}",
        "{\"x\":{\"a\":1},\"y\":[{\"b\":1}],\"z\":{\"c\":1},\"w\":[{\"d\":1}],"
        "\"v\":2}",
        "{\"a\":{\"a\":{\"a\":[{\"a\":{\"a\":[{\"a\":1}]}}]}}}",
    };

    for (size_t i = 0; i < sizeof(docs) / sizeof(docs[0]); i++) {
        ov_value *v = tree(docs[i]);
        testrun(v);
        testrun(encodes(v, NULL));

        /* what was read is written as the same text again */
        char *first = ov_value_toml_encode(v);
        testrun(first);
        ov_value *back = ov_value_toml_decode(first);
        testrun(back);
        char *second = ov_value_toml_encode(back);
        testrun(second);
        ov_value *again = ov_value_toml_decode(second);
        testrun(same_tree(v, again));
        char *third = ov_value_toml_encode(again);
        testrun(third && 0 == strcmp(second, third));

        free(first);
        free(second);
        free(third);
        again = ov_value_free(again);
        back = ov_value_free(back);
        v = ov_value_free(v);
    }

    /* non finite floats (not of JSON); a string with a zero byte is not
     * read back, see test_toml_encode_strings */
    ov_value *root = ov_value_object();
    ov_value *arr = ov_value_array();
    testrun(root && arr);
    testrun(ov_value_array_push(arr, ov_value_double((double)INFINITY)));
    testrun(ov_value_array_push(arr, ov_value_double(-(double)INFINITY)));
    testrun(ov_value_array_push(arr, ov_value_double((double)NAN)));
    testrun(ov_value_object_set(root, "special", arr));
    testrun(encodes(root, "special = [inf, -inf, nan]\n"));
    root = ov_value_free(root);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      FILES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_value_toml_write_file(void) {

    char path[] = "/tmp/ov_value_toml_encode_XXXXXX";
    int fd = mkstemp(path);
    testrun(fd >= 0);
    close(fd);

    ov_value *v =
        tree("{\"a\":1,\"t\":{\"b\":[\"x\",2.5]},\"l\":[{\"c\":true}]}");
    ov_value *null_inside = tree("{\"a\":null}");
    ov_value *array = tree("[1]");
    testrun(v && null_inside && array);

    testrun(!ov_value_toml_write_file(NULL, v));
    testrun(!ov_value_toml_write_file("", v));
    testrun(!ov_value_toml_write_file(path, NULL));
    testrun(!ov_value_toml_write_file(NULL, NULL));
    testrun(!ov_value_toml_write_file(path, array));
    testrun(!ov_value_toml_write_file(path, null_inside));
    testrun(!ov_value_toml_write_file("/nonexistent_ov_value_dir/x.toml", v));

    /* nothing was written so far */
    FILE *f = fopen(path, "rb");
    testrun(f);
    testrun(EOF == fgetc(f));
    fclose(f);

    testrun(ov_value_toml_write_file(path, v));

    static const char expect[] =
        "a = 1\n\n[t]\nb = [\"x\", 2.5]\n\n[[l]]\nc = true\n";
    char content[256] = {0};
    f = fopen(path, "rb");
    testrun(f);
    size_t n = fread(content, 1, sizeof(content) - 1, f);
    fclose(f);
    testrun(sizeof(expect) - 1 == n);
    testrun(0 == memcmp(content, expect, n));

    ov_value *back =
        ov_value_toml_read_file(path, ov_value_config_default(), NULL);
    testrun(same_tree(v, back));
    back = ov_value_free(back);

    /* a file is replaced, not appended to */
    ov_value *small = tree("{\"z\":0}");
    testrun(small);
    testrun(ov_value_toml_write_file(path, small));
    memset(content, 0, sizeof(content));
    f = fopen(path, "rb");
    testrun(f);
    n = fread(content, 1, sizeof(content) - 1, f);
    fclose(f);
    testrun(6 == n && 0 == strcmp(content, "z = 0\n"));

    /* an empty TOML object can be written and read back */
    ov_value *empty = ov_value_object();
    testrun(empty);
    testrun(ov_value_toml_write_file(path, empty));
    back = ov_value_toml_read_file(path, ov_value_config_default(), NULL);
    testrun(same_tree(empty, back));
    back = ov_value_free(back);

    testrun(0 == unlink(path));

    /* an empty TOML object also creates a new file */
    testrun(ov_value_toml_write_file(path, empty));
    back = ov_value_toml_read_file(path, ov_value_config_default(), NULL);
    testrun(same_tree(empty, back));
    back = ov_value_free(back);
    testrun(0 == unlink(path));

    empty = ov_value_free(empty);
    small = ov_value_free(small);
    array = ov_value_free(array);
    null_inside = ov_value_free(null_inside);
    v = ov_value_free(v);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_value_toml_encode_arguments);
    testrun_test(test_toml_encode_booleans_and_integers);
    testrun_test(test_toml_encode_floats);
    testrun_test(test_toml_encode_strings);
    testrun_test(check_encode_invalid_text);
    testrun_test(test_toml_encode_bytes);
    testrun_test(test_toml_encode_null);
    testrun_test(test_toml_encode_keys);
    testrun_test(test_toml_encode_arrays);
    testrun_test(test_toml_encode_tables);
    testrun_test(test_toml_encode_arrays_of_tables);
    testrun_test(test_toml_encode_depth);
    testrun_test(test_toml_encode_round_trip);
    testrun_test(test_ov_value_toml_write_file);
    return testrun_counter;
}

testrun_run(all_tests);
