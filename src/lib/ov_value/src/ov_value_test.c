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
        @file           ov_value_test.c
        @author         Markus Töpfer

        @date           2026-12-09

        @ingroup        ov_value

        @brief          Comprehensive tests for ov_value (SSO, hybrid map,
                        exact int64, RFC 6901 pointer, JSON & YAML codecs,
                        cross-format round-trip, and security limits).

        ------------------------------------------------------------------------
*/
#include <stdbool.h>
#include <stdlib.h>

/* Counts the blocks in use of ov_value.c, and lets malloc fail there */
static bool g_malloc_fails = false;
static long g_blocks = 0;

static void *counted(void *block) {

    if (block)
        g_blocks++;
    return block;
}

static void *test_malloc(size_t size) {

    return g_malloc_fails ? NULL : counted(malloc(size));
}

static void *test_calloc(size_t count, size_t size) {

    return counted(calloc(count, size));
}

static void *test_realloc(void *block, size_t size) {

    return block ? realloc(block, size) : counted(realloc(NULL, size));
}

static void test_free(void *block) {

    if (block)
        g_blocks--;
    free(block);
}

// not within the headers, which have members of these names
#include "ov_value_internal.h"

#define malloc(size) test_malloc(size)
#define calloc(count, size) test_calloc(count, size)
#define realloc(block, size) test_realloc(block, size)
#define free(block) test_free(block)
#include "ov_value.c"
#undef malloc
#undef calloc
#undef realloc
#undef free

#include <limits.h>
#include <locale.h>
#include <math.h>
#include <ov_test/testrun.h>
#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

