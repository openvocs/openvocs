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
        @file           fuzz_roundtrip.c

        Whatever an encoder of ov_value writes, its own parser reads back.

        The input is no document: it builds a value (any type, strings with
        the characters the text formats quote or escape, keys which look
        like numbers, booleans or nulls, doubles of any bit pattern). Each
        encoder writes it, its parser reads it back, and the result equals
        the value as the format represents it:

        - JSON, YAML, TOML: bytes become their base64 text
        - JSON, YAML: NaN and infinities become null
        - TOML: no null, and a document is an object - an encoder may
          refuse a value with a null, or which is no object, and only such
          a value

        A crash, a refused document or another value is a finding.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <ov_base/ov_base64.h>
#include <ov_value/ov_value.h>
#include <math.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

typedef struct {

    const uint8_t *data;
    size_t size;
    size_t pos;

} Input;

static uint8_t take(Input *in) {

    if (in->pos >= in->size)
        return 0;
    return in->data[in->pos++];
}

static uint64_t take64(Input *in) {

    uint64_t v = 0;
    for (size_t i = 0; i < 8; i++)
        v = (v << 8) | take(in);
    return v;
}

/*----------------------------------------------------------------------------*/

/* Pieces of text the formats treat specially, in strings and keys */
static const char *pieces[] = {
    "",     " ",     "  ",    "\t",    "\n",    "\r\n",   "\"",    "'",
    "\\",   ":",     ": ",    "#",     " #",    "-",      "- ",    "?",
    "[",    "]",     "{",     "}",     ",",     "&",      "*",     "!",
    "|",    ">",     "%",     "@",     "`",     "=",      ".",     "~",
    "true", "false", "null",  "yes",   "no",    "on",     "Off",   "NULL",
    "0",    "1",     "-1",    "1.5",   "1e3",   "0x10",   "0o7",   "0b1",
    "inf",  "-inf",  "nan",   ".inf",  ".nan",  "1979-05-27",       "a",
    "key",  "a.b",   "a b",   "\xc3\xa4", "\xe2\x82\xac", "\xf0\x9f\x98\x80",
    "\x01", "\x7f",  "<<",    "---",   "...",   "\"\"\"", "'''",   "=="};

#define PIECES (sizeof(pieces) / sizeof(pieces[0]))

static size_t make_text(Input *in, char *out, size_t cap) {

    size_t count = take(in) % 5;
    size_t len = 0;

    for (size_t i = 0; i < count; i++) {

        uint8_t b = take(in);
        const char *p = NULL;
        char ascii[2] = {0};

        if (b < 0x80) {
            p = pieces[b % PIECES];
        } else {
            /* printable ASCII */
            ascii[0] = (char)(0x20 + (b & 0x7f) % 0x5f);
            p = ascii;
        }

        size_t l = strlen(p);
        if (len + l >= cap)
            break;
        memcpy(out + len, p, l);
        len += l;
    }

    out[len] = 0;
    return len;
}

/*----------------------------------------------------------------------------*/

static ov_value *make_value(Input *in, size_t depth) {

    char text[128];
    uint8_t kind = take(in) % ((depth < 5) ? 10 : 8);

    switch (kind) {

    case 0:
        return ov_value_null();

    case 1:
        return ov_value_bool(take(in) & 1);

    case 2:
        return ov_value_int((int64_t)take64(in));

    case 3: {
        /* small integers, often keys and values of configurations */
        return ov_value_int((int8_t)take(in));
    }

    case 4: {
        uint64_t bits = take64(in);
        double d = 0;
        memcpy(&d, &bits, sizeof(d));
        return ov_value_double(d);
    }

    case 5:
        return ov_value_double((double)(int8_t)take(in) / 4.0);

    case 6:
    case 7: {
        size_t len = make_text(in, text, sizeof(text));
        if (kind == 7) {
            size_t n = take(in) % 16;
            uint8_t bytes[16];
            for (size_t i = 0; i < n; i++)
                bytes[i] = take(in);
            return ov_value_bytes(bytes, n);
        }
        return ov_value_string_len(text, len);
    }

    case 8: {
        ov_value *arr = ov_value_array();
        size_t n = take(in) % 5;
        for (size_t i = 0; arr && i < n; i++) {
            ov_value *item = make_value(in, depth + 1);
            if (!item || !ov_value_array_push(arr, item)) {
                ov_value_free(item);
                break;
            }
        }
        return arr;
    }

    default: {
        ov_value *obj = ov_value_object();
        size_t n = take(in) % 5;
        for (size_t i = 0; obj && i < n; i++) {
            size_t len = make_text(in, text, sizeof(text));
            ov_value *item = make_value(in, depth + 1);
            if (!item ||
                !ov_value_object_set_len(obj, text, len, item)) {
                ov_value_free(item);
            }
        }
        return obj;
    }
    }
}

/*----------------------------------------------------------------------------*/

typedef enum { FMT_JSON, FMT_YAML, FMT_TOML } Format;

static bool has_null(const ov_value *v);

static ov_value *represented(const ov_value *v, Format fmt);

typedef struct {

    ov_value *obj;
    Format fmt;

} Represent;

static bool represent_entry(const char *key, ov_value *value, void *data) {

    Represent *r = data;
    FUZZ_CHECK(ov_value_object_set(r->obj, key, represented(value, r->fmt)));
    return true;
}

