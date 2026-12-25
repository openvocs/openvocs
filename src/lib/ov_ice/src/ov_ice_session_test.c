/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_ice_session_test.c
        @author         Markus

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#include "ov_ice_session.c"
#include <ov_test/testrun.h>

#include <stdlib.h>
#include <string.h>

#include "../include/ov_ice.h"
#include <ov_sdp/ov_sdp.h>

static const char *OFFER = "v=0\r\n"
                           "o=- 1 1 IN IP4 0.0.0.0\r\n"
                           "s=-\r\n"
                           "t=0 0\r\n"
                           "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
                           "a=rtpmap:100 opus/48000/2\r\n"
                           "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
                           "a=rtpmap:100 opus/48000/2\r\n";

/*----------------------------------------------------------------------------*/

struct fixture {

    ov_event_loop *loop;
    ov_ice *ice;
    ov_ice_session *session;
};

/*----------------------------------------------------------------------------*/

static bool fixture_init(struct fixture *f) {

    /* An ICE core with one interface, and a session of two streams */

    memset(f, 0, sizeof(*f));

    f->loop = ov_event_loop_default(ov_event_loop_config_default());

    ov_ice_config config = {.loop = f->loop};
    strcpy(config.dtls.cert, OV_TEST_CERT);
    strcpy(config.dtls.key, OV_TEST_CERT_KEY);

    f->ice = ov_ice_create(&config);

    if (!f->ice || !ov_ice_add_interface(f->ice, "127.0.0.1"))
        return false;

    ov_sdp_session *sdp = ov_sdp_parse(OFFER, strlen(OFFER));
    // of the test, not of the core
    f->session = ov_ice_session_create_offer(f->ice, sdp);
    ov_sdp_session_free(sdp);

    return (f->session && f->session->streams &&
            (2 == ov_node_count(f->session->streams)));
}

/*----------------------------------------------------------------------------*/

static bool fixture_clear(struct fixture *f) {

    f->session = ov_ice_session_free(f->session);
    f->ice = ov_ice_free(f->ice);
    f->loop = ov_event_loop_free(f->loop);
    return (NULL == f->ice) && (NULL == f->loop);
}

/*----------------------------------------------------------------------------*/

