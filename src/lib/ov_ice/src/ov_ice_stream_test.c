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
        @file           ov_ice_stream_test.c
        @author         Markus

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#include "ov_ice_stream.c"
#include <ov_test/testrun.h>
#include <poll.h>

#include "../include/ov_ice.h"
#include "ov_ice_base_internal.h"
#include <arpa/inet.h>
#include <ov_sdp/ov_sdp.h>
#include <sys/socket.h>
#include <unistd.h>

static const char *OFFER = "v=0\r\n"
                           "o=- 1 1 IN IP4 0.0.0.0\r\n"
                           "s=-\r\n"
                           "t=0 0\r\n"
                           "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
                           "a=rtpmap:100 opus/48000/2\r\n"
                           "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
                           "a=rtpmap:100 opus/48000/2\r\n";

/*----------------------------------------------------------------------------*/

struct trickle_record {

    int candidates;
    int end_of_candidates;
    int stream_id;
    uint16_t port;
    char ufrag[OV_ICE_STUN_USER_MAX + 1];
};

// what the ICE core of the fixture told last
static struct trickle_record fixture_record;

static bool trickle_candidate(void *userdata, const char *uuid,
                              const char *ufrag, int stream_id,
                              ov_ice_candidate candidate) {

    struct trickle_record *r = userdata;
    UNUSED(uuid);
    r->candidates++;
    r->stream_id = stream_id;
    r->port = candidate.port;
    strncpy(r->ufrag, ufrag, sizeof(r->ufrag) - 1);
    return true;
}

static bool trickle_end(void *userdata, const char *uuid, int stream_id) {

    struct trickle_record *r = userdata;
    UNUSED(uuid);
    r->end_of_candidates++;
    r->stream_id = stream_id;
    return true;
}

/*----------------------------------------------------------------------------*/

struct fixture {

    ov_event_loop *loop;
    ov_ice *ice;
    ov_ice_session *session;
};

/*----------------------------------------------------------------------------*/

/* What was handed to the user of a stream */
static struct {

    size_t count;
    int stream_id;
    size_t size;
    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS];

} fixture_io;

static void stream_io(void *userdata, const char *uuid, int stream_id,
                      uint8_t *buffer, size_t size) {

    UNUSED(userdata);
    UNUSED(uuid);

    fixture_io.count++;
    fixture_io.stream_id = stream_id;
    fixture_io.size = size;

    if (size <= sizeof(fixture_io.buffer))
        memcpy(fixture_io.buffer, buffer, size);
}

/*----------------------------------------------------------------------------*/

