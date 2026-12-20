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

#include <openssl/sha.h>
#include <ov_base/ov_base64.h>
#include <ov_net/ov_event_loop.h>
#include <ov_value/ov_value.h>
#include <ov_vocs_db/ov_vocs_db.h>
#include <ov_webauthn/ov_webauthn.h>

static ov_event_loop *g_loop = NULL;
static ov_vocs_db *g_db = NULL;
static ov_webauthn *g_wa = NULL;
static uint8_t g_rp_id_hash[32] = {0};

static void init_env(void) {

    if (g_wa)
        return;

    fuzz_setup();

    SHA256((const uint8_t *)"example.test", strlen("example.test"),
           g_rp_id_hash);

    g_loop = ov_event_loop_default(ov_event_loop_config_default());
    FUZZ_CHECK(g_loop);

    g_db = ov_vocs_db_create((ov_vocs_db_config){0});
    FUZZ_CHECK(g_db);

    FUZZ_CHECK(ov_vocs_db_create_entity(g_db, OV_VOCS_DB_DOMAIN, "example.test",
                                        OV_VOCS_DB_SCOPE_DOMAIN,
                                        "example.test"));
    FUZZ_CHECK(ov_vocs_db_create_entity(g_db, OV_VOCS_DB_USER, "alice",
                                        OV_VOCS_DB_SCOPE_DOMAIN,
                                        "example.test"));

    g_wa = ov_webauthn_create((ov_webauthn_config){
        .loop = g_loop,
        .db = g_db,
        .rp_name = "openvocs",
        .challenge_timeout_usecs = 60000000,
        .max_challenges = 64,
    });
    FUZZ_CHECK(g_wa);
}

static void clear_user_credentials(void) {

    ov_value *empty = ov_value_object();
    if (empty) {
        (void)ov_vocs_db_set_user_data(g_db, "alice", empty);
        ov_value_free(empty);
    }
}

static void submit_registration(const char *cd_json, size_t cd_len,
                                const uint8_t *att_bytes, size_t att_len,
                                bool first_only) {

    uint8_t *cd_b64 = NULL;
    size_t cd_b64_len = 0;
    uint8_t *att_b64 = NULL;
    size_t att_b64_len = 0;

    if (ov_base64_url_encode((const uint8_t *)cd_json, cd_len, &cd_b64,
                             &cd_b64_len) &&
        ov_base64_url_encode(att_bytes, att_len, &att_b64, &att_b64_len)) {

        ov_value *msg = ov_value_object();
        ov_value *resp = ov_value_object();
        /* Base64url of "cred" (matches authData credId below) */
        ov_value_object_set(msg, "id", ov_value_string("Y3JlZA"));
        ov_value_object_set(resp, "clientDataJSON",
                            ov_value_string((const char *)cd_b64));
        ov_value_object_set(resp, "attestationObject",
                            ov_value_string((const char *)att_b64));
        ov_value_object_set(msg, "response", resp);

        bool stored = false;
        if (first_only) {
            stored = ov_webauthn_process_registration_challenge_ex(
                g_wa, "alice", msg, true);
        } else {
            stored =
                ov_webauthn_process_registration_challenge(g_wa, "alice", msg);
        }
        ov_value_free(msg);

        /* Keep DB bounded across millions of iterations */
        if (stored) {
            clear_user_credentials();
        }
    }

    free(cd_b64);
    free(att_b64);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    init_env();

    if (size < 2)
        return 0;

    uint8_t mode = data[0] & 0x03;
    const uint8_t *body = data + 1;
    size_t body_len = size - 1;

    /* 1. Feed arbitrary JSON directly into registration verifier */
    if (0 == mode) {
        char *str = fuzz_copy_string(body, body_len);
        ov_value *raw = ov_value_json_decode(str);
        free(str);
        if (raw) {
            if (ov_webauthn_process_registration_challenge(g_wa, "alice", raw))
                clear_user_credentials();
            raw = ov_value_free(raw);
        }
    }

    /* 2. Issue a real challenge and exercise raw + structured attestation CBOR */
    ov_value *opts =
        ov_webauthn_create_registration_challenge(g_wa, "alice", "example.test");
    if (!opts)
        return 0;

    const char *challenge =
        ov_value_get_string(ov_value_pointer_get(opts, "/challenge"));
    if (challenge) {
        char cd_json[512] = {0};
        int n = snprintf(cd_json, sizeof(cd_json),
                         "{\"type\":\"webauthn.create\",\"challenge\":\"%s\","
                         "\"origin\":\"https://example.test\"}",
                         challenge);

        if (n > 0 && (size_t)n < sizeof(cd_json)) {
            if (0 == mode) {
                submit_registration(cd_json, (size_t)n, body, body_len, false);
            } else {
                /* Build a valid CBOR attestationObject {"fmt":"none","attStmt":{},
                 * "authData": <bytes>} with valid SHA256("example.test") rpIdHash
                 * so parse_auth_data(), COSE key decoding, and P-256 curve checks
                 * are directly fuzzed. */
                size_t header_len = 32 + 1 + 4 + 16 + 2 + 4; /* 59 bytes */
                size_t cose_len = body_len;
                if (cose_len > 2048) cose_len = 2048;

                uint8_t *ad = calloc(1, header_len + cose_len);
                if (ad) {
                    memcpy(ad, g_rp_id_hash, 32);
                    ad[32] = (1 == mode) ? 0x41 : (uint8_t)(body[0] | 0x41);
                    /* signCount = 0, aaguid = 0, credIdLen = 4, credId = "cred" */
                    ad[53] = 0x00;
                    ad[54] = 0x04;
                    memcpy(ad + 55, "cred", 4);
                    if (cose_len > 0)
                        memcpy(ad + header_len, body, cose_len);

                    ov_value *att_obj = ov_value_object();
                    ov_value_object_set(att_obj, "fmt", ov_value_string("none"));
                    ov_value_object_set(att_obj, "attStmt", ov_value_object());
                    ov_value_object_set(
                        att_obj, "authData",
                        ov_value_bytes(ad, header_len + cose_len));

                    uint8_t *cbor_buf = NULL;
                    size_t cbor_len = 0;
                    if (ov_value_cbor_encode(att_obj, &cbor_buf, &cbor_len)) {
                        submit_registration(cd_json, (size_t)n, cbor_buf,
                                            cbor_len, (2 == mode));
                        free(cbor_buf);
                    }
                    ov_value_free(att_obj);
                    free(ad);
                }
            }
        }
    }

    ov_value_free(opts);
    return 0;
}
