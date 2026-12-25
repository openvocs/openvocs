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
        @file           ov_sip_ua_test.c
        @author         Markus Töpfer

        @date           2026-12-10

        @brief          Unit and end-to-end integration tests for ov_sip_ua.

        ------------------------------------------------------------------------
*/
/* The lookups of names of the user agent go to fake_resolve, which hands
 * them on to the transport, or keeps them (fake.hold) to be answered by
 * the test: no DNS, and the test knows which lookups are of names a peer
 * chose. */

#include "../include/ov_sip_transport.h"

static bool fake_resolve_app(ov_sip_transport *transport, const ov_sip_uri *uri,
                             void *userdata,
                             ov_sip_transport_resolve_cb callback,
                             void (*on_cancel)(void *userdata));

static bool fake_resolve_peer(ov_sip_transport *transport,
                              const ov_sip_uri *uri, void *userdata,
                              ov_sip_transport_resolve_cb callback,
                              void (*on_cancel)(void *userdata));

#define IMPL_RESOLVE_ASYNC fake_resolve_app
#define IMPL_RESOLVE_ASYNC_PEER fake_resolve_peer

/* What the user agent hands to the transport goes to fake_send, which
 * refuses ACKs while fake.refuse_ack is set (a send which fails for a
 * passing reason) and hands on everything else */

static bool fake_send(ov_sip_transport *transport, const ov_sip_message *msg,
                      ov_sip_peer *peer);

#define IMPL_TRANSPORT_SEND fake_send

#include "ov_sip_ua.c"
#include <inttypes.h>
#include <ov_test/testrun.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#define FAKE_MAX 32

static struct {

    bool hold;
    size_t refuse_ack;

    size_t count;

    struct {
        bool peer;
        char host[OV_HOST_NAME_MAX];
        void *userdata;
        ov_sip_transport_resolve_cb callback;
        void (*on_cancel)(void *userdata);
        bool done;
    } lookup[FAKE_MAX];

} fake;

static bool fake_send(ov_sip_transport *transport, const ov_sip_message *msg,
                      ov_sip_peer *peer) {

    if ((fake.refuse_ack > 0) && msg &&
        ov_sip_message_method_is(msg, OV_SIP_METHOD_ACK)) {
        fake.refuse_ack--;
        return false;
    }

    return ov_sip_transport_send(transport, msg, peer);
}

static bool fake_resolve(bool peer, ov_sip_transport *transport,
                         const ov_sip_uri *uri, void *userdata,
                         ov_sip_transport_resolve_cb callback,
                         void (*on_cancel)(void *userdata)) {

    if (!fake.hold)
        return peer ? ov_sip_transport_resolve_async_peer(
                          transport, uri, userdata, callback, on_cancel)
                    : ov_sip_transport_resolve_async(transport, uri, userdata,
                                                     callback, on_cancel);

    if (!transport || !uri || !callback || (fake.count >= FAKE_MAX) ||
        (uri->host.length >= OV_HOST_NAME_MAX))
        return false;

    size_t i = fake.count++;

    fake.lookup[i].peer = peer;
    memset(fake.lookup[i].host, 0, sizeof(fake.lookup[i].host));
    if (uri->host.start)
        memcpy(fake.lookup[i].host, uri->host.start, uri->host.length);
    fake.lookup[i].userdata = userdata;
    fake.lookup[i].callback = callback;
    fake.lookup[i].on_cancel = on_cancel;
    fake.lookup[i].done = false;

    return true;
}

static bool fake_resolve_app(ov_sip_transport *transport, const ov_sip_uri *uri,
                             void *userdata,
                             ov_sip_transport_resolve_cb callback,
                             void (*on_cancel)(void *userdata)) {

    return fake_resolve(false, transport, uri, userdata, callback, on_cancel);
}

static bool fake_resolve_peer(ov_sip_transport *transport,
                              const ov_sip_uri *uri, void *userdata,
                              ov_sip_transport_resolve_cb callback,
                              void (*on_cancel)(void *userdata)) {

    return fake_resolve(true, transport, uri, userdata, callback, on_cancel);
}

/* The answer for a lookup which was kept (host NULL: it failed) */
static bool fake_answer(size_t i, const char *host, uint16_t port) {

    if ((i >= fake.count) || fake.lookup[i].done)
        return false;

    fake.lookup[i].done = true;

    if (!host) {
        fake.lookup[i].callback(fake.lookup[i].userdata, false, NULL);
        return true;
    }

    ov_sip_peer peer = {.transport = OV_SIP_TRANSPORT_UDP, .port = port};
    snprintf(peer.host, sizeof(peer.host), "%s", host);
    snprintf(peer.domain, sizeof(peer.domain), "%s", fake.lookup[i].host);

    fake.lookup[i].callback(fake.lookup[i].userdata, true, &peer);
    return true;
}

/* As the transport does when it is freed: on_cancel for each lookup
 * without answer */
static void fake_reset(void) {

    for (size_t i = 0; i < fake.count; i++) {

        if (!fake.lookup[i].done && fake.lookup[i].on_cancel)
            fake.lookup[i].on_cancel(fake.lookup[i].userdata);
    }

    memset(&fake, 0, sizeof(fake));
}

/* Timers of the flows which test no timer. A transaction ends 64 * T1 after
 * its request (timers B, F, H), whatever is waited for below: 16 s are more
 * than the deadline of a flow. With a T1 of 20 ms it was 1.28 s, a machine
 * which stood still for that long had a 408 instead of the response. */
#define FLOW_T1_USEC (250 * 1000)
#define FLOW_T2_USEC (500 * 1000)
#define FLOW_T4_USEC (100 * 1000)
#define FLOW_D_USEC (100 * 1000)

/* Of a flow of a few messages (a call set up, a registration refused, ...):
 * at most, run_until ends with the condition. 1.5 s was not enough on a
 * machine under load. */
#define FLOW_DEADLINE_MS 10000

/*----------------------------------------------------------------------------*/

typedef struct {

    size_t reg_calls;
    uint64_t reg_id;
    uint16_t reg_code;
    uint32_t reg_expires;

    size_t incoming_calls;
    uint64_t incoming_id;
    char incoming_body[2048];
    size_t incoming_body_len;
    char incoming_via_transport[16];
    char incoming_wg67[64];

    size_t progress_calls;
    uint64_t progress_id;
    uint16_t progress_code;

    size_t established_calls;
    uint64_t established_id;
    char established_body[2048];
    size_t established_body_len;

    size_t terminated_calls;
    uint64_t terminated_id;
    uint16_t terminated_code;

    size_t reinvite_calls;
    uint64_t reinvite_id;
    char reinvite_body[2048];
    size_t reinvite_body_len;

    size_t reinvite_ack_calls;
    uint64_t reinvite_ack_id;
    char reinvite_ack_body[2048];
    size_t reinvite_ack_body_len;

    size_t reinvite_res_calls;
    uint64_t reinvite_res_id;
    uint16_t reinvite_res_code;

    size_t options_calls;
    uint64_t options_id;
    uint16_t options_code;
    bool options_has_allow;
    bool options_has_server;

    /* requests of extensions */
    uint16_t request_answer; // 0: 200
    size_t request_calls;
    uint64_t request_call;
    char request_method[16];
    char request_header[256]; // Refer-To or Event
    char request_body[256];

    ov_sip_ua *ua; // to ask for the source of a request
    bool request_has_source;
    ov_sip_peer request_source;
    bool incoming_has_source;
    ov_sip_peer incoming_source;

    size_t request_res_calls;
    uint64_t request_res_call;
    uint64_t request_res_id;
    uint16_t request_res_code;

} UaRecorder;

/*----------------------------------------------------------------------------*/

static void rec_registration(void *userdata, uint64_t registration,
                             uint16_t code, uint32_t expires_sec) {

    UaRecorder *r = userdata;
    r->reg_calls++;
    r->reg_id = registration;
    r->reg_code = code;
    r->reg_expires = expires_sec;
}

static void rec_incoming(void *userdata, uint64_t call,
                         const ov_sip_message *invite) {

    UaRecorder *r = userdata;
    r->incoming_calls++;
    r->incoming_id = call;

    const ov_sip_peer *source = r->ua ? ov_sip_ua_request_source(r->ua) : 0;
    r->incoming_has_source = (NULL != source);
    if (source)
        r->incoming_source = *source;
    r->incoming_body_len = 0;
    if (invite && invite->body.start && invite->body.length > 0) {
        size_t n = invite->body.length;
        if (n >= sizeof(r->incoming_body))
            n = sizeof(r->incoming_body) - 1;
        memcpy(r->incoming_body, invite->body.start, n);
        r->incoming_body[n] = 0;
        r->incoming_body_len = invite->body.length;
    }

    r->incoming_wg67[0] = 0;
    const ov_sip_header *wg67 =
        invite ? ov_sip_message_header(invite, "WG67-Version") : NULL;
    if (wg67 && (wg67->value.length < sizeof(r->incoming_wg67))) {
        memcpy(r->incoming_wg67, wg67->value.start, wg67->value.length);
        r->incoming_wg67[wg67->value.length] = 0;
    }

    ov_sip_via via = {0};
    if (invite && ov_sip_message_get_via(invite, &via) &&
        via.transport.start &&
        via.transport.length < sizeof(r->incoming_via_transport)) {
        memcpy(r->incoming_via_transport, via.transport.start,
               via.transport.length);
        r->incoming_via_transport[via.transport.length] = 0;
    }
}

static void rec_progress(void *userdata, uint64_t call,
                         const ov_sip_message *response) {

    UaRecorder *r = userdata;
    r->progress_calls++;
    r->progress_id = call;
    r->progress_code = response ? (uint16_t)response->status.code : 0;
}

static void rec_established(void *userdata, uint64_t call,
                            const ov_sip_message *msg) {

    UaRecorder *r = userdata;
    r->established_calls++;
    r->established_id = call;
    r->established_body_len = 0;
    if (msg && msg->body.start && msg->body.length > 0) {
        size_t n = msg->body.length;
        if (n >= sizeof(r->established_body))
            n = sizeof(r->established_body) - 1;
        memcpy(r->established_body, msg->body.start, n);
        r->established_body[n] = 0;
        r->established_body_len = msg->body.length;
    }
}

static void rec_terminated(void *userdata, uint64_t call, uint16_t code) {

    UaRecorder *r = userdata;
    r->terminated_calls++;
    r->terminated_id = call;
    r->terminated_code = code;
}

static void rec_reinvite(void *userdata, uint64_t call,
                         const ov_sip_message *invite) {

    UaRecorder *r = userdata;
    r->reinvite_calls++;
    r->reinvite_id = call;
    r->reinvite_body_len = 0;
    if (invite && invite->body.start && invite->body.length > 0) {
        size_t n = invite->body.length;
        if (n >= sizeof(r->reinvite_body))
            n = sizeof(r->reinvite_body) - 1;
        memcpy(r->reinvite_body, invite->body.start, n);
        r->reinvite_body[n] = 0;
        r->reinvite_body_len = invite->body.length;
    }
}

static void rec_reinvite_ack(void *userdata, uint64_t call,
                             const ov_sip_message *ack) {

    UaRecorder *r = userdata;
    r->reinvite_ack_calls++;
    r->reinvite_ack_id = call;
    r->reinvite_ack_body_len = 0;
    r->reinvite_ack_body[0] = 0;
    if (ack && ack->body.start && ack->body.length > 0) {
        size_t n = ack->body.length;
        if (n >= sizeof(r->reinvite_ack_body))
            n = sizeof(r->reinvite_ack_body) - 1;
        memcpy(r->reinvite_ack_body, ack->body.start, n);
        r->reinvite_ack_body[n] = 0;
        r->reinvite_ack_body_len = ack->body.length;
    }
}

static void rec_reinvite_result(void *userdata, uint64_t call, uint16_t code,
                                const ov_sip_message *response) {

    UNUSED(response);
    UaRecorder *r = userdata;
    r->reinvite_res_calls++;
    r->reinvite_res_id = call;
    r->reinvite_res_code = code;
}

static void rec_options(void *userdata, uint64_t id, uint16_t code,
                        const ov_sip_message *response) {

    UaRecorder *r = userdata;
    r->options_calls++;
    r->options_id = id;
    r->options_code = code;
    r->options_has_allow =
        response && (NULL != ov_sip_message_header(response, OV_SIP_ALLOW));
    r->options_has_server =
        response && (NULL != ov_sip_message_header(response, OV_SIP_SERVER));
}

static void copy_pointer(char *out, size_t size, ov_memory_pointer in) {

    size_t n = in.start ? in.length : 0;
    if (n >= size)
        n = size - 1;
    if (n)
        memcpy(out, in.start, n);
    out[n] = 0;
}

static uint16_t rec_request(void *userdata, uint64_t call,
                            const ov_sip_message *request) {

    UaRecorder *r = userdata;
    r->request_calls++;
    r->request_call = call;
    copy_pointer(r->request_method, sizeof(r->request_method),
                 request->request.method);

    const ov_sip_header *h = ov_sip_message_header(request, "Refer-To");
    if (!h)
        h = ov_sip_message_header(request, "Event");
    r->request_header[0] = 0;
    if (h)
        copy_pointer(r->request_header, sizeof(r->request_header), h->value);

    copy_pointer(r->request_body, sizeof(r->request_body), request->body);

    const ov_sip_peer *source = ov_sip_ua_request_source(r->ua);
    r->request_has_source = (NULL != source);
    if (source)
        r->request_source = *source;

    return r->request_answer ? r->request_answer : 200;
}

static void rec_request_result(void *userdata, uint64_t call, uint64_t request,
                               uint16_t code, const ov_sip_message *response) {

    UNUSED(response);
    UaRecorder *r = userdata;
    r->request_res_calls++;
    r->request_res_call = call;
    r->request_res_id = request;
    r->request_res_code = code;
}

/*----------------------------------------------------------------------------*/

static void run_until(ov_event_loop *loop, bool (*cond)(void *), void *ctx,
                      uint64_t max_ms) {

    uint64_t start = now_usec();
    while (!cond(ctx) && ((now_usec() - start) < max_ms * 1000ULL))
        loop->run(loop, 5 * 1000);
}

#define WAIT_WHILE(loop, condition)                                            \
    for (uint64_t wait_start = now_usec();                                     \
         (condition) &&                                                        \
         ((now_usec() - wait_start) < FLOW_DEADLINE_MS * 1000ULL);)            \
    (loop)->run((loop), 5 * 1000)

/* At least as many rounds as the time has: what happened while the machine
 * stood still is to be handled as well */
static void run_ms(ov_event_loop *loop, uint64_t ms) {

    uint64_t start = now_usec();
    for (uint64_t i = 0; (i <= ms / 5) || ((now_usec() - start) < ms * 1000ULL);
         i++)
        loop->run(loop, 5 * 1000);
}

static ov_sip_ua *create_udp_ua(ov_event_loop *loop, const char *user,
                                UaRecorder *rec, bool with_callbacks) {

    ov_sip_ua_config cfg = {
        .loop = loop,
        .transport = {.udp = {.host = "127.0.0.1", .port = 0, .type = UDP}},
        .timer = {.t1_usec = FLOW_T1_USEC,
                  .t2_usec = FLOW_T2_USEC,
                  .t4_usec = FLOW_T4_USEC,
                  .d_usec = FLOW_D_USEC},
    };
    strncpy(cfg.user, user, sizeof(cfg.user) - 1);
    strncpy(cfg.domain, "example.test", sizeof(cfg.domain) - 1);
    strncpy(cfg.user_agent, "openvocs-ua-test/1.0", sizeof(cfg.user_agent) - 1);

    if (with_callbacks && rec) {
        cfg.callbacks.userdata = rec;
        cfg.callbacks.registration = rec_registration;
        cfg.callbacks.incoming = rec_incoming;
        cfg.callbacks.progress = rec_progress;
        cfg.callbacks.established = rec_established;
        cfg.callbacks.terminated = rec_terminated;
        cfg.callbacks.reinvite = rec_reinvite;
        cfg.callbacks.reinvite_result = rec_reinvite_result;
        cfg.callbacks.options = rec_options;
    }

    return ov_sip_ua_create(cfg);
}

/*----------------------------------------------------------------------------*/

/* The functions of a call refuse a user agent which is NULL (found by
 * scripts/null_args.py: the list of calls was read without a check) */
