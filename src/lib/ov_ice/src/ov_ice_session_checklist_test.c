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
        @file           ov_ice_session_checklist_test.c
        @author         Markus

        @date           2026-12-10

        Tests of the checklists of an ICE session
        (ov_ice_session_checklist.c): foundations and the frozen
        algorithm, the connectivity checks which are sent, nomination, and
        the states of the session.

        ------------------------------------------------------------------------
*/
#include "ov_ice_session_checklist.c"
#include <ov_test/testrun.h>

#include "../include/ov_ice.h"
#include "../include/ov_stun_attributes_rfc5245.h"
#include "../include/ov_stun_attributes_rfc5389.h"
#include "../include/ov_stun_binding.h"
#include "../include/ov_stun_frame.h"
#include "../include/ov_stun_message_integrity.h"
#include "../include/ov_stun_username.h"
#include <arpa/inet.h>
#include <ov_base/ov_linked_list.h>
#include <ov_sdp/ov_sdp.h>

static const char *OFFER = "v=0\r\n"
                           "o=- 1 1 IN IP4 0.0.0.0\r\n"
                           "s=-\r\n"
                           "t=0 0\r\n"
                           "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
                           "a=rtpmap:100 opus/48000/2\r\n"
                           "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
                           "a=rtpmap:100 opus/48000/2\r\n";

#define TEST_ATTR_FRAMES 30

/*----------------------------------------------------------------------------*/

struct fixture {

    ov_event_loop *loop;
    ov_ice *ice;
    ov_ice_session *session;

    // the state callback of the session
    struct {
        int calls;
        ov_ice_state last;
    } state;
};

/*----------------------------------------------------------------------------*/

static void cb_state(void *userdata, const char *uuid, ov_ice_state state) {

    struct fixture *f = userdata;

    if (!f || !uuid)
        return;

    f->state.calls++;
    f->state.last = state;
}

/*----------------------------------------------------------------------------*/

static bool fixture_init(struct fixture *f) {

    /* An ICE core with one interface, and a session of two streams. Each
     * stream has one base with its host candidate, and the credential of
     * the peer. */

    memset(f, 0, sizeof(*f));

    f->loop = ov_event_loop_default(ov_event_loop_config_default());

    ov_ice_config config = {.loop = f->loop};
    strcpy(config.dtls.cert, OV_TEST_CERT);
    strcpy(config.dtls.key, OV_TEST_CERT_KEY);

    config.callbacks.userdata = f;
    config.callbacks.session.state = cb_state;

    f->ice = ov_ice_create(&config);

    if (!f->ice || !ov_ice_add_interface(f->ice, "127.0.0.1"))
        return false;

    ov_sdp_session *sdp = ov_sdp_parse(OFFER, strlen(OFFER));
    // of the test, not of the core
    f->session = ov_ice_session_create_offer(f->ice, sdp);
    ov_sdp_session_free(sdp);

    if (!f->session || (2 != ov_node_count(f->session->streams)))
        return false;

    for (ov_ice_stream *s = f->session->streams; s; s = ov_node_next(s)) {

        if (!s->bases || !s->candidates.local)
            return false;

        strcpy(s->remote.user, "peer");
        strcpy(s->remote.pass, "peer-password");
    }

    return (OV_TIMER_INVALID == f->session->timer.connectivity);
}

/*----------------------------------------------------------------------------*/

static bool fixture_clear(struct fixture *f) {

    f->session = ov_ice_session_free(f->session);
    f->ice = ov_ice_free(f->ice);
    f->loop = ov_event_loop_free(f->loop);
    return (NULL == f->ice) && (NULL == f->loop);
}

/*----------------------------------------------------------------------------*/

static ov_ice_candidate *remote_candidate(ov_ice_stream *stream, uint16_t port,
                                          uint32_t priority) {

    ov_ice_candidate *c = ov_ice_candidate_create(stream);

    if (!c)
        return NULL;

    c->type = OV_ICE_HOST;
    c->transport = UDP;
    c->component_id = 1;
    c->priority = priority;
    c->port = port;
    strcpy(c->addr, "127.0.0.1");
    strcpy((char *)c->foundation, "remote");

    ov_node_push((void **)&stream->candidates.remote, c);
    return c;
}

/*----------------------------------------------------------------------------*/

static ov_ice_candidate *local_candidate(ov_ice_stream *stream,
                                         const char *addr,
                                         const char *foundation) {

    /* Another local candidate at the base of the stream */

    ov_ice_base *base = stream->bases;
    ov_ice_candidate *c = ov_ice_candidate_create(stream);

    if (!c)
        return NULL;

    c->type = OV_ICE_HOST;
    c->transport = UDP;
    c->component_id = 1;
    c->base = base;
    c->port = base->local.data.port;
    c->gathering = OV_ICE_GATHERING_SUCCESS;
    c->priority = stream->candidates.local->priority - 1000;
    strcpy(c->addr, addr);
    strcpy((char *)c->foundation, foundation);

    ov_list_push(base->candidates, c);
    ov_node_push((void **)&stream->candidates.local, c);

    return c;
}

/*----------------------------------------------------------------------------*/

static ov_ice_pair *host_pair(ov_ice_stream *stream,
                              const ov_ice_candidate *remote) {

    // host candidate of the stream <-> remote
    return ov_ice_pair_create(stream, stream->candidates.local, remote);
}

/*----------------------------------------------------------------------------*/

