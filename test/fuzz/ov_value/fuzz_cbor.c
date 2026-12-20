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
        @file           fuzz_cbor.c

        ov_value RFC 8949 CBOR codec fuzzer:
        - ov_value_cbor_parse (strict text keys + COSE allow_int_map_keys)
        - consumed byte count invariants & trailing-byte rejection
        - dynamic and fixed-buffer encoding (exact & undersized buffers)
        - CBOR encode -> parse round-trip equality, clone/equals, JSON encode

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <ov_value/ov_value.h>
#include <string.h>

static void verify_cbor_value(const ov_value *v, ov_value_config cfg) {

    ov_value_error err = {0};

    /* Clone & structural equality */
    ov_value *cloned = ov_value_clone(v);
    FUZZ_CHECK(NULL != cloned);
    FUZZ_CHECK(ov_value_equals(v, cloned));
    ov_value_free(cloned);

    /* Dynamic CBOR round-trip */
    uint8_t *cb = NULL;
    size_t cb_len = 0;
    FUZZ_CHECK(ov_value_cbor_encode(v, &cb, &cb_len));
    FUZZ_CHECK(NULL != cb && cb_len > 0);

    /* Re-encode always produces text-keyed CBOR maps */
    ov_value_config strict_cfg = cfg;
    strict_cfg.options.allow_int_map_keys = false;
    strict_cfg.options.reject_duplicate_keys = true;

    ov_value *again = ov_value_cbor_parse(cb, cb_len, strict_cfg, NULL, &err);
    FUZZ_CHECK(NULL != again);
    FUZZ_CHECK(OV_VALUE_OK == err.code);
    FUZZ_CHECK(ov_value_equals(v, again));

    /* Fixed-buffer CBOR encode: exact capacity must match dynamic output */
    uint8_t *fixed = malloc(cb_len);
    FUZZ_CHECK(NULL != fixed);
    size_t written = 0;
    FUZZ_CHECK(ov_value_cbor_encode_to_buffer(v, fixed, cb_len, &written));
    FUZZ_CHECK(written == cb_len);
    FUZZ_CHECK(0 == memcmp(cb, fixed, cb_len));
    free(fixed);

    /* Fixed-buffer CBOR encode: undersized buffer must fail cleanly */
    if (cb_len > 1) {
        size_t small_cap = cb_len - 1;
        uint8_t *small = malloc(small_cap);
        FUZZ_CHECK(NULL != small);
        size_t small_written = 0;
        FUZZ_CHECK(!ov_value_cbor_encode_to_buffer(v, small, small_cap,
                                                   &small_written));
        free(small);
    }

    /* JSON encoding of any valid CBOR value (including BYTES/NaN/Inf) must not crash */
    char *json = ov_value_json_encode(v);
    free(json);

    free(cb);
    ov_value_free(again);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    uint8_t *input = fuzz_copy(data, size);

    ov_value_config cfg = ov_value_config_default();
    cfg.limits.max_depth = 48;
    cfg.limits.max_nodes = 2048;

    ov_value_error err = {0};

    /* 1. Default strict CBOR parse (with consumed prefix) */
    size_t consumed = 0;
    ov_value *doc = ov_value_cbor_parse(input, size, cfg, &consumed, &err);
    if (doc) {
        FUZZ_CHECK(OV_VALUE_OK == err.code);
        FUZZ_CHECK(consumed > 0 && consumed <= size);
        verify_cbor_value(doc, cfg);
        ov_value_free(doc);
    }

    /* 2. Full-buffer parse (no trailing bytes allowed) */
    ov_value *full = ov_value_cbor_parse(input, size, cfg, NULL, &err);
    if (full) {
        FUZZ_CHECK(OV_VALUE_OK == err.code);
        FUZZ_CHECK(consumed == size);
        ov_value_free(full);
    }

    /* 3. COSE / WebAuthn integer-keyed CBOR map mode */
    ov_value_config cose_cfg = cfg;
    cose_cfg.options.allow_int_map_keys = true;
    size_t cose_consumed = 0;
    ov_value *cose =
        ov_value_cbor_parse(input, size, cose_cfg, &cose_consumed, &err);
    if (cose) {
        FUZZ_CHECK(OV_VALUE_OK == err.code);
        FUZZ_CHECK(cose_consumed > 0 && cose_consumed <= size);
        verify_cbor_value(cose, cose_cfg);
        ov_value_free(cose);
    }

    free(input);
    return 0;
}
