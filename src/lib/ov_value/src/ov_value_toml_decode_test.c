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
        @file           ov_value_toml_decode_test.c
        @author         Markus Töpfer

        @date           2026-12-10

        @ingroup        ov_value

        @brief          Unit tests of the TOML 1.0 decoder
                        (ov_value_toml_decode.c).

                        Decoded trees are compared as text which carries the
                        type of every node (see sig), errors by their code
                        and, where the position is part of the contract, by
                        line and column.

        ------------------------------------------------------------------------
*/
#include "ov_value_internal.h"

/* Values which cannot be allocated: the values of a document become these */
static bool values_fail = false;

static ov_value *seam_string_len(const char *s, size_t len) {
    return values_fail ? NULL : ov_value_string_len(s, len);
}

static ov_value *seam_int(int64_t i) {
    return values_fail ? NULL : ov_value_int(i);
}

static ov_value *seam_double(double d) {
    return values_fail ? NULL : ov_value_double(d);
}

#define ov_value_string_len(s, len) seam_string_len(s, len)
#define ov_value_int(i) seam_int(i)
#define ov_value_double(d) seam_double(d)

#include "ov_value_toml_decode.c"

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

typedef struct toml_good {
    const char *in;
    const char *out;
} toml_good;

typedef struct toml_bad {
    const char *in;
    ov_value_error_code code;
} toml_bad;

/* in[0..n) decodes with cfg to the tree of the text out */
static bool decodes_n(const char *in, size_t n, ov_value_config cfg,
                      const char *out) {

    ov_value_error err = {0};
    ov_value *v = ov_value_toml_parse(in, n, cfg, &err);
    char *s = v ? sig(v) : NULL;
    bool ok = (NULL != s) && (0 == strcmp(s, out)) && (OV_VALUE_OK == err.code);
    if (!ok)
        fprintf(stderr, "\tinput <%.*s>\n\texpect %s\n\tgot    %s (%d: %s)\n",
                (int)n, in, out, s ? s : "(null)", (int)err.code, err.message);
    free(s);
    ov_value_free(v);
    return ok;
}

static bool decodes(const char *in, const char *out) {
    return decodes_n(in, strlen(in), ov_value_config_default(), out);
}