static bool find_null(const char *key, ov_value *value, void *data) {

    (void)key;
    bool *found = data;
    if (has_null(value))
        *found = true;
    return !*found;
}

/* The value as the format represents it */
static ov_value *represented(const ov_value *v, Format fmt) {

    switch (ov_value_get_type(v)) {

    case OV_VALUE_DOUBLE: {
        double d = ov_value_get_double(v);
        if (!isfinite(d) && (fmt != FMT_TOML))
            return ov_value_null();
        return ov_value_clone(v);
    }

    case OV_VALUE_BYTES: {
        size_t len = 0;
        const uint8_t *bytes = ov_value_get_bytes(v, &len);
        if (0 == len)
            return ov_value_string_len("", 0);
        uint8_t *b64 = NULL;
        size_t b64_len = 0;
        FUZZ_CHECK(ov_base64_encode(bytes, len, &b64, &b64_len));
        ov_value *s = ov_value_string_len((const char *)b64, b64_len);
        free(b64);
        return s;
    }

    case OV_VALUE_ARRAY: {
        ov_value *arr = ov_value_array();
        for (size_t i = 0; i < ov_value_array_count(v); i++)
            FUZZ_CHECK(ov_value_array_push(
                arr, represented(ov_value_array_get(v, i), fmt)));
        return arr;
    }

    case OV_VALUE_OBJECT: {
        Represent r = {.obj = ov_value_object(), .fmt = fmt};
        ov_value_object_for_each(v, &r, represent_entry);
        return r.obj;
    }

    default:
        return ov_value_clone(v);
    }
}

/*----------------------------------------------------------------------------*/

static bool has_null(const ov_value *v) {

    switch (ov_value_get_type(v)) {
    case OV_VALUE_NULL:
        return true;
    case OV_VALUE_ARRAY:
        for (size_t i = 0; i < ov_value_array_count(v); i++)
            if (has_null(ov_value_array_get(v, i)))
                return true;
        return false;
    case OV_VALUE_OBJECT: {
        bool found = false;
        ov_value_object_for_each(v, &found, find_null);
        return found;
    }
    default:
        return false;
    }
}

/*----------------------------------------------------------------------------*/

static void report(const char *what, const char *text) {

    fprintf(stderr, "%s, document:\n%s\n", what, text ? text : "(none)");
}

static void check_text(const char *name, Format fmt, const ov_value *expect,
                       char *text) {

    ov_value_config cfg = ov_value_config_default();
    ov_value_error err = {0};
    ov_value *back = NULL;

    switch (fmt) {
    case FMT_JSON:
        back = ov_value_json_parse(text, strlen(text), cfg, &err);
        break;
    case FMT_YAML:
        back = ov_value_yaml_parse(text, strlen(text), cfg, &err);
        break;
    case FMT_TOML:
        back = ov_value_toml_parse(text, strlen(text), cfg, &err);
        break;
    }

    if (!back) {
        fprintf(stderr, "%s refused: %s\n", name, err.message);
        report(name, text);
        FUZZ_CHECK(false);
    }

    if (!ov_value_equals(expect, back)) {
        char *got = ov_value_json_encode(back);
        char *want = ov_value_json_encode(expect);
        fprintf(stderr, "%s read back another value\n  want %s\n  got  %s\n",
                name, want, got);
        free(got);
        free(want);
        report(name, text);
        FUZZ_CHECK(false);
    }

    ov_value_free(back);
    free(text);
}

/*----------------------------------------------------------------------------*/

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    Input in = {.data = data, .size = size};
    ov_value *v = make_value(&in, 0);
    if (!v)
        return 0;

    /* CBOR: everything, exactly */
    uint8_t *cbor = NULL;
    size_t cbor_len = 0;
    FUZZ_CHECK(ov_value_cbor_encode(v, &cbor, &cbor_len));
    ov_value *from_cbor = ov_value_cbor_parse(
        cbor, cbor_len, ov_value_config_default(), NULL, NULL);
    FUZZ_CHECK(from_cbor && ov_value_equals(v, from_cbor));
    ov_value_free(from_cbor);
    free(cbor);

    /* JSON, compact and pretty */
    ov_value *json = represented(v, FMT_JSON);
    char *text = ov_value_json_encode(v);
    FUZZ_CHECK(text);
    check_text("JSON", FMT_JSON, json, text);
    text = ov_value_json_encode_pretty(v, 2);
    FUZZ_CHECK(text);
    check_text("JSON pretty", FMT_JSON, json, text);
    ov_value_free(json);

    /* YAML, block and flow */
    ov_value *yaml = represented(v, FMT_YAML);
    text = ov_value_yaml_encode(v);
    FUZZ_CHECK(text);
    check_text("YAML", FMT_YAML, yaml, text);
    text = ov_value_yaml_encode_flow(v);
    FUZZ_CHECK(text);
    check_text("YAML flow", FMT_YAML, yaml, text);
    ov_value_free(yaml);

    /* TOML: a document is an object without nulls */
    ov_value *toml = represented(v, FMT_TOML);
    text = ov_value_toml_encode(v);
    if (text) {
        check_text("TOML", FMT_TOML, toml, text);
    } else {
        FUZZ_CHECK(!ov_value_is_object(v) || has_null(v));
    }
    ov_value_free(toml);

    ov_value_free(v);
    return 0;
}
