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
        @file           ov_sip_transaction_test.c
        @author         Markus Töpfer

        @date           2026-12-10

        Unit tests for ov_sip_transaction.c: the four state machines of
        RFC 3261 section 17 (RFC 6026), with a transport which records
        what is sent, and timers which are 100 times faster than those
        of the RFC.

        ------------------------------------------------------------------------
*/
#include "ov_sip_transaction.c"
#include <ov_test/testrun.h>
#include <ov_base/ov_time.h>

/* What only has to happen gets 10 s, counted by the clock: the turns of a loop
 * are no time, there are many of them while a thread waits for a processor */
#define WAIT_USEC (10ULL * 1000 * 1000)

#define T1 (5 * 1000)
#define T2 (20 * 1000)
#define T4 (20 * 1000)
#define TD (30 * 1000)

/* More than 64*T1, with some time for a busy machine */
#define LONG (64 * T1 + 150 * 1000)

/*----------------------------------------------------------------------------*/

static struct {

    /* transport */

    size_t sent;
    uint64_t sent_at[64]; // of each one sent (now_usec), the first 64
    size_t sent_requests;
    size_t sent_responses;
    uint32_t last_code;
    char last_method[32];
    char last_to[128];
    ov_sip_peer last_peer;
    bool fail;

    /* TU */

    size_t requests;
    uint64_t request_id;
    char request_method[32];

    size_t responses;
    uint64_t response_id;
    uint32_t response_code;
    void *response_context;

    size_t errors;
    uint64_t error_at; // time of the last one
    uint64_t error_id;
    void *error_context;
    bool error_client;
    ov_sip_transaction_error error;

    /* what the TU does within its callbacks */

    ov_sip_transactions *drop_in_response;

    /* ... with OV_SIP_TRANSACTION_EXPIRED: the final response (0 for none),
     * and the state it found the transaction in */
    ov_sip_transactions *expired_layer;
    uint16_t expired_answer;
    ov_sip_transaction_state expired_state;

} mock;

/*----------------------------------------------------------------------------*/

