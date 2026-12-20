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
#include "ov_pqc.c"

#include <ov_test/testrun.h>

#define TEST_CERT OPENVOCS_ROOT "/resources/certificate/openvocs.test.crt"
#define TEST_KEY OPENVOCS_ROOT "/resources/certificate/openvocs.test.key"

/*----------------------------------------------------------------------------*/

static void pump_bio(BIO *from_w, BIO *to_r) {

    char buf[16384];
    int n = 0;

    while ((n = BIO_read(from_w, buf, (int)sizeof(buf))) > 0) {
        BIO_write(to_r, buf, n);
    }
}

/*----------------------------------------------------------------------------*/

static bool run_mem_handshake(SSL_CTX *sctx, SSL_CTX *cctx, SSL **out_s,
                              SSL **out_c) {

    SSL *s = SSL_new(sctx);
    SSL *c = SSL_new(cctx);
    if (!s || !c) {
        SSL_free(s);
        SSL_free(c);
        return false;
    }

    BIO *sr = BIO_new(BIO_s_mem());
    BIO *sw = BIO_new(BIO_s_mem());
    BIO *cr = BIO_new(BIO_s_mem());
    BIO *cw = BIO_new(BIO_s_mem());
    if (!sr || !sw || !cr || !cw) {
        BIO_free(sr);
        BIO_free(sw);
        BIO_free(cr);
        BIO_free(cw);
        SSL_free(s);
        SSL_free(c);
        return false;
    }

    BIO_set_mem_eof_return(sr, -1);
    BIO_set_mem_eof_return(cr, -1);

    SSL_set_bio(s, sr, sw);
    SSL_set_bio(c, cr, cw);
    SSL_set_accept_state(s);
    SSL_set_connect_state(c);

    for (int i = 0; i < 40; i++) {
        SSL_do_handshake(c);
        pump_bio(cw, sr);
        SSL_do_handshake(s);
        pump_bio(sw, cr);
        if (SSL_is_init_finished(c) && SSL_is_init_finished(s))
            break;
    }

    bool ok = SSL_is_init_finished(c) && SSL_is_init_finished(s);
    if (ok) {
        *out_s = s;
        *out_c = c;
    } else {
        SSL_free(s);
        SSL_free(c);
    }

    return ok;
}

/*----------------------------------------------------------------------------*/

