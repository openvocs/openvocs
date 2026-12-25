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
*/
#include "fuzz.h"

#include <ov_log/ov_log.h>
#include <ov_xml/ov_xml.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    size_t events;
    size_t abort_after;
} sax_ctx;

static bool on_decl(const char *v, const char *e, int s, void *ud) {
    (void)v;
    (void)e;
    (void)s;
    sax_ctx *c = (sax_ctx *)ud;
    return (++c->events < c->abort_after);
}

static bool on_start(const char *name, const ov_xml_attribute *attrs,
                     size_t count, void *ud) {
    if (!name) abort();
    for (size_t i = 0; i < count; i++) {
        if (!attrs[i].name || !attrs[i].value) abort();
    }
    sax_ctx *c = (sax_ctx *)ud;
    return (++c->events < c->abort_after);
}

static bool on_end(const char *name, void *ud) {
    if (!name) abort();
    sax_ctx *c = (sax_ctx *)ud;
    return (++c->events < c->abort_after);
}

static bool on_text(const char *text, size_t len, void *ud) {
    (void)text;
    (void)len;
    sax_ctx *c = (sax_ctx *)ud;
    return (++c->events < c->abort_after);
}

static bool on_pi(const char *target, const char *data, void *ud) {
    if (!target) abort();
    (void)data;
    sax_ctx *c = (sax_ctx *)ud;
    return (++c->events < c->abort_after);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    static bool muted = false;
    if (!muted) {
        ov_log_mute();
        muted = true;
    }

    if (size < 2) {
        return 0;
    }

    uint8_t flags = data[0];
    const char *xml = (const char *)(data + 1);
    size_t xml_len = size - 1;

    /* Bits 6 and 7 select the limits of depth and attributes, so that
     * inputs at and beyond each limit are parsed: the profile 0 is the one
     * of the seeds */
    static const size_t max_depth[4] = {32, 1, 2, 4};
    static const size_t max_attributes[4] = {64, 1, 2, 3};

    ov_xml_config cfg = ov_xml_config_default();
    cfg.limits.max_depth = max_depth[(flags >> 6) & 0x03u];
    cfg.limits.max_nodes = 4096;
    cfg.limits.max_attributes = max_attributes[(flags >> 6) & 0x03u];
    if (0x80u & flags) {
        // a random depth and count of attributes of the low bits
        cfg.limits.max_depth += (size_t)(flags & 0x07u);
        cfg.limits.max_attributes += (size_t)((flags >> 3) & 0x07u);
    }
    cfg.limits.max_name_length = 256;
    cfg.limits.max_text_length = 65536;
    cfg.limits.max_input_size = 65536;
    cfg.options.preserve_whitespace = (flags & 0x01u) != 0;
    cfg.options.include_comments = (flags & 0x02u) != 0;
    cfg.options.include_pi = (flags & 0x04u) != 0;

    ov_xml_error err = {0};
    ov_xml_node *doc = ov_xml_parse(xml, xml_len, cfg, &err);
    const bool accepted = (NULL != doc);

    if (doc) {
        /* parse -> encode -> parse -> encode: the same document again. The
         * encoding may be longer than the input (escaped characters), the
         * input size is the only limit it may exceed */
        char *compact = ov_xml_encode(doc);
        if (compact) {
            ov_xml_config cfg2 = cfg;
            size_t compact_len = strlen(compact);
            if (cfg2.limits.max_input_size < compact_len)
                cfg2.limits.max_input_size = compact_len;

            ov_xml_error err2 = {0};
            ov_xml_node *roundtrip =
                ov_xml_parse(compact, compact_len, cfg2, &err2);
            if (!roundtrip) {
                fprintf(stderr, "re-parse of the encoding failed: %s\n%s\n",
                        err2.message, compact);
                abort();
            }

            char *again = ov_xml_encode(roundtrip);
            if (!again || (0 != strcmp(compact, again))) {
                fprintf(stderr, "encoding differs after re-parse:\n%s\n%s\n",
                        compact, again ? again : "(null)");
                abort();
            }

            free(again);
            ov_xml_node_free(roundtrip);
            free(compact);
        }

        char *pretty = ov_xml_encode_pretty(doc, (size_t)((flags >> 3) & 0x03u) + 1u);
        free(pretty);

        ov_xml_node *copy = ov_xml_node_copy(doc);
        ov_xml_node *root = ov_xml_document_root(doc);
        if (root) {
            char *txt = ov_xml_element_text(root);
            free(txt);
            char pfx[32] = {0};
            (void)ov_xml_element_prefix(root, pfx, sizeof(pfx));
            (void)ov_xml_element_local_name(root);
            (void)ov_xml_element_resolve_namespace(root, NULL);
            (void)ov_xml_element_resolve_namespace(root, pfx);
            (void)ov_xml_element_find_path(doc, "root/item");
            const char *root_name = ov_xml_node_get_name(root);
            if (root_name && (root != ov_xml_element_find_path(doc, root_name)))
                abort();
        }

        ov_xml_node_free(copy);
        ov_xml_node_free(doc);
    }

    ov_xml_sax_callbacks cbs = {
        .on_declaration = on_decl,
        .on_start_element = on_start,
        .on_end_element = on_end,
        .on_text = on_text,
        .on_cdata = on_text,
        .on_comment = on_text,
        .on_pi = on_pi,
    };

    sax_ctx ctx = {
        .events = 0,
        .abort_after = (flags & 0x20u) ? (size_t)((flags & 0x1fu) + 1u) : 100000u,
    };

    /* What the DOM accepts the SAX parser does as well, unless a callback
     * ends it */
    const bool parsed = ov_xml_sax_parse(xml, xml_len, cfg, cbs, &ctx, &err);
    if (accepted && !parsed && (ctx.events < ctx.abort_after)) {
        fprintf(stderr, "accepted by the DOM only: %s\n", err.message);
        abort();
    }

    return 0;
}