static bool mock_send(void *userdata, const ov_sip_message *msg,
                      ov_sip_peer *peer) {

    UNUSED(userdata);

    if (mock.fail)
        return false;

    if (mock.sent < sizeof(mock.sent_at) / sizeof(mock.sent_at[0]))
        mock.sent_at[mock.sent] = now_usec();

    mock.sent++;
    mock.last_peer = *peer;

    ov_memory_pointer method = {0};
    ov_sip_message_method(msg, &method);

    snprintf(mock.last_method, sizeof(mock.last_method), "%.*s",
             (int)method.length, (const char *)method.start);

    const ov_sip_header *to = ov_sip_message_header(msg, OV_SIP_TO);

    mock.last_to[0] = 0;

    if (to)
        snprintf(mock.last_to, sizeof(mock.last_to), "%.*s",
                 (int)to->value.length, (const char *)to->value.start);

    if (ov_sip_message_is_response(msg)) {
        mock.sent_responses++;
        mock.last_code = msg->status.code;
    } else {
        mock.sent_requests++;
        mock.last_code = 0;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static void mock_request(void *userdata, uint64_t transaction,
                         const ov_sip_message *request,
                         const ov_sip_peer *source) {

    UNUSED(userdata);
    UNUSED(source);

    mock.requests++;
    mock.request_id = transaction;

    ov_memory_pointer method = {0};
    ov_sip_message_method(request, &method);

    snprintf(mock.request_method, sizeof(mock.request_method), "%.*s",
             (int)method.length, (const char *)method.start);
}

/*----------------------------------------------------------------------------*/

static void mock_response(void *userdata, uint64_t transaction, void *context,
                          const ov_sip_message *response,
                          const ov_sip_peer *source) {

    UNUSED(userdata);
    UNUSED(source);

    mock.responses++;
    mock.response_id = transaction;
    mock.response_code = response->status.code;
    mock.response_context = context;

    if (mock.drop_in_response)
        ov_sip_transactions_drop(mock.drop_in_response, transaction);
}

/*----------------------------------------------------------------------------*/

static bool respond(ov_sip_transactions *self, uint64_t id, uint16_t code);

static void mock_error(void *userdata, uint64_t transaction, void *context,
                       bool client, ov_sip_transaction_error error) {

    UNUSED(userdata);

    mock.errors++;
    mock.error_at = now_usec();
    mock.error_id = transaction;
    mock.error_context = context;
    mock.error_client = client;
    mock.error = error;

    if ((OV_SIP_TRANSACTION_EXPIRED == error) && mock.expired_layer) {

        mock.expired_state =
            ov_sip_transactions_state(mock.expired_layer, transaction);

        if (0 != mock.expired_answer)
            respond(mock.expired_layer, transaction, mock.expired_answer);
    }
}

/*----------------------------------------------------------------------------*/

static ov_event_loop *loop = NULL;

/* With a limit of server transactions per source address, through the
 * config as a user sets it */
static ov_sip_transactions *layer_per_source(size_t max,
                                             size_t max_per_source) {

    memset(&mock, 0, sizeof(mock));

    if (!loop)
        loop = ov_event_loop_default(ov_event_loop_config_default());

    return ov_sip_transactions_create((ov_sip_transactions_config){
        .loop = loop,
        .timer = {.t1_usec = T1, .t2_usec = T2, .t4_usec = T4, .d_usec = TD},
        .max = max,
        .max_per_source = max_per_source,
        .transport = {.send = mock_send},
        .tu = {.request = mock_request,
               .response = mock_response,
               .error = mock_error}});
}

/*----------------------------------------------------------------------------*/

static ov_sip_transactions *layer(size_t max) {

    memset(&mock, 0, sizeof(mock));

    if (!loop)
        loop = ov_event_loop_default(ov_event_loop_config_default());

    return ov_sip_transactions_create((ov_sip_transactions_config){
        .loop = loop,
        .timer = {.t1_usec = T1, .t2_usec = T2, .t4_usec = T4, .d_usec = TD},
        .max = max,
        .transport = {.send = mock_send},
        .tu = {.request = mock_request,
               .response = mock_response,
               .error = mock_error}});
}

/*----------------------------------------------------------------------------*/

static void run(uint64_t usec) { ov_event_loop_run(loop, usec); }

/* Run until count errors were told, by timers which may be late */
static bool run_until_errors(size_t count) {

    const uint64_t begin = now_usec();

    while ((mock.errors < count) && (now_usec() - begin < WAIT_USEC))
        run(T1);

    return count == mock.errors;
}

/* Run until mock.sent is at least count, LONG at most: the timers of the
 * layer are real ones, a machine under load fires them late (never
 * early). Whether they are the ones of the RFC is told by the times of
 * what was sent (mock.sent_at), not by the number within some time. */
static bool run_until_sent(size_t count) {

    const uint64_t end = now_usec() + LONG;

    while ((mock.sent < count) && (now_usec() < end))
        run(T1 / 5);

    return mock.sent >= count;
}

/* Time between what was sent as number a and b (1 for the first) */
static uint64_t sent_between(size_t a, size_t b) {

    if ((a < 1) || (b <= a) || (b > sizeof(mock.sent_at) / sizeof(uint64_t)))
        return 0;

    return mock.sent_at[b - 1] - mock.sent_at[a - 1];
}

static bool no_transactions(void *self) {

    return 0 == ov_sip_transactions_count(self);
}

/* Run until cond, LONG at most */
static bool run_until_cond(bool (*cond)(void *), void *data) {

    const uint64_t end = now_usec() + LONG;

    while (!cond(data) && (now_usec() < end))
        run(T1 / 5);

    return cond(data);
}

/*----------------------------------------------------------------------------*/

static ov_sip_peer peer_of(ov_sip_transport_type type) {

    ov_sip_peer peer = {.transport = type, .port = 5060};
    strcpy(peer.host, "192.0.2.1");

    if (OV_SIP_TRANSPORT_UDP != type)
        peer.connection = 17;

    return peer;
}

/*----------------------------------------------------------------------------*/

static ov_sip_message *parse(const char *string) {

    return ov_sip_parse_datagram((const uint8_t *)string, strlen(string),
                                 (ov_sip_message_config){0});
}

/*----------------------------------------------------------------------------*/

/* to_tag       NULL for none */
static ov_sip_message *request(const char *method, const char *branch,
                               const char *to_tag) {

    char buffer[1024] = {0};

    snprintf(buffer, sizeof(buffer),
             "%s sip:bob@biloxi.example.com SIP/2.0\r\n"
             "Via: SIP/2.0/UDP Client.Example.com:5060;branch=%s\r\n"
             "Route: <sip:proxy.example.com;lr>\r\n"
             "Max-Forwards: 70\r\n"
             "To: Bob <sip:bob@biloxi.example.com>%s%s\r\n"
             "From: Alice <sip:alice@atlanta.example.com>;tag=9fxced76sl\r\n"
             "Call-ID: 3848276298220188511@atlanta.example.com\r\n"
             "CSeq: 1 %s\r\n"
             "Content-Length: 0\r\n\r\n",
             method, branch, to_tag ? ";tag=" : "", to_tag ? to_tag : "",
             method);

    return parse(buffer);
}

/*----------------------------------------------------------------------------*/

static ov_sip_message *response(uint32_t code, const char *method,
                                const char *branch, const char *to_tag) {

    char buffer[1024] = {0};

    snprintf(buffer, sizeof(buffer),
             "SIP/2.0 %u Whatever\r\n"
             "Via: SIP/2.0/UDP Client.Example.com:5060;branch=%s\r\n"
             "To: Bob <sip:bob@biloxi.example.com>%s%s\r\n"
             "From: Alice <sip:alice@atlanta.example.com>;tag=9fxced76sl\r\n"
             "Call-ID: 3848276298220188511@atlanta.example.com\r\n"
             "CSeq: 1 %s\r\n"
             "Content-Length: 0\r\n\r\n",
             code, branch, to_tag ? ";tag=" : "", to_tag ? to_tag : "",
             method);

    return parse(buffer);
}

/*----------------------------------------------------------------------------*/

static bool receive_request(ov_sip_transactions *self, const char *method,
                            const char *branch, const char *to_tag,
                            ov_sip_transport_type type) {

    ov_sip_message *msg = request(method, branch, to_tag);
    ov_sip_peer peer = peer_of(type);

    bool result = ov_sip_transactions_receive(self, msg, &peer);

    ov_sip_message_free(msg);
    return result;
}

/*----------------------------------------------------------------------------*/

static bool receive_response(ov_sip_transactions *self, uint32_t code,
                             const char *method, const char *branch,
                             const char *to_tag) {

    ov_sip_message *msg = response(code, method, branch, to_tag);
    ov_sip_peer peer = peer_of(OV_SIP_TRANSPORT_UDP);

    bool result = ov_sip_transactions_receive(self, msg, &peer);

    ov_sip_message_free(msg);
    return result;
}

/*----------------------------------------------------------------------------*/

static uint64_t start(ov_sip_transactions *self, const char *method,
                      const char *branch, ov_sip_transport_type type,
                      void *context) {

    ov_sip_message *msg = request(method, branch, NULL);
    ov_sip_peer peer = peer_of(type);

    uint64_t id = ov_sip_transactions_request(self, msg, &peer, context);

    ov_sip_message_free(msg);
    return id;
}

/*----------------------------------------------------------------------------*/

static bool respond(ov_sip_transactions *self, uint64_t id, uint16_t code) {

    ov_sip_message *msg = ov_sip_message_create_response(
        ov_sip_transactions_get_request(self, id), code, NULL,
        (code > 100) ? "server-tag" : NULL);

    msg = ov_sip_message_finish(msg, NULL, (ov_memory_pointer){0});

    bool result = ov_sip_transactions_respond(self, id, msg);

    ov_sip_message_free(msg);
    return result;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_sip_transactions_create(void) {

    ov_sip_transactions *self = layer(0);
    testrun(self);
    testrun(ov_sip_transactions_cast(self));
    testrun(0 == ov_sip_transactions_count(self));
    testrun(OV_SIP_TRANSACTIONS_MAX_DEFAULT == self->config.max);

    ov_sip_transactions_config config = self->config;

    testrun(NULL == ov_sip_transactions_free(self));
    testrun(NULL == ov_sip_transactions_free(NULL));

    /* each mandatory item */

    ov_sip_transactions_config broken = config;
    broken.loop = NULL;
    testrun(!ov_sip_transactions_create(broken));

    broken = config;
    broken.transport.send = NULL;
    testrun(!ov_sip_transactions_create(broken));

    broken = config;
    broken.tu.request = NULL;
    testrun(!ov_sip_transactions_create(broken));

    broken = config;
    broken.tu.response = NULL;
    testrun(!ov_sip_transactions_create(broken));

    broken = config;
    broken.tu.error = NULL;
    testrun(!ov_sip_transactions_create(broken));

    /* the timers of the RFC */

    config.timer.t1_usec = 0;
    config.timer.t2_usec = 0;
    config.timer.t4_usec = 0;
    config.timer.d_usec = 0;

    self = ov_sip_transactions_create(config);
    testrun(self);
    testrun(500 * 1000 == self->config.timer.t1_usec);
    testrun(4 * 1000 * 1000 == self->config.timer.t2_usec);
    testrun(5 * 1000 * 1000 == self->config.timer.t4_usec);
    testrun(32 * 1000 * 1000 == self->config.timer.d_usec);
    self = ov_sip_transactions_free(self);

    /* no layer */

    int other = 0;
    ov_sip_peer peer = peer_of(OV_SIP_TRANSPORT_UDP);

    testrun(!ov_sip_transactions_cast(NULL));
    testrun(!ov_sip_transactions_cast(&other));
    testrun(0 == ov_sip_transactions_count(NULL));
    testrun(0 == ov_sip_transactions_request(NULL, NULL, &peer, NULL));
    testrun(!ov_sip_transactions_receive(NULL, NULL, &peer));
    testrun(!ov_sip_transactions_respond(NULL, 1, NULL));
    testrun(0 == ov_sip_transactions_find_cancelled(NULL, NULL));
    testrun(OV_SIP_TRANSACTION_NONE == ov_sip_transactions_state(NULL, 1));
    testrun(!ov_sip_transactions_get_request(NULL, 1));
    testrun(!ov_sip_transactions_get_peer(NULL, 1, &peer));
    testrun(!ov_sip_transactions_is_pending(NULL, 1));
    testrun(!ov_sip_transactions_drop(NULL, 1));
    ov_sip_transactions_peer_closed(NULL, &peer);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      CLIENT
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_sip_transactions_request(void) {

    ov_sip_transactions *self = layer(2);
    ov_sip_peer peer = peer_of(OV_SIP_TRANSPORT_UDP);

    ov_sip_message *msg = request("OPTIONS", "z9hG4bKone", NULL);
    testrun(msg);

    testrun(0 == ov_sip_transactions_request(self, NULL, &peer, NULL));
    testrun(0 == ov_sip_transactions_request(self, msg, NULL, NULL));
    testrun(0 == mock.sent);

    uint64_t id = ov_sip_transactions_request(self, msg, &peer, &mock);
    testrun(0 != id);
    testrun(1 == mock.sent);
    testrun(0 == strcmp(mock.last_method, "OPTIONS"));
    testrun(0 == strcmp(mock.last_peer.host, "192.0.2.1"));
    testrun(1 == ov_sip_transactions_count(self));
    testrun(OV_SIP_TRANSACTION_TRYING == ov_sip_transactions_state(self, id));

    /* the request is a copy */

    const ov_sip_message *kept = ov_sip_transactions_get_request(self, id);
    testrun(kept);
    testrun(kept != msg);
    testrun(ov_sip_message_method_is(kept, "OPTIONS"));

    ov_sip_peer out = {0};
    testrun(ov_sip_transactions_get_peer(self, id, &out));
    testrun(5060 == out.port);
    testrun(!ov_sip_transactions_get_peer(self, id, NULL));
    testrun(!ov_sip_transactions_get_peer(self, id + 1, &out));
    testrun(!ov_sip_transactions_is_pending(self, id));

    /* the branch is used already */

    testrun(0 == ov_sip_transactions_request(self, msg, &peer, NULL));
    testrun(1 == mock.sent);

    msg = ov_sip_message_free(msg);

    /* the same branch with another method is another transaction (CANCEL) */

    uint64_t cancel =
        start(self, "CANCEL", "z9hG4bKone", OV_SIP_TRANSPORT_UDP, NULL);
    testrun(0 != cancel);
    testrun(cancel != id);
    testrun(2 == ov_sip_transactions_count(self));

    /* no more than max */

    testrun(0 == start(self, "OPTIONS", "z9hG4bKtwo", OV_SIP_TRANSPORT_UDP,
                       NULL));
    testrun(2 == mock.sent);

    testrun(ov_sip_transactions_drop(self, cancel));
    testrun(!ov_sip_transactions_drop(self, cancel));
    testrun(1 == ov_sip_transactions_count(self));

    /* no ACK, no response, no branch without the magic cookie */

    testrun(0 == start(self, "ACK", "z9hG4bKtwo", OV_SIP_TRANSPORT_UDP, NULL));
    testrun(0 == start(self, "OPTIONS", "two", OV_SIP_TRANSPORT_UDP, NULL));
    testrun(0 ==
            start(self, "OPTIONS", "z9hG4bK", OV_SIP_TRANSPORT_UDP, NULL));

    msg = response(200, "OPTIONS", "z9hG4bKtwo", NULL);
    testrun(0 == ov_sip_transactions_request(self, msg, &peer, NULL));
    msg = ov_sip_message_free(msg);

    testrun(2 == mock.sent);

    /* nothing sent, no transaction */

    mock.fail = true;
    testrun(0 == start(self, "OPTIONS", "z9hG4bKtwo", OV_SIP_TRANSPORT_UDP,
                       NULL));
    testrun(1 == ov_sip_transactions_count(self));
    mock.fail = false;

    /* free with transactions and a timer which is set */

    testrun(NULL == ov_sip_transactions_free(self));
    run(2 * T1);
    testrun(0 == mock.errors);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_client_non_invite(void) {

    ov_sip_transactions *self = layer(0);

    uint64_t id =
        start(self, "REGISTER", "z9hG4bKni", OV_SIP_TRANSPORT_UDP, &mock);
    testrun(0 != id);
    testrun(1 == mock.sent);

    /* Timer E: after T1, 2*T1, 4*T1 (T2), at least (see run_until_sent) */

    testrun(run_until_sent(3));
    testrun(sent_between(1, 2) >= T1 - T1 / 10);
    testrun(sent_between(2, 3) >= 2 * T1 - T1 / 10);
    testrun(0 == strcmp(mock.last_method, "REGISTER"));
    testrun(0 == mock.responses);

    /* a response of some other transaction */

    testrun(!receive_response(self, 200, "REGISTER", "z9hG4bKother", "t"));
    testrun(!receive_response(self, 200, "OPTIONS", "z9hG4bKni", "t"));
    testrun(0 == mock.responses);

    /* provisional: Proceeding, the request is still sent, each T2 */

    testrun(receive_response(self, 100, "REGISTER", "z9hG4bKni", NULL));
    testrun(1 == mock.responses);
    testrun(100 == mock.response_code);
    testrun(id == mock.response_id);
    testrun(&mock == mock.response_context);
    testrun(OV_SIP_TRANSACTION_PROCEEDING ==
            ov_sip_transactions_state(self, id));

    size_t sent = mock.sent;
    run(T2 * 2 + T1);
    testrun(mock.sent > sent);
    testrun(mock.sent <= sent + 3);

    /* final: Completed, nothing is sent any more */

    testrun(receive_response(self, 200, "REGISTER", "z9hG4bKni", "t"));
    testrun(2 == mock.responses);
    testrun(200 == mock.response_code);
    testrun(OV_SIP_TRANSACTION_COMPLETED ==
            ov_sip_transactions_state(self, id));

    sent = mock.sent;

    /* its retransmissions are taken, and not passed */

    testrun(receive_response(self, 200, "REGISTER", "z9hG4bKni", "t"));
    testrun(receive_response(self, 100, "REGISTER", "z9hG4bKni", "t"));
    testrun(2 == mock.responses);

    /* Timer K */

    run(T4 + 4 * T1);
    testrun(sent == mock.sent);
    testrun(OV_SIP_TRANSACTION_NONE == ov_sip_transactions_state(self, id));
    testrun(0 == ov_sip_transactions_count(self));
    testrun(0 == mock.errors);

    testrun(!receive_response(self, 200, "REGISTER", "z9hG4bKni", "t"));

    /* Timer F: no response at all */

    uint64_t begin = now_usec();
    id = start(self, "REGISTER", "z9hG4bKnf", OV_SIP_TRANSPORT_UDP, &mock);
    testrun(0 != id);

    testrun(run_until_errors(1));
    testrun(mock.error_at - begin >= 64 * T1);
    testrun(id == mock.error_id);
    testrun(&mock == mock.error_context);
    testrun(mock.error_client);
    testrun(OV_SIP_TRANSACTION_TIMEOUT == mock.error);
    testrun(0 == ov_sip_transactions_count(self));

    /* intervals of T2 at most: 5, 10, 20, 20, ... ms within 320 ms */

    testrun(mock.sent - sent >= 8);
    testrun(mock.sent - sent <= 19);

    /* Timer F in Proceeding too */

    id = start(self, "REGISTER", "z9hG4bKnp", OV_SIP_TRANSPORT_UDP, NULL);
    testrun(receive_response(self, 100, "REGISTER", "z9hG4bKnp", NULL));

    testrun(run_until_errors(2));
    testrun(id == mock.error_id);
    testrun(OV_SIP_TRANSACTION_TIMEOUT == mock.error);

    /* reliable: no retransmission, Completed ends at once */

    sent = mock.sent;

    id = start(self, "REGISTER", "z9hG4bKnr", OV_SIP_TRANSPORT_TCP, NULL);
    testrun(0 != id);

    run(T1 * 6);
    testrun(sent + 1 == mock.sent);
    testrun(17 == mock.last_peer.connection);

    testrun(receive_response(self, 404, "REGISTER", "z9hG4bKnr", "t"));
    testrun(404 == mock.response_code);

    run(T1);
    testrun(0 == ov_sip_transactions_count(self));
    testrun(2 == mock.errors);

    /* a retransmission which cannot be sent is one which is lost */

    id = start(self, "REGISTER", "z9hG4bKne", OV_SIP_TRANSPORT_UDP, &mock);
    testrun(0 != id);

    for (size_t i = 0; i < 2; i++) {
        mock.fail = true;
        run(T1 * 2);
        mock.fail = false;
        testrun(2 == mock.errors);
        testrun(1 == ov_sip_transactions_count(self));
        run(T1 * 9); // sent again: counted anew
    }

    /* but not each of them */

    mock.fail = true;
    run(T1 * 20);
    mock.fail = false;

    testrun(3 == mock.errors);
    testrun(id == mock.error_id);
    testrun(mock.error_client);
    testrun(OV_SIP_TRANSACTION_TRANSPORT_ERROR == mock.error);
    testrun(0 == ov_sip_transactions_count(self));

    /* the TU drops the transaction with its response */

    id = start(self, "REGISTER", "z9hG4bKnd", OV_SIP_TRANSPORT_UDP, NULL);

    mock.drop_in_response = self;
    testrun(receive_response(self, 200, "REGISTER", "z9hG4bKnd", "t"));
    mock.drop_in_response = NULL;

    testrun(0 == ov_sip_transactions_count(self));

    testrun(NULL == ov_sip_transactions_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_client_invite(void) {

    ov_sip_transactions *self = layer(0);

    /* Timer A (T1, 2*T1, ...) and timer B */

    const uint64_t begin = now_usec();
    uint64_t id =
        start(self, "INVITE", "z9hG4bKia", OV_SIP_TRANSPORT_UDP, &mock);
    testrun(0 != id);
    testrun(OV_SIP_TRANSACTION_CALLING == ov_sip_transactions_state(self, id));

    testrun(run_until_errors(1));
    testrun(mock.error_at - begin >= 64 * T1);
    testrun(id == mock.error_id);
    testrun(&mock == mock.error_context);
    testrun(mock.error_client);
    testrun(OV_SIP_TRANSACTION_TIMEOUT == mock.error);
    testrun(0 == ov_sip_transactions_count(self));

    /* at 0, 5, 15, 35, 75, 155, 315 ms */

    testrun(mock.sent >= 5);
    testrun(mock.sent <= 7);

    /* provisional: Proceeding, no retransmission and no timeout */

    id = start(self, "INVITE", "z9hG4bKib", OV_SIP_TRANSPORT_UDP, &mock);
    testrun(receive_response(self, 180, "INVITE", "z9hG4bKib", "callee"));
    testrun(1 == mock.responses);
    testrun(180 == mock.response_code);
    testrun(OV_SIP_TRANSACTION_PROCEEDING ==
            ov_sip_transactions_state(self, id));

    size_t sent = mock.sent;

    run(LONG);
    testrun(sent == mock.sent);
    testrun(1 == mock.errors);
    testrun(OV_SIP_TRANSACTION_PROCEEDING ==
            ov_sip_transactions_state(self, id));

    testrun(receive_response(self, 183, "INVITE", "z9hG4bKib", "callee"));
    testrun(2 == mock.responses);

    /* 486: the ACK is sent by the transaction (17.1.1.3) */

    testrun(receive_response(self, 486, "INVITE", "z9hG4bKib", "callee"));
    testrun(3 == mock.responses);
    testrun(486 == mock.response_code);
    testrun(&mock == mock.response_context);
    testrun(OV_SIP_TRANSACTION_COMPLETED ==
            ov_sip_transactions_state(self, id));

    testrun(sent + 1 == mock.sent);
    testrun(0 == strcmp(mock.last_method, "ACK"));
    testrun(strstr(mock.last_to, "tag=callee"));

    /* the ACK itself */

    const ov_sip_message *ack = self->first->last;
    ov_sip_via via = {0};
    ov_sip_cseq cseq = {0};
    ov_memory_pointer call_id = {0};
    uint32_t forwards = 0;

    testrun(ack);
    testrun(ov_sip_message_validate(ack, NULL));
    testrun(ov_sip_pointer_equals(ack->request.uri,
                                  "sip:bob@biloxi.example.com"));
    testrun(1 == ov_sip_message_header_count(ack, "Via"));
    testrun(ov_sip_message_get_via(ack, &via));
    testrun(ov_sip_pointer_equals(
        ov_sip_params_get(&via.params, "branch")->value, "z9hG4bKib"));
    testrun(ov_sip_message_get_cseq(ack, &cseq));
    testrun(1 == cseq.number);
    testrun(ov_sip_pointer_equals(cseq.method, "ACK"));
    testrun(ov_sip_message_get_call_id(ack, &call_id));
    testrun(ov_sip_pointer_equals(
        call_id, "3848276298220188511@atlanta.example.com"));
    testrun(1 == ov_sip_message_header_count(ack, "Route"));
    testrun(ov_sip_message_get_number(ack, "Max-Forwards", &forwards));
    testrun(70 == forwards);

    /* each retransmission of the response is answered with the ACK,
     * and not passed */

    testrun(receive_response(self, 486, "INVITE", "z9hG4bKib", "callee"));
    testrun(receive_response(self, 486, "INVITE", "z9hG4bKib", "callee"));
    testrun(sent + 3 == mock.sent);
    testrun(0 == strcmp(mock.last_method, "ACK"));
    testrun(3 == mock.responses);

    testrun(receive_response(self, 180, "INVITE", "z9hG4bKib", "callee"));
    testrun(sent + 3 == mock.sent);
    testrun(3 == mock.responses);

    /* Timer D */

    run(TD + 4 * T1);
    testrun(0 == ov_sip_transactions_count(self));
    testrun(1 == mock.errors);

    /* 2xx (RFC 6026): Accepted, no ACK of the transaction, each 2xx is
     * passed to the TU for timer M */

    id = start(self, "INVITE", "z9hG4bKic", OV_SIP_TRANSPORT_UDP, NULL);
    sent = mock.sent;

    testrun(receive_response(self, 200, "INVITE", "z9hG4bKic", "one"));
    testrun(4 == mock.responses);
    testrun(OV_SIP_TRANSACTION_ACCEPTED ==
            ov_sip_transactions_state(self, id));

    testrun(receive_response(self, 200, "INVITE", "z9hG4bKic", "one"));
    testrun(receive_response(self, 200, "INVITE", "z9hG4bKic", "two"));
    testrun(6 == mock.responses);
    testrun(id == mock.response_id);

    /* anything else is taken and dropped */

    testrun(receive_response(self, 180, "INVITE", "z9hG4bKic", "one"));
    testrun(receive_response(self, 486, "INVITE", "z9hG4bKic", "three"));
    testrun(6 == mock.responses);
    testrun(sent == mock.sent);

    run(LONG);
    testrun(0 == ov_sip_transactions_count(self));
    testrun(sent == mock.sent);
    testrun(1 == mock.errors);

    /* 2xx at once, without a provisional response */

    id = start(self, "INVITE", "z9hG4bKid", OV_SIP_TRANSPORT_UDP, NULL);
    testrun(receive_response(self, 200, "INVITE", "z9hG4bKid", "one"));
    testrun(OV_SIP_TRANSACTION_ACCEPTED ==
            ov_sip_transactions_state(self, id));
    sent = mock.sent;
    run(T1 * 4);
    testrun(sent == mock.sent);
    testrun(ov_sip_transactions_drop(self, id));

    /* reliable: no retransmission, but timer B. Completed ends at once */

    id = start(self, "INVITE", "z9hG4bKie", OV_SIP_TRANSPORT_TLS, NULL);
    sent = mock.sent;
    run(T1 * 4);
    testrun(sent == mock.sent);

    testrun(receive_response(self, 603, "INVITE", "z9hG4bKie", "one"));
    testrun(sent + 1 == mock.sent);
    testrun(0 == strcmp(mock.last_method, "ACK"));
    testrun(OV_SIP_TRANSPORT_TLS == mock.last_peer.transport);

    run(T1);
    testrun(0 == ov_sip_transactions_count(self));

    id = start(self, "INVITE", "z9hG4bKif", OV_SIP_TRANSPORT_TCP, NULL);
    testrun(run_until_errors(2));
    testrun(id == mock.error_id);
    testrun(OV_SIP_TRANSACTION_TIMEOUT == mock.error);

    /* the ACK cannot be sent: the response is passed nevertheless */

    id = start(self, "INVITE", "z9hG4bKig", OV_SIP_TRANSPORT_UDP, NULL);
    size_t responses = mock.responses;

    mock.fail = true;
    testrun(receive_response(self, 500, "INVITE", "z9hG4bKig", "one"));
    mock.fail = false;

    testrun(2 == mock.errors);
    testrun(responses + 1 == mock.responses);
    testrun(500 == mock.response_code);
    testrun(OV_SIP_TRANSACTION_COMPLETED ==
            ov_sip_transactions_state(self, id));

    testrun(NULL == ov_sip_transactions_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_transactions_peer_closed(void) {

    ov_sip_transactions *self = layer(0);

    uint64_t udp = start(self, "OPTIONS", "z9hG4bKp1", OV_SIP_TRANSPORT_UDP,
                         NULL);
    uint64_t waiting =
        start(self, "OPTIONS", "z9hG4bKp2", OV_SIP_TRANSPORT_TCP, &mock);
    uint64_t proceeding =
        start(self, "INVITE", "z9hG4bKp3", OV_SIP_TRANSPORT_TCP, &mock);
    uint64_t done =
        start(self, "INVITE", "z9hG4bKp4", OV_SIP_TRANSPORT_TCP, NULL);

    testrun(udp && waiting && proceeding && done);

    testrun(receive_response(self, 180, "INVITE", "z9hG4bKp3", "t"));
    testrun(receive_response(self, 200, "INVITE", "z9hG4bKp4", "t"));

    /* some other connection, host, port, transport */

    ov_sip_peer peer = peer_of(OV_SIP_TRANSPORT_TCP);

    peer.connection = 18;
    ov_sip_transactions_peer_closed(self, &peer);

    peer = peer_of(OV_SIP_TRANSPORT_TCP);
    peer.port = 5070;
    ov_sip_transactions_peer_closed(self, &peer);

    peer = peer_of(OV_SIP_TRANSPORT_TCP);
    strcpy(peer.host, "192.0.2.2");
    ov_sip_transactions_peer_closed(self, &peer);

    peer = peer_of(OV_SIP_TRANSPORT_TLS);
    ov_sip_transactions_peer_closed(self, &peer);

    peer = peer_of(OV_SIP_TRANSPORT_UDP);
    ov_sip_transactions_peer_closed(self, &peer);

    ov_sip_transactions_peer_closed(self, NULL);

    testrun(0 == mock.errors);
    testrun(4 == ov_sip_transactions_count(self));

    /* the connection: those which wait for a response fail */

    peer = peer_of(OV_SIP_TRANSPORT_TCP);
    ov_sip_transactions_peer_closed(self, &peer);

    testrun(2 == mock.errors);
    testrun(mock.error_client);
    testrun(&mock == mock.error_context);
    testrun(OV_SIP_TRANSACTION_TRANSPORT_ERROR == mock.error);

    testrun(2 == ov_sip_transactions_count(self));
    testrun(OV_SIP_TRANSACTION_NONE ==
            ov_sip_transactions_state(self, waiting));
    testrun(OV_SIP_TRANSACTION_NONE ==
            ov_sip_transactions_state(self, proceeding));
    testrun(OV_SIP_TRANSACTION_TRYING == ov_sip_transactions_state(self, udp));
    testrun(OV_SIP_TRANSACTION_ACCEPTED ==
            ov_sip_transactions_state(self, done));

    testrun(NULL == ov_sip_transactions_free(self));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      SERVER
 *
 *      ------------------------------------------------------------------------
 */

int test_server_non_invite(void) {

    ov_sip_transactions *self = layer(0);

    testrun(receive_request(self, "OPTIONS", "z9hG4bKs1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(1 == mock.requests);
    testrun(0 == strcmp(mock.request_method, "OPTIONS"));
    testrun(0 == mock.sent);

    uint64_t id = mock.request_id;
    testrun(0 != id);
    testrun(OV_SIP_TRANSACTION_TRYING == ov_sip_transactions_state(self, id));
    testrun(ov_sip_transactions_is_pending(self, id));
    testrun(ov_sip_message_method_is(
        ov_sip_transactions_get_request(self, id), "OPTIONS"));

    /* Trying: a retransmission is dropped. sent-by without case. */

    testrun(receive_request(self, "OPTIONS", "z9hG4bKs1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(1 == mock.requests);
    testrun(0 == mock.sent);

    /* not answered with anything which is no response for it */

    ov_sip_message *msg = request("OPTIONS", "z9hG4bKs1", NULL);
    testrun(!ov_sip_transactions_respond(self, id, msg));
    testrun(!ov_sip_transactions_respond(self, id, NULL));
    msg = ov_sip_message_free(msg);

    testrun(!respond(self, id + 1, 200));
    testrun(0 == mock.sent);

    /* provisional: Proceeding, sent again with each retransmission */

    testrun(respond(self, id, 100));
    testrun(1 == mock.sent);
    testrun(100 == mock.last_code);
    testrun(OV_SIP_TRANSACTION_PROCEEDING ==
            ov_sip_transactions_state(self, id));
    testrun(ov_sip_transactions_is_pending(self, id));

    testrun(receive_request(self, "OPTIONS", "z9hG4bKs1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(2 == mock.sent);
    testrun(100 == mock.last_code);
    testrun(1 == mock.requests);

    /* final: Completed */

    testrun(respond(self, id, 200));
    testrun(3 == mock.sent);
    testrun(200 == mock.last_code);
    testrun(strstr(mock.last_to, "tag=server-tag"));
    testrun(0 == strcmp(mock.last_peer.host, "192.0.2.1"));
    testrun(OV_SIP_TRANSACTION_COMPLETED ==
            ov_sip_transactions_state(self, id));
    testrun(!ov_sip_transactions_is_pending(self, id));

    testrun(!respond(self, id, 200));
    testrun(!respond(self, id, 180));
    testrun(3 == mock.sent);

    testrun(receive_request(self, "OPTIONS", "z9hG4bKs1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(4 == mock.sent);
    testrun(200 == mock.last_code);
    testrun(1 == mock.requests);

    /* IMPL_REQUEST_ANSWERS retransmissions answered (one of them in
     * Proceeding), the ones beyond absorbed: not one response each */

    for (size_t i = 0; i < 2 * IMPL_REQUEST_ANSWERS; i++) {
        testrun(receive_request(self, "OPTIONS", "z9hG4bKs1", NULL,
                                OV_SIP_TRANSPORT_UDP));
    }
    testrun(2 + IMPL_REQUEST_ANSWERS == mock.sent);
    testrun(1 == mock.requests);

    /* no retransmission by the transaction itself, timer J */

    run(LONG);
    testrun(2 + IMPL_REQUEST_ANSWERS == mock.sent);
    testrun(0 == ov_sip_transactions_count(self));
    testrun(0 == mock.errors);

    /* another branch, another method, another sent-by: new transactions */

    testrun(receive_request(self, "OPTIONS", "z9hG4bKs2", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(receive_request(self, "MESSAGE", "z9hG4bKs2", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(3 == mock.requests);
    testrun(2 == ov_sip_transactions_count(self));

    msg = parse("OPTIONS sip:bob@biloxi.example.com SIP/2.0\r\n"
                "Via: SIP/2.0/UDP client.example.com:5062;branch=z9hG4bKs2\r\n"
                "To: Bob <sip:bob@biloxi.example.com>\r\n"
                "From: Alice <sip:alice@atlanta.example.com>;tag=9fxced76sl\r\n"
                "Call-ID: 3848276298220188511@atlanta.example.com\r\n"
                "CSeq: 1 OPTIONS\r\n\r\n");
    testrun(msg);

    ov_sip_peer peer = peer_of(OV_SIP_TRANSPORT_UDP);

    testrun(ov_sip_transactions_receive(self, msg, &peer));
    testrun(4 == mock.requests);
    testrun(3 == ov_sip_transactions_count(self));

    msg = ov_sip_message_free(msg);

    /* sent-by without case: the first one again */

    msg = parse("OPTIONS sip:bob@biloxi.example.com SIP/2.0\r\n"
                "Via: SIP/2.0/UDP CLIENT.example.COM:5060;branch=z9hG4bKs2\r\n"
                "To: Bob <sip:bob@biloxi.example.com>\r\n"
                "From: Alice <sip:alice@atlanta.example.com>;tag=9fxced76sl\r\n"
                "Call-ID: 3848276298220188511@atlanta.example.com\r\n"
                "CSeq: 1 OPTIONS\r\n\r\n");
    testrun(msg);

    testrun(ov_sip_transactions_receive(self, msg, &peer));
    testrun(4 == mock.requests);
    testrun(3 == ov_sip_transactions_count(self));

    /* an invalid message is not consumed */

    testrun(!ov_sip_transactions_receive(self, NULL, &peer));
    testrun(!ov_sip_transactions_receive(self, msg, NULL));

    msg = ov_sip_message_free(msg);

    msg = parse("OPTIONS sip:bob@biloxi.example.com SIP/2.0\r\n"
                "Via: SIP/2.0/UDP client.example.com:5060;branch=z9hG4bKs9\r\n"
                "To: Bob <sip:bob@biloxi.example.com>\r\n"
                "Call-ID: 3848276298220188511@atlanta.example.com\r\n"
                "CSeq: 1 OPTIONS\r\n\r\n");
    testrun(msg);
    testrun(!ov_sip_transactions_receive(self, msg, &peer));
    testrun(4 == mock.requests);
    msg = ov_sip_message_free(msg);

    /* reliable: Completed ends at once */

    testrun(receive_request(self, "OPTIONS", "z9hG4bKs3", NULL,
                            OV_SIP_TRANSPORT_TCP));
    id = mock.request_id;
    testrun(respond(self, id, 200));
    testrun(17 == mock.last_peer.connection);

    run(T1);
    testrun(OV_SIP_TRANSACTION_NONE == ov_sip_transactions_state(self, id));

    /* a response which cannot be sent: the transaction is gone */

    testrun(receive_request(self, "OPTIONS", "z9hG4bKs4", NULL,
                            OV_SIP_TRANSPORT_UDP));
    id = mock.request_id;

    mock.fail = true;
    testrun(!respond(self, id, 200));
    mock.fail = false;

    testrun(OV_SIP_TRANSACTION_NONE == ov_sip_transactions_state(self, id));
    testrun(0 == mock.errors);

    testrun(NULL == ov_sip_transactions_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_server_invite(void) {

    ov_sip_transactions *self = layer(0);

    /* 100 at once, Proceeding */

    testrun(receive_request(self, "INVITE", "z9hG4bKv1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(1 == mock.requests);
    testrun(1 == mock.sent);
    testrun(100 == mock.last_code);
    testrun(NULL == strstr(mock.last_to, "tag="));

    uint64_t id = mock.request_id;
    testrun(OV_SIP_TRANSACTION_PROCEEDING ==
            ov_sip_transactions_state(self, id));
    testrun(ov_sip_transactions_is_pending(self, id));

    /* the last provisional response with each retransmission */

    testrun(receive_request(self, "INVITE", "z9hG4bKv1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(2 == mock.sent);
    testrun(100 == mock.last_code);
    testrun(1 == mock.requests);

    testrun(respond(self, id, 180));
    testrun(3 == mock.sent);
    testrun(180 == mock.last_code);

    testrun(receive_request(self, "INVITE", "z9hG4bKv1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(4 == mock.sent);
    testrun(180 == mock.last_code);

    /* no timer in Proceeding */

    run(T1 * 4);
    testrun(4 == mock.sent);

    /* an ACK in Proceeding is dropped */

    testrun(receive_request(self, "ACK", "z9hG4bKv1", "server-tag",
                            OV_SIP_TRANSPORT_UDP));
    testrun(1 == mock.requests);
    testrun(OV_SIP_TRANSACTION_PROCEEDING ==
            ov_sip_transactions_state(self, id));

    /* 486: Completed, timer G sends it again (T1, 2*T1, ... T2) */

    testrun(respond(self, id, 486));
    testrun(5 == mock.sent);
    testrun(486 == mock.last_code);
    testrun(OV_SIP_TRANSACTION_COMPLETED ==
            ov_sip_transactions_state(self, id));
    testrun(!ov_sip_transactions_is_pending(self, id));
    testrun(!respond(self, id, 200));

    /* sent again after T1, then after 2*T1 (at least: a machine under
     * load fires the timers later, each one is set when the one before
     * fired) */
    testrun(run_until_sent(7));
    testrun(sent_between(5, 6) >= T1 - T1 / 10);
    testrun(sent_between(6, 7) >= 2 * T1 - T1 / 10);
    testrun(486 == mock.last_code);

    size_t sent = mock.sent;

    testrun(receive_request(self, "INVITE", "z9hG4bKv1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(sent + 1 == mock.sent);
    testrun(1 == mock.requests);

    /* the ACK: Confirmed, consumed, nothing is sent any more */

    testrun(receive_request(self, "ACK", "z9hG4bKv1", "server-tag",
                            OV_SIP_TRANSPORT_UDP));
    testrun(1 == mock.requests);
    testrun(OV_SIP_TRANSACTION_CONFIRMED ==
            ov_sip_transactions_state(self, id));

    sent = mock.sent;

    testrun(receive_request(self, "ACK", "z9hG4bKv1", "server-tag",
                            OV_SIP_TRANSPORT_UDP));
    testrun(receive_request(self, "INVITE", "z9hG4bKv1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(1 == mock.requests);

    /* Timer I */

    run(T4 + 4 * T1);
    testrun(sent == mock.sent);
    testrun(0 == ov_sip_transactions_count(self));
    testrun(0 == mock.errors);

    /* Timer H: no ACK */

    testrun(receive_request(self, "INVITE", "z9hG4bKv2", NULL,
                            OV_SIP_TRANSPORT_UDP));
    id = mock.request_id;
    const uint64_t responded = now_usec();
    testrun(respond(self, id, 404));

    sent = mock.sent;

    testrun(run_until_errors(1));
    // 64*T1 after the response, a client may still send its ACK until then
    testrun(mock.error_at - responded >= 64 * T1);
    testrun(id == mock.error_id);
    testrun(!mock.error_client);
    testrun(NULL == mock.error_context);
    testrun(OV_SIP_TRANSACTION_TIMEOUT == mock.error);
    testrun(0 == ov_sip_transactions_count(self));

    /* 5, 10, 20 ms: IMPL_RESPONSE_RETRANSMITS, the client sends its INVITE
     * again for whatever got lost */

    testrun(mock.sent - sent == IMPL_RESPONSE_RETRANSMITS);

    /* 2xx (RFC 6026): Accepted. The 2xx is sent again by the TU, its
     * ACK is one for the TU, retransmissions of the INVITE are absorbed */

    testrun(receive_request(self, "INVITE", "z9hG4bKv3", NULL,
                            OV_SIP_TRANSPORT_UDP));
    id = mock.request_id;

    size_t requests = mock.requests;

    testrun(respond(self, id, 200));
    testrun(200 == mock.last_code);
    testrun(OV_SIP_TRANSACTION_ACCEPTED ==
            ov_sip_transactions_state(self, id));
    testrun(!ov_sip_transactions_is_pending(self, id));

    sent = mock.sent;

    run(T1 * 4);
    testrun(sent == mock.sent);

    testrun(respond(self, id, 200));
    testrun(sent + 1 == mock.sent);
    testrun(!respond(self, id, 486));
    testrun(!respond(self, id, 180));
    testrun(sent + 1 == mock.sent);

    testrun(receive_request(self, "INVITE", "z9hG4bKv3", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(sent + 1 == mock.sent);
    testrun(requests == mock.requests);

    /* the ACK of a 2xx has a branch of its own, but is passed with the
     * one of the INVITE too */

    testrun(receive_request(self, "ACK", "z9hG4bKv3ack", "server-tag",
                            OV_SIP_TRANSPORT_UDP));
    testrun(requests + 1 == mock.requests);
    testrun(0 == mock.request_id);
    testrun(0 == strcmp(mock.request_method, "ACK"));

    testrun(receive_request(self, "ACK", "z9hG4bKv3", "server-tag",
                            OV_SIP_TRANSPORT_UDP));
    testrun(requests + 2 == mock.requests);
    testrun(0 == mock.request_id);

    testrun(1 == ov_sip_transactions_count(self));

    /* Timer L */

    run(LONG);
    testrun(0 == ov_sip_transactions_count(self));
    testrun(1 == mock.errors);

    /* reliable: no retransmission of the response, but timer H. With the
     * ACK the transaction ends at once. */

    testrun(receive_request(self, "INVITE", "z9hG4bKv4", NULL,
                            OV_SIP_TRANSPORT_TCP));
    id = mock.request_id;
    testrun(respond(self, id, 486));

    sent = mock.sent;
    run(T1 * 4);
    testrun(sent == mock.sent);

    testrun(receive_request(self, "ACK", "z9hG4bKv4", "server-tag",
                            OV_SIP_TRANSPORT_TCP));
    run(T1);
    testrun(OV_SIP_TRANSACTION_NONE == ov_sip_transactions_state(self, id));

    testrun(receive_request(self, "INVITE", "z9hG4bKv5", NULL,
                            OV_SIP_TRANSPORT_TCP));
    id = mock.request_id;
    testrun(respond(self, id, 486));

    testrun(run_until_errors(2));
    testrun(id == mock.error_id);
    testrun(OV_SIP_TRANSACTION_TIMEOUT == mock.error);

    /* the response cannot be sent again, several times */

    testrun(receive_request(self, "INVITE", "z9hG4bKv6", NULL,
                            OV_SIP_TRANSPORT_UDP));
    id = mock.request_id;
    testrun(respond(self, id, 486));

    mock.fail = true;
    run(T1 * 20);
    mock.fail = false;

    testrun(3 == mock.errors);
    testrun(id == mock.error_id);
    testrun(!mock.error_client);
    testrun(OV_SIP_TRANSACTION_TRANSPORT_ERROR == mock.error);

    testrun(0 == ov_sip_transactions_count(self));

    testrun(NULL == ov_sip_transactions_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_server_max(void) {

    ov_sip_transactions *self = layer(1);

    testrun(receive_request(self, "OPTIONS", "z9hG4bKm1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(1 == mock.requests);
    testrun(0 == mock.sent);

    /* one more: 503 without transaction, not passed to the TU */

    testrun(receive_request(self, "INVITE", "z9hG4bKm2", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(1 == mock.requests);
    testrun(1 == mock.sent);
    testrun(503 == mock.last_code);
    testrun(1 == ov_sip_transactions_count(self));

    /* retransmissions of the one which exists are still handled, as
     * are ACKs */

    testrun(receive_request(self, "OPTIONS", "z9hG4bKm1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(1 == mock.requests);
    testrun(1 == mock.sent);

    testrun(receive_request(self, "ACK", "z9hG4bKm3", "tag",
                            OV_SIP_TRANSPORT_UDP));
    testrun(2 == mock.requests);
    testrun(0 == mock.request_id);
    testrun(1 == mock.sent);

    testrun(NULL == ov_sip_transactions_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool receive_from(ov_sip_transactions *self, const char *branch,
                         const char *host) {

    ov_sip_message *msg = request("OPTIONS", branch, NULL);
    ov_sip_peer peer = peer_of(OV_SIP_TRANSPORT_UDP);
    snprintf(peer.host, sizeof(peer.host), "%s", host);

    bool result = ov_sip_transactions_receive(self, msg, &peer);

    ov_sip_message_free(msg);
    return result;
}

/*----------------------------------------------------------------------------*/

int test_server_max_per_source(void) {

    /* One table for all: requests of one address (each transaction stays
     * up to 32 s over UDP) took every slot, nobody else got one. A limit
     * of one address may be set (here max / 8); there is none of its own
     * by default (behind a proxy all requests come from one address). */

    // not set: max
    ov_sip_transactions *self = layer(64);
    testrun(self);
    testrun(64 == self->config.max_per_source);
    testrun(NULL == ov_sip_transactions_free(self));

    self = layer_per_source(64, 8);
    testrun(self);

    char branch[32] = {0};

    uint64_t first = 0;

    // limit - 1, limit, limit + 1
    for (size_t i = 0; i < 7; i++) {
        snprintf(branch, sizeof(branch), "z9hG4bKs%zu", i);
        testrun(receive_from(self, branch, "192.0.2.7"));
        if (0 == i)
            first = mock.request_id;
    }
    testrun(7 == mock.requests);
    testrun(0 == mock.sent);

    testrun(receive_from(self, "z9hG4bKs7", "192.0.2.7"));
    testrun(8 == mock.requests);
    testrun(0 == mock.sent);

    testrun(receive_from(self, "z9hG4bKs8", "192.0.2.7"));
    testrun(8 == mock.requests);
    testrun(1 == mock.sent);
    testrun(503 == mock.last_code);
    testrun(8 == ov_sip_transactions_count(self));

    // a retransmission of one which exists is still handled
    testrun(receive_from(self, "z9hG4bKs3", "192.0.2.7"));
    testrun(8 == mock.requests);
    testrun(1 == mock.sent);

    // another address (the port does not matter, the address does)
    testrun(receive_from(self, "z9hG4bKt0", "192.0.2.8"));
    testrun(9 == mock.requests);
    testrun(receive_from(self, "z9hG4bKt1", "2001:db8::7"));
    testrun(10 == mock.requests);

    // a transaction which is gone frees its slot of the address ...
    uint64_t id = mock.request_id;
    testrun(0 != id);
    testrun(ov_sip_transactions_drop(self, id));
    testrun(9 == ov_sip_transactions_count(self));
    testrun(NULL == source_find(self, "2001:db8::7", NULL));

    testrun(0 != first);
    testrun(ov_sip_transactions_drop(self, first));
    testrun(7 == source_find(self, "192.0.2.7", NULL)->count);

    // ... and there is room again
    testrun(receive_from(self, "z9hG4bKs9", "192.0.2.7"));
    testrun(11 == mock.requests);
    testrun(1 == mock.sent);
    testrun(8 == source_find(self, "192.0.2.7", NULL)->count);

    testrun(NULL == ov_sip_transactions_free(self));

    /* A table of fewer than 8: one per address */

    self = layer_per_source(4, 1);
    testrun(self);
    testrun(receive_from(self, "z9hG4bKu0", "192.0.2.7"));
    testrun(receive_from(self, "z9hG4bKu1", "192.0.2.7"));
    testrun(1 == mock.requests);
    testrun(503 == mock.last_code);
    testrun(NULL == ov_sip_transactions_free(self));

    /* Given: max or more is no limit of its own (behind a proxy) */

    memset(&mock, 0, sizeof(mock));
    self = ov_sip_transactions_create((ov_sip_transactions_config){
        .loop = loop,
        .timer = {.t1_usec = T1, .t2_usec = T2, .t4_usec = T4, .d_usec = TD},
        .max = 4,
        .max_per_source = 4,
        .transport = {.send = mock_send},
        .tu = {.request = mock_request,
               .response = mock_response,
               .error = mock_error}});
    testrun(self);

    for (size_t i = 0; i < 5; i++) {
        snprintf(branch, sizeof(branch), "z9hG4bKv%zu", i);
        testrun(receive_from(self, branch, "192.0.2.7"));
    }
    testrun(4 == mock.requests);
    testrun(1 == mock.sent);
    testrun(503 == mock.last_code);

    testrun(NULL == ov_sip_transactions_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_transactions_find_cancelled(void) {

    ov_sip_transactions *self = layer(0);

    testrun(receive_request(self, "INVITE", "z9hG4bKc1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    uint64_t invite = mock.request_id;

    testrun(receive_request(self, "MESSAGE", "z9hG4bKc2", NULL,
                            OV_SIP_TRANSPORT_UDP));
    uint64_t message = mock.request_id;

    /* a client transaction with the branch is none to cancel */

    testrun(0 != start(self, "INVITE", "z9hG4bKc3", OV_SIP_TRANSPORT_UDP,
                       NULL));

    ov_sip_message *cancel = request("CANCEL", "z9hG4bKc1", NULL);
    testrun(invite == ov_sip_transactions_find_cancelled(self, cancel));
    testrun(0 == ov_sip_transactions_find_cancelled(self, NULL));

    /* the CANCEL is a transaction of its own, which is not found as
     * the one to cancel */

    ov_sip_peer peer = peer_of(OV_SIP_TRANSPORT_UDP);

    size_t requests = mock.requests;
    testrun(ov_sip_transactions_receive(self, cancel, &peer));
    testrun(requests + 1 == mock.requests);
    testrun(0 == strcmp(mock.request_method, "CANCEL"));

    uint64_t id = mock.request_id;
    testrun(0 != id);
    testrun(id != invite);
    testrun(OV_SIP_TRANSACTION_TRYING == ov_sip_transactions_state(self, id));
    testrun(invite == ov_sip_transactions_find_cancelled(self, cancel));

    testrun(respond(self, id, 200));
    testrun(respond(self, invite, 487));
    testrun(invite == ov_sip_transactions_find_cancelled(self, cancel));

    testrun(ov_sip_transactions_drop(self, invite));
    testrun(0 == ov_sip_transactions_find_cancelled(self, cancel));

    cancel = ov_sip_message_free(cancel);

    /* any other method */

    cancel = request("CANCEL", "z9hG4bKc2", NULL);
    testrun(message == ov_sip_transactions_find_cancelled(self, cancel));
    cancel = ov_sip_message_free(cancel);

    cancel = request("CANCEL", "z9hG4bKc3", NULL);
    testrun(0 == ov_sip_transactions_find_cancelled(self, cancel));
    cancel = ov_sip_message_free(cancel);

    cancel = request("CANCEL", "z9hG4bKc4", NULL);
    testrun(0 == ov_sip_transactions_find_cancelled(self, cancel));
    cancel = ov_sip_message_free(cancel);

    /* no CANCEL */

    cancel = request("BYE", "z9hG4bKc2", NULL);
    testrun(0 == ov_sip_transactions_find_cancelled(self, cancel));
    cancel = ov_sip_message_free(cancel);

    cancel = response(200, "CANCEL", "z9hG4bKc2", NULL);
    testrun(0 == ov_sip_transactions_find_cancelled(self, cancel));
    cancel = ov_sip_message_free(cancel);

    testrun(NULL == ov_sip_transactions_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_server_rfc2543(void) {

    /* A branch without the magic cookie (or none): matching with
     * Request-URI, To tag, From tag, Call-ID, CSeq and topmost Via */

    ov_sip_transactions *self = layer(0);

    testrun(receive_request(self, "INVITE", "old1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(1 == mock.requests);
    testrun(1 == mock.sent);

    uint64_t id = mock.request_id;
    testrun(self->first->rfc2543);

    /* retransmission */

    testrun(receive_request(self, "INVITE", "old1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(1 == mock.requests);
    testrun(2 == mock.sent);
    testrun(1 == ov_sip_transactions_count(self));

    /* another To tag: another request (a re-INVITE) */

    testrun(receive_request(self, "INVITE", "old1", "dialog",
                            OV_SIP_TRANSPORT_UDP));
    testrun(2 == mock.requests);
    testrun(2 == ov_sip_transactions_count(self));
    testrun(ov_sip_transactions_drop(self, mock.request_id));

    /* CANCEL */

    ov_sip_message *cancel = request("CANCEL", "old1", NULL);
    testrun(id == ov_sip_transactions_find_cancelled(self, cancel));
    cancel = ov_sip_message_free(cancel);

    cancel = request("CANCEL", "old1", "dialog");
    testrun(0 == ov_sip_transactions_find_cancelled(self, cancel));
    cancel = ov_sip_message_free(cancel);

    /* the ACK is matched with the To tag of the response */

    testrun(respond(self, id, 486));
    testrun(OV_SIP_TRANSACTION_COMPLETED ==
            ov_sip_transactions_state(self, id));

    testrun(receive_request(self, "ACK", "old1", "some-other-tag",
                            OV_SIP_TRANSPORT_UDP));
    testrun(OV_SIP_TRANSACTION_COMPLETED ==
            ov_sip_transactions_state(self, id));
    testrun(3 == mock.requests);
    testrun(0 == mock.request_id);

    testrun(receive_request(self, "ACK", "old1", "server-tag",
                            OV_SIP_TRANSPORT_UDP));
    testrun(OV_SIP_TRANSACTION_CONFIRMED ==
            ov_sip_transactions_state(self, id));
    testrun(3 == mock.requests);

    /* without any branch */

    ov_sip_message *msg =
        parse("OPTIONS sip:bob@biloxi.example.com SIP/2.0\r\n"
              "Via: SIP/2.0/UDP client.example.com:5060\r\n"
              "To: Bob <sip:bob@biloxi.example.com>\r\n"
              "From: Alice <sip:alice@atlanta.example.com>;tag=9fxced76sl\r\n"
              "Call-ID: 3848276298220188511@atlanta.example.com\r\n"
              "CSeq: 2 OPTIONS\r\n\r\n");
    testrun(msg);

    ov_sip_peer peer = peer_of(OV_SIP_TRANSPORT_UDP);

    testrun(ov_sip_transactions_receive(self, msg, &peer));
    testrun(4 == mock.requests);
    testrun(ov_sip_transactions_receive(self, msg, &peer));
    testrun(4 == mock.requests);

    msg = ov_sip_message_free(msg);

    testrun(NULL == ov_sip_transactions_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_many(void) {

    /* More transactions than buckets: each one is found, and gone with
     * its timer */

    ov_sip_transactions *self = layer(0);

    const size_t many = 3 * IMPL_BUCKETS;
    char branch[64] = {0};

    for (size_t i = 0; i < many; i++) {

        snprintf(branch, sizeof(branch), "z9hG4bKmany%zu", i);
        testrun(0 != start(self, "OPTIONS", branch, OV_SIP_TRANSPORT_TCP,
                           NULL));
    }

    testrun(many == ov_sip_transactions_count(self));
    testrun(many == mock.sent);

    for (size_t i = 0; i < many; i++) {

        snprintf(branch, sizeof(branch), "z9hG4bKmany%zu", i);
        testrun(receive_response(self, 200, "OPTIONS", branch, "t"));
    }

    testrun(many == mock.responses);

    // gone with their timers (late ones on a machine under load)
    testrun(run_until_cond(no_transactions, self));
    testrun(0 == ov_sip_transactions_count(self));
    testrun(NULL == self->first);
    testrun(NULL == self->last);

    for (size_t i = 0; i < IMPL_BUCKETS; i++)
        testrun(NULL == self->bucket[i]);

    testrun(0 == mock.errors);

    testrun(NULL == ov_sip_transactions_free(self));

    loop = ov_event_loop_free(loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_schedule_per_message(void) {

    /* Each message received (also one rejected statelessly with 503) set
     * the timer: all transactions were searched for the earliest deadline
     * each time. Only the timer searches them now. */

    const size_t max = 64;
    ov_sip_transactions *self = layer(max);
    testrun(self);

    char branch[64] = {0};

    for (size_t i = 0; i < max; i++) {
        snprintf(branch, sizeof(branch), "z9hG4bKsched%zu", i);
        testrun(receive_request(self, "OPTIONS", branch, NULL,
                                OV_SIP_TRANSPORT_UDP));
    }

    // (some slots are kept for transactions of this side)
    const size_t count = ov_sip_transactions_count(self);
    testrun(count > 0);
    testrun(max > count);
    testrun(OV_TIMER_INVALID != self->timer);

    uint64_t earliest = 0;
    for (Transaction *txn = self->first; txn; txn = txn->next)
        if ((0 == earliest) || (txn->timeout_at < earliest))
            earliest = txn->timeout_at;

    testrun(earliest == self->timer_at);

    const uint64_t scans = self->scans;

    for (size_t i = 0; i < 1000; i++) {

        // stateless 503: the table is full
        snprintf(branch, sizeof(branch), "z9hG4bKflood%zu", i);
        testrun(receive_request(self, "OPTIONS", branch, NULL,
                                OV_SIP_TRANSPORT_UDP));

        // a retransmission of one which is there
        snprintf(branch, sizeof(branch), "z9hG4bKsched%zu", i % count);
        testrun(receive_request(self, "OPTIONS", branch, NULL,
                                OV_SIP_TRANSPORT_UDP));
    }

    testrun(scans == self->scans);
    testrun(count == ov_sip_transactions_count(self));
    testrun(earliest == self->timer_at);

    /* An earlier deadline moves the timer, a later one does not */

    Transaction *txn = self->first;
    set_timeout(self, txn, earliest - 1000);
    schedule(self);
    testrun(earliest - 1000 == self->timer_at);
    set_timeout(self, txn, earliest + 1000);
    schedule(self);
    testrun(earliest - 1000 == self->timer_at);
    testrun(scans == self->scans);

    /* The timer expires (too early, nothing is due): it searches them all
     * once and is set to the earliest deadline again. (Each deadline later
     * than this test can take: of a slow run, with sanitizers, the ones of
     * above, 8 * T1 with half of the table taken, were due already.) */

    const uint64_t later = now_usec() + 600 * 1000 * 1000;
    uint64_t k = 0;
    for (Transaction *t = self->first; t; t = t->next) {
        set_timeout(self, t, later + 1000 * (k++));
        testrun(0 == t->retransmit_at);
    }

    earliest = later;

    uint32_t timer = self->timer;
    ov_event_loop_timer_unset(loop, timer, NULL);
    timer_callback(timer, self);
    testrun(scans + 1 == self->scans);
    testrun(earliest == self->timer_at);
    testrun(count == ov_sip_transactions_count(self));

    testrun(NULL == ov_sip_transactions_free(self));

    return testrun_log_success();
}

static ov_sip_transactions *reentrant_target = NULL;
static bool reentrant_freed = false;

static void tu_request_free_self(void *userdata, uint64_t id,
                                 const ov_sip_message *msg,
                                 const ov_sip_peer *source) {
    UNUSED(userdata);
    UNUSED(id);
    UNUSED(msg);
    UNUSED(source);
    if (reentrant_target) {
        reentrant_target = ov_sip_transactions_free(reentrant_target);
        reentrant_freed = true;
    }
}

static void tu_response_free_self(void *userdata, uint64_t id, void *context,
                                  const ov_sip_message *msg,
                                  const ov_sip_peer *source) {
    UNUSED(userdata);
    UNUSED(id);
    UNUSED(context);
    UNUSED(msg);
    UNUSED(source);
    if (reentrant_target) {
        reentrant_target = ov_sip_transactions_free(reentrant_target);
        reentrant_freed = true;
    }
}

static void tu_error_free_self(void *userdata, uint64_t id, void *context,
                               bool client, ov_sip_transaction_error error) {
    UNUSED(userdata);
    UNUSED(id);
    UNUSED(context);
    UNUSED(client);
    UNUSED(error);
    if (reentrant_target) {
        reentrant_target = ov_sip_transactions_free(reentrant_target);
        reentrant_freed = true;
    }
}

/*----------------------------------------------------------------------------*/

int test_invite_expired(void) {

    /* An INVITE in Proceeding has 360*T1 for its final response. The TU
     * is told while the transaction is still there. */

    const uint64_t t1 = 2 * 1000;
    const uint64_t time = 360 * t1;

    ov_sip_transactions *self = layer(0);
    self->config.timer.t1_usec = t1;

    mock.expired_layer = self;

    /* 1. Server: answered by the TU when it is told */

    mock.expired_answer = 480;

    const uint64_t received = now_usec();
    testrun(receive_request(self, "INVITE", "z9hG4bKe1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    uint64_t id = mock.request_id;

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (0 == mock.errors) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        run(50 * 1000);

    testrun(1 == mock.errors);
    testrun(id == mock.error_id);
    testrun(!mock.error_client);
    testrun(mock.error_at - received >= time);
    testrun(OV_SIP_TRANSACTION_EXPIRED == mock.error);
    testrun(OV_SIP_TRANSACTION_PROCEEDING == mock.expired_state);
    testrun(480 == mock.last_code);

    testrun(receive_request(self, "ACK", "z9hG4bKe1", "server-tag",
                            OV_SIP_TRANSPORT_UDP));
    run(T4 + 20 * 1000);
    testrun(OV_SIP_TRANSACTION_NONE == ov_sip_transactions_state(self, id));
    testrun(1 == mock.errors);

    /* 2. Server: each provisional response starts the time anew ... */

    mock.expired_answer = 0;
    mock.errors = 0;

    uint64_t begin = now_usec();
    uint64_t last = begin;

    testrun(receive_request(self, "INVITE", "z9hG4bKe2", NULL,
                            OV_SIP_TRANSPORT_UDP));
    id = mock.request_id;

    while ((0 == mock.errors) && (now_usec() - begin < 10 * time)) {

        if (now_usec() - last > time / 4) {
            testrun(respond(self, id, 180));
            last = now_usec();
        }

        run(10 * 1000);
    }

    /* ... up to four times the time. Not answered by the TU: dropped */

    testrun(1 == mock.errors);
    testrun(id == mock.error_id);
    testrun(OV_SIP_TRANSACTION_EXPIRED == mock.error);
    testrun(now_usec() - begin >= 4 * time);
    testrun(OV_SIP_TRANSACTION_NONE == ov_sip_transactions_state(self, id));
    testrun(0 == ov_sip_transactions_count(self));

    /* 3. Client: the transaction waits for another 64*T1, whatever
     * provisional response is received */

    mock.errors = 0;
    mock.responses = 0;
    id = start(self, "INVITE", "z9hG4bKe3", OV_SIP_TRANSPORT_UDP, &mock);
    testrun(0 != id);
    testrun(receive_response(self, 180, "INVITE", "z9hG4bKe3", "t"));

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (0 == mock.errors) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        run(10 * 1000);

    testrun(1 == mock.errors);
    testrun(id == mock.error_id);
    testrun(mock.error_client);
    testrun(&mock == mock.error_context);
    testrun(OV_SIP_TRANSACTION_EXPIRED == mock.error);
    testrun(OV_SIP_TRANSACTION_PROCEEDING == mock.expired_state);
    testrun(OV_SIP_TRANSACTION_PROCEEDING ==
            ov_sip_transactions_state(self, id));

    testrun(receive_response(self, 180, "INVITE", "z9hG4bKe3", "t"));
    testrun(run_until_errors(2));
    testrun(OV_SIP_TRANSACTION_TIMEOUT == mock.error);
    testrun(OV_SIP_TRANSACTION_NONE == ov_sip_transactions_state(self, id));

    /* 4. Client: a final response in this time is passed on */

    mock.errors = 0;
    id = start(self, "INVITE", "z9hG4bKe4", OV_SIP_TRANSPORT_UDP, &mock);
    testrun(0 != id);
    testrun(receive_response(self, 180, "INVITE", "z9hG4bKe4", "t"));

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (0 == mock.errors) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        run(10 * 1000);

    testrun(1 == mock.errors);
    testrun(receive_response(self, 200, "INVITE", "z9hG4bKe4", "t"));
    testrun(id == mock.response_id);
    testrun(200 == mock.response_code);
    testrun(OV_SIP_TRANSACTION_ACCEPTED == ov_sip_transactions_state(self, id));
    testrun(!ov_sip_transactions_cancelled(self, id));

    /* 5. Client: cancelled, 64*T1 are left whatever provisional responses
     * there are, and it is not told to cancel it */

    self->config.timer.t1_usec = 2 * 1000;
    mock.errors = 0;
    id = start(self, "INVITE", "z9hG4bKe5", OV_SIP_TRANSPORT_UDP, &mock);
    testrun(0 != id);
    testrun(receive_response(self, 180, "INVITE", "z9hG4bKe5", "t"));
    testrun(!ov_sip_transactions_cancelled(NULL, id));
    testrun(!ov_sip_transactions_cancelled(self, id + 1));
    testrun(ov_sip_transactions_cancelled(self, id));

    begin = now_usec();

    while ((0 == mock.errors) && (now_usec() - begin < 1000 * 1000)) {
        testrun(receive_response(self, 180, "INVITE", "z9hG4bKe5", "t"));
        run(10 * 1000);
    }

    testrun(1 == mock.errors);
    testrun(OV_SIP_TRANSACTION_TIMEOUT == mock.error);
    testrun(now_usec() - begin >= 64 * 2 * 1000);
    testrun(now_usec() - begin < 360 * 2 * 1000);
    testrun(OV_SIP_TRANSACTION_NONE == ov_sip_transactions_state(self, id));

    testrun(NULL == ov_sip_transactions_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_hardening_regressions(void) {

    /* 1. Case-insensitive Via branch matching (RFC 3261 §7.3.1) */
    ov_sip_transactions *self = layer(0);

    testrun(receive_request(self, "OPTIONS", "z9hG4bKCaseMix1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(1 == mock.requests);
    testrun(1 == ov_sip_transactions_count(self));

    /* Retransmission with different case in branch matches the same txn */
    testrun(receive_request(self, "OPTIONS", "z9hG4bKcasemix1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(1 == mock.requests);
    testrun(1 == ov_sip_transactions_count(self));

    /* Client side: request sent with mixed case, response with lower case */
    uint64_t cid =
        start(self, "OPTIONS", "z9hG4bKCliMix2", OV_SIP_TRANSPORT_TCP, NULL);
    testrun(0 != cid);
    testrun(receive_response(self, 200, "OPTIONS", "z9hG4bKclimix2", "t1"));
    testrun(1 == mock.responses);

    /* 2. Server non-INVITE stall timeout (64*T1) reclaims unanswered txn */
    testrun(receive_request(self, "OPTIONS", "z9hG4bKStallSrv1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    uint64_t stall_id = mock.request_id;
    testrun(0 != stall_id);
    testrun(OV_SIP_TRANSACTION_TRYING ==
            ov_sip_transactions_state(self, stall_id));
    run(T1 * 70);
    testrun(OV_SIP_TRANSACTION_NONE ==
            ov_sip_transactions_state(self, stall_id));
    testrun(0 == ov_sip_transactions_count(self));

    testrun(NULL == ov_sip_transactions_free(self));

    /* 3. Re-entrant ov_sip_transactions_free() inside TU callbacks */
    if (!loop)
        loop = ov_event_loop_default(ov_event_loop_config_default());

    /* 3a: free inside tu.request */
    reentrant_freed = false;
    reentrant_target = ov_sip_transactions_create((ov_sip_transactions_config){
        .loop = loop,
        .timer = {.t1_usec = T1, .t2_usec = T2, .t4_usec = T4, .d_usec = TD},
        .transport = {.userdata = &mock, .send = mock_send},
        .tu = {.request = tu_request_free_self,
               .response = mock_response,
               .error = mock_error},
    });
    testrun(NULL != reentrant_target);
    testrun(receive_request(reentrant_target, "OPTIONS", "z9hG4bKReent1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(reentrant_freed && (NULL == reentrant_target));

    /* 3b: free inside tu.response */
    reentrant_freed = false;
    reentrant_target = ov_sip_transactions_create((ov_sip_transactions_config){
        .loop = loop,
        .timer = {.t1_usec = T1, .t2_usec = T2, .t4_usec = T4, .d_usec = TD},
        .transport = {.userdata = &mock, .send = mock_send},
        .tu = {.request = mock_request,
               .response = tu_response_free_self,
               .error = mock_error},
    });
    testrun(NULL != reentrant_target);
    testrun(0 != start(reentrant_target, "OPTIONS", "z9hG4bKReent2",
                       OV_SIP_TRANSPORT_TCP, NULL));
    testrun(receive_response(reentrant_target, 200, "OPTIONS", "z9hG4bKReent2",
                             "t"));
    testrun(reentrant_freed && (NULL == reentrant_target));

    /* 3c: free inside tu.error (timer expiry) */
    reentrant_freed = false;
    reentrant_target = ov_sip_transactions_create((ov_sip_transactions_config){
        .loop = loop,
        .timer = {.t1_usec = T1, .t2_usec = T2, .t4_usec = T4, .d_usec = TD},
        .transport = {.userdata = &mock, .send = mock_send},
        .tu = {.request = mock_request,
               .response = mock_response,
               .error = tu_error_free_self},
    });
    testrun(NULL != reentrant_target);
    testrun(0 != start(reentrant_target, "OPTIONS", "z9hG4bKReent3",
                       OV_SIP_TRANSPORT_UDP, NULL));
    run(T1 * 70);
    testrun(reentrant_freed && (NULL == reentrant_target));

    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      KEYS, EDGES OF THE STATE MACHINES
 *
 *      ------------------------------------------------------------------------
 */

int test_transaction_keys(void) {

    /* nothing to format is no key */

    testrun(NULL == key_format("%s", ""));

    /* the magic cookie alone is no branch of RFC 3261 */

    testrun(!has_magic_cookie(ov_sip_pointer_from_string("z9hG4bK")));
    testrun(has_magic_cookie(ov_sip_pointer_from_string("z9hG4bKa")));
    testrun(!has_magic_cookie(ov_sip_pointer_from_string("a9hG4bKab")));
    testrun(!has_magic_cookie((ov_memory_pointer){0}));

    /* server: branch, sent-by and method, without case but for the
     * method. An ACK is of the transaction of its INVITE. */

    bool rfc2543 = true;

    ov_sip_message *msg = request("ACK", "z9hG4bKKeyOne", NULL);
    testrun(msg);

    char *key = server_key(msg, NULL, &rfc2543);
    testrun(key);
    testrun(!rfc2543);
    testrun(0 == strcmp(key, "s|z9hg4bkkeyone|client.example.com:5060|INVITE"));
    free(key);

    /* without the flag */

    key = server_key(msg, NULL, NULL);
    testrun(key);
    testrun(0 == strcmp(key, "s|z9hg4bkkeyone|client.example.com:5060|INVITE"));
    free(key);

    /* a method given is the one used */

    key = server_key(msg, "BYE", &rfc2543);
    testrun(key);
    testrun(0 == strcmp(key, "s|z9hg4bkkeyone|client.example.com:5060|BYE"));
    free(key);

    /* client: branch and method of CSeq */

    key = client_key(msg);
    testrun(key);
    testrun(0 == strcmp(key, "c|z9hg4bkkeyone|ACK"));
    free(key);

    msg = ov_sip_message_free(msg);

    /* RFC 2543: Request-URI, From tag (none here), Call-ID, CSeq number,
     * topmost Via, method */

    msg = parse("OPTIONS sip:bob@biloxi.example.com SIP/2.0\r\n"
                "Via: SIP/2.0/UDP h.example.com\r\n"
                "To: Bob <sip:bob@biloxi.example.com>\r\n"
                "From: Alice <sip:alice@atlanta.example.com>\r\n"
                "Call-ID: cid@x\r\n"
                "CSeq: 7 OPTIONS\r\n\r\n");
    testrun(msg);

    rfc2543 = false;
    key = server_key(msg, NULL, &rfc2543);
    testrun(key);
    testrun(rfc2543);
    testrun(0 == strcmp(key, "o|26:sip:bob@biloxi.example.com|0:|5:cid@x|7|"
                             "25:SIP/2.0/UDP h.example.com|OPTIONS"));
    free(key);

    key = server_key(msg, "INVITE", NULL);
    testrun(key);
    testrun(0 == strncmp(key, "o|26:sip:bob@biloxi.example.com|0:|5:cid@x|7|",
                         45));
    testrun(0 == strcmp(key + strlen(key) - 7, "|INVITE"));
    free(key);

    /* no branch: no key of a client transaction */

    testrun(NULL == client_key(msg));

    msg = ov_sip_message_free(msg);

    /* RFC 2543 without Call-ID, without CSeq, without From */

    msg = parse("OPTIONS sip:bob@biloxi.example.com SIP/2.0\r\n"
                "Via: SIP/2.0/UDP h.example.com\r\n"
                "From: Alice <sip:alice@atlanta.example.com>;tag=1\r\n"
                "CSeq: 7 OPTIONS\r\n\r\n");
    testrun(msg);
    testrun(NULL == server_key(msg, NULL, &rfc2543));
    msg = ov_sip_message_free(msg);

    msg = parse("OPTIONS sip:bob@biloxi.example.com SIP/2.0\r\n"
                "Via: SIP/2.0/UDP h.example.com\r\n"
                "From: Alice <sip:alice@atlanta.example.com>;tag=1\r\n"
                "Call-ID: cid@x\r\n\r\n");
    testrun(msg);
    testrun(NULL == server_key(msg, NULL, &rfc2543));
    testrun(NULL == client_key(msg));
    msg = ov_sip_message_free(msg);

    msg = parse("OPTIONS sip:bob@biloxi.example.com SIP/2.0\r\n"
                "Via: SIP/2.0/UDP h.example.com\r\n"
                "Call-ID: cid@x\r\n"
                "CSeq: 7 OPTIONS\r\n\r\n");
    testrun(msg);
    testrun(NULL == server_key(msg, NULL, &rfc2543));
    msg = ov_sip_message_free(msg);

    /* no Via at all */

    msg = parse("OPTIONS sip:bob@biloxi.example.com SIP/2.0\r\n"
                "From: Alice <sip:alice@atlanta.example.com>;tag=1\r\n"
                "Call-ID: cid@x\r\n"
                "CSeq: 7 OPTIONS\r\n\r\n");
    testrun(msg);
    testrun(NULL == server_key(msg, NULL, &rfc2543));
    testrun(NULL == server_key(msg, NULL, NULL));
    testrun(NULL == client_key(msg));

    /* To tags */

    ov_sip_message *plain = request("INVITE", "old", NULL);
    ov_sip_message *one = request("INVITE", "old", "one");
    ov_sip_message *two = request("INVITE", "old", "two");
    testrun(plain && one && two);

    testrun(to_tag_matches(plain, plain));
    testrun(to_tag_matches(one, one));
    testrun(!to_tag_matches(one, two));
    testrun(!to_tag_matches(plain, one));
    testrun(!to_tag_matches(one, plain));

    /* msg is without To */

    testrun(!to_tag_matches(msg, one));
    testrun(!to_tag_matches(one, msg));

    msg = ov_sip_message_free(msg);
    plain = ov_sip_message_free(plain);
    one = ov_sip_message_free(one);
    two = ov_sip_message_free(two);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* key of the server transaction of a request built of its parts, NULL if
 * the request is not parsed */
static char *key_of_parts(const char *uri, const char *via, const char *from,
                          const char *call_id, const char *cseq) {

    char buffer[1024] = {0};

    snprintf(buffer, sizeof(buffer),
             "OPTIONS %s SIP/2.0\r\n"
             "Via: %s\r\n"
             "To: Bob <sip:bob@biloxi.example.com>\r\n"
             "From: %s\r\n"
             "Call-ID: %s\r\n"
             "CSeq: %s OPTIONS\r\n\r\n",
             uri, via, from, call_id, cseq);

    ov_sip_message *msg = parse(buffer);
    if (!msg)
        return NULL;

    char *key = server_key(msg, NULL, NULL);
    ov_sip_message_free(msg);
    return key;
}

/*----------------------------------------------------------------------------*/

int test_transaction_keys_are_unambiguous(void) {

    /* The parts of a key were joined with '|', which is no byte of a token
     * but one of a quoted parameter value, of a Call-ID and of an URI:
     * requests which differ in two parts had the same key, the second one
     * was taken as a retransmission of the first. */

    struct {

        const char *uri;
        const char *via;
        const char *from;
        const char *call_id;
        const char *cseq;

        /* a key is made: the request is parsed (a Call-ID with a space,
         * an empty one, an URI with '|' are refused before) */
        bool parsed;

    } parts[] = {

        /* RFC 2543: the '|' moves between From tag and Call-ID */
        {"sip:a@b", "SIP/2.0/UDP h.example.com", "<sip:a@c>;tag=\"x|t\"",
         "c", "7", true},
        {"sip:a@b", "SIP/2.0/UDP h.example.com", "<sip:a@c>;tag=x", "t|c",
         "7", true},
        {"sip:a@b", "SIP/2.0/UDP h.example.com", "<sip:a@c>;tag=\"x|t|c\"",
         "", "7", false},

        /* ... between Request-URI and From tag (if such an URI is parsed) */
        {"sip:a@b|x", "SIP/2.0/UDP h.example.com", "<sip:a@c>;tag=t", "c",
         "7", false},
        {"sip:a@b", "SIP/2.0/UDP h.example.com", "<sip:a@c>;tag=\"b|x|t\"",
         "c", "7", true},

        /* ... between Call-ID, CSeq and Via */
        {"sip:a@b", "SIP/2.0/UDP h.example.com", "<sip:a@c>;tag=t",
         "c|7|SIP/2.0/UDP h.example.com;x=\"", "8", false},
        {"sip:a@b", "SIP/2.0/UDP h.example.com;x=\"|8|SIP/2.0/UDP h.example.com\"", "<sip:a@c>;tag=t",
         "c", "7", true},
        {"sip:a@b", "SIP/2.0/UDP h.example.com;x=\"\"", "<sip:a@c>;tag=t",
         "c|7|SIP/2.0/UDP h.example.com;x=\"", "8", false},
        {"sip:a@b", "SIP/2.0/UDP h.example.com", "<sip:a@c>;tag=t",
         "c|7|SIP/2.0/UDP h.example.com", "7", false},

        /* RFC 3261: branch (quoted), sent-by and method */
        {"sip:a@b", "SIP/2.0/UDP h.example.com:5060;branch=z9hG4bKa", "<sip:a@c>;tag=t", "c", "7", true},
        {"sip:a@b", "SIP/2.0/UDP h.example.com:5060;branch=\"z9hG4bKa|h.example.com:5060\"",
         "<sip:a@c>;tag=t", "c", "7", true},
        {"sip:a@b", "SIP/2.0/UDP h.example.com:5060;branch=\"z9hG4bKa|h.example.com:5060|OPTIONS\"",
         "<sip:a@c>;tag=t", "c", "7", true},
        {"sip:a@b", "SIP/2.0/UDP h.example.com;branch=\"z9hG4bKa|h.example.com:5060|OPTIONS\"",
         "<sip:a@c>;tag=t", "c", "7", true},
        {"sip:a@b", "SIP/2.0/UDP h.example.com:50;branch=\"z9hG4bKa|h.example.com:5060|OPTIONS\"",
         "<sip:a@c>;tag=t", "c", "7", true},
        {"sip:a@b", "SIP/2.0/UDP [::1]:5;branch=z9hG4bKa", "<sip:a@c>;tag=t", "c", "7", true},
        {"sip:a@b", "SIP/2.0/UDP [::1:5];branch=z9hG4bKa", "<sip:a@c>;tag=t", "c", "7", true},
        {"sip:a@b", "SIP/2.0/UDP [::1:5]:1;branch=z9hG4bKa", "<sip:a@c>;tag=t", "c", "7", true},
    };

    const size_t count = sizeof(parts) / sizeof(parts[0]);

    char *keys[sizeof(parts) / sizeof(parts[0])] = {0};
    size_t made = 0;

    for (size_t i = 0; i < count; i++) {

        keys[i] = key_of_parts(parts[i].uri, parts[i].via, parts[i].from,
                               parts[i].call_id, parts[i].cseq);
        if (keys[i])
            made++;

        if (parts[i].parsed != (NULL != keys[i])) {
            fprintf(stderr, "case %zu: %s\n", i,
                    keys[i] ? "parsed" : "NOT parsed");
            testrun(false);
        }
    }

    bool unique = true;

    for (size_t i = 0; i < count; i++) {

        for (size_t k = i + 1; k < count; k++) {

            if (keys[i] && keys[k] && (0 == strcmp(keys[i], keys[k]))) {
                fprintf(stderr, "same key for %zu and %zu: %s\n", i, k,
                        keys[i]);
                unique = false;
            }
        }
    }

    for (size_t i = 0; i < count; i++)
        free(keys[i]);

    // the keys of those which are parsed were compared
    testrun(12 == made);
    testrun(unique);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_create_ack(void) {

    ov_sip_message *req = request("INVITE", "z9hG4bKack1", NULL);
    ov_sip_message *res = response(486, "INVITE", "z9hG4bKack1", "their-tag");
    testrun(req && res);

    ov_sip_message *ack = create_ack(req, res);
    testrun(ack);

    testrun(!ov_sip_message_is_response(ack));
    testrun(ov_sip_message_method_is(ack, OV_SIP_METHOD_ACK));
    testrun(ov_sip_pointer_equals(ack->request.uri,
                                  "sip:bob@biloxi.example.com"));

    /* a single Via: the one of the request */

    size_t index = 0;
    const ov_sip_header *header =
        ov_sip_message_header_next(ack, OV_SIP_VIA, &index);
    testrun(header);
    testrun(ov_sip_pointer_equals(
        header->value, "SIP/2.0/UDP Client.Example.com:5060;branch=z9hG4bKack1"));
    testrun(NULL == ov_sip_message_header_next(ack, OV_SIP_VIA, &index));

    /* Route and From of the request, the To of the response */

    header = ov_sip_message_header(ack, OV_SIP_ROUTE);
    testrun(header);
    testrun(ov_sip_pointer_equals(header->value, "<sip:proxy.example.com;lr>"));

    header = ov_sip_message_header(ack, OV_SIP_TO);
    testrun(header);
    testrun(ov_sip_pointer_equals(
        header->value, "Bob <sip:bob@biloxi.example.com>;tag=their-tag"));

    header = ov_sip_message_header(ack, OV_SIP_FROM);
    testrun(header);
    testrun(ov_sip_pointer_equals(
        header->value,
        "Alice <sip:alice@atlanta.example.com>;tag=9fxced76sl"));

    header = ov_sip_message_header(ack, OV_SIP_CALL_ID);
    testrun(header);
    testrun(ov_sip_pointer_equals(
        header->value, "3848276298220188511@atlanta.example.com"));

    header = ov_sip_message_header(ack, OV_SIP_CSEQ);
    testrun(header);
    testrun(ov_sip_pointer_equals(header->value, "1 ACK"));

    header = ov_sip_message_header(ack, OV_SIP_MAX_FORWARDS);
    testrun(header);
    testrun(ov_sip_pointer_equals(header->value, "70"));

    /* the ACK is a valid request */

    testrun(ov_sip_message_validate(ack, NULL));

    ack = ov_sip_message_free(ack);

    /* a response without To */

    ov_sip_message *broken = parse("SIP/2.0 486 Busy\r\n"
                                   "CSeq: 1 INVITE\r\n\r\n");
    testrun(broken);
    testrun(NULL == create_ack(req, broken));
    broken = ov_sip_message_free(broken);

    /* requests without From, Call-ID, CSeq, Via */

    broken = parse("INVITE sip:bob@biloxi.example.com SIP/2.0\r\n"
                   "Via: SIP/2.0/UDP h.example.com;branch=z9hG4bKack2\r\n"
                   "Call-ID: cid@x\r\n"
                   "CSeq: 1 INVITE\r\n\r\n");
    testrun(broken);
    testrun(NULL == create_ack(broken, res));
    broken = ov_sip_message_free(broken);

    broken = parse("INVITE sip:bob@biloxi.example.com SIP/2.0\r\n"
                   "Via: SIP/2.0/UDP h.example.com;branch=z9hG4bKack2\r\n"
                   "From: Alice <sip:alice@atlanta.example.com>;tag=1\r\n"
                   "CSeq: 1 INVITE\r\n\r\n");
    testrun(broken);
    testrun(NULL == create_ack(broken, res));
    broken = ov_sip_message_free(broken);

    broken = parse("INVITE sip:bob@biloxi.example.com SIP/2.0\r\n"
                   "Via: SIP/2.0/UDP h.example.com;branch=z9hG4bKack2\r\n"
                   "From: Alice <sip:alice@atlanta.example.com>;tag=1\r\n"
                   "Call-ID: cid@x\r\n\r\n");
    testrun(broken);
    testrun(NULL == create_ack(broken, res));
    broken = ov_sip_message_free(broken);

    broken = parse("INVITE sip:bob@biloxi.example.com SIP/2.0\r\n"
                   "From: Alice <sip:alice@atlanta.example.com>;tag=1\r\n"
                   "Call-ID: cid@x\r\n"
                   "CSeq: 1 INVITE\r\n\r\n");
    testrun(broken);
    testrun(NULL == create_ack(broken, res));
    broken = ov_sip_message_free(broken);

    req = ov_sip_message_free(req);
    res = ov_sip_message_free(res);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_request_receive_edges(void) {

    /* T2 is never less than T1 */

    ov_sip_transactions *self = layer(0);
    ov_sip_transactions_config config = self->config;
    testrun(NULL == ov_sip_transactions_free(self));

    config.timer.t1_usec = 9000;
    config.timer.t2_usec = 3000;

    self = ov_sip_transactions_create(config);
    testrun(self);
    testrun(9000 == self->config.timer.t1_usec);
    testrun(9000 == self->config.timer.t2_usec);
    testrun(NULL == ov_sip_transactions_free(self));

    self = layer(0);

    ov_sip_peer peer = peer_of(OV_SIP_TRANSPORT_UDP);

    /* what is no request to start a client transaction with */

    ov_sip_message *msg = response(200, "OPTIONS", "z9hG4bKr1", "t");
    testrun(msg);
    testrun(0 == ov_sip_transactions_request(self, msg, &peer, NULL));
    msg = ov_sip_message_free(msg);

    msg = request("ACK", "z9hG4bKr1", NULL);
    testrun(msg);
    testrun(0 == ov_sip_transactions_request(self, msg, &peer, NULL));
    msg = ov_sip_message_free(msg);

    msg = request("OPTIONS", "nocookie", NULL);
    testrun(msg);
    testrun(0 == ov_sip_transactions_request(self, msg, &peer, NULL));
    testrun(0 == ov_sip_transactions_request(self, msg, NULL, NULL));
    msg = ov_sip_message_free(msg);

    testrun(0 == mock.sent);
    testrun(0 == ov_sip_transactions_count(self));
    testrun(OV_TIMER_INVALID == self->timer);

    /* the transport does not send: no transaction */

    mock.fail = true;
    testrun(0 == start(self, "OPTIONS", "z9hG4bKr2", OV_SIP_TRANSPORT_UDP,
                       NULL));
    testrun(0 == ov_sip_transactions_count(self));
    testrun(NULL == self->first);
    testrun(NULL == self->last);
    mock.fail = false;

    /* the branch is free again */

    uint64_t id =
        start(self, "OPTIONS", "z9hG4bKr2", OV_SIP_TRANSPORT_UDP, NULL);
    testrun(0 != id);
    testrun(1 == mock.sent);
    testrun(OV_TIMER_INVALID != self->timer);

    /* receive: nothing, no source, an invalid message (From with a tag
     * without value), a response without branch, a response of nobody */

    msg = response(200, "OPTIONS", "z9hG4bKr2", "t");
    testrun(msg);
    testrun(!ov_sip_transactions_receive(self, NULL, &peer));
    testrun(!ov_sip_transactions_receive(self, msg, NULL));
    msg = ov_sip_message_free(msg);

    msg = parse("OPTIONS sip:bob@biloxi.example.com SIP/2.0\r\n"
                "Via: SIP/2.0/UDP h.example.com;branch=z9hG4bKr3\r\n"
                "To: Bob <sip:bob@biloxi.example.com>\r\n"
                "From: Alice <sip:alice@atlanta.example.com>;tag\r\n"
                "Call-ID: cid@x\r\n"
                "CSeq: 7 OPTIONS\r\n\r\n");
    testrun(msg);
    testrun(!ov_sip_transactions_receive(self, msg, &peer));
    msg = ov_sip_message_free(msg);

    msg = parse("SIP/2.0 200 OK\r\n"
                "Via: SIP/2.0/UDP Client.Example.com:5060\r\n"
                "To: Bob <sip:bob@biloxi.example.com>;tag=t\r\n"
                "From: Alice <sip:alice@atlanta.example.com>;tag=9fxced76sl\r\n"
                "Call-ID: 3848276298220188511@atlanta.example.com\r\n"
                "CSeq: 1 OPTIONS\r\n\r\n");
    testrun(msg);
    testrun(!ov_sip_transactions_receive(self, msg, &peer));
    msg = ov_sip_message_free(msg);

    testrun(!receive_response(self, 200, "OPTIONS", "z9hG4bKnobody", "t"));

    /* the method of CSeq is part of the key */

    testrun(!receive_response(self, 200, "INVITE", "z9hG4bKr2", "t"));

    testrun(0 == mock.requests);
    testrun(0 == mock.responses);
    testrun(0 == mock.errors);
    testrun(1 == ov_sip_transactions_count(self));
    testrun(OV_SIP_TRANSACTION_TRYING == ov_sip_transactions_state(self, id));

    testrun(receive_response(self, 200, "OPTIONS", "z9hG4bKr2", "t"));
    testrun(1 == mock.responses);
    testrun(id == mock.response_id);
    testrun(OV_SIP_TRANSACTION_COMPLETED ==
            ov_sip_transactions_state(self, id));

    testrun(NULL == ov_sip_transactions_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_client_invite_edges(void) {

    ov_sip_transactions *self = layer(0);

    /* Completed: only a final response which is no 2xx is answered
     * (with the ACK again), nothing is passed to the TU */

    uint64_t id =
        start(self, "INVITE", "z9hG4bKe1", OV_SIP_TRANSPORT_UDP, &mock);
    testrun(0 != id);
    testrun(1 == mock.sent);

    testrun(receive_response(self, 486, "INVITE", "z9hG4bKe1", "t"));
    testrun(OV_SIP_TRANSACTION_COMPLETED ==
            ov_sip_transactions_state(self, id));
    testrun(2 == mock.sent);
    testrun(0 == strcmp(mock.last_method, "ACK"));
    testrun(NULL != strstr(mock.last_to, "tag=t"));
    testrun(1 == mock.responses);
    testrun(486 == mock.response_code);
    testrun(&mock == mock.response_context);

    testrun(receive_response(self, 180, "INVITE", "z9hG4bKe1", "t"));
    testrun(receive_response(self, 200, "INVITE", "z9hG4bKe1", "t"));
    testrun(2 == mock.sent);
    testrun(1 == mock.responses);
    testrun(OV_SIP_TRANSACTION_COMPLETED ==
            ov_sip_transactions_state(self, id));

    testrun(receive_response(self, 486, "INVITE", "z9hG4bKe1", "t"));
    testrun(3 == mock.sent);
    testrun(0 == strcmp(mock.last_method, "ACK"));
    testrun(1 == mock.responses);

    /* the ACK is not sent again: nothing to tell, the TU has the response */

    mock.fail = true;
    testrun(receive_response(self, 486, "INVITE", "z9hG4bKe1", "t"));
    mock.fail = false;

    testrun(0 == mock.errors);
    testrun(OV_SIP_TRANSACTION_COMPLETED ==
            ov_sip_transactions_state(self, id));
    testrun(1 == mock.responses);
    testrun(ov_sip_transactions_drop(self, id));

    /* Calling: the first ACK is not sent, the response is passed, and the
     * next one is answered */

    id = start(self, "INVITE", "z9hG4bKe2", OV_SIP_TRANSPORT_UDP, NULL);
    testrun(0 != id);

    mock.fail = true;
    testrun(receive_response(self, 500, "INVITE", "z9hG4bKe2", "t"));
    mock.fail = false;

    testrun(0 == mock.errors);
    testrun(2 == mock.responses);

    size_t acks = mock.sent;
    testrun(receive_response(self, 500, "INVITE", "z9hG4bKe2", "t"));
    testrun(acks + 1 == mock.sent);
    testrun(0 == strcmp(mock.last_method, "ACK"));
    testrun(2 == mock.responses);
    testrun(ov_sip_transactions_drop(self, id));

    /* Accepted: each 2xx is one for the TU, anything else is not */

    id = start(self, "INVITE", "z9hG4bKe3", OV_SIP_TRANSPORT_UDP, NULL);
    testrun(0 != id);

    size_t sent = mock.sent;

    testrun(receive_response(self, 200, "INVITE", "z9hG4bKe3", "a"));
    testrun(OV_SIP_TRANSACTION_ACCEPTED == ov_sip_transactions_state(self, id));
    testrun(3 == mock.responses);

    testrun(receive_response(self, 200, "INVITE", "z9hG4bKe3", "b"));
    testrun(4 == mock.responses);
    testrun(200 == mock.response_code);

    testrun(receive_response(self, 180, "INVITE", "z9hG4bKe3", "a"));
    testrun(receive_response(self, 486, "INVITE", "z9hG4bKe3", "a"));
    testrun(4 == mock.responses);
    testrun(sent == mock.sent);
    testrun(OV_SIP_TRANSACTION_ACCEPTED == ov_sip_transactions_state(self, id));
    testrun(0 == mock.errors);

    /* a client non-INVITE which is Completed takes its responses */

    id = start(self, "OPTIONS", "z9hG4bKe4", OV_SIP_TRANSPORT_UDP, NULL);
    testrun(0 != id);
    testrun(receive_response(self, 200, "OPTIONS", "z9hG4bKe4", "a"));
    testrun(5 == mock.responses);
    testrun(receive_response(self, 200, "OPTIONS", "z9hG4bKe4", "a"));
    testrun(receive_response(self, 100, "OPTIONS", "z9hG4bKe4", NULL));
    testrun(5 == mock.responses);
    testrun(OV_SIP_TRANSACTION_COMPLETED ==
            ov_sip_transactions_state(self, id));

    testrun(NULL == ov_sip_transactions_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_server_edges(void) {

    ov_sip_transactions *self = layer(0);

    /* a client transaction is none to respond with */

    uint64_t client =
        start(self, "OPTIONS", "z9hG4bKs0", OV_SIP_TRANSPORT_TCP, NULL);
    testrun(0 != client);

    ov_sip_message *res = response(200, "OPTIONS", "z9hG4bKs1", "t");
    ov_sip_message *req = request("OPTIONS", "z9hG4bKs1", NULL);
    testrun(res && req);

    testrun(!ov_sip_transactions_respond(self, client, res));
    testrun(!ov_sip_transactions_is_pending(self, client));
    testrun(ov_sip_transactions_drop(self, client));

    /* non-INVITE */

    testrun(receive_request(self, "OPTIONS", "z9hG4bKs1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    uint64_t id = mock.request_id;
    testrun(0 != id);
    testrun(ov_sip_transactions_is_pending(self, id));

    size_t sent = mock.sent;

    testrun(!ov_sip_transactions_respond(self, id, req));
    testrun(!ov_sip_transactions_respond(self, id, NULL));
    testrun(!ov_sip_transactions_respond(self, id + 1000, res));

    res->status.code = 99;
    testrun(!ov_sip_transactions_respond(self, id, res));
    res->status.code = 700;
    testrun(!ov_sip_transactions_respond(self, id, res));

    testrun(sent == mock.sent);
    testrun(OV_SIP_TRANSACTION_TRYING == ov_sip_transactions_state(self, id));

    res->status.code = 200;
    testrun(ov_sip_transactions_respond(self, id, res));
    testrun(sent + 1 == mock.sent);
    testrun(200 == mock.last_code);
    testrun(OV_SIP_TRANSACTION_COMPLETED ==
            ov_sip_transactions_state(self, id));
    testrun(!ov_sip_transactions_is_pending(self, id));

    /* Completed: no other response */

    res->status.code = 200;
    testrun(!ov_sip_transactions_respond(self, id, res));
    testrun(sent + 1 == mock.sent);

    /* An ACK with the branch of a request which is no INVITE is the one
     * of no transaction: for the TU */

    size_t requests = mock.requests;

    testrun(receive_request(self, "ACK", "z9hG4bKs1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(requests + 1 == mock.requests);
    testrun(0 == mock.request_id);
    testrun(0 == strcmp(mock.request_method, "ACK"));
    testrun(OV_SIP_TRANSACTION_COMPLETED ==
            ov_sip_transactions_state(self, id));

    /* The response is not sent again for a retransmission: like a lost one.
     * Gone after some of them in a row, and the TU is not told about a server
     * transaction which is no INVITE */

    for (size_t i = 0; i < OV_SIP_SEND_FAILURES_MAX; i++) {

        testrun(OV_SIP_TRANSACTION_COMPLETED ==
                ov_sip_transactions_state(self, id));
        mock.fail = true;
        testrun(receive_request(self, "OPTIONS", "z9hG4bKs1", NULL,
                                OV_SIP_TRANSPORT_UDP));
        mock.fail = false;
    }

    testrun(0 == mock.errors);
    testrun(OV_SIP_TRANSACTION_NONE == ov_sip_transactions_state(self, id));
    testrun(0 == ov_sip_transactions_count(self));

    /* The response is not sent at all */

    testrun(receive_request(self, "OPTIONS", "z9hG4bKs2", NULL,
                            OV_SIP_TRANSPORT_UDP));
    id = mock.request_id;

    mock.fail = true;
    testrun(!respond(self, id, 200));
    mock.fail = false;

    testrun(OV_SIP_TRANSACTION_NONE == ov_sip_transactions_state(self, id));
    testrun(0 == ov_sip_transactions_count(self));
    testrun(0 == mock.errors);

    /* INVITE: an ACK while Proceeding is absorbed */

    testrun(receive_request(self, "INVITE", "z9hG4bKs3", NULL,
                            OV_SIP_TRANSPORT_UDP));
    id = mock.request_id;
    testrun(0 != id);
    testrun(100 == mock.last_code);

    requests = mock.requests;
    sent = mock.sent;

    testrun(receive_request(self, "ACK", "z9hG4bKs3", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(requests == mock.requests);
    testrun(sent == mock.sent);
    testrun(OV_SIP_TRANSACTION_PROCEEDING ==
            ov_sip_transactions_state(self, id));

    /* Accepted: the 2xx again by the TU, nothing else */

    testrun(respond(self, id, 200));
    testrun(OV_SIP_TRANSACTION_ACCEPTED == ov_sip_transactions_state(self, id));
    testrun(!ov_sip_transactions_is_pending(self, id));
    sent = mock.sent;

    testrun(!respond(self, id, 180));
    testrun(!respond(self, id, 486));
    testrun(sent == mock.sent);

    testrun(respond(self, id, 200));
    testrun(sent + 1 == mock.sent);
    testrun(200 == mock.last_code);

    mock.fail = true;
    testrun(!respond(self, id, 200));
    mock.fail = false;
    testrun(OV_SIP_TRANSACTION_ACCEPTED == ov_sip_transactions_state(self, id));

    /* the INVITE again is absorbed, the ACK is one for the TU */

    sent = mock.sent;
    testrun(receive_request(self, "INVITE", "z9hG4bKs3", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(sent == mock.sent);
    testrun(requests == mock.requests);

    testrun(receive_request(self, "ACK", "z9hG4bKs3", "server-tag",
                            OV_SIP_TRANSPORT_UDP));
    testrun(requests + 1 == mock.requests);
    testrun(0 == mock.request_id);
    testrun(0 == strcmp(mock.request_method, "ACK"));
    testrun(OV_SIP_TRANSACTION_ACCEPTED == ov_sip_transactions_state(self, id));

    testrun(ov_sip_transactions_drop(self, id));

    /* Confirmed: the ACK and the INVITE again are absorbed */

    testrun(receive_request(self, "INVITE", "z9hG4bKs4", NULL,
                            OV_SIP_TRANSPORT_UDP));
    id = mock.request_id;
    testrun(respond(self, id, 486));
    testrun(receive_request(self, "ACK", "z9hG4bKs4", "server-tag",
                            OV_SIP_TRANSPORT_UDP));
    testrun(OV_SIP_TRANSACTION_CONFIRMED ==
            ov_sip_transactions_state(self, id));
    testrun(0 == self->first->retransmit_at);

    requests = mock.requests;
    sent = mock.sent;

    testrun(receive_request(self, "ACK", "z9hG4bKs4", "server-tag",
                            OV_SIP_TRANSPORT_UDP));
    testrun(receive_request(self, "INVITE", "z9hG4bKs4", NULL,
                            OV_SIP_TRANSPORT_UDP));
    testrun(requests == mock.requests);
    testrun(sent == mock.sent);
    testrun(OV_SIP_TRANSACTION_CONFIRMED ==
            ov_sip_transactions_state(self, id));
    testrun(!respond(self, id, 200));

    testrun(ov_sip_transactions_drop(self, id));

    /* INVITE: the 100 is not sent again for a retransmission: the TU
     * is told once that happened several times */

    testrun(receive_request(self, "INVITE", "z9hG4bKs5", NULL,
                            OV_SIP_TRANSPORT_UDP));
    id = mock.request_id;

    for (size_t i = 1; i < 2 * OV_SIP_SEND_FAILURES_MAX; i++) {
        mock.fail = (i != OV_SIP_SEND_FAILURES_MAX); // sent: counted anew
        testrun(0 == mock.errors);
        testrun(receive_request(self, "INVITE", "z9hG4bKs5", NULL,
                                OV_SIP_TRANSPORT_UDP));
    }

    testrun(0 == mock.errors);
    mock.fail = true;
    testrun(receive_request(self, "INVITE", "z9hG4bKs5", NULL,
                            OV_SIP_TRANSPORT_UDP));
    mock.fail = false;

    testrun(1 == mock.errors);
    testrun(id == mock.error_id);
    testrun(!mock.error_client);
    testrun(OV_SIP_TRANSACTION_TRANSPORT_ERROR == mock.error);
    testrun(0 == ov_sip_transactions_count(self));

    /* INVITE: the 100 is not sent at all: no transaction, no TU */

    requests = mock.requests;

    mock.fail = true;
    testrun(receive_request(self, "INVITE", "z9hG4bKs6", NULL,
                            OV_SIP_TRANSPORT_UDP));
    mock.fail = false;

    testrun(requests == mock.requests);
    testrun(1 == mock.errors);
    testrun(0 == ov_sip_transactions_count(self));

    /* a final response over a reliable transport: no timer G, and the
     * transaction which is no INVITE ends at once */

    testrun(receive_request(self, "INVITE", "z9hG4bKs7", NULL,
                            OV_SIP_TRANSPORT_TCP));
    id = mock.request_id;
    testrun(respond(self, id, 486));
    testrun(0 == self->first->retransmit_at);
    testrun(0 != self->first->timeout_at);
    testrun(ov_sip_transactions_drop(self, id));

    req = ov_sip_message_free(req);
    res = ov_sip_message_free(res);

    testrun(NULL == ov_sip_transactions_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_retransmit(void) {

    /* The retransmission of each kind of transaction in each state,
     * without waiting for the timer */

    ov_sip_transactions *self = layer(0);

    uint64_t now = now_usec();

    /* client INVITE: in Calling only */

    uint64_t id = start(self, "INVITE", "z9hG4bKt1", OV_SIP_TRANSPORT_UDP, NULL);
    Transaction *txn = find_id(self, id);
    testrun(txn);
    testrun(T1 == txn->retransmit_interval);

    size_t sent = mock.sent;

    retransmit(self, txn, now);
    testrun(sent + 1 == mock.sent);
    testrun(0 == strcmp(mock.last_method, "INVITE"));
    testrun(2 * T1 == txn->retransmit_interval);
    testrun(now + 2 * T1 == txn->retransmit_at);

    testrun(receive_response(self, 180, "INVITE", "z9hG4bKt1", "t"));
    testrun(0 == txn->retransmit_at);

    txn->retransmit_at = 5;
    sent = mock.sent;

    retransmit(self, txn, now);
    testrun(sent == mock.sent);
    testrun(0 == txn->retransmit_at);
    testrun(2 * T1 == txn->retransmit_interval);
    testrun(OV_SIP_TRANSACTION_PROCEEDING ==
            ov_sip_transactions_state(self, id));

    /* client non-INVITE: Trying up to T2, Proceeding each T2, not
     * when Completed */

    id = start(self, "OPTIONS", "z9hG4bKt2", OV_SIP_TRANSPORT_UDP, &mock);
    txn = find_id(self, id);
    testrun(txn);

    sent = mock.sent;

    retransmit(self, txn, now);
    testrun(2 * T1 == txn->retransmit_interval);
    retransmit(self, txn, now);
    testrun(4 * T1 == txn->retransmit_interval);
    retransmit(self, txn, now);
    testrun(T2 == txn->retransmit_interval);
    testrun(now + T2 == txn->retransmit_at);
    testrun(sent + 3 == mock.sent);
    testrun(0 == strcmp(mock.last_method, "OPTIONS"));

    testrun(receive_response(self, 100, "OPTIONS", "z9hG4bKt2", NULL));
    testrun(OV_SIP_TRANSACTION_PROCEEDING ==
            ov_sip_transactions_state(self, id));

    txn->retransmit_interval = T1;
    retransmit(self, txn, now + 7);
    testrun(T2 == txn->retransmit_interval);
    testrun(now + 7 + T2 == txn->retransmit_at);
    testrun(sent + 4 == mock.sent);

    testrun(receive_response(self, 200, "OPTIONS", "z9hG4bKt2", "t"));
    testrun(0 == txn->retransmit_at);

    txn->retransmit_at = 5;
    retransmit(self, txn, now);
    testrun(0 == txn->retransmit_at);
    testrun(sent + 4 == mock.sent);

    /* the request is not sent several times: failed */

    id = start(self, "OPTIONS", "z9hG4bKt3", OV_SIP_TRANSPORT_UDP, &mock);
    txn = find_id(self, id);
    testrun(txn);

    mock.fail = true;
    retransmit(self, txn, now);
    retransmit(self, txn, now);
    testrun(0 == mock.errors);
    retransmit(self, txn, now);
    mock.fail = false;

    testrun(1 == mock.errors);
    testrun(id == mock.error_id);
    testrun(&mock == mock.error_context);
    testrun(mock.error_client);
    testrun(OV_SIP_TRANSACTION_TRANSPORT_ERROR == mock.error);
    testrun(NULL == find_id(self, id));

    /* server non-INVITE: never */

    testrun(receive_request(self, "OPTIONS", "z9hG4bKt4", NULL,
                            OV_SIP_TRANSPORT_UDP));
    id = mock.request_id;
    txn = find_id(self, id);
    testrun(txn);
    testrun(respond(self, id, 200));

    sent = mock.sent;
    txn->retransmit_at = 5;

    retransmit(self, txn, now);
    testrun(0 == txn->retransmit_at);
    testrun(sent == mock.sent);

    /* server INVITE: the final response which is no 2xx only, up to T2 */

    testrun(receive_request(self, "INVITE", "z9hG4bKt5", NULL,
                            OV_SIP_TRANSPORT_UDP));
    id = mock.request_id;
    txn = find_id(self, id);
    testrun(txn);

    sent = mock.sent;
    txn->retransmit_at = 5;

    retransmit(self, txn, now);
    testrun(0 == txn->retransmit_at);
    testrun(sent == mock.sent);

    testrun(respond(self, id, 486));
    testrun(T1 == txn->retransmit_interval);
    testrun(0 != txn->retransmit_at);

    sent = mock.sent;

    retransmit(self, txn, now);
    testrun(2 * T1 == txn->retransmit_interval);
    retransmit(self, txn, now);
    retransmit(self, txn, now);
    testrun(T2 == txn->retransmit_interval);
    testrun(now + T2 == txn->retransmit_at);
    testrun(sent + 3 == mock.sent);
    testrun(486 == mock.last_code);

    // IMPL_RESPONSE_RETRANSMITS: no more
    retransmit(self, txn, now);
    testrun(sent + 3 == mock.sent);
    testrun(0 == txn->retransmit_at);

    /* nothing to send again: failed, the TU is told */

    txn->retransmits = 0;
    txn->last = ov_sip_message_free(txn->last);

    retransmit(self, txn, now);
    testrun(2 == mock.errors);
    testrun(id == mock.error_id);
    testrun(!mock.error_client);
    testrun(OV_SIP_TRANSACTION_TRANSPORT_ERROR == mock.error);
    testrun(NULL == find_id(self, id));
    testrun(sent + 3 == mock.sent);

    /* Accepted (server INVITE): not retransmitted by the layer */

    testrun(receive_request(self, "INVITE", "z9hG4bKt6", NULL,
                            OV_SIP_TRANSPORT_UDP));
    id = mock.request_id;
    txn = find_id(self, id);
    testrun(respond(self, id, 200));
    testrun(0 == txn->retransmit_at);

    sent = mock.sent;
    txn->retransmit_at = 5;
    retransmit(self, txn, now);
    testrun(0 == txn->retransmit_at);
    testrun(sent == mock.sent);

    testrun(NULL == ov_sip_transactions_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static struct {

    ov_sip_transactions *self;
    uint64_t id[2];
    size_t calls;
    bool free_layer;

} edge;

static void tu_error_edge(void *userdata, uint64_t id, void *context,
                          bool client, ov_sip_transaction_error error) {

    UNUSED(userdata);
    UNUSED(id);
    UNUSED(context);
    UNUSED(client);
    UNUSED(error);

    edge.calls++;

    if (!edge.self)
        return;

    if (edge.free_layer) {

        edge.self = ov_sip_transactions_free(edge.self);
        return;
    }

    /* whatever is left of both */

    ov_sip_transactions_drop(edge.self, edge.id[0]);
    ov_sip_transactions_drop(edge.self, edge.id[1]);
}

/*----------------------------------------------------------------------------*/

static ov_sip_transactions *edge_layer(bool free_layer,
                                       ov_sip_transport_type type) {

    ov_sip_transactions *self = layer(0);

    if (!self)
        return NULL;

    self->config.tu.error = tu_error_edge;

    memset(&edge, 0, sizeof(edge));

    edge.self = self;
    edge.free_layer = free_layer;
    edge.id[0] = start(self, "OPTIONS", "z9hG4bKedge1", type, NULL);
    edge.id[1] = start(self, "OPTIONS", "z9hG4bKedge2", type, NULL);

    return self;
}

/*----------------------------------------------------------------------------*/

int test_timer_and_peer_edges(void) {

    int other = 0;

    /* what is no layer */

    testrun(!timer_callback(0, NULL));
    testrun(!timer_callback(0, &other));

    /* Both transactions are due at once, the TU drops whatever is there
     * when it is told about the first: it is told once */

    ov_sip_transactions *self = edge_layer(false, OV_SIP_TRANSPORT_UDP);
    testrun(self);
    testrun(edge.id[0] && edge.id[1]);
    testrun(2 == ov_sip_transactions_count(self));

    find_id(self, edge.id[0])->timeout_at = 1;
    find_id(self, edge.id[1])->timeout_at = 1;
    schedule_all(self);
    testrun(1 == self->timer_at);

    run(T1);

    testrun(1 == edge.calls);
    testrun(0 == ov_sip_transactions_count(self));
    testrun(OV_TIMER_INVALID == self->timer);
    testrun(0 == self->timer_at);
    testrun(2 == mock.sent);

    testrun(NULL == ov_sip_transactions_free(self));

    /* ... or frees the layer */

    self = edge_layer(true, OV_SIP_TRANSPORT_UDP);
    testrun(self);
    testrun(edge.id[0] && edge.id[1]);

    find_id(self, edge.id[0])->timeout_at = 1;
    find_id(self, edge.id[1])->timeout_at = 1;
    schedule_all(self);

    run(T1);

    testrun(1 == edge.calls);
    testrun(NULL == edge.self);
    self = NULL;

    /* the same with the connection closed */

    ov_sip_peer peer = peer_of(OV_SIP_TRANSPORT_TCP);

    self = edge_layer(false, OV_SIP_TRANSPORT_TCP);
    testrun(self);
    testrun(edge.id[0] && edge.id[1]);

    ov_sip_transactions_peer_closed(self, &peer);

    testrun(1 == edge.calls);
    testrun(0 == ov_sip_transactions_count(self));
    testrun(OV_TIMER_INVALID == self->timer);

    /* nothing there */

    ov_sip_transactions_peer_closed(self, &peer);
    testrun(1 == edge.calls);

    testrun(NULL == ov_sip_transactions_free(self));

    self = edge_layer(true, OV_SIP_TRANSPORT_TCP);
    testrun(self);
    testrun(edge.id[0] && edge.id[1]);

    ov_sip_transactions_peer_closed(self, &peer);

    testrun(1 == edge.calls);
    testrun(NULL == edge.self);
    self = NULL;

    /* A peer which does not know its connection is each connection of
     * its address, and so is a transaction */

    self = layer(0);
    testrun(self);

    uint64_t known =
        start(self, "OPTIONS", "z9hG4bKpc1", OV_SIP_TRANSPORT_TCP, NULL);
    testrun(0 != known);

    peer = peer_of(OV_SIP_TRANSPORT_TCP);
    peer.connection = 0;

    ov_sip_message *msg = request("OPTIONS", "z9hG4bKpc2", NULL);
    uint64_t unknown = ov_sip_transactions_request(self, msg, &peer, NULL);
    msg = ov_sip_message_free(msg);
    testrun(0 != unknown);

    /* the host is compared without case */

    strcpy(peer.host, "Host.Example.COM");
    msg = request("OPTIONS", "z9hG4bKpc3", NULL);
    uint64_t named = ov_sip_transactions_request(self, msg, &peer, NULL);
    msg = ov_sip_message_free(msg);
    testrun(0 != named);

    ov_sip_peer stored = {0};
    testrun(ov_sip_transactions_get_peer(self, named, &stored));
    testrun(0 == strcmp(stored.host, "Host.Example.COM"));
    testrun(OV_SIP_TRANSPORT_TCP == stored.transport);
    testrun(!ov_sip_transactions_get_peer(self, named, NULL));
    testrun(!ov_sip_transactions_get_peer(self, named + 100, &stored));

    peer = peer_of(OV_SIP_TRANSPORT_TCP);
    peer.connection = 99;
    ov_sip_transactions_peer_closed(self, &peer);

    testrun(1 == mock.errors);
    testrun(unknown == mock.error_id);
    testrun(2 == ov_sip_transactions_count(self));

    peer.connection = 0;
    ov_sip_transactions_peer_closed(self, &peer);

    testrun(2 == mock.errors);
    testrun(known == mock.error_id);
    testrun(1 == ov_sip_transactions_count(self));

    strcpy(peer.host, "host.example.com");
    ov_sip_transactions_peer_closed(self, &peer);

    testrun(3 == mock.errors);
    testrun(named == mock.error_id);
    testrun(mock.error_client);
    testrun(OV_SIP_TRANSACTION_TRANSPORT_ERROR == mock.error);
    testrun(0 == ov_sip_transactions_count(self));

    testrun(NULL == ov_sip_transactions_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_id_chain(void) {

    /* Ids of the same bucket: each one is found and removed on its own */

    ov_sip_transactions *self = layer(0);

    uint64_t a = start(self, "OPTIONS", "z9hG4bKid1", OV_SIP_TRANSPORT_TCP,
                       NULL);
    testrun(1 == a);

    self->next_id = IMPL_BUCKETS;

    uint64_t b = start(self, "INVITE", "z9hG4bKid2", OV_SIP_TRANSPORT_TCP,
                       NULL);
    testrun(IMPL_BUCKETS + 1 == b);

    self->next_id = 2 * IMPL_BUCKETS;

    uint64_t c = start(self, "MESSAGE", "z9hG4bKid3", OV_SIP_TRANSPORT_TCP,
                       NULL);
    testrun(2 * IMPL_BUCKETS + 1 == c);

    testrun(id_bucket_of(a) == id_bucket_of(b));
    testrun(id_bucket_of(a) == id_bucket_of(c));

    testrun(OV_SIP_TRANSACTION_TRYING == ov_sip_transactions_state(self, a));
    testrun(OV_SIP_TRANSACTION_CALLING == ov_sip_transactions_state(self, b));
    testrun(OV_SIP_TRANSACTION_TRYING == ov_sip_transactions_state(self, c));
    testrun(OV_SIP_TRANSACTION_NONE ==
            ov_sip_transactions_state(self, 3 * IMPL_BUCKETS + 1));
    testrun(OV_SIP_TRANSACTION_NONE == ov_sip_transactions_state(self, 0));

    testrun(ov_sip_message_method_is(ov_sip_transactions_get_request(self, a),
                                     "OPTIONS"));
    testrun(ov_sip_message_method_is(ov_sip_transactions_get_request(self, b),
                                     "INVITE"));
    testrun(ov_sip_message_method_is(ov_sip_transactions_get_request(self, c),
                                     "MESSAGE"));

    /* the one in the middle of the chain, the one at its end */

    testrun(ov_sip_transactions_drop(self, b));
    testrun(!ov_sip_transactions_drop(self, b));
    testrun(NULL == ov_sip_transactions_get_request(self, b));
    testrun(OV_SIP_TRANSACTION_TRYING == ov_sip_transactions_state(self, a));
    testrun(OV_SIP_TRANSACTION_TRYING == ov_sip_transactions_state(self, c));

    testrun(ov_sip_transactions_drop(self, a));
    testrun(OV_SIP_TRANSACTION_NONE == ov_sip_transactions_state(self, a));
    testrun(OV_SIP_TRANSACTION_TRYING == ov_sip_transactions_state(self, c));
    testrun(1 == ov_sip_transactions_count(self));

    testrun(ov_sip_transactions_drop(self, c));
    testrun(0 == ov_sip_transactions_count(self));
    testrun(NULL == self->id_bucket[id_bucket_of(a)]);
    testrun(OV_TIMER_INVALID == self->timer);

    testrun(NULL == ov_sip_transactions_free(self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_find_cancelled_rfc2543(void) {

    /* Without the magic cookie the To tag of the CANCEL is to be the
     * one of the request, for a request which is no INVITE too */

    ov_sip_transactions *self = layer(0);

    testrun(receive_request(self, "MESSAGE", "old9", NULL,
                            OV_SIP_TRANSPORT_UDP));
    uint64_t message = mock.request_id;
    testrun(0 != message);
    testrun(self->first->rfc2543);

    ov_sip_message *cancel = request("CANCEL", "old9", "dialog");
    testrun(cancel);
    testrun(0 == ov_sip_transactions_find_cancelled(self, cancel));
    cancel = ov_sip_message_free(cancel);

    cancel = request("CANCEL", "old9", NULL);
    testrun(cancel);
    testrun(message == ov_sip_transactions_find_cancelled(self, cancel));

    /* the transaction of the CANCEL itself is none to cancel */

    ov_sip_peer peer = peer_of(OV_SIP_TRANSPORT_UDP);

    testrun(ov_sip_transactions_drop(self, message));
    testrun(ov_sip_transactions_receive(self, cancel, &peer));
    testrun(0 == strcmp(mock.request_method, "CANCEL"));
    testrun(1 == ov_sip_transactions_count(self));
    testrun(0 == ov_sip_transactions_find_cancelled(self, cancel));

    cancel = ov_sip_message_free(cancel);

    /* a CANCEL without Via has no key */

    cancel = parse("CANCEL sip:bob@biloxi.example.com SIP/2.0\r\n"
                   "From: Alice <sip:alice@atlanta.example.com>;tag=1\r\n"
                   "Call-ID: cid@x\r\n"
                   "CSeq: 7 CANCEL\r\n\r\n");
    testrun(cancel);
    testrun(0 == ov_sip_transactions_find_cancelled(self, cancel));
    cancel = ov_sip_message_free(cancel);

    testrun(NULL == ov_sip_transactions_free(self));

    return testrun_log_success();
}

/* An INVITE whose answer cannot be sent is still there: it was gone, and nobody
 * was told */
static int test_server_invite_not_sent(void) {

    ov_sip_transactions *self = layer(0);

    /* UDP, provisional: the call still rings, and can be answered */

    testrun(receive_request(self, "INVITE", "z9hG4bKf1", NULL,
                            OV_SIP_TRANSPORT_UDP));
    uint64_t id = mock.request_id;

    mock.fail = true;
    testrun(!respond(self, id, 180));
    mock.fail = false;
    testrun(OV_SIP_TRANSACTION_PROCEEDING ==
            ov_sip_transactions_state(self, id));
    testrun(ov_sip_transactions_is_pending(self, id));

    // the 2xx is as one which is lost: the TU sends it again
    mock.fail = true;
    testrun(respond(self, id, 200));
    mock.fail = false;
    testrun(OV_SIP_TRANSACTION_ACCEPTED == ov_sip_transactions_state(self, id));
    testrun(respond(self, id, 200));
    testrun(200 == mock.last_code);
    testrun(ov_sip_transactions_drop(self, id));

    /* UDP, refused: sent again with timer G */

    testrun(receive_request(self, "INVITE", "z9hG4bKf2", NULL,
                            OV_SIP_TRANSPORT_UDP));
    id = mock.request_id;

    mock.fail = true;
    testrun(respond(self, id, 486));
    mock.fail = false;
    testrun(OV_SIP_TRANSACTION_COMPLETED ==
            ov_sip_transactions_state(self, id));

    size_t sent = mock.sent;
    for (size_t i = 0; (sent == mock.sent) && (i < 100); i++)
        run(T1);
    testrun(sent < mock.sent);
    testrun(486 == mock.last_code);
    testrun(ov_sip_transactions_drop(self, id));

    /* TCP: as it was before, the TU may try again */

    testrun(receive_request(self, "INVITE", "z9hG4bKf3", NULL,
                            OV_SIP_TRANSPORT_TCP));
    id = mock.request_id;

    mock.fail = true;
    testrun(!respond(self, id, 200));
    testrun(!respond(self, id, 486));
    mock.fail = false;
    testrun(OV_SIP_TRANSACTION_PROCEEDING ==
            ov_sip_transactions_state(self, id));
    testrun(respond(self, id, 200));
    testrun(200 == mock.last_code);
    testrun(OV_SIP_TRANSACTION_ACCEPTED == ov_sip_transactions_state(self, id));

    testrun(0 == mock.errors);
    testrun(NULL == ov_sip_transactions_free(self));
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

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

static int check_request_without_timer(void) {

    // 0: the spare timer stands in, 1: there is none until some message
    for (int round = 0; round < 2; round++) {

        ov_sip_transactions *self = layer(0);
        testrun(self);

        gate_open(loop);
        gate.refuse = 1;
        gate.none = (1 == round);

        testrun(0 != start(self, "OPTIONS", "z9hG4bKnt", OV_SIP_TRANSPORT_UDP,
                           NULL));
        testrun(0 < gate.refused);
        testrun((1 == round) == self->timer_failed);

        if (1 == round) {

            run(20 * 1000);
            testrun(1 == mock.sent);
            gate.none = false;

            // what the spare timer does
            ov_sip_timer_expired(OV_TIMER_INVALID, &self->spare);
        }

        testrun(!self->timer_failed);
        testrun(run_until_errors(1));
        testrun(1 < mock.sent);

        gate_close(loop);
        testrun(NULL == ov_sip_transactions_free(self));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_sip_transactions_create);
    testrun_test(test_ov_sip_transactions_request);
    testrun_test(test_client_non_invite);
    testrun_test(test_client_invite);
    testrun_test(test_ov_sip_transactions_peer_closed);
    testrun_test(test_server_non_invite);
    testrun_test(test_server_invite);
    testrun_test(test_server_max);
    testrun_test(test_server_max_per_source);
    testrun_test(test_ov_sip_transactions_find_cancelled);
    testrun_test(test_server_rfc2543);
    testrun_test(test_many);
    testrun_test(test_schedule_per_message);
    testrun_test(test_transaction_keys);
    testrun_test(test_transaction_keys_are_unambiguous);
    testrun_test(test_create_ack);
    testrun_test(test_request_receive_edges);
    testrun_test(test_client_invite_edges);
    testrun_test(test_server_edges);
    testrun_test(test_server_invite_not_sent);
    testrun_test(test_retransmit);
    testrun_test(test_timer_and_peer_edges);
    testrun_test(test_id_chain);
    testrun_test(test_find_cancelled_rfc2543);
    testrun_test(test_invite_expired);
    testrun_test(check_request_without_timer);
    testrun_test(test_hardening_regressions);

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