static int test_ov_sip_ua_call_functions_without_ua(void) {

    ov_memory_pointer none = {0};

    testrun(!ov_sip_ua_call_ring(NULL, 0, 180));
    testrun(!ov_sip_ua_call_ring(NULL, 1, 180));
    testrun(!ov_sip_ua_call_answer(NULL, 1, NULL, none));
    testrun(!ov_sip_ua_call_reject(NULL, 1, 486));
    testrun(!ov_sip_ua_call_hangup(NULL, 1));
    testrun(!ov_sip_ua_call_reinvite(NULL, 1, NULL, none));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_sip_ua_create_and_config(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    /* Missing mandatory fields */
    testrun(NULL == ov_sip_ua_create((ov_sip_ua_config){0}));
    testrun(NULL == ov_sip_ua_create((ov_sip_ua_config){.loop = loop}));

    /* Unsafe display / user_agent rejected */
    ov_sip_ua_config bad = {
        .loop = loop,
        .transport = {.udp = {.host = "127.0.0.1", .port = 0, .type = UDP}},
        .user = "alice",
        .domain = "example.test",
        .display = "bad\"name",
    };
    testrun(NULL == ov_sip_ua_create(bad));

    memset(bad.display, 0, sizeof(bad.display));
    strncpy(bad.user_agent, "bad<agent>", sizeof(bad.user_agent) - 1);
    testrun(NULL == ov_sip_ua_create(bad));

    UaRecorder rec = {0};
    ov_sip_ua *ua = create_udp_ua(loop, "alice", &rec, true);
    testrun(NULL != ua);
    testrun(ua == ov_sip_ua_cast(ua));
    testrun(NULL == ov_sip_ua_cast(NULL));
    testrun(0 == ov_sip_ua_calls(ua));
    testrun(0 == ov_sip_ua_calls(NULL));

    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;
    testrun(ov_sip_ua_local(ua, OV_SIP_TRANSPORT_UDP, host, sizeof(host),
                            &port));
    testrun(0 == strcmp(host, "127.0.0.1"));
    testrun(port > 0);
    testrun(!ov_sip_ua_local(ua, OV_SIP_TRANSPORT_TCP, host, sizeof(host),
                             &port));

    testrun(NULL == ov_sip_ua_free(ua));
    testrun(NULL == ov_sip_ua_free(NULL));

    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool cond_options_done(void *ctx) {
    return ((UaRecorder *)ctx)->options_calls > 0;
}

static int test_ov_sip_ua_options(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    UaRecorder ra = {0}, rb = {0};
    ov_sip_ua *alice = create_udp_ua(loop, "alice", &ra, true);
    ov_sip_ua *bob = create_udp_ua(loop, "bob", &rb, true);
    testrun(alice && bob);

    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;
    testrun(ov_sip_ua_local(bob, OV_SIP_TRANSPORT_UDP, host, sizeof(host),
                            &port));

    char uri[128] = {0};
    snprintf(uri, sizeof(uri), "sip:bob@%s:%u", host, port);

    uint64_t oid = ov_sip_ua_options(alice, uri);
    testrun(0 != oid);

    run_until(loop, cond_options_done, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.options_calls);
    testrun(oid == ra.options_id);
    testrun(200 == ra.options_code);
    testrun(ra.options_has_allow);
    testrun(ra.options_has_server);

    /* Invalid URI fails */
    testrun(0 == ov_sip_ua_options(alice, NULL));
    testrun(0 == ov_sip_ua_options(alice, "tel:+1234"));

    ov_sip_ua_free(bob);
    ov_sip_ua_free(alice);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool cond_incoming(void *ctx) {
    return ((UaRecorder *)ctx)->incoming_calls > 0;
}
static bool cond_progress(void *ctx) {
    return ((UaRecorder *)ctx)->progress_calls > 0;
}
static bool cond_established(void *ctx) {
    return ((UaRecorder *)ctx)->established_calls > 0;
}
static bool cond_reinvite(void *ctx) {
    return ((UaRecorder *)ctx)->reinvite_calls > 0;
}
static bool cond_reinvite_res(void *ctx) {
    return ((UaRecorder *)ctx)->reinvite_res_calls > 0;
}
static bool cond_terminated(void *ctx) {
    return ((UaRecorder *)ctx)->terminated_calls > 0;
}
static bool cond_no_calls(void *ctx) {
    return 0 == ov_sip_ua_calls((ov_sip_ua *)ctx);
}

static int test_ov_sip_ua_call_lifecycle_and_reinvite(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    UaRecorder ra = {0}, rb = {0};
    ov_sip_ua *alice = create_udp_ua(loop, "alice", &ra, true);
    ov_sip_ua *bob = create_udp_ua(loop, "bob", &rb, true);
    testrun(alice && bob);

    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;
    testrun(ov_sip_ua_local(bob, OV_SIP_TRANSPORT_UDP, host, sizeof(host),
                            &port));

    char uri[128] = {0};
    snprintf(uri, sizeof(uri), "sip:bob@%s:%u", host, port);

    const char *offer = "v=0\r\no=alice 1 1 IN IP4 127.0.0.1\r\n";
    const char *answer = "v=0\r\no=bob 2 2 IN IP4 127.0.0.1\r\n";
    ov_memory_pointer offer_p = {.start = (uint8_t *)offer,
                                 .length = strlen(offer)};
    ov_memory_pointer answer_p = {.start = (uint8_t *)answer,
                                  .length = strlen(answer)};

    /* Body without content_type rejected */
    testrun(0 == ov_sip_ua_call(alice, uri, NULL, offer_p));

    uint64_t call_a = ov_sip_ua_call(alice, uri, "application/sdp", offer_p);
    testrun(0 != call_a);
    testrun(1 == ov_sip_ua_calls(alice));

    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.incoming_calls);
    testrun(0 == strcmp(rb.incoming_body, offer));
    uint64_t call_b = rb.incoming_id;

    /* Bob rings 180 */
    testrun(!ov_sip_ua_call_ring(bob, call_b, 100));
    testrun(!ov_sip_ua_call_ring(bob, call_b, 200));
    testrun(ov_sip_ua_call_ring(bob, call_b, 180));

    run_until(loop, cond_progress, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.progress_calls);
    testrun(call_a == ra.progress_id);
    testrun(180 == ra.progress_code);

    /* Bob answers 200 OK with SDP answer */
    testrun(ov_sip_ua_call_answer(bob, call_b, "application/sdp", answer_p));

    run_until(loop, cond_established, &ra, FLOW_DEADLINE_MS);
    run_until(loop, cond_established, &rb, FLOW_DEADLINE_MS);
    testrun(1 == ra.established_calls);
    testrun(0 == strcmp(ra.established_body, answer));
    testrun(1 == rb.established_calls);
    testrun(call_b == rb.established_id);

    /* Alice sends re-INVITE -> Bob accepts with 200 */
    const char *offer2 = "v=0\r\no=alice 1 2 IN IP4 127.0.0.1\r\n";
    ov_memory_pointer offer2_p = {.start = (uint8_t *)offer2,
                                  .length = strlen(offer2)};
    testrun(ov_sip_ua_call_reinvite(alice, call_a, "application/sdp",
                                    offer2_p));
    /* Concurrent outgoing re-INVITE refused */
    testrun(!ov_sip_ua_call_reinvite(alice, call_a, "application/sdp",
                                     offer2_p));

    run_until(loop, cond_reinvite, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.reinvite_calls);
    testrun(0 == strcmp(rb.reinvite_body, offer2));
    testrun(ov_sip_ua_call_answer(bob, call_b, "application/sdp", answer_p));

    run_until(loop, cond_reinvite_res, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.reinvite_res_calls);
    testrun(200 == ra.reinvite_res_code);
    run_ms(loop, 30);

    /* Second re-INVITE rejected by Bob with 488 -> call remains established */
    ra.reinvite_res_calls = 0;
    rb.reinvite_calls = 0;
    testrun(ov_sip_ua_call_reinvite(alice, call_a, "application/sdp",
                                    offer2_p));
    run_until(loop, cond_reinvite, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.reinvite_calls);
    testrun(ov_sip_ua_call_reject(bob, call_b, 488));

    run_until(loop, cond_reinvite_res, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.reinvite_res_calls);
    testrun(488 == ra.reinvite_res_code);
    testrun(0 == ra.terminated_calls);
    testrun(0 == rb.terminated_calls);

    /* Alice hangs up -> BYE -> Bob receives terminated(0), both reach 0 calls */
    testrun(ov_sip_ua_call_hangup(alice, call_a));
    run_until(loop, cond_terminated, &rb, FLOW_DEADLINE_MS);
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);

    testrun(1 == rb.terminated_calls);
    testrun(call_b == rb.terminated_id);
    testrun(0 == rb.terminated_code);
    testrun(0 == ra.terminated_calls);
    testrun(0 == ov_sip_ua_calls(alice));
    testrun(0 == ov_sip_ua_calls(bob));

    ov_sip_ua_free(bob);
    ov_sip_ua_free(alice);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_sip_ua_reject_cancel_and_hangup_states(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    UaRecorder ra = {0}, rb = {0};
    ov_sip_ua *alice = create_udp_ua(loop, "alice", &ra, true);
    ov_sip_ua *bob = create_udp_ua(loop, "bob", &rb, true);
    testrun(alice && bob);

    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;
    testrun(ov_sip_ua_local(bob, OV_SIP_TRANSPORT_UDP, host, sizeof(host),
                            &port));
    char uri[128] = {0};
    snprintf(uri, sizeof(uri), "sip:bob@%s:%u", host, port);

    /* 1. Bob rejects incoming call with 486 Busy Here */
    uint64_t call_a = ov_sip_ua_call(alice, uri, NULL, (ov_memory_pointer){0});
    testrun(0 != call_a);
    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    testrun(ov_sip_ua_call_reject(bob, rb.incoming_id, 486));

    run_until(loop, cond_terminated, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.terminated_calls);
    testrun(486 == ra.terminated_code);
    testrun(0 == ov_sip_ua_calls(alice));
    testrun(0 == ov_sip_ua_calls(bob));

    /* 2. Alice cancels in CALL_EARLY (after 180 Ringing) */
    ra = (UaRecorder){0};
    rb = (UaRecorder){0};
    call_a = ov_sip_ua_call(alice, uri, NULL, (ov_memory_pointer){0});
    testrun(0 != call_a);
    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    testrun(ov_sip_ua_call_ring(bob, rb.incoming_id, 180));
    run_until(loop, cond_progress, &ra, FLOW_DEADLINE_MS);

    testrun(ov_sip_ua_call_hangup(alice, call_a));
    run_until(loop, cond_terminated, &rb, FLOW_DEADLINE_MS);
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);

    testrun(1 == rb.terminated_calls);
    testrun(487 == rb.terminated_code);
    testrun(0 == ra.terminated_calls);
    testrun(0 == ov_sip_ua_calls(alice));
    testrun(0 == ov_sip_ua_calls(bob));

    /* 3. Alice hangs up immediately in CALL_CALLING (before 1xx arrives) */
    ra = (UaRecorder){0};
    rb = (UaRecorder){0};
    call_a = ov_sip_ua_call(alice, uri, NULL, (ov_memory_pointer){0});
    testrun(0 != call_a);
    testrun(ov_sip_ua_call_hangup(alice, call_a));

    run_until(loop, cond_terminated, &rb, FLOW_DEADLINE_MS);
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(1 == rb.terminated_calls);
    testrun(487 == rb.terminated_code);
    testrun(0 == ra.terminated_calls);

    /* 4. Bob hangs up an incoming call -> sends 603 Decline */
    ra = (UaRecorder){0};
    rb = (UaRecorder){0};
    call_a = ov_sip_ua_call(alice, uri, NULL, (ov_memory_pointer){0});
    testrun(0 != call_a);
    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    testrun(ov_sip_ua_call_hangup(bob, rb.incoming_id));

    run_until(loop, cond_terminated, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.terminated_calls);
    testrun(603 == ra.terminated_code);

    ov_sip_ua_free(bob);
    ov_sip_ua_free(alice);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct {

    ov_sip_transport *transport;
    const char *realm;
    const char *user;
    const char *password;
    char nonce[OV_SIP_AUTH_NONCE_SIZE];

    /* nonce counts seen, as a registrar keeps them: each challenge has a
     * new nonce (a client starts to count again with a challenge) */
    ov_sip_auth_replay *replay;
    const uint8_t *secret;
    uint64_t nonce_time;
    size_t replays_refused;

    /* a copy of the last REGISTER which was accepted, as the UA sent it */
    ov_sip_message *last_authed;

    size_t register_count;
    bool saw_sha256;
    bool sent_423;
    bool saw_unregister;

    /* branch and CSeq of the last REGISTER: one with both again is a
     * retransmission of the UA (Timer E, over UDP with a short T1 on a
     * loaded host), answered by the transaction of a registrar, not a
     * request again - counted as a replay of its credentials before */
    char last_request[256];
    size_t retransmissions;

} MockRegistrar;

/* true if msg is a retransmission of the last REGISTER, else remembered as
 * the last one */
static bool mock_registrar_retransmission(MockRegistrar *reg,
                                          const ov_sip_message *msg) {

    ov_sip_via via = {0};
    ov_sip_cseq cseq = {0};

    if (!ov_sip_message_get_via(msg, &via) ||
        !ov_sip_message_get_cseq(msg, &cseq))
        return false;

    const ov_sip_param *branch = ov_sip_params_get(&via.params, "branch");
    if (!branch || !branch->value.start)
        return false;

    char key[sizeof(reg->last_request)] = {0};
    int bytes = snprintf(key, sizeof(key), "%.*s|%" PRIu32,
                         (int)branch->value.length,
                         (const char *)branch->value.start, cseq.number);
    if ((bytes <= 0) || ((size_t)bytes >= sizeof(key)))
        return false;

    if (0 == strcmp(key, reg->last_request))
        return true;

    memcpy(reg->last_request, key, sizeof(key));
    return false;
}

static void mock_registrar_msg(void *userdata, ov_sip_message *msg,
                               const ov_sip_peer *source) {

    MockRegistrar *reg = userdata;
    if (!msg || ov_sip_message_is_response(msg)) {
        ov_sip_message_free(msg);
        return;
    }

    if (ov_sip_message_method_is(msg, OV_SIP_METHOD_REGISTER)) {

        if (mock_registrar_retransmission(reg, msg)) {
            reg->retransmissions++;
            ov_sip_message_free(msg);
            return;
        }

        reg->register_count++;

        const ov_sip_header *auth_h =
            ov_sip_message_header(msg, OV_SIP_AUTHORIZATION);
        bool authed = false;

        if (auth_h) {
            ov_sip_auth_credentials creds = {0};
            /* As a registrar checks: the offer (MD5 is the weakest one
             * offered below), then the count of the nonce */
            if (ov_sip_auth_credentials_parse(auth_h->value, &creds) &&
                ov_sip_pointer_equals(creds.username, reg->user) &&
                ov_sip_pointer_equals(creds.realm, reg->realm) &&
                ov_sip_pointer_equals(creds.nonce, reg->nonce) &&
                ov_sip_auth_credentials_verify_offered(
                    &creds, OV_SIP_AUTH_MD5, reg->user, reg->password,
                    OV_SIP_METHOD_REGISTER, msg->body)) {

                if (OV_SIP_AUTH_REPLAY_ACCEPTED ==
                    ov_sip_auth_replay_check_nonce(reg->replay, creds.nonce,
                                                   creds.nonce_count, 1000)) {
                    authed = true;
                    ov_sip_message_free(reg->last_authed);
                    reg->last_authed = ov_sip_message_copy(msg);
                } else {
                    reg->replays_refused++;
                }

                if (authed && (OV_SIP_AUTH_SHA256 == creds.algorithm))
                    reg->saw_sha256 = true;
            }
        }

        if (!authed) {
            if (reg->secret)
                ov_sip_auth_nonce_create(reg->secret, 16, ++reg->nonce_time,
                                         reg->nonce, sizeof(reg->nonce));
            char *ch_md5 = ov_sip_auth_challenge_create(
                reg->realm, reg->nonce, NULL, OV_SIP_AUTH_MD5, true, false,
                false);
            char *ch_sha = ov_sip_auth_challenge_create(
                reg->realm, reg->nonce, NULL, OV_SIP_AUTH_SHA256, true, false,
                false);
            ov_sip_message *r =
                ov_sip_message_create_response(msg, 401, NULL, "rtag");
            if (r && ch_md5 && ch_sha) {
                ov_sip_message_add_header(r, OV_SIP_WWW_AUTHENTICATE, ch_md5);
                ov_sip_message_add_header(r, OV_SIP_WWW_AUTHENTICATE, ch_sha);
                r = ov_sip_message_finish(r, NULL, (ov_memory_pointer){0});
                if (r)
                    ov_sip_transport_send_response(reg->transport, r, source);
            }
            ov_sip_message_free(r);
            free(ch_md5);
            free(ch_sha);
            ov_sip_message_free(msg);
            return;
        }

        uint32_t expires = 0;
        ov_sip_message_get_number(msg, OV_SIP_EXPIRES, &expires);

        if ((expires > 0) && (expires < 60) && !reg->sent_423) {
            reg->sent_423 = true;
            ov_sip_message *r =
                ov_sip_message_create_response(msg, 423, NULL, "rtag");
            if (r) {
                ov_sip_message_add_header(r, OV_SIP_MIN_EXPIRES, "60");
                r = ov_sip_message_finish(r, NULL, (ov_memory_pointer){0});
                if (r)
                    ov_sip_transport_send_response(reg->transport, r, source);
            }
            ov_sip_message_free(r);
            ov_sip_message_free(msg);
            return;
        }

        if (0 == expires)
            reg->saw_unregister = true;

        ov_sip_message *r =
            ov_sip_message_create_response(msg, 200, NULL, "rtag");
        const ov_sip_header *contact =
            ov_sip_message_header(msg, OV_SIP_CONTACT);
        if (r) {
            if (contact && (expires > 0))
                ov_sip_message_add_header_format(
                    r, OV_SIP_CONTACT, "%.*s;expires=%u",
                    (int)contact->value.length,
                    (const char *)contact->value.start, expires);
            r = ov_sip_message_finish(r, NULL, (ov_memory_pointer){0});
            if (r)
                ov_sip_transport_send_response(reg->transport, r, source);
        }
        ov_sip_message_free(r);
    }

    ov_sip_message_free(msg);
}

static bool cond_reg_called(void *ctx) {
    return ((UaRecorder *)ctx)->reg_calls > 0;
}

static int test_ov_sip_ua_register_auth_423_and_unregister(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    const uint8_t secret[] = "0123456789abcdef";
    MockRegistrar reg = {
        .realm = "example.test", .user = "alice-auth", .password = "s3cr3t!"};
    testrun(ov_sip_auth_nonce_create(secret, 16, 1000, reg.nonce,
                                     sizeof(reg.nonce)));
    reg.replay = ov_sip_auth_replay_create((ov_sip_auth_replay_config){0});
    testrun(reg.replay);
    reg.secret = secret;
    reg.nonce_time = 1000;

    reg.transport = ov_sip_transport_create((ov_sip_transport_config){
        .loop = loop,
        .udp = {.host = "127.0.0.1", .port = 0, .type = UDP},
        .callbacks = {.userdata = &reg, .message = mock_registrar_msg},
    });
    testrun(NULL != reg.transport);

    char rhost[OV_HOST_NAME_MAX] = {0};
    uint16_t rport = 0;
    testrun(ov_sip_transport_sent_by(reg.transport, OV_SIP_TRANSPORT_UDP, rhost,
                                     sizeof(rhost), &rport));

    UaRecorder rec = {0};
    ov_sip_ua_config cfg = {
        .loop = loop,
        .transport = {.udp = {.host = "127.0.0.1", .port = 0, .type = UDP}},
        .timer = {.t1_usec = FLOW_T1_USEC,
                  .t2_usec = FLOW_T2_USEC,
                  .t4_usec = FLOW_T4_USEC,
                  .d_usec = FLOW_D_USEC},
        .user = "alice",
        .domain = "example.test",
        .auth = {.user = "alice-auth", .password = "s3cr3t!"},
        .callbacks = {.userdata = &rec, .registration = rec_registration},
    };
    ov_sip_ua *ua = ov_sip_ua_create(cfg);
    testrun(NULL != ua);

    char registrar_uri[128] = {0};
    snprintf(registrar_uri, sizeof(registrar_uri), "sip:%s:%u", rhost, rport);

    /* Ask for 30s -> 401 (MD5+SHA256) -> auth retry (SHA256) -> 423 (Min 60) ->
     * retry 60s -> 401 -> auth retry -> 200 OK (60s) */
    uint64_t rid = ov_sip_ua_register(ua, registrar_uri, 30);
    testrun(0 != rid);

    /* run_until returns once the registration is reported: the deadline
     * is for a loaded host only (4 transactions in a row, ASan, tests in
     * parallel), the timers of the transactions still fail them */
    run_until(loop, cond_reg_called, &rec, FLOW_DEADLINE_MS);
    testrun(1 == rec.reg_calls);
    testrun(rid == rec.reg_id);
    testrun(200 == rec.reg_code);
    testrun(60 == rec.reg_expires);
    testrun(reg.saw_sha256);
    testrun(reg.sent_423);

    /* Unregister sends Expires: 0 and reports expires_sec == 0 */
    rec.reg_calls = 0;
    testrun(ov_sip_ua_unregister(ua, rid));
    testrun(!ov_sip_ua_unregister(ua, rid));

    run_until(loop, cond_reg_called, &rec, FLOW_DEADLINE_MS);
    testrun(1 == rec.reg_calls);
    testrun(200 == rec.reg_code);
    testrun(0 == rec.reg_expires);
    testrun(reg.saw_unregister);
    testrun(0 == reg.replays_refused);

    /* The last REGISTER of the UA again, as it was sent (its
     * credentials, nonce and count): a replay, refused by the registrar,
     * and answered with a new challenge */

    testrun(reg.last_authed);
    ov_sip_message *replayed = ov_sip_message_copy(reg.last_authed);
    testrun(replayed);
    const ov_sip_header *replayed_auth =
        ov_sip_message_header(replayed, OV_SIP_AUTHORIZATION);
    testrun(replayed_auth);
    ov_sip_auth_credentials creds = {0};
    testrun(ov_sip_auth_credentials_parse(replayed_auth->value, &creds));
    testrun(ov_sip_pointer_equals(creds.nonce, reg.nonce));

    size_t registers = reg.register_count;
    char nonce_before[OV_SIP_AUTH_NONCE_SIZE] = {0};
    memcpy(nonce_before, reg.nonce, sizeof(nonce_before));

    ov_sip_peer from_ua = {.transport = OV_SIP_TRANSPORT_UDP,
                           .host = "127.0.0.1",
                           .port = 9};
    // later than a retransmission: as a request again
    reg.last_request[0] = 0;
    mock_registrar_msg(&reg, replayed, &from_ua);

    testrun(registers + 1 == reg.register_count);
    testrun(1 == reg.replays_refused);
    testrun(0 != strcmp(nonce_before, reg.nonce));

    ov_sip_ua_free(ua);
    reg.replay = ov_sip_auth_replay_free(reg.replay);
    reg.last_authed = ov_sip_message_free(reg.last_authed);
    ov_sip_transport_free(reg.transport);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct {

    ov_sip_transport *transport;
    char host[OV_HOST_NAME_MAX];
    uint16_t port;
    char nonce[OV_SIP_AUTH_NONCE_SIZE];

    bool saw_proxy_auth_invite;
    bool saw_proxy_auth_ack;
    bool saw_bye;

} MockProxyUas;

static void mock_proxy_msg(void *userdata, ov_sip_message *msg,
                           const ov_sip_peer *source) {

    MockProxyUas *p = userdata;
    if (!msg || ov_sip_message_is_response(msg)) {
        ov_sip_message_free(msg);
        return;
    }

    if (ov_sip_message_method_is(msg, OV_SIP_METHOD_INVITE)) {
        const ov_sip_header *pa =
            ov_sip_message_header(msg, OV_SIP_PROXY_AUTHORIZATION);
        ov_sip_auth_credentials creds = {0};

        if (!pa || !ov_sip_auth_credentials_parse(pa->value, &creds) ||
            !ov_sip_auth_credentials_verify_offered(
                &creds, OV_SIP_AUTH_SHA256, NULL, "proxypw",
                OV_SIP_METHOD_INVITE, msg->body)) {
            char *ch = ov_sip_auth_challenge_create(
                "proxy.test", p->nonce, NULL, OV_SIP_AUTH_SHA256, true, false,
                false);
            ov_sip_message *r =
                ov_sip_message_create_response(msg, 407, NULL, "ptag");
            if (r && ch) {
                ov_sip_message_add_header(r, OV_SIP_PROXY_AUTHENTICATE, ch);
                r = ov_sip_message_finish(r, NULL, (ov_memory_pointer){0});
                if (r)
                    ov_sip_transport_send_response(p->transport, r, source);
            }
            ov_sip_message_free(r);
            free(ch);
            ov_sip_message_free(msg);
            return;
        }

        p->saw_proxy_auth_invite = true;
        ov_sip_message *r =
            ov_sip_message_create_response(msg, 200, NULL, "ptag2");
        if (r) {
            ov_sip_message_add_header_format(r, OV_SIP_CONTACT,
                                             "<sip:bob@%s:%u>", p->host,
                                             p->port);
            r = ov_sip_message_finish(r, NULL, (ov_memory_pointer){0});
            if (r)
                ov_sip_transport_send_response(p->transport, r, source);
        }
        ov_sip_message_free(r);
    } else if (ov_sip_message_method_is(msg, OV_SIP_METHOD_ACK)) {
        if (ov_sip_message_header(msg, OV_SIP_PROXY_AUTHORIZATION))
            p->saw_proxy_auth_ack = true;
    } else if (ov_sip_message_method_is(msg, OV_SIP_METHOD_BYE)) {
        p->saw_bye = true;
        ov_sip_message *r =
            ov_sip_message_create_response(msg, 200, NULL, "ptag2");
        if (r) {
            r = ov_sip_message_finish(r, NULL, (ov_memory_pointer){0});
            if (r)
                ov_sip_transport_send_response(p->transport, r, source);
        }
        ov_sip_message_free(r);
    }

    ov_sip_message_free(msg);
}

static bool cond_proxy_ack(void *ctx) {
    return ((MockProxyUas *)ctx)->saw_proxy_auth_ack;
}
static bool cond_proxy_bye(void *ctx) {
    return ((MockProxyUas *)ctx)->saw_bye;
}

static int test_ov_sip_ua_invite_proxy_auth_407(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    const uint8_t secret[] = "fedcba9876543210";
    MockProxyUas proxy = {0};
    testrun(ov_sip_auth_nonce_create(secret, 16, 2000, proxy.nonce,
                                     sizeof(proxy.nonce)));

    proxy.transport = ov_sip_transport_create((ov_sip_transport_config){
        .loop = loop,
        .udp = {.host = "127.0.0.1", .port = 0, .type = UDP},
        .callbacks = {.userdata = &proxy, .message = mock_proxy_msg},
    });
    testrun(NULL != proxy.transport);
    testrun(ov_sip_transport_sent_by(proxy.transport, OV_SIP_TRANSPORT_UDP,
                                     proxy.host, sizeof(proxy.host),
                                     &proxy.port));

    UaRecorder rec = {0};
    ov_sip_ua_config cfg = {
        .loop = loop,
        .transport = {.udp = {.host = "127.0.0.1", .port = 0, .type = UDP}},
        .timer = {.t1_usec = FLOW_T1_USEC,
                  .t2_usec = FLOW_T2_USEC,
                  .t4_usec = FLOW_T4_USEC,
                  .d_usec = FLOW_D_USEC},
        .user = "alice",
        .domain = "example.test",
        .auth = {.user = "alice-proxy",
                 .password = "proxypw",
                 .challengers = {"127.0.0.1"}},
        .callbacks = {.userdata = &rec,
                      .established = rec_established,
                      .terminated = rec_terminated},
    };
    ov_sip_ua *alice = ov_sip_ua_create(cfg);
    testrun(NULL != alice);

    char uri[128] = {0};
    snprintf(uri, sizeof(uri), "sip:bob@%s:%u", proxy.host, proxy.port);

    uint64_t cid = ov_sip_ua_call(alice, uri, NULL, (ov_memory_pointer){0});
    testrun(0 != cid);

    run_until(loop, cond_proxy_ack, &proxy, FLOW_DEADLINE_MS);
    testrun(proxy.saw_proxy_auth_invite);
    testrun(proxy.saw_proxy_auth_ack);
    testrun(1 == rec.established_calls);

    testrun(ov_sip_ua_call_hangup(alice, cid));
    run_until(loop, cond_proxy_bye, &proxy, FLOW_DEADLINE_MS);
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(proxy.saw_bye);

    ov_sip_ua_free(alice);
    ov_sip_transport_free(proxy.transport);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct {
    uint16_t last_code;
    size_t responses;
    bool saw_allow;
    bool saw_unsupported;
} ProbePeer;

static void probe_msg(void *userdata, ov_sip_message *msg,
                      const ov_sip_peer *source) {

    UNUSED(source);
    ProbePeer *p = userdata;
    if (msg && ov_sip_message_is_response(msg)) {
        if (msg->status.code >= 200) {
            p->responses++;
            p->last_code = (uint16_t)msg->status.code;
            p->saw_allow =
                (NULL != ov_sip_message_header(msg, OV_SIP_ALLOW));
            p->saw_unsupported =
                (NULL != ov_sip_message_header(msg, OV_SIP_UNSUPPORTED));
        }
    }
    ov_sip_message_free(msg);
}

static bool cond_probe_resp(void *ctx) {
    return ((ProbePeer *)ctx)->responses > 0;
}

static uint16_t send_raw_probe(ov_event_loop *loop, ov_sip_transport *probe_tr,
                               ProbePeer *probe, const ov_sip_peer *target,
                               const char *raw) {

    probe->responses = 0;
    probe->last_code = 0;
    probe->saw_allow = false;
    probe->saw_unsupported = false;

    ov_sip_message *m = ov_sip_parse_datagram(
        (const uint8_t *)raw, strlen(raw), (ov_sip_message_config){0});
    if (!m)
        return 0;

    ov_sip_peer dst = *target;
    ov_sip_transport_send(probe_tr, m, &dst);
    ov_sip_message_free(m);

    run_until(loop, cond_probe_resp, probe, FLOW_DEADLINE_MS);
    return probe->last_code;
}

static int test_ov_sip_ua_errors_and_glare_491(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    /* 1. UA without incoming callback answers INVITE with 480 */
    ov_sip_ua *no_cb = create_udp_ua(loop, "nocb", NULL, false);
    testrun(NULL != no_cb);

    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;
    testrun(ov_sip_ua_local(no_cb, OV_SIP_TRANSPORT_UDP, host, sizeof(host),
                            &port));

    ProbePeer probe = {0};
    ov_sip_transport *probe_tr = ov_sip_transport_create((ov_sip_transport_config){
        .loop = loop,
        .udp = {.host = "127.0.0.1", .port = 0, .type = UDP},
        .callbacks = {.userdata = &probe, .message = probe_msg},
    });
    testrun(NULL != probe_tr);

    char phost[OV_HOST_NAME_MAX] = {0};
    uint16_t pport = 0;
    testrun(ov_sip_transport_sent_by(probe_tr, OV_SIP_TRANSPORT_UDP, phost,
                                     sizeof(phost), &pport));
    ov_sip_peer target = {
        .transport = OV_SIP_TRANSPORT_UDP, .port = port};
    strncpy(target.host, host, sizeof(target.host) - 1);

    char raw[1024] = {0};

    /* 405 Method Not Allowed */
    snprintf(raw, sizeof(raw),
             "MESSAGE sip:nocb@%s:%u SIP/2.0\r\n"
             "Via: SIP/2.0/UDP %s:%u;branch=z9hG4bKm405\r\n"
             "From: <sip:probe@test>;tag=p1\r\n"
             "To: <sip:nocb@test>\r\n"
             "Call-ID: cid-405@test\r\n"
             "CSeq: 1 MESSAGE\r\n"
             "Content-Length: 0\r\n\r\n",
             host, port, phost, pport);
    testrun(405 == send_raw_probe(loop, probe_tr, &probe, &target, raw));
    testrun(probe.saw_allow);

    /* 416 Unsupported URI Scheme */
    snprintf(raw, sizeof(raw),
             "OPTIONS tel:+4912345 SIP/2.0\r\n"
             "Via: SIP/2.0/UDP %s:%u;branch=z9hG4bKm416\r\n"
             "From: <sip:probe@test>;tag=p2\r\n"
             "To: <sip:nocb@test>\r\n"
             "Call-ID: cid-416@test\r\n"
             "CSeq: 1 OPTIONS\r\n"
             "Content-Length: 0\r\n\r\n",
             phost, pport);
    testrun(416 == send_raw_probe(loop, probe_tr, &probe, &target, raw));

    /* 420 Bad Extension */
    snprintf(raw, sizeof(raw),
             "OPTIONS sip:nocb@%s:%u SIP/2.0\r\n"
             "Via: SIP/2.0/UDP %s:%u;branch=z9hG4bKm420\r\n"
             "From: <sip:probe@test>;tag=p3\r\n"
             "To: <sip:nocb@test>\r\n"
             "Call-ID: cid-420@test\r\n"
             "CSeq: 1 OPTIONS\r\n"
             "Require: mystery-ext\r\n"
             "Content-Length: 0\r\n\r\n",
             host, port, phost, pport);
    testrun(420 == send_raw_probe(loop, probe_tr, &probe, &target, raw));
    testrun(probe.saw_unsupported);

    /* A malformed Require is no Require skipped (no 420): refused */
    snprintf(raw, sizeof(raw),
             "OPTIONS sip:nocb@%s:%u SIP/2.0\r\n"
             "Via: SIP/2.0/UDP %s:%u;branch=z9hG4bKm420b\r\n"
             "From: <sip:probe@test>;tag=p3b\r\n"
             "To: <sip:nocb@test>\r\n"
             "Call-ID: cid-420b@test\r\n"
             "CSeq: 1 OPTIONS\r\n"
             "Require: foo>bar\r\n"
             "Content-Length: 0\r\n\r\n",
             host, port, phost, pport);
    testrun(400 == send_raw_probe(loop, probe_tr, &probe, &target, raw));

    /* 481 BYE outside dialog */
    snprintf(raw, sizeof(raw),
             "BYE sip:nocb@%s:%u SIP/2.0\r\n"
             "Via: SIP/2.0/UDP %s:%u;branch=z9hG4bKm481\r\n"
             "From: <sip:probe@test>;tag=p4\r\n"
             "To: <sip:nocb@test>\r\n"
             "Call-ID: cid-481@test\r\n"
             "CSeq: 1 BYE\r\n"
             "Content-Length: 0\r\n\r\n",
             host, port, phost, pport);
    testrun(481 == send_raw_probe(loop, probe_tr, &probe, &target, raw));

    /* 480 INVITE when incoming callback is NULL */
    snprintf(raw, sizeof(raw),
             "INVITE sip:nocb@%s:%u SIP/2.0\r\n"
             "Via: SIP/2.0/UDP %s:%u;branch=z9hG4bKm480\r\n"
             "From: <sip:probe@test>;tag=p5\r\n"
             "To: <sip:nocb@test>\r\n"
             "Call-ID: cid-480@test\r\n"
             "CSeq: 1 INVITE\r\n"
             "Contact: <sip:probe@%s:%u>\r\n"
             "Content-Length: 0\r\n\r\n",
             host, port, phost, pport, phost, pport);
    testrun(480 == send_raw_probe(loop, probe_tr, &probe, &target, raw));

    ov_sip_transport_free(probe_tr);
    ov_sip_ua_free(no_cb);

    /* 2. Glare (491 Request Pending) when both UAs send re-INVITE at once */
    UaRecorder ra = {0}, rb = {0};
    ov_sip_ua *alice = create_udp_ua(loop, "alice", &ra, true);
    ov_sip_ua *bob = create_udp_ua(loop, "bob", &rb, true);
    testrun(alice && bob);

    testrun(ov_sip_ua_local(bob, OV_SIP_TRANSPORT_UDP, host, sizeof(host),
                            &port));
    char uri[128] = {0};
    snprintf(uri, sizeof(uri), "sip:bob@%s:%u", host, port);

    uint64_t ca = ov_sip_ua_call(alice, uri, NULL, (ov_memory_pointer){0});
    testrun(0 != ca);
    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    uint64_t cb = rb.incoming_id;
    testrun(ov_sip_ua_call_answer(bob, cb, NULL, (ov_memory_pointer){0}));
    run_until(loop, cond_established, &ra, FLOW_DEADLINE_MS);
    run_until(loop, cond_established, &rb, FLOW_DEADLINE_MS);

    /* Both send re-INVITE before either processes the other's */
    testrun(ov_sip_ua_call_reinvite(alice, ca, NULL, (ov_memory_pointer){0}));
    testrun(ov_sip_ua_call_reinvite(bob, cb, NULL, (ov_memory_pointer){0}));

    run_until(loop, cond_reinvite_res, &ra, FLOW_DEADLINE_MS);
    run_until(loop, cond_reinvite_res, &rb, FLOW_DEADLINE_MS);
    testrun(491 == ra.reinvite_res_code);
    testrun(491 == rb.reinvite_res_code);

    testrun(ov_sip_ua_call_hangup(alice, ca));
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    run_until(loop, cond_no_calls, bob, FLOW_DEADLINE_MS);

    ov_sip_ua_free(bob);
    ov_sip_ua_free(alice);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct {
    ov_sip_transport *transport;
    size_t ok_count;
    bool saw_bye;
    char to_tag[64]; // of the 200
} SilentAckPeer;

static void silent_ack_msg(void *userdata, ov_sip_message *msg,
                           const ov_sip_peer *source) {

    SilentAckPeer *p = userdata;
    if (!msg)
        return;

    if (ov_sip_message_is_response(msg) && (200 == msg->status.code)) {
        p->ok_count++;
        ov_sip_address to = {0};
        const ov_sip_param *tag = NULL;
        if (ov_sip_message_get_to(msg, &to) &&
            (tag = ov_sip_params_get(&to.params, "tag")))
            snprintf(p->to_tag, sizeof(p->to_tag), "%.*s",
                     (int)tag->value.length, (const char *)tag->value.start);
    } else if (!ov_sip_message_is_response(msg) &&
               ov_sip_message_method_is(msg, OV_SIP_METHOD_BYE)) {
        p->saw_bye = true;
        ov_sip_message *r =
            ov_sip_message_create_response(msg, 200, NULL, NULL);
        if (r) {
            r = ov_sip_message_finish(r, NULL, (ov_memory_pointer){0});
            if (r)
                ov_sip_transport_send_response(p->transport, r, source);
        }
        ov_sip_message_free(r);
    }

    ov_sip_message_free(msg);
}

static bool cond_ok_seen(void *ctx) {
    return ((SilentAckPeer *)ctx)->ok_count > 0;
}

/* heard: the peer sends a request within the dialog, but no ACK */
static int ok_without_ack(bool heard) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    /* Short T1 so 64*T1 (ACK timeout) finishes quickly (6.4 s), but not so
     * short that it is over before the 200 was repeated if the machine stands
     * still for a second or two */
    UaRecorder rb = {0};
    ov_sip_ua_config cfg = {
        .loop = loop,
        .transport = {.udp = {.host = "127.0.0.1", .port = 0, .type = UDP}},
        .timer = {.t1_usec = 100 * 1000,
                  .t2_usec = 200 * 1000,
                  .t4_usec = 40 * 1000,
                  .d_usec = 40 * 1000},
        .user = "bob",
        .domain = "example.test",
        .callbacks = {.userdata = &rb,
                      .incoming = rec_incoming,
                      .terminated = rec_terminated},
    };
    ov_sip_ua *bob = ov_sip_ua_create(cfg);
    testrun(NULL != bob);

    char bhost[OV_HOST_NAME_MAX] = {0};
    uint16_t bport = 0;
    testrun(ov_sip_ua_local(bob, OV_SIP_TRANSPORT_UDP, bhost, sizeof(bhost),
                            &bport));

    SilentAckPeer peer = {0};
    peer.transport = ov_sip_transport_create((ov_sip_transport_config){
        .loop = loop,
        .udp = {.host = "127.0.0.1", .port = 0, .type = UDP},
        .callbacks = {.userdata = &peer, .message = silent_ack_msg},
    });
    testrun(NULL != peer.transport);

    char phost[OV_HOST_NAME_MAX] = {0};
    uint16_t pport = 0;
    testrun(ov_sip_transport_sent_by(peer.transport, OV_SIP_TRANSPORT_UDP,
                                     phost, sizeof(phost), &pport));

    char raw[1024] = {0};
    snprintf(raw, sizeof(raw),
             "INVITE sip:bob@%s:%u SIP/2.0\r\n"
             "Via: SIP/2.0/UDP %s:%u;branch=z9hG4bKnoack\r\n"
             "From: <sip:ghost@test>;tag=gtag1\r\n"
             "To: <sip:bob@%s:%u>\r\n"
             "Call-ID: cid-noack@test\r\n"
             "CSeq: 1 INVITE\r\n"
             "Contact: <sip:ghost@%s:%u>\r\n"
             "Content-Length: 0\r\n\r\n",
             bhost, bport, phost, pport, bhost, bport, phost, pport);

    ov_sip_message *inv = ov_sip_parse_datagram(
        (const uint8_t *)raw, strlen(raw), (ov_sip_message_config){0});
    testrun(NULL != inv);

    ov_sip_peer dst = {.transport = OV_SIP_TRANSPORT_UDP, .port = bport};
    strncpy(dst.host, bhost, sizeof(dst.host) - 1);
    testrun(ov_sip_transport_send(peer.transport, inv, &dst));
    ov_sip_message_free(inv);

    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.incoming_calls);
    testrun(ov_sip_ua_call_answer(bob, rb.incoming_id, NULL,
                                  (ov_memory_pointer){0}));

    if (heard) {

        /* Something with the tag of the 200: the peer got it */

        run_until(loop, cond_ok_seen, &peer, FLOW_DEADLINE_MS);
        testrun(0 != peer.to_tag[0]);

        snprintf(raw, sizeof(raw),
                 "OPTIONS sip:bob@%s:%u SIP/2.0\r\n"
                 "Via: SIP/2.0/UDP %s:%u;branch=z9hG4bKnoackopt\r\n"
                 "From: <sip:ghost@test>;tag=gtag1\r\n"
                 "To: <sip:bob@%s:%u>;tag=%s\r\n"
                 "Call-ID: cid-noack@test\r\n"
                 "CSeq: 2 OPTIONS\r\n"
                 "Content-Length: 0\r\n\r\n",
                 bhost, bport, phost, pport, bhost, bport, peer.to_tag);

        inv = ov_sip_parse_datagram((const uint8_t *)raw, strlen(raw),
                                    (ov_sip_message_config){0});
        testrun(NULL != inv);
        testrun(ov_sip_transport_send(peer.transport, inv, &dst));
        ov_sip_message_free(inv);
    }

    run_until(loop, cond_terminated, &rb, 3 * FLOW_DEADLINE_MS);
    testrun(1 == rb.terminated_calls);
    testrun(408 == rb.terminated_code);
    testrun(peer.ok_count >= 3);
    run_ms(loop, 50);

    if (heard) {

        /* Retransmitted for 64*T1, then ended with BYE (13.3.1.4) */
        testrun(peer.ok_count > 1 + IMPL_OK_UNANSWERED_MAX);
        testrun(peer.saw_bye);

    } else {

        /* Nothing came back: the 200 is sent a few times only (the source
         * of the INVITE may be somebody else's), the call is ended without
         * BYE (the Contact is anybody's) */
        testrun(peer.ok_count <= 1 + IMPL_OK_UNANSWERED_MAX);
        testrun(!peer.saw_bye);
    }

    testrun(0 == ov_sip_ua_calls(bob));

    ov_sip_transport_free(peer.transport);
    ov_sip_ua_free(bob);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

static int test_ov_sip_ua_2xx_retransmit_and_ack_timeout(void) {

    testrun(0 < ok_without_ack(false));
    testrun(0 < ok_without_ack(true));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_sip_ua_tcp_and_large_body_fallback(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(NULL != io);

    UaRecorder ra = {0}, rb = {0};

    /* Bob binds UDP and TCP on the SAME port (standard RFC 3261 18.1.1 setup
     * so UDP->TCP fallback connects to the same host:port). */
    ov_sip_ua_config cfg_b = {
        .loop = loop,
        .transport =
            {.io = io,
             .tcp = {.host = "127.0.0.1", .port = 0, .type = TCP}},
        .timer = {.t1_usec = FLOW_T1_USEC,
                  .t2_usec = FLOW_T2_USEC,
                  .t4_usec = FLOW_T4_USEC,
                  .d_usec = FLOW_D_USEC},
        .user = "bob",
        .domain = "example.test",
        .callbacks = {.userdata = &rb,
                      .incoming = rec_incoming,
                      .established = rec_established,
                      .terminated = rec_terminated},
    };
    ov_sip_ua *bob = ov_sip_ua_create(cfg_b);
    testrun(NULL != bob);

    char bhost[OV_HOST_NAME_MAX] = {0};
    uint16_t bport = 0;
    testrun(ov_sip_ua_local(bob, OV_SIP_TRANSPORT_TCP, bhost, sizeof(bhost),
                            &bport));

    /* Alice has BOTH UDP and TCP; calling sip:bob@host:port without transport=
     * resolves to UDP, then >1300 byte body triggers RFC 3261 18.1.1 TCP switch */
    ov_sip_ua_config cfg_a = {
        .loop = loop,
        .transport =
            {.io = io,
             .udp = {.host = "127.0.0.1", .port = 0, .type = UDP},
             .tcp = {.host = "127.0.0.1", .port = 0, .type = TCP}},
        .timer = {.t1_usec = FLOW_T1_USEC,
                  .t2_usec = FLOW_T2_USEC,
                  .t4_usec = FLOW_T4_USEC,
                  .d_usec = FLOW_D_USEC},
        .user = "alice",
        .domain = "example.test",
        .callbacks = {.userdata = &ra,
                      .established = rec_established,
                      .terminated = rec_terminated},
    };
    ov_sip_ua *alice = ov_sip_ua_create(cfg_a);
    testrun(NULL != alice);

    char uri[128] = {0};
    snprintf(uri, sizeof(uri), "sip:bob@%s:%u", bhost, bport);

    char big_sdp[1500] = {0};
    memset(big_sdp, 'a', sizeof(big_sdp) - 1);
    ov_memory_pointer body = {.start = (uint8_t *)big_sdp,
                              .length = strlen(big_sdp)};

    uint64_t ca = ov_sip_ua_call(alice, uri, "application/sdp", body);
    testrun(0 != ca);

    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.incoming_calls);
    testrun(0 == strcmp(rb.incoming_via_transport, "TCP"));
    testrun(rb.incoming_body_len == strlen(big_sdp));

    testrun(ov_sip_ua_call_answer(bob, rb.incoming_id, NULL,
                                  (ov_memory_pointer){0}));
    run_until(loop, cond_established, &ra, FLOW_DEADLINE_MS);
    run_until(loop, cond_established, &rb, FLOW_DEADLINE_MS);
    testrun(1 == ra.established_calls);
    testrun(1 == rb.established_calls);

    testrun(ov_sip_ua_call_hangup(alice, ca));
    run_until(loop, cond_terminated, &rb, FLOW_DEADLINE_MS);
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(1 == rb.terminated_calls);
    testrun(0 == rb.terminated_code);

    ov_sip_ua_free(alice);
    ov_sip_ua_free(bob);
    ov_io_free(io);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_sip_ua *reentrant_ua = NULL;
static bool reentrant_ua_freed = false;

static void cb_options_free_ua(void *userdata, uint64_t id, uint16_t code,
                               const ov_sip_message *response) {
    UNUSED(userdata);
    UNUSED(id);
    UNUSED(code);
    UNUSED(response);
    if (reentrant_ua) {
        reentrant_ua = ov_sip_ua_free(reentrant_ua);
        reentrant_ua_freed = true;
    }
}

typedef struct {
    ov_sip_transport *transport;
    const char *realm;
    ov_sip_auth_algorithm algo;
    char nonce[128];
    bool saw_auth;
} PolicyRegistrar;

static void policy_registrar_msg(void *userdata, ov_sip_message *msg,
                                 const ov_sip_peer *source) {
    PolicyRegistrar *reg = userdata;

    if (!ov_sip_message_is_response(msg) &&
        ov_sip_message_method_is(msg, OV_SIP_METHOD_REGISTER)) {

        const ov_sip_header *auth =
            ov_sip_message_header(msg, OV_SIP_AUTHORIZATION);

        if (!auth) {
            char *ch = ov_sip_auth_challenge_create(
                reg->realm, reg->nonce, NULL, reg->algo, true, false, false);
            ov_sip_message *r =
                ov_sip_message_create_response(msg, 401, NULL, "ptag");
            if (r && ch) {
                ov_sip_message_add_header(r, OV_SIP_WWW_AUTHENTICATE, ch);
                r = ov_sip_message_finish(r, NULL, (ov_memory_pointer){0});
                if (r)
                    ov_sip_transport_send_response(reg->transport, r, source);
            }
            ov_sip_message_free(r);
            free(ch);
        } else {
            reg->saw_auth = true;
            ov_sip_message *r =
                ov_sip_message_create_response(msg, 200, NULL, "ptag");
            if (r) {
                r = ov_sip_message_finish(r, NULL, (ov_memory_pointer){0});
                if (r)
                    ov_sip_transport_send_response(reg->transport, r, source);
            }
            ov_sip_message_free(r);
        }
    }

    ov_sip_message_free(msg);
}

static bool cond_reentrant_ua_freed(void *ctx) {
    UNUSED(ctx);
    return reentrant_ua_freed;
}

static int test_ov_sip_ua_hardening_regressions(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    /* 1. Re-entrant ov_sip_ua_free() inside options callback */
    ov_sip_ua *responder = ov_sip_ua_create((ov_sip_ua_config){
        .loop = loop,
        .transport = {.udp = {.host = "127.0.0.1", .port = 0, .type = UDP}},
        .timer = {.t1_usec = FLOW_T1_USEC,
                  .t2_usec = FLOW_T2_USEC,
                  .t4_usec = FLOW_T4_USEC,
                  .d_usec = FLOW_D_USEC},
        .user = "bob",
        .domain = "example.test",
    });
    testrun(NULL != responder);

    char rhost[OV_HOST_NAME_MAX] = {0};
    uint16_t rport = 0;
    testrun(ov_sip_ua_local(responder, OV_SIP_TRANSPORT_UDP, rhost,
                            sizeof(rhost), &rport));

    reentrant_ua_freed = false;
    reentrant_ua = ov_sip_ua_create((ov_sip_ua_config){
        .loop = loop,
        .transport = {.udp = {.host = "127.0.0.1", .port = 0, .type = UDP}},
        .timer = {.t1_usec = FLOW_T1_USEC,
                  .t2_usec = FLOW_T2_USEC,
                  .t4_usec = FLOW_T4_USEC,
                  .d_usec = FLOW_D_USEC},
        .user = "alice",
        .domain = "example.test",
        .callbacks = {.options = cb_options_free_ua},
    });
    testrun(NULL != reentrant_ua);

    char uri[128] = {0};
    snprintf(uri, sizeof(uri), "sip:bob@%s:%u", rhost, rport);
    testrun(0 != ov_sip_ua_options(reentrant_ua, uri));
    run_until(loop, cond_reentrant_ua_freed, NULL, FLOW_DEADLINE_MS);
    testrun(reentrant_ua_freed && (NULL == reentrant_ua));
    ov_sip_ua_free(responder);

    /* 2. Digest Auth MD5 refused by default, allowed with allow_md5, and realm checked */
    const uint8_t secret[] = "0123456789abcdef";
    PolicyRegistrar reg = {.realm = "expected.test", .algo = OV_SIP_AUTH_MD5};
    testrun(ov_sip_auth_nonce_create(secret, 16, 2000, reg.nonce,
                                     sizeof(reg.nonce)));

    reg.transport = ov_sip_transport_create((ov_sip_transport_config){
        .loop = loop,
        .udp = {.host = "127.0.0.1", .port = 0, .type = UDP},
        .callbacks = {.userdata = &reg, .message = policy_registrar_msg},
    });
    testrun(NULL != reg.transport);
    testrun(ov_sip_transport_sent_by(reg.transport, OV_SIP_TRANSPORT_UDP, rhost,
                                     sizeof(rhost), &rport));
    snprintf(uri, sizeof(uri), "sip:%s:%u", rhost, rport);

    /* 2a: MD5 refused when allow_md5 == false */
    UaRecorder rec = {0};
    ov_sip_ua *ua = ov_sip_ua_create((ov_sip_ua_config){
        .loop = loop,
        .transport = {.udp = {.host = "127.0.0.1", .port = 0, .type = UDP}},
        .timer = {.t1_usec = FLOW_T1_USEC,
                  .t2_usec = FLOW_T2_USEC,
                  .t4_usec = FLOW_T4_USEC,
                  .d_usec = FLOW_D_USEC},
        .user = "alice",
        .domain = "example.test",
        .auth = {.user = "alice", .password = "pw", .allow_md5 = false},
        .callbacks = {.userdata = &rec, .registration = rec_registration},
    });
    testrun(NULL != ua);
    testrun(0 != ov_sip_ua_register(ua, uri, 60));
    run_until(loop, cond_reg_called, &rec, FLOW_DEADLINE_MS);
    testrun(1 == rec.reg_calls);
    testrun(401 == rec.reg_code);
    testrun(!reg.saw_auth);
    ov_sip_ua_free(ua);

    /* 2b: MD5 accepted when allow_md5 == true AND realm matches */
    rec = (UaRecorder){0};
    reg.saw_auth = false;
    ua = ov_sip_ua_create((ov_sip_ua_config){
        .loop = loop,
        .transport = {.udp = {.host = "127.0.0.1", .port = 0, .type = UDP}},
        .timer = {.t1_usec = FLOW_T1_USEC,
                  .t2_usec = FLOW_T2_USEC,
                  .t4_usec = FLOW_T4_USEC,
                  .d_usec = FLOW_D_USEC},
        .user = "alice",
        .domain = "example.test",
        .auth = {.user = "alice",
                 .password = "pw",
                 .realm = "expected.test",
                 .allow_md5 = true},
        .callbacks = {.userdata = &rec, .registration = rec_registration},
    });
    testrun(NULL != ua);
    testrun(0 != ov_sip_ua_register(ua, uri, 60));
    run_until(loop, cond_reg_called, &rec, FLOW_DEADLINE_MS);
    testrun(1 == rec.reg_calls);
    testrun(200 == rec.reg_code);
    testrun(reg.saw_auth);
    ov_sip_ua_free(ua);

    /* 2c: Realm mismatch refused even with SHA-256 */
    rec = (UaRecorder){0};
    reg.saw_auth = false;
    reg.algo = OV_SIP_AUTH_SHA256;
    ua = ov_sip_ua_create((ov_sip_ua_config){
        .loop = loop,
        .transport = {.udp = {.host = "127.0.0.1", .port = 0, .type = UDP}},
        .timer = {.t1_usec = FLOW_T1_USEC,
                  .t2_usec = FLOW_T2_USEC,
                  .t4_usec = FLOW_T4_USEC,
                  .d_usec = FLOW_D_USEC},
        .user = "alice",
        .domain = "example.test",
        .auth = {.user = "alice", .password = "pw", .realm = "other.test"},
        .callbacks = {.userdata = &rec, .registration = rec_registration},
    });
    testrun(NULL != ua);
    testrun(0 != ov_sip_ua_register(ua, uri, 60));
    run_until(loop, cond_reg_called, &rec, FLOW_DEADLINE_MS);
    testrun(1 == rec.reg_calls);
    testrun(401 == rec.reg_code);
    testrun(!reg.saw_auth);
    ov_sip_ua_free(ua);

    ov_sip_transport_free(reg.transport);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      A SCRIPTED PEER
 *
 *      A transport which keeps whatever it receives: the test answers the
 *      requests of the user agent one by one, or sends requests of its own.
 *
 *      ------------------------------------------------------------------------
 */

#define SCRIPT_MAX 96
#define SCRIPT_T1_USEC (100 * 1000)

typedef struct {

    ov_sip_transport *transport;

    char host[OV_HOST_NAME_MAX];
    uint16_t port;

    char uri[OV_HOST_NAME_MAX + 32];
    char contact[OV_HOST_NAME_MAX + 32];
    char contact_line[OV_HOST_NAME_MAX + 48];

    ov_sip_message *requests[SCRIPT_MAX];
    ov_sip_peer sources[SCRIPT_MAX];
    size_t request_count;

    ov_sip_message *responses[SCRIPT_MAX];
    size_t response_count;
    size_t repeated; // responses which were there already

} Script;

/*----------------------------------------------------------------------------*/

static bool script_header_equal(const ov_sip_message *a,
                                const ov_sip_message *b, const char *name) {

    const ov_sip_header *ha = ov_sip_message_header(a, name);
    const ov_sip_header *hb = ov_sip_message_header(b, name);

    return ha && hb && (ha->value.length == hb->value.length) &&
           (0 == memcmp(ha->value.start, hb->value.start, ha->value.length));
}

/*----------------------------------------------------------------------------*/

static bool script_header_is(const ov_sip_message *msg, const char *name,
                             const char *value) {

    const ov_sip_header *h = ov_sip_message_header(msg, name);
    return h && ov_sip_pointer_equals(h->value, value);
}

/*----------------------------------------------------------------------------*/

static bool script_header_starts(const ov_sip_message *msg, const char *name,
                                 const char *prefix) {

    const ov_sip_header *h = ov_sip_message_header(msg, name);
    size_t len = strlen(prefix);

    return h && (h->value.length >= len) &&
           (0 == memcmp(h->value.start, prefix, len));
}

/*----------------------------------------------------------------------------*/

static uint32_t script_cseq(const ov_sip_message *msg) {

    ov_sip_cseq cseq = {0};

    if (!msg || !ov_sip_message_get_cseq(msg, &cseq))
        return 0;

    return cseq.number;
}

/*----------------------------------------------------------------------------*/

/* The tag of To (or of From) */
static bool script_tag(const ov_sip_message *msg, bool from, char *out,
                       size_t size) {

    ov_sip_address address = {0};

    if (!msg || !(from ? ov_sip_message_get_from(msg, &address)
                       : ov_sip_message_get_to(msg, &address)))
        return false;

    const ov_sip_param *tag = ov_sip_params_get(&address.params, "tag");

    if (!tag || !tag->value.start || (tag->value.length >= size))
        return false;

    memcpy(out, tag->value.start, tag->value.length);
    out[tag->value.length] = 0;

    return true;
}

/*----------------------------------------------------------------------------*/

/* Retransmissions are not kept. An ACK is never one. */
static void script_msg(void *userdata, ov_sip_message *msg,
                       const ov_sip_peer *source) {

    Script *s = userdata;

    if (!msg)
        return;

    if (ov_sip_message_is_response(msg)) {

        for (size_t i = 0; i < s->response_count; i++) {

            if ((s->responses[i]->status.code == msg->status.code) &&
                script_header_equal(s->responses[i], msg, OV_SIP_VIA) &&
                script_header_equal(s->responses[i], msg, OV_SIP_CSEQ)) {
                s->repeated++;
                ov_sip_message_free(msg);
                return;
            }
        }

        if (s->response_count < SCRIPT_MAX) {
            s->responses[s->response_count++] = msg;
        } else {
            ov_sip_message_free(msg);
        }

        return;
    }

    if (!ov_sip_message_method_is(msg, OV_SIP_METHOD_ACK)) {

        for (size_t i = 0; i < s->request_count; i++) {

            if (script_header_equal(s->requests[i], msg, OV_SIP_VIA) &&
                script_header_equal(s->requests[i], msg, OV_SIP_CSEQ)) {
                ov_sip_message_free(msg);
                return;
            }
        }
    }

    if (s->request_count < SCRIPT_MAX) {
        s->sources[s->request_count] = *source;
        s->requests[s->request_count++] = msg;
    } else {
        ov_sip_message_free(msg);
    }
}

/*----------------------------------------------------------------------------*/

static bool script_create(ov_event_loop *loop, Script *s) {

    memset(s, 0, sizeof(*s));

    s->transport = ov_sip_transport_create((ov_sip_transport_config){
        .loop = loop,
        .udp = {.host = "127.0.0.1", .port = 0, .type = UDP},
        .callbacks = {.userdata = s, .message = script_msg},
    });

    if (!s->transport ||
        !ov_sip_transport_sent_by(s->transport, OV_SIP_TRANSPORT_UDP, s->host,
                                  sizeof(s->host), &s->port))
        return false;

    snprintf(s->uri, sizeof(s->uri), "sip:script@%s:%u", s->host, s->port);
    snprintf(s->contact, sizeof(s->contact), "<%s>", s->uri);
    snprintf(s->contact_line, sizeof(s->contact_line), "Contact: <%s>\r\n",
             s->uri);

    return true;
}

/*----------------------------------------------------------------------------*/

static void script_free(Script *s) {

    for (size_t i = 0; i < s->request_count; i++)
        ov_sip_message_free(s->requests[i]);

    for (size_t i = 0; i < s->response_count; i++)
        ov_sip_message_free(s->responses[i]);

    ov_sip_transport_free(s->transport);
    memset(s, 0, sizeof(*s));
}

/*----------------------------------------------------------------------------*/

/* A script which is reached over TCP at its port too. The port was chosen for
 * UDP, somebody else may have it for TCP: another one then. */
static ov_sip_transport *script_create_tcp(ov_event_loop *loop, ov_io *io,
                                           Script *s) {

    for (int i = 0; i < 20; i++) {

        if (!script_create(loop, s))
            return NULL;

        ov_sip_transport *tcp =
            ov_sip_transport_create((ov_sip_transport_config){
                .loop = loop,
                .io = io,
                .tcp = {.host = "127.0.0.1", .port = s->port, .type = TCP},
                .callbacks = {.userdata = s, .message = script_msg},
            });

        if (tcp)
            return tcp;

        script_free(s);
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

static size_t script_count(const Script *s, const char *method) {

    size_t count = 0;

    for (size_t i = 0; i < s->request_count; i++) {

        if (ov_sip_message_method_is(s->requests[i], method))
            count++;
    }

    return count;
}

/*----------------------------------------------------------------------------*/

static const ov_sip_message *script_last(const Script *s, const char *method) {

    for (size_t i = s->request_count; i > 0; i--) {

        if (ov_sip_message_method_is(s->requests[i - 1], method))
            return s->requests[i - 1];
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

/* Wait for the n-th request of a method */
static bool script_wait(ov_event_loop *loop, const Script *s,
                        const char *method, size_t n) {

    uint64_t start = now_usec();

    while ((script_count(s, method) < n) &&
           ((now_usec() - start) < FLOW_DEADLINE_MS * 1000ULL))
        loop->run(loop, 5 * 1000);

    return script_count(s, method) >= n;
}

/*----------------------------------------------------------------------------*/

/* Answer a request which was received. The header are pairs of name and
 * value, ended by NULL. */
static bool script_reply(Script *s, const ov_sip_message *request,
                         uint16_t code, const char *to_tag, ...) {

    const ov_sip_peer *source = NULL;

    for (size_t i = 0; i < s->request_count; i++) {

        if (s->requests[i] == request)
            source = &s->sources[i];
    }

    if (!source)
        return false;

    ov_sip_message *r =
        ov_sip_message_create_response(request, code, NULL, to_tag);

    if (!r)
        return false;

    bool ok = true;

    va_list args;
    va_start(args, to_tag);

    const char *name = NULL;

    while (ok && (name = va_arg(args, const char *))) {
        const char *value = va_arg(args, const char *);
        ok = ov_sip_message_add_header(r, name, value);
    }

    va_end(args);

    if (ok) {
        r = ov_sip_message_finish(r, NULL, (ov_memory_pointer){0});
        ok = r && ov_sip_transport_send_response(s->transport, r, source);
    }

    ov_sip_message_free(r);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* Send a request of the script with a body (NULL: none) to a user agent */
static bool script_send_body(Script *s, const char *host, uint16_t port,
                             const char *method, const char *branch,
                             const char *call_id, const char *from_tag,
                             const char *to_tag, unsigned cseq,
                             const char *extra, const char *body) {

    char raw[4096] = {0};

    size_t length = body ? strlen(body) : 0;

    int bytes = snprintf(raw, sizeof(raw),
                         "%s sip:bob@%s:%u SIP/2.0\r\n"
                         "Via: SIP/2.0/UDP %s:%u;branch=%s\r\n"
                         "Max-Forwards: 70\r\n"
                         "From: <sip:script@example.test>;tag=%s\r\n"
                         "To: <sip:bob@example.test>%s%s\r\n"
                         "Call-ID: %s\r\n"
                         "CSeq: %u %s\r\n"
                         "%s%s"
                         "Content-Length: %zu\r\n\r\n%s",
                         method, host, port, s->host, s->port, branch,
                         from_tag, to_tag ? ";tag=" : "", to_tag ? to_tag : "",
                         call_id, cseq, method, extra ? extra : "",
                         body ? "Content-Type: application/sdp\r\n" : "",
                         length, body ? body : "");

    if ((bytes <= 0) || ((size_t)bytes >= sizeof(raw)))
        return false;

    ov_sip_message *m = ov_sip_parse_datagram((const uint8_t *)raw,
                                              (size_t)bytes,
                                              (ov_sip_message_config){0});
    if (!m)
        return false;

    ov_sip_peer dst = {.transport = OV_SIP_TRANSPORT_UDP, .port = port};
    strncpy(dst.host, host, sizeof(dst.host) - 1);

    bool ok = ov_sip_transport_send(s->transport, m, &dst);
    ov_sip_message_free(m);

    return ok;
}

/*----------------------------------------------------------------------------*/

/* Send a request of the script without body to a user agent */
static bool script_send(Script *s, const char *host, uint16_t port,
                        const char *method, const char *branch,
                        const char *call_id, const char *from_tag,
                        const char *to_tag, unsigned cseq, const char *extra) {

    return script_send_body(s, host, port, method, branch, call_id, from_tag,
                            to_tag, cseq, extra, NULL);
}

/*----------------------------------------------------------------------------*/

/* The response of that code for the request of that branch and method */
static const ov_sip_message *script_response(const Script *s,
                                             const char *branch,
                                             const char *method,
                                             uint16_t code) {

    for (size_t i = 0; i < s->response_count; i++) {

        const ov_sip_message *r = s->responses[i];

        ov_sip_via via = {0};
        ov_sip_cseq cseq = {0};

        if ((r->status.code != code) || !ov_sip_message_get_via(r, &via) ||
            !ov_sip_message_get_cseq(r, &cseq))
            continue;

        const ov_sip_param *b = ov_sip_params_get(&via.params, "branch");

        if (b && ov_sip_pointer_equals(b->value, branch) &&
            ov_sip_pointer_equals(cseq.method, method))
            return r;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

static const ov_sip_message *script_wait_response(ov_event_loop *loop,
                                                  const Script *s,
                                                  const char *branch,
                                                  const char *method,
                                                  uint16_t code) {

    uint64_t start = now_usec();

    while (!script_response(s, branch, method, code) &&
           ((now_usec() - start) < FLOW_DEADLINE_MS * 1000ULL))
        loop->run(loop, 5 * 1000);

    return script_response(s, branch, method, code);
}

/*----------------------------------------------------------------------------*/

static ov_sip_ua_config script_ua_config(ov_event_loop *loop, const char *user,
                                         UaRecorder *rec) {

    ov_sip_ua_config cfg = {
        .loop = loop,
        .transport = {.udp = {.host = "127.0.0.1", .port = 0, .type = UDP}},
        .timer = {.t1_usec = SCRIPT_T1_USEC,
                  .t2_usec = 4 * SCRIPT_T1_USEC,
                  .t4_usec = SCRIPT_T1_USEC,
                  .d_usec = SCRIPT_T1_USEC},
        .callbacks = {.userdata = rec,
                      .registration = rec_registration,
                      .incoming = rec_incoming,
                      .progress = rec_progress,
                      .established = rec_established,
                      .terminated = rec_terminated,
                      .reinvite = rec_reinvite,
                      .reinvite_result = rec_reinvite_result,
                      .options = rec_options},
    };

    strncpy(cfg.user, user, sizeof(cfg.user) - 1);
    strncpy(cfg.domain, "example.test", sizeof(cfg.domain) - 1);

    return cfg;
}

/*----------------------------------------------------------------------------*/

/* A call of the user agent which the script answers with 200.
 *
 * @return id of the call, 0 on error */
static uint64_t script_establish(ov_event_loop *loop, ov_sip_ua *ua, Script *s,
                                 const char *to_tag) {

    size_t invites = script_count(s, OV_SIP_METHOD_INVITE);
    size_t acks = script_count(s, OV_SIP_METHOD_ACK);

    uint64_t id = ov_sip_ua_call(ua, s->uri, NULL, (ov_memory_pointer){0});

    if ((0 == id) || !script_wait(loop, s, OV_SIP_METHOD_INVITE, invites + 1))
        return 0;

    if (!script_reply(s, script_last(s, OV_SIP_METHOD_INVITE), 200, to_tag,
                      OV_SIP_CONTACT, s->contact, NULL))
        return 0;

    if (!script_wait(loop, s, OV_SIP_METHOD_ACK, acks + 1))
        return 0;

    return id;
}

/*----------------------------------------------------------------------------*/

/* The final responses for the INVITE of a call of this side */
static int test_ov_sip_ua_invite_final_responses(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    const ov_memory_pointer none = {0};

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder ra = {0};
    ov_sip_ua_config cfg = script_ua_config(loop, "alice", &ra);
    strncpy(cfg.display, "Alice A", sizeof(cfg.display) - 1);

    ov_sip_ua *alice = ov_sip_ua_create(cfg);
    testrun(NULL != alice);

    /* 1. 100 is no progress, 183 is. A 2xx without Contact: the call is
     * over with 503 for the application, the 2xx is acknowledged and the
     * dialog ended with BYE (13.2.2.4) */

    uint64_t id = ov_sip_ua_call(alice, s.uri, NULL, none);
    testrun(0 != id);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 1));

    const ov_sip_message *inv = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(script_header_starts(inv, OV_SIP_FROM,
                                 "\"Alice A\" <sip:alice@example.test>;tag="));
    testrun(script_header_is(inv, OV_SIP_CSEQ, "1 INVITE"));
    testrun(NULL != ov_sip_message_header(inv, OV_SIP_CONTACT));
    testrun(NULL != ov_sip_message_header(inv, OV_SIP_ALLOW));
    testrun(NULL == ov_sip_message_header(inv, OV_SIP_USER_AGENT));
    testrun(CALL_CALLING == alice->calls->state);

    testrun(script_reply(&s, inv, 100, NULL, NULL));
    run_ms(loop, 30);
    testrun(0 == ra.progress_calls);
    testrun(CALL_EARLY == alice->calls->state);

    testrun(script_reply(&s, inv, 183, "t0", NULL));
    run_until(loop, cond_progress, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.progress_calls);
    testrun(id == ra.progress_id);
    testrun(183 == ra.progress_code);

    testrun(script_reply(&s, inv, 200, "t0", NULL));
    run_until(loop, cond_terminated, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.terminated_calls);
    testrun(id == ra.terminated_id);
    testrun(503 == ra.terminated_code);
    testrun(0 == ra.established_calls);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, 1));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, 1));
    testrun(script_header_is(script_last(&s, OV_SIP_METHOD_ACK), OV_SIP_CSEQ,
                             "1 ACK"));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_BYE), 200, NULL,
                         NULL));
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(alice));
    testrun(1 == ra.terminated_calls);

    /* 2. Ended by the application before any response, answered with 2xx
     * nevertheless: the dialog is acknowledged and ended with BYE, the
     * application hears nothing of it */

    ra = (UaRecorder){0};
    id = ov_sip_ua_call(alice, s.uri, NULL, none);
    testrun(0 != id);
    testrun(ov_sip_ua_call_hangup(alice, id));
    testrun(!ov_sip_ua_call_hangup(alice, id));
    testrun(!ov_sip_ua_call_reinvite(alice, id, NULL, none));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 2));
    testrun(0 == script_count(&s, OV_SIP_METHOD_CANCEL));

    inv = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(script_reply(&s, inv, 200, "t1", OV_SIP_CONTACT, s.contact, NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, 2));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, 2));

    char tag[64] = {0};
    const ov_sip_message *ack = script_last(&s, OV_SIP_METHOD_ACK);
    const ov_sip_message *bye = script_last(&s, OV_SIP_METHOD_BYE);
    testrun(script_tag(ack, false, tag, sizeof(tag)));
    testrun(0 == strcmp(tag, "t1"));
    testrun(1 == script_cseq(ack));
    testrun(script_tag(bye, false, tag, sizeof(tag)));
    testrun(0 == strcmp(tag, "t1"));
    testrun(2 == script_cseq(bye));
    testrun(script_header_equal(bye, inv, OV_SIP_CALL_ID));
    testrun(ov_sip_pointer_equals(bye->request.uri, s.uri));

    testrun(script_reply(&s, bye, 200, NULL, NULL));
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(alice));
    testrun(0 == ra.terminated_calls);
    testrun(0 == ra.established_calls);
    testrun(0 == script_count(&s, OV_SIP_METHOD_CANCEL));

    /* 3. Ended after a provisional response: one CANCEL with the Via,
     * the Request-URI and the number of CSeq of the INVITE */

    ra = (UaRecorder){0};
    id = ov_sip_ua_call(alice, s.uri, NULL, none);
    testrun(0 != id);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 3));
    inv = script_last(&s, OV_SIP_METHOD_INVITE);

    testrun(script_reply(&s, inv, 180, "t2", NULL));
    run_until(loop, cond_progress, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.progress_calls);

    testrun(ov_sip_ua_call_hangup(alice, id));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_CANCEL, 1));

    const ov_sip_message *cancel = script_last(&s, OV_SIP_METHOD_CANCEL);
    testrun(script_header_equal(cancel, inv, OV_SIP_VIA));
    testrun(script_header_equal(cancel, inv, OV_SIP_CALL_ID));
    testrun(script_header_equal(cancel, inv, OV_SIP_FROM));
    testrun(script_header_equal(cancel, inv, OV_SIP_TO));
    testrun(script_header_is(cancel, OV_SIP_CSEQ, "1 CANCEL"));
    testrun(ov_sip_pointer_equals(cancel->request.uri, s.uri));

    /* Another provisional response: no second CANCEL, no progress */

    testrun(script_reply(&s, inv, 181, "t2", NULL));
    run_ms(loop, 30);
    testrun(1 == script_count(&s, OV_SIP_METHOD_CANCEL));
    testrun(1 == ra.progress_calls);

    size_t acks = script_count(&s, OV_SIP_METHOD_ACK);
    testrun(script_reply(&s, cancel, 200, "t2", NULL));
    testrun(script_reply(&s, inv, 487, "t2", NULL));
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(alice));
    testrun(0 == ra.terminated_calls);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, acks + 1));
    testrun(script_header_is(script_last(&s, OV_SIP_METHOD_ACK), OV_SIP_CSEQ,
                             "1 ACK"));

    /* 4. The 2xx again: the ACK again. The 2xx of another branch of a
     * forked INVITE: its dialog is acknowledged and ended, the call
     * is as it was */

    ra = (UaRecorder){0};
    id = script_establish(loop, alice, &s, "t3");
    testrun(0 != id);
    testrun(1 == ra.established_calls);
    testrun(id == ra.established_id);

    inv = script_last(&s, OV_SIP_METHOD_INVITE);
    acks = script_count(&s, OV_SIP_METHOD_ACK);
    size_t byes = script_count(&s, OV_SIP_METHOD_BYE);

    testrun(script_reply(&s, inv, 200, "t3", OV_SIP_CONTACT, s.contact, NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, acks + 1));
    testrun(script_tag(script_last(&s, OV_SIP_METHOD_ACK), false, tag,
                       sizeof(tag)));
    testrun(0 == strcmp(tag, "t3"));
    testrun(1 == ra.established_calls);
    testrun(byes == script_count(&s, OV_SIP_METHOD_BYE));

    testrun(script_reply(&s, inv, 200, "t4", OV_SIP_CONTACT, s.contact, NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, acks + 2));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, byes + 1));
    testrun(script_tag(script_last(&s, OV_SIP_METHOD_ACK), false, tag,
                       sizeof(tag)));
    testrun(0 == strcmp(tag, "t4"));
    bye = script_last(&s, OV_SIP_METHOD_BYE);
    testrun(script_tag(bye, false, tag, sizeof(tag)));
    testrun(0 == strcmp(tag, "t4"));
    testrun(script_reply(&s, bye, 200, NULL, NULL));
    run_ms(loop, 30);
    testrun(1 == ov_sip_ua_calls(alice));
    testrun(1 == ra.established_calls);
    testrun(0 == ra.terminated_calls);

    testrun(ov_sip_ua_call_hangup(alice, id));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, byes + 2));
    bye = script_last(&s, OV_SIP_METHOD_BYE);
    testrun(script_tag(bye, false, tag, sizeof(tag)));
    testrun(0 == strcmp(tag, "t3"));
    testrun(script_reply(&s, bye, 200, NULL, NULL));
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(alice));

    /* The 2xx of a third branch, after the call ended: as the one before */

    acks = script_count(&s, OV_SIP_METHOD_ACK);
    byes = script_count(&s, OV_SIP_METHOD_BYE);
    testrun(script_reply(&s, inv, 200, "t4b", OV_SIP_CONTACT, s.contact, NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, acks + 1));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, byes + 1));
    testrun(script_tag(script_last(&s, OV_SIP_METHOD_ACK), false, tag,
                       sizeof(tag)));
    testrun(0 == strcmp(tag, "t4b"));
    bye = script_last(&s, OV_SIP_METHOD_BYE);
    testrun(script_tag(bye, false, tag, sizeof(tag)));
    testrun(0 == strcmp(tag, "t4b"));
    testrun(script_reply(&s, bye, 200, NULL, NULL));
    run_ms(loop, 30);
    testrun(0 == ov_sip_ua_calls(alice));

    /* ... again: the ACK was lost, it is no other dialog to end */

    testrun(script_reply(&s, inv, 200, "t4b", OV_SIP_CONTACT, s.contact, NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, acks + 2));
    run_ms(loop, 30);
    testrun(byes + 1 == script_count(&s, OV_SIP_METHOD_BYE));

    /* ... and of any number of others: not more than some of them are ended,
     * and there is room for requests of our own. t4 and t4b were before. */

    for (size_t i = 0; i < 5 * IMPL_UNWANTED_MAX; i++) {
        char other[20] = {0};
        snprintf(other, sizeof(other), "flood%zu", i);
        testrun(script_reply(&s, inv, 200, other, OV_SIP_CONTACT, s.contact,
                             NULL));
        run_ms(loop, 2);
    }

    run_ms(loop, 50);
    size_t ended = 0;
    const Ended *last_ended = &alice->ended[0];
    for (size_t i = 0; i < IMPL_ENDED_MAX; i++)
        if (alice->ended[i].until_usec > last_ended->until_usec)
            last_ended = &alice->ended[i];
    for (size_t i = 0; i < IMPL_ENDED_MAX; i++)
        if (alice->ended[i].call == last_ended->call) ended++;
    testrun(IMPL_UNWANTED_MAX == ended);
    testrun(acks + IMPL_UNWANTED_MAX == script_count(&s, OV_SIP_METHOD_ACK));

    // over after 32 s
    for (size_t i = 0; i < IMPL_ENDED_MAX; i++) alice->ended[i].until_usec = 1;
    acks = script_count(&s, OV_SIP_METHOD_ACK);
    testrun(script_reply(&s, inv, 200, "late", OV_SIP_CONTACT, s.contact, NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, acks + 1));

    /* 5. A challenge without credentials to answer it with is final */

    const uint8_t secret[] = "0123456789abcdef";
    char nonce[OV_SIP_AUTH_NONCE_SIZE] = {0};
    testrun(ov_sip_auth_nonce_create(secret, 16, 1000, nonce, sizeof(nonce)));
    char *challenge = ov_sip_auth_challenge_create(
        "r.test", nonce, NULL, OV_SIP_AUTH_SHA256, true, false, false);
    testrun(NULL != challenge);

    ra = (UaRecorder){0};
    id = ov_sip_ua_call(alice, s.uri, NULL, none);
    testrun(0 != id);
    size_t invites = script_count(&s, OV_SIP_METHOD_INVITE) + 1;
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, invites));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 401, "t5",
                         OV_SIP_WWW_AUTHENTICATE, challenge, NULL));
    run_until(loop, cond_terminated, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.terminated_calls);
    testrun(id == ra.terminated_id);
    testrun(401 == ra.terminated_code);
    run_ms(loop, 30);
    testrun(invites == script_count(&s, OV_SIP_METHOD_INVITE));

    free(challenge);

    ov_sip_ua_free(alice);
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A 2xx for the INVITE of this side without a Contact which can be used
 * (13.2.2.4): the other side sends it again until it is acknowledged and
 * keeps the call. It is acknowledged and ended with BYE at where the
 * INVITE went, the application hears of a failed call once. */
