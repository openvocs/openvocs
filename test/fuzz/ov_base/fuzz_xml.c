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
        @file           fuzz_xml.c

        XML 1.0: ov_xml_parse -> ov_xml_encode -> ov_xml_parse round-trip
        plus ov_xml_node_copy and ov_xml_encode_pretty.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <ov_xml/ov_xml.h>
#include <string.h>

typedef struct sax_fuzz_ctx {
    size_t events;
    size_t abort_at;
} sax_fuzz_ctx;

static bool sax_step(sax_fuzz_ctx *ctx) {
    ctx->events++;
    return (0 == ctx->abort_at) || (ctx->events < ctx->abort_at);
}

static bool sax_on_decl(const char *version, const char *encoding,
                        int standalone, void *userdata) {
    (void)version;
    (void)encoding;
    (void)standalone;
    return sax_step(userdata);
}

static bool sax_on_start(const char *name, const ov_xml_attribute *attrs,
                         size_t attr_count, void *userdata) {
    FUZZ_CHECK(NULL != name);
    for (size_t i = 0; i < attr_count; i++) {
        FUZZ_CHECK(NULL != attrs[i].name);
        FUZZ_CHECK(NULL != attrs[i].value);
    }
    return sax_step(userdata);
}

static bool sax_on_end(const char *name, void *userdata) {
    FUZZ_CHECK(NULL != name);
    return sax_step(userdata);
}

static bool sax_on_data(const char *text, size_t length, void *userdata) {
    (void)text;
    (void)length;
    return sax_step(userdata);
}

static bool sax_on_pi(const char *target, const char *data, void *userdata) {
    FUZZ_CHECK(NULL != target);
    (void)data;
    return sax_step(userdata);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    uint8_t *input = fuzz_copy(data, size);

    ov_xml_config cfg = ov_xml_config_default();
    cfg.limits.max_depth = 64;
    cfg.limits.max_nodes = 4096;
    cfg.options.include_comments = true;
    cfg.options.include_pi = true;
    cfg.options.preserve_whitespace = true;

    ov_xml_error err = {0};
    ov_xml_node *doc = ov_xml_parse((const char *)input, size, cfg, &err);

    /* Streaming SAX parse: must agree with DOM parse acceptance */
    ov_xml_sax_callbacks cbs = {
        .on_declaration = sax_on_decl,
        .on_start_element = sax_on_start,
        .on_end_element = sax_on_end,
        .on_text = sax_on_data,
        .on_cdata = sax_on_data,
        .on_comment = sax_on_data,
        .on_pi = sax_on_pi,
    };
    sax_fuzz_ctx sax_full = {.events = 0, .abort_at = 0};
    ov_xml_error sax_err = {0};
    bool sax_ok = ov_xml_sax_parse((const char *)input, size, cfg, cbs,
                                   &sax_full, &sax_err);
    if (doc)
        FUZZ_CHECK(sax_ok);

    /* Exercise early-abort SAX cleanup path */
    if (sax_full.events > 1) {
        sax_fuzz_ctx sax_abort = {
            .events = 0,
            .abort_at = 1 + (size > 0 ? (data[0] % sax_full.events) : 0),
        };
        (void)ov_xml_sax_parse((const char *)input, size, cfg, cbs, &sax_abort,
                               &sax_err);
    }

    if (doc) {
        FUZZ_CHECK(OV_XML_OK == err.code);
        FUZZ_CHECK(ov_xml_node_is_document(doc));
        ov_xml_node *root = ov_xml_document_root(doc);
        FUZZ_CHECK(NULL != root);

        /* Exercise path, text, and namespace helpers on parsed DOM */
        const char *root_name = ov_xml_node_get_name(root);
        if (root_name) {
            FUZZ_CHECK(root == ov_xml_element_find_path(doc, root_name));
            (void)ov_xml_element_local_name(root);
            char prefix[64] = {0};
            if (ov_xml_element_prefix(root, prefix, sizeof(prefix)))
                (void)ov_xml_element_resolve_namespace(root, prefix);
            else
                (void)ov_xml_element_resolve_namespace(root, NULL);
        }
        char *text = ov_xml_element_text(root);
        free(text);

        char *encoded = ov_xml_encode(doc);
        FUZZ_CHECK(NULL != encoded);

        ov_xml_node *again =
            ov_xml_parse(encoded, strlen(encoded), cfg, &err);
        FUZZ_CHECK(NULL != again);

        char *encoded2 = ov_xml_encode(again);
        FUZZ_CHECK(NULL != encoded2);
        FUZZ_CHECK(0 == strcmp(encoded, encoded2));

        char *pretty = ov_xml_encode_pretty(doc, 2);
        FUZZ_CHECK(NULL != pretty);

        ov_xml_node *copy = ov_xml_node_copy(doc);
        FUZZ_CHECK(NULL != copy);

        free(pretty);
        free(encoded2);
        free(encoded);
        ov_xml_node_free(copy);
        ov_xml_node_free(again);
        ov_xml_node_free(doc);
    }

    free(input);
    return 0;
}
