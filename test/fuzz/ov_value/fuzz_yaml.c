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
        @file           fuzz_yaml.c

        ov_value YAML 1.2 codec fuzzer:
        - ov_value_yaml_parse (block/flow, anchors, aliases, merge keys)
        - ov_value_yaml_parse_stream (multi-document streams)
        - block & flow YAML encode -> parse round-trip equality
        - cross-format JSON and CBOR equivalence + clone/equals

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <ov_value/ov_value.h>
#include <string.h>

static void verify_yaml_value(const ov_value *v, ov_value_config cfg) {

    ov_value_error err = {0};

    /* Clone & structural equality */
    ov_value *cloned = ov_value_clone(v);
    FUZZ_CHECK(NULL != cloned);
    FUZZ_CHECK(ov_value_equals(v, cloned));
    ov_value_free(cloned);

    /* YAML block round-trip */
    char *block = ov_value_yaml_encode(v);
    FUZZ_CHECK(NULL != block);
    ov_value *from_block =
        ov_value_yaml_parse(block, strlen(block), cfg, &err);
    FUZZ_CHECK(NULL != from_block);
    FUZZ_CHECK(ov_value_equals(v, from_block));
    free(block);
    ov_value_free(from_block);

    /* YAML flow round-trip */
    char *flow = ov_value_yaml_encode_flow(v);
    FUZZ_CHECK(NULL != flow);
    ov_value *from_flow = ov_value_yaml_parse(flow, strlen(flow), cfg, &err);
    FUZZ_CHECK(NULL != from_flow);
    FUZZ_CHECK(ov_value_equals(v, from_flow));
    free(flow);
    ov_value_free(from_flow);

    /* JSON cross-format encode/parse (YAML .inf/.nan map to JSON null) */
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
    cfg.limits.max_alias_expansions = 32;

    ov_value_error err = {0};

    /* 1. Single-document YAML parse */
    ov_value *doc = ov_value_yaml_parse(input, size, cfg, &err);
    if (doc) {
        FUZZ_CHECK(OV_VALUE_OK == err.code);
        verify_yaml_value(doc, cfg);
        ov_value_free(doc);
    }

    /* 2. Multi-document YAML stream parse */
    ov_value *stream = ov_value_yaml_parse_stream(input, size, cfg, &err);
    if (stream) {
        FUZZ_CHECK(OV_VALUE_OK == err.code);
        FUZZ_CHECK(ov_value_is_array(stream));
        ov_value_free(stream);
    }

    /* 3. Merge keys disabled + permissive duplicate keys */
    ov_value_config nomerge = cfg;
    nomerge.options.enable_merge_key = false;
    nomerge.options.reject_duplicate_keys = false;
    ov_value *doc2 = ov_value_yaml_parse(input, size, nomerge, &err);
    if (doc2) {
        char *enc = ov_value_yaml_encode(doc2);
        FUZZ_CHECK(NULL != enc);
        free(enc);
        ov_value_free(doc2);
    }

    free(input);
    return 0;
}