static int test_ov_sip_ua_invite_ok_without_contact(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    const ov_memory_pointer none = {0};

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder ra = {0};
    ov_sip_ua *alice = ov_sip_ua_create(script_ua_config(loop, "alice", &ra));
    testrun(NULL != alice);

    char route[OV_HOST_NAME_MAX + 32] = {0};
    snprintf(route, sizeof(route), "<sip:%s:%u;lr>", s.host, s.port);

    const struct {
        const char *contact;
        bool record_route;
    } cases[] = {
        {NULL, false},                /* no Contact */
        {"<tel:+4930123456>", false}, /* a scheme which is not SIP */
        {"<sip:>", false},            /* a URI which is none */
        {"*", false},                 /* no target */
        {NULL, true},                 /* through a proxy */
    };

    char tag[64] = {0};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        char to_tag[16] = {0};
        snprintf(to_tag, sizeof(to_tag), "nc%zu", i);

        size_t invites = script_count(&s, OV_SIP_METHOD_INVITE);
        size_t acks = script_count(&s, OV_SIP_METHOD_ACK);
        size_t byes = script_count(&s, OV_SIP_METHOD_BYE);

        ra = (UaRecorder){0};

        uint64_t id = ov_sip_ua_call(alice, s.uri, NULL, none);
        testrun(0 != id);
        testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, invites + 1));

        const ov_sip_message *inv = script_last(&s, OV_SIP_METHOD_INVITE);
        testrun(script_header_is(inv, OV_SIP_CSEQ, "1 INVITE"));

        const char *contact = cases[i].contact;
        const char *rr = cases[i].record_route ? route : NULL;

        testrun(script_reply(&s, inv, 200, to_tag,
                             contact ? OV_SIP_CONTACT
                                     : (rr ? OV_SIP_RECORD_ROUTE : NULL),
                             contact ? contact : rr, NULL));

        /* The application: the call failed, once */

        run_until(loop, cond_terminated, &ra, FLOW_DEADLINE_MS);
        testrun(1 == ra.terminated_calls);
        testrun(id == ra.terminated_id);
        testrun(503 == ra.terminated_code);
        testrun(0 == ra.established_calls);

        /* The ACK: the number of CSeq of the INVITE, to where the INVITE
         * went */

        testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, acks + 1));
        testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, byes + 1));

        const ov_sip_message *ack = script_last(&s, OV_SIP_METHOD_ACK);
        testrun(ov_sip_message_method_is(ack, OV_SIP_METHOD_ACK));
        testrun(ov_sip_pointer_equals(ack->request.uri, s.uri));
        testrun(script_header_equal(ack, inv, OV_SIP_CALL_ID));
        testrun(script_header_equal(ack, inv, OV_SIP_FROM));
        testrun(script_tag(ack, false, tag, sizeof(tag)));
        testrun(0 == strcmp(tag, to_tag));
        testrun(script_header_is(ack, OV_SIP_CSEQ, "1 ACK"));

        /* The BYE: the next number */

        const ov_sip_message *bye = script_last(&s, OV_SIP_METHOD_BYE);
        testrun(ov_sip_message_method_is(bye, OV_SIP_METHOD_BYE));
        testrun(ov_sip_pointer_equals(bye->request.uri, s.uri));
        testrun(script_header_equal(bye, inv, OV_SIP_CALL_ID));
        testrun(script_header_equal(bye, inv, OV_SIP_FROM));
        testrun(script_tag(bye, false, tag, sizeof(tag)));
        testrun(0 == strcmp(tag, to_tag));
        testrun(script_header_is(bye, OV_SIP_CSEQ, "2 BYE"));

        /* The route set is the Record-Route of the 2xx */

        if (rr) {
            testrun(script_header_is(ack, OV_SIP_ROUTE, rr));
            testrun(script_header_is(bye, OV_SIP_ROUTE, rr));
        } else {
            testrun(NULL == ov_sip_message_header(ack, OV_SIP_ROUTE));
            testrun(NULL == ov_sip_message_header(bye, OV_SIP_ROUTE));
        }

        /* The 2xx again (the ACK was lost): the ACK again, nothing else */

        testrun(1 == ov_sip_ua_calls(alice));

        testrun(script_reply(&s, inv, 200, to_tag,
                             contact ? OV_SIP_CONTACT
                                     : (rr ? OV_SIP_RECORD_ROUTE : NULL),
                             contact ? contact : rr, NULL));
        testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, acks + 2));
        run_ms(loop, 30);

        const ov_sip_message *again = script_last(&s, OV_SIP_METHOD_ACK);
        testrun(again != ack);
        testrun(ov_sip_pointer_equals(again->request.uri, s.uri));
        testrun(script_header_equal(again, ack, OV_SIP_CALL_ID));
        testrun(script_header_equal(again, ack, OV_SIP_FROM));
        testrun(script_header_equal(again, ack, OV_SIP_TO));
        testrun(script_header_is(again, OV_SIP_CSEQ, "1 ACK"));

        testrun(acks + 2 == script_count(&s, OV_SIP_METHOD_ACK));
        testrun(byes + 1 == script_count(&s, OV_SIP_METHOD_BYE));
        testrun(1 == ra.terminated_calls);
        testrun(0 == ra.established_calls);

        /* The BYE is answered: the dialog is gone */

        testrun(script_reply(&s, bye, 200, NULL, NULL));
        run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
        testrun(0 == ov_sip_ua_calls(alice));
        testrun(NULL == alice->calls);
        testrun(NULL == alice->pending);
        testrun(1 == ra.terminated_calls);
        testrun(byes + 1 == script_count(&s, OV_SIP_METHOD_BYE));
    }

    /* Ended by the application before the 2xx without Contact: it is
     * acknowledged and ended too, the application hears nothing */

    size_t invites = script_count(&s, OV_SIP_METHOD_INVITE);
    size_t acks = script_count(&s, OV_SIP_METHOD_ACK);
    size_t byes = script_count(&s, OV_SIP_METHOD_BYE);

    ra = (UaRecorder){0};

    uint64_t id = ov_sip_ua_call(alice, s.uri, NULL, none);
    testrun(0 != id);
    testrun(ov_sip_ua_call_hangup(alice, id));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, invites + 1));

    const ov_sip_message *inv = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(script_reply(&s, inv, 200, "gone", NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, acks + 1));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, byes + 1));

    const ov_sip_message *ack = script_last(&s, OV_SIP_METHOD_ACK);
    const ov_sip_message *bye = script_last(&s, OV_SIP_METHOD_BYE);
    testrun(ov_sip_pointer_equals(ack->request.uri, s.uri));
    testrun(script_tag(ack, false, tag, sizeof(tag)));
    testrun(0 == strcmp(tag, "gone"));
    testrun(script_header_is(ack, OV_SIP_CSEQ, "1 ACK"));
    testrun(ov_sip_pointer_equals(bye->request.uri, s.uri));
    testrun(script_header_equal(bye, inv, OV_SIP_CALL_ID));
    testrun(script_tag(bye, false, tag, sizeof(tag)));
    testrun(0 == strcmp(tag, "gone"));
    testrun(script_header_is(bye, OV_SIP_CSEQ, "2 BYE"));

    testrun(script_reply(&s, bye, 200, NULL, NULL));
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(alice));
    testrun(0 == ra.terminated_calls);
    testrun(0 == ra.established_calls);

    ov_sip_ua_free(alice);

    /* The BYE is never answered: the dialog is gone with the end of its
     * transaction (64 * T1). Until then the 2xx is acknowledged. */

    ov_sip_ua_config quick = script_ua_config(loop, "alice", &ra);
    quick.timer.t1_usec = 50 * 1000;
    quick.timer.t2_usec = 100 * 1000;
    quick.timer.t4_usec = 5 * 1000;
    quick.timer.d_usec = 5 * 1000;

    alice = ov_sip_ua_create(quick);
    testrun(NULL != alice);

    invites = script_count(&s, OV_SIP_METHOD_INVITE);
    acks = script_count(&s, OV_SIP_METHOD_ACK);
    byes = script_count(&s, OV_SIP_METHOD_BYE);

    ra = (UaRecorder){0};

    id = ov_sip_ua_call(alice, s.uri, NULL, none);
    testrun(0 != id);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, invites + 1));

    inv = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(script_reply(&s, inv, 200, "late", NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, acks + 1));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, byes + 1));
    testrun(1 == ra.terminated_calls);
    testrun(503 == ra.terminated_code);

    testrun(script_reply(&s, inv, 200, "late", NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, acks + 2));

    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(alice));
    testrun(NULL == alice->calls);
    testrun(NULL == alice->pending);
    testrun(1 == ra.terminated_calls);
    testrun(id == ra.terminated_id);
    testrun(503 == ra.terminated_code);
    testrun(byes + 1 == script_count(&s, OV_SIP_METHOD_BYE));

    ov_sip_ua_free(alice);
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The credentials make a request too big for UDP: it is sent by TCP then */
static const char *contact_of(const ov_sip_message *msg, char *out,
                              size_t size) {

    const ov_sip_header *h = ov_sip_message_header(msg, OV_SIP_CONTACT);
    snprintf(out, size, "%.*s", h ? (int)h->value.length : 0,
             h ? (const char *)h->value.start : "");
    return out;
}

