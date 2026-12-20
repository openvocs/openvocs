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
        @file           fuzz_dialog.c
        @brief          Fuzz target for ov_sip_dialog (RFC 3261 section 12
                        dialog creation, matching, CSeq, target refresh, routes).
*/
#include "fuzz.h"

#include <ov_sip/ov_sip_dialog.h>

static void exercise_dialog(ov_sip_dialog *dlg, const ov_sip_message *m3) {

    if (!dlg)
        return;

    if (m3) {
        (void)ov_sip_dialog_matches(dlg, m3);
        uint16_t code = 0;
        (void)ov_sip_dialog_check_request(dlg, m3, &code);
        (void)ov_sip_dialog_update_target(dlg, m3);
    }

    char *ruri = ov_sip_dialog_request_uri(dlg);
    char *hop = ov_sip_dialog_next_hop(dlg);

    if (ruri) {
        ov_sip_message *req = ov_sip_create_request((ov_sip_message_config){0},
                                                    OV_SIP_VERSION,
                                                    OV_SIP_METHOD_BYE, ruri);
        if (req) {
            uint32_t cseq = 0;
            if (ov_sip_message_add_header(
                    req, OV_SIP_VIA,
                    "SIP/2.0/UDP 127.0.0.1:5060;branch=z9hG4bKfuzz") &&
                ov_sip_dialog_add_header(dlg, req, OV_SIP_METHOD_BYE, &cseq)) {
                req = ov_sip_message_finish(req, NULL, (ov_memory_pointer){0});
            }
            ov_sip_message_free(req);
        }
    }

    free(ruri);
    free(hop);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (size > 8192)
        return 0;

    /* Split input on NUL bytes into up to 3 SIP messages */
    const uint8_t *parts[3] = {0};
    size_t lens[3] = {0};
    size_t nparts = 0;

    size_t start = 0;
    for (size_t i = 0; i <= size && nparts < 3; i++) {
        if ((i == size) || (0 == data[i])) {
            parts[nparts] = data + start;
            lens[nparts] = i - start;
            nparts++;
            start = i + 1;
        }
    }

    ov_sip_message_config cfg = {
        .header.capacity = 32,
        .header.max_bytes_method_name = 32,
        .header.max_bytes_line = 2048,
        .buffer.default_size = 512,
        .buffer.max_size = 8192,
    };

    ov_sip_message *msgs[3] = {0};
    for (size_t i = 0; i < nparts; i++) {
        if (lens[i] > 0) {
            uint8_t *copy = fuzz_copy(parts[i], lens[i]);
            msgs[i] = ov_sip_parse_datagram(copy, lens[i], cfg);
            free(copy);
        }
    }

    const ov_sip_message *m1 = msgs[0];
    const ov_sip_message *m2 = (nparts >= 2) ? msgs[1] : NULL;
    const ov_sip_message *m3 = (nparts >= 3) ? msgs[2] : m2;

    if (m1) {
        ov_sip_dialog *uas = ov_sip_dialog_create_uas(m1, "fuzzlocaltag");
        exercise_dialog(uas, m3 ? m3 : m1);
        ov_sip_dialog_free(uas);

        if (m2) {
            ov_sip_dialog *uac = ov_sip_dialog_create_uac(m1, m2);
            exercise_dialog(uac, m3 ? m3 : m2);
            ov_sip_dialog_free(uac);
        }
    }

    for (size_t i = 0; i < 3; i++)
        ov_sip_message_free(msgs[i]);

    return 0;
}
