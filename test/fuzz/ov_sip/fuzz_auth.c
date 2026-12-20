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
        @file           fuzz_auth.c
        @brief          Fuzz target for ov_sip_auth (RFC 3261/7616/8760 Digest
                        challenge/credentials parsing, verification, and nonces).
*/
#include "fuzz.h"

#include <ov_sip/ov_sip_auth.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (size > 4096)
        return 0;

    uint8_t *raw = fuzz_copy(data, size);
    ov_memory_pointer in = {.start = raw, .length = size};

    /* 1. Algorithm parser */
    ov_sip_auth_algorithm alg = ov_sip_auth_algorithm_from_string(raw, size);
    if (OV_SIP_AUTH_ALGORITHM_UNKNOWN != alg)
        FUZZ_CHECK(NULL != ov_sip_auth_algorithm_to_string(alg));

    /* 2. Challenge parser + round-trip credentials create/parse/verify */
    ov_sip_auth_challenge challenge = {0};
    if (ov_sip_auth_challenge_parse(in, &challenge)) {
        const char *body_str = "v=0\r\n";
        ov_memory_pointer body = {.start = (uint8_t *)body_str,
                                  .length = strlen(body_str)};

        char *hdr = ov_sip_auth_credentials_create(
            &challenge, "alice", "secret", "INVITE", "sip:bob@example.com",
            body, 1);
        if (hdr) {
            ov_sip_auth_credentials parsed = {0};
            FUZZ_CHECK(ov_sip_auth_credentials_parse(
                ov_sip_pointer_from_string(hdr), &parsed));
            if (parsed.userhash) {
                FUZZ_CHECK(!ov_sip_auth_credentials_verify(
                    &parsed, "secret", "INVITE", body));
            } else {
                FUZZ_CHECK(ov_sip_auth_credentials_verify(
                    &parsed, "secret", "INVITE", body));
            }
            free(hdr);
        }
    }

    /* 3. Credentials parser + verifier on raw untrusted input */
    ov_sip_auth_credentials creds = {0};
    if (ov_sip_auth_credentials_parse(in, &creds)) {
        (void)ov_sip_auth_credentials_verify(&creds, "secret", "REGISTER",
                                             (ov_memory_pointer){0});
        (void)ov_sip_auth_credentials_verify(&creds, "secret", "INVITE", in);
    }

    /* 4. Stateless nonce validator on raw untrusted input */
    static const uint8_t secret[32] =
        "ov_sip_fuzz_nonce_secret_key_012";
    ov_sip_auth_nonce_state ns =
        ov_sip_auth_nonce_check(secret, sizeof(secret), in, 1700000000ULL, 300);
    /* Random fuzzer input without knowledge of secret must not validate */
    (void)ns;

    free(raw);
    return 0;
}
