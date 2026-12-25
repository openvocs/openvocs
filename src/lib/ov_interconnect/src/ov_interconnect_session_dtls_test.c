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
        @file           ov_interconnect_session_dtls_test.c
        @author         Töpfer, Markus

        @date           2026-01-15

        Unit tests for ov_interconnect_session_dtls.c.

        ------------------------------------------------------------------------
*/
#include "ov_interconnect_session_dtls.c"
#include "ov_interconnect_session_test_helper.h"

static bool forward_and_check(ov_event_loop *loop, struct test_peer *from,
                              struct test_peer *to, uint16_t sequence,
                              bool expect) {

    uint8_t rtp[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t plain[OV_UDP_PAYLOAD_OCTETS] = {0};

    // the SSRC of the mixer is of no interest
    size_t length = test_rtp(rtp, sequence, 0xaffe);
    memcpy(plain, rtp, length);

    const size_t sent = to->base.loops[0].sent;
    const size_t received = to->base.count.rtp;

    if (!ov_interconnect_session_forward_loop_io(
            from->base.session,
            (const ov_interconnect_loop *)&from->base.loops[0], rtp, length))
        return false;

    // the frame of the caller is not changed
    if (0 != memcmp(plain, rtp, length))
        return false;

    run(loop, 3);

    if (!expect)
        return (sent == to->base.loops[0].sent);

    if (received + 1 != to->base.count.rtp)
        return false;

    if (sent + 1 != to->base.loops[0].sent)
        return false;

    // on the wire: SSRC of the loop of the sender, payload type 100
    uint32_t u32 = htonl(from->base.loops[0].ssrc);

    if (0 != memcmp(to->base.rtp + 8, &u32, 4))
        return false;

    if (100 != (to->base.rtp[1] & 0x7f))
        return false;

    if (from->base.encrypted) {

        // protected: longer, and not the payload
        if (to->base.rtp_length <= length)
            return false;

        if (0 == memcmp(to->base.rtp + RTP_HEADER_MIN, plain + RTP_HEADER_MIN,
                        length - RTP_HEADER_MIN))
            return false;

    } else if (to->base.rtp_length != length) {

        return false;
    }

    // at the loop: the payload, with the SSRC of the loop of the receiver
    if (to->base.loops[0].length != length)
        return false;

    u32 = htonl(to->base.loops[0].ssrc);

    if (0 != memcmp(to->base.loops[0].frame + 8, &u32, 4))
        return false;

    return (0 == memcmp(to->base.loops[0].frame + RTP_HEADER_MIN,
                        plain + RTP_HEADER_MIN, length - RTP_HEADER_MIN));
}

/*----------------------------------------------------------------------------*/

int test_ov_interconnect_session_handshake(void) {

    testrun(srtp_err_status_ok == srtp_init());
    testrun(ov_interconnect_dtls_filter_init());

    ov_event_loop *loop = test_loop_create();
    testrun(loop);

    struct test_peer active = {0};
    struct test_peer passive = {0};

    // each one verifies the certificate of the other one
    testrun(test_peer_init(&active, loop, OV_TEST_CERT_ONE,
                           OV_TEST_CERT_ONE_KEY, OV_TEST_CERT_TWO, 100));
    testrun(test_peer_init(&passive, loop, OV_TEST_CERT_TWO,
                           OV_TEST_CERT_TWO_KEY, OV_TEST_CERT_ONE, 200));

    testrun(test_peer_session(&active, &passive));
    testrun(test_peer_session(&passive, &active));

    // the passive side knows its loop before the handshake, as a server
    // does not, but may
    testrun(ov_interconnect_session_add(passive.base.session, "loop0", 100));

    testrun(ov_interconnect_session_set_remote_fingerprint(
        passive.base.session, ov_dtls_get_fingerprint(active.dtls)));

    testrun(ov_interconnect_session_handshake_active(
        active.base.session, ov_dtls_get_fingerprint(passive.dtls)));

    testrun(OV_TIMER_INVALID != active.base.session->timer.handshake);

    testrun(run_handshake(loop, &active, &passive));

    testrun(OV_DTLS_ACTIVE == active.base.session->dtls.type);
    testrun(OV_DTLS_PASSIVE == passive.base.session->dtls.type);
    testrun(OV_TIMER_INVALID == active.base.session->timer.handshake);
    testrun(OV_TIMER_INVALID == passive.base.session->timer.handshake);

    // the active side told its base, once
    testrun(1 == active.base.count.ready);
    testrun(0 == passive.base.count.ready);

    testrun(active.base.session->srtp.in.session &&
            active.base.session->srtp.out.session);
    testrun(passive.base.session->srtp.in.session &&
            passive.base.session->srtp.out.session);
    testrun(active.base.session->srtp.profile);
    testrun(0 == strcmp(active.base.session->srtp.profile,
                        passive.base.session->srtp.profile));

    // same keys, the other way around
    testrun(0 == memcmp(active.base.session->srtp.in.key,
                        passive.base.session->srtp.out.key, OV_DTLS_KEY_MAX));
    testrun(0 == memcmp(active.base.session->srtp.out.key,
                        passive.base.session->srtp.in.key, OV_DTLS_KEY_MAX));
    testrun(0 != memcmp(active.base.session->srtp.in.key,
                        active.base.session->srtp.out.key, OV_DTLS_KEY_MAX));

    /* The flights with the certificates are sent with the MTU set: more
     * than the 256 bytes openssl uses for a BIO which knows no MTU, and
     * not more than DTLS_MTU. */

    fprintf(stdout, "DTLS datagrams %zu|%zu max %zu|%zu bytes\n",
            active.base.count.dtls, passive.base.count.dtls,
            active.base.count.dtls_max, passive.base.count.dtls_max);

    testrun(active.base.count.dtls_max > 256);
    testrun(passive.base.count.dtls_max > 256);
    testrun(active.base.count.dtls_max <= DTLS_MTU);
    testrun(passive.base.count.dtls_max <= DTLS_MTU);

    // nothing left to read
    testrun(0 == BIO_ctrl_pending(active.base.session->dtls.read));
    testrun(0 == BIO_ctrl_pending(passive.base.session->dtls.read));

    /* Streams: the passive side added its loop before the handshake, the
     * active side adds it now. */

    testrun(ov_interconnect_session_i_srtp_has_stream(passive.base.session->srtp.in.session, 100));
    testrun(ov_interconnect_session_i_srtp_has_stream(passive.base.session->srtp.out.session, 200));
    testrun(!ov_interconnect_session_i_srtp_has_stream(active.base.session->srtp.out.session, 100));

#ifdef DTLS1_3_VERSION
    if (ov_pqc_is_supported()) {
        testrun(0 == strcmp("DTLSv1.3",
                            SSL_get_version(passive.base.session->dtls.ssl)));
        testrun(0 == strcmp("TLS_AES_256_GCM_SHA384",
                            SSL_get_cipher_name(passive.base.session->dtls.ssl)));
        const char *grp =
            ov_pqc_get_negotiated_group_name(passive.base.session->dtls.ssl);
        testrun(grp && ov_pqc_is_group_pqc(grp));
    }
#endif

    // not a loop of the remote yet
    testrun(forward_and_check(loop, &active, &passive, 1, false));
    testrun(0 == passive.base.count.rtp);

    testrun(ov_interconnect_session_add(active.base.session, "loop0", 200));
    testrun(ov_interconnect_session_i_srtp_has_stream(active.base.session->srtp.out.session, 100));
    testrun(ov_interconnect_session_i_srtp_has_stream(active.base.session->srtp.in.session, 200));

    // media in both directions
    testrun(forward_and_check(loop, &active, &passive, 1, true));
    testrun(forward_and_check(loop, &active, &passive, 2, true));
    testrun(forward_and_check(loop, &passive, &active, 1, true));
    testrun(forward_and_check(loop, &passive, &active, 2, true));

    // a frame received again is a replay
    size_t sent = passive.base.loops[0].sent;
    uint8_t replay[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t replay_length = passive.base.rtp_length;
    memcpy(replay, passive.base.rtp, replay_length);

    testrun(ov_interconnect_session_media_io_external(
        passive.base.session, replay, replay_length, &active.local));
    testrun(sent == passive.base.loops[0].sent);

    // a frame which was changed, and plain RTP of the SSRC
    testrun(forward_and_check(loop, &active, &passive, 3, true));
    sent = passive.base.loops[0].sent;

    replay_length = passive.base.rtp_length;
    memcpy(replay, passive.base.rtp, replay_length);
    replay[3] = 77;
    replay[20] ^= 0xff;

    testrun(ov_interconnect_session_media_io_external(
        passive.base.session, replay, replay_length, &active.local));

    replay_length = test_rtp(replay, 78, 100);

    testrun(ov_interconnect_session_media_io_external(
        passive.base.session, replay, replay_length, &active.local));

    // RTCP, and something too short for RTP
    replay[1] = 200;
    testrun(ov_interconnect_session_media_io_external(
        passive.base.session, replay, replay_length, &active.local));
    testrun(ov_interconnect_session_media_io_external(
        passive.base.session, replay, 5, &active.local));

    testrun(sent == passive.base.loops[0].sent);

    // frames which do not fit are not forwarded
    uint8_t big[OV_UDP_PAYLOAD_OCTETS + 100] = {0x80, 96};
    size_t received = passive.base.count.rtp;

    testrun(ov_interconnect_session_forward_loop_io(
        active.base.session,
        (const ov_interconnect_loop *)&active.base.loops[0], big, sizeof(big)));
    testrun(ov_interconnect_session_forward_loop_io(
        active.base.session,
        (const ov_interconnect_loop *)&active.base.loops[0], big, 5));

    run(loop, 3);
    testrun(received == passive.base.count.rtp);

    // the largest one which does
    testrun(ov_interconnect_session_forward_loop_io(
        active.base.session,
        (const ov_interconnect_loop *)&active.base.loops[0], big,
        OV_UDP_PAYLOAD_OCTETS));

    run(loop, 3);
    testrun(received + 1 == passive.base.count.rtp);

    /* The remote announces its loop with another SSRC: the stream of the
     * old one is gone, the stream sent is the one it was (a new one
     * would use the key stream again). */

    uint32_t roc = 0;

    testrun(ov_interconnect_session_add(passive.base.session, "loop0", 300));
    testrun(!ov_interconnect_session_i_srtp_has_stream(passive.base.session->srtp.in.session, 100));
    testrun(ov_interconnect_session_i_srtp_has_stream(passive.base.session->srtp.in.session, 300));
    testrun(ov_interconnect_session_i_srtp_has_stream(passive.base.session->srtp.out.session, 200));

    testrun(forward_and_check(loop, &active, &passive, 4, false));
    testrun(forward_and_check(loop, &passive, &active, 3, true));

    active.base.loops[0].ssrc = 300;
    testrun(forward_and_check(loop, &active, &passive, 5, false));

    // ... which needs the stream of the sender, of course
    testrun(srtp_err_status_ok ==
            srtp_get_stream_roc(active.base.session->srtp.out.session, 100, &roc));

    /* Garbage with a DTLS content type after the handshake is read (and
     * dropped) by the SSL. Nothing is stored for later. */

    uint8_t garbage[500] = {0};
    memset(garbage, 23, sizeof(garbage));

    for (size_t i = 0; i < 100; i++) {

        testrun(ov_interconnect_session_media_io_ssl_external(
            passive.base.session, garbage, sizeof(garbage), &active.local));

        testrun(BIO_ctrl_pending(passive.base.session->dtls.read) <=
                sizeof(garbage));
    }

    testrun(handshaked(passive.base.session));

    /* The active side closes DTLS: the passive side drops its keys and
     * waits for the next handshake. */

    // 0: close notify sent
    testrun(0 <= SSL_shutdown(active.base.session->dtls.ssl));

    run(loop, 5);

    testrun(!handshaked(passive.base.session));
    testrun(!passive.base.session->dtls.ssl);
    testrun(!passive.base.session->srtp.in.session);
    testrun(!passive.base.session->srtp.profile);

    uint8_t zero[OV_DTLS_KEY_MAX] = {0};
    testrun(0 ==
            memcmp(zero, passive.base.session->srtp.in.key, OV_DTLS_KEY_MAX));
    testrun(0 ==
            memcmp(zero, passive.base.session->srtp.out.key, OV_DTLS_KEY_MAX));
    testrun(0 == memcmp(zero, passive.base.session->srtp.client.key,
                        OV_DTLS_KEY_MAX));
    testrun(0 == memcmp(zero, passive.base.session->srtp.server.key,
                        OV_DTLS_KEY_MAX));

    // loops are kept for the next handshake
    testrun(1 == ov_dict_count(passive.base.session->loops));

    test_peer_clear(&active);
    test_peer_clear(&passive);

    testrun(NULL == ov_event_loop_free(loop));

    ov_interconnect_dtls_filter_deinit();
    testrun(srtp_err_status_ok == srtp_shutdown());

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_interconnect_session_handshake_fingerprint(void) {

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

    testrun(test_peer_session(&active, &passive));
    testrun(test_peer_session(&passive, &active));

    /* (1) Encryption, and the passive side without fingerprint of the
     * remote: nothing is answered, nothing is kept. Whoever sent from the
     * media address signaled got the keys. */

    // (an intermediate of the certificate file is sent as well)
    X509 *between = SSL_CTX_get0_certificate(ov_dtls_get_ctx(passive.dtls));
    testrun(1 == SSL_CTX_add1_chain_cert(ov_dtls_get_ctx(active.dtls), between));

    testrun(ov_interconnect_session_handshake_active(
        active.base.session, ov_dtls_get_fingerprint(passive.dtls)));

    STACK_OF(X509) *chain = NULL;
    testrun(1 == SSL_get0_chain_certs(active.base.session->dtls.ssl, &chain));
    testrun(1 == sk_X509_num(chain));
    testrun(0 == X509_cmp(between, sk_X509_value(chain, 0)));

    run(loop, 30);

    testrun(passive.base.count.dtls > 0);
    testrun(0 == active.base.count.dtls);
    testrun(!passive.base.session->dtls.ssl);
    testrun(!handshaked(passive.base.session));
    testrun(!handshaked(active.base.session));

    /* (2) The passive side expects another certificate (its own one):
     * the handshake fails at both sides, no keys, no media. */

    testrun(ov_interconnect_session_set_remote_fingerprint(
        passive.base.session, ov_dtls_get_fingerprint(passive.dtls)));

    testrun(ov_interconnect_session_add(active.base.session, "loop0", 200));
    testrun(ov_interconnect_session_add(passive.base.session, "loop0", 100));

    // long enough for a try, the failure and at least one more try
    run(loop, 2 * HANDSHAKE_RETRY_INTERVALS);

    testrun(active.base.count.dtls > 0);
    testrun(!handshaked(passive.base.session));
    testrun(!handshaked(active.base.session));
    testrun(!passive.base.session->srtp.in.session);
    testrun(!active.base.session->srtp.in.session);
    testrun(0 == active.base.count.ready);

    testrun(forward_and_check(loop, &active, &passive, 1, false));
    testrun(forward_and_check(loop, &passive, &active, 1, false));
    testrun(0 == active.base.count.rtp);
    testrun(0 == passive.base.count.rtp);

    /* A handshake which failed leaves nothing behind. Datagrams were
     * stored without limit for a SSL which did not read any more. */

    uint8_t garbage[500] = {0};
    memset(garbage, 22, sizeof(garbage));

    for (size_t i = 0; i < 100; i++) {

        ov_interconnect_session_media_io_ssl_external(
            passive.base.session, garbage, sizeof(garbage), &active.local);

        testrun(!passive.base.session->dtls.ssl ||
                (BIO_ctrl_pending(passive.base.session->dtls.read) <=
                 sizeof(garbage)));

        ov_interconnect_session_media_io_ssl_external(
            active.base.session, garbage, sizeof(garbage), &passive.local);

        testrun(!active.base.session->dtls.ssl ||
                (BIO_ctrl_pending(active.base.session->dtls.read) <=
                 sizeof(garbage)));
    }

    /* (3) The right fingerprint: the active side is still trying, and
     * now it works. */

    testrun(ov_interconnect_session_set_remote_fingerprint(
        passive.base.session, ov_dtls_get_fingerprint(active.dtls)));

    testrun(run_handshake(loop, &active, &passive));
    testrun(1 == active.base.count.ready);

    testrun(forward_and_check(loop, &active, &passive, 1, true));
    testrun(forward_and_check(loop, &passive, &active, 1, true));

    /* Records which look like ones of the association, but are of someone
     * else: neither side ends, however many are sent. */

    for (size_t i = 0; i < 3 * 400; i++) {

        // ChangeCipherSpec, handshake and data of the epoch of the keys
        static const uint8_t types[] = {20, 22, 23};
        static const uint8_t lengths[] = {1, 76, 200};

        uint8_t record[13 + 200] = {types[i % 3], 0xfe, 0xfd, 0, 1};
        record[9] = (uint8_t)(i >> 8);
        record[10] = (uint8_t)i;
        record[12] = lengths[i % 3];

        testrun(ov_interconnect_session_media_io_ssl_external(
            passive.base.session, record, 13 + lengths[i % 3], &active.local));
        testrun(ov_interconnect_session_media_io_ssl_external(
            active.base.session, record, 13 + lengths[i % 3], &passive.local));
    }

    testrun(handshaked(passive.base.session));
    testrun(handshaked(active.base.session));
    testrun(forward_and_check(loop, &active, &passive, 2, true));
    testrun(forward_and_check(loop, &passive, &active, 2, true));

    /* (4) The active side expects another certificate: it closes after
     * the handshake, and the passive side - which was done with a peer it
     * verified - drops its keys as well. */

    testrun(test_peer_session(&active, &passive));
    testrun(test_peer_session(&passive, &active));

    testrun(ov_interconnect_session_set_remote_fingerprint(
        passive.base.session, ov_dtls_get_fingerprint(active.dtls)));

    testrun(ov_interconnect_session_handshake_active(
        active.base.session, ov_dtls_get_fingerprint(active.dtls)));

    run(loop, 30);

    testrun(!handshaked(active.base.session));
    testrun(!handshaked(passive.base.session));
    testrun(!active.base.session->srtp.in.session);
    testrun(!passive.base.session->srtp.in.session);
    testrun(1 == active.base.count.ready);

    // the active side waits for its next try, DTLS is dropped meanwhile
    if (!active.base.session->dtls.ssl) {

        testrun(OV_TIMER_INVALID != active.base.session->timer.handshake);
        testrun(ov_interconnect_session_media_io_ssl_external(
            active.base.session, garbage, sizeof(garbage), &passive.local));
        testrun(!active.base.session->dtls.ssl);
    }

    /* (5) Without encryption a passive side without fingerprint accepts
     * the handshake as before, the active side verifies its peer anyway.
     */

    active.base.encrypted = false;
    passive.base.encrypted = false;

    testrun(test_peer_session(&active, &passive));
    testrun(test_peer_session(&passive, &active));

    testrun(ov_interconnect_session_add(active.base.session, "loop0", 200));
    testrun(ov_interconnect_session_add(passive.base.session, "loop0", 100));

    testrun(ov_interconnect_session_handshake_active(
        active.base.session, ov_dtls_get_fingerprint(passive.dtls)));

    testrun(run_handshake(loop, &active, &passive));

    testrun(forward_and_check(loop, &active, &passive, 1, true));
    testrun(forward_and_check(loop, &passive, &active, 1, true));

    test_peer_clear(&active);
    test_peer_clear(&passive);

    testrun(NULL == ov_event_loop_free(loop));

    ov_interconnect_dtls_filter_deinit();
    testrun(srtp_err_status_ok == srtp_shutdown());

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_interconnect_session_handshake_retry(void) {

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

    testrun(test_peer_session(&active, &passive));
    testrun(test_peer_session(&passive, &active));

    testrun(ov_interconnect_session_set_remote_fingerprint(
        passive.base.session, ov_dtls_get_fingerprint(active.dtls)));

    /* The certificate of the remote does not verify (the verify location
     * is the own certificate): the handshake fails within openssl, with
     * a fatal alert for the passive side. Both drop their state. */

    ov_dtls *dtls = active.dtls;

    ov_dtls_config config = {.loop = loop};
    strncpy(config.cert, OV_TEST_CERT_ONE, PATH_MAX - 1);
    strncpy(config.key, OV_TEST_CERT_ONE_KEY, PATH_MAX - 1);
    strncpy(config.ca.file, OV_TEST_CERT_ONE, PATH_MAX - 1);
    strncpy(config.srtp.profile, OV_DTLS_SRTP_PROFILES,
            OV_DTLS_PROFILE_MAX - 1);

    ov_dtls *wrong = ov_dtls_create(config);
    testrun(wrong);

    active.base.session->config.dtls = wrong;

    testrun(ov_interconnect_session_handshake_active(
        active.base.session, ov_dtls_get_fingerprint(passive.dtls)));

    run(loop, 30);

    testrun(passive.base.count.dtls > 0);
    testrun(active.base.count.dtls > 0);
    testrun(!handshaked(active.base.session));
    testrun(!handshaked(passive.base.session));
    testrun(!active.base.session->dtls.ssl);
    testrun(!passive.base.session->dtls.ssl);
    testrun(OV_TIMER_INVALID != active.base.session->timer.handshake);

    /* A new session with the right verify location, and a remote which
     * does not answer: the session keeps trying, and is done once the
     * remote does. */

    testrun(test_peer_session(&active, &passive));
    wrong = ov_dtls_free(wrong);
    active.dtls = dtls;

    passive.base.deaf = true;
    passive.base.count.dtls = 0;

    testrun(ov_interconnect_session_handshake_active(
        active.base.session, ov_dtls_get_fingerprint(passive.dtls)));

    // (from the first ClientHello on, whatever the interval is)
    testrun(0 == active.base.session->dtls.deadline_usec);

    run(loop, 30);

    testrun(passive.base.count.dtls > 0);
    testrun(!handshaked(active.base.session));
    testrun(active.base.session->dtls.ssl);
    testrun(OV_TIMER_INVALID != active.base.session->timer.handshake);

    // not for ever: a new handshake, the remote may have dropped this one
    testrun(0 != active.base.session->dtls.deadline_usec);
    active.base.session->dtls.deadline_usec = 1;
    run(loop, 2);
    testrun(1 != active.base.session->dtls.deadline_usec);

    passive.base.deaf = false;

    testrun(run_handshake(loop, &active, &passive));

    // free with a handshake going on
    testrun(test_peer_session(&active, &passive));
    testrun(test_peer_session(&passive, &active));

    testrun(ov_interconnect_session_set_remote_fingerprint(
        passive.base.session, ov_dtls_get_fingerprint(active.dtls)));
    testrun(ov_interconnect_session_handshake_active(
        active.base.session, ov_dtls_get_fingerprint(passive.dtls)));

    passive.base.deaf = true;
    run(loop, 3);

    testrun(active.base.session->dtls.ssl);

    test_peer_clear(&active);
    test_peer_clear(&passive);

    testrun(NULL == ov_event_loop_free(loop));

    ov_interconnect_dtls_filter_deinit();
    testrun(srtp_err_status_ok == srtp_shutdown());

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A datagram which is lost, each one of the handshake: it is sent again. With
 * DTLS 1.3 both sides waited for each other without end. */
int test_handshake_datagram_lost(void) {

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

    for (size_t lose = 2; lose < 14; lose++) {

        // (2, 3 .. of the active side, 2, 3 .. of the passive one)
        active.base.lose = (0 == lose % 2) ? lose / 2 : 0;
        passive.base.lose = (0 == lose % 2) ? 0 : lose / 2;
        active.base.count.dtls = 0;
        passive.base.count.dtls = 0;

        testrun(test_peer_session(&active, &passive));
        testrun(test_peer_session(&passive, &active));

        testrun(ov_interconnect_session_set_remote_fingerprint(
            passive.base.session, ov_dtls_get_fingerprint(active.dtls)));
        testrun(ov_interconnect_session_handshake_active(
            active.base.session, ov_dtls_get_fingerprint(passive.dtls)));

        testrun(run_handshake(loop, &active, &passive));
    }

    test_peer_clear(&active);
    test_peer_clear(&passive);

    testrun(NULL == ov_event_loop_free(loop));

    ov_interconnect_dtls_filter_deinit();
    testrun(srtp_err_status_ok == srtp_shutdown());

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The active side is started again: no close, a new handshake at once */
int test_peer_started_again(void) {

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

    testrun(test_peer_session(&active, &passive));
    ov_interconnect_session *p = test_peer_session(&passive, &active);
    testrun(p);

    testrun(ov_interconnect_session_add(p, "loop0", 100));
    testrun(ov_interconnect_session_set_remote_fingerprint(
        p, ov_dtls_get_fingerprint(active.dtls)));
    testrun(ov_interconnect_session_handshake_active(
        active.base.session, ov_dtls_get_fingerprint(passive.dtls)));
    testrun(run_handshake(loop, &active, &passive));
    testrun(ov_interconnect_session_add(active.base.session, "loop0", 200));
    testrun(forward_and_check(loop, &active, &passive, 1, true));

    SSL *ssl = p->dtls.ssl;
    uint8_t key[OV_DTLS_KEY_MAX] = {0};
    memcpy(key, p->srtp.in.key, sizeof(key));

    /* (1) somebody sends a ClientHello with the address of the active side,
     * and nothing else: the media goes on, before and after the deadline */

    uint8_t hello[200] = {22, 0xfe, 0xfd, 0, 0, 0, 0, 0, 0, 0, 0, 0, 187, 1};
    testrun(starts_client_hello(hello, sizeof(hello)));
    testrun(!starts_client_hello(hello, 24));
    hello[4] = 1;
    testrun(!starts_client_hello(hello, sizeof(hello)));
    hello[4] = 0;

    for (size_t i = 0; i < 3; i++) {
        ov_interconnect_session_media_io_ssl_external(p, hello, sizeof(hello),
                                                      &active.local);
        testrun(handshaked(p) || p->former.ssl);
        testrun(forward_and_check(loop, &active, &passive,
                                  (uint16_t)(2 + i), true));
    }

    // as if parked with the state of a handshake which is not answered
    p->former = p->dtls;
    p->dtls = (struct ov_interconnect_association){.type = OV_DTLS_PASSIVE};
    testrun(forward_and_check(loop, &active, &passive, 5, true));
    testrun(forward_and_check(loop, &passive, &active, 1, true));
    testrun(passive_handshake_timeout_triggered(0, p));
    testrun(ssl == p->dtls.ssl);
    testrun(!p->former.ssl);
    testrun(handshaked(p));
    testrun(0 == memcmp(key, p->srtp.in.key, sizeof(key)));
    testrun(forward_and_check(loop, &active, &passive, 6, true));

    // (2) the active side itself, with a new session: new keys

    testrun(test_peer_session(&active, &passive));
    testrun(ov_interconnect_session_handshake_active(
        active.base.session, ov_dtls_get_fingerprint(passive.dtls)));

    for (size_t i = 0; (i < 200) && !handshaked(active.base.session); i++)
        run(loop, 1);

    testrun(run_handshake(loop, &active, &passive));
    testrun(!p->former.ssl);
    testrun(0 != memcmp(key, p->srtp.in.key, sizeof(key)));
    testrun(0 == memcmp(active.base.session->srtp.out.key, p->srtp.in.key,
                        sizeof(key)));

    testrun(ov_interconnect_session_add(active.base.session, "loop0", 200));
    testrun(forward_and_check(loop, &active, &passive, 1, true));
    testrun(forward_and_check(loop, &passive, &active, 2, true));

    test_peer_clear(&active);
    test_peer_clear(&passive);

    testrun(NULL == ov_event_loop_free(loop));

    ov_interconnect_dtls_filter_deinit();
    testrun(srtp_err_status_ok == srtp_shutdown());

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool dummy_timer(uint32_t id, void *data) {

    UNUSED(id);
    UNUSED(data);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool srtp_not_ready(ov_interconnect *self,
                           ov_interconnect_session *session) {

    UNUSED(session);
    as_test_base(self)->count.ready++;
    return false;
}

/*----------------------------------------------------------------------------*/

static ov_dtls *test_dtls(ov_event_loop *loop, const char *ca_file,
                          const char *ca_path) {

    ov_dtls_config config = {.loop = loop};

    strncpy(config.cert, OV_TEST_CERT_ONE, PATH_MAX - 1);
    strncpy(config.key, OV_TEST_CERT_ONE_KEY, PATH_MAX - 1);
    strncpy(config.srtp.profile, OV_DTLS_SRTP_PROFILES,
            OV_DTLS_PROFILE_MAX - 1);

    if (ca_file)
        strncpy(config.ca.file, ca_file, PATH_MAX - 1);
    if (ca_path)
        strncpy(config.ca.path, ca_path, PATH_MAX - 1);

    return ov_dtls_create(config);
}

/*----------------------------------------------------------------------------*/

/* A session of peer to itself: whatever it sends is dropped at its own
 * socket, the peer has no session the datagrams are handed to. */
static ov_interconnect_session *lonely_session(struct test_peer *peer) {

    ov_interconnect_session_config config = {

        .base = (ov_interconnect *)&peer->base,
        .loop = peer->loop,
        .dtls = peer->dtls,
        .signaling = -1,
        .reconnect_interval_usecs = TEST_INTERVAL_USECS,
        .keepalive_trigger_usec = 3600 * 1000 * 1000ull,
    };

    config.remote.media = peer->local;

    return ov_interconnect_session_create(config);
}

/*----------------------------------------------------------------------------*/

int test_handshake_states(void) {

    testrun(srtp_err_status_ok == srtp_init());
    testrun(ov_interconnect_dtls_filter_init());

    ov_event_loop *loop = test_loop_create();
    testrun(loop);

    struct test_peer active = {0};
    struct test_peer passive = {0};
    struct test_peer lonely = {0};

    testrun(test_peer_init(&active, loop, OV_TEST_CERT_ONE,
                           OV_TEST_CERT_ONE_KEY, OV_TEST_CERT_TWO, 100));
    testrun(test_peer_init(&passive, loop, OV_TEST_CERT_TWO,
                           OV_TEST_CERT_TWO_KEY, OV_TEST_CERT_ONE, 200));
    testrun(test_peer_init(&lonely, loop, OV_TEST_CERT_ONE,
                           OV_TEST_CERT_ONE_KEY, OV_TEST_CERT_TWO, 300));

    ov_interconnect_session *a = test_peer_session(&active, &passive);
    ov_interconnect_session *p = test_peer_session(&passive, &active);
    ov_interconnect_session *s = lonely_session(&lonely);
    testrun(a && p && s);

    uint8_t garbage[200] = {0};
    memset(garbage, 23, sizeof(garbage));

    // (1) nothing is done without session, or without its SSL

    testrun(!handshake_completed(NULL));
    testrun(!handshake_completed(s));
    testrun(!perform_ssl_client_handshake(NULL));
    testrun(!perform_ssl_client_handshake(s));
    testrun(!perform_ssl_client_handshake_triggered(0, NULL));
    testrun(!client_handshake_restart_triggered(0, NULL));
    testrun(!client_handshake_start(NULL));
    testrun(!passive_handshake_timeout_triggered(0, NULL));
    testrun(!handshake_passive_continue(NULL));
    testrun(!handshake_passive_continue(s));
    testrun(!client_ctx_create(NULL));
    testrun(!ssl_set_up(s, NULL));

    testrun(!s->dtls.ssl);
    testrun(!s->dtls.ctx);
    testrun(OV_TIMER_INVALID == s->timer.handshake);

    testrun(!handshake_passive(NULL, garbage, sizeof(garbage), &active.local));
    testrun(!handshake_passive(s, NULL, sizeof(garbage), &active.local));
    testrun(!handshake_passive(s, garbage, 0, &active.local));
    testrun(!handshake_passive(s, garbage, (size_t)INT_MAX + 1, &active.local));
    testrun(!handshake_passive(s, garbage, sizeof(garbage), NULL));
    testrun(!s->dtls.ssl);

    testrun(!ov_interconnect_session_media_io_ssl_external(
        s, garbage, (size_t)INT_MAX + 1, &active.local));

    // no DTLS config: neither role is started
    s->config.dtls = NULL;
    testrun(!client_ctx_create(s));
    testrun(!s->dtls.ctx);
    testrun(ov_interconnect_session_set_remote_fingerprint(
        s, ov_dtls_get_fingerprint(passive.dtls)));
    testrun(!handshake_passive(s, garbage, sizeof(garbage), &active.local));
    testrun(!s->dtls.ssl);
    s->config.dtls = lonely.dtls;

    // (2) the context of the active side

    testrun(client_ctx_create(s));
    SSL_CTX *ctx = s->dtls.ctx;
    testrun(ctx);
    testrun(SSL_VERIFY_PEER == SSL_CTX_get_verify_mode(ctx));

    // created once
    testrun(client_ctx_create(s));
    testrun(ctx == s->dtls.ctx);

    SSL_CTX_free(s->dtls.ctx);
    s->dtls.ctx = NULL;

    // without verify locations, and with a path of them
    ov_dtls *dtls = test_dtls(loop, NULL, NULL);
    testrun(dtls);
    s->config.dtls = dtls;
    testrun(client_ctx_create(s));
    testrun(s->dtls.ctx);
    SSL_CTX_free(s->dtls.ctx);
    s->dtls.ctx = NULL;
    s->config.dtls = lonely.dtls;
    dtls = ov_dtls_free(dtls);

    dtls = test_dtls(loop, NULL, "/tmp");
    testrun(dtls);
    s->config.dtls = dtls;
    testrun(client_ctx_create(s));
    testrun(s->dtls.ctx);
    SSL_CTX_free(s->dtls.ctx);
    s->dtls.ctx = NULL;
    s->config.dtls = lonely.dtls;
    dtls = ov_dtls_free(dtls);

    /* A verify location which is none: no context, no handshake, but a
     * next try */
    dtls = test_dtls(loop, OV_TEST_CERT_ONE_KEY, NULL);

    if (dtls) {

        s->config.dtls = dtls;
        testrun(!client_ctx_create(s));
        testrun(!s->dtls.ctx);

        testrun(!ov_interconnect_session_handshake_active(
            s, ov_dtls_get_fingerprint(passive.dtls)));
        testrun(OV_DTLS_ACTIVE == s->dtls.type);
        testrun(!s->dtls.ssl);
        testrun(!s->dtls.ctx);
        testrun(OV_TIMER_INVALID != s->timer.handshake);

        // DTLS for an active side without SSL is dropped
        testrun(ov_interconnect_session_media_io_ssl_external(
            s, garbage, sizeof(garbage), &lonely.local));
        testrun(!s->dtls.ssl);

        ov_interconnect_session_i_dtls_reset(s);
        testrun(OV_TIMER_INVALID == s->timer.handshake);

        s->config.dtls = lonely.dtls;
        dtls = ov_dtls_free(dtls);
    }

    // (3) a SSL which is set up, but of no role

    SSL *ssl = SSL_new(ov_dtls_get_ctx(lonely.dtls));
    testrun(ssl);
    testrun(!ssl_set_up(NULL, ssl));
    testrun(ssl_set_up(s, ssl));
    testrun(s->dtls.read && s->dtls.write);
    testrun(s == SSL_get_app_data(ssl));
    testrun(s->dtls.read == SSL_get_rbio(ssl));
    testrun(s->dtls.write == SSL_get_wbio(ssl));
    testrun(SSL_get_options(ssl) & SSL_OP_NO_RENEGOTIATION);
    testrun(SSL_get_options(ssl) & SSL_OP_NO_QUERY_MTU);
    SSL_set_accept_state(ssl);
    s->dtls.ssl = ssl;

    s->dtls.type = (ov_dtls_type)0x7f;
    testrun(!ov_interconnect_session_media_io_ssl_external(
        s, garbage, sizeof(garbage), &lonely.local));
    testrun(ssl == s->dtls.ssl);

    /* (4) the timeout of the passive handshake: a handshake which is not
     * done is dropped, nothing else */

    s->dtls.type = OV_DTLS_ACTIVE;
    testrun(passive_handshake_timeout_triggered(0, s));
    testrun(ssl == s->dtls.ssl);

    s->dtls.type = OV_DTLS_PASSIVE;
    s->dtls.handshaked = true;
    testrun(passive_handshake_timeout_triggered(0, s));
    testrun(ssl == s->dtls.ssl);
    s->dtls.handshaked = false;

    /* (5) a handshake which is "done" without keys (no SRTP profile was
     * negotiated by a SSL without handshake): not completed */

    lonely.base.encrypted = false;
    s->remote.fingerprint[0] = 0;
    testrun(!handshake_completed(s));
    testrun(!s->srtp.ready);
    testrun(!s->dtls.handshaked);
    testrun(!s->srtp.profile);
    testrun(ssl == s->dtls.ssl);
    lonely.base.encrypted = true;

    // with encryption the peer without fingerprint is no peer
    testrun(!handshake_completed(s));

    testrun(passive_handshake_timeout_triggered(0, s));
    testrun(!s->dtls.ssl);
    testrun(!s->dtls.read);
    testrun(!s->dtls.write);
    testrun(OV_TIMER_INVALID == s->timer.handshake);
    ssl = NULL;

    /* (6) the passive side continues its handshake with whatever it got:
     * garbage ends it */

    testrun(ov_interconnect_session_set_remote_fingerprint(
        s, ov_dtls_get_fingerprint(passive.dtls)));

    ssl = SSL_new(ov_dtls_get_ctx(lonely.dtls));
    testrun(ssl);
    testrun(ssl_set_up(s, ssl));
    SSL_set_accept_state(ssl);
    s->dtls.ssl = ssl;
    s->dtls.type = OV_DTLS_PASSIVE;

    // nothing to read yet: it waits, with a timeout
    testrun(handshake_passive_continue(s));
    testrun(ssl == s->dtls.ssl);
    testrun(OV_TIMER_INVALID != s->timer.handshake);
    const uint64_t deadline = s->dtls.deadline_usec;
    testrun(0 != deadline);

    // the deadline is set once
    testrun(handshake_passive_continue(s));
    testrun(deadline == s->dtls.deadline_usec);
    testrun(OV_TIMER_INVALID != s->timer.handshake);

    // data left by the SSL is dropped before the next datagram is written
    testrun(1 == BIO_write(s->dtls.read, "x", 1));
    testrun(ov_interconnect_session_media_io_ssl_external(
        s, garbage, sizeof(garbage), &lonely.local));

    if (s->dtls.ssl)
        testrun(BIO_ctrl_pending(s->dtls.read) <= sizeof(garbage));

    ov_interconnect_session_i_dtls_reset(s);
    testrun(!s->dtls.ssl);
    testrun(OV_TIMER_INVALID == s->timer.handshake);
    ssl = NULL;

    /* (6.1) the DTLS cookie is bound to the address of the peer: no
     * handshake with a peer without address */

    ov_socket_data nobody = {0};

    testrun(!handshake_passive(s, garbage, sizeof(garbage), &nobody));
    testrun(!s->dtls.ssl);
    testrun(OV_DTLS_PASSIVE == s->dtls.type);

    ssl = SSL_new(ov_dtls_get_ctx(lonely.dtls));
    testrun(ssl);
    testrun(ssl_set_up(s, ssl));
    SSL_set_accept_state(ssl);
    s->dtls.ssl = ssl;

    testrun(!ov_interconnect_session_media_io_ssl_external(
        s, garbage, sizeof(garbage), &nobody));
    testrun(ssl == s->dtls.ssl);
    testrun(0 == BIO_ctrl_pending(s->dtls.read));

    ov_interconnect_session_i_dtls_reset(s);
    testrun(!s->dtls.ssl);
    ssl = NULL;

    /* (6.2) a SRTP profile openssl does not know: no SSL is set up, for
     * neither role */

    char *profile = (char *)ov_dtls_get_srtp_profile(lonely.dtls);
    testrun(profile);
    char profiles[OV_DTLS_PROFILE_MAX] = {0};
    memcpy(profiles, profile, OV_DTLS_PROFILE_MAX);
    strcpy(profile, "SRTP_UNKNOWN");

    ssl = SSL_new(ov_dtls_get_ctx(lonely.dtls));
    testrun(ssl);
    testrun(!ssl_set_up(s, ssl));
    testrun(!s->dtls.read);
    testrun(!s->dtls.write);
    testrun(!SSL_get_rbio(ssl));
    testrun(!SSL_get_app_data(ssl));
    SSL_free(ssl);
    ssl = NULL;

    testrun(!handshake_passive(s, garbage, sizeof(garbage), &lonely.local));
    testrun(!s->dtls.ssl);
    testrun(OV_TIMER_INVALID == s->timer.handshake);

    // the active side tries again later
    testrun(!ov_interconnect_session_handshake_active(
        s, ov_dtls_get_fingerprint(passive.dtls)));
    testrun(!s->dtls.ssl);
    testrun(OV_DTLS_ACTIVE == s->dtls.type);
    testrun(OV_TIMER_INVALID != s->timer.handshake);

    memcpy(profile, profiles, OV_DTLS_PROFILE_MAX);

    // ... which works with the profiles it knows
    testrun(ov_event_loop_timer_unset(loop, s->timer.handshake, NULL));
    testrun(client_handshake_restart_triggered(0, s));
    testrun(s->dtls.ssl);
    testrun(s->dtls.ctx);
    testrun(SSL_is_init_finished(s->dtls.ssl) == 0);
    testrun(OV_TIMER_INVALID != s->timer.handshake);

    ov_interconnect_session_i_dtls_reset(s);
    testrun(!s->dtls.ssl);
    testrun(OV_TIMER_INVALID == s->timer.handshake);

    /* (6.3) no timer left: the handshake of the active side is neither
     * started nor continued, nothing of it is kept */

    uint32_t timers[128] = {0};
    size_t timers_set = 0;

    for (; timers_set < sizeof(timers) / sizeof(timers[0]); timers_set++) {

        timers[timers_set] = ov_event_loop_timer_set(
            loop, 3600 * 1000 * 1000ull, NULL, dummy_timer);

        if (OV_TIMER_INVALID == timers[timers_set])
            break;
    }

    testrun(0 < timers_set);
    testrun(timers_set < sizeof(timers) / sizeof(timers[0]));

    testrun(!ov_interconnect_session_handshake_active(
        s, ov_dtls_get_fingerprint(passive.dtls)));
    testrun(!s->dtls.ssl);
    testrun(!s->dtls.read);
    testrun(OV_TIMER_INVALID == s->timer.handshake);
    testrun(OV_DTLS_ACTIVE == s->dtls.type);

    // one timer: started with the next keepalive ...
    timers_set--;
    testrun(ov_event_loop_timer_unset(loop, timers[timers_set], NULL));

    ov_interconnect_session_i_handshake_check(s);
    testrun(s->dtls.ssl);
    testrun(OV_TIMER_INVALID != s->timer.handshake);

    // (not once more while it runs)
    const SSL *running = s->dtls.ssl;
    ov_interconnect_session_i_handshake_check(s);
    testrun(running == s->dtls.ssl);
    ov_interconnect_session_i_dtls_reset(s);

    // ... or by whoever asks for it ...
    testrun(ov_interconnect_session_handshake_active(
        s, ov_dtls_get_fingerprint(passive.dtls)));
    testrun(s->dtls.ssl);
    testrun(OV_TIMER_INVALID != s->timer.handshake);

    // ... and continued, as the timer of the handshake is free again
    testrun(perform_ssl_client_handshake(s));
    testrun(s->dtls.ssl);
    testrun(OV_TIMER_INVALID != s->timer.handshake);

    // the timer is gone
    testrun(ov_event_loop_timer_unset(loop, s->timer.handshake, NULL));
    s->timer.handshake = OV_TIMER_INVALID;
    timers[timers_set] = ov_event_loop_timer_set(loop, 3600 * 1000 * 1000ull,
                                                 NULL, dummy_timer);
    testrun(OV_TIMER_INVALID != timers[timers_set]);
    timers_set++;

    testrun(!perform_ssl_client_handshake(s));
    testrun(!s->dtls.ssl);
    testrun(OV_TIMER_INVALID == s->timer.handshake);

    for (size_t i = 0; i < timers_set; i++)
        testrun(ov_event_loop_timer_unset(loop, timers[i], NULL));

    // (7) the handshake of two sessions

    testrun(ov_interconnect_session_add(p, "loop0", 100));
    testrun(ov_interconnect_session_add(a, "loop0", 200));

    testrun(ov_interconnect_session_set_remote_fingerprint(
        p, ov_dtls_get_fingerprint(active.dtls)));
    testrun(ov_interconnect_session_handshake_active(
        a, ov_dtls_get_fingerprint(passive.dtls)));

    testrun(run_handshake(loop, &active, &passive));
    testrun(1 == active.base.count.ready);

    testrun(forward_and_check(loop, &active, &passive, 1, true));
    testrun(forward_and_check(loop, &passive, &active, 1, true));

    // nothing but alerts is expected: application data is read and dropped
    testrun(1 == SSL_write(p->dtls.ssl, "x", 1));
    size_t dtls_received = active.base.count.dtls;
    for (size_t i = 0; (i < 100) && (dtls_received == active.base.count.dtls);
         i++)
        run(loop, 1);
    testrun(dtls_received + 1 == active.base.count.dtls);
    testrun(handshaked(a));
    testrun(handshaked(p));
    testrun(forward_and_check(loop, &active, &passive, 2, true));

    // the timeout of the handshake does not end a handshake which is done
    testrun(passive_handshake_timeout_triggered(0, p));
    testrun(passive_handshake_timeout_triggered(0, a));
    testrun(handshaked(a));
    testrun(handshaked(p));

    /* (8) completed again, with a peer which is not the one signaled: the
     * session is what it was */

    char fingerprint[OV_DTLS_FINGERPRINT_MAX] = {0};
    memcpy(fingerprint, a->remote.fingerprint, OV_DTLS_FINGERPRINT_MAX);
    testrun(ov_interconnect_session_set_remote_fingerprint(
        a, ov_dtls_get_fingerprint(active.dtls)));
    testrun(!handshake_completed(a));
    testrun(1 == active.base.count.ready);
    memcpy(a->remote.fingerprint, fingerprint, OV_DTLS_FINGERPRINT_MAX);
    testrun(handshaked(a));
    testrun(forward_and_check(loop, &active, &passive, 3, true));

    /* (9) the base of the active side is told of the handshake, and MAY
     * refuse (drop) the session */

    ov_interconnect_session_i_base.srtp_ready = srtp_not_ready;
    testrun(!handshake_completed(a));
    ov_interconnect_session_i_base.srtp_ready = test_srtp_ready;
    testrun(2 == active.base.count.ready);
    testrun(handshaked(a));
    testrun(a->srtp.in.session && a->srtp.out.session);
    testrun(ov_interconnect_session_i_srtp_has_stream(a->srtp.out.session, 100));
    testrun(ov_interconnect_session_i_srtp_has_stream(a->srtp.in.session, 200));

    // the passive side does not tell its base
    testrun(handshake_completed(p));
    testrun(0 == passive.base.count.ready);
    testrun(handshaked(p));

    /* (10) the passive side closes DTLS: the active side drops its keys
     * and starts again later */

    testrun(0 <= SSL_shutdown(p->dtls.ssl));

    for (size_t i = 0; (i < 100) && a->dtls.ssl; i++)
        run(loop, 1);

    testrun(!a->dtls.ssl);
    testrun(!handshaked(a));
    testrun(!a->srtp.in.session);
    testrun(!a->srtp.out.session);
    testrun(!a->srtp.profile);
    testrun(OV_DTLS_ACTIVE == a->dtls.type);
    testrun(OV_TIMER_INVALID != a->timer.handshake);
    testrun(a->dtls.ctx);

    // no media meanwhile
    testrun(forward_and_check(loop, &active, &passive, 4, false));

    // the restart of the handshake: a new SSL, the context is kept
    ctx = a->dtls.ctx;
    testrun(ov_event_loop_timer_unset(loop, a->timer.handshake, NULL));
    testrun(client_handshake_restart_triggered(0, a));
    testrun(a->dtls.ssl);
    testrun(ctx == a->dtls.ctx);
    testrun(OV_TIMER_INVALID != a->timer.handshake);
    testrun(!handshaked(a));

    s = ov_interconnect_session_free(s);

    test_peer_clear(&active);
    test_peer_clear(&passive);
    test_peer_clear(&lonely);

    testrun(NULL == ov_event_loop_free(loop));

    ov_interconnect_dtls_filter_deinit();
    testrun(srtp_err_status_ok == srtp_shutdown());

    return testrun_log_success();
}


/*----------------------------------------------------------------------------*/

#ifdef DTLS1_3_VERSION

struct test_datagrams {

    struct {
        uint8_t data[2048];
        size_t size;
    } item[8];

    size_t count;
};

/* Take the DTLS datagrams which are at the socket of the peer. */
static void take_datagrams(const struct test_peer *peer,
                           struct test_datagrams *out) {

    memset(out, 0, sizeof(*out));

    while (out->count < sizeof(out->item) / sizeof(out->item[0])) {

        ssize_t bytes =
            recv(peer->base.socket, out->item[out->count].data,
                 sizeof(out->item[out->count].data), MSG_DONTWAIT);

        if (bytes < 1)
            break;

        if ((out->item[out->count].data[0] < 20) ||
            (out->item[out->count].data[0] > 63))
            continue;

        out->item[out->count].size = (size_t)bytes;
        out->count++;
    }
}

/*----------------------------------------------------------------------------*/

static bool feed_datagram(ov_interconnect_session *session,
                          const struct test_datagrams *from, size_t i,
                          const ov_socket_data *remote) {

    uint8_t copy[2048] = {0};
    memcpy(copy, from->item[i].data, from->item[i].size);

    return ov_interconnect_session_media_io_ssl_external(
        session, copy, from->item[i].size, remote);
}

#endif

/*----------------------------------------------------------------------------*/

/* A ClientHello without proof of its address occupies the passive side for
 * PASSIVE_DTLS13_HRR_TIMEOUT_USEC, whatever else is received meanwhile. */
int test_passive_unverified_deadline(void) {

#ifdef DTLS1_3_VERSION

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

    testrun(ov_interconnect_session_set_remote_fingerprint(
        p, ov_dtls_get_fingerprint(active.dtls)));

    // the datagrams for the passive side are handed over by the test
    testrun(ov_event_loop_unset(loop, passive.base.socket, NULL));

    testrun(ov_interconnect_session_handshake_active(
        a, ov_dtls_get_fingerprint(passive.dtls)));

    struct test_datagrams hello = {0};

    for (size_t i = 0; (i < 100) && (0 == hello.count); i++) {
        run(loop, 1);
        take_datagrams(&passive, &hello);
    }

    testrun(0 < hello.count);

    if (ov_dtls_client_hello_offers_dtls13(hello.item[0].data,
                                           hello.item[0].size)) {

        for (size_t i = 0; i < hello.count; i++)
            testrun(feed_datagram(p, &hello, i, &active.local));

        testrun(p->dtls.ssl);
        testrun(p->dtls.passive_dtls13_unverified);

        const uint64_t deadline = p->dtls.deadline_usec;
        testrun(0 != deadline);
        testrun(OV_TIMER_INVALID != p->timer.handshake);

        // (1) the ClientHello again, and junk: the deadline is the one it was

        struct test_datagrams junk = {.count = 1};
        memset(junk.item[0].data, 0xaa, 200);
        junk.item[0].data[0] = 22;
        junk.item[0].size = 200;

        SSL *ssl = p->dtls.ssl;

        for (size_t n = 0; n < 5; n++) {

            for (size_t i = 0; i < hello.count; i++)
                testrun(feed_datagram(p, &hello, i, &active.local));

            testrun(feed_datagram(p, &junk, 0, &active.local));

            testrun(ssl == p->dtls.ssl);
            testrun(p->dtls.passive_dtls13_unverified);
            testrun(deadline == p->dtls.deadline_usec);
        }

        // (2) the answer to the HelloRetryRequest, once it is complete

        struct test_datagrams answer = {0};

        // (several datagrams, which need not be there at the same time)
        for (size_t n = 0; (n < 1000) && p->dtls.passive_dtls13_unverified;
             n++) {

            run(loop, 1);
            take_datagrams(&passive, &answer);

            for (size_t i = 0; i < answer.count; i++)
                testrun(feed_datagram(p, &answer, i, &active.local));
        }

        testrun(!p->dtls.passive_dtls13_unverified);
        testrun(ssl == p->dtls.ssl);
        testrun(OV_TIMER_INVALID != p->timer.handshake);
        testrun(deadline < p->dtls.deadline_usec);

        // ... and the handshake goes on

        testrun(ov_event_loop_set(
            loop, passive.base.socket,
            OV_EVENT_IO_IN | OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE,
            &passive.base, test_io_media));
        testrun(run_handshake(loop, &active, &passive));

        // (3) without answer the slot is free again after the deadline

        a = test_peer_session(&active, &passive);
        p = test_peer_session(&passive, &active);
        testrun(a && p);
        testrun(ov_interconnect_session_set_remote_fingerprint(
            p, ov_dtls_get_fingerprint(active.dtls)));

        for (size_t i = 0; i < hello.count; i++)
            testrun(feed_datagram(p, &hello, i, &active.local));

        testrun(p->dtls.passive_dtls13_unverified);

        const uint64_t start = ov_time_get_current_time_usecs();
        const uint64_t limit = PASSIVE_DTLS13_HRR_TIMEOUT_USEC + 1500000;

        while (p->dtls.ssl &&
               (ov_time_get_current_time_usecs() - start < limit)) {

            testrun(feed_datagram(p, &junk, 0, &active.local));
            run(loop, 2);
        }

        testrun(!p->dtls.ssl);
        testrun(!p->dtls.passive_dtls13_unverified);
        testrun(OV_TIMER_INVALID == p->timer.handshake);

        // (4) the one of somebody else does not keep the peer out

        for (size_t i = 0; i < hello.count; i++)
            testrun(feed_datagram(p, &hello, i, &active.local));

        ssl = p->dtls.ssl;
        testrun(p->dtls.passive_dtls13_unverified);
        testrun(ov_event_loop_unset(loop, passive.base.socket, NULL));

        // (the answer to it reaches the peer, which did not ask yet)
        run(loop, 20);

        testrun(ov_interconnect_session_handshake_active(
            a, ov_dtls_get_fingerprint(passive.dtls)));

        struct test_datagrams own = {0};

        for (size_t i = 0; (i < 100) && (0 == own.count); i++) {
            run(loop, 1);
            take_datagrams(&passive, &own);
        }

        testrun(0 < own.count);

        for (size_t i = 0; i < own.count; i++)
            testrun(feed_datagram(p, &own, i, &active.local));

        testrun(p->dtls.ssl);

        uint8_t random[OV_DTLS_CLIENT_RANDOM_SIZE] = {0};
        testrun(sizeof(random) ==
                SSL_get_client_random(p->dtls.ssl, random, sizeof(random)));
        testrun(0 == memcmp(random,
                            ov_dtls_client_hello_random(own.item[0].data,
                                                        own.item[0].size),
                            sizeof(random)));

        testrun(ov_event_loop_set(
            loop, passive.base.socket,
            OV_EVENT_IO_IN | OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE,
            &passive.base, test_io_media));
        testrun(run_handshake(loop, &active, &passive));
    }

    test_peer_clear(&active);
    test_peer_clear(&passive);

    testrun(NULL == ov_event_loop_free(loop));

    ov_interconnect_dtls_filter_deinit();
    testrun(srtp_err_status_ok == srtp_shutdown());

#endif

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

    testrun_test(test_ov_interconnect_session_handshake);
    testrun_test(test_ov_interconnect_session_handshake_fingerprint);
    testrun_test(test_ov_interconnect_session_handshake_retry);
    testrun_test(test_handshake_datagram_lost);
    testrun_test(test_peer_started_again);
    testrun_test(test_handshake_states);
    testrun_test(test_passive_unverified_deadline);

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