int test_layout_and_sso(void) {

    /* Verify half-cache-line layout */
    testrun(32 == sizeof(struct ov_value));

    /* Empty string -> SSO */
    ov_value *s0 = ov_value_string("");
    testrun(s0 && ov_value_is_string(s0));
    testrun(0 != (s0->flags & OV_VALUE_FLAG_SSO));
    testrun(0 == ov_value_get_string_len(s0));
    testrun(0 == strcmp("", ov_value_get_string(s0)));

    /* Max SSO length (23 chars) -> stays inline */
    const char *s23_lit = "12345678901234567890123";
    testrun(23 == strlen(s23_lit));
    ov_value *s23 = ov_value_string(s23_lit);
    testrun(s23 && (s23->flags & OV_VALUE_FLAG_SSO));
    testrun(23 == ov_value_get_string_len(s23));
    testrun(0 == strcmp(s23_lit, ov_value_get_string(s23)));

    /* 24 chars -> transitions to heap */
    const char *s24_lit = "123456789012345678901234";
    testrun(ov_value_set_string(s23, s24_lit));
    testrun(0 == (s23->flags & OV_VALUE_FLAG_SSO));
    testrun(24 == ov_value_get_string_len(s23));
    testrun(0 == strcmp(s24_lit, ov_value_get_string(s23)));

    /* Shrink back <= 23 -> returns to SSO without leaking heap */
    testrun(ov_value_set_string(s23, "short"));
    testrun(0 != (s23->flags & OV_VALUE_FLAG_SSO));
    testrun(0 == strcmp("short", ov_value_get_string(s23)));

    /* Exact int64_t extremes */
    ov_value *imin = ov_value_int(INT64_MIN);
    ov_value *imax = ov_value_int(INT64_MAX);
    testrun(ov_value_is_int(imin) && ov_value_is_number(imin));
    testrun(INT64_MIN == ov_value_get_int(imin));
    testrun(INT64_MAX == ov_value_get_int(imax));

    /* Binary bytes */
    const uint8_t raw[4] = {0x00, 0xAB, 0xCD, 0xFF};
    ov_value *bytes = ov_value_bytes(raw, sizeof(raw));
    testrun(bytes && ov_value_is_bytes(bytes));
    size_t blen = 0;
    const uint8_t *bptr = ov_value_get_bytes(bytes, &blen);
    testrun(4 == blen && 0 == memcmp(raw, bptr, 4));

    s0 = ov_value_free(s0);
    s23 = ov_value_free(s23);
    imin = ov_value_free(imin);
    imax = ov_value_free(imax);
    bytes = ov_value_free(bytes);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_hybrid_object_and_array(void) {

    ov_value *obj = ov_value_object();
    testrun(obj && ov_value_object_is_empty(obj));

    /* Insert 8 keys -> stays flat (no hash index allocated) */
    for (int i = 0; i < 8; i++) {
        char k[16];
        snprintf(k, sizeof(k), "k_%d", i);
        testrun(ov_value_object_set(obj, k, ov_value_int(i)));
    }
    testrun(8 == ov_value_object_count(obj));
    testrun(NULL == obj->as.obj.index);

    /* Insert keys 8..199 -> upgrades to O(1) open-addressing hash index */
    for (int i = 8; i < 200; i++) {
        char k[16];
        snprintf(k, sizeof(k), "k_%d", i);
        testrun(ov_value_object_set(obj, k, ov_value_int(i)));
    }
    testrun(200 == ov_value_object_count(obj));
    testrun(NULL != obj->as.obj.index);

    /* Lookup and update existing key */
    testrun(ov_value_object_set(obj, "k_42", ov_value_int(4242)));
    testrun(200 == ov_value_object_count(obj));
    testrun(4242 == ov_value_get_int(ov_value_object_get(obj, "k_42")));

    for (int i = 0; i < 200; i++) {
        char k[16];
        snprintf(k, sizeof(k), "k_%d", i);
        ov_value *v = ov_value_object_get(obj, k);
        testrun(v && ov_value_is_int(v));
        int64_t expected = (i == 42) ? 4242 : i;
        testrun(expected == ov_value_get_int(v));
    }

    /* Delete down to <= 8 -> downgrades cleanly back to flat array */
    for (int i = 8; i < 200; i++) {
        char k[16];
        snprintf(k, sizeof(k), "k_%d", i);
        testrun(ov_value_object_del(obj, k));
    }
    testrun(8 == ov_value_object_count(obj));
    testrun(NULL == obj->as.obj.index);
    testrun(0 == ov_value_get_int(ov_value_object_get(obj, "k_0")));
    testrun(7 == ov_value_get_int(ov_value_object_get(obj, "k_7")));

    /* Contiguous O(1) array operations */
    ov_value *arr = ov_value_array();
    for (int i = 0; i < 50; i++)
        testrun(ov_value_array_push(arr, ov_value_int(i)));
    testrun(50 == ov_value_array_count(arr));
    testrun(25 == ov_value_get_int(ov_value_array_get(arr, 25)));
    testrun(ov_value_array_insert(arr, 0, ov_value_int(-1)));
    testrun(-1 == ov_value_get_int(ov_value_array_get(arr, 0)));
    testrun(51 == ov_value_array_count(arr));
    testrun(ov_value_array_del(arr, 0));
    testrun(0 == ov_value_get_int(ov_value_array_get(arr, 0)));
    ov_value *popped = ov_value_array_pop(arr);
    testrun(49 == ov_value_get_int(popped));
    popped = ov_value_free(popped);

    /* Interoperability with ov_dict via ov_value_data_functions() */
    ov_dict_config dcfg = ov_dict_string_key_config(16);
    dcfg.value.data_function = ov_value_data_functions();
    ov_dict *dict = ov_dict_create(dcfg);
    testrun(dict);
    testrun(ov_dict_set(dict, ov_string_dup("obj"), obj, NULL));
    testrun(ov_dict_set(dict, ov_string_dup("arr"), arr, NULL));
    dict = ov_dict_free(dict);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_json_codec_and_pointer(void) {

    const char *json =
        "{\n"
        "  \"server\": {\n"
        "    \"host\": \"127.0.0.1\",\n"
        "    \"port\": 8443,\n"
        "    \"big\": 9007199254740993,\n"
        "    \"neg\": -9223372036854775808,\n"
        "    \"pi\": 3.141592653589793,\n"
        "    \"tls\": true,\n"
        "    \"err\": null,\n"
        "    \"esc\": \"a\\nb\\t\\\"c\\\" \\u20AC \\uD83D\\uDE00\"\n"
        "  },\n"
        "  \"a/b\": {\"m~n\": [10, 20, 30]}\n"
        "}";

    ov_value_error err = {0};
    ov_value *root =
        ov_value_json_parse(json, strlen(json), ov_value_config_default(), &err);
    testrun(root && OV_VALUE_OK == err.code);

    /* Exact int64 beyond double 2^53 precision */
    ov_value *big = ov_value_pointer_get(root, "/server/big");
    testrun(big && ov_value_is_int(big));
    testrun(9007199254740993LL == ov_value_get_int(big));

    ov_value *neg = ov_value_pointer_get(root, "/server/neg");
    testrun(neg && ov_value_is_int(neg));
    testrun(INT64_MIN == ov_value_get_int(neg));

    ov_value *esc = ov_value_pointer_get(root, "/server/esc");
    testrun(esc && 0 == strcmp("a\nb\t\"c\" \xE2\x82\xAC \xF0\x9F\x98\x80",
                               ov_value_get_string(esc)));

    /* RFC 6901 ~1 and ~0 pointer escapes + array index */
    ov_value *elem = ov_value_pointer_get(root, "/a~1b/m~0n/1");
    testrun(elem && 20 == ov_value_get_int(elem));
    testrun(root == ov_value_pointer_get(root, ""));
    testrun(NULL == ov_value_pointer_get(root, "/a~1b/m~0n/01"));

    /* Encode compact & pretty, round-trip & structural equality */
    char *compact = ov_value_json_encode(root);
    char *pretty = ov_value_json_encode_pretty(root, 2);
    testrun(compact && pretty);

    ov_value *r1 = ov_value_json_decode(compact);
    ov_value *r2 = ov_value_json_decode(pretty);
    testrun(r1 && r2);
    testrun(ov_value_equals(root, r1));
    testrun(ov_value_equals(root, r2));

    /* Deep clone & equality */
    ov_value *cloned = ov_value_clone(root);
    testrun(cloned && ov_value_equals(root, cloned));

    free(compact);
    free(pretty);
    cloned = ov_value_free(cloned);
    r2 = ov_value_free(r2);
    r1 = ov_value_free(r1);
    root = ov_value_free(root);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_yaml_codec_and_cross_format(void) {

    const char *yaml =
        "%YAML 1.2\n"
        "---\n"
        "defaults: &def\n"
        "  timeout: 30\n"
        "  retries: 3\n"
        "service:\n"
        "  <<: *def\n"
        "  timeout: 60\n"
        "  big_id: 9007199254740993\n"
        "  mode: 0o755\n"
        "  mask: 0xFF\n"
        "  ratio: 0.75\n"
        "  enabled: true\n"
        "  empty: ~\n"
        "  str_num: !!str 123\n"
        "  note: |-\n"
        "    line1\n"
        "    line2\n"
        "  tags: [alpha, beta, \"true\"]\n"
        "...\n";

    ov_value_error err = {0};
    ov_value *doc =
        ov_value_yaml_parse(yaml, strlen(yaml), ov_value_config_default(), &err);
    testrun(doc && OV_VALUE_OK == err.code);

    testrun(60 == ov_value_get_int(ov_value_pointer_get(doc, "/service/timeout")));
    testrun(3 == ov_value_get_int(ov_value_pointer_get(doc, "/service/retries")));
    testrun(9007199254740993LL ==
            ov_value_get_int(ov_value_pointer_get(doc, "/service/big_id")));
    testrun(0755 == ov_value_get_int(ov_value_pointer_get(doc, "/service/mode")));
    testrun(0xFF == ov_value_get_int(ov_value_pointer_get(doc, "/service/mask")));
    testrun(fabs(0.75 - ov_value_get_double(
                            ov_value_pointer_get(doc, "/service/ratio"))) <
            1e-12);
    testrun(ov_value_is_true(ov_value_pointer_get(doc, "/service/enabled")));
    testrun(ov_value_is_null(ov_value_pointer_get(doc, "/service/empty")));
    testrun(0 == strcmp("123", ov_value_get_string(
                                   ov_value_pointer_get(doc, "/service/str_num"))));
    testrun(0 == strcmp("line1\nline2",
                        ov_value_get_string(
                            ov_value_pointer_get(doc, "/service/note"))));

    /* Cross-format round-trip: YAML -> JSON -> ov_value -> YAML -> ov_value */
    char *as_json = ov_value_json_encode(doc);
    testrun(as_json);
    ov_value *from_json = ov_value_json_decode(as_json);
    testrun(from_json && ov_value_equals(doc, from_json));

    char *as_yaml = ov_value_yaml_encode(from_json);
    testrun(as_yaml);
    ov_value *from_yaml = ov_value_yaml_decode(as_yaml);
    testrun(from_yaml && ov_value_equals(doc, from_yaml));

    char *as_flow = ov_value_yaml_encode_flow(doc);
    testrun(as_flow);
    ov_value *from_flow = ov_value_yaml_decode(as_flow);
    testrun(from_flow && ov_value_equals(doc, from_flow));

    /* File I/O for both JSON & YAML */
    char jpath[] = "/tmp/ov_value_json_XXXXXX";
    char ypath[] = "/tmp/ov_value_yaml_XXXXXX";
    int jfd = mkstemp(jpath);
    int yfd = mkstemp(ypath);
    testrun(jfd >= 0 && yfd >= 0);
    close(jfd);
    close(yfd);

    testrun(ov_value_json_write_file(jpath, doc, true));
    testrun(ov_value_yaml_write_file(ypath, doc));

    ov_value *jf = ov_value_json_read_file(jpath, ov_value_config_default(), &err);
    ov_value *yf = ov_value_yaml_read_file(ypath, ov_value_config_default(), &err);
    testrun(jf && yf);
    testrun(ov_value_equals(doc, jf));
    testrun(ov_value_equals(doc, yf));
    unlink(jpath);
    unlink(ypath);

    /* Multi-doc YAML stream */
    const char *stream = "---\n1\n---\n{a: b}\n...\n";
    ov_value *docs = ov_value_yaml_parse_stream(
        stream, strlen(stream), ov_value_config_default(), &err);
    testrun(docs && 2 == ov_value_array_count(docs));
    testrun(1 == ov_value_get_int(ov_value_array_get(docs, 0)));
    testrun(0 == strcmp("b", ov_value_get_string(
                                 ov_value_pointer_get(docs, "/1/a"))));

    free(as_json);
    free(as_yaml);
    free(as_flow);
    docs = ov_value_free(docs);
    jf = ov_value_free(jf);
    yf = ov_value_free(yf);
    from_flow = ov_value_free(from_flow);
    from_yaml = ov_value_free(from_yaml);
    from_json = ov_value_free(from_json);
    doc = ov_value_free(doc);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_security_limits_and_errors(void) {

    ov_value_config cfg = ov_value_config_default();
    ov_value_error err = {0};

    /* JSON duplicate key rejected */
    const char *jdup = "{\"a\":1,\"a\":2}";
    testrun(NULL == ov_value_json_parse(jdup, strlen(jdup), cfg, &err));
    testrun(OV_VALUE_ERR_DUPLICATE_KEY == err.code);

    /* JSON leading zero rejected */
    const char *jzero = "01";
    testrun(NULL == ov_value_json_parse(jzero, strlen(jzero), cfg, &err));
    testrun(OV_VALUE_ERR_SYNTAX == err.code);

    /* JSON depth limit */
    ov_value_config tight = ov_value_config_default();
    tight.limits.max_depth = 3;
    const char *jdeep = "[[[[1]]]]";
    testrun(NULL == ov_value_json_parse(jdeep, strlen(jdeep), tight, &err));
    testrun(OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);

    /* YAML billion-laughs bomb rejected */
    const char *bomb =
        "a: &a [1, 1, 1, 1, 1]\n"
        "b: &b [*a, *a, *a, *a, *a]\n"
        "c: &c [*b, *b, *b, *b, *b]\n"
        "d: &d [*c, *c, *c, *c, *c]\n";
    tight = ov_value_config_default();
    tight.limits.max_nodes = 150;
    testrun(NULL == ov_value_yaml_parse(bomb, strlen(bomb), tight, &err));
    testrun(OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);

    /* YAML unsafe custom tag rejected */
    const char *bad_tag = "x: !!python/object/apply:os.system [id]\n";
    testrun(NULL == ov_value_yaml_parse(bad_tag, strlen(bad_tag), cfg, &err));
    testrun(OV_VALUE_ERR_UNSUPPORTED_TAG == err.code);

    /* YAML tab indentation rejected */
    const char *tab = "a:\n\tb: 1\n";
    testrun(NULL == ov_value_yaml_parse(tab, strlen(tab), cfg, &err));
    testrun(OV_VALUE_ERR_INDENTATION == err.code);

    /* Embedded NUL byte in YAML key rejected */
    const char nul_key[] = {'a', '\0', 'b', ':', ' ', '1'};
    testrun(NULL == ov_value_yaml_parse(nul_key, sizeof(nul_key), cfg, &err));
    testrun(OV_VALUE_ERR_SYNTAX == err.code);

    /* Invalid UTF-8 rejected in both codecs */
    const char bad_utf8[] = {'"', (char)0xFF, '"'};
    testrun(NULL == ov_value_json_parse(bad_utf8, sizeof(bad_utf8), cfg, &err));
    testrun(OV_VALUE_ERR_UTF8 == err.code);
    testrun(NULL == ov_value_yaml_parse(bad_utf8, sizeof(bad_utf8), cfg, &err));
    testrun(OV_VALUE_ERR_UTF8 == err.code);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_cbor_codec_and_tri_format(void) {

    ov_value_error err = {0};
    ov_value_config cfg = ov_value_config_default();

    /* Build rich value containing ALL types incl. binary BYTES & INT64 limits */
    ov_value *root = ov_value_object();
    testrun(ov_value_object_set(root, "zero", ov_value_int(0)));
    testrun(ov_value_object_set(root, "small", ov_value_int(23)));
    testrun(ov_value_object_set(root, "u8", ov_value_int(24)));
    testrun(ov_value_object_set(root, "u16", ov_value_int(1000)));
    testrun(ov_value_object_set(root, "u32", ov_value_int(1000000)));
    testrun(ov_value_object_set(root, "imax", ov_value_int(INT64_MAX)));
    testrun(ov_value_object_set(root, "neg1", ov_value_int(-1)));
    testrun(ov_value_object_set(root, "neg100", ov_value_int(-100)));
    testrun(ov_value_object_set(root, "imin", ov_value_int(INT64_MIN)));
    testrun(ov_value_object_set(root, "pi", ov_value_double(3.141592653589793)));
    testrun(ov_value_object_set(root, "t", ov_value_true()));
    testrun(ov_value_object_set(root, "f", ov_value_false()));
    testrun(ov_value_object_set(root, "nil", ov_value_null()));
    testrun(ov_value_object_set(root, "str", ov_value_string("openvocs-cbor")));

    const uint8_t bin[6] = {0x00, 0x01, 0x7F, 0x80, 0xFE, 0xFF};
    testrun(ov_value_object_set(root, "bin", ov_value_bytes(bin, sizeof(bin))));

    ov_value *arr = ov_value_array();
    testrun(ov_value_array_push(arr, ov_value_int(1)));
    testrun(ov_value_array_push(arr, ov_value_string("two")));
    testrun(ov_value_object_set(root, "arr", arr));

    /* Dynamic CBOR encode & lossless decode (including exact binary BYTES) */
    uint8_t *enc = NULL;
    size_t enc_len = 0;
    testrun(ov_value_cbor_encode(root, &enc, &enc_len));
    testrun(enc && enc_len > 0);

    size_t consumed = 0;
    ov_value *dec = ov_value_cbor_parse(enc, enc_len, cfg, &consumed, &err);
    testrun(dec && OV_VALUE_OK == err.code);
    testrun(consumed == enc_len);
    testrun(ov_value_equals(root, dec));

    /* Verify exact binary payload survived losslessly */
    ov_value *bin_dec = ov_value_object_get(dec, "bin");
    testrun(ov_value_is_bytes(bin_dec));
    size_t blen = 0;
    const uint8_t *bptr = ov_value_get_bytes(bin_dec, &blen);
    testrun(sizeof(bin) == blen && 0 == memcmp(bin, bptr, sizeof(bin)));

    /* Zero-malloc encode_to_buffer */
    uint8_t fixed[512];
    size_t fixed_len = 0;
    testrun(ov_value_cbor_encode_to_buffer(root, fixed, sizeof(fixed),
                                           &fixed_len));
    testrun(fixed_len == enc_len && 0 == memcmp(fixed, enc, enc_len));
    /* Too-small buffer fails cleanly */
    testrun(!ov_value_cbor_encode_to_buffer(root, fixed, 4, &fixed_len));

    /* RFC 8949 float16 (0xF9 0x3E 0x00 == 1.5), float32, indefinite-length
     * array/map/bytes/text, and semantic tags */
    const uint8_t f16_1_5[] = {0xF9, 0x3E, 0x00};
    ov_value *vf16 = ov_value_cbor_decode(f16_1_5, sizeof(f16_1_5));
    testrun(vf16 && ov_value_is_double(vf16) &&
            fabs(1.5 - ov_value_get_double(vf16)) < 1e-9);
    vf16 = ov_value_free(vf16);

    const uint8_t f16_neg_inf[] = {0xF9, 0xFC, 0x00};
    ov_value *vinf = ov_value_cbor_decode(f16_neg_inf, sizeof(f16_neg_inf));
    testrun(vinf && isinf(ov_value_get_double(vinf)) &&
            ov_value_get_double(vinf) < 0);
    vinf = ov_value_free(vinf);

    /* Indefinite map { "a": [_ 1, 2], "s": (_ "he", "llo"), "b": (_ h'01', h'02') } */
    const uint8_t indef[] = {
        0xBF,                         /* indefinite map */
        0x61, 'a',                    /* "a" */
        0x9F, 0x01, 0x02, 0xFF,       /* indefinite array [1, 2] */
        0x61, 's',                    /* "s" */
        0x7F, 0x62, 'h', 'e', 0x63, 'l', 'l', 'o', 0xFF, /* indef text */
        0x61, 'b',                    /* "b" */
        0x5F, 0x41, 0x01, 0x41, 0x02, 0xFF, /* indef bytes */
        0xFF                          /* end map */
    };
    ov_value *vind = ov_value_cbor_parse(indef, sizeof(indef), cfg, NULL, &err);
    testrun(vind && OV_VALUE_OK == err.code);
    testrun(2 == ov_value_get_int(ov_value_pointer_get(vind, "/a/1")));
    testrun(0 == strcmp("hello", ov_value_get_string(
                                     ov_value_object_get(vind, "s"))));
    const uint8_t *ib = ov_value_get_bytes(ov_value_object_get(vind, "b"), &blen);
    testrun(2 == blen && ib[0] == 0x01 && ib[1] == 0x02);
    vind = ov_value_free(vind);

    /* Semantic tag 0 wrapping text string */
    const uint8_t tagged[] = {0xC0, 0x64, '2', '0', '2', '6'};
    ov_value *vtag = ov_value_cbor_decode(tagged, sizeof(tagged));
    testrun(vtag && 0 == strcmp("2026", ov_value_get_string(vtag)));
    vtag = ov_value_free(vtag);

    /* Streaming two back-to-back CBOR items using consumed */
    const uint8_t two_items[] = {0x01, 0x62, 'o', 'k'};
    size_t c1 = 0, c2 = 0;
    ov_value *i1 = ov_value_cbor_parse(two_items, sizeof(two_items), cfg, &c1, &err);
    testrun(i1 && 1 == c1 && 1 == ov_value_get_int(i1));
    ov_value *i2 = ov_value_cbor_parse(two_items + c1, sizeof(two_items) - c1,
                                       cfg, &c2, &err);
    testrun(i2 && 3 == c2 && 0 == strcmp("ok", ov_value_get_string(i2)));
    /* Trailing bytes rejected when consumed == NULL */
    testrun(NULL == ov_value_cbor_parse(two_items, sizeof(two_items), cfg, NULL, &err));
    testrun(OV_VALUE_ERR_SYNTAX == err.code);
    i1 = ov_value_free(i1);
    i2 = ov_value_free(i2);

    /* File I/O */
    char cpath[] = "/tmp/ov_value_cbor_XXXXXX";
    int cfd = mkstemp(cpath);
    testrun(cfd >= 0);
    close(cfd);
    testrun(ov_value_cbor_write_file(cpath, root));
    ov_value *cf = ov_value_cbor_read_file(cpath, cfg, &err);
    testrun(cf && ov_value_equals(root, cf));
    unlink(cpath);
    cf = ov_value_free(cf);

    /* Tri-format round-trip: JSON -> CBOR -> YAML -> ov_value */
    const char *jsrc = "{\"host\":\"127.0.0.1\",\"port\":8443,\"ok\":true,\"arr\":[1,2.5,null]}";
    ov_value *vj = ov_value_json_decode(jsrc);
    testrun(vj);
    uint8_t *cb = NULL;
    size_t cbl = 0;
    testrun(ov_value_cbor_encode(vj, &cb, &cbl));
    ov_value *vc = ov_value_cbor_decode(cb, cbl);
    testrun(vc && ov_value_equals(vj, vc));
    char *ys = ov_value_yaml_encode(vc);
    testrun(ys);
    ov_value *vy = ov_value_yaml_decode(ys);
    testrun(vy && ov_value_equals(vj, vy));
    free(ys);
    free(cb);
    vy = ov_value_free(vy);
    vc = ov_value_free(vc);
    vj = ov_value_free(vj);

    /* Security & error cases */
    /* Duplicate map key */
    const uint8_t dup_map[] = {0xA2, 0x61, 'a', 0x01, 0x61, 'a', 0x02};
    testrun(NULL == ov_value_cbor_parse(dup_map, sizeof(dup_map), cfg, NULL, &err));
    testrun(OV_VALUE_ERR_DUPLICATE_KEY == err.code);

    /* Claimed gigantic array length (DoS) rejected without OOM */
    const uint8_t huge_arr[] = {0x9B, 0x7F, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    testrun(NULL == ov_value_cbor_parse(huge_arr, sizeof(huge_arr), cfg, NULL, &err));
    testrun(OV_VALUE_ERR_UNEXPECTED_EOF == err.code);

    /* Invalid UTF-8 in text string */
    const uint8_t bad_txt[] = {0x62, 0xFF, 0xFE};
    testrun(NULL == ov_value_cbor_parse(bad_txt, sizeof(bad_txt), cfg, NULL, &err));
    testrun(OV_VALUE_ERR_UTF8 == err.code);

    /* Unexpected break code */
    const uint8_t stray_brk[] = {0xFF};
    testrun(NULL == ov_value_cbor_parse(stray_brk, sizeof(stray_brk), cfg, NULL, &err));
    testrun(OV_VALUE_ERR_SYNTAX == err.code);

    /* Depth limit */
    ov_value_config tight = ov_value_config_default();
    tight.limits.max_depth = 3;
    const uint8_t deep_cbor[] = {0x81, 0x81, 0x81, 0x81, 0x00};
    testrun(NULL == ov_value_cbor_parse(deep_cbor, sizeof(deep_cbor), tight, NULL, &err));
    testrun(OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);

    free(enc);
    dec = ov_value_free(dec);
    root = ov_value_free(root);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_codec_and_quad_format(void) {

    const char *toml =
        "# OpenVocs TOML 1.0 config\n"
        "title = \"openvocs\"\n"
        "enabled = true\n"
        "port = 8_443\n"
        "hex = 0xdead_beef\n"
        "oct = 0o755\n"
        "bin = 0b1101_0110\n"
        "pi = 3.141_59\n"
        "created = 2026-12-09T15:25:00Z\n"
        "local_date = 2026-12-09\n"
        "literal = 'C:\\Users\\markus'\n"
        "ml_basic = \"\"\"\n"
        "line 1\n"
        "line \\\n"
        "   2 \"quoted\"\"\"\"\n"
        "ml_lit = '''\n"
        "raw\\n''text'''''\n"
        "dotted.sub.key = 42\n"
        "inline = { a = 1, b = \"x\", nested.c = true }\n"
        "\n"
        "[server]\n"
        "host = \"127.0.0.1\"\n"
        "ports = [80, 443, 8443,]\n"
        "\n"
        "[server.tls]\n"
        "pqc = true\n"
        "\n"
        "[[peers]]\n"
        "name = \"alpha\"\n"
        "weight = 1.5\n"
        "\n"
        "[[peers]]\n"
        "name = \"beta\"\n"
        "weight = 2.5\n";

    ov_value_error err = {0};
    ov_value_config cfg = ov_value_config_default();
    ov_value *doc = ov_value_toml_parse(toml, strlen(toml), cfg, &err);
    testrun(doc && OV_VALUE_OK == err.code);

    testrun(0 == strcmp("openvocs",
                        ov_value_get_string(ov_value_object_get(doc, "title"))));
    testrun(ov_value_is_true(ov_value_object_get(doc, "enabled")));
    testrun(8443 == ov_value_get_int(ov_value_object_get(doc, "port")));
    testrun(0xdeadbeefLL == ov_value_get_int(ov_value_object_get(doc, "hex")));
    testrun(0755 == ov_value_get_int(ov_value_object_get(doc, "oct")));
    testrun(0xD6 == ov_value_get_int(ov_value_object_get(doc, "bin")));
    testrun(fabs(3.14159 - ov_value_get_double(ov_value_object_get(doc, "pi"))) <
            1e-9);
    testrun(0 == strcmp("2026-12-09T15:25:00Z",
                        ov_value_get_string(ov_value_object_get(doc, "created"))));
    testrun(0 == strcmp("2026-12-09",
                        ov_value_get_string(
                            ov_value_object_get(doc, "local_date"))));
    testrun(0 == strcmp("C:\\Users\\markus",
                        ov_value_get_string(ov_value_object_get(doc, "literal"))));
    testrun(0 == strcmp("line 1\nline 2 \"quoted\"",
                        ov_value_get_string(ov_value_object_get(doc, "ml_basic"))));
    testrun(0 == strcmp("raw\\n''text''",
                        ov_value_get_string(ov_value_object_get(doc, "ml_lit"))));
    testrun(42 == ov_value_get_int(ov_value_pointer_get(doc, "/dotted/sub/key")));
    testrun(ov_value_is_true(ov_value_pointer_get(doc, "/inline/nested/c")));
    testrun(0 == strcmp("127.0.0.1",
                        ov_value_get_string(
                            ov_value_pointer_get(doc, "/server/host"))));
    testrun(8443 == ov_value_get_int(ov_value_pointer_get(doc, "/server/ports/2")));
    testrun(ov_value_is_true(ov_value_pointer_get(doc, "/server/tls/pqc")));
    testrun(0 == strcmp("beta",
                        ov_value_get_string(
                            ov_value_pointer_get(doc, "/peers/1/name"))));

    /* TOML encode & round-trip */
    char *encoded = ov_value_toml_encode(doc);
    testrun(encoded);
    ov_value *again = ov_value_toml_parse(encoded, strlen(encoded), cfg, &err);
    testrun(again && OV_VALUE_OK == err.code);
    testrun(ov_value_equals(doc, again));

    /* Quad-format round-trip: TOML -> JSON -> CBOR -> YAML -> TOML */
    char *as_json = ov_value_json_encode(doc);
    testrun(as_json);
    ov_value *vj = ov_value_json_decode(as_json);
    testrun(vj && ov_value_equals(doc, vj));

    uint8_t *as_cbor = NULL;
    size_t cbor_len = 0;
    testrun(ov_value_cbor_encode(vj, &as_cbor, &cbor_len));
    ov_value *vc = ov_value_cbor_decode(as_cbor, cbor_len);
    testrun(vc && ov_value_equals(doc, vc));

    char *as_yaml = ov_value_yaml_encode(vc);
    testrun(as_yaml);
    ov_value *vy = ov_value_yaml_decode(as_yaml);
    testrun(vy && ov_value_equals(doc, vy));

    char *back_toml = ov_value_toml_encode(vy);
    testrun(back_toml);
    ov_value *vt = ov_value_toml_decode(back_toml);
    testrun(vt && ov_value_equals(doc, vt));

    /* File I/O */
    char tpath[] = "/tmp/ov_value_toml_XXXXXX";
    int tfd = mkstemp(tpath);
    testrun(tfd >= 0);
    close(tfd);
    testrun(ov_value_toml_write_file(tpath, doc));
    ov_value *tf = ov_value_toml_read_file(tpath, cfg, &err);
    testrun(tf && ov_value_equals(doc, tf));
    unlink(tpath);

    /* Encoding object with NULL must fail (TOML has no null type) */
    ov_value *with_null = ov_value_object();
    testrun(ov_value_object_set(with_null, "x", ov_value_null()));
    testrun(NULL == ov_value_toml_encode(with_null));
    with_null = ov_value_free(with_null);

    /* TOML 1.0 strict error cases */
    /* Duplicate key */
    const char *dup_k = "a = 1\na = 2\n";
    testrun(NULL == ov_value_toml_parse(dup_k, strlen(dup_k), cfg, &err));
    testrun(OV_VALUE_ERR_DUPLICATE_KEY == err.code);

    /* Duplicate [table] header */
    const char *dup_t = "[a]\nx = 1\n[a]\ny = 2\n";
    testrun(NULL == ov_value_toml_parse(dup_t, strlen(dup_t), cfg, &err));
    testrun(OV_VALUE_ERR_DUPLICATE_KEY == err.code);

    /* Super-table defined after sub-table IS allowed in TOML 1.0 */
    const char *super_t = "[a.b]\nx = 1\n[a]\ny = 2\n";
    ov_value *st = ov_value_toml_parse(super_t, strlen(super_t), cfg, &err);
    testrun(st && 1 == ov_value_get_int(ov_value_pointer_get(st, "/a/b/x")) &&
            2 == ov_value_get_int(ov_value_pointer_get(st, "/a/y")));
    st = ov_value_free(st);

    /* Extending inline table via [table] forbidden */
    const char *ext_inl = "a = { x = 1 }\n[a]\ny = 2\n";
    testrun(NULL == ov_value_toml_parse(ext_inl, strlen(ext_inl), cfg, &err));
    testrun(OV_VALUE_ERR_DUPLICATE_KEY == err.code);

    /* Trailing comma in inline table forbidden in TOML 1.0 */
    const char *trail_inl = "a = { x = 1, }\n";
    testrun(NULL == ov_value_toml_parse(trail_inl, strlen(trail_inl), cfg, &err));
    testrun(OV_VALUE_ERR_SYNTAX == err.code);

    /* Leading zero in integer forbidden */
    const char *lead_z = "a = 01\n";
    testrun(NULL == ov_value_toml_parse(lead_z, strlen(lead_z), cfg, &err));
    testrun(OV_VALUE_ERR_SYNTAX == err.code);

    free(encoded);
    free(as_json);
    free(as_cbor);
    free(as_yaml);
    free(back_toml);
    tf = ov_value_free(tf);
    vt = ov_value_free(vt);
    vy = ov_value_free(vy);
    vc = ov_value_free(vc);
    vj = ov_value_free(vj);
    again = ov_value_free(again);
    doc = ov_value_free(doc);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static double first_number(ov_value *v) {

    if (ov_value_is_object(v))
        v = ov_value_object_get(v, "x");
    return ov_value_get_number(v);
}

int test_float_underflow_and_overflow(void) {

    /* All codecs round an underflow to 0 (or a subnormal) and keep the
     * sign, as JavaScript does; an overflow is never a number */

    ov_value *v = NULL;

    const char *zero[] = {"1e-400", "x: 1e-400", "x = 1e-400"};
    const char *neg[] = {"-1e-400", "x: -1e-400", "x = -1e-400"};
    const char *sub[] = {"4.9e-324", "x: 4.9e-324", "x = 4.9e-324"};

    for (size_t i = 0; i < 3; i++) {

        ov_value *(*decode)(const char *) =
            0 == i ? ov_value_json_decode
                   : (1 == i ? ov_value_yaml_decode : ov_value_toml_decode);

        v = decode(zero[i]);
        testrun(v);
        testrun(0.0 == first_number(v));
        testrun(!signbit(first_number(v)));
        v = ov_value_free(v);

        v = decode(neg[i]);
        testrun(v);
        testrun(0.0 == first_number(v));
        testrun(signbit(first_number(v)));
        v = ov_value_free(v);

        v = decode(sub[i]);
        testrun(v);
        testrun(0.0 < first_number(v));
        v = ov_value_free(v);
    }

    /* Overflow: JSON and TOML refuse it, a YAML plain scalar stays a
     * string */
    testrun(!ov_value_json_decode("1e400"));
    testrun(!ov_value_toml_decode("x = 1e400"));

    v = ov_value_yaml_decode("1e400");
    testrun(ov_value_is_string(v));
    testrun(0 == strcmp("1e400", ov_value_get_string(v)));
    v = ov_value_free(v);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_table_header_errors(void) {

    /* The error message names the table: the name must still be valid
     * when it is reported (was a use after free) */

    ov_value_error err = {0};

    const char *dup = "[server]\nport = 1\n[server]\nport = 2\n";
    testrun(!ov_value_toml_parse(dup, strlen(dup), ov_value_config_default(),
                                 &err));
    testrun(OV_VALUE_ERR_DUPLICATE_KEY == err.code);
    testrun(strstr(err.message, "[server]"));

    memset(&err, 0, sizeof(err));
    const char *aot = "peers = 1\n[[peers]]\nhost = \"a\"\n";
    testrun(!ov_value_toml_parse(aot, strlen(aot), ov_value_config_default(),
                                 &err));
    testrun(OV_VALUE_ERR_DUPLICATE_KEY == err.code);
    testrun(strstr(err.message, "[[peers]]"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_set_string_from_own_buffer(void) {

    /* The source may point into the current string (was a use after free
     * on heap -> SSO and an overlapping memcpy on heap reuse) */

    const char *long_text = "0123456789abcdefghijklmnopqrstuvwxyz";

    ov_value *v = ov_value_string(long_text);
    testrun(!(v->flags & OV_VALUE_FLAG_SSO));
    testrun(ov_value_set_string_len(v, ov_value_get_string(v) + 2, 5));
    testrun(0 == strcmp("23456", ov_value_get_string(v)));
    testrun(v->flags & OV_VALUE_FLAG_SSO);
    v = ov_value_free(v);

    v = ov_value_string(long_text);
    testrun(ov_value_set_string_len(v, ov_value_get_string(v) + 1, 30));
    testrun(0 == strcmp("123456789abcdefghijklmnopqrstu", ov_value_get_string(v)));
    v = ov_value_free(v);

    v = ov_value_string("abcdefghij");
    testrun(v->flags & OV_VALUE_FLAG_SSO);
    testrun(ov_value_set_string_len(v, ov_value_get_string(v) + 3, 7));
    testrun(0 == strcmp("defghij", ov_value_get_string(v)));
    testrun(ov_value_set_string(v, ov_value_get_string(v)));
    testrun(0 == strcmp("defghij", ov_value_get_string(v)));
    v = ov_value_free(v);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_replace_with_descendant(void) {

    /* o = {"a": {"b": {"c": 1}}}; o.a = o.a.b: the descendant must survive
     * the old value being freed (was a use after free) */
    ov_value *o = ov_value_json_decode("{\"a\":{\"b\":{\"c\":1},\"x\":[1,2]}}");
    testrun(o);
    ov_value *b = ov_value_object_get(ov_value_object_get(o, "a"), "b");
    testrun(b);
    testrun(ov_value_object_set(o, "a", b));
    testrun(ov_value_object_get(o, "a") == b);
    testrun(1 == ov_value_get_int(ov_value_object_get(b, "c")));
    char *json = ov_value_json_encode(o);
    testrun(0 == strcmp("{\"a\":{\"c\":1}}", json));
    free(json);
    o = ov_value_free(o);

    /* deeper, through arrays: a[0] = a[0][1].k */
    ov_value *a = ov_value_json_decode("[[0,{\"k\":[7,8]}],2]");
    testrun(a);
    ov_value *k = ov_value_object_get(
        ov_value_array_get(ov_value_array_get(a, 0), 1), "k");
    testrun(ov_value_array_set(a, 0, k));
    json = ov_value_json_encode(a);
    testrun(0 == strcmp("[[7,8],2]", json));
    free(json);
    a = ov_value_free(a);

    /* replacing with the same value keeps it */
    o = ov_value_json_decode("{\"a\":[1]}");
    ov_value *same = ov_value_object_get(o, "a");
    testrun(ov_value_object_set(o, "a", same));
    testrun(ov_value_object_get(o, "a") == same);
    o = ov_value_free(o);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_get_int_saturates(void) {

    struct {
        double in;
        int64_t out;
    } cases[] = {
        {1e300, INT64_MAX},
        {-1e300, INT64_MIN},
        {9223372036854775808.0, INT64_MAX},
        {-9223372036854775808.0, INT64_MIN},
        {9223372036854774784.0, 9223372036854774784LL},
        {1.9, 1},
        {-1.9, -1},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        ov_value *d = ov_value_double(cases[i].in);
        testrun(cases[i].out == ov_value_get_int(d));
        ov_value_free(d);
    }

    ov_value *nan = ov_value_double(NAN);
    testrun(0 == ov_value_get_int(nan));
    ov_value_free(nan);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static uint64_t fnv1a(const char *data, size_t len) {

    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint8_t)data[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static size_t max_probe_distance(const ov_value *obj) {

    size_t max = 0;
    uint32_t mask = obj->as.obj.index_mask;
    for (uint32_t s = 0; s <= mask; s++) {
        uint32_t e = obj->as.obj.index[s];
        if (OV_VALUE_HASH_EMPTY == e)
            continue;
        uint32_t home = (uint32_t)(obj->as.obj.entries[e].hash & mask);
        size_t d = (s - home) & mask;
        if (d > max)
            max = d;
    }
    return max;
}

static bool index_is_consistent(const ov_value *obj) {

    if (!obj->as.obj.index)
        return obj->size <= OV_VALUE_OBJ_HASH_THRESHOLD;

    size_t used = 0;
    for (uint32_t s = 0; s <= obj->as.obj.index_mask; s++) {
        if (OV_VALUE_HASH_EMPTY != obj->as.obj.index[s])
            used++;
    }
    if (used != obj->size)
        return false;

    for (uint32_t i = 0; i < obj->size; i++) {
        const OvValueEntry *e = &obj->as.obj.entries[i];
        if (obj_find_entry(obj, e->key, e->key_len, e->hash) != (int64_t)i)
            return false;
    }
    return true;
}

/* Removal from the end renumbers only the entries behind the key removed,
 * from the front all slots: index and order stay consistent either way */
int check_object_remove_orders(void) {

    const size_t count = 3000;

    for (int order = 0; order < 3; order++) {

        ov_value *obj = ov_value_object();
        testrun(obj);

        char key[32];
        for (size_t i = 0; i < count; i++) {
            snprintf(key, sizeof(key), "key%zu", i);
            testrun(ov_value_object_set(obj, key, ov_value_int((int64_t)i)));
        }

        for (size_t n = 0; n < count - 20; n++) {

            // 0: from the end, 1: from the front, 2: near the end
            size_t i = (0 == order)   ? count - 1 - n
                       : (1 == order) ? n
                                      : count - 21 - n;
            snprintf(key, sizeof(key), "key%zu", i);
            testrun(ov_value_object_del(obj, key));
            testrun(NULL == ov_value_object_get(obj, key));
            testrun(0 != (n % 211) || index_is_consistent(obj));
        }

        testrun(20 == ov_value_object_count(obj));
        testrun(index_is_consistent(obj));

        // the ones left, in the order they were added
        int64_t last = -1;
        for (uint32_t i = 0; i < obj->size; i++) {
            int64_t v = ov_value_get_int(obj->as.obj.entries[i].val);
            snprintf(key, sizeof(key), "key%" PRIi64, v);
            testrun(0 == strcmp(key, obj->as.obj.entries[i].key));
            testrun(v > last);
            testrun(obj->as.obj.entries[i].val == ov_value_object_get(obj, key));
            last = v;
        }

        testrun(NULL == ov_value_free(obj));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_object_hash_flooding(void) {

    /* Keys that all share the low 13 bits under the unkeyed FNV-1a hash
     * used before: with it every key landed in the same index slot and
     * inserts, lookups and removals degraded to linear scans */
    const size_t count = 2000;
    const uint64_t mask = (1u << 13) - 1u;
    char (*keys)[16] = calloc(count, sizeof(*keys));
    testrun(keys);

    size_t found = 0;
    for (uint32_t n = 0; found < count; n++) {
        char key[16];
        int len = snprintf(key, sizeof(key), "k%u", n);
        if (0 == (fnv1a(key, (size_t)len) & mask))
            memcpy(keys[found++], key, (size_t)len + 1);
    }

    ov_value *obj = ov_value_object();
    for (size_t i = 0; i < count; i++)
        testrun(ov_value_object_set(obj, keys[i], ov_value_int((int64_t)i)));

    testrun(count == ov_value_object_count(obj));
    testrun(index_is_consistent(obj));
    testrun(max_probe_distance(obj) < 64);

    for (size_t i = 0; i < count; i++)
        testrun((int64_t)i == ov_value_get_int(ov_value_object_get(obj, keys[i])));

    /* removal keeps index and insertion order consistent */
    for (size_t i = 0; i < count; i += 2)
        testrun(ov_value_object_del(obj, keys[i]));
    testrun(count / 2 == ov_value_object_count(obj));
    testrun(index_is_consistent(obj));
    for (size_t i = 0; i < count; i++) {
        ov_value *v = ov_value_object_get(obj, keys[i]);
        testrun((i % 2) ? (int64_t)i == ov_value_get_int(v) : NULL == v);
    }
    for (uint32_t i = 0; i < obj->size; i++)
        testrun(0 == strcmp(keys[2 * i + 1], obj->as.obj.entries[i].key));

    /* reinsert, then remove down to the flat representation */
    for (size_t i = 0; i < count; i += 2)
        testrun(ov_value_object_set(obj, keys[i], ov_value_int((int64_t)i)));
    testrun(index_is_consistent(obj));
    for (size_t i = 0; i < count - 3; i++) {
        testrun(ov_value_object_del(obj, keys[i]));
        testrun(0 != (i % 97) || index_is_consistent(obj));
    }
    testrun(3 == ov_value_object_count(obj));
    testrun(NULL == obj->as.obj.index);
    testrun(index_is_consistent(obj));
    testrun((int64_t)(count - 1) ==
            ov_value_get_int(ov_value_object_get(obj, keys[count - 1])));

    obj = ov_value_free(obj);
    free(keys);

    /* the hash key is random per process, not the fixed default */
    testrun(g_hash_k0 != 0x736f6d6570736575ULL ||
            g_hash_k1 != 0x646f72616e646f6dULL);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t failing_random_calls = 0;

static bool failing_random(uint8_t *buffer, size_t size) {

    UNUSED(buffer);
    UNUSED(size);

    ++failing_random_calls;
    return false;
}

static bool constant_random(uint8_t *buffer, size_t size) {

    uint64_t keys[2] = {0x736f6d6570736575ULL, 0x646f72616e646f6dULL};

    if (sizeof(keys) != size)
        return false;

    memcpy(buffer, keys, size);
    return true;
}

int test_hash_seed_without_random(void) {

    /* The random source fails: the hash key stayed the constant of the
     * source, known to whoever wants all keys in one slot. */

    (void)ov_value_hash("x", 1);

    uint64_t k0 = g_hash_k0;
    uint64_t k1 = g_hash_k1;

    g_hash_k0 = 0x736f6d6570736575ULL;
    g_hash_k1 = 0x646f72616e646f6dULL;

    failing_random_calls = 0;
    // the caller is told, to log it (once, for the process)
    testrun(!hash_seed_from(failing_random));

    // asked more than once before giving up
    testrun(1 < failing_random_calls);

    testrun((g_hash_k0 != 0x736f6d6570736575ULL) ||
            (g_hash_k1 != 0x646f72616e646f6dULL));
    testrun((0 != g_hash_k0) || (0 != g_hash_k1));

    // not the same each time
    uint64_t first0 = g_hash_k0;
    uint64_t first1 = g_hash_k1;

    hash_seed_from(failing_random);
    testrun((first0 != g_hash_k0) || (first1 != g_hash_k1));

    // a random source which delivers the constant of all things
    testrun(hash_seed_from(constant_random));
    testrun((g_hash_k0 != 0x736f6d6570736575ULL) ||
            (g_hash_k1 != 0x646f72616e646f6dULL));

    // objects of the other tests were hashed with the key of the process
    g_hash_k0 = k0;
    g_hash_k1 = k1;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_object_with_capacity_without_memory(void) {

    /* The entries are reserved, the index is not: nothing is left behind */

    const size_t capacity = 2 * OV_VALUE_OBJ_HASH_THRESHOLD;
    const long blocks = g_blocks;

    g_malloc_fails = true;
    ov_value *object = ov_value_object_with_capacity(capacity);
    g_malloc_fails = false;

    testrun(!object);
    testrun(blocks == g_blocks);

    object = ov_value_object_with_capacity(capacity);
    testrun(object);
    testrun(blocks < g_blocks);
    testrun(!ov_value_free(object));
    testrun(blocks == g_blocks);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_numbers_ignore_locale(void) {

    const char *locales[] = {"de_DE.UTF-8", "de_DE.utf8", "de_DE",
                             "fr_FR.UTF-8", "fr_FR.utf8", NULL};
    const char *used = NULL;
    for (size_t i = 0; locales[i] && !used; i++) {
        if (setlocale(LC_NUMERIC, locales[i]))
            used = locales[i];
    }

    if (!used) {
        return testrun_log_skipped("no locale with a decimal comma");
    }

    /* the locale is active: printf would write a comma */
    char probe[16];
    snprintf(probe, sizeof(probe), "%.1f", 1.5);
    testrun(0 == strcmp("1,5", probe));

    ov_value *v = ov_value_json_decode("[2.75,1e2]");
    testrun(v);
    testrun(2.75 == ov_value_get_double(ov_value_array_get(v, 0)));
    testrun(100.0 == ov_value_get_double(ov_value_array_get(v, 1)));
    char *s = ov_value_json_encode(v);
    testrun(0 == strcmp("[2.75,100]", s));
    free(s);
    v = ov_value_free(v);

    v = ov_value_yaml_decode("a: 2.5\n");
    testrun(v);
    testrun(2.5 == ov_value_get_double(ov_value_object_get(v, "a")));
    s = ov_value_yaml_encode(v);
    testrun(strstr(s, "2.5") && !strstr(s, "2,5"));
    free(s);
    v = ov_value_free(v);

    v = ov_value_toml_decode("a = 2.5\n");
    testrun(v);
    testrun(2.5 == ov_value_get_double(ov_value_object_get(v, "a")));
    s = ov_value_toml_encode(v);
    testrun(strstr(s, "2.5") && !strstr(s, "2,5"));
    free(s);
    v = ov_value_free(v);

    /* JSON with a decimal comma stays invalid */
    testrun(!ov_value_json_decode("[2,75.]"));

    setlocale(LC_NUMERIC, "C");
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static char *nested_json(size_t depth) {

    char *s = calloc(1, 2 * depth + 1);
    if (!s)
        return NULL;
    memset(s, '[', depth);
    memset(s + depth, ']', depth);
    return s;
}

int test_max_depth_is_clamped(void) {

    ov_value_config cfg = ov_value_config_default();
    cfg.limits.max_depth = SIZE_MAX;
    testrun(OV_VALUE_MAX_DEPTH_LIMIT ==
            ov_value_normalize_config(cfg).limits.max_depth);

    /* deeper than the clamp: refused, not a stack overflow */
    size_t deep = 1000000;
    char *s = nested_json(deep);
    testrun(s);
    ov_value_error err = {0};
    testrun(!ov_value_json_parse(s, 2 * deep, cfg, &err));
    testrun(OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);
    testrun(!ov_value_yaml_parse(s, 2 * deep, cfg, NULL));
    free(s);

    uint8_t *c = malloc(deep + 1);
    testrun(c);
    memset(c, 0x81, deep);
    c[deep] = 0;
    memset(&err, 0, sizeof(err));
    testrun(!ov_value_cbor_parse(c, deep + 1, cfg, NULL, &err));
    testrun(OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);
    free(c);

    /* the deepest accepted document can be encoded again */
    size_t max = 0;
    for (size_t d = OV_VALUE_MAX_DEPTH_LIMIT - 4;
         d <= OV_VALUE_MAX_DEPTH_LIMIT + 4; d++) {
        s = nested_json(d);
        ov_value *v = ov_value_json_parse(s, 2 * d, cfg, NULL);
        free(s);
        if (!v)
            continue;
        max = d;
        char *json = ov_value_json_encode(v);
        char *yaml = ov_value_yaml_encode_flow(v);
        uint8_t *cbor = NULL;
        size_t cbor_len = 0;
        testrun(json && yaml && ov_value_cbor_encode(v, &cbor, &cbor_len));
        free(json);
        free(yaml);
        free(cbor);
        ov_value_free(v);
    }
    testrun(max >= OV_VALUE_MAX_DEPTH_LIMIT - 1);
    testrun(max <= OV_VALUE_MAX_DEPTH_LIMIT);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static char *alias_bomb(size_t string_length, size_t levels) {

    size_t size = string_length + 64 + levels * 80;
    char *y = calloc(1, size);
    if (!y)
        return NULL;

    char *p = y;
    p += sprintf(p, "s: &l0 \"");
    memset(p, 'A', string_length);
    p += string_length;
    p += sprintf(p, "\"\n");
    for (size_t l = 1; l <= levels; l++) {
        p += sprintf(p, "l%zu: &l%zu [", l, l);
        for (size_t i = 0; i < 10; i++)
            p += sprintf(p, "%s*l%zu", i ? ", " : "", l - 1);
        p += sprintf(p, "]\n");
    }
    return y;
}

int test_yaml_alias_byte_budget(void) {

    /* 30 aliases and about 2000 nodes, far below those limits, but each
     * level copies the 100 kB string ten times more: 100 MB at level 3
     * (was unbounded) */
    char *y = alias_bomb(100000, 3);
    testrun(y);
    ov_value_error err = {0};
    testrun(!ov_value_yaml_parse(y, strlen(y), ov_value_config_default(),
                                 &err));
    testrun(OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);
    testrun(strstr(err.message, "bytes"));

    /* the budget is max_input_size */
    ov_value_config cfg = ov_value_config_default();
    cfg.limits.max_input_size = 4u * 1024u * 1024u;
    free(y);
    y = alias_bomb(100000, 2);
    memset(&err, 0, sizeof(err));
    testrun(!ov_value_yaml_parse(y, strlen(y), cfg, &err));
    testrun(OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);

    /* below the budget aliases still work */
    ov_value *v = ov_value_yaml_parse(y, strlen(y), ov_value_config_default(),
                                      &err);
    testrun(v);
    ov_value *l2 = ov_value_object_get(v, "l2");
    testrun(10 == ov_value_array_count(l2));
    testrun(100000 == ov_value_get_string_len(ov_value_array_get(
                          ov_value_array_get(l2, 9), 9)));
    v = ov_value_free(v);
    free(y);

    /* merge keys count as well */
    const char *merge = "base: &b {x: 1, y: 2}\nm: {<<: *b, z: 3}\n";
    v = ov_value_yaml_decode(merge);
    testrun(v);
    testrun(3 == ov_value_object_count(ov_value_object_get(v, "m")));
    v = ov_value_free(v);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Found by fuzz_roundtrip: a key "... u" at the start of a line is the end
 * of a YAML document */
static int test_yaml_document_marker_strings(void) {

    const char *texts[] = {"...", "---", "... u", "--- a", "...\tx"};

    for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) {

        ov_value *obj = ov_value_object();
        testrun(ov_value_object_set(obj, texts[i], ov_value_string(texts[i])));

        char *yaml = ov_value_yaml_encode(obj);
        testrun(yaml);
        ov_value *back = ov_value_yaml_parse(yaml, strlen(yaml),
                                             ov_value_config_default(), NULL);
        testrun(back);
        testrun(ov_value_equals(obj, back));

        free(yaml);
        back = ov_value_free(back);
        obj = ov_value_free(obj);
    }

    /* no marker: stays plain */
    ov_value *obj = ov_value_object();
    testrun(ov_value_object_set(obj, "k", ov_value_string("...a")));
    char *yaml = ov_value_yaml_encode(obj);
    testrun(0 == strcmp("k: ...a\n", yaml));
    free(yaml);
    obj = ov_value_free(obj);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* CBOR integer map keys become decimal text keys, one way only */
static int test_cbor_int_map_keys(void) {

    ov_value_config cfg = ov_value_config_default();
    cfg.options.allow_int_map_keys = true;
    ov_value_error err = {0};

    /* {1: "a", -2: "b", "c": 3} */
    const uint8_t map[] = {0xa3, 0x01, 0x61, 0x61, 0x21, 0x61,
                           0x62, 0x61, 0x63, 0x03};

    /* refused without the option */
    testrun(!ov_value_cbor_parse(map, sizeof(map), ov_value_config_default(),
                                 NULL, &err));
    testrun(OV_VALUE_ERR_SYNTAX == err.code);

    ov_value *v = ov_value_cbor_parse(map, sizeof(map), cfg, NULL, NULL);
    testrun(ov_value_is_object(v));
    testrun(3 == ov_value_object_count(v));
    testrun(0 == strcmp("a", ov_value_get_string(ov_value_object_get(v, "1"))));
    testrun(0 == strcmp("b", ov_value_get_string(ov_value_object_get(v, "-2"))));
    testrun(3 == ov_value_get_int(ov_value_object_get(v, "c")));

    /* encoded, the keys are text: decoded without the option */
    uint8_t *out = NULL;
    size_t out_len = 0;
    testrun(ov_value_cbor_encode(v, &out, &out_len));
    testrun(0x61 == out[1]); /* text string of 1 byte: "1" */
    ov_value *again = ov_value_cbor_decode(out, out_len);
    testrun(ov_value_equals(v, again));
    again = ov_value_free(again);
    free(out);
    v = ov_value_free(v);

    /* UINT64_MAX as a key stays exact as text */
    const uint8_t umax[] = {0xa1, 0x1b, 0xff, 0xff, 0xff, 0xff,
                            0xff, 0xff, 0xff, 0xff, 0x00};
    v = ov_value_cbor_parse(umax, sizeof(umax), cfg, NULL, NULL);
    testrun(ov_value_object_get(v, "18446744073709551615"));
    v = ov_value_free(v);

    /* below INT64_MIN refused */
    const uint8_t below[] = {0xa1, 0x3b, 0x80, 0, 0, 0, 0, 0, 0, 0, 0x00};
    memset(&err, 0, sizeof(err));
    testrun(!ov_value_cbor_parse(below, sizeof(below), cfg, NULL, &err));
    testrun(OV_VALUE_ERR_SYNTAX == err.code);

    /* the integer key 1 and the text key "1" are the same key */
    const uint8_t dup[] = {0xa2, 0x01, 0x00, 0x61, 0x31, 0x00};
    memset(&err, 0, sizeof(err));
    testrun(!ov_value_cbor_parse(dup, sizeof(dup), cfg, NULL, &err));
    testrun(OV_VALUE_ERR_DUPLICATE_KEY == err.code);

    /* other key types stay refused */
    const uint8_t bytes_key[] = {0xa1, 0x41, 0x01, 0x00};
    testrun(!ov_value_cbor_parse(bytes_key, sizeof(bytes_key), cfg, NULL,
                                 NULL));

    return testrun_log_success();
}

static int test_get_uint64(void) {

    uint64_t out = 99;

    /* NULL and non-numbers fail */
    testrun(!ov_value_get_uint64(NULL, UINT64_MAX, &out));
    ov_value *s = ov_value_string("123");
    testrun(!ov_value_get_uint64(s, UINT64_MAX, &out));
    testrun(!ov_value_get_uint64(s, UINT64_MAX, NULL));
    ov_value_free(s);

    /* Exact 64-bit integer path */
    ov_value *i_ok = ov_value_int(42);
    testrun(ov_value_get_uint64(i_ok, 100, &out) && 42 == out);
    testrun(!ov_value_get_uint64(i_ok, 41, &out));
    ov_value_free(i_ok);

    ov_value *i_neg = ov_value_int(-1);
    testrun(!ov_value_get_uint64(i_neg, UINT64_MAX, &out));
    ov_value_free(i_neg);

    ov_value *i_max = ov_value_int(INT64_MAX);
    testrun(ov_value_get_uint64(i_max, UINT64_MAX, &out) &&
            (uint64_t)INT64_MAX == out);
    ov_value_free(i_max);

    /* Double path: rejects NaN, Inf, negative, and 0x1p64 (UB boundary) */
    ov_value *d_ok = ov_value_double(1024.0);
    testrun(ov_value_get_uint64(d_ok, 1024, &out) && 1024 == out);
    testrun(!ov_value_get_uint64(d_ok, 1023, &out));
    ov_value_free(d_ok);

    ov_value *d_ub = ov_value_double(0x1p64);
    testrun(!ov_value_get_uint64(d_ub, UINT64_MAX, &out));
    ov_value_free(d_ub);

    ov_value *d_neg = ov_value_double(-0.5);
    testrun(!ov_value_get_uint64(d_neg, UINT64_MAX, &out));
    ov_value_free(d_neg);

    ov_value *d_nan = ov_value_double(NAN);
    testrun(!ov_value_get_uint64(d_nan, UINT64_MAX, &out));
    ov_value_free(d_nan);

    ov_value *d_inf = ov_value_double(INFINITY);
    testrun(!ov_value_get_uint64(d_inf, UINT64_MAX, &out));
    ov_value_free(d_inf);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_toml_and_yaml_depth_limit_regression(void) {

    ov_value_config cfg = ov_value_config_default();
    cfg.limits.max_depth = 4;
    ov_value_error err = {0};

    /* 1. TOML nested inline tables + dotted keys must not exceed max_depth */
    /* Depth 4: a(1) -> inline(2) -> c(3) -> inline(4) -> scalar e: allowed */
    const char *toml_ok = "a.b = { c.d = { e = 1 } }\n";
    ov_value *v = ov_value_toml_parse(toml_ok, strlen(toml_ok), cfg, &err);
    testrun(v);
    v = ov_value_free(v);

    /* Depth 5: a(1) -> inline(2) -> c(3) -> inline(4) -> e(5): rejected */
    const char *toml_bypass = "a.b = { c.d = { e.f = 1 } }\n";
    testrun(NULL ==
            ov_value_toml_parse(toml_bypass, strlen(toml_bypass), cfg, &err));
    testrun(OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);

    const char *toml_bypass2 = "a.b = { c.d = { e = { f = 1 } } }\n";
    testrun(NULL ==
            ov_value_toml_parse(toml_bypass2, strlen(toml_bypass2), cfg, &err));
    testrun(OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);

    /* Exceeds max_depth=4 via table header + dotted key + inline table:
     * a(1) -> b(2) -> c(3) -> d(4) -> inline(5) */
    const char *toml_hdr_bypass = "[a.b.c]\nd.e = { f = 1 }\n";
    testrun(NULL == ov_value_toml_parse(toml_hdr_bypass,
                                        strlen(toml_hdr_bypass), cfg, &err));
    testrun(OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);

    /* Exceeds max_depth=4 via [[aot]] header (a(1)->b(2)->c(3)->arr(4)->tbl(5)) */
    const char *toml_aot_bypass = "[[a.b.c.d]]\nx = 1\n";
    testrun(NULL == ov_value_toml_parse(toml_aot_bypass,
                                        strlen(toml_aot_bypass), cfg, &err));
    testrun(OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);

    /* Large nested inline-table + dotted-key attack under default limits
     * previously built depth 128*128 and overflowed the stack in seal_tree */
    {
        char big[4096];
        size_t pos = 0;
        pos += (size_t)snprintf(big + pos, sizeof(big) - pos, "r = ");
        for (int i = 0; i < 40; i++) {
            pos += (size_t)snprintf(big + pos, sizeof(big) - pos,
                                    "{ a.b.c.d.e = ");
        }
        pos += (size_t)snprintf(big + pos, sizeof(big) - pos, "1");
        for (int i = 0; i < 40; i++) {
            pos += (size_t)snprintf(big + pos, sizeof(big) - pos, " }");
        }
        ov_value_config def_cfg = ov_value_config_default();
        testrun(NULL == ov_value_toml_parse(big, pos, def_cfg, &err));
        testrun(OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);
    }

    /* 2. YAML alias expansion at p->depth == max_depth must not bypass depth
     * limit (previously remaining_depth == 0 was treated as unlimited) */
    const char *yaml_alias_bypass =
        "a: &a\n"
        "  x:\n"
        "    y: 1\n"
        "b:\n"
        "  c:\n"
        "    d:\n"
        "      e: *a\n";
    testrun(NULL == ov_value_yaml_parse(yaml_alias_bypass,
                                        strlen(yaml_alias_bypass), cfg, &err));
    testrun(OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);

    /* Empty container alias at max_depth must also be rejected */
    const char *yaml_empty_alias =
        "a: &a {}\n"
        "b:\n"
        "  c:\n"
        "    d:\n"
        "      e: *a\n";
    testrun(NULL == ov_value_yaml_parse(yaml_empty_alias,
                                        strlen(yaml_empty_alias), cfg, &err));
    testrun(OV_VALUE_ERR_LIMIT_EXCEEDED == err.code);

    /* Scalar alias at max_depth is still allowed */
    const char *yaml_scalar_alias =
        "a: &a 42\n"
        "b:\n"
        "  c:\n"
        "    d:\n"
        "      e: *a\n";
    v = ov_value_yaml_parse(yaml_scalar_alias, strlen(yaml_scalar_alias), cfg,
                            &err);
    testrun(v);
    testrun(42 == ov_value_get_int(ov_value_pointer_get(v, "/b/c/d/e")));
    v = ov_value_free(v);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      BOUNDARY AND ARGUMENT TESTS OF THE VALUE TREE API
 *
 *      ------------------------------------------------------------------------
 */

static ov_value *wide_array(size_t n) {

    ov_value *a = ov_value_array();
    for (size_t i = 0; a && i < n; i++) {
        ov_value *item = ov_value_int((int64_t)i);
        if (!ov_value_array_push(a, item)) {
            ov_value_free(item);
            return ov_value_free(a);
        }
    }
    return a;
}

static ov_value *wide_object(size_t n) {

    ov_value *o = ov_value_object();
    for (size_t i = 0; o && i < n; i++) {
        char key[32] = {0};
        snprintf(key, sizeof(key), "key%zu", i);
        ov_value *item = ov_value_int((int64_t)i);
        if (!ov_value_object_set(o, key, item)) {
            ov_value_free(item);
            return ov_value_free(o);
        }
    }
    return o;
}

/* depth nested arrays, the innermost one holds the integer 1 */
static ov_value *deep_array(size_t depth) {

    ov_value *cur = ov_value_array();
    ov_value *leaf = ov_value_int(1);
    if (!ov_value_array_push(cur, leaf)) {
        ov_value_free(leaf);
        return ov_value_free(cur);
    }
    for (size_t i = 1; cur && i < depth; i++) {
        ov_value *outer = ov_value_array();
        if (!ov_value_array_push(outer, cur)) {
            ov_value_free(outer);
            return ov_value_free(cur);
        }
        cur = outer;
    }
    return cur;
}

/*----------------------------------------------------------------------------*/

int test_constructor_size_limits(void) {

    const uint8_t byte = 1;
    size_t too_long = (size_t)UINT32_MAX + 1u;

    /* lengths are stored in 32 bit: anything longer is rejected before the
     * data is touched */
    testrun(NULL == ov_value_string_len("x", (size_t)UINT32_MAX));
    testrun(NULL == ov_value_string_len(NULL, 1));
    testrun(NULL == ov_value_bytes(&byte, too_long));
    testrun(NULL == ov_value_bytes(NULL, 1));
    testrun(NULL == ov_value_array_with_capacity(too_long));
    testrun(NULL == ov_value_object_with_capacity(too_long));
    testrun(NULL == ov_value_object_with_capacity((UINT32_MAX / 4u) + 1u));

    /* NULL without a length is an empty value */
    ov_value *s = ov_value_string_len(NULL, 0);
    testrun(s && ov_value_is_string(s));
    testrun(0 == ov_value_get_string_len(s));
    testrun(0 == strcmp("", ov_value_get_string(s)));
    s = ov_value_free(s);

    size_t len = 99;
    ov_value *b = ov_value_bytes(NULL, 0);
    testrun(b && ov_value_is_bytes(b));
    testrun(NULL == ov_value_get_bytes(b, &len));
    testrun(0 == len);
    b = ov_value_free(b);

    ov_value *a = ov_value_array_with_capacity(7);
    testrun(a && 7 == a->as.arr.cap && 0 == ov_value_array_count(a));
    a = ov_value_free(a);

    /* a preallocated object above the threshold comes with its index */
    ov_value *o = ov_value_object_with_capacity(8);
    testrun(o && 8 == o->as.obj.cap && NULL == o->as.obj.index);
    o = ov_value_free(o);
    o = ov_value_object_with_capacity(9);
    testrun(o && 9 == o->as.obj.cap && NULL != o->as.obj.index);
    testrun(31 == o->as.obj.index_mask);
    o = ov_value_free(o);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_clear_all_types(void) {

    char junk[sizeof(ov_value)] = {0};

    testrun(!ov_value_clear(NULL));
    testrun(!ov_value_clear(junk));

    ov_value *v = ov_value_null();
    testrun(ov_value_clear(v));
    testrun(ov_value_is_null(v));
    v = ov_value_free(v);

    v = ov_value_bool(true);
    testrun(ov_value_clear(v));
    testrun(ov_value_is_false(v));
    v = ov_value_free(v);

    v = ov_value_int(-42);
    testrun(ov_value_clear(v));
    testrun(ov_value_is_int(v) && 0 == ov_value_get_int(v));
    v = ov_value_free(v);

    v = ov_value_double(2.5);
    testrun(ov_value_clear(v));
    testrun(ov_value_is_double(v) && 0.0 == ov_value_get_double(v));
    v = ov_value_free(v);

    /* inline string */
    v = ov_value_string("short");
    testrun(ov_value_clear(v));
    testrun(ov_value_is_string(v) && 0 == ov_value_get_string_len(v));
    testrun(0 == strcmp("", ov_value_get_string(v)));
    v = ov_value_free(v);

    /* heap string returns to the inline representation */
    v = ov_value_string("a string that is longer than 23 characters");
    testrun(0 == (v->flags & OV_VALUE_FLAG_SSO));
    testrun(ov_value_clear(v));
    testrun(0 != (v->flags & OV_VALUE_FLAG_SSO));
    testrun(0 == ov_value_get_string_len(v));
    testrun(0 == strcmp("", ov_value_get_string(v)));
    testrun(ov_value_set_string(v, "again"));
    testrun(0 == strcmp("again", ov_value_get_string(v)));
    v = ov_value_free(v);

    const uint8_t raw[] = {1, 2, 3};
    size_t len = 99;
    v = ov_value_bytes(raw, sizeof(raw));
    testrun(ov_value_clear(v));
    testrun(ov_value_is_bytes(v));
    testrun(NULL == ov_value_get_bytes(v, &len));
    testrun(0 == len);
    v = ov_value_free(v);

    v = ov_value_json_decode("[1,[2,3],{\"a\":4}]");
    testrun(3 == ov_value_array_count(v));
    testrun(ov_value_clear(v));
    testrun(ov_value_is_array(v) && ov_value_array_is_empty(v));
    testrun(ov_value_array_push(v, ov_value_int(7)));
    char *json = ov_value_json_encode(v);
    testrun(0 == strcmp("[7]", json));
    free(json);
    v = ov_value_free(v);

    /* small object without index */
    v = ov_value_json_decode("{\"a\":1,\"b\":[2]}");
    testrun(NULL == v->as.obj.index);
    testrun(ov_value_clear(v));
    testrun(ov_value_is_object(v) && ov_value_object_is_empty(v));
    testrun(!ov_value_object_has(v, "a"));
    v = ov_value_free(v);

    /* indexed object: the index must be emptied too */
    v = wide_object(40);
    testrun(NULL != v->as.obj.index);
    testrun(ov_value_object_has(v, "key17"));
    testrun(ov_value_clear(v));
    testrun(0 == ov_value_object_count(v));
    for (size_t i = 0; i < 40; i++) {
        char key[32] = {0};
        snprintf(key, sizeof(key), "key%zu", i);
        testrun(!ov_value_object_has(v, key));
    }
    testrun(ov_value_object_set(v, "key17", ov_value_int(1717)));
    testrun(1 == ov_value_object_count(v));
    testrun(1717 == ov_value_get_int(ov_value_object_get(v, "key17")));
    testrun(!ov_value_object_has(v, "key18"));
    v = ov_value_free(v);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_data_size(void) {

    char junk[sizeof(ov_value)] = {0};

    testrun(0 == ov_value_data_size(NULL, SIZE_MAX));
    testrun(0 == ov_value_data_size((ov_value *)junk, SIZE_MAX));

    ov_value *v = ov_value_int(5);
    testrun(0 == ov_value_data_size(v, SIZE_MAX));
    v = ov_value_free(v);

    v = ov_value_string("12345");
    testrun(5 == ov_value_data_size(v, SIZE_MAX));
    v = ov_value_free(v);

    const uint8_t raw[] = {1, 2, 3};
    v = ov_value_bytes(raw, sizeof(raw));
    testrun(3 == ov_value_data_size(v, SIZE_MAX));
    v = ov_value_free(v);

    /* keys (1 + 2) + strings (3 + 4), numbers and null do not count */
    v = ov_value_json_decode("{\"a\":\"xyz\",\"bc\":[1,null,\"wxyz\",{}]}");
    testrun(10 == ov_value_data_size(v, SIZE_MAX));
    v = ov_value_free(v);

    /* wider than the inline stack, twice: 200 strings of 2 bytes */
    v = ov_value_array();
    for (size_t i = 0; i < 200; i++)
        testrun(ov_value_array_push(v, ov_value_string("ab")));
    testrun(400 == ov_value_data_size(v, SIZE_MAX));

    /* counting stops once the limit is exceeded */
    size_t limited = ov_value_data_size(v, 10);
    testrun(limited > 10);
    testrun(limited < 400);
    v = ov_value_free(v);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_clone_counted_limits(void) {

    char junk[sizeof(ov_value)] = {0};
    bool hit = true;
    size_t nodes = 0;

    testrun(NULL == ov_value_clone(NULL));
    testrun(NULL == ov_value_clone_counted((ov_value *)junk, &nodes, 10, 0,
                                           &hit));
    testrun(!hit);
    testrun(0 == nodes);

    /* every scalar type is cloned as an equal, distinct value */
    const uint8_t raw[] = {0, 1, 2, 0};
    ov_value *src = ov_value_array();
    testrun(ov_value_array_push(src, ov_value_null()));
    testrun(ov_value_array_push(src, ov_value_true()));
    testrun(ov_value_array_push(src, ov_value_int(INT64_MIN)));
    testrun(ov_value_array_push(src, ov_value_double(1.25)));
    testrun(ov_value_array_push(src, ov_value_string("inline")));
    testrun(ov_value_array_push(
        src, ov_value_string("a string that is longer than 23 characters")));
    testrun(ov_value_array_push(src, ov_value_bytes(raw, sizeof(raw))));
    testrun(ov_value_array_push(src, ov_value_array()));
    testrun(ov_value_array_push(src, wide_object(12)));

    nodes = 0;
    hit = true;
    ov_value *copy = ov_value_clone_counted(src, &nodes, 1000, 0, &hit);
    testrun(copy && copy != src);
    testrun(!hit);
    /* root + 9 children + 12 object members */
    testrun(22 == nodes);
    testrun(ov_value_equals(src, copy));
    testrun(ov_value_array_get(src, 6) != ov_value_array_get(copy, 6));
    size_t blen = 0;
    const uint8_t *bytes = ov_value_get_bytes(ov_value_array_get(copy, 6), &blen);
    testrun(sizeof(raw) == blen && 0 == memcmp(raw, bytes, blen));
    copy = ov_value_free(copy);

    /* exactly enough nodes */
    nodes = 0;
    copy = ov_value_clone_counted(src, &nodes, 22, 0, &hit);
    testrun(copy && !hit && 22 == nodes);
    copy = ov_value_free(copy);

    /* one node short: fails while descending */
    nodes = 0;
    hit = false;
    testrun(NULL == ov_value_clone_counted(src, &nodes, 21, 0, &hit));
    testrun(hit);
    testrun(21 == nodes);

    /* same without the optional flag */
    nodes = 0;
    testrun(NULL == ov_value_clone_counted(src, &nodes, 21, 0, NULL));
    testrun(21 == nodes);

    /* budget used up before the root */
    nodes = 5;
    hit = false;
    testrun(NULL == ov_value_clone_counted(src, &nodes, 5, 0, &hit));
    testrun(hit);
    testrun(5 == nodes);
    testrun(NULL == ov_value_clone_counted(src, &nodes, 5, 0, NULL));

    /* a scalar root counts as one node */
    ov_value *one = ov_value_int(1);
    nodes = 0;
    copy = ov_value_clone_counted(one, &nodes, 1, 1, &hit);
    testrun(copy && !hit && 1 == nodes && 1 == ov_value_get_int(copy));
    copy = ov_value_free(copy);
    hit = false;
    testrun(NULL == ov_value_clone_counted(one, &nodes, 1, 1, &hit));
    testrun(hit);
    one = ov_value_free(one);

    /* max_nodes 0: no node limit, counter untouched */
    nodes = 3;
    copy = ov_value_clone_counted(src, &nodes, 0, 0, &hit);
    testrun(copy && 3 == nodes);
    copy = ov_value_free(copy);

    /* depth: src is 2 levels deep (root -> array / object) */
    hit = true;
    copy = ov_value_clone_counted(src, NULL, 0, 2, &hit);
    testrun(copy && !hit);
    copy = ov_value_free(copy);
    hit = false;
    testrun(NULL == ov_value_clone_counted(src, NULL, 0, 1, &hit));
    testrun(hit);
    testrun(NULL == ov_value_clone_counted(src, NULL, 0, 1, NULL));
    src = ov_value_free(src);

    /* deeper than the inline frame stack, twice */
    src = deep_array(140);
    testrun(src);
    copy = ov_value_clone(src);
    testrun(copy);
    testrun(ov_value_equals(src, copy));
    ov_value *cur = copy;
    size_t depth = 0;
    while (ov_value_is_array(cur)) {
        testrun(1 == ov_value_array_count(cur));
        cur = ov_value_array_get(cur, 0);
        depth++;
    }
    testrun(140 == depth);
    testrun(1 == ov_value_get_int(cur));
    copy = ov_value_free(copy);

    hit = true;
    copy = ov_value_clone_counted(src, NULL, 0, 140, &hit);
    testrun(copy && !hit);
    copy = ov_value_free(copy);
    hit = false;
    testrun(NULL == ov_value_clone_counted(src, NULL, 0, 139, &hit));
    testrun(hit);
    src = ov_value_free(src);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_copy_replaces_destination(void) {

    char junk[sizeof(ov_value)] = {0};
    void *dest = NULL;

    ov_value *src = ov_value_json_decode("{\"a\":[1,2]}");
    testrun(src);

    testrun(NULL == ov_value_copy(NULL, src));
    testrun(NULL == ov_value_copy(&dest, NULL));
    testrun(NULL == ov_value_copy(&dest, junk));
    testrun(NULL == dest);

    void *result = ov_value_copy(&dest, src);
    testrun(result && result == dest);
    testrun(dest && dest != src);
    testrun(ov_value_equals(src, dest));

    /* an existing destination is released and replaced */
    ov_value *other = ov_value_string("other");
    void *first = dest;
    result = ov_value_copy(&dest, other);
    testrun(result && result == dest);
    testrun(dest != other);
    testrun(ov_value_is_string(dest));
    testrun(0 == strcmp("other", ov_value_get_string(dest)));
    testrun(!ov_value_equals(src, dest));
    (void)first;

    dest = ov_value_free(dest);
    other = ov_value_free(other);
    src = ov_value_free(src);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool json_equal(const char *a, const char *b) {

    ov_value *va = ov_value_json_decode(a);
    ov_value *vb = ov_value_json_decode(b);
    bool decoded = (NULL != va) && (NULL != vb);
    bool eq = ov_value_equals(va, vb);
    bool eq_reverse = ov_value_equals(vb, va);
    ov_value_free(va);
    ov_value_free(vb);
    return decoded && eq && eq_reverse;
}

static bool json_differ(const char *a, const char *b) {

    ov_value *va = ov_value_json_decode(a);
    ov_value *vb = ov_value_json_decode(b);
    bool decoded = (NULL != va) && (NULL != vb);
    bool eq = ov_value_equals(va, vb);
    bool eq_reverse = ov_value_equals(vb, va);
    ov_value_free(va);
    ov_value_free(vb);
    return decoded && !eq && !eq_reverse;
}

static bool numbers_equal(ov_value *a, ov_value *b) {

    bool eq = ov_value_equals(a, b);
    bool eq_reverse = ov_value_equals(b, a);
    ov_value_free(a);
    ov_value_free(b);
    /* a contradiction between both directions counts as "not equal" in the
     * positive checks and is caught by numbers_differ in the negative ones */
    return eq && eq_reverse;
}

static bool numbers_differ(ov_value *a, ov_value *b) {

    bool eq = ov_value_equals(a, b);
    bool eq_reverse = ov_value_equals(b, a);
    ov_value_free(a);
    ov_value_free(b);
    return !eq && !eq_reverse;
}

int test_equals(void) {

    char junk[sizeof(ov_value)] = {0};

    ov_value *v = ov_value_int(1);
    testrun(ov_value_equals(NULL, NULL));
    testrun(ov_value_equals(v, v));
    testrun(!ov_value_equals(v, NULL));
    testrun(!ov_value_equals(NULL, v));
    testrun(!ov_value_equals(v, (ov_value *)junk));
    testrun(!ov_value_equals((ov_value *)junk, v));
    v = ov_value_free(v);

    /* integers */
    testrun(numbers_equal(ov_value_int(5), ov_value_int(5)));
    testrun(numbers_differ(ov_value_int(5), ov_value_int(6)));

    /* integer against double: equal only if the double is that integer */
    testrun(numbers_equal(ov_value_int(5), ov_value_double(5.0)));
    testrun(numbers_differ(ov_value_int(5), ov_value_double(6.0)));
    testrun(numbers_differ(ov_value_int(5), ov_value_double(5.5)));
    testrun(numbers_differ(ov_value_int(0), ov_value_double(NAN)));
    testrun(numbers_differ(ov_value_int(0), ov_value_double(INFINITY)));
    testrun(numbers_differ(ov_value_int(0), ov_value_double(-INFINITY)));
    testrun(numbers_differ(ov_value_int(INT64_MAX),
                           ov_value_double(9223372036854775808.0)));
    testrun(numbers_differ(ov_value_int(INT64_MIN), ov_value_double(-1e300)));
    testrun(numbers_equal(ov_value_int(INT64_MIN),
                          ov_value_double(-9223372036854775808.0)));
    testrun(numbers_equal(ov_value_int(0), ov_value_double(-0.0)));

    /* doubles: NaN equals NaN here, unlike IEEE comparison */
    testrun(numbers_equal(ov_value_double(1.5), ov_value_double(1.5)));
    testrun(numbers_differ(ov_value_double(1.5), ov_value_double(1.25)));
    testrun(numbers_equal(ov_value_double(NAN), ov_value_double(NAN)));
    testrun(numbers_differ(ov_value_double(NAN), ov_value_double(1.0)));
    testrun(numbers_equal(ov_value_double(INFINITY), ov_value_double(INFINITY)));
    testrun(numbers_differ(ov_value_double(INFINITY),
                           ov_value_double(-INFINITY)));

    /* a number never equals another type */
    testrun(numbers_differ(ov_value_int(1), ov_value_string("1")));
    testrun(numbers_differ(ov_value_int(1), ov_value_true()));
    testrun(numbers_differ(ov_value_double(0.0), ov_value_null()));

    /* scalars */
    testrun(json_equal("null", "null"));
    testrun(json_differ("null", "false"));
    testrun(json_equal("true", "true"));
    testrun(json_differ("true", "false"));
    testrun(json_equal("\"\"", "\"\""));
    testrun(json_equal("\"abc\"", "\"abc\""));
    testrun(json_differ("\"abc\"", "\"abd\""));
    testrun(json_differ("\"abc\"", "\"abcd\""));
    testrun(json_differ("\"abc\"", "[\"abc\"]"));
    /* inline against heap representation, same and different content */
    testrun(json_equal("\"a string that is longer than 23 characters\"",
                       "\"a string that is longer than 23 characters\""));
    testrun(json_differ("\"a string that is longer than 23 characters\"",
                        "\"a string that is longer than 23 characterS\""));

    /* bytes */
    const uint8_t b1[] = {1, 2, 3};
    const uint8_t b2[] = {1, 2, 4};
    testrun(numbers_equal(ov_value_bytes(b1, 3), ov_value_bytes(b1, 3)));
    testrun(numbers_differ(ov_value_bytes(b1, 3), ov_value_bytes(b2, 3)));
    testrun(numbers_differ(ov_value_bytes(b1, 3), ov_value_bytes(b1, 2)));
    testrun(numbers_equal(ov_value_bytes(NULL, 0), ov_value_bytes(NULL, 0)));
    testrun(numbers_differ(ov_value_bytes(b1, 3), ov_value_string("abc")));

    /* arrays: order matters */
    testrun(json_equal("[]", "[]"));
    testrun(json_equal("[1,[2,\"x\"],{\"a\":null}]",
                       "[1,[2,\"x\"],{\"a\":null}]"));
    testrun(json_differ("[1,2]", "[2,1]"));
    testrun(json_differ("[1,2]", "[1,2,3]"));
    testrun(json_differ("[1,[2,\"x\"]]", "[1,[2,\"y\"]]"));
    testrun(json_differ("[]", "{}"));
    testrun(json_equal("[1,2.0]", "[1.0,2]"));

    /* objects: order does not matter */
    testrun(json_equal("{}", "{}"));
    testrun(json_equal("{\"a\":1,\"b\":[true],\"\":\"\"}",
                       "{\"\":\"\",\"b\":[true],\"a\":1}"));
    testrun(json_differ("{\"a\":1,\"b\":2}", "{\"a\":1}"));
    testrun(json_differ("{\"a\":1,\"b\":2}", "{\"a\":1,\"c\":2}"));
    testrun(json_differ("{\"a\":1,\"b\":2}", "{\"a\":1,\"b\":3}"));
    testrun(json_differ("{\"a\":{\"b\":{\"c\":1}}}",
                        "{\"a\":{\"b\":{\"c\":true}}}"));
    testrun(json_differ("{\"a\":1}", "{\"ab\":1}"));

    /* wider than the inline pair stack */
    ov_value *a = wide_array(100);
    ov_value *b = wide_array(100);
    testrun(ov_value_equals(a, b));
    testrun(ov_value_set_int(ov_value_array_get(b, 0), 1000));
    testrun(!ov_value_equals(a, b));
    a = ov_value_free(a);
    b = ov_value_free(b);

    a = wide_object(100);
    b = wide_object(100);
    testrun(ov_value_equals(a, b));
    testrun(ov_value_set_int(ov_value_object_get(b, "key99"), 1000));
    testrun(!ov_value_equals(a, b));
    testrun(ov_value_set_int(ov_value_object_get(b, "key99"), 99));
    testrun(ov_value_equals(a, b));
    /* same count, one key differs */
    testrun(ov_value_object_del(b, "key50"));
    testrun(ov_value_object_set(b, "other", ov_value_int(50)));
    testrun(100 == ov_value_object_count(b));
    testrun(!ov_value_equals(a, b));
    testrun(!ov_value_equals(b, a));
    a = ov_value_free(a);
    b = ov_value_free(b);

    /* the pair stack grows a second time while it is already on the heap */
    a = ov_value_array();
    b = ov_value_array();
    testrun(ov_value_array_push(a, wide_array(200)));
    testrun(ov_value_array_push(a, wide_object(100)));
    testrun(ov_value_array_push(b, wide_array(200)));
    testrun(ov_value_array_push(b, wide_object(100)));
    testrun(ov_value_equals(a, b));
    testrun(ov_value_set_int(
        ov_value_array_get(ov_value_array_get(b, 0), 199), -1));
    testrun(!ov_value_equals(a, b));
    a = ov_value_free(a);
    b = ov_value_free(b);

    a = ov_value_array();
    b = ov_value_array();
    testrun(ov_value_array_push(a, wide_object(200)));
    testrun(ov_value_array_push(a, wide_array(100)));
    testrun(ov_value_array_push(b, wide_object(200)));
    testrun(ov_value_array_push(b, wide_array(100)));
    testrun(ov_value_equals(a, b));
    testrun(ov_value_set_int(
        ov_value_object_get(ov_value_array_get(b, 0), "key0"), -1));
    testrun(!ov_value_equals(a, b));
    a = ov_value_free(a);
    b = ov_value_free(b);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_scalar_accessor_arguments(void) {

    char junk[sizeof(ov_value)] = {0};
    ov_value *not_a_value = (ov_value *)junk;

    ov_value *s = ov_value_string("12");
    ov_value *i = ov_value_int(12);
    ov_value *d = ov_value_double(12.75);
    ov_value *b = ov_value_bool(true);
    const uint8_t raw[] = {9, 8, 7};
    ov_value *y = ov_value_bytes(raw, sizeof(raw));

    testrun(OV_VALUE_INVALID == ov_value_get_type(NULL));
    testrun(OV_VALUE_INVALID == ov_value_get_type(not_a_value));
    testrun(NULL == ov_value_cast(NULL));
    testrun(NULL == ov_value_cast(junk));
    testrun(s == ov_value_cast(s));

    /* get_int: integral part of finite doubles, 0 for everything else */
    testrun(0 == ov_value_get_int(NULL));
    testrun(0 == ov_value_get_int(s));
    testrun(0 == ov_value_get_int(b));
    testrun(12 == ov_value_get_int(d));
    testrun(ov_value_set_double(d, NAN));
    testrun(0 == ov_value_get_int(d));
    testrun(ov_value_set_double(d, INFINITY));
    testrun(0 == ov_value_get_int(d));
    testrun(ov_value_set_double(d, -INFINITY));
    testrun(0 == ov_value_get_int(d));
    testrun(ov_value_set_double(d, -3.99));
    testrun(-3 == ov_value_get_int(d));

    testrun(0.0 == ov_value_get_number(NULL));
    testrun(0.0 == ov_value_get_number(s));
    testrun(12.0 == ov_value_get_number(i));
    testrun(-3.99 == ov_value_get_double(d));

    /* get_uint64 */
    uint64_t u = 77;
    testrun(!ov_value_get_uint64(NULL, UINT64_MAX, &u));
    testrun(!ov_value_get_uint64(i, UINT64_MAX, NULL));
    testrun(!ov_value_get_uint64(s, UINT64_MAX, &u));
    testrun(!ov_value_get_uint64(d, UINT64_MAX, &u));
    testrun(ov_value_set_double(d, NAN));
    testrun(!ov_value_get_uint64(d, UINT64_MAX, &u));
    testrun(ov_value_set_double(d, INFINITY));
    testrun(!ov_value_get_uint64(d, UINT64_MAX, &u));
    testrun(ov_value_set_double(d, 0x1p64));
    testrun(!ov_value_get_uint64(d, UINT64_MAX, &u));
    testrun(77 == u);
    testrun(ov_value_set_double(d, 0x1p63));
    testrun(ov_value_get_uint64(d, UINT64_MAX, &u));
    testrun(0x8000000000000000ULL == u);
    testrun(!ov_value_get_uint64(d, 1000, &u));
    // a fraction is no integer: not cut to one
    u = 77;
    testrun(ov_value_set_double(d, 1000.9));
    testrun(!ov_value_get_uint64(d, 1000, &u));
    testrun(!ov_value_get_uint64(d, UINT64_MAX, &u));
    testrun(ov_value_set_double(d, 0.5));
    testrun(!ov_value_get_uint64(d, UINT64_MAX, &u));
    testrun(77 == u);
    testrun(ov_value_set_double(d, 1000.0));
    testrun(ov_value_get_uint64(d, 1000, &u));
    testrun(1000 == u);
    testrun(ov_value_set_double(d, 0.0));
    testrun(ov_value_get_uint64(d, 1000, &u));
    testrun(0 == u);
    testrun(ov_value_set_double(d, 1000.0));
    testrun(ov_value_get_uint64(i, 12, &u));
    testrun(12 == u);
    testrun(!ov_value_get_uint64(i, 11, &u));
    testrun(ov_value_set_int(i, -1));
    testrun(!ov_value_get_uint64(i, UINT64_MAX, &u));
    testrun(12 == u);

    /* typed getters on the wrong type */
    size_t len = 99;
    testrun(!ov_value_get_bool(i));
    testrun(!ov_value_get_bool(NULL));
    testrun(ov_value_get_bool(b));
    testrun(NULL == ov_value_get_string(i));
    testrun(NULL == ov_value_get_string(NULL));
    testrun(0 == ov_value_get_string_len(i));
    testrun(NULL == ov_value_get_bytes(s, &len));
    testrun(0 == len);
    testrun(NULL == ov_value_get_bytes(s, NULL));
    testrun(NULL == ov_value_get_bytes(NULL, NULL));
    const uint8_t *got = ov_value_get_bytes(y, NULL);
    testrun(got && 0 == memcmp(raw, got, sizeof(raw)));
    got = ov_value_get_bytes(y, &len);
    testrun(got && 3 == len);

    testrun(ov_value_is_true(b) && !ov_value_is_false(b));
    testrun(!ov_value_is_true(i) && !ov_value_is_false(i));
    testrun(!ov_value_is_true(NULL) && !ov_value_is_false(NULL));

    /* typed setters refuse other types and leave them unchanged */
    testrun(!ov_value_set_bool(i, true));
    testrun(!ov_value_set_bool(NULL, true));
    testrun(ov_value_set_bool(b, false));
    testrun(ov_value_is_false(b));
    testrun(!ov_value_set_int(d, 1));
    testrun(!ov_value_set_int(NULL, 1));
    testrun(!ov_value_set_double(i, 1.0));
    testrun(!ov_value_set_double(NULL, 1.0));
    testrun(-1 == ov_value_get_int(i));
    testrun(!ov_value_set_string(i, "x"));
    testrun(!ov_value_set_string(NULL, "x"));
    testrun(!ov_value_set_string_len(i, "x", 1));
    testrun(!ov_value_set_bytes(s, raw, 1));
    testrun(!ov_value_set_bytes(NULL, raw, 1));
    testrun(0 == strcmp("12", ov_value_get_string(s)));

    /* set_string_len */
    testrun(!ov_value_set_string_len(s, NULL, 1));
    testrun(!ov_value_set_string_len(s, "x", (size_t)UINT32_MAX));
    testrun(0 == strcmp("12", ov_value_get_string(s)));
    testrun(ov_value_set_string_len(s, NULL, 0));
    testrun(0 == ov_value_get_string_len(s));
    testrun(ov_value_set_string(s, NULL));
    testrun(0 == strcmp("", ov_value_get_string(s)));
    testrun(ov_value_set_string_len(s, "abcdef", 3));
    testrun(3 == ov_value_get_string_len(s));
    testrun(0 == strcmp("abc", ov_value_get_string(s)));

    /* heap string: a shorter (but not inline) string reuses the buffer,
     * a longer one gets a new buffer */
    const char *s40 = "0123456789012345678901234567890123456789";
    const char *s30 = "abcdefghijklmnopqrstuvwxyzABCD";
    const char *s60 =
        "012345678901234567890123456789012345678901234567890123456789";
    testrun(ov_value_set_string(s, s40));
    testrun(0 == (s->flags & OV_VALUE_FLAG_SSO));
    testrun(41 == s->as.heap.cap);
    uint8_t *buffer = s->as.heap.data;
    testrun(ov_value_set_string(s, s30));
    testrun(buffer == s->as.heap.data);
    testrun(41 == s->as.heap.cap);
    testrun(30 == ov_value_get_string_len(s));
    testrun(0 == strcmp(s30, ov_value_get_string(s)));
    /* exactly the capacity is not enough (terminator) */
    testrun(ov_value_set_string_len(s, s60, 41));
    testrun(42 == s->as.heap.cap);
    testrun(41 == ov_value_get_string_len(s));
    testrun(0 == strncmp(s60, ov_value_get_string(s), 41));
    testrun('\0' == ov_value_get_string(s)[41]);
    testrun(ov_value_set_string(s, s60));
    testrun(61 == s->as.heap.cap);
    testrun(0 == strcmp(s60, ov_value_get_string(s)));
    /* embedded NUL is kept */
    testrun(ov_value_set_string_len(s, "a\0b", 3));
    testrun(3 == ov_value_get_string_len(s));
    testrun(0 == memcmp("a\0b", ov_value_get_string(s), 4));

    /* set_bytes */
    const uint8_t more[] = {1, 2, 3, 4, 5};
    testrun(!ov_value_set_bytes(y, NULL, 1));
    testrun(!ov_value_set_bytes(y, more, (size_t)UINT32_MAX + 1u));
    got = ov_value_get_bytes(y, &len);
    testrun(3 == len && 0 == memcmp(raw, got, 3));
    testrun(ov_value_set_bytes(y, more, sizeof(more)));
    got = ov_value_get_bytes(y, &len);
    testrun(5 == len && got != more && 0 == memcmp(more, got, 5));
    testrun(ov_value_set_bytes(y, more, 0));
    testrun(NULL == ov_value_get_bytes(y, &len));
    testrun(0 == len);
    testrun(ov_value_set_bytes(y, NULL, 0));
    testrun(NULL == ov_value_get_bytes(y, &len));
    testrun(ov_value_set_bytes(y, raw, 2));
    got = ov_value_get_bytes(y, &len);
    testrun(2 == len && 0 == memcmp(raw, got, 2));

    s = ov_value_free(s);
    i = ov_value_free(i);
    d = ov_value_free(d);
    b = ov_value_free(b);
    y = ov_value_free(y);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct visit_log {
    size_t calls;
    size_t stop_after;
    int64_t sum;
    char keys[64];
};

static bool visit_item(size_t index, ov_value *item, void *userdata) {

    struct visit_log *log = userdata;
    if (index != log->calls)
        return false;
    log->calls++;
    log->sum += ov_value_get_int(item);
    return log->calls != log->stop_after;
}

static bool visit_member(const char *key, ov_value *value, void *userdata) {

    struct visit_log *log = userdata;
    log->calls++;
    log->sum += ov_value_get_int(value);
    strncat(log->keys, key, sizeof(log->keys) - strlen(log->keys) - 1);
    return log->calls != log->stop_after;
}

static bool json_is(const ov_value *v, const char *expected) {

    char *json = ov_value_json_encode(v);
    bool same = json && (0 == strcmp(json, expected));
    free(json);
    return same;
}

int test_array_api_arguments(void) {

    char junk[sizeof(ov_value)] = {0};
    ov_value *not_a_value = (ov_value *)junk;

    ov_value *a = ov_value_array();
    ov_value *o = ov_value_object();
    ov_value *x = ov_value_int(99);

    testrun(0 == ov_value_array_count(NULL));
    testrun(0 == ov_value_array_count(o));
    testrun(ov_value_array_is_empty(NULL));
    testrun(ov_value_array_is_empty(o));
    testrun(ov_value_array_is_empty(a));

    /* reserve */
    testrun(!ov_value_array_reserve(NULL, 4));
    testrun(!ov_value_array_reserve(o, 4));
    testrun(!ov_value_array_reserve(a, (size_t)UINT32_MAX + 1u));
    testrun(0 == a->as.arr.cap);
    testrun(ov_value_array_reserve(a, 0));
    testrun(0 == a->as.arr.cap);
    testrun(ov_value_array_reserve(a, 10));
    testrun(10 == a->as.arr.cap);
    testrun(ov_value_array_reserve(a, 5));
    testrun(10 == a->as.arr.cap);
    testrun(0 == ov_value_array_count(a));
    a = ov_value_free(a);
    a = ov_value_array();

    /* push */
    testrun(!ov_value_array_push(NULL, x));
    testrun(!ov_value_array_push(o, x));
    testrun(!ov_value_array_push(a, NULL));
    testrun(!ov_value_array_push(a, not_a_value));
    testrun(!ov_value_array_push(a, a));
    testrun(0 == ov_value_array_count(a));

    /* pop */
    testrun(NULL == ov_value_array_pop(NULL));
    testrun(NULL == ov_value_array_pop(o));
    testrun(NULL == ov_value_array_pop(a));

    /* insert into an array without storage, at the front until it grows */
    testrun(!ov_value_array_insert(NULL, 0, x));
    testrun(!ov_value_array_insert(o, 0, x));
    testrun(!ov_value_array_insert(a, 0, NULL));
    testrun(!ov_value_array_insert(a, 0, not_a_value));
    testrun(!ov_value_array_insert(a, 0, a));
    testrun(!ov_value_array_insert(a, 1, x));
    testrun(0 == ov_value_array_count(a));
    for (int64_t i = 0; i < 6; i++)
        testrun(ov_value_array_insert(a, 0, ov_value_int(i)));
    testrun(8 == a->as.arr.cap);
    testrun(json_is(a, "[5,4,3,2,1,0]"));
    /* in the middle, at the end, behind the end */
    testrun(ov_value_array_insert(a, 3, ov_value_int(30)));
    testrun(ov_value_array_insert(a, 7, ov_value_int(70)));
    testrun(json_is(a, "[5,4,3,30,2,1,0,70]"));
    testrun(!ov_value_array_insert(a, 9, x));
    testrun(8 == ov_value_array_count(a));
    /* full again: appending by insert grows */
    testrun(ov_value_array_insert(a, 8, ov_value_int(80)));
    testrun(16 == a->as.arr.cap);
    testrun(json_is(a, "[5,4,3,30,2,1,0,70,80]"));

    /* get */
    testrun(NULL == ov_value_array_get(NULL, 0));
    testrun(NULL == ov_value_array_get(o, 0));
    testrun(NULL == ov_value_array_get(a, 9));
    testrun(80 == ov_value_get_int(ov_value_array_get(a, 8)));

    /* set */
    testrun(!ov_value_array_set(NULL, 0, x));
    testrun(!ov_value_array_set(o, 0, x));
    testrun(!ov_value_array_set(a, 0, NULL));
    testrun(!ov_value_array_set(a, 0, not_a_value));
    testrun(!ov_value_array_set(a, 0, a));
    testrun(!ov_value_array_set(a, 9, x));
    testrun(json_is(a, "[5,4,3,30,2,1,0,70,80]"));
    testrun(ov_value_array_set(a, 8, x));
    testrun(x == ov_value_array_get(a, 8));
    testrun(json_is(a, "[5,4,3,30,2,1,0,70,99]"));

    /* remove: first, middle, last, out of range */
    testrun(NULL == ov_value_array_remove(NULL, 0));
    testrun(NULL == ov_value_array_remove(o, 0));
    testrun(NULL == ov_value_array_remove(a, 9));
    ov_value *removed = ov_value_array_remove(a, 0);
    testrun(5 == ov_value_get_int(removed));
    removed = ov_value_free(removed);
    removed = ov_value_array_remove(a, 2);
    testrun(30 == ov_value_get_int(removed));
    removed = ov_value_free(removed);
    removed = ov_value_array_remove(a, 6);
    testrun(removed == x);
    testrun(json_is(a, "[4,3,2,1,0,70]"));
    removed = ov_value_array_pop(a);
    testrun(70 == ov_value_get_int(removed));
    removed = ov_value_free(removed);

    /* del */
    testrun(!ov_value_array_del(NULL, 0));
    testrun(!ov_value_array_del(a, 5));
    testrun(ov_value_array_del(a, 1));
    testrun(json_is(a, "[4,2,1,0]"));

    /* for_each: in order, stops when the callback returns false */
    struct visit_log log = {0};
    testrun(!ov_value_array_for_each(NULL, &log, visit_item));
    testrun(!ov_value_array_for_each(o, &log, visit_item));
    testrun(!ov_value_array_for_each(a, &log, NULL));
    testrun(0 == log.calls);
    testrun(ov_value_array_for_each(a, &log, visit_item));
    testrun(4 == log.calls && 7 == log.sum);
    log = (struct visit_log){.stop_after = 2};
    testrun(!ov_value_array_for_each(a, &log, visit_item));
    testrun(2 == log.calls && 6 == log.sum);
    /* nothing to visit: success without a call */
    log = (struct visit_log){0};
    ov_value *empty = ov_value_array();
    testrun(ov_value_array_for_each(empty, &log, visit_item));
    testrun(0 == log.calls);
    empty = ov_value_free(empty);

    a = ov_value_free(a);
    o = ov_value_free(o);
    x = ov_value_free(x);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_object_api_arguments(void) {

    char junk[sizeof(ov_value)] = {0};
    ov_value *not_a_value = (ov_value *)junk;

    ov_value *a = ov_value_array();
    ov_value *o = ov_value_object();
    ov_value *x = ov_value_int(99);

    testrun(0 == ov_value_object_count(NULL));
    testrun(0 == ov_value_object_count(a));
    testrun(ov_value_object_is_empty(NULL));
    testrun(ov_value_object_is_empty(a));
    testrun(ov_value_object_is_empty(o));

    /* reserve */
    testrun(!ov_value_object_reserve(NULL, 4));
    testrun(!ov_value_object_reserve(a, 4));
    testrun(!ov_value_object_reserve(o, (UINT32_MAX / 4u) + 1u));
    testrun(0 == o->as.obj.cap);
    testrun(ov_value_object_reserve(o, 4));
    testrun(4 == o->as.obj.cap && NULL == o->as.obj.index);
    testrun(ov_value_object_reserve(o, 2));
    testrun(4 == o->as.obj.cap && NULL == o->as.obj.index);
    /* above the threshold the index is created: 2 * 20 -> 64 slots */
    testrun(ov_value_object_reserve(o, 20));
    testrun(20 == o->as.obj.cap && NULL != o->as.obj.index);
    testrun(63 == o->as.obj.index_mask);
    uint32_t *index = o->as.obj.index;
    testrun(ov_value_object_reserve(o, 20));
    testrun(ov_value_object_reserve(o, 10));
    testrun(ov_value_object_reserve(o, 32));
    testrun(index == o->as.obj.index);
    testrun(32 == o->as.obj.cap && 63 == o->as.obj.index_mask);
    testrun(ov_value_object_reserve(o, 33));
    testrun(127 == o->as.obj.index_mask);
    testrun(0 == ov_value_object_count(o));
    o = ov_value_free(o);
    o = ov_value_object();

    /* set */
    testrun(!ov_value_object_set(NULL, "k", x));
    testrun(!ov_value_object_set(a, "k", x));
    testrun(!ov_value_object_set(o, NULL, x));
    testrun(!ov_value_object_set(o, "k", NULL));
    testrun(!ov_value_object_set(o, "k", not_a_value));
    testrun(!ov_value_object_set(o, "k", o));
    testrun(!ov_value_object_set_len(o, NULL, 0, x));
    testrun(!ov_value_object_set_len(o, "k", (size_t)UINT32_MAX, x));
    testrun(0 == ov_value_object_count(o));

    /* the empty key is a key; a key may contain NUL */
    testrun(ov_value_object_set(o, "", ov_value_int(1)));
    testrun(ov_value_object_set_len(o, "a\0b", 3, ov_value_int(2)));
    testrun(ov_value_object_set_len(o, "abc", 1, ov_value_int(3)));
    testrun(3 == ov_value_object_count(o));
    testrun(1 == ov_value_get_int(ov_value_object_get(o, "")));
    testrun(1 == ov_value_get_int(ov_value_object_get_len(o, "zz", 0)));
    testrun(2 == ov_value_get_int(ov_value_object_get_len(o, "a\0b", 3)));
    testrun(3 == ov_value_get_int(ov_value_object_get(o, "a")));
    testrun(NULL == ov_value_object_get_len(o, "a\0c", 3));
    testrun(NULL == ov_value_object_get(o, "abc"));
    /* replacing the empty key keeps the count */
    testrun(ov_value_object_set(o, "", ov_value_int(10)));
    testrun(3 == ov_value_object_count(o));
    testrun(10 == ov_value_get_int(ov_value_object_get(o, "")));

    /* get / has */
    testrun(NULL == ov_value_object_get(NULL, "a"));
    testrun(NULL == ov_value_object_get(a, "a"));
    testrun(NULL == ov_value_object_get(o, NULL));
    testrun(NULL == ov_value_object_get_len(o, NULL, 0));
    testrun(ov_value_object_has(o, "a"));
    testrun(!ov_value_object_has(o, "b"));
    testrun(!ov_value_object_has(o, NULL));
    testrun(!ov_value_object_has(NULL, "a"));

    /* remove / del */
    testrun(NULL == ov_value_object_remove(NULL, "a"));
    testrun(NULL == ov_value_object_remove(a, "a"));
    testrun(NULL == ov_value_object_remove(o, NULL));
    testrun(NULL == ov_value_object_remove(o, "b"));
    testrun(!ov_value_object_del(o, "b"));
    testrun(!ov_value_object_del(NULL, "a"));
    testrun(3 == ov_value_object_count(o));
    ov_value *removed = ov_value_object_remove(o, "");
    testrun(10 == ov_value_get_int(removed));
    removed = ov_value_free(removed);
    testrun(!ov_value_object_has(o, ""));
    testrun(ov_value_object_del(o, "a"));
    testrun(1 == ov_value_object_count(o));
    testrun(2 == ov_value_get_int(ov_value_object_get_len(o, "a\0b", 3)));
    o = ov_value_free(o);

    /* for_each: insertion order, stops when the callback returns false */
    o = ov_value_json_decode("{\"c\":1,\"a\":2,\"b\":4}");
    struct visit_log log = {0};
    testrun(!ov_value_object_for_each(NULL, &log, visit_member));
    testrun(!ov_value_object_for_each(a, &log, visit_member));
    testrun(!ov_value_object_for_each(o, &log, NULL));
    testrun(0 == log.calls);
    testrun(ov_value_object_for_each(o, &log, visit_member));
    testrun(3 == log.calls && 7 == log.sum);
    testrun(0 == strcmp("cab", log.keys));
    log = (struct visit_log){.stop_after = 2};
    testrun(!ov_value_object_for_each(o, &log, visit_member));
    testrun(2 == log.calls && 3 == log.sum);
    testrun(0 == strcmp("ca", log.keys));
    o = ov_value_free(o);

    a = ov_value_free(a);
    x = ov_value_free(x);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_object_index_lifecycle(void) {

    /* 9 members: index in use */
    ov_value *o = wide_object(9);
    testrun(o && NULL != o->as.obj.index);
    uint32_t cap = o->as.obj.cap;
    testrun(16 == cap);

    /* back to 8: the index is dropped, the entry storage stays */
    testrun(ov_value_object_del(o, "key3"));
    testrun(8 == ov_value_object_count(o));
    testrun(NULL == o->as.obj.index);
    testrun(cap == o->as.obj.cap);
    testrun(!ov_value_object_has(o, "key3"));
    testrun(8 == ov_value_get_int(ov_value_object_get(o, "key8")));

    /* 9 again without reallocation of the entries: the index is rebuilt
     * while inserting and finds old and new members */
    testrun(ov_value_object_set(o, "again", ov_value_int(100)));
    testrun(9 == ov_value_object_count(o));
    testrun(cap == o->as.obj.cap);
    testrun(NULL != o->as.obj.index);
    testrun(index_is_consistent(o));
    testrun(100 == ov_value_get_int(ov_value_object_get(o, "again")));
    testrun(0 == ov_value_get_int(ov_value_object_get(o, "key0")));
    testrun(8 == ov_value_get_int(ov_value_object_get(o, "key8")));
    testrun(!ov_value_object_has(o, "key3"));
    testrun(json_is(o, "{\"key0\":0,\"key1\":1,\"key2\":2,\"key4\":4,"
                       "\"key5\":5,\"key6\":6,\"key7\":7,\"key8\":8,"
                       "\"again\":100}"));

    /* the empty key in an indexed object */
    testrun(ov_value_object_set(o, "", ov_value_int(-1)));
    testrun(-1 == ov_value_get_int(ov_value_object_get(o, "")));
    testrun(ov_value_object_set(o, "", ov_value_int(-2)));
    testrun(10 == ov_value_object_count(o));
    testrun(-2 == ov_value_get_int(ov_value_object_get(o, "")));
    testrun(index_is_consistent(o));
    o = ov_value_free(o);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_find_entry_hash_collision(void) {

    /* An entry only matches if hash, length and bytes of the key match: a
     * foreign key presented with the hash of an existing key (a collision)
     * must not be found. */

    /* linear scan */
    ov_value *o = ov_value_json_decode("{\"ab\":1,\"cd\":2,\"\":3}");
    testrun(o && NULL == o->as.obj.index);
    uint64_t hash = ov_value_hash("cd", 2);
    testrun(1 == obj_find_entry(o, "cd", 2, hash));
    testrun(-1 == obj_find_entry(o, "ce", 2, hash));
    testrun(-1 == obj_find_entry(o, "cde", 3, hash));
    testrun(-1 == obj_find_entry(o, "c", 1, hash));
    testrun(-1 == obj_find_entry(o, "", 0, hash));
    testrun(2 == obj_find_entry(o, "", 0, ov_value_hash("", 0)));
    testrun(2 == obj_find_entry(o, NULL, 0, ov_value_hash("", 0)));
    testrun(-1 == obj_find_entry(o, "ab", 2, ov_value_hash("", 0)));
    o = ov_value_free(o);

    o = ov_value_object();
    testrun(o);
    testrun(-1 == obj_find_entry(o, "cd", 2, hash));
    o = ov_value_free(o);

    /* indexed lookup */
    o = wide_object(30);
    testrun(o && NULL != o->as.obj.index);
    testrun(ov_value_object_set(o, "", ov_value_int(-1)));
    hash = ov_value_hash("key12", 5);
    testrun(12 == obj_find_entry(o, "key12", 5, hash));
    testrun(-1 == obj_find_entry(o, "key13", 5, hash));
    testrun(-1 == obj_find_entry(o, "key1", 4, hash));
    testrun(-1 == obj_find_entry(o, "key123", 6, hash));
    testrun(-1 == obj_find_entry(o, "", 0, hash));
    testrun(30 == obj_find_entry(o, "", 0, ov_value_hash("", 0)));
    testrun(-1 == obj_find_entry(o, "key12", 5, ov_value_hash("", 0)));
    o = ov_value_free(o);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_replace_with_distant_descendant(void) {

    /* The replaced container holds 140 empty arrays in front of the array
     * with the descendant: the search has to grow its work list twice and
     * still must find and keep the descendant. */
    ov_value *outer = ov_value_array();
    ov_value *root = ov_value_array();
    for (size_t i = 0; i < 140; i++)
        testrun(ov_value_array_push(root, ov_value_array()));
    ov_value *last = ov_value_array();
    ov_value *target = ov_value_json_decode("{\"keep\":[1,2,3]}");
    testrun(ov_value_array_push(last, target));
    testrun(ov_value_array_push(root, last));
    testrun(ov_value_array_push(outer, root));
    testrun(ov_value_array_push(outer, ov_value_int(2)));

    testrun(ov_value_array_set(outer, 0, target));
    testrun(target == ov_value_array_get(outer, 0));
    testrun(json_is(outer, "[{\"keep\":[1,2,3]},2]"));

    /* a value that is not inside the replaced container: plain replace */
    ov_value *fresh = ov_value_string("fresh");
    testrun(ov_value_array_set(outer, 0, fresh));
    testrun(json_is(outer, "[\"fresh\",2]"));

    /* scalar slot replaced by a container and back */
    testrun(ov_value_array_set(outer, 1, wide_array(3)));
    testrun(json_is(outer, "[\"fresh\",[0,1,2]]"));
    testrun(ov_value_array_set(outer, 1, ov_value_null()));
    testrun(json_is(outer, "[\"fresh\",null]"));
    outer = ov_value_free(outer);

    /* same through an object member, wide object in between */
    ov_value *o = ov_value_object();
    ov_value *wide = ov_value_object();
    for (size_t i = 0; i < 70; i++) {
        char key[32] = {0};
        snprintf(key, sizeof(key), "k%zu", i);
        testrun(ov_value_object_set(wide, key, ov_value_object()));
    }
    target = ov_value_string("kept");
    testrun(ov_value_object_set(ov_value_object_get(wide, "k0"), "t", target));
    testrun(ov_value_object_set(o, "w", wide));
    testrun(ov_value_object_set(o, "w", target));
    testrun(json_is(o, "{\"w\":\"kept\"}"));
    o = ov_value_free(o);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_free_wide_and_deep(void) {

    char junk[sizeof(ov_value)] = {0};

    testrun(NULL == ov_value_free(NULL));
    /* not a value: must be left alone */
    junk[5] = 'x';
    testrun(NULL == ov_value_free(junk));
    testrun('x' == junk[5]);

    /* The work list grows from the inline stack (100 children) and again
     * once it is on the heap (200 children of the last child). Run under
     * a leak checker this also shows that every node is released. */
    ov_value *root = wide_array(99);
    testrun(root);
    testrun(ov_value_array_push(root, wide_array(200)));
    testrun(100 == ov_value_array_count(root));
    testrun(200 == ov_value_array_count(ov_value_array_get(root, 99)));
    testrun(NULL == ov_value_free(root));

    root = wide_object(99);
    testrun(root);
    testrun(ov_value_object_set(root, "wide", wide_object(200)));
    testrun(200 == ov_value_object_count(ov_value_object_get(root, "wide")));
    testrun(NULL == ov_value_free(root));

    root = deep_array(5000);
    testrun(root);
    testrun(NULL == ov_value_free(root));

    /* a freed value loses its magic number through the data functions too */
    ov_data_function f = ov_value_data_functions();
    testrun(f.free == ov_value_free && f.clear == ov_value_clear);
    testrun(f.copy == ov_value_copy && f.dump == ov_value_dump);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_one_parent(void) {

    /* A value in an array or object went into a second one (or the same
     * one twice): it was freed twice. Refused now; detached, it goes. */

    ov_value *a = ov_value_array();
    ov_value *b = ov_value_array();
    ov_value *o = ov_value_object();
    ov_value *v = ov_value_string("x");
    testrun(a && b && o && v);

    testrun(ov_value_array_push(a, v));
    testrun(!ov_value_array_push(a, v));
    testrun(!ov_value_array_push(b, v));
    testrun(!ov_value_array_insert(b, 0, v));
    testrun(!ov_value_object_set(o, "k", v));
    testrun(0 == ov_value_array_count(b));
    testrun(0 == ov_value_object_count(o));

    // into a slot of another value
    testrun(ov_value_array_push(b, ov_value_int(1)));
    testrun(!ov_value_array_set(b, 0, v));
    testrun(ov_value_object_set(o, "k", ov_value_int(2)));
    testrun(!ov_value_object_set(o, "k", v));
    testrun(ov_value_is_int(ov_value_array_get(b, 0)));
    testrun(ov_value_is_int(ov_value_object_get(o, "k")));

    // the same slot again: nothing changes
    testrun(ov_value_array_set(a, 0, v));
    testrun(v == ov_value_array_get(a, 0));

    // detached by each way there is, it goes into another one
    testrun(v == ov_value_array_pop(a));
    testrun(ov_value_object_set(o, "k", v));
    testrun(v == ov_value_object_remove(o, "k"));
    testrun(ov_value_array_insert(a, 0, v));
    testrun(v == ov_value_array_remove(a, 0));
    testrun(ov_value_array_set(b, 0, v));
    testrun(1 == ov_value_array_count(b));

    // a descendant of the value it replaces: its parent is about to go
    ov_value *inner = ov_value_array();
    ov_value *leaf = ov_value_string("leaf");
    testrun(ov_value_array_push(inner, leaf));
    testrun(ov_value_object_set(o, "n", inner));
    testrun(ov_value_object_set(o, "n", leaf));
    testrun(leaf == ov_value_object_get(o, "n"));

    // and it is in o now
    testrun(!ov_value_array_push(a, leaf));

    // copies are no children
    ov_value *copy = NULL;
    testrun(ov_value_copy((void **)&copy, ov_value_object_get(o, "n")));
    testrun(ov_value_array_push(a, copy));

    a = ov_value_free(a);
    b = ov_value_free(b);
    o = ov_value_free(o);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_no_cycle(void) {

    /* The root of a tree went into one of its own descendants: a cycle,
     * which was freed while it was walked (ov_value_clear), or walked
     * forever. Refused now, by each function which takes a value in. */

    ov_value *a = ov_value_array();
    ov_value *b = ov_value_array();
    ov_value *c = ov_value_object();
    ov_value *d = ov_value_array();
    testrun(a && b && c && d);

    // a [ b [ c { "d": d [ 1 ] } ] ]
    testrun(ov_value_array_push(d, ov_value_int(1)));
    testrun(ov_value_object_set(c, "d", d));
    testrun(ov_value_array_push(b, c));
    testrun(ov_value_array_push(a, b));

    testrun(!ov_value_array_push(b, a));
    testrun(!ov_value_array_insert(b, 0, a));
    testrun(!ov_value_array_set(b, 0, a));
    testrun(!ov_value_object_set(c, "d", a));
    testrun(!ov_value_object_set(c, "x", a));
    bool exists = false;
    testrun(!ov_value_object_add_len(c, "y", 1, a, &exists));
    testrun(!ov_value_array_push(d, a));
    testrun(!ov_value_array_set(d, 0, a));

    // nothing changed
    testrun(1 == ov_value_array_count(b));
    testrun(c == ov_value_array_get(b, 0));
    testrun(1 == ov_value_object_count(c));
    testrun(d == ov_value_object_get(c, "d"));
    testrun(1 == ov_value_array_count(d));

    // the root of another tree goes in
    ov_value *e = ov_value_array();
    testrun(e);
    testrun(ov_value_array_push(e, ov_value_int(2)));
    testrun(ov_value_array_push(d, e));
    testrun(2 == ov_value_array_count(d));

    // and a value of the tree, detached from it
    testrun(c == ov_value_array_pop(b));
    testrun(ov_value_array_push(a, c));
    testrun(2 == ov_value_array_count(a));

    testrun(ov_value_clear(a));
    a = ov_value_free(a);
    testrun(NULL == a);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Runs a test with g_child_free_aborts set to the value given, and sets it
 * back on every way out: a testrun() which fails returns at once, and the
 * tests after it ran with the flag left as the failed one set it */
static int with_child_free_aborts(bool aborts, int (*test)(void)) {

    bool before = g_child_free_aborts;
    g_child_free_aborts = aborts;
    int result = test();
    g_child_free_aborts = before;
    return result;
}

/*----------------------------------------------------------------------------*/

static int free_refuses_child(void) {

    /* A value got from its parent and freed: the parent freed it a second
     * time (use after free, double free). Refused; the parent keeps it. */

    ov_value *o = ov_value_object();
    ov_value *arr = ov_value_array();
    ov_value *s = ov_value_string("a string longer than the inline buffer");
    testrun(o && arr && s);
    testrun(ov_value_array_push(arr, s));
    testrun(ov_value_object_set(o, "arr", arr));

    testrun(s == ov_value_free(s));
    testrun(arr == ov_value_free(arr));
    testrun(s == ov_value_array_get(arr, 0));
    testrun(0 == strcmp("a string longer than the inline buffer",
                        ov_value_get_string(s)));
    testrun(arr == ov_value_object_get(o, "arr"));

    /* copy releases the destination: refused for a child, which is kept */
    ov_value *src = ov_value_int(7);
    void *dest = s;
    testrun(NULL == ov_value_copy(&dest, src));
    testrun(dest == s);
    testrun(s == ov_value_array_get(arr, 0));
    testrun(ov_value_is_string(s));

    /* detached, it is the caller's and goes */
    testrun(s == ov_value_array_remove(arr, 0));
    testrun(ov_value_copy(&dest, src));
    testrun(dest != s && ov_value_is_int(dest));
    dest = ov_value_free(dest);

    /* children inside a freed tree still go with it, also by clear, del
     * and replace */
    testrun(ov_value_array_push(arr, ov_value_string("x")));
    testrun(ov_value_array_push(arr, ov_value_string("y")));
    testrun(ov_value_array_del(arr, 0));
    testrun(ov_value_object_set(o, "k", ov_value_array()));
    testrun(ov_value_object_set(o, "k", ov_value_int(1)));
    testrun(ov_value_object_del(o, "k"));
    testrun(ov_value_clear(arr));
    testrun(0 == ov_value_array_count(arr));
    testrun(ov_value_array_push(arr, ov_value_string("z")));

    src = ov_value_free(src);
    testrun(NULL == ov_value_free(o));

    return testrun_log_success();
}

int test_free_refuses_child(void) {

    // refused here on purpose: no abort, also in DEBUG builds
    return with_child_free_aborts(false, free_refuses_child);
}

/*----------------------------------------------------------------------------*/

/* Runs ov_value_free(s) or ov_value_copy(&s, ...) in a child process:
 * true if it died of SIGABRT */
static bool child_aborts(ov_value *s, bool copy) {

    fflush(stdout);
    fflush(stderr);

    pid_t pid = fork();
    if (-1 == pid)
        return false;

    if (0 == pid) {
        if (copy) {
            ov_value *src = ov_value_int(3);
            void *dest = s;
            ov_value_copy(&dest, src);
        } else {
            ov_value_free(s);
        }
        _exit(0);
    }

    int status = 0;
    if (pid != waitpid(pid, &status, 0))
        return false;

    return WIFSIGNALED(status) && (SIGABRT == WTERMSIG(status));
}

static int free_of_child_aborts(void) {

    /* As DEBUG builds do: a refused free was only logged, a test which
     * did it passed. It aborts, the value stays untouched until then. */

    ov_value *arr = ov_value_array();
    ov_value *s = ov_value_int(1);
    testrun(arr && s);
    testrun(ov_value_array_push(arr, s));

    testrun(child_aborts(s, false));

    /* ov_value_copy() into a contained destination is the same bug (it
     * would release the destination): it was only logged */
    testrun(child_aborts(s, true));

    g_child_free_aborts = false;
    testrun(s == ov_value_free(s));
    ov_value *src = ov_value_int(3);
    void *dest = s;
    testrun(NULL == ov_value_copy(&dest, src));
    testrun(dest == s);
    src = ov_value_free(src);

    // what was never in a container is freed as before
    g_child_free_aborts = true;
    testrun(ov_value_array_del(arr, 0));
    testrun(NULL == ov_value_free(arr));
    ov_value *alone = ov_value_int(2);
    testrun(NULL == ov_value_free(alone));

    return testrun_log_success();
}

int test_free_of_child_aborts(void) {
    return with_child_free_aborts(true, free_of_child_aborts);
}

/*----------------------------------------------------------------------------*/

int check_pointer_get_long_segment(void) {

    /* a segment longer than the buffer on the stack, escapes within */
    char key[300];
    memset(key, 'k', sizeof(key) - 1);
    key[sizeof(key) - 1] = 0;
    key[150] = '/';
    key[250] = '~';

    char pointer[2 * sizeof(key) + 8] = "/";
    size_t len = 1;
    for (size_t i = 0; key[i]; i++) {
        if ('/' == key[i]) {
            memcpy(pointer + len, "~1", 2);
            len += 2;
        } else if ('~' == key[i]) {
            memcpy(pointer + len, "~0", 2);
            len += 2;
        } else {
            pointer[len++] = key[i];
        }
    }
    memcpy(pointer + len, "/0", 3);

    ov_value *root = ov_value_object();
    ov_value *arr = ov_value_array();
    ov_value *x = ov_value_int(7);
    testrun(root && arr && x);
    testrun(ov_value_array_push(arr, x));
    testrun(ov_value_object_set(root, key, arr));

    testrun(x == ov_value_pointer_get(root, pointer));
    pointer[len] = 0;
    testrun(arr == ov_value_pointer_get(root, pointer));

    // short ones as before
    testrun(NULL == ov_value_pointer_get(root, "/k"));
    testrun(NULL == ov_value_pointer_get(root, "/~2"));

    testrun(NULL == ov_value_free(root));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_pointer_get_edge_cases(void) {

    char junk[sizeof(ov_value)] = {0};

    ov_value *root = ov_value_json_decode(
        "{\"a\":[10,11,[12,{\"x\":13}]],\"\":14,\"~\":15,\"/\":16,"
        "\"a/b\":17,\"m~n\":18,\"s\":\"str\",\"0\":19,\"01\":20,"
        "\"o\":{\"\":{\"\":21}}}");
    testrun(root);

    testrun(NULL == ov_value_pointer_get(NULL, ""));
    testrun(NULL == ov_value_pointer_get((ov_value *)junk, ""));
    testrun(NULL == ov_value_pointer_get(root, NULL));
    testrun(root == ov_value_pointer_get(root, ""));
    testrun(NULL == ov_value_pointer_get(root, "a"));
    testrun(NULL == ov_value_pointer_get(root, "#/a"));

    /* object members, including the empty key and escapes */
    testrun(14 == ov_value_get_int(ov_value_pointer_get(root, "/")));
    testrun(15 == ov_value_get_int(ov_value_pointer_get(root, "/~0")));
    testrun(16 == ov_value_get_int(ov_value_pointer_get(root, "/~1")));
    testrun(17 == ov_value_get_int(ov_value_pointer_get(root, "/a~1b")));
    testrun(18 == ov_value_get_int(ov_value_pointer_get(root, "/m~0n")));
    testrun(21 == ov_value_get_int(ov_value_pointer_get(root, "/o//")));
    testrun(NULL == ov_value_pointer_get(root, "/o///"));
    testrun(NULL == ov_value_pointer_get(root, "/missing"));
    testrun(NULL == ov_value_pointer_get(root, "/a/b"));
    /* invalid escapes */
    testrun(NULL == ov_value_pointer_get(root, "/~"));
    testrun(NULL == ov_value_pointer_get(root, "/~2"));
    testrun(NULL == ov_value_pointer_get(root, "/m~"));
    testrun(NULL == ov_value_pointer_get(root, "/~~0"));
    /* "~01" is "~1", not "/" */
    testrun(NULL == ov_value_pointer_get(root, "/~01"));
    /* in an object "0" and "01" are plain keys */
    testrun(19 == ov_value_get_int(ov_value_pointer_get(root, "/0")));
    testrun(20 == ov_value_get_int(ov_value_pointer_get(root, "/01")));

    /* array indices */
    testrun(10 == ov_value_get_int(ov_value_pointer_get(root, "/a/0")));
    testrun(11 == ov_value_get_int(ov_value_pointer_get(root, "/a/1")));
    testrun(12 == ov_value_get_int(ov_value_pointer_get(root, "/a/2/0")));
    testrun(13 == ov_value_get_int(ov_value_pointer_get(root, "/a/2/1/x")));
    testrun(ov_value_is_array(ov_value_pointer_get(root, "/a/2")));
    testrun(NULL == ov_value_pointer_get(root, "/a/3"));
    testrun(NULL == ov_value_pointer_get(root, "/a/"));
    testrun(NULL == ov_value_pointer_get(root, "/a/2/"));
    testrun(NULL == ov_value_pointer_get(root, "/a/00"));
    testrun(NULL == ov_value_pointer_get(root, "/a/01"));
    testrun(NULL == ov_value_pointer_get(root, "/a/-"));
    testrun(NULL == ov_value_pointer_get(root, "/a/-1"));
    testrun(NULL == ov_value_pointer_get(root, "/a/+1"));
    testrun(NULL == ov_value_pointer_get(root, "/a/1x"));
    testrun(NULL == ov_value_pointer_get(root, "/a/x"));
    testrun(NULL == ov_value_pointer_get(root, "/a/ 1"));
    testrun(NULL == ov_value_pointer_get(root, "/a/:"));
    testrun(NULL == ov_value_pointer_get(root, "/a/~0"));
    /* index beyond size_t */
    testrun(NULL == ov_value_pointer_get(root, "/a/18446744073709551616"));
    testrun(NULL ==
            ov_value_pointer_get(root, "/a/99999999999999999999999999999"));
    testrun(NULL == ov_value_pointer_get(root, "/a/4294967296"));

    /* scalars have no children */
    testrun(NULL == ov_value_pointer_get(root, "/s/0"));
    testrun(NULL == ov_value_pointer_get(root, "/s/"));
    testrun(NULL == ov_value_pointer_get(root, "/a/0/0"));
    testrun(0 == strcmp("str", ov_value_get_string(
                                   ov_value_pointer_get(root, "/s"))));

    /* a segment longer than the initial segment buffer */
    char long_key[301] = {0};
    memset(long_key, 'k', 300);
    char long_pointer[302] = {0};
    long_pointer[0] = '/';
    memset(long_pointer + 1, 'k', 300);
    testrun(NULL == ov_value_pointer_get(root, long_pointer));
    testrun(ov_value_object_set(root, long_key, ov_value_int(300)));
    testrun(300 == ov_value_get_int(ov_value_pointer_get(root, long_pointer)));

    root = ov_value_free(root);

    /* array root */
    root = ov_value_json_decode("[[\"deep\"]]");
    testrun(0 == strcmp("deep", ov_value_get_string(
                                    ov_value_pointer_get(root, "/0/0"))));
    testrun(NULL == ov_value_pointer_get(root, "/"));
    root = ov_value_free(root);

    /* scalar root: only the empty pointer resolves */
    root = ov_value_int(1);
    testrun(root == ov_value_pointer_get(root, ""));
    testrun(NULL == ov_value_pointer_get(root, "/"));
    testrun(NULL == ov_value_pointer_get(root, "/0"));
    root = ov_value_free(root);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_layout_and_sso);
    testrun_test(test_hybrid_object_and_array);
    testrun_test(test_json_codec_and_pointer);
    testrun_test(test_yaml_codec_and_cross_format);
    testrun_test(test_cbor_codec_and_tri_format);
    testrun_test(test_toml_codec_and_quad_format);
    testrun_test(test_security_limits_and_errors);
    testrun_test(test_float_underflow_and_overflow);
    testrun_test(test_toml_table_header_errors);
    testrun_test(test_set_string_from_own_buffer);
    testrun_test(test_replace_with_descendant);
    testrun_test(test_get_int_saturates);
    testrun_test(test_get_uint64);
    testrun_test(test_object_hash_flooding);
    testrun_test(test_hash_seed_without_random);
    testrun_test(test_object_with_capacity_without_memory);
    testrun_test(test_numbers_ignore_locale);
    testrun_test(test_max_depth_is_clamped);
    testrun_test(test_yaml_alias_byte_budget);
    testrun_test(test_cbor_int_map_keys);
    testrun_test(test_yaml_document_marker_strings);
    testrun_test(test_toml_and_yaml_depth_limit_regression);
    testrun_test(test_constructor_size_limits);
    testrun_test(test_clear_all_types);
    testrun_test(test_data_size);
    testrun_test(test_clone_counted_limits);
    testrun_test(test_copy_replaces_destination);
    testrun_test(test_equals);
    testrun_test(test_scalar_accessor_arguments);
    testrun_test(test_array_api_arguments);
    testrun_test(test_object_api_arguments);
    testrun_test(test_object_index_lifecycle);
    testrun_test(test_find_entry_hash_collision);
    testrun_test(test_replace_with_distant_descendant);
    testrun_test(test_free_wide_and_deep);
    testrun_test(test_pointer_get_edge_cases);
    testrun_test(check_pointer_get_long_segment);
    testrun_test(check_object_remove_orders);
    testrun_test(test_one_parent);
    testrun_test(test_no_cycle);
    testrun_test(test_free_refuses_child);
    testrun_test(test_free_of_child_aborts);

    return testrun_counter;
}

testrun_run(all_tests);