int test_ov_pqc_null_and_helpers(void) {

    testrun(!ov_pqc_configure_tls_ctx(NULL));
    testrun(!ov_pqc_configure_dtls_ctx(NULL));
    testrun(NULL == ov_pqc_get_negotiated_group_name(NULL));

    testrun(!ov_pqc_is_group_pqc(NULL));
    testrun(!ov_pqc_is_group_pqc("x25519"));
    testrun(!ov_pqc_is_group_pqc("secp256r1"));
    testrun(ov_pqc_is_group_pqc("X25519MLKEM768"));
    testrun(ov_pqc_is_group_pqc("SecP256r1MLKEM768"));
    testrun(ov_pqc_is_group_pqc("MLKEM1024"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_pqc_tls13_negotiation_and_fallback(void) {

    SSL_CTX *sctx = SSL_CTX_new(TLS_server_method());
    SSL_CTX *cctx = SSL_CTX_new(TLS_client_method());
    testrun(sctx && cctx);

    testrun(1 == SSL_CTX_use_certificate_chain_file(sctx, TEST_CERT));
    testrun(1 == SSL_CTX_use_PrivateKey_file(sctx, TEST_KEY, SSL_FILETYPE_PEM));
    testrun(1 == SSL_CTX_set_min_proto_version(sctx, TLS1_3_VERSION));
    testrun(1 == SSL_CTX_set_min_proto_version(cctx, TLS1_3_VERSION));
    testrun(ov_pqc_configure_tls_ctx(sctx));
    testrun(ov_pqc_configure_tls_ctx(cctx));

    SSL *s = NULL;
    SSL *c = NULL;
    testrun(run_mem_handshake(sctx, cctx, &s, &c));

    testrun(0 == strcmp("TLS_AES_256_GCM_SHA384", SSL_get_cipher_name(s)));

    const char *group = ov_pqc_get_negotiated_group_name(s);
    testrun(NULL != group);
    if (ov_pqc_is_supported()) {
        testrun(ov_pqc_is_group_pqc(group));
        testrun(0 == strcmp("X25519MLKEM768", group));
    }

    SSL_free(s);
    SSL_free(c);

    /* Classical-only client must fall back cleanly to X25519 */
    testrun(1 == SSL_CTX_set1_groups_list(cctx, "X25519"));
    testrun(run_mem_handshake(sctx, cctx, &s, &c));
    testrun(0 == strcmp("TLS_AES_256_GCM_SHA384", SSL_get_cipher_name(s)));
    group = ov_pqc_get_negotiated_group_name(s);
    testrun(NULL != group);
    testrun(!ov_pqc_is_group_pqc(group));

    SSL_free(s);
    SSL_free(c);
    SSL_CTX_free(sctx);
    SSL_CTX_free(cctx);

    /* Ensure HYBRID/CLASSICAL policies never downgrade an existing TLS 1.3 min */
    SSL_CTX *tls13 = SSL_CTX_new(TLS_server_method());
    testrun(tls13);
    testrun(1 == SSL_CTX_set_min_proto_version(tls13, TLS1_3_VERSION));
    testrun(ov_pqc_configure_tls_ctx_with_policy(tls13, OV_PQC_POLICY_HYBRID));
    testrun(TLS1_3_VERSION == SSL_CTX_get_min_proto_version(tls13));
    testrun(
        ov_pqc_configure_tls_ctx_with_policy(tls13, OV_PQC_POLICY_CLASSICAL));
    testrun(TLS1_3_VERSION == SSL_CTX_get_min_proto_version(tls13));
    SSL_CTX_free(tls13);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_pqc_dtls_negotiation_and_fallback(void) {

    SSL_CTX *sctx = SSL_CTX_new(DTLS_server_method());
    SSL_CTX *cctx = SSL_CTX_new(DTLS_client_method());
    testrun(sctx && cctx);

    testrun(1 == SSL_CTX_use_certificate_chain_file(sctx, TEST_CERT));
    testrun(1 == SSL_CTX_use_PrivateKey_file(sctx, TEST_KEY, SSL_FILETYPE_PEM));
    testrun(ov_pqc_configure_dtls_ctx(sctx));
    testrun(ov_pqc_configure_dtls_ctx(cctx));

    SSL *s = NULL;
    SSL *c = NULL;
    testrun(run_mem_handshake(sctx, cctx, &s, &c));

    const char *group = ov_pqc_get_negotiated_group_name(s);
    testrun(NULL != group);

#ifdef DTLS1_3_VERSION
    if (ov_pqc_is_supported()) {
        testrun(0 == strcmp("DTLSv1.3", SSL_get_version(s)));
        testrun(0 == strcmp("TLS_AES_256_GCM_SHA384", SSL_get_cipher_name(s)));
        testrun(ov_pqc_is_group_pqc(group));
        testrun(0 == strcmp("X25519MLKEM768", group));
    }
#endif

    SSL_free(s);
    SSL_free(c);

    /* DTLS 1.2-only classical client must fall back cleanly */
    testrun(1 == SSL_CTX_set_max_proto_version(cctx, DTLS1_2_VERSION));
    testrun(1 == SSL_CTX_set1_groups_list(cctx, "X25519"));
    testrun(run_mem_handshake(sctx, cctx, &s, &c));
    testrun(0 == strcmp("DTLSv1.2", SSL_get_version(s)));

    SSL_free(s);
    SSL_free(c);
    SSL_CTX_free(sctx);
    SSL_CTX_free(cctx);

    /* Ensure HYBRID/CLASSICAL policies never downgrade an existing TLS 1.3 min */
    SSL_CTX *tls13 = SSL_CTX_new(TLS_server_method());
    testrun(tls13);
    testrun(1 == SSL_CTX_set_min_proto_version(tls13, TLS1_3_VERSION));
    testrun(ov_pqc_configure_tls_ctx_with_policy(tls13, OV_PQC_POLICY_HYBRID));
    testrun(TLS1_3_VERSION == SSL_CTX_get_min_proto_version(tls13));
    testrun(
        ov_pqc_configure_tls_ctx_with_policy(tls13, OV_PQC_POLICY_CLASSICAL));
    testrun(TLS1_3_VERSION == SSL_CTX_get_min_proto_version(tls13));
    SSL_CTX_free(tls13);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_pqc_policies(void) {

    ov_pqc_policy p = OV_PQC_POLICY_CLASSICAL;
    testrun(!ov_pqc_policy_from_string("hybrid", NULL));
    testrun(ov_pqc_policy_from_string(NULL, &p) && p == OV_PQC_POLICY_HYBRID);
    testrun(ov_pqc_policy_from_string("", &p) && p == OV_PQC_POLICY_HYBRID);
    testrun(ov_pqc_policy_from_string("HYBRID", &p) &&
            p == OV_PQC_POLICY_HYBRID);
    testrun(ov_pqc_policy_from_string("strict", &p) &&
            p == OV_PQC_POLICY_STRICT);
    testrun(ov_pqc_policy_from_string("Classical", &p) &&
            p == OV_PQC_POLICY_CLASSICAL);
    testrun(!ov_pqc_policy_from_string("invalid", &p));

    testrun(0 == strcmp("hybrid", ov_pqc_policy_to_string(OV_PQC_POLICY_HYBRID)));
    testrun(0 == strcmp("strict", ov_pqc_policy_to_string(OV_PQC_POLICY_STRICT)));
    testrun(0 == strcmp("classical",
                        ov_pqc_policy_to_string(OV_PQC_POLICY_CLASSICAL)));

    if (!ov_pqc_is_supported())
        return testrun_log_success();

    /* Strict TLS server must negotiate ML-KEM with hybrid/strict client,
     * and MUST reject a classical-only client */
    SSL_CTX *sctx = SSL_CTX_new(TLS_server_method());
    SSL_CTX *cctx_strict = SSL_CTX_new(TLS_client_method());
    SSL_CTX *cctx_classical = SSL_CTX_new(TLS_client_method());
    testrun(sctx && cctx_strict && cctx_classical);

    testrun(1 == SSL_CTX_use_certificate_chain_file(sctx, TEST_CERT));
    testrun(1 == SSL_CTX_use_PrivateKey_file(sctx, TEST_KEY, SSL_FILETYPE_PEM));
    testrun(ov_pqc_configure_tls_ctx_with_policy(sctx, OV_PQC_POLICY_STRICT));
    testrun(ov_pqc_configure_tls_ctx_with_policy(cctx_strict,
                                                 OV_PQC_POLICY_STRICT));
    testrun(ov_pqc_configure_tls_ctx_with_policy(cctx_classical,
                                                 OV_PQC_POLICY_CLASSICAL));

    SSL *s = NULL;
    SSL *c = NULL;
    testrun(run_mem_handshake(sctx, cctx_strict, &s, &c));
    testrun(ov_pqc_is_group_pqc(ov_pqc_get_negotiated_group_name(s)));
    SSL_free(s);
    SSL_free(c);

    /* Classical-only client MUST fail handshake against STRICT server */
    testrun(!run_mem_handshake(sctx, cctx_classical, &s, &c));

    SSL_CTX_free(sctx);
    SSL_CTX_free(cctx_strict);
    SSL_CTX_free(cctx_classical);

#ifdef DTLS1_3_VERSION
    /* Strict DTLS server must negotiate DTLS 1.3 + ML-KEM and reject classical */
    sctx = SSL_CTX_new(DTLS_server_method());
    cctx_strict = SSL_CTX_new(DTLS_client_method());
    cctx_classical = SSL_CTX_new(DTLS_client_method());
    testrun(sctx && cctx_strict && cctx_classical);

    testrun(1 == SSL_CTX_use_certificate_chain_file(sctx, TEST_CERT));
    testrun(1 == SSL_CTX_use_PrivateKey_file(sctx, TEST_KEY, SSL_FILETYPE_PEM));
    testrun(ov_pqc_configure_dtls_ctx_with_policy(sctx, OV_PQC_POLICY_STRICT));
    testrun(ov_pqc_configure_dtls_ctx_with_policy(cctx_strict,
                                                  OV_PQC_POLICY_STRICT));
    testrun(ov_pqc_configure_dtls_ctx_with_policy(cctx_classical,
                                                  OV_PQC_POLICY_CLASSICAL));

    testrun(run_mem_handshake(sctx, cctx_strict, &s, &c));
    testrun(0 == strcmp("DTLSv1.3", SSL_get_version(s)));
    testrun(ov_pqc_is_group_pqc(ov_pqc_get_negotiated_group_name(s)));
    SSL_free(s);
    SSL_free(c);

    testrun(!run_mem_handshake(sctx, cctx_classical, &s, &c));

    SSL_CTX_free(sctx);
    SSL_CTX_free(cctx_strict);
    SSL_CTX_free(cctx_classical);
#endif

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_pqc_policy_details(void) {

    /* a policy which is none */

    ov_pqc_policy unknown = (ov_pqc_policy)99;

    testrun(0 == strcmp("hybrid", ov_pqc_policy_to_string(unknown)));
    testrun(0 == strcmp("hybrid", ov_pqc_policy_to_string(OV_PQC_POLICY_HYBRID)));
    testrun(0 == strcmp("strict", ov_pqc_policy_to_string(OV_PQC_POLICY_STRICT)));
    testrun(0 == strcmp("classical",
                        ov_pqc_policy_to_string(OV_PQC_POLICY_CLASSICAL)));

    ov_pqc_policy policy = OV_PQC_POLICY_STRICT;
    testrun(!ov_pqc_policy_from_string("hybrid", NULL));
    testrun(!ov_pqc_policy_from_string("none", &policy));
    testrun(!ov_pqc_policy_from_string("strict ", &policy));
    testrun(OV_PQC_POLICY_STRICT == policy);
    testrun(ov_pqc_policy_from_string(NULL, &policy));
    testrun(OV_PQC_POLICY_HYBRID == policy);
    testrun(ov_pqc_policy_from_string("STRICT", &policy));
    testrun(OV_PQC_POLICY_STRICT == policy);
    testrun(ov_pqc_policy_from_string("", &policy));
    testrun(OV_PQC_POLICY_HYBRID == policy);
    testrun(ov_pqc_policy_from_string("Classical", &policy));
    testrun(OV_PQC_POLICY_CLASSICAL == policy);

    testrun(!configure_ciphers_and_groups(NULL, OV_PQC_POLICY_HYBRID));
    testrun(!ov_pqc_configure_tls_ctx_with_policy(NULL, OV_PQC_POLICY_STRICT));
    testrun(!ov_pqc_configure_dtls_ctx_with_policy(NULL, OV_PQC_POLICY_STRICT));

    SSL_CTX *tls = SSL_CTX_new(TLS_method());
    SSL_CTX *dtls = SSL_CTX_new(DTLS_method());
    testrun(tls && dtls);

    testrun(!configure_ciphers_and_groups(&(Target){.ctx = tls}, unknown));
    testrun(!ov_pqc_configure_tls_ctx_with_policy(tls, unknown));
    testrun(!ov_pqc_configure_dtls_ctx_with_policy(dtls, unknown));

    /* TLS: at least 1.2, a minimum which is higher is kept */

    testrun(1 == SSL_CTX_set_min_proto_version(tls, TLS1_VERSION));
    testrun(ov_pqc_configure_tls_ctx_with_policy(tls, OV_PQC_POLICY_CLASSICAL));
    testrun(TLS1_2_VERSION == SSL_CTX_get_min_proto_version(tls));

    testrun(1 == SSL_CTX_set_min_proto_version(tls, TLS1_3_VERSION));
    testrun(ov_pqc_configure_tls_ctx_with_policy(tls, OV_PQC_POLICY_CLASSICAL));
    testrun(TLS1_3_VERSION == SSL_CTX_get_min_proto_version(tls));

    testrun(ov_pqc_configure_tls_ctx(tls));
    testrun(TLS1_3_VERSION == SSL_CTX_get_min_proto_version(tls));

    testrun(1 == SSL_CTX_set_min_proto_version(tls, 0));
    testrun(ov_pqc_configure_tls_ctx(tls));
    testrun(TLS1_2_VERSION == SSL_CTX_get_min_proto_version(tls));

    // the server decides, and nothing is negotiated again
    testrun(0 != (SSL_CTX_get_options(tls) & SSL_OP_CIPHER_SERVER_PREFERENCE));
#ifdef SSL_OP_NO_RENEGOTIATION
    testrun(0 != (SSL_CTX_get_options(tls) & SSL_OP_NO_RENEGOTIATION));
#endif

    /* DTLS: at least 1.2 */

    testrun(1 == SSL_CTX_set_min_proto_version(dtls, DTLS1_VERSION));
    testrun(
        ov_pqc_configure_dtls_ctx_with_policy(dtls, OV_PQC_POLICY_CLASSICAL));
    testrun(DTLS1_2_VERSION == SSL_CTX_get_min_proto_version(dtls));

#ifdef DTLS1_3_VERSION

    // a minimum of DTLS 1.3 is kept
    testrun(1 == SSL_CTX_set_min_proto_version(dtls, DTLS1_3_VERSION));
    testrun(
        ov_pqc_configure_dtls_ctx_with_policy(dtls, OV_PQC_POLICY_CLASSICAL));
    testrun(DTLS1_3_VERSION == SSL_CTX_get_min_proto_version(dtls));
    testrun(DTLS1_3_VERSION == SSL_CTX_get_max_proto_version(dtls));

    testrun(ov_pqc_configure_dtls_ctx(dtls));
    testrun(DTLS1_3_VERSION == SSL_CTX_get_min_proto_version(dtls));

#endif

    /* strict needs the groups: either it is refused, or the versions are
     * the ones with them only */

    SSL_CTX *strict = SSL_CTX_new(TLS_method());
    testrun(strict);

    if (ov_pqc_is_supported()) {

        testrun(
            ov_pqc_configure_tls_ctx_with_policy(strict, OV_PQC_POLICY_STRICT));
        testrun(TLS1_3_VERSION == SSL_CTX_get_min_proto_version(strict));

    } else {

        testrun(!ov_pqc_configure_tls_ctx_with_policy(strict,
                                                      OV_PQC_POLICY_STRICT));
    }

    SSL_CTX_free(strict);

    /* no group before a handshake */

    SSL *ssl = SSL_new(tls);
    testrun(ssl);
    testrun(NULL == ov_pqc_get_negotiated_group_name(ssl));
    SSL_free(ssl);

    /* names of groups */

    testrun(ov_pqc_is_group_pqc("ML-KEM-768"));
    testrun(ov_pqc_is_group_pqc("X25519KYBER768Draft00"));
    testrun(ov_pqc_is_group_pqc("p384_KYBER1024"));
    testrun(!ov_pqc_is_group_pqc(""));

    // the names are matched without case (lower case was no PQC group)
    testrun(ov_pqc_is_group_pqc("mlkem768"));
    testrun(ov_pqc_is_group_pqc("x25519mlkem768"));
    testrun(ov_pqc_is_group_pqc("ml-kem-1024"));
    testrun(ov_pqc_is_group_pqc("x25519Kyber768Draft00"));
    testrun(!ov_pqc_is_group_pqc("mlke"));
    testrun(!ov_pqc_is_group_pqc("ml-ke"));
    testrun(!ov_pqc_is_group_pqc("kybe"));
    testrun(!ov_pqc_is_group_pqc("X25519"));
    testrun(!ov_pqc_is_group_pqc("ML_KEM"));

    SSL_CTX_free(tls);
    SSL_CTX_free(dtls);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_pqc_groups_partial(void) {

    /* A context which accepts some groups of a list only (here: a name no
     * provider knows, as a group of a provider not loaded): the list as a
     * whole is refused, which failed strict and left hybrid with classical
     * groups only. The groups are tried one by one, the ones accepted
     * are set. */

    SSL_CTX *ctx = SSL_CTX_new(TLS_method());
    testrun(ctx);
    Target t = {.ctx = ctx};

    char set[PQC_GROUPS_MAX] = {0};
    char refused[PQC_GROUPS_MAX] = {0};

    // what was done: the whole list
    testrun(1 != t_set1_groups_list(&t, "X25519:NoSuchGroup:P-256"));
    ERR_clear_error();

    testrun(2 == set_groups_available(&t, "X25519:NoSuchGroup:P-256", set,
                                      sizeof(set), refused, sizeof(refused)));
    testrun(0 == strcmp("X25519:P-256", set));
    testrun(0 == strcmp("NoSuchGroup", refused));

    testrun(0 == set_groups_available(&t, "NoSuchGroup:Other", set,
                                      sizeof(set), refused, sizeof(refused)));
    testrun(0 == set[0]);
    testrun(0 == strcmp("NoSuchGroup:Other", refused));

    testrun(3 == set_groups_available(&t, OV_PQC_CLASSICAL_GROUPS, set,
                                      sizeof(set), refused, sizeof(refused)));
    testrun(0 == strcmp(OV_PQC_CLASSICAL_GROUPS, set));
    testrun(0 == refused[0]);

    // the room of the lists: a name of the longest list, one longer
    char name[PQC_GROUPS_MAX + 1] = {0};
    memset(name, 'A', PQC_GROUPS_MAX);

    name[PQC_GROUPS_MAX - 1] = 0;
    testrun(0 == set_groups_available(&t, name, set, sizeof(set), refused,
                                      sizeof(refused)));
    name[PQC_GROUPS_MAX - 1] = 'A';
    testrun(-1 == set_groups_available(&t, name, set, sizeof(set), refused,
                                       sizeof(refused)));

    char small[7] = {0};
    testrun(-1 == set_groups_available(&t, "X25519", small, 6, refused,
                                       sizeof(refused)));
    testrun(1 == set_groups_available(&t, "X25519", small, 7, refused,
                                      sizeof(refused)));
    testrun(0 == strcmp("X25519", small));

    testrun(-1 == set_groups_available(NULL, "X25519", set, sizeof(set),
                                       refused, sizeof(refused)));
    testrun(-1 == set_groups_available(&t, NULL, set, sizeof(set), refused,
                                       sizeof(refused)));

    testrun(has_pqc_group("X25519:X25519MLKEM768"));
    testrun(!has_pqc_group("X25519:P-256"));

    // the ML-KEM groups accepted are kept: one of them is enough
    if (ov_pqc_is_supported()) {

        testrun(2 == set_groups_available(&t, "NoSuchMLKEM:X25519MLKEM768:X25519",
                                          set, sizeof(set), refused,
                                          sizeof(refused)));
        testrun(has_pqc_group(set));
    }

    SSL_CTX_free(ctx);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_pqc_failure_changes_nothing(void) {

    /* A configuration which fails leaves the context as it was: it had the
     * protocol versions set (and ciphers and options), and failed with the
     * groups then */

    ov_pqc_policy unknown = (ov_pqc_policy)99;

    const SSL_METHOD *methods[] = {TLS_method(), DTLS_method()};

    for (size_t i = 0; i < 2; i++) {

        SSL_CTX *ctx = SSL_CTX_new(methods[i]);
        testrun(ctx);

        testrun(1 == SSL_CTX_set_min_proto_version(ctx, 0));
        testrun(1 == SSL_CTX_set_max_proto_version(ctx, 0));
        testrun(1 == SSL_CTX_set_cipher_list(ctx, "AES128-SHA"));
        SSL_CTX_clear_options(ctx, SSL_OP_CIPHER_SERVER_PREFERENCE);

        long options = (long)SSL_CTX_get_options(ctx);
        STACK_OF(SSL_CIPHER) *ciphers = SSL_CTX_get_ciphers(ctx);
        int count = sk_SSL_CIPHER_num(ciphers);
        testrun(count > 0);

        if (0 == i) {
            testrun(!ov_pqc_configure_tls_ctx_with_policy(ctx, unknown));
        } else {
            testrun(!ov_pqc_configure_dtls_ctx_with_policy(ctx, unknown));
        }

        testrun(0 == SSL_CTX_get_min_proto_version(ctx));
        testrun(0 == SSL_CTX_get_max_proto_version(ctx));
        testrun(options == (long)SSL_CTX_get_options(ctx));
        testrun(count == sk_SSL_CIPHER_num(SSL_CTX_get_ciphers(ctx)));

        // what succeeds is applied
        if (0 == i) {
            testrun(ov_pqc_configure_tls_ctx(ctx));
            testrun(TLS1_2_VERSION == SSL_CTX_get_min_proto_version(ctx));
        } else {
            testrun(ov_pqc_configure_dtls_ctx(ctx));
            testrun(DTLS1_2_VERSION == SSL_CTX_get_min_proto_version(ctx));
        }
        testrun(0 != (SSL_CTX_get_options(ctx) &
                      SSL_OP_CIPHER_SERVER_PREFERENCE));

        SSL_CTX_free(ctx);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#include <errno.h>
#include <openssl/provider.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

/* true if the context has the ML-KEM groups of the strict policy */
static bool has_pqc_groups(SSL_CTX *ctx) {

    SSL *ssl = SSL_new(ctx);
    bool result = ssl && (1 == SSL_set1_groups_list(ssl, OV_PQC_STRICT_GROUPS));

    SSL_free(ssl);
    ERR_clear_error();
    return result;
}

/* The checks of check_pqc_scratch_libctx, in a process of their own: the
 * library context of the default of the thread is one with nothing but the
 * null provider there (whatever the process loaded before the fork) */
static int scratch_libctx_child(void) {

    OSSL_LIB_CTX *empty = OSSL_LIB_CTX_new();
    if (!empty || !OSSL_PROVIDER_load(empty, "null"))
        return 2;

    OSSL_LIB_CTX *libctx = OSSL_LIB_CTX_new();
    if (!libctx || !OSSL_PROVIDER_load(libctx, "default"))
        return 3;

    /* What ov_pqc_is_supported found for the library context of the
     * default: none of the groups (with the default of before the fork it
     * was cached already) */
    (void)ov_pqc_is_supported();
    g_pqc_supported = false;

    OSSL_LIB_CTX_set0_default(empty);

    // nothing works with the library context of the default
    SSL_CTX *plain = SSL_CTX_new(TLS_method());
    if (plain) {
        SSL_CTX_free(plain);
        return 4;
    }
    ERR_clear_error();

    SSL_CTX *tls = SSL_CTX_new_ex(libctx, NULL, TLS_method());
    SSL_CTX *dtls = SSL_CTX_new_ex(libctx, NULL, DTLS_method());
    if (!tls || !dtls)
        return 5;

    if (!ov_pqc_configure_tls_ctx(tls))
        return 6;

    if (!ov_pqc_configure_dtls_ctx(dtls))
        return 7;

    if (TLS1_2_VERSION != SSL_CTX_get_min_proto_version(tls))
        return 8;

    /* The groups are the ones of the library context of the context: with
     * ML-KEM there, the strict policy is taken (it was refused, the default
     * has none), and the hybrid one has them (it fell back to the classical
     * groups) */

    SSL_CTX *strict = SSL_CTX_new_ex(libctx, NULL, TLS_method());
    SSL_CTX *probe = SSL_CTX_new_ex(libctx, NULL, TLS_method());
    if (!strict || !probe)
        return 9;

    if (has_pqc_groups(probe)) {

        if (!ov_pqc_configure_tls_ctx_with_policy(strict,
                                                  OV_PQC_POLICY_STRICT))
            return 10;

        if (TLS1_3_VERSION != SSL_CTX_get_min_proto_version(strict))
            return 11;

        // hybrid on both ends: an ML-KEM group is negotiated
        SSL_CTX *server = SSL_CTX_new_ex(libctx, NULL, TLS_server_method());
        SSL_CTX *client = SSL_CTX_new_ex(libctx, NULL, TLS_client_method());
        if (!server || !client)
            return 12;

        if ((1 != SSL_CTX_use_certificate_chain_file(server, TEST_CERT)) ||
            (1 != SSL_CTX_use_PrivateKey_file(server, TEST_KEY,
                                              SSL_FILETYPE_PEM)) ||
            !ov_pqc_configure_tls_ctx(server) ||
            !ov_pqc_configure_tls_ctx(client))
            return 13;

        SSL *s = NULL;
        SSL *c = NULL;
        if (!run_mem_handshake(server, client, &s, &c))
            return 14;

        bool pqc = ov_pqc_is_group_pqc(ov_pqc_get_negotiated_group_name(s));

        SSL_free(s);
        SSL_free(c);
        SSL_CTX_free(server);
        SSL_CTX_free(client);

        if (!pqc)
            return 15;

    } else if (ov_pqc_configure_tls_ctx_with_policy(strict,
                                                     OV_PQC_POLICY_STRICT)) {
        return 16;
    }

    SSL_CTX_free(probe);
    SSL_CTX_free(strict);
    SSL_CTX_free(tls);
    SSL_CTX_free(dtls);

    OSSL_LIB_CTX_set0_default(NULL);
    return 0;
}

int check_pqc_scratch_libctx(void) {

    /* The configuration is tried on a scratch context first: it was one of
     * the library context of the default, not the one of the context
     * given. With providers of a library context of its own (the default
     * one of the process without them) it failed, or tried another set of
     * algorithms than the context will use. Whether the ML-KEM groups are
     * there was found with the library context of the default as well
     * (ov_pqc_is_supported). */

    fflush(stdout);
    fflush(stderr);

    pid_t pid = fork();
    testrun(pid >= 0);

    if (0 == pid)
        _exit(scratch_libctx_child());

    int status = 0;
    testrun(pid == waitpid(pid, &status, 0));
    testrun(WIFEXITED(status));
    testrun_log("child exit %i", WEXITSTATUS(status));
    testrun(0 == WEXITSTATUS(status));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_pqc_logged_once(void) {

    /* The configuration is tried on a scratch context first, then applied:
     * each of its messages was logged twice */

    // (a file without name, where the system keeps them)
    FILE *file = tmpfile();
    testrun(file);
    int fd = fileno(file);
    testrun(fd >= 0);

    errno = 0;
    ov_log_set_output("ov_pqc.c", 0, OV_LOG_DEBUG,
                      (ov_log_output){.filehandle = fd});
    testrun(0 == errno);

    SSL_CTX *ctx = SSL_CTX_new(TLS_method());
    testrun(ctx);
    testrun(ov_pqc_configure_tls_ctx_with_policy(ctx, OV_PQC_POLICY_CLASSICAL));
    SSL_CTX_free(ctx);

    char text[8192] = {0};
    testrun(0 == lseek(fd, 0, SEEK_SET));
    ssize_t n = read(fd, text, sizeof(text) - 1);
    testrun(n > 0);

    int count = 0;
    for (char *at = strstr(text, "Enabled classical KEM groups"); at;
         at = strstr(at + 1, "Enabled classical KEM groups"))
        count++;

    testrun(1 == count);

    // (the log keeps the descriptor)
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_pqc_null_and_helpers);
    testrun_test(check_pqc_scratch_libctx);
    testrun_test(test_ov_pqc_tls13_negotiation_and_fallback);
    testrun_test(test_ov_pqc_dtls_negotiation_and_fallback);
    testrun_test(test_ov_pqc_policies);
    testrun_test(check_pqc_policy_details);
    testrun_test(check_pqc_failure_changes_nothing);
    testrun_test(check_pqc_groups_partial);
    // last: the log of ov_pqc.c goes to a file of its own from there
    testrun_test(check_pqc_logged_once);
    return testrun_counter;
}

testrun_run(all_tests);