/* Requests which get too big for UDP by their credentials */
static int check_too_big_paths(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(loop && io);

    Script s = {0};
    ov_sip_transport *tcp = script_create_tcp(loop, io, &s);
    testrun(tcp);

    UaRecorder ra = {0};
    ov_sip_ua_config cfg = script_ua_config(loop, "alice", &ra);
    cfg.transport.io = io;
    cfg.transport.tcp =
        (ov_socket_configuration){.host = "127.0.0.1", .type = TCP};
    strncpy(cfg.auth.user, "alice-auth", sizeof(cfg.auth.user) - 1);
    // (the peer of the script is called by its address)
    strncpy(cfg.auth.challengers[0], "127.0.0.1",
            sizeof(cfg.auth.challengers[0]) - 1);
    strncpy(cfg.auth.password, "pw", sizeof(cfg.auth.password) - 1);
    ov_sip_ua *alice = ov_sip_ua_create(cfg);
    testrun(alice);

    char nonce[1300] = {0};
    memset(nonce, 'a', sizeof(nonce) - 1);
    char *challenge = ov_sip_auth_challenge_create(
        "r.test", nonce, NULL, OV_SIP_AUTH_SHA256, true, false, false);
    testrun(challenge);

    ov_sip_transport *udp = s.transport;
    const ov_memory_pointer none = {0};

    /* 1. It rings over TCP, and the connection is closed: the call is over,
     * it is not sent once more over UDP. The peer has TCP. */

    testrun(0 != ov_sip_ua_call(alice, s.uri, NULL, none));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 1));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 407, "p1",
                         OV_SIP_PROXY_AUTHENTICATE, challenge, NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 2));
    const ov_sip_message *msg = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(script_header_starts(msg, OV_SIP_VIA, "SIP/2.0/TCP "));

    ov_sip_peer closed = {.transport = OV_SIP_TRANSPORT_TCP,
                          .port = s.port,
                          .connection = 1};
    strncpy(closed.host, s.host, sizeof(closed.host) - 1);
    testrun(alice->pending && alice->pending->big);
    transport_closed(alice, &closed);

    // (another connection than the one of the request)
    testrun(0 == ra.terminated_calls);
    testrun(alice->pending->delivered);
    uint64_t txn = alice->calls->invite_txn;
    void *context = (void *)(uintptr_t)alice->pending->id;
    ov_sip_transactions_drop(alice->transactions, txn);
    tu_error(alice, txn, context, true, OV_SIP_TRANSACTION_TRANSPORT_ERROR);
    testrun(1 == ra.terminated_calls);
    testrun(503 == ra.terminated_code);
    testrun(2 == script_count(&s, OV_SIP_METHOD_INVITE));
    testrun(!no_tcp_at(alice, &closed));

    /* 2. The ACK of a 2xx goes over TCP, and over UDP if the 2xx is sent
     * again nevertheless */

    uint64_t id = ov_sip_ua_call(alice, s.uri, NULL, none);
    testrun(0 != id);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 3));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 407, "p2",
                         OV_SIP_PROXY_AUTHENTICATE, challenge, NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 4));

    const ov_sip_message *invite = script_last(&s, OV_SIP_METHOD_INVITE);
    s.transport = tcp;
    size_t acks = script_count(&s, OV_SIP_METHOD_ACK);
    testrun(script_reply(&s, invite, 200, "t2", OV_SIP_CONTACT, s.contact,
                         NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, acks + 1));
    msg = script_last(&s, OV_SIP_METHOD_ACK);
    testrun(script_header_starts(msg, OV_SIP_VIA, "SIP/2.0/TCP "));

    for (size_t i = 2; i < 4; i++) {
        testrun(script_reply(&s, invite, 200, "t2", OV_SIP_CONTACT, s.contact,
                             NULL));
        testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, acks + i));
        msg = script_last(&s, OV_SIP_METHOD_ACK);
        testrun(script_header_starts(msg, OV_SIP_VIA, "SIP/2.0/UDP "));
        testrun(ov_sip_message_header(msg, OV_SIP_PROXY_AUTHORIZATION));
        testrun(script_header_is(msg, OV_SIP_CSEQ, "2 ACK"));
    }

    s.transport = udp;

    /* 3. The call is ended, the BYE with credentials is too big, and there is
     * no TCP: it is sent over UDP, the peer kept the call */

    testrun(ov_sip_ua_call_hangup(alice, id));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, 1));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_BYE), 407, "t2",
                         OV_SIP_PROXY_AUTHENTICATE, challenge, NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, 2));
    msg = script_last(&s, OV_SIP_METHOD_BYE);
    testrun(script_header_starts(msg, OV_SIP_VIA, "SIP/2.0/TCP "));

    testrun(alice->pending && alice->pending->big);
    tu_error(alice, 0, (void *)(uintptr_t)alice->pending->id, true,
             OV_SIP_TRANSACTION_TRANSPORT_ERROR);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, 3));
    msg = script_last(&s, OV_SIP_METHOD_BYE);
    testrun(script_header_starts(msg, OV_SIP_VIA, "SIP/2.0/UDP "));
    testrun(ov_sip_message_header(msg, OV_SIP_PROXY_AUTHORIZATION));
    testrun(no_tcp_at(alice, &closed));

    /* Several peers without TCP are known, the oldest one is forgotten */

    ov_sip_peer other = closed;
    for (size_t i = 1; i < IMPL_NO_TCP_PEERS; i++) {
        other.port = (uint16_t)i;
        no_tcp_note(alice, &other);
        testrun(no_tcp_at(alice, &closed));
    }
    other.port = IMPL_NO_TCP_PEERS;
    no_tcp_note(alice, &other);
    testrun(no_tcp_at(alice, &other));
    testrun(!no_tcp_at(alice, &closed));

    /* 4. The INVITE was sent over UDP, and TCP works by now: the CANCEL, as big
     * as it may be, is of the transaction of the INVITE */

    char name[951] = {0};
    char big_uri[1100] = {0};
    memset(name, 'b', sizeof(name) - 1);
    snprintf(big_uri, sizeof(big_uri), "sip:%s@%s:%u", name, s.host, s.port);

    no_tcp_note(alice, &closed);
    const size_t invites = script_count(&s, OV_SIP_METHOD_INVITE);
    ra = (UaRecorder){0};
    id = ov_sip_ua_call(alice, big_uri, NULL, none);
    testrun(0 != id);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, invites + 1));
    invite = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(script_header_starts(invite, OV_SIP_VIA, "SIP/2.0/UDP "));

    memset(alice->no_tcp, 0, sizeof(alice->no_tcp));
    testrun(script_reply(&s, invite, 180, "t4", NULL));
    run_until(loop, cond_progress, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.progress_calls);

    testrun(ov_sip_ua_call_hangup(alice, id));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_CANCEL, 1));
    testrun(script_header_equal(script_last(&s, OV_SIP_METHOD_CANCEL), invite,
                                OV_SIP_VIA));

    free(challenge);
    ov_sip_ua_free(alice);
    ov_sip_transport_free(tcp);
    script_free(&s);
    ov_io_free(io);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_wrong_password_once(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder ra = {0};
    ov_sip_ua_config cfg = script_ua_config(loop, "alice", &ra);
    strncpy(cfg.auth.user, "alice-auth", sizeof(cfg.auth.user) - 1);
    // (the peer of the script is called by its address)
    strncpy(cfg.auth.challengers[0], "127.0.0.1",
            sizeof(cfg.auth.challengers[0]) - 1);
    strncpy(cfg.auth.password, "wrong", sizeof(cfg.auth.password) - 1);
    ov_sip_ua *alice = ov_sip_ua_create(cfg);
    testrun(alice);

    // i: whether the server says that just the nonce is too old
    for (int i = 0; i < 2; i++) {

        char *first = ov_sip_auth_challenge_create(
            "r.test", "0123", NULL, OV_SIP_AUTH_SHA256, true, false, false);
        char *second = ov_sip_auth_challenge_create(
            "r.test", "4567", NULL, OV_SIP_AUTH_SHA256, true, false, 1 == i);
        testrun(first && second);

        size_t sent = script_count(&s, OV_SIP_METHOD_INVITE);
        testrun(ov_sip_ua_call(alice, s.uri, NULL, (ov_memory_pointer){0}));
        testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, sent + 1));
        testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 407,
                             "p", OV_SIP_PROXY_AUTHENTICATE, first, NULL));
        testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, sent + 2));
        testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 407,
                             "p", OV_SIP_PROXY_AUTHENTICATE, second, NULL));

        if (0 == i) {

            run_until(loop, cond_terminated, &ra, FLOW_DEADLINE_MS);
            testrun(1 == ra.terminated_calls);
            testrun(407 == ra.terminated_code);
            run_ms(loop, 30);
            testrun(sent + 2 == script_count(&s, OV_SIP_METHOD_INVITE));

        } else {

            testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, sent + 3));
            testrun(1 == ra.terminated_calls);
        }

        free(first);
        free(second);
    }

    ov_sip_ua_free(alice);
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_sip_ua_auth_retry_too_big(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(NULL != io);

    Script s = {0};
    ov_sip_transport *tcp = script_create_tcp(loop, io, &s);
    testrun(NULL != tcp);

    UaRecorder ra = {0};
    ov_sip_ua_config cfg = script_ua_config(loop, "alice", &ra);
    cfg.transport.io = io;
    cfg.transport.tcp =
        (ov_socket_configuration){.host = "127.0.0.1", .type = TCP};
    strncpy(cfg.auth.user, "alice-auth", sizeof(cfg.auth.user) - 1);
    // (the peer of the script is called by its address)
    strncpy(cfg.auth.challengers[0], "127.0.0.1",
            sizeof(cfg.auth.challengers[0]) - 1);
    strncpy(cfg.auth.password, "pw", sizeof(cfg.auth.password) - 1);
    ov_sip_ua *alice = ov_sip_ua_create(cfg);
    testrun(NULL != alice);

    char value[200] = {0};
    char sdp[700] = {0};
    memset(sdp, 'a', sizeof(sdp) - 1);
    ov_memory_pointer body = {.start = (uint8_t *)sdp, .length = strlen(sdp)};

    testrun(0 != ov_sip_ua_call(alice, s.uri, "application/sdp", body));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 1));
    const ov_sip_message *first = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(script_header_starts(first, OV_SIP_VIA, "SIP/2.0/UDP "));

    char *challenge = ov_sip_auth_challenge_create(
        "r.test", "0123456789abcdef", NULL, OV_SIP_AUTH_SHA256, true, false,
        false);
    testrun(challenge);
    testrun(script_reply(&s, first, 407, "p1", OV_SIP_PROXY_AUTHENTICATE,
                         challenge, NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 2));

    const ov_sip_message *second = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(OV_SIP_UA_UDP_MAX < second->buffer->length);
    testrun(script_header_starts(second, OV_SIP_VIA, "SIP/2.0/TCP "));
    testrun(script_header_is(second, OV_SIP_CSEQ, "2 INVITE"));
    testrun(script_header_is(second, "Content-Type", "application/sdp"));
    testrun(second->body.length == strlen(sdp));
    testrun(NULL != ov_sip_message_header(second, OV_SIP_PROXY_AUTHORIZATION));
    testrun(OV_SIP_TRANSPORT_TCP == alice->calls->peer.transport);

    // the Contact of TCP, not the one of the first
    testrun(1 == ov_sip_message_header_count(second, OV_SIP_CONTACT));
    testrun(strstr(contact_of(second, value, sizeof(value)), "transport=tcp"));

    /* There is no TCP: over UDP again, as it is (RFC 3261 18.1.1) */

    const uint64_t failed = alice->calls->invite_txn;
    testrun(alice->pending && alice->pending->big);
    void *context = (void *)(uintptr_t)alice->pending->id;
    ov_sip_transactions_drop(alice->transactions, failed);
    tu_error(alice, failed, context, true, OV_SIP_TRANSACTION_TRANSPORT_ERROR);

    testrun(0 == ra.terminated_calls);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 3));
    const ov_sip_message *third = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(OV_SIP_UA_UDP_MAX < third->buffer->length);
    testrun(script_header_starts(third, OV_SIP_VIA, "SIP/2.0/UDP "));
    testrun(script_header_is(third, OV_SIP_CSEQ, "3 INVITE"));
    testrun(third->body.length == strlen(sdp));
    testrun(NULL != ov_sip_message_header(third, OV_SIP_PROXY_AUTHORIZATION));
    testrun(1 == ov_sip_message_header_count(third, OV_SIP_CONTACT));
    testrun(!strstr(contact_of(third, value, sizeof(value)), "transport"));
    testrun(OV_SIP_TRANSPORT_UDP == alice->calls->peer.transport);
    testrun(alice->calls->invite_txn != failed);

    // it fails there as well: the end, not once more
    testrun(alice->pending && !alice->pending->big);
    const uint64_t last = alice->calls->invite_txn;
    context = (void *)(uintptr_t)alice->pending->id;
    ov_sip_transactions_drop(alice->transactions, last);
    tu_error(alice, last, context, true, OV_SIP_TRANSACTION_TRANSPORT_ERROR);
    testrun(1 == ra.terminated_calls);
    testrun(NULL == alice->calls);

    /* The peer is not tried over TCP for a while, others are */
    ov_sip_peer peer = {.transport = OV_SIP_TRANSPORT_UDP, .port = s.port};
    strncpy(peer.host, s.host, sizeof(peer.host) - 1);
    testrun(!too_big(alice, &peer, OV_SIP_UA_UDP_MAX + 1));
    peer.port++;
    testrun(too_big(alice, &peer, OV_SIP_UA_UDP_MAX + 1));
    testrun(!too_big(alice, &peer, OV_SIP_UA_UDP_MAX));
    peer.port--;
    alice->no_tcp[0].until_usec = now_usec();
    testrun(too_big(alice, &peer, OV_SIP_UA_UDP_MAX + 1));

    free(challenge);
    ov_sip_ua_free(alice);
    ov_sip_transport_free(tcp);
    script_free(&s);
    ov_io_free(io);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Challenges for INVITE, OPTIONS, re-INVITE and BYE */
static int test_ov_sip_ua_auth_retries(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    const ov_memory_pointer none = {0};

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder ra = {0};
    ov_sip_ua_config cfg = script_ua_config(loop, "alice", &ra);
    strncpy(cfg.auth.user, "alice-auth", sizeof(cfg.auth.user) - 1);
    // (the peer of the script is called by its address)
    strncpy(cfg.auth.challengers[0], "127.0.0.1",
            sizeof(cfg.auth.challengers[0]) - 1);
    strncpy(cfg.auth.password, "pw", sizeof(cfg.auth.password) - 1);

    ov_sip_ua *alice = ov_sip_ua_create(cfg);
    testrun(NULL != alice);

    const uint8_t secret[] = "0123456789abcdef";
    char nonce[OV_SIP_AUTH_NONCE_SIZE] = {0};
    testrun(ov_sip_auth_nonce_create(secret, 16, 1000, nonce, sizeof(nonce)));

    char *ch256 = ov_sip_auth_challenge_create(
        "r.test", nonce, NULL, OV_SIP_AUTH_SHA256, true, false, false);
    char *ch512 = ov_sip_auth_challenge_create(
        "r.test", nonce, NULL, OV_SIP_AUTH_SHA512_256, true, false, false);
    testrun(ch256 && ch512);

    /* 1. INVITE with a body: of several challenges the strongest one is
     * answered, one which is no challenge is ignored. The request is
     * sent again with the next CSeq, a new branch, its body and its
     * Content-Type. After two attempts the 407 is final. */

    const char *sdp = "v=0\r\no=alice 1 1 IN IP4 127.0.0.1\r\n";
    ov_memory_pointer body = {.start = (uint8_t *)sdp, .length = strlen(sdp)};

    uint64_t id = ov_sip_ua_call(alice, s.uri, "application/sdp", body);
    testrun(0 != id);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 1));
    const ov_sip_message *i1 = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(NULL == ov_sip_message_header(i1, OV_SIP_PROXY_AUTHORIZATION));

    testrun(script_reply(&s, i1, 407, "p1", OV_SIP_PROXY_AUTHENTICATE,
                         "Bogus nothing", OV_SIP_PROXY_AUTHENTICATE, ch256,
                         OV_SIP_PROXY_AUTHENTICATE, ch512, NULL));

    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 2));
    const ov_sip_message *i2 = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(script_header_is(i2, OV_SIP_CSEQ, "2 INVITE"));
    testrun(script_header_equal(i2, i1, OV_SIP_CALL_ID));
    testrun(script_header_equal(i2, i1, OV_SIP_FROM));
    testrun(!script_header_equal(i2, i1, OV_SIP_VIA));
    testrun(script_header_is(i2, "Content-Type", "application/sdp"));
    testrun(i2->body.length == strlen(sdp));
    testrun(0 == memcmp(i2->body.start, sdp, strlen(sdp)));
    testrun(NULL == ov_sip_message_header(i2, OV_SIP_AUTHORIZATION));

    const ov_sip_header *pa =
        ov_sip_message_header(i2, OV_SIP_PROXY_AUTHORIZATION);
    testrun(NULL != pa);
    ov_sip_auth_credentials creds = {0};
    testrun(ov_sip_auth_credentials_parse(pa->value, &creds));
    testrun(OV_SIP_AUTH_SHA512_256 == creds.algorithm);
    testrun(ov_sip_pointer_equals(creds.username, "alice-auth"));
    testrun(ov_sip_pointer_equals(creds.realm, "r.test"));
    testrun(ov_sip_auth_credentials_verify(&creds, "pw", OV_SIP_METHOD_INVITE,
                                           i2->body));
    testrun(!ov_sip_auth_credentials_verify(&creds, "other",
                                            OV_SIP_METHOD_INVITE, i2->body));
    testrun(1 == ov_sip_ua_calls(alice));
    testrun(2 == alice->calls->cseq);

    testrun(script_reply(&s, i2, 407, "p1", OV_SIP_PROXY_AUTHENTICATE, ch256,
                         NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 3));
    const ov_sip_message *i3 = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(script_header_is(i3, OV_SIP_CSEQ, "3 INVITE"));
    pa = ov_sip_message_header(i3, OV_SIP_PROXY_AUTHORIZATION);
    testrun(NULL != pa);
    creds = (ov_sip_auth_credentials){0};
    testrun(ov_sip_auth_credentials_parse(pa->value, &creds));
    testrun(OV_SIP_AUTH_SHA256 == creds.algorithm);
    testrun(0 == ra.terminated_calls);

    testrun(script_reply(&s, i3, 407, "p1", OV_SIP_PROXY_AUTHENTICATE, ch256,
                         NULL));
    run_until(loop, cond_terminated, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.terminated_calls);
    testrun(id == ra.terminated_id);
    testrun(407 == ra.terminated_code);
    testrun(0 == ov_sip_ua_calls(alice));
    run_ms(loop, 30);
    testrun(3 == script_count(&s, OV_SIP_METHOD_INVITE));

    /* 2. OPTIONS */

    uint64_t oid = ov_sip_ua_options(alice, s.uri);
    testrun(0 != oid);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_OPTIONS, 1));
    const ov_sip_message *o1 = script_last(&s, OV_SIP_METHOD_OPTIONS);
    testrun(script_header_is(o1, OV_SIP_CSEQ, "1 OPTIONS"));
    testrun(script_reply(&s, o1, 401, "o", OV_SIP_WWW_AUTHENTICATE, ch256,
                         NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_OPTIONS, 2));
    const ov_sip_message *o2 = script_last(&s, OV_SIP_METHOD_OPTIONS);
    testrun(script_header_is(o2, OV_SIP_CSEQ, "2 OPTIONS"));
    testrun(NULL != ov_sip_message_header(o2, OV_SIP_AUTHORIZATION));
    testrun(NULL == ov_sip_message_header(o2, OV_SIP_PROXY_AUTHORIZATION));
    testrun(0 == ra.options_calls);
    testrun(script_reply(&s, o2, 200, "o", NULL));
    run_until(loop, cond_options_done, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.options_calls);
    testrun(oid == ra.options_id);
    testrun(200 == ra.options_code);

    /* 3. A call which is to be cancelled is not tried again */

    ra = (UaRecorder){0};
    id = ov_sip_ua_call(alice, s.uri, NULL, none);
    testrun(0 != id);
    testrun(ov_sip_ua_call_hangup(alice, id));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 4));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 407, "p3",
                         OV_SIP_PROXY_AUTHENTICATE, ch256, NULL));
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(alice));
    run_ms(loop, 30);
    testrun(4 == script_count(&s, OV_SIP_METHOD_INVITE));
    testrun(0 == ra.terminated_calls);

    /* 4. re-INVITE: sent again within the dialog, it is still the one
     * which is pending. The ACK of its 2xx carries its credentials. */

    ra = (UaRecorder){0};
    id = script_establish(loop, alice, &s, "e1");
    testrun(0 != id);
    testrun(5 == script_count(&s, OV_SIP_METHOD_INVITE));

    size_t acks = script_count(&s, OV_SIP_METHOD_ACK);

    testrun(ov_sip_ua_call_reinvite(alice, id, NULL, none));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 6));
    const ov_sip_message *r1 = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(script_reply(&s, r1, 401, NULL, OV_SIP_WWW_AUTHENTICATE, ch256,
                         NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 7));
    const ov_sip_message *r2 = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(NULL != ov_sip_message_header(r2, OV_SIP_AUTHORIZATION));
    testrun(script_cseq(r2) == script_cseq(r1) + 1);
    testrun(script_header_equal(r2, r1, OV_SIP_TO));
    testrun(0 != alice->calls->reinvite_out);
    testrun(!ov_sip_ua_call_reinvite(alice, id, NULL, none));
    testrun(0 == ra.reinvite_res_calls);

    testrun(script_reply(&s, r2, 200, NULL, OV_SIP_CONTACT, s.contact, NULL));
    run_until(loop, cond_reinvite_res, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.reinvite_res_calls);
    testrun(id == ra.reinvite_res_id);
    testrun(200 == ra.reinvite_res_code);

    /* The ACK of the 401 (of the transaction) and the one of the 200 */

    testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, acks + 2));
    const ov_sip_message *ack = script_last(&s, OV_SIP_METHOD_ACK);
    testrun(script_cseq(ack) == script_cseq(r2));
    testrun(script_header_equal(ack, r2, OV_SIP_AUTHORIZATION));

    /* 5. BYE */

    testrun(ov_sip_ua_call_hangup(alice, id));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, 1));
    const ov_sip_message *b1 = script_last(&s, OV_SIP_METHOD_BYE);
    testrun(NULL == ov_sip_message_header(b1, OV_SIP_AUTHORIZATION));
    testrun(script_reply(&s, b1, 401, NULL, OV_SIP_WWW_AUTHENTICATE, ch256,
                         NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, 2));
    const ov_sip_message *b2 = script_last(&s, OV_SIP_METHOD_BYE);
    testrun(NULL != ov_sip_message_header(b2, OV_SIP_AUTHORIZATION));
    testrun(script_cseq(b2) == script_cseq(b1) + 1);
    testrun(1 == ov_sip_ua_calls(alice));
    testrun(script_reply(&s, b2, 200, NULL, NULL));
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(alice));
    testrun(0 == ra.terminated_calls);

    free(ch256);
    free(ch512);

    ov_sip_ua_free(alice);
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The responses for a re-INVITE of this side */
static int test_ov_sip_ua_reinvite_responses(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    const ov_memory_pointer none = {0};

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder ra = {0};
    ov_sip_ua *alice = ov_sip_ua_create(script_ua_config(loop, "alice", &ra));
    testrun(NULL != alice);

    /* 1. 2xx: a target refresh, the ACK goes to the new Contact */

    uint64_t id = script_establish(loop, alice, &s, "a1");
    testrun(0 != id);

    size_t invites = script_count(&s, OV_SIP_METHOD_INVITE);
    size_t acks = script_count(&s, OV_SIP_METHOD_ACK);
    size_t byes = 0;

    char moved[OV_HOST_NAME_MAX + 32] = {0};
    char moved_contact[OV_HOST_NAME_MAX + 40] = {0};
    snprintf(moved, sizeof(moved), "sip:moved@%s:%u", s.host, s.port);
    snprintf(moved_contact, sizeof(moved_contact), "<%s>", moved);

    testrun(ov_sip_ua_call_reinvite(alice, id, NULL, none));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, ++invites));
    const ov_sip_message *rinv = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(ov_sip_pointer_equals(rinv->request.uri, s.uri));
    testrun(script_reply(&s, rinv, 200, NULL, OV_SIP_CONTACT, moved_contact,
                         NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, ++acks));
    const ov_sip_message *ack = script_last(&s, OV_SIP_METHOD_ACK);
    testrun(ov_sip_pointer_equals(ack->request.uri, moved));
    testrun(script_cseq(ack) == script_cseq(rinv));
    run_until(loop, cond_reinvite_res, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.reinvite_res_calls);
    testrun(200 == ra.reinvite_res_code);
    testrun(0 == alice->calls->reinvite_out);

    /* 2. 481: the dialog is gone at the other side, the call is ended
     * with BYE and the application told so */

    ra = (UaRecorder){0};
    testrun(ov_sip_ua_call_reinvite(alice, id, NULL, none));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, ++invites));
    rinv = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(ov_sip_pointer_equals(rinv->request.uri, moved));
    testrun(script_reply(&s, rinv, 481, NULL, NULL));
    run_until(loop, cond_terminated, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.terminated_calls);
    testrun(id == ra.terminated_id);
    testrun(481 == ra.terminated_code);
    testrun(0 == ra.reinvite_res_calls);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, ++byes));
    testrun(!ov_sip_ua_call_hangup(alice, id));
    testrun(1 == ov_sip_ua_calls(alice));
    testrun(CALL_TERMINATING == alice->calls->state);
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_BYE), 200, NULL,
                         NULL));
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(alice));
    testrun(1 == ra.terminated_calls);

    /* 3. 408: the same */

    ra = (UaRecorder){0};
    id = script_establish(loop, alice, &s, "a2");
    testrun(0 != id);
    invites = script_count(&s, OV_SIP_METHOD_INVITE);
    testrun(ov_sip_ua_call_reinvite(alice, id, NULL, none));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, ++invites));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 408, NULL,
                         NULL));
    run_until(loop, cond_terminated, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.terminated_calls);
    testrun(408 == ra.terminated_code);
    testrun(0 == ra.reinvite_res_calls);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, ++byes));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_BYE), 200, NULL,
                         NULL));
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(alice));

    /* 4. The call is ended by the application while the re-INVITE is
     * open: its 2xx is acknowledged, the application hears nothing */

    ra = (UaRecorder){0};
    id = script_establish(loop, alice, &s, "a3");
    testrun(0 != id);
    ra.established_calls = 0;
    invites = script_count(&s, OV_SIP_METHOD_INVITE);
    acks = script_count(&s, OV_SIP_METHOD_ACK);
    testrun(ov_sip_ua_call_reinvite(alice, id, NULL, none));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, ++invites));
    rinv = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(ov_sip_ua_call_hangup(alice, id));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, ++byes));
    testrun(script_reply(&s, rinv, 200, NULL, OV_SIP_CONTACT, s.contact,
                         NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, ++acks));
    testrun(script_cseq(script_last(&s, OV_SIP_METHOD_ACK)) ==
            script_cseq(rinv));
    run_ms(loop, 20);
    testrun(0 == ra.reinvite_res_calls);
    testrun(0 == ra.terminated_calls);
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_BYE), 200, NULL,
                         NULL));
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(alice));

    /* 5. The BYE is answered first: the call is gone, the 2xx of the
     * re-INVITE is for nobody and not acknowledged */

    id = script_establish(loop, alice, &s, "a4");
    testrun(0 != id);
    ra = (UaRecorder){0};
    invites = script_count(&s, OV_SIP_METHOD_INVITE);
    testrun(ov_sip_ua_call_reinvite(alice, id, NULL, none));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, ++invites));
    rinv = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(ov_sip_ua_call_hangup(alice, id));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, ++byes));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_BYE), 200, NULL,
                         NULL));
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(alice));
    acks = script_count(&s, OV_SIP_METHOD_ACK);
    testrun(script_reply(&s, rinv, 200, NULL, OV_SIP_CONTACT, s.contact,
                         NULL));
    run_ms(loop, 40);
    testrun(acks == script_count(&s, OV_SIP_METHOD_ACK));
    testrun(0 == ra.reinvite_res_calls);
    testrun(0 == ra.terminated_calls);

    /* 6. 481 for the re-INVITE of a call which is ended already: no
     * second BYE, no callback */

    id = script_establish(loop, alice, &s, "a5");
    testrun(0 != id);
    ra = (UaRecorder){0};
    invites = script_count(&s, OV_SIP_METHOD_INVITE);
    testrun(ov_sip_ua_call_reinvite(alice, id, NULL, none));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, ++invites));
    rinv = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(ov_sip_ua_call_hangup(alice, id));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, ++byes));
    testrun(script_reply(&s, rinv, 481, NULL, NULL));
    run_ms(loop, 40);
    testrun(byes == script_count(&s, OV_SIP_METHOD_BYE));
    testrun(0 == ra.terminated_calls);
    testrun(0 == ra.reinvite_res_calls);
    testrun(1 == ov_sip_ua_calls(alice));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_BYE), 200, NULL,
                         NULL));
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(alice));

    ov_sip_ua_free(alice);
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A re-INVITE whose 2xx cannot be acknowledged: the result of the send of the
 * ACK was ignored, the application was told 200 and the other side sent its 2xx
 * until it gave up. The call is ended with a BYE, terminated told 503. */
static int check_reinvite_ack_fails(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    const ov_memory_pointer none = {0};

    // the ACK is refused for a passing reason, a name which cannot be looked
    // up (too many), transports which are not configured
    for (int i = 0; i < 4; i++) {

        Script s = {0};
        testrun(script_create(loop, &s));

        UaRecorder ra = {0};
        ov_sip_ua *alice =
            ov_sip_ua_create(script_ua_config(loop, "alice", &ra));
        testrun(NULL != alice);

        uint64_t id = script_establish(loop, alice, &s, "n1");
        testrun(0 != id);
        size_t acks = script_count(&s, OV_SIP_METHOD_ACK);

        testrun(ov_sip_ua_call_reinvite(alice, id, NULL, none));
        testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 2));

        fake_reset();

        char contact[OV_HOST_NAME_MAX + 64] = {0};
        switch (i) {
        case 0:
            fake.refuse_ack = 1;
            snprintf(contact, sizeof(contact), "<sip:moved@%s:%u>", s.host,
                     s.port);
            break;
        case 1:
            fake.hold = true;
            fake.count = FAKE_MAX;
            for (size_t k = 0; k < FAKE_MAX; k++)
                fake.lookup[k].done = true;
            snprintf(contact, sizeof(contact), "<sip:moved@peer.test:%u>",
                     s.port);
            break;
        case 2:
            snprintf(contact, sizeof(contact),
                     "<sip:moved@%s:%u;transport=tls>", s.host, s.port);
            break;
        default:
            snprintf(contact, sizeof(contact), "<sips:moved@%s:%u>", s.host,
                     s.port);
            break;
        }

        testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 200,
                             NULL, OV_SIP_CONTACT, contact, NULL));

        run_until(loop, cond_terminated, &ra, FLOW_DEADLINE_MS);
        testrun(1 == ra.terminated_calls);
        testrun(id == ra.terminated_id);
        testrun(503 == ra.terminated_code);
        testrun(0 == ra.reinvite_res_calls);
        testrun(acks == script_count(&s, OV_SIP_METHOD_ACK));

        // the other side is told, at the target which can be talked to
        testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, 1));
        const ov_sip_message *bye = script_last(&s, OV_SIP_METHOD_BYE);
        testrun(script_reply(&s, bye, 200, NULL, NULL));
        run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
        testrun(0 == ov_sip_ua_calls(alice));
        testrun(1 == ra.terminated_calls);

        fake_reset();
        ov_sip_ua_free(alice);
        script_free(&s);
    }

    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The ACK of the 2xx of a re-INVITE has the credentials of the re-INVITE
 * (RFC 3261 22.1), also if it is sent after a lookup: it had the ones of the
 * first INVITE. The re-INVITE is gone by then. */
static int check_reinvite_ack_credentials(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    const ov_memory_pointer none = {0};

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder ra = {0};
    ov_sip_ua_config cfg = script_ua_config(loop, "alice", &ra);
    strncpy(cfg.auth.user, "alice-auth", sizeof(cfg.auth.user) - 1);
    strncpy(cfg.auth.password, "pw", sizeof(cfg.auth.password) - 1);
    strncpy(cfg.auth.challengers[0], "127.0.0.1",
            sizeof(cfg.auth.challengers[0]) - 1);
    ov_sip_ua *alice = ov_sip_ua_create(cfg);
    testrun(NULL != alice);

    char *challenge = ov_sip_auth_challenge_create(
        "r.test", "0123456789abcdef", NULL, OV_SIP_AUTH_SHA256, true, false,
        false);
    testrun(challenge);

    size_t invites = 1;
    size_t acks = 1;

    // the first INVITE without credentials
    uint64_t id = script_establish(loop, alice, &s, "c1");
    testrun(0 != id);

    for (int named = 0; named < 2; named++) {

        ra.reinvite_res_calls = 0;
        testrun(ov_sip_ua_call_reinvite(alice, id, NULL, none));
        testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, ++invites));
        testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 407,
                             NULL, OV_SIP_PROXY_AUTHENTICATE, challenge,
                             NULL));
        testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, ++invites));
        // (the ACK of the 407)
        testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, ++acks));

        const ov_sip_message *invite = script_last(&s, OV_SIP_METHOD_INVITE);
        testrun(ov_sip_message_header(invite, OV_SIP_PROXY_AUTHORIZATION));

        char contact[OV_HOST_NAME_MAX + 32] = {0};
        snprintf(contact, sizeof(contact), "<sip:moved@%s:%u>",
                 named ? "peer.test" : s.host, s.port);

        fake_reset();
        fake.hold = (0 != named);
        testrun(script_reply(&s, invite, 200, NULL, OV_SIP_CONTACT, contact,
                             NULL));

        if (named) {
            // told once the ACK is sent
            WAIT_WHILE(loop, 0 == fake.count);
            testrun(1 == fake.count);
            testrun(0 == ra.reinvite_res_calls);
            testrun(fake_answer(0, s.host, s.port));
        }

        run_until(loop, cond_reinvite_res, &ra, FLOW_DEADLINE_MS);
        testrun(1 == ra.reinvite_res_calls);

        testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, ++acks));
        const ov_sip_message *ack = script_last(&s, OV_SIP_METHOD_ACK);
        testrun(script_cseq(ack) == script_cseq(invite));
        testrun(script_header_equal(ack, invite, OV_SIP_PROXY_AUTHORIZATION));
    }

    // a lookup without answer when the user agent is freed: no leak
    ra.reinvite_res_calls = 0;
    fake_reset();
    fake.hold = true;
    testrun(ov_sip_ua_call_reinvite(alice, id, NULL, none));
    testrun(1 == fake.count);
    testrun(fake_answer(0, s.host, s.port));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, ++invites));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 200, NULL,
                         NULL));
    run_until(loop, cond_reinvite_res, &ra, FLOW_DEADLINE_MS);
    testrun(2 == fake.count);

    free(challenge);
    ov_sip_ua_free(alice);
    fake_reset();
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A request is sent again with the next number, less than 2**31 (8.1.1.5): the
 * 407 is the final response of one which has none left */
static int check_request_again_last_cseq(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder ra = {0};
    ov_sip_ua_config cfg = script_ua_config(loop, "alice", &ra);
    strncpy(cfg.auth.user, "alice-auth", sizeof(cfg.auth.user) - 1);
    strncpy(cfg.auth.password, "pw", sizeof(cfg.auth.password) - 1);
    strncpy(cfg.auth.challengers[0], "127.0.0.1",
            sizeof(cfg.auth.challengers[0]) - 1);
    ov_sip_ua *alice = ov_sip_ua_create(cfg);
    testrun(NULL != alice);

    uint64_t id = script_establish(loop, alice, &s, "q1");
    testrun(0 != id);

    alice->calls->dialog->local_cseq = 0x7ffffffe;
    testrun(ov_sip_ua_call_reinvite(alice, id, NULL, (ov_memory_pointer){0}));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 2));
    const ov_sip_message *invite = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(0x7fffffff == script_cseq(invite));

    char *challenge = ov_sip_auth_challenge_create(
        "r.test", "0123456789abcdef", NULL, OV_SIP_AUTH_SHA256, true, false,
        false);
    testrun(challenge);
    testrun(script_reply(&s, invite, 407, NULL, OV_SIP_PROXY_AUTHENTICATE,
                         challenge, NULL));
    run_until(loop, cond_reinvite_res, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.reinvite_res_calls);
    testrun(407 == ra.reinvite_res_code);
    testrun(0x7fffffff == alice->calls->dialog->local_cseq);
    testrun(2 == script_count(&s, OV_SIP_METHOD_INVITE));

    free(challenge);
    ov_sip_ua_free(alice);
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A rejection which cannot be made with the headers of the application (more
 * than a message may have): sent without them. It was told as sent, and the
 * other side had no answer. */