static bool fixture_init(struct fixture *f) {

    /* An ICE core with one interface, and a session of two streams */

    memset(f, 0, sizeof(*f));

    f->loop = ov_event_loop_default(ov_event_loop_config_default());

    ov_ice_config config = {.loop = f->loop};
    strcpy(config.dtls.cert, OV_TEST_CERT);
    strcpy(config.dtls.key, OV_TEST_CERT_KEY);

    memset(&fixture_record, 0, sizeof(fixture_record));
    config.callbacks.userdata = &fixture_record;
    config.callbacks.candidates.new = trickle_candidate;
    config.callbacks.candidates.end_of_candidates = trickle_end;

    memset(&fixture_io, 0, sizeof(fixture_io));
    config.callbacks.stream.io = stream_io;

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

int test_ov_ice_stream_create(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    testrun(NULL == ov_ice_stream_create(NULL, 0));

    ov_ice_stream *stream = ov_ice_stream_create(f.session, 2);
    testrun(stream);
    testrun(ov_ice_stream_cast(stream));
    testrun(NULL == ov_ice_stream_cast(f.session));
    testrun(NULL == ov_ice_stream_cast(NULL));

    testrun(3 == ov_node_count(f.session->streams));
    testrun(2 == stream->index);
    testrun(stream->session == f.session);
    testrun(OV_ICE_RUNNING == stream->state);
    testrun(OV_ICE_DTLS_PASSIVE == stream->type);
    testrun(NULL == stream->selected);
    testrun(NULL == stream->pairs);

    /* Credentials of its own: ufrag and a password of at least 128 bit */

    ov_ice_stream *first = f.session->streams;

    testrun(strlen(stream->uuid) >= 4);
    testrun(OV_ICE_STUN_PASS_LOCAL == strlen(stream->local.pass));
    testrun(0 != strcmp(stream->uuid, first->uuid));
    testrun(0 != strcmp(stream->local.pass, first->local.pass));
    testrun(0 != stream->local.ssrc);
    testrun(stream->local.ssrc == ov_ice_stream_get_stream_ssrc(stream));
    testrun(0 == ov_ice_stream_get_stream_ssrc(NULL));

    /* A base with a host candidate for the interface */

    testrun(stream->bases);
    testrun(1 == ov_node_count(stream->bases));
    testrun(stream->candidates.local);
    testrun(OV_ICE_HOST == stream->candidates.local->type);
    testrun(OV_ICE_GATHERING_SUCCESS == stream->candidates.local->gathering);
    testrun(stream->candidates.local->base == stream->bases);
    testrun(0 != stream->candidates.local->port);
    testrun(stream->candidates.local->port != first->candidates.local->port);

    // same type, same address, same protocol: same foundation
    testrun(0 == memcmp(stream->candidates.local->foundation,
                        first->candidates.local->foundation, 32));

    /* Freed: out of the session, with what it owns */

    testrun(ov_ice_pair_create(stream, stream->candidates.local,
                               remote_candidate(stream, 9, 1)));
    testrun(stream->pairs);

    testrun(NULL == ov_ice_stream_free(stream));
    testrun(2 == ov_node_count(f.session->streams));
    testrun(f.session == ov_ice_stream_free(f.session));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_stream_get_connection(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;
    ov_sdp_description desc = {0};

    ov_sdp_connection c = ov_ice_stream_get_connection(NULL, &desc);
    testrun(NULL == c.address);
    c = ov_ice_stream_get_connection(stream, NULL);
    testrun(NULL == c.address);

    c = ov_ice_stream_get_connection(stream, &desc);
    testrun(0 == strcmp("IN", c.nettype));
    testrun(0 == strcmp("IP4", c.addrtype));
    testrun(0 == strcmp("127.0.0.1", c.address));
    testrun(stream->candidates.local->port == desc.media.port);

    /* The default is a candidate which can be used: one which is not
     * gathered yet has no address. Of the gathered ones the one which
     * is the most likely to work, a relayed one. */

    ov_ice_candidate *host = stream->candidates.local;

    ov_ice_candidate *relay = ov_ice_candidate_create(stream);
    testrun(relay);
    relay->type = OV_ICE_RELAYED;
    relay->base = stream->bases;
    relay->gathering = OV_ICE_GATHERING;
    testrun(ov_node_push((void **)&stream->candidates.local, relay));

    testrun(host == ov_ice_stream_select_default_candidate(stream));

    relay->gathering = OV_ICE_GATHERING_SUCCESS;
    strcpy(relay->addr, "127.0.0.9");
    relay->port = 4444;

    testrun(relay == ov_ice_stream_select_default_candidate(stream));

    c = ov_ice_stream_get_connection(stream, &desc);
    testrun(0 == strcmp("127.0.0.9", c.address));
    testrun(4444 == desc.media.port);

    /* No candidate at all (this had been a call with NULL) */

    host->gathering = OV_ICE_GATHERING_FAILED;
    relay->gathering = OV_ICE_GATHERING_FAILED;
    testrun(NULL == ov_ice_stream_select_default_candidate(stream));

    c = ov_ice_stream_get_connection(stream, &desc);
    testrun(NULL == c.address);

    ov_node_remove_if_included((void **)&stream->candidates.local, relay);
    relay->base = NULL;
    relay = ov_ice_candidate_free(relay);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_stream_order(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;
    ov_ice_candidate *local = stream->candidates.local;

    testrun(!ov_ice_stream_order(NULL));
    testrun(!ov_ice_stream_sort_priority(NULL));
    testrun(!ov_ice_stream_recalculate_priorities(NULL));

    // nothing to order
    testrun(ov_ice_stream_order(stream));
    testrun(ov_ice_stream_prune(stream));

    uint32_t priorities[] = {5, 900, 17, 900, 3, 100000, 44};
    size_t count = sizeof(priorities) / sizeof(priorities[0]);

    for (size_t i = 0; i < count; i++) {

        testrun(ov_ice_pair_create(
            stream, local, remote_candidate(stream, 100 + i, priorities[i])));
    }

    testrun(count == ov_node_count(stream->pairs));
    testrun(ov_ice_stream_order(stream));
    testrun(count == ov_node_count(stream->pairs));

    /* The check list: the highest priority first */

    for (ov_ice_pair *p = stream->pairs; p; p = ov_node_next(p)) {

        ov_ice_pair *next = ov_node_next(p);

        if (next)
            testrun(p->priority >= next->priority);
    }

    testrun(100000 == stream->pairs->remote->priority);

    /* The role changes, the priorities with it */

    uint64_t before = stream->pairs->priority;
    f.session->controlling = !f.session->controlling;
    testrun(ov_ice_stream_recalculate_priorities(stream));
    testrun(before != stream->pairs->priority);
    testrun(1 == ((before > stream->pairs->priority)
                      ? before - stream->pairs->priority
                      : stream->pairs->priority - before));

    /* Pruned: of two pairs for the same candidates the first one stays.
     * The selected one and the ones in progress are kept. */

    ov_ice_pair *top = stream->pairs;
    ov_ice_pair *twin = ov_ice_pair_create(stream, top->local, top->remote);
    ov_ice_pair *twin2 = ov_ice_pair_create(stream, top->local, top->remote);
    testrun(twin && twin2);

    stream->selected = twin2;

    testrun(count + 2 == ov_node_count(stream->pairs));
    testrun(ov_ice_stream_prune(stream));
    testrun(count + 1 == ov_node_count(stream->pairs));
    testrun(top == stream->pairs);
    testrun(twin2 == stream->selected);

    bool found = false;
    for (ov_ice_pair *p = stream->pairs; p; p = ov_node_next(p))
        if (p == twin2)
            found = true;
    testrun(found);

    stream->selected = NULL;
    testrun(ov_ice_stream_prune(stream));
    testrun(count == ov_node_count(stream->pairs));

    /* Local candidates by priority */

    uint32_t local_priorities[] = {7, 9999999, 12, 500};

    for (size_t i = 0; i < 4; i++) {

        ov_ice_candidate *c = ov_ice_candidate_create(stream);
        testrun(c);
        c->type = OV_ICE_SERVER_REFLEXIVE;
        c->priority = local_priorities[i];
        testrun(ov_node_push((void **)&stream->candidates.local, c));
    }

    local->priority = 600;

    testrun(ov_ice_stream_sort_priority(stream));
    testrun(5 == ov_node_count(stream->candidates.local));
    testrun(9999999 == stream->candidates.local->priority);

    for (ov_ice_candidate *c = stream->candidates.local; c;
         c = ov_node_next(c)) {

        ov_ice_candidate *next = ov_node_next(c);

        if (next)
            testrun(c->priority >= next->priority);
    }

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_stream_candidate(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;

    ov_ice_candidate c = {.type = OV_ICE_HOST,
                          .transport = UDP,
                          .component_id = 1,
                          .priority = 1000,
                          .port = 5000};

    strcpy(c.addr, "127.0.0.1");
    strcpy((char *)c.foundation, "1");

    testrun(!ov_ice_stream_candidate(NULL, &c));
    testrun(!ov_ice_stream_candidate(stream, NULL));

    testrun(ov_ice_stream_candidate(stream, &c));
    testrun(1 == ov_node_count(stream->candidates.remote));
    testrun(1 == ov_node_count(stream->pairs));
    testrun(stream->pairs->remote == stream->candidates.remote);
    testrun(stream->pairs->local == stream->candidates.local);

    // the copy of the stream
    testrun(stream->candidates.remote != &c);

    /* Once again: neither a candidate nor a pair more */

    testrun(ov_ice_stream_candidate(stream, &c));
    testrun(1 == ov_node_count(stream->candidates.remote));
    testrun(1 == ov_node_count(stream->pairs));

    /* What a stream cannot use is not paired: another component, another
     * IP version than each local one, a name, no port */

    ov_ice_candidate other = c;
    other.component_id = 2;
    other.port = 5001;
    ov_ice_stream_candidate(stream, &other);
    testrun(1 == ov_node_count(stream->pairs));

    other = c;
    other.port = 5002;
    strcpy(other.addr, "::1");
    ov_ice_stream_candidate(stream, &other);
    testrun(1 == ov_node_count(stream->pairs));

    other = c;
    other.port = 5003;
    strcpy(other.addr, "host.example.com");
    ov_ice_stream_candidate(stream, &other);
    testrun(1 == ov_node_count(stream->pairs));

    other = c;
    other.port = 0;
    ov_ice_stream_candidate(stream, &other);
    testrun(1 == ov_node_count(stream->pairs));

    /* No more of them than a peer needs */

    for (size_t i = 0; i < 3 * OV_ICE_REMOTE_CANDIDATES_MAX; i++) {

        other = c;
        other.port = 6000 + i;
        ov_ice_stream_candidate(stream, &other);
    }

    testrun(ov_node_count(stream->candidates.remote) <=
            OV_ICE_REMOTE_CANDIDATES_MAX);
    testrun(ov_node_count(stream->pairs) <= OV_ICE_PAIRS_MAX);
    // (the two which were not paired count as candidates)
    testrun(ov_node_count(stream->pairs) == OV_ICE_REMOTE_CANDIDATES_MAX - 2);

    testrun(ov_ice_stream_end_of_candidates(stream));
    testrun(!ov_ice_stream_end_of_candidates(NULL));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_stream_select_pair(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;
    ov_ice_stream *second = ov_node_next(stream);

    ov_ice_pair *pair = ov_ice_pair_create(stream, stream->candidates.local,
                                           remote_candidate(stream, 9, 5));
    ov_ice_pair *other = ov_ice_pair_create(second, second->candidates.local,
                                            remote_candidate(second, 9, 5));
    testrun(pair && other);

    testrun(!ov_ice_stream_select_pair(NULL, pair));
    testrun(!ov_ice_stream_select_pair(stream, NULL));

    // a pair of another stream
    testrun(!ov_ice_stream_select_pair(stream, other));
    testrun(NULL == stream->selected);

    testrun(ov_ice_stream_select_pair(stream, pair));
    testrun(pair == stream->selected);
    testrun(OV_TIMER_INVALID != pair->timer.keepalive);

    // nothing sent without media keys
    uint8_t rtp[40] = {0x80, 100};
    testrun(-1 == ov_ice_stream_send_stream(stream, rtp, sizeof(rtp)));
    testrun(-1 == ov_ice_stream_send_stream(NULL, rtp, sizeof(rtp)));
    testrun(-1 == ov_ice_stream_send_stream(second, rtp, sizeof(rtp)));

    testrun(fixture_clear(&f));

    return testrun_log_success();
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
    return fd;
}

/*----------------------------------------------------------------------------*/

/* What was sent to fd: delivery over loopback is not done when sendto
 * returns, so it is waited for. -1 if nothing arrives. */
static ssize_t receive(int fd, uint8_t *buffer, size_t size) {

    struct pollfd p = {.fd = fd, .events = POLLIN};

    if (1 != poll(&p, 1, 1000))
        return -1;

    return recv(fd, buffer, size, MSG_DONTWAIT);
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_stream_candidate_checks(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;

    ov_ice_candidate c = {.type = OV_ICE_HOST,
                          .transport = UDP,
                          .component_id = 1,
                          .priority = 1000,
                          .port = 5000};

    strcpy(c.addr, "127.0.0.1");
    strcpy((char *)c.foundation, "1");

    /* Not a candidate: refused */

    ov_ice_candidate bad = c;
    bad.type = OV_ICE_INVALID;
    testrun(!ov_ice_stream_candidate(stream, &bad));

    bad = c;
    bad.addr[0] = 0;
    testrun(!ov_ice_stream_candidate(stream, &bad));

    bad = c;
    bad.port = 0;
    testrun(!ov_ice_stream_candidate(stream, &bad));

    bad = c;
    bad.foundation[0] = 0;
    testrun(!ov_ice_stream_candidate(stream, &bad));

    bad = c;
    bad.component_id = 0;
    testrun(!ov_ice_stream_candidate(stream, &bad));

    // a candidate of a server is a local one
    bad = c;
    strcpy(bad.server.socket.host, "127.0.0.1");
    testrun(!ov_ice_stream_candidate(stream, &bad));

    /* A candidate we cannot use is ignored: TCP, a name */

    bad = c;
    bad.transport = TCP;
    testrun(ov_ice_stream_candidate(stream, &bad));

    bad = c;
    bad.transport = TLS;
    testrun(ov_ice_stream_candidate(stream, &bad));

    bad = c;
    strcpy(bad.addr, "host.example.com");
    testrun(ov_ice_stream_candidate(stream, &bad));

    testrun(NULL == stream->candidates.remote);
    testrun(NULL == stream->pairs);

    /* DTLS is UDP */

    ov_ice_candidate dtls = c;
    dtls.transport = DTLS;
    testrun(ov_ice_stream_candidate(stream, &dtls));
    testrun(1 == ov_node_count(stream->candidates.remote));
    testrun(1 == ov_node_count(stream->pairs));
    testrun(OV_ICE_PAIR_FROZEN == stream->pairs->state ||
            OV_ICE_PAIR_WAITING == stream->pairs->state);

    /* The same transport address is the same candidate, whatever its
     * priority or foundation is */

    ov_ice_candidate same = c;
    same.priority = 7;
    strcpy((char *)same.foundation, "other");
    testrun(ov_ice_stream_candidate(stream, &same));
    testrun(1 == ov_node_count(stream->candidates.remote));

    // the candidate of the stream itself
    testrun(ov_ice_stream_candidate(stream, stream->candidates.remote));
    testrun(1 == ov_node_count(stream->candidates.remote));

    /* Another port, another address, another related port: another
     * candidate */

    ov_ice_candidate other = c;
    other.port = 5001;
    testrun(ov_ice_stream_candidate(stream, &other));
    testrun(2 == ov_node_count(stream->candidates.remote));

    other = c;
    strcpy(other.addr, "127.0.0.2");
    testrun(ov_ice_stream_candidate(stream, &other));
    testrun(3 == ov_node_count(stream->candidates.remote));

    other = c;
    other.type = OV_ICE_SERVER_REFLEXIVE;
    other.rport = 9;
    strcpy(other.raddr, "10.0.0.1");
    testrun(ov_ice_stream_candidate(stream, &other));
    testrun(4 == ov_node_count(stream->candidates.remote));

    // the same with another related address
    strcpy(other.raddr, "10.0.0.2");
    testrun(ov_ice_stream_candidate(stream, &other));
    testrun(5 == ov_node_count(stream->candidates.remote));

    // the same without related address: known
    other.raddr[0] = 0;
    testrun(ov_ice_stream_candidate(stream, &other));
    testrun(5 == ov_node_count(stream->candidates.remote));

    testrun(5 == ov_node_count(stream->pairs));

    /* Local candidates which are not gathered yet are not paired */

    ov_ice_stream *second = ov_node_next(stream);
    testrun(second->candidates.local);
    testrun(NULL == ov_node_next(second->candidates.local));

    second->candidates.local->gathering = OV_ICE_GATHERING;
    testrun(ov_ice_stream_candidate(second, &c));
    testrun(1 == ov_node_count(second->candidates.remote));
    testrun(NULL == second->pairs);
    second->candidates.local->gathering = OV_ICE_GATHERING_SUCCESS;

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_stream_process_remote_gathered(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;
    ov_ice_candidate *host = stream->candidates.local;

    testrun(!ov_ice_stream_process_remote_gathered(NULL, host));
    testrun(!ov_ice_stream_process_remote_gathered(stream, NULL));

    ov_ice_candidate *r1 = remote_candidate(stream, 5000, 1000);
    ov_ice_candidate *r2 = remote_candidate(stream, 5001, 900);
    testrun(r1 && r2);
    r2->component_id = 2;

    /* A host candidate is not gathered later on */

    testrun(!ov_ice_stream_process_remote_gathered(stream, host));
    testrun(NULL == stream->pairs);

    /* A server reflexive candidate which got its address is paired with
     * the remote candidates of its component, and checked */

    ov_ice_candidate *srflx = ov_ice_candidate_create(stream);
    testrun(srflx);
    srflx->type = OV_ICE_SERVER_REFLEXIVE;
    srflx->transport = UDP;
    srflx->component_id = 1;
    srflx->base = stream->bases;
    srflx->gathering = OV_ICE_GATHERING_SUCCESS;
    srflx->priority = 500;
    strcpy(srflx->addr, "127.0.0.1");
    srflx->port = 7777;
    testrun(ov_list_push(stream->bases->candidates, srflx));
    testrun(ov_node_push((void **)&stream->candidates.local, srflx));
    testrun(ov_ice_session_set_foundation(f.session, srflx));

    testrun(ov_ice_stream_process_remote_gathered(stream, srflx));

    testrun(1 == ov_node_count(stream->pairs));
    ov_ice_pair *pair = stream->pairs;
    testrun(pair->local == srflx);
    testrun(pair->remote == r1);
    testrun(0 != pair->priority);
    testrun((OV_ICE_PAIR_WAITING == pair->state) ||
            (OV_ICE_PAIR_PROGRESS == pair->state));
    testrun(0 != ov_list_get_pos(stream->trigger, pair));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A pair which looks like after a DTLS handshake */
static bool fake_srtp(ov_ice_pair *pair, const char *profile,
                      ov_ice_dtls_type type) {

    pair->dtls.verified = true;
    pair->dtls.type = type;

    pair->srtp.ready = true;
    free(pair->srtp.profile);
    pair->srtp.profile = strdup(profile);
    pair->srtp.key_len = 16;
    pair->srtp.salt_len = 14;

    memset(&pair->srtp.server, 0, sizeof(pair->srtp.server));
    memset(&pair->srtp.client, 0, sizeof(pair->srtp.client));

    for (size_t i = 0; i < 16; i++) {
        pair->srtp.server.key[i] = (uint8_t)(0x10 + i);
        pair->srtp.client.key[i] = (uint8_t)(0x40 + i);
    }

    for (size_t i = 0; i < 14; i++) {
        pair->srtp.server.salt[i] = (uint8_t)(0x80 + i);
        pair->srtp.client.salt[i] = (uint8_t)(0xC0 + i);
    }

    return (NULL != pair->srtp.profile);
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_stream_cb_selected_srtp_ready(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;

    uint16_t port = 0;
    int peer = test_socket(&port);

    ov_ice_pair *pair = ov_ice_pair_create(stream, stream->candidates.local,
                                           remote_candidate(stream, port, 5));
    testrun(pair);

    uint8_t rtp[40] = {0x80, 100, 0, 1, 0, 0, 0, 160, 0xAA, 0xBB, 0xCC, 0xDD};
    for (size_t i = 12; i < sizeof(rtp); i++)
        rtp[i] = (uint8_t)i;

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    /* No keys without a selected pair which has some */

    testrun(!ov_ice_stream_cb_selected_srtp_ready(NULL));

    testrun(!ov_ice_stream_cb_selected_srtp_ready(stream));
    testrun(OV_ICE_FAILED == stream->srtp);

    testrun(ov_ice_stream_select_pair(stream, pair));
    testrun(pair == stream->selected);
    testrun(OV_ICE_COMPLETED == stream->stun);
    // selected once
    testrun(ov_ice_stream_select_pair(stream, pair));

    testrun(!ov_ice_stream_cb_selected_srtp_ready(stream));

    testrun(fake_srtp(pair, "SRTP_AES128_CM_SHA1_80", OV_ICE_DTLS_ACTIVE));

    pair->srtp.ready = false;
    testrun(!ov_ice_stream_cb_selected_srtp_ready(stream));
    pair->srtp.ready = true;

    // not verified: nobody says the keys are the ones of the peer
    pair->dtls.verified = false;
    testrun(!ov_ice_stream_cb_selected_srtp_ready(stream));
    pair->dtls.verified = true;

    // keys which do not fit
    pair->srtp.key_len = OV_ICE_SRTP_KEY_MAX;
    testrun(!ov_ice_stream_cb_selected_srtp_ready(stream));
    pair->srtp.key_len = 16;

    // a profile we do not know
    testrun(fake_srtp(pair, "SRTP_NULL_SHA1_80", OV_ICE_DTLS_ACTIVE));
    testrun(!ov_ice_stream_cb_selected_srtp_ready(stream));

    // no role
    testrun(fake_srtp(pair, "SRTP_AES128_CM_SHA1_80", 0));
    testrun(!ov_ice_stream_cb_selected_srtp_ready(stream));

    // no SRTP of the session
    testrun(fake_srtp(pair, "SRTP_AES128_CM_SHA1_80", OV_ICE_DTLS_ACTIVE));
    srtp_t srtp_session = f.session->srtp.session;
    f.session->srtp.session = NULL;
    testrun(!ov_ice_stream_cb_selected_srtp_ready(stream));
    f.session->srtp.session = srtp_session;

    testrun(OV_ICE_FAILED == stream->srtp);
    testrun(OV_ICE_COMPLETED != stream->state);

    // and nothing is sent in clear
    testrun(-1 == ov_ice_stream_send_stream(stream, rtp, sizeof(rtp)));

    /* The active side (the client of DTLS) sends with the key of the
     * client and receives with the key of the server, each one followed
     * by its salt */

    testrun(ov_ice_stream_cb_selected_srtp_ready(stream));
    testrun(OV_ICE_COMPLETED == stream->srtp);

    testrun(0 == memcmp(stream->remote.key, pair->srtp.client.key, 16));
    testrun(0 == memcmp(stream->remote.key + 16, pair->srtp.client.salt, 14));
    testrun(0 == memcmp(stream->local.key, pair->srtp.server.key, 16));
    testrun(0 == memcmp(stream->local.key + 16, pair->srtp.server.salt, 14));

    // what we send has our SSRC, what the peer sends has any
    testrun(ssrc_specific == stream->remote.policy.ssrc.type);
    testrun(stream->local.ssrc == stream->remote.policy.ssrc.value);
    testrun(ssrc_any_inbound == stream->local.policy.ssrc.type);
    testrun(stream->remote.policy.key == stream->remote.key);
    testrun(stream->local.policy.key == stream->local.key);

    // DTLS is not marked as done: the stream is not completed by SRTP
    testrun(OV_ICE_COMPLETED != stream->dtls);
    testrun(OV_ICE_COMPLETED != stream->state);

    /* RTP is sent as SRTP of the SSRC of the stream, which the peer
     * reads with the key of the client */

    testrun(-1 == ov_ice_stream_send_stream(stream, NULL, sizeof(rtp)));
    testrun(-1 == ov_ice_stream_send_stream(stream, rtp, 11));
    testrun(-1 == ov_ice_stream_send_stream(stream, rtp,
                                            OV_UDP_PAYLOAD_OCTETS + 1));

    ssize_t out = ov_ice_stream_send_stream(stream, rtp, sizeof(rtp));
    testrun(out == (ssize_t)sizeof(rtp) + 10);

    ssize_t n = receive(peer, in, sizeof(in));
    testrun(n == out);

    uint32_t ssrc = htonl(stream->local.ssrc);
    testrun(0 == memcmp(in, rtp, 8));
    testrun(0 == memcmp(in + 8, &ssrc, 4));
    // encrypted
    testrun(0 != memcmp(in + 12, rtp + 12, sizeof(rtp) - 12));

    srtp_t rx = NULL;
    srtp_policy_t policy;
    memset(&policy, 0, sizeof(policy));
    testrun(ov_ice_srtp_policy_from_profile("SRTP_AES128_CM_SHA1_80",
                                            &policy.rtp, &policy.rtcp));

    uint8_t key[OV_ICE_SRTP_KEY_MAX] = {0};
    memcpy(key, pair->srtp.client.key, 16);
    memcpy(key + 16, pair->srtp.client.salt, 14);

    policy.ssrc.type = ssrc_any_inbound;
    policy.key = key;
    testrun(srtp_err_status_ok == srtp_create(&rx, &policy));

    int len = (int)n;
    testrun(srtp_err_status_ok == srtp_unprotect(rx, in, &len));
    testrun((int)sizeof(rtp) == len);
    testrun(0 == memcmp(in + 12, rtp + 12, sizeof(rtp) - 12));

    // not with the key of the server
    testrun(srtp_err_status_ok == srtp_dealloc(rx));
    memcpy(key, pair->srtp.server.key, 16);
    memcpy(key + 16, pair->srtp.server.salt, 14);
    testrun(srtp_err_status_ok == srtp_create(&rx, &policy));

    rtp[3] = 2;
    out = ov_ice_stream_send_stream(stream, rtp, sizeof(rtp));
    testrun(out == (ssize_t)sizeof(rtp) + 10);
    n = receive(peer, in, sizeof(in));
    testrun(n == out);
    len = (int)n;
    testrun(srtp_err_status_ok != srtp_unprotect(rx, in, &len));
    testrun(srtp_err_status_ok == srtp_dealloc(rx));

    /* Weak 32-bit SRTP profile is rejected */
    testrun(fake_srtp(pair, "SRTP_AES128_CM_SHA1_32", OV_ICE_DTLS_PASSIVE));
    testrun(!ov_ice_stream_cb_selected_srtp_ready(stream));

    /* Keys of a new association replace the ones in use: the passive
     * side (the server of DTLS) sends with the key of the server. The
     * peer announced its SSRC, nothing else is accepted. */

    testrun(fake_srtp(pair, "SRTP_AEAD_AES_128_GCM", OV_ICE_DTLS_PASSIVE));
    pair->srtp.salt_len = 12;
    stream->remote.ssrc = 1234;
    stream->dtls = OV_ICE_COMPLETED;

    testrun(ov_ice_stream_cb_selected_srtp_ready(stream));
    testrun(OV_ICE_COMPLETED == stream->srtp);

    testrun(0 == memcmp(stream->remote.key, pair->srtp.server.key, 16));
    testrun(0 == memcmp(stream->remote.key + 16, pair->srtp.server.salt, 12));
    testrun(0 == memcmp(stream->local.key, pair->srtp.client.key, 16));
    testrun(0 == memcmp(stream->local.key + 16, pair->srtp.client.salt, 12));

    testrun(ssrc_specific == stream->local.policy.ssrc.type);
    testrun(1234 == stream->local.policy.ssrc.value);

    // STUN, DTLS and SRTP are done: so is the stream
    testrun(OV_ICE_COMPLETED == stream->state);

    // 128 bit of authentication tag with AES-128-GCM
    rtp[3] = 3;
    out = ov_ice_stream_send_stream(stream, rtp, sizeof(rtp));
    testrun(out == (ssize_t)sizeof(rtp) + 16);
    testrun(out == receive(peer, in, sizeof(in)));

    close(peer);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The keys of fake_srtp are the same for each pair: these are the ones of
 * another DTLS association */
static void other_keys(ov_ice_pair *pair, uint8_t mask) {

    for (size_t i = 0; i < 16; i++) {
        pair->srtp.server.key[i] ^= mask;
        pair->srtp.client.key[i] ^= mask;
    }
}

/*----------------------------------------------------------------------------*/

/* The peer of a stream which is the client of DTLS: it sends with the key
 * of the server and reads what the stream sends with the key of the client.
 * The keys are copied: `key` is of the caller and outlives the session. */
static srtp_t peer_srtp(const ov_ice_pair *pair, bool sender,
                        uint8_t key[OV_ICE_SRTP_KEY_MAX]) {

    srtp_t out = NULL;
    srtp_policy_t policy;
    memset(&policy, 0, sizeof(policy));

    if (!ov_ice_srtp_policy_from_profile(pair->srtp.profile, &policy.rtp,
                                         &policy.rtcp))
        return NULL;

    memset(key, 0, OV_ICE_SRTP_KEY_MAX);

    if (sender) {
        memcpy(key, pair->srtp.server.key, 16);
        memcpy(key + 16, pair->srtp.server.salt, 14);
        policy.ssrc.type = ssrc_any_outbound;
    } else {
        memcpy(key, pair->srtp.client.key, 16);
        memcpy(key + 16, pair->srtp.client.salt, 14);
        policy.ssrc.type = ssrc_any_inbound;
    }

    policy.key = key;

    if (srtp_err_status_ok != srtp_create(&out, &policy))
        return NULL;

    return out;
}

/*----------------------------------------------------------------------------*/

#define SRTP_TEST_PAYLOAD "payload of a test"

/* SRTP of the peer with the SSRC and the sequence number, 0 on error */
static size_t peer_packet(srtp_t sender, uint8_t *buf, size_t size,
                          uint32_t ssrc, uint16_t seq) {

    if (size < 12 + sizeof(SRTP_TEST_PAYLOAD) + SRTP_MAX_TRAILER_LEN)
        return 0;

    memset(buf, 0, size);

    buf[0] = 0x80;
    buf[1] = 100;
    buf[2] = (uint8_t)(seq >> 8);
    buf[3] = (uint8_t)(seq & 0xff);
    buf[7] = 1;

    uint32_t u32 = htonl(ssrc);
    memcpy(buf + 8, &u32, 4);
    memcpy(buf + 12, SRTP_TEST_PAYLOAD, sizeof(SRTP_TEST_PAYLOAD));

    int len = 12 + (int)sizeof(SRTP_TEST_PAYLOAD);

    if (srtp_err_status_ok != srtp_protect(sender, buf, &len))
        return 0;

    return (size_t)len;
}

/*----------------------------------------------------------------------------*/

static void rtp_set(uint8_t *packet, uint16_t seq, uint32_t ts) {

    packet[0] = 0x80;
    packet[1] = 100;
    packet[2] = (uint8_t)(seq >> 8);
    packet[3] = (uint8_t)seq;
    packet[4] = (uint8_t)(ts >> 24);
    packet[5] = (uint8_t)(ts >> 16);
    packet[6] = (uint8_t)(ts >> 8);
    packet[7] = (uint8_t)ts;
    packet[8] = 0x12;
    packet[9] = 0x34;
    packet[10] = 0x56;
    packet[11] = 0x78;
}

static uint16_t rtp_seq(const uint8_t *packet) {
    return (uint16_t)((packet[2] << 8) | packet[3]);
}

static uint32_t rtp_ts(const uint8_t *packet) {
    return ((uint32_t)packet[4] << 24) | ((uint32_t)packet[5] << 16) |
           ((uint32_t)packet[6] << 8) | (uint32_t)packet[7];
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_rtp_sender_rebase(void) {

    ov_ice_rtp_sender sender = {0};
    uint8_t packet[12 + SRTP_MAX_TRAILER_LEN + 20] = {0};

    testrun(!ov_ice_rtp_sender_rebase(NULL, packet, 12));
    testrun(!ov_ice_rtp_sender_rebase(&sender, NULL, 12));
    testrun(!ov_ice_rtp_sender_rebase(&sender, packet, 11));
    testrun(!sender.started);

    // the first packets are unchanged
    rtp_set(packet, 20000, 960000);
    testrun(ov_ice_rtp_sender_rebase(&sender, packet, 32));
    testrun(20000 == rtp_seq(packet));
    testrun(960000 == rtp_ts(packet));

    rtp_set(packet, 20001, 960960);
    testrun(ov_ice_rtp_sender_rebase(&sender, packet, 32));
    testrun(20001 == rtp_seq(packet));
    testrun(960960 == rtp_ts(packet));
    testrun(960 == sender.ts_step);

    // packets lost
    rtp_set(packet, 20005, 964800);
    testrun(ov_ice_rtp_sender_rebase(&sender, packet, 32));
    testrun(20005 == rtp_seq(packet));
    testrun(0 == sender.rebased);

    // reordered, the state stays at the newest
    rtp_set(packet, 20003, 962880);
    testrun(ov_ice_rtp_sender_rebase(&sender, packet, 32));
    testrun(20003 == rtp_seq(packet));
    testrun(20005 == sender.last_out_seq);

    // the sender restarted
    rtp_set(packet, 100, 5000);
    testrun(ov_ice_rtp_sender_rebase(&sender, packet, 32));
    testrun(20006 == rtp_seq(packet));
    testrun(964800 + 960 == rtp_ts(packet));
    testrun(1 == sender.rebased);

    rtp_set(packet, 101, 5960);
    testrun(ov_ice_rtp_sender_rebase(&sender, packet, 32));
    testrun(20007 == rtp_seq(packet));
    testrun(964800 + 1920 == rtp_ts(packet));

    // one packet far ahead
    rtp_set(packet, 30101, 6920);
    testrun(ov_ice_rtp_sender_rebase(&sender, packet, 32));
    testrun(20008 == rtp_seq(packet));
    testrun(2 == sender.rebased);

    rtp_set(packet, 102, 7880);
    testrun(ov_ice_rtp_sender_rebase(&sender, packet, 32));
    testrun(20009 == rtp_seq(packet));

    // wrap around of the sequence is no jump
    ov_ice_rtp_sender wrap = {0};
    rtp_set(packet, 65535, 0);
    testrun(ov_ice_rtp_sender_rebase(&wrap, packet, 32));
    rtp_set(packet, 0, 960);
    testrun(ov_ice_rtp_sender_rebase(&wrap, packet, 32));
    testrun(0 == rtp_seq(packet));
    testrun(0 == wrap.rebased);

    // wrap around of sequence and timestamp together is no jump
    ov_ice_rtp_sender both = {0};
    rtp_set(packet, 65534, 0xFFFFFFFFu - 959);
    testrun(ov_ice_rtp_sender_rebase(&both, packet, 32));
    rtp_set(packet, 65535, 0xFFFFFFFFu);
    testrun(ov_ice_rtp_sender_rebase(&both, packet, 32));
    rtp_set(packet, 1, 1919);
    testrun(ov_ice_rtp_sender_rebase(&both, packet, 32));
    testrun(1 == rtp_seq(packet));
    testrun(1919 == rtp_ts(packet));
    testrun(0 == both.rebased);
    testrun(0 == (packet[1] & 0x80));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_ice_rtp_sender rebase_sender_at(uint16_t seq, uint32_t ts,
                                          uint8_t *packet) {

    ov_ice_rtp_sender sender = {0};

    for (uint16_t i = 0; i < 200; i++) {
        rtp_set(packet, (uint16_t)(seq + i), ts + 960u * i);
        ov_ice_rtp_sender_rebase(&sender, packet, 32);
    }

    return sender;
}

/*----------------------------------------------------------------------------*/

/* the timestamp is judged with the sequence */
int test_ov_ice_rtp_sender_rebase_timestamp(void) {

    uint8_t packet[12 + SRTP_MAX_TRAILER_LEN + 20] = {0};

    // last given: seq 1199, ts 50000 + 199 * 960
    uint32_t last_ts = 50000 + 199 * 960;
    ov_ice_rtp_sender sender = rebase_sender_at(1000, 50000, packet);
    testrun(0 == sender.rebased);
    testrun(960 == sender.ts_step);

    // (A) a sender restarted landing 3 behind with a new timestamp: no
    // reordering, rebased (marker set)
    rtp_set(packet, 1196, 777777);
    testrun(ov_ice_rtp_sender_rebase(&sender, packet, 32));
    testrun(1 == sender.rebased);
    testrun(1200 == rtp_seq(packet));
    testrun(last_ts + 960 == rtp_ts(packet));
    testrun(0x80 == (packet[1] & 0x80));

    // and goes on continuously
    rtp_set(packet, 1197, 777777 + 960);
    testrun(ov_ice_rtp_sender_rebase(&sender, packet, 32));
    testrun(1 == sender.rebased);
    testrun(1201 == rtp_seq(packet));
    testrun(last_ts + 1920 == rtp_ts(packet));
    testrun(0 == (packet[1] & 0x80));

    // (A) landing on the same sequence number with a new timestamp
    sender = rebase_sender_at(1000, 50000, packet);
    rtp_set(packet, 1199, 123);
    testrun(ov_ice_rtp_sender_rebase(&sender, packet, 32));
    testrun(1 == sender.rebased);
    testrun(1200 == rtp_seq(packet));

    // a restart landing 30 behind is beyond the reorder window
    sender = rebase_sender_at(1000, 50000, packet);
    rtp_set(packet, 1169, last_ts - 30 * 960);
    testrun(ov_ice_rtp_sender_rebase(&sender, packet, 32));
    testrun(1 == sender.rebased);
    testrun(1200 == rtp_seq(packet));

    // a real reordering is taken as is
    sender = rebase_sender_at(1000, 50000, packet);
    rtp_set(packet, 1197, last_ts - 2 * 960);
    testrun(ov_ice_rtp_sender_rebase(&sender, packet, 32));
    testrun(0 == sender.rebased);
    testrun(1197 == rtp_seq(packet));
    testrun(last_ts - 1920 == rtp_ts(packet));
    testrun(1199 == sender.last_out_seq);
    testrun(0 == (packet[1] & 0x80));

    // (B) a sender restarted landing 500 ahead with a new timestamp
    sender = rebase_sender_at(1000, 50000, packet);
    rtp_set(packet, 1699, 3000000000u);
    testrun(ov_ice_rtp_sender_rebase(&sender, packet, 32));
    testrun(1 == sender.rebased);
    testrun(1200 == rtp_seq(packet));
    testrun(last_ts + 960 == rtp_ts(packet));
    testrun(0x80 == (packet[1] & 0x80));

    // (B) ahead with a timestamp behind
    sender = rebase_sender_at(1000, 50000, packet);
    rtp_set(packet, 1201, 1000);
    testrun(ov_ice_rtp_sender_rebase(&sender, packet, 32));
    testrun(1 == sender.rebased);
    testrun(1200 == rtp_seq(packet));

    // 50 packets lost, the timestamp matches: no rebase
    sender = rebase_sender_at(1000, 50000, packet);
    rtp_set(packet, 1250, last_ts + 51 * 960);
    testrun(ov_ice_rtp_sender_rebase(&sender, packet, 32));
    testrun(0 == sender.rebased);
    testrun(1250 == rtp_seq(packet));
    testrun(last_ts + 51 * 960 == rtp_ts(packet));
    testrun(0 == (packet[1] & 0x80));

    // a pause of the sender (timestamp runs on) is no restart
    sender = rebase_sender_at(1000, 50000, packet);
    rtp_set(packet, 1200, last_ts + 48000 * 10);
    testrun(ov_ice_rtp_sender_rebase(&sender, packet, 32));
    testrun(0 == sender.rebased);
    testrun(last_ts + 48000 * 10 == rtp_ts(packet));

    // wrap around within lost packets
    sender = rebase_sender_at(65500, 0xFFFFFFFFu - 100 * 960, packet);
    testrun(0 == sender.rebased);
    uint32_t wts = 0xFFFFFFFFu - 100 * 960 + 199 * 960;
    rtp_set(packet, (uint16_t)(65500 + 199 + 40), wts + 40 * 960);
    testrun(ov_ice_rtp_sender_rebase(&sender, packet, 32));
    testrun(0 == sender.rebased);
    testrun((uint16_t)(65500 + 239) == rtp_seq(packet));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* seq 20000.. then 100: libsrtp refused the packets behind its window
 * (srtp_err_status_replay_old), with the sender rebased it protects them */
int test_ov_ice_rtp_sender_srtp(void) {

    testrun(ov_ice_init_srtp());

    uint8_t key[30] = {0};
    memset(key, 0x33, sizeof(key));

    srtp_policy_t policy = {0};
    srtp_crypto_policy_set_rtp_default(&policy.rtp);
    srtp_crypto_policy_set_rtcp_default(&policy.rtcp);
    policy.ssrc.type = ssrc_any_outbound;
    policy.key = key;

    srtp_t plain = NULL;
    testrun(srtp_err_status_ok == srtp_create(&plain, &policy));
    srtp_t rebased = NULL;
    testrun(srtp_err_status_ok == srtp_create(&rebased, &policy));

    policy.ssrc.type = ssrc_any_inbound;
    srtp_t receiver = NULL;
    testrun(srtp_err_status_ok == srtp_create(&receiver, &policy));

    ov_ice_rtp_sender sender = {0};
    uint8_t packet[12 + 20 + SRTP_MAX_TRAILER_LEN] = {0};
    int len = 0;

    for (uint16_t seq = 20000; seq < 20010; seq++) {

        rtp_set(packet, seq, (uint32_t)seq * 960);
        len = 32;
        testrun(srtp_err_status_ok == srtp_protect(plain, packet, &len));

        rtp_set(packet, seq, (uint32_t)seq * 960);
        testrun(ov_ice_rtp_sender_rebase(&sender, packet, 32));
        len = 32;
        testrun(srtp_err_status_ok == srtp_protect(rebased, packet, &len));
        testrun(srtp_err_status_ok == srtp_unprotect(receiver, packet, &len));
    }

    for (uint16_t seq = 100; seq < 110; seq++) {

        // without, each packet is refused
        rtp_set(packet, seq, (uint32_t)seq * 960);
        len = 32;
        testrun(srtp_err_status_ok != srtp_protect(plain, packet, &len));

        rtp_set(packet, seq, (uint32_t)seq * 960);
        testrun(ov_ice_rtp_sender_rebase(&sender, packet, 32));
        len = 32;
        testrun(srtp_err_status_ok == srtp_protect(rebased, packet, &len));
        testrun(srtp_err_status_ok == srtp_unprotect(receiver, packet, &len));
        testrun(20010 + (seq - 100) == rtp_seq(packet));
    }

    srtp_dealloc(plain);
    srtp_dealloc(rebased);
    srtp_dealloc(receiver);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_rtp_sender_error_log_due(void) {

    ov_ice_rtp_sender sender = {0};
    uint64_t suppressed = 99;

    testrun(ov_ice_rtp_sender_error_log_due(NULL, 1, NULL));

    testrun(ov_ice_rtp_sender_error_log_due(&sender, 1000, &suppressed));
    testrun(0 == suppressed);

    for (int i = 0; i < 100; i++) {
        testrun(!ov_ice_rtp_sender_error_log_due(&sender, 1000 + i * 1000,
                                                 &suppressed));
    }

    testrun(ov_ice_rtp_sender_error_log_due(
        &sender, 1000 + OV_ICE_RTP_SENDER_ERROR_LOG_USECS, &suppressed));
    testrun(100 == suppressed);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_srtp_learn(void) {

    testrun(ov_ice_init_srtp());

    uint8_t key[30] = {0};
    memset(key, 0x11, sizeof(key));
    uint8_t other[30] = {0};
    memset(other, 0x22, sizeof(other));

    srtp_policy_t policy = {0};
    srtp_crypto_policy_set_rtp_default(&policy.rtp);
    srtp_crypto_policy_set_rtcp_default(&policy.rtcp);
    policy.ssrc.type = ssrc_any_outbound;
    policy.key = key;

    srtp_t sender = NULL;
    testrun(srtp_err_status_ok == srtp_create(&sender, &policy));

    policy.key = other;
    srtp_t spoofer = NULL;
    testrun(srtp_err_status_ok == srtp_create(&spoofer, &policy));

    // the keys of the peer, for any SSRC
    policy.ssrc.type = ssrc_any_inbound;
    policy.key = key;

    srtp_t session = NULL;
    testrun(srtp_err_status_ok == srtp_create(&session, NULL));

    srtp_t probe = NULL;
    uint32_t roc = 0;
    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    int size = (int)peer_packet(sender, buf, sizeof(buf), 0x1234, 1);
    testrun(size > 12);

    testrun(!ov_ice_srtp_learn(NULL, &probe, &policy, buf, &size));
    testrun(!ov_ice_srtp_learn(session, NULL, &policy, buf, &size));
    testrun(!ov_ice_srtp_learn(session, &probe, NULL, buf, &size));
    testrun(!ov_ice_srtp_learn(session, &probe, &policy, NULL, &size));
    testrun(!ov_ice_srtp_learn(session, &probe, &policy, buf, NULL));
    int small = 11;
    testrun(!ov_ice_srtp_learn(session, &probe, &policy, buf, &small));
    testrun(!probe);

    /* A packet with other keys leaves nothing within libsrtp, and keeps
     * the probe for the next one */

    uint8_t spoofed[OV_UDP_PAYLOAD_OCTETS] = {0};
    int spoofed_size =
        (int)peer_packet(spoofer, spoofed, sizeof(spoofed), 0x5678, 1);
    testrun(
        !ov_ice_srtp_learn(session, &probe, &policy, spoofed, &spoofed_size));
    testrun(probe);
    testrun(srtp_err_status_ok != srtp_get_stream_roc(session, 0x5678, &roc));

    // the packet of the peer gives the keys to its SSRC
    testrun(ov_ice_srtp_learn(session, &probe, &policy, buf, &size));
    testrun(12 + (int)sizeof(SRTP_TEST_PAYLOAD) == size);
    testrun(0 ==
            memcmp(buf + 12, SRTP_TEST_PAYLOAD, sizeof(SRTP_TEST_PAYLOAD)));
    testrun(!probe);
    testrun(srtp_err_status_ok == srtp_get_stream_roc(session, 0x1234, &roc));

    // the next one of the SSRC is unprotected with its keys
    size = (int)peer_packet(sender, buf, sizeof(buf), 0x1234, 2);
    testrun(srtp_err_status_ok == srtp_unprotect(session, buf, &size));

    testrun(srtp_err_status_ok == srtp_dealloc(session));
    testrun(srtp_err_status_ok == srtp_dealloc(spoofer));
    testrun(srtp_err_status_ok == srtp_dealloc(sender));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The packet of peer_packet was handed to the user as packet number count
 * of the stream, decrypted, with the SSRC of the stream */
static bool peer_packet_delivered(size_t count, const ov_ice_stream *stream) {

    uint32_t u32 = 0;
    memcpy(&u32, fixture_io.buffer + 8, 4);

    return (count == fixture_io.count) &&
           (stream->index == fixture_io.stream_id) &&
           (12 + sizeof(SRTP_TEST_PAYLOAD) == fixture_io.size) &&
           (stream->local.ssrc == ntohl(u32)) &&
           (0 == memcmp(SRTP_TEST_PAYLOAD, fixture_io.buffer + 12,
                        sizeof(SRTP_TEST_PAYLOAD)));
}

/*----------------------------------------------------------------------------*/

/* A stream with a selected pair to a socket of the test, which has the
 * keys of a DTLS association where the stream is the client */
static ov_ice_pair *srtp_pair(ov_ice_stream *stream, int *peer, uint8_t mask) {

    uint16_t port = 0;
    *peer = test_socket(&port);

    ov_ice_pair *pair = ov_ice_pair_create(stream, stream->candidates.local,
                                           remote_candidate(stream, port, 5));

    if (!pair || !ov_ice_stream_select_pair(stream, pair))
        return NULL;

    if (!fake_srtp(pair, "SRTP_AES128_CM_SHA1_80", OV_ICE_DTLS_ACTIVE))
        return NULL;

    other_keys(pair, mask);
    return pair;
}

/*----------------------------------------------------------------------------*/

/* What the stream sends is SRTP the peer reads with the keys of the pair */
static bool sends_with_keys_of(ov_ice_stream *stream, int peer,
                               const ov_ice_pair *pair, uint16_t seq) {

    uint8_t rtp[40] = {0x80, 100, 0, 0, 0, 0, 0, 160, 0xAA, 0xBB, 0xCC, 0xDD};
    rtp[2] = (uint8_t)(seq >> 8);
    rtp[3] = (uint8_t)(seq & 0xff);
    for (size_t i = 12; i < sizeof(rtp); i++)
        rtp[i] = (uint8_t)i;

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t key[OV_ICE_SRTP_KEY_MAX] = {0};

    ssize_t out = ov_ice_stream_send_stream(stream, rtp, sizeof(rtp));
    if (out != (ssize_t)sizeof(rtp) + 10)
        return false;

    if (out != receive(peer, in, sizeof(in)))
        return false;

    srtp_t rx = peer_srtp(pair, false, key);
    if (!rx)
        return false;

    int len = (int)out;
    bool ok = (srtp_err_status_ok == srtp_unprotect(rx, in, &len)) &&
              ((int)sizeof(rtp) == len) &&
              (0 == memcmp(in + 12, rtp + 12, sizeof(rtp) - 12));

    srtp_dealloc(rx);
    return ok;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_stream_srtp_streams_without_ssrc(void) {

    /* Two streams of one session, and the peer announced no SSRC for
     * either of them: both get their keys, and each one reads the media
     * of its own DTLS association. (The second one failed: both asked
     * libsrtp for "any SSRC" in the one SRTP session they share, which
     * takes that once.) */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *first = f.session->streams;
    ov_ice_stream *second = ov_node_next(first);
    testrun(first && second);
    testrun(0 == first->remote.ssrc);
    testrun(0 == second->remote.ssrc);

    int peer1 = -1;
    int peer2 = -1;

    ov_ice_pair *pair1 = srtp_pair(first, &peer1, 0x00);
    ov_ice_pair *pair2 = srtp_pair(second, &peer2, 0x5a);
    testrun(pair1 && pair2);
    testrun(0 != memcmp(pair1->srtp.server.key, pair2->srtp.server.key, 16));

    testrun(ov_ice_stream_cb_selected_srtp_ready(first));
    testrun(OV_ICE_COMPLETED == first->srtp);
    testrun(ov_ice_stream_cb_selected_srtp_ready(second));
    testrun(OV_ICE_COMPLETED == second->srtp);

    uint8_t key1[OV_ICE_SRTP_KEY_MAX] = {0};
    uint8_t key2[OV_ICE_SRTP_KEY_MAX] = {0};

    srtp_t sender1 = peer_srtp(pair1, true, key1);
    srtp_t sender2 = peer_srtp(pair2, true, key2);
    testrun(sender1 && sender2);

    /* Each peer at the address of its pair: keys are tried for datagrams
     * of the pair selected (or one which was checked) only */

    ov_socket_data from1 = {0};
    strcpy(from1.host, "127.0.0.1");
    from1.port = pair1->remote->port;

    ov_socket_data from2 = from1;
    from2.port = pair2->remote->port;

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};

    /* The keys of one stream are not the keys of the other one: nothing
     * is handed on, and the SSRC is not taken as the one of the peer */

    size_t len = peer_packet(sender1, buf, sizeof(buf), 0x0a0a0a01, 1);
    testrun(len > 12);
    testrun(ov_ice_base_i_io_dispatch(second->bases, buf, len, &from2));

    len = peer_packet(sender2, buf, sizeof(buf), 0x0b0b0b01, 1);
    testrun(len > 12);
    testrun(ov_ice_base_i_io_dispatch(first->bases, buf, len, &from1));

    testrun(0 == fixture_io.count);
    testrun(!first->remote.ssrc_is_seen);
    testrun(!second->remote.ssrc_is_seen);

    /* Each stream with its own keys */

    len = peer_packet(sender1, buf, sizeof(buf), 0x0a0a0a02, 1);
    testrun(ov_ice_base_i_io_dispatch(first->bases, buf, len, &from1));
    testrun(peer_packet_delivered(1, first));
    testrun(first->remote.ssrc_is_seen);
    testrun(0x0a0a0a02 == first->remote.ssrc_seen);
    testrun(!second->remote.ssrc_is_seen);

    len = peer_packet(sender2, buf, sizeof(buf), 0x0b0b0b02, 1);
    testrun(ov_ice_base_i_io_dispatch(second->bases, buf, len, &from2));
    testrun(peer_packet_delivered(2, second));
    testrun(second->remote.ssrc_is_seen);
    testrun(0x0b0b0b02 == second->remote.ssrc_seen);

    // and the next ones
    len = peer_packet(sender1, buf, sizeof(buf), 0x0a0a0a02, 2);
    testrun(ov_ice_base_i_io_dispatch(first->bases, buf, len, &from1));
    testrun(peer_packet_delivered(3, first));

    len = peer_packet(sender2, buf, sizeof(buf), 0x0b0b0b02, 2);
    testrun(ov_ice_base_i_io_dispatch(second->bases, buf, len, &from2));
    testrun(peer_packet_delivered(4, second));

    /* The SSRC of the peer of one stream, with the keys of the other */

    len = peer_packet(sender2, buf, sizeof(buf), 0x0a0a0a02, 3);
    testrun(ov_ice_base_i_io_dispatch(first->bases, buf, len, &from1));
    len = peer_packet(sender1, buf, sizeof(buf), 0x0b0b0b02, 3);
    testrun(ov_ice_base_i_io_dispatch(second->bases, buf, len, &from2));
    testrun(4 == fixture_io.count);

    // which did no harm to the stream
    len = peer_packet(sender1, buf, sizeof(buf), 0x0a0a0a02, 4);
    testrun(ov_ice_base_i_io_dispatch(first->bases, buf, len, &from1));
    testrun(peer_packet_delivered(5, first));

    /* What is sent is of the keys of the stream as well */

    testrun(sends_with_keys_of(first, peer1, pair1, 1));
    testrun(sends_with_keys_of(second, peer2, pair2, 1));

    testrun(srtp_err_status_ok == srtp_dealloc(sender1));
    testrun(srtp_err_status_ok == srtp_dealloc(sender2));

    close(peer1);
    close(peer2);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_stream_srtp_rekey_without_ssrc(void) {

    /* Keys of a new DTLS association for a stream whose peer announced no
     * SSRC: they replace the ones in use. (It failed, and left the stream
     * without SRTP: "any SSRC" cannot be removed from an SRTP session of
     * libsrtp, and not be added twice.) */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;
    testrun(0 == stream->remote.ssrc);

    int peer = -1;
    ov_ice_pair *pair = srtp_pair(stream, &peer, 0x00);
    testrun(pair);

    testrun(ov_ice_stream_cb_selected_srtp_ready(stream));
    testrun(OV_ICE_COMPLETED == stream->srtp);

    uint8_t key_old[OV_ICE_SRTP_KEY_MAX] = {0};
    uint8_t key_new[OV_ICE_SRTP_KEY_MAX] = {0};

    srtp_t sender_old = peer_srtp(pair, true, key_old);
    testrun(sender_old);

    // the peer at the address of the pair selected
    ov_socket_data from = {0};
    strcpy(from.host, "127.0.0.1");
    from.port = pair->remote->port;

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};

    // without media so far: no SSRC was seen
    testrun(ov_ice_stream_cb_selected_srtp_ready(stream));
    testrun(OV_ICE_COMPLETED == stream->srtp);
    testrun(!stream->remote.ssrc_is_seen);

    size_t len = peer_packet(sender_old, buf, sizeof(buf), 0x0a0a0a01, 1);
    testrun(ov_ice_base_i_io_dispatch(stream->bases, buf, len, &from));
    testrun(peer_packet_delivered(1, stream));
    testrun(stream->remote.ssrc_is_seen);
    testrun(sends_with_keys_of(stream, peer, pair, 1));

    /* New keys, with media in both directions before */

    ov_ice_pair old = *pair;
    other_keys(pair, 0xa5);

    testrun(ov_ice_stream_cb_selected_srtp_ready(stream));
    testrun(OV_ICE_COMPLETED == stream->srtp);

    // the peer may start with another SSRC
    testrun(!stream->remote.ssrc_is_seen);
    testrun(0 == stream->remote.ssrc_seen);

    srtp_t sender_new = peer_srtp(pair, true, key_new);
    testrun(sender_new);

    // the old keys are gone, for the old SSRC and for a new one
    len = peer_packet(sender_old, buf, sizeof(buf), 0x0a0a0a01, 2);
    testrun(ov_ice_base_i_io_dispatch(stream->bases, buf, len, &from));
    len = peer_packet(sender_old, buf, sizeof(buf), 0x0a0a0a02, 1);
    testrun(ov_ice_base_i_io_dispatch(stream->bases, buf, len, &from));
    testrun(1 == fixture_io.count);
    testrun(!stream->remote.ssrc_is_seen);

    /* The sequence number starts again: the state of the old keys
     * (replay protection, rollover counter) is not the one of the new */

    len = peer_packet(sender_new, buf, sizeof(buf), 0x0a0a0a01, 1);
    testrun(ov_ice_base_i_io_dispatch(stream->bases, buf, len, &from));
    testrun(peer_packet_delivered(2, stream));
    testrun(stream->remote.ssrc_is_seen);
    testrun(0x0a0a0a01 == stream->remote.ssrc_seen);

    // sent with the new keys, not with the old ones
    testrun(sends_with_keys_of(stream, peer, pair, 1));
    testrun(!sends_with_keys_of(stream, peer, &old, 2));

    /* Once more, and the peer uses another SSRC from here on */

    other_keys(pair, 0x3c);
    testrun(ov_ice_stream_cb_selected_srtp_ready(stream));
    testrun(OV_ICE_COMPLETED == stream->srtp);

    testrun(srtp_err_status_ok == srtp_dealloc(sender_new));
    sender_new = peer_srtp(pair, true, key_new);
    testrun(sender_new);

    len = peer_packet(sender_new, buf, sizeof(buf), 0x0c0c0c01, 1);
    testrun(ov_ice_base_i_io_dispatch(stream->bases, buf, len, &from));
    testrun(peer_packet_delivered(3, stream));
    testrun(0x0c0c0c01 == stream->remote.ssrc_seen);
    testrun(sends_with_keys_of(stream, peer, pair, 1));

    /* The same for a peer which announced its SSRC */

    stream->remote.ssrc = 0x0d0d0d01;
    other_keys(pair, 0x77);
    testrun(ov_ice_stream_cb_selected_srtp_ready(stream));
    testrun(OV_ICE_COMPLETED == stream->srtp);

    testrun(srtp_err_status_ok == srtp_dealloc(sender_new));
    sender_new = peer_srtp(pair, true, key_new);
    testrun(sender_new);

    // not the SSRC announced
    len = peer_packet(sender_new, buf, sizeof(buf), 0x0c0c0c01, 1);
    testrun(ov_ice_base_i_io_dispatch(stream->bases, buf, len, &from));
    testrun(3 == fixture_io.count);

    len = peer_packet(sender_new, buf, sizeof(buf), 0x0d0d0d01, 1);
    testrun(ov_ice_base_i_io_dispatch(stream->bases, buf, len, &from));
    testrun(peer_packet_delivered(4, stream));

    other_keys(pair, 0x11);
    testrun(ov_ice_stream_cb_selected_srtp_ready(stream));
    testrun(OV_ICE_COMPLETED == stream->srtp);

    testrun(srtp_err_status_ok == srtp_dealloc(sender_new));
    sender_new = peer_srtp(pair, true, key_new);
    testrun(sender_new);

    len = peer_packet(sender_new, buf, sizeof(buf), 0x0d0d0d01, 1);
    testrun(ov_ice_base_i_io_dispatch(stream->bases, buf, len, &from));
    testrun(peer_packet_delivered(5, stream));
    testrun(sends_with_keys_of(stream, peer, pair, 1));

    testrun(srtp_err_status_ok == srtp_dealloc(sender_old));
    testrun(srtp_err_status_ok == srtp_dealloc(sender_new));

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_ice_candidate *local_candidate(ov_ice_stream *stream,
                                         ov_ice_candidate_type type,
                                         uint32_t priority) {

    ov_ice_candidate *c = ov_ice_candidate_create(stream);

    if (!c)
        return NULL;

    c->type = type;
    c->transport = UDP;
    c->component_id = 1;
    c->priority = priority;
    c->port = (uint16_t)(1000 + priority);
    c->base = stream->bases;
    c->gathering = OV_ICE_GATHERING_SUCCESS;
    strcpy(c->addr, "127.0.0.1");
    strcpy((char *)c->foundation, "1");

    ov_node_push((void **)&stream->candidates.local, c);
    return c;
}

/*----------------------------------------------------------------------------*/

static bool local_candidate_drop(ov_ice_stream *stream, ov_ice_candidate *c) {

    ov_node_remove_if_included((void **)&stream->candidates.local, c);
    c->base = NULL;
    return (NULL == ov_ice_candidate_free(c));
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_stream_default_candidate(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;
    ov_sdp_description desc = {0};

    ov_ice_candidate *host = stream->candidates.local;
    testrun(host);
    testrun(OV_ICE_HOST == host->type);
    testrun(NULL == ov_node_next(host));
    testrun(host == ov_ice_stream_select_default_candidate(stream));

    /* The more likely a candidate is to work the more it is the default:
     * host, server reflexive, peer reflexive, relayed */

    ov_ice_candidate *host2 = local_candidate(stream, OV_ICE_HOST, 1);
    testrun(host2);
    // some other host is not better than the one we have
    testrun(host == ov_ice_stream_select_default_candidate(stream));

    ov_ice_candidate *srflx =
        local_candidate(stream, OV_ICE_SERVER_REFLEXIVE, 2);
    testrun(srflx);
    testrun(srflx == ov_ice_stream_select_default_candidate(stream));

    ov_ice_candidate *host3 = local_candidate(stream, OV_ICE_HOST, 3);
    ov_ice_candidate *srflx2 =
        local_candidate(stream, OV_ICE_SERVER_REFLEXIVE, 4);
    testrun(host3);
    testrun(srflx2);
    // neither a host nor another server reflexive one replaces it
    testrun(srflx == ov_ice_stream_select_default_candidate(stream));

    ov_ice_candidate *relay = local_candidate(stream, OV_ICE_RELAYED, 5);
    testrun(relay);
    testrun(relay == ov_ice_stream_select_default_candidate(stream));

    ov_ice_candidate *relay2 = local_candidate(stream, OV_ICE_RELAYED, 6);
    ov_ice_candidate *srflx3 =
        local_candidate(stream, OV_ICE_SERVER_REFLEXIVE, 7);
    ov_ice_candidate *host4 = local_candidate(stream, OV_ICE_HOST, 8);
    testrun(relay2);
    testrun(srflx3);
    testrun(host4);
    // the first relayed one stays
    testrun(relay == ov_ice_stream_select_default_candidate(stream));

    ov_sdp_connection c = ov_ice_stream_get_connection(stream, &desc);
    testrun(c.address == relay->addr);
    testrun(1005 == desc.media.port);

    // relayed ones which are not gathered are none
    relay->gathering = OV_ICE_GATHERING;
    testrun(relay2 == ov_ice_stream_select_default_candidate(stream));
    relay2->gathering = OV_ICE_GATHERING_FAILED;
    testrun(srflx == ov_ice_stream_select_default_candidate(stream));

    /* A candidate of some unknown type changes nothing, and is replaced
     * by a host if it is the first one */

    ov_ice_candidate *unknown = local_candidate(stream, OV_ICE_INVALID, 9);
    testrun(unknown);
    testrun(srflx == ov_ice_stream_select_default_candidate(stream));

    host->gathering = OV_ICE_GATHERING_FAILED;
    host2->gathering = OV_ICE_GATHERING_FAILED;
    host3->gathering = OV_ICE_GATHERING_FAILED;
    srflx->gathering = OV_ICE_GATHERING_FAILED;
    srflx2->gathering = OV_ICE_GATHERING_FAILED;
    srflx3->gathering = OV_ICE_GATHERING_FAILED;
    host4->gathering = OV_ICE_GATHERING_FAILED;
    testrun(unknown == ov_ice_stream_select_default_candidate(stream));

    testrun(ov_node_remove_if_included((void **)&stream->candidates.local,
                                       unknown));
    testrun(ov_node_insert_before((void **)&stream->candidates.local, unknown,
                                  host));
    testrun(unknown == stream->candidates.local);
    testrun(unknown == ov_ice_stream_select_default_candidate(stream));

    host4->gathering = OV_ICE_GATHERING_SUCCESS;
    testrun(host4 == ov_ice_stream_select_default_candidate(stream));

    /* A peer reflexive one is used whenever it is seen */

    ov_ice_candidate *prflx =
        local_candidate(stream, OV_ICE_PEER_REFLEXIVE, 10);
    testrun(prflx);
    testrun(prflx == ov_ice_stream_select_default_candidate(stream));

    /* The connection is of the family of the interface */

    c = ov_ice_stream_get_connection(stream, &desc);
    testrun(0 == strcmp("IP4", c.addrtype));
    testrun(1010 == desc.media.port);

    sa_family_t family = stream->bases->local.data.sa.ss_family;
    testrun(AF_INET == family);

    stream->bases->local.data.sa.ss_family = AF_INET6;
    desc.media.port = 0;
    c = ov_ice_stream_get_connection(stream, &desc);
    testrun(0 == strcmp("IP6", c.addrtype));
    testrun(0 == strcmp("IN", c.nettype));
    testrun(c.address == prflx->addr);
    testrun(1010 == desc.media.port);

    stream->bases->local.data.sa.ss_family = AF_UNIX;
    desc.media.port = 0;
    c = ov_ice_stream_get_connection(stream, &desc);
    testrun(NULL == c.address);
    testrun(NULL == c.addrtype);
    testrun(0 == desc.media.port);

    stream->bases->local.data.sa.ss_family = family;

    // a candidate which is of no interface
    prflx->base = NULL;
    c = ov_ice_stream_get_connection(stream, &desc);
    testrun(NULL == c.address);

    testrun(local_candidate_drop(stream, prflx));
    testrun(local_candidate_drop(stream, unknown));
    testrun(local_candidate_drop(stream, host4));
    testrun(local_candidate_drop(stream, srflx3));
    testrun(local_candidate_drop(stream, relay2));
    testrun(local_candidate_drop(stream, relay));
    testrun(local_candidate_drop(stream, srflx2));
    testrun(local_candidate_drop(stream, host3));
    testrun(local_candidate_drop(stream, srflx));
    testrun(local_candidate_drop(stream, host2));
    testrun(host == stream->candidates.local);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_stream_sort_priority(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;

    testrun(!ov_ice_stream_sort_priority(NULL));
    testrun(!ov_ice_stream_recalculate_priorities(NULL));

    ov_ice_candidate *host = stream->candidates.local;
    host->priority = 50;

    // one candidate is in order
    testrun(ov_ice_stream_sort_priority(stream));
    testrun(host == stream->candidates.local);

    ov_ice_candidate *c[5] = {0};
    uint32_t priority[5] = {90, 10, 70, 90, 60};

    for (size_t i = 0; i < 5; i++) {
        c[i] = local_candidate(stream, OV_ICE_HOST, priority[i]);
        testrun(c[i]);
    }

    testrun(6 == ov_node_count(stream->candidates.local));
    testrun(ov_ice_stream_sort_priority(stream));
    testrun(6 == ov_node_count(stream->candidates.local));

    /* Highest priority first, the same priority in the order of before */

    ov_ice_candidate *walk = stream->candidates.local;
    testrun(c[0] == walk);
    walk = ov_node_next(walk);
    testrun(c[3] == walk);
    walk = ov_node_next(walk);
    testrun(c[2] == walk);
    walk = ov_node_next(walk);
    testrun(c[4] == walk);
    walk = ov_node_next(walk);
    testrun(host == walk);
    walk = ov_node_next(walk);
    testrun(c[1] == walk);
    testrun(NULL == ov_node_next(walk));

    // sorted once more: the same
    testrun(ov_ice_stream_sort_priority(stream));
    testrun(c[0] == stream->candidates.local);
    testrun(c[3] == ov_node_next(c[0]));
    testrun(NULL == ov_node_next(c[1]));

    /* The priority of a pair is of the role of the session (RFC 8445
     * 6.1.2.3): 2^32 * MIN(G,D) + 2 * MAX(G,D) + (G > D ? 1 : 0), G of
     * the controlling agent */

    ov_ice_candidate *remote = remote_candidate(stream, 4000, 20);
    testrun(remote);

    ov_ice_pair *first = ov_ice_pair_create(stream, c[0], remote);
    ov_ice_pair *second = ov_ice_pair_create(stream, c[1], remote);
    testrun(first);
    testrun(second);

    f.session->controlling = true;
    testrun(ov_ice_stream_recalculate_priorities(stream));
    testrun((((uint64_t)20) << 32) + 2 * 90 + 1 == first->priority);
    testrun((((uint64_t)10) << 32) + 2 * 20 + 0 == second->priority);

    f.session->controlling = false;
    testrun(ov_ice_stream_recalculate_priorities(stream));
    testrun((((uint64_t)20) << 32) + 2 * 90 + 0 == first->priority);
    testrun((((uint64_t)10) << 32) + 2 * 20 + 1 == second->priority);

    first = ov_ice_pair_free(first);
    second = ov_ice_pair_free(second);

    for (size_t i = 0; i < 5; i++)
        testrun(local_candidate_drop(stream, c[i]));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_stream_trickle_candidates(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    struct trickle_record *rec = &fixture_record;
    memset(rec, 0, sizeof(*rec));

    ov_ice_stream *stream = ov_node_next(f.session->streams);
    testrun(stream);
    testrun(1 == stream->index);

    ov_ice_candidate *host = stream->candidates.local;
    testrun(host);

    testrun(!ov_ice_stream_trickle_candidates(NULL));

    /* Nothing is told before the offer or answer is out */

    host->trickled = false;
    stream->local.gathered = false;
    stream->local.ended = false;
    f.session->trickling_started = false;

    testrun(ov_ice_stream_trickle_candidates(stream));
    testrun(0 == rec->candidates);
    testrun(0 == rec->end_of_candidates);
    testrun(!host->trickled);
    testrun(!stream->local.gathered);

    /* Candidates which are gathered are told once, the end of them when
     * no candidate is left to gather */

    ov_ice_candidate *srflx =
        local_candidate(stream, OV_ICE_SERVER_REFLEXIVE, 2);
    testrun(srflx);
    srflx->gathering = OV_ICE_GATHERING;

    f.session->trickling_started = true;

    testrun(ov_ice_stream_trickle_candidates(stream));
    testrun(1 == rec->candidates);
    testrun(1 == rec->stream_id);
    testrun(host->port == rec->port);
    testrun(0 == strcmp(stream->uuid, rec->ufrag));
    testrun(host->trickled);
    testrun(host->string);
    testrun(!srflx->trickled);
    testrun(0 == rec->end_of_candidates);
    testrun(!stream->local.gathered);

    // nothing new
    testrun(ov_ice_stream_trickle_candidates(stream));
    testrun(1 == rec->candidates);
    testrun(0 == rec->end_of_candidates);

    // by ov_ice_stream_update as long as not all are gathered
    srflx->gathering = OV_ICE_GATHERING_SUCCESS;
    testrun(!ov_ice_stream_update(NULL));
    testrun(ov_ice_stream_update(stream));
    testrun(2 == rec->candidates);
    testrun(1002 == rec->port);
    testrun(srflx->trickled);
    testrun(1 == rec->end_of_candidates);
    testrun(1 == rec->stream_id);
    testrun(stream->local.gathered);

    // the end is told once
    testrun(ov_ice_stream_trickle_candidates(stream));
    testrun(1 == rec->end_of_candidates);

    /* A candidate which failed is not told, and nothing to wait for */

    stream->local.gathered = false;
    stream->local.ended = false;
    memset(rec, 0, sizeof(*rec));

    ov_ice_candidate *relay = local_candidate(stream, OV_ICE_RELAYED, 3);
    testrun(relay);
    relay->gathering = OV_ICE_GATHERING_FAILED;

    testrun(ov_ice_stream_trickle_candidates(stream));
    testrun(0 == rec->candidates);
    testrun(!relay->trickled);

    testrun(local_candidate_drop(stream, relay));
    testrun(local_candidate_drop(stream, srflx));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_stream_update(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;
    ov_ice_candidate *local = stream->candidates.local;

    stream->local.gathered = true;
    stream->remote.gathered = false;
    f.session->trickling_started = true;

    /* STUN, DTLS and SRTP done: the stream is */

    stream->stun = OV_ICE_COMPLETED;
    stream->dtls = OV_ICE_COMPLETED;
    testrun(ov_ice_stream_update(stream));
    testrun(OV_ICE_COMPLETED != stream->state);

    stream->srtp = OV_ICE_COMPLETED;
    testrun(ov_ice_stream_update(stream));
    testrun(OV_ICE_COMPLETED == stream->state);

    stream->stun = OV_ICE_INIT;
    stream->dtls = OV_ICE_INIT;
    stream->srtp = OV_ICE_INIT;
    stream->state = OV_ICE_RUNNING;

    /* Pairs: 4 of them, priorities in the order they are created */

    ov_ice_pair *pair[4] = {0};

    for (size_t i = 0; i < 4; i++) {
        pair[i] = ov_ice_pair_create(
            stream, local,
            remote_candidate(stream, (uint16_t)(4000 + i), 100 - (uint32_t)i));
        testrun(pair[i]);
        pair[i]->state = OV_ICE_PAIR_FAILED;
    }

    /* The peer may still tell candidates: failed pairs are no failure */

    testrun(ov_ice_stream_update(stream));
    testrun(OV_ICE_RUNNING == stream->state);

    /* The peer is done, and so are all pairs: failed */

    stream->remote.gathered = true;
    pair[2]->state = OV_ICE_PAIR_WAITING;
    testrun(ov_ice_stream_update(stream));
    testrun(OV_ICE_RUNNING == stream->state);

    pair[2]->state = OV_ICE_PAIR_FAILED;
    testrun(ov_ice_stream_update(stream));
    testrun(OV_ICE_FAILED == stream->state);

    stream->state = OV_ICE_RUNNING;

    /* Valid pairs are nominated by the controlling side, once
     * nominations are started, after 5 checks which succeeded: the one
     * with the highest priority */

    pair[0]->state = OV_ICE_PAIR_FROZEN;
    pair[1]->state = OV_ICE_PAIR_SUCCESS;
    pair[2]->state = OV_ICE_PAIR_SUCCESS;
    pair[3]->state = OV_ICE_PAIR_WAITING;

    pair[1]->success_count = 5;
    pair[2]->success_count = 7;

    testrun(ov_list_queue_push(stream->valid, pair[2]));
    testrun(ov_list_queue_push(stream->valid, pair[1]));
    testrun(ov_list_queue_push(stream->trigger, pair[3]));

    f.session->controlling = false;
    f.session->nominate_started = true;
    testrun(ov_ice_stream_update(stream));
    testrun(!pair[1]->nominated);
    testrun(!pair[2]->nominated);

    f.session->controlling = true;
    f.session->nominate_started = false;
    testrun(ov_ice_stream_update(stream));
    testrun(!pair[1]->nominated);
    testrun(!pair[2]->nominated);
    testrun(0 == ov_list_get_pos(stream->trigger, pair[1]));

    f.session->nominate_started = true;

    // not enough checks yet
    pair[1]->success_count = 4;
    pair[2]->success_count = 4;
    testrun(ov_ice_stream_update(stream));
    testrun(!pair[1]->nominated);
    testrun(!pair[2]->nominated);

    pair[1]->success_count = 5;
    pair[2]->success_count = 7;
    testrun(pair[1]->priority > pair[2]->priority);

    testrun(ov_ice_stream_update(stream));
    testrun(pair[1]->nominated);
    testrun(!pair[2]->nominated);
    // a check with the nomination is triggered
    testrun(0 != ov_list_get_pos(stream->trigger, pair[1]));
    testrun(2 == ov_list_count(stream->trigger));

    // nothing is failed by that
    testrun(OV_ICE_PAIR_FROZEN == pair[0]->state);
    testrun(OV_ICE_PAIR_WAITING == pair[3]->state);

    /* Once a pair is nominated: no other one is, and what was not checked
     * yet is not checked any longer */

    pair[2]->success_count = 100;
    testrun(ov_ice_stream_update(stream));
    testrun(pair[1]->nominated);
    testrun(!pair[2]->nominated);

    testrun(OV_ICE_PAIR_FAILED == pair[0]->state);
    testrun(OV_ICE_PAIR_FAILED == pair[3]->state);
    testrun(OV_ICE_PAIR_SUCCESS == pair[1]->state);
    testrun(OV_ICE_PAIR_SUCCESS == pair[2]->state);
    testrun(0 == ov_list_get_pos(stream->trigger, pair[3]));
    testrun(1 == ov_list_count(stream->trigger));
    testrun(4 == ov_node_count(stream->pairs));
    testrun(OV_ICE_RUNNING == stream->state);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool candidate_test_timer(uint32_t id, void *data) {

    UNUSED(id);
    int *called = data;
    *called += 1;
    return true;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_stream_candidate_free(void) {

    /* Whatever points to a candidate is gone with it: pairs,
     * transactions, timers, the lists of the stream and of the base */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;
    ov_ice_base *base = stream->bases;
    ov_ice_candidate *local = stream->candidates.local;
    testrun(base);
    testrun(local);

    /* A remote candidate */

    ov_ice_candidate *first = remote_candidate(stream, 4001, 5);
    ov_ice_candidate *second = remote_candidate(stream, 4002, 6);
    testrun(first);
    testrun(second);

    ov_ice_pair *pair_first = ov_ice_pair_create(stream, local, first);
    ov_ice_pair *pair_second = ov_ice_pair_create(stream, local, second);
    testrun(pair_first);
    testrun(pair_second);
    testrun(2 == ov_node_count(stream->pairs));

    uint8_t tid_first[13] = {0};
    uint8_t tid_second[13] = {0};
    testrun(ov_ice_transaction_create(f.ice, tid_first, 13, first));
    testrun(ov_ice_transaction_create(f.ice, tid_second, 13, second));

    testrun(NULL == ov_ice_candidate_free(first));

    testrun(1 == ov_node_count(stream->pairs));
    testrun(pair_second == stream->pairs);
    testrun(1 == ov_node_count(stream->candidates.remote));
    testrun(second == stream->candidates.remote);
    testrun(NULL == ov_ice_transaction_peek(f.ice, tid_first));
    testrun(second == ov_ice_transaction_peek(f.ice, tid_second));

    /* A local candidate of a server, which is of the base only: its
     * transaction and its timers */

    ov_event_loop *loop = ov_ice_get_event_loop(f.ice);
    testrun(loop);

    int called = 0;

    ov_ice_candidate *relay = ov_ice_candidate_create(NULL);
    testrun(relay);
    relay->type = OV_ICE_RELAYED;
    relay->base = base;
    testrun(ov_list_push(base->candidates, relay));
    size_t count = ov_list_count(base->candidates);

    relay->server.timer.keepalive =
        loop->timer.set(loop, 5 * 1000, &called, candidate_test_timer);
    relay->turn.timer_refresh =
        loop->timer.set(loop, 5 * 1000, &called, candidate_test_timer);
    testrun(OV_TIMER_INVALID != relay->server.timer.keepalive);
    testrun(OV_TIMER_INVALID != relay->turn.timer_refresh);

    relay->turn.realm = strdup("realm");
    relay->turn.nonce = strdup("nonce");
    base->relay = relay;

    uint8_t tid_relay[13] = {0};
    testrun(ov_ice_transaction_create(f.ice, tid_relay, 13, relay));
    testrun(relay == ov_ice_transaction_peek(f.ice, tid_relay));

    testrun(NULL == ov_ice_candidate_free(relay));

    testrun(NULL == ov_ice_transaction_peek(f.ice, tid_relay));
    testrun(second == ov_ice_transaction_peek(f.ice, tid_second));
    testrun(NULL == base->relay);
    testrun(count - 1 == ov_list_count(base->candidates));

    loop->run(loop, 20 * 1000);
    testrun(0 == called);

    /* A candidate which is of nothing, and something which is none */

    ov_ice_candidate *alone = ov_ice_candidate_create(NULL);
    testrun(alone);
    testrun(NULL == ov_ice_candidate_free(alone));
    testrun(NULL == ov_ice_candidate_free(NULL));
    testrun((void *)stream == ov_ice_candidate_free(stream));

    // the stream is as before
    testrun(local == stream->candidates.local);
    testrun(pair_second == stream->pairs);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_stream_select_pair_dtls(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    testrun(ov_ice_set_debug_stun(f.ice, true));

    ov_ice_stream *stream = f.session->streams;
    ov_ice_stream *second = ov_node_next(stream);

    uint16_t port = 0;
    int peer = test_socket(&port);
    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    /* The role of DTLS */

    testrun(!ov_ice_stream_set_active(NULL, ov_ice_get_fingerprint(f.ice)));
    testrun(!ov_ice_stream_set_active(stream, NULL));
    testrun(!ov_ice_stream_set_passive(NULL));

    char big[sizeof(stream->remote.fingerprint) + 10] = {0};
    memset(big, 'A', sizeof(big) - 1);
    testrun(!ov_ice_stream_set_active(stream, big));
    testrun(OV_ICE_DTLS_ACTIVE != stream->type);
    testrun(0 == stream->remote.fingerprint[0]);

    testrun(ov_ice_stream_set_passive(stream));
    testrun(OV_ICE_DTLS_PASSIVE == stream->type);

    /* The passive side waits for the ClientHello of the peer: nothing is
     * sent when a pair is selected */

    ov_ice_pair *pair = ov_ice_pair_create(stream, stream->candidates.local,
                                           remote_candidate(stream, port, 5));
    testrun(pair);

    testrun(ov_ice_stream_select_pair(stream, pair));
    testrun(pair == stream->selected);
    testrun(NULL == pair->dtls.ssl);
    testrun(OV_TIMER_INVALID != pair->timer.keepalive);

    /* The active side starts the handshake over the selected pair */

    testrun(ov_ice_stream_set_active(second, ov_ice_get_fingerprint(f.ice)));
    testrun(OV_ICE_DTLS_ACTIVE == second->type);
    testrun(0 == strcmp(second->remote.fingerprint,
                        ov_ice_get_fingerprint(f.ice)));

    ov_ice_pair *a = ov_ice_pair_create(second, second->candidates.local,
                                        remote_candidate(second, port, 5));
    ov_ice_pair *b = ov_ice_pair_create(second, second->candidates.local,
                                        remote_candidate(second, port + 1, 4));
    testrun(a && b);

    testrun(ov_ice_stream_select_pair(second, a));
    testrun(a == second->selected);
    testrun(OV_ICE_COMPLETED == second->stun);
    testrun(a->dtls.ssl);
    testrun(OV_ICE_DTLS_ACTIVE == a->dtls.type);
    testrun(OV_TIMER_INVALID != a->timer.handshake);

    // the ClientHello
    ssize_t n = receive(peer, in, sizeof(in));
    testrun(n > 13);
    // a DTLS handshake record
    testrun(22 == in[0]);

    /* Another pair is selected: the association of the stream moves */

    SSL *ssl = a->dtls.ssl;

    testrun(ov_ice_stream_select_pair(second, b));
    testrun(b == second->selected);
    testrun(ssl == b->dtls.ssl);
    testrun(NULL == a->dtls.ssl);
    testrun(OV_TIMER_INVALID == a->timer.handshake);
    testrun(OV_TIMER_INVALID != b->timer.handshake);
    testrun(b == BIO_get_data(b->dtls.write));

    /* A pair which has the keys already when it is selected: SRTP is
     * set up with them */

    stream->selected = NULL;
    testrun(fake_srtp(pair, "SRTP_AEAD_AES_128_GCM", OV_ICE_DTLS_PASSIVE));
    testrun(OV_ICE_COMPLETED != stream->srtp);

    testrun(ov_ice_stream_select_pair(stream, pair));
    testrun(pair == stream->selected);
    testrun(NULL == pair->dtls.ssl);
    testrun(OV_ICE_COMPLETED == stream->srtp);
    testrun(0 == memcmp(stream->remote.key, pair->srtp.server.key, 16));
    testrun(0 == memcmp(stream->local.key, pair->srtp.client.key, 16));

    /* The active side starts anew with the pair selected: keys of
     * before are not the keys of the new association */

    testrun(fake_srtp(a, "SRTP_AEAD_AES_128_GCM", OV_ICE_DTLS_ACTIVE));
    ov_ice_pair_free(b);
    testrun(NULL == a->dtls.ssl);

    testrun(ov_ice_stream_select_pair(second, a));
    testrun(a == second->selected);
    testrun(a->dtls.ssl);
    testrun(!a->dtls.verified);
    testrun(!a->srtp.ready);
    testrun(OV_ICE_COMPLETED != second->srtp);

    close(peer);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_stream_select_pair_unfinished_dtls(void) {

    /* The handshake somebody started as client of this side, and which is
     * not done, is taken over by the selected pair only if it was started
     * from the address of that pair. Started from another address it
     * stays where it is: it was taken over whoever started it, and the
     * ClientHello of the peer was given to it. */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;

    uint16_t port = 0;
    int peer = test_socket(&port);

    strcpy(stream->remote.fingerprint, ov_ice_get_fingerprint(f.ice));
    testrun(ov_ice_stream_set_passive(stream));

    ov_ice_candidate *remote = remote_candidate(stream, port, 5);
    ov_ice_candidate *other = remote_candidate(stream, port + 1, 4);
    testrun(remote && other);

    ov_ice_pair *pair = ov_ice_pair_create(stream, stream->candidates.local,
                                           remote);
    ov_ice_pair *same = ov_ice_pair_create(stream, stream->candidates.local,
                                           remote);
    ov_ice_pair *foreign = ov_ice_pair_create(stream, stream->candidates.local,
                                              other);
    testrun(pair && same && foreign);

    /* An association which is not done, as the one of a server (the
     * role is all a pair is asked for) */

    testrun(ov_ice_pair_handshake_active(foreign));
    foreign->dtls.type = OV_ICE_DTLS_PASSIVE;
    SSL *of_foreign = foreign->dtls.ssl;
    testrun(of_foreign);
    testrun(!foreign->dtls.verified);

    // of another address: not taken over
    testrun(ov_ice_stream_select_pair(stream, pair));
    testrun(pair == stream->selected);
    testrun(NULL == pair->dtls.ssl);
    testrun(of_foreign == foreign->dtls.ssl);
    testrun(foreign == BIO_get_data(foreign->dtls.write));
    testrun(OV_TIMER_INVALID != foreign->timer.handshake);

    // of the address of the pair: taken over
    stream->selected = NULL;

    testrun(ov_ice_pair_handshake_active(same));
    same->dtls.type = OV_ICE_DTLS_PASSIVE;
    SSL *of_same = same->dtls.ssl;
    testrun(of_same);

    testrun(ov_ice_stream_select_pair(stream, pair));
    testrun(of_same == pair->dtls.ssl);
    testrun(pair == BIO_get_data(pair->dtls.write));
    testrun(NULL == same->dtls.ssl);
    testrun(of_foreign == foreign->dtls.ssl);

    /* A verified association is the one of the peer, whatever address
     * it was done from: taken over, in place of one which is not done */

    stream->selected = NULL;
    foreign->dtls.verified = true;
    testrun(fake_srtp(foreign, "SRTP_AEAD_AES_128_GCM", OV_ICE_DTLS_PASSIVE));
    testrun(of_foreign == foreign->dtls.ssl);

    testrun(ov_ice_stream_select_pair(stream, pair));
    testrun(of_foreign == pair->dtls.ssl);
    testrun(pair->dtls.verified);
    testrun(pair->srtp.ready);
    testrun(NULL == foreign->dtls.ssl);
    testrun(!foreign->dtls.verified);
    testrun(OV_ICE_COMPLETED == stream->srtp);

    close(peer);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A peer reflexive candidate of host with a pair whose association, not
 * done, had our cookie returned */
static ov_ice_candidate *cookie_candidate(ov_ice_stream *stream,
                                          const char *host, uint16_t port) {

    ov_ice_candidate *c = remote_candidate(stream, port, 1);
    if (!c)
        return NULL;

    c->type = OV_ICE_PEER_REFLEXIVE;
    snprintf(c->addr, sizeof(c->addr), "%s", host);

    ov_ice_pair *pair =
        ov_ice_pair_create(stream, stream->candidates.local, c);

    if (!pair)
        return NULL;

    // as the one of a server, nothing sent (the hosts are no real ones)
    pair->dtls.type = OV_ICE_DTLS_PASSIVE;
    pair->dtls.ssl =
        SSL_new(ov_ice_get_dtls_ctx(stream->session->ice));

    if (!pair->dtls.ssl || !ov_dtls_cookie_mark_returned(pair->dtls.ssl))
        return NULL;

    return c;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_stream_cookie_protection_bounded(void) {

    /* Whoever receives at many addresses (ports of its host, or hosts)
     * returns our cookie at each one: each candidate was protected, the
     * stream was full of them. In the order they came in, COOKIE_PROTECTED_
     * PER_HOST_MAX of a host and COOKIE_PROTECTED_MAX in all keep it. */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;
    strcpy(stream->remote.fingerprint, ov_ice_get_fingerprint(f.ice));
    testrun(ov_ice_stream_set_passive(stream));
    testrun(stream->candidates.local);

    testrun(2 == COOKIE_PROTECTED_PER_HOST_MAX);
    testrun(4 == COOKIE_PROTECTED_MAX);

    ov_ice_candidate *a1 = cookie_candidate(stream, "192.0.2.1", 1001);
    ov_ice_candidate *a2 = cookie_candidate(stream, "192.0.2.1", 1002);
    ov_ice_candidate *a3 = cookie_candidate(stream, "192.0.2.1", 1003);
    ov_ice_candidate *b1 = cookie_candidate(stream, "192.0.2.2", 1004);
    ov_ice_candidate *c1 = cookie_candidate(stream, "192.0.2.3", 1005);
    ov_ice_candidate *d1 = cookie_candidate(stream, "192.0.2.4", 1006);
    testrun(a1 && a2 && a3 && b1 && c1 && d1);

    testrun(PROTECTION_COOKIE == candidate_protection(stream, a1));

    // per host: limit - 1, limit, limit + 1
    testrun(!candidate_may_make_room(stream, a1));
    testrun(!candidate_may_make_room(stream, a2));
    testrun(candidate_may_make_room(stream, a3));

    // per stream: the ones beyond the bound of their host do not count
    testrun(!candidate_may_make_room(stream, b1));
    testrun(!candidate_may_make_room(stream, c1));
    testrun(candidate_may_make_room(stream, d1));

    // the first one which may go is dropped, the oldest ones are kept
    testrun(ov_ice_stream_drop_unanswered_candidate(stream));
    testrun(!ov_node_is_included(stream->candidates.remote, a3));
    testrun(ov_node_is_included(stream->candidates.remote, d1));

    // with a3 gone, d1 is the fifth one: still beyond
    testrun(candidate_may_make_room(stream, d1));

    /* A candidate whose check was answered is protected whatever its
     * association, and takes no room of the ones of a cookie */

    ov_ice_pair *answered = NULL;
    for (ov_ice_pair *p = stream->pairs; p; p = ov_node_next(p))
        if (p->remote == a1)
            answered = p;

    testrun(answered);
    answered->success_count = 1;
    testrun(PROTECTION_PEER == candidate_protection(stream, a1));
    testrun(!candidate_may_make_room(stream, a1));
    testrun(!candidate_may_make_room(stream, d1));

    // an association without the cookie returned protects nothing
    ov_ice_candidate *e1 = remote_candidate(stream, 1007, 1);
    testrun(e1);
    e1->type = OV_ICE_PEER_REFLEXIVE;
    ov_ice_pair *blind =
        ov_ice_pair_create(stream, stream->candidates.local, e1);
    testrun(blind);
    blind->dtls.type = OV_ICE_DTLS_PASSIVE;
    blind->dtls.ssl = SSL_new(ov_ice_get_dtls_ctx(f.ice));
    testrun(blind->dtls.ssl);
    testrun(PROTECTION_NONE == candidate_protection(stream, e1));
    testrun(candidate_may_make_room(stream, e1));

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_stream_edge_states(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;

    uint16_t port = 0;
    int peer = test_socket(&port);
    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    /* A stream without session is freed as what it is */

    ov_ice_stream *lone = calloc(1, sizeof(ov_ice_stream));
    testrun(lone);
    lone->node.type = OV_ICE_STREAM_MAGIC_BYTES;
    lone->timer.nominate = 4711;
    testrun(NULL == ov_ice_stream_free(lone));
    testrun(2 == ov_node_count(f.session->streams));

    /* Remote candidates of the same address with different related
     * addresses are different candidates; without related address it is
     * the one which is known */

    ov_ice_candidate c = {.type = OV_ICE_SERVER_REFLEXIVE,
                          .transport = UDP,
                          .component_id = 1,
                          .priority = 1000,
                          .port = port,
                          .rport = 7000};

    strcpy(c.addr, "127.0.0.1");
    strcpy(c.raddr, "10.0.0.1");
    strcpy((char *)c.foundation, "1");

    testrun(ov_ice_stream_candidate(stream, &c));
    testrun(1 == ov_node_count(stream->candidates.remote));

    testrun(ov_ice_stream_candidate(stream, &c));
    testrun(1 == ov_node_count(stream->candidates.remote));

    strcpy(c.raddr, "10.0.0.2");
    testrun(ov_ice_stream_candidate(stream, &c));
    testrun(2 == ov_node_count(stream->candidates.remote));

    memset(c.raddr, 0, sizeof(c.raddr));
    testrun(ov_ice_stream_candidate(stream, &c));
    testrun(2 == ov_node_count(stream->candidates.remote));

    c.rport = 7001;
    testrun(ov_ice_stream_candidate(stream, &c));
    testrun(3 == ov_node_count(stream->candidates.remote));

    /* Priorities of pairs are the ones of a session */

    testrun(stream->pairs);
    size_t pairs = ov_node_count(stream->pairs);
    uint64_t priority = stream->pairs->priority;

    stream->session = NULL;
    testrun(!ov_ice_stream_recalculate_priorities(stream));
    stream->session = f.session;

    testrun(ov_ice_stream_recalculate_priorities(stream));
    testrun(priority == stream->pairs->priority);

    /* Pairs for a local candidate which was gathered at a server: not
     * for a host candidate, and not without stream or candidate */

    ov_ice_candidate *host = stream->candidates.local;
    testrun(host);
    testrun(OV_ICE_HOST == host->type);

    testrun(!pair_new_remote_gathered(NULL, host));
    testrun(!pair_new_remote_gathered(stream, NULL));
    testrun(!pair_new_remote_gathered(stream, host));
    testrun(pairs == ov_node_count(stream->pairs));

    /* A candidate which has its string is told with that one */

    struct trickle_record *rec = &fixture_record;
    memset(rec, 0, sizeof(*rec));

    f.session->trickling_started = true;
    host->trickled = false;
    host->string = ov_data_pointer_free(host->string);
    host->string = ov_string_dup("the string of the candidate");
    char *string = host->string;
    testrun(string);

    testrun(ov_ice_stream_trickle_candidates(stream));
    testrun(host->trickled);
    testrun(string == host->string);
    testrun(1 == rec->candidates);

    /* Nothing is sent as SRTP without the SRTP of the session, or
     * without keys for the SSRC of the stream */

    uint8_t rtp[40] = {0x80, 100, 0, 1, 0, 0, 0, 160, 0xAA, 0xBB, 0xCC, 0xDD};

    ov_ice_pair *pair = stream->pairs;

    testrun(ov_ice_stream_set_passive(stream));
    testrun(ov_ice_stream_select_pair(stream, pair));
    testrun(pair == stream->selected);
    testrun(NULL == pair->dtls.ssl);

    stream->srtp = OV_ICE_COMPLETED;

    srtp_t srtp_session = f.session->srtp.session;
    testrun(srtp_session);
    f.session->srtp.session = NULL;
    testrun(-1 == ov_ice_stream_send_stream(stream, rtp, sizeof(rtp)));
    f.session->srtp.session = srtp_session;

    testrun(-1 == ov_ice_stream_send_stream(stream, rtp, sizeof(rtp)));

    stream->srtp = OV_ICE_INIT;

    while (0 < recv(peer, in, sizeof(in), MSG_DONTWAIT))
        ;

    /* A pair which holds the DTLS association of the stream keeps it
     * when it is selected: no new handshake */

    stream->selected = NULL;
    strcpy(stream->remote.fingerprint, ov_ice_get_fingerprint(f.ice));
    stream->type = OV_ICE_DTLS_ACTIVE;

    testrun(ov_ice_pair_handshake_active(pair));
    SSL *ssl = pair->dtls.ssl;
    testrun(ssl);
    testrun(0 < receive(peer, in, sizeof(in)));
    while (0 < recv(peer, in, sizeof(in), MSG_DONTWAIT))
        ;

    // verified, but without keys: no SRTP
    pair->dtls.verified = true;
    pair->srtp.ready = false;

    testrun(ov_ice_stream_select_pair(stream, pair));
    testrun(pair == stream->selected);
    testrun(ssl == pair->dtls.ssl);
    testrun(OV_ICE_COMPLETED == stream->stun);
    testrun(OV_ICE_COMPLETED != stream->srtp);

    /* That nothing is sent is not checked here: the handshake which is
     * under way repeats its flight when its timer is due, which happened
     * once in 40 runs on a machine under load. No new handshake is what
     * the unchanged SSL above shows. */
    while (0 < recv(peer, in, sizeof(in), MSG_DONTWAIT))
        ;

    pair->dtls.verified = false;

    close(peer);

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
    testrun_test(test_ov_ice_stream_create);
    testrun_test(test_ov_ice_stream_get_connection);
    testrun_test(test_ov_ice_stream_order);
    testrun_test(test_ov_ice_stream_candidate);
    testrun_test(test_ov_ice_stream_select_pair);
    testrun_test(test_ov_ice_stream_candidate_checks);
    testrun_test(test_ov_ice_stream_process_remote_gathered);
    testrun_test(test_ov_ice_stream_cb_selected_srtp_ready);
    testrun_test(test_ov_ice_stream_srtp_streams_without_ssrc);
    testrun_test(test_ov_ice_stream_srtp_rekey_without_ssrc);
    testrun_test(test_ov_ice_srtp_learn);
    testrun_test(test_ov_ice_rtp_sender_rebase);
    testrun_test(test_ov_ice_rtp_sender_rebase_timestamp);
    testrun_test(test_ov_ice_rtp_sender_srtp);
    testrun_test(test_ov_ice_rtp_sender_error_log_due);
    testrun_test(test_ov_ice_stream_select_pair_dtls);
    testrun_test(test_ov_ice_stream_select_pair_unfinished_dtls);
    testrun_test(test_ov_ice_stream_default_candidate);
    testrun_test(test_ov_ice_stream_sort_priority);
    testrun_test(test_ov_ice_stream_trickle_candidates);
    testrun_test(test_ov_ice_stream_update);
    testrun_test(test_ov_ice_stream_candidate_free);
    testrun_test(test_ov_ice_stream_cookie_protection_bounded);
    testrun_test(test_ov_ice_stream_edge_states);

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