/* in[0..n) is refused with code; line (and column) are checked if not 0 */
static bool fails_n(const char *in, size_t n, ov_value_config cfg,
                    ov_value_error_code code, size_t line, size_t column) {

    ov_value_error err = {0};
    ov_value *v = ov_value_toml_parse(in, n, cfg, &err);
    bool ok = (NULL == v) && (code == err.code) && (0 != err.message[0]) &&
              (err.line >= 1) && (err.offset <= n) &&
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

static bool fails(const char *in, ov_value_error_code code) {
    return fails_n(in, strlen(in), ov_value_config_default(), code, 0, 0);
}

static bool fails_at(const char *in, ov_value_error_code code, size_t line,
                     size_t column) {
    return fails_n(in, strlen(in), ov_value_config_default(), code, line,
                   column);
}

static bool all_decode(const toml_good *t, size_t count) {
    for (size_t i = 0; i < count; i++)
        if (!decodes(t[i].in, t[i].out))
            return false;
    return true;
}

static bool all_fail(const toml_bad *t, size_t count) {
    for (size_t i = 0; i < count; i++)
        if (!fails(t[i].in, t[i].code))
            return false;
    return true;
}

#define COUNT(table) (sizeof(table) / sizeof(table[0]))

/*
 *      ------------------------------------------------------------------------
 *
 *      ARGUMENTS
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_value_toml_parse_arguments(void) {

    ov_value_config cfg = ov_value_config_default();
    ov_value_error err;

    /* no buffer */
    memset(&err, 0xff, sizeof(err));
    testrun(NULL == ov_value_toml_parse(NULL, 5, cfg, &err));
    testrun(OV_VALUE_ERR_INVALID_ARG == err.code);
    testrun(1 == err.line && 1 == err.column && 0 == err.offset);
    testrun(0 != err.message[0]);
    testrun(NULL == ov_value_toml_parse(NULL, 5, cfg, NULL));

    /* nothing to read is the empty document */
    testrun(decodes_n(NULL, 0, cfg, "{}"));
    testrun(decodes_n("a = 1", 0, cfg, "{}"));
    testrun(decodes("", "{}"));

    /* the size counts, not a terminating zero */
    testrun(decodes_n("a = 12345", 6, cfg, "{\"a\":i12}"));

    /* err is optional, and reset when given */
    testrun(NULL == ov_value_toml_parse("a = ", 4, cfg, NULL));
    memset(&err, 0xff, sizeof(err));
    ov_value *v = ov_value_toml_parse("a = 1", 5, cfg, &err);
    testrun(ov_value_is_object(v));
    testrun(OV_VALUE_OK == err.code && 0 == err.offset && 0 == err.line &&
            0 == err.column && 0 == err.message[0]);
    v = ov_value_free(v);

    /* a config of zeros selects the default limits */
    testrun(decodes_n("a = [[1]]", 9, (ov_value_config){0}, "{\"a\":[[i1]]}"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_value_toml_decode(void) {

    testrun(NULL == ov_value_toml_decode(NULL));
    testrun(NULL == ov_value_toml_decode("a = "));
    testrun(NULL == ov_value_toml_decode("a = 1\na = 2"));

    ov_value *v = ov_value_toml_decode("");
    testrun(ov_value_is_object(v) && 0 == ov_value_object_count(v));
    v = ov_value_free(v);

    v = ov_value_toml_decode("a = 1\n[b]\nc = \"x\"\n");
    char *s = sig(v);
    testrun(s && 0 == strcmp(s, "{\"a\":i1,\"b\":{\"c\":\"x\"}}"));
    free(s);
    v = ov_value_free(v);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      WHITESPACE, COMMENTS, LINE ENDS
 *
 *      ------------------------------------------------------------------------
 */

int test_toml_whitespace_and_comments(void) {

    static const toml_good good[] = {
        {"\n\n\n", "{}"},
        {"   \t  ", "{}"},
        {"# only a comment", "{}"},
        {"# one\n# two\n", "{}"},
        {"a=1", "{\"a\":i1}"},
        {"   a   =   1   ", "{\"a\":i1}"},
        {"\ta\t=\t1\t", "{\"a\":i1}"},
        {"a = 1 # comment", "{\"a\":i1}"},
        {"a = 1# comment", "{\"a\":i1}"},
        {"a = \"#\" # comment", "{\"a\":\"#\"}"},
        {"a = 1 # tab\tin a comment", "{\"a\":i1}"},
        {"a = 1 # \xc3\xa9", "{\"a\":i1}"},
        {"a = 1\nb = 2", "{\"a\":i1,\"b\":i2}"},
        {"a = 1\r\nb = 2\r\n", "{\"a\":i1,\"b\":i2}"},
        {"a = 1\n\n# end", "{\"a\":i1}"},
        {"a = \"x\"\n\nb = [\n\n1]\n\n\n", "{\"a\":\"x\",\"b\":[i1]}"},
        {"[a] # comment\nb = 1 # comment\n", "{\"a\":{\"b\":i1}}"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const toml_bad bad[] = {
        /* one expression per line */
        {"a = 1 b = 2", OV_VALUE_ERR_SYNTAX},
        {"a = 1 2", OV_VALUE_ERR_SYNTAX},
        {"[a] b = 1", OV_VALUE_ERR_SYNTAX},
        /* a carriage return alone is no line end */
        {"a = 1\rb = 2", OV_VALUE_ERR_SYNTAX},
        /* control characters other than tab are not allowed in comments */
        {"a = 1 # \x01", OV_VALUE_ERR_SYNTAX},
        {"a = 1 # \x1f", OV_VALUE_ERR_SYNTAX},
        {"a = 1 # \x7f", OV_VALUE_ERR_SYNTAX},
        {"# \x08\na = 1", OV_VALUE_ERR_SYNTAX},
        /* key without value */
        {"a", OV_VALUE_ERR_SYNTAX},
        {"a\n= 1", OV_VALUE_ERR_SYNTAX},
        {"a =\n1", OV_VALUE_ERR_SYNTAX},
        {"= 1", OV_VALUE_ERR_SYNTAX},
        {"a = # comment", OV_VALUE_ERR_SYNTAX},
    };
    testrun(all_fail(bad, COUNT(bad)));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      STRINGS
 *
 *      ------------------------------------------------------------------------
 */

int test_toml_basic_strings(void) {

    static const toml_good good[] = {
        {"a = \"\"", "{\"a\":\"\"}"},
        {"a = \"abc\"", "{\"a\":\"abc\"}"},
        {"a = \"a b  c\"", "{\"a\":\"a b  c\"}"},
        {"a = \"a\tb\"", "{\"a\":\"a\\x09b\"}"},
        {"a = \"it's\"", "{\"a\":\"it's\"}"},
        {"a = \"# no comment\"", "{\"a\":\"# no comment\"}"},
        /* every escape of TOML 1.0 */
        {"a = \"\\b\\t\\n\\f\\r\\\"\\\\\"",
         "{\"a\":\"\\x08\\x09\\x0A\\x0C\\x0D\\\"\\\\\"}"},
        {"a = \"\\u0041\\u00e9\\u00E9\\u20AC\"",
         "{\"a\":\"A\\xC3\\xA9\\xC3\\xA9\\xE2\\x82\\xAC\"}"},
        {"a = \"\\U0001F600\\U00000041\"", "{\"a\":\"\\xF0\\x9F\\x98\\x80A\"}"},
        {"a = \"\\uD7FF\\uE000\\U0010FFFF\"",
         "{\"a\":\"\\xED\\x9F\\xBF\\xEE\\x80\\x80\\xF4\\x8F\\xBF\\xBF\"}"},
        /* UTF-8 is taken as it is */
        {"a = \"\xc3\xa4\xe2\x82\xac\xf0\x9f\x98\x80\"",
         "{\"a\":\"\\xC3\\xA4\\xE2\\x82\\xAC\\xF0\\x9F\\x98\\x80\"}"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const toml_bad bad[] = {
        {"a = \"abc", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = \"", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = \"abc\\", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = \"abc\\\"", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = \"a\nb\"", OV_VALUE_ERR_SYNTAX},
        {"a = \"a\r\nb\"", OV_VALUE_ERR_SYNTAX},
        {"a = \"a\rb\"", OV_VALUE_ERR_SYNTAX},
        {"a = \"a\x01"
         "b\"",
         OV_VALUE_ERR_SYNTAX},
        {"a = \"a\x1f"
         "b\"",
         OV_VALUE_ERR_SYNTAX},
        {"a = \"a\x7f"
         "b\"",
         OV_VALUE_ERR_SYNTAX},
        {"a = \"abc\"def\"", OV_VALUE_ERR_SYNTAX},
        /* escapes TOML 1.0 does not know */
        {"a = \"\\a\"", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"\\e\"", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"\\v\"", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"\\0\"", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"\\/\"", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"\\'\"", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"\\x41\"", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"\\ \"", OV_VALUE_ERR_INVALID_ESCAPE},
        /* \u takes 4, \U takes 8 hex digits */
        {"a = \"\\u12\"", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"\\u12G4\"", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"\\U0001F60\"", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"\\u12", OV_VALUE_ERR_INVALID_ESCAPE},
        /* no Unicode scalar values */
        {"a = \"\\uD800\"", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"\\uDFFF\"", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"\\uD83D\\uDE00\"", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"\\U00110000\"", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"\\UFFFFFFFF\"", OV_VALUE_ERR_INVALID_ESCAPE},
        /* U+0000 is refused, as JSON, YAML and CBOR do: it was accepted
         * here only, and cut the string for whoever read it as a C
         * string */
        {"a = \"x\\u0000y\"", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"\\U00000000\"", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"\"\"x\\u0000y\"\"\"", OV_VALUE_ERR_INVALID_ESCAPE},
    };
    testrun(all_fail(bad, COUNT(bad)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_multiline_basic_strings(void) {

    static const toml_good good[] = {
        {"a = \"\"\"\"\"\"", "{\"a\":\"\"}"},
        {"a = \"\"\"abc\"\"\"", "{\"a\":\"abc\"}"},
        {"a = \"\"\"a\nb\"\"\"", "{\"a\":\"a\\x0Ab\"}"},
        /* a newline right after the opening quotes is dropped, one only */
        {"a = \"\"\"\nline1\nline2\n\"\"\"",
         "{\"a\":\"line1\\x0Aline2\\x0A\"}"},
        {"a = \"\"\"\n\nx\"\"\"", "{\"a\":\"\\x0Ax\"}"},
        /* CRLF is a newline and normalized */
        {"a = \"\"\"\r\nline1\r\nline2\"\"\"", "{\"a\":\"line1\\x0Aline2\"}"},
        /* escapes work as in basic strings */
        {"a = \"\"\"\\t\\u00e9\\\"\"\"\"", "{\"a\":\"\\x09\\xC3\\xA9\\\"\"}"},
        /* line ending backslash: trims up to the next non whitespace */
        {"a = \"\"\"a\\\n   b\"\"\"", "{\"a\":\"ab\"}"},
        {"a = \"\"\"a\\\n   \n\n  b\"\"\"", "{\"a\":\"ab\"}"},
        {"a = \"\"\"a\\  \t\n  b\"\"\"", "{\"a\":\"ab\"}"},
        {"a = \"\"\"a \\\r\n  b\"\"\"", "{\"a\":\"a b\"}"},
        {"a = \"\"\"\\\n  a\"\"\"", "{\"a\":\"a\"}"},
        /* one or two quotes are content, also next to the delimiters */
        {"a = \"\"\"a \" b \"\" c\"\"\"", "{\"a\":\"a \\\" b \\\"\\\" c\"}"},
        {"a = \"\"\"\"a\"\"\"", "{\"a\":\"\\\"a\"}"},
        {"a = \"\"\"\"\"a\"\"\"", "{\"a\":\"\\\"\\\"a\"}"},
        {"a = \"\"\"a\"\"\"\"", "{\"a\":\"a\\\"\"}"},
        {"a = \"\"\"a\"\"\"\"\"", "{\"a\":\"a\\\"\\\"\"}"},
        {"a = \"\"\"a\\\"\"\"\"", "{\"a\":\"a\\\"\"}"},
        {"a = \"\"\"a\tb\"\"\"", "{\"a\":\"a\\x09b\"}"},
        {"a = \"\"\"x\"\"\" # c\nb = 1", "{\"a\":\"x\",\"b\":i1}"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const toml_bad bad[] = {
        {"a = \"\"\"abc", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = \"\"\"abc\"", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = \"\"\"abc\"\"", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = \"\"\"", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = \"\"\"abc\\", OV_VALUE_ERR_UNEXPECTED_EOF},
        /* three quotes close, six do not fit */
        {"a = \"\"\"a\"\"\"\"\"\"", OV_VALUE_ERR_SYNTAX},
        /* backslash, blanks and no newline */
        {"a = \"\"\"a\\  b\"\"\"", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"\"\"a\\q\"\"\"", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"\"\"a\x01\"\"\"", OV_VALUE_ERR_SYNTAX},
        {"a = \"\"\"a\rb\"\"\"", OV_VALUE_ERR_SYNTAX},
        {"a = \"\"\"a\x7f\"\"\"", OV_VALUE_ERR_SYNTAX},
        /* keys are never multi-line */
        {"\"\"\"a\"\"\" = 1", OV_VALUE_ERR_SYNTAX},
    };
    testrun(all_fail(bad, COUNT(bad)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_literal_strings(void) {

    static const toml_good good[] = {
        {"a = ''", "{\"a\":\"\"}"},
        {"a = 'abc'", "{\"a\":\"abc\"}"},
        /* no escapes */
        {"a = 'C:\\Users\\n'", "{\"a\":\"C:\\\\Users\\\\n\"}"},
        {"a = '\\u0041'", "{\"a\":\"\\\\u0041\"}"},
        {"a = 'say \"x\"'", "{\"a\":\"say \\\"x\\\"\"}"},
        {"a = 'a\tb'", "{\"a\":\"a\\x09b\"}"},
        {"a = '\xc3\xa4'", "{\"a\":\"\\xC3\\xA4\"}"},
        /* multi-line */
        {"a = ''''''", "{\"a\":\"\"}"},
        {"a = '''abc'''", "{\"a\":\"abc\"}"},
        {"a = '''\nraw \\n 'x' ''y''\n'''",
         "{\"a\":\"raw \\\\n 'x' ''y''\\x0A\"}"},
        {"a = '''\r\na\r\nb'''", "{\"a\":\"a\\x0Ab\"}"},
        {"a = '''a\\\n  b'''", "{\"a\":\"a\\\\\\x0A  b\"}"},
        {"a = ''''a'''", "{\"a\":\"'a\"}"},
        {"a = '''a''''", "{\"a\":\"a'\"}"},
        {"a = '''a'''''", "{\"a\":\"a''\"}"},
        {"a = '''\"\"\"'''", "{\"a\":\"\\\"\\\"\\\"\"}"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const toml_bad bad[] = {
        {"a = 'abc", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = '", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = 'a\nb'", OV_VALUE_ERR_SYNTAX},
        {"a = 'a\x01'", OV_VALUE_ERR_SYNTAX},
        {"a = 'a\x7f'", OV_VALUE_ERR_SYNTAX},
        /* a quote ends the string, it cannot be escaped */
        {"a = 'it''s'", OV_VALUE_ERR_SYNTAX},
        {"a = 'it\\'s'", OV_VALUE_ERR_SYNTAX},
        {"a = '''abc", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = '''abc''", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = '''a''''''", OV_VALUE_ERR_SYNTAX},
        {"a = '''a\x01'''", OV_VALUE_ERR_SYNTAX},
    };
    testrun(all_fail(bad, COUNT(bad)));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      NUMBERS, BOOLEANS, DATE AND TIME
 *
 *      ------------------------------------------------------------------------
 */

int test_toml_integers(void) {

    static const toml_good good[] = {
        {"a = 0", "{\"a\":i0}"},
        {"a = +0", "{\"a\":i0}"},
        {"a = -0", "{\"a\":i0}"},
        {"a = 42", "{\"a\":i42}"},
        {"a = +42", "{\"a\":i42}"},
        {"a = -17", "{\"a\":i-17}"},
        {"a = 1_000_000", "{\"a\":i1000000}"},
        {"a = 1_2_3", "{\"a\":i123}"},
        {"a = -1_0", "{\"a\":i-10}"},
        {"a = 9223372036854775807", "{\"a\":i9223372036854775807}"},
        {"a = +9_223_372_036_854_775_807", "{\"a\":i9223372036854775807}"},
        {"a = -9223372036854775808", "{\"a\":i-9223372036854775808}"},
        {"a = -9223372036854775807", "{\"a\":i-9223372036854775807}"},
        /* hexadecimal, octal, binary */
        {"a = 0x0", "{\"a\":i0}"},
        {"a = 0xDEADBEEF", "{\"a\":i3735928559}"},
        {"a = 0xdead_beef", "{\"a\":i3735928559}"},
        {"a = 0xDeAd", "{\"a\":i57005}"},
        {"a = 0x00ff", "{\"a\":i255}"},
        {"a = 0x7FFFFFFFFFFFFFFF", "{\"a\":i9223372036854775807}"},
        {"a = 0o0", "{\"a\":i0}"},
        {"a = 0o755", "{\"a\":i493}"},
        {"a = 0o7_5_5", "{\"a\":i493}"},
        {"a = 0o777777777777777777777", "{\"a\":i9223372036854775807}"},
        {"a = 0b0", "{\"a\":i0}"},
        {"a = 0b1010", "{\"a\":i10}"},
        {"a = 0b1_0", "{\"a\":i2}"},
        {"a = 0b0011", "{\"a\":i3}"},
        {"a = "
         "0b111111111111111111111111111111111111111111111111111111111111111",
         "{\"a\":i9223372036854775807}"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const toml_bad bad[] = {
        /* out of the range of 64 bit: refused, never wrapped or rounded */
        {"a = 9223372036854775808", OV_VALUE_ERR_SYNTAX},
        {"a = -9223372036854775809", OV_VALUE_ERR_SYNTAX},
        {"a = 18446744073709551616", OV_VALUE_ERR_SYNTAX},
        {"a = 99999999999999999999999999999999", OV_VALUE_ERR_SYNTAX},
        {"a = 0x8000000000000000", OV_VALUE_ERR_SYNTAX},
        {"a = 0xFFFFFFFFFFFFFFFFF", OV_VALUE_ERR_SYNTAX},
        {"a = 0o1000000000000000000000", OV_VALUE_ERR_SYNTAX},
        {"a = "
         "0b1000000000000000000000000000000000000000000000000000000000000000",
         OV_VALUE_ERR_SYNTAX},
        /* leading zeros */
        {"a = 01", OV_VALUE_ERR_SYNTAX},
        {"a = 00", OV_VALUE_ERR_SYNTAX},
        {"a = -01", OV_VALUE_ERR_SYNTAX},
        {"a = +007", OV_VALUE_ERR_SYNTAX},
        {"a = 0_1", OV_VALUE_ERR_SYNTAX},
        /* an underscore stands between two digits */
        {"a = _1", OV_VALUE_ERR_SYNTAX},
        {"a = 1_", OV_VALUE_ERR_SYNTAX},
        {"a = 1__0", OV_VALUE_ERR_SYNTAX},
        {"a = -_1", OV_VALUE_ERR_SYNTAX},
        {"a = 0x_1", OV_VALUE_ERR_SYNTAX},
        {"a = 0x1_", OV_VALUE_ERR_SYNTAX},
        {"a = 0x1__2", OV_VALUE_ERR_SYNTAX},
        {"a = 0_x1", OV_VALUE_ERR_SYNTAX},
        /* prefixes are lower case, take no sign and need a digit */
        {"a = 0x", OV_VALUE_ERR_SYNTAX},
        {"a = 0o", OV_VALUE_ERR_SYNTAX},
        {"a = 0b", OV_VALUE_ERR_SYNTAX},
        {"a = 0XFF", OV_VALUE_ERR_SYNTAX},
        {"a = 0O7", OV_VALUE_ERR_SYNTAX},
        {"a = 0B1", OV_VALUE_ERR_SYNTAX},
        {"a = +0x1", OV_VALUE_ERR_SYNTAX},
        {"a = -0x1", OV_VALUE_ERR_SYNTAX},
        {"a = -0o7", OV_VALUE_ERR_SYNTAX},
        {"a = +0b1", OV_VALUE_ERR_SYNTAX},
        /* digits of the base only */
        {"a = 0xG", OV_VALUE_ERR_SYNTAX},
        {"a = 0o8", OV_VALUE_ERR_SYNTAX},
        {"a = 0b2", OV_VALUE_ERR_SYNTAX},
        {"a = 12a", OV_VALUE_ERR_SYNTAX},
        {"a = 1 000", OV_VALUE_ERR_SYNTAX},
        {"a = ++1", OV_VALUE_ERR_SYNTAX},
        {"a = +-1", OV_VALUE_ERR_SYNTAX},
        {"a = +", OV_VALUE_ERR_SYNTAX},
        {"a = -", OV_VALUE_ERR_SYNTAX},
        {"a = 1,000", OV_VALUE_ERR_SYNTAX},
    };
    testrun(all_fail(bad, COUNT(bad)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_floats(void) {

    static const toml_good good[] = {
        {"a = 1.0", "{\"a\":d1}"},
        {"a = +1.5", "{\"a\":d1.5}"},
        {"a = -0.01", "{\"a\":d-0.01}"},
        {"a = 0.0", "{\"a\":d0}"},
        {"a = -0.0", "{\"a\":d-0}"},
        {"a = +0.0", "{\"a\":d0}"},
        {"a = 0.5", "{\"a\":d0.5}"},
        {"a = 3.25", "{\"a\":d3.25}"},
        {"a = 1e3", "{\"a\":d1000}"},
        {"a = 1E3", "{\"a\":d1000}"},
        {"a = 1e+3", "{\"a\":d1000}"},
        {"a = 25e-2", "{\"a\":d0.25}"},
        {"a = -2E-2", "{\"a\":d-0.02}"},
        {"a = 6.25e2", "{\"a\":d625}"},
        {"a = 0e0", "{\"a\":d0}"},
        {"a = 1e06", "{\"a\":d1000000}"},
        {"a = 1_000.5", "{\"a\":d1000.5}"},
        {"a = 1.2_5", "{\"a\":d1.25}"},
        {"a = 1_0.0_1e1_0", "{\"a\":d100100000000}"},
        {"a = 1.7976931348623157e308", "{\"a\":d1.7976931348623157e+308}"},
        {"a = 2.2250738585072014e-308", "{\"a\":d2.2250738585072014e-308}"},
        {"a = 5e-324", "{\"a\":d4.9406564584124654e-324}"},
        /* too small for a double: zero of the sign */
        {"a = 1e-400", "{\"a\":d0}"},
        {"a = -1e-400", "{\"a\":d-0}"},
        /* an integer of the syntax of a float is a float */
        {"a = 9223372036854775808.0", "{\"a\":d9.2233720368547758e+18}"},
        {"a = inf", "{\"a\":dinf}"},
        {"a = +inf", "{\"a\":dinf}"},
        {"a = -inf", "{\"a\":d-inf}"},
        {"a = nan", "{\"a\":dnan}"},
        {"a = +nan", "{\"a\":dnan}"},
        {"a = -nan", "{\"a\":dnan}"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const toml_bad bad[] = {
        /* digits on both sides of the dot */
        {"a = 1.", OV_VALUE_ERR_SYNTAX},
        {"a = .5", OV_VALUE_ERR_SYNTAX},
        {"a = -.5", OV_VALUE_ERR_SYNTAX},
        {"a = 1.e5", OV_VALUE_ERR_SYNTAX},
        {"a = 1.2.3", OV_VALUE_ERR_SYNTAX},
        /* exponent */
        {"a = 1e", OV_VALUE_ERR_SYNTAX},
        {"a = 1e+", OV_VALUE_ERR_SYNTAX},
        {"a = 1e-", OV_VALUE_ERR_SYNTAX},
        {"a = 1e1.5", OV_VALUE_ERR_SYNTAX},
        {"a = 1e1e1", OV_VALUE_ERR_SYNTAX},
        {"a = e5", OV_VALUE_ERR_SYNTAX},
        /* underscores */
        {"a = 1._5", OV_VALUE_ERR_SYNTAX},
        {"a = 1_.5", OV_VALUE_ERR_SYNTAX},
        {"a = 1.5_", OV_VALUE_ERR_SYNTAX},
        {"a = 1.5__5", OV_VALUE_ERR_SYNTAX},
        {"a = 1e_5", OV_VALUE_ERR_SYNTAX},
        {"a = 1_e5", OV_VALUE_ERR_SYNTAX},
        {"a = 1e5_", OV_VALUE_ERR_SYNTAX},
        /* leading zeros */
        {"a = 00.5", OV_VALUE_ERR_SYNTAX},
        {"a = 01e1", OV_VALUE_ERR_SYNTAX},
        /* out of range */
        {"a = 1e400", OV_VALUE_ERR_SYNTAX},
        {"a = -1e400", OV_VALUE_ERR_SYNTAX},
        {"a = 1.8e308", OV_VALUE_ERR_SYNTAX},
        /* inf and nan are lower case */
        {"a = Inf", OV_VALUE_ERR_SYNTAX},
        {"a = INF", OV_VALUE_ERR_SYNTAX},
        {"a = NaN", OV_VALUE_ERR_SYNTAX},
        {"a = infinity", OV_VALUE_ERR_SYNTAX},
        {"a = ++inf", OV_VALUE_ERR_SYNTAX},
        {"a = 0x1.8p1", OV_VALUE_ERR_SYNTAX},
        {"a = 1.0f", OV_VALUE_ERR_SYNTAX},
    };
    testrun(all_fail(bad, COUNT(bad)));

    /* more than 128 characters of digits are refused, not cut */
    char big[200] = "a = ";
    memset(big + 4, '1', 150);
    big[154] = 0;
    testrun(fails(big, OV_VALUE_ERR_SYNTAX));
    memcpy(big + 4, "0.", 2);
    testrun(fails(big, OV_VALUE_ERR_SYNTAX));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_booleans(void) {

    static const toml_good good[] = {
        {"a = true", "{\"a\":T}"},
        {"a = false", "{\"a\":F}"},
        {"a = true # c", "{\"a\":T}"},
        {"a = [true,false]", "{\"a\":[T,F]}"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const toml_bad bad[] = {
        {"a = True", OV_VALUE_ERR_SYNTAX},  {"a = TRUE", OV_VALUE_ERR_SYNTAX},
        {"a = False", OV_VALUE_ERR_SYNTAX}, {"a = truex", OV_VALUE_ERR_SYNTAX},
        {"a = tru", OV_VALUE_ERR_SYNTAX},   {"a = yes", OV_VALUE_ERR_SYNTAX},
        {"a = null", OV_VALUE_ERR_SYNTAX},  {"a = t", OV_VALUE_ERR_SYNTAX},
    };
    testrun(all_fail(bad, COUNT(bad)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_datetimes(void) {

    /* ov_value has no type for date and time: valid RFC 3339 values are
     * kept as strings of their text */
    static const toml_good good[] = {
        /* offset date-time */
        {"a = 1979-05-27T07:32:00Z", "{\"a\":\"1979-05-27T07:32:00Z\"}"},
        {"a = 1979-05-27T00:32:00-07:00",
         "{\"a\":\"1979-05-27T00:32:00-07:00\"}"},
        {"a = 1979-05-27T00:32:00.999999+07:00",
         "{\"a\":\"1979-05-27T00:32:00.999999+07:00\"}"},
        {"a = 1979-05-27t07:32:00z", "{\"a\":\"1979-05-27t07:32:00z\"}"},
        {"a = 1979-05-27 07:32:00Z", "{\"a\":\"1979-05-27 07:32:00Z\"}"},
        {"a = 1979-05-27T07:32:00+23:59",
         "{\"a\":\"1979-05-27T07:32:00+23:59\"}"},
        /* local date-time */
        {"a = 1979-05-27T07:32:00", "{\"a\":\"1979-05-27T07:32:00\"}"},
        {"a = 1979-05-27T07:32:00.5", "{\"a\":\"1979-05-27T07:32:00.5\"}"},
        {"a = 1979-05-27 07:32:00", "{\"a\":\"1979-05-27 07:32:00\"}"},
        /* local date */
        {"a = 1979-05-27", "{\"a\":\"1979-05-27\"}"},
        {"a = 0000-01-01", "{\"a\":\"0000-01-01\"}"},
        {"a = 9999-12-31", "{\"a\":\"9999-12-31\"}"},
        {"a = 2000-02-29", "{\"a\":\"2000-02-29\"}"},
        {"a = 2024-02-29", "{\"a\":\"2024-02-29\"}"},
        /* local time */
        {"a = 07:32:00", "{\"a\":\"07:32:00\"}"},
        {"a = 00:32:00.999999", "{\"a\":\"00:32:00.999999\"}"},
        {"a = 23:59:59", "{\"a\":\"23:59:59\"}"},
        /* a leap second */
        {"a = 1990-12-31T23:59:60Z", "{\"a\":\"1990-12-31T23:59:60Z\"}"},
        /* what follows is no part of the value */
        {"a = 1979-05-27 # c", "{\"a\":\"1979-05-27\"}"},
        {"a = 1979-05-27 07:32:00 # c", "{\"a\":\"1979-05-27 07:32:00\"}"},
        {"a = [1979-05-27, 07:32:00, 1979-05-27 07:32:00]",
         "{\"a\":[\"1979-05-27\",\"07:32:00\",\"1979-05-27 07:32:00\"]}"},
        {"a = {d = 1979-05-27}", "{\"a\":{\"d\":\"1979-05-27\"}}"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const toml_bad bad[] = {
        /* dates which do not exist */
        {"a = 1979-13-27", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-00-27", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-05-00", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-05-32", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-04-31", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-02-30", OV_VALUE_ERR_SYNTAX},
        {"a = 1900-02-29", OV_VALUE_ERR_SYNTAX},
        {"a = 2001-02-29", OV_VALUE_ERR_SYNTAX},
        /* times which do not exist */
        {"a = 24:00:00", OV_VALUE_ERR_SYNTAX},
        {"a = 23:60:00", OV_VALUE_ERR_SYNTAX},
        {"a = 23:59:61", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-05-27T24:00:00", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-05-27T23:60:00", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-05-27T23:59:61", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-05-27T07:32:00+24:00", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-05-27T07:32:00+07:60", OV_VALUE_ERR_SYNTAX},
        /* all digits, seconds and a complete offset are required */
        {"a = 1979-5-27", OV_VALUE_ERR_SYNTAX},
        {"a = 79-05-27", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-05-27T07:32", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-05-27T7:32:00", OV_VALUE_ERR_SYNTAX},
        {"a = 07:32", OV_VALUE_ERR_SYNTAX},
        {"a = 7:32:00", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-05-27T07:32:00.", OV_VALUE_ERR_SYNTAX},
        {"a = 07:32:00.", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-05-27T07:32:00+0700", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-05-27T07:32:00+07", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-05-27T07:32:00ZZ", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-05-27T", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-05-27X07:32:00", OV_VALUE_ERR_SYNTAX},
        /* a local time has no offset */
        {"a = 07:32:00Z", OV_VALUE_ERR_SYNTAX},
        /* two blanks do not join date and time */
        {"a = 1979-05-27  07:32:00", OV_VALUE_ERR_SYNTAX},
    };
    testrun(all_fail(bad, COUNT(bad)));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ARRAYS, INLINE TABLES
 *
 *      ------------------------------------------------------------------------
 */

int test_toml_arrays(void) {

    static const toml_good good[] = {
        {"a = []", "{\"a\":[]}"},
        {"a = [ ]", "{\"a\":[]}"},
        {"a = [\n]", "{\"a\":[]}"},
        {"a = [1]", "{\"a\":[i1]}"},
        {"a = [1, 2, 3]", "{\"a\":[i1,i2,i3]}"},
        {"a = [1,2,3,]", "{\"a\":[i1,i2,i3]}"},
        {"a = [ 1 , 2 ]", "{\"a\":[i1,i2]}"},
        /* values of different types */
        {"a = [1, \"a\", 'b', 1.5, true, 1979-05-27, [1], {x=1}]",
         "{\"a\":[i1,\"a\",\"b\",d1.5,T,\"1979-05-27\",[i1],{\"x\":i1}]}"},
        {"a = [[1,2],[3],[]]", "{\"a\":[[i1,i2],[i3],[]]}"},
        {"a = [[[[]]]]", "{\"a\":[[[[]]]]}"},
        /* newlines and comments between the values */
        {"a = [\n 1, # one\n 2,\n # two\n]", "{\"a\":[i1,i2]}"},
        {"a = [ # c\n\n  1\n\n  ,\n  2 # d\n]", "{\"a\":[i1,i2]}"},
        {"a = [\r\n1,\r\n2\r\n]", "{\"a\":[i1,i2]}"},
        {"a = [\"]\", \",\", '#']", "{\"a\":[\"]\",\",\",\"#\"]}"},
        {"a = [\"\"\"\na\n\"\"\", '''b''']", "{\"a\":[\"a\\x0A\",\"b\"]}"},
        {"a = [{x=1},{x=2}]", "{\"a\":[{\"x\":i1},{\"x\":i2}]}"},
        {"a = [inf, -inf, 0x10, 0o10, 0b10]", "{\"a\":[dinf,d-inf,i16,i8,i2]}"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const toml_bad bad[] = {
        {"a = [", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = [1", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = [1,", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = [1, 2", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = [[1]", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = [1 # c", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = [,]", OV_VALUE_ERR_SYNTAX},
        {"a = [,1]", OV_VALUE_ERR_SYNTAX},
        {"a = [1,,2]", OV_VALUE_ERR_SYNTAX},
        {"a = [1,,]", OV_VALUE_ERR_SYNTAX},
        {"a = [1 2]", OV_VALUE_ERR_SYNTAX},
        {"a = [1]]", OV_VALUE_ERR_SYNTAX},
        {"a = [1] 2", OV_VALUE_ERR_SYNTAX},
        {"a = [1; 2]", OV_VALUE_ERR_SYNTAX},
        {"a = [x = 1]", OV_VALUE_ERR_SYNTAX},
        {"a = [1, # c \x01\n]", OV_VALUE_ERR_SYNTAX},
        {"a = ]", OV_VALUE_ERR_SYNTAX},
    };
    testrun(all_fail(bad, COUNT(bad)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_inline_tables(void) {

    static const toml_good good[] = {
        {"a = {}", "{\"a\":{}}"},
        {"a = { }", "{\"a\":{}}"},
        {"a = {x=1}", "{\"a\":{\"x\":i1}}"},
        {"a = { x = 1, y = \"s\" }", "{\"a\":{\"x\":i1,\"y\":\"s\"}}"},
        {"a = {\"x y\" = 1, 'z.z' = 2, \"\" = 3}",
         "{\"a\":{\"x y\":i1,\"z.z\":i2,\"\":i3}}"},
        {"a = {x.y = 1, x.z = 2, w = 3}",
         "{\"a\":{\"x\":{\"y\":i1,\"z\":i2},\"w\":i3}}"},
        {"a = {x = {y = {z = 1}}}", "{\"a\":{\"x\":{\"y\":{\"z\":i1}}}}"},
        {"a = {x = [1, {y = 2}]}", "{\"a\":{\"x\":[i1,{\"y\":i2}]}}"},
        /* newlines belong to the values only */
        {"a = {x = [\n1,\n2\n], y = \"\"\"\nz\"\"\"}",
         "{\"a\":{\"x\":[i1,i2],\"y\":\"z\"}}"},
        {"a = {x=1} # c\nb = {}", "{\"a\":{\"x\":i1},\"b\":{}}"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const toml_bad bad[] = {
        {"a = {", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = {x=1", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = {x=1,", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = {x=", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = {x", OV_VALUE_ERR_SYNTAX},
        {"a = {x}", OV_VALUE_ERR_SYNTAX},
        {"a = {x 1}", OV_VALUE_ERR_SYNTAX},
        {"a = {x=1 y=2}", OV_VALUE_ERR_SYNTAX},
        {"a = {=1}", OV_VALUE_ERR_SYNTAX},
        {"a = {,}", OV_VALUE_ERR_SYNTAX},
        {"a = {x=1,,y=2}", OV_VALUE_ERR_SYNTAX},
        /* TOML 1.0: no trailing comma, no newline, no comment inside */
        {"a = {x=1,}", OV_VALUE_ERR_SYNTAX},
        {"a = {\nx=1}", OV_VALUE_ERR_SYNTAX},
        {"a = {x=1\n}", OV_VALUE_ERR_SYNTAX},
        {"a = {x=1,\ny=2}", OV_VALUE_ERR_SYNTAX},
        {"a = {x=1 # c\n}", OV_VALUE_ERR_SYNTAX},
        {"a = {x=1}}", OV_VALUE_ERR_SYNTAX},
        /* keys are unique */
        {"a = {x=1, x=2}", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = {x=1, \"x\"=2}", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = {x.y=1, x.y=2}", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = {x=1, x.y=2}", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = {x.y=1, x=2}", OV_VALUE_ERR_DUPLICATE_KEY},
        /* a closed inline table is complete */
        {"a = {x={y=1}, x.z=2}", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = {x=1}\na.y = 2", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = {x={}}\na.x.y = 2", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = {x.y=1}\na.x.z = 2", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = {x=1}\n[a]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = {x=1}\n[a.b]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = {x={}}\n[a.x]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = {x={}}\n[a.x.y]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = {x.y=1}\n[a.x]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = {x.y=1}\n[a.x.z]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = {}\n[[a]]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[t]\na = {x=1}\na.y = 2", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[t]\na = {x=1}\n[t.a.b]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = [{x=1}]\n[a.b]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = [{x=1}]\n[[a]]", OV_VALUE_ERR_DUPLICATE_KEY},
    };
    testrun(all_fail(bad, COUNT(bad)));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      KEYS, TABLES, ARRAYS OF TABLES
 *
 *      ------------------------------------------------------------------------
 */

int test_toml_keys(void) {

    static const toml_good good[] = {
        {"key = 1", "{\"key\":i1}"},
        {"bare_key-1 = 1", "{\"bare_key-1\":i1}"},
        {"A-Z_a-z_0-9 = 1", "{\"A-Z_a-z_0-9\":i1}"},
        {"1234 = 1", "{\"1234\":i1}"},
        {"- = 1", "{\"-\":i1}"},
        {"_ = 1", "{\"_\":i1}"},
        {"true = 1", "{\"true\":i1}"},
        {"inf = 1", "{\"inf\":i1}"},
        /* quoted keys */
        {"\"a b\" = 1", "{\"a b\":i1}"},
        {"'a b' = 1", "{\"a b\":i1}"},
        {"\"a.b\" = 1", "{\"a.b\":i1}"},
        {"\"\" = 1", "{\"\":i1}"},
        {"'' = 1", "{\"\":i1}"},
        {"\"a\\nb\\u00e9\" = 1", "{\"a\\x0Ab\\xC3\\xA9\":i1}"},
        {"'a\\n' = 1", "{\"a\\\\n\":i1}"},
        {"\"\xc3\xa9\" = 1", "{\"\\xC3\\xA9\":i1}"},
        {"\"a\" = 1\n'b' = 2\nc = 3", "{\"a\":i1,\"b\":i2,\"c\":i3}"},
        /* dotted keys */
        {"a.b = 1", "{\"a\":{\"b\":i1}}"},
        {"a.b.c.d = 1", "{\"a\":{\"b\":{\"c\":{\"d\":i1}}}}"},
        {"a . b = 1", "{\"a\":{\"b\":i1}}"},
        {"a\t.\tb = 1", "{\"a\":{\"b\":i1}}"},
        {"a.\"b.c\".'d e' = 1", "{\"a\":{\"b.c\":{\"d e\":i1}}}"},
        {"\"\".\"\" = 1", "{\"\":{\"\":i1}}"},
        {"3.14 = 1", "{\"3\":{\"14\":i1}}"},
        {"a.b = 1\na.c = 2\na.d.e = 3",
         "{\"a\":{\"b\":i1,\"c\":i2,\"d\":{\"e\":i3}}}"},
        {"a.b = 1\nc = 2\na.d = 3", "{\"a\":{\"b\":i1,\"d\":i3},\"c\":i2}"},
        /* keys keep the order of the document */
        {"z = 1\ny = 2\nx = 3", "{\"z\":i1,\"y\":i2,\"x\":i3}"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const toml_bad bad[] = {
        {"= 1", OV_VALUE_ERR_SYNTAX},
        {".a = 1", OV_VALUE_ERR_SYNTAX},
        {"a. = 1", OV_VALUE_ERR_SYNTAX},
        {"a..b = 1", OV_VALUE_ERR_SYNTAX},
        {"a b = 1", OV_VALUE_ERR_SYNTAX},
        {"a:b = 1", OV_VALUE_ERR_SYNTAX},
        {"a+b = 1", OV_VALUE_ERR_SYNTAX},
        {"a: 1", OV_VALUE_ERR_SYNTAX},
        /* bare keys are ASCII */
        {"\xc3\xa9 = 1", OV_VALUE_ERR_SYNTAX},
        {"\"a\nb\" = 1", OV_VALUE_ERR_SYNTAX},
        {"\"a", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"'a", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"\"a\\q\" = 1", OV_VALUE_ERR_INVALID_ESCAPE},
        {"\"a\"\"b\" = 1", OV_VALUE_ERR_SYNTAX},
        {"\"\"\"a\"\"\" = 1", OV_VALUE_ERR_SYNTAX},
        {"'''a''' = 1", OV_VALUE_ERR_SYNTAX},
        /* keys are C strings of the API: no U+0000 */
        {"\"a\\u0000b\" = 1", OV_VALUE_ERR_INVALID_ESCAPE},
        {"[\"\\u0000\"]", OV_VALUE_ERR_INVALID_ESCAPE},
    };
    testrun(all_fail(bad, COUNT(bad)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_tables(void) {

    static const toml_good good[] = {
        {"[a]", "{\"a\":{}}"},
        {"[a]\n", "{\"a\":{}}"},
        {"[a]\nb = 1", "{\"a\":{\"b\":i1}}"},
        {"x = 1\n[a]\nb = 2\n[c]\nd = 3",
         "{\"x\":i1,\"a\":{\"b\":i2},\"c\":{\"d\":i3}}"},
        {"[a.b.c]\nd = 1", "{\"a\":{\"b\":{\"c\":{\"d\":i1}}}}"},
        {"[ a . b ]\nc = 1", "{\"a\":{\"b\":{\"c\":i1}}}"},
        {"[\"a.b\".'c d']\ne = 1", "{\"a.b\":{\"c d\":{\"e\":i1}}}"},
        {"[\"\"]\na = 1", "{\"\":{\"a\":i1}}"},
        {"[a] # comment\n[b]", "{\"a\":{},\"b\":{}}"},
        /* a table defined before its parent */
        {"[a.b]\nx = 1\n[a]\ny = 2", "{\"a\":{\"b\":{\"x\":i1},\"y\":i2}}"},
        {"[a.b.c]\n[a.b]\n[a]", "{\"a\":{\"b\":{\"c\":{}}}}"},
        /* tables in any order */
        {"[a]\n[b]\n[a.c]\n[b.d]", "{\"a\":{\"c\":{}},\"b\":{\"d\":{}}}"},
        /* dotted keys inside of a table are relative to it */
        {"[a]\nb.c = 1\nb.d = 2", "{\"a\":{\"b\":{\"c\":i1,\"d\":i2}}}"},
        /* sub-tables of a table of dotted keys */
        {"[a]\nb.c = 1\n[a.b.d]\ne = 1",
         "{\"a\":{\"b\":{\"c\":i1,\"d\":{\"e\":i1}}}}"},
        {"a.b = 1\n[a.c]\nd = 1", "{\"a\":{\"b\":i1,\"c\":{\"d\":i1}}}"},
        {"[a]\nb = [1]\nc = {d = 1}", "{\"a\":{\"b\":[i1],\"c\":{\"d\":i1}}}"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const toml_bad bad[] = {
        {"[]", OV_VALUE_ERR_SYNTAX},
        {"[ ]", OV_VALUE_ERR_SYNTAX},
        {"[a.]", OV_VALUE_ERR_SYNTAX},
        {"[.a]", OV_VALUE_ERR_SYNTAX},
        {"[a..b]", OV_VALUE_ERR_SYNTAX},
        {"[a", OV_VALUE_ERR_SYNTAX},
        {"[a\n]", OV_VALUE_ERR_SYNTAX},
        {"[", OV_VALUE_ERR_SYNTAX},
        {"[a]]", OV_VALUE_ERR_SYNTAX},
        {"[a] b = 1", OV_VALUE_ERR_SYNTAX},
        {"[a] [b]", OV_VALUE_ERR_SYNTAX},
        {"[a b]", OV_VALUE_ERR_SYNTAX},
        {"[a=b]", OV_VALUE_ERR_SYNTAX},
        {"[\"a\"", OV_VALUE_ERR_SYNTAX},
        {"[\"a", OV_VALUE_ERR_UNEXPECTED_EOF},
        /* a table is defined once */
        {"[a]\n[a]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[a]\nx = 1\n[b]\n[a]\ny = 2", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[a.b]\n[a]\n[a]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[a.b]\n[a.b]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[a]\n[a.b]\n[a.b.c]\n[a.b]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[a]\n[\"a\"]", OV_VALUE_ERR_DUPLICATE_KEY},
        /* a key with a value is no table */
        {"a = 1\n[a]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = 1\n[a.b]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = \"s\"\n[a.b.c]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[a]\nb = 1\n[a.b]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = [1]\n[a]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = [1]\n[a.b]", OV_VALUE_ERR_DUPLICATE_KEY},
        /* tables of dotted keys are not defined again by a header */
        {"a.b = 1\n[a]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a.b.c = 1\n[a.b]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[a]\nb.c = 1\n[a.b]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[a]\nb.c.d = 1\n[a.b.c]", OV_VALUE_ERR_DUPLICATE_KEY},
        /* ... neither those which a header below them created */
        {"[a.b.c]\n[a]\nb.x = 1\n[a.b]", OV_VALUE_ERR_DUPLICATE_KEY},
        /* dotted keys add nothing to a table of a header */
        {"[a.b]\n[a]\nb.x = 1", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[a.b.c]\nz = 9\n[a]\nb.c.t = 1", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[a]\n[b]\n[a.c]\n[b.d]\n[a.c]", OV_VALUE_ERR_DUPLICATE_KEY},
    };
    testrun(all_fail(bad, COUNT(bad)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_arrays_of_tables(void) {

    static const toml_good good[] = {
        {"[[a]]", "{\"a\":[{}]}"},
        {"[[a]]\n[[a]]\n[[a]]", "{\"a\":[{},{},{}]}"},
        {"[[a]]\nx = 1\n[[a]]\nx = 2", "{\"a\":[{\"x\":i1},{\"x\":i2}]}"},
        {"[[a]]\nx = 1\n\n[[a]]\n\n[[a]]\nx = 3\ny = 4",
         "{\"a\":[{\"x\":i1},{},{\"x\":i3,\"y\":i4}]}"},
        {"[[ a . b ]]\nx = 1", "{\"a\":{\"b\":[{\"x\":i1}]}}"},
        {"[[\"a.b\"]]\nx = 1", "{\"a.b\":[{\"x\":i1}]}"},
        /* sub-tables belong to the last table of the array */
        {"[[a]]\n[a.b]\nx = 1\n[[a]]\n[a.b]\nx = 2",
         "{\"a\":[{\"b\":{\"x\":i1}},{\"b\":{\"x\":i2}}]}"},
        /* arrays of tables inside of arrays of tables */
        {"[[a]]\n[[a.b]]\nx = 1\n[[a.b]]\nx = 2\n[[a]]\n[[a.b]]\nx = 3",
         "{\"a\":[{\"b\":[{\"x\":i1},{\"x\":i2}]},{\"b\":[{\"x\":i3}]}]}"},
        {"[[a]]\n[[a.b]]\n[a.b.c]\nx = 1",
         "{\"a\":[{\"b\":[{\"c\":{\"x\":i1}}]}]}"},
        /* the example of the specification */
        {"[[fruits]]\nname = \"apple\"\n\n[fruits.physical]\n"
         "color = \"red\"\nshape = \"round\"\n\n[[fruits.varieties]]\n"
         "name = \"red delicious\"\n\n[[fruits.varieties]]\n"
         "name = \"granny smith\"\n\n[[fruits]]\nname = \"banana\"\n\n"
         "[[fruits.varieties]]\nname = \"plantain\"\n",
         "{\"fruits\":[{\"name\":\"apple\",\"physical\":{\"color\":\"red\","
         "\"shape\":\"round\"},\"varieties\":[{\"name\":\"red delicious\"},"
         "{\"name\":\"granny smith\"}]},{\"name\":\"banana\","
         "\"varieties\":[{\"name\":\"plantain\"}]}]}"},
        {"[[a.b]]\nx = 1\n[a]\ny = 2", "{\"a\":{\"b\":[{\"x\":i1}],\"y\":i2}}"},
        {"[a]\n[[a.b]]\nx = 1\n[[a.b]]", "{\"a\":{\"b\":[{\"x\":i1},{}]}}"},
        {"[[a]]\nb.c = 1\n[[a]]\nb.c = 2",
         "{\"a\":[{\"b\":{\"c\":i1}},{\"b\":{\"c\":i2}}]}"},
    };
    testrun(all_decode(good, COUNT(good)));

    static const toml_bad bad[] = {
        {"[[]]", OV_VALUE_ERR_SYNTAX},
        {"[[a]", OV_VALUE_ERR_SYNTAX},
        {"[[a", OV_VALUE_ERR_SYNTAX},
        {"[[a]]]", OV_VALUE_ERR_SYNTAX},
        {"[ [a]]", OV_VALUE_ERR_SYNTAX},
        {"[[a] ]", OV_VALUE_ERR_SYNTAX},
        {"[[a]] x = 1", OV_VALUE_ERR_SYNTAX},
        {"[[a.]]", OV_VALUE_ERR_SYNTAX},
        /* an array of tables and a table do not share a name */
        {"[[a]]\n[a]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[a]\n[[a]]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[a.b]\n[[a]]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[[a]]\n[[a.b]]\n[a.b]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[[a]]\n[a.b]\n[[a.b]]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[[a]]\n[a.b]\n[a.b]", OV_VALUE_ERR_DUPLICATE_KEY},
        /* nor does a value */
        {"a = 1\n[[a]]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = 1\n[[a.b]]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[[a]]\nb = 1\n[a.b]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[[a]]\nb = 1\n[[a.b]]", OV_VALUE_ERR_DUPLICATE_KEY},
        /* an array of a value is complete */
        {"a = []\n[[a]]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = [{}]\n[[a]]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[t]\na = []\n[[t.a]]", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[[a]]\nx = 1\nx = 2", OV_VALUE_ERR_DUPLICATE_KEY},
    };
    testrun(all_fail(bad, COUNT(bad)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_duplicate_keys(void) {

    static const toml_bad bad[] = {
        {"a = 1\na = 2", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = 1\na = 1", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = 1\n\"a\" = 2", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = 1\n'a' = 2", OV_VALUE_ERR_DUPLICATE_KEY},
        {"\"\" = 1\n'' = 2", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = 1\nb = 2\nc = 3\na = 4", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a.b = 1\na.b = 2", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a.b = 1\na.\"b\" = 2", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = 1\na.b = 2", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a.b = 1\na.b.c = 2", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a.b.c = 1\na.b = 2", OV_VALUE_ERR_DUPLICATE_KEY},
        {"a = [1]\na.b = 2", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[t]\na = 1\na = 2", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[t]\na.b = 1\na.b = 2", OV_VALUE_ERR_DUPLICATE_KEY},
        {"[t]\na = 1\n[t.a]", OV_VALUE_ERR_DUPLICATE_KEY},
    };
    testrun(all_fail(bad, COUNT(bad)));

    /* duplicate keys are an error of TOML itself: the option which lets
     * other formats accept them changes nothing */
    ov_value_config cfg = ov_value_config_default();
    cfg.options.reject_duplicate_keys = false;
    testrun(fails_n("a = 1\na = 2", 11, cfg, OV_VALUE_ERR_DUPLICATE_KEY, 2, 0));
    testrun(fails_n("[a]\n[a]", 7, cfg, OV_VALUE_ERR_DUPLICATE_KEY, 2, 0));

    /* the same key in different tables is no duplicate */
    testrun(decodes("a = 1\n[t]\na = 2\n[u]\na = 3\n[[v]]\na = 4\n[[v]]\na = 5",
                    "{\"a\":i1,\"t\":{\"a\":i2},\"u\":{\"a\":i3},"
                    "\"v\":[{\"a\":i4},{\"a\":i5}]}"));
    /* keys differ by case */
    testrun(decodes("a = 1\nA = 2", "{\"a\":i1,\"A\":i2}"));

    /* more keys than the small object layout holds: still found */
    char doc[1024] = {0};
    size_t used = 0;
    for (int i = 0; i < 40; i++)
        used += (size_t)snprintf(doc + used, sizeof(doc) - used, "k%d = %d\n",
                                 i, i);
    snprintf(doc + used, sizeof(doc) - used, "k17 = 0\n");
    testrun(fails_at(doc, OV_VALUE_ERR_DUPLICATE_KEY, 41, 0));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      LIMITS
 *
 *      ------------------------------------------------------------------------
 */

static bool limit_ok(const char *in, ov_value_config cfg, const char *out) {
    return decodes_n(in, strlen(in), cfg, out);
}

static bool limit_hit(const char *in, ov_value_config cfg) {
    return fails_n(in, strlen(in), cfg, OV_VALUE_ERR_LIMIT_EXCEEDED, 0, 0);
}

int test_toml_limit_depth(void) {

    /* max_depth is the number of containers below the root table */
    ov_value_config cfg = ov_value_config_default();

    cfg.limits.max_depth = 1;
    testrun(limit_ok("a = 1", cfg, "{\"a\":i1}"));
    testrun(limit_ok("a = [1]", cfg, "{\"a\":[i1]}"));
    testrun(limit_ok("a = {b=1}", cfg, "{\"a\":{\"b\":i1}}"));
    testrun(limit_ok("a.b = 1", cfg, "{\"a\":{\"b\":i1}}"));
    testrun(limit_ok("[a]\nb = 1", cfg, "{\"a\":{\"b\":i1}}"));
    testrun(limit_hit("a = [[1]]", cfg));
    testrun(limit_hit("a = [{b=1}]", cfg));
    testrun(limit_hit("a = {b={c=1}}", cfg));
    testrun(limit_hit("a = {b=[1]}", cfg));
    testrun(limit_hit("a = {b.c=1}", cfg));
    testrun(limit_hit("a.b.c = 1", cfg));
    testrun(limit_hit("a.b = [1]", cfg));
    testrun(limit_hit("[a]\nb = [1]", cfg));
    testrun(limit_hit("[a]\nb.c = 1", cfg));
    testrun(limit_hit("[a.b]", cfg));
    testrun(limit_hit("[[a]]", cfg));

    cfg.limits.max_depth = 2;
    testrun(limit_ok("a = [[1]]", cfg, "{\"a\":[[i1]]}"));
    testrun(limit_ok("a = [{b=1}]", cfg, "{\"a\":[{\"b\":i1}]}"));
    testrun(limit_ok("a = {b.c=1}", cfg, "{\"a\":{\"b\":{\"c\":i1}}}"));
    testrun(limit_ok("a.b.c = 1", cfg, "{\"a\":{\"b\":{\"c\":i1}}}"));
    testrun(limit_ok("[a]\nb = [1]", cfg, "{\"a\":{\"b\":[i1]}}"));
    testrun(limit_ok("[a]\nb.c = 1", cfg, "{\"a\":{\"b\":{\"c\":i1}}}"));
    testrun(limit_ok("[a.b]", cfg, "{\"a\":{\"b\":{}}}"));
    testrun(limit_ok("[[a]]\nb = 1", cfg, "{\"a\":[{\"b\":i1}]}"));
    testrun(limit_hit("a = [[[1]]]", cfg));
    testrun(limit_hit("a.b.c.d = 1", cfg));
    testrun(limit_hit("[a.b]\nc = [1]", cfg));
    testrun(limit_hit("[a.b.c]", cfg));
    testrun(limit_hit("[a]\nb.c.d = 1", cfg));
    testrun(limit_hit("[[a]]\nb = [1]", cfg));
    testrun(limit_hit("[[a.b]]", cfg));
    testrun(limit_hit("[[a]]\n[a.b]", cfg));
    testrun(limit_hit("[[a]]\n[[a.b]]", cfg));

    cfg.limits.max_depth = 3;
    testrun(limit_ok("[[a]]\n[a.b]", cfg, "{\"a\":[{\"b\":{}}]}"));
    testrun(limit_ok("[[a.b]]", cfg, "{\"a\":{\"b\":[{}]}}"));
    testrun(limit_ok("[[a]]\nb = [1]", cfg, "{\"a\":[{\"b\":[i1]}]}"));
    testrun(limit_hit("[[a]]\n[[a.b]]", cfg));
    testrun(limit_hit("[[a]]\n[a.b]\nc = [1]", cfg));

    /* a header starts at the root again: depth is not accumulated */
    testrun(limit_ok("[a.b.c]\n[d.e.f]\n[g]\nh = [[1]]", cfg,
                     "{\"a\":{\"b\":{\"c\":{}}},\"d\":{\"e\":{\"f\":{}}},"
                     "\"g\":{\"h\":[[i1]]}}"));

    /* the default limit */
    char deep[2 * 200 + 8] = {0};
    size_t n = OV_VALUE_DEFAULT_MAX_DEPTH;
    memcpy(deep, "a = ", 4);
    memset(deep + 4, '[', n);
    memset(deep + 4 + n, ']', n);
    ov_value *v = ov_value_toml_decode(deep);
    testrun(v);
    const ov_value *cur = ov_value_object_get(v, "a");
    size_t levels = 0;
    while (ov_value_is_array(cur)) {
        levels++;
        cur = ov_value_array_get(cur, 0);
    }
    testrun(n == levels);
    v = ov_value_free(v);

    memset(deep + 4, '[', n + 1);
    memset(deep + 4 + n + 1, ']', n + 1);
    testrun(fails(deep, OV_VALUE_ERR_LIMIT_EXCEEDED));

    /* no config gets more than OV_VALUE_MAX_DEPTH_LIMIT */
    char deeper[2 * 300 + 8] = {0};
    n = OV_VALUE_MAX_DEPTH_LIMIT;
    cfg.limits.max_depth = 100000;
    memcpy(deeper, "a = ", 4);
    memset(deeper + 4, '[', n);
    memset(deeper + 4 + n, ']', n);
    v = ov_value_toml_parse(deeper, strlen(deeper), cfg, NULL);
    testrun(v);
    v = ov_value_free(v);
    memset(deeper + 4, '[', n + 1);
    memset(deeper + 4 + n + 1, ']', n + 1);
    testrun(limit_hit(deeper, cfg));

    /* deeply nested and never closed */
    char open[5000] = {0};
    memcpy(open, "a = ", 4);
    memset(open + 4, '[', sizeof(open) - 5);
    testrun(limit_hit(open, cfg));
    memset(open + 4, '{', sizeof(open) - 5);
    testrun(fails(open, OV_VALUE_ERR_SYNTAX));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_limit_nodes(void) {

    /* every value counts, the root table and the tables keys create too */
    ov_value_config cfg = ov_value_config_default();

    cfg.limits.max_nodes = 1;
    testrun(limit_ok("", cfg, "{}"));
    testrun(limit_ok("# nothing", cfg, "{}"));
    testrun(limit_hit("a = 1", cfg));
    testrun(limit_hit("a = \"s\"", cfg));
    testrun(limit_hit("a = 's'", cfg));
    testrun(limit_hit("a = []", cfg));
    testrun(limit_hit("a = {}", cfg));
    testrun(limit_hit("[a]", cfg));
    testrun(limit_hit("[[a]]", cfg));

    cfg.limits.max_nodes = 2;
    testrun(limit_ok("a = 1", cfg, "{\"a\":i1}"));
    testrun(limit_ok("a = \"s\"", cfg, "{\"a\":\"s\"}"));
    testrun(limit_ok("a = []", cfg, "{\"a\":[]}"));
    testrun(limit_ok("[a]", cfg, "{\"a\":{}}"));
    testrun(limit_hit("a = 1\nb = 2", cfg));
    testrun(limit_hit("a = [1]", cfg));
    testrun(limit_hit("a = {x=1}", cfg));
    testrun(limit_hit("a.b = 1", cfg));
    testrun(limit_hit("[a.b]", cfg));
    testrun(limit_hit("[[a]]", cfg));
    testrun(limit_hit("[a]\nb = 1", cfg));

    cfg.limits.max_nodes = 4;
    testrun(limit_ok("a = [1,2]", cfg, "{\"a\":[i1,i2]}"));
    testrun(limit_ok("a.b.c = 1", cfg, "{\"a\":{\"b\":{\"c\":i1}}}"));
    testrun(limit_ok("[[a]]\nb = 1", cfg, "{\"a\":[{\"b\":i1}]}"));
    testrun(limit_ok("[[a]]\n[[a]]", cfg, "{\"a\":[{},{}]}"));
    testrun(limit_hit("a = [1,2,3]", cfg));
    testrun(limit_hit("a.b.c.d = 1", cfg));
    testrun(limit_hit("[[a]]\n[[a]]\n[[a]]", cfg));
    testrun(limit_hit("a = 1\nb = 2\nc = 3\nd = 4", cfg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_limit_string_length(void) {

    ov_value_config cfg = ov_value_config_default();
    cfg.limits.max_string_length = 5;

    testrun(limit_ok("a = \"12345\"", cfg, "{\"a\":\"12345\"}"));
    testrun(limit_ok("a = '12345'", cfg, "{\"a\":\"12345\"}"));
    testrun(limit_ok("a = \"\"\"12345\"\"\"", cfg, "{\"a\":\"12345\"}"));
    testrun(limit_ok("a = '''12345'''", cfg, "{\"a\":\"12345\"}"));
    testrun(limit_ok("abcde = 1", cfg, "{\"abcde\":i1}"));
    testrun(limit_ok("\"abcde\" = 1", cfg, "{\"abcde\":i1}"));
    /* the limit is on the string, not on the text which writes it */
    testrun(limit_ok("a = \"\\u0041\\t\\n\\\\\\\"\"", cfg,
                     "{\"a\":\"A\\x09\\x0A\\\\\\\"\"}"));
    testrun(limit_ok("a = \"\"\"\n12\\\n      345\"\"\"", cfg,
                     "{\"a\":\"12345\"}"));
    /* numbers are no strings */
    testrun(limit_ok("a = 1234567", cfg, "{\"a\":i1234567}"));

    testrun(limit_hit("a = \"123456\"", cfg));
    testrun(limit_hit("a = '123456'", cfg));
    testrun(limit_hit("a = \"\"\"123456\"\"\"", cfg));
    testrun(limit_hit("a = '''123456'''", cfg));
    testrun(limit_hit("a = \"\"\"1234\"\"\"\"\"", cfg));
    testrun(limit_hit("abcdef = 1", cfg));
    testrun(limit_hit("\"abcdef\" = 1", cfg));
    testrun(limit_hit("'abcdef' = 1", cfg));
    testrun(limit_hit("[abcdef]", cfg));
    testrun(limit_hit("a.abcdef = 1", cfg));
    /* bytes count, not characters */
    testrun(limit_hit("a = \"\\u00e9\\u00e9\\u00e9\"", cfg));
    testrun(limit_hit("a = \"\xc3\xa9\xc3\xa9\xc3\xa9\"", cfg));
    testrun(limit_ok("a = \"\\u20AC\\u00e9\"", cfg,
                     "{\"a\":\"\\xE2\\x82\\xAC\\xC3\\xA9\"}"));

    /* date and time values are kept as strings: the limit is theirs too
     * (the digits of a fraction were not bounded at all) */
    testrun(limit_hit("a = 1979-05-27", cfg));
    testrun(limit_hit("a = [1979-05-27]", cfg));

    cfg.limits.max_string_length = 20;
    testrun(limit_ok("a = 1979-05-27T07:32:00", cfg,
                     "{\"a\":\"1979-05-27T07:32:00\"}"));
    testrun(limit_ok("a = 1979-05-27T07:32:00Z", cfg,
                     "{\"a\":\"1979-05-27T07:32:00Z\"}"));
    testrun(limit_hit("a = 1979-05-27T07:32:00.1", cfg));
    testrun(limit_hit("a = 1979-05-27T07:32:00.1234567890123456789", cfg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_values_out_of_memory(void) {

    /* A value which could not be allocated gave NULL with an error without
     * code */

    static const char *in[] = {
        "a = \"x\"",          "a = 'x'",     "a = 42",
        "a = 0x2a",            "a = 1.5",     "a = inf",
        "a = 1979-05-27",      "a = [\"x\"]", "a = {b = 1}",
    };

    ov_value_config cfg = ov_value_config_default();

    values_fail = true;
    for (size_t i = 0; i < sizeof(in) / sizeof(in[0]); i++) {
        ov_value_error err = {0};
        ov_value *v = ov_value_toml_parse(in[i], strlen(in[i]), cfg, &err);
        testrun(NULL == v);
        testrun(OV_VALUE_ERR_MEMORY == err.code);
    }
    values_fail = false;

    testrun(limit_ok("a = 42", cfg, "{\"a\":i42}"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_limit_input_size(void) {

    ov_value_config cfg = ov_value_config_default();
    cfg.limits.max_input_size = 5;

    testrun(decodes_n("a = 1", 5, cfg, "{\"a\":i1}"));
    testrun(fails_n("a = 12", 6, cfg, OV_VALUE_ERR_LIMIT_EXCEEDED, 1, 1));
    /* checked before anything is read */
    testrun(fails_n("\0\0\0\0\0\0", 6, cfg, OV_VALUE_ERR_LIMIT_EXCEEDED, 1, 1));
    testrun(fails_n(NULL, 6, cfg, OV_VALUE_ERR_INVALID_ARG, 1, 1));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ERROR REPORTS
 *
 *      ------------------------------------------------------------------------
 */

int test_toml_error_position(void) {

    /* line and column count from 1 */
    testrun(fails_at("= 1", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(fails_at("a", OV_VALUE_ERR_SYNTAX, 1, 2));
    testrun(fails_at("a = ", OV_VALUE_ERR_UNEXPECTED_EOF, 1, 5));
    testrun(fails_at("a = \"abc", OV_VALUE_ERR_UNEXPECTED_EOF, 1, 9));
    testrun(fails_at("a = \"a\\qb\"", OV_VALUE_ERR_INVALID_ESCAPE, 1, 9));
    testrun(fails_at("a = \"a\nb\"", OV_VALUE_ERR_SYNTAX, 1, 7));
    testrun(fails_at("a = 1 b = 2", OV_VALUE_ERR_SYNTAX, 1, 7));
    testrun(fails_at("a = [1 2]", OV_VALUE_ERR_SYNTAX, 1, 8));
    testrun(fails_at("a = {x=1,}", OV_VALUE_ERR_SYNTAX, 1, 10));
    testrun(fails_at("a = {x=1, x=2}", OV_VALUE_ERR_DUPLICATE_KEY, 1, 14));
    testrun(fails_at("[a", OV_VALUE_ERR_SYNTAX, 1, 3));

    /* lines are counted over LF and CRLF, comments, blank lines and the
     * lines of multi-line values */
    testrun(fails_at("a = 1\nb = 2\n= 3", OV_VALUE_ERR_SYNTAX, 3, 1));
    testrun(fails_at("a = 1\r\nb = 2\r\n= 3", OV_VALUE_ERR_SYNTAX, 3, 1));
    testrun(fails_at("# c\n\n\n  = 3", OV_VALUE_ERR_SYNTAX, 4, 3));
    testrun(fails_at("a = \"\"\"\n\n\n\"\"\"\n= 3", OV_VALUE_ERR_SYNTAX, 5, 1));
    testrun(fails_at("a = [\n1,\n2\n]\n= 3", OV_VALUE_ERR_SYNTAX, 5, 1));
    testrun(fails_at("a = [\n1,\n,\n]", OV_VALUE_ERR_SYNTAX, 3, 1));
    testrun(fails_at("a = 1\na = 2", OV_VALUE_ERR_DUPLICATE_KEY, 2, 6));
    testrun(fails_at("[a]\nb = 1\n[a]", OV_VALUE_ERR_DUPLICATE_KEY, 3, 4));
    testrun(
        fails_at("[a]\n[b]\nc = 1\nc = 2\n", OV_VALUE_ERR_DUPLICATE_KEY, 4, 6));

    /* a tab is one column */
    testrun(fails_at("\t\t= 1", OV_VALUE_ERR_SYNTAX, 1, 3));

    /* the offset is the byte the decoder stopped at */
    ov_value_error err = {0};
    testrun(NULL == ov_value_toml_parse("a = 1\nb = \xc3\xa9", 12,
                                        ov_value_config_default(), &err));
    testrun(OV_VALUE_ERR_SYNTAX == err.code);
    testrun(2 == err.line);
    testrun(err.offset >= 10 && err.offset <= 12);

    testrun(NULL == ov_value_toml_parse("a = 1\n= 2", 9,
                                        ov_value_config_default(), &err));
    testrun(6 == err.offset && 2 == err.line && 1 == err.column);
    testrun(0 == strcmp(err.message, "Invalid TOML key character"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_utf8_nul_bom(void) {

    ov_value_config cfg = ov_value_config_default();
    ov_value_error err = {0};

    /* a byte order mark is skipped, at the start only */
    testrun(decodes("\xef\xbb\xbf"
                    "a = 1",
                    "{\"a\":i1}"));
    testrun(decodes("\xef\xbb\xbf", "{}"));
    testrun(fails("a = 1\n\xef\xbb\xbf"
                  "b = 2",
                  OV_VALUE_ERR_SYNTAX));
    testrun(fails("\xef\xbb\xbf\xef\xbb\xbf"
                  "a = 1",
                  OV_VALUE_ERR_SYNTAX));

    /* invalid UTF-8 is refused wherever it stands, the offset is the
     * first invalid byte */
    static const struct {
        const char *in;
        size_t offset;
    } utf8[] = {
        {"a = \"\xff\"", 5},
        {"a = \"\xc3\"", 5},
        {"a = \"\xc3(\"", 5},
        {"a = \"\xe2\x82\"", 5},
        {"a = \"ok\" # \x80", 11},
        {"a = '\xc0\xaf'", 5},
        {"a = \"\xed\xa0\x80\"", 5},
        {"a = \"\xf4\x90\x80\x80\"", 5},
        {"\xfe = 1", 0},
        {"a = 1\n\"\xf8\x88\x80\x80\x80\" = 2", 7},
        {"a = '''\n\xe2\x28\xa1'''", 8},
    };
    for (size_t i = 0; i < COUNT(utf8); i++) {
        testrun(NULL ==
                ov_value_toml_parse(utf8[i].in, strlen(utf8[i].in), cfg, &err));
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

    /* a document cut inside of a character */
    testrun(fails_n("a = \"\xe2\x82\xac\"", 7, cfg, OV_VALUE_ERR_UTF8, 1, 6));
    testrun(decodes_n("a = \"\xe2\x82\xac\"", 9, cfg,
                      "{\"a\":\"\\xE2\\x82\\xAC\"}"));

    /* a zero byte is refused wherever it stands, the offset is its place */
    static const struct {
        const char *in;
        size_t size;
        size_t offset;
    } nul[] = {
        {"\0", 1, 0},
        {"a\0 = 1", 6, 1},
        {"a = \0", 5, 4},
        {"a = 1\0", 6, 5},
        {"a = \"x\0y\"", 9, 6},
        {"a = 'x\0y'", 9, 6},
        {"a = \"\"\"x\0y\"\"\"", 13, 8},
        {"a = 1 # c\0", 10, 9},
        {"a = [1,\0 2]", 11, 7},
        {"a = 1\nb = 2\n\0", 13, 12},
    };
    for (size_t i = 0; i < COUNT(nul); i++) {
        testrun(NULL == ov_value_toml_parse(nul[i].in, nul[i].size, cfg, &err));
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

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_truncated_input(void) {

    /* the end of the input at every interesting place */
    static const toml_bad bad[] = {
        {"a", OV_VALUE_ERR_SYNTAX},
        {"a ", OV_VALUE_ERR_SYNTAX},
        {"a.", OV_VALUE_ERR_SYNTAX},
        {"a.b", OV_VALUE_ERR_SYNTAX},
        {"\"a", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"\"a\"", OV_VALUE_ERR_SYNTAX},
        {"a =", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = ", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = \"", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = \"x", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = \"x\\", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = \"x\\u", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"x\\u00", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"x\\U0001F6", OV_VALUE_ERR_INVALID_ESCAPE},
        {"a = \"\"\"", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = \"\"\"x", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = \"\"\"x\n", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = \"\"\"x\\", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = \"\"\"x\\\n", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = \"\"\"x\"", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = \"\"\"x\"\"", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = '", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = 'x", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = '''", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = '''x''", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = +", OV_VALUE_ERR_SYNTAX},
        {"a = 0x", OV_VALUE_ERR_SYNTAX},
        {"a = 1.", OV_VALUE_ERR_SYNTAX},
        {"a = 1e", OV_VALUE_ERR_SYNTAX},
        {"a = 1_", OV_VALUE_ERR_SYNTAX},
        {"a = tru", OV_VALUE_ERR_SYNTAX},
        {"a = in", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-05-", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-05-27T", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-05-27T07:32", OV_VALUE_ERR_SYNTAX},
        {"a = 1979-05-27T07:32:00+", OV_VALUE_ERR_SYNTAX},
        {"a = [", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = [1", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = [1,", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = [1,\n", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = [1, # c", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = [[", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = [\"x", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = {", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = {x", OV_VALUE_ERR_SYNTAX},
        {"a = {x.", OV_VALUE_ERR_SYNTAX},
        {"a = {x =", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = {x = 1", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = {x = 1,", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"a = {x = [", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"[", OV_VALUE_ERR_SYNTAX},
        {"[a", OV_VALUE_ERR_SYNTAX},
        {"[a.", OV_VALUE_ERR_SYNTAX},
        {"[a.b", OV_VALUE_ERR_SYNTAX},
        {"[\"a", OV_VALUE_ERR_UNEXPECTED_EOF},
        {"[[", OV_VALUE_ERR_SYNTAX},
        {"[[a", OV_VALUE_ERR_SYNTAX},
        {"[[a]", OV_VALUE_ERR_SYNTAX},
    };
    testrun(all_fail(bad, COUNT(bad)));

    /* complete without a newline at the end */
    static const toml_good good[] = {
        {"a = 1", "{\"a\":i1}"},
        {"a = \"x\"", "{\"a\":\"x\"}"},
        {"a = [1]", "{\"a\":[i1]}"},
        {"a = {x=1}", "{\"a\":{\"x\":i1}}"},
        {"[a]", "{\"a\":{}}"},
        {"[[a]]", "{\"a\":[{}]}"},
        {"a = 1 #", "{\"a\":i1}"},
        {"a = 1979-05-27", "{\"a\":\"1979-05-27\"}"},
        {"a = 1979-05-27 07:32:00", "{\"a\":\"1979-05-27 07:32:00\"}"},
    };
    testrun(all_decode(good, COUNT(good)));

    /* every prefix of a document of all constructs: a value, or an error
     * with a code, a message and a position inside of the prefix */
    static const char doc[] =
        "# comment\n"
        "title = \"T\\u00e9\\n\" # c\n"
        "lit = 'a\\b'\n"
        "ml = \"\"\"\nx \\\n  y\"\" z\"\"\"\n"
        "mll = '''\nq''r'''\n"
        "n = [1, -2, 0x1f, 0o7, 0b1, 1_0, 1.5e-3, inf, nan, true, false]\n"
        "d = [1979-05-27T07:32:00Z, 1979-05-27 07:32:00, 07:32:00.5]\n"
        "a.b.\"c d\" = {x = 1, y.z = [{}, {k = 'v'}]}\n"
        "\n"
        "[t.u]\n"
        "k = [\n  1, # one\n  2,\n]\n"
        "[[aot]]\n"
        "x = 1\n"
        "[aot.sub]\n"
        "y = 2\n"
        "[[aot]]\n"
        "[[aot.in]]\n"
        "z = 3\r\n";
    const size_t size = sizeof(doc) - 1;
    ov_value_config cfg = ov_value_config_default();
    size_t complete = 0;

    for (size_t n = 0; n <= size; n++) {
        ov_value_error err;
        memset(&err, 0xff, sizeof(err));
        ov_value *v = ov_value_toml_parse(doc, n, cfg, &err);
        if (v) {
            testrun(ov_value_is_object(v));
            testrun(OV_VALUE_OK == err.code);
            complete++;
        } else {
            testrun(OV_VALUE_ERR_SYNTAX == err.code ||
                    OV_VALUE_ERR_UNEXPECTED_EOF == err.code ||
                    OV_VALUE_ERR_INVALID_ESCAPE == err.code ||
                    OV_VALUE_ERR_UTF8 == err.code);
            testrun(err.offset <= n);
            testrun(err.line >= 1 && err.column >= 1);
            testrun(0 != err.message[0]);
        }
        v = ov_value_free(v);
    }
    /* cut at the end of a line the document is valid, inside of a line
     * mostly not */
    testrun(complete > 15 && complete < size / 2);

    testrun(decodes(
        doc,
        "{\"title\":\"T\\xC3\\xA9\\x0A\",\"lit\":\"a\\\\b\","
        "\"ml\":\"x y\\\"\\\" z\",\"mll\":\"q''r\","
        "\"n\":[i1,i-2,i31,i7,i1,i10,d0.0015,dinf,dnan,T,F],"
        "\"d\":[\"1979-05-27T07:32:00Z\",\"1979-05-27 07:32:00\","
        "\"07:32:00.5\"],"
        "\"a\":{\"b\":{\"c d\":{\"x\":i1,\"y\":{\"z\":[{},{\"k\":\"v\"}]}}}},"
        "\"t\":{\"u\":{\"k\":[i1,i2]}},"
        "\"aot\":[{\"x\":i1,\"sub\":{\"y\":i2}},{\"in\":[{\"z\":i3}]}]}"));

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

int test_ov_value_toml_read_file(void) {

    ov_value_config cfg = ov_value_config_default();
    ov_value_error err;

    memset(&err, 0xff, sizeof(err));
    testrun(NULL == ov_value_toml_read_file(NULL, cfg, &err));
    testrun(OV_VALUE_ERR_INVALID_ARG == err.code && 0 != err.message[0]);
    memset(&err, 0xff, sizeof(err));
    testrun(NULL == ov_value_toml_read_file("", cfg, &err));
    testrun(OV_VALUE_ERR_INVALID_ARG == err.code);
    testrun(NULL == ov_value_toml_read_file(NULL, cfg, NULL));

    char path[] = "/tmp/ov_value_toml_decode_XXXXXX";
    int fd = mkstemp(path);
    testrun(fd >= 0);
    close(fd);

    /* an empty file is the empty document */
    ov_value *v = ov_value_toml_read_file(path, cfg, &err);
    testrun(ov_value_is_object(v) && 0 == ov_value_object_count(v));
    testrun(OV_VALUE_OK == err.code);
    v = ov_value_free(v);

    static const char good[] = "a = 1\n[t]\nb = [\"x\", 2.5]\n";
    testrun(write_file(path, good, sizeof(good) - 1));
    memset(&err, 0xff, sizeof(err));
    v = ov_value_toml_read_file(path, cfg, &err);
    char *s = sig(v);
    testrun(s && 0 == strcmp(s, "{\"a\":i1,\"t\":{\"b\":[\"x\",d2.5]}}"));
    testrun(OV_VALUE_OK == err.code);
    free(s);
    v = ov_value_free(v);
    v = ov_value_toml_read_file(path, cfg, NULL);
    testrun(v);
    v = ov_value_free(v);

    /* the limits of the config hold for files */
    cfg.limits.max_input_size = sizeof(good) - 2;
    testrun(NULL == ov_value_toml_read_file(path, cfg, &err));
    testrun(OV_VALUE_ERR_IO == err.code ||
            OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);
    cfg.limits.max_input_size = sizeof(good) - 1;
    v = ov_value_toml_read_file(path, cfg, &err);
    testrun(v);
    v = ov_value_free(v);
    cfg = ov_value_config_default();
    cfg.limits.max_depth = 1;
    testrun(NULL == ov_value_toml_read_file(path, cfg, &err));
    testrun(OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);
    cfg = ov_value_config_default();

    /* errors of the content come with their position */
    static const char bad[] = "a = 1\nb = \n";
    testrun(write_file(path, bad, sizeof(bad) - 1));
    testrun(NULL == ov_value_toml_read_file(path, cfg, &err));
    testrun(OV_VALUE_ERR_SYNTAX == err.code);
    testrun(2 == err.line && 5 == err.column);

    /* a zero byte in a file */
    static const char nul[] = "a = 1\n\0b = 2\n";
    testrun(write_file(path, nul, sizeof(nul) - 1));
    testrun(NULL == ov_value_toml_read_file(path, cfg, &err));
    testrun(OV_VALUE_ERR_SYNTAX == err.code && 6 == err.offset);

    testrun(0 == unlink(path));

    /* no file */
    memset(&err, 0xff, sizeof(err));
    testrun(NULL == ov_value_toml_read_file(path, cfg, &err));
    testrun(OV_VALUE_ERR_IO == err.code && 0 != err.message[0]);
    testrun(NULL == ov_value_toml_read_file(path, cfg, NULL));
    testrun(NULL == ov_value_toml_read_file("/tmp", cfg, &err));
    testrun(OV_VALUE_ERR_IO == err.code);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_datetime_grammar(void) {

    const char *valid[] = {
        "07:32:00",
        "00:00:00",
        "23:59:60",
        "07:32:00.5",
        "07:32:00.999999",
        "1979-05-27",
        "2000-02-29",
        "2024-02-29",
        "1900-02-28",
        "1979-12-31",
        "1979-05-27T07:32:00",
        "1979-05-27t07:32:00",
        "1979-05-27 07:32:00",
        "1979-05-27T07:32:00.123",
        "1979-05-27T07:32:00Z",
        "1979-05-27T07:32:00z",
        "1979-05-27T07:32:00.5Z",
        "1979-05-27T07:32:00+01:00",
        "1979-05-27T07:32:00-23:59",
        "1979-05-27T07:32:00.25-07:00",
    };

    const char *invalid[] = {
        /* time */
        "24:00:00",
        "23:60:00",
        "23:59:61",
        "07:32:00.",
        "07:32:00.x",
        "07:32:00.5x",
        "07:32:00Z",
        "07:32:0",
        "07:32",
        "7:32:00.0",
        "07-32-00",
        /* date */
        "1979-05-2",
        "197x-05-27",
        "1979-0x-27",
        "1979-05-2x",
        "1979/05/27",
        "1979-05/27",
        "1979-00-27",
        "1979-13-27",
        "1979-05-00",
        "1979-05-32",
        "1979-04-31",
        "1979-02-29",
        "1900-02-29",
        "2100-02-29",
        /* date and time */
        "1979-05-27T",
        "1979-05-27T07:32",
        "1979-05-27T07:32:0",
        "1979-05-27_07:32:00",
        "1979-05-27Tx7:32:00",
        "1979-05-27T07.32:00",
        "1979-05-27T07:32.00",
        "1979-05-27T07:3x:00",
        "1979-05-27T07:32:0x",
        "1979-05-27T24:00:00",
        "1979-05-27T07:60:00",
        "1979-05-27T07:32:61",
        "1979-05-27T07:32:00.",
        "1979-05-27T07:32:00.Z",
        /* offset */
        "1979-05-27T07:32:00ZZ",
        "1979-05-27T07:32:00X",
        "1979-05-27T07:32:00+0100",
        "1979-05-27T07:32:00+01:0",
        "1979-05-27T07:32:00+01:000",
        "1979-05-27T07:32:00*01:00",
        "1979-05-27T07:32:00+24:00",
        "1979-05-27T07:32:00+01:60",
        "1979-05-27T07:32:00+x1:00",
        "1979-05-27T07:32:00+01-00",
    };

    char toml[128] = {0};
    char expect[128] = {0};

    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {

        testrun(is_valid_rfc3339_datetime(valid[i], strlen(valid[i])));

        // ... a value of a document, kept as string
        snprintf(toml, sizeof(toml), "a = %s\n", valid[i]);
        snprintf(expect, sizeof(expect), "{\"a\":\"%s\"}", valid[i]);
        testrun(decodes(toml, expect));

        snprintf(toml, sizeof(toml), "a = [%s, %s] # x", valid[i], valid[i]);
        snprintf(expect, sizeof(expect), "{\"a\":[\"%s\",\"%s\"]}", valid[i],
                 valid[i]);
        testrun(decodes(toml, expect));
    }

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        testrun(!is_valid_rfc3339_datetime(invalid[i], strlen(invalid[i])));

        // ... and no other value either
        snprintf(toml, sizeof(toml), "a = %s\n", invalid[i]);
        testrun(fails(toml, OV_VALUE_ERR_SYNTAX));
    }

    // only the length given is looked at
    testrun(is_valid_rfc3339_datetime("1979-05-27x", 10));
    testrun(is_valid_rfc3339_datetime("07:32:00x", 8));
    testrun(!is_valid_rfc3339_datetime("1979-05-27", 9));
    testrun(!is_valid_rfc3339_datetime("07:32:00", 7));
    testrun(!is_valid_rfc3339_datetime("", 0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_wide_inline_table_is_sealed(void) {

    /* Each table of an inline table is closed, however many there are
     * (more than the 64 the parser keeps on its stack, and more than
     * twice of it). */

    const size_t counts[] = {1, 63, 64, 65, 70, 128, 129, 300};

    for (size_t c = 0; c < sizeof(counts) / sizeof(counts[0]); c++) {

        const size_t count = counts[c];

        ov_buffer *doc = ov_buffer_create(64 * count + 128);
        testrun(doc);

        char item[64] = {0};

        testrun(ov_buffer_push(doc, "a = {", 5));

        for (size_t i = 0; i < count; i++) {

            int len = snprintf(item, sizeof(item), "%st%zu = {u = {v = %zu}}",
                               i ? ", " : "", i, i);
            testrun(ov_buffer_push(doc, item, (size_t)len));
        }

        testrun(ov_buffer_push(doc, "}\n", 2));

        const size_t head = doc->length;

        // valid as it is
        ov_value *value = ov_value_toml_parse((const char *)doc->start, head,
                                              ov_value_config_default(), NULL);
        testrun(value);
        testrun(count == ov_value_object_count(ov_value_object_get(value, "a")));

        snprintf(item, sizeof(item), "/a/t%zu/u/v", count - 1);
        ov_value *last = ov_value_pointer_get(value, item);
        testrun(ov_value_is_int(last));
        testrun((int64_t)(count - 1) == ov_value_get_int(last));
        value = ov_value_free(value);

        // none of the tables is opened again
        const size_t checks[] = {0, count / 2, count - 1};

        for (size_t k = 0; k < sizeof(checks) / sizeof(checks[0]); k++) {

            const char *formats[] = {"[a.t%zu]\n", "[a.t%zu.x]\n",
                                     "[a.t%zu.u]\n", "[a.t%zu.u.x]\n",
                                     "a.t%zu.x = 1\n", "a.t%zu.u.x = 1\n"};

            for (size_t f = 0; f < sizeof(formats) / sizeof(formats[0]); f++) {

                doc->length = head;

                const char *mark = strstr(formats[f], "%zu");
                testrun(mark);

                int len = snprintf(item, sizeof(item), "%.*s%zu%s",
                                   (int)(mark - formats[f]), formats[f],
                                   checks[k], mark + 3);
                testrun(ov_buffer_push(doc, item, (size_t)len));

                ov_value_error err = {0};
                testrun(NULL == ov_value_toml_parse((const char *)doc->start,
                                                    doc->length,
                                                    ov_value_config_default(),
                                                    &err));
                testrun(OV_VALUE_ERR_DUPLICATE_KEY == err.code);
                testrun(2 == err.line);
            }
        }

        // ... but another table is fine
        doc->length = head;
        testrun(ov_buffer_push(doc, "[b.t0]\nx = 1\n", 13));
        value = ov_value_toml_parse((const char *)doc->start, doc->length,
                                    ov_value_config_default(), NULL);
        testrun(value);
        testrun(1 == ov_value_get_int(ov_value_pointer_get(value, "/b/t0/x")));
        value = ov_value_free(value);

        doc = ov_buffer_free(doc);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_table_header_grammar(void) {

    /* headers which do not end */
    testrun(fails("[a", OV_VALUE_ERR_SYNTAX) ||
            fails("[a", OV_VALUE_ERR_UNEXPECTED_EOF));
    testrun(fails("[a\n]", OV_VALUE_ERR_SYNTAX));
    testrun(fails("[a b]", OV_VALUE_ERR_SYNTAX));
    testrun(fails("[a = 1]", OV_VALUE_ERR_SYNTAX));
    testrun(fails("[[a]", OV_VALUE_ERR_SYNTAX));
    testrun(fails("[[a]\n]", OV_VALUE_ERR_SYNTAX));
    testrun(fails("[[a] ]", OV_VALUE_ERR_SYNTAX));
    testrun(fails("[[a]x]", OV_VALUE_ERR_SYNTAX));
    testrun(fails("[]", OV_VALUE_ERR_SYNTAX));
    testrun(fails("[[]]", OV_VALUE_ERR_SYNTAX));
    testrun(fails("[a.]", OV_VALUE_ERR_SYNTAX));
    testrun(fails("[.a]", OV_VALUE_ERR_SYNTAX));

    /* tables below the last table of an array of tables */
    testrun(decodes("[[a]]\nx = 1\n[a.b]\ny = 2\n[[a]]\nx = 3\n[a.b]\ny = 4\n",
                    "{\"a\":[{\"x\":i1,\"b\":{\"y\":i2}},"
                    "{\"x\":i3,\"b\":{\"y\":i4}}]}"));
    testrun(decodes("[[a]]\n[[a.b]]\nx = 1\n[[a.b]]\nx = 2\n[a.b.c]\ny = 3\n",
                    "{\"a\":[{\"b\":[{\"x\":i1},"
                    "{\"x\":i2,\"c\":{\"y\":i3}}]}]}"));

    /* what is no table is not opened as one */
    testrun(fails("a = 1\n[a]", OV_VALUE_ERR_DUPLICATE_KEY));
    testrun(fails("a = 1\n[a.b]", OV_VALUE_ERR_DUPLICATE_KEY));
    testrun(fails("a = \"x\"\n[[a]]", OV_VALUE_ERR_DUPLICATE_KEY));
    testrun(fails("a = [1]\n[a.b]", OV_VALUE_ERR_DUPLICATE_KEY));
    testrun(fails("a = [1]\n[[a]]", OV_VALUE_ERR_DUPLICATE_KEY));
    testrun(fails("a = []\n[[a]]", OV_VALUE_ERR_DUPLICATE_KEY));
    testrun(fails("a = [{b = 1}]\n[a.c]", OV_VALUE_ERR_DUPLICATE_KEY));
    testrun(fails("a = {}\n[a]", OV_VALUE_ERR_DUPLICATE_KEY));
    testrun(fails("a = {}\n[a.b]", OV_VALUE_ERR_DUPLICATE_KEY));
    testrun(fails("[a]\n[a]", OV_VALUE_ERR_DUPLICATE_KEY));
    testrun(fails("[a]\n[[a]]", OV_VALUE_ERR_DUPLICATE_KEY));
    testrun(fails("[[a]]\n[a]", OV_VALUE_ERR_DUPLICATE_KEY));
    testrun(fails("[a.b]\nc = 1\n[a]\nb = 2", OV_VALUE_ERR_DUPLICATE_KEY));

    /* depth of the tables of a header */
    ov_value_config cfg = ov_value_config_default();
    cfg.limits.max_depth = 3;

    testrun(limit_ok("[a.b.c]\nx = 1", cfg,
                     "{\"a\":{\"b\":{\"c\":{\"x\":i1}}}}"));
    testrun(limit_hit("[a.b.c.d]", cfg));
    testrun(limit_hit("[a.b.c.d.e.f]", cfg));
    testrun(limit_hit("[a]\n[a.b]\n[a.b.c]\n[a.b.c.d]", cfg));
    testrun(limit_ok("[[a]]\nx = 1", cfg, "{\"a\":[{\"x\":i1}]}"));
    testrun(limit_ok("[[a]]\n[a.b]\nx = 1", cfg,
                     "{\"a\":[{\"b\":{\"x\":i1}}]}"));
    testrun(limit_hit("[[a]]\n[a.b.c]", cfg));
    testrun(limit_hit("[[a]]\n[[a.b]]", cfg));
    testrun(limit_hit("[[a.b.c]]", cfg));
    testrun(limit_hit("[a.b]\n[[a.b.c]]", cfg));

    /* nodes created by a header count */
    cfg = ov_value_config_default();
    cfg.limits.max_nodes = 3;

    testrun(limit_ok("[a.b]", cfg, "{\"a\":{\"b\":{}}}"));
    testrun(limit_hit("[a.b.c]", cfg));
    testrun(limit_hit("[a]\n[b]\n[c]", cfg));
    testrun(limit_hit("[[a]]\n[[a]]", cfg));
    testrun(limit_hit("[[a.b]]", cfg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_value_toml_parse_arguments);
    testrun_test(test_ov_value_toml_decode);
    testrun_test(test_toml_whitespace_and_comments);
    testrun_test(test_toml_basic_strings);
    testrun_test(test_toml_multiline_basic_strings);
    testrun_test(test_toml_literal_strings);
    testrun_test(test_toml_integers);
    testrun_test(test_toml_floats);
    testrun_test(test_toml_booleans);
    testrun_test(test_toml_datetimes);
    testrun_test(test_toml_arrays);
    testrun_test(test_toml_inline_tables);
    testrun_test(test_toml_keys);
    testrun_test(test_toml_tables);
    testrun_test(test_toml_arrays_of_tables);
    testrun_test(test_toml_duplicate_keys);
    testrun_test(test_toml_limit_depth);
    testrun_test(test_toml_limit_nodes);
    testrun_test(test_toml_limit_string_length);
    testrun_test(test_toml_values_out_of_memory);
    testrun_test(test_toml_limit_input_size);
    testrun_test(test_toml_error_position);
    testrun_test(test_toml_utf8_nul_bom);
    testrun_test(test_toml_truncated_input);
    testrun_test(test_ov_value_toml_read_file);
    testrun_test(test_toml_datetime_grammar);
    testrun_test(test_toml_wide_inline_table_is_sealed);
    testrun_test(test_toml_table_header_grammar);
    return testrun_counter;
}

testrun_run(all_tests);