__attribute__((unused)) static ov_ice_candidate *
remote_candidate(ov_ice_stream *stream, uint16_t port, uint32_t priority) {

    ov_ice_candidate *c = ov_ice_candidate_create(stream);

    if (!c)
        return NULL;

    c->type = OV_ICE_HOST;
    c->transport = UDP;
    c->component_id = 1;
    c->priority = priority;
    c->port = port;
    strcpy(c->addr, "127.0.0.1");
    snprintf((char *)c->foundation, sizeof(c->foundation), "%u", port);

    ov_node_push((void **)&stream->candidates.remote, c);
    return c;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_ice_session_create_offer(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;

    testrun(ov_ice_session_cast(session));
    testrun(NULL == ov_ice_session_cast(session->streams));
    testrun(NULL == ov_ice_session_cast(NULL));

    // who offers controls
    testrun(session->controlling);
    testrun(session->tiebreaker >= UINT32_MAX);
    testrun(OV_ICE_RUNNING == session->state);
    testrun(session->ice == f.ice);
    testrun(0 != session->uuid[0]);
    testrun(session->srtp.session);
    testrun(OV_TIMER_INVALID != session->timer.session_timeout);

    testrun(NULL == ov_ice_session_create_offer(NULL, NULL));
    testrun(NULL == ov_ice_session_create_offer(f.ice, NULL));
    testrun(NULL == ov_ice_session_create_answer(f.ice, NULL));

    /* The answer of a peer without credentials is none */

    ov_sdp_session *sdp = ov_sdp_parse(OFFER, strlen(OFFER));
    testrun(sdp);
    testrun(NULL == ov_ice_session_create_answer(f.ice, sdp));
    testrun(!ov_ice_session_process_answer_in(session, sdp));
    testrun(!ov_ice_session_process_answer_in(NULL, sdp));
    testrun(!ov_ice_session_process_answer_in(session, NULL));
    sdp = ov_sdp_session_free(sdp);

    /* Streams by their index */

    testrun(0 != ov_ice_session_get_stream_ssrc(session, 0));
    testrun(0 != ov_ice_session_get_stream_ssrc(session, 1));
    testrun(ov_ice_session_get_stream_ssrc(session, 0) !=
            ov_ice_session_get_stream_ssrc(session, 1));
    testrun(0 == ov_ice_session_get_stream_ssrc(session, 2));
    testrun(0 == ov_ice_session_get_stream_ssrc(session, -1));
    testrun(0 == ov_ice_session_get_stream_ssrc(NULL, 0));

    uint8_t rtp[40] = {0x80, 100};
    testrun(-1 == ov_ice_session_stream_send(session, 0, rtp, sizeof(rtp)));
    testrun(-1 == ov_ice_session_stream_send(session, 7, rtp, sizeof(rtp)));
    testrun(-1 == ov_ice_session_stream_send(NULL, 0, rtp, sizeof(rtp)));

    ov_ice_candidate c = {.type = OV_ICE_HOST,
                          .transport = UDP,
                          .component_id = 1,
                          .priority = 1000,
                          .port = 5000};
    strcpy(c.addr, "127.0.0.1");
    strcpy((char *)c.foundation, "1");

    testrun(!ov_ice_session_candidate(NULL, 0, &c));
    testrun(!ov_ice_session_candidate(session, 0, NULL));
    testrun(!ov_ice_session_candidate(session, 2, &c));
    testrun(!ov_ice_session_candidate(session, -1, &c));
    testrun(ov_ice_session_candidate(session, 1, &c));

    ov_ice_stream *second = ov_node_next(session->streams);

    /* One of another generation of the peer is ignored (RFC 8838 11), one
     * without ufrag is not */

    strcpy(second->remote.user, "abcd");
    ov_ice_candidate *old = ov_ice_candidate_from_string(
        "1 1 udp 1000 127.0.0.1 5001 typ host ufrag wxyz", 47);
    testrun(old);
    testrun(ov_ice_session_candidate(session, 1, old));
    testrun(1 == ov_node_count(second->candidates.remote));
    testrun(NULL == ov_ice_candidate_free(old));
    second->remote.user[0] = 0;
    testrun(NULL == session->streams->candidates.remote);
    testrun(1 == ov_node_count(second->candidates.remote));

    testrun(ov_ice_session_end_of_candidates(session, 1));
    testrun(!ov_ice_session_end_of_candidates(session, 2));
    testrun(!ov_ice_session_end_of_candidates(NULL, 0));

    // something else is not freed
    testrun(second == ov_ice_session_free(second));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_foundation(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *first = session->streams;
    ov_ice_stream *second = ov_node_next(first);

    testrun(!ov_ice_session_set_foundation(NULL, first->candidates.local));
    testrun(!ov_ice_session_set_foundation(session, NULL));
    testrun(!ov_ice_session_unfreeze_foundation(NULL, (uint8_t *)"x"));
    testrun(!ov_ice_session_unfreeze_foundation(session, NULL));
    testrun(!ov_ice_session_set_state_on_foundation(NULL, NULL));

    /* The same type at the same address with the same protocol: the same
     * foundation, also over streams. Another type: another one. */

    ov_ice_candidate *a = first->candidates.local;
    ov_ice_candidate *b = second->candidates.local;

    testrun(0 != a->foundation[0]);
    testrun(0 == memcmp(a->foundation, b->foundation, 32));

    ov_ice_candidate *srflx = ov_ice_candidate_create(first);
    testrun(srflx);
    srflx->type = OV_ICE_SERVER_REFLEXIVE;
    srflx->transport = UDP;
    srflx->component_id = 1;
    srflx->base = first->bases;
    srflx->gathering = OV_ICE_GATHERING_SUCCESS;
    strcpy(srflx->addr, "127.0.0.1");
    srflx->port = 7777;
    testrun(ov_list_push(first->bases->candidates, srflx));
    testrun(ov_node_push((void **)&first->candidates.local, srflx));

    testrun(ov_ice_session_set_foundation(session, srflx));
    testrun(0 != srflx->foundation[0]);
    testrun(0 != memcmp(a->foundation, srflx->foundation, 32));

    /* Frozen (RFC 8445 6.1.2.6): of the pairs of a foundation one is
     * checked, the others wait for its success */

    ov_ice_candidate c = {.type = OV_ICE_HOST,
                          .transport = UDP,
                          .component_id = 1,
                          .priority = 1000,
                          .port = 5000};
    strcpy(c.addr, "127.0.0.1");
    strcpy((char *)c.foundation, "1");

    testrun(ov_ice_session_candidate(session, 0, &c));
    testrun(ov_ice_session_candidate(session, 1, &c));

    ov_ice_pair *pa = NULL;
    ov_ice_pair *pb = second->pairs;

    for (ov_ice_pair *p = first->pairs; p; p = ov_node_next(p))
        if (p->local == a)
            pa = p;

    testrun(pa && pb);
    testrun(pb->local == b);

    testrun(OV_ICE_PAIR_WAITING == pa->state);
    testrun(OV_ICE_PAIR_FROZEN == pb->state);

    // some other foundation
    uint8_t other[32] = "other";
    testrun(ov_ice_session_unfreeze_foundation(session, other));
    testrun(OV_ICE_PAIR_FROZEN == pb->state);

    pa->state = OV_ICE_PAIR_SUCCESS;
    testrun(ov_ice_session_unfreeze_foundation(session, a->foundation));
    testrun(OV_ICE_PAIR_WAITING == pb->state);
    testrun(OV_ICE_PAIR_SUCCESS == pa->state);

    /* A pair of a foundation which succeeded already does not wait */

    pb->state = OV_ICE_PAIR_FROZEN;
    testrun(ov_ice_session_set_state_on_foundation(session, pb));
    testrun(OV_ICE_PAIR_WAITING == pb->state);

    pa->state = OV_ICE_PAIR_PROGRESS;
    pb->state = OV_ICE_PAIR_FROZEN;
    testrun(ov_ice_session_set_state_on_foundation(session, pb));
    testrun(OV_ICE_PAIR_FROZEN == pb->state);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_change_role(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *stream = session->streams;

    ov_ice_candidate c = {.type = OV_ICE_HOST,
                          .transport = UDP,
                          .component_id = 1,
                          .priority = 1000,
                          .port = 5000};
    strcpy(c.addr, "127.0.0.1");
    strcpy((char *)c.foundation, "1");

    testrun(ov_ice_session_candidate(session, 0, &c));
    c.port = 5001;
    testrun(ov_ice_session_candidate(session, 0, &c));

    ov_ice_pair *selected = stream->pairs;
    ov_ice_pair *other = ov_node_next(selected);
    testrun(selected && other);

    selected->state = OV_ICE_PAIR_SUCCESS;
    selected->nominated = true;
    other->state = OV_ICE_PAIR_FAILED;
    other->nominated = true;
    stream->selected = selected;

    testrun(ov_list_push(stream->valid, selected));
    testrun(ov_list_push(stream->trigger, other));

    strcpy(stream->remote.user, "remote");
    strcpy(stream->remote.pass, "password of the remote one");

    uint64_t priority = other->priority;
    const ov_ice_candidate *other_remote = other->remote;
    uint64_t tiebreaker = session->tiebreaker;

    testrun(!ov_ice_session_change_role(NULL, 1));
    testrun(!ov_ice_session_restart(NULL));

    /* A role conflict the peer won (RFC 8445 7.3.1.1): controlled, with
     * a tiebreaker below the one of the peer, and the priorities of the
     * pairs for the new role. The pairs stay with their checks (and DTLS
     * associations), nominations of the former role are void. */

    testrun(session->controlling);
    testrun(ov_ice_session_change_role(session, 1000));

    testrun(!session->controlling);
    testrun(session->tiebreaker != tiebreaker);
    testrun(session->tiebreaker <= 1000);

    testrun(2 == ov_node_count(stream->pairs));
    testrun(selected == stream->selected);
    testrun(OV_ICE_PAIR_SUCCESS == selected->state);
    testrun(selected->nominated);
    testrun(1 == ov_list_count(stream->valid));

    testrun(other_remote == other->remote);
    testrun(!other->nominated);
    uint64_t changed = other->priority;
    testrun(priority != changed);

    /* And back */

    testrun(ov_ice_session_change_role(session, 5000));
    testrun(session->controlling);
    testrun(session->tiebreaker >= 5000);

    testrun(priority == other->priority);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_drop_later(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    testrun(!ov_ice_session_drop_later(NULL));

    /* A session which is to be dropped is not updated any more, and
     * asked for twice it is dropped once. (This one is not known to the
     * core: nothing is dropped, the timer runs into nothing.) */

    uint32_t timeout = f.session->timer.session_timeout;

    testrun(!f.session->drop_pending);
    testrun(ov_ice_session_drop_later(f.session));
    testrun(f.session->drop_pending);

    uint32_t timer = f.session->timer.drop;
    testrun(OV_TIMER_INVALID != timer);

    // a timer of its own, the timeout of the session is kept
    testrun(timeout == f.session->timer.session_timeout);

    testrun(ov_ice_session_drop_later(f.session));
    testrun(timer == f.session->timer.drop);

    /* The session completes, which unsets its timeout: the drop stays (it
     * was cancelled with the timeout, the session never dropped) */

    ov_event_loop *loop = ov_ice_get_event_loop(f.session->ice);
    testrun(loop);
    if (OV_TIMER_INVALID != f.session->timer.session_timeout)
        loop->timer.unset(loop, f.session->timer.session_timeout, NULL);
    f.session->timer.session_timeout = OV_TIMER_INVALID;

    testrun(timer == f.session->timer.drop);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      SDP of a peer, made of the attributes of the session and of up to
 *      two media descriptions
 *
 *      ------------------------------------------------------------------------
 */

#define SDP_FINGERPRINT                                                        \
    "sha-256 00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:"                 \
    "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF"

#define SDP_PASS "aaaaaaaaaaaaaaaaaaaaaaaa"

#define SDP_CRED "a=ice-ufrag:abcd\r\na=ice-pwd:" SDP_PASS "\r\n"
#define SDP_FP "a=fingerprint:" SDP_FINGERPRINT "\r\n"
#define SDP_MUX "a=rtcp-mux\r\n"
#define SDP_TRICKLE "a=ice-options:trickle\r\n"
#define SDP_CANDIDATE                                                          \
    "a=candidate:1 1 UDP 2122260223 127.0.0.1 5000 typ host\r\n"
#define SDP_END "a=" OV_ICE_STRING_END_OF_CANDIDATES "\r\n"

#define SDP_MEDIA SDP_CRED SDP_FP "a=setup:passive\r\n" SDP_MUX

static ov_sdp_session *sdp_of(const char *protocol, const char *session,
                              const char *first, const char *second) {

    char buffer[4000] = {0};

    int len = snprintf(buffer, sizeof(buffer),
                       "v=0\r\n"
                       "o=- 1 1 IN IP4 0.0.0.0\r\n"
                       "s=-\r\n"
                       "t=0 0\r\n"
                       "%s"
                       "m=audio 9 %s 100\r\n"
                       "a=rtpmap:100 opus/48000/2\r\n"
                       "%s",
                       session ? session : "", protocol, first);

    if ((len < 0) || ((size_t)len >= sizeof(buffer)))
        return NULL;

    if (second) {

        int more = snprintf(buffer + len, sizeof(buffer) - (size_t)len,
                            "m=audio 9 %s 100\r\n"
                            "a=rtpmap:100 opus/48000/2\r\n"
                            "%s",
                            protocol, second);

        if ((more < 0) || ((size_t)(len + more) >= sizeof(buffer)))
            return NULL;
    }

    return ov_sdp_parse(buffer, strlen(buffer));
}

/*----------------------------------------------------------------------------*/

/* true if an answer is created for an offer of one media description */
static bool answers(ov_ice *ice, const char *session, const char *media) {

    ov_sdp_session *sdp = sdp_of(OV_KEY_PROTOCOL_SAVPF, session, media, NULL);
    if (!sdp)
        return false;

    ov_ice_session *s = ov_ice_session_create_answer(ice, sdp);
    bool result = (NULL != s);

    ov_ice_session_free(s);
    ov_sdp_session_free(sdp);

    return result;
}

/*----------------------------------------------------------------------------*/

/* true if nothing of an ICE session is referenced by the SDP: no name of a
 * session, no ICE credentials, no address of a candidate */
static bool sdp_is_clear(const ov_sdp_session *sdp) {

    if (!sdp->name || (0 != strcmp("-", sdp->name)))
        return false;

    for (ov_sdp_description *d = sdp->description; d; d = ov_node_next(d)) {

        if (ov_sdp_attribute_get(d->attributes, OV_ICE_STRING_USER) ||
            ov_sdp_attribute_get(d->attributes, OV_ICE_STRING_PASS) ||
            ov_sdp_attribute_get(d->attributes, OV_KEY_SSRC))
            return false;

        if (d->connection && d->connection->address &&
            (0 != strcmp("0.0.0.0", d->connection->address)))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_answer_session_attributes(void) {

    /* An offer of three media descriptions with fingerprint and credentials
     * of the session only (Firefox puts a=fingerprint there). The values of
     * the session were read once, before the loop: the persist at the end
     * of the first pass freed the buffer they pointed into, the second and
     * third stream read freed memory (seen with ASan). */

    struct fixture f;
    testrun(fixture_init(&f));

    static const char *offer =
        "v=0\r\n"
        "o=- 1 1 IN IP4 0.0.0.0\r\n"
        "s=-\r\n"
        "t=0 0\r\n" SDP_CRED SDP_FP
        "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
        "a=rtpmap:100 opus/48000/2\r\n" SDP_MUX "a=setup:actpass\r\n"
        "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
        "a=rtpmap:100 opus/48000/2\r\n" SDP_MUX "a=setup:actpass\r\n"
        "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
        "a=rtpmap:100 opus/48000/2\r\n" SDP_MUX "a=setup:active\r\n";

    ov_sdp_session *sdp = ov_sdp_parse(offer, strlen(offer));
    testrun(sdp);

    ov_ice_session *session = ov_ice_session_create_answer(f.ice, sdp);
    testrun(session);
    testrun(3 == ov_node_count(session->streams));

    for (ov_ice_stream *s = session->streams; s; s = ov_node_next(s)) {

        testrun(0 == strcmp("abcd", s->remote.user));
        testrun(0 == strcmp(SDP_PASS, s->remote.pass));
        testrun(0 == strcmp(SDP_FINGERPRINT, s->remote.fingerprint));
    }

    /* The answer carries our values in each media description, nothing of
     * the offerer at session level: its fingerprint and credentials were
     * kept there, and they win over ours at the peer for each media
     * description without its own (RFC 8839 5.4, RFC 8122 5). */

    testrun(!ov_sdp_attribute_get(sdp->attributes, OV_KEY_FINGERPRINT));
    testrun(!ov_sdp_attribute_get(sdp->attributes, OV_ICE_STRING_USER));
    testrun(!ov_sdp_attribute_get(sdp->attributes, OV_ICE_STRING_PASS));

    for (ov_sdp_description *d = sdp->description; d; d = ov_node_next(d)) {

        const char *fp = ov_sdp_attribute_get(d->attributes, OV_KEY_FINGERPRINT);
        testrun(fp);
        testrun(0 == strcmp(fp, ov_ice_get_fingerprint(f.ice)));
        testrun(ov_sdp_attribute_get(d->attributes, OV_ICE_STRING_USER));
        testrun(ov_sdp_attribute_get(d->attributes, OV_ICE_STRING_PASS));
    }

    session = ov_ice_session_free(session);
    sdp = ov_sdp_session_free(sdp);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_answer_connections(void) {

    /* A media description of an offer with two c= lines (one per address,
     * RFC 4566 5.7): the answer wrote its own c= over the first one by a
     * copy of the struct, which cleared the link to the second: that one
     * was lost with each such offer. With a cache, every connection freed
     * comes back to it: the second one has to be among them. */

    ov_sdp_enable_caching(1000);

    struct fixture f;
    testrun(fixture_init(&f));

    static const char *offer =
        "v=0\r\n"
        "o=- 1 1 IN IP4 0.0.0.0\r\n"
        "s=-\r\n"
        "t=0 0\r\n"
        "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
        "c=IN IP4 10.0.0.1\r\n"
        "c=IN IP4 10.0.0.2\r\n"
        "a=rtpmap:100 opus/48000/2\r\n" SDP_MEDIA;

    ov_sdp_session *sdp = ov_sdp_parse(offer, strlen(offer));
    testrun(sdp);
    testrun(sdp->description && sdp->description->connection);
    testrun(2 == ov_node_count(sdp->description->connection));

    void *second = sdp->description->connection->node.next;
    testrun(second);

    ov_ice_session *session = ov_ice_session_create_answer(f.ice, sdp);
    testrun(session);

    testrun(1 == ov_node_count(sdp->description->connection));
    testrun(OV_SDP_CONNECTION_TYPE == sdp->description->connection->node.type);

    bool found = false;
    ov_sdp_connection *taken[1000] = {0};

    for (size_t i = 0; i < 1000; i++) {

        taken[i] = ov_sdp_connection_create();
        testrun(taken[i]);
        if ((void *)taken[i] == second)
            found = true;
    }

    for (size_t i = 0; i < 1000; i++) {
        taken[i] = ov_sdp_connection_free(taken[i]);
    }

    testrun(found);

    session = ov_ice_session_free(session);
    sdp = ov_sdp_session_free(sdp);

    testrun(fixture_clear(&f));
    ov_sdp_disable_caching();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_sdp_not_persisted(void) {

    /* The SDP cannot be persisted (here: of a version which is not written):
     * offer and answer fail. The result of ov_sdp_session_persist was
     * ignored: the session was taken, the SDP referred to memory of it - and
     * of the stack - which was freed on any failure. Nothing of the session
     * is left in the SDP. */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_sdp_session *sdp = ov_sdp_parse(OFFER, strlen(OFFER));
    testrun(sdp);
    sdp->version = 1;

    testrun(NULL == ov_ice_session_create_offer(f.ice, sdp));
    testrun(sdp_is_clear(sdp));
    sdp = ov_sdp_session_free(sdp);

    sdp = sdp_of(OV_KEY_PROTOCOL_SAVPF, NULL,
                 SDP_MEDIA "a=ssrc:1234 cname:peer\r\n" SDP_CANDIDATE SDP_END,
                 NULL);
    testrun(sdp);
    sdp->version = 1;

    testrun(NULL == ov_ice_session_create_answer(f.ice, sdp));
    testrun(sdp_is_clear(sdp));
    sdp = ov_sdp_session_free(sdp);

    // version 0: both are done
    sdp = ov_sdp_parse(OFFER, strlen(OFFER));
    ov_ice_session *session = ov_ice_session_create_offer(f.ice, sdp);
    testrun(session);
    testrun(0 == strcmp(session->uuid, sdp->name));
    testrun(sdp->name != session->uuid);
    session = ov_ice_session_free(session);
    sdp = ov_sdp_session_free(sdp);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_create_answer(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    /* The offer of a peer, all of it within the media description */

    ov_sdp_session *sdp = sdp_of(
        OV_KEY_PROTOCOL_SAVPF, NULL,
        SDP_MEDIA "a=ssrc:1234 cname:peer\r\n" SDP_CANDIDATE SDP_END, NULL);
    testrun(sdp);

    ov_ice_session *session = ov_ice_session_create_answer(f.ice, sdp);
    testrun(session);
    testrun(ov_ice_session_cast(session));

    // who answers is controlled
    testrun(!session->controlling);
    testrun(OV_ICE_RUNNING == session->state);
    testrun(1 == ov_node_count(session->streams));

    ov_ice_stream *stream = session->streams;

    testrun(0 == strcmp("abcd", stream->remote.user));
    testrun(0 == strcmp(SDP_PASS, stream->remote.pass));
    testrun(0 == strcmp(SDP_FINGERPRINT, stream->remote.fingerprint));
    testrun(1234 == stream->remote.ssrc);
    testrun(!stream->remote.ssrc_is_seen);
    testrun(stream->remote.gathered);

    // actpass: we are the active one
    testrun(OV_ICE_DTLS_ACTIVE == stream->type);

    testrun(1 == ov_node_count(stream->candidates.remote));
    testrun(5000 == stream->candidates.remote->port);
    testrun(0 == strcmp("127.0.0.1", stream->candidates.remote->addr));
    testrun(2122260223 == stream->candidates.remote->priority);

    /* The SDP is the answer now: nothing of the peer is left, what is
     * of the stream is set */

    ov_sdp_description *desc = sdp->description;
    testrun(desc);

    testrun(0 == strcmp(sdp->name, session->uuid));
    testrun(0 == strcmp(stream->uuid, ov_sdp_attribute_get(
                                          desc->attributes, OV_ICE_STRING_USER)));
    testrun(0 == strcmp(stream->local.pass,
                        ov_sdp_attribute_get(desc->attributes,
                                             OV_ICE_STRING_PASS)));
    testrun(0 == strcmp(ov_ice_get_fingerprint(f.ice),
                        ov_sdp_attribute_get(desc->attributes,
                                             OV_KEY_FINGERPRINT)));
    testrun(0 == strcmp(OV_ICE_STRING_ACTIVE,
                        ov_sdp_attribute_get(desc->attributes, OV_KEY_SETUP)));
    testrun(ov_sdp_attribute_is_set(desc->attributes, OV_KEY_RTCP_MUX));
    testrun(!ov_sdp_attribute_is_set(desc->attributes, OV_KEY_CANDIDATE));
    testrun(!ov_sdp_attribute_is_set(desc->attributes,
                                     OV_ICE_STRING_END_OF_CANDIDATES));

    char expect[200] = {0};
    snprintf(expect, sizeof(expect), "%" PRIu32 " cname:%s",
             stream->local.ssrc, stream->uuid);
    testrun(0 != stream->local.ssrc);
    testrun(0 == strcmp(expect,
                        ov_sdp_attribute_get(desc->attributes, OV_KEY_SSRC)));

    testrun(desc->connection);

    session = ov_ice_session_free(session);
    sdp = ov_sdp_session_free(sdp);

    /* a=setup of the offer and the role of the stream */

    sdp = sdp_of(OV_KEY_PROTOCOL_SAVPF, NULL,
                 SDP_CRED SDP_FP SDP_MUX "a=setup:active\r\n", NULL);
    testrun(sdp);
    session = ov_ice_session_create_answer(f.ice, sdp);
    testrun(session);
    testrun(OV_ICE_DTLS_PASSIVE == session->streams->type);
    testrun(0 ==
            strcmp(OV_ICE_STRING_PASSIVE,
                   ov_sdp_attribute_get(sdp->description->attributes,
                                        OV_KEY_SETUP)));

    // nothing announced: no SSRC, no candidates, more may come
    testrun(0 == session->streams->remote.ssrc);
    testrun(!session->streams->remote.gathered);
    testrun(NULL == session->streams->candidates.remote);

    session = ov_ice_session_free(session);
    sdp = ov_sdp_session_free(sdp);

    sdp = sdp_of(OV_KEY_PROTOCOL_SAVPF, NULL,
                 SDP_CRED SDP_FP SDP_MUX "a=setup:passive\r\n", NULL);
    testrun(sdp);
    session = ov_ice_session_create_answer(f.ice, sdp);
    testrun(session);
    testrun(OV_ICE_DTLS_ACTIVE == session->streams->type);
    testrun(0 ==
            strcmp(OV_ICE_STRING_ACTIVE,
                   ov_sdp_attribute_get(sdp->description->attributes,
                                        OV_KEY_SETUP)));
    session = ov_ice_session_free(session);
    sdp = ov_sdp_session_free(sdp);

    testrun(!answers(f.ice, NULL, SDP_CRED SDP_FP SDP_MUX "a=setup:holdconn\r\n"));

    // no a=setup: the offerer is active (RFC 4145 4.1)
    sdp = sdp_of(OV_KEY_PROTOCOL_SAVPF, NULL, SDP_CRED SDP_FP SDP_MUX, NULL);
    testrun(sdp);
    session = ov_ice_session_create_answer(f.ice, sdp);
    testrun(session);
    testrun(OV_ICE_DTLS_PASSIVE == session->streams->type);
    testrun(0 ==
            strcmp(OV_ICE_STRING_PASSIVE,
                   ov_sdp_attribute_get(sdp->description->attributes,
                                        OV_KEY_SETUP)));
    session = ov_ice_session_free(session);
    sdp = ov_sdp_session_free(sdp);

    /* Credentials and fingerprint of the session are the ones of a media
     * description without its own */

    sdp = sdp_of(OV_KEY_PROTOCOL_SAVPF, SDP_CRED SDP_FP,
                 SDP_MUX "a=setup:actpass\r\n", NULL);
    testrun(sdp);
    session = ov_ice_session_create_answer(f.ice, sdp);
    testrun(session);
    testrun(0 == strcmp("abcd", session->streams->remote.user));
    testrun(0 == strcmp(SDP_PASS, session->streams->remote.pass));
    testrun(0 == strcmp(SDP_FINGERPRINT, session->streams->remote.fingerprint));
    session = ov_ice_session_free(session);
    sdp = ov_sdp_session_free(sdp);

    // the ones of the media description are used if there are some
    sdp = sdp_of(OV_KEY_PROTOCOL_SAVPF,
                 "a=ice-ufrag:sess\r\na=ice-pwd:ssssssssssssssssssssssss\r\n",
                 SDP_MEDIA, NULL);
    testrun(sdp);
    session = ov_ice_session_create_answer(f.ice, sdp);
    testrun(session);
    testrun(0 == strcmp("abcd", session->streams->remote.user));
    testrun(0 == strcmp(SDP_PASS, session->streams->remote.pass));
    session = ov_ice_session_free(session);
    sdp = ov_sdp_session_free(sdp);

    /* Something is missing: no answer */

    testrun(answers(f.ice, NULL, SDP_MEDIA));

    // no rtcp-mux
    testrun(!answers(f.ice, NULL, SDP_CRED SDP_FP "a=setup:actpass\r\n"));
    // no fingerprint
    testrun(!answers(f.ice, NULL, SDP_CRED SDP_MUX "a=setup:actpass\r\n"));
    // no credentials
    testrun(!answers(f.ice, NULL, SDP_FP SDP_MUX "a=setup:actpass\r\n"));
    // too short ones
    testrun(!answers(f.ice, NULL,
                     "a=ice-ufrag:abc\r\na=ice-pwd:" SDP_PASS "\r\n" SDP_FP
                     SDP_MUX "a=setup:actpass\r\n"));
    testrun(!answers(f.ice, NULL,
                     "a=ice-ufrag:abcd\r\na=ice-pwd:abc\r\n" SDP_FP
                     SDP_MUX "a=setup:actpass\r\n"));
    // half of the credentials, not completed with the ones of the session
    testrun(!answers(f.ice, SDP_CRED,
                     "a=ice-ufrag:abcd\r\n" SDP_FP SDP_MUX
                     "a=setup:actpass\r\n"));
    testrun(!answers(f.ice, SDP_CRED,
                     "a=ice-pwd:" SDP_PASS "\r\n" SDP_FP SDP_MUX
                     "a=setup:actpass\r\n"));

    /* A ufrag which does not fit is not cut */

    char media[1500] = {0};
    char ufrag[600] = {0};
    memset(ufrag, 'u', sizeof(ufrag) - 1);

    snprintf(media, sizeof(media),
             "a=ice-ufrag:%s\r\na=ice-pwd:" SDP_PASS "\r\n" SDP_FP SDP_MUX
             "a=setup:actpass\r\n",
             ufrag);
    testrun(strlen(ufrag) >= sizeof(session->streams->remote.user));
    testrun(!answers(f.ice, NULL, media));

    /* a=ssrc: the one with the cname is the SSRC of the peer */

    testrun(!answers(f.ice, NULL, SDP_MEDIA "a=ssrc:1234\r\n"));
    testrun(!answers(f.ice, NULL, SDP_MEDIA "a=ssrc:abc cname:peer\r\n"));
    testrun(!answers(f.ice, NULL, SDP_MEDIA "a=ssrc:99999999999 cname:peer\r\n"));

    sdp = sdp_of(OV_KEY_PROTOCOL_SAVPF, NULL,
                 SDP_MEDIA "a=ssrc:77 msid:a b\r\n"
                           "a=ssrc:88 label\r\n"
                           "a=ssrc:99 cname:peer\r\n"
                           "a=ssrc:55 cname:other\r\n",
                 NULL);
    testrun(sdp);
    session = ov_ice_session_create_answer(f.ice, sdp);
    testrun(session);
    testrun(99 == session->streams->remote.ssrc);
    session = ov_ice_session_free(session);
    sdp = ov_sdp_session_free(sdp);

    /* Candidates which are none are ignored, the others are used */

    sdp = sdp_of(OV_KEY_PROTOCOL_SAVPF, NULL,
                 SDP_MEDIA "a=candidate:1 1 UDP 2122260223 127.0.0.1 5000 typ "
                           "nothing\r\n"
                           "a=candidate:2 1 UDP 2122260222 127.0.0.1 5001 typ "
                           "host\r\n",
                 NULL);
    testrun(sdp);
    session = ov_ice_session_create_answer(f.ice, sdp);
    testrun(session);
    testrun(1 == ov_node_count(session->streams->candidates.remote));
    testrun(5001 == session->streams->candidates.remote->port);
    testrun(!session->streams->remote.gathered);
    session = ov_ice_session_free(session);
    sdp = ov_sdp_session_free(sdp);

    /* Two media descriptions: two streams, each one with its own
     * credentials */

    sdp = sdp_of(OV_KEY_PROTOCOL_SAVPF, NULL, SDP_MEDIA,
                 "a=ice-ufrag:efgh\r\na=ice-pwd:bbbbbbbbbbbbbbbbbbbbbbbb\r\n"
                 SDP_FP SDP_MUX "a=setup:active\r\n");
    testrun(sdp);
    session = ov_ice_session_create_answer(f.ice, sdp);
    testrun(session);
    testrun(2 == ov_node_count(session->streams));

    ov_ice_stream *second = ov_node_next(session->streams);
    testrun(0 == strcmp("abcd", session->streams->remote.user));
    testrun(0 == strcmp("efgh", second->remote.user));
    testrun(0 == strcmp("bbbbbbbbbbbbbbbbbbbbbbbb", second->remote.pass));
    testrun(OV_ICE_DTLS_ACTIVE == session->streams->type);
    testrun(OV_ICE_DTLS_PASSIVE == second->type);
    testrun(0 != strcmp(session->streams->uuid, second->uuid));

    session = ov_ice_session_free(session);
    sdp = ov_sdp_session_free(sdp);

    // the second one is not complete (no fingerprint): no session
    sdp = sdp_of(OV_KEY_PROTOCOL_SAVPF, NULL, SDP_MEDIA,
                 SDP_CRED SDP_MUX "a=setup:active\r\n");
    testrun(sdp);
    testrun(NULL == ov_ice_session_create_answer(f.ice, sdp));
    sdp = ov_sdp_session_free(sdp);

    testrun(NULL == ov_ice_session_create_answer(NULL, NULL));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* true if the answer of a peer is accepted by the session */
/* An offer of a peer with the number of media descriptions given */
static ov_sdp_session *sdp_with_streams(size_t streams, bool complete) {

    const char *head = "v=0\r\no=- 1 1 IN IP4 0.0.0.0\r\ns=-\r\nt=0 0\r\n";
    const char *media = complete ? "m=audio 9 " OV_KEY_PROTOCOL_SAVPF " 100\r\n"
                                   "a=rtpmap:100 opus/48000/2\r\n" SDP_MEDIA
                                 : "m=audio 9 " OV_KEY_PROTOCOL_SAVPF " 100\r\n"
                                   "a=rtpmap:100 opus/48000/2\r\n";

    size_t size = strlen(head) + streams * strlen(media) + 1;
    char *buffer = calloc(1, size);
    if (!buffer)
        return NULL;

    strcat(buffer, head);
    for (size_t i = 0; i < streams; i++)
        strcat(buffer, media);

    ov_sdp_session *sdp = ov_sdp_parse(buffer, strlen(buffer));
    free(buffer);
    return sdp;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_streams_max(void) {

    /* Each stream gathers sockets and runs checks: the number of media
     * descriptions of an SDP, which is of the peer for an answer, is
     * limited */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_sdp_session *sdp = sdp_with_streams(OV_ICE_SESSION_STREAMS_MAX, true);
    testrun(sdp);
    testrun(OV_ICE_SESSION_STREAMS_MAX == ov_node_count(sdp->description));

    ov_ice_session *session = ov_ice_session_create_answer(f.ice, sdp);
    testrun(session);
    testrun(OV_ICE_SESSION_STREAMS_MAX == ov_node_count(session->streams));
    session = ov_ice_session_free(session);
    sdp = ov_sdp_session_free(sdp);

    // one more: refused, and nothing is created for it
    sdp = sdp_with_streams(OV_ICE_SESSION_STREAMS_MAX + 1, true);
    testrun(sdp);
    testrun(NULL == ov_ice_session_create_answer(f.ice, sdp));
    sdp = ov_sdp_session_free(sdp);

    sdp = sdp_with_streams(1000, true);
    testrun(sdp);
    testrun(NULL == ov_ice_session_create_answer(f.ice, sdp));
    sdp = ov_sdp_session_free(sdp);

    // the same for an offer
    sdp = sdp_with_streams(OV_ICE_SESSION_STREAMS_MAX, false);
    testrun(sdp);
    session = ov_ice_session_create_offer(f.ice, sdp);
    testrun(session);
    testrun(OV_ICE_SESSION_STREAMS_MAX == ov_node_count(session->streams));
    session = ov_ice_session_free(session);
    sdp = ov_sdp_session_free(sdp);

    sdp = sdp_with_streams(OV_ICE_SESSION_STREAMS_MAX + 1, false);
    testrun(sdp);
    testrun(NULL == ov_ice_session_create_offer(f.ice, sdp));
    sdp = ov_sdp_session_free(sdp);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool accepts(ov_ice_session *session, const char *protocol,
                    const char *attributes, const char *first,
                    const char *second) {

    ov_sdp_session *sdp = sdp_of(protocol, attributes, first, second);
    if (!sdp)
        return false;

    bool result = ov_ice_session_process_answer_in(session, sdp);
    ov_sdp_session_free(sdp);

    return result;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_end_of_candidates_sdp(void) {

    /* The attribute of SDP is a=end-of-candidates (RFC 8840 8.2). The
     * name with underscores is the event of the signaling, which was all
     * that was known in SDP too: it is still taken. */

    struct fixture f;
    testrun(fixture_init(&f));

    const char *names[] = {"end-of-candidates", "end_of_candidates"};

    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {

        char media[1000] = {0};
        snprintf(media, sizeof(media), SDP_MEDIA SDP_CANDIDATE "a=%s\r\n",
                 names[i]);

        /* in the offer of a peer */

        ov_sdp_session *sdp = sdp_of(OV_KEY_PROTOCOL_SAVPF, NULL, media, NULL);
        testrun(sdp);

        ov_ice_session *session = ov_ice_session_create_answer(f.ice, sdp);
        testrun(session, "%s", names[i]);
        testrun(session->streams->remote.gathered, "%s", names[i]);

        // it is of the peer: not part of our answer
        testrun(!ov_sdp_attribute_is_set(sdp->description->attributes,
                                         names[i]),
                "%s", names[i]);

        testrun(NULL == ov_ice_session_free(session));
        ov_sdp_session_free(sdp);

        /* in the answer of a peer */

        f.session = ov_ice_session_free(f.session);
        sdp = ov_sdp_parse(OFFER, strlen(OFFER));
        f.session = ov_ice_session_create_offer(f.ice, sdp);
        ov_sdp_session_free(sdp);
        testrun(f.session);

        ov_ice_stream *first = f.session->streams;
        ov_ice_stream *second = ov_node_next(first);
        testrun(!first->remote.gathered);

        testrun(accepts(f.session, OV_KEY_PROTOCOL_SAVPF, SDP_TRICKLE, media,
                        SDP_MEDIA SDP_CANDIDATE),
                "%s", names[i]);

        testrun(first->remote.gathered, "%s", names[i]);
        testrun(!second->remote.gathered);
    }

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_process_answer_in(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *first = session->streams;
    ov_ice_stream *second = ov_node_next(first);

    const char *savpf = OV_KEY_PROTOCOL_SAVPF;

    /* Answers which are refused before anything of them is used */

    // one media description for two streams
    testrun(!accepts(session, savpf, SDP_TRICKLE, SDP_MEDIA, NULL));

    // not the protocol of the offer
    testrun(!accepts(session, "RTP/AVP", SDP_TRICKLE, SDP_MEDIA, SDP_MEDIA));

    // directions which exclude each other
    testrun(!accepts(session, savpf, SDP_TRICKLE,
                     SDP_MEDIA "a=sendrecv\r\na=recvonly\r\n", SDP_MEDIA));
    testrun(!accepts(session, savpf, SDP_TRICKLE,
                     SDP_MEDIA "a=sendrecv\r\na=sendonly\r\n", SDP_MEDIA));
    testrun(!accepts(session, savpf, SDP_TRICKLE, SDP_MEDIA,
                     SDP_MEDIA "a=recvonly\r\na=sendonly\r\n"));

    // ICE options of the session which are not trickle
    testrun(!accepts(session, savpf, "a=ice-options:ice2\r\n", SDP_MEDIA,
                     SDP_MEDIA));

    // ICE options of the stream which are not trickle
    testrun(!accepts(session, savpf, NULL, "a=ice-options:ice2\r\n" SDP_MEDIA,
                     SDP_MEDIA));

    // no trickle at all
    testrun(!accepts(session, savpf, NULL, SDP_MEDIA, SDP_MEDIA));

    // no setup, a setup which is none
    testrun(!accepts(session, savpf, SDP_TRICKLE, SDP_CRED SDP_FP SDP_MUX,
                     SDP_MEDIA));
    testrun(!accepts(session, savpf, SDP_TRICKLE,
                     SDP_CRED SDP_FP "a=setup:holdconn\r\n", SDP_MEDIA));

    // actpass is no answer (RFC 5763 5)
    testrun(!accepts(session, savpf, SDP_TRICKLE,
                     SDP_CRED SDP_FP SDP_MUX "a=setup:actpass\r\n",
                     SDP_MEDIA));

    // no fingerprint
    testrun(!accepts(session, savpf, SDP_TRICKLE,
                     SDP_CRED "a=setup:active\r\n", SDP_MEDIA));

    // an SSRC which is none
    testrun(!accepts(session, savpf, SDP_TRICKLE,
                     "a=ssrc:abc cname:peer\r\n" SDP_MEDIA, SDP_MEDIA));
    testrun(!accepts(session, savpf, SDP_TRICKLE, "a=ssrc:1234\r\n" SDP_MEDIA,
                     SDP_MEDIA));

    // credentials: half of them, none of them
    testrun(!accepts(session, savpf, SDP_TRICKLE,
                     "a=ice-ufrag:abcd\r\n" SDP_FP "a=setup:active\r\n",
                     SDP_MEDIA));
    // too short ones
    testrun(!accepts(session, savpf, SDP_TRICKLE,
                     "a=ice-ufrag:abc\r\na=ice-pwd:" SDP_PASS "\r\n" SDP_FP
                     "a=setup:active\r\n", SDP_MEDIA));
    testrun(!accepts(session, savpf, SDP_TRICKLE SDP_CRED,
                     "a=ice-pwd:" SDP_PASS "\r\n" SDP_FP "a=setup:active\r\n",
                     SDP_MEDIA));
    testrun(!accepts(session, savpf, SDP_TRICKLE,
                     SDP_FP "a=setup:active\r\n", SDP_MEDIA));
    testrun(!accepts(session, savpf,
                     SDP_TRICKLE "a=ice-ufrag:abcd\r\n",
                     SDP_FP "a=setup:active\r\n", SDP_MEDIA));

    // a ufrag which does not fit
    char media[1500] = {0};
    char ufrag[600] = {0};
    memset(ufrag, 'u', sizeof(ufrag) - 1);
    snprintf(media, sizeof(media),
             "a=ice-ufrag:%s\r\na=ice-pwd:" SDP_PASS "\r\n" SDP_FP
             "a=setup:active\r\n",
             ufrag);
    testrun(!accepts(session, savpf, SDP_TRICKLE, media, SDP_MEDIA));

    /* Nothing of them is used: no credentials of the peer, no candidates,
     * no checks */

    testrun(0 == first->remote.user[0]);
    testrun(0 == first->remote.pass[0]);
    testrun(0 == second->remote.user[0]);
    testrun(NULL == first->candidates.remote);
    testrun(NULL == second->candidates.remote);
    testrun(!first->remote.gathered);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);

    testrun(fixture_clear(&f));

    /* Trickle of the first media description is not trickle of the second
     * one. Nothing of an answer refused for a later stream is used for the
     * ones before. */

    testrun(fixture_init(&f));
    testrun(!accepts(f.session, savpf, NULL, SDP_TRICKLE SDP_MEDIA,
                     SDP_MEDIA));
    testrun(0 == f.session->streams->remote.user[0]);
    testrun(0 == f.session->streams->remote.fingerprint[0]);
    testrun(accepts(f.session, savpf, NULL, SDP_TRICKLE SDP_MEDIA,
                    SDP_TRICKLE SDP_MEDIA));
    testrun(fixture_clear(&f));

    /* The answer of a peer: trickle of the session, credentials and
     * fingerprint of the session for the second stream */

    testrun(fixture_init(&f));

    session = f.session;
    first = session->streams;
    second = ov_node_next(first);

    testrun(accepts(
        session, savpf,
        SDP_TRICKLE "a=ice-ufrag:sess\r\na=ice-pwd:ssssssssssssssssssssssss\r\n"
                    SDP_FP,
        "a=ice-ufrag:abcd\r\na=ice-pwd:" SDP_PASS "\r\n"
        "a=fingerprint:sha-256 FF:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:"
        "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF\r\n"
        "a=setup:active\r\n"
        "a=ssrc:1 msid:a b\r\n"
        "a=ssrc:4321 cname:peer\r\n" SDP_CANDIDATE SDP_END,
        "a=setup:passive\r\n"
        "a=candidate:1 1 UDP 2122260223 127.0.0.1 5002 typ nothing\r\n"
        "a=candidate:2 1 UDP 2122260222 127.0.0.1 5003 typ host\r\n"));

    testrun(0 == strcmp("abcd", first->remote.user));
    testrun(0 == strcmp(SDP_PASS, first->remote.pass));
    testrun(0 == strncmp("sha-256 FF:11", first->remote.fingerprint, 13));
    testrun(4321 == first->remote.ssrc);
    testrun(first->remote.gathered);
    // the peer is active: we are passive
    testrun(OV_ICE_DTLS_PASSIVE == first->type);
    testrun(1 == ov_node_count(first->candidates.remote));
    testrun(5000 == first->candidates.remote->port);

    testrun(0 == strcmp("sess", second->remote.user));
    testrun(0 == strcmp("ssssssssssssssssssssssss", second->remote.pass));
    testrun(0 == strcmp(SDP_FINGERPRINT, second->remote.fingerprint));
    testrun(0 == second->remote.ssrc);
    testrun(!second->remote.gathered);
    testrun(OV_ICE_DTLS_ACTIVE == second->type);
    testrun(1 == ov_node_count(second->candidates.remote));
    testrun(5003 == second->candidates.remote->port);

    /* Each stream has a pair of its local and the remote candidate, and
     * the checks are started */

    testrun(first->pairs);
    testrun(second->pairs);
    testrun(first->pairs->remote == first->candidates.remote);
    testrun(second->pairs->remote == second->candidates.remote);
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    testrun(fixture_clear(&f));

    /* Trickle of the media description, protocol without feedback */

    testrun(fixture_init(&f));

    session = f.session;
    first = session->streams;
    second = ov_node_next(first);

    testrun(accepts(session, OV_KEY_PROTOCOL_SAVP, NULL,
                    SDP_TRICKLE SDP_MEDIA "a=sendrecv\r\n",
                    SDP_TRICKLE SDP_MEDIA "a=recvonly\r\n"));

    testrun(0 == strcmp("abcd", first->remote.user));
    testrun(0 == strcmp("abcd", second->remote.user));
    testrun(OV_ICE_DTLS_ACTIVE == first->type);
    testrun(OV_ICE_DTLS_ACTIVE == second->type);
    testrun(NULL == first->candidates.remote);
    testrun(!first->remote.gathered);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define SDP_OTHER_FINGERPRINT                                                  \
    "sha-256 FF:EE:DD:CC:BB:AA:99:88:77:66:55:44:33:22:11:00:"                 \
    "FF:EE:DD:CC:BB:AA:99:88:77:66:55:44:33:22:11:00"

/* What an answer sets for a stream */
struct answer_state {

    char user[OV_ICE_STUN_USER_MAX];
    char pass[OV_ICE_STUN_PASS_MAX];
    char fingerprint[OV_ICE_DTLS_FINGERPRINT_MAX];
    ov_ice_dtls_type type;
    uint32_t ssrc;
    bool gathered;
    size_t candidates;
    size_t pairs;
};

/*----------------------------------------------------------------------------*/

static struct answer_state answer_state_of(const ov_ice_stream *stream) {

    struct answer_state state = {0};

    snprintf(state.user, sizeof(state.user), "%s", stream->remote.user);
    snprintf(state.pass, sizeof(state.pass), "%s", stream->remote.pass);
    snprintf(state.fingerprint, sizeof(state.fingerprint), "%s",
             stream->remote.fingerprint);
    state.type = stream->type;
    state.ssrc = stream->remote.ssrc;
    state.gathered = stream->remote.gathered;
    state.candidates = ov_node_count(stream->candidates.remote);
    state.pairs = ov_node_count(stream->pairs);

    return state;
}

/*----------------------------------------------------------------------------*/

static bool answer_state_is(const ov_ice_stream *stream,
                            const struct answer_state *state) {

    struct answer_state now = answer_state_of(stream);

    return (0 == strcmp(now.user, state->user)) &&
           (0 == strcmp(now.pass, state->pass)) &&
           (0 == strcmp(now.fingerprint, state->fingerprint)) &&
           (now.type == state->type) && (now.ssrc == state->ssrc) &&
           (now.gathered == state->gathered) &&
           (now.candidates == state->candidates) &&
           (now.pairs == state->pairs);
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_answer_refused(void) {

    /* An answer which is refused changes nothing. It was used up to where
     * it was refused: for the streams before the one it was refused for,
     * and role and fingerprint of DTLS for that one. With the media of the
     * session running, the user was told "refused" for an answer whose
     * fingerprint, role, SSRC and keys were in use from there on. */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *first = session->streams;
    ov_ice_stream *second = ov_node_next(first);

    const char *savpf = OV_KEY_PROTOCOL_SAVPF;

    // the peer is active for the first stream, passive for the second
    testrun(accepts(session, savpf, SDP_TRICKLE,
                    SDP_CRED SDP_FP "a=setup:active\r\n"
                                    "a=ssrc:4321 cname:peer\r\n",
                    SDP_CRED SDP_FP "a=setup:passive\r\n"
                                    "a=ssrc:8765 cname:peer\r\n"));

    testrun(OV_ICE_DTLS_PASSIVE == first->type);
    testrun(OV_ICE_DTLS_ACTIVE == second->type);
    testrun(4321 == first->remote.ssrc);
    testrun(8765 == second->remote.ssrc);
    testrun(0 == strcmp(SDP_FINGERPRINT, first->remote.fingerprint));

    struct answer_state state1 = answer_state_of(first);
    struct answer_state state2 = answer_state_of(second);

    /* All of it another answer: other credentials, fingerprint, roles,
     * SSRCs, candidates, end of candidates */

#define OTHER_FIRST                                                            \
    "a=ice-ufrag:wxyz\r\na=ice-pwd:bbbbbbbbbbbbbbbbbbbbbbbb\r\n"                \
    "a=fingerprint:" SDP_OTHER_FINGERPRINT "\r\n"                              \
    "a=setup:passive\r\n"                                                      \
    "a=ssrc:1111 cname:other\r\n" SDP_CANDIDATE SDP_END

#define OTHER_SECOND                                                           \
    "a=ice-ufrag:wxyz\r\na=ice-pwd:bbbbbbbbbbbbbbbbbbbbbbbb\r\n"                \
    "a=fingerprint:" SDP_OTHER_FINGERPRINT "\r\n"                              \
    "a=setup:active\r\n"                                                       \
    "a=ssrc:2222 cname:other\r\n" SDP_CANDIDATE SDP_END

    /* Refused for the second stream */

    const char *bad_second[] = {
        // a setup which is none
        "a=ice-ufrag:wxyz\r\na=ice-pwd:bbbbbbbbbbbbbbbbbbbbbbbb\r\n"
        "a=fingerprint:" SDP_OTHER_FINGERPRINT "\r\n"
        "a=setup:holdconn\r\n",
        // a password without ufrag (after setup and fingerprint)
        "a=fingerprint:" SDP_OTHER_FINGERPRINT "\r\n"
        "a=setup:active\r\n"
        "a=ice-pwd:bbbbbbbbbbbbbbbbbbbbbbbb\r\n",
        // ICE options without value
        OTHER_SECOND "a=ice-options\r\n",
    };

    for (size_t i = 0; i < sizeof(bad_second) / sizeof(bad_second[0]); i++) {

        ov_sdp_session *sdp =
            sdp_of(savpf, SDP_TRICKLE, OTHER_FIRST, bad_second[i]);

        // (an SDP which is none tests nothing)
        if (!sdp)
            continue;

        testrun(!ov_ice_session_process_answer_in(session, sdp));
        ov_sdp_session_free(sdp);

        testrun(answer_state_is(first, &state1));
        testrun(answer_state_is(second, &state2));
    }

    // an SSRC which is none is one refused, not one skipped
    testrun(!accepts(session, savpf, SDP_TRICKLE, OTHER_FIRST,
                     "a=ssrc:abc cname:peer\r\n" OTHER_SECOND));
    testrun(answer_state_is(first, &state1));
    testrun(answer_state_is(second, &state2));

    /* Refused for the first stream itself, after its setup and its
     * fingerprint were read: no credentials at all, and credentials
     * which do not fit */

    testrun(!accepts(session, savpf, SDP_TRICKLE,
                     "a=fingerprint:" SDP_OTHER_FINGERPRINT "\r\n"
                     "a=setup:passive\r\n"
                     "a=ssrc:1111 cname:other\r\n",
                     OTHER_SECOND));
    testrun(answer_state_is(first, &state1));
    testrun(answer_state_is(second, &state2));

    char media[1500] = {0};
    char pass[600] = {0};
    memset(pass, 'p', sizeof(pass) - 1);
    snprintf(media, sizeof(media),
             "a=fingerprint:" SDP_OTHER_FINGERPRINT "\r\n"
             "a=setup:passive\r\n"
             "a=ssrc:1111 cname:other\r\n"
             "a=ice-ufrag:wxyz\r\na=ice-pwd:%s\r\n",
             pass);

    testrun(!accepts(session, savpf, SDP_TRICKLE, media, OTHER_SECOND));
    testrun(answer_state_is(first, &state1));
    testrun(answer_state_is(second, &state2));

    testrun(!accepts(session, savpf, SDP_TRICKLE, OTHER_FIRST, media));
    testrun(answer_state_is(first, &state1));
    testrun(answer_state_is(second, &state2));

    /* The answer as a whole is accepted, and used */

    testrun(accepts(session, savpf, SDP_TRICKLE, OTHER_FIRST, OTHER_SECOND));

    testrun(0 == strcmp("wxyz", first->remote.user));
    testrun(0 == strcmp(SDP_OTHER_FINGERPRINT, first->remote.fingerprint));
    testrun(OV_ICE_DTLS_ACTIVE == first->type);
    testrun(1111 == first->remote.ssrc);
    testrun(first->remote.gathered);
    testrun(1 == ov_node_count(first->candidates.remote));

    testrun(0 == strcmp("wxyz", second->remote.user));
    testrun(OV_ICE_DTLS_PASSIVE == second->type);
    testrun(2222 == second->remote.ssrc);
    testrun(second->remote.gathered);

#undef OTHER_FIRST
#undef OTHER_SECOND

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_helpers(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    /* A string is copied as a whole, terminated - or not at all */

    char dest[8] = {0};
    memset(dest, 'x', sizeof(dest) - 1);

    testrun(!copy_string(NULL, 8, "abc"));
    testrun(!copy_string(dest, 8, NULL));
    testrun(!copy_string(dest, 8, "12345678"));
    testrun(!copy_string(dest, 0, ""));
    testrun(0 == strcmp("xxxxxxx", dest));

    testrun(copy_string(dest, 8, "1234567"));
    testrun(0 == strcmp("1234567", dest));
    testrun(copy_string(dest, 8, "ab"));
    testrun(0 == strcmp("ab", dest));
    // nothing of the content of before is left behind the string
    for (size_t i = 2; i < 8; i++)
        testrun(0 == dest[i]);
    testrun(copy_string(dest, 8, ""));
    testrun(0 == dest[0]);

    /* a=ssrc:<ssrc> cname:<name> - the SSRC of the attribute cname is
     * used, other attributes of an SSRC are ignored */

    uint32_t ssrc = 0;

    testrun(parse_ssrc_cname("1234 cname:name", &ssrc));
    testrun(1234 == ssrc);

    ssrc = 0;
    testrun(parse_ssrc_cname("4294967295 cname:", &ssrc));
    testrun(UINT32_MAX == ssrc);

    ssrc = 7;
    testrun(!parse_ssrc_cname("1234", &ssrc));
    testrun(!parse_ssrc_cname("cname:name", &ssrc));
    testrun(!parse_ssrc_cname("abcd cname:name", &ssrc));
    testrun(!parse_ssrc_cname("4294967296 cname:name", &ssrc));
    testrun(!parse_ssrc_cname(" cname:name", &ssrc));
    testrun(7 == ssrc);

    testrun(parse_ssrc_cname("1234 msid:stream track", &ssrc));
    testrun(parse_ssrc_cname("1234 cnames:name", &ssrc));
    testrun(parse_ssrc_cname("1234 cnam:name", &ssrc));
    testrun(parse_ssrc_cname("1234 cname", &ssrc));
    testrun(parse_ssrc_cname("1234 ", &ssrc));
    testrun(7 == ssrc);

    /* Timers of something which is no session */

    testrun(!timeout_session(0, NULL));
    testrun(!timeout_session(0, f.ice));
    testrun(!drop_session(0, NULL));
    testrun(!drop_session(0, f.ice));
    testrun(!start_trickling(0, NULL));
    testrun(!start_trickling(0, f.ice));
    testrun(!start_nominate(0, NULL));
    testrun(!start_nominate(0, f.ice));

    testrun(NULL == create_session(NULL));
    testrun(NULL == ov_ice_session_cast(NULL));
    testrun(NULL == ov_ice_session_cast(f.ice));
    testrun(f.session == ov_ice_session_cast(f.session));
    testrun((ov_ice_session *)f.ice == ov_ice_session_free((void *)f.ice));

    /* Trickling is started by its timer: the candidates of all streams
     * are told from then on */

    ov_event_loop *loop = ov_ice_get_event_loop(f.ice);
    testrun(loop);

    ov_ice_session *session = f.session;
    testrun(!session->trickling_started);
    testrun(OV_TIMER_INVALID != session->timer.trickling);

    uint32_t timer = session->timer.trickling;
    loop->timer.unset(loop, timer, NULL);

    ov_ice_candidate *first = session->streams->candidates.local;
    testrun(first);
    testrun(OV_ICE_GATHERING_SUCCESS == first->gathering);
    testrun(!first->trickled);

    testrun(start_trickling(timer, session));
    testrun(session->trickling_started);
    testrun(OV_TIMER_INVALID == session->timer.trickling);

    for (ov_ice_stream *stream = session->streams; stream;
         stream = ov_node_next(stream)) {

        testrun(stream->candidates.local->trickled);
        testrun(stream->local.gathered);
    }

    /* Nominations are started by their timer, which ends the gathering
     * of whatever was not gathered yet */

    testrun(!session->nominate_started);
    testrun(OV_TIMER_INVALID != session->timer.nominate_timeout);

    timer = session->timer.nominate_timeout;
    loop->timer.unset(loop, timer, NULL);

    testrun(start_nominate(timer, session));
    testrun(session->nominate_started);
    testrun(OV_TIMER_INVALID == session->timer.nominate_timeout);

    /* Timeout and drop of a session: the timer is used, the session is
     * dropped by the core (this one is not of the core: it stays) */

    timer = session->timer.session_timeout;
    testrun(OV_TIMER_INVALID != timer);
    loop->timer.unset(loop, timer, NULL);

    testrun(timeout_session(timer, session));
    testrun(OV_TIMER_INVALID == session->timer.session_timeout);

    session->timer.drop = 4711;
    testrun(drop_session(4711, session));
    testrun(OV_TIMER_INVALID == session->timer.drop);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void count_drop(void *userdata, const char *uuid) {

    char *dropped = userdata;
    strncpy(dropped, uuid, 39);
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_timeout(void) {

    /* A session of the core which does not complete is dropped with its
     * timeout, and the user is told which one */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    char dropped[40] = {0};

    ov_ice_config config = {.loop = loop};
    strcpy(config.dtls.cert, OV_TEST_CERT);
    strcpy(config.dtls.key, OV_TEST_CERT_KEY);
    config.limits.stun.session_timeout_usecs = 20 * 1000;
    config.callbacks.userdata = dropped;
    config.callbacks.session.drop = count_drop;

    ov_ice *ice = ov_ice_create(&config);
    testrun(ice);
    testrun(ov_ice_add_interface(ice, "127.0.0.1"));

    ov_sdp_session *sdp = ov_sdp_parse(OFFER, strlen(OFFER));
    testrun(sdp);

    const char *uuid = ov_ice_create_session_offer(ice, sdp);
    testrun(uuid);

    char id[40] = {0};
    strncpy(id, uuid, sizeof(id) - 1);

    sdp = ov_sdp_session_free(sdp);

    // the session is there: it has an SSRC for its first stream
    testrun(0 != ov_ice_get_stream_ssrc(ice, id, 0));
    testrun(0 == dropped[0]);

    loop->run(loop, 60 * 1000);

    testrun(0 == strcmp(id, dropped));
    testrun(0 == ov_ice_get_stream_ssrc(ice, id, 0));

    testrun(NULL == ov_ice_free(ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_change_tie_breaker(void) {

    ov_ice_session session = {0};
    session.node.type = OV_ICE_SESSION_MAGIC_BYTES;
    session.tiebreaker = 5;

    testrun(!ov_ice_session_i_change_tie_breaker(NULL, 0, 10));

    // no range
    testrun(!ov_ice_session_i_change_tie_breaker(&session, 10, 10));
    testrun(!ov_ice_session_i_change_tie_breaker(&session, 11, 10));
    testrun(5 == session.tiebreaker);

    /* Always another one, within the range */

    for (size_t i = 0; i < 200; i++) {

        uint64_t before = session.tiebreaker;
        testrun(ov_ice_session_i_change_tie_breaker(&session, 100, 110));
        testrun(before != session.tiebreaker);
        testrun(session.tiebreaker >= 100);
        testrun(session.tiebreaker <= 110);
    }

    for (size_t i = 0; i < 50; i++) {

        uint64_t before = session.tiebreaker;
        testrun(ov_ice_session_i_change_tie_breaker(&session, 7, 8));
        testrun(before != session.tiebreaker);
        testrun((7 == session.tiebreaker) || (8 == session.tiebreaker));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A timer which cannot be set */
static uint32_t timer_set_fails(ov_event_loop *self, uint64_t relative_usec,
                                void *data,
                                bool (*callback)(uint32_t id, void *data)) {

    UNUSED(self);
    UNUSED(relative_usec);
    UNUSED(data);
    UNUSED(callback);
    return OV_TIMER_INVALID;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_sdp_edges(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *first = session->streams;
    ov_ice_stream *second = ov_node_next(first);

    const char *savpf = OV_KEY_PROTOCOL_SAVPF;

    char media[2000] = {0};
    char pass[OV_ICE_STUN_PASS_MAX + 1] = {0};

    /* A password of the peer which does not fit is no password of a part
     * of it: refused in offer and answer. */

    memset(pass, 'p', OV_ICE_STUN_PASS_MAX);

    snprintf(media, sizeof(media),
             "a=ice-ufrag:abcd\r\na=ice-pwd:%s\r\n" SDP_FP
             "a=setup:actpass\r\n" SDP_MUX,
             pass);

    testrun(!answers(f.ice, NULL, media));
    testrun(!accepts(session, savpf, SDP_TRICKLE, media, SDP_MEDIA));
    testrun(0 == first->remote.pass[0]);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);

    // the longest one which fits
    pass[OV_ICE_STUN_PASS_MAX - 1] = 0;

    snprintf(media, sizeof(media),
             "a=ice-ufrag:abcd\r\na=ice-pwd:%s\r\n" SDP_FP
             "a=setup:actpass\r\n" SDP_MUX,
             pass);

    testrun(answers(f.ice, NULL, media));

    /* trickle is one of several ICE options, or the one of the session */

    testrun(answers(f.ice, NULL, "a=ice-options:ice2 trickle\r\n" SDP_MEDIA));
    testrun(answers(f.ice, NULL,
                    "a=ice-options:trickle renomination\r\n" SDP_MEDIA));
    testrun(answers(f.ice, SDP_TRICKLE, "a=ice-options:ice2\r\n" SDP_MEDIA));

    /* Attributes without value where one is required */

    testrun(!answers(f.ice, NULL, SDP_MEDIA "a=ssrc\r\n"));
    testrun(!accepts(session, savpf, SDP_TRICKLE, SDP_MEDIA "a=ssrc\r\n",
                     SDP_MEDIA));
    testrun(!accepts(session, savpf, NULL, "a=ice-options\r\n" SDP_MEDIA,
                     SDP_TRICKLE SDP_MEDIA));

    // a candidate without content is no candidate
    testrun(answers(f.ice, NULL, SDP_MEDIA "a=candidate\r\n"));

    /* Input checks of the helpers */

    ov_sdp_session *sdp =
        sdp_of(savpf, SDP_TRICKLE, SDP_MEDIA "a=candidate\r\n" SDP_END SDP_END,
               SDP_MEDIA);
    testrun(sdp);

    testrun(!sdp_verify_input(NULL, sdp));
    testrun(!sdp_verify_input(session, NULL));
    testrun(sdp_verify_input(session, sdp));

    bool trickle = true;
    testrun(!check_ice_trickle(sdp->attributes, NULL));
    testrun(check_ice_trickle(NULL, &trickle));
    testrun(!trickle);
    testrun(check_ice_trickle(sdp->attributes, &trickle));
    testrun(trickle);
    testrun(check_ice_trickle(sdp->description->attributes, &trickle));
    testrun(!trickle);

    // a media description without protocol
    const char *protocol = sdp->description->media.protocol;
    sdp->description->media.protocol = NULL;
    testrun(!sdp_verify_input(session, sdp));
    testrun(!ov_ice_session_process_answer_in(session, sdp));
    sdp->description->media.protocol = protocol;

    testrun(0 == first->remote.pass[0]);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);

    /* An attribute without key is passed over, an empty candidate and a
     * second end-of-candidates as well */

    ov_sdp_list *attr = sdp->description->attributes;
    testrun(attr);

    // (the last one: an attribute behind one without key is not found)
    while (ov_node_next(attr))
        attr = ov_node_next(attr);

    testrun(attr->key);
    testrun(0 == strcmp(attr->key, OV_ICE_STRING_END_OF_CANDIDATES));

    const char *key = attr->key;
    attr->key = NULL;

    testrun(ov_ice_session_process_answer_in(session, sdp));

    attr->key = key;
    sdp = ov_sdp_session_free(sdp);

    // the same as offer (which is changed to the answer: one of its own)
    sdp = sdp_of(savpf, NULL, SDP_MEDIA "a=candidate\r\n" SDP_END SDP_END,
                 NULL);
    testrun(sdp);

    attr = sdp->description->attributes;
    while (ov_node_next(attr))
        attr = ov_node_next(attr);

    key = attr->key;
    attr->key = NULL;

    /* An attribute without key is not written: the answer cannot be
     * persisted, and fails (it was taken, the SDP referred to memory of
     * the session and of the stack). The SDP is left as it was. */

    ov_ice_session *answer = ov_ice_session_create_answer(f.ice, sdp);
    testrun(NULL == answer);

    attr->key = key;
    testrun(sdp_is_clear(sdp));
    sdp = ov_sdp_session_free(sdp);

    // without it the same is answered
    sdp = sdp_of(savpf, NULL, SDP_MEDIA "a=candidate\r\n" SDP_END SDP_END,
                 NULL);
    testrun(sdp);
    answer = ov_ice_session_create_answer(f.ice, sdp);
    testrun(answer);
    testrun(0 == strcmp("abcd", answer->streams->remote.user));
    testrun(NULL == answer->streams->candidates.remote);
    answer = ov_ice_session_free(answer);
    sdp = ov_sdp_session_free(sdp);

    testrun(0 == strcmp("abcd", first->remote.user));
    testrun(0 == strcmp(SDP_PASS, first->remote.pass));
    testrun(0 == strcmp("abcd", second->remote.user));
    testrun(first->remote.gathered);
    testrun(!second->remote.gathered);
    testrun(NULL == first->candidates.remote);
    testrun(0 == first->remote.ssrc);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_start_checks(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *first = session->streams;
    ov_ice_stream *second = ov_node_next(first);

    /* Checks are started once each stream has the credentials of the
     * peer, by a session which runs */

    start_checks(NULL);

    start_checks(session);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);

    strcpy(first->remote.user, "abcd");
    start_checks(session);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);

    strcpy(first->remote.pass, SDP_PASS);
    start_checks(session);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);

    strcpy(second->remote.pass, SDP_PASS);
    start_checks(session);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);

    strcpy(second->remote.user, "abcd");

    session->state = OV_ICE_COMPLETED;
    start_checks(session);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(OV_ICE_COMPLETED == session->state);

    session->state = OV_ICE_RUNNING;
    start_checks(session);
    testrun(OV_TIMER_INVALID != session->timer.connectivity);
    testrun(OV_ICE_RUNNING == session->state);

    // started once
    uint32_t id = session->timer.connectivity;
    start_checks(session);
    testrun(id == session->timer.connectivity);

    /* A session which cannot set the timer of its drop is not marked as
     * one which is dropped */

    uint32_t (*set)(ov_event_loop *, uint64_t, void *,
                    bool (*)(uint32_t, void *)) = f.loop->timer.set;

    f.loop->timer.set = timer_set_fails;

    testrun(!ov_ice_session_drop_later(session));
    testrun(!session->drop_pending);
    testrun(OV_TIMER_INVALID == session->timer.drop);

    f.loop->timer.set = set;

    testrun(ov_ice_session_drop_later(session));
    testrun(session->drop_pending);
    testrun(OV_TIMER_INVALID != session->timer.drop);

    /* Something which is not the attribute cname, of the same length */

    uint32_t ssrc = 7;
    testrun(parse_ssrc_cname("1234 cnamX:name", &ssrc));
    testrun(7 == ssrc);
    testrun(parse_ssrc_cname("1234 cname:name", &ssrc));
    testrun(1234 == ssrc);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Each timer but the first one, which is the timeout of a session */
static uint32_t (*timer_set_real)(ov_event_loop *, uint64_t, void *,
                                  bool (*)(uint32_t, void *)) = NULL;

static uint32_t timer_set_once(ov_event_loop *self, uint64_t relative_usec,
                               void *data,
                               bool (*callback)(uint32_t id, void *data)) {

    self->timer.set = timer_set_fails;
    return timer_set_real(self, relative_usec, data, callback);
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_timers_lost(void) {

    /* The timers which start trickling and nomination could not be set: no
     * candidate was trickled and no pair nominated, until the session timed
     * out. */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_ice_config config = {.loop = loop};
    strcpy(config.dtls.cert, OV_TEST_CERT);
    strcpy(config.dtls.key, OV_TEST_CERT_KEY);

    ov_ice *ice = ov_ice_create(&config);
    testrun(ice);

    timer_set_real = loop->timer.set;
    loop->timer.set = timer_set_once;
    ov_ice_session *session = create_session(ice);
    testrun(session);
    testrun(OV_TIMER_INVALID == session->timer.trickling);
    testrun(OV_TIMER_INVALID == session->timer.nominate_timeout);
    testrun(ice->timer.sessions_lost);
    testrun(0 != ice->timer.lost_usec);
    testrun(!ov_ice_session_i_timers_ensure(session));
    loop->timer.set = timer_set_real;

    testrun(ov_ice_session_i_timers_ensure(NULL));
    testrun(ov_ice_session_i_timers_ensure(session));

    const uint32_t trickling = session->timer.trickling;
    const uint32_t nominate = session->timer.nominate_timeout;
    testrun(OV_TIMER_INVALID != trickling);
    testrun(OV_TIMER_INVALID != nominate);

    // set once
    testrun(ov_ice_session_i_timers_ensure(session));
    testrun(trickling == session->timer.trickling);
    testrun(nominate == session->timer.nominate_timeout);

    // not again once they were started
    loop->timer.unset(loop, trickling, NULL);
    loop->timer.unset(loop, nominate, NULL);
    session->timer.trickling = OV_TIMER_INVALID;
    session->timer.nominate_timeout = OV_TIMER_INVALID;
    session->trickling_started = true;
    session->nominate_started = true;
    testrun(ov_ice_session_i_timers_ensure(session));
    testrun(OV_TIMER_INVALID == session->timer.trickling);
    testrun(OV_TIMER_INVALID == session->timer.nominate_timeout);

    // not for one which is done, failed or about to be dropped
    session->trickling_started = false;
    session->nominate_started = false;
    session->state = OV_ICE_COMPLETED;
    testrun(ov_ice_session_i_timers_ensure(session));
    session->state = OV_ICE_FAILED;
    testrun(ov_ice_session_i_timers_ensure(session));
    session->state = OV_ICE_RUNNING;
    session->drop_pending = true;
    testrun(ov_ice_session_i_timers_ensure(session));
    session->drop_pending = false;
    testrun(OV_TIMER_INVALID == session->timer.trickling);
    testrun(OV_TIMER_INVALID == session->timer.nominate_timeout);

    ov_ice_session_free(session);
    testrun(NULL == ov_ice_free(ice));
    testrun(NULL == ov_event_loop_free(loop));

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
    testrun_test(test_ov_ice_session_create_offer);
    testrun_test(test_ov_ice_session_foundation);
    testrun_test(test_ov_ice_session_change_role);
    testrun_test(test_ov_ice_session_drop_later);
    testrun_test(test_ov_ice_session_create_answer);
    testrun_test(test_ov_ice_session_answer_session_attributes);
    testrun_test(test_ov_ice_session_answer_connections);
    testrun_test(test_ov_ice_session_sdp_not_persisted);
    testrun_test(test_ov_ice_session_streams_max);
    testrun_test(test_ov_ice_session_end_of_candidates_sdp);
    testrun_test(test_ov_ice_session_process_answer_in);
    testrun_test(test_ov_ice_session_answer_refused);
    testrun_test(test_ov_ice_session_change_tie_breaker);
    testrun_test(test_ov_ice_session_helpers);
    testrun_test(test_ov_ice_session_timeout);
    testrun_test(test_ov_ice_session_sdp_edges);
    testrun_test(test_ov_ice_session_start_checks);
    testrun_test(test_ov_ice_session_timers_lost);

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
