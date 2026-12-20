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
        @file           fuzz_toml.c

        ov_value TOML 1.0 codec fuzzer:
        - ov_value_toml_parse (tables, dotted keys, inline tables, arrays of
          tables, multiline strings, integers/floats/booleans/dates)
        - top-level object invariant
        - TOML encode -> parse round-trip equality
        - cross-format JSON and CBOR round-trip + clone/equals

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <ov_value/ov_value.h>
#include <string.h>

static void verify_toml_value(const ov_value *v, ov_value_config cfg) {

    ov_value_error err = {0};

    FUZZ_CHECK(ov_value_is_object(v));

    /* Clone & structural equality */
    ov_value *cloned = ov_value_clone(v);
    FUZZ_CHECK(NULL != cloned);
    FUZZ_CHECK(ov_value_equals(v, cloned));
    ov_value_free(cloned);

    /* TOML round-trip */
    char *enc = ov_value_toml_encode(v);
    FUZZ_CHECK(NULL != enc);
    ov_value *again = ov_value_toml_parse(enc, strlen(enc), cfg, &err);
    FUZZ_CHECK(NULL != again);
    FUZZ_CHECK(OV_VALUE_OK == err.code);
    FUZZ_CHECK(ov_value_equals(v, again));
    free(enc);
    ov_value_free(again);

    // the root table is a level for JSON and CBOR, but not for TOML
    cfg.limits.max_depth++;

    /* JSON cross-format encode/parse (TOML inf/nan map to JSON null) */
    char *json = ov_value_json_encode(v);
    FUZZ_CHECK(NULL != json);
    ov_value *from_json = ov_value_json_parse(json, strlen(json), cfg, &err);
    FUZZ_CHECK(NULL != from_json);
    free(json);
    ov_value_free(from_json);

    /* CBOR cross-format round-trip */
    uint8_t *cb = NULL;
    size_t cb_len = 0;
    FUZZ_CHECK(ov_value_cbor_encode(v, &cb, &cb_len));
    ov_value *from_cbor = ov_value_cbor_parse(cb, cb_len, cfg, NULL, &err);
    FUZZ_CHECK(NULL != from_cbor);
    FUZZ_CHECK(ov_value_equals(v, from_cbor));
    free(cb);
    ov_value_free(from_cbor);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    char *input = (char *)fuzz_copy(data, size);

    ov_value_config cfg = ov_value_config_default();
    cfg.limits.max_depth = 48;
    cfg.limits.max_nodes = 2048;

    ov_value_error err = {0};

    /* 1. Strict TOML parse */
    ov_value *doc = ov_value_toml_parse(input, size, cfg, &err);
    if (doc) {
        FUZZ_CHECK(OV_VALUE_OK == err.code);
        verify_toml_value(doc, cfg);
        ov_value_free(doc);
    }

    /* 2. Permissive duplicate-key mode */
    ov_value_config dup_cfg = cfg;
    dup_cfg.options.reject_duplicate_keys = false;
    ov_value *doc2 = ov_value_toml_parse(input, size, dup_cfg, &err);
    if (doc2) {
        FUZZ_CHECK(ov_value_is_object(doc2));
        char *enc = ov_value_toml_encode(doc2);
        FUZZ_CHECK(NULL != enc);
        free(enc);
        ov_value_free(doc2);
    }

    free(input);
    return 0;
}