static int check_reject_without_response(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder rb = {0};
    ov_sip_ua_config cfg = script_ua_config(loop, "bob", &rb);
    cfg.transport.message.header.capacity = 10;
    ov_sip_ua *bob = ov_sip_ua_create(cfg);
    testrun(NULL != bob);

    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;
    testrun(ov_sip_ua_local(bob, OV_SIP_TRANSPORT_UDP, host, sizeof(host),
                            &port));

    ov_sip_ua_header header[OV_SIP_UA_HEADERS_MAX] = {0};
    for (size_t i = 0; i < OV_SIP_UA_HEADERS_MAX; i++)
        header[i] = (ov_sip_ua_header){.name = "X-Reason", .value = "busy"};
    const ov_sip_ua_headers headers = {.count = OV_SIP_UA_HEADERS_MAX,
                                       .header = header};

    testrun(script_send(&s, host, port, OV_SIP_METHOD_INVITE, "z9hG4bKrj1",
                        "rj1@script", "f1", NULL, 1, s.contact_line));
    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.incoming_calls);
    testrun(ov_sip_ua_call_reject_headers(bob, rb.incoming_id, 486, &headers));
    testrun(0 == ov_sip_ua_calls(bob));
    const ov_sip_message *response = script_wait_response(
        loop, &s, "z9hG4bKrj1", OV_SIP_METHOD_INVITE, 486);
    testrun(response);
    testrun(!ov_sip_message_header(response, "X-Reason"));

    // no transaction to answer: false, the call is gone nevertheless
    rb = (UaRecorder){0};
    testrun(script_send(&s, host, port, OV_SIP_METHOD_INVITE, "z9hG4bKrj2",
                        "rj2@script", "f2", NULL, 1, s.contact_line));
    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.incoming_calls);
    bob->calls->invite_txn = 0;
    testrun(!ov_sip_ua_call_reject_headers(bob, rb.incoming_id, 486, NULL));
    testrun(0 == ov_sip_ua_calls(bob));

    ov_sip_ua_free(bob);
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The errors of the transactions: no response (408), nothing sent (503) */
static int test_ov_sip_ua_transaction_errors(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    const ov_memory_pointer none = {0};

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder ra = {0};
    ov_sip_ua *alice = ov_sip_ua_create(script_ua_config(loop, "alice", &ra));
    testrun(NULL != alice);

    /* OPTIONS: the error of a server transaction is none of a request
     * of this side */

    uint64_t oid = ov_sip_ua_options(alice, s.uri);
    testrun(0 != oid);
    testrun(NULL != alice->pending);
    uint64_t pid = alice->pending->id;
    testrun(PENDING_OPTIONS == alice->pending->kind);

    tu_error(alice, 0, (void *)(uintptr_t)pid, false,
             OV_SIP_TRANSACTION_TIMEOUT);
    tu_error(NULL, 0, (void *)(uintptr_t)pid, true, OV_SIP_TRANSACTION_TIMEOUT);
    testrun(0 == ra.options_calls);
    testrun(NULL != pending_find(alice, pid));

    tu_error(alice, 0, (void *)(uintptr_t)pid, true,
             OV_SIP_TRANSACTION_TIMEOUT);
    testrun(1 == ra.options_calls);
    testrun(oid == ra.options_id);
    testrun(408 == ra.options_code);
    testrun(!ra.options_has_allow);
    testrun(NULL == pending_find(alice, pid));

    /* ... and is reported once */

    tu_error(alice, 0, (void *)(uintptr_t)pid, true,
             OV_SIP_TRANSACTION_TIMEOUT);
    testrun(1 == ra.options_calls);

    oid = ov_sip_ua_options(alice, s.uri);
    testrun(0 != oid);
    pid = alice->pending->id;
    tu_error(alice, 0, (void *)(uintptr_t)pid, true,
             OV_SIP_TRANSACTION_TRANSPORT_ERROR);
    testrun(2 == ra.options_calls);
    testrun(oid == ra.options_id);
    testrun(503 == ra.options_code);

    /* INVITE: the call is over */

    uint64_t id = ov_sip_ua_call(alice, s.uri, NULL, none);
    testrun(0 != id);
    testrun(1 == ov_sip_ua_calls(alice));
    pid = alice->pending->id;
    testrun(PENDING_INVITE == alice->pending->kind);
    tu_error(alice, 0, (void *)(uintptr_t)pid, true,
             OV_SIP_TRANSACTION_TIMEOUT);
    testrun(1 == ra.terminated_calls);
    testrun(id == ra.terminated_id);
    testrun(408 == ra.terminated_code);
    testrun(0 == ov_sip_ua_calls(alice));

    /* REGISTER: reported, and tried again later */

    char registrar[OV_HOST_NAME_MAX + 16] = {0};
    snprintf(registrar, sizeof(registrar), "sip:%s:%u", s.host, s.port);

    uint64_t rid = ov_sip_ua_register(alice, registrar, 60);
    testrun(0 != rid);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_REGISTER, 1));
    const ov_sip_message *reg1 = script_last(&s, OV_SIP_METHOD_REGISTER);
    testrun(script_header_is(reg1, OV_SIP_EXPIRES, "60"));

    Registration *reg = registration_find(alice, rid);
    testrun(NULL != reg);
    testrun(OV_TIMER_INVALID == reg->timer);

    pid = alice->pending->id;
    testrun(PENDING_REGISTER == alice->pending->kind);
    tu_error(alice, 0, (void *)(uintptr_t)pid, true,
             OV_SIP_TRANSACTION_TIMEOUT);
    testrun(1 == ra.reg_calls);
    testrun(rid == ra.reg_id);
    testrun(408 == ra.reg_code);
    testrun(0 == ra.reg_expires);
    testrun(reg == registration_find(alice, rid));
    testrun(OV_TIMER_INVALID != reg->timer);

    /* The timer of the registration: the REGISTER again, with the next
     * CSeq */

    testrun(ov_event_loop_timer_unset(loop, reg->timer, NULL));
    testrun(registration_timer(0, reg));
    testrun(OV_TIMER_INVALID == reg->timer);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_REGISTER, 2));
    const ov_sip_message *reg2 = script_last(&s, OV_SIP_METHOD_REGISTER);
    testrun(script_cseq(reg2) == script_cseq(reg1) + 1);
    testrun(script_header_equal(reg2, reg1, OV_SIP_CALL_ID));
    testrun(script_header_is(reg2, OV_SIP_EXPIRES, "60"));
    uint64_t refresh = alice->pending->id;

    /* Which is to be removed is gone if the REGISTER which removes it
     * fails. That one is sent when the one before has failed, which is
     * not reported any more. */

    testrun(ov_sip_ua_unregister(alice, rid));
    testrun(refresh == alice->pending->id);
    tu_error(alice, 0, (void *)(uintptr_t)refresh, true,
             OV_SIP_TRANSACTION_TIMEOUT);
    testrun(1 == ra.reg_calls);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_REGISTER, 3));
    testrun(script_header_is(script_last(&s, OV_SIP_METHOD_REGISTER),
                             OV_SIP_EXPIRES, "0"));
    pid = alice->pending->id;
    testrun(pid != refresh);
    tu_error(alice, 0, (void *)(uintptr_t)pid, true,
             OV_SIP_TRANSACTION_TRANSPORT_ERROR);
    testrun(2 == ra.reg_calls);
    testrun(rid == ra.reg_id);
    testrun(503 == ra.reg_code);
    testrun(NULL == registration_find(alice, rid));
    testrun(NULL == alice->registrations);

    /* A request which is over already */

    tu_error(alice, 0, (void *)(uintptr_t)refresh, true,
             OV_SIP_TRANSACTION_TIMEOUT);
    testrun(2 == ra.reg_calls);
    testrun(NULL == pending_find(alice, refresh));

    /* re-INVITE: the dialog is ended with BYE (12.2.1.2). The BYE
     * which fails ends the call as well. */

    ra = (UaRecorder){0};
    id = script_establish(loop, alice, &s, "d1");
    testrun(0 != id);
    testrun(ov_sip_ua_call_reinvite(alice, id, NULL, none));
    pid = alice->calls->reinvite_out;
    testrun(0 != pid);
    testrun(PENDING_REINVITE == pending_find(alice, pid)->kind);

    tu_error(alice, 0, (void *)(uintptr_t)pid, true,
             OV_SIP_TRANSACTION_TIMEOUT);
    testrun(1 == ra.terminated_calls);
    testrun(id == ra.terminated_id);
    testrun(408 == ra.terminated_code);
    testrun(1 == ov_sip_ua_calls(alice));
    testrun(CALL_TERMINATING == alice->calls->state);
    testrun(0 == alice->calls->reinvite_out);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, 1));

    pid = alice->pending->id;
    testrun(PENDING_BYE == alice->pending->kind);
    tu_error(alice, 0, (void *)(uintptr_t)pid, true,
             OV_SIP_TRANSACTION_TIMEOUT);
    testrun(0 == ov_sip_ua_calls(alice));
    testrun(1 == ra.terminated_calls);

    /* The re-INVITE of a call the application ended already */

    id = script_establish(loop, alice, &s, "d2");
    testrun(0 != id);
    ra = (UaRecorder){0};
    testrun(ov_sip_ua_call_reinvite(alice, id, NULL, none));
    uint64_t rp = alice->calls->reinvite_out;
    testrun(ov_sip_ua_call_hangup(alice, id));
    uint64_t bp = alice->pending->id;
    testrun(bp != rp);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, 2));

    tu_error(alice, 0, (void *)(uintptr_t)rp, true, OV_SIP_TRANSACTION_TIMEOUT);
    testrun(0 == ra.terminated_calls);
    testrun(1 == ov_sip_ua_calls(alice));
    testrun(2 == script_count(&s, OV_SIP_METHOD_BYE));

    tu_error(alice, 0, (void *)(uintptr_t)bp, true,
             OV_SIP_TRANSACTION_TRANSPORT_ERROR);
    testrun(0 == ov_sip_ua_calls(alice));
    testrun(0 == ra.terminated_calls);

    ov_sip_ua_free(alice);
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Answer the last REGISTER the script received and wait for the callback */
#define REGISTER_REPLY(code, ...)                                              \
    do {                                                                       \
        ra = (UaRecorder){0};                                                  \
        testrun(script_wait(loop, &s, OV_SIP_METHOD_REGISTER, ++registers));   \
        testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_REGISTER),      \
                             code, "rt", __VA_ARGS__));                        \
    } while (0)

static int test_ov_sip_ua_register_responses(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder ra = {0};
    ov_sip_ua *alice = ov_sip_ua_create(script_ua_config(loop, "alice", &ra));
    testrun(NULL != alice);
    testrun(IMPL_REGISTER_RETRY_DEFAULT == alice->config.register_retry_sec);
    testrun(IMPL_MAX_CALLS_DEFAULT == alice->config.max_calls);

    char registrar[OV_HOST_NAME_MAX + 16] = {0};
    snprintf(registrar, sizeof(registrar), "sip:%s:%u", s.host, s.port);

    size_t registers = 0;

    /* What cannot be registered at */

    testrun(0 == ov_sip_ua_register(NULL, registrar, 60));
    testrun(0 == ov_sip_ua_register(alice, NULL, 60));
    testrun(0 == ov_sip_ua_register(alice, "tel:+4912345", 60));
    testrun(0 == ov_sip_ua_register(alice, "no uri at all", 60));
    testrun(NULL == alice->registrations);
    testrun(!ov_sip_ua_unregister(NULL, 1));
    testrun(!ov_sip_ua_unregister(alice, 424242));

    /* 1. Without a time one hour is asked for. The Expires of the
     * response is what was granted. */

    uint64_t rid = ov_sip_ua_register(alice, registrar, 0);
    testrun(0 != rid);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_REGISTER, 1));
    const ov_sip_message *req = script_last(&s, OV_SIP_METHOD_REGISTER);
    testrun(script_header_is(req, OV_SIP_EXPIRES, "3600"));
    testrun(script_header_is(req, OV_SIP_TO, "<sip:alice@example.test>"));
    testrun(script_header_starts(req, OV_SIP_FROM,
                                 "<sip:alice@example.test>;tag="));
    testrun(script_header_is(req, OV_SIP_CSEQ, "1 REGISTER"));
    testrun(ov_sip_pointer_equals(req->request.uri, registrar));

    const ov_sip_header *contact = ov_sip_message_header(req, OV_SIP_CONTACT);
    testrun(NULL != contact);
    char own[256] = {0};
    testrun(contact->value.length < sizeof(own));
    memcpy(own, contact->value.start, contact->value.length);

    registers = 0;
    REGISTER_REPLY(200, OV_SIP_EXPIRES, "100", NULL);
    run_until(loop, cond_reg_called, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.reg_calls);
    testrun(rid == ra.reg_id);
    testrun(200 == ra.reg_code);
    testrun(100 == ra.reg_expires);
    testrun(OV_TIMER_INVALID != registration_find(alice, rid)->timer);

    /* 2. The expires of the Contact of this side is more than Expires,
     * the Contact of somebody else is none of this side */

    char contacts[512] = {0};
    snprintf(contacts, sizeof(contacts),
             "<sip:other@192.0.2.1:5060>;expires=50, %s;expires=77", own);

    rid = ov_sip_ua_register(alice, registrar, 600);
    testrun(0 != rid);
    REGISTER_REPLY(200, OV_SIP_EXPIRES, "100", OV_SIP_CONTACT, contacts, NULL);
    run_until(loop, cond_reg_called, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.reg_calls);
    testrun(rid == ra.reg_id);
    testrun(77 == ra.reg_expires);

    /* The Contact of this side without expires: Expires it is */

    rid = ov_sip_ua_register(alice, registrar, 600);
    testrun(0 != rid);
    REGISTER_REPLY(200, OV_SIP_EXPIRES, "90", OV_SIP_CONTACT, own, NULL);
    run_until(loop, cond_reg_called, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.reg_calls);
    testrun(90 == ra.reg_expires);

    /* 3. Neither: what was asked for */

    rid = ov_sip_ua_register(alice, registrar, 600);
    testrun(0 != rid);
    REGISTER_REPLY(200, NULL);
    run_until(loop, cond_reg_called, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.reg_calls);
    testrun(200 == ra.reg_code);
    testrun(600 == ra.reg_expires);

    /* 4. A short time */

    rid = ov_sip_ua_register(alice, registrar, 600);
    testrun(0 != rid);
    REGISTER_REPLY(200, OV_SIP_EXPIRES, "8", NULL);
    run_until(loop, cond_reg_called, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.reg_calls);
    testrun(8 == ra.reg_expires);
    testrun(OV_TIMER_INVALID != registration_find(alice, rid)->timer);

    /* 5. No time at all is no registration: tried again later */

    rid = ov_sip_ua_register(alice, registrar, 600);
    testrun(0 != rid);
    REGISTER_REPLY(200, OV_SIP_EXPIRES, "0", NULL);
    run_until(loop, cond_reg_called, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.reg_calls);
    testrun(rid == ra.reg_id);
    testrun(200 == ra.reg_code);
    testrun(0 == ra.reg_expires);
    testrun(NULL != registration_find(alice, rid));
    testrun(OV_TIMER_INVALID != registration_find(alice, rid)->timer);

    /* 6. 423 with a Min-Expires which is not more than what was asked
     * for, and without one, is final */

    rid = ov_sip_ua_register(alice, registrar, 30);
    testrun(0 != rid);
    REGISTER_REPLY(423, OV_SIP_MIN_EXPIRES, "20", NULL);
    run_until(loop, cond_reg_called, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.reg_calls);
    testrun(423 == ra.reg_code);
    testrun(0 == ra.reg_expires);
    run_ms(loop, 30);
    testrun(registers == script_count(&s, OV_SIP_METHOD_REGISTER));

    rid = ov_sip_ua_register(alice, registrar, 30);
    testrun(0 != rid);
    REGISTER_REPLY(423, NULL);
    run_until(loop, cond_reg_called, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.reg_calls);
    testrun(423 == ra.reg_code);

    /* ... with more it is tried once with the time of the registrar */

    rid = ov_sip_ua_register(alice, registrar, 30);
    testrun(0 != rid);
    REGISTER_REPLY(423, OV_SIP_MIN_EXPIRES, "60", NULL);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_REGISTER, registers + 1));
    testrun(0 == ra.reg_calls);
    req = script_last(&s, OV_SIP_METHOD_REGISTER);
    testrun(script_header_is(req, OV_SIP_EXPIRES, "60"));
    testrun(script_header_is(req, OV_SIP_CSEQ, "2 REGISTER"));
    REGISTER_REPLY(423, OV_SIP_MIN_EXPIRES, "120", NULL);
    run_until(loop, cond_reg_called, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.reg_calls);
    testrun(rid == ra.reg_id);
    testrun(423 == ra.reg_code);
    run_ms(loop, 30);
    testrun(registers == script_count(&s, OV_SIP_METHOD_REGISTER));
    testrun(60 == registration_find(alice, rid)->expires);

    /* 7. A registration which is removed is gone, whatever the answer */

    rid = ov_sip_ua_register(alice, registrar, 600);
    testrun(0 != rid);
    REGISTER_REPLY(200, NULL);
    run_until(loop, cond_reg_called, &ra, FLOW_DEADLINE_MS);
    testrun(600 == ra.reg_expires);

    testrun(ov_sip_ua_unregister(alice, rid));
    testrun(!ov_sip_ua_unregister(alice, rid));
    testrun(OV_TIMER_INVALID == registration_find(alice, rid)->timer);
    REGISTER_REPLY(403, NULL);
    testrun(script_header_is(script_last(&s, OV_SIP_METHOD_REGISTER),
                             OV_SIP_EXPIRES, "0"));
    run_until(loop, cond_reg_called, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.reg_calls);
    testrun(rid == ra.reg_id);
    testrun(403 == ra.reg_code);
    testrun(0 == ra.reg_expires);
    testrun(NULL == registration_find(alice, rid));
    testrun(!ov_sip_ua_unregister(alice, rid));

    /* 8. A challenge without credentials to answer it with */

    const uint8_t secret[] = "0123456789abcdef";
    char nonce[OV_SIP_AUTH_NONCE_SIZE] = {0};
    testrun(ov_sip_auth_nonce_create(secret, 16, 1000, nonce, sizeof(nonce)));
    char *challenge = ov_sip_auth_challenge_create(
        "r.test", nonce, NULL, OV_SIP_AUTH_SHA256, true, false, false);
    testrun(NULL != challenge);

    rid = ov_sip_ua_register(alice, registrar, 600);
    testrun(0 != rid);
    REGISTER_REPLY(401, OV_SIP_WWW_AUTHENTICATE, challenge, NULL);
    run_until(loop, cond_reg_called, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.reg_calls);
    testrun(401 == ra.reg_code);
    run_ms(loop, 30);
    testrun(registers == script_count(&s, OV_SIP_METHOD_REGISTER));
    free(challenge);

    /* 9. The timer of a registration is set anew, never for no time */

    Registration *reg = registration_find(alice, rid);
    testrun(NULL != reg);
    testrun(OV_TIMER_INVALID != reg->timer);
    registration_schedule(alice, reg, 0);
    testrun(OV_TIMER_INVALID != reg->timer);
    loop->run(loop, 0); // (it is due within a second)
    testrun(registers == script_count(&s, OV_SIP_METHOD_REGISTER));

    ov_sip_ua_free(alice);
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

#undef REGISTER_REPLY

/*----------------------------------------------------------------------------*/

/* The requests of the other side */
static int test_ov_sip_ua_requests_received(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    const ov_memory_pointer none = {0};

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder rb = {0};
    ov_sip_ua_config cfg = script_ua_config(loop, "bob", &rb);
    cfg.max_calls = 2;

    ov_sip_ua *bob = ov_sip_ua_create(cfg);
    testrun(NULL != bob);
    rb.ua = bob;

    char bhost[OV_HOST_NAME_MAX] = {0};
    uint16_t bport = 0;
    testrun(ov_sip_ua_local(bob, OV_SIP_TRANSPORT_UDP, bhost, sizeof(bhost),
                            &bport));

    const ov_sip_message *r = NULL;
    char tag[64] = {0};
    char other[64] = {0};

    /* All the option tags which are required are unsupported */

    testrun(script_send(&s, bhost, bport, "OPTIONS", "z9hG4bKo1", "c0", "f0",
                        NULL, 1, "Require: foo, bar\r\n"));
    r = script_wait_response(loop, &s, "z9hG4bKo1", "OPTIONS", 420);
    testrun(NULL != r);
    testrun(script_header_is(r, OV_SIP_UNSUPPORTED, "foo, bar"));

    /* An INVITE without Contact is no dialog */

    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKi0", "c0b", "f0",
                        NULL, 1, NULL));
    testrun(NULL !=
            script_wait_response(loop, &s, "z9hG4bKi0", "INVITE", 400));
    testrun(0 == rb.incoming_calls);
    testrun(0 == ov_sip_ua_calls(bob));

    /* Requests within a dialog nobody knows */

    testrun(script_send(&s, bhost, bport, "BYE", "z9hG4bKb0", "c0c", "f0",
                        "nope", 1, NULL));
    testrun(NULL != script_wait_response(loop, &s, "z9hG4bKb0", "BYE", 481));

    testrun(script_send(&s, bhost, bport, "OPTIONS", "z9hG4bKo2", "c0c", "f0",
                        "nope", 2, NULL));
    testrun(NULL !=
            script_wait_response(loop, &s, "z9hG4bKo2", "OPTIONS", 481));

    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKi0d", "c0c", "f0",
                        "nope", 3, s.contact_line));
    testrun(NULL !=
            script_wait_response(loop, &s, "z9hG4bKi0d", "INVITE", 481));
    testrun(0 == rb.incoming_calls);

    /* 1. A call, the same INVITE over another path (482), the INVITE of
     * somebody else with the same Call-ID (a call), one call too many
     * (486) */

    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKi1", "c1", "f1",
                        NULL, 1, s.contact_line));
    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.incoming_calls);
    uint64_t call1 = rb.incoming_id;
    testrun(1 == ov_sip_ua_calls(bob));

    // the sender of the INVITE is known within the callback only
    testrun(rb.incoming_has_source);
    testrun(OV_SIP_TRANSPORT_UDP == rb.incoming_source.transport);
    testrun(s.port == rb.incoming_source.port);
    testrun(0 == strcmp(s.host, rb.incoming_source.host));
    testrun(NULL == ov_sip_ua_request_source(bob));

    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKi1m", "c1", "f1",
                        NULL, 1, s.contact_line));
    testrun(NULL !=
            script_wait_response(loop, &s, "z9hG4bKi1m", "INVITE", 482));
    testrun(1 == rb.incoming_calls);

    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKi2", "c1", "f2",
                        NULL, 1, s.contact_line));
    rb.incoming_calls = 0;
    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.incoming_calls);
    testrun(NULL == script_response(&s, "z9hG4bKi2", "INVITE", 482));
    uint64_t call2 = rb.incoming_id;
    testrun(call2 != call1);
    testrun(2 == ov_sip_ua_calls(bob));

    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKi3", "c3", "f3",
                        NULL, 1, s.contact_line));
    testrun(NULL !=
            script_wait_response(loop, &s, "z9hG4bKi3", "INVITE", 486));
    testrun(1 == rb.incoming_calls);
    testrun(0 == ov_sip_ua_call(bob, s.uri, NULL, none));
    testrun(2 == ov_sip_ua_calls(bob));

    /* 2. CANCEL for nothing, CANCEL for the first call: 200 for the
     * CANCEL and 487 for the INVITE, both with the tag of the call */

    testrun(script_send(&s, bhost, bport, "CANCEL", "z9hG4bKnone", "c1", "f1",
                        NULL, 1, NULL));
    testrun(NULL !=
            script_wait_response(loop, &s, "z9hG4bKnone", "CANCEL", 481));
    testrun(0 == rb.terminated_calls);

    testrun(script_send(&s, bhost, bport, "CANCEL", "z9hG4bKi1", "c1", "f1",
                        NULL, 1, NULL));
    r = script_wait_response(loop, &s, "z9hG4bKi1", "CANCEL", 200);
    testrun(NULL != r);
    testrun(script_tag(r, false, tag, sizeof(tag)));
    r = script_wait_response(loop, &s, "z9hG4bKi1", "INVITE", 487);
    testrun(NULL != r);
    testrun(script_tag(r, false, other, sizeof(other)));
    testrun(0 == strcmp(tag, other));
    testrun(1 == rb.terminated_calls);
    testrun(call1 == rb.terminated_id);
    testrun(487 == rb.terminated_code);
    testrun(1 == ov_sip_ua_calls(bob));
    testrun(!ov_sip_ua_call_ring(bob, call1, 180));

    /* 3. BYE for a call which is not answered yet: 200 for the BYE, 487
     * for the INVITE */

    testrun(ov_sip_ua_call_ring(bob, call2, 180));
    r = script_wait_response(loop, &s, "z9hG4bKi2", "INVITE", 180);
    testrun(NULL != r);
    testrun(script_tag(r, false, tag, sizeof(tag)));
    testrun(NULL != ov_sip_message_header(r, OV_SIP_CONTACT));
    testrun(NULL == ov_sip_message_header(r, OV_SIP_ALLOW));

    rb = (UaRecorder){0};
    testrun(script_send(&s, bhost, bport, "BYE", "z9hG4bKb2", "c1", "f2", tag,
                        2, NULL));
    testrun(NULL != script_wait_response(loop, &s, "z9hG4bKb2", "BYE", 200));
    r = script_wait_response(loop, &s, "z9hG4bKi2", "INVITE", 487);
    testrun(NULL != r);
    testrun(script_tag(r, false, other, sizeof(other)));
    testrun(0 == strcmp(tag, other));
    testrun(1 == rb.terminated_calls);
    testrun(call2 == rb.terminated_id);
    testrun(0 == rb.terminated_code);
    testrun(0 == ov_sip_ua_calls(bob));

    /* 4. A call which is answered, not acknowledged yet */

    const char *sdp = "v=0\r\no=bob 2 2 IN IP4 127.0.0.1\r\n";
    ov_memory_pointer body = {.start = (uint8_t *)sdp, .length = strlen(sdp)};

    rb = (UaRecorder){0};
    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKi4", "c4", "f4",
                        NULL, 1, s.contact_line));
    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.incoming_calls);
    uint64_t call3 = rb.incoming_id;

    /* A re-INVITE before the final response (14.2) */

    testrun(ov_sip_ua_call_ring(bob, call3, 180));
    r = script_wait_response(loop, &s, "z9hG4bKi4", "INVITE", 180);
    testrun(NULL != r);
    testrun(script_tag(r, false, tag, sizeof(tag)));
    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKre", "c4", "f4",
                        tag, 2, s.contact_line));
    r = script_wait_response(loop, &s, "z9hG4bKre", "INVITE", 500);
    testrun(NULL != r);
    testrun(script_header_is(r, OV_SIP_RETRY_AFTER, "3"));
    testrun(0 == rb.reinvite_calls);
    testrun(1 == ov_sip_ua_calls(bob));

    testrun(!ov_sip_ua_call_answer(bob, call3, NULL, body));
    testrun(!ov_sip_ua_call_reject(bob, call3, 299));
    testrun(!ov_sip_ua_call_reject(bob, call3, 700));
    testrun(!ov_sip_ua_call_reinvite(bob, call3, NULL, none));
    testrun(1 == ov_sip_ua_calls(bob));

    testrun(ov_sip_ua_call_answer(bob, call3, "application/sdp", body));
    r = script_wait_response(loop, &s, "z9hG4bKi4", "INVITE", 200);
    testrun(NULL != r);
    testrun(script_tag(r, false, tag, sizeof(tag)));
    testrun(NULL != ov_sip_message_header(r, OV_SIP_CONTACT));
    testrun(NULL != ov_sip_message_header(r, OV_SIP_ALLOW));
    testrun(r->body.length == strlen(sdp));
    testrun(0 == memcmp(r->body.start, sdp, strlen(sdp)));

    testrun(!ov_sip_ua_call_answer(bob, call3, NULL, none));
    testrun(!ov_sip_ua_call_ring(bob, call3, 180));
    testrun(!ov_sip_ua_call_reject(bob, call3, 486));
    testrun(!ov_sip_ua_call_reinvite(bob, call3, NULL, none));

    /* A re-INVITE before the ACK */

    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKr0", "c4", "f4",
                        tag, 2, s.contact_line));
    r = script_wait_response(loop, &s, "z9hG4bKr0", "INVITE", 500);
    testrun(NULL != r);
    testrun(script_header_is(r, OV_SIP_RETRY_AFTER, "3"));
    testrun(NULL == script_response(&s, "z9hG4bKr0", "INVITE", 481));
    testrun(0 == rb.reinvite_calls);
    testrun(0 == rb.terminated_calls);

    /* The ACK of something else, then the one of the 200 */

    testrun(script_send(&s, bhost, bport, "ACK", "z9hG4bKa0", "c4", "f4", tag,
                        7, NULL));
    run_ms(loop, 30);
    testrun(0 == rb.established_calls);
    testrun(CALL_ANSWERED == bob->calls->state);
    testrun(NULL != bob->calls->ok);

    testrun(script_send(&s, bhost, bport, "ACK", "z9hG4bKa1", "c4", "f4", tag,
                        1, NULL));
    run_until(loop, cond_established, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.established_calls);
    testrun(call3 == rb.established_id);
    testrun(CALL_ESTABLISHED == bob->calls->state);
    testrun(NULL == bob->calls->ok);

    /* A re-INVITE which is rejected takes nothing: neither its CSeq (the
     * last one there is: each request after it would get 500) nor its
     * Contact as the remote target (12.2.2: with the 2xx only) */

    char *target = ov_sip_dialog_request_uri(bob->calls->dialog);
    testrun(target);
    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKrx", "c4", "f4",
                        tag, 2147483647,
                        "Contact: <sip:evil@192.0.2.66;transport=tcp>\r\n"));
    run_until(loop, cond_reinvite, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.reinvite_calls);
    testrun(ov_sip_ua_call_reject(bob, call3, 488));
    testrun(NULL !=
            script_wait_response(loop, &s, "z9hG4bKrx", "INVITE", 488));
    char *now = ov_sip_dialog_request_uri(bob->calls->dialog);
    testrun(now && (0 == strcmp(target, now)));
    free(now);
    free(target);
    rb.reinvite_calls = 0;

    /* 5. re-INVITE: nobody to ask (488), asked, another one meanwhile
     * (500 with Retry-After), cancelled (487, the session is as it
     * was) */

    bob->config.callbacks.reinvite = NULL;
    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKr1", "c4", "f4",
                        tag, 2, s.contact_line));
    testrun(NULL !=
            script_wait_response(loop, &s, "z9hG4bKr1", "INVITE", 488));
    bob->config.callbacks.reinvite = rec_reinvite;

    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKr2", "c4", "f4",
                        tag, 2, s.contact_line));
    run_until(loop, cond_reinvite, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.reinvite_calls);
    testrun(call3 == rb.reinvite_id);
    testrun(0 != bob->calls->reinvite_in);
    testrun(!ov_sip_ua_call_reinvite(bob, call3, NULL, none));

    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKr3", "c4", "f4",
                        tag, 3, s.contact_line));
    r = script_wait_response(loop, &s, "z9hG4bKr3", "INVITE", 500);
    testrun(NULL != r);
    testrun(script_header_is(r, OV_SIP_RETRY_AFTER, "3"));
    testrun(1 == rb.reinvite_calls);

    testrun(script_send(&s, bhost, bport, "CANCEL", "z9hG4bKr2", "c4", "f4",
                        tag, 2, NULL));
    testrun(NULL !=
            script_wait_response(loop, &s, "z9hG4bKr2", "CANCEL", 200));
    testrun(NULL !=
            script_wait_response(loop, &s, "z9hG4bKr2", "INVITE", 487));
    testrun(0 == bob->calls->reinvite_in);
    testrun(0 == rb.terminated_calls);
    testrun(1 == ov_sip_ua_calls(bob));
    testrun(CALL_ESTABLISHED == bob->calls->state);
    testrun(!ov_sip_ua_call_reject(bob, call3, 488));
    testrun(!ov_sip_ua_call_answer(bob, call3, NULL, none));

    /* Answered: no other one before its ACK */

    rb.reinvite_calls = 0;
    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKr4", "c4", "f4",
                        tag, 4, s.contact_line));
    run_until(loop, cond_reinvite, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.reinvite_calls);
    testrun(!ov_sip_ua_call_answer(bob, call3, NULL, body));
    testrun(ov_sip_ua_call_answer(bob, call3, NULL, none));
    testrun(NULL !=
            script_wait_response(loop, &s, "z9hG4bKr4", "INVITE", 200));
    testrun(0 == bob->calls->reinvite_in);
    testrun(NULL != bob->calls->ok);

    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKr5", "c4", "f4",
                        tag, 5, s.contact_line));
    r = script_wait_response(loop, &s, "z9hG4bKr5", "INVITE", 500);
    testrun(NULL != r);
    testrun(script_header_is(r, OV_SIP_RETRY_AFTER, "3"));
    testrun(1 == rb.reinvite_calls);

    testrun(script_send(&s, bhost, bport, "ACK", "z9hG4bKa4", "c4", "f4", tag,
                        4, NULL));
    run_ms(loop, 30);
    testrun(NULL == bob->calls->ok);
    testrun(1 == rb.established_calls);

    /* A request which is older than the last one (12.2.2) */

    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKr6", "c4", "f4",
                        tag, 3, s.contact_line));
    r = script_wait_response(loop, &s, "z9hG4bKr6", "INVITE", 500);
    testrun(NULL != r);
    testrun(NULL == ov_sip_message_header(r, OV_SIP_RETRY_AFTER));
    testrun(1 == rb.reinvite_calls);

    testrun(script_send(&s, bhost, bport, "BYE", "z9hG4bKb3", "c4", "f4", tag,
                        1, NULL));
    testrun(NULL != script_wait_response(loop, &s, "z9hG4bKb3", "BYE", 500));
    testrun(1 == ov_sip_ua_calls(bob));
    testrun(0 == rb.terminated_calls);

    /* OPTIONS within the dialog */

    testrun(script_send(&s, bhost, bport, "OPTIONS", "z9hG4bKo3", "c4", "f4",
                        tag, 5, NULL));
    r = script_wait_response(loop, &s, "z9hG4bKo3", "OPTIONS", 200);
    testrun(NULL != r);
    testrun(NULL != ov_sip_message_header(r, OV_SIP_ALLOW));
    testrun(NULL == ov_sip_message_header(r, OV_SIP_SERVER));

    // its number is checked as the one of any request of the dialog, but
    // not taken: an OPTIONS is answered for anybody (12.2.2)
    testrun(script_send(&s, bhost, bport, "OPTIONS", "z9hG4bKo4", "c4", "f4",
                        tag, 5, NULL));
    testrun(NULL !=
            script_wait_response(loop, &s, "z9hG4bKo4", "OPTIONS", 200));
    testrun(script_send(&s, bhost, bport, "OPTIONS", "z9hG4bKo5", "c4", "f4",
                        tag, 4, NULL));
    testrun(NULL !=
            script_wait_response(loop, &s, "z9hG4bKo5", "OPTIONS", 500));

    /* BYE while a re-INVITE is open: 487 for it */

    rb.reinvite_calls = 0;
    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKr7", "c4", "f4",
                        tag, 6, s.contact_line));
    run_until(loop, cond_reinvite, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.reinvite_calls);

    testrun(script_send(&s, bhost, bport, "BYE", "z9hG4bKb4", "c4", "f4", tag,
                        7, NULL));
    testrun(NULL != script_wait_response(loop, &s, "z9hG4bKb4", "BYE", 200));
    testrun(NULL !=
            script_wait_response(loop, &s, "z9hG4bKr7", "INVITE", 487));
    testrun(1 == rb.terminated_calls);
    testrun(call3 == rb.terminated_id);
    testrun(0 == rb.terminated_code);
    testrun(0 == ov_sip_ua_calls(bob));

    /* 6. Ended by the application before the ACK: BYE with the ACK,
     * the application hears nothing any more */

    rb = (UaRecorder){0};
    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKi5", "c5", "f5",
                        NULL, 1, s.contact_line));
    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.incoming_calls);
    uint64_t call4 = rb.incoming_id;
    testrun(ov_sip_ua_call_answer(bob, call4, NULL, none));
    r = script_wait_response(loop, &s, "z9hG4bKi5", "INVITE", 200);
    testrun(NULL != r);
    testrun(script_tag(r, false, tag, sizeof(tag)));

    testrun(ov_sip_ua_call_hangup(bob, call4));
    testrun(!ov_sip_ua_call_hangup(bob, call4));
    run_ms(loop, 20);
    testrun(0 == script_count(&s, OV_SIP_METHOD_BYE));
    testrun(1 == ov_sip_ua_calls(bob));

    testrun(script_send(&s, bhost, bport, "ACK", "z9hG4bKa5", "c5", "f5", tag,
                        1, NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, 1));
    const ov_sip_message *bye = script_last(&s, OV_SIP_METHOD_BYE);
    testrun(script_tag(bye, true, other, sizeof(other)));
    testrun(0 == strcmp(tag, other));
    testrun(script_tag(bye, false, other, sizeof(other)));
    testrun(0 == strcmp("f5", other));
    testrun(script_header_is(bye, OV_SIP_CALL_ID, "c5"));
    testrun(ov_sip_pointer_equals(bye->request.uri, s.uri));
    testrun(0 == rb.established_calls);
    testrun(script_reply(&s, bye, 200, NULL, NULL));
    run_until(loop, cond_no_calls, bob, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(bob));
    testrun(0 == rb.terminated_calls);

    /* 7. Ended by the application while a re-INVITE of the other side
     * is open: 487 for it, and BYE */

    rb = (UaRecorder){0};
    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKi6", "c6", "f6",
                        NULL, 1, s.contact_line));
    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    uint64_t call5 = rb.incoming_id;
    testrun(ov_sip_ua_call_answer(bob, call5, NULL, none));
    r = script_wait_response(loop, &s, "z9hG4bKi6", "INVITE", 200);
    testrun(NULL != r);
    testrun(script_tag(r, false, tag, sizeof(tag)));
    testrun(script_send(&s, bhost, bport, "ACK", "z9hG4bKa6", "c6", "f6", tag,
                        1, NULL));
    run_until(loop, cond_established, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.established_calls);

    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKr8", "c6", "f6",
                        tag, 2, s.contact_line));
    run_until(loop, cond_reinvite, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.reinvite_calls);

    testrun(ov_sip_ua_call_hangup(bob, call5));
    testrun(NULL !=
            script_wait_response(loop, &s, "z9hG4bKr8", "INVITE", 487));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, 2));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_BYE), 200, NULL,
                         NULL));
    run_until(loop, cond_no_calls, bob, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(bob));
    testrun(0 == rb.terminated_calls);

    ov_sip_ua_free(bob);
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Names which are written into a header as they are, and a response
 * which is not for this side */
