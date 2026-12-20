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
        @file           fuzz_json.c

        ov_value JSON codec fuzzer (RFC 8259 + RFC 6901 JSON Pointer):
        - ov_value_json_parse (strict and duplicate-key-permissive)
        - compact & pretty JSON encode -> parse round-trip equality
        - clone/equals and CBOR cross-format round-trip
        - JSON Pointer lookup safety on fuzzed paths

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <ov_value/ov_value.h>
#include <string.h>

static void verify_json_value(const ov_value *v, ov_value_config cfg,
                              const char *fuzz_ptr) {

    ov_value_error err = {0};

    /* Clone & structural equality */
    ov_value *cloned = ov_value_clone(v);
    FUZZ_CHECK(NULL != cloned);
    FUZZ_CHECK(ov_value_equals(v, cloned));
    ov_value_free(cloned);

    /* Compact JSON round-trip */
    char *compact = ov_value_json_encode(v);
    FUZZ_CHECK(NULL != compact);
    ov_value *from_compact =
        ov_value_json_parse(compact, strlen(compact), cfg, &err);
    FUZZ_CHECK(NULL != from_compact);
    FUZZ_CHECK(ov_value_equals(v, from_compact));
    free(compact);
    ov_value_free(from_compact);

    /* Pretty JSON round-trip */
    char *pretty = ov_value_json_encode_pretty(v, 2);
    FUZZ_CHECK(NULL != pretty);
    ov_value *from_pretty =
        ov_value_json_parse(pretty, strlen(pretty), cfg, &err);
    FUZZ_CHECK(NULL != from_pretty);
    FUZZ_CHECK(ov_value_equals(v, from_pretty));
    free(pretty);
    ov_value_free(from_pretty);

    /* CBOR cross-format round-trip */
    uint8_t *cb = NULL;
    size_t cb_len = 0;
    FUZZ_CHECK(ov_value_cbor_encode(v, &cb, &cb_len));
    ov_value *from_cbor = ov_value_cbor_parse(cb, cb_len, cfg, NULL, &err);
    FUZZ_CHECK(NULL != from_cbor);
    FUZZ_CHECK(ov_value_equals(v, from_cbor));
    free(cb);
    ov_value_free(from_cbor);

    /* JSON Pointer lookups (fixed + fuzzed) */
    FUZZ_CHECK(v == ov_value_pointer_get(v, ""));
    (void)ov_value_pointer_get(v, "/");
    (void)ov_value_pointer_get(v, "/0");
    (void)ov_value_pointer_get(v, "/a/b");
    (void)ov_value_pointer_get(v, "/a~1b/c~0d");
    if (fuzz_ptr)
        (void)ov_value_pointer_get(v, fuzz_ptr);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    char *input = (char *)fuzz_copy(data, size);
    char *zstr = fuzz_copy_string(data, size);

    ov_value_config cfg = ov_value_config_default();
    cfg.limits.max_depth = 48;
    cfg.limits.max_nodes = 2048;

    ov_value_error err = {0};

    /* 1. Strict JSON parse (reject_duplicate_keys = true) */
    ov_value *doc = ov_value_json_parse(input, size, cfg, &err);
    if (doc) {
        FUZZ_CHECK(OV_VALUE_OK == err.code);
        verify_json_value(doc, cfg, zstr);
        ov_value_free(doc);
    }

    /* 2. Permissive duplicate-key mode */
    ov_value_config dup_cfg = cfg;
    dup_cfg.options.reject_duplicate_keys = false;
    ov_value *dup_doc = ov_value_json_parse(input, size, dup_cfg, &err);
    if (dup_doc) {
        FUZZ_CHECK(OV_VALUE_OK == err.code);
        char *enc = ov_value_json_encode(dup_doc);
        FUZZ_CHECK(NULL != enc);
        ov_value *again = ov_value_json_parse(enc, strlen(enc), cfg, &err);
        FUZZ_CHECK(NULL != again);
        FUZZ_CHECK(ov_value_equals(dup_doc, again));
        free(enc);
        ov_value_free(again);
        ov_value_free(dup_doc);
    }

    /* 3. Exercise pointer parser even on non-JSON inputs */
    ov_value *probe = ov_value_object();
    if (probe) {
        ov_value_object_set(probe, "a/b", ov_value_int(1));
        ov_value_object_set(probe, "c~d", ov_value_array());
        (void)ov_value_pointer_get(probe, zstr);
        ov_value_free(probe);
    }

    free(zstr);
    free(input);
    return 0;
}
