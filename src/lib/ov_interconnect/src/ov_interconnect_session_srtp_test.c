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
        @file           ov_interconnect_session_srtp_test.c
        @author         Töpfer, Markus

        @date           2026-01-15

        Unit tests for ov_interconnect_session_srtp.c.

        ------------------------------------------------------------------------
*/
#include "ov_interconnect_session_srtp.c"
#include "ov_interconnect_session_test_helper.h"

int test_ov_interconnect_session_set_remote_fingerprint(void) {

    ov_event_loop *loop = test_loop_create();
    testrun(loop);

    struct test_base test = {.socket = -1};

    ov_interconnect_session *session =
        ov_interconnect_session_create((ov_interconnect_session_config){
            .base = (ov_interconnect *)&test, .loop = loop});
    testrun(session);

    char fingerprint[2 * OV_DTLS_FINGERPRINT_MAX] = {0};

    testrun(!ov_interconnect_session_set_remote_fingerprint(NULL, "sha-256 A"));
    testrun(!ov_interconnect_session_set_remote_fingerprint(session, NULL));
    testrun(!ov_interconnect_session_set_remote_fingerprint(session, ""));
    testrun(0 == session->remote.fingerprint[0]);

    testrun(
        ov_interconnect_session_set_remote_fingerprint(session, "sha-256 AB"));
    testrun(0 == strcmp("sha-256 AB", session->remote.fingerprint));

    // the longest one which fits
    memset(fingerprint, 'F', OV_DTLS_FINGERPRINT_MAX - 1);
    testrun(
        ov_interconnect_session_set_remote_fingerprint(session, fingerprint));
    testrun(0 == strcmp(fingerprint, session->remote.fingerprint));
    testrun(OV_DTLS_FINGERPRINT_MAX - 1 == strlen(session->remote.fingerprint));

    // a shorter one replaces all of it
    testrun(
        ov_interconnect_session_set_remote_fingerprint(session, "sha-256 CD"));
    testrun(0 == strcmp("sha-256 CD", session->remote.fingerprint));

    // one byte too long, and a lot too long: refused, the old one is kept
    memset(fingerprint, 'F', OV_DTLS_FINGERPRINT_MAX);
    testrun(
        !ov_interconnect_session_set_remote_fingerprint(session, fingerprint));
    memset(fingerprint, 'F', sizeof(fingerprint) - 1);
    testrun(
        !ov_interconnect_session_set_remote_fingerprint(session, fingerprint));
    testrun(0 == strcmp("sha-256 CD", session->remote.fingerprint));

    /* The active handshake uses the same storage and the same checks. It
     * copied OV_DTLS_FINGERPRINT_MAX bytes of whatever string it got. */

    testrun(!ov_interconnect_session_handshake_active(NULL, "sha-256 AB"));
    testrun(!ov_interconnect_session_handshake_active(session, NULL));
    testrun(!ov_interconnect_session_handshake_active(session, fingerprint));
    testrun(0 == strcmp("sha-256 CD", session->remote.fingerprint));
    testrun(!session->dtls.ssl);
    testrun(OV_TIMER_INVALID == session->timer.handshake);

    // a short string on the heap, for the sanitizer
    char *small = ov_string_dup("sha-256 EF");

    // no DTLS config: the handshake cannot be started, but is tried again
    testrun(!ov_interconnect_session_handshake_active(session, small));
    testrun(0 == strcmp("sha-256 EF", session->remote.fingerprint));
    testrun(!session->dtls.ssl);
    testrun(OV_DTLS_ACTIVE == session->dtls.type);
    testrun(OV_TIMER_INVALID != session->timer.handshake);

    small = ov_data_pointer_free(small);

    testrun(NULL == ov_interconnect_session_free(session));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


static int srtp_round_trip(const char *profile, size_t key_len,
                           size_t salt_len) {

    int result = -1;

    srtp_t sender = NULL;
    srtp_t receiver = NULL;

    uint8_t key[OV_DTLS_KEY_MAX] = {0};

    if (key_len + salt_len > sizeof(key))
        goto done;

    for (size_t i = 0; i < key_len + salt_len; i++)
        key[i] = (uint8_t)(i + 1);

    srtp_policy_t out = {0};
    srtp_policy_t in = {0};

    if (!ov_ice_srtp_policy_from_profile(profile, &out.rtp, &out.rtcp))
        goto done;
    if (!ov_ice_srtp_policy_from_profile(profile, &in.rtp, &in.rtcp))
        goto done;

    // the keys of the profile are the keys DTLS exports for it
    if ((size_t)out.rtp.cipher_key_len != key_len + salt_len)
        goto done;

    out.ssrc.type = ssrc_specific;
    out.ssrc.value = 0x1234;
    out.key = key;

    in.ssrc.type = ssrc_specific;
    in.ssrc.value = 0x1234;
    in.key = key;

    if (srtp_err_status_ok != srtp_create(&sender, &out))
        goto done;
    if (srtp_err_status_ok != srtp_create(&receiver, &in))
        goto done;

    // RTP version 2, payload type 100, sequence 1, ssrc 0x1234
    uint8_t rtp[256] = {0x80, 100, 0, 1, 0, 0, 0, 1, 0, 0, 0x12, 0x34};
    const int plain = 12 + 160;

    for (int i = 12; i < plain; i++)
        rtp[i] = (uint8_t)i;

    uint8_t original[256] = {0};
    memcpy(original, rtp, sizeof(rtp));

    int length = plain;

    if (srtp_err_status_ok != srtp_protect(sender, rtp, &length))
        goto done;

    int added = length - plain;

    // encrypted
    if (0 == memcmp(original + 12, rtp + 12, 160))
        goto done;

    if (srtp_err_status_ok != srtp_unprotect(receiver, rtp, &length))
        goto done;

    if ((length != plain) || (0 != memcmp(original, rtp, plain)))
        goto done;

    // RTCP receiver report of ssrc 0x1234
    uint8_t rtcp[256] = {0x80, 201, 0, 1, 0, 0, 0x12, 0x34};
    length = 8;

    if (srtp_err_status_ok != srtp_protect_rtcp(sender, rtcp, &length))
        goto done;
    if (srtp_err_status_ok != srtp_unprotect_rtcp(receiver, rtcp, &length))
        goto done;
    if (8 != length)
        goto done;

    result = added;

done:
    if (sender)
        srtp_dealloc(sender);
    if (receiver)
        srtp_dealloc(receiver);
    return result;
}

/*----------------------------------------------------------------------------*/

int check_ov_ice_srtp_policy_from_profile(void) {

    testrun(srtp_err_status_ok == srtp_init());

    srtp_crypto_policy_t rtp = {0};
    srtp_crypto_policy_t rtcp = {0};

    testrun(!ov_ice_srtp_policy_from_profile(NULL, &rtp, &rtcp));
    testrun(!ov_ice_srtp_policy_from_profile("SRTP_AES128_CM_SHA1_80", NULL, &rtcp));
    testrun(!ov_ice_srtp_policy_from_profile("SRTP_AES128_CM_SHA1_80", &rtp, NULL));
    testrun(!ov_ice_srtp_policy_from_profile("unknown", &rtp, &rtcp));
    testrun(!ov_ice_srtp_policy_from_profile("", &rtp, &rtcp));

    /* Each profile which is offered (OV_DTLS_SRTP_PROFILES) with the key
     * lengths srtp_get_key_length_of_profile exports for it. Sender and
     * receiver use the same policies. */

    testrun(16 == srtp_round_trip("SRTP_AEAD_AES_256_GCM", 32, 12));
    testrun(16 == srtp_round_trip("SRTP_AEAD_AES_128_GCM", 16, 12));
    testrun(10 == srtp_round_trip("SRTP_AES128_CM_SHA1_80", 16, 14));

    // a tag of 32 bit is too short, the profile is refused
    testrun(!ov_ice_srtp_policy_from_profile("SRTP_AES128_CM_SHA1_32", &rtp, &rtcp));

    // each name of the default is a profile with policies
    char profiles[] = OV_DTLS_SRTP_PROFILES;
    size_t number = 0;

    for (char *name = strtok(profiles, ":"); name; name = strtok(NULL, ":")) {
        testrun(ov_ice_srtp_policy_from_profile(name, &rtp, &rtcp));
        number++;
    }

    testrun(3 == number);

    testrun(srtp_err_status_ok == srtp_shutdown());
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Peer and streams of two sessions with a finished handshake. */
int test_peer_and_streams(void) {

    testrun(srtp_err_status_ok == srtp_init());
    testrun(ov_interconnect_dtls_filter_init());

    ov_event_loop *loop = test_loop_create();
    testrun(loop);

    struct test_peer active = {0};
    struct test_peer passive = {0};

    testrun(test_peer_init(&active, loop, OV_TEST_CERT_ONE,
                           OV_TEST_CERT_ONE_KEY, OV_TEST_CERT_TWO, 100));
    testrun(test_peer_init(&passive, loop, OV_TEST_CERT_TWO,
                           OV_TEST_CERT_TWO_KEY, OV_TEST_CERT_ONE, 200));

    ov_interconnect_session *a = test_peer_session(&active, &passive);
    ov_interconnect_session *p = test_peer_session(&passive, &active);
    testrun(a && p);

    // nothing is prepared without SRTP sessions
    testrun(!ov_interconnect_session_i_prepare_streams(NULL));
    testrun(!ov_interconnect_session_i_prepare_streams(a));
    testrun(!ov_interconnect_session_i_srtp_add_loop_streams(a, "loop0", 200));
    testrun(!ov_interconnect_session_i_check_peer(NULL));
    testrun(!ov_interconnect_session_i_check_peer(a));

    testrun(ov_interconnect_session_add(p, "loop0", 100));
    testrun(ov_interconnect_session_add(a, "loop0", 200));

    testrun(ov_interconnect_session_set_remote_fingerprint(
        p, ov_dtls_get_fingerprint(active.dtls)));
    testrun(ov_interconnect_session_handshake_active(
        a, ov_dtls_get_fingerprint(passive.dtls)));

    testrun(run_handshake(loop, &active, &passive));

    // (1) the fingerprint of a certificate is the one signaled

    X509 *cert_of_passive = SSL_get_peer_certificate(a->dtls.ssl);
    X509 *cert_of_active = SSL_get_peer_certificate(p->dtls.ssl);
    testrun(cert_of_passive && cert_of_active);

    testrun(has_remote_fingerprint(a, cert_of_passive));
    testrun(has_remote_fingerprint(p, cert_of_active));
    testrun(!has_remote_fingerprint(a, cert_of_active));
    testrun(!has_remote_fingerprint(p, cert_of_passive));
    testrun(!has_remote_fingerprint(NULL, cert_of_passive));
    testrun(!has_remote_fingerprint(a, NULL));

    char fingerprint[OV_DTLS_FINGERPRINT_MAX] = {0};
    memcpy(fingerprint, a->remote.fingerprint, OV_DTLS_FINGERPRINT_MAX);

    a->remote.fingerprint[0] = 0;
    testrun(!has_remote_fingerprint(a, cert_of_passive));
    memcpy(a->remote.fingerprint, fingerprint, OV_DTLS_FINGERPRINT_MAX);

    // (2) the verify callback of openssl

    X509_STORE *store = X509_STORE_new();
    X509_STORE_CTX *ctx = X509_STORE_CTX_new();
    SSL *ssl = SSL_new(ov_dtls_get_ctx(active.dtls));
    testrun(store && ctx && ssl);
    testrun(1 == X509_STORE_CTX_init(ctx, store, NULL, NULL));

    // no context, no SSL of the context, no session of the SSL
    testrun(0 == ov_interconnect_session_i_verify_peer(1, NULL));
    testrun(0 == ov_interconnect_session_i_verify_peer(1, ctx));
    testrun(1 == X509_STORE_CTX_set_ex_data(
                     ctx, SSL_get_ex_data_X509_STORE_CTX_idx(), ssl));
    testrun(0 == ov_interconnect_session_i_verify_peer(1, ctx));
    testrun(X509_V_OK == X509_STORE_CTX_get_error(ctx));

    // the certificate of the peer (depth 0) is missing
    SSL_set_app_data(ssl, a);
    testrun(0 == X509_STORE_CTX_get_error_depth(ctx));
    testrun(0 == ov_interconnect_session_i_verify_peer(1, ctx));
    testrun(X509_V_ERR_APPLICATION_VERIFICATION ==
            X509_STORE_CTX_get_error(ctx));
    X509_STORE_CTX_set_error(ctx, X509_V_OK);

    // ... is some other certificate
    X509_STORE_CTX_set_current_cert(ctx, cert_of_active);
    testrun(0 == ov_interconnect_session_i_verify_peer(1, ctx));
    testrun(X509_V_ERR_APPLICATION_VERIFICATION ==
            X509_STORE_CTX_get_error(ctx));
    X509_STORE_CTX_set_error(ctx, X509_V_OK);

    // ... is the one signaled: the active side verifies its chain
    X509_STORE_CTX_set_current_cert(ctx, cert_of_passive);
    testrun(1 == ov_interconnect_session_i_verify_peer(1, ctx));
    testrun(0 == ov_interconnect_session_i_verify_peer(0, ctx));
    testrun(X509_V_OK == X509_STORE_CTX_get_error(ctx));

    // the passive side accepts any chain, but no other certificate
    SSL_set_app_data(ssl, p);
    testrun(0 == ov_interconnect_session_i_verify_peer(1, ctx));
    testrun(X509_V_ERR_APPLICATION_VERIFICATION ==
            X509_STORE_CTX_get_error(ctx));
    X509_STORE_CTX_set_error(ctx, X509_V_OK);

    X509_STORE_CTX_set_current_cert(ctx, cert_of_active);
    testrun(1 == ov_interconnect_session_i_verify_peer(1, ctx));
    testrun(1 == ov_interconnect_session_i_verify_peer(0, ctx));

    // certificates of the chain (depth > 0) have no fingerprint signaled
    X509_STORE_CTX_set_error_depth(ctx, 1);
    X509_STORE_CTX_set_current_cert(ctx, cert_of_passive);
    testrun(1 == ov_interconnect_session_i_verify_peer(0, ctx));
    SSL_set_app_data(ssl, a);
    X509_STORE_CTX_set_current_cert(ctx, cert_of_active);
    testrun(1 == ov_interconnect_session_i_verify_peer(1, ctx));
    testrun(0 == ov_interconnect_session_i_verify_peer(0, ctx));
    testrun(X509_V_OK == X509_STORE_CTX_get_error(ctx));

    X509_STORE_CTX_free(ctx);
    X509_STORE_free(store);

    // (3) the peer of the finished handshake

    testrun(ov_interconnect_session_i_check_peer(a));
    testrun(ov_interconnect_session_i_check_peer(p));

    // a SSL without handshake has no certificate of a peer
    SSL *of_session = a->dtls.ssl;
    a->dtls.ssl = ssl;
    testrun(!ov_interconnect_session_i_check_peer(a));
    a->dtls.ssl = NULL;
    testrun(!ov_interconnect_session_i_check_peer(a));
    a->dtls.ssl = of_session;
    testrun(ov_interconnect_session_i_check_peer(a));
    SSL_free(ssl);
    ssl = NULL;

    // the chain did not verify: of interest for the active side only
    SSL_set_verify_result(a->dtls.ssl, X509_V_ERR_CERT_HAS_EXPIRED);
    testrun(!ov_interconnect_session_i_check_peer(a));
    SSL_set_verify_result(a->dtls.ssl, X509_V_OK);
    testrun(ov_interconnect_session_i_check_peer(a));

    long verified = SSL_get_verify_result(p->dtls.ssl);
    SSL_set_verify_result(p->dtls.ssl, X509_V_ERR_CERT_HAS_EXPIRED);
    testrun(ov_interconnect_session_i_check_peer(p));
    SSL_set_verify_result(p->dtls.ssl, verified);

    // some other fingerprint
    size_t last = strlen(fingerprint) - 1;
    a->remote.fingerprint[last] = ('0' == fingerprint[last]) ? '1' : '0';
    testrun(!ov_interconnect_session_i_check_peer(a));
    memcpy(a->remote.fingerprint, fingerprint, OV_DTLS_FINGERPRINT_MAX);
    testrun(ov_interconnect_session_i_check_peer(a));

    /* no fingerprint: no peer, but for the passive side of an instance
     * without encryption */
    a->remote.fingerprint[0] = 0;
    testrun(!ov_interconnect_session_i_check_peer(a));
    active.base.encrypted = false;
    testrun(!ov_interconnect_session_i_check_peer(a));
    active.base.encrypted = true;
    memcpy(a->remote.fingerprint, fingerprint, OV_DTLS_FINGERPRINT_MAX);

    memcpy(fingerprint, p->remote.fingerprint, OV_DTLS_FINGERPRINT_MAX);
    p->remote.fingerprint[0] = 0;
    testrun(!ov_interconnect_session_i_check_peer(p));
    passive.base.encrypted = false;
    testrun(ov_interconnect_session_i_check_peer(p));
    passive.base.encrypted = true;
    memcpy(p->remote.fingerprint, fingerprint, OV_DTLS_FINGERPRINT_MAX);
    testrun(ov_interconnect_session_i_check_peer(p));

    X509_free(cert_of_passive);
    X509_free(cert_of_active);

    // (4) the keys of SRTP are the ones of the handshake

    uint32_t key_len = OV_DTLS_KEY_MAX;
    uint32_t salt_len = OV_DTLS_SALT_MAX;
    uint8_t server_key[OV_DTLS_KEY_MAX] = {0};
    uint8_t server_salt[OV_DTLS_SALT_MAX] = {0};
    uint8_t client_key[OV_DTLS_KEY_MAX] = {0};
    uint8_t client_salt[OV_DTLS_SALT_MAX] = {0};

    testrun(!ov_interconnect_session_i_get_srtp_keys(
        NULL, &key_len, &salt_len, server_key, server_salt, client_key,
        client_salt));

    const char *profile = ov_interconnect_session_i_get_srtp_keys(
        p, &key_len, &salt_len, server_key, server_salt, client_key,
        client_salt);
    testrun(profile);
    testrun(0 == strcmp(profile, a->srtp.profile));
    testrun(key_len == a->srtp.key_len);
    testrun(salt_len == a->srtp.salt_len);
    testrun(0 < key_len);
    testrun(0 == memcmp(server_key, a->srtp.server.key, key_len));
    testrun(0 == memcmp(client_key, a->srtp.client.key, key_len));
    testrun(0 == memcmp(server_salt, a->srtp.server.salt, salt_len));
    testrun(0 == memcmp(client_salt, a->srtp.client.salt, salt_len));
    testrun(0 != memcmp(server_key, client_key, key_len));

    // (5) a stream of a SSRC is added once

    srtp_t in = a->srtp.in.session;
    srtp_t out = a->srtp.out.session;
    testrun(in && out);

    testrun(!ov_interconnect_session_i_srtp_has_stream(NULL, 200));
    testrun(ov_interconnect_session_i_srtp_has_stream(in, 200));
    testrun(ov_interconnect_session_i_srtp_has_stream(out, 100));
    testrun(!ov_interconnect_session_i_srtp_has_stream(in, 555));

    testrun(!srtp_add_stream_once(NULL, &a->srtp.in.policy, a->srtp.in.key,
                                  555));
    testrun(!srtp_add_stream_once(in, NULL, a->srtp.in.key, 555));
    testrun(!srtp_add_stream_once(in, &a->srtp.in.policy, NULL, 555));
    testrun(!srtp_add_stream_once(in, &a->srtp.in.policy, a->srtp.in.key, 0));
    testrun(!ov_interconnect_session_i_srtp_has_stream(in, 555));

    testrun(
        srtp_add_stream_once(in, &a->srtp.in.policy, a->srtp.in.key, 555));
    testrun(ov_interconnect_session_i_srtp_has_stream(in, 555));
    testrun(
        srtp_add_stream_once(in, &a->srtp.in.policy, a->srtp.in.key, 555));
    testrun(srtp_err_status_ok == srtp_remove_stream(in, htonl(555)));
    testrun(!ov_interconnect_session_i_srtp_has_stream(in, 555));

    // (6) the streams of a loop: received and sent

    testrun(
        !ov_interconnect_session_i_srtp_add_loop_streams(NULL, "loop1", 201));
    testrun(!ov_interconnect_session_i_srtp_add_loop_streams(a, NULL, 201));

    a->srtp.in.session = NULL;
    testrun(!ov_interconnect_session_i_srtp_add_loop_streams(a, "loop1", 201));
    a->srtp.in.session = in;
    a->srtp.out.session = NULL;
    testrun(!ov_interconnect_session_i_srtp_add_loop_streams(a, "loop1", 201));
    a->srtp.out.session = out;
    testrun(!ov_interconnect_session_i_srtp_has_stream(in, 201));
    testrun(!ov_interconnect_session_i_srtp_has_stream(out, 101));

    // not a loop of the instance, or a loop without SSRC: no stream
    testrun(ov_interconnect_session_i_srtp_add_loop_streams(a, "unknown", 201));
    testrun(!ov_interconnect_session_i_srtp_has_stream(in, 201));

    active.base.loops[1].ssrc = 0;
    testrun(ov_interconnect_session_i_srtp_add_loop_streams(a, "loop1", 201));
    testrun(!ov_interconnect_session_i_srtp_has_stream(in, 201));
    active.base.loops[1].ssrc = 101;

    // no SSRC of the remote: the stream sent is added, the result is false
    testrun(!ov_interconnect_session_i_srtp_add_loop_streams(a, "loop1", 0));
    testrun(ov_interconnect_session_i_srtp_has_stream(out, 101));

    testrun(ov_interconnect_session_i_srtp_add_loop_streams(a, "loop1", 201));
    testrun(ov_interconnect_session_i_srtp_has_stream(in, 201));
    testrun(ov_interconnect_session_i_srtp_has_stream(out, 101));

    // a policy libsrtp refuses: the stream sent is not added
    testrun(srtp_err_status_ok == srtp_remove_stream(out, htonl(101)));
    testrun(!ov_interconnect_session_i_srtp_has_stream(out, 101));

    srtp_policy_t policy = a->srtp.out.policy;
    a->srtp.out.policy.rtp.cipher_type = 0xffff;
    testrun(!ov_interconnect_session_i_srtp_add_loop_streams(a, "loop1", 201));
    testrun(!ov_interconnect_session_i_srtp_has_stream(out, 101));
    testrun(ov_interconnect_session_i_srtp_has_stream(in, 201));
    a->srtp.out.policy = policy;

    testrun(ov_interconnect_session_i_srtp_add_loop_streams(a, "loop1", 201));
    testrun(ov_interconnect_session_i_srtp_has_stream(out, 101));

    // the streams of the loops the session knows
    intptr_t ssrc = 202;
    testrun(add_srtp_stream(NULL, "loop1", a));
    testrun(!add_srtp_stream((void *)ssrc, "loop1", NULL));
    testrun(!add_srtp_stream((void *)ssrc, NULL, a));
    testrun(!ov_interconnect_session_i_srtp_has_stream(in, 202));
    testrun(add_srtp_stream((void *)ssrc, "loop1", a));
    testrun(ov_interconnect_session_i_srtp_has_stream(in, 202));

    // a loop which is none is no reason to end
    ssrc = 203;
    testrun(add_srtp_stream((void *)ssrc, "unknown", a));
    testrun(!ov_interconnect_session_i_srtp_has_stream(in, 203));

    // (7) policies, keys and streams are prepared for both roles

    testrun(ov_interconnect_session_i_prepare_streams(a));
    testrun(ov_interconnect_session_i_prepare_streams(p));

    a->srtp.in.session = NULL;
    testrun(!ov_interconnect_session_i_prepare_streams(a));
    a->srtp.in.session = in;
    a->srtp.out.session = NULL;
    testrun(!ov_interconnect_session_i_prepare_streams(a));
    a->srtp.out.session = out;

    // no profile, or a profile without policy
    char *negotiated = a->srtp.profile;
    a->srtp.profile = NULL;
    testrun(!ov_interconnect_session_i_prepare_streams(a));
    a->srtp.profile = "SRTP_UNKNOWN";
    testrun(!ov_interconnect_session_i_prepare_streams(a));
    a->srtp.profile = negotiated;

    // key and salt do not fit
    a->srtp.salt_len = OV_DTLS_KEY_MAX - key_len + 1;
    testrun(!ov_interconnect_session_i_prepare_streams(a));
    a->srtp.salt_len = salt_len;

    // no role
    ov_dtls_type type = a->dtls.type;
    a->dtls.type = (ov_dtls_type)0x7f;
    testrun(!ov_interconnect_session_i_prepare_streams(a));
    a->dtls.type = type;

    // a SSRC without the name of its loop
    ssrc = 999;
    testrun(ov_dict_set(a->ssrcs, (void *)ssrc, NULL, NULL));
    testrun(!ov_interconnect_session_i_prepare_streams(a));
    testrun(ov_dict_del(a->ssrcs, (void *)ssrc));

    testrun(ov_interconnect_session_i_prepare_streams(a));

    // the keys are the ones of the role
    testrun(0 == memcmp(a->srtp.in.key, server_key, key_len));
    testrun(0 == memcmp(a->srtp.out.key, client_key, key_len));
    testrun(0 == memcmp(p->srtp.in.key, client_key, key_len));
    testrun(0 == memcmp(p->srtp.out.key, server_key, key_len));
    testrun(0 == memcmp(a->srtp.in.key + key_len, server_salt, salt_len));
    testrun(0 == memcmp(p->srtp.in.key + key_len, client_salt, salt_len));

    // (8) media of the loop is still sent, and received by the remote

    uint8_t rtp[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t length = test_rtp(rtp, 1, 0xaffe);

    testrun(0 == passive.base.loops[0].sent);
    testrun(ov_interconnect_session_forward_loop_io(
        a, (const ov_interconnect_loop *)&active.base.loops[0], rtp, length));

    for (size_t i = 0; (i < 100) && (0 == passive.base.loops[0].sent); i++)
        run(loop, 1);

    testrun(1 == passive.base.loops[0].sent);
    testrun(length == passive.base.loops[0].length);
    testrun(0 == memcmp(rtp + RTP_HEADER_MIN,
                        passive.base.loops[0].frame + RTP_HEADER_MIN,
                        length - RTP_HEADER_MIN));

    test_peer_clear(&active);
    test_peer_clear(&passive);

    testrun(NULL == ov_event_loop_free(loop));

    ov_interconnect_dtls_filter_deinit();
    testrun(srtp_err_status_ok == srtp_shutdown());

    return testrun_log_success();
}


/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();

    test_base_set();

    testrun_test(test_ov_interconnect_session_set_remote_fingerprint);
    testrun_test(check_ov_ice_srtp_policy_from_profile);
    testrun_test(test_peer_and_streams);

    return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

testrun_run(all_tests);
