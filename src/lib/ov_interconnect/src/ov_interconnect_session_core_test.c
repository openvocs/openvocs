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
        @file           ov_interconnect_session_core_test.c
        @author         Töpfer, Markus

        @date           2026-01-15

        Unit tests for ov_interconnect_session_core.c.

        ------------------------------------------------------------------------
*/
#include <errno.h>
#include "ov_interconnect_session_core.c"
#include "ov_interconnect_session_test_helper.h"

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_interconnect_session_create(void) {

    ov_event_loop *loop = test_loop_create();
    testrun(loop);

    struct test_base test = {.socket = -1};

    ov_interconnect_session_config config = {0};

    testrun(!ov_interconnect_session_create(config));

    config.loop = loop;
    testrun(!ov_interconnect_session_create(config));

    config.loop = NULL;
    config.base = (ov_interconnect *)&test;
    testrun(!ov_interconnect_session_create(config));

    config.loop = loop;

    // unterminated strings of the config
    memset(config.remote.media.host, 'a', OV_HOST_NAME_MAX);
    memset(config.remote.interface, 'b', OV_INTERCONNECT_INTERFACE_NAME_MAX);

    ov_interconnect_session *session = ov_interconnect_session_create(config);
    testrun(session);

    testrun(OV_HOST_NAME_MAX - 1 == strlen(session->config.remote.media.host));
    testrun(OV_INTERCONNECT_INTERFACE_NAME_MAX - 1 ==
            strlen(session->config.remote.interface));

    // defaults
    testrun(100000 == session->config.reconnect_interval_usecs);
    testrun(30000000 == session->config.keepalive_trigger_usec);
    testrun(OV_TIMER_INVALID != session->timer.keepalive);
    testrun(OV_TIMER_INVALID == session->timer.handshake);
    testrun(!session->dtls.ssl);
    testrun(!session->dtls.handshaked);
    testrun(!session->srtp.ready);
    testrun(0 != session->id[0]);

    testrun(-1 == ov_interconnect_session_get_signaling_socket(NULL));
    testrun(0 == ov_interconnect_session_get_signaling_socket(session));

    testrun(!ov_interconnect_session_loops_added(NULL));
    testrun(!ov_interconnect_session_loops_added(session));
    testrun(!ov_interconnect_session_added_loops(NULL));
    testrun(ov_interconnect_session_added_loops(session));
    testrun(ov_interconnect_session_loops_added(session));

    testrun(0 == ov_interconnect_session_get_media_remote(NULL).host[0]);
    testrun('a' == ov_interconnect_session_get_media_remote(session).host[0]);

    testrun(NULL == ov_interconnect_session_free(session));
    testrun(NULL == ov_interconnect_session_free(NULL));

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


int test_ov_interconnect_session_add(void) {

    ov_event_loop *loop = test_loop_create();
    testrun(loop);

    struct test_base test = {.socket = -1};
    strcpy(test.loops[0].name, "loop0");
    test.loops[0].ssrc = 100;
    strcpy(test.loops[1].name, "loop1");
    test.loops[1].ssrc = 101;

    ov_interconnect_session *session =
        ov_interconnect_session_create((ov_interconnect_session_config){
            .base = (ov_interconnect *)&test, .loop = loop});
    testrun(session);

    testrun(!ov_interconnect_session_add(NULL, "loop0", 1));
    testrun(!ov_interconnect_session_add(session, NULL, 1));
    testrun(!ov_interconnect_session_add(session, "loop0", 0));
    testrun(0 == ov_dict_count(session->loops));
    testrun(0 == ov_dict_count(session->ssrcs));

    // no SRTP session yet: nothing but the names and SSRCs is kept
    testrun(ov_interconnect_session_add(session, "loop0", 1));
    testrun(1 == ov_dict_count(session->loops));
    testrun(1 == ov_dict_count(session->ssrcs));
    testrun(0 == strcmp("loop0", ov_dict_get(session->ssrcs, (void *)1)));
    testrun(1 == (uintptr_t)ov_dict_get(session->loops, "loop0"));
    testrun(test.loops[0].mixer);
    testrun(!test.loops[1].mixer);

    // again
    testrun(ov_interconnect_session_add(session, "loop0", 1));
    testrun(1 == ov_dict_count(session->loops));
    testrun(1 == ov_dict_count(session->ssrcs));

    // the SSRC of another loop, and the SSRC of the local loop
    testrun(!ov_interconnect_session_add(session, "loop1", 1));
    testrun(!ov_interconnect_session_add(session, "loop1", 101));
    testrun(1 == ov_dict_count(session->loops));
    testrun(1 == ov_dict_count(session->ssrcs));
    testrun(0 == strcmp("loop0", ov_dict_get(session->ssrcs, (void *)1)));

    testrun(ov_interconnect_session_add(session, "loop1", 2));
    testrun(2 == ov_dict_count(session->loops));
    testrun(2 == ov_dict_count(session->ssrcs));

    /* A loop announced again replaces its SSRC. Each SSRC was kept: 1000
     * announcements were 1000 SSRCs (and SRTP streams). */

    for (uint32_t ssrc = 1000; ssrc < 2000; ssrc++)
        testrun(ov_interconnect_session_add(session, "loop0", ssrc));

    testrun(2 == ov_dict_count(session->loops));
    testrun(2 == ov_dict_count(session->ssrcs));
    testrun(!ov_dict_is_set(session->ssrcs, (void *)1));
    testrun(!ov_dict_is_set(session->ssrcs, (void *)1000));
    testrun(0 == strcmp("loop0", ov_dict_get(session->ssrcs, (void *)1999)));
    testrun(1999 == (uintptr_t)ov_dict_get(session->loops, "loop0"));

    /* The SSRCs given up are not used again with these keys, by no loop:
     * a new stream of them would take their frames recorded before. */
    testrun(1000 == ov_dict_count(session->retired));
    testrun(!ov_interconnect_session_add(session, "loop0", 1));
    testrun(!ov_interconnect_session_add(session, "loop0", 1500));
    testrun(!ov_interconnect_session_add(session, "loop1", 1));
    testrun(1999 == (uintptr_t)ov_dict_get(session->loops, "loop0"));
    testrun(2 == (uintptr_t)ov_dict_get(session->loops, "loop1"));

    // ... until the next keys
    ov_interconnect_session_i_srtp_reset(session);
    testrun(0 == ov_dict_count(session->retired));
    testrun(ov_interconnect_session_add(session, "loop1", 1));
    testrun(0 == strcmp("loop1", ov_dict_get(session->ssrcs, (void *)1)));
    testrun(!ov_dict_is_set(session->ssrcs, (void *)2));
    testrun(ov_dict_is_set(session->retired, (void *)2));

    /* Loops the interconnect does not have are kept by name (the caller
     * is expected not to add them), up to the limit. */

    char name[32] = {0};

    for (uint32_t i = 2; i < OV_INTERCONNECT_SESSION_LOOPS_MAX; i++) {
        snprintf(name, sizeof(name), "unknown%" PRIu32, i);
        testrun(ov_interconnect_session_add(session, name, 10000 + i));
    }

    testrun(OV_INTERCONNECT_SESSION_LOOPS_MAX == ov_dict_count(session->loops));
    testrun(OV_INTERCONNECT_SESSION_LOOPS_MAX == ov_dict_count(session->ssrcs));

    testrun(!ov_interconnect_session_add(session, "one more", 5));
    testrun(OV_INTERCONNECT_SESSION_LOOPS_MAX == ov_dict_count(session->loops));
    testrun(OV_INTERCONNECT_SESSION_LOOPS_MAX == ov_dict_count(session->ssrcs));

    // a loop of the session still replaces its SSRC
    testrun(ov_interconnect_session_add(session, "loop0", 5));
    testrun(OV_INTERCONNECT_SESSION_LOOPS_MAX == ov_dict_count(session->loops));
    testrun(OV_INTERCONNECT_SESSION_LOOPS_MAX == ov_dict_count(session->ssrcs));

    testrun(NULL == ov_interconnect_session_free(session));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A remote replacing SSRCs without end is stopped, not kept in memory */
int test_session_retired_ssrcs_max(void) {

    ov_event_loop *loop = test_loop_create();
    testrun(loop);

    struct test_base test = {.socket = -1};
    strcpy(test.loops[0].name, "loop0");
    test.loops[0].ssrc = 100;

    ov_interconnect_session *session =
        ov_interconnect_session_create((ov_interconnect_session_config){
            .base = (ov_interconnect *)&test, .loop = loop});
    testrun(session);

    uint32_t ssrc = 1000;
    testrun(ov_interconnect_session_add(session, "loop0", ssrc));

    for (size_t i = 0; i < OV_INTERCONNECT_SESSION_RETIRED_SSRCS_MAX; i++)
        testrun(ov_interconnect_session_add(session, "loop0", ++ssrc));

    testrun(OV_INTERCONNECT_SESSION_RETIRED_SSRCS_MAX ==
            ov_dict_count(session->retired));
    testrun(!ov_interconnect_session_add(session, "loop0", ssrc + 1));
    testrun(ssrc == (uintptr_t)ov_dict_get(session->loops, "loop0"));

    // a new loop is no replacement
    testrun(ov_interconnect_session_add(session, "loop1", ssrc + 1));

    ov_interconnect_session_i_srtp_reset(session);
    testrun(ov_interconnect_session_add(session, "loop0", ssrc + 2));

    testrun(NULL == ov_interconnect_session_free(session));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_interconnect_session_no_media_before_handshake(void) {

    ov_event_loop *loop = test_loop_create();
    testrun(loop);

    struct test_peer one = {0};
    struct test_peer two = {0};

    testrun(test_peer_init(&one, loop, OV_TEST_CERT_ONE, OV_TEST_CERT_ONE_KEY,
                           OV_TEST_CERT_TWO, 100));
    testrun(test_peer_init(&two, loop, OV_TEST_CERT_TWO, OV_TEST_CERT_TWO_KEY,
                           OV_TEST_CERT_ONE, 200));

    // two is a socket without session
    ov_interconnect_session *session = test_peer_session(&one, &two);
    testrun(session);

    const ov_interconnect_loop *loop0 =
        (const ov_interconnect_loop *)&one.base.loops[0];

    uint8_t rtp[OV_UDP_PAYLOAD_OCTETS + 100] = {0};
    size_t length = test_rtp(rtp, 1, 100);

    testrun(!ov_interconnect_session_forward_loop_io(NULL, loop0, rtp, length));
    testrun(
        !ov_interconnect_session_forward_loop_io(session, NULL, rtp, length));
    testrun(
        !ov_interconnect_session_forward_loop_io(session, loop0, NULL, length));
    testrun(!ov_interconnect_session_forward_loop_io(session, loop0, rtp, 0));

    // not a loop of the session
    testrun(
        ov_interconnect_session_forward_loop_io(session, loop0, rtp, length));

    /* A loop of the session, added before any handshake - with and
     * without encryption. With encryption this was srtp_protect without
     * SRTP session, i.e. the end of the process. Without, plain RTP was
     * sent to wherever signaling said. */

    testrun(ov_interconnect_session_add(session, "loop0", 200));

    testrun(
        ov_interconnect_session_forward_loop_io(session, loop0, rtp, length));

    one.base.encrypted = false;

    testrun(
        ov_interconnect_session_forward_loop_io(session, loop0, rtp, length));

    run(loop, 5);
    testrun(0 == two.base.count.rtp);

    /* Nothing is accepted either. Without encryption the frame of a known
     * SSRC would be sent to the loop as it is. */

    length = test_rtp(rtp, 1, 200);

    testrun(!ov_interconnect_session_media_io_external(NULL, rtp, length,
                                                       &two.local));
    testrun(!ov_interconnect_session_media_io_external(session, NULL, length,
                                                       &two.local));
    testrun(!ov_interconnect_session_media_io_external(session, rtp, 0,
                                                       &two.local));
    testrun(
        !ov_interconnect_session_media_io_external(session, rtp, length, NULL));

    testrun(ov_interconnect_session_media_io_external(session, rtp, length,
                                                      &two.local));
    testrun(0 == one.base.loops[0].sent);

    one.base.encrypted = true;

    testrun(ov_interconnect_session_media_io_external(session, rtp, length,
                                                      &two.local));
    testrun(0 == one.base.loops[0].sent);

    // DTLS parameter
    testrun(!ov_interconnect_session_media_io_ssl_external(NULL, rtp, length,
                                                           &two.local));
    testrun(!ov_interconnect_session_media_io_ssl_external(session, NULL,
                                                           length, &two.local));
    testrun(!ov_interconnect_session_media_io_ssl_external(session, rtp, 0,
                                                           &two.local));
    testrun(!ov_interconnect_session_media_io_ssl_external(session, rtp, length,
                                                           NULL));

    testrun(-1 == ov_interconnect_session_send(NULL, rtp, length));
    testrun(-1 == ov_interconnect_session_send(session, NULL, length));
    testrun(-1 == ov_interconnect_session_send(session, rtp, 0));

    test_peer_clear(&one);
    test_peer_clear(&two);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The next keepalive of the session now, instead of when its timer is due */
static bool keepalive_now(ov_interconnect_session *session) {

    if (OV_TIMER_INVALID != session->timer.keepalive) {
        ov_event_loop_timer_unset(session->config.loop,
                                  session->timer.keepalive, NULL);
        session->timer.keepalive = OV_TIMER_INVALID;
    }

    return send_keepalive(0, session);
}

/*----------------------------------------------------------------------------*/

static bool run_until_stun(ov_event_loop *loop, const struct test_base *test,
                           size_t count) {

    for (size_t i = 0; (i < 100) && (test->count.stun < count); i++)
        ov_event_loop_run(loop, TEST_INTERVAL_USECS);

    return (count == test->count.stun);
}

/*----------------------------------------------------------------------------*/

static bool run_until_answered(ov_event_loop *loop,
                               const ov_interconnect_session *session) {

    for (size_t i = 0; (i < 100) && (0 != session->keepalive.open); i++)
        ov_event_loop_run(loop, TEST_INTERVAL_USECS);

    return (0 == session->keepalive.open);
}

/*----------------------------------------------------------------------------*/

int test_session_probe(void) {

    /* A peer whose connection dropped without a close connected again and
     * claims the media address of its old session: the address was taken
     * until KEEPALIVE_OPEN_MAX keepalive intervals were over.
     * The old session is probed, a dead one is reset within
     * KEEPALIVE_OPEN_MAX probe intervals. The keepalives are sent by the
     * test (keepalive_now), not by the timer. */

    // 5 probes nobody answers span 10 seconds at least
    testrun((KEEPALIVE_OPEN_MAX - 1) * KEEPALIVE_PROBE_USEC >=
            10 * 1000 * 1000);

    ov_event_loop *loop = test_loop_create();
    testrun(loop);

    struct test_peer one = {0};
    struct test_peer two = {0};

    testrun(test_peer_init(&one, loop, OV_TEST_CERT_ONE, OV_TEST_CERT_ONE_KEY,
                           OV_TEST_CERT_TWO, 100));
    testrun(test_peer_init(&two, loop, OV_TEST_CERT_TWO, OV_TEST_CERT_TWO_KEY,
                           OV_TEST_CERT_ONE, 200));

    // the answers of two are checked by the session of one
    ov_interconnect_session *session = test_peer_session(&one, &two);
    testrun(session);
    testrun(KEEPALIVE_PROBE_USEC < session->config.keepalive_trigger_usec);
    testrun(session->config.keepalive_trigger_usec == keepalive_interval(session));

    testrun(!ov_interconnect_session_i_probe(NULL));

    // (1) a probe which is answered late, after the next ones were sent

    testrun(ov_interconnect_session_i_probe(session));
    testrun(session->keepalive.probing);
    testrun(1 == session->keepalive.open);
    testrun(KEEPALIVE_PROBE_USEC == keepalive_interval(session));
    testrun(run_until_stun(loop, &two.base, 1));

    // the claims of the address again: no other probe
    uint32_t timer = session->timer.keepalive;
    testrun(ov_interconnect_session_i_probe(session));
    testrun(ov_interconnect_session_i_probe(session));
    testrun(1 == session->keepalive.open);
    testrun(timer == session->timer.keepalive);

    testrun(keepalive_now(session));
    testrun(keepalive_now(session));
    testrun(3 == session->keepalive.open);
    testrun(run_until_stun(loop, &two.base, 3));

    // the answer to the first one keeps the session
    testrun(test_stun_answer(&two.base, 0));
    testrun(run_until_answered(loop, session));
    testrun(!session->keepalive.probing);
    testrun(0 != session->keepalive.probe_answered_usec);
    testrun(session->config.keepalive_trigger_usec == keepalive_interval(session));

    // the answers to the other ones are answers to nothing
    testrun(test_stun_answer(&two.base, 2));
    testrun(test_stun_answer(&two.base, 1));
    testrun(keepalive_now(session));
    testrun(1 == session->keepalive.open);
    testrun(run_until_stun(loop, &two.base, 4));
    run(loop, 3);
    testrun(1 == session->keepalive.open);
    testrun(0 == one.base.count.reset);

    /* (2) more claims after the answer do not start a probe: whoever
     * claims the address does not make its peer answer each time */

    for (size_t i = 0; i < 10; i++) {
        testrun(ov_interconnect_session_i_probe(session));
        testrun(!session->keepalive.probing);
    }
    testrun(1 == session->keepalive.open);
    run(loop, 3);
    testrun(4 == two.base.count.stun);

    // ... until the hold off is over
    session->keepalive.probe_answered_usec -= KEEPALIVE_PROBE_HOLDOFF_USEC;
    testrun(ov_interconnect_session_i_probe(session));
    testrun(session->keepalive.probing);
    testrun(2 == session->keepalive.open);
    testrun(run_until_stun(loop, &two.base, 5));

    // (3) a probe nobody answers: the session is reset

    for (size_t i = 2; i < KEEPALIVE_OPEN_MAX; i++) {
        testrun(keepalive_now(session));
        testrun(0 == one.base.count.reset);
    }
    testrun(KEEPALIVE_OPEN_MAX == session->keepalive.open);
    testrun(keepalive_now(session));
    testrun(1 == one.base.count.reset);

    testrun(run_until_stun(loop, &two.base, 3 + KEEPALIVE_OPEN_MAX));

    test_peer_clear(&one);
    test_peer_clear(&two);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_claim_log(void) {

    /* Each refused claim of the media address of a session was logged: any
     * registered peer was able to flood the log. */

    ov_event_loop *loop = test_loop_create();
    testrun(loop);

    struct test_peer one = {0};
    struct test_peer two = {0};

    testrun(test_peer_init(&one, loop, OV_TEST_CERT_ONE, OV_TEST_CERT_ONE_KEY,
                           OV_TEST_CERT_TWO, 100));
    testrun(test_peer_init(&two, loop, OV_TEST_CERT_TWO, OV_TEST_CERT_TWO_KEY,
                           OV_TEST_CERT_ONE, 200));

    ov_interconnect_session *session = test_peer_session(&one, &two);
    testrun(session);

    uint64_t suppressed = 42;
    const uint64_t t = 1000 * 1000 * 1000;

    testrun(!ov_interconnect_session_i_claim_log_due(NULL, t, &suppressed));
    testrun(!ov_interconnect_session_i_claim_log_due(session, t, NULL));

    // the first one
    testrun(ov_interconnect_session_i_claim_log_due(session, t, &suppressed));
    testrun(0 == suppressed);

    // within the interval: counted
    for (uint64_t i = 0; i < 3; i++) {
        testrun(!ov_interconnect_session_i_claim_log_due(
            session, t + i * 1000 * 1000, &suppressed));
    }
    testrun(!ov_interconnect_session_i_claim_log_due(
        session, t + CLAIM_LOG_INTERVAL_USEC - 1, &suppressed));

    // a clock which went back
    testrun(!ov_interconnect_session_i_claim_log_due(session, t - 1,
                                                     &suppressed));

    // the interval is over: logged with the number of the others
    testrun(ov_interconnect_session_i_claim_log_due(
        session, t + CLAIM_LOG_INTERVAL_USEC, &suppressed));
    testrun(5 == suppressed);
    testrun(!ov_interconnect_session_i_claim_log_due(
        session, t + CLAIM_LOG_INTERVAL_USEC + 1, &suppressed));
    testrun(ov_interconnect_session_i_claim_log_due(
        session, t + 2 * CLAIM_LOG_INTERVAL_USEC + 1, &suppressed));
    testrun(1 == suppressed);

    test_peer_clear(&one);
    test_peer_clear(&two);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Forward a frame of loop0 of from and check what loop0 of to got. */

int test_ov_interconnect_session_keepalive(void) {

    ov_event_loop *loop = test_loop_create();
    testrun(loop);

    struct test_peer one = {0};
    struct test_peer two = {0};

    testrun(test_peer_init(&one, loop, OV_TEST_CERT_ONE, OV_TEST_CERT_ONE_KEY,
                           OV_TEST_CERT_TWO, 100));
    testrun(test_peer_init(&two, loop, OV_TEST_CERT_TWO, OV_TEST_CERT_TWO_KEY,
                           OV_TEST_CERT_ONE, 200));

    ov_interconnect_session_config config = {

        .base = (ov_interconnect *)&one.base,
        .loop = loop,
        .dtls = one.dtls,
        .signaling = -1,
        .keepalive_trigger_usec = TEST_INTERVAL_USECS,
    };

    config.remote.media = two.local;

    ov_interconnect_session *session = ov_interconnect_session_create(config);
    testrun(session);

    testrun(4 == keepalive_open_max(session));
    session->keepalive.probing = true;
    testrun(5 == keepalive_open_max(session));
    session->keepalive.probing = false;

    // the default: a dead path is found within minutes
    ov_interconnect_session_config defaults = config;
    defaults.keepalive_trigger_usec = 0;
    ov_interconnect_session *other = ov_interconnect_session_create(defaults);
    testrun(other);
    testrun(30 * 1000 * 1000 == keepalive_interval(other));
    testrun(NULL == ov_interconnect_session_free(other));

    testrun(!ov_interconnect_session_set_keepalive_response(NULL));
    testrun(!ov_interconnect_session_set_keepalive_error(NULL, 1));
    testrun(!ov_interconnect_session_set_keepalive_error(session, -1));

    // keepalives are sent, and answered by the test
    for (size_t i = 0; i < 20; i++) {

        ov_event_loop_run(loop, TEST_INTERVAL_USECS);
        testrun(ov_interconnect_session_set_keepalive_response(session));
    }

    testrun(two.base.count.stun > 5);
    testrun(0 == one.base.count.reset);

    // not answered: the base is asked to reset the session
    run(loop, 2 * KEEPALIVE_OPEN_MAX);

    testrun(one.base.count.reset > 0);

    testrun(ov_interconnect_session_set_keepalive_response(session));
    testrun(0 == session->keepalive.open);
    testrun(ov_interconnect_session_set_keepalive_error(session, 3));
    testrun(3 == session->keepalive.open);

    /* Keepalives which cannot be sent count as well. Such a session was
     * never reset. */

    testrun(NULL == ov_interconnect_session_free(session));

    // the last keepalive may still be on its way
    run(loop, 5);

    strcpy(config.remote.media.host, "not an address");
    session = ov_interconnect_session_create(config);
    testrun(session);

    one.base.count.reset = 0;
    two.base.count.stun = 0;

    run(loop, 2 * KEEPALIVE_OPEN_MAX);

    testrun(0 == two.base.count.stun);
    testrun(one.base.count.reset > 0);

    testrun(NULL == ov_interconnect_session_free(session));

    test_peer_clear(&one);
    test_peer_clear(&two);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static const char *loop_without_name(const ov_interconnect_loop *loop) {

    UNUSED(loop);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool loop_send_fails(ov_interconnect_loop *loop, const uint8_t *buffer,
                            size_t size) {

    UNUSED(buffer);
    UNUSED(size);

    // counted, but nothing is kept
    ((struct test_loop *)loop)->sent++;
    return false;
}

/*----------------------------------------------------------------------------*/

/* Runs the loop until the counter is not value any more, 1 second at most. */
static bool run_until_changed(ov_event_loop *loop, const size_t *counter,
                              size_t value) {

    for (size_t i = 0; (i < 100) && (value == *counter); i++)
        run(loop, 1);

    return (value != *counter);
}

/*----------------------------------------------------------------------------*/

int test_session_keepalive_and_send(void) {

    ov_event_loop *loop = test_loop_create();
    testrun(loop);

    struct test_peer one = {0};
    struct test_peer two = {0};

    testrun(test_peer_init(&one, loop, OV_TEST_CERT_ONE, OV_TEST_CERT_ONE_KEY,
                           OV_TEST_CERT_TWO, 100));
    testrun(test_peer_init(&two, loop, OV_TEST_CERT_TWO, OV_TEST_CERT_TWO_KEY,
                           OV_TEST_CERT_ONE, 200));

    // no session without base
    ov_interconnect_session_config config = {
        .loop = loop,
        .dtls = one.dtls,
    };
    testrun(!ov_interconnect_session_create(config));

    // two is a socket without session
    ov_interconnect_session *session = test_peer_session(&one, &two);
    testrun(session);

    const int socket = one.base.socket;
    const ov_socket_data remote = session->config.remote.media;

    // (1) the reset of a session is done by its base

    testrun(!reset_session(NULL));
    testrun(0 == one.base.count.reset);
    testrun(reset_session(session));
    testrun(1 == one.base.count.reset);

    /* (2) the binding request of the keepalive: counted as open, sent or
     * not, with the transaction id of the response */

    testrun(!send_stun_binding_request(NULL));
    testrun(0 == session->keepalive.open);
    testrun(0 == session->keepalive.tx_ids);

    testrun(send_stun_binding_request(session));
    testrun(1 == session->keepalive.open);
    testrun(1 == session->keepalive.tx_ids);
    testrun(run_until_changed(loop, &two.base.count.stun, 0));
    testrun(1 == two.base.count.stun);

    uint8_t first[12] = {0};
    memcpy(first, session->keepalive.transaction_id[0], 12);

    testrun(send_stun_binding_request(session));
    testrun(2 == session->keepalive.open);
    testrun(2 == session->keepalive.tx_ids);
    testrun(0 != memcmp(first, session->keepalive.transaction_id[1], 12));
    testrun(run_until_changed(loop, &two.base.count.stun, 1));

    // no media socket: no transaction
    one.base.socket = -1;
    testrun(!send_stun_binding_request(session));
    testrun(3 == session->keepalive.open);
    testrun(2 == session->keepalive.tx_ids);
    one.base.socket = socket;

    // a remote which is no address
    strcpy(session->config.remote.media.host, "not-an-ip.example");
    testrun(!send_stun_binding_request(session));
    testrun(4 == session->keepalive.open);
    session->config.remote.media = remote;

    run(loop, 3);
    testrun(2 == two.base.count.stun);

    /* (3) the response of a keepalive has the transaction id of one of the
     * last KEEPALIVE_OPEN_MAX requests */

    uint8_t id[12] = {0};
    memcpy(id, session->keepalive.transaction_id[2], 12);
    uint8_t unknown[12] = {0};
    memcpy(unknown, id, 12);
    unknown[11] ^= 1;

    testrun(!ov_interconnect_session_check_keepalive_response(NULL, id, 12));
    testrun(
        !ov_interconnect_session_check_keepalive_response(session, NULL, 12));
    testrun(
        !ov_interconnect_session_check_keepalive_response(session, id, 11));
    testrun(
        !ov_interconnect_session_check_keepalive_response(session, id, 13));
    testrun(!ov_interconnect_session_check_keepalive_response(session, unknown,
                                                              12));
    testrun(4 == session->keepalive.open);
    testrun(3 == session->keepalive.tx_ids);

    // the first one, answered after the later ones were sent
    testrun(
        ov_interconnect_session_check_keepalive_response(session, first, 12));
    testrun(0 == session->keepalive.open);
    testrun(0 == session->keepalive.tx_ids);

    // a response is the response of the requests until then
    testrun(
        !ov_interconnect_session_check_keepalive_response(session, id, 12));
    testrun(
        !ov_interconnect_session_check_keepalive_response(session, first, 12));

    // the oldest of more than KEEPALIVE_OPEN_MAX requests is forgotten
    uint8_t ids[KEEPALIVE_OPEN_MAX + 1][12] = {0};
    strcpy(session->config.remote.media.host, "not-an-ip.example");
    for (size_t i = 0; i < KEEPALIVE_OPEN_MAX + 1; i++) {
        testrun(!send_stun_binding_request(session));
        size_t last = (session->keepalive.tx_next + KEEPALIVE_OPEN_MAX - 1) %
                      KEEPALIVE_OPEN_MAX;
        memcpy(ids[i], session->keepalive.transaction_id[last], 12);
    }
    session->config.remote.media = remote;
    testrun(KEEPALIVE_OPEN_MAX == session->keepalive.tx_ids);
    testrun(
        !ov_interconnect_session_check_keepalive_response(session, ids[0], 12));
    testrun(
        ov_interconnect_session_check_keepalive_response(session, ids[1], 12));
    testrun(0 == session->keepalive.open);

    // (4) the timer of the keepalive

    testrun(!send_keepalive(0, NULL));

    testrun(OV_TIMER_INVALID != session->timer.keepalive);
    testrun(ov_event_loop_timer_unset(loop, session->timer.keepalive, NULL));

    testrun(send_keepalive(0, session));
    testrun(1 == session->keepalive.open);
    testrun(OV_TIMER_INVALID != session->timer.keepalive);
    testrun(run_until_changed(loop, &two.base.count.stun, 2));
    testrun(1 == one.base.count.reset);

    // too many without response: the session is reset, nothing is sent
    testrun(ov_event_loop_timer_unset(loop, session->timer.keepalive, NULL));
    testrun(ov_interconnect_session_set_keepalive_error(session,
                                                        KEEPALIVE_OPEN_NORMAL - 1));
    testrun(send_keepalive(0, session));
    testrun(KEEPALIVE_OPEN_NORMAL == session->keepalive.open);
    testrun(1 == one.base.count.reset);
    testrun(OV_TIMER_INVALID != session->timer.keepalive);

    testrun(ov_event_loop_timer_unset(loop, session->timer.keepalive, NULL));
    testrun(send_keepalive(0, session));
    testrun(2 == one.base.count.reset);
    testrun(KEEPALIVE_OPEN_NORMAL == session->keepalive.open);
    testrun(OV_TIMER_INVALID == session->timer.keepalive);

    run(loop, 3);
    testrun(4 == two.base.count.stun);

    // (5) send to the media address of the remote

    uint8_t rtp[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t length = test_rtp(rtp, 1, 100);

    testrun(-1 ==
            ov_interconnect_session_send(session, rtp, (size_t)INT_MAX + 1));

    one.base.socket = -1;
    testrun(-1 == ov_interconnect_session_send(session, rtp, length));
    one.base.socket = socket;
    testrun(!session->media_dest.valid);
    testrun(0 == two.base.count.rtp);

    testrun((int)length == ov_interconnect_session_send(session, rtp, length));
    testrun(session->media_dest.valid);
    testrun(remote.port == session->media_dest.port);
    testrun(0 == strcmp(remote.host, session->media_dest.host));
    testrun(sizeof(struct sockaddr_in) == session->media_dest.len);
    testrun(run_until_changed(loop, &two.base.count.rtp, 0));
    testrun(length == two.base.rtp_length);
    testrun(0 == memcmp(rtp, two.base.rtp, length));

    // the destination is kept ...
    testrun((int)length == ov_interconnect_session_send(session, rtp, length));
    testrun(run_until_changed(loop, &two.base.count.rtp, 1));

    // ... as long as it is the address of the remote
    strcpy(session->config.remote.media.host, "not-an-ip.example");
    testrun(-1 == ov_interconnect_session_send(session, rtp, length));
    testrun(!session->media_dest.valid);

    /* A failure which is not one of the socket is never "try again": the
     * DTLS writer reads errno to tell, and nothing in here had set it -
     * whatever was left in there decided. */
    errno = EAGAIN;
    testrun(-1 == ov_interconnect_session_send(session, rtp, length));
    testrun(EINVAL == errno);
    session->config.remote.media = remote;

    errno = EINTR;
    testrun(-1 == ov_interconnect_session_send(NULL, rtp, length));
    testrun(EINVAL == errno);
    errno = EWOULDBLOCK;
    testrun(-1 == ov_interconnect_session_send(session, NULL, length));
    testrun(EINVAL == errno);
    errno = EAGAIN;
    testrun(-1 == ov_interconnect_session_send(session, rtp, 0));
    testrun(EINVAL == errno);
    errno = EAGAIN;
    testrun(-1 ==
            ov_interconnect_session_send(session, rtp, (size_t)INT_MAX + 1));
    testrun(EINVAL == errno);

    one.base.socket = -1;
    errno = EAGAIN;
    testrun(-1 == ov_interconnect_session_send(session, rtp, length));
    testrun(EINVAL == errno);
    one.base.socket = socket;

    session->config.remote.media.port = one.local.port;
    testrun((int)length == ov_interconnect_session_send(session, rtp, length));
    testrun(session->media_dest.valid);
    testrun(one.local.port == session->media_dest.port);
    testrun(run_until_changed(loop, &one.base.count.rtp, 0));
    testrun(2 == two.base.count.rtp);
    session->config.remote.media = remote;

    strcpy(session->config.remote.media.host, "::1");
    // (an IPv4 socket does not send to it, the result is of no interest)
    ov_interconnect_session_send(session, rtp, length);
    testrun(session->media_dest.valid);
    testrun(0 == strcmp("::1", session->media_dest.host));
    testrun(sizeof(struct sockaddr_in6) == session->media_dest.len);
    session->config.remote.media = remote;

    testrun((int)length == ov_interconnect_session_send(session, rtp, length));
    testrun(sizeof(struct sockaddr_in) == session->media_dest.len);
    testrun(run_until_changed(loop, &two.base.count.rtp, 2));

    // (6) a session has OV_INTERCONNECT_SESSION_LOOPS_MAX loops at most

    for (size_t i = 0; i < OV_INTERCONNECT_SESSION_LOOPS_MAX; i++) {

        char name[32] = {0};
        snprintf(name, sizeof(name), "remote%zu", i);
        testrun(ov_interconnect_session_add(session, name, 1000 + i));
    }

    testrun(OV_INTERCONNECT_SESSION_LOOPS_MAX == ov_dict_count(session->loops));
    testrun(OV_INTERCONNECT_SESSION_LOOPS_MAX == ov_dict_count(session->ssrcs));
    testrun(!ov_interconnect_session_add(session, "loop0", 200));
    testrun(!ov_dict_is_set(session->loops, "loop0"));

    // one which is known gets another SSRC
    testrun(ov_interconnect_session_add(session, "remote0", 5000));
    testrun(5000 == (uintptr_t)ov_dict_get(session->loops, "remote0"));
    testrun(!ov_dict_is_set(session->ssrcs, (void *)(uintptr_t)1000));
    testrun(OV_INTERCONNECT_SESSION_LOOPS_MAX == ov_dict_count(session->loops));
    testrun(OV_INTERCONNECT_SESSION_LOOPS_MAX == ov_dict_count(session->ssrcs));

    test_peer_clear(&one);
    test_peer_clear(&two);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool dummy_timer(uint32_t id, void *data) {

    UNUSED(id);
    UNUSED(data);
    return true;
}

/*----------------------------------------------------------------------------*/

/* A session needs the timer of its keepalive. */
int test_session_without_timer(void) {

    ov_event_loop *loop = test_loop_create();
    testrun(loop);

    struct test_peer one = {0};
    struct test_peer two = {0};

    testrun(test_peer_init(&one, loop, OV_TEST_CERT_ONE, OV_TEST_CERT_ONE_KEY,
                           OV_TEST_CERT_TWO, 100));
    testrun(test_peer_init(&two, loop, OV_TEST_CERT_TWO, OV_TEST_CERT_TWO_KEY,
                           OV_TEST_CERT_ONE, 200));

    ov_interconnect_session *session = test_peer_session(&one, &two);
    testrun(session);
    testrun(OV_TIMER_INVALID != session->timer.keepalive);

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

    // no session is created
    ov_interconnect_session_config config = session->config;
    testrun(!ov_interconnect_session_create(config));

    /* the keepalive is sent, but there is none after it: the session is
     * reset by its base */
    testrun(0 == one.base.count.reset);
    testrun(send_keepalive(0, session));
    testrun(1 == session->keepalive.open);
    testrun(OV_TIMER_INVALID == session->timer.keepalive);
    testrun(1 == one.base.count.reset);
    testrun(run_until_changed(loop, &two.base.count.stun, 0));

    for (size_t i = 0; i < timers_set; i++)
        testrun(ov_event_loop_timer_unset(loop, timers[i], NULL));

    // with a timer it is
    ov_interconnect_session *second = ov_interconnect_session_create(config);
    testrun(second);
    testrun(OV_TIMER_INVALID != second->timer.keepalive);
    testrun(NULL == ov_interconnect_session_free(second));

    test_peer_clear(&one);
    test_peer_clear(&two);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Media of two sessions with a finished handshake, without encryption:
 * the RTP on the wire is the RTP of the loops. */
int test_session_media(void) {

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

    active.base.encrypted = false;
    passive.base.encrypted = false;

    ov_interconnect_session *a = test_peer_session(&active, &passive);
    ov_interconnect_session *p = test_peer_session(&passive, &active);
    testrun(a && p);

    testrun(ov_interconnect_session_add(p, "loop0", 100));
    testrun(ov_interconnect_session_add(a, "loop0", 200));

    testrun(ov_interconnect_session_set_remote_fingerprint(
        p, ov_dtls_get_fingerprint(active.dtls)));
    testrun(ov_interconnect_session_handshake_active(
        a, ov_dtls_get_fingerprint(passive.dtls)));

    testrun(run_handshake(loop, &active, &passive));

    const ov_interconnect_loop *loop0 =
        (const ov_interconnect_loop *)&active.base.loops[0];

    uint8_t rtp[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t length = test_rtp(rtp, 1, 0xaffe);

    // (1) forward: plain RTP with the SSRC of the loop, payload type 100

    testrun(ov_interconnect_session_forward_loop_io(a, loop0, rtp, length));
    testrun(run_until_changed(loop, &passive.base.count.rtp, 0));
    testrun(1 == passive.base.count.rtp);
    testrun(length == passive.base.rtp_length);
    testrun(100 == (passive.base.rtp[1] & 0x7f));

    uint32_t u32 = htonl(100);
    testrun(0 == memcmp(passive.base.rtp + 8, &u32, 4));
    testrun(0 == memcmp(passive.base.rtp + RTP_HEADER_MIN,
                        rtp + RTP_HEADER_MIN, length - RTP_HEADER_MIN));

    // ... received: sent to the loop with the SSRC of that loop
    testrun(1 == passive.base.loops[0].sent);
    testrun(length == passive.base.loops[0].length);
    u32 = htonl(200);
    testrun(0 == memcmp(passive.base.loops[0].frame + 8, &u32, 4));
    testrun(0 == memcmp(passive.base.loops[0].frame + RTP_HEADER_MIN,
                        rtp + RTP_HEADER_MIN, length - RTP_HEADER_MIN));

    // (2) nothing is forwarded for a loop without name

    ov_interconnect_session_i_base.loop_name = loop_without_name;
    testrun(ov_interconnect_session_forward_loop_io(a, loop0, rtp, length));
    ov_interconnect_session_i_base.loop_name = test_loop_name;

    // ... by a session which is not ready
    a->srtp.ready = false;
    testrun(ov_interconnect_session_forward_loop_io(a, loop0, rtp, length));
    a->srtp.ready = true;

    srtp_t out = a->srtp.out.session;
    a->srtp.out.session = NULL;
    testrun(ov_interconnect_session_forward_loop_io(a, loop0, rtp, length));
    a->srtp.out.session = out;

    a->dtls.handshaked = false;
    testrun(ov_interconnect_session_forward_loop_io(a, loop0, rtp, length));
    a->dtls.handshaked = true;

    // ... with encryption, but without the stream of the SSRC of the loop
    active.base.encrypted = true;
    active.base.loops[0].ssrc = 999;
    testrun(ov_interconnect_session_forward_loop_io(a, loop0, rtp, length));
    active.base.loops[0].ssrc = 100;
    active.base.encrypted = false;

    run(loop, 5);
    testrun(1 == passive.base.count.rtp);

    // (3) RTP received

    uint8_t frame[OV_UDP_PAYLOAD_OCTETS] = {0};
    length = test_rtp(frame, 2, 100);

    testrun(!ov_interconnect_session_media_io_external(
        p, frame, (size_t)INT_MAX + 1, &active.local));

    // not by a session which is not ready
    p->srtp.ready = false;
    testrun(ov_interconnect_session_media_io_external(p, frame, length,
                                                      &active.local));
    p->srtp.ready = true;

    srtp_t in = p->srtp.in.session;
    p->srtp.in.session = NULL;
    testrun(ov_interconnect_session_media_io_external(p, frame, length,
                                                      &active.local));
    p->srtp.in.session = in;
    testrun(1 == passive.base.loops[0].sent);

    // RTP of the loop
    testrun(ov_interconnect_session_media_io_external(p, frame, length,
                                                      &active.local));
    testrun(2 == passive.base.loops[0].sent);
    testrun(length == passive.base.loops[0].length);
    u32 = htonl(200);
    testrun(0 == memcmp(frame + 8, &u32, 4));
    testrun(0 == memcmp(passive.base.loops[0].frame, frame, length));

    // RTP version 2 is required
    length = test_rtp(frame, 3, 100);
    frame[0] = 0x40;
    testrun(ov_interconnect_session_media_io_external(p, frame, length,
                                                      &active.local));
    frame[0] = 0xc0;
    testrun(ov_interconnect_session_media_io_external(p, frame, length,
                                                      &active.local));

    // RTCP (RFC 5761) is none
    frame[0] = 0x80;
    frame[1] = 192;
    testrun(ov_interconnect_session_media_io_external(p, frame, length,
                                                      &active.local));
    frame[1] = 223;
    testrun(ov_interconnect_session_media_io_external(p, frame, length,
                                                      &active.local));
    testrun(2 == passive.base.loops[0].sent);

    // ... the payload types next to it are RTP
    frame[1] = 191;
    testrun(ov_interconnect_session_media_io_external(p, frame, length,
                                                      &active.local));
    testrun(3 == passive.base.loops[0].sent);

    length = test_rtp(frame, 4, 100);
    frame[1] = 224;
    testrun(ov_interconnect_session_media_io_external(p, frame, length,
                                                      &active.local));
    testrun(4 == passive.base.loops[0].sent);

    // less than a header
    length = test_rtp(frame, 5, 100);
    testrun(ov_interconnect_session_media_io_external(
        p, frame, RTP_HEADER_MIN - 1, &active.local));
    testrun(4 == passive.base.loops[0].sent);

    // a header only
    testrun(ov_interconnect_session_media_io_external(p, frame, RTP_HEADER_MIN,
                                                      &active.local));
    testrun(5 == passive.base.loops[0].sent);
    testrun(RTP_HEADER_MIN == passive.base.loops[0].length);

    // a SSRC which is the SSRC of no loop
    length = test_rtp(frame, 6, 101);
    testrun(ov_interconnect_session_media_io_external(p, frame, length,
                                                      &active.local));
    testrun(5 == passive.base.loops[0].sent);
    testrun(0 == passive.base.loops[1].sent);

    // a SSRC of a loop of the remote, which is no loop of this instance
    testrun(ov_interconnect_session_add(p, "unknown", 101));
    length = test_rtp(frame, 7, 101);
    testrun(ov_interconnect_session_media_io_external(p, frame, length,
                                                      &active.local));
    testrun(5 == passive.base.loops[0].sent);
    testrun(0 == passive.base.loops[1].sent);

    // the SSRC was not changed
    u32 = htonl(101);
    testrun(0 == memcmp(frame + 8, &u32, 4));

    // a loop which fails to send is no error of the session
    length = test_rtp(frame, 8, 100);
    ov_interconnect_session_i_base.loop_send = loop_send_fails;
    testrun(ov_interconnect_session_media_io_external(p, frame, length,
                                                      &active.local));
    ov_interconnect_session_i_base.loop_send = test_loop_send;
    testrun(6 == passive.base.loops[0].sent);

    // more than OV_UDP_PAYLOAD_OCTETS is not forwarded to a loop
    {
        uint8_t big[OV_UDP_PAYLOAD_OCTETS + 1] = {0};
        test_rtp(big, 10, 100);
        // counts any size handed to it
        ov_interconnect_session_i_base.loop_send = loop_send_fails;
        testrun(ov_interconnect_session_media_io_external(
            p, big, sizeof(big), &active.local));
        ov_interconnect_session_i_base.loop_send = test_loop_send;
        testrun(6 == passive.base.loops[0].sent);

        // exactly OV_UDP_PAYLOAD_OCTETS is
        test_rtp(big, 11, 100);
        testrun(ov_interconnect_session_media_io_external(
            p, big, OV_UDP_PAYLOAD_OCTETS, &active.local));
        testrun(7 == passive.base.loops[0].sent);
        testrun(OV_UDP_PAYLOAD_OCTETS == passive.base.loops[0].length);
    }

    // (4) with encryption plain RTP is not accepted

    passive.base.encrypted = true;
    length = test_rtp(frame, 9, 100);
    testrun(ov_interconnect_session_media_io_external(p, frame, length,
                                                      &active.local));
    testrun(7 == passive.base.loops[0].sent);
    passive.base.encrypted = false;

    test_peer_clear(&active);
    test_peer_clear(&passive);

    testrun(NULL == ov_event_loop_free(loop));

    ov_interconnect_dtls_filter_deinit();
    testrun(srtp_err_status_ok == srtp_shutdown());

    return testrun_log_success();
}


/*----------------------------------------------------------------------------*/

/* Protect a frame of the stream the session sends for its first loop. */
static int protect_frame(struct test_peer *from, uint16_t sequence,
                         uint8_t *out) {

    int length = (int)test_rtp(out, sequence, from->base.loops[0].ssrc);

    if (srtp_err_status_ok !=
        srtp_protect(from->base.session->srtp.out.session, out, &length))
        return -1;

    return length;
}

/*----------------------------------------------------------------------------*/

/* true if the frame was sent to the loop of the receiver */
static bool receive_frame(struct test_peer *to, const struct test_peer *from,
                          const uint8_t *frame, int length) {

    uint8_t copy[OV_UDP_PAYLOAD_OCTETS] = {0};
    memcpy(copy, frame, (size_t)length);

    const size_t sent = to->base.loops[0].sent;

    ov_interconnect_session_media_io_external(to->base.session, copy,
                                              (size_t)length, &from->local);

    return (sent + 1 == to->base.loops[0].sent);
}

/*----------------------------------------------------------------------------*/

/* The session is reset if the remote is ahead by a SRTP rollover this side
 * did not see, and by nothing somebody without the keys is able to send. */
int test_session_lost_rollover(void) {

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

    testrun(ov_interconnect_session_add(p, "loop0", 100));
    testrun(ov_interconnect_session_add(a, "loop0", 200));

    testrun(ov_interconnect_session_set_remote_fingerprint(
        p, ov_dtls_get_fingerprint(active.dtls)));
    testrun(ov_interconnect_session_handshake_active(
        a, ov_dtls_get_fingerprint(passive.dtls)));
    testrun(run_handshake(loop, &active, &passive));

    uint8_t frame[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t recorded[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t junk[OV_UDP_PAYLOAD_OCTETS] = {0};

    uint16_t sequence = 40000;

    int recorded_length = protect_frame(&active, sequence++, recorded);
    testrun(0 < recorded_length);
    testrun(receive_frame(&passive, &active, recorded, recorded_length));

    // (1) less than half a round lost: nothing happens

    int length = 0;

    for (size_t i = 0; i < 30000; i++)
        length = protect_frame(&active, sequence++, frame);

    testrun(0 < length);
    testrun(receive_frame(&passive, &active, frame, length));

    /* (2) junk and recorded frames: no reset, whatever time they are sent
     * for, while the remote is silent */

    // the sequence number started again: the stream is in its second round
    uint32_t rollover = 0;
    testrun(srtp_err_status_ok ==
            srtp_get_stream_roc(p->srtp.in.session, 100, &rollover));
    testrun(1 == rollover);

    /* Replay of a legitimate frame from the CURRENT epoch (ROC == 1) must be
     * dropped as a replay, never trigger rollover recovery / session reset. */
    p->srtp.rollover_check_usec = 0;
    testrun(!receive_frame(&passive, &active, frame, length));
    testrun(0 == passive.base.count.reset);

    for (size_t i = 0; i < 3000; i++) {

        size_t size = test_rtp(junk, (uint16_t)(i * 37), 100);
        testrun(!receive_frame(&passive, &active, junk, (int)size));
        testrun(!receive_frame(&passive, &active, recorded, recorded_length));

        // checked, each of them
        p->srtp.rollover_check_usec = 0;
        memcpy(junk, recorded, (size_t)recorded_length);
        junk[2] = (uint8_t)i;
        testrun(!receive_frame(&passive, &active, junk, recorded_length));
        p->srtp.rollover_check_usec = 0;
        testrun(!receive_frame(&passive, &active, recorded, recorded_length));

        if (0 == i % 100)
            run(loop, 1);
    }

    testrun(0 == passive.base.count.reset);

    /* ... and the stream is what it was: each check which found nothing
     * left the rollover counter of the stream as it is, it was neither
     * set to one of the counters tried nor to 0 */
    rollover = 0;
    testrun(srtp_err_status_ok ==
            srtp_get_stream_roc(p->srtp.in.session, 100, &rollover));
    testrun(1 == rollover);

    length = protect_frame(&active, sequence++, frame);
    testrun(receive_frame(&passive, &active, frame, length));

    rollover = 0;
    testrun(srtp_err_status_ok ==
            srtp_get_stream_roc(p->srtp.in.session, 100, &rollover));
    testrun(1 == rollover);

    // one frame is checked per interval
    p->srtp.rollover_check_usec = 0;
    testrun(!receive_frame(&passive, &active, junk, recorded_length));
    const uint64_t checked = p->srtp.rollover_check_usec;
    testrun(0 != checked);
    testrun(!receive_frame(&passive, &active, junk, recorded_length));
    testrun((checked == p->srtp.rollover_check_usec) ||
            (checked + SRTP_ROLLOVER_CHECK_USEC <=
             p->srtp.rollover_check_usec));

    /* (3) more than half a round lost, with a rollover: the next frames of
     * the remote reset the session */

    for (size_t i = 0; i < 2 * 65536 + 34000; i++)
        length = protect_frame(&active, sequence++, frame);

    testrun(0 < length);

    for (size_t i = 0; (i < 100) && (0 == passive.base.count.reset); i++) {

        // somebody sends junk meanwhile
        if (0 != i % 7)
            receive_frame(&passive, &active, junk, recorded_length);

        length = protect_frame(&active, sequence++, frame);
        testrun(0 < length);
        receive_frame(&passive, &active, frame, length);
        run(loop, 3);
    }

    testrun(1 == passive.base.count.reset);
    testrun(0 == active.base.count.reset);

    test_peer_clear(&active);
    test_peer_clear(&passive);

    testrun(NULL == ov_event_loop_free(loop));

    ov_interconnect_dtls_filter_deinit();
    testrun(srtp_err_status_ok == srtp_shutdown());

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A loop announced with another SSRC and then with its former one again
 * (A, B, A) would get a new stream of A with a new replay window: frames of
 * A recorded before would be taken again. */
int test_session_ssrc_reannounced_replay(void) {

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

    testrun(ov_interconnect_session_add(p, "loop0", 100));
    testrun(ov_interconnect_session_add(a, "loop0", 200));

    testrun(ov_interconnect_session_set_remote_fingerprint(
        p, ov_dtls_get_fingerprint(active.dtls)));
    testrun(ov_interconnect_session_handshake_active(
        a, ov_dtls_get_fingerprint(passive.dtls)));
    testrun(run_handshake(loop, &active, &passive));

    uint8_t recorded[OV_UDP_PAYLOAD_OCTETS] = {0};

    int length = protect_frame(&active, 1, recorded);
    testrun(0 < length);
    testrun(receive_frame(&passive, &active, recorded, length));

    // replayed: refused by the replay window of the stream
    testrun(!receive_frame(&passive, &active, recorded, length));

    // A, B, and A again: refused, the recorded frame as well
    testrun(ov_interconnect_session_add(p, "loop0", 300));
    testrun(!ov_interconnect_session_add(p, "loop0", 100));
    testrun(
        !ov_interconnect_session_i_srtp_has_stream(p->srtp.in.session, 100));
    testrun(!receive_frame(&passive, &active, recorded, length));

    // nor is A taken by another loop
    testrun(!ov_interconnect_session_add(p, "loop1", 100));
    testrun(!receive_frame(&passive, &active, recorded, length));

    testrun(0 == passive.base.count.reset);

    test_peer_clear(&active);
    test_peer_clear(&passive);

    testrun(NULL == ov_event_loop_free(loop));

    ov_interconnect_dtls_filter_deinit();
    testrun(srtp_err_status_ok == srtp_shutdown());

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Protect some RTP with the policies of a profile and unprotect it with a
 * second session. Returns the bytes the profile added to the RTP, -1 on
 * error. */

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

    testrun_test(test_ov_interconnect_session_create);
    testrun_test(test_ov_interconnect_session_add);
    testrun_test(test_session_retired_ssrcs_max);
    testrun_test(test_ov_interconnect_session_no_media_before_handshake);
    testrun_test(test_ov_interconnect_session_keepalive);
    testrun_test(test_session_probe);
    testrun_test(test_session_claim_log);
    testrun_test(test_session_keepalive_and_send);
    testrun_test(test_session_without_timer);
    testrun_test(test_session_media);
    testrun_test(test_session_lost_rollover);
    testrun_test(test_session_ssrc_reannounced_replay);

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