static int test_ov_sip_ua_names_and_foreign_response(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    UaRecorder ra = {0};

    const char *unsafe[] = {"a\x01"
                            "b",
                            "a\x7f"
                            "b",
                            "a\\b", "a<b", "a>b", "a\"b", "a\nb"};

    for (size_t i = 0; i < sizeof(unsafe) / sizeof(unsafe[0]); i++) {

        ov_sip_ua_config cfg = script_ua_config(loop, "alice", &ra);
        strncpy(cfg.display, unsafe[i], sizeof(cfg.display) - 1);
        testrun(NULL == ov_sip_ua_create(cfg));

        cfg = script_ua_config(loop, "alice", &ra);
        strncpy(cfg.user_agent, unsafe[i], sizeof(cfg.user_agent) - 1);
        testrun(NULL == ov_sip_ua_create(cfg));
    }

    /* No user, no domain */

    ov_sip_ua_config cfg = script_ua_config(loop, "alice", &ra);
    cfg.domain[0] = 0;
    testrun(NULL == ov_sip_ua_create(cfg));

    cfg = script_ua_config(loop, "alice", &ra);
    cfg.user[0] = 0;
    testrun(NULL == ov_sip_ua_create(cfg));

    /* A display name which is fine */

    cfg = script_ua_config(loop, "alice", &ra);
    strncpy(cfg.display, "Alice (desk 7)", sizeof(cfg.display) - 1);
    strncpy(cfg.user_agent, "ov/1.0", sizeof(cfg.user_agent) - 1);
    cfg.max_calls = 7;
    cfg.register_retry_sec = 9;

    ov_sip_ua *alice = ov_sip_ua_create(cfg);
    testrun(NULL != alice);
    testrun(7 == alice->config.max_calls);
    testrun(9 == alice->config.register_retry_sec);

    Script s = {0};
    testrun(script_create(loop, &s));

    uint64_t oid = ov_sip_ua_options(alice, s.uri);
    testrun(0 != oid);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_OPTIONS, 1));
    const ov_sip_message *req = script_last(&s, OV_SIP_METHOD_OPTIONS);
    testrun(script_header_starts(
        req, OV_SIP_FROM, "\"Alice (desk 7)\" <sip:alice@example.test>;tag="));
    testrun(script_header_is(req, OV_SIP_USER_AGENT, "ov/1.0"));
    testrun(script_header_is(req, OV_SIP_CSEQ, "1 OPTIONS"));
    testrun(NULL == ov_sip_message_header(req, OV_SIP_ALLOW));

    /* A response with two Via is one for somebody else (8.1.3.3) */

    testrun(script_reply(&s, req, 200, "o", OV_SIP_VIA,
                         "SIP/2.0/UDP 192.0.2.9:5060;branch=z9hG4bKother",
                         NULL));
    run_ms(loop, 40);
    testrun(0 == ra.options_calls);

    testrun(script_reply(&s, req, 200, "o", NULL));
    run_until(loop, cond_options_done, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.options_calls);
    testrun(oid == ra.options_id);
    testrun(200 == ra.options_code);

    /* The response again is no second answer */

    testrun(script_reply(&s, req, 200, "o", NULL));
    run_ms(loop, 30);
    testrun(1 == ra.options_calls);

    ov_sip_ua_free(alice);
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The Unsupported of a 420 is built in one pass and is bounded, whatever
 * the number of option tags a request requires. */
static int test_ov_sip_ua_required_options_bounded(void) {

    /* 1. A request of a size a datagram may have, most of it one-byte
     * option tags */

    const size_t tags = 20000;
    const char *head = "OPTIONS sip:bob@example.test SIP/2.0\r\n"
                       "Via: SIP/2.0/UDP 127.0.0.1:5060;branch=z9hG4bKreq\r\n"
                       "Max-Forwards: 70\r\n"
                       "From: <sip:script@example.test>;tag=a\r\n"
                       "To: <sip:bob@example.test>\r\n"
                       "Call-ID: required@test\r\n"
                       "CSeq: 1 OPTIONS\r\n";
    const char *tail = "Content-Length: 0\r\n\r\n";

    size_t size = strlen(head) + tags * 16 + strlen(tail) + 1;
    char *raw = calloc(1, size);
    testrun(NULL != raw);

    size_t used = (size_t)snprintf(raw, size, "%s", head);

    /* Lines of 100 tags each, a line is limited in length */

    for (size_t i = 0; i < tags; i++) {

        if (0 == (i % 100))
            used += (size_t)snprintf(raw + used, size - used, "%sRequire: x",
                                     i ? "\r\n" : "");
        else
            used += (size_t)snprintf(raw + used, size - used, ",x");
    }

    used += (size_t)snprintf(raw + used, size - used, "\r\n%s", tail);

    ov_sip_message_config cfg = {0};
    cfg.header.capacity = 512;

    ov_sip_message *m =
        ov_sip_parse_datagram((const uint8_t *)raw, used, cfg);
    testrun(NULL != m);

    char *list = required_options(m);
    testrun(NULL != list);
    testrun(strlen(list) <= 256);
    testrun(0 == strncmp(list, "x, x, x", 7));
    testrun('x' == list[strlen(list) - 1]);

    free(list);
    m = ov_sip_message_free(m);
    free(raw);

    /* 2. A list which fits is complete, a tag which is longer than the
     * limit is cut: there is an Unsupported for whatever is required */

    char longtag[1024] = {0};
    memset(longtag, 'y', 600);

    const struct {
        const char *require;
        const char *expect;
        size_t length;
    } cases[] = {
        {"", NULL, 0},
        {"Require: foo\r\n", "foo", 3},
        {"Require: foo, bar\r\nRequire: 100rel\r\n", "foo, bar, 100rel", 16},
        {longtag, NULL, 0},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        char msg[2048] = {0};
        bool is_long = (cases[i].require == longtag);

        int bytes = snprintf(msg, sizeof(msg), "%s%s%s%s%s", head,
                             is_long ? "Require: " : "", cases[i].require,
                             is_long ? "\r\n" : "", tail);
        testrun((bytes > 0) && ((size_t)bytes < sizeof(msg)));

        m = ov_sip_parse_datagram((const uint8_t *)msg, (size_t)bytes,
                                  (ov_sip_message_config){0});
        testrun(NULL != m);

        list = required_options(m);

        if (is_long) {
            testrun(NULL != list);
            testrun(strlen(list) > 0);
            testrun(strlen(list) <= 256);
            testrun(strlen(list) == strspn(list, "y"));
        } else if (cases[i].expect) {
            testrun(NULL != list);
            testrun(0 == strcmp(list, cases[i].expect));
            testrun(cases[i].length == strlen(list));
        } else {
            testrun(NULL == list);
        }

        free(list);
        m = ov_sip_message_free(m);
    }

    /* 3. A first tag which fills the buffer (nearly), followed by others:
     * nothing is written behind the buffer, the list ends with the last
     * tag which fits */

    for (size_t first = 250; first <= 255; first++) {

        char msg[2048] = {0};
        char tag[256] = {0};
        memset(tag, 'y', first);

        int bytes = snprintf(msg, sizeof(msg),
                             "%sRequire: %s, zz\r\nRequire: q, %s\r\n%s",
                             head, tag, tag, tail);
        testrun((bytes > 0) && ((size_t)bytes < sizeof(msg)));

        m = ov_sip_parse_datagram((const uint8_t *)msg, (size_t)bytes,
                                  (ov_sip_message_config){0});
        testrun(NULL != m);

        list = required_options(m);
        testrun(NULL != list);
        testrun(strlen(list) <= 255);

        // 255 bytes: "zz" fits with its separator behind 251 bytes at most
        if (first <= 251) {
            testrun(first + 4 <= strlen(list));
            testrun(0 == strncmp(list + first, ", zz", 4));
        } else {
            testrun(first == strlen(list));
            testrun(first == strspn(list, "y"));
        }

        free(list);
        m = ov_sip_message_free(m);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool cond_incoming_call(void *ctx) {
    return ((UaRecorder *)ctx)->incoming_calls > 0;
}

static int test_ov_sip_ua_async_hostname_requests(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    UaRecorder ra = {0}, rb = {0};
    ov_sip_ua *alice = create_udp_ua(loop, "alice", &ra, true);
    ov_sip_ua *bob = create_udp_ua(loop, "bob", &rb, true);
    testrun(alice && bob);

    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;
    testrun(ov_sip_ua_local(bob, OV_SIP_TRANSPORT_UDP, host, sizeof(host),
                            &port));

    char uri[128] = {0};
    snprintf(uri, sizeof(uri), "sip:bob@localhost:%u", port);

    /* 1. Async hostname OPTIONS completes with 200 OK */
    uint64_t opt_id = ov_sip_ua_options(alice, uri);
    testrun(0 != opt_id);
    run_until(loop, cond_options_done, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.options_calls);
    testrun(opt_id == ra.options_id);
    testrun(200 == ra.options_code);

    /* 2. Async hostname INVITE reaches callee via non-blocking DNS */
    uint64_t call_id =
        ov_sip_ua_call(alice, uri, NULL, (ov_memory_pointer){0});
    testrun(0 != call_id);
    run_until(loop, cond_incoming_call, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.incoming_calls);
    testrun(ov_sip_ua_call_reject(bob, rb.incoming_id, 486));
    run_until(loop, cond_terminated, &ra, FLOW_DEADLINE_MS);
    testrun(486 == ra.terminated_code);

    /* 3. Hangup while async hostname INVITE is still queued cancels cleanly */
    uint64_t cancel_id =
        ov_sip_ua_call(alice, uri, NULL, (ov_memory_pointer){0});
    testrun(0 != cancel_id);
    testrun(ov_sip_ua_call_hangup(alice, cancel_id));
    loop->run(loop, 100 * 1000);
    testrun(1 == rb.incoming_calls);

    /* 4. Async hostname REGISTER fails cleanly if the name of the
     * registrar is not resolved (the fake resolver, no DNS): told with
     * 503 as any REGISTER which cannot be sent */
    fake.hold = true;
    ra.reg_calls = 0;
    uint64_t reg_id = ov_sip_ua_register(alice, "sip:registrar.invalid:5060", 60);
    testrun(0 != reg_id);
    testrun(1 == fake.count);
    testrun(!fake.lookup[0].peer);
    testrun(0 == strcmp(fake.lookup[0].host, "registrar.invalid"));
    testrun(0 == ra.reg_calls);
    testrun(fake_answer(0, NULL, 0));
    testrun(1 == ra.reg_calls);
    testrun(reg_id == ra.reg_id);
    testrun(503 == ra.reg_code);
    testrun(0 == ra.reg_expires);
    fake_reset();

    testrun(NULL == ov_sip_ua_free(alice));
    testrun(NULL == ov_sip_ua_free(bob));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The BYE number count arrives and is answered: no call is left */
static bool script_bye_ends(ov_event_loop *loop, Script *s, ov_sip_ua *ua,
                            size_t count) {

    if (!script_wait(loop, s, OV_SIP_METHOD_BYE, count) ||
        (1 != ov_sip_ua_calls(ua)) ||
        !script_reply(s, script_last(s, OV_SIP_METHOD_BYE), 200, NULL, NULL))
        return false;

    WAIT_WHILE(loop, 0 != ov_sip_ua_calls(ua));
    return (0 == ov_sip_ua_calls(ua)) &&
           (count == script_count(s, OV_SIP_METHOD_BYE));
}

/*----------------------------------------------------------------------------*/

static int test_ov_sip_ua_async_lookup_failures(void) {

    /* What is done with a name which cannot be resolved:
     *
     * - the next hop of the ACK of a 2xx (a name of the Contact of the
     *   other side): the call was told as established, the ACK was never
     *   sent, and nothing ended the call at this side. It is ended now,
     *   with 503, and a BYE to where the INVITE went.
     * - the URI of a call, of a registrar, of OPTIONS: 503 as for any
     *   request which cannot be sent (was 0, documented as a BYE of the
     *   other side for a call).
     *
     * Names of peers are looked up within the budget for peers. */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    const ov_memory_pointer none = {0};

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder ra = {0};
    ov_sip_ua *alice = ov_sip_ua_create(script_ua_config(loop, "alice", &ra));
    testrun(NULL != alice);

    fake_reset();
    fake.hold = true;

    char contact[OV_HOST_NAME_MAX + 32] = {0};
    snprintf(contact, sizeof(contact), "<sip:script@peer.test:%u>", s.port);

    /* 1. the ACK of the 2xx: resolved, sent there */

    uint64_t id = ov_sip_ua_call(alice, s.uri, NULL, none);
    testrun(0 != id);
    testrun(0 == fake.count);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 1));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 200,
                         "lk1", OV_SIP_CONTACT, contact, NULL));

    run_until(loop, cond_established, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.established_calls);
    testrun(1 == fake.count);
    testrun(fake.lookup[0].peer);
    testrun(0 == strcmp(fake.lookup[0].host, "peer.test"));
    testrun(0 == script_count(&s, OV_SIP_METHOD_ACK));

    testrun(fake_answer(0, s.host, s.port));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, 1));
    testrun(1 == ov_sip_ua_calls(alice));
    testrun(0 == ra.terminated_calls);

    // its BYE: the name again, as name of a peer
    testrun(ov_sip_ua_call_hangup(alice, id));
    testrun(2 == fake.count);
    testrun(fake.lookup[1].peer);
    testrun(fake_answer(1, s.host, s.port));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, 1));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_BYE), 200, NULL,
                         NULL));
    WAIT_WHILE(loop, 0 != ov_sip_ua_calls(alice));
    testrun(0 == ov_sip_ua_calls(alice));
    testrun(0 == ra.terminated_calls);

    /* 2. the ACK of the 2xx: not resolved */

    ra = (UaRecorder){0};

    id = ov_sip_ua_call(alice, s.uri, NULL, none);
    testrun(0 != id);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 2));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 200,
                         "lk2", OV_SIP_CONTACT, contact, NULL));

    run_until(loop, cond_established, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.established_calls);
    testrun(3 == fake.count);
    testrun(fake.lookup[2].peer);
    testrun(1 == ov_sip_ua_calls(alice));

    testrun(fake_answer(2, NULL, 0));

    testrun(1 == ra.terminated_calls);
    testrun(id == ra.terminated_id);
    testrun(503 == ra.terminated_code);
    testrun(script_bye_ends(loop, &s, alice, 2));
    testrun(1 == script_count(&s, OV_SIP_METHOD_ACK));

    /* 2b. the ACK of the 2xx: resolved, but it cannot be sent (port 0).
     * The result of the send was ignored, the call stayed established
     * without ACK. As without lookup: ended with 503, the BYE cannot be sent
     * there either and goes to where the INVITE went. */

    ra = (UaRecorder){0};

    id = ov_sip_ua_call(alice, s.uri, NULL, none);
    testrun(0 != id);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 3));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 200,
                         "lk2b", OV_SIP_CONTACT, contact, NULL));

    run_until(loop, cond_established, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.established_calls);
    testrun(4 == fake.count);
    testrun(fake.lookup[3].peer);

    testrun(fake_answer(3, s.host, 0));

    testrun(1 == ra.terminated_calls);
    testrun(id == ra.terminated_id);
    testrun(503 == ra.terminated_code);
    testrun(script_bye_ends(loop, &s, alice, 3));
    testrun(1 == script_count(&s, OV_SIP_METHOD_ACK));

    /* 2c. the ACK of the 2xx: resolved to a peer which can be reached,
     * but its send fails (for a passing reason): the BYE goes to the same
     * peer, the remote target of the dialog, and arrives there. */

    ra = (UaRecorder){0};

    id = ov_sip_ua_call(alice, s.uri, NULL, none);
    testrun(0 != id);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 4));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 200,
                         "lk2c", OV_SIP_CONTACT, contact, NULL));

    run_until(loop, cond_established, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.established_calls);
    testrun(5 == fake.count);
    testrun(fake.lookup[4].peer);

    size_t byes = script_count(&s, OV_SIP_METHOD_BYE);

    fake.refuse_ack = 1;
    testrun(fake_answer(4, s.host, s.port));
    testrun(0 == fake.refuse_ack);

    testrun(1 == ra.terminated_calls);
    testrun(id == ra.terminated_id);
    testrun(503 == ra.terminated_code);

    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, byes + 1));
    const ov_sip_message *bye = script_last(&s, OV_SIP_METHOD_BYE);
    testrun(bye);
    char tag[64] = {0};
    testrun(script_tag(bye, false, tag, sizeof(tag)));
    testrun(0 == strcmp(tag, "lk2c"));
    testrun(script_bye_ends(loop, &s, alice, byes + 1));
    testrun(1 == script_count(&s, OV_SIP_METHOD_ACK));

    /* 3. the URI of a call */

    ra = (UaRecorder){0};

    id = ov_sip_ua_call(alice, "sip:bob@callee.test", NULL, none);
    testrun(0 != id);
    testrun(6 == fake.count);
    testrun(!fake.lookup[5].peer);
    testrun(0 == strcmp(fake.lookup[5].host, "callee.test"));
    testrun(1 == ov_sip_ua_calls(alice));

    testrun(fake_answer(5, NULL, 0));
    testrun(1 == ra.terminated_calls);
    testrun(id == ra.terminated_id);
    testrun(503 == ra.terminated_code);
    testrun(0 == ov_sip_ua_calls(alice));

    /* 4. the URI of OPTIONS */

    id = ov_sip_ua_options(alice, "sip:bob@callee.test");
    testrun(0 != id);
    testrun(7 == fake.count);
    testrun(!fake.lookup[6].peer);
    testrun(fake_answer(6, NULL, 0));
    testrun(1 == ra.options_calls);
    testrun(id == ra.options_id);
    testrun(503 == ra.options_code);

    /* 5. a registrar */

    id = ov_sip_ua_register(alice, "sip:registrar.test", 60);
    testrun(0 != id);
    testrun(8 == fake.count);
    testrun(!fake.lookup[7].peer);
    testrun(fake_answer(7, NULL, 0));
    testrun(1 == ra.reg_calls);
    testrun(id == ra.reg_id);
    testrun(503 == ra.reg_code);

    testrun(NULL == ov_sip_ua_free(alice));
    fake_reset();
    script_free(&s);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A short time for the final response of an INVITE: 360*T1 = 3.6 s. What is
 * to come within 64*T1 has 640 ms (of 2 ms, 128 ms were not enough under
 * load). */
#define EXPIRE_T1_USEC (10 * 1000)

static bool cond_reinvite_closed(void *ctx) {
    Call *call = ctx;
    return 0 == call->reinvite_in;
}

/* An INVITE and a re-INVITE the application does not answer */
static int test_ov_sip_ua_incoming_not_answered(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    const ov_memory_pointer none = {0};

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder rb = {0};
    ov_sip_ua_config cfg = script_ua_config(loop, "bob", &rb);
    cfg.timer.t1_usec = EXPIRE_T1_USEC;
    cfg.max_calls = 1;

    ov_sip_ua *bob = ov_sip_ua_create(cfg);
    testrun(NULL != bob);

    char bhost[OV_HOST_NAME_MAX] = {0};
    uint16_t bport = 0;
    testrun(ov_sip_ua_local(bob, OV_SIP_TRANSPORT_UDP, bhost, sizeof(bhost),
                            &bport));

    /* 1. The call: 480 for the INVITE, the application is told once, there
     * is room for the next call */

    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKn1", "n1", "f1",
                        NULL, 1, s.contact_line));
    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    uint64_t id = rb.incoming_id;
    testrun(ov_sip_ua_call_ring(bob, id, 180));

    char tag[64] = {0};
    char other[64] = {0};

    const ov_sip_message *r =
        script_wait_response(loop, &s, "z9hG4bKn1", "INVITE", 180);
    testrun(NULL != r);
    testrun(script_tag(r, false, tag, sizeof(tag)));

    run_until(loop, cond_terminated, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.terminated_calls);
    testrun(id == rb.terminated_id);
    testrun(480 == rb.terminated_code);
    testrun(0 == ov_sip_ua_calls(bob));
    testrun(!ov_sip_ua_call_answer(bob, id, NULL, none));

    r = script_wait_response(loop, &s, "z9hG4bKn1", "INVITE", 480);
    testrun(NULL != r);
    testrun(script_tag(r, false, other, sizeof(other)));
    testrun(0 == strcmp(tag, other));

    /* 2. The re-INVITE: 480, the call goes on */

    rb = (UaRecorder){0};
    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKn2", "n2", "f2",
                        NULL, 1, s.contact_line));
    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.incoming_calls);
    id = rb.incoming_id;

    // (its ACK has to come, also if the machine stands still for a while)
    bob->config.timer.t1_usec = SCRIPT_T1_USEC;
    testrun(ov_sip_ua_call_answer(bob, id, NULL, none));
    r = script_wait_response(loop, &s, "z9hG4bKn2", "INVITE", 200);
    testrun(NULL != r);
    testrun(script_tag(r, false, tag, sizeof(tag)));
    testrun(script_send(&s, bhost, bport, "ACK", "z9hG4bKn2a", "n2", "f2", tag,
                        1, NULL));
    run_until(loop, cond_established, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.established_calls);
    bob->config.timer.t1_usec = EXPIRE_T1_USEC;

    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKn3", "n2", "f2",
                        tag, 2, s.contact_line));
    run_until(loop, cond_reinvite, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.reinvite_calls);
    testrun(0 != bob->calls->reinvite_in);

    run_until(loop, cond_reinvite_closed, bob->calls, FLOW_DEADLINE_MS);
    testrun(0 == bob->calls->reinvite_in);
    testrun(NULL != script_wait_response(loop, &s, "z9hG4bKn3", "INVITE", 480));
    testrun(!ov_sip_ua_call_answer(bob, id, NULL, none));
    testrun(0 == rb.terminated_calls);
    testrun(1 == ov_sip_ua_calls(bob));

    /* ... and the next one is asked for */

    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKn4", "n2", "f2",
                        tag, 3, s.contact_line));
    WAIT_WHILE(loop, 2 > rb.reinvite_calls);
    testrun(2 == rb.reinvite_calls);

    /* 3. The transaction of the re-INVITE, or of the INVITE, failed */

    tu_error(bob, bob->calls->reinvite_in, NULL, false,
             OV_SIP_TRANSACTION_TRANSPORT_ERROR);
    testrun(0 == bob->calls->reinvite_in);
    testrun(0 == rb.terminated_calls);
    testrun(ov_sip_ua_call_hangup(bob, id));
    run_until(loop, cond_no_calls, bob, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(bob));

    rb = (UaRecorder){0};
    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKn5", "n5", "f5",
                        NULL, 1, s.contact_line));
    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.incoming_calls);
    tu_error(bob, bob->calls->invite_txn, NULL, false,
             OV_SIP_TRANSACTION_TRANSPORT_ERROR);
    testrun(1 == rb.terminated_calls);
    testrun(503 == rb.terminated_code);
    testrun(0 == ov_sip_ua_calls(bob));

    ov_sip_ua_free(bob);
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool cond_reinvite_ack(void *ctx) {
    return ((UaRecorder *)ctx)->reinvite_ack_calls > 0;
}

/* The ACK of a 2xx for a re-INVITE of the other side is told with
 * callbacks.reinvite_ack: with the answer for an offerless re-INVITE */
static int test_ov_sip_ua_reinvite_ack(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    const char *offer = "v=0\r\no=- 1 1 IN IP4 127.0.0.1\r\ns=offer\r\n";
    const char *answer = "v=0\r\no=- 2 1 IN IP4 127.0.0.1\r\ns=answer\r\n";
    const char *own = "v=0\r\no=- 3 2 IN IP4 127.0.0.1\r\ns=own\r\n";

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder rb = {0};
    ov_sip_ua_config cfg = script_ua_config(loop, "bob", &rb);
    cfg.callbacks.reinvite_ack = rec_reinvite_ack;

    ov_sip_ua *bob = ov_sip_ua_create(cfg);
    testrun(NULL != bob);

    char bhost[OV_HOST_NAME_MAX] = {0};
    uint16_t bport = 0;
    testrun(ov_sip_ua_local(bob, OV_SIP_TRANSPORT_UDP, bhost, sizeof(bhost),
                            &bport));

    /* 1. The call: its ACK goes to established only */

    testrun(script_send_body(&s, bhost, bport, "INVITE", "z9hG4bKk1", "k1",
                             "f1", NULL, 1, s.contact_line, offer));
    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.incoming_calls);
    uint64_t id = rb.incoming_id;
    testrun(ov_sip_ua_call_answer(bob, id, "application/sdp",
                                  (ov_memory_pointer){
                                      .start = (const uint8_t *)answer,
                                      .length = strlen(answer)}));

    const ov_sip_message *r =
        script_wait_response(loop, &s, "z9hG4bKk1", "INVITE", 200);
    testrun(NULL != r);

    char tag[64] = {0};
    testrun(script_tag(r, false, tag, sizeof(tag)));
    testrun(script_send(&s, bhost, bport, "ACK", "z9hG4bKk1a", "k1", "f1", tag,
                        1, NULL));
    run_until(loop, cond_established, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.established_calls);
    testrun(0 == rb.reinvite_ack_calls);

    /* 2. A re-INVITE without offer: the offer is in the 2xx, the answer in
     * the ACK, which is given to reinvite_ack */

    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKk2", "k1", "f1",
                        tag, 2, s.contact_line));
    run_until(loop, cond_reinvite, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.reinvite_calls);
    testrun(0 == rb.reinvite_body_len);
    testrun(ov_sip_ua_call_answer(bob, id, "application/sdp",
                                  (ov_memory_pointer){
                                      .start = (const uint8_t *)own,
                                      .length = strlen(own)}));

    r = script_wait_response(loop, &s, "z9hG4bKk2", "INVITE", 200);
    testrun(NULL != r);
    testrun(strlen(own) == r->body.length);

    testrun(script_send_body(&s, bhost, bport, "ACK", "z9hG4bKk2a", "k1", "f1",
                             tag, 2, NULL, offer));
    run_until(loop, cond_reinvite_ack, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.reinvite_ack_calls);
    testrun(id == rb.reinvite_ack_id);
    testrun(strlen(offer) == rb.reinvite_ack_body_len);
    testrun(0 == strcmp(offer, rb.reinvite_ack_body));
    testrun(1 == rb.established_calls);
    testrun(0 == rb.terminated_calls);

    /* ... a retransmission of the ACK is not told again */

    testrun(script_send_body(&s, bhost, bport, "ACK", "z9hG4bKk2a", "k1", "f1",
                             tag, 2, NULL, offer));
    run_ms(loop, 100);
    testrun(1 == rb.reinvite_ack_calls);

    /* 3. A re-INVITE with offer: its ACK (without body) is told as well */

    testrun(script_send_body(&s, bhost, bport, "INVITE", "z9hG4bKk3", "k1",
                             "f1", tag, 3, s.contact_line, offer));
    run_until(loop, cond_reinvite, &rb, FLOW_DEADLINE_MS);
    WAIT_WHILE(loop, 2 > rb.reinvite_calls);
    testrun(2 == rb.reinvite_calls);
    testrun(ov_sip_ua_call_answer(bob, id, "application/sdp",
                                  (ov_memory_pointer){
                                      .start = (const uint8_t *)answer,
                                      .length = strlen(answer)}));
    testrun(NULL != script_wait_response(loop, &s, "z9hG4bKk3", "INVITE", 200));
    testrun(script_send(&s, bhost, bport, "ACK", "z9hG4bKk3a", "k1", "f1", tag,
                        3, NULL));
    WAIT_WHILE(loop, 2 > rb.reinvite_ack_calls);
    testrun(2 == rb.reinvite_ack_calls);
    testrun(0 == rb.reinvite_ack_body_len);

    /* 4. Not after the application ended the call */

    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKk4", "k1", "f1",
                        tag, 4, s.contact_line));
    WAIT_WHILE(loop, 3 > rb.reinvite_calls);
    testrun(3 == rb.reinvite_calls);
    testrun(ov_sip_ua_call_answer(bob, id, "application/sdp",
                                  (ov_memory_pointer){
                                      .start = (const uint8_t *)own,
                                      .length = strlen(own)}));
    testrun(NULL != script_wait_response(loop, &s, "z9hG4bKk4", "INVITE", 200));
    testrun(ov_sip_ua_call_hangup(bob, id));
    testrun(script_send_body(&s, bhost, bport, "ACK", "z9hG4bKk4a", "k1", "f1",
                             tag, 4, NULL, offer));
    run_ms(loop, 100);
    testrun(2 == rb.reinvite_ack_calls);

    ov_sip_ua_free(bob);
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A call of this side which is not answered: cancelled (9.1) */
static int test_ov_sip_ua_outgoing_not_answered(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    const ov_memory_pointer none = {0};

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder ra = {0};
    ov_sip_ua_config cfg = script_ua_config(loop, "alice", &ra);
    cfg.timer.t1_usec = EXPIRE_T1_USEC;

    ov_sip_ua *alice = ov_sip_ua_create(cfg);
    testrun(NULL != alice);

    /* 1. CANCEL and 408, then a 2xx which crossed the CANCEL */

    uint64_t id = ov_sip_ua_call(alice, s.uri, NULL, none);
    testrun(0 != id);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 1));
    const ov_sip_message *inv = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(script_reply(&s, inv, 180, "l1", NULL));

    run_until(loop, cond_terminated, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.terminated_calls);
    testrun(id == ra.terminated_id);
    testrun(408 == ra.terminated_code);
    testrun(!ov_sip_ua_call_hangup(alice, id));

    /* (within the 64*T1 the INVITE waits for its final response) */

    testrun(script_reply(&s, inv, 200, "l1", OV_SIP_CONTACT, s.contact, NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_CANCEL, 1));
    testrun(script_header_equal(script_last(&s, OV_SIP_METHOD_CANCEL), inv,
                                OV_SIP_VIA));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, 1));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, 1));
    testrun(
        script_reply(&s, script_last(&s, OV_SIP_METHOD_BYE), 200, NULL, NULL));
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(alice));
    testrun(1 == ra.terminated_calls);
    testrun(0 == ra.established_calls);

    /* 2. No answer for the CANCEL either: the call is gone, the
     * application is told once */

    ra = (UaRecorder){0};
    id = ov_sip_ua_call(alice, s.uri, NULL, none);
    testrun(0 != id);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 2));
    inv = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(script_reply(&s, inv, 180, "l2", NULL));

    run_until(loop, cond_terminated, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.terminated_calls);
    testrun(408 == ra.terminated_code);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_CANCEL, 2));
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(alice));
    testrun(1 == ra.terminated_calls);

    /* 3. A re-INVITE which is only answered with 100: the call is ended with
     * BYE. It was left, and the CANCEL was the one of the first INVITE */

    ra = (UaRecorder){0};
    id = script_establish(loop, alice, &s, "l3");
    testrun(0 != id);

    const size_t invites = script_count(&s, OV_SIP_METHOD_INVITE);
    const size_t cancels = script_count(&s, OV_SIP_METHOD_CANCEL);
    const size_t byes = script_count(&s, OV_SIP_METHOD_BYE);

    testrun(ov_sip_ua_call_reinvite(alice, id, NULL, none));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, invites + 1));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 100, NULL,
                         NULL));

    run_until(loop, cond_terminated, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.terminated_calls);
    testrun(id == ra.terminated_id);
    testrun(408 == ra.terminated_code);

    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, byes + 1));
    testrun(cancels == script_count(&s, OV_SIP_METHOD_CANCEL));
    testrun(
        script_reply(&s, script_last(&s, OV_SIP_METHOD_BYE), 200, NULL, NULL));
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(alice));
    testrun(1 == ra.terminated_calls);

    ov_sip_ua_free(alice);
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A 2xx which is no call, with a name as Contact: it is acknowledged and
 * ended as one with an address */
static int test_ov_sip_ua_unwanted_ok_hostname(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    const ov_memory_pointer none = {0};

    fake_reset();

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder ra = {0};
    ov_sip_ua *alice = ov_sip_ua_create(script_ua_config(loop, "alice", &ra));
    testrun(NULL != alice);

    fake.hold = true;

    char contact[256] = {0};
    snprintf(contact, sizeof(contact), "<sip:bob@peer.test:%u>", s.port);

    /* 1. The 2xx crosses the CANCEL. The call is gone, the lookup has what
     * is needed. */

    uint64_t id = ov_sip_ua_call(alice, s.uri, NULL, none);
    testrun(0 != id);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 1));
    const ov_sip_message *inv = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(script_reply(&s, inv, 180, "u1", NULL));
    run_until(loop, cond_progress, &ra, FLOW_DEADLINE_MS);
    testrun(ov_sip_ua_call_hangup(alice, id));
    testrun(script_reply(&s, inv, 200, "u1", OV_SIP_CONTACT, contact, NULL));
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(alice));
    testrun(1 == fake.count);
    testrun(fake.lookup[0].peer);
    testrun(0 == strcmp(fake.lookup[0].host, "peer.test"));
    testrun(0 == script_count(&s, OV_SIP_METHOD_ACK));

    testrun(fake_answer(0, s.host, s.port));
    testrun(NULL == alice->unwanted);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, 1));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, 1));

    char tag[64] = {0};
    const ov_sip_message *ack = script_last(&s, OV_SIP_METHOD_ACK);
    const ov_sip_message *bye = script_last(&s, OV_SIP_METHOD_BYE);
    testrun(script_header_is(ack, OV_SIP_CSEQ, "1 ACK"));
    testrun(script_header_is(bye, OV_SIP_CSEQ, "2 BYE"));
    testrun(script_header_equal(bye, inv, OV_SIP_CALL_ID));
    testrun(script_tag(bye, false, tag, sizeof(tag)));
    testrun(0 == strcmp(tag, "u1"));
    testrun(script_reply(&s, bye, 200, NULL, NULL));

    /* 2. The 2xx of other branches of a forked INVITE: one lookup for each
     * dialog, however often its 2xx is received, and a few at a time */

    id = script_establish(loop, alice, &s, "u2");
    testrun(0 != id);
    inv = script_last(&s, OV_SIP_METHOD_INVITE);
    size_t lookups = fake.count;

    for (size_t k = 0; k < 2; k++) {

        for (size_t i = 0; i < IMPL_UNWANTED_MAX + 2; i++) {

            char branch[16] = {0};
            snprintf(branch, sizeof(branch), "fork%zu", i);
            testrun(script_reply(&s, inv, 200, branch, OV_SIP_CONTACT, contact,
                                 NULL));
            run_ms(loop, 10);
        }
    }

    run_ms(loop, 50);
    testrun(lookups + IMPL_UNWANTED_MAX == fake.count);

    size_t acks = script_count(&s, OV_SIP_METHOD_ACK);

    testrun(fake_answer(lookups, s.host, s.port));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, acks + 1));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, 2));
    testrun(script_tag(script_last(&s, OV_SIP_METHOD_BYE), false, tag,
                       sizeof(tag)));
    testrun(0 == strcmp(tag, "fork0"));

    /* 3. A name which is not resolved: nothing is sent */

    size_t byes = 0;
    testrun(fake_answer(lookups + 1, NULL, 0));
    run_ms(loop, 50);
    testrun(acks + 1 == script_count(&s, OV_SIP_METHOD_ACK));
    testrun(1 == ov_sip_ua_calls(alice));
    testrun(0 == ra.terminated_calls);

    /* The next 2xx of this dialog tries it again: the other side had a call
     * with nobody. Once its BYE is sent, the 2xx is acknowledged only. */

    for (size_t i = 0; i < 2; i++) {

        lookups = fake.count;
        acks = script_count(&s, OV_SIP_METHOD_ACK);
        testrun(script_reply(&s, inv, 200, "fork1", OV_SIP_CONTACT, contact,
                             NULL));
        run_ms(loop, 50);
        testrun(lookups + 1 == fake.count);
        testrun(fake_answer(lookups, s.host, s.port));
        testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, acks + 1));
        run_ms(loop, 50);
        testrun(script_tag(script_last(&s, OV_SIP_METHOD_BYE), false, tag,
                           sizeof(tag)));
        testrun(0 == strcmp(tag, "fork1"));
        testrun(alice->ended[0].dialog != 0);

        // answered: not sent again by its transaction
        if (0 == i) {
            testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_BYE), 200,
                                 NULL, NULL));
            run_ms(loop, 50);
            byes = script_count(&s, OV_SIP_METHOD_BYE);
        }
    }

    testrun(byes == script_count(&s, OV_SIP_METHOD_BYE));

    // nor is each of any number of them acknowledged
    lookups = fake.count;
    for (size_t i = 0; i < IMPL_ENDED_MAX; i++)
        alice->ended[i].acks = IMPL_ENDED_ACKS_MAX;
    testrun(script_reply(&s, inv, 200, "fork1", OV_SIP_CONTACT, contact, NULL));
    run_ms(loop, 50);
    testrun(lookups == fake.count);

    /* 4. The user agent is freed before its lookups are */

    testrun(NULL != alice->unwanted);
    testrun(NULL == ov_sip_ua_free(alice));
    fake_reset();

    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The credentials of an INVITE are sent again in the ACK (22.1), but not to a
 * host which the other side named in its Contact: it could try passwords */
