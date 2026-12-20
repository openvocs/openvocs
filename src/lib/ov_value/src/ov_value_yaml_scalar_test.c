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
        @file           ov_value_yaml_scalar_test.c
        @author         Markus Töpfer

        @date           2026-12-10

        @ingroup        ov_value

        @brief          Unit tests of the YAML 1.2 scalar functions
                        (ov_value_yaml_scalar.c): the resolution of plain
                        scalars by the Core Schema and the readers of
                        double quoted, single quoted, block and plain
                        scalars, called directly on a parser state.

        ------------------------------------------------------------------------
*/
#include "ov_value_internal.h"

/* Values which cannot be allocated: the scalars become these */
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

#include "ov_value_yaml_scalar.c"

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

#define COUNT(table) (sizeof(table) / sizeof(table[0]))

typedef enum scalar_kind {
    DOUBLE_QUOTED,
    SINGLE_QUOTED,
    BLOCK,
    PLAIN,
    PLAIN_FLOW
} scalar_kind;

/* The state ov_value_yaml_parse starts with, at the first byte of text */
static YamlParser parser_for(const char *text, size_t size,
                             ov_value_error *err) {

    YamlParser p;
    memset(&p, 0, sizeof(p));
    if (err)
        memset(err, 0, sizeof(*err));
    p.buf = (const uint8_t *)text;
    p.len = size;
    p.line = 1;
    p.cfg = ov_value_normalize_config(ov_value_config_default());
    p.err = err;
    return p;
}

static char *read_scalar(YamlParser *p, scalar_kind kind, int indent,
                         size_t *len) {

    switch (kind) {
    case DOUBLE_QUOTED:
        return ov_value_yaml_i_parse_double_quoted(p, indent, len);
    case SINGLE_QUOTED:
        return ov_value_yaml_i_parse_single_quoted(p, indent, len);
    case BLOCK:
        return ov_value_yaml_i_parse_block_scalar(p, indent, len);
    case PLAIN:
        return ov_value_yaml_i_parse_plain_scalar(p, indent, false, len);
    case PLAIN_FLOW:
        return ov_value_yaml_i_parse_plain_scalar(p, indent, true, len);
    }
    return NULL;
}

/* The scalar at the start of in is out, and the parser stands at rest
 * (the end of in which was not read) without an error */
static bool reads(scalar_kind kind, int indent, const char *in, const char *out,
                  const char *rest) {

    ov_value_error err;
    size_t size = strlen(in);
    YamlParser p = parser_for(in, size, &err);
    size_t len = SIZE_MAX;
    char *s = read_scalar(&p, kind, indent, &len);

    bool ok = (NULL != s) && !p.failed && (OV_VALUE_OK == err.code) &&
              (len == strlen(out)) && (0 == memcmp(s, out, len)) &&
              (0 == s[len]) && (p.pos <= size) &&
              (0 == strcmp(in + p.pos, rest));
    if (!ok) {
        fprintf(stderr, "\tinput  <%s>\n\texpect <%s> rest <%s>\n", in, out,
                rest);
        if (s)
            fprintf(stderr, "\tgot    <%s> rest <%s>\n", s,
                    p.pos <= size ? in + p.pos : "?");
        else
            fprintf(stderr, "\tgot    error %d at %zu:%zu (%s)\n",
                    (int)err.code, err.line, err.column, err.message);
    }
    free(s);
    return ok;
}

