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

#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

#include <ov_base/ov_base64.h>
#include <ov_license/ov_license.h>
#include <ov_value/ov_value.h>

static char *g_priv_pem = NULL;
static char *g_pub_pem = NULL;
static EVP_PKEY *g_priv_key = NULL;

static void free_keys(void) {

    EVP_PKEY_free(g_priv_key);
    g_priv_key = NULL;
    free(g_priv_pem);
    free(g_pub_pem);
    g_priv_pem = NULL;
    g_pub_pem = NULL;
}

static void ensure_keys(void) {

    if (g_pub_pem)
        return;

    if (ov_license_keygen_pem(&g_priv_pem, &g_pub_pem)) {
        BIO *bio = BIO_new_mem_buf(g_priv_pem, (int)strlen(g_priv_pem));
        if (bio) {
            g_priv_key = PEM_read_bio_PrivateKey(bio, NULL, NULL, NULL);
            BIO_free(bio);
        }
        atexit(free_keys);
    }
}

static char *sign_payload_envelope(const uint8_t *payload, size_t len) {

    if (!g_priv_key || !payload || len == 0)
        return NULL;

    uint8_t sig[64] = {0};
    size_t sig_len = sizeof(sig);
    EVP_MD_CTX *mctx = EVP_MD_CTX_new();
    bool ok = mctx &&
              (1 == EVP_DigestSignInit(mctx, NULL, NULL, NULL, g_priv_key)) &&
              (1 == EVP_DigestSign(mctx, sig, &sig_len, payload, len)) &&
              (sig_len == sizeof(sig));
    EVP_MD_CTX_free(mctx);
    if (!ok) {
        ERR_clear_error();
        return NULL;
    }

    uint8_t *b64_p = NULL, *b64_s = NULL;
    size_t b64_p_len = 0, b64_s_len = 0;
    char *out = NULL;

    if (ov_base64_encode(payload, len, &b64_p, &b64_p_len) &&
        ov_base64_encode(sig, sizeof(sig), &b64_s, &b64_s_len)) {
        ov_value *env = ov_value_object();
        if (env &&
            ov_value_object_set(env, "version",
                                ov_value_int(OV_LICENSE_FORMAT_VERSION)) &&
            ov_value_object_set(env, "payload",
                                ov_value_string((const char *)b64_p)) &&
            ov_value_object_set(env, "signature",
                                ov_value_string((const char *)b64_s))) {
            out = ov_value_json_encode(env);
        }
        ov_value_free(env);
    }

    free(b64_p);
    free(b64_s);
    return out;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();
    ensure_keys();

    if (size > 4096)
        return 0;

    char *str = fuzz_copy_string(data, size);

    /* 1. ISO-8601 time parser */
    int64_t epoch = 0;
    if (ov_license_time_parse_iso8601(str, &epoch)) {
        char fmt[32] = {0};
        (void)ov_license_time_format_iso8601(epoch, fmt, sizeof(fmt));
    }

    /* 2. Unverified license decode */
    ov_license *lic = NULL;
    if (ov_license_decode_unverified(str, &lic)) {
        FUZZ_CHECK(lic != NULL);
        (void)ov_license_has_feature(lic, "siem");
        ov_value *v = ov_license_to_value(lic);
        ov_value_free(v);
        ov_license_free(lic);
        lic = NULL;
    }

    /* 3. Raw signed license & CRL verification */
    if (g_pub_pem) {
        (void)ov_license_verify(str, g_pub_pem, 1765843200, NULL, &lic);
        ov_license_free(lic);
        lic = NULL;

        ov_license_crl *crl = NULL;
        if (ov_license_crl_verify(str, g_pub_pem, &crl)) {
            FUZZ_CHECK(crl != NULL);
            ov_value *v = ov_license_crl_to_value(crl);
            ov_value_free(v);
            ov_license_crl_free(crl);
        }

        /* 4. Sign fuzz payload with g_priv_pem so license_from_value(),
         *    crl_from_value(), and evaluate_license() are deeply fuzzed. */
        char *signed_env = sign_payload_envelope(data, size);
        if (signed_env) {
            ov_license_crl *parsed_crl = NULL;
            if (ov_license_crl_verify(signed_env, g_pub_pem, &parsed_crl)) {
                FUZZ_CHECK(parsed_crl != NULL);
                ov_value *v = ov_license_crl_to_value(parsed_crl);
                ov_value_free(v);
                (void)ov_license_crl_find(parsed_crl, "LIC-1");
            }

            (void)ov_license_verify(signed_env, g_pub_pem, 1765843200,
                                    parsed_crl, &lic);
            if (lic) {
                (void)ov_license_has_feature(lic, "siem");
                ov_value *v = ov_license_to_value(lic);
                ov_value_free(v);
                ov_license_free(lic);
                lic = NULL;
            }

            ov_license_crl_free(parsed_crl);
            free(signed_env);
        }
    }

    /* 5. Store config parsing from JSON */
    ov_value *val = ov_value_json_parse(str, size, ov_value_config_default(),
                                        NULL);
    if (val) {
        bool configured = false;
        uint64_t reload_usec = 0;
        (void)ov_license_store_config_from_value(val, &configured,
                                                 &reload_usec);
        ov_value_free(val);
    }

    free(str);
    return 0;
}
