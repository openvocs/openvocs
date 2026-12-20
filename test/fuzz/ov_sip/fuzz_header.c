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
        @file           fuzz_header.c
        @brief          Fuzz target for ov_sip_header, URI/Via/Address/CSeq
                        parsers, datagram parsing, validation, and composition.
*/
#include "fuzz.h"

#include <ov_sip/ov_sip_header.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (size > 8192)
        return 0;

    uint8_t *raw = fuzz_copy(data, size);
    ov_memory_pointer in = {.start = raw, .length = size};

    /* 1. URI parsing & equivalence reflexivity */
    ov_sip_uri uri = {0};
    if (ov_sip_uri_parse(in, &uri)) {
        if (uri.sip) {
            FUZZ_CHECK(ov_sip_uri_equal(&uri, &uri));
            uint16_t port = ov_sip_uri_port(&uri);
            FUZZ_CHECK(0 != port);
        }
        (void)ov_sip_params_get(&uri.params, "transport");
        (void)ov_sip_params_get(&uri.params, "lr");
        (void)ov_sip_params_get(&uri.params, "maddr");
    }

    char *str = fuzz_copy_string(data, size);
    ov_sip_uri uri2 = {0};
    (void)ov_sip_uri_parse_string(str, &uri2);
    free(str);

    /* 2. Individual header value parsers */
    ov_sip_address addr = {0};
    if (ov_sip_address_parse(in, &addr)) {
        (void)ov_sip_params_get(&addr.params, "tag");
        (void)ov_sip_params_get(&addr.params, "expires");
        if (!addr.wildcard && addr.uri.start) {
            ov_sip_uri inner = {0};
            (void)ov_sip_uri_parse(addr.uri, &inner);
        }
    }

    ov_sip_via via = {0};
    if (ov_sip_via_parse(in, &via)) {
        (void)ov_sip_params_get(&via.params, "branch");
        (void)ov_sip_params_get(&via.params, "received");
        (void)ov_sip_params_get(&via.params, "rport");
    }

    ov_sip_cseq cseq = {0};
    (void)ov_sip_cseq_parse(in, &cseq);

    uint32_t num = 0;
    (void)ov_sip_number_parse(in, &num);

    /* 3. Comma-separated value iterator */
    size_t offset = 0;
    ov_memory_pointer item = {0};
    size_t guard = 0;
    while (ov_sip_value_next(in, &offset, &item)) {
        FUZZ_CHECK(offset <= size + 1);
        if (item.start)
            FUZZ_CHECK((item.start >= raw) &&
                       (item.start + item.length <= raw + size));
        ov_sip_address a = {0};
        (void)ov_sip_address_parse(item, &a);
        if (++guard > 256)
            break;
    }

    /* 4. Datagram parsing, RFC 3261 validation & response composition */
    ov_sip_message_config cfg = {
        .header.capacity = 32,
        .header.max_bytes_method_name = 32,
        .header.max_bytes_line = 2048,
        .buffer.default_size = 512,
        .buffer.max_size = 16384,
    };

    ov_sip_message *msg = ov_sip_parse_datagram(raw, size, cfg);
    if (msg) {
        uint16_t code = 0;
        bool valid = ov_sip_message_validate(msg, &code);

        ov_memory_pointer method = {0};
        (void)ov_sip_message_method(msg, &method);
        (void)ov_sip_message_method_is(msg, OV_SIP_METHOD_INVITE);

        ov_sip_via mvia = {0};
        ov_sip_address mfrom = {0}, mto = {0}, mcontact = {0};
        ov_sip_cseq mcseq = {0};
        ov_memory_pointer mcid = {0};
        uint32_t mexp = 0;

        (void)ov_sip_message_get_via(msg, &mvia);
        (void)ov_sip_message_get_from(msg, &mfrom);
        (void)ov_sip_message_get_to(msg, &mto);
        (void)ov_sip_message_get_cseq(msg, &mcseq);
        (void)ov_sip_message_get_call_id(msg, &mcid);
        (void)ov_sip_message_get_contact(msg, &mcontact);
        (void)ov_sip_message_get_number(msg, OV_SIP_EXPIRES, &mexp);
        (void)ov_sip_message_has_token(msg, OV_SIP_ALLOW, "INVITE");
        (void)ov_sip_message_has_token(msg, OV_SIP_REQUIRE, "100rel");

        ov_sip_value_iterator vit = {0};
        ov_memory_pointer val = {0};
        size_t vguard = 0;
        while (ov_sip_message_value_next(msg, OV_SIP_RECORD_ROUTE, &vit, &val)) {
            if (++vguard > 64)
                break;
        }

        if (valid && !ov_sip_message_is_response(msg)) {
            ov_sip_message *resp =
                ov_sip_message_create_response(msg, 200, NULL, "fuzztag");
            if (resp) {
                resp =
                    ov_sip_message_finish(resp, NULL, (ov_memory_pointer){0});
                ov_sip_message_free(resp);
            }
        }

        ov_sip_message_free(msg);
    }

    free(raw);
    return 0;
}