/* No scalar at the start of in: error code at line:column (from 1) */
static bool refuses(scalar_kind kind, int indent, const char *in,
                    ov_value_error_code code, size_t line, size_t column) {

    ov_value_error err;
    size_t size = strlen(in);
    YamlParser p = parser_for(in, size, &err);
    size_t len = 0;
    char *s = read_scalar(&p, kind, indent, &len);

    bool ok = (NULL == s) && p.failed && (code == err.code) &&
              (line == err.line) && (column == err.column) &&
              (err.offset <= size) && (0 != err.message[0]);
    if (!ok)
        fprintf(stderr,
                "\tinput  <%s>\n\texpect error %d at %zu:%zu\n"
                "\tgot    %s%s%s error %d at %zu:%zu (%s)\n",
                in, (int)code, line, column, s ? "<" : "", s ? s : "",
                s ? ">" : "", (int)err.code, err.line, err.column, err.message);
    free(s);
    return ok;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      CORE SCHEMA
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_value_yaml_is_null(void) {

    testrun(ov_value_yaml_is_null("", 0));
    testrun(ov_value_yaml_is_null(NULL, 0));
    testrun(ov_value_yaml_is_null("~", 1));
    testrun(ov_value_yaml_is_null("null", 4));
    testrun(ov_value_yaml_is_null("Null", 4));
    testrun(ov_value_yaml_is_null("NULL", 4));

    /* the length counts, not a terminating zero */
    testrun(ov_value_yaml_is_null("nullx", 4));
    testrun(ov_value_yaml_is_null("x", 0));

    static const char *const no[] = {
        "nULL", "nuLL", "NUll", "nul",  "nulll",  "null ", " null", "~~",
        "~ ",   "nil",  "none", "None", "NIL",    "0",     "false", "n",
        "\"\"", "''",   " ",    "-",    "null\n", "Nul\0",
    };
    for (size_t i = 0; i < COUNT(no); i++)
        testrun(!ov_value_yaml_is_null(no[i], strlen(no[i])));

    testrun(!ov_value_yaml_is_null("null", 3));
    testrun(!ov_value_yaml_is_null("nul\0", 4));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_value_yaml_is_bool(void) {

    static const char *const yes[] = {"true", "True", "TRUE"};
    static const char *const no[] = {"false", "False", "FALSE"};

    for (size_t i = 0; i < COUNT(yes); i++) {
        bool val = false;
        testrun(ov_value_yaml_is_bool(yes[i], 4, &val));
        testrun(true == val);
        testrun(ov_value_yaml_is_bool(yes[i], 4, NULL));
    }
    for (size_t i = 0; i < COUNT(no); i++) {
        bool val = true;
        testrun(ov_value_yaml_is_bool(no[i], 5, &val));
        testrun(false == val);
        testrun(ov_value_yaml_is_bool(no[i], 5, NULL));
    }

    /* the booleans of YAML 1.1 are strings in YAML 1.2 */
    static const char *const other[] = {
        "yes",   "Yes",   "YES",   "no",    "No",    "NO",     "on",
        "On",    "ON",    "off",   "Off",   "OFF",   "y",      "Y",
        "n",     "N",     "t",     "f",     "tRue",  "TRue",   "truE",
        "fALSE", "falsE", "true ", " true", "truee", "tru",    "fals",
        "1",     "0",     "",      "~",     "null",  "true\n", "fal\0e",
    };
    for (size_t i = 0; i < COUNT(other); i++) {
        bool val = true;
        testrun(!ov_value_yaml_is_bool(other[i], strlen(other[i]), &val));
        testrun(true == val);
        val = false;
        testrun(!ov_value_yaml_is_bool(other[i], strlen(other[i]), &val));
        testrun(false == val);
    }

    /* the length counts */
    bool val = false;
    testrun(ov_value_yaml_is_bool("truex", 4, &val) && val);
    testrun(!ov_value_yaml_is_bool("true", 3, &val));
    testrun(!ov_value_yaml_is_bool("false", 4, &val));
    testrun(!ov_value_yaml_is_bool(NULL, 0, &val));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_value_yaml_parse_int(void) {

    static const struct {
        const char *in;
        int64_t out;
    } good[] = {
        /* [-+]? [0-9]+ */
        {"0", 0},
        {"-0", 0},
        {"+0", 0},
        {"7", 7},
        {"42", 42},
        {"+42", 42},
        {"-17", -17},
        {"1234567890", 1234567890},
        /* leading zeros are decimal digits, no octal number */
        {"007", 7},
        {"010", 10},
        {"-010", -10},
        {"00", 0},
        {"0000000000000000000000000000000000000000000000000000000000000001", 1},
        /* the range of 64 bit */
        {"9223372036854775807", INT64_MAX},
        {"+9223372036854775807", INT64_MAX},
        {"-9223372036854775807", -INT64_MAX},
        {"-9223372036854775808", INT64_MIN},
        {"0009223372036854775807", INT64_MAX},
        /* 0o [0-7]+ */
        {"0o0", 0},
        {"0o7", 7},
        {"0o17", 15},
        {"0o777", 511},
        {"0o0017", 15},
        {"0o777777777777777777777", INT64_MAX},
        /* 0x [0-9a-fA-F]+ */
        {"0x0", 0},
        {"0x1F", 31},
        {"0x1f", 31},
        {"0xff", 255},
        {"0xDeadBeef", 3735928559},
        {"0x0000ff", 255},
        {"0x7FFFFFFFFFFFFFFF", INT64_MAX},
        {"0x7fffffffffffffff", INT64_MAX},
    };
    for (size_t i = 0; i < COUNT(good); i++) {
        int64_t val = -4711;
        testrun(ov_value_yaml_parse_int(good[i].in, strlen(good[i].in), &val));
        testrun(good[i].out == val);
        /* the value is optional */
        testrun(ov_value_yaml_parse_int(good[i].in, strlen(good[i].in), NULL));
    }

    static const char *const bad[] = {
        "",
        "+",
        "-",
        "--1",
        "++1",
        "+-1",
        "1-",
        "1+1",
        " 1",
        "1 ",
        "1\n",
        "\t1",
        "abc",
        "12abc",
        "a12",
        "1a2",
        /* floats */
        "1.0",
        "1.",
        ".5",
        "1e3",
        /* the separators of other languages */
        "1_000",
        "1,000",
        "1'000",
        /* out of the range of 64 bit: never wrapped */
        "9223372036854775808",
        "-9223372036854775809",
        "18446744073709551615",
        "18446744073709551616",
        "99999999999999999999999999999999999999",
        "-99999999999999999999999999999999999999",
        "0x8000000000000000",
        "0xFFFFFFFFFFFFFFFF",
        "0x10000000000000000",
        "0o1000000000000000000000",
        "0o7777777777777777777777",
        /* prefixes are lower case, take no sign and need a digit */
        "0x",
        "0o",
        "0X1F",
        "0O17",
        "-0x1F",
        "+0x1F",
        "-0o17",
        "+0o17",
        "0xG",
        "0x1G",
        "0x 1",
        "0o8",
        "0o79",
        "0o1.0",
        "0x1.8",
        "x1F",
        "o17",
        /* YAML 1.2 has no binary and no sexagesimal integers */
        "0b101",
        "1:30",
        /* digits are ASCII */
        "\xd9\xa1\xd9\xa2",
        "\xef\xbc\x91",
    };
    for (size_t i = 0; i < COUNT(bad); i++) {
        int64_t val = -4711;
        testrun(!ov_value_yaml_parse_int(bad[i], strlen(bad[i]), &val));
        testrun(-4711 == val);
        testrun(!ov_value_yaml_parse_int(bad[i], strlen(bad[i]), NULL));
    }

    int64_t val = -4711;
    testrun(!ov_value_yaml_parse_int(NULL, 0, &val));
    testrun(!ov_value_yaml_parse_int(NULL, 3, &val));
    testrun(!ov_value_yaml_parse_int("123", 0, &val));
    testrun(-4711 == val);

    /* the length counts, not a terminating zero */
    testrun(ov_value_yaml_parse_int("123abc", 3, &val) && 123 == val);
    testrun(ov_value_yaml_parse_int("0x1Fzz", 4, &val) && 31 == val);
    testrun(ov_value_yaml_parse_int("0o17zz", 4, &val) && 15 == val);
    testrun(ov_value_yaml_parse_int("-5-", 2, &val) && -5 == val);
    testrun(!ov_value_yaml_parse_int("12\0"
                                     "3",
                                     4, &val));
    testrun(!ov_value_yaml_parse_int("0x1\0", 4, &val));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_value_yaml_parse_double(void) {

    static const struct {
        const char *in;
        double out;
    } good[] = {
        /* [-+]? ( \. [0-9]+ | [0-9]+ ( \. [0-9]* )? ) ( [eE] [-+]? [0-9]+ )? */
        {"1.0", 1.0},
        {"0.0", 0.0},
        {"-1.5", -1.5},
        {"+1.5", 1.5},
        {"3.25", 3.25},
        {"1.", 1.0},
        {"-1.", -1.0},
        {".5", 0.5},
        {"-.5", -0.5},
        {"+.5", 0.5},
        {"1e3", 1000.0},
        {"1E3", 1000.0},
        {"1e+3", 1000.0},
        {"1E+3", 1000.0},
        {"25e-2", 0.25},
        {"-25E-2", -0.25},
        {"1.5e3", 1500.0},
        {"1.e3", 1000.0},
        {".5e1", 5.0},
        {"1e03", 1000.0},
        {"007.5", 7.5},
        {"0.1", 0.1},
        /* the integers match the pattern too */
        {"0", 0.0},
        {"42", 42.0},
        {"-42", -42.0},
        {"9223372036854775808", 9223372036854775808.0},
        /* the range of a double */
        {"1.7976931348623157e308", 1.7976931348623157e308},
        {"-1.7976931348623157e308", -1.7976931348623157e308},
        {"2.2250738585072014e-308", 2.2250738585072014e-308},
        {"5e-324", 4.9406564584124654e-324},
        /* too small for a double: zero */
        {"1e-400", 0.0},
        {"0.0e999", 0.0},
    };
    for (size_t i = 0; i < COUNT(good); i++) {
        double val = -4711.0;
        testrun(
            ov_value_yaml_parse_double(good[i].in, strlen(good[i].in), &val));
        testrun(good[i].out == val);
        testrun(
            ov_value_yaml_parse_double(good[i].in, strlen(good[i].in), NULL));
    }

    double val = 1.0;
    testrun(ov_value_yaml_parse_double("-0.0", 4, &val));
    testrun(0.0 == val && signbit(val));
    testrun(ov_value_yaml_parse_double("-1e-400", 7, &val));
    testrun(0.0 == val && signbit(val));

    static const char *const bad[] = {
        "",
        ".",
        "+",
        "-",
        "+.",
        "-.",
        "e3",
        ".e3",
        "-e3",
        "1e",
        "1e+",
        "1e-",
        "1.5e",
        "1e1.5",
        "1e1e1",
        "1.2.3",
        "1..2",
        "--1.5",
        "+-1.5",
        "1.5-",
        " 1.5",
        "1.5 ",
        "1.5\n",
        "1,5",
        "1_0.5",
        "1.5f",
        "1.5d",
        "abc",
        /* what strtod reads and YAML does not */
        "0x1p3",
        "0x1.8",
        "inf",
        "+inf",
        "-inf",
        "Inf",
        "infinity",
        "Infinity",
        "nan",
        "NaN",
        "nan(1)",
        "1e5L",
        /* out of the range of a double: never infinity */
        "1e400",
        "-1e400",
        "1.8e308",
        "1e999999999",
    };
    for (size_t i = 0; i < COUNT(bad); i++) {
        val = -4711.0;
        testrun(!ov_value_yaml_parse_double(bad[i], strlen(bad[i]), &val));
        testrun(-4711.0 == val);
        testrun(!ov_value_yaml_parse_double(bad[i], strlen(bad[i]), NULL));
    }

    /* NOT CHECKED: the Core Schema floats ".inf", "-.inf", "+.inf", ".Inf",
     * ".INF", ".nan", ".NaN" and ".NAN" are not read as floats (false here,
     * strings in documents) */

    testrun(!ov_value_yaml_parse_double(NULL, 0, &val));
    testrun(!ov_value_yaml_parse_double(NULL, 3, &val));
    testrun(!ov_value_yaml_parse_double("1.5", 0, &val));

    /* the length counts, not a terminating zero */
    testrun(ov_value_yaml_parse_double("1.5abc", 3, &val) && 1.5 == val);
    testrun(ov_value_yaml_parse_double("1e3e3", 3, &val) && 1000.0 == val);
    testrun(!ov_value_yaml_parse_double("1.5\0"
                                        "5",
                                        5, &val));

    /* up to 128 characters */
    char digits[200] = {0};
    memset(digits, '1', sizeof(digits) - 1);
    testrun(ov_value_yaml_parse_double(digits, 128, &val));
    testrun(val > 1.11e127 && val < 1.12e127);
    testrun(!ov_value_yaml_parse_double(digits, 129, &val));

    /* an error of an earlier conversion does not stick */
    testrun(!ov_value_yaml_parse_double("1e400", 5, &val));
    testrun(ov_value_yaml_parse_double("1.5", 3, &val) && 1.5 == val);
    errno = ERANGE;
    testrun(ov_value_yaml_parse_double("2.5", 3, &val) && 2.5 == val);
    errno = 0;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool resolves(const char *s, bool quoted, YamlTag tag, const char *out) {

    ov_value_error err;
    YamlParser p = parser_for("", 0, &err);
    ov_value *v = ov_value_yaml_i_resolve_scalar(&p, s, strlen(s), quoted, tag);
    char *text = v ? sig(v) : NULL;
    bool ok = text && (0 == strcmp(text, out)) && !p.failed &&
              (1 == p.node_count) && (OV_VALUE_OK == err.code);
    if (!ok)
        fprintf(stderr, "\tscalar <%s> tag %d\n\texpect %s\n\tgot    %s (%s)\n",
                s, (int)tag, out, text ? text : "(null)", err.message);
    free(text);
    ov_value_free(v);
    return ok;
}

static bool resolve_fails(const char *s, bool quoted, YamlTag tag) {

    ov_value_error err;
    YamlParser p = parser_for("", 0, &err);
    ov_value *v = ov_value_yaml_i_resolve_scalar(&p, s, strlen(s), quoted, tag);
    bool ok = (NULL == v) && p.failed && (OV_VALUE_ERR_SYNTAX == err.code) &&
              (0 != err.message[0]);
    if (!ok)
        fprintf(stderr, "\tscalar <%s> tag %d: expected a syntax error\n", s,
                (int)tag);
    ov_value_free(v);
    return ok;
}

int test_ov_value_yaml_i_resolve_scalar(void) {

    static const struct {
        const char *in;
        const char *out;
    } plain[] = {
        /* null */
        {"", "~"},
        {"~", "~"},
        {"null", "~"},
        {"Null", "~"},
        {"NULL", "~"},
        /* bool */
        {"true", "T"},
        {"True", "T"},
        {"TRUE", "T"},
        {"false", "F"},
        {"False", "F"},
        {"FALSE", "F"},
        /* int */
        {"0", "i0"},
        {"-0", "i0"},
        {"42", "i42"},
        {"+42", "i42"},
        {"-17", "i-17"},
        {"007", "i7"},
        {"0o17", "i15"},
        {"0x1F", "i31"},
        {"9223372036854775807", "i9223372036854775807"},
        {"-9223372036854775808", "i-9223372036854775808"},
        {"0x7FFFFFFFFFFFFFFF", "i9223372036854775807"},
        /* float */
        {"1.0", "d1"},
        {"-1.5", "d-1.5"},
        {"1.", "d1"},
        {".5", "d0.5"},
        {"1e3", "d1000"},
        {"1E-3", "d0.001"},
        {"-0.0", "d-0"},
        {"1e-400", "d0"},
        /* everything else is a string */
        {"nULL", "\"nULL\""},
        {"nil", "\"nil\""},
        {"~~", "\"~~\""},
        {"tRue", "\"tRue\""},
        {"yes", "\"yes\""},
        {"no", "\"no\""},
        {"on", "\"on\""},
        {"off", "\"off\""},
        {"y", "\"y\""},
        {"n", "\"n\""},
        {"0X1F", "\"0X1F\""},
        {"0x", "\"0x\""},
        {"0xG", "\"0xG\""},
        {"-0x1F", "\"-0x1F\""},
        {"0o8", "\"0o8\""},
        {"0O17", "\"0O17\""},
        {"0b101", "\"0b101\""},
        {"1_000", "\"1_000\""},
        {"1,000", "\"1,000\""},
        {"1:30", "\"1:30\""},
        {"1.2.3", "\"1.2.3\""},
        {"1e", "\"1e\""},
        {"e3", "\"e3\""},
        {".", "\".\""},
        {"+", "\"+\""},
        {"-", "\"-\""},
        {"inf", "\"inf\""},
        {"nan", "\"nan\""},
        {"Infinity", "\"Infinity\""},
        {"12abc", "\"12abc\""},
        {"1 2", "\"1 2\""},
        {" 1", "\" 1\""},
        {"abc", "\"abc\""},
        {"2001-12-14", "\"2001-12-14\""},
        {"2001-12-14t21:59:43.10-05:00", "\"2001-12-14t21:59:43.10-05:00\""},
        {"0x8000000000000000", "\"0x8000000000000000\""},
        {"0o1000000000000000000000", "\"0o1000000000000000000000\""},
        {"\xc3\xa4", "\"\\xC3\\xA4\""},
    };
    for (size_t i = 0; i < COUNT(plain); i++) {
        testrun(resolves(plain[i].in, false, TAG_NONE, plain[i].out));

        /* quoted and !!str scalars are strings of their text, whatever
         * they look like */
        char text[128] = {0};
        char *t = text;
        *t++ = '"';
        for (const char *c = plain[i].in; *c; c++) {
            if ((uint8_t)*c >= 0x80)
                t += snprintf(t, 8, "\\x%02X", (uint8_t)*c);
            else
                *t++ = *c;
        }
        *t++ = '"';
        testrun(resolves(plain[i].in, true, TAG_NONE, text));
        testrun(resolves(plain[i].in, false, TAG_STR, text));
        testrun(resolves(plain[i].in, true, TAG_STR, text));
    }

    /* NOT CHECKED: decimal integers out of the range of 64 bit become
     * floats ("9223372036854775808" is 9.2233720368547758e+18), floats out
     * of the range of a double become strings ("1e400"), and the Core
     * Schema floats ".inf" and ".nan" are strings */

    /* explicit tags: the scalar must be of the form of its type, quoted or
     * not */
    for (int quoted = 0; quoted < 2; quoted++) {
        bool q = (1 == quoted);

        testrun(resolves("", q, TAG_NULL, "~"));
        testrun(resolves("~", q, TAG_NULL, "~"));
        testrun(resolves("null", q, TAG_NULL, "~"));
        testrun(resolves("NULL", q, TAG_NULL, "~"));
        testrun(resolve_fails("x", q, TAG_NULL));
        testrun(resolve_fails("0", q, TAG_NULL));
        testrun(resolve_fails("nil", q, TAG_NULL));
        testrun(resolve_fails(" ", q, TAG_NULL));

        testrun(resolves("true", q, TAG_BOOL, "T"));
        testrun(resolves("FALSE", q, TAG_BOOL, "F"));
        testrun(resolve_fails("yes", q, TAG_BOOL));
        testrun(resolve_fails("1", q, TAG_BOOL));
        testrun(resolve_fails("", q, TAG_BOOL));
        testrun(resolve_fails("tRUE", q, TAG_BOOL));

        testrun(resolves("42", q, TAG_INT, "i42"));
        testrun(resolves("-42", q, TAG_INT, "i-42"));
        testrun(resolves("0x1F", q, TAG_INT, "i31"));
        testrun(resolves("0o17", q, TAG_INT, "i15"));
        testrun(resolves("-9223372036854775808", q, TAG_INT,
                         "i-9223372036854775808"));
        testrun(resolve_fails("", q, TAG_INT));
        testrun(resolve_fails("4.5", q, TAG_INT));
        testrun(resolve_fails("1e3", q, TAG_INT));
        testrun(resolve_fails("abc", q, TAG_INT));
        testrun(resolve_fails("true", q, TAG_INT));
        testrun(resolve_fails("~", q, TAG_INT));
        testrun(resolve_fails("9223372036854775808", q, TAG_INT));
        testrun(resolve_fails("0x8000000000000000", q, TAG_INT));

        testrun(resolves("1.5", q, TAG_FLOAT, "d1.5"));
        testrun(resolves("1", q, TAG_FLOAT, "d1"));
        testrun(resolves("-3", q, TAG_FLOAT, "d-3"));
        testrun(resolves("1e3", q, TAG_FLOAT, "d1000"));
        testrun(resolves(".5", q, TAG_FLOAT, "d0.5"));
        testrun(resolve_fails("", q, TAG_FLOAT));
        testrun(resolve_fails("abc", q, TAG_FLOAT));
        testrun(resolve_fails("0x1F", q, TAG_FLOAT));
        testrun(resolve_fails("true", q, TAG_FLOAT));
        testrun(resolve_fails("1e400", q, TAG_FLOAT));
        testrun(resolve_fails("inf", q, TAG_FLOAT));

        /* a scalar is no collection */
        testrun(resolve_fails("", q, TAG_MAP));
        testrun(resolve_fails("a", q, TAG_MAP));
        testrun(resolve_fails("", q, TAG_SEQ));
        testrun(resolve_fails("a", q, TAG_SEQ));
    }

    /* the length counts, not a terminating zero; a zero byte is a byte */
    ov_value_error err;
    YamlParser p = parser_for("", 0, &err);
    ov_value *v = ov_value_yaml_i_resolve_scalar(&p, "123abc", 3, false, 0);
    testrun(ov_value_is_int(v) && 123 == ov_value_get_int(v));
    v = ov_value_free(v);
    v = ov_value_yaml_i_resolve_scalar(&p, "truex", 4, false, TAG_NONE);
    testrun(ov_value_is_true(v));
    v = ov_value_free(v);
    v = ov_value_yaml_i_resolve_scalar(&p, "ab\0cd", 5, false, TAG_NONE);
    testrun(ov_value_is_string(v) && 5 == ov_value_get_string_len(v));
    testrun(0 == memcmp("ab\0cd", ov_value_get_string(v), 6));
    v = ov_value_free(v);
    testrun(3 == p.node_count);
    testrun(!p.failed);

    /* every scalar is a node of the document */
    p = parser_for("", 0, &err);
    p.cfg.limits.max_nodes = 2;
    v = ov_value_yaml_i_resolve_scalar(&p, "a", 1, false, TAG_NONE);
    testrun(v && 1 == p.node_count);
    v = ov_value_free(v);
    v = ov_value_yaml_i_resolve_scalar(&p, "1", 1, true, TAG_STR);
    testrun(v && 2 == p.node_count);
    v = ov_value_free(v);
    testrun(NULL == ov_value_yaml_i_resolve_scalar(&p, "a", 1, false, 0));
    testrun(p.failed && OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);
    testrun(2 == p.node_count);
    testrun(1 == err.line && 1 == err.column);
    /* the first error is kept */
    err.code = OV_VALUE_OK;
    testrun(NULL == ov_value_yaml_i_resolve_scalar(&p, "a", 1, false, TAG_INT));
    testrun(OV_VALUE_OK == err.code);

    /* without a place for the error */
    p = parser_for("", 0, NULL);
    testrun(NULL == ov_value_yaml_i_resolve_scalar(&p, "x", 1, false, TAG_INT));
    testrun(p.failed);

    /* a value which cannot be allocated: NULL, and the error says so (it
     * had no code) */
    static const struct {
        const char *in;
        bool quoted;
        YamlTag tag;
    } oom[] = {
        {"abc", false, TAG_NONE}, {"abc", true, TAG_NONE},
        {"abc", false, TAG_STR},  {"42", false, TAG_NONE},
        {"42", false, TAG_INT},   {"1.5", false, TAG_NONE},
        {"1.5", false, TAG_FLOAT},
    };
    values_fail = true;
    for (size_t i = 0; i < COUNT(oom); i++) {
        err = (ov_value_error){0};
        p = parser_for("", 0, &err);
        testrun(NULL == ov_value_yaml_i_resolve_scalar(
                            &p, oom[i].in, strlen(oom[i].in), oom[i].quoted,
                            oom[i].tag));
        testrun(p.failed);
        testrun(OV_VALUE_ERR_MEMORY == err.code);
    }
    values_fail = false;

    /* the length of a scalar is bounded on any path: limit - 1, limit,
     * limit + 1 */
    for (size_t len = 3; len <= 5; len++) {
        for (int quoted = 0; quoted < 2; quoted++) {
            err = (ov_value_error){0};
            p = parser_for("", 0, &err);
            p.cfg.limits.max_string_length = 4;
            v = ov_value_yaml_i_resolve_scalar(&p, "abcde", len, 1 == quoted,
                                               TAG_NONE);
            if (len <= 4) {
                testrun(ov_value_is_string(v) &&
                        len == ov_value_get_string_len(v));
                testrun(!p.failed);
            } else {
                testrun(NULL == v);
                testrun(OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);
            }
            v = ov_value_free(v);
        }
    }

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      DOUBLE QUOTED
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_value_yaml_i_parse_double_quoted(void) {

    testrun(reads(DOUBLE_QUOTED, -1, "\"\"", "", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"abc\"", "abc", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"abc\" rest", "abc", " rest"));
    testrun(reads(DOUBLE_QUOTED, -1, "\"abc\": 1", "abc", ": 1"));
    testrun(reads(DOUBLE_QUOTED, -1, "\"a\"\"b\"", "a", "\"b\""));
    testrun(reads(DOUBLE_QUOTED, -1, "\" a  b \"", " a  b ", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"it's # no: comment, [x] {y}\"",
                  "it's # no: comment, [x] {y}", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"a\tb\"", "a\tb", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"\xc3\xa4\xe2\x82\xac\"",
                  "\xc3\xa4\xe2\x82\xac", ""));

    /* the escapes of YAML 1.2 */
    testrun(reads(DOUBLE_QUOTED, -1, "\"\\a\\b\\t\\n\\v\\f\\r\\e\"",
                  "\a\b\t\n\v\f\r\x1b", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"\\ \\\"\\/\\\\\"", " \"/\\", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"\\\t\"", "\t", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"\\N\\_\\L\\P\"",
                  "\xc2\x85\xc2\xa0\xe2\x80\xa8\xe2\x80\xa9", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"\\x41\\x7e\\xe9\\xFF\"",
                  "A~\xc3\xa9\xc3\xbf", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"\\u0041\\u00e9\\u20AC\\uFFFD\"",
                  "A\xc3\xa9\xe2\x82\xac\xef\xbf\xbd", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"\\U00000041\\U0001F600\\U0010FFFF\"",
                  "A\xf0\x9f\x98\x80\xf4\x8f\xbf\xbf", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"\\uD7FF\\uE000\"",
                  "\xed\x9f\xbf\xee\x80\x80", ""));
    /* a surrogate pair of JSON is one character */
    testrun(
        reads(DOUBLE_QUOTED, -1, "\"\\uD83D\\uDE00\"", "\xf0\x9f\x98\x80", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"\\uD800\\uDC00\\uDBFF\\uDFFF\"",
                  "\xf0\x90\x80\x80\xf4\x8f\xbf\xbf", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"a\\\\nb\"", "a\\nb", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"\\\"\"", "\"", ""));

    testrun(refuses(DOUBLE_QUOTED, -1, "\"\\q\"", OV_VALUE_ERR_INVALID_ESCAPE,
                    1, 4));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"\\'\"", OV_VALUE_ERR_INVALID_ESCAPE,
                    1, 4));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"\\1\"", OV_VALUE_ERR_INVALID_ESCAPE,
                    1, 4));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"ab\\T\"", OV_VALUE_ERR_INVALID_ESCAPE,
                    1, 6));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"\\x4\"", OV_VALUE_ERR_INVALID_ESCAPE,
                    1, 5));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"\\xZZ\"", OV_VALUE_ERR_INVALID_ESCAPE,
                    1, 4));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"\\u12\"", OV_VALUE_ERR_INVALID_ESCAPE,
                    1, 6));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"\\u12G4\"",
                    OV_VALUE_ERR_INVALID_ESCAPE, 1, 6));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"\\U0001F60\"",
                    OV_VALUE_ERR_INVALID_ESCAPE, 1, 11));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"\\x4", OV_VALUE_ERR_INVALID_ESCAPE, 1,
                    5));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"\\u00", OV_VALUE_ERR_INVALID_ESCAPE,
                    1, 6));
    /* no Unicode scalar values */
    testrun(refuses(DOUBLE_QUOTED, -1, "\"\\uDE00\"",
                    OV_VALUE_ERR_INVALID_ESCAPE, 1, 8));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"\\uD83D\"",
                    OV_VALUE_ERR_INVALID_ESCAPE, 1, 8));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"\\uD83Dx\"",
                    OV_VALUE_ERR_INVALID_ESCAPE, 1, 8));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"\\uD83D\\n\"",
                    OV_VALUE_ERR_INVALID_ESCAPE, 1, 8));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"\\uD83D\\u0041\"",
                    OV_VALUE_ERR_INVALID_ESCAPE, 1, 14));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"\\uD83D\\uD83D\"",
                    OV_VALUE_ERR_INVALID_ESCAPE, 1, 14));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"\\U0000D800\"",
                    OV_VALUE_ERR_INVALID_ESCAPE, 1, 12));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"\\U00110000\"",
                    OV_VALUE_ERR_INVALID_ESCAPE, 1, 12));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"\\UFFFFFFFF\"",
                    OV_VALUE_ERR_INVALID_ESCAPE, 1, 12));

    /* NOT CHECKED: the escape "\0" of YAML 1.2 and its other forms "\x00",
     * "\u0000" and "\U00000000" are refused with
     * OV_VALUE_ERR_INVALID_ESCAPE, a string of YAML cannot hold U+0000 */

    /* not closed */
    testrun(
        refuses(DOUBLE_QUOTED, -1, "\"", OV_VALUE_ERR_UNEXPECTED_EOF, 1, 2));
    testrun(
        refuses(DOUBLE_QUOTED, -1, "\"abc", OV_VALUE_ERR_UNEXPECTED_EOF, 1, 5));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"abc\\", OV_VALUE_ERR_UNEXPECTED_EOF,
                    1, 6));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"abc\\\"", OV_VALUE_ERR_UNEXPECTED_EOF,
                    1, 7));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"abc\n", OV_VALUE_ERR_UNEXPECTED_EOF,
                    2, 1));
    testrun(refuses(DOUBLE_QUOTED, -1, "\"a\n  b\n",
                    OV_VALUE_ERR_UNEXPECTED_EOF, 3, 1));

    /* line folding: a line break is a space, an empty line a line break,
     * blanks around a break are dropped */
    testrun(reads(DOUBLE_QUOTED, -1, "\"a\nb\"", "a b", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"a\r\nb\"", "a b", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"a\rb\"", "a b", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"a  \t\n \t  b\"", "a b", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"a\n\nb\"", "a\nb", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"a\n\n\n\nb\"", "a\n\n\nb", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"a\n  \n \t\nb\"", "a\n\nb", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"\na\n\"", " a ", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"a\n b\n  c\"x", "a b c", "x"));
    testrun(reads(DOUBLE_QUOTED, -1, "\"a b\n c d\"", "a b c d", ""));
    /* an escaped line break joins the lines, blanks before it are kept */
    testrun(reads(DOUBLE_QUOTED, -1, "\"a\\\nb\"", "ab", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"a \\\n   b\"", "a b", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"a\\\r\n\tb\"", "ab", ""));
    /* blanks written by escapes are content */
    testrun(reads(DOUBLE_QUOTED, -1, "\"a\\t\nb\"", "a\t b", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"a\\ \nb\"", "a  b", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"a\\t  \nb\"", "a\t b", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"a\n\\ b\"", "a  b", ""));
    /* the example 7.5 of the specification */
    testrun(reads(DOUBLE_QUOTED, -1,
                  "\"folded \nto a space,\t\n \nto a line feed, or \t\\\n"
                  " \\ \tnon-content\"",
                  "folded to a space,\nto a line feed, or \t \tnon-content",
                  ""));

    /* continuation lines are indented more than the node they belong to */
    testrun(reads(DOUBLE_QUOTED, 0, "\"a\n b\"", "a b", ""));
    testrun(reads(DOUBLE_QUOTED, 2, "\"a\n   b\"", "a b", ""));
    testrun(reads(DOUBLE_QUOTED, 2, "\"a\n\n   b\"", "a\nb", ""));
    testrun(reads(DOUBLE_QUOTED, 2, "\"a\n \n   b\"", "a\nb", ""));
    testrun(
        refuses(DOUBLE_QUOTED, 0, "\"a\nb\"", OV_VALUE_ERR_INDENTATION, 2, 1));
    testrun(refuses(DOUBLE_QUOTED, 2, "\"a\n  b\"", OV_VALUE_ERR_INDENTATION, 2,
                    1));
    testrun(refuses(DOUBLE_QUOTED, 2, "\"a\n\n b\"", OV_VALUE_ERR_INDENTATION,
                    3, 1));
    testrun(refuses(DOUBLE_QUOTED, 0, "\"a\\\nb\"", OV_VALUE_ERR_INDENTATION, 2,
                    1));
    /* a tab does not indent */
    testrun(refuses(DOUBLE_QUOTED, 0, "\"a\n\tb\"", OV_VALUE_ERR_INDENTATION, 2,
                    1));
    testrun(reads(DOUBLE_QUOTED, 0, "\"a\n \tb\"", "a b", ""));

    /* a document marker ends nothing inside of a scalar */
    testrun(
        refuses(DOUBLE_QUOTED, -1, "\"a\n---\nb\"", OV_VALUE_ERR_SYNTAX, 2, 1));
    testrun(
        refuses(DOUBLE_QUOTED, -1, "\"a\n...\nb\"", OV_VALUE_ERR_SYNTAX, 2, 1));
    testrun(
        refuses(DOUBLE_QUOTED, -1, "\"a\n--- b\"", OV_VALUE_ERR_SYNTAX, 2, 1));
    testrun(reads(DOUBLE_QUOTED, -1, "\"a\n ---\nb\"", "a --- b", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"a\n---b\"", "a ---b", ""));
    testrun(reads(DOUBLE_QUOTED, -1, "\"a --- b ... c\"", "a --- b ... c", ""));

    /* the limit of the length of a string */
    ov_value_error err;
    size_t len = 0;
    YamlParser p = parser_for("\"12345\"", 7, &err);
    p.cfg.limits.max_string_length = 5;
    char *s = ov_value_yaml_i_parse_double_quoted(&p, -1, &len);
    testrun(s && 5 == len && 0 == strcmp(s, "12345"));
    free(s);
    p = parser_for("\"123456\"", 8, &err);
    p.cfg.limits.max_string_length = 5;
    testrun(NULL == ov_value_yaml_i_parse_double_quoted(&p, -1, &len));
    testrun(p.failed && OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);
    testrun(1 == err.line && 7 == err.column && 6 == err.offset);
    /* bytes of the string count, not of its text */
    p = parser_for("\"\\x41\\u0042\\U00000043\\t\\n\"", 26, &err);
    p.cfg.limits.max_string_length = 5;
    s = ov_value_yaml_i_parse_double_quoted(&p, -1, &len);
    testrun(s && 5 == len && 0 == strcmp(s, "ABC\t\n"));
    free(s);
    p = parser_for("\"\\u20AC\\u20AC\"", 14, &err);
    p.cfg.limits.max_string_length = 5;
    testrun(NULL == ov_value_yaml_i_parse_double_quoted(&p, -1, &len));
    testrun(OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);

    /* line and column of the parser follow the scalar */
    p = parser_for("\"a\n  b\n c\" x", 12, &err);
    s = ov_value_yaml_i_parse_double_quoted(&p, -1, &len);
    testrun(s && 0 == strcmp(s, "a b c"));
    testrun(10 == p.pos && 3 == p.line && 3 == p.col);
    free(s);

    /* without a place for the error */
    p = parser_for("\"abc", 4, NULL);
    testrun(NULL == ov_value_yaml_i_parse_double_quoted(&p, -1, &len));
    testrun(p.failed);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      SINGLE QUOTED
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_value_yaml_i_parse_single_quoted(void) {

    testrun(reads(SINGLE_QUOTED, -1, "''", "", ""));
    testrun(reads(SINGLE_QUOTED, -1, "'abc'", "abc", ""));
    testrun(reads(SINGLE_QUOTED, -1, "'abc' rest", "abc", " rest"));
    testrun(reads(SINGLE_QUOTED, -1, "'abc': 1", "abc", ": 1"));
    testrun(reads(SINGLE_QUOTED, -1, "' a  b '", " a  b ", ""));
    testrun(reads(SINGLE_QUOTED, -1, "'\xc3\xa4'", "\xc3\xa4", ""));
    testrun(reads(SINGLE_QUOTED, -1, "'a\tb'", "a\tb", ""));

    /* no escapes but the quote itself */
    testrun(reads(SINGLE_QUOTED, -1, "'a\\nb'", "a\\nb", ""));
    testrun(reads(SINGLE_QUOTED, -1, "'\\'", "\\", ""));
    testrun(reads(SINGLE_QUOTED, -1, "'C:\\dir\\'x", "C:\\dir\\", "x"));
    testrun(reads(SINGLE_QUOTED, -1, "'say \"x\" # : , [ ] { }'",
                  "say \"x\" # : , [ ] { }", ""));
    testrun(reads(SINGLE_QUOTED, -1, "'it''s'", "it's", ""));
    testrun(reads(SINGLE_QUOTED, -1, "''''", "'", ""));
    testrun(reads(SINGLE_QUOTED, -1, "''''''", "''", ""));
    testrun(reads(SINGLE_QUOTED, -1, "'''a'''", "'a'", ""));
    testrun(reads(SINGLE_QUOTED, -1, "'a''''b'", "a''b", ""));
    testrun(reads(SINGLE_QUOTED, -1, "'a'b'", "a", "b'"));
    testrun(reads(SINGLE_QUOTED, -1, "'a' 'b'", "a", " 'b'"));

    /* not closed */
    testrun(refuses(SINGLE_QUOTED, -1, "'", OV_VALUE_ERR_UNEXPECTED_EOF, 1, 2));
    testrun(
        refuses(SINGLE_QUOTED, -1, "'abc", OV_VALUE_ERR_UNEXPECTED_EOF, 1, 5));
    testrun(refuses(SINGLE_QUOTED, -1, "'abc''", OV_VALUE_ERR_UNEXPECTED_EOF, 1,
                    7));
    testrun(
        refuses(SINGLE_QUOTED, -1, "'''", OV_VALUE_ERR_UNEXPECTED_EOF, 1, 4));
    testrun(refuses(SINGLE_QUOTED, -1, "'abc\n", OV_VALUE_ERR_UNEXPECTED_EOF, 2,
                    1));

    /* line folding as in double quoted scalars */
    testrun(reads(SINGLE_QUOTED, -1, "'a\nb'", "a b", ""));
    testrun(reads(SINGLE_QUOTED, -1, "'a\r\nb'", "a b", ""));
    testrun(reads(SINGLE_QUOTED, -1, "'a  \t\n \t  b'", "a b", ""));
    testrun(reads(SINGLE_QUOTED, -1, "'a\n\nb'", "a\nb", ""));
    testrun(reads(SINGLE_QUOTED, -1, "'a\n\n\n\nb'", "a\n\n\nb", ""));
    testrun(reads(SINGLE_QUOTED, -1, "'a\n  \n \t\nb'", "a\n\nb", ""));
    testrun(reads(SINGLE_QUOTED, -1, "'\na\n'", " a ", ""));
    testrun(reads(SINGLE_QUOTED, -1, "'a\\\nb'", "a\\ b", ""));
    /* the example 7.9 of the specification */
    testrun(reads(SINGLE_QUOTED, -1,
                  "' 1st non-empty\n\n 2nd non-empty \n\t3rd non-empty '",
                  " 1st non-empty\n2nd non-empty 3rd non-empty ", ""));

    /* indentation of the continuation lines */
    testrun(reads(SINGLE_QUOTED, 0, "'a\n b'", "a b", ""));
    testrun(reads(SINGLE_QUOTED, 2, "'a\n\n   b'", "a\nb", ""));
    testrun(
        refuses(SINGLE_QUOTED, 0, "'a\nb'", OV_VALUE_ERR_INDENTATION, 2, 1));
    testrun(
        refuses(SINGLE_QUOTED, 2, "'a\n  b'", OV_VALUE_ERR_INDENTATION, 2, 1));
    testrun(
        refuses(SINGLE_QUOTED, 0, "'a\n\tb'", OV_VALUE_ERR_INDENTATION, 2, 1));

    /* document markers */
    testrun(
        refuses(SINGLE_QUOTED, -1, "'a\n---\nb'", OV_VALUE_ERR_SYNTAX, 2, 1));
    testrun(
        refuses(SINGLE_QUOTED, -1, "'a\n...\nb'", OV_VALUE_ERR_SYNTAX, 2, 1));
    testrun(reads(SINGLE_QUOTED, -1, "'a\n ...\nb'", "a ... b", ""));

    /* the limit of the length of a string */
    ov_value_error err;
    size_t len = 0;
    YamlParser p = parser_for("'12''45'", 8, &err);
    p.cfg.limits.max_string_length = 5;
    char *s = ov_value_yaml_i_parse_single_quoted(&p, -1, &len);
    testrun(s && 5 == len && 0 == strcmp(s, "12'45"));
    testrun(8 == p.pos && 1 == p.line && 8 == p.col);
    free(s);
    p = parser_for("'123456'", 8, &err);
    p.cfg.limits.max_string_length = 5;
    testrun(NULL == ov_value_yaml_i_parse_single_quoted(&p, -1, &len));
    testrun(p.failed && OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);
    testrun(1 == err.line && 7 == err.column);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      BLOCK SCALARS
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_value_yaml_i_parse_block_scalar_literal(void) {

    /* parent indentation 0: a value of a mapping at column 0 */
    testrun(reads(BLOCK, 0, "|\n  a\n  b\n", "a\nb\n", ""));
    testrun(reads(BLOCK, 0, "|\n a\n", "a\n", ""));
    testrun(reads(BLOCK, 0, "|\n        a\n        b\n", "a\nb\n", ""));
    testrun(reads(BLOCK, 0, "|\r\n  a\r\n  b\r\n", "a\nb\n", ""));
    /* the content ends at the first line which is indented less */
    testrun(reads(BLOCK, 0, "|\n  a\n  b\nc: 1\n", "a\nb\n", "c: 1\n"));
    testrun(reads(BLOCK, 0, "|\n  a\n\n\nc: 1\n", "a\n", "c: 1\n"));
    testrun(reads(BLOCK, 0, "|\n  a\n# c\n", "a\n", "# c\n"));
    testrun(reads(BLOCK, 2, "|\n    a\n  b: 1\n", "a\n", "  b: 1\n"));
    testrun(reads(BLOCK, 2, "|\n    a\n b: 1\n", "a\n", " b: 1\n"));
    testrun(reads(BLOCK, 0, "|\n  a\n---\n", "a\n", "---\n"));
    testrun(reads(BLOCK, 0, "|\n  a\n...\n", "a\n", "...\n"));
    /* nothing is special inside */
    testrun(reads(BLOCK, 0, "|\n  # a\n  - b: c\n  \"d\" 'e' \\n\n  [f] {g}\n",
                  "# a\n- b: c\n\"d\" 'e' \\n\n[f] {g}\n", ""));
    testrun(reads(BLOCK, 0, "|\n  a  \n  b\t\n", "a  \nb\t\n", ""));
    testrun(reads(BLOCK, 0, "|\n  \xc3\xa4\n", "\xc3\xa4\n", ""));
    /* more indentation than the first line is content */
    testrun(
        reads(BLOCK, 0, "|\n  a\n    b\n   c\n  d\n", "a\n  b\n c\nd\n", ""));
    testrun(reads(BLOCK, 0, "|\n  a\n  \tb\n", "a\n\tb\n", ""));
    /* empty lines inside are kept, with what exceeds the indentation */
    testrun(reads(BLOCK, 0, "|\n  a\n\n  b\n", "a\n\nb\n", ""));
    testrun(reads(BLOCK, 0, "|\n  a\n\n\n\n  b\n", "a\n\n\n\nb\n", ""));
    testrun(reads(BLOCK, 0, "|\n  a\n \n  b\n", "a\n\nb\n", ""));
    testrun(reads(BLOCK, 0, "|\n  a\n   \n  b\n", "a\n \nb\n", ""));
    /* empty lines before the content are content */
    testrun(reads(BLOCK, 0, "|\n\n  a\n", "\na\n", ""));
    testrun(reads(BLOCK, 0, "|\n\n \n  \n  a\n", "\n\n\na\n", ""));
    /* a document at the top level: content may start at column 0 */
    testrun(reads(BLOCK, -1, "|\na\nb\n", "a\nb\n", ""));
    testrun(reads(BLOCK, -1, "|\n a\n b\n", "a\nb\n", ""));
    testrun(reads(BLOCK, -1, "|\na\n---\nb\n", "a\n", "---\nb\n"));
    testrun(reads(BLOCK, -1, "|\na\n...\n", "a\n", "...\n"));
    testrun(reads(BLOCK, -1, "|\na\n--- b\n", "a\n", "--- b\n"));
    testrun(reads(BLOCK, -1, "|\na\n---b\n ...\n", "a\n---b\n ...\n", ""));

    /* chomping: clip keeps one line break, strip none, keep all */
    testrun(reads(BLOCK, 0, "|\n  a", "a\n", ""));
    testrun(reads(BLOCK, 0, "|\n  a\n", "a\n", ""));
    testrun(reads(BLOCK, 0, "|\n  a\n\n\n", "a\n", ""));
    testrun(reads(BLOCK, 0, "|-\n  a", "a", ""));
    testrun(reads(BLOCK, 0, "|-\n  a\n", "a", ""));
    testrun(reads(BLOCK, 0, "|-\n  a\n\n\n", "a", ""));
    testrun(reads(BLOCK, 0, "|-\n  a\n\n  b\n\n", "a\n\nb", ""));
    testrun(reads(BLOCK, 0, "|+\n  a", "a\n", ""));
    testrun(reads(BLOCK, 0, "|+\n  a\n", "a\n", ""));
    testrun(reads(BLOCK, 0, "|+\n  a\n\n\n", "a\n\n\n", ""));
    testrun(reads(BLOCK, 0, "|+\n  a\n\n \n  \n", "a\n\n\n\n", ""));
    testrun(reads(BLOCK, 0, "|+\n  a\n\n\nb: 1\n", "a\n\n\n", "b: 1\n"));
    testrun(reads(BLOCK, 0, "|+\n\n  a\n\n", "\na\n\n", ""));

    /* without content */
    testrun(reads(BLOCK, 0, "|", "", ""));
    testrun(reads(BLOCK, 0, "|\n", "", ""));
    testrun(reads(BLOCK, 0, "|-\n", "", ""));
    testrun(reads(BLOCK, 0, "|+\n", "", ""));
    testrun(reads(BLOCK, 0, "|\n\n\n", "", ""));
    testrun(reads(BLOCK, 0, "|-\n\n\n", "", ""));
    testrun(reads(BLOCK, 0, "|+\n\n\n", "\n\n", ""));
    testrun(reads(BLOCK, 0, "|\nb: 1\n", "", "b: 1\n"));
    testrun(reads(BLOCK, 0, "|+\n\nb: 1\n", "\n", "b: 1\n"));
    testrun(reads(BLOCK, 2, "|\n  b: 1\n", "", "  b: 1\n"));

    /* indentation indicator: relative to the parent */
    testrun(reads(BLOCK, 0, "|2\n  a\n", "a\n", ""));
    testrun(reads(BLOCK, 0, "|2\n   a\n  b\n", " a\nb\n", ""));
    testrun(reads(BLOCK, 0, "|1\n  a\n b\n", " a\nb\n", ""));
    testrun(reads(BLOCK, 0, "|1\n    a\n", "   a\n", ""));
    testrun(reads(BLOCK, 2, "|2\n     a\n    b\n", " a\nb\n", ""));
    testrun(reads(BLOCK, -1, "|1\n a\nb\n", " a\nb\n", ""));
    testrun(reads(BLOCK, 0, "|9\n          a\n", " a\n", ""));
    testrun(reads(BLOCK, 0, "|2\n\n   a\n", "\n a\n", ""));
    testrun(reads(BLOCK, 0, "|2\n a\n", "", " a\n"));
    /* both indicators in any order */
    testrun(reads(BLOCK, 0, "|2-\n   a\n\n", " a", ""));
    testrun(reads(BLOCK, 0, "|-2\n   a\n\n", " a", ""));
    testrun(reads(BLOCK, 0, "|2+\n   a\n\n", " a\n\n", ""));
    testrun(reads(BLOCK, 0, "|+2\n   a\n\n", " a\n\n", ""));

    /* the header */
    testrun(reads(BLOCK, 0, "|  \n  a\n", "a\n", ""));
    testrun(reads(BLOCK, 0, "| \t\n  a\n", "a\n", ""));
    testrun(reads(BLOCK, 0, "| # comment\n  a\n", "a\n", ""));
    testrun(reads(BLOCK, 0, "|-\t# comment\n  a\n", "a", ""));
    testrun(reads(BLOCK, 0, "|2 #\n  a\n", "a\n", ""));
    testrun(refuses(BLOCK, 0, "|# comment\n  a\n", OV_VALUE_ERR_SYNTAX, 1, 2));
    testrun(refuses(BLOCK, 0, "|-# comment\n  a\n", OV_VALUE_ERR_SYNTAX, 1, 3));
    testrun(refuses(BLOCK, 0, "| a\n  b\n", OV_VALUE_ERR_SYNTAX, 1, 3));
    testrun(refuses(BLOCK, 0, "|a\n", OV_VALUE_ERR_SYNTAX, 1, 2));
    testrun(refuses(BLOCK, 0, "|0\n  a\n", OV_VALUE_ERR_SYNTAX, 1, 2));
    testrun(refuses(BLOCK, 0, "|10\n  a\n", OV_VALUE_ERR_SYNTAX, 1, 3));
    testrun(refuses(BLOCK, 0, "|22\n  a\n", OV_VALUE_ERR_SYNTAX, 1, 3));
    testrun(refuses(BLOCK, 0, "|--\n  a\n", OV_VALUE_ERR_SYNTAX, 1, 3));
    testrun(refuses(BLOCK, 0, "|++\n  a\n", OV_VALUE_ERR_SYNTAX, 1, 3));
    testrun(refuses(BLOCK, 0, "|-+\n  a\n", OV_VALUE_ERR_SYNTAX, 1, 3));
    testrun(refuses(BLOCK, 0, "|2-2\n  a\n", OV_VALUE_ERR_SYNTAX, 1, 4));
    testrun(refuses(BLOCK, 0, "||\n  a\n", OV_VALUE_ERR_SYNTAX, 1, 2));
    testrun(refuses(BLOCK, 0, "|>\n  a\n", OV_VALUE_ERR_SYNTAX, 1, 2));

    /* indentation errors */
    testrun(refuses(BLOCK, 0, "|\n\ta\n", OV_VALUE_ERR_INDENTATION, 2, 1));
    testrun(refuses(BLOCK, 2, "|\n  \ta\n", OV_VALUE_ERR_INDENTATION, 2, 1));
    /* a leading empty line with more spaces than the content has */
    testrun(refuses(BLOCK, 0, "|\n   \n  a\n", OV_VALUE_ERR_INDENTATION, 3, 1));
    testrun(
        refuses(BLOCK, 0, "|\n    \n\n a\n", OV_VALUE_ERR_INDENTATION, 4, 1));
    testrun(reads(BLOCK, 0, "|\n  \n  a\n", "\na\n", ""));

    /* the limit of the length of a string */
    ov_value_error err;
    size_t len = 0;
    YamlParser p = parser_for("|-\n 12\n 45\n", 11, &err);
    p.cfg.limits.max_string_length = 5;
    char *s = ov_value_yaml_i_parse_block_scalar(&p, 0, &len);
    testrun(s && 5 == len && 0 == strcmp(s, "12\n45"));
    testrun(11 == p.pos && 4 == p.line && 0 == p.col);
    free(s);
    /* the line break of the end counts */
    p = parser_for("|\n 12\n 45\n", 10, &err);
    p.cfg.limits.max_string_length = 5;
    testrun(NULL == ov_value_yaml_i_parse_block_scalar(&p, 0, &len));
    testrun(p.failed && OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);
    p = parser_for("|+\n 1\n\n\n\n\n\n", 11, &err);
    p.cfg.limits.max_string_length = 5;
    testrun(NULL == ov_value_yaml_i_parse_block_scalar(&p, 0, &len));
    testrun(OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_value_yaml_i_parse_block_scalar_folded(void) {

    /* lines of the same indentation are joined by a space */
    testrun(reads(BLOCK, 0, ">\n  a\n  b\n", "a b\n", ""));
    testrun(reads(BLOCK, 0, ">\n  a\n  b\n  c d\n  e\n", "a b c d e\n", ""));
    testrun(reads(BLOCK, 0, ">\r\n  a\r\n  b\r\n", "a b\n", ""));
    testrun(reads(BLOCK, 0, ">\n  a\n", "a\n", ""));
    testrun(reads(BLOCK, 0, ">\n  a", "a\n", ""));
    /* blanks at the end of a line are kept */
    testrun(reads(BLOCK, 0, ">\n  a \n  b\t\n", "a  b\t\n", ""));
    /* an empty line is a line break */
    testrun(reads(BLOCK, 0, ">\n  a\n\n  b\n", "a\nb\n", ""));
    testrun(reads(BLOCK, 0, ">\n  a\n\n\n  b\n", "a\n\nb\n", ""));
    testrun(reads(BLOCK, 0, ">\n  a\n  b\n\n  c\n  d\n", "a b\nc d\n", ""));
    testrun(reads(BLOCK, 0, ">\n  a\n \n  b\n", "a\nb\n", ""));
    testrun(reads(BLOCK, 0, ">\n\n  a\n", "\na\n", ""));
    testrun(reads(BLOCK, 0, ">\n\n\n  a\n  b\n", "\n\na b\n", ""));
    /* more indented lines are not folded, nor the breaks around them */
    testrun(reads(BLOCK, 0, ">\n  a\n    b\n  c\n", "a\n  b\nc\n", ""));
    testrun(
        reads(BLOCK, 0, ">\n  a\n    b\n    c\n  d\n", "a\n  b\n  c\nd\n", ""));
    testrun(reads(BLOCK, 0, ">\n  a\n\n    b\n\n  c\n", "a\n\n  b\n\nc\n", ""));
    testrun(reads(BLOCK, 0, ">\n  a\n  \tb\n  c\n", "a\n\tb\nc\n", ""));
    testrun(reads(BLOCK, 0, ">\n  * a\n    b\n  * c\n", "* a\n  b\n* c\n", ""));
    /* the example 8.10 of the specification (without its comments) */
    testrun(reads(BLOCK, -1,
                  ">\n\n folded\n line\n\n next\n line\n   * bullet\n\n"
                  "   * list\n   * lines\n\n last\n line\n\n",
                  "\nfolded line\nnext line\n  * bullet\n\n  * list\n"
                  "  * lines\n\nlast line\n",
                  ""));

    /* chomping */
    testrun(reads(BLOCK, 0, ">-\n  a\n  b\n\n\n", "a b", ""));
    testrun(reads(BLOCK, 0, ">+\n  a\n  b\n\n\n", "a b\n\n\n", ""));
    testrun(reads(BLOCK, 0, ">\n  a\n  b\n\n\n", "a b\n", ""));
    testrun(reads(BLOCK, 0, ">-\n  a\n\n  b\n", "a\nb", ""));
    testrun(reads(BLOCK, 0, ">\n", "", ""));
    testrun(reads(BLOCK, 0, ">-\n\n", "", ""));
    testrun(reads(BLOCK, 0, ">+\n\n", "\n", ""));

    /* indentation indicator */
    testrun(reads(BLOCK, 0, ">2\n   a\n   b\n  c\n", " a\n b\nc\n", ""));
    testrun(reads(BLOCK, 0, ">1-\n  a\n", " a", ""));

    /* the end of the content */
    testrun(reads(BLOCK, 0, ">\n  a\n  b\nc: 1\n", "a b\n", "c: 1\n"));
    testrun(reads(BLOCK, 2, ">\n    a\n  - b\n", "a\n", "  - b\n"));
    testrun(reads(BLOCK, -1, ">\na\nb\n---\n", "a b\n", "---\n"));

    /* the header */
    testrun(reads(BLOCK, 0, "> # comment\n  a\n", "a\n", ""));
    testrun(refuses(BLOCK, 0, ">a\n", OV_VALUE_ERR_SYNTAX, 1, 2));
    testrun(refuses(BLOCK, 0, "> a\n", OV_VALUE_ERR_SYNTAX, 1, 3));
    testrun(refuses(BLOCK, 0, ">0\n a\n", OV_VALUE_ERR_SYNTAX, 1, 2));
    testrun(refuses(BLOCK, 0, ">#\n a\n", OV_VALUE_ERR_SYNTAX, 1, 2));
    testrun(refuses(BLOCK, 0, ">\n\ta\n", OV_VALUE_ERR_INDENTATION, 2, 1));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      PLAIN SCALARS
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_value_yaml_i_parse_plain_scalar_block(void) {

    testrun(reads(PLAIN, -1, "abc", "abc", ""));
    testrun(reads(PLAIN, -1, "a b  c", "a b  c", ""));
    testrun(reads(PLAIN, -1, "abc   ", "abc", ""));
    testrun(reads(PLAIN, -1, "abc \t ", "abc", ""));
    testrun(reads(PLAIN, -1, "a\tb", "a\tb", ""));
    testrun(
        reads(PLAIN, -1, "\xc3\xa4 \xe2\x82\xac", "\xc3\xa4 \xe2\x82\xac", ""));
    testrun(reads(PLAIN, -1, "", "", ""));

    /* ": " and " #" end a plain scalar, ':' and '#' alone do not */
    testrun(reads(PLAIN, -1, "a: b", "a", ": b"));
    testrun(reads(PLAIN, -1, "a:", "a", ":"));
    testrun(reads(PLAIN, -1, "a:\n", "a", ":\n"));
    testrun(reads(PLAIN, -1, "a:\tb", "a", ":\tb"));
    testrun(reads(PLAIN, -1, "a b : c", "a b", ": c"));
    testrun(reads(PLAIN, -1, "a:b", "a:b", ""));
    testrun(reads(PLAIN, -1, "a::b", "a::b", ""));
    testrun(reads(PLAIN, -1, "a:b: c", "a:b", ": c"));
    testrun(reads(PLAIN, -1, "http://x.y:80/z", "http://x.y:80/z", ""));
    testrun(reads(PLAIN, -1, "12:30:45", "12:30:45", ""));
    testrun(reads(PLAIN, -1, "a # c", "a", "# c"));
    testrun(reads(PLAIN, -1, "a\t# c", "a", "# c"));
    testrun(reads(PLAIN, -1, "a  #", "a", "#"));
    testrun(reads(PLAIN, -1, "a#b", "a#b", ""));
    testrun(reads(PLAIN, -1, "a# b", "a# b", ""));
    testrun(reads(PLAIN, -1, "a #b: c", "a", "#b: c"));
    testrun(reads(PLAIN, -1, "x.y/z#frag", "x.y/z#frag", ""));

    /* flow indicators are text in block context */
    testrun(reads(PLAIN, -1, "a, b", "a, b", ""));
    testrun(reads(PLAIN, -1, "a [b] {c}", "a [b] {c}", ""));
    testrun(reads(PLAIN, -1, "a]", "a]", ""));
    /* other indicators are text after the first character */
    testrun(reads(PLAIN, -1, "a-b", "a-b", ""));
    testrun(reads(PLAIN, -1, "a - b", "a - b", ""));
    testrun(reads(PLAIN, -1, "a ? b", "a ? b", ""));
    testrun(
        reads(PLAIN, -1, "a & b * c ! d | e > f", "a & b * c ! d | e > f", ""));
    testrun(
        reads(PLAIN, -1, "a 'b' \"c\" %d @e `f", "a 'b' \"c\" %d @e `f", ""));
    testrun(reads(PLAIN, -1, "a \\n b", "a \\n b", ""));

    /* '-', '?' and ':' start a plain scalar before a character which is
     * no blank */
    testrun(reads(PLAIN, -1, "-a", "-a", ""));
    testrun(reads(PLAIN, -1, "-1", "-1", ""));
    testrun(reads(PLAIN, -1, "--", "--", ""));
    testrun(reads(PLAIN, -1, "-.5", "-.5", ""));
    testrun(reads(PLAIN, -1, "?a", "?a", ""));
    testrun(reads(PLAIN, -1, ":a", ":a", ""));
    testrun(reads(PLAIN, -1, "::a", "::a", ""));
    testrun(reads(PLAIN, -1, "::", ":", ":"));
    testrun(reads(PLAIN, -1, "-[", "-[", ""));
    testrun(refuses(PLAIN, -1, "-", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN, -1, "- a", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN, -1, "-\ta", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN, -1, "-\n", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN, -1, "?", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN, -1, "? a", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN, -1, "?\na", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN, -1, ":", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN, -1, ": a", OV_VALUE_ERR_SYNTAX, 1, 1));
    /* indicators which never start a plain scalar */
    testrun(refuses(PLAIN, -1, "%a", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN, -1, "@a", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN, -1, "`a", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN, -1, "!a", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN, -1, "!!str a", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN, -1, "&a b", OV_VALUE_ERR_SYNTAX, 1, 1));

    /* NOT CHECKED: ',', '[', ']', '{' and '}' cannot start a plain scalar
     * (YAML 1.2, ns-plain-first), they are read as text here: "]a" in block
     * context is the string "]a" */

    /* multi-line: continuation lines are folded like in quoted scalars */
    testrun(reads(PLAIN, -1, "a\nb", "a b", ""));
    testrun(reads(PLAIN, -1, "a\r\nb", "a b", ""));
    testrun(reads(PLAIN, -1, "a  \n   b  \n c", "a b c", ""));
    testrun(reads(PLAIN, -1, "a\n\nb", "a\nb", ""));
    testrun(reads(PLAIN, -1, "a\n\n\n\nb", "a\n\n\nb", ""));
    testrun(reads(PLAIN, -1, "a\n \t\n  \nb", "a\n\nb", ""));
    testrun(reads(PLAIN, -1, "a\n\tb", "a b", ""));
    /* "- " of a continuation line is text */
    testrun(reads(PLAIN, 0, "a\n - b\n", "a - b", "\n"));
    testrun(reads(PLAIN, 0, "a\n  b\n   c\n", "a b c", "\n"));
    /* the scalar ends before the line break which does not continue it */
    testrun(reads(PLAIN, -1, "a\n", "a", "\n"));
    testrun(reads(PLAIN, -1, "a  \n\n\n", "a", "\n\n\n"));
    testrun(reads(PLAIN, -1, "a\n   ", "a", "\n   "));
    testrun(reads(PLAIN, 0, "a\nb", "a", "\nb"));
    testrun(reads(PLAIN, 0, "a\n\n\nb", "a", "\n\n\nb"));
    testrun(reads(PLAIN, 2, "a\n  b", "a", "\n  b"));
    testrun(reads(PLAIN, 2, "a\n   b\n  c", "a b", "\n  c"));
    testrun(reads(PLAIN, 0, "a\n\tb", "a", "\n\tb"));
    testrun(reads(PLAIN, -1, "a\n# c\nb", "a", "\n# c\nb"));
    testrun(reads(PLAIN, -1, "a\n  # c\n", "a", "\n  # c\n"));
    testrun(reads(PLAIN, -1, "a\n---\nb", "a", "\n---\nb"));
    testrun(reads(PLAIN, -1, "a\n...\n", "a", "\n...\n"));
    testrun(reads(PLAIN, -1, "a\n--- b", "a", "\n--- b"));
    testrun(reads(PLAIN, -1, "a\n---b", "a ---b", ""));
    testrun(reads(PLAIN, -1, "a\n ---", "a ---", ""));
    /* ": " and " #" on a continuation line */
    testrun(reads(PLAIN, -1, "a\nb: c", "a b", ": c"));
    testrun(reads(PLAIN, -1, "a\nb # c\nd", "a b", "# c\nd"));

    /* the limit of the length of a string */
    ov_value_error err;
    size_t len = 0;
    YamlParser p = parser_for("12345", 5, &err);
    p.cfg.limits.max_string_length = 5;
    char *s = ov_value_yaml_i_parse_plain_scalar(&p, -1, false, &len);
    testrun(s && 5 == len && 0 == strcmp(s, "12345"));
    free(s);
    p = parser_for("123456", 6, &err);
    p.cfg.limits.max_string_length = 5;
    testrun(NULL == ov_value_yaml_i_parse_plain_scalar(&p, -1, false, &len));
    testrun(p.failed && OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);
    testrun(1 == err.line && 6 == err.column && 5 == err.offset);
    p = parser_for("12\n 34", 6, &err);
    p.cfg.limits.max_string_length = 5;
    s = ov_value_yaml_i_parse_plain_scalar(&p, -1, false, &len);
    testrun(s && 5 == len && 0 == strcmp(s, "12 34"));
    testrun(6 == p.pos && 2 == p.line && 3 == p.col);
    free(s);

    /* a line break which does not continue the scalar is not consumed */
    p = parser_for("ab\n\n\ncd", 7, &err);
    s = ov_value_yaml_i_parse_plain_scalar(&p, 0, false, &len);
    testrun(s && 2 == len && 0 == strcmp(s, "ab"));
    testrun(2 == p.pos && 1 == p.line && 2 == p.col);
    free(s);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_value_yaml_i_parse_plain_scalar_flow(void) {

    testrun(reads(PLAIN_FLOW, -1, "abc", "abc", ""));
    testrun(reads(PLAIN_FLOW, -1, "a b  c  ", "a b  c", ""));

    /* flow indicators end a plain scalar */
    testrun(reads(PLAIN_FLOW, -1, "a, b", "a", ", b"));
    testrun(reads(PLAIN_FLOW, -1, "a b ,c", "a b", ",c"));
    testrun(reads(PLAIN_FLOW, -1, "a]", "a", "]"));
    testrun(reads(PLAIN_FLOW, -1, "a }", "a", "}"));
    testrun(reads(PLAIN_FLOW, -1, "a[b", "a", "[b"));
    testrun(reads(PLAIN_FLOW, -1, "a{b", "a", "{b"));
    testrun(reads(PLAIN_FLOW, -1, ",a", "", ",a"));
    testrun(reads(PLAIN_FLOW, -1, "]", "", "]"));

    /* ':' ends it before a blank and before a flow indicator */
    testrun(reads(PLAIN_FLOW, -1, "a: b", "a", ": b"));
    testrun(reads(PLAIN_FLOW, -1, "a:b", "a:b", ""));
    testrun(reads(PLAIN_FLOW, -1, "a:,b", "a", ":,b"));
    testrun(reads(PLAIN_FLOW, -1, "a:]", "a", ":]"));
    testrun(reads(PLAIN_FLOW, -1, "a:}", "a", ":}"));
    testrun(reads(PLAIN_FLOW, -1, "a:[b]", "a", ":[b]"));
    testrun(reads(PLAIN_FLOW, -1, "a:{b}", "a", ":{b}"));
    testrun(reads(PLAIN_FLOW, -1, "a:", "a", ":"));
    testrun(reads(PLAIN_FLOW, -1, "http://x.y/z, b", "http://x.y/z", ", b"));
    testrun(reads(PLAIN_FLOW, -1, "a #c\n, b", "a", "#c\n, b"));
    testrun(reads(PLAIN_FLOW, -1, "a#c, b", "a#c", ", b"));

    /* the first character */
    testrun(reads(PLAIN_FLOW, -1, "-a", "-a", ""));
    testrun(reads(PLAIN_FLOW, -1, "-1]", "-1", "]"));
    testrun(reads(PLAIN_FLOW, -1, "?a", "?a", ""));
    testrun(reads(PLAIN_FLOW, -1, ":a", ":a", ""));
    testrun(refuses(PLAIN_FLOW, -1, "-", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN_FLOW, -1, "- a", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN_FLOW, -1, "-]", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN_FLOW, -1, "-,", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN_FLOW, -1, "?,", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN_FLOW, -1, "? a", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN_FLOW, -1, ":}", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN_FLOW, -1, "%a", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN_FLOW, -1, "@a", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN_FLOW, -1, "`a", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN_FLOW, -1, "!!str a", OV_VALUE_ERR_SYNTAX, 1, 1));
    testrun(refuses(PLAIN_FLOW, -1, "&a b", OV_VALUE_ERR_SYNTAX, 1, 1));

    /* multi-line */
    testrun(reads(PLAIN_FLOW, -1, "a\nb, c", "a b", ", c"));
    testrun(reads(PLAIN_FLOW, -1, "a\n\n b]", "a\nb", "]"));
    testrun(reads(PLAIN_FLOW, 0, "a\n b ]", "a b", "]"));
    /* a line which starts with a flow indicator continues nothing */
    testrun(reads(PLAIN_FLOW, -1, "a\n]", "a", "\n]"));
    testrun(reads(PLAIN_FLOW, -1, "a\n  , b", "a", "\n  , b"));
    testrun(reads(PLAIN_FLOW, 0, "a\n ]", "a", "\n ]"));
    testrun(reads(PLAIN_FLOW, -1, "a\n# c\n]", "a", "\n# c\n]"));
    testrun(reads(PLAIN_FLOW, -1, "a\n", "a", "\n"));
    /* inside of a flow collection the indentation must hold and no
     * document ends */
    testrun(refuses(PLAIN_FLOW, 0, "a\nb]", OV_VALUE_ERR_INDENTATION, 2, 1));
    testrun(refuses(PLAIN_FLOW, 2, "a\n  b]", OV_VALUE_ERR_INDENTATION, 2, 1));
    testrun(refuses(PLAIN_FLOW, 0, "a\n]", OV_VALUE_ERR_INDENTATION, 2, 1));
    testrun(refuses(PLAIN_FLOW, -1, "a\n---\n]", OV_VALUE_ERR_SYNTAX, 2, 1));
    testrun(refuses(PLAIN_FLOW, -1, "a\n...\n]", OV_VALUE_ERR_SYNTAX, 2, 1));
    testrun(reads(PLAIN_FLOW, -1, "a\n ---]", "a ---", "]"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_value_yaml_is_null);
    testrun_test(test_ov_value_yaml_is_bool);
    testrun_test(test_ov_value_yaml_parse_int);
    testrun_test(test_ov_value_yaml_parse_double);
    testrun_test(test_ov_value_yaml_i_resolve_scalar);
    testrun_test(test_ov_value_yaml_i_parse_double_quoted);
    testrun_test(test_ov_value_yaml_i_parse_single_quoted);
    testrun_test(test_ov_value_yaml_i_parse_block_scalar_literal);
    testrun_test(test_ov_value_yaml_i_parse_block_scalar_folded);
    testrun_test(test_ov_value_yaml_i_parse_plain_scalar_block);
    testrun_test(test_ov_value_yaml_i_parse_plain_scalar_flow);
    return testrun_counter;
}

testrun_run(all_tests);