static int test_ov_sip_ua_ack_credentials(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder ra = {0};
    ov_sip_ua *alice = ov_sip_ua_create(script_ua_config(loop, "alice", &ra));
    testrun(NULL != alice);

    ov_sip_peer first = {.transport = OV_SIP_TRANSPORT_UDP, .port = s.port};
    snprintf(first.host, sizeof(first.host), "%s", s.host);

    ov_sip_message *invite =
        request_create(alice, OV_SIP_METHOD_INVITE, s.uri, &first);
    testrun(NULL != invite);
    testrun(ov_sip_message_add_header(invite, OV_SIP_AUTHORIZATION,
                                      "Digest username=\"alice\""));
    testrun(ov_sip_message_add_header(invite, OV_SIP_PROXY_AUTHORIZATION,
                                      "Digest username=\"alice\""));
    invite = ov_sip_message_finish(invite, NULL, (ov_memory_pointer){0});
    testrun(NULL != invite);

    // (0: the host the credentials are for, 1: any other one)
    for (int i = 0; i < 2; i++) {

        ov_sip_peer peer = {.transport = OV_SIP_TRANSPORT_UDP, .port = 5060};
        snprintf(peer.host, sizeof(peer.host), "%s", i ? "192.0.2.1" : s.host);

        Spec spec = {.method = OV_SIP_METHOD_ACK,
                     .uri = i ? "sip:x@192.0.2.1" : s.uri,
                     .from = "<sip:alice@a.test>;tag=1",
                     .to = "<sip:bob@a.test>;tag=2",
                     .call_id = "1",
                     .cseq = 1,
                     .credentials = invite};

        snprintf(alice->challenger_address[0], OV_HOST_NAME_MAX, "%s", s.host);

        ov_sip_message *ack = compose(alice, &spec, &peer);
        testrun(NULL != ack);
        testrun((0 == i) ==
                (NULL != ov_sip_message_header(ack, OV_SIP_AUTHORIZATION)));
        testrun((0 == i) == (NULL != ov_sip_message_header(
                                         ack, OV_SIP_PROXY_AUTHORIZATION)));
        ov_sip_message_free(ack);
    }

    ov_sip_message_free(invite);
    testrun(NULL == ov_sip_ua_free(alice));
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* One REGISTER at a time (10.2): a removal waits for the one before */
static int test_ov_sip_ua_unregister_serialized(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    fake_reset();

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder ra = {0};
    ov_sip_ua_config cfg = script_ua_config(loop, "alice", &ra);
    cfg.timer.t1_usec = 50 * 1000;
    strncpy(cfg.auth.user, "alice", sizeof(cfg.auth.user) - 1);
    strncpy(cfg.auth.password, "pw", sizeof(cfg.auth.password) - 1);

    ov_sip_ua *alice = ov_sip_ua_create(cfg);
    testrun(NULL != alice);

    char registrar[OV_HOST_NAME_MAX + 16] = {0};
    snprintf(registrar, sizeof(registrar), "sip:%s:%u", s.host, s.port);

    const char *challenge =
        "Digest realm=\"r\", nonce=\"n\", algorithm=SHA-256, qop=\"auth\"";

    /* 1. Removed while a REGISTER with credentials is under way: its
     * response is none for the removal, which is sent then and may be
     * challenged too */

    uint64_t rid = ov_sip_ua_register(alice, registrar, 600);
    testrun(0 != rid);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_REGISTER, 1));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_REGISTER), 401, "t",
                         OV_SIP_WWW_AUTHENTICATE, challenge, NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_REGISTER, 2));

    testrun(ov_sip_ua_unregister(alice, rid));
    testrun(!ov_sip_ua_unregister(alice, rid));
    run_ms(loop, 50);
    testrun(2 == script_count(&s, OV_SIP_METHOD_REGISTER));

    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_REGISTER), 200, "t",
                         OV_SIP_EXPIRES, "600", NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_REGISTER, 3));
    testrun(0 == ra.reg_calls);

    const ov_sip_message *req = script_last(&s, OV_SIP_METHOD_REGISTER);
    testrun(script_header_is(req, OV_SIP_EXPIRES, "0"));
    testrun(script_header_is(req, OV_SIP_CSEQ, "3 REGISTER"));
    testrun(script_reply(&s, req, 401, "t", OV_SIP_WWW_AUTHENTICATE, challenge,
                         NULL));

    testrun(script_wait(loop, &s, OV_SIP_METHOD_REGISTER, 4));
    req = script_last(&s, OV_SIP_METHOD_REGISTER);
    testrun(script_header_is(req, OV_SIP_EXPIRES, "0"));
    testrun(NULL != ov_sip_message_header(req, OV_SIP_AUTHORIZATION));
    testrun(0 == ra.reg_calls);
    testrun(script_reply(&s, req, 200, "t", NULL));

    run_until(loop, cond_reg_called, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.reg_calls);
    testrun(rid == ra.reg_id);
    testrun(200 == ra.reg_code);
    testrun(0 == ra.reg_expires);
    testrun(NULL == registration_find(alice, rid));

    /* 2. The REGISTER before gets no response, or is refused: the binding
     * of one before it may exist, the removal is sent nevertheless */

    ra = (UaRecorder){0};
    rid = ov_sip_ua_register(alice, registrar, 600);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_REGISTER, 5));
    testrun(ov_sip_ua_unregister(alice, rid));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_REGISTER, 6));
    req = script_last(&s, OV_SIP_METHOD_REGISTER);
    testrun(script_header_is(req, OV_SIP_EXPIRES, "0"));
    testrun(0 == ra.reg_calls);
    testrun(script_reply(&s, req, 200, "t", NULL));
    run_until(loop, cond_reg_called, &ra, FLOW_DEADLINE_MS);
    testrun(200 == ra.reg_code);
    testrun(NULL == alice->registrations);

    ra = (UaRecorder){0};
    rid = ov_sip_ua_register(alice, registrar, 600);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_REGISTER, 7));
    testrun(ov_sip_ua_unregister(alice, rid));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_REGISTER), 423, "t",
                         OV_SIP_MIN_EXPIRES, "900", NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_REGISTER, 8));
    req = script_last(&s, OV_SIP_METHOD_REGISTER);
    testrun(script_header_is(req, OV_SIP_EXPIRES, "0"));
    testrun(script_reply(&s, req, 200, "t", NULL));
    run_until(loop, cond_reg_called, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.reg_calls);
    testrun(NULL == alice->registrations);

    /* 3. Removed while the name of the registrar is looked up: there is one
     * lookup, the removal is what is sent with its answer */

    fake.hold = true;
    ra = (UaRecorder){0};
    rid = ov_sip_ua_register(alice, "sip:registrar.test", 600);
    testrun(0 != rid);
    testrun(1 == fake.count);
    testrun(ov_sip_ua_unregister(alice, rid));
    testrun(1 == fake.count);
    testrun(fake_answer(0, s.host, s.port));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_REGISTER, 9));
    req = script_last(&s, OV_SIP_METHOD_REGISTER);
    testrun(script_header_is(req, OV_SIP_EXPIRES, "0"));
    testrun(script_reply(&s, req, 200, "t", NULL));
    run_until(loop, cond_reg_called, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.reg_calls);
    testrun(200 == ra.reg_code);
    testrun(0 == ra.reg_expires);
    testrun(NULL == alice->registrations);
    run_ms(loop, 50);
    testrun(9 == script_count(&s, OV_SIP_METHOD_REGISTER));

    testrun(NULL == ov_sip_ua_free(alice));
    fake_reset();
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* One re-INVITE at a time, while the name of the next hop is looked up
 * too */
static int test_ov_sip_ua_reinvite_during_lookup(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    const ov_memory_pointer none = {0};

    fake_reset();

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder ra = {0};
    ov_sip_ua *alice = ov_sip_ua_create(script_ua_config(loop, "alice", &ra));
    testrun(NULL != alice);

    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;
    testrun(ov_sip_ua_local(alice, OV_SIP_TRANSPORT_UDP, host, sizeof(host),
                            &port));

    fake.hold = true;

    char contact[256] = {0};
    snprintf(contact, sizeof(contact), "<sip:bob@peer.test:%u>", s.port);

    uint64_t id = ov_sip_ua_call(alice, s.uri, NULL, none);
    testrun(0 != id);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 1));
    const ov_sip_message *inv = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(script_reply(&s, inv, 200, "b1", OV_SIP_CONTACT, contact, NULL));
    run_until(loop, cond_established, &ra, FLOW_DEADLINE_MS);
    testrun(1 == fake.count);
    testrun(fake_answer(0, s.host, s.port));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, 1));

    /* A second one, and one of the other side */

    testrun(ov_sip_ua_call_reinvite(alice, id, NULL, none));
    testrun(!ov_sip_ua_call_reinvite(alice, id, NULL, none));
    testrun(2 == fake.count);

    char tag[64] = {0};
    char call_id[256] = {0};
    const ov_sip_header *h = ov_sip_message_header(inv, OV_SIP_CALL_ID);
    testrun(h && (h->value.length < sizeof(call_id)));
    memcpy(call_id, h->value.start, h->value.length);
    testrun(script_tag(inv, true, tag, sizeof(tag)));

    testrun(script_send(&s, host, port, "INVITE", "z9hG4bKb1", call_id, "b1",
                        tag, 1, s.contact_line));
    testrun(NULL != script_wait_response(loop, &s, "z9hG4bKb1", "INVITE", 491));
    testrun(0 == ra.reinvite_calls);

    /* The lookup is over: sent, and the next one after its response */

    testrun(fake_answer(1, s.host, s.port));
    testrun(!ov_sip_ua_call_reinvite(alice, id, NULL, none));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 2));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 488, NULL,
                         NULL));
    run_until(loop, cond_reinvite_res, &ra, FLOW_DEADLINE_MS);
    testrun(488 == ra.reinvite_res_code);

    /* The call is ended while the name is looked up: no re-INVITE within a
     * dialog which is about to end */

    testrun(ov_sip_ua_call_reinvite(alice, id, NULL, none));
    testrun(3 == fake.count);
    testrun(ov_sip_ua_call_hangup(alice, id));
    testrun(4 == fake.count);
    testrun(fake_answer(2, s.host, s.port));
    testrun(1 == ov_sip_ua_calls(alice));
    testrun(0 == alice->calls->reinvite_out);
    testrun(fake_answer(3, s.host, s.port));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, 1));
    testrun(
        script_reply(&s, script_last(&s, OV_SIP_METHOD_BYE), 200, NULL, NULL));
    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(alice));
    testrun(2 == script_count(&s, OV_SIP_METHOD_INVITE));
    testrun(0 == ra.terminated_calls);

    testrun(NULL == ov_sip_ua_free(alice));
    fake_reset();
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Headers of the application: within the INVITE (and the one sent again
 * with credentials, and the one sent after a lookup), the 2xx, the
 * rejection */
static int test_ov_sip_ua_application_headers(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    const ov_memory_pointer none = {0};

    /* Which ones may be given */

    ov_sip_ua_header ok[] = {{"WG67-Version", "radio.02,radio.01"},
                             {"Priority", "emergency"},
                             {"Subject", "radio"}};
    ov_sip_ua_headers headers = {.count = 3, .header = ok};

    testrun(ov_sip_ua_headers_ok(NULL));
    testrun(ov_sip_ua_headers_ok(&(ov_sip_ua_headers){0}));
    testrun(ov_sip_ua_headers_ok(&headers));
    testrun(!ov_sip_ua_headers_ok(&(ov_sip_ua_headers){.count = 1}));
    testrun(!ov_sip_ua_headers_ok(
        &(ov_sip_ua_headers){.count = OV_SIP_UA_HEADERS_MAX + 1, .header = ok}));

    const char *names[] = {"Via",          "call-id",     "CSeq",
                           "Contact",      "From",        "To",
                           "Content-Type", "content-length",
                           "Route",        "Record-Route", "Max-Forwards",
                           "Allow",        "Require",     "Supported",
                           "Authorization", "WWW-Authenticate",
                           "User-Agent",   "Expires",     "s",
                           "",             "A B",         "A:B",
                           NULL};

    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        ov_sip_ua_header h = {names[i], "x"};
        testrun(!ov_sip_ua_headers_ok(&(ov_sip_ua_headers){1, &h}));
    }

    const char *values[] = {"a\r\nVia: x", "a\nb", "a\rb", NULL};
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        ov_sip_ua_header h = {"Subject", values[i]};
        testrun(!ov_sip_ua_headers_ok(&(ov_sip_ua_headers){1, &h}));
    }

    ov_sip_ua_header tab = {"Subject", "IA\tcall"};
    testrun(ov_sip_ua_headers_ok(&(ov_sip_ua_headers){1, &tab}));

    char big[OV_SIP_UA_HEADER_VALUE_MAX + 2] = {0};
    memset(big, 'a', OV_SIP_UA_HEADER_VALUE_MAX);
    ov_sip_ua_header longest = {"Subject", big};
    testrun(ov_sip_ua_headers_ok(&(ov_sip_ua_headers){1, &longest}));
    big[OV_SIP_UA_HEADER_VALUE_MAX] = 'a';
    testrun(!ov_sip_ua_headers_ok(&(ov_sip_ua_headers){1, &longest}));

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder ra = {0};
    ov_sip_ua_config cfg = script_ua_config(loop, "alice", &ra);
    strncpy(cfg.auth.user, "alice", sizeof(cfg.auth.user) - 1);
    // (the peer of the script is called by its address)
    strncpy(cfg.auth.challengers[0], "127.0.0.1",
            sizeof(cfg.auth.challengers[0]) - 1);
    strncpy(cfg.auth.password, "secret", sizeof(cfg.auth.password) - 1);
    ov_sip_ua *alice = ov_sip_ua_create(cfg);
    testrun(NULL != alice);

    /* 1. Headers which are not ok: no call */

    ov_sip_ua_header wrong = {"Call-ID", "x"};
    testrun(0 == ov_sip_ua_call_headers(alice, s.uri,
                                        &(ov_sip_ua_headers){1, &wrong}, NULL,
                                        none));
    testrun(0 == ov_sip_ua_calls(alice));

    /* 2. An INVITE with them, and the one with credentials */

    uint64_t id = ov_sip_ua_call_headers(alice, s.uri, &headers, NULL, none);
    testrun(0 != id);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 1));

    const ov_sip_message *inv = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(script_header_is(inv, "WG67-Version", "radio.02,radio.01"));
    testrun(script_header_is(inv, "Priority", "emergency"));
    testrun(script_header_is(inv, "Subject", "radio"));

    const uint8_t secret[] = "0123456789abcdef";
    char nonce[OV_SIP_AUTH_NONCE_SIZE] = {0};
    testrun(ov_sip_auth_nonce_create(secret, 16, 1000, nonce, sizeof(nonce)));
    char *challenge = ov_sip_auth_challenge_create(
        "r.test", nonce, NULL, OV_SIP_AUTH_SHA256, true, false, false);
    testrun(NULL != challenge);

    testrun(script_reply(&s, inv, 401, "t1", OV_SIP_WWW_AUTHENTICATE,
                         challenge, NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 2));
    inv = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(NULL != ov_sip_message_header(inv, OV_SIP_AUTHORIZATION));
    testrun(script_header_is(inv, "WG67-Version", "radio.02,radio.01"));
    testrun(script_header_is(inv, "Subject", "radio"));
    testrun(script_header_is(inv, "Priority", "emergency"));
    free(challenge);

    testrun(script_reply(&s, inv, 486, "t2", NULL));
    run_until(loop, cond_terminated, &ra, FLOW_DEADLINE_MS);
    testrun(486 == ra.terminated_code);

    /* 3. Calls to the user agent: the 2xx and the rejection with them */

    UaRecorder rb = {0};
    ov_sip_ua *bob = ov_sip_ua_create(script_ua_config(loop, "bob", &rb));
    testrun(NULL != bob);

    char bhost[OV_HOST_NAME_MAX] = {0};
    uint16_t bport = 0;
    testrun(ov_sip_ua_local(bob, OV_SIP_TRANSPORT_UDP, bhost, sizeof(bhost),
                            &bport));

    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKh1", "h1", "f1",
                        NULL, 1,
                        "WG67-Version: radio.01\r\nSubject: radio\r\n"));

    /* (an INVITE without Contact is answered by the user agent: 400) */
    testrun(NULL != script_wait_response(loop, &s, "z9hG4bKh1", "INVITE", 400));
    testrun(0 == rb.incoming_calls);

    char extra[256] = {0};
    snprintf(extra, sizeof(extra), "%sWG67-Version: radio.01\r\n",
             s.contact_line);

    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKh2", "h2", "f2",
                        NULL, 1, extra));
    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.incoming_calls);
    testrun(0 == strcmp("radio.01", rb.incoming_wg67));

    ov_sip_ua_header answer[] = {{"WG67-Version", "radio.01"}};
    testrun(!ov_sip_ua_call_answer_headers(
        bob, rb.incoming_id, &(ov_sip_ua_headers){1, &wrong}, NULL, none));
    testrun(ov_sip_ua_call_answer_headers(
        bob, rb.incoming_id, &(ov_sip_ua_headers){1, answer}, NULL, none));

    const ov_sip_message *r =
        script_wait_response(loop, &s, "z9hG4bKh2", "INVITE", 200);
    testrun(NULL != r);
    testrun(script_header_is(r, "WG67-Version", "radio.01"));
    testrun(ov_sip_ua_call_hangup(bob, rb.incoming_id));

    testrun(script_send(&s, bhost, bport, "INVITE", "z9hG4bKh3", "h3", "f3",
                        NULL, 1, s.contact_line));
    WAIT_WHILE(loop, rb.incoming_calls < 2);
    testrun(2 == rb.incoming_calls);
    testrun(0 == rb.incoming_wg67[0]);

    ov_sip_ua_header reason[] = {{"Warning", "399 bob \"no version\""}};
    testrun(!ov_sip_ua_call_reject_headers(
        bob, rb.incoming_id, 400, &(ov_sip_ua_headers){1, &wrong}));
    testrun(ov_sip_ua_call_reject_headers(
        bob, rb.incoming_id, 400, &(ov_sip_ua_headers){1, reason}));

    r = script_wait_response(loop, &s, "z9hG4bKh3", "INVITE", 400);
    testrun(NULL != r);
    testrun(script_header_is(r, "Warning", "399 bob \"no version\""));

    /* 4. A call to a name: the headers are kept during the lookup */

    UaRecorder rc = {0};
    ov_sip_ua *carol = create_udp_ua(loop, "carol", &rc, true);
    testrun(NULL != carol);

    char chost[OV_HOST_NAME_MAX] = {0};
    uint16_t cport = 0;
    testrun(ov_sip_ua_local(carol, OV_SIP_TRANSPORT_UDP, chost, sizeof(chost),
                            &cport));

    char uri[128] = {0};
    snprintf(uri, sizeof(uri), "sip:carol@localhost:%u", cport);

    ov_sip_ua_header version = {"WG67-Version", "phone.01"};
    id = ov_sip_ua_call_headers(alice, uri, &(ov_sip_ua_headers){1, &version},
                                NULL, none);
    testrun(0 != id);
    run_until(loop, cond_incoming, &rc, FLOW_DEADLINE_MS);
    testrun(1 == rc.incoming_calls);
    testrun(0 == strcmp("phone.01", rc.incoming_wg67));
    testrun(ov_sip_ua_call_reject(carol, rc.incoming_id, 486));
    run_ms(loop, 50);

    ov_sip_ua_free(carol);
    ov_sip_ua_free(bob);
    ov_sip_ua_free(alice);
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A peer of RFC 2543 on a plain socket: its From has no tag, its branch
 * no magic cookie. An ov_sip_transport would drop the responses to it,
 * as their From has no tag either. */

static int rfc2543_socket(uint16_t *port) {

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;

    struct sockaddr_in sa = {.sin_family = AF_INET,
                             .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof(sa);

    int flags = fcntl(fd, F_GETFL, 0);

    if ((0 != bind(fd, (struct sockaddr *)&sa, sizeof(sa))) ||
        (0 != getsockname(fd, (struct sockaddr *)&sa, &len)) ||
        (flags < 0) || (0 != fcntl(fd, F_SETFL, flags | O_NONBLOCK))) {
        close(fd);
        return -1;
    }

    *port = ntohs(sa.sin_port);
    return fd;
}

/*----------------------------------------------------------------------------*/

static bool rfc2543_send(int fd, uint16_t own, uint16_t port,
                         const char *method, const char *branch,
                         const char *to_tag, unsigned cseq,
                         const char *cseq_method) {

    char raw[1024] = {0};

    int bytes = snprintf(raw, sizeof(raw),
                         "%s sip:bob@127.0.0.1:%u SIP/2.0\r\n"
                         "Via: SIP/2.0/UDP 127.0.0.1:%u;branch=%s\r\n"
                         "From: <sip:old@example.test>\r\n"
                         "To: <sip:bob@example.test>%s%s\r\n"
                         "Call-ID: rfc2543@example.test\r\n"
                         "CSeq: %u %s\r\n"
                         "Contact: <sip:old@127.0.0.1:%u>\r\n"
                         "Content-Length: 0\r\n\r\n",
                         method, port, own, branch, to_tag ? ";tag=" : "",
                         to_tag ? to_tag : "", cseq, cseq_method, own);

    if ((bytes <= 0) || ((size_t)bytes >= sizeof(raw)))
        return false;

    struct sockaddr_in sa = {.sin_family = AF_INET,
                             .sin_port = htons(port),
                             .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};

    return bytes == sendto(fd, raw, (size_t)bytes, 0, (struct sockaddr *)&sa,
                           sizeof(sa));
}

/*----------------------------------------------------------------------------*/

/* Wait for a response with that status line start and that branch,
 * others (retransmissions) are skipped */
static ov_sip_message *rfc2543_response(ov_event_loop *loop, int fd,
                                        const char *status,
                                        const char *branch) {

    char buffer[4096] = {0};
    uint64_t start = now_usec();

    while ((now_usec() - start) < FLOW_DEADLINE_MS * 1000ULL) {

        ssize_t bytes = recv(fd, buffer, sizeof(buffer) - 1, 0);

        if (bytes <= 0) {
            loop->run(loop, 5 * 1000);
            continue;
        }

        buffer[bytes] = 0;

        if ((0 != strncmp(buffer, status, strlen(status))) ||
            !strstr(buffer, branch))
            continue;

        return ov_sip_parse_datagram((const uint8_t *)buffer, (size_t)bytes,
                                     (ov_sip_message_config){0});
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

static int test_ov_sip_ua_rfc2543_peer(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    UaRecorder rb = {0};
    ov_sip_ua *bob = ov_sip_ua_create(script_ua_config(loop, "bob", &rb));
    testrun(NULL != bob);

    char bhost[OV_HOST_NAME_MAX] = {0};
    uint16_t bport = 0;
    testrun(ov_sip_ua_local(bob, OV_SIP_TRANSPORT_UDP, bhost, sizeof(bhost),
                            &bport));

    uint16_t own = 0;
    int fd = rfc2543_socket(&own);
    testrun(fd >= 0);

    /* an INVITE without From tag is a call */

    testrun(rfc2543_send(fd, own, bport, "INVITE", "old1", NULL, 1, "INVITE"));
    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.incoming_calls);
    uint64_t call = rb.incoming_id;

    /* the same INVITE over another path is merged (8.2.2.2) */

    testrun(
        rfc2543_send(fd, own, bport, "INVITE", "old1m", NULL, 1, "INVITE"));
    ov_sip_message *r = rfc2543_response(loop, fd, "SIP/2.0 482 ", "old1m");
    testrun(NULL != r);
    r = ov_sip_message_free(r);
    testrun(1 == rb.incoming_calls);

    /* answered: the From of the response is the one of the request, the
     * To has the tag of the call */

    const char *sdp = "v=0\r\n";
    ov_memory_pointer body = {.start = (uint8_t *)sdp, .length = strlen(sdp)};

    testrun(ov_sip_ua_call_answer(bob, call, "application/sdp", body));
    r = rfc2543_response(loop, fd, "SIP/2.0 200 ", "old1");
    testrun(NULL != r);

    ov_sip_address from = {0};
    testrun(ov_sip_message_get_from(r, &from));
    testrun(NULL == ov_sip_params_get(&from.params, "tag"));

    char tag[64] = {0};
    testrun(script_tag(r, false, tag, sizeof(tag)));
    testrun(0 != tag[0]);
    r = ov_sip_message_free(r);

    /* ACK and BYE without From tag are of the dialog */

    testrun(rfc2543_send(fd, own, bport, "ACK", "old2", tag, 1, "ACK"));
    run_until(loop, cond_established, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.established_calls);
    testrun(call == rb.established_id);

    testrun(rfc2543_send(fd, own, bport, "BYE", "old3", tag, 2, "BYE"));
    r = rfc2543_response(loop, fd, "SIP/2.0 200 ", "old3");
    testrun(NULL != r);
    r = ov_sip_message_free(r);

    run_until(loop, cond_terminated, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.terminated_calls);
    testrun(call == rb.terminated_id);
    testrun(0 == ov_sip_ua_calls(bob));

    close(fd);
    testrun(NULL == ov_sip_ua_free(bob));
    fake_reset();
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

static bool cond_request(void *ctx) {
    return ((UaRecorder *)ctx)->request_calls > 0;
}
static bool cond_request_res(void *ctx) {
    return ((UaRecorder *)ctx)->request_res_calls > 0;
}

static ov_memory_pointer text_pointer(const char *text) {
    return (ov_memory_pointer){.start = (const uint8_t *)text,
                               .length = text ? strlen(text) : 0};
}

/* REFER, NOTIFY and INFO between two user agents, within a call */
static int test_ov_sip_ua_call_request(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    UaRecorder ra = {0}, rb = {0};

    ov_sip_ua_config ca = script_ua_config(loop, "alice", &ra);
    ov_sip_ua_config cb = script_ua_config(loop, "bob", &rb);
    ca.callbacks.request = rec_request;
    ca.callbacks.request_result = rec_request_result;
    cb.callbacks.request = rec_request;
    cb.callbacks.request_result = rec_request_result;

    ov_sip_ua *alice = ov_sip_ua_create(ca);
    ov_sip_ua *bob = ov_sip_ua_create(cb);
    testrun(alice && bob);

    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;
    testrun(ov_sip_ua_local(bob, OV_SIP_TRANSPORT_UDP, host, sizeof(host),
                            &port));

    char uri[128] = {0};
    snprintf(uri, sizeof(uri), "sip:bob@%s:%u", host, port);

    ov_sip_ua_header refer_to[] = {{"Refer-To", "<sip:20@example.test>"}};
    ov_sip_ua_headers refer = {.count = 1, .header = refer_to};

    /* Without a call */

    testrun(0 == ov_sip_ua_call_request(NULL, 1, "INFO", NULL, NULL,
                                        (ov_memory_pointer){0}));
    testrun(0 == ov_sip_ua_call_request(alice, 1, "INFO", NULL, NULL,
                                        (ov_memory_pointer){0}));
    testrun(NULL == ov_sip_ua_call_dialog(alice, 1));
    testrun(NULL == ov_sip_ua_call_dialog(NULL, 1));

    uint64_t call_a = ov_sip_ua_call(alice, uri, NULL, (ov_memory_pointer){0});
    testrun(0 != call_a);
    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    uint64_t call_b = rb.incoming_id;
    testrun(0 != call_b);

    /* not established yet */
    testrun(0 == ov_sip_ua_call_request(alice, call_a, "INFO", NULL, NULL,
                                        (ov_memory_pointer){0}));
    testrun(NULL == ov_sip_ua_call_dialog(alice, call_a));

    testrun(ov_sip_ua_call_answer(bob, call_b, NULL, (ov_memory_pointer){0}));
    run_until(loop, cond_established, &ra, FLOW_DEADLINE_MS);
    run_until(loop, cond_established, &rb, FLOW_DEADLINE_MS);
    testrun(1 == ra.established_calls);
    testrun(1 == rb.established_calls);

    /* The dialog, as for Replaces */

    const ov_sip_dialog *da = ov_sip_ua_call_dialog(alice, call_a);
    const ov_sip_dialog *db = ov_sip_ua_call_dialog(bob, call_b);
    testrun(da && db);
    testrun(0 == strcmp(da->call_id, db->call_id));
    testrun(0 == strcmp(da->local_tag, db->remote_tag));
    testrun(0 == strcmp(da->remote_tag, db->local_tag));

    /* Not a method of an extension, headers of the user agent, a body
     * without a type */

    testrun(0 == ov_sip_ua_call_request(alice, call_a, "INVITE", NULL, NULL,
                                        (ov_memory_pointer){0}));
    testrun(0 == ov_sip_ua_call_request(alice, call_a, "SUBSCRIBE", NULL,
                                        NULL, (ov_memory_pointer){0}));
    testrun(0 == ov_sip_ua_call_request(alice, call_a, NULL, NULL, NULL,
                                        (ov_memory_pointer){0}));
    ov_sip_ua_header bad_h[] = {{"Contact", "<sip:x@y>"}};
    ov_sip_ua_headers bad = {.count = 1, .header = bad_h};
    testrun(0 == ov_sip_ua_call_request(alice, call_a, "REFER", &bad, NULL,
                                        (ov_memory_pointer){0}));
    testrun(0 == ov_sip_ua_call_request(alice, call_a, "INFO", NULL, NULL,
                                        text_pointer("Signal=5\r\n")));

    /* REFER: Bob accepts it with 202 */

    rb.request_answer = 202;
    uint64_t id = ov_sip_ua_call_request(alice, call_a, OV_SIP_METHOD_REFER,
                                         &refer, NULL, (ov_memory_pointer){0});
    testrun(0 != id);

    run_until(loop, cond_request, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.request_calls);
    testrun(call_b == rb.request_call);
    testrun(0 == strcmp("REFER", rb.request_method));
    testrun(0 == strcmp("<sip:20@example.test>", rb.request_header));

    run_until(loop, cond_request_res, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.request_res_calls);
    testrun(call_a == ra.request_res_call);
    testrun(id == ra.request_res_id);
    testrun(202 == ra.request_res_code);

    /* NOTIFY of the REFER back to Alice, with a sipfrag */

    ov_sip_ua_header notify_h[] = {
        {"Event", "refer"},
        {"Subscription-State", "terminated;reason=noresource"}};
    ov_sip_ua_headers notify = {.count = 2, .header = notify_h};

    rb.request_res_calls = 0;
    id = ov_sip_ua_call_request(bob, call_b, OV_SIP_METHOD_NOTIFY, &notify,
                                "message/sipfrag;version=2.0",
                                text_pointer("SIP/2.0 200 OK\r\n"));
    testrun(0 != id);

    run_until(loop, cond_request, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.request_calls);
    testrun(call_a == ra.request_call);
    testrun(0 == strcmp("NOTIFY", ra.request_method));
    testrun(0 == strcmp("refer", ra.request_header));
    testrun(0 == strcmp("SIP/2.0 200 OK\r\n", ra.request_body));

    run_until(loop, cond_request_res, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.request_res_calls);
    testrun(id == rb.request_res_id);
    testrun(200 == rb.request_res_code);

    /* INFO which Bob refuses: the call goes on. Two at the same time. */

    rb.request_calls = 0;
    rb.request_answer = 415;
    ra.request_res_calls = 0;

    uint64_t one = ov_sip_ua_call_request(
        alice, call_a, OV_SIP_METHOD_INFO, NULL, "application/dtmf-relay",
        text_pointer("Signal=5\r\nDuration=160\r\n"));
    uint64_t two = ov_sip_ua_call_request(
        alice, call_a, OV_SIP_METHOD_INFO, NULL, "application/dtmf-relay",
        text_pointer("Signal=6\r\nDuration=160\r\n"));
    testrun((0 != one) && (0 != two) && (one != two));

    WAIT_WHILE(loop, ra.request_res_calls < 2);

    testrun(2 == ra.request_res_calls);
    testrun(415 == ra.request_res_code);
    testrun(2 == rb.request_calls);
    testrun(0 == strcmp("INFO", rb.request_method));
    testrun(0 == ra.terminated_calls);
    testrun(0 == rb.terminated_calls);

    /* A callback which returns something else than a final code: 500 */

    rb.request_answer = 99;
    ra.request_res_calls = 0;
    testrun(0 != ov_sip_ua_call_request(alice, call_a, OV_SIP_METHOD_MESSAGE,
                                        NULL, "text/plain",
                                        text_pointer("hello")));
    run_until(loop, cond_request_res, &ra, FLOW_DEADLINE_MS);
    testrun(500 == ra.request_res_code);

    /* 481: the call is over for Alice, Bob gets the BYE */

    rb.request_answer = 481;
    ra.request_res_calls = 0;
    testrun(0 != ov_sip_ua_call_request(alice, call_a, OV_SIP_METHOD_INFO,
                                        NULL, NULL, (ov_memory_pointer){0}));

    run_until(loop, cond_terminated, &ra, FLOW_DEADLINE_MS);
    run_until(loop, cond_terminated, &rb, FLOW_DEADLINE_MS);
    testrun(1 == ra.terminated_calls);
    testrun(481 == ra.terminated_code);
    testrun(0 == ra.request_res_calls);
    testrun(1 == rb.terminated_calls);
    testrun(0 == rb.terminated_code);

    run_until(loop, cond_no_calls, alice, FLOW_DEADLINE_MS);
    testrun(0 == ov_sip_ua_calls(alice));
    testrun(0 == ov_sip_ua_calls(bob));

    ov_sip_ua_free(bob);
    ov_sip_ua_free(alice);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Requests of extensions received: outside of a dialog (message waiting),
 * within one nobody knows, and without callbacks.request */
static int test_ov_sip_ua_requests_of_extensions_received(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder rb = {0};
    ov_sip_ua_config cfg = script_ua_config(loop, "bob", &rb);
    cfg.callbacks.request = rec_request;
    cfg.callbacks.request_result = rec_request_result;

    ov_sip_ua *bob = ov_sip_ua_create(cfg);
    testrun(NULL != bob);
    rb.ua = bob;

    // only within the callback
    testrun(NULL == ov_sip_ua_request_source(NULL));
    testrun(NULL == ov_sip_ua_request_source(bob));

    char bhost[OV_HOST_NAME_MAX] = {0};
    uint16_t bport = 0;
    testrun(ov_sip_ua_local(bob, OV_SIP_TRANSPORT_UDP, bhost, sizeof(bhost),
                            &bport));

    /* NOTIFY of message waiting, without a subscription */

    testrun(script_send(&s, bhost, bport, "NOTIFY", "z9hG4bKn1", "n1", "f1",
                        NULL, 1,
                        "Event: message-summary\r\n"
                        "Subscription-State: active\r\n"));
    const ov_sip_message *r =
        script_wait_response(loop, &s, "z9hG4bKn1", "NOTIFY", 200);
    testrun(NULL != r);
    testrun(1 == rb.request_calls);
    testrun(0 == rb.request_call);
    testrun(0 == strcmp("NOTIFY", rb.request_method));
    testrun(0 == strcmp("message-summary", rb.request_header));

    // the sender of a request outside of any dialog is known
    testrun(rb.request_has_source);
    testrun(OV_SIP_TRANSPORT_UDP == rb.request_source.transport);
    testrun(s.port == rb.request_source.port);
    testrun(0 == strcmp(s.host, rb.request_source.host));
    testrun(NULL == ov_sip_ua_request_source(bob));

    /* the answer of the application */

    rb.request_answer = 489;
    testrun(script_send(&s, bhost, bport, "NOTIFY", "z9hG4bKn2", "n2", "f1",
                        NULL, 1, "Event: foo\r\n"));
    testrun(NULL != script_wait_response(loop, &s, "z9hG4bKn2", "NOTIFY", 489));
    testrun(2 == rb.request_calls);

    /* within a dialog nobody knows: no callback */

    testrun(script_send(&s, bhost, bport, "REFER", "z9hG4bKr1", "r1", "f1",
                        "nope", 1, "Refer-To: <sip:20@example.test>\r\n"));
    testrun(NULL != script_wait_response(loop, &s, "z9hG4bKr1", "REFER", 481));
    testrun(2 == rb.request_calls);

    /* Allow of OPTIONS has them */

    testrun(script_send(&s, bhost, bport, "OPTIONS", "z9hG4bKo1", "o1", "f1",
                        NULL, 1, NULL));
    r = script_wait_response(loop, &s, "z9hG4bKo1", "OPTIONS", 200);
    testrun(NULL != r);
    testrun(script_header_is(r, OV_SIP_ALLOW, OV_SIP_UA_ALLOW_REQUESTS));

    /* ... and the INVITE of a call */

    rb.request_answer = 0;
    uint64_t call = script_establish(loop, bob, &s, "t1");
    testrun(0 != call);
    testrun(script_header_is(script_last(&s, OV_SIP_METHOD_INVITE),
                             OV_SIP_ALLOW, OV_SIP_UA_ALLOW_REQUESTS));

    /* An INFO of Bob which gets no answer: 408 ends the call */

    testrun(0 != ov_sip_ua_call_request(bob, call, OV_SIP_METHOD_INFO, NULL,
                                        NULL, (ov_memory_pointer){0}));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INFO, 1));
    run_until(loop, cond_terminated, &rb, FLOW_DEADLINE_MS); // Timer F: 64*T1
    testrun(1 == rb.terminated_calls);
    testrun(408 == rb.terminated_code);
    testrun(0 == rb.request_res_calls);
    testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, 1));

    ov_sip_ua_free(bob);

    /* Without the callback: 405, and Allow without them */

    UaRecorder rc = {0};
    ov_sip_ua *carol = ov_sip_ua_create(script_ua_config(loop, "carol", &rc));
    testrun(NULL != carol);
    testrun(ov_sip_ua_local(carol, OV_SIP_TRANSPORT_UDP, bhost, sizeof(bhost),
                            &bport));

    testrun(script_send(&s, bhost, bport, "INFO", "z9hG4bKi1", "i1", "f1",
                        NULL, 1, NULL));
    r = script_wait_response(loop, &s, "z9hG4bKi1", "INFO", 405);
    testrun(NULL != r);
    testrun(script_header_is(r, OV_SIP_ALLOW, OV_SIP_UA_ALLOW));

    ov_sip_ua_free(carol);
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A request as it is sent (for the functions of challengers) */
static ov_sip_message *challenge_request(const char *uri, const char *route) {

    char raw[1024] = {0};

    int bytes = snprintf(raw, sizeof(raw),
                         "INVITE %s SIP/2.0\r\n"
                         "Via: SIP/2.0/UDP 127.0.0.1;branch=z9hG4bKc\r\n"
                         "%s%s%s"
                         "From: <sip:alice@example.test>;tag=1\r\n"
                         "To: <sip:bob@example.test>\r\n"
                         "Call-ID: c\r\n"
                         "CSeq: 1 INVITE\r\n"
                         "Max-Forwards: 70\r\n"
                         "Content-Length: 0\r\n\r\n",
                         uri, route ? "Route: " : "", route ? route : "",
                         route ? "\r\n" : "");

    if ((bytes <= 0) || ((size_t)bytes >= sizeof(raw)))
        return NULL;

    return ov_sip_parse_datagram((const uint8_t *)raw, (size_t)bytes,
                                 (ov_sip_message_config){0});
}

static bool challenger_of(const ov_sip_ua *ua, const char *uri,
                          const char *route, const char *address) {

    ov_sip_peer peer = {.transport = OV_SIP_TRANSPORT_UDP, .port = 5060};
    snprintf(peer.host, sizeof(peer.host), "%s", address);

    ov_sip_message *msg = challenge_request(uri, route);
    bool ok = msg && challenger_ok(ua, msg, &peer);
    ov_sip_message_free(msg);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* A 401 / 407 is answered for the hosts this side logs in at only: the
 * domain, a registrar, auth.challengers, and the addresses they were
 * resolved to */
static int test_ov_sip_ua_auth_challengers(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    UaRecorder ra = {0};
    ov_sip_ua_config cfg = script_ua_config(loop, "alice", &ra);
    strncpy(cfg.domain, "Example.TEST", sizeof(cfg.domain) - 1);
    strncpy(cfg.auth.user, "alice-auth", sizeof(cfg.auth.user) - 1);
    strncpy(cfg.auth.password, "pw", sizeof(cfg.auth.password) - 1);
    strncpy(cfg.auth.challengers[1], "proxy.test",
            sizeof(cfg.auth.challengers[1]) - 1);
    strncpy(cfg.auth.challengers[2], "[2001:db8::1]",
            sizeof(cfg.auth.challengers[2]) - 1);

    ov_sip_ua *ua = ov_sip_ua_create(cfg);
    testrun(ua);

    // the domain (any case), the configured ones
    testrun(challenger_of(ua, "sip:bob@example.test", NULL, "192.0.2.1"));
    testrun(challenger_of(ua, "sip:bob@proxy.TEST:5070", NULL, "192.0.2.1"));
    testrun(challenger_of(ua, "sip:bob@[2001:db8::1]", NULL, "2001:db8::1"));
    testrun(challenger_of(ua, "sip:bob@192.0.2.1", NULL, "2001:db8::1"));

    // any other host is none, whatever the realm
    testrun(!challenger_of(ua, "sip:bob@evil.test", NULL, "192.0.2.66"));
    testrun(!challenger_of(ua, "sip:bob@example.test.evil", NULL,
                           "192.0.2.66"));
    testrun(!challenger_of(ua, "sip:bob@192.0.2.66", NULL, "192.0.2.66"));

    // a loose router is the next hop, a strict one is the request URI
    testrun(!challenger_of(ua, "sip:bob@example.test", "<sip:evil.test;lr>",
                           "192.0.2.66"));
    testrun(challenger_of(ua, "sip:bob@evil.test", "<sip:proxy.test;lr>",
                          "192.0.2.66"));
    testrun(challenger_of(ua, "sip:proxy.test", "<sip:bob@evil.test>",
                          "192.0.2.66"));

    // the address a challenger was sent to is one as well (a request within
    // the dialog goes to the Contact), not the one of another host
    ov_sip_peer peer = {.transport = OV_SIP_TRANSPORT_UDP,
                        .host = "192.0.2.7",
                        .port = 5060};
    ov_sip_message *msg = challenge_request("sip:bob@evil.test", NULL);
    testrun(msg);
    challenger_note(ua, msg, &peer);
    ov_sip_message_free(msg);
    testrun(!challenger_of(ua, "sip:bob@192.0.2.7", NULL, "192.0.2.7"));

    msg = challenge_request("sip:bob@proxy.test", NULL);
    testrun(msg);
    challenger_note(ua, msg, &peer);
    ov_sip_message_free(msg);
    testrun(challenger_of(ua, "sip:bob@192.0.2.7", NULL, "192.0.2.7"));

    // the oldest address goes first
    for (size_t i = 0; i < IMPL_CHALLENGER_ADDRESSES; i++) {
        msg = challenge_request("sip:bob@proxy.test", NULL);
        testrun(msg);
        snprintf(peer.host, sizeof(peer.host), "198.51.100.%zu", i + 1);
        challenger_note(ua, msg, &peer);
        ov_sip_message_free(msg);
    }

    testrun(!challenger_of(ua, "sip:bob@192.0.2.7", NULL, "192.0.2.7"));
    testrun(challenger_of(ua, "sip:bob@198.51.100.1", NULL, "198.51.100.1"));

    /* A request to the domain with a multicast maddr (e.g. to the Contact
     * of a peer) goes to the group: whoever answers there is none */

    testrun(!challenger_of(ua, "sip:bob@example.test;maddr=239.1.2.3", NULL,
                           "239.1.2.3"));
    testrun(!challenger_of(ua, "sip:bob@proxy.test;maddr=[ff0e::1]", NULL,
                           "ff0e::1"));
    testrun(!challenger_of(ua, "sip:bob@evil.test",
                           "<sip:proxy.test;lr;maddr=239.1.2.3>",
                           "239.1.2.3"));

    // a unicast maddr is not used for sending: the host is the one
    testrun(challenger_of(ua, "sip:bob@example.test;maddr=192.0.2.99", NULL,
                          "192.0.2.1"));

    // and the group is not noted as an address of a challenger
    msg = challenge_request("sip:bob@example.test", NULL);
    testrun(msg);
    snprintf(peer.host, sizeof(peer.host), "%s", "239.1.2.3");
    challenger_note(ua, msg, &peer);
    ov_sip_message_free(msg);
    for (size_t i = 0; i < IMPL_CHALLENGER_ADDRESSES; i++)
        testrun(0 != strcmp("239.1.2.3", ua->challenger_address[i]));

    msg = challenge_request("sip:bob@example.test;maddr=239.1.2.4", NULL);
    testrun(msg);
    snprintf(peer.host, sizeof(peer.host), "%s", "198.51.100.200");
    challenger_note(ua, msg, &peer);
    ov_sip_message_free(msg);
    testrun(!challenger_of(ua, "sip:bob@198.51.100.200", NULL,
                           "198.51.100.200"));
    ov_sip_ua_free(ua);

    // "*": any host
    memset(cfg.auth.challengers, 0, sizeof(cfg.auth.challengers));
    strncpy(cfg.auth.challengers[7], "*", sizeof(cfg.auth.challengers[7]) - 1);
    ua = ov_sip_ua_create(cfg);
    testrun(ua);
    testrun(challenger_of(ua, "sip:bob@evil.test", NULL, "192.0.2.66"));

    // a multicast group is none, not even with "*"
    testrun(!challenger_of(ua, "sip:bob@239.1.2.3", NULL, "239.1.2.3"));
    testrun(!challenger_of(ua, "sip:bob@[ff02::1]", NULL, "ff02::1"));
    ov_sip_ua_free(ua);

    /* Calls: a 407 of a host which is called is final, unless it is a
     * registrar (or one of the others) */

    memset(cfg.auth.challengers, 0, sizeof(cfg.auth.challengers));
    ua = ov_sip_ua_create(cfg);
    testrun(ua);

    Script s = {0};
    testrun(script_create(loop, &s));

    char *challenge = ov_sip_auth_challenge_create(
        "example.test", "0123", NULL, OV_SIP_AUTH_SHA256, true, false, false);
    testrun(challenge);

    testrun(ov_sip_ua_call(ua, s.uri, NULL, (ov_memory_pointer){0}));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 1));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 407, "p",
                         OV_SIP_PROXY_AUTHENTICATE, challenge, NULL));
    run_until(loop, cond_terminated, &ra, FLOW_DEADLINE_MS);
    testrun(1 == ra.terminated_calls);
    testrun(407 == ra.terminated_code);
    run_ms(loop, 30);
    testrun(1 == script_count(&s, OV_SIP_METHOD_INVITE));

    // registered there: it may ask
    char registrar[128] = {0};
    snprintf(registrar, sizeof(registrar), "sip:%s:%u", s.host, s.port);
    testrun(ov_sip_ua_register(ua, registrar, 60));

    testrun(ov_sip_ua_call(ua, s.uri, NULL, (ov_memory_pointer){0}));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 2));
    testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 407, "p",
                         OV_SIP_PROXY_AUTHENTICATE, challenge, NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 3));
    testrun(ov_sip_message_header(script_last(&s, OV_SIP_METHOD_INVITE),
                                  OV_SIP_PROXY_AUTHORIZATION));

    free(challenge);
    ov_sip_ua_free(ua);
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The From of an outgoing call: of the configuration, or one of its own */
static int test_ov_sip_ua_call_from(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder ra = {0};
    ov_sip_ua_config cfg = script_ua_config(loop, "gateway", &ra);
    strncpy(cfg.display, "Gateway", sizeof(cfg.display) - 1);
    strncpy(cfg.auth.user, "gw-auth", sizeof(cfg.auth.user) - 1);
    strncpy(cfg.auth.password, "pw", sizeof(cfg.auth.password) - 1);
    strncpy(cfg.auth.challengers[0], "127.0.0.1",
            sizeof(cfg.auth.challengers[0]) - 1);
    ov_sip_ua *ua = ov_sip_ua_create(cfg);
    testrun(ua);

    const ov_memory_pointer none = {0};

    // not valid: refused
    ov_sip_ua_from bad = {.user = "a b"};
    testrun(0 == ov_sip_ua_call_from(ua, s.uri, &bad, NULL, NULL, none));
    bad = (ov_sip_ua_from){.user = "a@b"};
    testrun(0 == ov_sip_ua_call_from(ua, s.uri, &bad, NULL, NULL, none));
    bad = (ov_sip_ua_from){.user = "a:b"};
    testrun(0 == ov_sip_ua_call_from(ua, s.uri, &bad, NULL, NULL, none));
    bad = (ov_sip_ua_from){.display = "a\"b"};
    testrun(0 == ov_sip_ua_call_from(ua, s.uri, &bad, NULL, NULL, none));
    char longer[OV_SIP_UA_NAME_MAX + 1] = {0};
    memset(longer, 'a', OV_SIP_UA_NAME_MAX);
    bad = (ov_sip_ua_from){.user = longer};
    testrun(0 == ov_sip_ua_call_from(ua, s.uri, &bad, NULL, NULL, none));
    testrun(0 == script_count(&s, OV_SIP_METHOD_INVITE));

    // none, empty: the one of the configuration
    ov_sip_ua_from empty = {.user = "", .display = ""};
    testrun(ov_sip_ua_call_from(ua, s.uri, &empty, NULL, NULL, none));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 1));
    testrun(script_header_starts(script_last(&s, OV_SIP_METHOD_INVITE),
                                 OV_SIP_FROM,
                                 "\"Gateway\" <sip:gateway@example.test>"));

    // the user only: the display of the configuration
    ov_sip_ua_from user = {.user = "loop%201"};
    testrun(ov_sip_ua_call_from(ua, s.uri, &user, NULL, NULL, none));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 2));
    testrun(script_header_starts(script_last(&s, OV_SIP_METHOD_INVITE),
                                 OV_SIP_FROM,
                                 "\"Gateway\" <sip:loop%201@example.test>"));

    // both, and the same once more with credentials
    ov_sip_ua_from both = {.user = "1234", .display = "Loop 1"};
    testrun(ov_sip_ua_call_from(ua, s.uri, &both, NULL, NULL, none));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 3));
    const ov_sip_message *invite = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(script_header_starts(invite, OV_SIP_FROM,
                                 "\"Loop 1\" <sip:1234@example.test>"));

    char *challenge = ov_sip_auth_challenge_create(
        "r.test", "0123", NULL, OV_SIP_AUTH_SHA256, true, false, false);
    testrun(challenge);
    testrun(script_reply(&s, invite, 407, "p", OV_SIP_PROXY_AUTHENTICATE,
                         challenge, NULL));
    testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, 4));
    invite = script_last(&s, OV_SIP_METHOD_INVITE);
    testrun(script_header_starts(invite, OV_SIP_FROM,
                                 "\"Loop 1\" <sip:1234@example.test>"));

    // the login is the one of the configuration
    const ov_sip_header *h =
        ov_sip_message_header(invite, OV_SIP_PROXY_AUTHORIZATION);
    ov_sip_auth_credentials creds = {0};
    testrun(h && ov_sip_auth_credentials_parse(h->value, &creds));
    testrun(ov_sip_pointer_equals(creds.username, "gw-auth"));

    free(challenge);
    ov_sip_ua_free(ua);
    script_free(&s);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

