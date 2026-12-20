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

    uint8_t *rp_b64 = NULL;
    size_t rp_b64_len = 0;
    FUZZ_CHECK(ov_base64_url_encode(g_rp_id_hash, sizeof(g_rp_id_hash), &rp_b64,
                                    &rp_b64_len));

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

    char auth_json[1024] = {0};
    int n = snprintf(
        auth_json, sizeof(auth_json),
        "{\"auth\":{\"cred1\":{"
        "\"credential_id\":\"cred1\",\"sign_count\":1,"
        "\"rp_id_hash\":\"%.*s\","
        "\"certificate\":{\"type\":2,\"alg\":-7,\"crv\":1,"
        "\"x\":\"axfR8uEsQkf4vOblY6RA8ncDfYEt6zOg9KE5RdiYwpY\","
        "\"y\":\"T-NC4v4af5uO5-tKfA-eFivOM1drMV7Oy7ZAaDe_UfU\"}}}}",
        (int)rp_b64_len, (const char *)rp_b64);
    free(rp_b64);
    FUZZ_CHECK(n > 0 && (size_t)n < sizeof(auth_json));

    ov_value *ud = ov_value_json_decode(auth_json);
    FUZZ_CHECK(ud);
    FUZZ_CHECK(ov_vocs_db_set_user_data(g_db, "alice", ud));
    ov_value_free(ud);

    g_wa = ov_webauthn_create((ov_webauthn_config){
        .loop = g_loop,
        .db = g_db,
        .rp_name = "openvocs",
        .challenge_timeout_usecs = 60000000,
        .max_challenges = 64,
    });
    FUZZ_CHECK(g_wa);
    FUZZ_CHECK(ov_webauthn_user_has_credentials(g_wa, "alice"));
}

static void run_assertion(const char *cd_json, size_t cd_len,
                          const uint8_t *auth_data, size_t ad_len,
                          const uint8_t *sig, size_t sig_len) {

    uint8_t *cd_b64 = NULL;
    size_t cd_b64_len = 0;
    uint8_t *ad_b64 = NULL;
    size_t ad_b64_len = 0;
    uint8_t *sig_b64 = NULL;
    size_t sig_b64_len = 0;

    if (ov_base64_url_encode((const uint8_t *)cd_json, cd_len, &cd_b64,
                             &cd_b64_len) &&
        ov_base64_url_encode(auth_data, ad_len, &ad_b64, &ad_b64_len) &&
        ov_base64_url_encode(sig, sig_len, &sig_b64, &sig_b64_len)) {

        ov_value *msg = ov_value_object();
        ov_value *resp = ov_value_object();
        ov_value_object_set(msg, "id", ov_value_string("cred1"));
        ov_value_object_set(resp, "clientDataJSON",
                            ov_value_string((const char *)cd_b64));
        ov_value_object_set(resp, "authenticatorData",
                            ov_value_string((const char *)ad_b64));
        ov_value_object_set(resp, "signature",
                            ov_value_string((const char *)sig_b64));
        ov_value_object_set(msg, "response", resp);

        (void)ov_webauthn_process_login_challenge(g_wa, "alice", msg);
        ov_value_free(msg);
    }

    free(cd_b64);
    free(ad_b64);
    free(sig_b64);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    init_env();

    if (size < 2)
        return 0;

    uint8_t mode = data[0] & 0x03;
    const uint8_t *body = data + 1;
    size_t body_len = size - 1;

    /* 1. Feed arbitrary JSON directly into login assertion verifier */
    if (0 == mode) {
        char *str = fuzz_copy_string(body, body_len);
        ov_value *raw = ov_value_json_decode(str);
        free(str);
        if (raw) {
            (void)ov_webauthn_process_login_challenge(g_wa, "alice", raw);
            raw = ov_value_free(raw);
        }
    }

    /* 2. Issue a real login challenge and test assertion verification */
    ov_value *opts =
        ov_webauthn_create_login_challenge(g_wa, "alice", "example.test");
    if (!opts)
        return 0;

    const char *challenge =
        ov_value_get_string(ov_value_pointer_get(opts, "/challenge"));
    if (challenge) {
        char cd_json[512] = {0};
        int n = 0;

        if (3 == mode) {
            /* Mutate clientDataJSON origin/type fields */
            n = snprintf(cd_json, sizeof(cd_json),
                         "{\"type\":\"webauthn.get\",\"challenge\":\"%s\","
                         "\"origin\":\"https://%.*s\"}",
                         challenge, (int)(body_len > 64 ? 64 : body_len),
                         (const char *)body);
        } else {
            n = snprintf(cd_json, sizeof(cd_json),
                         "{\"type\":\"webauthn.get\",\"challenge\":\"%s\","
                         "\"origin\":\"https://example.test\"}",
                         challenge);
        }

        if (n > 0 && (size_t)n < sizeof(cd_json)) {
            if (0 == mode) {
                /* Raw authenticatorData + signature */
                size_t split = body_len / 2;
                run_assertion(cd_json, (size_t)n, body, split, body + split,
                              body_len - split);
            } else {
                /* Mode 1-3: prepend valid SHA256("example.test") rpIdHash so
                 * flags, signCount rollback, and ECDSA-DER verification are
                 * directly exercised by the fuzzer. */
                uint8_t ad[37 + 64] = {0};
                memcpy(ad, g_rp_id_hash, 32);

                size_t consume = 0;
                ad[32] = (body_len > 0) ? (uint8_t)(body[0] | 0x01) : 0x01;
                if (body_len > 0) consume = 1;

                /* 4-byte big-endian signCount from fuzz input */
                for (size_t i = 0; i < 4 && consume < body_len; i++) {
                    ad[33 + i] = body[consume++];
                }

                size_t ad_len = 37;
                if (2 == mode && consume < body_len) {
                    /* Optional trailing extension bytes */
                    size_t extra = body_len - consume;
                    if (extra > 32) extra = 32;
                    memcpy(ad + 37, body + consume, extra);
                    ad_len += extra;
                    consume += extra;
                }

                const uint8_t *sig = body + consume;
                size_t sig_len = body_len - consume;
                run_assertion(cd_json, (size_t)n, ad, ad_len, sig, sig_len);
            }
        }
    }

    ov_value_free(opts);
    return 0;
}