static int test_socket(uint16_t *port) {

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in sa = {.sin_family = AF_INET};
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(fd, (struct sockaddr *)&sa, sizeof(sa));
    socklen_t len = sizeof(sa);
    getsockname(fd, (struct sockaddr *)&sa, &len);
    *port = ntohs(sa.sin_port);
    struct timeval tv = {.tv_usec = 300 * 1000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    return fd;
}

/*----------------------------------------------------------------------------*/

static bool nothing_received(int fd) {

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    return (-1 == recv(fd, in, sizeof(in), MSG_DONTWAIT));
}

/*----------------------------------------------------------------------------*/

static bool request_received(int fd, const ov_ice_pair *pair,
                             bool use_candidate) {

    /* The connectivity check of `pair` arrived at the socket of the peer:
     * a Binding request of the socket of the pair, with the credential of
     * the peer, the role of the session and the transaction the pair
     * waits for. */

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t *attr[TEST_ATTR_FRAMES] = {0};

    struct sockaddr_in from = {0};
    socklen_t len = sizeof(from);

    ov_ice_stream *stream = pair->stream;
    ov_ice_session *session = stream->session;

    ssize_t n = recvfrom(fd, in, sizeof(in), 0, (struct sockaddr *)&from, &len);

    if (n < 20)
        return false;

    if (!ov_stun_frame_is_valid(in, n) ||
        !ov_stun_frame_has_magic_cookie(in, n) ||
        !ov_stun_frame_class_is_request(in, n) ||
        (STUN_BINDING != ov_stun_frame_get_method(in, n)))
        return false;

    if (pair->local->base->local.data.port != ntohs(from.sin_port))
        return false;

    if (0 != memcmp(pair->transaction_id,
                    ov_stun_frame_get_transaction_id(in, n), 12))
        return false;

    if (pair != ov_ice_transaction_peek(session->ice, pair->transaction_id))
        return false;

    if (!ov_stun_frame_slice(in, n, attr, TEST_ATTR_FRAMES))
        return false;

    /* USERNAME: ufrag of the peer, then ours */

    char expect[OV_UDP_PAYLOAD_OCTETS] = {0};
    snprintf(expect, sizeof(expect), "%s:%s", stream->remote.user,
             stream->uuid);

    uint8_t *name = NULL;
    size_t name_len = 0;

    uint8_t *a =
        ov_stun_attributes_get_type(attr, TEST_ATTR_FRAMES, STUN_USERNAME);

    if (!a || !ov_stun_username_decode(a, n - (a - in), &name, &name_len))
        return false;

    if ((strlen(expect) != name_len) || (0 != memcmp(expect, name, name_len)))
        return false;

    /* PRIORITY: the one of a peer reflexive candidate of the base */

    uint32_t priority = 0;
    a = ov_stun_attributes_get_type(attr, TEST_ATTR_FRAMES, ICE_PRIORITY);

    if (!a || !ov_stun_ice_priority_decode(a, n - (a - in), &priority))
        return false;

    if (priority != ((110u << 24) | (pair->local->priority & 0x00FFFFFF)))
        return false;

    /* The role, with the tiebreaker */

    uint64_t tiebreaker = 0;

    uint8_t *controlling =
        ov_stun_attributes_get_type(attr, TEST_ATTR_FRAMES, ICE_CONTROLLING);
    uint8_t *controlled =
        ov_stun_attributes_get_type(attr, TEST_ATTR_FRAMES, ICE_CONTROLLED);

    if (session->controlling) {

        if (!controlling || controlled ||
            !ov_stun_ice_controlling_decode(
                controlling, n - (controlling - in), &tiebreaker))
            return false;

    } else {

        if (controlling || !controlled ||
            !ov_stun_ice_controlled_decode(controlled, n - (controlled - in),
                                           &tiebreaker))
            return false;
    }

    if (tiebreaker != session->tiebreaker)
        return false;

    bool nominates = (NULL != ov_stun_attributes_get_type(
                                  attr, TEST_ATTR_FRAMES, ICE_USE_CANDIDATE));

    if (nominates != use_candidate)
        return false;

    /* Signed with the password of the peer */

    return ov_stun_check_message_integrity(in, n, attr, TEST_ATTR_FRAMES,
                                           (uint8_t *)stream->remote.pass,
                                           strlen(stream->remote.pass), true);
}

/*----------------------------------------------------------------------------*/

static void timer_stop(struct fixture *f) {

    /* No check is on its way: the next ov_ice_session_checklists_run sends
     * one */

    if (OV_TIMER_INVALID == f->session->timer.connectivity)
        return;

    f->loop->timer.unset(f->loop, f->session->timer.connectivity, NULL);
    f->session->timer.connectivity = OV_TIMER_INVALID;
}

/*----------------------------------------------------------------------------*/

static bool timer_fire(struct fixture *f, ov_ice_stream *stream) {

    /* What the loop does once the pace of the checks is over, without the
     * time it takes */

    uint32_t id = f->session->timer.connectivity;

    if (OV_TIMER_INVALID == id)
        return false;

    f->loop->timer.unset(f->loop, id, NULL);

    return connectivity_check_send_next(id, stream);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_have_same_foundation(void) {

    ov_ice_candidate a = {.type = OV_ICE_HOST, .transport = UDP};
    ov_ice_candidate b = {.type = OV_ICE_HOST, .transport = UDP};
    strcpy(a.addr, "192.168.1.1");
    strcpy(b.addr, "192.168.1.1");

    /* Same type, address and transport, no server */

    testrun(have_same_foundation(&a, &b));
    testrun(have_same_foundation(&b, &a));
    testrun(have_same_foundation(&a, &a));

    // ports and components do not matter
    a.port = 1000;
    b.port = 2000;
    b.component_id = 2;
    testrun(have_same_foundation(&a, &b));

    b.type = OV_ICE_SERVER_REFLEXIVE;
    testrun(!have_same_foundation(&a, &b));
    testrun(!have_same_foundation(&b, &a));
    b.type = OV_ICE_HOST;

    b.transport = TCP;
    testrun(!have_same_foundation(&a, &b));
    testrun(!have_same_foundation(&b, &a));
    b.transport = UDP;

    strcpy(b.addr, "192.168.1.2");
    testrun(!have_same_foundation(&a, &b));
    testrun(!have_same_foundation(&b, &a));
    strcpy(b.addr, "192.168.1.1");

    testrun(have_same_foundation(&a, &b));

    /* With servers: the same one */

    a.type = OV_ICE_SERVER_REFLEXIVE;
    b.type = OV_ICE_SERVER_REFLEXIVE;
    a.server.type = OV_ICE_STUN_SERVER;
    b.server.type = OV_ICE_STUN_SERVER;
    strcpy(a.server.socket.host, "10.0.0.1");

    // one with, one without
    testrun(!have_same_foundation(&a, &b));
    testrun(!have_same_foundation(&b, &a));

    strcpy(b.server.socket.host, "10.0.0.1");
    testrun(have_same_foundation(&a, &b));
    testrun(have_same_foundation(&b, &a));

    strcpy(b.server.socket.host, "10.0.0.2");
    testrun(!have_same_foundation(&a, &b));
    testrun(!have_same_foundation(&b, &a));

    // STUN and TURN at the same host
    strcpy(b.server.socket.host, "10.0.0.1");
    b.server.type = OV_ICE_TURN_SERVER;
    testrun(!have_same_foundation(&a, &b));
    testrun(!have_same_foundation(&b, &a));

    a.server.type = OV_ICE_TURN_SERVER;
    testrun(have_same_foundation(&a, &b));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_set_foundation(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;
    ov_ice_stream *second = ov_node_next(stream);

    ov_ice_candidate *host = stream->candidates.local;

    testrun(!ov_ice_session_set_foundation(NULL, NULL));
    testrun(!ov_ice_session_set_foundation(f.session, NULL));
    testrun(!ov_ice_session_set_foundation(NULL, host));

    /* The host candidates of the streams are at the same address: one
     * foundation */

    testrun(0 != host->foundation[0]);
    testrun(32 == strlen((char *)host->foundation));
    testrun(0 == memcmp(host->foundation, second->candidates.local->foundation,
                        sizeof(host->foundation)));

    /* A candidate like them takes it, in whatever stream */

    ov_ice_candidate *same = local_candidate(second, "127.0.0.1", "");
    testrun(same);
    testrun(0 == same->foundation[0]);

    testrun(ov_ice_session_set_foundation(f.session, same));
    testrun(0 == memcmp(host->foundation, same->foundation,
                        sizeof(host->foundation)));

    // it stays with it
    testrun(ov_ice_session_set_foundation(f.session, same));
    testrun(0 == memcmp(host->foundation, same->foundation,
                        sizeof(host->foundation)));

    /* Another address: a foundation of its own */

    ov_ice_candidate *other = local_candidate(stream, "127.0.0.2", "");
    testrun(other);

    testrun(ov_ice_session_set_foundation(f.session, other));
    testrun(32 == strlen((char *)other->foundation));
    testrun(0 != memcmp(host->foundation, other->foundation,
                        sizeof(host->foundation)));

    /* Another type at the address of the hosts */

    ov_ice_candidate *reflexive = local_candidate(stream, "127.0.0.1", "");
    testrun(reflexive);
    reflexive->type = OV_ICE_SERVER_REFLEXIVE;

    testrun(ov_ice_session_set_foundation(f.session, reflexive));
    testrun(32 == strlen((char *)reflexive->foundation));
    testrun(0 != memcmp(host->foundation, reflexive->foundation,
                        sizeof(host->foundation)));
    testrun(0 != memcmp(other->foundation, reflexive->foundation,
                        sizeof(host->foundation)));

    /* A candidate like one which has no foundation yet: a new one, not
     * the empty one */

    ov_ice_candidate *first = local_candidate(stream, "127.0.0.3", "");
    ov_ice_candidate *next = local_candidate(second, "127.0.0.3", "");
    testrun(first && next);

    testrun(ov_ice_session_set_foundation(f.session, next));
    testrun(32 == strlen((char *)next->foundation));
    testrun(0 == first->foundation[0]);

    testrun(ov_ice_session_set_foundation(f.session, first));
    testrun(0 == memcmp(first->foundation, next->foundation,
                        sizeof(first->foundation)));

    /* A candidate which is in no list of the session */

    ov_ice_candidate out = {.type = OV_ICE_HOST, .transport = UDP};
    strcpy(out.addr, "127.0.0.2");

    testrun(ov_ice_session_set_foundation(f.session, &out));
    testrun(0 == memcmp(other->foundation, out.foundation,
                        sizeof(out.foundation)));

    strcpy(out.addr, "127.0.0.9");
    memset(out.foundation, 0, sizeof(out.foundation));
    testrun(ov_ice_session_set_foundation(f.session, &out));
    testrun(32 == strlen((char *)out.foundation));
    testrun(0 !=
            memcmp(other->foundation, out.foundation, sizeof(out.foundation)));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_set_state_on_foundation(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;
    ov_ice_stream *second = ov_node_next(stream);

    ov_ice_candidate *r1 = remote_candidate(stream, 40001, 100);
    ov_ice_candidate *r2 = remote_candidate(stream, 40002, 200);
    testrun(r1 && r2);

    ov_ice_pair *a = host_pair(stream, r1);
    testrun(a);
    testrun(OV_ICE_PAIR_FROZEN == a->state);

    testrun(!ov_ice_session_set_state_on_foundation(NULL, NULL));
    testrun(!ov_ice_session_set_state_on_foundation(f.session, NULL));
    testrun(!ov_ice_session_set_state_on_foundation(NULL, a));
    testrun(OV_ICE_PAIR_FROZEN == a->state);

    /* The only pair of its foundation: to be checked */

    testrun(ov_ice_session_set_state_on_foundation(f.session, a));
    testrun(OV_ICE_PAIR_WAITING == a->state);

    /* A foundation which is checked right now: frozen until that check
     * succeeds */

    ov_ice_pair *b = host_pair(stream, r2);
    testrun(b);

    ov_ice_pair_state active[] = {OV_ICE_PAIR_WAITING, OV_ICE_PAIR_PROGRESS,
                                  OV_ICE_PAIR_FROZEN, OV_ICE_PAIR_FAILED};

    for (size_t i = 0; i < sizeof(active) / sizeof(active[0]); i++) {

        a->state = active[i];
        b->state = OV_ICE_PAIR_FROZEN;

        testrun(ov_ice_session_set_state_on_foundation(f.session, b));
        testrun(OV_ICE_PAIR_FROZEN == b->state);
        testrun(active[i] == a->state);
    }

    a->state = OV_ICE_PAIR_SUCCESS;
    testrun(ov_ice_session_set_state_on_foundation(f.session, b));
    testrun(OV_ICE_PAIR_WAITING == b->state);
    testrun(OV_ICE_PAIR_SUCCESS == a->state);

    /* The pairs of all streams of the session count: the host candidates
     * of both streams have the same foundation */

    ov_ice_candidate *r3 = remote_candidate(second, 40003, 100);
    testrun(r3);

    ov_ice_pair *c = host_pair(second, r3);
    testrun(c);
    testrun(c->local != a->local);

    a->state = OV_ICE_PAIR_PROGRESS;
    b->state = OV_ICE_PAIR_WAITING;

    testrun(ov_ice_session_set_state_on_foundation(f.session, c));
    testrun(OV_ICE_PAIR_FROZEN == c->state);

    b->state = OV_ICE_PAIR_SUCCESS;

    testrun(ov_ice_session_set_state_on_foundation(f.session, c));
    testrun(OV_ICE_PAIR_WAITING == c->state);

    /* Pairs of another foundation do not matter */

    ov_ice_candidate *other = local_candidate(stream, "127.0.0.2", "other");
    testrun(other);

    ov_ice_pair *d = ov_ice_pair_create(stream, other, r1);
    testrun(d);
    testrun(OV_ICE_PAIR_FROZEN == d->state);

    a->state = OV_ICE_PAIR_PROGRESS;
    b->state = OV_ICE_PAIR_PROGRESS;
    c->state = OV_ICE_PAIR_PROGRESS;

    testrun(ov_ice_session_set_state_on_foundation(f.session, d));
    testrun(OV_ICE_PAIR_WAITING == d->state);

    // and the other way round
    d->state = OV_ICE_PAIR_SUCCESS;
    c->state = OV_ICE_PAIR_FROZEN;
    testrun(ov_ice_session_set_state_on_foundation(f.session, c));
    testrun(OV_ICE_PAIR_FROZEN == c->state);

    // the remote foundation counts as well
    strcpy((char *)r3->foundation, "another");
    testrun(ov_ice_session_set_state_on_foundation(f.session, c));
    testrun(OV_ICE_PAIR_WAITING == c->state);
    strcpy((char *)r3->foundation, "remote");

    /* A pair which is not frozen is set to waiting the same way */

    a->state = OV_ICE_PAIR_SUCCESS;
    c->state = OV_ICE_PAIR_FAILED;
    testrun(ov_ice_session_set_state_on_foundation(f.session, c));
    testrun(OV_ICE_PAIR_WAITING == c->state);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_unfreeze_foundation(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;
    ov_ice_stream *second = ov_node_next(stream);

    ov_ice_candidate *host = stream->candidates.local;
    ov_ice_candidate *other = local_candidate(stream, "127.0.0.2", "other");
    testrun(other);

    ov_ice_candidate *r1 = remote_candidate(stream, 40001, 100);
    ov_ice_candidate *r2 = remote_candidate(stream, 40002, 200);
    ov_ice_candidate *r3 = remote_candidate(second, 40003, 100);
    ov_ice_candidate *r4 = remote_candidate(second, 40004, 200);
    testrun(r1 && r2 && r3 && r4);

    ov_ice_pair *a = host_pair(stream, r1);
    ov_ice_pair *b = host_pair(stream, r2);
    ov_ice_pair *c = host_pair(second, r3);
    ov_ice_pair *d = host_pair(second, r4);
    ov_ice_pair *e = ov_ice_pair_create(stream, other, r1);
    testrun(a && b && c && d && e);

    testrun(!ov_ice_session_unfreeze_foundation(NULL, NULL));
    testrun(!ov_ice_session_unfreeze_foundation(f.session, NULL));
    testrun(!ov_ice_session_unfreeze_foundation(NULL, host->foundation));

    testrun(OV_ICE_PAIR_FROZEN == a->state);
    testrun(OV_ICE_PAIR_FROZEN == e->state);

    /* A foundation nobody has */

    uint8_t unknown[33] = "unknown";
    testrun(ov_ice_session_unfreeze_foundation(f.session, unknown));

    testrun(OV_ICE_PAIR_FROZEN == a->state);
    testrun(OV_ICE_PAIR_FROZEN == b->state);
    testrun(OV_ICE_PAIR_FROZEN == c->state);
    testrun(OV_ICE_PAIR_FROZEN == d->state);
    testrun(OV_ICE_PAIR_FROZEN == e->state);

    /* The frozen pairs of the foundation, in each stream. No other state
     * is changed. */

    b->state = OV_ICE_PAIR_FAILED;
    d->state = OV_ICE_PAIR_SUCCESS;

    testrun(ov_ice_session_unfreeze_foundation(f.session, host->foundation));

    testrun(OV_ICE_PAIR_WAITING == a->state);
    testrun(OV_ICE_PAIR_FAILED == b->state);
    testrun(OV_ICE_PAIR_WAITING == c->state);
    testrun(OV_ICE_PAIR_SUCCESS == d->state);
    testrun(OV_ICE_PAIR_FROZEN == e->state);

    a->state = OV_ICE_PAIR_PROGRESS;

    testrun(ov_ice_session_unfreeze_foundation(f.session, other->foundation));

    testrun(OV_ICE_PAIR_PROGRESS == a->state);
    testrun(OV_ICE_PAIR_FAILED == b->state);
    testrun(OV_ICE_PAIR_WAITING == c->state);
    testrun(OV_ICE_PAIR_SUCCESS == d->state);
    testrun(OV_ICE_PAIR_WAITING == e->state);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_unfreeze(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;
    ov_ice_stream *second = ov_node_next(stream);

    testrun(!session_unfreeze(NULL));

    // no pairs at all
    testrun(session_unfreeze(f.session));

    ov_ice_candidate *other = local_candidate(stream, "127.0.0.2", "other");
    testrun(other);

    ov_ice_candidate *r1 = remote_candidate(stream, 40001, 100);
    ov_ice_candidate *r2 = remote_candidate(stream, 40002, 200);
    ov_ice_candidate *r3 = remote_candidate(second, 40003, 100);
    testrun(r1 && r2 && r3);

    ov_ice_pair *a = host_pair(stream, r1);
    ov_ice_pair *b = host_pair(stream, r2);
    ov_ice_pair *c = ov_ice_pair_create(stream, other, r1);
    ov_ice_pair *d = ov_ice_pair_create(stream, other, r2);
    ov_ice_pair *e = host_pair(second, r3);
    testrun(a && b && c && d && e);

    testrun(ov_ice_stream_order(stream));

    // in order of the priority: the remote one decides here
    testrun(b == stream->pairs);
    testrun(d == ov_node_next(b));
    testrun(a == ov_node_next(d));
    testrun(c == ov_node_next(a));

    /* Of each foundation of the first stream the pair with the highest
     * priority is to be checked, the others stay frozen */

    testrun(session_unfreeze(f.session));

    testrun(OV_ICE_PAIR_WAITING == b->state);
    testrun(OV_ICE_PAIR_WAITING == d->state);
    testrun(OV_ICE_PAIR_FROZEN == a->state);
    testrun(OV_ICE_PAIR_FROZEN == c->state);

    // the checks of the other streams start once these succeeded
    testrun(OV_ICE_PAIR_FROZEN == e->state);

    /* Again: nothing else */

    testrun(session_unfreeze(f.session));

    testrun(OV_ICE_PAIR_WAITING == b->state);
    testrun(OV_ICE_PAIR_WAITING == d->state);
    testrun(OV_ICE_PAIR_FROZEN == a->state);
    testrun(OV_ICE_PAIR_FROZEN == c->state);
    testrun(OV_ICE_PAIR_FROZEN == e->state);

    /* The first pair of a foundation failed: the next one is checked, the
     * one of the other stream waits for it */

    b->state = OV_ICE_PAIR_FAILED;
    d->state = OV_ICE_PAIR_PROGRESS;

    testrun(session_unfreeze(f.session));

    testrun(OV_ICE_PAIR_FAILED == b->state);
    testrun(OV_ICE_PAIR_PROGRESS == d->state);
    testrun(OV_ICE_PAIR_WAITING == a->state);
    testrun(OV_ICE_PAIR_FROZEN == c->state);
    testrun(OV_ICE_PAIR_FROZEN == e->state);

    // ... until that one failed, too
    a->state = OV_ICE_PAIR_FAILED;
    testrun(session_unfreeze(f.session));
    testrun(OV_ICE_PAIR_WAITING == e->state);
    testrun(OV_ICE_PAIR_FROZEN == c->state);

    /* A session without streams */

    ov_ice_stream *streams = f.session->streams;
    f.session->streams = NULL;
    testrun(session_unfreeze(f.session));
    f.session->streams = streams;

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_checklists_run(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *stream = session->streams;

    uint16_t port = 0;
    int peer = test_socket(&port);

    ov_ice_candidate *r1 = remote_candidate(stream, port, 100);
    testrun(r1);

    ov_ice_pair *a = host_pair(stream, r1);
    testrun(a);

    testrun(!ov_ice_session_checklists_run(NULL));

    /* A session in error: failed, and nothing is sent */

    session->state = OV_ICE_ERROR;
    testrun(!ov_ice_session_checklists_run(session));
    testrun(OV_ICE_FAILED == session->state);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(OV_ICE_PAIR_FROZEN == a->state);
    testrun(nothing_received(peer));

    /* A session which is completed: nothing to check */

    session->state = OV_ICE_COMPLETED;
    testrun(ov_ice_session_checklists_run(session));
    testrun(OV_ICE_COMPLETED == session->state);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(OV_ICE_PAIR_FROZEN == a->state);
    testrun(nothing_received(peer));

    /* A session without streams: nothing to check, and the state stays */

    ov_ice_stream *streams = session->streams;
    session->streams = NULL;
    session->state = OV_ICE_INIT;

    testrun(ov_ice_session_checklists_run(session));
    testrun(OV_ICE_INIT == session->state);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);

    session->streams = streams;
    testrun(OV_ICE_PAIR_FROZEN == a->state);
    testrun(nothing_received(peer));

    /* INIT, RUNNING and FAILED: the checks run. The first pair is taken
     * out of the frozen state and checked, the next check is scheduled. */

    ov_ice_state states[] = {OV_ICE_INIT, OV_ICE_RUNNING, OV_ICE_FAILED};

    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i++) {

        session->state = states[i];
        a->state = OV_ICE_PAIR_FROZEN;
        a->progress_count = 0;

        testrun(ov_ice_session_checklists_run(session));
        testrun(OV_ICE_RUNNING == session->state);
        testrun(OV_TIMER_INVALID != session->timer.connectivity);
        testrun(OV_ICE_PAIR_PROGRESS == a->state);
        testrun(1 == a->progress_count);
        testrun(request_received(peer, a, false));
        testrun(nothing_received(peer));

        /* While the next check is scheduled nothing is sent in between */

        uint32_t timer = session->timer.connectivity;

        testrun(ov_ice_session_checklists_run(session));
        testrun(timer == session->timer.connectivity);
        testrun(1 == a->progress_count);
        testrun(nothing_received(peer));

        timer_stop(&f);
    }

    /* No pairs at all: the next look at the lists is scheduled */

    a = ov_ice_pair_free(a);
    testrun(NULL == stream->pairs);

    session->state = OV_ICE_INIT;
    testrun(ov_ice_session_checklists_run(session));
    testrun(OV_ICE_RUNNING == session->state);
    testrun(OV_TIMER_INVALID != session->timer.connectivity);
    testrun(nothing_received(peer));

    close(peer);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A check of a pair which succeeded before is lost, and several pairs wait
 * for an answer */
int test_checks_repeated(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *stream = session->streams;

    uint16_t port = 0;
    uint16_t port2 = 0;
    int peer = test_socket(&port);
    int peer2 = test_socket(&port2);

    ov_ice_pair *a = host_pair(stream, remote_candidate(stream, port, 100));
    ov_ice_pair *b = host_pair(stream, remote_candidate(stream, port2, 90));
    testrun(a && b);

    // answered: not checked again
    a->state = OV_ICE_PAIR_SUCCESS;
    a->progress_count = 0;
    b->state = OV_ICE_PAIR_FAILED;

    testrun(ov_ice_session_checklists_run(session));
    testrun(nothing_received(peer));

    // the next one is lost: repeated, but not at once
    testrun(ov_ice_pair_send_stun_binding_request(a));
    testrun(request_received(peer, a, false));
    testrun(OV_ICE_PAIR_SUCCESS == a->state);
    testrun(1 == a->progress_count);

    testrun(timer_fire(&f, stream));
    testrun(nothing_received(peer));

    a->last_check_usec -= RETRANSMIT_USECS;
    testrun(timer_fire(&f, stream));
    testrun(request_received(peer, a, false));
    testrun(2 == a->progress_count);

    // also the one which nominates
    session->controlling = true;
    a->nominated = true;
    a->last_check_usec -= RETRANSMIT_USECS;
    testrun(timer_fire(&f, stream));
    testrun(request_received(peer, a, true));

    // the nomination is not answered: another valid pair is nominated
    ov_ice_pair *c = host_pair(stream, remote_candidate(stream, port2, 80));
    testrun(c);
    c->state = OV_ICE_PAIR_SUCCESS;
    c->success_count = 5;
    a->success_count = 5;
    testrun(ov_list_push(stream->valid, a));
    testrun(ov_list_push(stream->valid, c));
    stream->local.gathered = true;
    session->nominate_started = true;

    a->progress_count = NOMINATION_CHECKS_MAX - 1;
    a->last_check_usec -= RETRANSMIT_USECS;
    testrun(timer_fire(&f, stream));
    testrun(request_received(peer, a, true));
    testrun(a->nominated && !c->nominated);

    a->last_check_usec -= RETRANSMIT_USECS;
    testrun(timer_fire(&f, stream));
    testrun(!a->nominated && c->nominated);
    testrun(0 == a->success_count);
    testrun(request_received(peer, a, false));
    testrun(timer_fire(&f, stream));
    testrun(request_received(peer2, c, true));

    // one which is selected is left to follow_check()
    stream->selected = c;
    c->progress_count = NOMINATION_CHECKS_MAX + 1;
    c->last_check_usec -= RETRANSMIT_USECS;
    testrun(timer_fire(&f, stream));
    testrun(c->nominated);
    testrun(request_received(peer2, c, true));
    stream->selected = NULL;

    ov_list_clear(stream->valid);
    c = ov_ice_pair_free(c);
    testrun(nothing_received(peer) && nothing_received(peer2));

    // each pair in progress has its turn
    a->state = OV_ICE_PAIR_PROGRESS;
    a->nominated = false;
    a->progress_count = 1;
    b->state = OV_ICE_PAIR_PROGRESS;
    b->progress_count = 1;
    b->last_check_usec = a->last_check_usec - 1;

    for (int i = 0; i < 3; i++) {

        testrun(timer_fire(&f, stream));
        testrun(request_received(peer2, b, false));
        testrun(nothing_received(peer));
        usleep(10);

        testrun(timer_fire(&f, stream));
        testrun(request_received(peer, a, false));
        testrun(nothing_received(peer2));
        usleep(10);
    }

    // one whose checks could not be sent leaves its turn to the others
    a->send.errors = 5;
    a->send.not_before_usec = UINT64_MAX;

    for (int i = 0; i < 3; i++) {

        testrun(timer_fire(&f, stream));
        testrun(request_received(peer2, b, false));
        testrun(nothing_received(peer));
    }

    // until it is due
    a->send.not_before_usec = 1;
    testrun(timer_fire(&f, stream));
    testrun(request_received(peer, a, false));
    testrun(0 == a->send.errors);
    testrun(0 == a->send.not_before_usec);

    close(peer);
    close(peer2);
    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_checks_prflx_unanswered(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *stream = session->streams;

    uint16_t port = 0;
    int peer = test_socket(&port);

    ov_ice_candidate *remote = remote_candidate(stream, port, 100);
    testrun(remote);
    remote->type = OV_ICE_PEER_REFLEXIVE;

    ov_ice_pair *a = host_pair(stream, remote);
    testrun(a);

    /* A peer reflexive pair (of a request whose source may be spoofed)
     * whose check is never answered: sent once more, then failed, not
     * retransmitted up to 100 times */
    a->state = OV_ICE_PAIR_WAITING;
    testrun(ov_ice_session_checklists_run(session));
    testrun(request_received(peer, a, false));
    testrun(OV_ICE_PAIR_PROGRESS == a->state);
    testrun(1 == a->progress_count);

    testrun(timer_fire(&f, stream));
    testrun(request_received(peer, a, false));
    testrun(2 == a->progress_count);

    for (int i = 0; i < 5; i++) {
        testrun(timer_fire(&f, stream));
        testrun(nothing_received(peer));
    }
    testrun(OV_ICE_PAIR_FAILED == a->state);
    testrun(2 == a->progress_count);

    /* A request of the peer triggers a check again */
    testrun(ov_list_queue_push(stream->trigger, a));
    a->state = OV_ICE_PAIR_WAITING;
    testrun(timer_fire(&f, stream));
    testrun(request_received(peer, a, false));

    /* Answered once: retransmitted as any other pair */
    a->success_count = 1;
    a->state = OV_ICE_PAIR_PROGRESS;
    a->progress_count = 2;
    testrun(timer_fire(&f, stream));
    testrun(request_received(peer, a, false));
    testrun(OV_ICE_PAIR_PROGRESS == a->state);
    testrun(3 == a->progress_count);

    /* A host pair never answered: retransmitted */
    a->success_count = 0;
    remote->type = OV_ICE_HOST;
    testrun(timer_fire(&f, stream));
    testrun(request_received(peer, a, false));
    testrun(4 == a->progress_count);

    close(peer);
    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_checklists_order(void) {

    /* The checks of a stream in the order they are sent */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *stream = session->streams;
    ov_ice_stream *second = ov_node_next(stream);

    uint16_t port1 = 0;
    uint16_t port2 = 0;
    uint16_t port3 = 0;
    int peer1 = test_socket(&port1);
    int peer2 = test_socket(&port2);
    int peer3 = test_socket(&port3);

    ov_ice_candidate *r1 = remote_candidate(stream, port1, 100);
    ov_ice_candidate *r2 = remote_candidate(stream, port2, 200);
    ov_ice_candidate *r3 = remote_candidate(second, port3, 100);
    testrun(r1 && r2 && r3);

    ov_ice_pair *a = host_pair(stream, r1);
    ov_ice_pair *b = host_pair(stream, r2);
    ov_ice_pair *c = host_pair(second, r3);
    testrun(a && b && c);

    testrun(a->priority < b->priority);
    testrun(ov_ice_stream_order(stream));
    testrun(b == stream->pairs);
    testrun(a == ov_node_next(b));

    /* The pair with the highest priority first. The other one has the
     * same foundation and stays frozen. */

    testrun(ov_ice_session_checklists_run(session));

    testrun(OV_ICE_PAIR_PROGRESS == b->state);
    testrun(OV_ICE_PAIR_FROZEN == a->state);
    testrun(OV_ICE_PAIR_FROZEN == c->state);
    testrun(1 == b->progress_count);
    testrun(0 == a->progress_count);
    testrun(request_received(peer2, b, false));
    testrun(nothing_received(peer1));
    testrun(nothing_received(peer3));

    /* The pace is over and nobody waits: the check in progress is sent
     * again, as a new transaction */

    uint8_t tid[13] = {0};
    memcpy(tid, b->transaction_id, 12);

    testrun(timer_fire(&f, stream));

    testrun(OV_TIMER_INVALID != session->timer.connectivity);
    testrun(OV_ICE_PAIR_PROGRESS == b->state);
    testrun(2 == b->progress_count);
    testrun(0 != memcmp(tid, b->transaction_id, 12));
    testrun(request_received(peer2, b, false));
    testrun(nothing_received(peer1));

    /* A pair which waits is checked before one in progress is repeated */

    testrun(ov_ice_session_unfreeze_foundation(session, a->local->foundation));
    testrun(OV_ICE_PAIR_WAITING == a->state);
    testrun(OV_ICE_PAIR_WAITING == c->state);

    testrun(timer_fire(&f, stream));

    testrun(OV_ICE_PAIR_PROGRESS == a->state);
    testrun(OV_ICE_PAIR_PROGRESS == b->state);
    testrun(1 == a->progress_count);
    testrun(2 == b->progress_count);
    testrun(request_received(peer1, a, false));
    testrun(nothing_received(peer2));
    testrun(nothing_received(peer3));

    /* The first one in progress, in order of the priority */

    testrun(timer_fire(&f, stream));

    testrun(3 == b->progress_count);
    testrun(1 == a->progress_count);
    testrun(request_received(peer2, b, false));
    testrun(nothing_received(peer1));
    testrun(nothing_received(peer3));

    /* Checks which succeeded or failed are not repeated: with nothing to
     * do for the first stream the next one is checked */

    a->state = OV_ICE_PAIR_SUCCESS;
    b->state = OV_ICE_PAIR_FAILED;

    testrun(timer_fire(&f, stream));

    testrun(OV_ICE_PAIR_SUCCESS == a->state);
    testrun(OV_ICE_PAIR_FAILED == b->state);
    testrun(1 == a->progress_count);
    testrun(3 == b->progress_count);
    testrun(OV_ICE_PAIR_PROGRESS == c->state);
    testrun(1 == c->progress_count);
    testrun(request_received(peer3, c, false));
    testrun(nothing_received(peer1));
    testrun(nothing_received(peer2));
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    /* A stream which does not run any longer is left out */

    a->state = OV_ICE_PAIR_WAITING;
    c->state = OV_ICE_PAIR_WAITING;
    stream->state = OV_ICE_COMPLETED;

    testrun(timer_fire(&f, stream));

    testrun(OV_ICE_PAIR_WAITING == a->state);
    testrun(OV_ICE_PAIR_PROGRESS == c->state);
    testrun(request_received(peer3, c, false));
    testrun(nothing_received(peer1));

    stream->state = OV_ICE_FAILED;
    c->state = OV_ICE_PAIR_WAITING;

    testrun(timer_fire(&f, stream));

    testrun(OV_ICE_PAIR_WAITING == a->state);
    testrun(OV_ICE_PAIR_PROGRESS == c->state);
    testrun(request_received(peer3, c, false));
    testrun(nothing_received(peer1));

    /* Nothing to check at all: the lists are looked at again later */

    second->state = OV_ICE_COMPLETED;

    testrun(timer_fire(&f, stream));

    testrun(OV_TIMER_INVALID != session->timer.connectivity);
    testrun(OV_ICE_PAIR_WAITING == a->state);
    testrun(OV_ICE_PAIR_PROGRESS == c->state);
    testrun(nothing_received(peer1));
    testrun(nothing_received(peer2));
    testrun(nothing_received(peer3));

    // the session itself is not changed by that
    testrun(OV_ICE_RUNNING == session->state);

    close(peer1);
    close(peer2);
    close(peer3);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_checklists_triggered(void) {

    /* Triggered checks are sent before the ordinary ones, in the order
     * they were triggered */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *stream = session->streams;

    uint16_t port1 = 0;
    uint16_t port2 = 0;
    uint16_t port3 = 0;
    int peer1 = test_socket(&port1);
    int peer2 = test_socket(&port2);
    int peer3 = test_socket(&port3);

    ov_ice_candidate *r1 = remote_candidate(stream, port1, 100);
    ov_ice_candidate *r2 = remote_candidate(stream, port2, 200);
    ov_ice_candidate *r3 = remote_candidate(stream, port3, 300);
    testrun(r1 && r2 && r3);

    ov_ice_pair *a = host_pair(stream, r1);
    ov_ice_pair *b = host_pair(stream, r2);
    ov_ice_pair *c = host_pair(stream, r3);
    testrun(a && b && c);

    testrun(ov_ice_stream_order(stream));
    testrun(c == stream->pairs);

    c->state = OV_ICE_PAIR_WAITING;
    b->state = OV_ICE_PAIR_FAILED;
    a->state = OV_ICE_PAIR_FROZEN;

    testrun(ov_list_queue_push(stream->trigger, a));
    testrun(ov_list_queue_push(stream->trigger, b));

    testrun(ov_ice_session_checklists_run(session));

    testrun(1 == ov_list_count(stream->trigger));
    testrun(0 == ov_list_get_pos(stream->trigger, a));
    testrun(OV_ICE_PAIR_PROGRESS == a->state);
    testrun(OV_ICE_PAIR_FAILED == b->state);
    testrun(OV_ICE_PAIR_WAITING == c->state);
    testrun(request_received(peer1, a, false));
    testrun(nothing_received(peer2));
    testrun(nothing_received(peer3));

    // whatever its state was
    testrun(timer_fire(&f, stream));

    testrun(ov_list_is_empty(stream->trigger));
    testrun(OV_ICE_PAIR_PROGRESS == a->state);
    testrun(OV_ICE_PAIR_PROGRESS == b->state);
    testrun(OV_ICE_PAIR_WAITING == c->state);
    testrun(request_received(peer2, b, false));
    testrun(nothing_received(peer1));
    testrun(nothing_received(peer3));

    /* Nothing triggered: the ordinary checks again */

    testrun(timer_fire(&f, stream));

    testrun(OV_ICE_PAIR_PROGRESS == c->state);
    testrun(request_received(peer3, c, false));
    testrun(nothing_received(peer1));
    testrun(nothing_received(peer2));

    /* The check of a pair which succeeded is triggered again (to count
     * its answers): it stays what it is */

    c->state = OV_ICE_PAIR_SUCCESS;
    testrun(ov_list_queue_push(stream->trigger, c));

    testrun(timer_fire(&f, stream));

    testrun(ov_list_is_empty(stream->trigger));
    testrun(OV_ICE_PAIR_SUCCESS == c->state);
    testrun(2 == c->progress_count);
    testrun(request_received(peer3, c, false));

    close(peer1);
    close(peer2);
    close(peer3);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_checklists_failures(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *stream = session->streams;
    ov_ice_stream *second = ov_node_next(stream);

    uint16_t port1 = 0;
    uint16_t port2 = 0;
    int peer1 = test_socket(&port1);
    int peer2 = test_socket(&port2);

    ov_ice_candidate *r1 = remote_candidate(stream, port1, 100);
    ov_ice_candidate *r2 = remote_candidate(stream, port2, 200);
    testrun(r1 && r2);

    ov_ice_pair *a = host_pair(stream, r1);
    ov_ice_pair *b = host_pair(stream, r2);
    testrun(a && b);

    testrun(ov_ice_stream_order(stream));
    testrun(b == stream->pairs);

    /* A check which cannot be sent: the pair failed, the next one is
     * checked right away. Nobody waits for an answer for the failed one. */

    a->state = OV_ICE_PAIR_WAITING;
    b->state = OV_ICE_PAIR_WAITING;

    // (no address any longer)
    strcpy(r2->addr, "nowhere");

    testrun(ov_ice_session_checklists_run(session));

    testrun(OV_ICE_RUNNING == session->state);
    testrun(OV_ICE_PAIR_FAILED == b->state);
    testrun(0 == b->progress_count);
    testrun(NULL == ov_ice_transaction_peek(f.ice, b->transaction_id));
    testrun(OV_ICE_PAIR_PROGRESS == a->state);
    testrun(request_received(peer1, a, false));
    testrun(nothing_received(peer2));
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    /* No credentials of the peer yet (a check of it overtook them): no
     * request, and no pair failed, they are checked later on */

    strcpy(r2->addr, "127.0.0.1");
    timer_stop(&f);

    a->state = OV_ICE_PAIR_WAITING;
    b->state = OV_ICE_PAIR_WAITING;
    a->progress_count = 0;
    stream->remote.pass[0] = 0;

    testrun(ov_ice_session_checklists_run(session));

    testrun(OV_ICE_RUNNING == session->state);
    testrun(OV_ICE_PAIR_WAITING == a->state);
    testrun(OV_ICE_PAIR_WAITING == b->state);
    testrun(nothing_received(peer1));
    testrun(nothing_received(peer2));
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    strcpy(stream->remote.pass, "peer-password");

    /* No pair which can be sent: all failed, the session still runs and
     * looks at the lists again */

    timer_stop(&f);

    strcpy(r1->addr, "nowhere");
    strcpy(r2->addr, "nowhere");

    testrun(ov_ice_session_checklists_run(session));

    testrun(OV_ICE_RUNNING == session->state);
    testrun(OV_ICE_PAIR_FAILED == a->state);
    testrun(OV_ICE_PAIR_FAILED == b->state);
    testrun(0 == a->progress_count);
    testrun(NULL == ov_ice_transaction_peek(f.ice, a->transaction_id));
    testrun(NULL == ov_ice_transaction_peek(f.ice, b->transaction_id));
    testrun(nothing_received(peer1));
    testrun(nothing_received(peer2));
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    strcpy(r1->addr, "127.0.0.1");
    strcpy(r2->addr, "127.0.0.1");

    /* A check which was sent over and over without answer: the pair
     * failed, the other one goes on */

    timer_stop(&f);

    a->state = OV_ICE_PAIR_PROGRESS;
    b->state = OV_ICE_PAIR_PROGRESS;
    a->progress_count = 3;
    b->progress_count = 101;

    testrun(ov_ice_session_checklists_run(session));

    testrun(OV_ICE_PAIR_FAILED == b->state);
    testrun(101 == b->progress_count);
    testrun(OV_ICE_PAIR_PROGRESS == a->state);
    testrun(4 == a->progress_count);
    testrun(request_received(peer1, a, false));
    testrun(nothing_received(peer2));

    /* The last pair timed out: no check any longer, and once all
     * candidates are known the stream failed, and the session with it */

    timer_stop(&f);

    a->progress_count = 101;

    testrun(ov_ice_session_checklists_run(session));

    testrun(OV_ICE_PAIR_FAILED == a->state);
    testrun(OV_ICE_PAIR_FAILED == b->state);
    testrun(nothing_received(peer1));
    testrun(nothing_received(peer2));
    testrun(OV_TIMER_INVALID != session->timer.connectivity);
    testrun(OV_ICE_RUNNING == session->state);
    testrun(OV_ICE_RUNNING == stream->state);

    // candidates may still arrive
    testrun(ov_ice_session_update(session));
    testrun(OV_ICE_RUNNING == stream->state);
    testrun(OV_ICE_RUNNING == session->state);
    testrun(0 == f.state.calls);

    stream->local.gathered = true;
    stream->remote.gathered = true;

    testrun(ov_ice_session_update(session));

    testrun(OV_ICE_FAILED == stream->state);
    testrun(OV_ICE_RUNNING == second->state);
    testrun(OV_ICE_FAILED == session->state);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(1 == f.state.calls);
    testrun(OV_ICE_FAILED == f.state.last);

    close(peer1);
    close(peer2);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_update(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *stream = session->streams;
    ov_ice_stream *second = ov_node_next(stream);

    testrun(!ov_ice_session_update(NULL));

    /* Streams which run: so does the session */

    testrun(OV_ICE_RUNNING == session->state);
    testrun(OV_ICE_RUNNING == stream->state);
    testrun(OV_ICE_RUNNING == second->state);

    uint32_t timeout = session->timer.session_timeout;
    uint32_t nominate = session->timer.nominate_timeout;
    uint32_t trickling = session->timer.trickling;

    testrun(OV_TIMER_INVALID != timeout);
    testrun(OV_TIMER_INVALID != nominate);
    testrun(OV_TIMER_INVALID != trickling);

    testrun(ov_ice_session_update(session));

    testrun(OV_ICE_RUNNING == session->state);
    testrun(0 == f.state.calls);

    /* One stream completed, one runs */

    stream->state = OV_ICE_COMPLETED;

    testrun(ov_ice_session_update(session));

    testrun(OV_ICE_RUNNING == session->state);
    testrun(OV_ICE_COMPLETED == stream->state);
    testrun(OV_ICE_RUNNING == second->state);
    testrun(0 == f.state.calls);
    testrun(timeout == session->timer.session_timeout);
    testrun(nominate == session->timer.nominate_timeout);
    testrun(trickling == session->timer.trickling);
    testrun(OV_TIMER_INVALID == session->timer.cleanup);
    testrun(!session->drop_pending);

    /* A session which does not run is not touched, whatever the state of
     * its streams */

    ov_ice_state states[] = {OV_ICE_INIT, OV_ICE_COMPLETED, OV_ICE_FAILED,
                             OV_ICE_ERROR};

    second->state = OV_ICE_COMPLETED;

    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i++) {

        session->state = states[i];
        testrun(ov_ice_session_update(session));
        testrun(states[i] == session->state);
        testrun(0 == f.state.calls);
        testrun(timeout == session->timer.session_timeout);
        testrun(OV_TIMER_INVALID == session->timer.cleanup);
        testrun(!session->drop_pending);
    }

    session->state = OV_ICE_RUNNING;
    second->state = OV_ICE_RUNNING;

    /* A session without streams does not complete */

    ov_ice_stream *streams = session->streams;
    session->streams = NULL;

    testrun(ov_ice_session_update(session));
    testrun(OV_ICE_RUNNING == session->state);
    testrun(0 == f.state.calls);

    session->streams = streams;

    /* The last stream completes (STUN, DTLS and SRTP are done): the
     * session is completed. Nothing is checked, trickled, nominated or
     * timed out any longer, and the pairs which are not used are about to
     * be dropped. */

    testrun(ov_ice_session_checklists_run(session));
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    second->stun = OV_ICE_COMPLETED;
    second->dtls = OV_ICE_COMPLETED;

    testrun(ov_ice_session_update(session));
    testrun(OV_ICE_RUNNING == second->state);
    testrun(OV_ICE_RUNNING == session->state);
    testrun(0 == f.state.calls);

    second->srtp = OV_ICE_COMPLETED;

    testrun(ov_ice_session_update(session));

    testrun(OV_ICE_COMPLETED == second->state);
    testrun(OV_ICE_COMPLETED == session->state);
    testrun(1 == f.state.calls);
    testrun(OV_ICE_COMPLETED == f.state.last);

    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(OV_TIMER_INVALID == session->timer.session_timeout);
    testrun(OV_TIMER_INVALID == session->timer.nominate_timeout);
    testrun(OV_TIMER_INVALID == session->timer.trickling);
    testrun(OV_TIMER_INVALID != session->timer.cleanup);
    testrun(!session->drop_pending);

    // told once
    testrun(ov_ice_session_update(session));
    testrun(1 == f.state.calls);

    testrun(fixture_clear(&f));

    /* A stream failed: the session failed, even with the other one
     * completed. It is told, and the session is dropped later. */

    testrun(fixture_init(&f));

    session = f.session;
    stream = session->streams;
    second = ov_node_next(stream);

    testrun(ov_ice_session_checklists_run(session));
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    stream->state = OV_ICE_COMPLETED;
    second->state = OV_ICE_FAILED;

    testrun(ov_ice_session_update(session));

    testrun(OV_ICE_FAILED == session->state);
    testrun(1 == f.state.calls);
    testrun(OV_ICE_FAILED == f.state.last);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(OV_TIMER_INVALID == session->timer.cleanup);
    testrun(session->drop_pending);
    testrun(OV_TIMER_INVALID != session->timer.drop);

    // told once, dropped once
    uint32_t drop = session->timer.drop;

    testrun(ov_ice_session_update(session));
    testrun(1 == f.state.calls);
    testrun(drop == session->timer.drop);

    testrun(fixture_clear(&f));

    /* The stream fails with the update: all candidates are known and
     * each pair failed */

    testrun(fixture_init(&f));

    session = f.session;
    stream = session->streams;
    second = ov_node_next(stream);

    ov_ice_candidate *r1 = remote_candidate(second, 40001, 100);
    ov_ice_candidate *r2 = remote_candidate(second, 40002, 200);
    testrun(r1 && r2);

    ov_ice_pair *a = host_pair(second, r1);
    ov_ice_pair *b = host_pair(second, r2);
    testrun(a && b);

    second->local.gathered = true;
    second->remote.gathered = true;

    a->state = OV_ICE_PAIR_FAILED;
    b->state = OV_ICE_PAIR_PROGRESS;

    testrun(ov_ice_session_update(session));
    testrun(OV_ICE_RUNNING == second->state);
    testrun(OV_ICE_RUNNING == session->state);
    testrun(0 == f.state.calls);

    b->state = OV_ICE_PAIR_FAILED;

    testrun(ov_ice_session_update(session));
    testrun(OV_ICE_FAILED == second->state);
    testrun(OV_ICE_RUNNING == stream->state);
    testrun(OV_ICE_FAILED == session->state);
    testrun(1 == f.state.calls);
    testrun(OV_ICE_FAILED == f.state.last);
    testrun(session->drop_pending);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_update_gathering(void) {

    /* All pairs failed and the peer has no more candidates: the session
     * failed, but not as long as a candidate waits for its server */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *stream = session->streams;

    ov_ice_candidate *remote = remote_candidate(stream, 4711, 1000);
    testrun(remote);
    testrun(host_pair(stream, remote));

    ov_ice_candidate *waiting = local_candidate(stream, "", "w1");
    testrun(waiting);
    waiting->type = OV_ICE_SERVER_REFLEXIVE;
    waiting->gathering = OV_ICE_GATHERING;

    stream->local.gathered = true;
    stream->remote.gathered = true;

    for (ov_ice_pair *p = stream->pairs; p; p = ov_node_next(p))
        p->state = OV_ICE_PAIR_FAILED;

    testrun(ov_ice_session_update(session));
    testrun(OV_ICE_RUNNING == stream->state);
    testrun(OV_ICE_RUNNING == session->state);
    testrun(0 == f.state.calls);

    waiting->gathering = OV_ICE_GATHERING_FAILED;

    testrun(ov_ice_session_update(session));
    testrun(OV_ICE_FAILED == stream->state);
    testrun(OV_ICE_FAILED == session->state);
    testrun(1 == f.state.calls);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_update_nomination(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *stream = session->streams;

    uint16_t port1 = 0;
    uint16_t port2 = 0;
    int peer1 = test_socket(&port1);
    int peer2 = test_socket(&port2);

    ov_ice_candidate *r1 = remote_candidate(stream, port1, 100);
    ov_ice_candidate *r2 = remote_candidate(stream, port2, 200);
    ov_ice_candidate *r3 = remote_candidate(stream, 40003, 50);
    ov_ice_candidate *r4 = remote_candidate(stream, 40004, 40);
    testrun(r1 && r2 && r3 && r4);

    ov_ice_pair *a = host_pair(stream, r1);
    ov_ice_pair *b = host_pair(stream, r2);
    ov_ice_pair *c = host_pair(stream, r3);
    ov_ice_pair *d = host_pair(stream, r4);
    testrun(a && b && c && d);

    testrun(ov_ice_stream_order(stream));
    testrun(b == stream->pairs);

    /* Two pairs with checks which succeeded, two which wait */

    a->state = OV_ICE_PAIR_SUCCESS;
    b->state = OV_ICE_PAIR_SUCCESS;
    c->state = OV_ICE_PAIR_WAITING;
    d->state = OV_ICE_PAIR_FROZEN;

    a->success_count = 5;
    b->success_count = 4;

    testrun(ov_list_push(stream->valid, a));
    testrun(ov_list_push(stream->valid, b));
    testrun(ov_list_queue_push(stream->trigger, c));

    // (our candidates are told to the peer)
    stream->local.gathered = true;

    /* Nothing is nominated before the time for it has come */

    testrun(session->controlling);
    testrun(!session->nominate_started);

    testrun(ov_ice_session_update(session));

    testrun(!a->nominated);
    testrun(!b->nominated);
    testrun(1 == ov_list_count(stream->trigger));

    /* The controlled side does not nominate */

    session->controlling = false;
    session->nominate_started = true;

    testrun(ov_ice_session_update(session));

    testrun(!a->nominated);
    testrun(!b->nominated);
    testrun(1 == ov_list_count(stream->trigger));

    /* Controlling: nominated is a valid pair with enough answers, here
     * not the one with the highest priority, which has too few */

    session->controlling = true;

    testrun(ov_ice_session_update(session));

    testrun(a->nominated);
    testrun(!b->nominated);
    testrun(!c->nominated);
    testrun(!d->nominated);

    // its check is triggered, to tell the peer
    testrun(2 == ov_list_count(stream->trigger));
    testrun(0 != ov_list_get_pos(stream->trigger, a));
    testrun(0 != ov_list_get_pos(stream->trigger, c));

    // the other checks still run
    testrun(OV_ICE_PAIR_WAITING == c->state);
    testrun(OV_ICE_PAIR_FROZEN == d->state);
    testrun(OV_ICE_RUNNING == stream->state);
    testrun(OV_ICE_RUNNING == session->state);

    /* With a nominated pair the checks which did not start are dropped
     * from the lists */

    testrun(ov_ice_session_update(session));

    testrun(a->nominated);
    testrun(!b->nominated);
    testrun(OV_ICE_PAIR_SUCCESS == a->state);
    testrun(OV_ICE_PAIR_SUCCESS == b->state);
    testrun(OV_ICE_PAIR_FAILED == c->state);
    testrun(OV_ICE_PAIR_FAILED == d->state);

    testrun(1 == ov_list_count(stream->trigger));
    testrun(1 == ov_list_get_pos(stream->trigger, a));
    testrun(0 == ov_list_get_pos(stream->trigger, c));

    // the pairs themselves are still there, whoever called may use them
    testrun(4 == ov_node_count(stream->pairs));
    testrun(2 == ov_list_count(stream->valid));

    /* Once a pair is nominated no other one is, whatever its answers
     * are */

    uint64_t count_b = b->success_count;
    b->success_count = 5;

    testrun(ov_ice_session_update(session));

    testrun(a->nominated);
    testrun(!b->nominated);
    testrun(0 == ov_list_get_pos(stream->trigger, b));

    b->success_count = count_b;

    /* The check of the nominated pair has USE-CANDIDATE */

    testrun(ov_ice_session_checklists_run(session));

    testrun(ov_list_is_empty(stream->trigger));
    testrun(OV_ICE_PAIR_SUCCESS == a->state);
    testrun(request_received(peer1, a, true));
    testrun(nothing_received(peer2));

    /* The controlled side never sets it, whatever it noted for the pair */

    timer_stop(&f);
    session->controlling = false;

    testrun(ov_list_queue_push(stream->trigger, a));
    testrun(ov_ice_session_checklists_run(session));
    testrun(request_received(peer1, a, false));

    close(peer1);
    close(peer2);

    testrun(fixture_clear(&f));

    /* Of the pairs with enough answers the one with the highest priority
     * is nominated */

    testrun(fixture_init(&f));

    session = f.session;
    stream = session->streams;

    r1 = remote_candidate(stream, 40001, 100);
    r2 = remote_candidate(stream, 40002, 200);
    r3 = remote_candidate(stream, 40003, 150);
    testrun(r1 && r2 && r3);

    a = host_pair(stream, r1);
    b = host_pair(stream, r2);
    c = host_pair(stream, r3);
    testrun(a && b && c);

    a->state = OV_ICE_PAIR_SUCCESS;
    b->state = OV_ICE_PAIR_SUCCESS;
    c->state = OV_ICE_PAIR_SUCCESS;
    a->success_count = 9;
    b->success_count = 5;
    c->success_count = 7;

    testrun(ov_list_push(stream->valid, a));
    testrun(ov_list_push(stream->valid, b));
    testrun(ov_list_push(stream->valid, c));

    stream->local.gathered = true;
    session->nominate_started = true;

    testrun(ov_ice_session_update(session));

    testrun(!a->nominated);
    testrun(b->nominated);
    testrun(!c->nominated);
    testrun(1 == ov_list_count(stream->trigger));
    testrun(1 == ov_list_get_pos(stream->trigger, b));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_drop_unselected(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *stream = session->streams;
    ov_ice_stream *second = ov_node_next(stream);

    ov_ice_candidate *r1 = remote_candidate(stream, 40001, 100);
    ov_ice_candidate *r2 = remote_candidate(stream, 40002, 200);
    ov_ice_candidate *r3 = remote_candidate(stream, 40003, 300);
    ov_ice_candidate *r4 = remote_candidate(second, 40004, 100);
    ov_ice_candidate *r5 = remote_candidate(second, 40005, 200);
    testrun(r1 && r2 && r3 && r4 && r5);

    ov_ice_pair *a = host_pair(stream, r1);
    ov_ice_pair *b = host_pair(stream, r2);
    ov_ice_pair *c = host_pair(stream, r3);
    ov_ice_pair *d = host_pair(second, r4);
    ov_ice_pair *e = host_pair(second, r5);
    testrun(a && b && c && d && e);

    stream->selected = b;
    testrun(ov_list_push(stream->valid, a));
    testrun(ov_list_push(stream->valid, b));
    testrun(ov_list_queue_push(stream->trigger, c));

    // no session
    testrun(!drop_unselected(0, NULL));
    testrun(!drop_unselected(0, stream));

    /* A session which is not completed (any longer) keeps its pairs */

    ov_ice_state states[] = {OV_ICE_INIT, OV_ICE_RUNNING, OV_ICE_FAILED,
                             OV_ICE_ERROR};

    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i++) {

        session->state = states[i];
        session->timer.cleanup = 1234;

        testrun(drop_unselected(1234, session));

        testrun(OV_TIMER_INVALID == session->timer.cleanup);
        testrun(states[i] == session->state);
        testrun(3 == ov_node_count(stream->pairs));
        testrun(2 == ov_node_count(second->pairs));
    }

    /* Completed: the selected pair of each stream is what is left, in
     * each list */

    session->state = OV_ICE_COMPLETED;
    session->timer.cleanup = 1234;

    testrun(drop_unselected(1234, session));

    testrun(OV_TIMER_INVALID == session->timer.cleanup);
    testrun(OV_ICE_COMPLETED == session->state);

    testrun(1 == ov_node_count(stream->pairs));
    testrun(b == stream->pairs);
    testrun(b == stream->selected);
    testrun(ov_ice_pair_cast(b));
    testrun(1 == ov_list_count(stream->valid));
    testrun(1 == ov_list_get_pos(stream->valid, b));
    testrun(ov_list_is_empty(stream->trigger));

    // a stream without selected pair keeps none
    testrun(NULL == second->pairs);
    testrun(NULL == second->selected);

    // the candidates are not the ones of the pairs
    testrun(3 == ov_node_count(stream->candidates.remote));
    testrun(2 == ov_node_count(second->candidates.remote));

    // nothing left to drop
    testrun(drop_unselected(0, session));
    testrun(b == stream->pairs);

    testrun(fixture_clear(&f));

    /* Out of the loop, once the session completed */

    testrun(fixture_init(&f));

    session = f.session;
    stream = session->streams;
    second = ov_node_next(stream);

    r1 = remote_candidate(stream, 40001, 100);
    r2 = remote_candidate(stream, 40002, 200);
    r4 = remote_candidate(second, 40004, 100);
    r5 = remote_candidate(second, 40005, 200);
    testrun(r1 && r2 && r4 && r5);

    a = host_pair(stream, r1);
    b = host_pair(stream, r2);
    d = host_pair(second, r4);
    e = host_pair(second, r5);
    testrun(a && b && d && e);

    stream->selected = a;
    second->selected = e;
    stream->state = OV_ICE_COMPLETED;
    second->state = OV_ICE_COMPLETED;

    testrun(ov_ice_session_update(session));
    testrun(OV_ICE_COMPLETED == session->state);
    testrun(OV_TIMER_INVALID != session->timer.cleanup);

    // not within the update: whoever called may work on the pairs
    testrun(2 == ov_node_count(stream->pairs));
    testrun(2 == ov_node_count(second->pairs));

    for (size_t i = 0;
         (i < 50) && (OV_TIMER_INVALID != session->timer.cleanup); i++)
        f.loop->run(f.loop, 10 * 1000);

    testrun(OV_TIMER_INVALID == session->timer.cleanup);
    testrun(1 == ov_node_count(stream->pairs));
    testrun(1 == ov_node_count(second->pairs));
    testrun(a == stream->pairs);
    testrun(e == second->pairs);
    testrun(a == stream->selected);
    testrun(e == second->selected);
    testrun(OV_ICE_COMPLETED == session->state);
    testrun(1 == f.state.calls);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_restart(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *stream = session->streams;
    ov_ice_stream *second = ov_node_next(stream);

    testrun(!ov_ice_session_restart(NULL));

    uint16_t port1 = 0;
    uint16_t port2 = 0;
    int peer1 = test_socket(&port1);
    int peer2 = test_socket(&port2);

    ov_ice_candidate *host = stream->candidates.local;

    ov_ice_candidate *r1 = remote_candidate(stream, port1, 100);
    ov_ice_candidate *r2 = remote_candidate(stream, port2, 200);
    testrun(r1 && r2);

    // a remote candidate of the other IP version: no pair with our host
    ov_ice_candidate *r6 = remote_candidate(stream, 40006, 300);
    testrun(r6);
    strcpy(r6->addr, "::1");

    // of another component
    ov_ice_candidate *rc = remote_candidate(stream, 40007, 400);
    testrun(rc);
    rc->component_id = 2;

    // a local candidate which is not gathered: no pair either
    ov_ice_candidate *pending = local_candidate(stream, "127.0.0.2", "other");
    testrun(pending);
    pending->gathering = OV_ICE_GATHERING;

    ov_ice_pair *a = host_pair(stream, r1);
    ov_ice_pair *b = host_pair(stream, r2);
    testrun(a && b);

    a->state = OV_ICE_PAIR_FAILED;
    b->state = OV_ICE_PAIR_SUCCESS;
    a->progress_count = 101;
    b->success_count = 7;
    b->nominated = true;

    testrun(ov_list_push(stream->valid, b));
    testrun(ov_list_queue_push(stream->trigger, a));
    testrun(ov_ice_transaction_create(f.ice, a->transaction_id, 13, a));

    uint8_t tid[13] = {0};
    memcpy(tid, a->transaction_id, 12);
    testrun(a == ov_ice_transaction_peek(f.ice, tid));

    stream->state = OV_ICE_FAILED;
    second->state = OV_ICE_COMPLETED;
    session->state = OV_ICE_FAILED;

    /* Restart: the checks of each stream start from the beginning, with
     * new pairs of the candidates there are */

    testrun(ov_ice_session_restart(session));

    testrun(OV_ICE_RUNNING == session->state);
    testrun(OV_ICE_RUNNING == stream->state);
    testrun(OV_ICE_RUNNING == second->state);

    testrun(ov_list_is_empty(stream->valid));
    testrun(ov_list_is_empty(stream->trigger));
    testrun(NULL == stream->selected);

    // nobody waits for answers for the pairs which are gone
    testrun(NULL == ov_ice_transaction_peek(f.ice, tid));

    testrun(2 == ov_node_count(stream->pairs));
    testrun(NULL == second->pairs);

    // in order of the priority
    ov_ice_pair *first = stream->pairs;
    ov_ice_pair *next = ov_node_next(first);

    testrun(first->local == host);
    testrun(next->local == host);
    testrun(first->remote == r2);
    testrun(next->remote == r1);
    testrun(first->priority > next->priority);
    testrun(first->stream == stream);

    // nothing of what the old pairs had
    testrun(!first->nominated);
    testrun(!next->nominated);
    testrun(0 == first->success_count);
    testrun(0 == next->success_count);
    testrun(0 == next->progress_count);

    /* The checks run again: the first pair was sent */

    testrun(OV_TIMER_INVALID != session->timer.connectivity);
    testrun(OV_ICE_PAIR_PROGRESS == first->state);
    testrun(1 == first->progress_count);
    testrun(request_received(peer2, first, false));
    testrun(nothing_received(peer1));

    // the candidates are the ones they were
    testrun(4 == ov_node_count(stream->candidates.remote));
    testrun(2 == ov_node_count(stream->candidates.local));

    /* The selected pair is kept, as the pair it is. Everything else is
     * new, and there is no second pair for its candidates. */

    timer_stop(&f);

    first->state = OV_ICE_PAIR_SUCCESS;
    first->success_count = 3;
    stream->selected = first;
    testrun(ov_list_push(stream->valid, first));
    testrun(ov_list_push(stream->valid, next));
    testrun(ov_list_queue_push(stream->trigger, next));

    testrun(ov_ice_session_restart(session));

    testrun(first == stream->selected);
    testrun(ov_ice_pair_cast(first));
    testrun(OV_ICE_PAIR_SUCCESS == first->state);
    testrun(3 == first->success_count);
    testrun(first->remote == r2);

    testrun(2 == ov_node_count(stream->pairs));
    testrun(first == stream->pairs);

    next = ov_node_next(first);
    testrun(next->local == host);
    testrun(next->remote == r1);

    testrun(ov_list_is_empty(stream->valid));
    testrun(ov_list_is_empty(stream->trigger));

    // the foundation succeeded with the selected pair: checked right away
    testrun(OV_ICE_PAIR_PROGRESS == next->state);
    testrun(request_received(peer1, next, false));
    testrun(nothing_received(peer2));

    /* While a check is scheduled the restart sends none of its own */

    testrun(OV_TIMER_INVALID != session->timer.connectivity);
    uint32_t timer = session->timer.connectivity;

    testrun(ov_ice_session_restart(session));

    testrun(timer == session->timer.connectivity);
    testrun(2 == ov_node_count(stream->pairs));
    testrun(first == stream->selected);
    testrun(nothing_received(peer1));
    testrun(nothing_received(peer2));

    next = ov_node_next(first);
    testrun(OV_ICE_PAIR_WAITING == next->state);

    close(peer1);
    close(peer2);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_change_role(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *stream = session->streams;

    testrun(!ov_ice_session_change_role(NULL, 1000));

    uint16_t port = 0;
    int peer = test_socket(&port);

    ov_ice_candidate *host = stream->candidates.local;
    ov_ice_candidate *r1 = remote_candidate(stream, port, 100);
    testrun(r1);

    ov_ice_pair *a = host_pair(stream, r1);
    testrun(a);

    /* Who offers controls. The priority of a pair is
     * 2^32 * MIN(G,D) + 2 * MAX(G,D) + (G > D ? 1 : 0), with G the
     * priority of the candidate of the controlling side (RFC 8445 6.1.2.3) */

    testrun(session->controlling);
    testrun(host->priority > r1->priority);

    uint64_t low =
        ((uint64_t)r1->priority << 32) + 2 * (uint64_t)host->priority;

    testrun(low + 1 == a->priority);

    a->state = OV_ICE_PAIR_SUCCESS;
    a->nominated = true;
    testrun(ov_list_push(stream->valid, a));

    uint64_t tiebreaker = session->tiebreaker;
    testrun(tiebreaker > 1000);

    /* The peer controls: its tiebreaker is the larger one */

    testrun(ov_ice_session_change_role(session, 1000));

    testrun(!session->controlling);
    testrun(tiebreaker != session->tiebreaker);
    testrun(session->tiebreaker <= 1000);

    /* The pair stays, with the priority of the new role (RFC 8445
     * 7.3.1.1): its check and a DTLS association of it are kept. The
     * nomination of the former role is void. */
    testrun(1 == ov_node_count(stream->pairs));
    testrun(a == stream->pairs);
    testrun(a->local == host);
    testrun(a->remote == r1);
    testrun(low == a->priority);
    testrun(!a->nominated);
    testrun(OV_ICE_PAIR_SUCCESS == a->state);
    testrun(1 == ov_list_count(stream->valid));

    /* And back: we control, our tiebreaker is the larger one */

    timer_stop(&f);
    tiebreaker = session->tiebreaker;

    testrun(ov_ice_session_change_role(session, 5000));

    testrun(session->controlling);
    testrun(tiebreaker != session->tiebreaker);
    testrun(session->tiebreaker >= 5000);

    testrun(1 == ov_node_count(stream->pairs));
    testrun(a == stream->pairs);
    testrun(low + 1 == a->priority);
    testrun(OV_ICE_PAIR_SUCCESS == a->state);

    /* The pair which is selected is kept, with the priority of the new
     * role */

    timer_stop(&f);
    stream->selected = a;
    a->state = OV_ICE_PAIR_SUCCESS;

    testrun(ov_ice_session_change_role(session, UINT32_MAX));

    testrun(!session->controlling);
    testrun(session->tiebreaker <= UINT32_MAX);
    testrun(a == stream->selected);
    testrun(a == stream->pairs);
    testrun(1 == ov_node_count(stream->pairs));
    testrun(low == a->priority);
    testrun(OV_ICE_PAIR_SUCCESS == a->state);

    close(peer);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_state_change(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *stream = session->streams;
    ov_ice_stream *second = ov_node_next(stream);

    // nothing to change
    ov_ice_session_state_change(NULL);

    /* Streams which run: the session is not changed */

    testrun(ov_ice_session_checklists_run(session));
    uint32_t timer = session->timer.connectivity;
    testrun(OV_TIMER_INVALID != timer);

    ov_ice_session_state_change(session);

    testrun(OV_ICE_RUNNING == session->state);
    testrun(timer == session->timer.connectivity);
    testrun(0 == f.state.calls);

    stream->state = OV_ICE_COMPLETED;

    ov_ice_session_state_change(session);

    testrun(OV_ICE_RUNNING == session->state);
    testrun(timer == session->timer.connectivity);
    testrun(0 == f.state.calls);

    /* All completed: so is the session, which is told. No checks any
     * longer. */

    second->state = OV_ICE_COMPLETED;

    ov_ice_session_state_change(session);

    testrun(OV_ICE_COMPLETED == session->state);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(1 == f.state.calls);
    testrun(OV_ICE_COMPLETED == f.state.last);

    /* One failed: so did the session, whatever the other streams do.
     * That is not told here. */

    session->state = OV_ICE_RUNNING;
    testrun(ov_ice_session_checklists_run(session));
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    second->state = OV_ICE_FAILED;

    ov_ice_session_state_change(session);

    testrun(OV_ICE_FAILED == session->state);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(1 == f.state.calls);

    session->state = OV_ICE_RUNNING;
    stream->state = OV_ICE_RUNNING;

    ov_ice_session_state_change(session);

    testrun(OV_ICE_FAILED == session->state);
    testrun(1 == f.state.calls);

    // without timer
    session->state = OV_ICE_RUNNING;
    stream->state = OV_ICE_FAILED;

    ov_ice_session_state_change(session);

    testrun(OV_ICE_FAILED == session->state);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(1 == f.state.calls);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_dump_pairs(void) {

    /* Logs only: nothing of the session is changed */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *stream = session->streams;
    ov_ice_stream *second = ov_node_next(stream);

    // no pairs
    ov_ice_session_dump_pairs(session);

    ov_ice_candidate *r1 = remote_candidate(stream, 40001, 100);
    ov_ice_candidate *r2 = remote_candidate(stream, 40002, 200);
    ov_ice_candidate *r3 = remote_candidate(second, 40003, 100);
    testrun(r1 && r2 && r3);

    ov_ice_pair *a = host_pair(stream, r1);
    ov_ice_pair *b = host_pair(stream, r2);
    ov_ice_pair *c = host_pair(second, r3);
    testrun(a && b && c);

    a->state = OV_ICE_PAIR_SUCCESS;
    b->state = OV_ICE_PAIR_FAILED;

    uint64_t priority = a->priority;

    ov_ice_session_dump_pairs(session);

    // no session: nothing to dump, and nothing to crash with
    ov_ice_session_dump_pairs(NULL);

    // a timer whose data is no stream fails, without touching anything
    testrun(!connectivity_check_send_next(0, NULL));
    testrun(!connectivity_check_send_next(0, session));

    testrun(2 == ov_node_count(stream->pairs));
    testrun(1 == ov_node_count(second->pairs));
    testrun(a == stream->pairs);
    testrun(b == ov_node_next(a));
    testrun(OV_ICE_PAIR_SUCCESS == a->state);
    testrun(OV_ICE_PAIR_FAILED == b->state);
    testrun(OV_ICE_PAIR_FROZEN == c->state);
    testrun(priority == a->priority);
    testrun(OV_ICE_RUNNING == session->state);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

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

int test_checklists_without_timer(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *stream = session->streams;
    ov_ice_stream *second = ov_node_next(stream);

    uint16_t port1 = 0;
    int peer1 = test_socket(&port1);

    /* The timer of a stream which has no session */

    ov_ice_stream lone = {0};
    lone.node.type = OV_ICE_STREAM_MAGIC_BYTES;

    testrun(!connectivity_check_send_next(0, &lone));
    testrun(!perform_connectivity_check(&lone));

    /* A session without ICE core has no loop to pace its checks with:
     * it failed */

    session->ice = NULL;

    testrun(!perform_connectivity_check(stream));
    testrun(OV_ICE_RUNNING == session->state);

    testrun(!ov_ice_session_checklists_run(session));
    testrun(OV_ICE_FAILED == session->state);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);

    session->state = OV_ICE_RUNNING;
    testrun(!connectivity_check_send_next(OV_TIMER_INVALID, stream));
    testrun(OV_ICE_FAILED == session->state);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);

    session->ice = f.ice;
    session->state = OV_ICE_RUNNING;

    /* The loop does not set the timer of the next check */

    uint32_t (*set)(ov_event_loop *, uint64_t, void *,
                    bool (*)(uint32_t, void *)) = f.loop->timer.set;

    f.loop->timer.set = timer_set_fails;

    // ... nothing to check yet
    testrun(!ov_ice_session_checklists_run(session));
    testrun(OV_ICE_FAILED == session->state);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);

    // ... after a check which was sent
    ov_ice_candidate *r1 = remote_candidate(stream, port1, 100);
    testrun(r1);
    ov_ice_pair *a = host_pair(stream, r1);
    testrun(a);
    a->state = OV_ICE_PAIR_WAITING;

    session->state = OV_ICE_RUNNING;

    testrun(!ov_ice_session_checklists_run(session));
    testrun(OV_ICE_FAILED == session->state);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(OV_ICE_PAIR_PROGRESS == a->state);
    testrun(1 == a->progress_count);
    testrun(request_received(peer1, a, false));

    f.loop->timer.set = set;

    /* With the timer the session runs again */

    session->state = OV_ICE_RUNNING;
    testrun(ov_ice_session_checklists_run(session));
    testrun(OV_ICE_RUNNING == session->state);
    testrun(OV_TIMER_INVALID != session->timer.connectivity);
    testrun(2 == a->progress_count);
    testrun(request_received(peer1, a, false));

    /* Nothing to check at the pairs of the first stream, no pairs at the
     * second one: the session is checked again later, nothing is sent */

    timer_stop(&f);
    a->state = OV_ICE_PAIR_FAILED;

    testrun(perform_connectivity_check(stream));
    testrun(OV_TIMER_INVALID != session->timer.connectivity);
    testrun(OV_ICE_PAIR_FAILED == a->state);
    testrun(nothing_received(peer1));

    /* ... the same with the pairs at the last stream */

    timer_stop(&f);

    uint16_t port2 = 0;
    int peer2 = test_socket(&port2);

    ov_ice_candidate *r2 = remote_candidate(second, port2, 100);
    testrun(r2);
    ov_ice_pair *b = host_pair(second, r2);
    testrun(b);
    b->state = OV_ICE_PAIR_SUCCESS;

    testrun(perform_connectivity_check(second));
    testrun(OV_TIMER_INVALID != session->timer.connectivity);
    testrun(OV_ICE_PAIR_SUCCESS == b->state);
    testrun(0 == b->progress_count);
    testrun(nothing_received(peer1));
    testrun(nothing_received(peer2));

    /* ... and a waiting pair of the second stream is checked when the
     * first stream has nothing to check */

    timer_stop(&f);
    b->state = OV_ICE_PAIR_WAITING;

    testrun(perform_connectivity_check(stream));
    testrun(OV_ICE_PAIR_PROGRESS == b->state);
    testrun(request_received(peer2, b, false));
    testrun(nothing_received(peer1));
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    close(peer1);
    close(peer2);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static uint32_t (*timer_set_original)(ov_event_loop *, uint64_t, void *,
                                      bool (*)(uint32_t, void *)) = NULL;

/* The timer of the next check cannot be set, all others can */
static uint32_t timer_set_no_checks(ov_event_loop *self, uint64_t relative_usec,
                                    void *data,
                                    bool (*callback)(uint32_t id, void *data)) {

    if (callback == connectivity_check_send_next)
        return OV_TIMER_INVALID;

    return timer_set_original(self, relative_usec, data, callback);
}

/*----------------------------------------------------------------------------*/

int test_checklists_failure_reported(void) {

    /* A session whose checks cannot go on failed as any other one: the user
     * is told, and it is dropped. It was set to failed only, and kept until
     * its timeout without anybody knowing. */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *stream = session->streams;

    uint16_t port = 0;
    int peer = test_socket(&port);

    ov_ice_candidate *r = remote_candidate(stream, port, 100);
    testrun(r);
    ov_ice_pair *pair = host_pair(stream, r);
    testrun(pair);
    pair->state = OV_ICE_PAIR_WAITING;

    timer_set_original = f.loop->timer.set;
    f.loop->timer.set = timer_set_no_checks;

    /* ... when the checks are started */

    testrun(!ov_ice_session_checklists_run(session));
    testrun(OV_ICE_FAILED == session->state);
    testrun(1 == f.state.calls);
    testrun(OV_ICE_FAILED == f.state.last);
    testrun(session->drop_pending);
    testrun(OV_TIMER_INVALID != session->timer.drop);

    // told once
    testrun(!ov_ice_session_checklists_run(session));
    testrun(1 == f.state.calls);

    /* ... when the timer of the next check fires */

    f.loop->timer.set = timer_set_original;
    f.loop->timer.unset(f.loop, session->timer.drop, NULL);
    session->timer.drop = OV_TIMER_INVALID;
    session->drop_pending = false;
    session->state = OV_ICE_RUNNING;
    f.state.calls = 0;

    pair->state = OV_ICE_PAIR_WAITING;
    testrun(ov_ice_session_checklists_run(session));
    testrun(OV_TIMER_INVALID != session->timer.connectivity);
    testrun(0 == f.state.calls);

    f.loop->timer.set = timer_set_no_checks;
    pair->state = OV_ICE_PAIR_WAITING;

    testrun(!timer_fire(&f, stream));
    testrun(OV_ICE_FAILED == session->state);
    testrun(1 == f.state.calls);
    testrun(OV_ICE_FAILED == f.state.last);
    testrun(session->drop_pending);

    f.loop->timer.set = timer_set_original;

    close(peer);
    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_checklists_pairs_without_candidate(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;
    ov_ice_stream *stream = session->streams;
    ov_ice_stream *second = ov_node_next(stream);

    ov_ice_candidate *r1 = remote_candidate(stream, 40001, 100);
    ov_ice_candidate *r2 = remote_candidate(stream, 40002, 200);
    testrun(r1 && r2);

    ov_ice_pair *a = host_pair(stream, r1);
    ov_ice_pair *b = host_pair(stream, r2);
    testrun(a && b);

    const ov_ice_candidate *local = a->local;
    testrun(local);
    testrun(local == b->local);

    /* A pair which lost its local candidate has no foundation: it is not
     * unfrozen, and waits for none */

    a->state = OV_ICE_PAIR_FROZEN;
    b->state = OV_ICE_PAIR_FROZEN;

    testrun(!foundation_is_checked(session, a));
    b->state = OV_ICE_PAIR_PROGRESS;
    testrun(foundation_is_checked(session, a));
    testrun(!foundation_is_checked(session, b));

    a->local = NULL;

    testrun(!foundation_is_checked(session, a));
    testrun(session_unfreeze(session));
    testrun(OV_ICE_PAIR_FROZEN == a->state);
    b->state = OV_ICE_PAIR_FROZEN;

    testrun(ov_ice_session_unfreeze_foundation(session, local->foundation));
    testrun(OV_ICE_PAIR_FROZEN == a->state);
    testrun(OV_ICE_PAIR_WAITING == b->state);

    // not logged, nothing changed
    ov_ice_session_dump_pairs(session);
    const ov_ice_candidate *remote = b->remote;
    b->remote = NULL;
    ov_ice_session_dump_pairs(session);
    b->remote = remote;

    testrun(2 == ov_node_count(stream->pairs));
    testrun(OV_ICE_PAIR_FROZEN == a->state);
    testrun(OV_ICE_PAIR_WAITING == b->state);

    a->local = local;

    testrun(ov_ice_session_unfreeze_foundation(session, local->foundation));
    testrun(OV_ICE_PAIR_WAITING == a->state);

    /* A session of completed streams completes with the timers it has:
     * no timeout to unset, the cleanup which is set already stays */

    testrun(OV_TIMER_INVALID != session->timer.session_timeout);
    testrun(f.loop->timer.unset(f.loop, session->timer.session_timeout, NULL));
    session->timer.session_timeout = OV_TIMER_INVALID;

    testrun(OV_TIMER_INVALID == session->timer.cleanup);
    session->timer.cleanup =
        f.loop->timer.set(f.loop, 60 * 1000 * 1000, session, drop_unselected);
    uint32_t cleanup = session->timer.cleanup;
    testrun(OV_TIMER_INVALID != cleanup);

    stream->state = OV_ICE_COMPLETED;
    second->state = OV_ICE_COMPLETED;

    testrun(0 == f.state.calls);
    testrun(ov_ice_session_update(session));

    testrun(OV_ICE_COMPLETED == session->state);
    testrun(cleanup == session->timer.cleanup);
    testrun(OV_TIMER_INVALID == session->timer.session_timeout);
    testrun(1 == f.state.calls);
    testrun(OV_ICE_COMPLETED == f.state.last);

    /* The state of a session without ICE core changes, its timer has no
     * loop to be unset at and nobody is told */

    session->ice = NULL;
    session->state = OV_ICE_RUNNING;
    session->timer.connectivity = 4711;

    ov_ice_session_state_change(session);

    testrun(OV_ICE_COMPLETED == session->state);
    testrun(4711 == session->timer.connectivity);
    testrun(1 == f.state.calls);

    session->state = OV_ICE_RUNNING;
    second->state = OV_ICE_FAILED;

    ov_ice_session_state_change(session);

    testrun(OV_ICE_FAILED == session->state);
    testrun(4711 == session->timer.connectivity);
    testrun(1 == f.state.calls);

    session->timer.connectivity = OV_TIMER_INVALID;
    session->ice = f.ice;

    testrun(fixture_clear(&f));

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
    testrun_test(test_have_same_foundation);
    testrun_test(test_ov_ice_session_set_foundation);
    testrun_test(test_ov_ice_session_set_state_on_foundation);
    testrun_test(test_ov_ice_session_unfreeze_foundation);
    testrun_test(test_session_unfreeze);
    testrun_test(test_ov_ice_session_checklists_run);
    testrun_test(test_checks_repeated);
    testrun_test(test_checks_prflx_unanswered);
    testrun_test(test_checklists_order);
    testrun_test(test_checklists_triggered);
    testrun_test(test_checklists_failures);
    testrun_test(test_ov_ice_session_update);
    testrun_test(test_ov_ice_session_update_gathering);
    testrun_test(test_ov_ice_session_update_nomination);
    testrun_test(test_drop_unselected);
    testrun_test(test_ov_ice_session_restart);
    testrun_test(test_ov_ice_session_change_role);
    testrun_test(test_ov_ice_session_state_change);
    testrun_test(test_ov_ice_session_dump_pairs);
    testrun_test(test_checklists_without_timer);
    testrun_test(test_checklists_failure_reported);
    testrun_test(test_checklists_pairs_without_candidate);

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