/* A 2xx for a re-INVITE whose Contact is a name: its result is told once the
 * ACK is sent. Nothing there: the BYE goes to the former target. A hang-up
 * during the lookup waits for it. */
static int check_reinvite_ack_lookup(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    const ov_memory_pointer none = {0};

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder ra = {0};
    ov_sip_ua *alice = ov_sip_ua_create(script_ua_config(loop, "alice", &ra));
    testrun(NULL != alice);

    // lookup succeeds or not, hung up while it is under way or not
    for (int round = 0; round < 4; round++) {

        const bool found = (0 == round % 2);
        const bool hangup = (round >= 2);

        ra = (UaRecorder){0};
        size_t invites = script_count(&s, OV_SIP_METHOD_INVITE);
        size_t byes = script_count(&s, OV_SIP_METHOD_BYE);

        char tag[16] = {0};
        snprintf(tag, sizeof(tag), "rl%i", round);
        uint64_t id = script_establish(loop, alice, &s, tag);
        testrun(0 != id);
        size_t acks = script_count(&s, OV_SIP_METHOD_ACK);

        testrun(ov_sip_ua_call_reinvite(alice, id, NULL, none));
        testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, invites + 2));

        fake_reset();
        fake.hold = true;
        testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 200,
                             NULL, OV_SIP_CONTACT,
                             "<sip:moved@gone.test:5999>", NULL));
        WAIT_WHILE(loop, 0 == fake.count);
        testrun(1 == fake.count);

        // neither told nor open for another one yet
        testrun(0 == ra.reinvite_res_calls);
        testrun(!ov_sip_ua_call_reinvite(alice, id, NULL, none));

        if (hangup) {
            testrun(ov_sip_ua_call_hangup(alice, id));
            testrun(1 == fake.count);
            testrun(1 == ov_sip_ua_calls(alice));
        }

        testrun(fake_answer(0, found ? s.host : NULL, found ? s.port : 0));

        // the hang-up is no news for the application
        testrun((found && !hangup ? 1 : 0) == ra.reinvite_res_calls);
        testrun((!found && !hangup ? 1 : 0) == ra.terminated_calls);

        if (found) {

            testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, acks + 1));

            if (!hangup) {
                testrun(200 == ra.reinvite_res_code);
                testrun(ov_sip_ua_call_hangup(alice, id));
            }

            // the name is the target from now on
            testrun(2 == fake.count);
            testrun(fake_answer(1, s.host, s.port));

        } else if (!hangup) {

            testrun(503 == ra.terminated_code);
        }

        testrun(script_bye_ends(loop, &s, alice, byes + 1));
        testrun(acks + (found ? 1 : 0) == script_count(&s, OV_SIP_METHOD_ACK));
        fake_reset();
    }

    /* The first 2xx: hung up while its ACK waits for the lookup. The BYE was
     * lost with the call if the lookup failed. */
    for (int found = 0; found < 2; found++) {

        ra = (UaRecorder){0};
        size_t invites = script_count(&s, OV_SIP_METHOD_INVITE);
        size_t byes = script_count(&s, OV_SIP_METHOD_BYE);
        size_t acks = script_count(&s, OV_SIP_METHOD_ACK);

        fake.hold = true;
        uint64_t id = ov_sip_ua_call(alice, s.uri, NULL, none);
        testrun(0 != id);
        testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, invites + 1));
        testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 200,
                             found ? "hl1" : "hl0", OV_SIP_CONTACT,
                             "<sip:moved@gone.test:5999>", NULL));
        WAIT_WHILE(loop, 0 == fake.count);
        testrun(ov_sip_ua_call_hangup(alice, id));
        testrun(1 == fake.count);

        testrun(fake_answer(0, found ? s.host : NULL, found ? s.port : 0));

        if (found) {
            testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, acks + 1));
            testrun(2 == fake.count);
            testrun(fake_answer(1, s.host, s.port));
        }

        testrun(script_bye_ends(loop, &s, alice, byes + 1));
        testrun(acks + (found ? 1 : 0) == script_count(&s, OV_SIP_METHOD_ACK));
        testrun(0 == ra.terminated_calls);
        fake_reset();
    }

    testrun(NULL == ov_sip_ua_free(alice));
    script_free(&s);
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A 407 for a re-INVITE or a request which arrives after the hang-up: nothing
 * is sent again, the BYE is the last request of the dialog */
static int check_no_retry_after_hangup(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    const ov_memory_pointer none = {0};

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder ra = {0};
    ov_sip_ua_config cfg = script_ua_config(loop, "alice", &ra);
    snprintf(cfg.auth.user, sizeof(cfg.auth.user), "alice-auth");
    snprintf(cfg.auth.password, sizeof(cfg.auth.password), "pw");
    snprintf(cfg.auth.challengers[0], sizeof(cfg.auth.challengers[0]),
             "127.0.0.1");
    char *challenge =
        ov_sip_auth_challenge_create("r.test", "0123456789abcdef", NULL,
                                     OV_SIP_AUTH_SHA256, true, false, false);
    testrun(challenge);

    // re-INVITE or INFO, the BYE answered before the 407 or not
    for (int round = 0; round < 4; round++) {

        const bool gone = (0 != round % 2);
        const char *method = (round < 2) ? OV_SIP_METHOD_INVITE : "INFO";

        ov_sip_ua *alice = ov_sip_ua_create(cfg);
        testrun(NULL != alice);

        char tag[16] = {0};
        snprintf(tag, sizeof(tag), "nr%i", round);
        size_t byes = script_count(&s, OV_SIP_METHOD_BYE);
        uint64_t id = script_establish(loop, alice, &s, tag);
        testrun(0 != id);

        size_t before = script_count(&s, method);
        testrun((round < 2) ? ov_sip_ua_call_reinvite(alice, id, NULL, none)
                            : (0 != ov_sip_ua_call_request(alice, id, "INFO",
                                                           NULL, NULL, none)));
        testrun(script_wait(loop, &s, method, before + 1));
        const ov_sip_message *request = script_last(&s, method);

        testrun(ov_sip_ua_call_hangup(alice, id));
        testrun(script_wait(loop, &s, OV_SIP_METHOD_BYE, byes + 1));

        if (gone)
            testrun(script_bye_ends(loop, &s, alice, byes + 1));

        testrun(alice->pending);
        testrun(script_reply(&s, request, 407, NULL, OV_SIP_PROXY_AUTHENTICATE,
                             challenge, NULL));

        // the 407 is there once nobody waits for the response any more
        if (gone)
            WAIT_WHILE(loop, alice->pending);
        else
            WAIT_WHILE(loop, alice->pending && alice->pending->next);

        testrun(!alice->pending || !alice->pending->next);
        testrun(!gone || !alice->pending);
        run_ms(loop, 50);
        testrun(before + 1 == script_count(&s, method));

        testrun(NULL == ov_sip_ua_free(alice));
    }

    free(challenge);
    script_free(&s);
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A re-INVITE of the other side which is not answered yet when this side ends
 * the call by itself: 487, it waited for 180 s */
static int check_open_reinvite_ended(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder rb = {0};
    ov_sip_ua *bob = ov_sip_ua_create(script_ua_config(loop, "bob", &rb));
    testrun(NULL != bob);

    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;
    char tag[128] = {0};
    testrun(ov_sip_ua_local(bob, OV_SIP_TRANSPORT_UDP, host, sizeof(host),
                            &port));

    testrun(script_send(&s, host, port, "INVITE", "z9hG4bKoe1", "oe1", "f1",
                        NULL, 1, s.contact_line));
    run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
    testrun(ov_sip_ua_call_answer(bob, rb.incoming_id, NULL,
                                  (ov_memory_pointer){0}));
    const ov_sip_message *response =
        script_wait_response(loop, &s, "z9hG4bKoe1", "INVITE", 200);
    testrun(response && script_tag(response, false, tag, sizeof(tag)));
    testrun(script_send(&s, host, port, "ACK", "z9hG4bKoe2", "oe1", "f1", tag,
                        1, NULL));
    run_until(loop, cond_established, &rb, FLOW_DEADLINE_MS);

    testrun(0 != ov_sip_ua_call_request(bob, rb.incoming_id, "INFO", NULL, NULL,
                                        (ov_memory_pointer){0}));
    testrun(script_wait(loop, &s, "INFO", 1));
    testrun(script_send(&s, host, port, "INVITE", "z9hG4bKoe3", "oe1", "f1",
                        tag, 2, s.contact_line));
    run_until(loop, cond_reinvite, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.reinvite_calls);

    // the dialog is gone at the other side
    testrun(script_reply(&s, script_last(&s, "INFO"), 481, NULL, NULL));
    run_until(loop, cond_terminated, &rb, FLOW_DEADLINE_MS);
    testrun(1 == rb.terminated_calls);
    testrun(481 == rb.terminated_code);
    testrun(script_wait_response(loop, &s, "z9hG4bKoe3", "INVITE", 487));
    testrun(script_bye_ends(loop, &s, bob, 1));

    testrun(NULL == ov_sip_ua_free(bob));
    script_free(&s);
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/* The loop has no timer for a while: for the next ones asked for (refuse), or
 * for none at all (none) */
static struct {

    uint32_t (*set)(ov_event_loop *, uint64_t, void *,
                    bool (*)(uint32_t, void *));
    bool none;
    size_t refuse;
    size_t refused;

} gate;

static uint32_t gate_set(ov_event_loop *l, uint64_t usec, void *data,
                         bool (*callback)(uint32_t, void *)) {

    if (gate.none || (0 < gate.refuse)) {

        if (0 < gate.refuse)
            gate.refuse--;
        gate.refused++;
        return OV_TIMER_INVALID;
    }

    return gate.set(l, usec, data, callback);
}

static void gate_open(ov_event_loop *l) {

    memset(&gate, 0, sizeof(gate));
    gate.set = l->timer.set;
    l->timer.set = gate_set;
}

static void gate_close(ov_event_loop *l) { l->timer.set = gate.set; }

/*----------------------------------------------------------------------------*/

static bool registered(void *ctx) {

    const UaRecorder *r = ctx;
    return (200 == r->reg_code) && (2 == r->reg_expires);
}

static int check_registration_without_timer(void) {

    /* 0: one timer is refused, the spare one stands in for it
     * 1: there is none until some event, before the binding expired
     * 2: ... after it expired
     * 3: ... and there is none for the event itself */
    for (int round = 0; round < 4; round++) {

        ov_event_loop *loop =
            ov_event_loop_default(ov_event_loop_config_default());
        testrun(NULL != loop);

        Script s = {0};
        testrun(script_create(loop, &s));

        UaRecorder ra = {0};
        ov_sip_ua *alice =
            ov_sip_ua_create(script_ua_config(loop, "alice", &ra));
        testrun(NULL != alice);

        char host[OV_HOST_NAME_MAX] = {0};
        uint16_t port = 0;
        testrun(ov_sip_ua_local(alice, OV_SIP_TRANSPORT_UDP, host, sizeof(host),
                                &port));

        testrun(0 != ov_sip_ua_register(alice, s.uri, 2));
        testrun(script_wait(loop, &s, OV_SIP_METHOD_REGISTER, 1));

        gate_open(loop);
        gate.refuse = 1;
        gate.none = (0 != round);

        testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_REGISTER), 200,
                             "r1", OV_SIP_EXPIRES, "2", NULL));
        run_until(loop, registered, &ra, FLOW_DEADLINE_MS);
        testrun(registered(&ra));
        testrun(1 == ra.reg_calls);
        testrun(0 < gate.refused);

        if (0 != round) {

            run_ms(loop, (1 == round) ? 1100 : 2100);
            testrun(1 == script_count(&s, OV_SIP_METHOD_REGISTER));

            if (3 != round)
                gate.none = false;

            testrun(script_send(&s, host, port, "OPTIONS", "z9hG4bKe1", "e1",
                                "f1", NULL, 1, s.contact_line));
        }

        testrun(script_wait(loop, &s, OV_SIP_METHOD_REGISTER, 2));

        if (round > 1) {
            testrun(2 == ra.reg_calls);
            testrun(0 == ra.reg_expires);
            testrun(503 == ra.reg_code);
        } else {
            testrun((1 == ra.reg_calls) || (0 == ra.reg_expires));
        }

        gate.none = false;
        ra.reg_code = 0;
        testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_REGISTER), 200,
                             "r1", OV_SIP_EXPIRES, "2", NULL));
        run_until(loop, registered, &ra, FLOW_DEADLINE_MS);
        testrun(registered(&ra));

        // and so on
        testrun(script_wait(loop, &s, OV_SIP_METHOD_REGISTER, 3));

        gate_close(loop);
        testrun(NULL == ov_sip_ua_free(alice));
        script_free(&s);
        testrun(NULL == ov_event_loop_free(loop));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_answer_without_timer(void) {

    for (int round = 0; round < 2; round++) {

        ov_event_loop *loop =
            ov_event_loop_default(ov_event_loop_config_default());
        testrun(NULL != loop);

        Script s = {0};
        testrun(script_create(loop, &s));

        UaRecorder rb = {0};
        ov_sip_ua *bob = ov_sip_ua_create(script_ua_config(loop, "bob", &rb));
        testrun(NULL != bob);

        char host[OV_HOST_NAME_MAX] = {0};
        uint16_t port = 0;
        testrun(ov_sip_ua_local(bob, OV_SIP_TRANSPORT_UDP, host, sizeof(host),
                                &port));

        testrun(script_send(&s, host, port, "INVITE", "z9hG4bKn1", "n1", "f1",
                            NULL, 1, s.contact_line));
        run_until(loop, cond_incoming, &rb, FLOW_DEADLINE_MS);
        testrun(1 == rb.incoming_calls);

        gate_open(loop);
        gate.refuse = 1;
        gate.none = (0 != round);

        testrun(ov_sip_ua_call_answer(bob, rb.incoming_id, NULL,
                                      (ov_memory_pointer){0}));
        testrun(0 < gate.refused);

        if (0 != round) {

            run_ms(loop, 300);
            testrun(1 == ov_sip_ua_calls(bob));
            gate.none = false;
            testrun(script_send(&s, host, port, "OPTIONS", "z9hG4bKe1", "e1",
                                "f1", NULL, 1, s.contact_line));
        }

        // no ACK: sent again, and given up
        run_until(loop, cond_terminated, &rb, 6 * FLOW_DEADLINE_MS);
        testrun(1 == rb.terminated_calls);
        testrun(408 == rb.terminated_code);
        testrun(2 < s.repeated);
        testrun(0 == ov_sip_ua_calls(bob));

        gate_close(loop);
        testrun(NULL == ov_sip_ua_free(bob));
        script_free(&s);
        testrun(NULL == ov_event_loop_free(loop));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_sip_ua *established_ua;
static uint64_t established_request;

static void established_goes_on(void *userdata, uint64_t call,
                                const ov_sip_message *msg) {

    rec_established(userdata, call, msg);

    const ov_memory_pointer none = {0};

    if (ov_sip_ua_call_reinvite(established_ua, call, NULL, none))
        established_request = ov_sip_ua_call_request(
            established_ua, call, OV_SIP_METHOD_INFO, NULL, NULL, none);
}

/* A re-INVITE (and an INFO) of the application within established, while the
 * ACK of the first 2xx waits for its lookup: the ACK is the first one */
static int check_ack_before_requests(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(NULL != loop);

    const ov_memory_pointer none = {0};

    Script s = {0};
    testrun(script_create(loop, &s));

    UaRecorder ra = {0};
    ov_sip_ua_config cfg = script_ua_config(loop, "alice", &ra);
    cfg.callbacks.established = established_goes_on;
    ov_sip_ua *alice = ov_sip_ua_create(cfg);
    testrun(NULL != alice);
    established_ua = alice;

    // the lookup of the ACK succeeds, fails, the call is hung up or freed
    for (int round = 0; round < 4; round++) {

        ra = (UaRecorder){0};
        established_request = 0;
        size_t invites = script_count(&s, OV_SIP_METHOD_INVITE);
        size_t acks = script_count(&s, OV_SIP_METHOD_ACK);
        size_t infos = script_count(&s, OV_SIP_METHOD_INFO);
        size_t byes = script_count(&s, OV_SIP_METHOD_BYE);

        fake.hold = true;
        uint64_t id = ov_sip_ua_call(alice, s.uri, NULL, none);
        testrun(0 != id);
        testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, invites + 1));

        char tag[16] = {0};
        snprintf(tag, sizeof(tag), "ab%i", round);
        testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 200,
                             tag, OV_SIP_CONTACT, "<sip:moved@gone.test:5999>",
                             NULL));
        WAIT_WHILE(loop, 3 > fake.count);
        testrun(3 == fake.count);
        testrun(1 == ra.established_calls);
        testrun(0 != established_request);

        // the lookups of both requests are done first
        testrun(fake_answer(2, s.host, s.port));
        testrun(fake_answer(1, s.host, s.port));
        run_ms(loop, 100);
        testrun(invites + 1 == script_count(&s, OV_SIP_METHOD_INVITE));
        testrun(infos == script_count(&s, OV_SIP_METHOD_INFO));
        testrun(!ov_sip_ua_call_reinvite(alice, id, NULL, none));

        if (3 == round)
            break;

        if (2 == round)
            testrun(ov_sip_ua_call_hangup(alice, id));

        testrun(
            fake_answer(0, (1 == round) ? NULL : s.host, s.port));

        if (0 == round) {

            testrun(script_wait(loop, &s, OV_SIP_METHOD_INVITE, invites + 2));
            testrun(script_wait(loop, &s, OV_SIP_METHOD_INFO, infos + 1));
            testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, acks + 1));

            size_t ack = 0;
            size_t invite = 0;
            for (size_t i = 0; i < s.request_count; i++) {
                if (ov_sip_message_method_is(s.requests[i], OV_SIP_METHOD_ACK))
                    ack = i;
                if (ov_sip_message_method_is(s.requests[i],
                                             OV_SIP_METHOD_INVITE))
                    invite = i;
            }
            testrun(ack < invite);

            fake.hold = false;
            testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INFO), 200,
                                 NULL, NULL));
            testrun(script_reply(&s, script_last(&s, OV_SIP_METHOD_INVITE), 200,
                                 NULL, OV_SIP_CONTACT, s.contact, NULL));
            testrun(script_wait(loop, &s, OV_SIP_METHOD_ACK, acks + 2));
            WAIT_WHILE(loop, 0 == ra.reinvite_res_calls);
            testrun(200 == ra.reinvite_res_code);
            testrun(ov_sip_ua_call_hangup(alice, id));

        } else {

            if (2 == round) {
                WAIT_WHILE(loop, 4 > fake.count);
                testrun(fake_answer(3, s.host, s.port));
            }

            testrun((1 == round ? 1 : 0) == ra.terminated_calls);
        }

        testrun(script_bye_ends(loop, &s, alice, byes + 1));

        if (0 != round) {
            testrun(invites + 1 == script_count(&s, OV_SIP_METHOD_INVITE));
            testrun(infos == script_count(&s, OV_SIP_METHOD_INFO));
        }

        fake_reset();
    }

    testrun(NULL == ov_sip_ua_free(alice));
    fake_reset();
    script_free(&s);
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_sip_ua_call_functions_without_ua);
    testrun_test(test_ov_sip_ua_create_and_config);
    testrun_test(test_ov_sip_ua_options);
    testrun_test(test_ov_sip_ua_call_lifecycle_and_reinvite);
    testrun_test(test_ov_sip_ua_reject_cancel_and_hangup_states);
    testrun_test(test_ov_sip_ua_register_auth_423_and_unregister);
    testrun_test(test_ov_sip_ua_invite_proxy_auth_407);
    testrun_test(test_ov_sip_ua_errors_and_glare_491);
    testrun_test(test_ov_sip_ua_2xx_retransmit_and_ack_timeout);
    testrun_test(test_ov_sip_ua_tcp_and_large_body_fallback);
    testrun_test(test_ov_sip_ua_hardening_regressions);
    testrun_test(test_ov_sip_ua_invite_final_responses);
    testrun_test(test_ov_sip_ua_invite_ok_without_contact);
    testrun_test(test_ov_sip_ua_auth_retries);
    testrun_test(test_ov_sip_ua_auth_retry_too_big);
    testrun_test(check_too_big_paths);
    testrun_test(check_wrong_password_once);
    testrun_test(test_ov_sip_ua_reinvite_responses);
    testrun_test(check_reinvite_ack_fails);
    testrun_test(check_reinvite_ack_credentials);
    testrun_test(check_request_again_last_cseq);
    testrun_test(check_reject_without_response);
    testrun_test(test_ov_sip_ua_transaction_errors);
    testrun_test(test_ov_sip_ua_register_responses);
    testrun_test(test_ov_sip_ua_requests_received);
    testrun_test(test_ov_sip_ua_names_and_foreign_response);
    testrun_test(test_ov_sip_ua_required_options_bounded);
    testrun_test(test_ov_sip_ua_async_hostname_requests);
    testrun_test(test_ov_sip_ua_async_lookup_failures);
    testrun_test(check_reinvite_ack_lookup);
    testrun_test(check_no_retry_after_hangup);
    testrun_test(check_open_reinvite_ended);
    testrun_test(test_ov_sip_ua_incoming_not_answered);
    testrun_test(test_ov_sip_ua_reinvite_ack);
    testrun_test(test_ov_sip_ua_outgoing_not_answered);
    testrun_test(test_ov_sip_ua_ack_credentials);
    testrun_test(test_ov_sip_ua_unwanted_ok_hostname);
    testrun_test(test_ov_sip_ua_unregister_serialized);
    testrun_test(test_ov_sip_ua_reinvite_during_lookup);
    testrun_test(test_ov_sip_ua_application_headers);
    testrun_test(test_ov_sip_ua_rfc2543_peer);
    testrun_test(test_ov_sip_ua_call_request);
    testrun_test(test_ov_sip_ua_requests_of_extensions_received);
    testrun_test(test_ov_sip_ua_auth_challengers);
    testrun_test(test_ov_sip_ua_call_from);
    testrun_test(check_registration_without_timer);
    testrun_test(check_answer_without_timer);
    testrun_test(check_ack_before_requests);

    return testrun_counter;
}

testrun_run(all_tests);
