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
        @file           ov_ice_proxy_mux_stun_test.c
        @author         Markus

        @date           2026-12-10

        Tests of the STUN part of the multiplexing ICE proxy: transactions,
        connectivity checks, nomination, and the STUN IO of the socket.

        ------------------------------------------------------------------------
*/
#include "ov_ice_proxy_mux_stun.c"
#include <fcntl.h>
#include <ov_encryption/ov_dtls_cookie.h>
#include <ov_test/testrun.h>
#include <poll.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HARNESS
 *
 *      A proxy with one session of one stream, and a peer with one UDP socket
 *      on the loopback, announced as candidate of the stream. STUN is handed
 *      to io_external_stun directly, whatever the proxy sends is read from
 *      the socket of the peer: the event loop is not needed for most tests.
 *
 *      ------------------------------------------------------------------------
 */

#define TEST_SDP                                                               \
    "v=0\r\n"                                                                  \
    "o=- 0 0 IN IP4 0.0.0.0\r\n"                                               \
    "s=-\r\n"                                                                  \
    "t=0 0\r\n"                                                                \
    "m=audio 0 UDP/TLS/RTP/SAVPF 100\r\n"                                      \
    "a=rtpmap:100 opus/48000/2\r\n"

#define TEST_UFRAG "abcd"
#define TEST_PASS "0123456789012345678901"
#define TEST_WRONG_PASS "wrongwrongwrongwrongwrong"
#define TEST_FINGERPRINT                                                       \
    "sha-256 "                                                                 \
    "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:"                         \
    "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF"

/* Milliseconds to wait for a packet which is expected, and for one which is
 * not */
#define WAIT_SOME 500
#define WAIT_NONE 10

typedef struct {

    int drops;
    int completed;
    int failed;

} Events;

static Events events = {0};

/*----------------------------------------------------------------------------*/

static void cb_drop(void *userdata, const char *uuid) {

    UNUSED(userdata);
    UNUSED(uuid);
    events.drops++;
}

/*----------------------------------------------------------------------------*/

static void cb_state(void *userdata, const char *uuid,
                     ov_ice_proxy_generic_state state) {

    UNUSED(userdata);
    UNUSED(uuid);

    if (OV_ICE_PROXY_GENERIC_COMPLETED == state)
        events.completed++;

    if (OV_ICE_PROXY_GENERIC_FAILED == state)
        events.failed++;
}

/*----------------------------------------------------------------------------*/

typedef struct {

    ov_event_loop *loop;
    ov_ice_proxy_generic *generic;
    ov_ice_proxy *proxy;
    ov_sdp_session *offer;

    // a copy, the id of the proxy goes with the session
    ov_id id;

    Session *session;
    Stream *stream;

    // the pair of the candidate of the peer
    Pair *pair;

    // the peer
    int socket;
    ov_socket_data remote;

    // USERNAME of the requests of the peer
    char user[OV_ICE_UFRAG_MAX];

} Setup;

/*----------------------------------------------------------------------------*/

/* The candidate of the peer in the next setup: IPv6 loopback, spelled so,
 * NULL for 127.0.0.1 */
static const char *g_ipv6 = NULL;

static int udp6_socket(ov_socket_data *data) {

    int s = socket(AF_INET6, SOCK_DGRAM, 0);
    if (-1 == s)
        return -1;

    struct sockaddr_in6 a = {.sin6_family = AF_INET6};
    a.sin6_addr = in6addr_loopback;
    socklen_t l = sizeof(a);

    if ((0 != bind(s, (struct sockaddr *)&a, sizeof(a))) ||
        (0 != getsockname(s, (struct sockaddr *)&a, &l)) ||
        (-1 == fcntl(s, F_SETFL, O_NONBLOCK))) {
        close(s);
        return -1;
    }

    memset(data, 0, sizeof(ov_socket_data));
    strcpy(data->host, "::1");
    data->port = ntohs(a.sin6_port);
    memcpy(&data->sa, &a, sizeof(a));
    return s;
}

/*----------------------------------------------------------------------------*/

static int udp_socket(ov_socket_data *data) {

    if (g_ipv6)
        return udp6_socket(data);

    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (-1 == s)
        return -1;

    struct sockaddr_in a = {.sin_family = AF_INET};
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t l = sizeof(a);

    if ((0 != bind(s, (struct sockaddr *)&a, sizeof(a))) ||
        (0 != getsockname(s, (struct sockaddr *)&a, &l)) ||
        (-1 == fcntl(s, F_SETFL, O_NONBLOCK))) {
        close(s);
        return -1;
    }

    memset(data, 0, sizeof(ov_socket_data));
    strcpy(data->host, "127.0.0.1");
    data->port = ntohs(a.sin_port);
    memcpy(&data->sa, &a, sizeof(a));
    return s;
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

/* The answer started the checks of the proxy (RFC 8445 6.1.4). The tests of
 * this file send and answer them on their own: back to the state before
 * the checks, nothing of them is left at the peer. */
static void checks_undo(ov_ice_proxy *proxy, Session *session, int socket) {

    if (!proxy || !session)
        return;

    if (OV_TIMER_INVALID != session->timer.connectivity)
        ov_event_loop_timer_unset(proxy->public.config.loop,
                                  session->timer.connectivity, NULL);

    session->timer.connectivity = OV_TIMER_INVALID;

    for (Stream *s = session->streams; s; s = ov_node_next(s)) {

        for (Pair *p = s->pairs; p; p = ov_node_next(p)) {

            transactions_drop_pair(proxy, p);
            memset(p->transaction_id, 0, sizeof(p->transaction_id));
            p->state = OV_ICE_PAIR_FROZEN;
            p->progress.started = 0;
            p->progress.last = 0;
        }
    }

    uint8_t in[2048];

    for (int i = 0; (socket >= 0) && (i < 10); i++) {

        // what is under way on the loopback
        usleep(1000);
        while (0 < recv(socket, in, sizeof(in), MSG_DONTWAIT))
            ;
    }
}

/* Called ahead of the answer of the peer */
static bool (*before_answer)(Setup *t) = NULL;

static bool setup_config(Setup *t, bool end, uint64_t transaction_lifetime) {

    char sdp[2048] = {0};

    memset(&events, 0, sizeof(events));
    memset(t, 0, sizeof(Setup));
    t->socket = -1;

    t->loop = ov_event_loop_default(ov_event_loop_config_default());
    if (!t->loop)
        return false;

    ov_ice_proxy_generic_config c = {0};
    c.loop = t->loop;
    c.external =
        (ov_socket_configuration){.host = "127.0.0.1", .type = UDP, .port = 0};
    if (g_ipv6)
        strcpy(c.external.host, "::1");
    strcpy(c.config.dtls.cert, OV_TEST_CERT);
    strcpy(c.config.dtls.key, OV_TEST_CERT_KEY);
    c.config.limits.transaction_lifetime_usecs = transaction_lifetime;
    c.callbacks.session.drop = cb_drop;
    c.callbacks.session.state = cb_state;

    t->generic = ov_ice_proxy_multiplexing_create(c);
    t->proxy = as_ice_proxy(t->generic);
    if (!t->proxy)
        return false;

    t->offer = ov_sdp_parse(TEST_SDP, strlen(TEST_SDP));
    if (!t->offer)
        return false;

    const char *id = ov_ice_proxy_generic_create_session(t->generic, t->offer);
    if (!id)
        return false;

    ov_id_set(t->id, id);

    t->socket = udp_socket(&t->remote);
    if (-1 == t->socket)
        return false;

    snprintf(sdp, sizeof(sdp),
             "v=0\r\no=- 1 1 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n"
             "a=ice-options:trickle\r\n"
             "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\nc=IN IP4 127.0.0.1\r\n"
             "a=ice-ufrag:" TEST_UFRAG "\r\na=ice-pwd:" TEST_PASS "\r\n"
             "a=setup:active\r\na=fingerprint:" TEST_FINGERPRINT "\r\n"
             "a=ssrc:12345 cname:x\r\n"
             "a=candidate:1 1 UDP 2130706431 %s %u typ host\r\n"
             "%s",
             g_ipv6 ? g_ipv6 : "127.0.0.1", t->remote.port, end ? "a=end-of-candidates\r\n" : "");

    if (before_answer && !before_answer(t))
        return false;

    ov_sdp_session *answer = ov_sdp_parse(sdp, strlen(sdp));
    if (!answer)
        return false;

    bool result = ov_ice_proxy_generic_update_session(t->generic, t->id, answer);
    answer = ov_sdp_session_free(answer);

    if (!result)
        return false;

    t->session = ov_dict_get(t->proxy->sessions, t->id);
    if (!t->session || !t->session->streams || !t->session->streams->pairs)
        return false;

    // a test with a request ahead of the answer looks at what follows
    if (!before_answer)
        checks_undo(t->proxy, t->session, t->socket);

    t->stream = t->session->streams;
    t->pair = t->stream->pairs;

    snprintf(t->user, sizeof(t->user), "%s:%s", t->stream->uuid, TEST_UFRAG);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool setup(Setup *t, bool end) { return setup_config(t, end, 0); }

/*----------------------------------------------------------------------------*/

static void setup_clear(Setup *t) {

    if (-1 != t->socket)
        close(t->socket);

    t->generic = ov_ice_proxy_generic_free(t->generic);
    t->offer = ov_sdp_session_free(t->offer);
    if (t->loop)
        t->loop = ov_event_loop_free(t->loop);

    memset(t, 0, sizeof(Setup));
    t->socket = -1;
}

/*----------------------------------------------------------------------------*/

/* The timers are called by the tests: a timer which "fired" is unset in the
 * loop first, it is not called again once the loop runs. */

static void stop_connectivity(Setup *t) {

    if (OV_TIMER_INVALID != t->session->timer.connectivity)
        ov_event_loop_timer_unset(t->loop, t->session->timer.connectivity,
                                  NULL);

    t->session->timer.connectivity = OV_TIMER_INVALID;
}

/*----------------------------------------------------------------------------*/

static bool fire_connectivity(Setup *t, Stream *stream) {

    uint32_t id = t->session->timer.connectivity;
    if (OV_TIMER_INVALID == id)
        return false;

    ov_event_loop_timer_unset(t->loop, id, NULL);
    return connectivity_check_send_next(id, stream);
}

/*----------------------------------------------------------------------------*/

static bool fire_nominate(Setup *t, Stream *stream) {

    uint32_t id = stream->timer.nominate;
    if (OV_TIMER_INVALID == id)
        return false;

    ov_event_loop_timer_unset(t->loop, id, NULL);
    return send_nominated_update(id, stream);
}

/*----------------------------------------------------------------------------*/

static bool has_pair(const Stream *stream, const Pair *pair) {

    Pair *p = stream->pairs;
    while (p) {
        if (p == pair)
            return true;
        p = ov_node_next(p);
    }
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      STUN of the peer
 *
 *      ------------------------------------------------------------------------
 */

#define TEST_ATTR 20

typedef struct {

    const char *user;
    const char *pass; // MESSAGE-INTEGRITY if set
    bool priority;
    uint32_t priority_value; // 1000 if 0
    int role;                // 0 none, 1 controlling, 2 controlled, 3 both
    uint64_t tiebreaker;
    bool use_candidate;
    bool fingerprint;

} Request;

/*----------------------------------------------------------------------------*/

static size_t build_request(uint8_t *out, size_t size, Request r) {

    uint8_t tid[13] = {0};
    ov_stun_frame_generate_transaction_id(tid);
    memset(out, 0, size);
    ov_stun_frame_set_request(out, size);
    ov_stun_frame_set_method(out, size, STUN_BINDING);
    ov_stun_frame_set_magic_cookie(out, size);
    ov_stun_frame_set_transaction_id(out, size, tid);

    uint8_t *p = out + 20;

    if (r.role & 1)
        ov_stun_ice_controlling_encode(p, size - (p - out), &p, r.tiebreaker);
    if (r.role & 2)
        ov_stun_ice_controlled_encode(p, size - (p - out), &p, r.tiebreaker);
    if (r.use_candidate)
        ov_stun_ice_use_candidate_encode(p, size - (p - out), &p);
    if (r.priority)
        ov_stun_ice_priority_encode(p, size - (p - out), &p,
                                    r.priority_value ? r.priority_value : 1000);
    if (r.user)
        ov_stun_username_encode(p, size - (p - out), &p, (uint8_t *)r.user,
                                strlen(r.user));

    ov_stun_frame_set_length(out, size, (p - out) - 20);

    if (r.pass)
        ov_stun_add_message_integrity(out, size, p, &p, (uint8_t *)r.pass,
                                      strlen(r.pass));
    if (r.fingerprint)
        ov_stun_add_fingerprint(out, size, p, &p);

    return p - out;
}

/*----------------------------------------------------------------------------*/

/* A check the proxy accepts: of the controlled peer of the stream */
static Request valid_request(const Setup *t) {

    return (Request){.user = t->user,
                     .pass = t->stream->local.pass,
                     .priority = true,
                     .role = 2,
                     .tiebreaker = 1,
                     .fingerprint = true};
}

/*----------------------------------------------------------------------------*/

// the last request handed to the proxy, as built
static uint8_t sent[1024] = {0};
static size_t sent_size = 0;

/* The second the pairs made for requests are counted in ends if the test wants
 * it to (prflx.since is changed), not because the process was held up */
static void hold_second(Setup *t) {

    static uint64_t since = 0;

    if (!t->stream || (0 == t->stream->prflx.since)) {
        since = 0;
        return;
    }

    if (since == t->stream->prflx.since)
        t->stream->prflx.since = ov_time_get_current_time_usecs();

    since = t->stream->prflx.since;
}

/*----------------------------------------------------------------------------*/

static bool request_in(Setup *t, Request r, const ov_socket_data *from) {

    uint8_t buffer[1024] = {0};

    sent_size = build_request(sent, sizeof(sent), r);
    memcpy(buffer, sent, sent_size);

    hold_second(t);
    bool result = io_external_stun(t->proxy, buffer, sent_size, from);
    hold_second(t);
    return result;
}

/*----------------------------------------------------------------------------*/

typedef struct {

    const char *pass; // MESSAGE-INTEGRITY if set
    bool fingerprint;
    bool xmap;
    uint16_t error; // an error response with the code, if set

} Response;

/*----------------------------------------------------------------------------*/

/* A response of the peer at mapped to a check of the proxy */
static size_t build_response(const uint8_t *request, uint8_t *out, size_t size,
                             Response r, const ov_socket_data *mapped) {

    memset(out, 0, size);
    memcpy(out, request, 20);

    uint8_t *p = out + 20;

    if (r.error) {

        ov_stun_frame_set_error_response(out, size);

        switch (r.error) {
        case 401:
            ov_stun_error_code_set_unauthorized(p, size - 20, &p);
            break;
        case 487:
            ov_stun_error_code_set_ice_role_conflict(p, size - 20, &p);
            break;
        default:
            ov_stun_error_code_set_bad_request(p, size - 20, &p);
            break;
        }

    } else {

        ov_stun_frame_set_success_response(out, size);
    }

    if (r.xmap)
        ov_stun_xor_mapped_address_encode(p, size - (p - out), out, &p,
                                          &mapped->sa);

    ov_stun_frame_set_length(out, size, (p - out) - 20);

    if (r.pass)
        ov_stun_add_message_integrity(out, size, p, &p, (uint8_t *)r.pass,
                                      strlen(r.pass));
    if (r.fingerprint)
        ov_stun_add_fingerprint(out, size, p, &p);

    return p - out;
}

/*----------------------------------------------------------------------------*/

static const Response valid_response = {
    .pass = TEST_PASS, .fingerprint = true, .xmap = true};

static bool response_in(Setup *t, const uint8_t *request, Response r,
                        const ov_socket_data *from) {

    uint8_t buffer[1024] = {0};
    size_t n = build_response(request, buffer, sizeof(buffer), r, &t->remote);

    return io_external_stun(t->proxy, buffer, n, from);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      What the proxy sent
 *
 *      ------------------------------------------------------------------------
 */

typedef struct {

    int packets;

    int requests;
    int nominations; // requests with USE-CANDIDATE
    int success;
    int errors;
    int code; // of the last error response

    // the last request, and the last response
    uint8_t request[1024];
    size_t request_size;
    uint8_t response[1024];
    size_t response_size;

} Received;

/*----------------------------------------------------------------------------*/

/* Reads what the proxy sent: waits for the packets expected, and shortly for
 * packets which are not. Packets of the loopback are not there for sure
 * once sendto returned. */
static Received receive(int socket, int expected) {

    Received r = {0};
    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    struct pollfd pfd = {.fd = socket, .events = POLLIN};

    while (1 == poll(&pfd, 1, (r.packets < expected) ? WAIT_SOME : WAIT_NONE)) {

        ssize_t n = recv(socket, in, sizeof(in), 0);
        if (n <= 0)
            break;

        r.packets++;

        if (!ov_stun_frame_is_valid(in, n) || ((size_t)n > sizeof(r.request)))
            continue;

        uint8_t *attr[TEST_ATTR] = {0};
        if (!ov_stun_frame_slice(in, n, attr, TEST_ATTR))
            continue;

        if (ov_stun_frame_class_is_request(in, n)) {

            r.requests++;
            if (ov_stun_attributes_get_type(attr, TEST_ATTR, ICE_USE_CANDIDATE))
                r.nominations++;

            memcpy(r.request, in, n);
            r.request_size = n;

        } else if (ov_stun_frame_class_is_success_response(in, n)) {

            r.success++;
            memcpy(r.response, in, n);
            r.response_size = n;

        } else if (ov_stun_frame_class_is_error_response(in, n)) {

            r.errors++;
            memcpy(r.response, in, n);
            r.response_size = n;

            uint8_t *code =
                ov_stun_attributes_get_type(attr, TEST_ATTR, STUN_ERROR_CODE);
            r.code =
                code ? ov_stun_error_code_decode_code(code, n - (code - in)) : 0;
        }
    }

    return r;
}

/*----------------------------------------------------------------------------*/

/* The attribute of a frame, a pointer into the frame */
static uint8_t *get_attr(const uint8_t *frame, size_t size, uint16_t type) {

    uint8_t *attr[TEST_ATTR] = {0};
    if (!ov_stun_frame_slice(frame, size, attr, TEST_ATTR))
        return NULL;

    return ov_stun_attributes_get_type(attr, TEST_ATTR, type);
}

/*----------------------------------------------------------------------------*/

static bool fingerprint_ok(const uint8_t *frame, size_t size) {

    uint8_t copy[1024] = {0};
    uint8_t *attr[TEST_ATTR] = {0};

    if (size > sizeof(copy))
        return false;

    memcpy(copy, frame, size);

    return ov_stun_frame_slice(copy, size, attr, TEST_ATTR) &&
           ov_stun_check_fingerprint(copy, size, attr, TEST_ATTR, true);
}

/*----------------------------------------------------------------------------*/

static bool integrity_ok(const uint8_t *frame, size_t size, const char *pass) {

    uint8_t copy[1024] = {0};
    uint8_t *attr[TEST_ATTR] = {0};

    if (size > sizeof(copy))
        return false;

    memcpy(copy, frame, size);

    return ov_stun_frame_slice(copy, size, attr, TEST_ATTR) &&
           ov_stun_check_message_integrity(copy, size, attr, TEST_ATTR,
                                           (uint8_t *)pass, strlen(pass),
                                           true);
}

/*----------------------------------------------------------------------------*/

/* XOR-MAPPED-ADDRESS of the frame is the IPv4 address of the socket data */
static bool mapped_is(const uint8_t *frame, size_t size,
                      const ov_socket_data *data) {

    uint8_t *xmap = get_attr(frame, size, STUN_XOR_MAPPED_ADDRESS);
    if (!xmap)
        return false;

    struct sockaddr_storage sa = {0};
    struct sockaddr_storage *ptr = &sa;

    if (!ov_stun_xor_mapped_address_decode(xmap, size - (xmap - frame), frame,
                                           &ptr))
        return false;

    const struct sockaddr_in *in = (const struct sockaddr_in *)&sa;
    const struct sockaddr_in *expect = (const struct sockaddr_in *)&data->sa;

    return (AF_INET == sa.ss_family) && (in->sin_port == expect->sin_port) &&
           (in->sin_addr.s_addr == expect->sin_addr.s_addr);
}

/*----------------------------------------------------------------------------*/

static bool same_transaction(const uint8_t *a, const uint8_t *b) {

    return 0 == memcmp(a + 8, b + 8, 12);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_transactions(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    Pair *pair = t.pair;

    testrun(0 == ov_dict_count(proxy->transactions));

    testrun(!transaction_create(NULL, pair));
    testrun(!transaction_create(proxy, NULL));
    testrun(0 == ov_dict_count(proxy->transactions));
    testrun(0 == pair->transaction_id[0]);

    // the id of the transaction is the id of the pair
    testrun(transaction_create(proxy, pair));
    testrun(1 == ov_dict_count(proxy->transactions));

    char first[13] = {0};
    memcpy(first, pair->transaction_id, 12);

    char first_hex[25] = {0};
    txid_to_hex((const uint8_t *)first, first_hex);
    Transaction *transaction = ov_dict_get(proxy->transactions, first_hex);
    testrun(transaction);
    testrun(pair == transaction->pair);
    testrun(0 != transaction->created);

    /* Embedded NUL bytes in binary 12-byte STUN transaction IDs must not
     * truncate or collide in proxy->transactions. */
    uint8_t nul_txid_a[12] = {'a', 'b', 0x00, '1', '2', '3',
                              '4', '5', '6',  '7', '8', '9'};
    uint8_t nul_txid_b[12] = {'a', 'b', 0x00, 'X', 'Y', 'Z',
                              '4', '5', '6',  '7', '8', '9'};
    char hex_a[25] = {0};
    char hex_b[25] = {0};
    txid_to_hex(nul_txid_a, hex_a);
    txid_to_hex(nul_txid_b, hex_b);
    testrun(0 != strcmp(hex_a, hex_b));

    testrun(NULL == transaction_get(NULL, (uint8_t *)first));
    testrun(NULL == transaction_get(proxy, NULL));
    testrun(NULL == transaction_get(proxy, (uint8_t *)"unknownunkno"));
    testrun(pair == transaction_get(proxy, (uint8_t *)first));

    // the id of a frame is not terminated
    uint8_t frame[40] = {0};
    memset(frame, 'x', sizeof(frame));
    memcpy(frame + 8, first, 12);
    testrun(pair == transaction_get(proxy, frame + 8));

    // looked up, not used up
    testrun(1 == ov_dict_count(proxy->transactions));

    // each transaction has an id of its own
    testrun(transaction_create(proxy, pair));
    testrun(2 == ov_dict_count(proxy->transactions));
    testrun(0 != memcmp(first, pair->transaction_id, 12));
    testrun(pair == transaction_get(proxy, (uint8_t *)pair->transaction_id));
    testrun(pair == transaction_get(proxy, (uint8_t *)first));

    testrun(NULL == transaction_unset(NULL, first));
    testrun(NULL == transaction_unset(proxy, NULL));
    testrun(NULL == transaction_unset(proxy, "unknownunkno"));
    testrun(2 == ov_dict_count(proxy->transactions));

    testrun(pair == transaction_unset(proxy, (char *)frame + 8));
    testrun(1 == ov_dict_count(proxy->transactions));
    testrun(NULL == transaction_get(proxy, (uint8_t *)first));
    testrun(NULL == transaction_unset(proxy, first));
    testrun(pair == transaction_get(proxy, (uint8_t *)pair->transaction_id));

    testrun(NULL == transaction_free(NULL));
    testrun(NULL == transaction_free(calloc(1, sizeof(Transaction))));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_transactions_drop_pair(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    Pair *pair = t.pair;

    Pair *other = pair_create(t.stream);
    testrun(other);
    other->remote.socket = (ov_socket_data){.host = "127.0.0.1", .port = 1};

    testrun(!transactions_drop_pair(NULL, pair));
    testrun(!transactions_drop_pair(proxy, NULL));

    ov_dict *transactions = proxy->transactions;
    proxy->transactions = NULL;
    testrun(!transactions_drop_pair(proxy, pair));
    proxy->transactions = transactions;

    // nothing to drop
    testrun(transactions_drop_pair(proxy, pair));
    testrun(0 == ov_dict_count(proxy->transactions));

    char ids[2][13] = {0};

    testrun(transaction_create(proxy, pair));
    testrun(transaction_create(proxy, other));
    memcpy(ids[0], other->transaction_id, 12);
    testrun(transaction_create(proxy, pair));
    testrun(transaction_create(proxy, other));
    memcpy(ids[1], other->transaction_id, 12);
    testrun(transaction_create(proxy, pair));
    testrun(5 == ov_dict_count(proxy->transactions));

    // all transactions of the pair, and of the pair only
    testrun(transactions_drop_pair(proxy, pair));
    testrun(2 == ov_dict_count(proxy->transactions));
    testrun(NULL == transaction_get(proxy, (uint8_t *)pair->transaction_id));
    testrun(other == transaction_get(proxy, (uint8_t *)ids[0]));
    testrun(other == transaction_get(proxy, (uint8_t *)ids[1]));

    testrun(transactions_drop_pair(proxy, pair));
    testrun(2 == ov_dict_count(proxy->transactions));

    // a pair freed leaves no transaction pointing to it
    testrun(transaction_create(proxy, pair));
    testrun(3 == ov_dict_count(proxy->transactions));
    testrun(NULL == pair_free(other));
    testrun(!has_pair(t.stream, other));
    testrun(1 == ov_dict_count(proxy->transactions));
    testrun(NULL == transaction_get(proxy, (uint8_t *)ids[0]));
    testrun(NULL == transaction_get(proxy, (uint8_t *)ids[1]));
    testrun(pair == transaction_get(proxy, (uint8_t *)pair->transaction_id));

    // neither does a session dropped
    testrun(transaction_create(proxy, pair));
    testrun(2 == ov_dict_count(proxy->transactions));
    testrun(ov_ice_proxy_generic_drop_session(t.generic, t.id));
    testrun(1 == events.drops);
    testrun(0 == ov_dict_count(proxy->transactions));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static uint32_t timer_set_fails(ov_event_loop *loop, uint64_t usec, void *data,
                                bool (*callback)(uint32_t, void *)) {

    (void)loop;
    (void)usec;
    (void)data;
    (void)callback;
    return OV_TIMER_INVALID;
}

/* The timer could not be set once: no transaction expired any more */
int test_invalidate_transactions_timer_fails(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    uint32_t timer = proxy->timer.transactions_invalidate;
    testrun(ov_event_loop_timer_unset(t.loop, timer, NULL));

    uint32_t (*set)(ov_event_loop *, uint64_t, void *,
                    bool (*)(uint32_t, void *)) = t.loop->timer.set;

    t.loop->timer.set = timer_set_fails;
    testrun(invalidate_transactions(timer, proxy));
    t.loop->timer.set = set;

    testrun(OV_TIMER_INVALID == proxy->timer.transactions_invalidate);
    testrun(0 != proxy->timer.transactions_lost_usec);

    // not with each check, but with one of the next ones
    proxy->timer.transactions_lost_usec = ov_time_get_current_time_usecs();
    send_stun_binding_request(proxy, t.pair);
    testrun(OV_TIMER_INVALID == proxy->timer.transactions_invalidate);

    proxy->timer.transactions_lost_usec = 1;
    send_stun_binding_request(proxy, t.pair);
    testrun(OV_TIMER_INVALID != proxy->timer.transactions_invalidate);
    testrun(0 == proxy->timer.transactions_lost_usec);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_invalidate_transactions(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    Pair *pair = t.pair;

    ov_ice_proxy_generic other = {.magic_bytes =
                                      OV_ICE_PROXY_GENERIC_MAGIC_BYTES,
                                  .type = 0x4242};

    testrun(!invalidate_transactions(0, NULL));
    testrun(!invalidate_transactions(0, &other));

    // the timer of the proxy is called by the test
    testrun(OV_TIMER_INVALID != proxy->timer.transactions_invalidate);
    testrun(ov_event_loop_timer_unset(
        t.loop, proxy->timer.transactions_invalidate, NULL));

    char ids[3][13] = {0};

    for (size_t i = 0; i < 3; i++) {
        testrun(transaction_create(proxy, pair));
        memcpy(ids[i], pair->transaction_id, 12);
    }

    // nothing expired: the lifetime is 5 minutes
    testrun(invalidate_transactions(0, proxy));
    testrun(3 == ov_dict_count(proxy->transactions));
    testrun(OV_TIMER_INVALID != proxy->timer.transactions_invalidate);

    // the one created long ago expires
    char id1_hex[25] = {0};
    txid_to_hex((const uint8_t *)ids[1], id1_hex);
    Transaction *transaction = ov_dict_get(proxy->transactions, id1_hex);
    testrun(transaction);
    transaction->created = 1;

    // (the clock starts with the host: that may be up for less than 5 minutes)
    proxy->public.config.config.limits.transaction_lifetime_usecs =
        ov_time_get_current_time_usecs() - transaction->created;

    testrun(ov_event_loop_timer_unset(
        t.loop, proxy->timer.transactions_invalidate, NULL));
    testrun(invalidate_transactions(0, proxy));
    testrun(2 == ov_dict_count(proxy->transactions));
    testrun(pair == transaction_get(proxy, (uint8_t *)ids[0]));
    testrun(NULL == transaction_get(proxy, (uint8_t *)ids[1]));
    testrun(pair == transaction_get(proxy, (uint8_t *)ids[2]));
    testrun(OV_TIMER_INVALID != proxy->timer.transactions_invalidate);

    setup_clear(&t);

    // expired from the event loop, with a lifetime of 20ms
    testrun(setup_config(&t, false, 20000));
    proxy = t.proxy;

    testrun(transaction_create(proxy, t.pair));
    testrun(transaction_create(proxy, t.pair));
    testrun(2 == ov_dict_count(proxy->transactions));

    for (int i = 0; (i < 100) && (0 != ov_dict_count(proxy->transactions)); i++)
        t.loop->run(t.loop, 10000);

    testrun(0 == ov_dict_count(proxy->transactions));
    testrun(OV_TIMER_INVALID != proxy->timer.transactions_invalidate);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_send_stun_binding_request(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    Session *session = t.session;
    Pair *pair = t.pair;

    testrun(!send_stun_binding_request(NULL, pair));
    testrun(!send_stun_binding_request(proxy, NULL));
    testrun(0 == ov_dict_count(proxy->transactions));
    testrun(0 == receive(t.socket, 0).packets);

    // without proxy the pair fails
    testrun(OV_ICE_PAIR_FAILED == pair->state);
    pair->state = OV_ICE_PAIR_WAITING;

    /* The check of the controlling proxy */

    testrun(session->controlling);
    testrun(send_stun_binding_request(proxy, pair));

    Received r = receive(t.socket, 1);
    testrun(1 == r.packets);
    testrun(1 == r.requests);
    testrun(0 == r.nominations);

    testrun(STUN_BINDING == ov_stun_frame_get_method(r.request, r.request_size));
    testrun(ov_stun_frame_has_magic_cookie(r.request, r.request_size));

    // one transaction, with the id of the request
    testrun(1 == ov_dict_count(proxy->transactions));
    testrun(0 == memcmp(pair->transaction_id, r.request + 8, 12));
    testrun(pair == transaction_get(proxy, r.request + 8));

    // USERNAME is <ufrag of the peer>:<ufrag of the stream>
    char expect[OV_ICE_UFRAG_MAX] = {0};
    snprintf(expect, sizeof(expect), "%s:%s", TEST_UFRAG, t.stream->uuid);

    uint8_t *attr = get_attr(r.request, r.request_size, STUN_USERNAME);
    uint8_t *name = NULL;
    size_t size = 0;
    testrun(attr);
    testrun(ov_stun_username_decode(
        attr, r.request_size - (attr - r.request), &name, &size));
    testrun(size == strlen(expect));
    testrun(0 == memcmp(expect, name, size));

    /* PRIORITY is set.
     *
     * Its value is not checked: the 64 bit priority of the pair is given to
     * the 32 bit priority of ov_stun_ice_encode_binding_request, see the
     * report of the tests. RFC 8445 7.1.1 asks for the priority of the
     * local candidate as peer reflexive candidate. */
    testrun(get_attr(r.request, r.request_size, ICE_PRIORITY));

    // the role, with the tiebreaker of the session
    uint64_t tiebreaker = 0;
    attr = get_attr(r.request, r.request_size, ICE_CONTROLLING);
    testrun(attr);
    testrun(ov_stun_ice_controlling_decode(
        attr, r.request_size - (attr - r.request), &tiebreaker));
    testrun(tiebreaker == session->tiebreaker);
    testrun(!get_attr(r.request, r.request_size, ICE_CONTROLLED));
    testrun(!get_attr(r.request, r.request_size, ICE_USE_CANDIDATE));

    // signed with the password of the peer
    testrun(fingerprint_ok(r.request, r.request_size));
    testrun(integrity_ok(r.request, r.request_size, TEST_PASS));
    testrun(!integrity_ok(r.request, r.request_size, t.stream->local.pass));

    // the pair is in progress
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(0 != pair->progress.started);
    testrun(pair->progress.last >= pair->progress.started);

    /* Again: another transaction, the start of the progress is kept */

    uint64_t started = pair->progress.started;
    uint8_t first[20] = {0};
    memcpy(first, r.request, 20);

    testrun(send_stun_binding_request(proxy, pair));
    r = receive(t.socket, 1);
    testrun(1 == r.requests);
    testrun(!same_transaction(first, r.request));
    testrun(2 == ov_dict_count(proxy->transactions));
    testrun(pair == transaction_get(proxy, first + 8));
    testrun(pair == transaction_get(proxy, r.request + 8));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(started == pair->progress.started);

    /* A pair nominated: USE-CANDIDATE of the controlling proxy only */

    pair->nominated = true;
    testrun(send_stun_binding_request(proxy, pair));
    r = receive(t.socket, 1);
    testrun(1 == r.requests);
    testrun(1 == r.nominations);
    testrun(get_attr(r.request, r.request_size, ICE_CONTROLLING));
    testrun(integrity_ok(r.request, r.request_size, TEST_PASS));

    session->controlling = false;
    testrun(send_stun_binding_request(proxy, pair));
    r = receive(t.socket, 1);
    testrun(1 == r.requests);
    testrun(0 == r.nominations);
    testrun(!get_attr(r.request, r.request_size, ICE_CONTROLLING));

    tiebreaker = 0;
    attr = get_attr(r.request, r.request_size, ICE_CONTROLLED);
    testrun(attr);
    testrun(ov_stun_ice_controlled_decode(
        attr, r.request_size - (attr - r.request), &tiebreaker));
    testrun(tiebreaker == session->tiebreaker);
    testrun(integrity_ok(r.request, r.request_size, TEST_PASS));

    session->controlling = true;
    pair->nominated = false;

    /* A pair succeeded stays succeeded */

    pair->state = OV_ICE_PAIR_SUCCESS;
    testrun(send_stun_binding_request(proxy, pair));
    testrun(1 == receive(t.socket, 1).requests);
    testrun(OV_ICE_PAIR_SUCCESS == pair->state);
    testrun(5 == ov_dict_count(proxy->transactions));

    /* Not sent is like lost: the pair is in progress until its timeout, without
     * transaction left */

    Pair *other = pair_create(t.stream);
    testrun(other);
    other->remote.socket =
        (ov_socket_data){.host = "not an address", .port = 1};

    testrun(send_stun_binding_request(proxy, other));
    testrun(OV_ICE_PAIR_PROGRESS == other->state);
    testrun(0 != other->progress.started);
    testrun(0 != other->progress.last);
    testrun(5 == ov_dict_count(proxy->transactions));
    testrun(NULL == transaction_get(proxy, (uint8_t *)other->transaction_id));

    // neither without socket
    int socket = proxy->socket;
    proxy->socket = -1;
    testrun(send_stun_binding_request(proxy, pair));
    proxy->socket = socket;

    testrun(OV_ICE_PAIR_SUCCESS == pair->state);
    testrun(0 != pair->progress.started);
    testrun(5 == ov_dict_count(proxy->transactions));
    testrun(0 == receive(t.socket, 0).packets);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_proxy_auth_lookup(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    const char *ufrag = t.stream->uuid;
    size_t len = strlen(ufrag);

    proxy_auth_ctx ctx = {.proxy = t.proxy};
    proxy_auth_ctx empty = {0};
    ov_stun_ice_auth_credentials out = {0};

    testrun(!proxy_auth_lookup(NULL, ufrag, len, &out));
    testrun(!proxy_auth_lookup(&empty, ufrag, len, &out));
    testrun(!proxy_auth_lookup(&ctx, ufrag, len, NULL));
    testrun(!proxy_auth_lookup(&ctx, NULL, len, &out));
    testrun(!proxy_auth_lookup(&ctx, ufrag, 0, &out));
    testrun(!proxy_auth_lookup(&ctx, ufrag, len - 1, &out));
    testrun(!proxy_auth_lookup(&ctx, TEST_UFRAG, strlen(TEST_UFRAG), &out));
    testrun(NULL == ctx.stream);
    testrun(NULL == out.local_pass);

    // the ufrag of the USERNAME is followed by the colon, not by a zero
    testrun(proxy_auth_lookup(&ctx, t.user, len, &out));
    testrun(t.stream == ctx.stream);
    testrun(out.local_pass == t.stream->local.pass);
    testrun(out.controlling);
    testrun(out.tiebreaker == t.session->tiebreaker);

    t.session->controlling = false;
    t.session->tiebreaker = 4711;
    testrun(proxy_auth_lookup(&ctx, ufrag, len, &out));
    testrun(!out.controlling);
    testrun(4711 == out.tiebreaker);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_binding_request_valid(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    Session *session = t.session;
    Stream *stream = t.stream;
    Pair *pair = t.pair;

    // nothing known of the peer yet
    testrun(0 == ov_dict_count(proxy->remote));
    testrun(NULL == get_stream_by_remote(proxy, &t.remote));
    testrun(OV_ICE_PAIR_FROZEN == pair->state);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);

    testrun(request_in(&t, valid_request(&t), &t.remote));

    Received r = receive(t.socket, 2);

    /* The success response: of the transaction, with the address of the
     * peer, signed with the password of the stream */

    testrun(1 == r.success);
    testrun(0 == r.errors);
    testrun(same_transaction(sent, r.response));
    testrun(STUN_BINDING ==
            ov_stun_frame_get_method(r.response, r.response_size));
    testrun(mapped_is(r.response, r.response_size, &t.remote));
    testrun(fingerprint_ok(r.response, r.response_size));
    testrun(integrity_ok(r.response, r.response_size, stream->local.pass));
    testrun(!integrity_ok(r.response, r.response_size, TEST_PASS));

    /* The address of the pair is registered for the stream: the peer knows
     * the credentials */

    testrun(1 == ov_dict_count(proxy->remote));
    testrun(stream == get_stream_by_remote(proxy, &t.remote));

    // the pair of the candidate is used, no other one is added
    testrun(1 == ov_node_count(stream->pairs));
    testrun(pair == get_pair_by_remote(stream, &t.remote));

    /* The check of the pair is triggered: the checks of the session started
     * with it */

    testrun(1 == r.requests);
    testrun(2 == r.packets);
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(0 == ov_list_count(stream->trigger));
    testrun(pair == transaction_get(proxy, r.request + 8));
    testrun(integrity_ok(r.request, r.request_size, TEST_PASS));
    testrun(OV_TIMER_INVALID != session->timer.connectivity);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == session->state);

    // nothing is selected by a request
    testrun(!pair->nominated);
    testrun(NULL == stream->selected);
    testrun(0 == pair->success_count);
    testrun(0 == ov_list_count(stream->valid));

    /* Another request: answered again, the pair is triggered for the next
     * check of the timer, nothing is registered twice */

    testrun(request_in(&t, valid_request(&t), &t.remote));

    r = receive(t.socket, 1);
    testrun(1 == r.success);
    testrun(same_transaction(sent, r.response));
    testrun(0 == r.requests);
    testrun(1 == ov_dict_count(proxy->remote));
    testrun(1 == ov_node_count(stream->pairs));
    testrun(1 == ov_list_count(stream->trigger));
    testrun(0 != ov_list_get_pos(stream->trigger, pair));
    testrun(OV_ICE_PAIR_WAITING == pair->state);

    // triggered once only
    testrun(request_in(&t, valid_request(&t), &t.remote));
    testrun(1 == receive(t.socket, 1).success);
    testrun(1 == ov_list_count(stream->trigger));

    // the timer sends the check triggered
    testrun(fire_connectivity(&t, stream));
    r = receive(t.socket, 1);
    testrun(1 == r.requests);
    testrun(0 == ov_list_count(stream->trigger));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);

    /* A failed stream runs again with a request of the peer */

    stop_connectivity(&t);
    pair->state = OV_ICE_PAIR_FAILED;
    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_FAILED;

    testrun(request_in(&t, valid_request(&t), &t.remote));
    r = receive(t.socket, 2);
    testrun(1 == r.success);
    testrun(1 == r.requests);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state_protocol.stun);
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_binding_request_unauthorized(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    Stream *stream = t.stream;

    // an address without candidate
    ov_socket_data other = {0};
    int socket = udp_socket(&other);
    testrun(-1 != socket);

    char unknown[OV_ICE_UFRAG_MAX] = {0};
    snprintf(unknown, sizeof(unknown), "%s:%s",
             "00000000-0000-0000-0000-000000000000", TEST_UFRAG);

    char cut[OV_ICE_UFRAG_MAX] = {0};
    snprintf(cut, sizeof(cut), "%.*s:%s", 35, stream->uuid, TEST_UFRAG);

    struct invalid {

        const char *name;
        Request request;
        int code;

    } tests[12] = {0};

    size_t count = 0;
    Request r = valid_request(&t);

    r.pass = NULL;
    tests[count++] = (struct invalid){"no MESSAGE-INTEGRITY", r, 400};

    r = valid_request(&t);
    r.pass = TEST_WRONG_PASS;
    tests[count++] = (struct invalid){"wrong MESSAGE-INTEGRITY", r, 401};

    // signed with the password of the peer, not of the stream
    r = valid_request(&t);
    r.pass = TEST_PASS;
    tests[count++] = (struct invalid){"password of the peer", r, 401};

    r = valid_request(&t);
    r.user = unknown;
    tests[count++] = (struct invalid){"unknown ufrag", r, 401};

    r = valid_request(&t);
    r.user = cut;
    tests[count++] = (struct invalid){"part of the ufrag", r, 401};

    // the order of the ufrags of a request of the proxy
    char reverse[OV_ICE_UFRAG_MAX] = {0};
    snprintf(reverse, sizeof(reverse), "%s:%s", TEST_UFRAG, stream->uuid);
    r = valid_request(&t);
    r.user = reverse;
    tests[count++] = (struct invalid){"ufrags reversed", r, 401};

    r = valid_request(&t);
    r.user = "nocolon";
    tests[count++] = (struct invalid){"USERNAME without colon", r, 401};

    r = valid_request(&t);
    r.user = ":" TEST_UFRAG;
    tests[count++] = (struct invalid){"USERNAME without ufrag", r, 400};

    r = valid_request(&t);
    r.user = NULL;
    tests[count++] = (struct invalid){"no USERNAME", r, 400};

    r = valid_request(&t);
    r.fingerprint = false;
    tests[count++] = (struct invalid){"no FINGERPRINT", r, 400};

    r = valid_request(&t);
    r.role = 0;
    tests[count++] = (struct invalid){"no role", r, 400};

    r = valid_request(&t);
    r.role = 3;
    tests[count++] = (struct invalid){"both roles", r, 400};

    for (size_t i = 0; i < count; i++) {

        // of the address of the candidate, and of an unknown one
        for (size_t k = 0; k < 2; k++) {

            const ov_socket_data *from = (0 == k) ? &t.remote : &other;
            int s = (0 == k) ? t.socket : socket;

            // more than one sender gets: each is answered here
            memset(t.proxy->stun_unauth_source.slot, 0,
                   sizeof(t.proxy->stun_unauth_source.slot));

            testrun(request_in(&t, tests[i].request, from));

            Received in = receive(s, 1);

            if ((1 != in.errors) || (tests[i].code != in.code) ||
                (1 != in.packets))
                testrun_log_failure("%s: %i errors, code %i, %i packets",
                                    tests[i].name, in.errors, in.code,
                                    in.packets);

            // an error response of the transaction, and nothing else
            testrun(1 == in.packets);
            testrun(1 == in.errors);
            testrun(tests[i].code == in.code);
            testrun(same_transaction(sent, in.response));
            testrun(STUN_BINDING ==
                    ov_stun_frame_get_method(in.response, in.response_size));
            testrun(fingerprint_ok(in.response, in.response_size));
            testrun(!get_attr(in.response, in.response_size,
                              STUN_XOR_MAPPED_ADDRESS));
        }

        testrun(0 == receive(t.socket, 0).packets);
        testrun(0 == receive(socket, 0).packets);
    }

    /* Nothing changed: no address is registered, no pair added, no check
     * started */

    testrun(0 == ov_dict_count(proxy->remote));
    testrun(NULL == get_stream_by_remote(proxy, &t.remote));
    testrun(NULL == get_stream_by_remote(proxy, &other));
    testrun(1 == ov_node_count(stream->pairs));
    testrun(NULL == get_pair_by_remote(stream, &other));
    testrun(OV_ICE_PAIR_FROZEN == t.pair->state);
    testrun(0 == ov_list_count(stream->trigger));
    testrun(0 == ov_dict_count(proxy->transactions));
    testrun(OV_TIMER_INVALID == t.session->timer.connectivity);
    testrun(t.session->controlling);

    close(socket);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_binding_request_without_priority(void) {

    /* A binding request without PRIORITY is no check of ICE: it is answered
     * with the mapped address, as by a STUN server, whoever sent it */

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;

    // the request of the peer of the stream, PRIORITY left out
    Request r = valid_request(&t);
    r.priority = false;

    // disabled by default (anti-reflection)
    testrun(request_in(&t, r, &t.remote));
    testrun(0 == receive(t.socket, 0).packets);

    // explicitly enabled
    proxy->public.config.config.limits.allow_plain_stun = true;
    testrun(request_in(&t, r, &t.remote));

    Received in = receive(t.socket, 1);
    testrun(1 == in.packets);
    testrun(1 == in.success);
    testrun(same_transaction(sent, in.response));
    testrun(STUN_BINDING ==
            ov_stun_frame_get_method(in.response, in.response_size));
    testrun(mapped_is(in.response, in.response_size, &t.remote));

    // XOR-MAPPED-ADDRESS only: not signed, 12 bytes for IPv4
    testrun(!get_attr(in.response, in.response_size, STUN_MESSAGE_INTEGRITY));
    testrun(!get_attr(in.response, in.response_size, STUN_FINGERPRINT));
    testrun(20 + 12 == in.response_size);
    testrun(12 == ov_stun_frame_get_length(in.response, in.response_size));

    // the plain request of anyone: the header only
    ov_socket_data other = {0};
    int socket = udp_socket(&other);
    testrun(-1 != socket);

    testrun(request_in(&t, (Request){0}, &other));
    testrun(20 == sent_size);

    in = receive(socket, 1);
    testrun(1 == in.packets);
    testrun(1 == in.success);
    testrun(same_transaction(sent, in.response));
    testrun(mapped_is(in.response, in.response_size, &other));
    testrun(!mapped_is(in.response, in.response_size, &t.remote));
    testrun(0 == receive(t.socket, 0).packets);

    // not even checked for credentials
    r = valid_request(&t);
    r.priority = false;
    r.pass = TEST_WRONG_PASS;
    testrun(request_in(&t, r, &t.remote));
    in = receive(t.socket, 1);
    testrun(1 == in.success);
    testrun(0 == in.errors);

    // no part of ICE: nothing registered, nothing checked
    testrun(0 == ov_dict_count(proxy->remote));
    testrun(1 == ov_node_count(t.stream->pairs));
    testrun(OV_ICE_PAIR_FROZEN == t.pair->state);
    testrun(0 == ov_dict_count(proxy->transactions));
    testrun(OV_TIMER_INVALID == t.session->timer.connectivity);

    /* The response itself: nothing is sent without header or address */

    uint8_t request[20] = {0};
    memcpy(request, sent, 20);

    plain_stun_response(NULL, request, 20, &other);
    plain_stun_response(proxy, NULL, 20, &other);
    plain_stun_response(proxy, request, 19, &other);
    plain_stun_response(proxy, request, 20, NULL);
    testrun(0 == receive(socket, 0).packets);

    plain_stun_response(proxy, request, 20, &other);
    in = receive(socket, 1);
    testrun(1 == in.success);
    testrun(same_transaction(request, in.response));
    testrun(mapped_is(in.response, in.response_size, &other));

    close(socket);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_binding_request_peer_reflexive(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    Stream *stream = t.stream;

    // an address of the peer which is no candidate
    ov_socket_data other = {0};
    int socket = udp_socket(&other);
    testrun(-1 != socket);

    Request request = valid_request(&t);
    request.priority_value = 12345;

    testrun(request_in(&t, request, &other));

    // answered to the address the request is of
    Received r = receive(socket, 2);
    testrun(1 == r.success);
    testrun(same_transaction(sent, r.response));
    testrun(mapped_is(r.response, r.response_size, &other));
    testrun(integrity_ok(r.response, r.response_size, stream->local.pass));
    testrun(0 == receive(t.socket, 0).packets);

    /* A pair of the address is added, peer reflexive, with the priority of
     * the request, and registered */

    testrun(2 == ov_node_count(stream->pairs));

    Pair *prflx = get_pair_by_remote(stream, &other);
    testrun(prflx);
    testrun(prflx != t.pair);
    testrun(prflx->stream == stream);
    testrun(OV_ICE_PEER_REFLEXIVE == prflx->local.type);
    testrun(12345 == prflx->remote.priority);
    testrun(0 != prflx->priority);
    testrun(other.port == prflx->remote.socket.port);
    testrun(0 == strcmp(other.host, prflx->remote.socket.host));

    testrun(1 == ov_dict_count(proxy->remote));
    testrun(stream == get_stream_by_remote(proxy, &other));
    testrun(NULL == get_stream_by_remote(proxy, &t.remote));

    // the pairs stay ordered by priority
    Pair *first = stream->pairs;
    Pair *second = ov_node_next(first);
    testrun(first->priority >= second->priority);

    // the check of the pair was triggered, and sent to its address
    testrun(1 == r.requests);
    testrun(prflx == transaction_get(proxy, r.request + 8));
    testrun(OV_ICE_PAIR_PROGRESS == prflx->state);
    testrun(!prflx->nominated);
    testrun(NULL == stream->selected);

    // known with the next request
    testrun(request_in(&t, request, &other));
    testrun(1 == receive(socket, 1).success);
    testrun(2 == ov_node_count(stream->pairs));
    testrun(prflx == get_pair_by_remote(stream, &other));
    testrun(1 == ov_dict_count(proxy->remote));

    /* With the maximum of pairs reached the request is not answered, no
     * pair is added, and the address is not registered: none of the pairs
     * makes room (the one made for the request was answered by now, see
     * test_binding_request_unanswered_pairs_expire) */

    prflx->success_count = 1;

    for (uint16_t i = 0; ov_node_count(stream->pairs) < OV_ICE_PROXY_PAIRS_MAX;
         i++) {

        Pair *pair = pair_create(stream);
        testrun(pair);
        pair->remote.socket =
            (ov_socket_data){.host = "127.0.0.1", .port = 1 + i};
        pair->state = OV_ICE_PAIR_FAILED;
    }

    testrun(NULL == pair_create(stream));

    ov_socket_data third = {0};
    int socket3 = udp_socket(&third);
    testrun(-1 != socket3);

    testrun(request_in(&t, request, &third));

    // not answered: the path is none of a pair (the source may be spoofed)
    r = receive(socket3, 0);
    testrun(0 == r.packets);

    testrun(OV_ICE_PROXY_PAIRS_MAX == ov_node_count(stream->pairs));
    testrun(NULL == get_pair_by_remote(stream, &third));
    testrun(NULL == get_stream_by_remote(proxy, &third));
    testrun(1 == ov_dict_count(proxy->remote));

    close(socket);
    close(socket3);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool check_succeeds(Setup *t, Pair *pair, int socket,
                           const ov_socket_data *from);

int test_binding_request_private_source_denied(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    Stream *stream = t.stream;

    // a source deny_private_candidates refuses within the SDP (loopback)
    t.proxy->public.config.config.limits.deny_private_candidates = true;

    ov_socket_data other = {0};
    int socket = udp_socket(&other);
    testrun(-1 != socket);
    testrun(!ov_ice_candidate_ip_is_allowed(other.host, true));

    testrun(request_in(&t, valid_request(&t), &other));

    // no answer, no pair whose checks would go there
    testrun(0 == receive(socket, 0).packets);
    testrun(1 == ov_node_count(stream->pairs));
    testrun(NULL == get_pair_by_remote(stream, &other));
    testrun(NULL == get_stream_by_remote(t.proxy, &other));

    // allowed again: answered
    t.proxy->public.config.config.limits.deny_private_candidates = false;
    testrun(request_in(&t, valid_request(&t), &other));
    testrun(1 == receive(socket, 2).success);
    testrun(get_pair_by_remote(stream, &other));

    close(socket);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_binding_request_unanswered_pairs_expire(void) {

    /* A Binding request has no protection against being sent again: a
     * captured one, sent from another address, makes a pair for that
     * address (peer reflexive). With 32 of them the stream had no room for
     * a pair any more, for as long as the session lived - neither for an
     * address the peer itself moves to, nor for a candidate signaled later.
     * A pair which was made for a request, and whose check was not answered
     * within the time a check is given, makes room when it is needed. */

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    Stream *stream = t.stream;
    Pair *signaled = t.pair;

    Request request = valid_request(&t);

    testrun(1 == ov_node_count(stream->pairs));

    /* A pair of the peer itself, made for a request as well, whose check
     * was answered */

    ov_socket_data moved = {0};
    int socket_moved = udp_socket(&moved);
    testrun(-1 != socket_moved);

    testrun(request_in(&t, request, &moved));
    Pair *answered = get_pair_by_remote(stream, &moved);
    testrun(answered);
    testrun(OV_ICE_PEER_REFLEXIVE == answered->local.type);
    testrun(check_succeeds(&t, answered, socket_moved, &moved));
    testrun(1 == answered->success_count);

    /* The request again, from addresses nobody answers at, until there is
     * no room left */

    uint16_t port = 1;

    while (ov_node_count(stream->pairs) < OV_ICE_PROXY_PAIRS_MAX) {

        ov_socket_data bogus = {.host = "127.0.0.1", .port = port++};
        testrun(ov_socket_fill_sockaddr_storage(&bogus.sa, AF_INET, bogus.host,
                                                bogus.port));

        // as if they came over some seconds (OV_ICE_PROXY_PRFLX_PAIRS_PER_SECOND)
        stream->prflx.since -= 1000000ULL;

        testrun(request_in(&t, request, &bogus));

        Pair *pair = get_pair_by_remote(stream, &bogus);
        testrun(pair);
        testrun(OV_ICE_PEER_REFLEXIVE == pair->local.type);
        testrun(0 == pair->success_count);
        testrun(0 != pair->created);
    }

    testrun(OV_ICE_PROXY_PAIRS_MAX == ov_node_count(stream->pairs));
    receive(t.socket, 0);

    /* (The pairs within the time of their check, see
     * test_binding_request_replayed_from_fresh_addresses) */

    ov_socket_data genuine = {0};
    int socket_genuine = udp_socket(&genuine);
    testrun(-1 != socket_genuine);

    /* Their time is over - but for two of them: one short of it, one made
     * just now. The pair of the signaled candidate and the pair whose
     * check was answered are as old as it gets. */

    uint64_t now = ov_time_get_current_time_usecs();
    testrun(now > 2 * OV_ICE_PROXY_PAIR_TIMEOUT_USECS);

    ov_socket_data young = {.host = "127.0.0.1", .port = 1};
    ov_socket_data almost = {.host = "127.0.0.1", .port = 2};

    for (Pair *pair = stream->pairs; pair; pair = ov_node_next(pair)) {

        if (pair->remote.socket.port == young.port)
            continue;

        pair->created = now - OV_ICE_PROXY_PAIR_TIMEOUT_USECS;

        // (the clock goes on until the request is in)
        if (pair->remote.socket.port == almost.port)
            pair->created = now + 60000000ULL - OV_ICE_PROXY_PAIR_TIMEOUT_USECS;
    }

    signaled->created = 1;
    answered->created = 1;

    testrun(request_in(&t, request, &genuine));
    testrun(1 == receive(socket_genuine, 2).success);

    Pair *pair = get_pair_by_remote(stream, &genuine);
    testrun(pair);
    testrun(OV_ICE_PEER_REFLEXIVE == pair->local.type);
    testrun(stream == get_stream_by_remote(proxy, &genuine));

    // the ones kept, and the new one
    testrun(5 == ov_node_count(stream->pairs));
    testrun(signaled == get_pair_by_remote(stream, &t.remote));
    testrun(answered == get_pair_by_remote(stream, &moved));
    testrun(NULL != get_pair_by_remote(stream, &young));
    testrun(NULL != get_pair_by_remote(stream, &almost));

    // nothing is left of the others
    ov_socket_data gone = {.host = "127.0.0.1", .port = 3};
    testrun(NULL == get_pair_by_remote(stream, &gone));
    testrun(NULL == get_stream_by_remote(proxy, &gone));

    for (Pair *p = stream->pairs; p; p = ov_node_next(p))
        testrun(p->stream == stream);

    /* The selected pair is never the one to go, and nothing goes while
     * there is room */

    Pair *selected = get_pair_by_remote(stream, &young);
    selected->created = 1;
    stream->selected = selected;
    get_pair_by_remote(stream, &almost)->created = 1;

    Pair *more = pair_create(stream);
    testrun(more);
    testrun(6 == ov_node_count(stream->pairs));
    testrun(NULL != get_pair_by_remote(stream, &almost));

    while (ov_node_count(stream->pairs) < OV_ICE_PROXY_PAIRS_MAX) {

        Pair *fill = pair_create(stream);
        testrun(fill);
        fill->remote.socket =
            (ov_socket_data){.host = "127.0.0.1", .port = port++};
    }

    // the check of the pair of the peer was answered
    pair->success_count = 1;

    // no room: the one which is over its time goes, the selected one stays
    more = pair_create(stream);
    testrun(more);
    testrun(OV_ICE_PROXY_PAIRS_MAX == ov_node_count(stream->pairs));
    testrun(NULL == get_pair_by_remote(stream, &almost));
    testrun(selected == get_pair_by_remote(stream, &young));
    testrun(selected == stream->selected);

    // nothing left to go
    testrun(NULL == pair_create(stream));
    testrun(OV_ICE_PROXY_PAIRS_MAX == ov_node_count(stream->pairs));

    close(socket_moved);
    close(socket_genuine);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_binding_request_replayed_from_fresh_addresses(void) {

    /* The captured request is sent again from fresh addresses every few
     * seconds: the stream is full of pairs which are all within the time of
     * their check, none expires. An address the peer moved to got no pair.
     * Now the oldest pair without answer makes room - never the selected
     * one, one whose check was answered, or one with a verified
     * association - and the pairs made per second are bounded. */

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    Stream *stream = t.stream;
    Pair *signaled = t.pair;

    Request request = valid_request(&t);

    // a pair of the peer whose check was answered
    ov_socket_data moved = {0};
    int socket_moved = udp_socket(&moved);
    testrun(-1 != socket_moved);

    testrun(request_in(&t, request, &moved));
    Pair *answered = get_pair_by_remote(stream, &moved);
    testrun(answered);
    testrun(check_succeeds(&t, answered, socket_moved, &moved));

    /* The bound of the pairs per second: limit - 1, limit, limit + 1 (the
     * requests are sent with the host of the peer: the bound of that host,
     * see test_binding_request_spoofer_exhausts_window) */

    uint16_t port = 1;

    // a second of its own
    stream->prflx.since -= 1000000ULL;

    for (int i = 0; i <= OV_ICE_PROXY_PRFLX_PAIRS_PER_SECOND; i++) {

        ov_socket_data bogus = {.host = "127.0.0.1", .port = port++};
        testrun(ov_socket_fill_sockaddr_storage(&bogus.sa, AF_INET, bogus.host,
                                                bogus.port));

        testrun(request_in(&t, request, &bogus));

        if (i < OV_ICE_PROXY_PRFLX_PAIRS_PER_SECOND) {
            testrun(get_pair_by_remote(stream, &bogus));
        } else {
            testrun(NULL == get_pair_by_remote(stream, &bogus));
            testrun(NULL == get_stream_by_remote(proxy, &bogus));
        }
    }

    testrun(OV_ICE_PROXY_PRFLX_PAIRS_PER_SECOND == stream->prflx.known);

    // the next second
    stream->prflx.since -= 1000000ULL;

    ov_socket_data next = {.host = "127.0.0.1", .port = port++};
    testrun(ov_socket_fill_sockaddr_storage(&next.sa, AF_INET, next.host,
                                            next.port));
    testrun(request_in(&t, request, &next));
    testrun(get_pair_by_remote(stream, &next));
    testrun(1 == stream->prflx.known);

    /* The stream is filled within some seconds, all pairs within the time
     * of their check */

    while (ov_node_count(stream->pairs) < OV_ICE_PROXY_PAIRS_MAX) {

        ov_socket_data bogus = {.host = "127.0.0.1", .port = port++};
        testrun(ov_socket_fill_sockaddr_storage(&bogus.sa, AF_INET, bogus.host,
                                                bogus.port));

        if (stream->prflx.known >= OV_ICE_PROXY_PRFLX_PAIRS_PER_SECOND)
            stream->prflx.since -= 1000000ULL;

        testrun(request_in(&t, request, &bogus));
        testrun(get_pair_by_remote(stream, &bogus));
    }

    receive(t.socket, 0);

    // the oldest ones of them: one selected, one with a verified association
    uint64_t now = ov_time_get_current_time_usecs();

    ov_socket_data first = {.host = "127.0.0.1", .port = 1};
    ov_socket_data second = {.host = "127.0.0.1", .port = 2};
    ov_socket_data third = {.host = "127.0.0.1", .port = next.port};

    Pair *selected = get_pair_by_remote(stream, &first);
    Pair *verified = get_pair_by_remote(stream, &second);
    Pair *oldest = get_pair_by_remote(stream, &third);
    testrun(selected && verified && oldest);

    for (Pair *pair = stream->pairs; pair; pair = ov_node_next(pair)) {
        testrun(now >= pair->created);
        testrun(now - pair->created < OV_ICE_PROXY_PAIR_TIMEOUT_USECS);
    }

    // older than the others, none over the time of its check
    selected->created = now - 5000000ULL;
    verified->created = now - 5000000ULL + 1;
    oldest->created = now - 5000000ULL + 2;
    signaled->created = 1;
    answered->created = 1;

    stream->selected = selected;
    verified->srtp.ready = true;

    /* The peer sends from another address: it gets a pair, the oldest pair
     * without answer goes */

    ov_socket_data genuine = {0};
    int socket_genuine = udp_socket(&genuine);
    testrun(-1 != socket_genuine);

    stream->prflx.since -= 1000000ULL;
    testrun(request_in(&t, request, &genuine));
    testrun(1 == receive(socket_genuine, 2).success);

    Pair *pair = get_pair_by_remote(stream, &genuine);
    testrun(pair);
    testrun(stream == get_stream_by_remote(proxy, &genuine));
    testrun(OV_ICE_PROXY_PAIRS_MAX == ov_node_count(stream->pairs));

    testrun(NULL == get_pair_by_remote(stream, &third));
    testrun(NULL == get_stream_by_remote(proxy, &third));
    testrun(selected == get_pair_by_remote(stream, &first));
    testrun(verified == get_pair_by_remote(stream, &second));
    testrun(signaled == get_pair_by_remote(stream, &t.remote));
    testrun(answered == get_pair_by_remote(stream, &moved));

    /* The check of the pair of the peer is answered: it stays, whatever is
     * sent again from elsewhere */

    testrun(check_succeeds(&t, pair, socket_genuine, &genuine));

    for (int i = 0; i < 2 * OV_ICE_PROXY_PAIRS_MAX; i++) {

        ov_socket_data bogus = {.host = "127.0.0.1", .port = port++};
        testrun(ov_socket_fill_sockaddr_storage(&bogus.sa, AF_INET, bogus.host,
                                                bogus.port));

        if (stream->prflx.known >= OV_ICE_PROXY_PRFLX_PAIRS_PER_SECOND)
            stream->prflx.since -= 1000000ULL;

        testrun(request_in(&t, request, &bogus));
        testrun(get_pair_by_remote(stream, &bogus));
        testrun(OV_ICE_PROXY_PAIRS_MAX == ov_node_count(stream->pairs));
    }

    receive(t.socket, 0);

    testrun(pair == get_pair_by_remote(stream, &genuine));
    testrun(selected == get_pair_by_remote(stream, &first));
    testrun(verified == get_pair_by_remote(stream, &second));
    testrun(signaled == get_pair_by_remote(stream, &t.remote));
    testrun(answered == get_pair_by_remote(stream, &moved));

    verified->srtp.ready = false;
    stream->selected = NULL;

    close(socket_moved);
    close(socket_genuine);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_unanswered_pair_with_handshake_stays(void) {

    /* A pair made for a Binding request whose check was not answered yet,
     * at which the peer runs its DTLS handshake (the peer may start it once
     * its own check succeeded): it was dropped to make room - with the
     * handshake of the peer. A pair with an association is not dropped to
     * make room, neither as the oldest one, nor once its time is over; the
     * handshake has a deadline of its own. */

    Setup t = {0};
    testrun(setup(&t, false));

    Stream *stream = t.stream;

    SSL_CTX *ctx = SSL_CTX_new(DTLS_server_method());
    testrun(ctx);

    uint16_t port = 1;

    while (ov_node_count(stream->pairs) < OV_ICE_PROXY_PAIRS_MAX) {

        Pair *fill = pair_create(stream);
        testrun(fill);
        fill->remote.socket =
            (ov_socket_data){.host = "127.0.0.1", .port = port++};
        fill->local.type = OV_ICE_PEER_REFLEXIVE;
    }

    uint64_t now = ov_time_get_current_time_usecs();

    ov_socket_data a = {.host = "127.0.0.1", .port = 1};
    ov_socket_data b = {.host = "127.0.0.1", .port = 2};

    Pair *handshake = get_pair_by_remote(stream, &a);
    Pair *second = get_pair_by_remote(stream, &b);
    testrun(handshake && second);

    for (Pair *pair = stream->pairs; pair; pair = ov_node_next(pair))
        pair->created = now;

    handshake->created = now - 2;
    second->created = now - 1;
    t.pair->created = 1;

    /* The handshake of the peer: our cookie was returned to it. The second
     * oldest has an association nobody returned a cookie to (a DTLS 1.3
     * ClientHello without cookie, sent by anybody from any address): it
     * does not keep its pair. */
    handshake->dtls.ssl = SSL_new(ctx);
    testrun(handshake->dtls.ssl);
    testrun(ov_dtls_cookie_mark_returned(handshake->dtls.ssl));
    second->dtls.ssl = SSL_new(ctx);
    testrun(second->dtls.ssl);

    // the oldest one without answer is the one with the handshake
    testrun(pair_create(stream));
    testrun(OV_ICE_PROXY_PAIRS_MAX == ov_node_count(stream->pairs));
    testrun(handshake == get_pair_by_remote(stream, &a));
    testrun(NULL == get_pair_by_remote(stream, &b));

    // the time of all of them is over
    for (Pair *pair = stream->pairs; pair; pair = ov_node_next(pair))
        if (pair != t.pair)
            pair->created = now - OV_ICE_PROXY_PAIR_TIMEOUT_USECS - 1;

    // (the ones kept: signaled, the handshake, the two made just now)
    testrun(pair_create(stream));
    testrun(4 == ov_node_count(stream->pairs));
    testrun(handshake == get_pair_by_remote(stream, &a));
    testrun(t.pair == get_pair_by_remote(stream, &t.remote));

    // without its association it goes
    dtls_drop(handshake);

    for (Pair *pair = stream->pairs; pair; pair = ov_node_next(pair))
        if (pair != t.pair)
            pair->created = now - OV_ICE_PROXY_PAIR_TIMEOUT_USECS - 1;

    while (ov_node_count(stream->pairs) < OV_ICE_PROXY_PAIRS_MAX) {

        Pair *fill = pair_create(stream);
        testrun(fill);
        fill->remote.socket =
            (ov_socket_data){.host = "127.0.0.1", .port = port++};
        fill->local.type = OV_ICE_PEER_REFLEXIVE;
    }

    testrun(pair_create(stream));
    testrun(NULL == get_pair_by_remote(stream, &a));

    SSL_CTX_free(ctx);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_binding_request_spoofer_exhausts_window(void) {

    /* The pairs made for Binding requests per second are bounded: whoever
     * sent a captured request again from as many addresses (spoofed) as the
     * bound allows, at the start of each second, used them up, and the
     * address the peer moved to got its success response, but no pair. An
     * address of a host the peer was seen at (an address of it whose check
     * was answered: a new port of its NAT) has a bound of its own.
     *
     * The host of a candidate of the SDP, not checked, was taken as one the
     * peer was seen at: whoever knows the address of the peer (a private
     * one of its LAN, the public one of a NAT shared with others) used up
     * the bound of the peer with that host and any port. */

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    Stream *stream = t.stream;

    Request request = valid_request(&t);

    // the signaled candidate of the peer is of its host
    testrun(0 == strcmp("127.0.0.1", t.remote.host));
    testrun(0 == t.pair->success_count);

    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 100; // (ports nobody listens at)

    /* No check answered so far: the host of the signaled candidate has the
     * bound of all others (limit - 1, limit, limit + 1), a stranger finds
     * it used up */

    for (int i = 0; i <= OV_ICE_PROXY_PRFLX_PAIRS_PER_SECOND; i++) {

        ov_socket_data same = {.host = "127.0.0.1", .port = port++};
        testrun(ov_socket_fill_sockaddr_storage(&same.sa, AF_INET, same.host,
                                                same.port));

        testrun(request_in(&t, request, &same));

        if (i < OV_ICE_PROXY_PRFLX_PAIRS_PER_SECOND) {
            testrun(get_pair_by_remote(stream, &same));
        } else {
            testrun(NULL == get_pair_by_remote(stream, &same));
        }
    }

    ov_socket_data first_stranger = {.host = "127.0.9.8", .port = port++};
    testrun(ov_socket_fill_sockaddr_storage(
        &first_stranger.sa, AF_INET, first_stranger.host, first_stranger.port));
    testrun(request_in(&t, request, &first_stranger));
    testrun(NULL == get_pair_by_remote(stream, &first_stranger));

    receive(t.socket, 0);

    /* The next second: the check of the signaled candidate of the peer is
     * answered, its host is one the peer was seen at */

    stream->prflx.since -= 1000000ULL;
    testrun(check_succeeds(&t, t.pair, t.socket, &t.remote));
    testrun(1 == t.pair->success_count);

    /* The spoofer, from hosts the peer was never seen at: the bound of the
     * second, limit - 1, limit, limit + 1 */

    for (int i = 0; i <= OV_ICE_PROXY_PRFLX_PAIRS_PER_SECOND; i++) {

        snprintf(host, sizeof(host), "127.0.%i.%i", 1 + i / 200,
                 2 + (i % 200));

        ov_socket_data bogus = {.port = port++};
        snprintf(bogus.host, sizeof(bogus.host), "%s", host);
        testrun(ov_socket_fill_sockaddr_storage(&bogus.sa, AF_INET, bogus.host,
                                                bogus.port));

        testrun(request_in(&t, request, &bogus));

        if (i < OV_ICE_PROXY_PRFLX_PAIRS_PER_SECOND) {
            testrun(get_pair_by_remote(stream, &bogus));
        } else {
            testrun(NULL == get_pair_by_remote(stream, &bogus));
            testrun(NULL == get_stream_by_remote(proxy, &bogus));
        }
    }

    receive(t.socket, 0);

    /* Within the same second the peer sends from a new port of its host:
     * it gets a pair, and its success response */

    ov_socket_data genuine = {0};
    int socket_genuine = udp_socket(&genuine);
    testrun(-1 != socket_genuine);

    testrun(request_in(&t, request, &genuine));
    testrun(1 == receive(socket_genuine, 2).success);

    Pair *pair = get_pair_by_remote(stream, &genuine);
    testrun(pair);
    testrun(OV_ICE_PEER_REFLEXIVE == pair->local.type);
    testrun(stream == get_stream_by_remote(proxy, &genuine));

    /* The host of the peer has a bound of its own: limit - 1, limit,
     * limit + 1 (the spoofer which uses the address of the host of the
     * peer gets as far as that) */

    for (uint32_t i = 1; i <= OV_ICE_PROXY_PRFLX_PAIRS_PER_SECOND; i++) {

        ov_socket_data same = {.host = "127.0.0.1", .port = port++};
        testrun(ov_socket_fill_sockaddr_storage(&same.sa, AF_INET, same.host,
                                                same.port));

        testrun(request_in(&t, request, &same));

        if (i < OV_ICE_PROXY_PRFLX_PAIRS_PER_SECOND) {
            testrun(get_pair_by_remote(stream, &same));
        } else {
            testrun(NULL == get_pair_by_remote(stream, &same));
        }
    }

    receive(t.socket, 0);

    // the next second: both bounds are new
    stream->prflx.since -= 1000000ULL;

    ov_socket_data stranger = {.host = "127.0.9.9", .port = port++};
    testrun(ov_socket_fill_sockaddr_storage(&stranger.sa, AF_INET,
                                            stranger.host, stranger.port));
    testrun(request_in(&t, request, &stranger));
    testrun(get_pair_by_remote(stream, &stranger));

    ov_socket_data again = {.host = "127.0.0.1", .port = port++};
    testrun(ov_socket_fill_sockaddr_storage(&again.sa, AF_INET, again.host,
                                            again.port));
    testrun(request_in(&t, request, &again));
    testrun(get_pair_by_remote(stream, &again));

    receive(t.socket, 0);

    close(socket_genuine);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_binding_request_use_candidate(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    Session *session = t.session;
    Stream *stream = t.stream;
    Pair *pair = t.pair;

    /* The proxy is controlled: the pair of a request with USE-CANDIDATE is
     * nominated, and selected once a check of the proxy succeeded for it
     * (RFC 8445 7.3.1.5) */

    session->controlling = false;

    Request request = valid_request(&t);
    request.role = 1;
    request.tiebreaker = 1000;
    request.use_candidate = true;

    testrun(request_in(&t, request, &t.remote));

    Received r = receive(t.socket, 3);
    testrun(1 == r.success);
    testrun(same_transaction(sent, r.response));
    testrun(integrity_ok(r.response, r.response_size, stream->local.pass));

    testrun(!session->controlling);
    testrun(pair->nominated);
    testrun(NULL == stream->selected);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state_protocol.stun);
    testrun(stream == get_stream_by_remote(proxy, &t.remote));

    /* The check of the pair is sent right away, and once more as triggered
     * check, never with USE-CANDIDATE */
    testrun(2 == r.requests);
    testrun(0 == r.nominations);
    testrun(get_attr(r.request, r.request_size, ICE_CONTROLLED));
    testrun(pair == transaction_get(proxy, r.request + 8));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);

    // a response of someone who does not know the password selects nothing
    Response wrong = valid_response;
    wrong.pass = TEST_WRONG_PASS;
    testrun(response_in(&t, r.request, wrong, &t.remote));
    testrun(NULL == stream->selected);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state_protocol.stun);

    // the response of the peer does
    testrun(response_in(&t, r.request, valid_response, &t.remote));
    testrun(OV_ICE_PAIR_SUCCESS == pair->state);
    testrun(pair == stream->selected);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.stun);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);

    // DTLS is not done: stream and session stay running, session_timeout stays armed
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED != session->state);
    testrun(OV_TIMER_INVALID != session->timer.session_timeout);
    testrun(OV_TIMER_INVALID == session->timer.report);
    receive(t.socket, 0);

    // another nomination of the pair selected: answered, checked again
    // (the last check is older than Ta)
    pair->progress.last -=
        proxy->public.config.config.timeouts.stun.connectivity_pace_usecs;
    testrun(request_in(&t, request, &t.remote));
    r = receive(t.socket, 2);
    testrun(1 == r.success);
    testrun(1 == r.requests);
    testrun(pair == stream->selected);
    testrun(OV_ICE_PAIR_SUCCESS == pair->state);
    testrun(1 == ov_node_count(stream->pairs));

    /* Nominations within Ta of the last check: each one answered, no
     * immediate check of the pair for any of them (whoever knows the
     * credentials made the proxy send a check for each request) */
    for (int i = 0; i < 10; ++i) {
        pair->progress.last = ov_time_get_current_time_usecs();
        testrun(request_in(&t, request, &t.remote));
    }
    r = receive(t.socket, 10);
    testrun(10 == r.success);
    testrun(0 == r.requests);
    testrun(pair == stream->selected);
    testrun(OV_ICE_PAIR_SUCCESS == pair->state);

    setup_clear(&t);

    /* The proxy is controlling: USE-CANDIDATE of the controlled peer
     * nominates nothing */

    testrun(setup(&t, false));

    testrun(t.session->controlling);

    request = valid_request(&t);
    request.use_candidate = true;

    testrun(request_in(&t, request, &t.remote));

    r = receive(t.socket, 2);
    testrun(1 == r.success);
    testrun(1 == r.requests);
    testrun(0 == r.nominations);
    testrun(!t.pair->nominated);
    testrun(NULL == t.stream->selected);

    testrun(response_in(&t, r.request, valid_response, &t.remote));
    testrun(OV_ICE_PAIR_SUCCESS == t.pair->state);
    testrun(!t.pair->nominated);
    testrun(NULL == t.stream->selected);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == t.stream->state_protocol.stun);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* No refill for the source any more, however long the test takes: the time of
 * the last one is ahead */
static void source_hold(ov_ice_proxy *proxy, const ov_socket_data *remote) {

    size_t slot = stun_unauth_source_slot(proxy, remote);
    proxy->stun_unauth_source.slot[slot].last_refill_usec = UINT64_MAX;
}

/*----------------------------------------------------------------------------*/

int test_binding_request_role_conflict_source_checked(void) {

    /* A request with the credentials which ends in 487 Role Conflict: no
     * answer to a source deny_private_candidates refuses, and answers to
     * an allowed one within the limit of its address only (a captured
     * request may be sent again with the address of a victim as source).
     * The empty bucket of all does not keep the 487 from the peer. */

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    Session *session = t.session;

    testrun(session->controlling);
    session->tiebreaker = 1000;

    Request conflict = valid_request(&t);
    conflict.role = 1;
    conflict.tiebreaker = 10;

    proxy->stun_unauth.tokens = 0;
    proxy->stun_unauth.last_refill_usec = UINT64_MAX;

    // a denied source (loopback): nothing
    proxy->public.config.config.limits.deny_private_candidates = true;

    for (int i = 0; i < 20; i++)
        testrun(request_in(&t, conflict, &t.remote));

    testrun(0 == receive(t.socket, 0).packets);
    testrun(session->controlling);
    testrun(1000 == session->tiebreaker);

    // allowed: the burst of the source (which is not refilled here)
    proxy->public.config.config.limits.deny_private_candidates = false;

    for (int i = 0; i < 50; i++) {
        testrun(request_in(&t, conflict, &t.remote));
        source_hold(proxy, &t.remote);
    }

    Received r = receive(t.socket, 1);
    testrun(r.errors >= 1);
    testrun(r.errors <= (int)STUN_UNAUTH_SOURCE_BURST);
    testrun(r.errors == r.packets);
    testrun(ICE_ROLE_CONFLICT == r.code);
    testrun(0 == proxy->stun_unauth.tokens);
    testrun(session->controlling);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_binding_request_role_conflict(void) {

    /* RFC 8445 7.3.1.1 */

    Setup t = {0};
    testrun(setup(&t, false));

    Session *session = t.session;
    Pair *pair = t.pair;

    testrun(session->controlling);
    session->tiebreaker = 1000;

    /* The priority of the pair depends on the role: g is the priority of
     * the candidate of the controlling agent */
    pair->remote.priority = 5;
    testrun(pair_calculate_priority(pair));
    uint64_t controlling = pair->priority;
    testrun(1 == (controlling & 0x01));

    /* Both controlling. The tiebreaker of the proxy is larger or equal: 487,
     * the role is kept */

    Request request = valid_request(&t);
    request.role = 1;

    uint64_t keep[] = {10, 999, 1000};

    for (size_t i = 0; i < sizeof(keep) / sizeof(keep[0]); i++) {

        request.tiebreaker = keep[i];
        testrun(request_in(&t, request, &t.remote));

        Received r = receive(t.socket, 1);
        testrun(1 == r.packets);
        testrun(1 == r.errors);
        testrun(ICE_ROLE_CONFLICT == r.code);
        testrun(same_transaction(sent, r.response));
        testrun(fingerprint_ok(r.response, r.response_size));
        testrun(session->controlling);
        testrun(1000 == session->tiebreaker);
    }

    // a request refused does not count as a check of the peer
    testrun(0 == ov_dict_count(t.proxy->remote));
    testrun(OV_ICE_PAIR_FROZEN == pair->state);
    testrun(controlling == pair->priority);

    /* The tiebreaker of the peer is larger: the proxy is controlled from
     * now on, the request is answered */

    request.tiebreaker = 1001;
    testrun(request_in(&t, request, &t.remote));

    Received r = receive(t.socket, 2);
    testrun(1 == r.success);
    testrun(0 == r.errors);
    testrun(same_transaction(sent, r.response));
    testrun(integrity_ok(r.response, r.response_size, t.stream->local.pass));
    testrun(!session->controlling);
    testrun(t.stream == get_stream_by_remote(t.proxy, &t.remote));

    // the priorities of the pairs are those of the new role
    testrun(controlling - 1 == pair->priority);

    // as the check of the proxy is
    testrun(1 == r.requests);
    testrun(get_attr(r.request, r.request_size, ICE_CONTROLLED));
    testrun(!get_attr(r.request, r.request_size, ICE_CONTROLLING));

    /* Both controlled. The tiebreaker of the peer is larger: 487 */

    request.role = 2;
    request.tiebreaker = 1001;
    testrun(request_in(&t, request, &t.remote));

    r = receive(t.socket, 1);
    testrun(1 == r.packets);
    testrun(1 == r.errors);
    testrun(ICE_ROLE_CONFLICT == r.code);
    testrun(!session->controlling);
    testrun(controlling - 1 == pair->priority);

    // larger or equal of the proxy: the proxy is controlling again
    request.tiebreaker = 1000;
    testrun(request_in(&t, request, &t.remote));

    r = receive(t.socket, 1);
    testrun(1 == r.success);
    testrun(0 == r.errors);
    testrun(session->controlling);
    testrun(controlling == pair->priority);

    // no conflict: the roles differ, whatever the tiebreaker
    request.tiebreaker = UINT64_MAX;
    testrun(request_in(&t, request, &t.remote));
    testrun(1 == receive(t.socket, 1).success);
    testrun(session->controlling);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* What the loop does once the pace of the checks is over */
static bool stream_check_next(Session *session) {

    ov_event_loop *loop = session->proxy->public.config.loop;
    uint32_t id = session->timer.connectivity;

    return (OV_TIMER_INVALID != id) && loop->timer.unset(loop, id, NULL) &&
           connectivity_check_send_next(id, session->streams);
}

/*----------------------------------------------------------------------------*/

int test_success_response(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    Session *session = t.session;
    Stream *stream = t.stream;
    Pair *pair = t.pair;

    // the address of the peer with another port, and another host
    ov_socket_data port = t.remote;
    port.port++;

    ov_socket_data host = t.remote;
    strcpy(host.host, "127.0.0.2");

    testrun(send_stun_binding_request(proxy, pair));
    Received r = receive(t.socket, 1);
    testrun(1 == r.requests);

    uint8_t request[20] = {0};
    memcpy(request, r.request, 20);

    /* Responses which are ignored */

    // of an unknown transaction
    uint8_t unknown[20] = {0};
    memcpy(unknown, request, 20);
    unknown[19] ^= 0xff;
    testrun(response_in(&t, unknown, valid_response, &t.remote));

    // not of the address checked (RFC 8445 7.2.5.2.1)
    testrun(response_in(&t, request, valid_response, &port));
    testrun(response_in(&t, request, valid_response, &host));

    // not signed with the password of the peer
    Response response = valid_response;
    response.pass = NULL;
    testrun(response_in(&t, request, response, &t.remote));

    response.pass = TEST_WRONG_PASS;
    testrun(response_in(&t, request, response, &t.remote));

    response.pass = stream->local.pass;
    testrun(response_in(&t, request, response, &t.remote));

    // without FINGERPRINT
    response = valid_response;
    response.fingerprint = false;
    testrun(response_in(&t, request, response, &t.remote));

    // nothing changed, the transaction is not used up
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(0 == pair->success_count);
    testrun(0 != pair->progress.started);
    testrun(0 == ov_list_count(stream->valid));
    testrun(0 == ov_list_count(stream->trigger));
    testrun(0 == ov_dict_count(proxy->remote));
    testrun(1 == ov_dict_count(proxy->transactions));
    testrun(pair == transaction_get(proxy, request + 8));
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(0 == receive(t.socket, 0).packets);

    /* The response of the peer */

    testrun(response_in(&t, request, valid_response, &t.remote));

    testrun(OV_ICE_PAIR_SUCCESS == pair->state);
    testrun(1 == pair->success_count);
    testrun(1 == ov_list_count(stream->valid));
    testrun(0 != ov_list_get_pos(stream->valid, pair));

    // the next check is sent at once, see below
    testrun(0 != pair->progress.started);

    // the transaction is used up
    testrun(NULL == transaction_get(proxy, request + 8));

    // the address is registered for the stream
    testrun(1 == ov_dict_count(proxy->remote));
    testrun(stream == get_stream_by_remote(proxy, &t.remote));

    // nothing is nominated by one success
    testrun(!pair->nominated);
    testrun(NULL == stream->selected);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state_protocol.stun);

    // the pair is checked again, the checks of the session run
    r = receive(t.socket, 1);
    testrun(1 == r.requests);
    testrun(0 == r.nominations);
    testrun(!same_transaction(request, r.request));
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    // it is lost: sent again, once its time is over
    testrun(stream_check_next(session));
    testrun(0 == receive(t.socket, 0).requests);
    pair->progress.last -= OV_ICE_PROXY_PAIR_RETRANSMIT_USECS;
    testrun(stream_check_next(session));
    r = receive(t.socket, 1);
    testrun(1 == r.requests);
    testrun(OV_ICE_PAIR_SUCCESS == pair->state);

    // the response again counts nothing
    testrun(response_in(&t, request, valid_response, &t.remote));
    testrun(1 == pair->success_count);
    testrun(1 == ov_list_count(stream->valid));

    /* A response without XOR-MAPPED-ADDRESS is no success, its transaction
     * is used up */

    memcpy(request, r.request, 20);
    response = valid_response;
    response.xmap = false;
    testrun(2 == ov_dict_count(proxy->transactions));
    testrun(response_in(&t, request, response, &t.remote));
    testrun(1 == pair->success_count);

    // (the one of the check which was lost is left)
    testrun(1 == ov_dict_count(proxy->transactions));
    testrun(!transaction_get(proxy, request + 8));

    testrun(response_in(&t, request, valid_response, &t.remote));
    testrun(1 == pair->success_count);

    // the pair is in the valid pairs once
    testrun(send_stun_binding_request(proxy, pair));
    r = receive(t.socket, 1);
    testrun(1 == r.requests);
    testrun(response_in(&t, r.request, valid_response, &t.remote));
    testrun(2 == pair->success_count);
    testrun(1 == ov_list_count(stream->valid));
    testrun(1 == ov_list_count(stream->trigger));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_success_response_nomination(void) {

    /* The controlling proxy nominates a pair once 3 of its checks succeeded,
     * and selects it with the success of the check with USE-CANDIDATE */

    Setup t = {0};
    testrun(setup(&t, false));

    Session *session = t.session;
    Stream *stream = t.stream;
    Pair *pair = t.pair;

    testrun(session->controlling);
    testrun(OV_TIMER_INVALID != session->timer.session_timeout);

    // the first check
    testrun(session_checklists_run(session));
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    int nominations = 0;
    int requests = 0;

    for (int i = 0; (i < 10) && !stream->selected; i++) {

        Received r = receive(t.socket, 1);
        testrun(1 == r.requests);
        requests++;

        if (r.nominations) {

            // not before 3 checks succeeded
            testrun(3 <= pair->success_count);
            testrun(pair->nominated);
            nominations++;

        } else {

            testrun(3 > pair->success_count);
        }

        testrun(NULL == stream->selected);
        testrun(response_in(&t, r.request, valid_response, &t.remote));
        testrun(requests == (int)pair->success_count);

        if (3 == pair->success_count) {
            testrun(pair->nominated);
            testrun(OV_TIMER_INVALID != stream->timer.nominate);
        }

        // the next check of the pair
        if (!stream->selected)
            testrun(fire_connectivity(&t, stream));
    }

    testrun(4 == requests);
    testrun(1 == nominations);
    testrun(4 == pair->success_count);

    testrun(pair == stream->selected);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.stun);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED != session->state);

    // the timers of the checks are done; session_timeout stays armed for DTLS/SRTP
    testrun(OV_TIMER_INVALID == stream->timer.nominate);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(OV_TIMER_INVALID != session->timer.session_timeout);

    // nothing else is sent
    testrun(0 == receive(t.socket, 0).packets);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_error_response(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    Session *session = t.session;
    Stream *stream = t.stream;
    Pair *pair = t.pair;

    ov_socket_data port = t.remote;
    port.port++;

    ov_socket_data host = t.remote;
    strcpy(host.host, "127.0.0.2");

    /* Non-487 error responses fail the pair of the transaction (RFC 8445
     * 7.2.5.2.2); 487 Role Conflict triggers a role switch (RFC 8445 7.2.5.1)
     * without failing the pair. */

    uint16_t codes[] = {400, 401};

    for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {

        testrun(send_stun_binding_request(proxy, pair));
        Received r = receive(t.socket, 1);
        testrun(1 == r.requests);
        testrun(OV_ICE_PAIR_PROGRESS == pair->state);
        testrun(1 == ov_dict_count(proxy->transactions));

        /* Errors which are ignored: the id of the transaction is known to
         * anyone on the path */

        Response response = {
            .pass = TEST_PASS, .fingerprint = true, .error = codes[i]};

        // not of the address checked
        testrun(response_in(&t, r.request, response, &port));
        testrun(response_in(&t, r.request, response, &host));

        // not signed with the password of the peer
        response.pass = NULL;
        testrun(response_in(&t, r.request, response, &t.remote));
        response.pass = TEST_WRONG_PASS;
        testrun(response_in(&t, r.request, response, &t.remote));

        // of an unknown transaction
        uint8_t unknown[20] = {0};
        memcpy(unknown, r.request, 20);
        unknown[8] ^= 0xff;
        response.pass = TEST_PASS;
        testrun(response_in(&t, unknown, response, &t.remote));

        testrun(OV_ICE_PAIR_PROGRESS == pair->state);
        testrun(0 != pair->progress.started);
        testrun(1 == ov_dict_count(proxy->transactions));

        /* The error of the peer, FINGERPRINT is not required */

        response.fingerprint = (0 == i);
        testrun(response_in(&t, r.request, response, &t.remote));

        testrun(OV_ICE_PAIR_FAILED == pair->state);
        testrun(0 == pair->progress.started);
        testrun(0 == pair->success_count);
        testrun(0 == ov_dict_count(proxy->transactions));
        testrun(0 == ov_list_count(stream->valid));
        testrun(session->controlling);

        // again: the transaction is gone
        pair->state = OV_ICE_PAIR_WAITING;
        testrun(response_in(&t, r.request, response, &t.remote));
        testrun(OV_ICE_PAIR_WAITING == pair->state);

        /* More candidates may come: the stream runs on, the failed pair is
         * not checked again */

        testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state_protocol.stun);
        testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state);
        testrun(OV_TIMER_INVALID != session->timer.connectivity);
        testrun(0 == receive(t.socket, 0).packets);
    }

    /* 487 Role Conflict switches the session role per RFC 8445 7.2.5.1 */
    {
        bool was_controlling = session->controlling;

        /* Two checks of the pair are open, both sent in the old role */
        testrun(send_stun_binding_request(proxy, pair));
        Received first = receive(t.socket, 1);
        testrun(1 == first.requests);
        testrun(OV_ICE_PAIR_PROGRESS == pair->state);

        testrun(send_stun_binding_request(proxy, pair));
        Received second = receive(t.socket, 1);
        testrun(1 == second.requests);
        testrun(!same_transaction(first.request, second.request));
        testrun(2 == ov_dict_count(proxy->transactions));

        Response response = {
            .pass = TEST_PASS, .fingerprint = true, .error = 487};
        testrun(response_in(&t, first.request, response, &t.remote));

        testrun(session->controlling == !was_controlling);
        testrun(OV_ICE_PAIR_FAILED != pair->state);
        testrun(1 == ov_dict_count(proxy->transactions));

        /* The pair is checked again, in the new role */
        testrun(send_stun_binding_request(proxy, pair));
        Received third = receive(t.socket, 1);
        testrun(1 == third.requests);
        testrun(2 == ov_dict_count(proxy->transactions));

        /* The check sent before the switch is answered with 487 as well,
         * after the pair was sent in the new role: the role was switched
         * for that conflict already, it stays */
        testrun(response_in(&t, second.request, response, &t.remote));

        testrun(session->controlling == !was_controlling);
        testrun(OV_ICE_PAIR_FAILED != pair->state);
        testrun(1 == ov_dict_count(proxy->transactions));

        /* ... while a conflict of the new role switches again */
        testrun(response_in(&t, third.request, response, &t.remote));

        testrun(session->controlling == was_controlling);
        testrun(0 == ov_dict_count(proxy->transactions));

        /* Restore controlling role for subsequent checks in this test */
        session->controlling = was_controlling;
        pair->state = OV_ICE_PAIR_WAITING;
        pair->progress.started = 0;
    }

    // an error does not register the address
    testrun(0 == ov_dict_count(proxy->remote));

    setup_clear(&t);

    /* With the end of the candidates the stream fails with its last pair,
     * and the session with its last stream */

    testrun(setup(&t, true));

    proxy = t.proxy;
    session = t.session;
    stream = t.stream;
    pair = t.pair;

    testrun(stream->remote.gathered);
    testrun(OV_TIMER_INVALID != session->timer.session_timeout);

    testrun(send_stun_binding_request(proxy, pair));
    Received r = receive(t.socket, 1);
    testrun(1 == r.requests);

    Response response = {.pass = TEST_PASS, .fingerprint = true, .error = 400};
    testrun(response_in(&t, r.request, response, &t.remote));

    testrun(OV_ICE_PAIR_FAILED == pair->state);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state_protocol.stun);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == session->state);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(OV_TIMER_INVALID == session->timer.session_timeout);

    // reported from the event loop, once
    testrun(0 == events.failed);
    testrun(OV_TIMER_INVALID != session->timer.report);

    for (int i = 0; (i < 100) && (0 == events.failed); i++)
        t.loop->run(t.loop, 5000);

    t.loop->run(t.loop, 5000);

    testrun(1 == events.failed);
    testrun(0 == events.completed);
    testrun(0 == events.drops);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A source address the slot of which is not the one of other */
static ov_socket_data source_other_than(ov_ice_proxy *proxy,
                                        const ov_socket_data *other) {

    ov_socket_data out = {0};
    struct sockaddr_in *in = (struct sockaddr_in *)&out.sa;
    in->sin_family = AF_INET;

    for (uint32_t i = 1; i < 1000; i++) {
        in->sin_addr.s_addr = htonl(0xc0000200 + i);
        if (stun_unauth_source_slot(proxy, &out) !=
            stun_unauth_source_slot(proxy, other))
            break;
    }

    return out;
}

/*----------------------------------------------------------------------------*/

int test_unauthenticated_rate_limit_per_source(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    proxy->public.config.config.limits.allow_plain_stun = true;

    testrun(!stun_unauth_allow_from(NULL, &t.remote));
    testrun(!stun_unauth_allow_from(proxy, NULL));

    // one sender gets its share, not the whole bucket

    Request plain = valid_request(&t);
    plain.priority = false;

    for (size_t i = 0; i < 2 * STUN_UNAUTH_SOURCE_BURST; i++) {

        testrun(request_in(&t, plain, &t.remote));

        // filled with the first one, and not again
        source_hold(proxy, &t.remote);
        proxy->stun_unauth.last_refill_usec = UINT64_MAX;
    }

    Received r = receive(t.socket, STUN_UNAUTH_SOURCE_BURST);
    testrun(STUN_UNAUTH_SOURCE_BURST == r.success);
    testrun(0 == receive(t.socket, 0).packets);
    testrun(STUN_UNAUTH_BURST - STUN_UNAUTH_SOURCE_BURST ==
            proxy->stun_unauth.tokens);

    // another port is the same sender
    ov_socket_data port = t.remote;
    ((struct sockaddr_in *)&port.sa)->sin_port ^= htons(1);
    testrun(!stun_unauth_allow_from(proxy, &port));

    // somebody else is answered
    ov_socket_data other = source_other_than(proxy, &t.remote);
    testrun(stun_unauth_source_slot(proxy, &other) !=
            stun_unauth_source_slot(proxy, &t.remote));
    testrun(stun_unauth_allow_from(proxy, &other));
    testrun(STUN_UNAUTH_BURST - STUN_UNAUTH_SOURCE_BURST - 1 ==
            proxy->stun_unauth.tokens);

    // nothing left for all: the share of the source is kept
    proxy->stun_unauth.tokens = 0;
    proxy->stun_unauth.last_refill_usec = UINT64_MAX;
    size_t slot = stun_unauth_source_slot(proxy, &other);
    uint32_t left = proxy->stun_unauth_source.slot[slot].tokens;
    testrun(!stun_unauth_allow_from(proxy, &other));
    testrun(left == proxy->stun_unauth_source.slot[slot].tokens);

    // refilled with the time
    proxy->stun_unauth.tokens = 5;
    slot = stun_unauth_source_slot(proxy, &t.remote);
    uint64_t start = ov_time_get_current_time_usecs();
    proxy->stun_unauth_source.slot[slot].last_refill_usec =
        start - 2 * STUN_UNAUTH_SOURCE_REFILL_USEC;
    testrun(stun_unauth_allow_from(proxy, &t.remote));

    // two of them, one is used: and more only if it took that long
    testrun(1 <= proxy->stun_unauth_source.slot[slot].tokens);
    testrun((ov_time_get_current_time_usecs() - start) /
                STUN_UNAUTH_SOURCE_REFILL_USEC + 1 >=
            proxy->stun_unauth_source.slot[slot].tokens);
    testrun(4 == proxy->stun_unauth.tokens);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_unauthenticated_rate_limit(void) {

    /* Answers to requests which are not authenticated are limited: they are
     * sent to an address nobody proved to own (reflection) */

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;

    testrun(!stun_unauth_allow(NULL));

    // the bucket is filled with the first answer
    testrun(0 == proxy->stun_unauth.last_refill_usec);
    testrun(0 == proxy->stun_unauth.tokens);

    Request wrong = valid_request(&t);
    wrong.pass = TEST_WRONG_PASS;

    testrun(request_in(&t, wrong, &t.remote));
    testrun(1 == receive(t.socket, 1).errors);
    testrun(0 != proxy->stun_unauth.last_refill_usec);
    testrun(STUN_UNAUTH_BURST - 1 == proxy->stun_unauth.tokens);

    /* Two answers left, no refill: the time of the last one is ahead */

    proxy->stun_unauth.tokens = 2;
    proxy->stun_unauth.last_refill_usec = UINT64_MAX;

    Request plain = valid_request(&t);
    plain.priority = false;

    Request conflict = valid_request(&t);
    conflict.role = 1;
    conflict.tiebreaker = 0;

    // an error, and a plain response
    testrun(request_in(&t, wrong, &t.remote));
    Received r = receive(t.socket, 1);
    testrun(1 == r.errors);
    testrun(401 == r.code);
    testrun(1 == proxy->stun_unauth.tokens);

    proxy->public.config.config.limits.allow_plain_stun = true;
    testrun(request_in(&t, plain, &t.remote));
    testrun(1 == receive(t.socket, 1).success);
    testrun(0 == proxy->stun_unauth.tokens);

    // the bucket is empty: no unauthenticated answer
    for (int i = 0; i < 3; i++) {

        testrun(request_in(&t, wrong, &t.remote));
        testrun(request_in(&t, plain, &t.remote));

        Request invalid = valid_request(&t);
        invalid.pass = NULL;
        testrun(request_in(&t, invalid, &t.remote));
    }

    testrun(0 == receive(t.socket, 0).packets);
    testrun(0 == proxy->stun_unauth.tokens);
    testrun(UINT64_MAX == proxy->stun_unauth.last_refill_usec);
    testrun(stun_unauth_allow(proxy) == false);

    // nothing of them was accepted without answer
    testrun(0 == ov_dict_count(proxy->remote));
    testrun(t.session->controlling);

    /* Authenticated requests (including 487 Role Conflict) are not limited
     * by the unauthenticated bucket, and take nothing from it */

    testrun(request_in(&t, conflict, &t.remote));
    r = receive(t.socket, 1);
    testrun(1 == r.errors);
    testrun(487 == r.code);
    testrun(0 == proxy->stun_unauth.tokens);

    testrun(request_in(&t, valid_request(&t), &t.remote));
    r = receive(t.socket, 2);
    testrun(1 == r.success);
    testrun(1 == r.requests);
    testrun(integrity_ok(r.response, r.response_size, t.stream->local.pass));
    testrun(0 == proxy->stun_unauth.tokens);
    testrun(t.stream == get_stream_by_remote(proxy, &t.remote));

    proxy->stun_unauth.tokens = 5;
    testrun(request_in(&t, valid_request(&t), &t.remote));
    testrun(1 == receive(t.socket, 1).success);
    testrun(5 == proxy->stun_unauth.tokens);

    /* Refilled with the time, up to the burst: the last refill was long
     * ago */

    proxy->stun_unauth.tokens = 0;
    proxy->stun_unauth.last_refill_usec = 1;

    testrun(request_in(&t, wrong, &t.remote));
    r = receive(t.socket, 1);
    testrun(1 == r.errors);
    testrun(401 == r.code);
    testrun(STUN_UNAUTH_BURST - 1 == proxy->stun_unauth.tokens);
    testrun(1 < proxy->stun_unauth.last_refill_usec);

    // 2 intervals ago, with 62 of 64 left: full again, not more
    proxy->stun_unauth.tokens = STUN_UNAUTH_BURST - 2;
    proxy->stun_unauth.last_refill_usec =
        ov_time_get_current_time_usecs() - 2 * STUN_UNAUTH_REFILL_USEC;

    testrun(stun_unauth_allow(proxy));
    testrun(STUN_UNAUTH_BURST - 1 == proxy->stun_unauth.tokens);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_stream_update_stun(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    Session *session = t.session;
    Stream *stream = t.stream;
    Pair *pair = t.pair;

    testrun(!stream_update_stun(NULL));

    /* All pairs failed: the stream fails with the end of the candidates
     * only */

    pair->state = OV_ICE_PAIR_FAILED;
    testrun(!stream->remote.gathered);
    testrun(stream_update_stun(stream));
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state_protocol.stun);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state);

    // not with a pair left
    Pair *left = pair_create(stream);
    testrun(left);
    left->remote.socket = (ov_socket_data){.host = "127.0.0.1", .port = 1};
    left->state = OV_ICE_PAIR_WAITING;

    stream->remote.gathered = true;
    testrun(stream_update_stun(stream));
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state_protocol.stun);

    left->state = OV_ICE_PAIR_FAILED;
    testrun(stream_update_stun(stream));
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state_protocol.stun);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state);

    // a completed stream is not touched
    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_COMPLETED;
    stream->state = OV_ICE_PROXY_GENERIC_RUNNING;
    testrun(stream_update_stun(stream));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.stun);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state);

    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_RUNNING;
    stream->remote.gathered = false;
    testrun(NULL == pair_free(left));

    /* Valid pairs of the controlled proxy: nothing is nominated, whatever
     * the count of the checks succeeded */

    session->controlling = false;
    pair->state = OV_ICE_PAIR_SUCCESS;
    pair->success_count = 5;
    pair->priority = 100;
    testrun(ov_list_push(stream->valid, pair));

    testrun(stream_update_stun(stream));
    testrun(!pair->nominated);
    testrun(OV_TIMER_INVALID == stream->timer.nominate);
    testrun(0 == ov_list_count(stream->trigger));

    /* The controlling proxy nominates the valid pair of the highest
     * priority with 3 checks succeeded at least */

    session->controlling = true;
    pair->success_count = 2;

    testrun(stream_update_stun(stream));
    testrun(!pair->nominated);
    testrun(OV_TIMER_INVALID == stream->timer.nominate);

    pair->success_count = 3;

    // of lower priority
    Pair *low = pair_create(stream);
    testrun(low);
    low->remote.socket = (ov_socket_data){.host = "127.0.0.1", .port = 2};
    low->state = OV_ICE_PAIR_SUCCESS;
    low->success_count = 10;
    low->priority = 10;
    testrun(ov_list_push(stream->valid, low));

    // of the highest priority with 3 checks succeeded
    Pair *high = pair_create(stream);
    testrun(high);
    high->remote.socket = t.remote;
    high->state = OV_ICE_PAIR_SUCCESS;
    high->success_count = 3;
    high->priority = 1000;
    testrun(ov_list_push(stream->valid, high));

    // of the highest priority, 2 checks succeeded
    Pair *best = pair_create(stream);
    testrun(best);
    best->remote.socket = (ov_socket_data){.host = "127.0.0.1", .port = 3};
    best->state = OV_ICE_PAIR_SUCCESS;
    best->success_count = 2;
    best->priority = 5000;
    testrun(ov_list_push(stream->valid, best));

    // a check without USE-CANDIDATE is under way: its answer selects nothing
    testrun(transaction_create(t.proxy, high));
    testrun(high == transaction_get(t.proxy, (uint8_t *)high->transaction_id));
    testrun(transaction_create(t.proxy, high));

    testrun(stream_update_stun(stream));
    testrun(NULL == high->transactions);
    testrun(high->nominated);
    testrun(!pair->nominated);
    testrun(!low->nominated);
    testrun(!best->nominated);

    // nominated with its next check: it is triggered, and the timer set
    testrun(1 == ov_list_count(stream->trigger));
    testrun(0 != ov_list_get_pos(stream->trigger, high));
    testrun(OV_TIMER_INVALID != stream->timer.nominate);

    // selected with the success of that check, not before
    testrun(NULL == stream->selected);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state_protocol.stun);

    /* A pair is nominated: no other one is, and each pair stays, as the one
     * nominated may never answer */

    Pair *waiting = pair_create(stream);
    Pair *frozen = pair_create(stream);
    Pair *progress = pair_create(stream);
    Pair *failed = pair_create(stream);
    Pair *selected = pair_create(stream);
    testrun(waiting && frozen && progress && failed && selected);

    waiting->state = OV_ICE_PAIR_WAITING;
    frozen->state = OV_ICE_PAIR_FROZEN;
    progress->state = OV_ICE_PAIR_PROGRESS;
    failed->state = OV_ICE_PAIR_FAILED;
    selected->state = OV_ICE_PAIR_WAITING;
    stream->selected = selected;

    best->success_count = 3;

    testrun(9 == ov_node_count(stream->pairs));
    testrun(stream_update_stun(stream));
    testrun(9 == ov_node_count(stream->pairs));

    testrun(has_pair(stream, waiting));
    testrun(has_pair(stream, frozen));
    testrun(has_pair(stream, progress));
    testrun(has_pair(stream, failed));
    testrun(has_pair(stream, selected));
    testrun(has_pair(stream, pair));
    testrun(has_pair(stream, low));
    testrun(has_pair(stream, high));
    testrun(has_pair(stream, best));

    testrun(high->nominated);
    testrun(!best->nominated);
    testrun(!pair->nominated);
    testrun(selected == stream->selected);
    testrun(4 == ov_list_count(stream->valid));

    stream->selected = NULL;

    /* The pair nominated does not answer any more: after some time another one
     * is nominated, the one nominated has to succeed as often as any again */

    uint64_t now = ov_time_get_current_time_usecs();
    high->progress.started =
        now - OV_ICE_PROXY_NOMINATION_TIMEOUT_USECS + 1000000;
    testrun(stream_update_stun(stream));
    testrun(high->nominated && !best->nominated);

    // not for us to withdraw if the peer nominates
    high->progress.started = now - OV_ICE_PROXY_NOMINATION_TIMEOUT_USECS;
    t.session->controlling = false;
    testrun(stream_update_stun(stream));
    testrun(high->nominated && !best->nominated);
    t.session->controlling = true;

    testrun(stream_update_stun(stream));
    testrun(!high->nominated);
    testrun(0 == high->success_count);
    if (!best->nominated) testrun(stream_update_stun(stream));
    testrun(best->nominated);
    testrun(OV_TIMER_INVALID != stream->timer.nominate);

    // as before, for the checks below
    best->nominated = false;
    best->success_count = 0;
    low->success_count = 0;
    high->nominated = true;
    high->success_count = 3;
    high->progress.started = 0;

    /* The timer of the nomination: the check of the pair nominated, with
     * USE-CANDIDATE, until STUN is completed */

    testrun(0 == receive(t.socket, 0).packets);
    testrun(fire_nominate(&t, stream));

    Received r = receive(t.socket, 1);
    testrun(1 == r.requests);
    testrun(1 == r.nominations);
    testrun(high == transaction_get(t.proxy, r.request + 8));
    testrun(integrity_ok(r.request, r.request_size, TEST_PASS));
    testrun(OV_ICE_PAIR_SUCCESS == high->state);
    testrun(OV_TIMER_INVALID != stream->timer.nominate);

    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_COMPLETED;
    testrun(fire_nominate(&t, stream));
    testrun(0 == receive(t.socket, 0).packets);
    testrun(OV_TIMER_INVALID == stream->timer.nominate);

    // without pair nominated
    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_RUNNING;
    high->nominated = false;
    testrun(!send_nominated_update(0, stream));
    testrun(0 == receive(t.socket, 0).packets);
    testrun(OV_TIMER_INVALID == stream->timer.nominate);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_unfreeze(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    Session *session = t.session;
    Stream *stream = t.stream;
    Pair *pair = t.pair;

    // another pair of the stream
    Pair *next = pair_create(stream);
    testrun(next);
    next->remote.socket = (ov_socket_data){.host = "127.0.0.1", .port = 1};

    // another stream, and one without pairs
    Stream *second = stream_create(session, 1);
    testrun(second);
    Pair *other = pair_create(second);
    testrun(other);
    other->remote.socket = (ov_socket_data){.host = "127.0.0.1", .port = 2};

    Stream *empty = stream_create(session, 2);
    testrun(empty);
    testrun(3 == ov_node_count(session->streams));

    testrun(!session_unfreeze(NULL));

    /* The first pair of each stream is waiting, all of them have the same
     * foundation: there is one local candidate */

    testrun(pair == stream->pairs);
    testrun(OV_ICE_PAIR_FROZEN == pair->state);
    testrun(OV_ICE_PAIR_FROZEN == next->state);
    testrun(OV_ICE_PAIR_FROZEN == other->state);

    testrun(session_unfreeze(session));
    testrun(OV_ICE_PAIR_WAITING == pair->state);
    testrun(OV_ICE_PAIR_FROZEN == next->state);
    testrun(OV_ICE_PAIR_WAITING == other->state);

    // pairs not frozen stay what they are
    ov_ice_pair_state states[] = {OV_ICE_PAIR_WAITING, OV_ICE_PAIR_PROGRESS,
                                  OV_ICE_PAIR_SUCCESS, OV_ICE_PAIR_FAILED};

    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i++) {

        pair->state = states[i];
        testrun(session_unfreeze(session));
        testrun(states[i] == pair->state);
        testrun(OV_ICE_PAIR_FROZEN == next->state);
    }

    // a session without streams
    Stream *streams = session->streams;
    session->streams = NULL;
    testrun(session_unfreeze(session));
    session->streams = streams;

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_checklists_run(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    Session *session = t.session;
    Pair *pair = t.pair;

    testrun(!session_checklists_run(NULL));

    // no checks of a session in error, or completed
    session->state = OV_ICE_PROXY_GENERIC_ERROR;
    testrun(!session_checklists_run(session));
    testrun(OV_ICE_PROXY_GENERIC_ERROR == session->state);

    session->state = OV_ICE_PROXY_GENERIC_COMPLETED;
    testrun(session_checklists_run(session));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == session->state);

    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(OV_ICE_PAIR_FROZEN == pair->state);
    testrun(0 == receive(t.socket, 0).packets);

    // nor of one without streams
    Stream *streams = session->streams;
    session->streams = NULL;
    session->state = OV_ICE_PROXY_GENERIC_INIT;
    testrun(session_checklists_run(session));
    testrun(OV_ICE_PROXY_GENERIC_INIT == session->state);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    session->streams = streams;

    /* The checks start: the first pair is checked, the next check is paced
     * by the timer */

    ov_ice_proxy_generic_state states[] = {OV_ICE_PROXY_GENERIC_INIT,
                                           OV_ICE_PROXY_GENERIC_RUNNING,
                                           OV_ICE_PROXY_GENERIC_FAILED};

    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i++) {

        stop_connectivity(&t);
        session->state = states[i];
        pair->state = OV_ICE_PAIR_FROZEN;

        testrun(session_checklists_run(session));
        testrun(OV_ICE_PROXY_GENERIC_RUNNING == session->state);
        testrun(OV_TIMER_INVALID != session->timer.connectivity);
        testrun(OV_ICE_PAIR_PROGRESS == pair->state);

        Received r = receive(t.socket, 1);
        testrun(1 == r.packets);
        testrun(1 == r.requests);
        testrun(pair == transaction_get(t.proxy, r.request + 8));

        // running already: nothing is sent besides the pace
        uint32_t timer = session->timer.connectivity;
        pair->state = OV_ICE_PAIR_WAITING;
        testrun(session_checklists_run(session));
        testrun(timer == session->timer.connectivity);
        testrun(OV_ICE_PAIR_WAITING == pair->state);
        testrun(0 == receive(t.socket, 0).packets);
    }

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The checks sent before are taken as sent right now: a check is due for its
 * retransmission if the test says so (progress.last 1), not because the process
 * was held up */
static void checks_hold(Stream *stream) {

    for (Stream *s = stream->session->streams; s; s = ov_node_next(s))
        for (Pair *p = s->pairs; p; p = ov_node_next(p))
            if (1 < p->progress.last)
                p->progress.last = ov_time_get_current_time_usecs();
}

/*----------------------------------------------------------------------------*/

static bool check_now(Stream *stream) {

    checks_hold(stream);
    return perform_connectivity_check(stream);
}

/*----------------------------------------------------------------------------*/

int test_perform_connectivity_check(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    Session *session = t.session;
    Stream *stream = t.stream;
    Pair *pair = t.pair;

    // another stream, its pair is of another socket of the peer
    ov_socket_data other = {0};
    int socket = udp_socket(&other);
    testrun(-1 != socket);

    Stream *second = stream_create(session, 1);
    testrun(second);
    snprintf(second->remote.user, sizeof(second->remote.user), "%s", "efgh");
    snprintf(second->remote.pass, sizeof(second->remote.pass), "%s", TEST_PASS);

    Pair *pair2 = pair_create(second);
    testrun(pair2);
    pair2->remote.socket = other;
    pair2->state = OV_ICE_PAIR_WAITING;

    // the second stream is done for now
    second->state_protocol.stun = OV_ICE_PROXY_GENERIC_COMPLETED;

    /* The pair waiting is checked, the next check is paced by the timer */

    pair->state = OV_ICE_PAIR_WAITING;
    testrun(check_now(stream));

    Received r = receive(t.socket, 1);
    testrun(1 == r.requests);
    testrun(pair == transaction_get(proxy, r.request + 8));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    /* A pair in progress is not checked again right away */

    stop_connectivity(&t);
    testrun(check_now(stream));
    testrun(0 == receive(t.socket, 0).packets);
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(1 == ov_dict_count(proxy->transactions));

    // nothing to check: the timer is set for the next round
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    /* ... but once its last check is older than the time of the
     * retransmission, the start of the progress is kept */

    stop_connectivity(&t);
    uint64_t started = pair->progress.started;
    pair->progress.last = 1;

    testrun(check_now(stream));
    r = receive(t.socket, 1);
    testrun(1 == r.requests);
    testrun(pair == transaction_get(proxy, r.request + 8));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(started == pair->progress.started);
    testrun(1 < pair->progress.last);
    testrun(2 == ov_dict_count(proxy->transactions));

    /* ... and it fails without answer since the timeout of a pair */

    stop_connectivity(&t);
    pair->progress.started = 1;
    pair->progress.last = 1;

    testrun(check_now(stream));
    testrun(OV_ICE_PAIR_FAILED == pair->state);
    testrun(0 == receive(t.socket, 0).packets);
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    /* A failed pair is checked again once triggered */

    stop_connectivity(&t);
    testrun(check_now(stream));
    testrun(OV_ICE_PAIR_FAILED == pair->state);
    testrun(0 == receive(t.socket, 0).packets);

    stop_connectivity(&t);
    testrun(ov_list_queue_push(stream->trigger, pair));
    testrun(check_now(stream));
    testrun(1 == receive(t.socket, 1).requests);
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(0 == ov_list_count(stream->trigger));
    testrun(0 != pair->progress.started);

    /* A pair which cannot be sent to does not fail at once, the next one is
     * checked meanwhile */

    Pair *broken = pair_create(stream);
    testrun(broken);
    broken->remote.socket =
        (ov_socket_data){.host = "not an address", .port = 1};
    broken->state = OV_ICE_PAIR_WAITING;
    pair->state = OV_ICE_PAIR_WAITING;

    stop_connectivity(&t);
    testrun(ov_list_queue_push(stream->trigger, broken));
    testrun(check_now(stream));
    testrun(OV_ICE_PAIR_PROGRESS == broken->state);
    testrun(OV_ICE_PAIR_WAITING == pair->state);

    stop_connectivity(&t);
    testrun(check_now(stream));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    broken->state = OV_ICE_PAIR_FAILED;
    testrun(1 == receive(t.socket, 1).requests);

    /* Nothing to check within the stream: the next stream running is
     * checked */

    stop_connectivity(&t);
    pair->state = OV_ICE_PAIR_SUCCESS;
    second->state_protocol.stun = OV_ICE_PROXY_GENERIC_RUNNING;

    testrun(check_now(stream));
    testrun(0 == receive(t.socket, 0).packets);

    r = receive(socket, 1);
    testrun(1 == r.requests);
    testrun(pair2 == transaction_get(proxy, r.request + 8));
    testrun(OV_ICE_PAIR_PROGRESS == pair2->state);
    testrun(OV_ICE_PAIR_SUCCESS == pair->state);

    // the request of a stream is signed with the credentials of that stream
    char expect[OV_ICE_UFRAG_MAX] = {0};
    snprintf(expect, sizeof(expect), "efgh:%s", second->uuid);

    uint8_t *attr = get_attr(r.request, r.request_size, STUN_USERNAME);
    uint8_t *name = NULL;
    size_t size = 0;
    testrun(attr);
    testrun(ov_stun_username_decode(
        attr, r.request_size - (attr - r.request), &name, &size));
    testrun(size == strlen(expect));
    testrun(0 == memcmp(expect, name, size));

    /* A stream which is not running is not checked */

    stop_connectivity(&t);
    pair->state = OV_ICE_PAIR_WAITING;
    pair2->state = OV_ICE_PAIR_WAITING;
    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_COMPLETED;
    second->state_protocol.stun = OV_ICE_PROXY_GENERIC_FAILED;

    testrun(check_now(stream));
    testrun(0 == receive(t.socket, 0).packets);
    testrun(0 == receive(socket, 0).packets);
    testrun(OV_ICE_PAIR_WAITING == pair->state);
    testrun(OV_ICE_PAIR_WAITING == pair2->state);
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    /* The timer of the pace: the check of the next pair, and the timer set
     * again */

    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_RUNNING;
    second->state_protocol.stun = OV_ICE_PROXY_GENERIC_RUNNING;

    checks_hold(stream);
    testrun(fire_connectivity(&t, stream));
    testrun(1 == receive(t.socket, 1).requests);
    testrun(0 == receive(socket, 0).packets);
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(OV_ICE_PAIR_WAITING == pair2->state);
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    checks_hold(stream);
    testrun(fire_connectivity(&t, stream));
    testrun(0 == receive(t.socket, 0).packets);
    testrun(1 == receive(socket, 1).requests);
    testrun(OV_ICE_PAIR_PROGRESS == pair2->state);
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    // pairs timed out are noticed by the timer: the stream fails
    stream->remote.gathered = true;
    broken->state = OV_ICE_PAIR_FAILED;
    pair->progress.started = 1;

    checks_hold(stream);
    testrun(fire_connectivity(&t, stream));
    testrun(OV_ICE_PAIR_FAILED == pair->state);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state_protocol.stun);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == second->state_protocol.stun);

    close(socket);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_update_stun(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    Session *session = t.session;
    Stream *stream = t.stream;
    Pair *pair = t.pair;

    Stream *second = stream_create(session, 1);
    testrun(second);

    testrun(!session_update_stun(NULL));

    /* A stream running: the checks of the session run */

    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(OV_TIMER_INVALID != session->timer.session_timeout);

    testrun(session_update_stun(session));
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == session->state);
    testrun(OV_TIMER_INVALID != session->timer.connectivity);
    testrun(OV_TIMER_INVALID != session->timer.session_timeout);
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(1 == receive(t.socket, 1).requests);

    // one stream completed, one running
    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_COMPLETED;
    testrun(session_update_stun(session));
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == session->state);
    testrun(OV_TIMER_INVALID != session->timer.connectivity);
    testrun(OV_TIMER_INVALID != session->timer.session_timeout);

    /* The running streams are updated: a stream with the end of the
     * candidates and without pair left fails */

    Pair *other = pair_create(second);
    testrun(other);
    other->state = OV_ICE_PAIR_FAILED;
    second->remote.gathered = true;

    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_RUNNING;
    testrun(session_update_stun(session));
    testrun(OV_ICE_PROXY_GENERIC_FAILED == second->state_protocol.stun);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == second->state);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state_protocol.stun);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == session->state);
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    /* No stream running: the checks are done, the timers unset. The session
     * fails with one of its streams. */

    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_COMPLETED;
    testrun(session_update_stun(session));
    testrun(OV_ICE_PROXY_GENERIC_FAILED == session->state);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(OV_TIMER_INVALID == session->timer.session_timeout);
    testrun(OV_TIMER_INVALID != session->timer.report);

    setup_clear(&t);

    /* All streams completed: STUN of the session is completed. It is not
     * reported, the streams are not done with DTLS */

    testrun(setup(&t, false));
    session = t.session;
    stream = t.stream;

    testrun(session_update_stun(session));
    testrun(OV_TIMER_INVALID != session->timer.connectivity);
    receive(t.socket, 1);

    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_COMPLETED;
    testrun(session_update_stun(session));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED != session->state);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(OV_TIMER_INVALID != session->timer.session_timeout);
    testrun(OV_TIMER_INVALID == session->timer.report);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state);

    // no checks any longer
    testrun(session_update_stun(session));
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(0 == receive(t.socket, 0).packets);

    t.loop->run(t.loop, 5000);
    testrun(0 == events.completed);
    testrun(0 == events.failed);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_external_stun_ignored(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    Pair *pair = t.pair;

    uint8_t buffer[1024] = {0};
    size_t n = build_request(buffer, sizeof(buffer), valid_request(&t));

    testrun(!io_external_stun(NULL, buffer, n, &t.remote));
    testrun(!io_external_stun(proxy, NULL, n, &t.remote));
    testrun(!io_external_stun(proxy, buffer, 0, &t.remote));
    testrun(!io_external_stun(proxy, buffer, n, NULL));

    /* Whatever is no valid binding request or response is ignored: neither
     * answered, nor an error */

    // no STUN frame
    uint8_t junk[40] = {0};
    testrun(io_external_stun(proxy, junk, sizeof(junk), &t.remote));
    memset(junk, 0xff, sizeof(junk));
    junk[0] = 0;
    testrun(io_external_stun(proxy, junk, sizeof(junk), &t.remote));

    // less than a header
    n = build_request(buffer, sizeof(buffer), valid_request(&t));
    testrun(io_external_stun(proxy, buffer, 19, &t.remote));

    // cut within the attributes
    n = build_request(buffer, sizeof(buffer), valid_request(&t));
    testrun(io_external_stun(proxy, buffer, n - 4, &t.remote));

    // the length of the header does not fit
    n = build_request(buffer, sizeof(buffer), valid_request(&t));
    ov_stun_frame_set_length(buffer, n, n);
    testrun(io_external_stun(proxy, buffer, n, &t.remote));

    // no magic cookie
    n = build_request(buffer, sizeof(buffer), valid_request(&t));
    buffer[4] ^= 0xff;
    testrun(io_external_stun(proxy, buffer, n, &t.remote));

    // a wrong FINGERPRINT
    n = build_request(buffer, sizeof(buffer), valid_request(&t));
    buffer[n - 1] ^= 0xff;
    testrun(io_external_stun(proxy, buffer, n, &t.remote));

    // changed after it was signed
    n = build_request(buffer, sizeof(buffer), valid_request(&t));
    buffer[30] ^= 0x01;
    testrun(io_external_stun(proxy, buffer, n, &t.remote));

    // another method
    Request request = valid_request(&t);
    request.fingerprint = false;
    request.pass = NULL;
    n = build_request(buffer, sizeof(buffer), request);
    ov_stun_frame_set_method(buffer, n, 0x003);
    testrun(io_external_stun(proxy, buffer, n, &t.remote));

    // an indication
    n = build_request(buffer, sizeof(buffer), request);
    ov_stun_frame_set_indication(buffer, n);
    testrun(io_external_stun(proxy, buffer, n, &t.remote));

    // responses without request of the proxy
    n = build_request(buffer, sizeof(buffer), valid_request(&t));
    testrun(response_in(&t, buffer, valid_response, &t.remote));
    testrun(response_in(
        &t, buffer,
        (Response){.pass = TEST_PASS, .fingerprint = true, .error = 400},
        &t.remote));

    testrun(0 == receive(t.socket, 0).packets);

    testrun(0 == ov_dict_count(proxy->remote));
    testrun(0 == ov_dict_count(proxy->transactions));
    testrun(1 == ov_node_count(t.stream->pairs));
    testrun(OV_ICE_PAIR_FROZEN == pair->state);
    testrun(0 == pair->success_count);
    testrun(0 == ov_list_count(t.stream->valid));
    testrun(0 == ov_list_count(t.stream->trigger));
    testrun(OV_TIMER_INVALID == t.session->timer.connectivity);
    testrun(0 == proxy->stun_unauth.tokens);

    // the proxy still answers
    testrun(request_in(&t, valid_request(&t), &t.remote));
    testrun(1 == receive(t.socket, 1).success);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_stun_of_the_socket(void) {

    /* The way of a datagram: socket, event loop, STUN, and back */

    Setup t = {0};
    testrun(setup(&t, false));

    struct sockaddr_in proxy = {.sin_family = AF_INET};
    proxy.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    proxy.sin_port = htons(t.proxy->local.port);

    uint8_t buffer[1024] = {0};
    size_t n = build_request(buffer, sizeof(buffer), valid_request(&t));

    testrun((ssize_t)n == sendto(t.socket, buffer, n, 0,
                                 (struct sockaddr *)&proxy, sizeof(proxy)));

    Received r = {0};
    int success = 0;
    int requests = 0;
    uint8_t request[1024] = {0};

    for (int i = 0; (i < 100) && ((0 == success) || (0 == requests)); i++) {

        t.loop->run(t.loop, 5000);
        r = receive(t.socket, 0);

        if (r.success) {
            testrun(same_transaction(buffer, r.response));
            testrun(mapped_is(r.response, r.response_size, &t.remote));
            testrun(integrity_ok(r.response, r.response_size,
                                 t.stream->local.pass));
        }

        if (r.requests)
            memcpy(request, r.request, sizeof(request));

        success += r.success;
        requests += r.requests;
    }

    testrun(1 == success);
    testrun(0 < requests);
    testrun(t.stream == get_stream_by_remote(t.proxy, &t.remote));

    // the response of the peer to the check of the proxy
    testrun(0 == t.pair->success_count);

    n = build_response(request, buffer, sizeof(buffer), valid_response,
                       &t.remote);
    testrun((ssize_t)n == sendto(t.socket, buffer, n, 0,
                                 (struct sockaddr *)&proxy, sizeof(proxy)));

    for (int i = 0; (i < 100) && (0 == t.pair->success_count); i++)
        t.loop->run(t.loop, 5000);

    testrun(0 < t.pair->success_count);
    testrun(0 != ov_list_get_pos(t.stream->valid, t.pair));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool dummy_timer_cb(uint32_t id, void *data) {
    UNUSED(id);
    UNUSED(data);
    return true;
}

/*----------------------------------------------------------------------------*/

int test_session_update_stun_failed_and_nomination_rearm(void) {

    Setup t = {0};
    testrun(setup(&t, true));

    Session *session = t.session;
    Stream *stream = t.stream;
    Pair *pair = t.pair;

    /* 1. stream_update_stun re-arms an already-running nominate timer */
    pair->state = OV_ICE_PAIR_SUCCESS;
    pair->success_count = 3;
    pair->nominated = false;
    testrun(ov_list_push(stream->valid, pair));

    stream->timer.nominate =
        ov_event_loop_timer_set(t.loop, 10000000, stream, dummy_timer_cb);
    uint32_t old_nom = stream->timer.nominate;
    testrun(OV_TIMER_INVALID != old_nom);

    testrun(stream_update_stun(stream));
    testrun(pair->nominated);
    testrun(OV_TIMER_INVALID != stream->timer.nominate);
    testrun(old_nom != stream->timer.nominate);
    ov_event_loop_timer_unset(t.loop, stream->timer.nominate, NULL);
    stream->timer.nominate = OV_TIMER_INVALID;

    /* 2. session_checklists_run skips an already-completed first stream and
     * runs the second running stream */
    Stream *second = stream_create(session, 1);
    testrun(second);
    snprintf(second->remote.user, sizeof(second->remote.user), "%s", "efgh");
    snprintf(second->remote.pass, sizeof(second->remote.pass), "%s", TEST_PASS);

    Pair *pair2 = pair_create(second);
    testrun(pair2);
    pair2->remote.socket = t.remote;
    pair2->state = OV_ICE_PAIR_WAITING;

    stop_connectivity(&t);
    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_COMPLETED;
    second->state_protocol.stun = OV_ICE_PROXY_GENERIC_RUNNING;

    testrun(session_checklists_run(session));
    testrun(OV_ICE_PAIR_PROGRESS == pair2->state);
    testrun(1 == receive(t.socket, 1).requests);

    /* 3. session_update_stun with all streams FAILED transitions session to
     * FAILED and unsets both session_timeout and connectivity timers */
    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_FAILED;
    second->state_protocol.stun = OV_ICE_PROXY_GENERIC_FAILED;

    if (OV_TIMER_INVALID == session->timer.session_timeout)
        session->timer.session_timeout =
            ov_event_loop_timer_set(t.loop, 10000000, session, dummy_timer_cb);
    if (OV_TIMER_INVALID == session->timer.connectivity)
        session->timer.connectivity =
            ov_event_loop_timer_set(t.loop, 10000000, session, dummy_timer_cb);

    testrun(OV_TIMER_INVALID != session->timer.session_timeout);
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    testrun(session_update_stun(session));
    testrun(OV_ICE_PROXY_GENERIC_FAILED == session->state);
    testrun(OV_TIMER_INVALID == session->timer.session_timeout);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      Addresses of other streams, DTLS of the pair selected, IPv6, timers
 *      which cannot be set
 *
 *      ------------------------------------------------------------------------
 */

/* Keys of a pair, as exported by a DTLS handshake of the passive side */
static void fake_keys(Pair *pair, uint8_t seed) {

    pair->srtp.profile = ov_data_pointer_free(pair->srtp.profile);
    pair->srtp.profile = strdup("SRTP_AES128_CM_SHA1_80");
    pair->srtp.ready = true;
    pair->srtp.key_len = 16;
    pair->srtp.salt_len = 14;
    pair->dtls.type = OV_ICE_PROXY_GENERIC_DTLS_PASSIVE;

    for (size_t i = 0; i < OV_ICE_PROXY_SRTP_KEY_MAX; i++) {
        pair->srtp.server.key[i] = (uint8_t)(seed + i);
        pair->srtp.client.key[i] = (uint8_t)(seed + 0x40 + i);
    }

    for (size_t i = 0; i < OV_ICE_PROXY_SRTP_SALT_MAX; i++) {
        pair->srtp.server.salt[i] = (uint8_t)(seed + 0x80 + i);
        pair->srtp.client.salt[i] = (uint8_t)(seed + 0xc0 + i);
    }
}

/*----------------------------------------------------------------------------*/

static bool remote_registered_for(Setup *t, const ov_socket_data *remote,
                                  void *stream) {

    char key[OV_HOST_NAME_MAX + 20] = {0};
    snprintf(key, sizeof(key), "%s:%i", remote->host, remote->port);

    return ov_dict_set(t->proxy->remote, ov_string_dup(key), stream, NULL);
}

/*----------------------------------------------------------------------------*/

static bool remote_unregistered(Setup *t, const ov_socket_data *remote) {

    char key[OV_HOST_NAME_MAX + 20] = {0};
    snprintf(key, sizeof(key), "%s:%i", remote->host, remote->port);

    return ov_dict_del(t->proxy->remote, key);
}

/*----------------------------------------------------------------------------*/

int test_remote_of_another_stream(void) {

    /* DTLS and SRTP of an address are of the stream the address is
     * registered for. A check of that address which is authenticated for
     * another stream is not answered, its pair neither nominated nor
     * selected: the media of the pair was the one of the other stream. */

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    Session *session = t.session;
    Stream *stream = t.stream;
    Pair *pair = t.pair;

    Stream foreign = {0};

    /* The request of the controlling peer with USE-CANDIDATE */

    session->controlling = false;
    testrun(remote_registered_for(&t, &t.remote, &foreign));

    Request request = valid_request(&t);
    request.role = 1;
    request.use_candidate = true;

    ov_ice_pair_state state = pair->state;

    testrun(request_in(&t, request, &t.remote));

    // not answered: its media were the ones of the other stream
    Received r = receive(t.socket, 0);
    testrun(0 == r.packets);

    testrun(!pair->nominated);
    testrun(state == pair->state);
    testrun(NULL == stream->selected);
    testrun(0 == ov_list_count(stream->trigger));
    testrun(0 == ov_dict_count(proxy->transactions));
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(&foreign == get_stream_by_remote(proxy, &t.remote));
    testrun(1 == ov_dict_count(proxy->remote));

    // the same of an address which is no candidate: a pair, nothing else
    ov_socket_data remote2 = {0};
    int socket2 = udp_socket(&remote2);
    testrun(-1 != socket2);
    testrun(remote_registered_for(&t, &remote2, &foreign));

    testrun(request_in(&t, request, &remote2));

    r = receive(socket2, 0);
    testrun(0 == r.packets);

    Pair *reflexive = get_pair_by_remote(stream, &remote2);
    testrun(reflexive);
    testrun(!reflexive->nominated);
    testrun(NULL == stream->selected);
    testrun(0 == ov_list_count(stream->trigger));
    testrun(&foreign == get_stream_by_remote(proxy, &remote2));
    testrun(0 == receive(t.socket, 0).packets);

    // once the address is free it is registered for the stream of the check
    testrun(remote_unregistered(&t, &t.remote));
    testrun(remote_unregistered(&t, &remote2));

    testrun(request_in(&t, request, &t.remote));

    r = receive(t.socket, 2);
    testrun(1 == r.success);
    testrun(1 <= r.requests);
    testrun(0 == r.nominations);
    testrun(pair->nominated);
    testrun(stream == get_stream_by_remote(proxy, &t.remote));
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    close(socket2);
    setup_clear(&t);

    /* The success of a check, the address registered for a stream answered
     * at it as well: the pair is not valid, and not selected */

    testrun(setup(&t, false));

    proxy = t.proxy;
    session = t.session;
    stream = t.stream;
    pair = t.pair;

    Stream *owner = stream_create(session, 1);
    testrun(owner);
    Pair *answered = pair_create(owner);
    testrun(answered);
    answered->remote.socket = t.remote;
    answered->success_count = 1;

    testrun(session->controlling);
    testrun(remote_registered_for(&t, &t.remote, owner));

    pair->nominated = true;
    testrun(send_stun_binding_request(proxy, pair));
    r = receive(t.socket, 1);
    testrun(1 == r.requests);
    testrun(1 == r.nominations);

    testrun(response_in(&t, r.request, valid_response, &t.remote));

    // the transaction is used up
    testrun(0 == ov_dict_count(proxy->transactions));

    /* The check did not succeed for this stream: the pair is neither
     * SUCCESS nor counted, it stays in progress and fails by its timeout.
     * A pair in SUCCESS is never checked again and never fails, so the
     * stream ran until the timeout of the session. */
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(0 == pair->success_count);
    testrun(0 != pair->progress.started);

    testrun(0 == ov_list_count(stream->valid));
    testrun(0 == ov_list_count(stream->trigger));
    testrun(NULL == stream->selected);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state_protocol.stun);
    testrun(owner == get_stream_by_remote(proxy, &t.remote));
    testrun(0 == receive(t.socket, 0).packets);

    /* Registered on requests only (their source may be spoofed): the
     * answer at the address takes it over */
    testrun(remote_unregistered(&t, &t.remote));
    testrun(remote_registered_for(&t, &t.remote, &foreign));

    testrun(send_stun_binding_request(proxy, pair));
    r = receive(t.socket, 1);
    testrun(1 == r.requests);
    testrun(response_in(&t, r.request, valid_response, &t.remote));

    testrun(1 == ov_list_count(stream->valid));
    testrun(OV_ICE_PAIR_SUCCESS == pair->state);
    testrun(1 == pair->success_count);
    testrun(0 == pair->progress.started);
    testrun(pair == stream->selected);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.stun);
    testrun(stream == get_stream_by_remote(proxy, &t.remote));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool is_zero(const uint8_t *buffer, size_t size) {

    for (size_t i = 0; i < size; i++)
        if (0 != buffer[i])
            return false;

    return true;
}

/*----------------------------------------------------------------------------*/

/* A check of the pair, answered by the peer at from */
static bool check_succeeds(Setup *t, Pair *pair, int socket,
                           const ov_socket_data *from) {

    // checks sent before are not answered
    receive(socket, 0);

    if (!send_stun_binding_request(t->proxy, pair))
        return false;

    Received r = receive(socket, 1);
    if (1 != r.requests)
        return false;

    return response_in(t, r.request, valid_response, from);
}

/*----------------------------------------------------------------------------*/

int test_selected_pair_adopts_dtls(void) {

    /* The DTLS handshake was done with one pair of the stream, STUN selects
     * another one: association and keys go with the pair selected, they are
     * the keys of the stream */

    for (int controlling = 0; controlling < 2; controlling++) {

        Setup t = {0};
        testrun(setup(&t, false));

        Session *session = t.session;
        Stream *stream = t.stream;
        Pair *pair = t.pair;

        session->controlling = (1 == controlling);

        // a pair without DTLS is not the one to adopt from
        Pair *plain = pair_create(stream);
        testrun(plain);
        plain->remote.socket =
            (ov_socket_data){.host = "127.0.0.1", .port = 2};
        plain->state = OV_ICE_PAIR_FAILED;

        Pair *holder = pair_create(stream);
        testrun(holder);
        holder->remote.socket =
            (ov_socket_data){.host = "127.0.0.1", .port = 1};
        holder->state = OV_ICE_PAIR_FAILED;
        fake_keys(holder, 5);

        Pair keys = *holder;

        pair->nominated = true;

        stream->timer.nominate =
            ov_event_loop_timer_set(t.loop, 10000000, stream, dummy_timer_cb);
        testrun(OV_TIMER_INVALID != stream->timer.nominate);

        /* DTLS of the stream is not done: the keys are adopted, they are
         * not used yet */

        testrun(check_succeeds(&t, pair, t.socket, &t.remote));

        testrun(pair == stream->selected);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.stun);
        testrun(OV_TIMER_INVALID == stream->timer.nominate);

        testrun(pair->srtp.ready);
        testrun(pair->srtp.profile);
        testrun(0 == strcmp("SRTP_AES128_CM_SHA1_80", pair->srtp.profile));
        testrun(16 == pair->srtp.key_len);
        testrun(14 == pair->srtp.salt_len);
        testrun(OV_ICE_PROXY_GENERIC_DTLS_PASSIVE == pair->dtls.type);
        testrun(0 == memcmp(&pair->srtp.server, &keys.srtp.server,
                            sizeof(keys.srtp.server)));
        testrun(0 == memcmp(&pair->srtp.client, &keys.srtp.client,
                            sizeof(keys.srtp.client)));

        testrun(!holder->srtp.ready);
        testrun(NULL == holder->srtp.profile);
        testrun(!plain->srtp.ready);
        testrun(NULL == plain->srtp.profile);
        testrun(is_zero(holder->srtp.server.key, OV_ICE_PROXY_SRTP_KEY_MAX));
        testrun(is_zero(holder->srtp.client.key, OV_ICE_PROXY_SRTP_KEY_MAX));

        testrun(OV_ICE_PROXY_GENERIC_INIT == stream->state_protocol.srtp);
        testrun(is_zero(stream->local.key, OV_ICE_PROXY_SRTP_KEY_MAX));
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED != stream->state);

        /* DTLS is done: the next success of the pair selected sets the
         * keys of the stream */

        stream->state_protocol.dtls = OV_ICE_PROXY_GENERIC_COMPLETED;
        testrun(check_succeeds(&t, pair, t.socket, &t.remote));

        testrun(pair == stream->selected);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == session->state);
        testrun(0 == memcmp(stream->local.key, keys.srtp.client.key, 16));
        testrun(0 ==
                memcmp(stream->local.key + 16, keys.srtp.client.salt, 14));
        testrun(0 == memcmp(stream->remote.key, keys.srtp.server.key, 16));
        testrun(0 ==
                memcmp(stream->remote.key + 16, keys.srtp.server.salt, 14));

        // ... and no success after that one
        memset(stream->local.key, 0x55, OV_ICE_PROXY_SRTP_KEY_MAX);
        testrun(check_succeeds(&t, pair, t.socket, &t.remote));
        testrun(pair == stream->selected);
        testrun(0x55 == stream->local.key[0]);
        testrun(0x55 == stream->local.key[15]);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);

        /* Another pair is selected, which has keys of its own: nothing is
         * adopted, its keys are the keys of the stream */

        ov_socket_data remote2 = {0};
        int socket2 = udp_socket(&remote2);
        testrun(-1 != socket2);

        Pair *third = pair_create(stream);
        testrun(third);
        third->remote.socket = remote2;
        third->state = OV_ICE_PAIR_WAITING;
        third->nominated = true;
        fake_keys(third, 9);

        Pair keys3 = *third;

        testrun(check_succeeds(&t, third, socket2, &remote2));

        testrun(third == stream->selected);
        testrun(third->srtp.ready);
        testrun(0 == memcmp(&third->srtp.client, &keys3.srtp.client,
                            sizeof(keys3.srtp.client)));

        // the pair selected before keeps what it has
        testrun(pair->srtp.ready);
        testrun(0 == memcmp(&pair->srtp.client, &keys.srtp.client,
                            sizeof(keys.srtp.client)));

        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);
        testrun(0 == memcmp(stream->local.key, keys3.srtp.client.key, 16));
        testrun(0 == memcmp(stream->remote.key, keys3.srtp.server.key, 16));

        close(socket2);
        setup_clear(&t);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_selected_pair_leaves_handshake(void) {

    /* A DTLS handshake in progress is not adopted by the pair STUN selects:
     * it may be the one of whoever got a pair registered, and the
     * ClientHello of the peer would be given to it. It stays with its
     * pair, with its deadline. (It was adopted before.) */

    for (int controlling = 0; controlling < 2; controlling++) {

        Setup t = {0};
        testrun(setup(&t, false));

        Session *session = t.session;
        Stream *stream = t.stream;
        Pair *pair = t.pair;

        session->controlling = (1 == controlling);

        Pair *holder = pair_create(stream);
        testrun(holder);
        holder->remote.socket =
            (ov_socket_data){.host = "127.0.0.1", .port = 1};
        holder->state = OV_ICE_PAIR_FAILED;

        SSL *ssl = SSL_new(t.proxy->dtls.ctx);
        testrun(ssl);

        uint64_t deadline = ov_time_get_current_time_usecs() + 10000000ULL;
        holder->dtls.ssl = ssl;
        holder->dtls.type = OV_ICE_PROXY_GENERIC_DTLS_PASSIVE;
        holder->dtls.handshake_deadline_usec = deadline;

        pair->nominated = true;
        testrun(check_succeeds(&t, pair, t.socket, &t.remote));

        testrun(pair == stream->selected);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.stun);

        testrun(NULL == pair->dtls.ssl);
        testrun(0 == pair->dtls.handshake_deadline_usec);
        testrun(OV_TIMER_INVALID == pair->dtls.timer);
        testrun(!pair->dtls.handshaked);
        testrun(!pair->srtp.ready);

        testrun(ssl == holder->dtls.ssl);
        testrun(deadline == holder->dtls.handshake_deadline_usec);

        // no keys yet
        testrun(OV_ICE_PROXY_GENERIC_INIT == stream->state_protocol.srtp);

        // ... and not with the next success of the pair selected
        testrun(check_succeeds(&t, pair, t.socket, &t.remote));
        testrun(NULL == pair->dtls.ssl);
        testrun(ssl == holder->dtls.ssl);

        /* Another pair with a handshake of its own is selected: both stay
         * where they are */

        ov_socket_data remote2 = {0};
        int socket2 = udp_socket(&remote2);
        testrun(-1 != socket2);

        Pair *third = pair_create(stream);
        testrun(third);
        third->remote.socket = remote2;
        third->state = OV_ICE_PAIR_WAITING;
        third->nominated = true;

        SSL *ssl3 = SSL_new(t.proxy->dtls.ctx);
        testrun(ssl3);
        third->dtls.ssl = ssl3;

        testrun(check_succeeds(&t, third, socket2, &remote2));

        testrun(third == stream->selected);
        testrun(ssl3 == third->dtls.ssl);
        testrun(ssl == holder->dtls.ssl);
        testrun(NULL == pair->dtls.ssl);
        testrun(deadline == holder->dtls.handshake_deadline_usec);

        /* A handshake done with the certificate of the SDP (keys ready)
         * is the association of the peer: it is adopted, and replaces a
         * handshake of the pair selected which is not done. The handshake
         * of the other pair is still left alone. */

        Pair *done = pair_create(stream);
        testrun(done);
        done->remote.socket = (ov_socket_data){.host = "127.0.0.1", .port = 3};
        done->state = OV_ICE_PAIR_FAILED;
        fake_keys(done, 7);

        Pair keys = *done;

        testrun(check_succeeds(&t, third, socket2, &remote2));

        testrun(third == stream->selected);
        testrun(NULL == third->dtls.ssl);
        testrun(third->srtp.ready);
        testrun(0 == memcmp(&third->srtp.client, &keys.srtp.client,
                            sizeof(keys.srtp.client)));
        testrun(0 == memcmp(&third->srtp.server, &keys.srtp.server,
                            sizeof(keys.srtp.server)));
        testrun(!done->srtp.ready);
        testrun(NULL == done->srtp.profile);
        testrun(ssl == holder->dtls.ssl);

        close(socket2);
        setup_clear(&t);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_checklist_details(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    Session *session = t.session;
    Stream *stream = t.stream;
    Pair *pair = t.pair;

    ov_socket_data other = {0};
    int socket = udp_socket(&other);
    testrun(-1 != socket);

    Pair *pair2 = pair_create(stream);
    testrun(pair2);
    pair2->remote.socket = other;

    /* Two pairs in progress are due for a retransmission: one check for
     * each run, of the first one */

    uint64_t now = ov_time_get_current_time_usecs();

    pair->state = OV_ICE_PAIR_PROGRESS;
    pair->progress.started = now;
    pair->progress.last = 1;
    pair2->state = OV_ICE_PAIR_PROGRESS;
    pair2->progress.started = now;
    pair2->progress.last = 1;

    testrun(check_now(stream));
    testrun(1 == receive(t.socket, 1).requests);
    testrun(0 == receive(socket, 0).packets);
    testrun(1 < pair->progress.last);
    testrun(1 == pair2->progress.last);

    /* The timer of the pace is running: it is kept as it is, with a check
     * sent, and with nothing to check */

    uint32_t timer = session->timer.connectivity;
    testrun(OV_TIMER_INVALID != timer);

    testrun(check_now(stream));
    testrun(1 == receive(socket, 1).requests);
    testrun(0 == receive(t.socket, 0).packets);
    testrun(1 < pair2->progress.last);
    testrun(timer == session->timer.connectivity);

    testrun(check_now(stream));
    testrun(0 == receive(socket, 0).packets);
    testrun(0 == receive(t.socket, 0).packets);
    testrun(timer == session->timer.connectivity);

    /* A stream without pairs is passed over: nothing is sent, the next
     * round is scheduled */

    Stream *second = stream_create(session, 1);
    testrun(second);
    testrun(NULL == second->pairs);

    stop_connectivity(&t);
    testrun(check_now(second));
    testrun(0 == receive(socket, 0).packets);
    testrun(0 == receive(t.socket, 0).packets);
    testrun(OV_TIMER_INVALID != session->timer.connectivity);

    /* The checklists run for a session which is not started yet, and for
     * one which failed: it is running again */

    ov_ice_proxy_generic_state states[] = {OV_ICE_PROXY_GENERIC_INIT,
                                           OV_ICE_PROXY_GENERIC_FAILED};

    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i++) {

        stop_connectivity(&t);
        session->state = states[i];
        pair->state = OV_ICE_PAIR_WAITING;

        testrun(session_checklists_run(session));
        testrun(OV_ICE_PROXY_GENERIC_RUNNING == session->state);
        testrun(OV_ICE_PAIR_PROGRESS == pair->state);
        testrun(1 == receive(t.socket, 1).requests);
        testrun(OV_TIMER_INVALID != session->timer.connectivity);
    }

    /* Streams whose checks did not start yet keep the session running */

    stop_connectivity(&t);
    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_INIT;
    second->state_protocol.stun = OV_ICE_PROXY_GENERIC_INIT;

    testrun(session_update_stun(session));
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == session->state);
    testrun(OV_ICE_PROXY_GENERIC_INIT == stream->state_protocol.stun);
    testrun(OV_TIMER_INVALID != session->timer.connectivity);
    testrun(OV_TIMER_INVALID != session->timer.session_timeout);
    testrun(0 == receive(t.socket, 0).packets);

    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_RUNNING;
    second->state_protocol.stun = OV_ICE_PROXY_GENERIC_COMPLETED;

    /* The pair to nominate is triggered already: it is not triggered twice */

    stop_connectivity(&t);
    testrun(session->controlling);

    pair->state = OV_ICE_PAIR_SUCCESS;
    pair->success_count = 3;
    pair->nominated = false;
    testrun(ov_list_push(stream->valid, pair));
    testrun(ov_list_queue_push(stream->trigger, pair));

    testrun(stream_update_stun(stream));
    testrun(pair->nominated);
    testrun(1 == ov_list_count(stream->trigger));
    testrun(OV_TIMER_INVALID != stream->timer.nominate);

    close(socket);
    setup_clear(&t);

    /* The success of a check of the controlled side selects nothing, as
     * long as the peer did not nominate the pair */

    testrun(setup(&t, false));

    session = t.session;
    stream = t.stream;
    pair = t.pair;

    session->controlling = false;
    testrun(!pair->nominated);

    testrun(check_succeeds(&t, pair, t.socket, &t.remote));

    testrun(OV_ICE_PAIR_SUCCESS == pair->state);
    testrun(1 == pair->success_count);
    testrun(1 == ov_list_count(stream->valid));
    testrun(NULL == stream->selected);
    testrun(!pair->nominated);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state_protocol.stun);

    // the controlled side does not nominate, whatever succeeded
    for (int i = 0; i < 4; i++)
        testrun(check_succeeds(&t, pair, t.socket, &t.remote));

    testrun(5 == pair->success_count);
    testrun(!pair->nominated);
    testrun(NULL == stream->selected);
    testrun(OV_TIMER_INVALID == stream->timer.nominate);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_response_handlers_invalid(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    Stream *stream = t.stream;
    Pair *pair = t.pair;

    testrun(send_stun_binding_request(proxy, pair));
    Received r = receive(t.socket, 1);
    testrun(1 == r.requests);

    uint8_t success[1024] = {0};
    uint8_t *attr[TEST_ATTR] = {0};
    size_t n = build_response(r.request, success, sizeof(success),
                              valid_response, &t.remote);
    testrun(ov_stun_frame_slice(success, n, attr, TEST_ATTR));

    // nothing to work with: ignored, not an error of the socket
    testrun(io_stun_success(NULL, success, n, &t.remote, TEST_ATTR, attr));
    testrun(io_stun_success(proxy, NULL, n, &t.remote, TEST_ATTR, attr));
    testrun(io_stun_success(proxy, success, 0, &t.remote, TEST_ATTR, attr));
    testrun(io_stun_success(proxy, success, n, NULL, TEST_ATTR, attr));
    testrun(io_stun_success(proxy, success, n, &t.remote, 0, attr));
    testrun(io_stun_success(proxy, success, n, &t.remote, TEST_ATTR, NULL));

    Response error_response = {
        .pass = TEST_PASS, .fingerprint = true, .error = 400};

    uint8_t error[1024] = {0};
    uint8_t *eattr[TEST_ATTR] = {0};
    size_t e = build_response(r.request, error, sizeof(error), error_response,
                              &t.remote);
    testrun(ov_stun_frame_slice(error, e, eattr, TEST_ATTR));

    testrun(io_stun_error(NULL, error, e, &t.remote, TEST_ATTR, eattr));
    testrun(io_stun_error(proxy, NULL, e, &t.remote, TEST_ATTR, eattr));
    testrun(io_stun_error(proxy, error, 0, &t.remote, TEST_ATTR, eattr));
    testrun(io_stun_error(proxy, error, e, NULL, TEST_ATTR, eattr));
    testrun(io_stun_error(proxy, error, e, &t.remote, 0, eattr));
    testrun(io_stun_error(proxy, error, e, &t.remote, TEST_ATTR, NULL));

    testrun(!io_external_stun(NULL, error, e, &t.remote));
    testrun(!io_external_stun(proxy, NULL, e, &t.remote));
    testrun(!io_external_stun(proxy, error, 0, &t.remote));
    testrun(!io_external_stun(proxy, error, e, NULL));

    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(0 == pair->success_count);
    testrun(1 == ov_dict_count(proxy->transactions));

    /* An error for a pair which lost its stream, or the session of its
     * stream: the transaction is kept, the pair does not fail */

    pair->stream = NULL;
    testrun(response_in(&t, r.request, error_response, &t.remote));
    pair->stream = stream;

    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(1 == ov_dict_count(proxy->transactions));

    Session *session = stream->session;
    stream->session = NULL;
    testrun(response_in(&t, r.request, error_response, &t.remote));
    stream->session = session;

    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(1 == ov_dict_count(proxy->transactions));

    // the error of the peer
    testrun(response_in(&t, r.request, error_response, &t.remote));
    testrun(OV_ICE_PAIR_FAILED == pair->state);
    testrun(0 == ov_dict_count(proxy->transactions));

    /* A request of another method than binding is not answered */

    uint8_t request[1024] = {0};
    size_t q = build_request(request, sizeof(request), (Request){0});
    testrun(20 == q);

    testrun(ov_stun_frame_set_method(request, q, 0x003));
    testrun(io_external_stun(proxy, request, q, &t.remote));
    testrun(0 == receive(t.socket, 0).packets);

    proxy->public.config.config.limits.allow_plain_stun = true;
    testrun(ov_stun_frame_set_method(request, q, STUN_BINDING));
    testrun(io_external_stun(proxy, request, q, &t.remote));
    r = receive(t.socket, 1);
    testrun(1 == r.success);
    testrun(mapped_is(r.response, r.response_size, &t.remote));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_transaction_iterators(void) {

    /* The callbacks which collect the transactions of a pair, and the ones
     * which are older than their lifetime */

    const char *key = "key";

    Pair *pair = calloc(1, sizeof(Pair));
    Pair *other = calloc(1, sizeof(Pair));
    testrun(pair && other);

    Transaction transaction = {.pair = other, .created = 1000};
    other->transactions = &transaction;
    transaction_unlink_pair(NULL);
    transaction_unlink_pair(&transaction);
    testrun(NULL == other->transactions);
    testrun(NULL == transaction.pair);

    ov_list *list = ov_list_create((ov_list_config){0});
    testrun(list);

    transaction.pair = pair;

    struct container_timer expired = {.now = 2000, .max = 500, .list = list};

    testrun(create_timeout_key_list(NULL, &transaction, &expired));
    testrun(!create_timeout_key_list(key, NULL, &expired));
    testrun(!create_timeout_key_list(key, &transaction, NULL));
    testrun(0 == ov_list_count(list));

    // created after now (the clock was set), and younger than the lifetime
    transaction.created = 2001;
    testrun(create_timeout_key_list(key, &transaction, &expired));
    transaction.created = 1501;
    testrun(create_timeout_key_list(key, &transaction, &expired));
    testrun(0 == ov_list_count(list));

    // as old as the lifetime
    transaction.created = 1500;
    testrun(create_timeout_key_list(key, &transaction, &expired));
    testrun(1 == ov_list_count(list));
    testrun(key == ov_list_get(list, 1));

    ov_dict *dict = ov_dict_create(ov_dict_string_key_config(10));
    testrun(dict);
    testrun(ov_dict_set(dict, ov_string_dup(key), (void *)key, NULL));

    testrun(!del_key_list(NULL, dict));
    testrun(!del_key_list((void *)key, NULL));
    testrun(1 == ov_dict_count(dict));
    testrun(del_key_list((void *)key, dict));
    testrun(0 == ov_dict_count(dict));

    dict = ov_dict_free(dict);
    list = ov_list_free(list);
    free(pair);
    free(other);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_stun_ipv6(void) {

    /* Responses to an IPv6 address: XOR-MAPPED-ADDRESS of the plain binding
     * response, and the error of a check which is not authenticated */

    memset(&events, 0, sizeof(events));

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_ice_proxy_generic_config c = {0};
    c.loop = loop;
    c.external =
        (ov_socket_configuration){.host = "::1", .type = UDP, .port = 0};
    strcpy(c.config.dtls.cert, OV_TEST_CERT);
    strcpy(c.config.dtls.key, OV_TEST_CERT_KEY);

    ov_ice_proxy_generic *generic = ov_ice_proxy_multiplexing_create(c);

    struct sockaddr_in6 a = {.sin6_family = AF_INET6};
    a.sin6_addr = in6addr_loopback;
    socklen_t l = sizeof(a);

    int s = socket(AF_INET6, SOCK_DGRAM, 0);

    if (!generic || (-1 == s) ||
        (0 != bind(s, (struct sockaddr *)&a, sizeof(a)))) {

        // no IPv6 loopback on this host
        if (-1 != s)
            close(s);
        generic = ov_ice_proxy_generic_free(generic);
        loop = ov_event_loop_free(loop);
        return testrun_log_success();
    }

    testrun(0 == getsockname(s, (struct sockaddr *)&a, &l));
    testrun(-1 != fcntl(s, F_SETFL, O_NONBLOCK));

    ov_socket_data remote = {0};
    strcpy(remote.host, "::1");
    remote.port = ntohs(a.sin6_port);
    memcpy(&remote.sa, &a, sizeof(a));

    ov_ice_proxy *proxy = as_ice_proxy(generic);
    testrun(proxy);
    proxy->public.config.config.limits.allow_plain_stun = true;

    /* The plain binding request */

    uint8_t request[1024] = {0};
    uint8_t buffer[1024] = {0};
    size_t n = build_request(request, sizeof(request),
                             (Request){.fingerprint = true});

    memcpy(buffer, request, n);
    testrun(io_external_stun(proxy, buffer, n, &remote));

    Received r = receive(s, 1);
    testrun(1 == r.packets);
    testrun(1 == r.success);
    testrun(same_transaction(request, r.response));

    uint8_t *xmap =
        get_attr(r.response, r.response_size, STUN_XOR_MAPPED_ADDRESS);
    testrun(xmap);

    struct sockaddr_storage sa = {0};
    struct sockaddr_storage *ptr = &sa;
    testrun(ov_stun_xor_mapped_address_decode(
        xmap, r.response_size - (xmap - r.response), r.response, &ptr));

    const struct sockaddr_in6 *mapped = (const struct sockaddr_in6 *)&sa;
    testrun(AF_INET6 == sa.ss_family);
    testrun(a.sin6_port == mapped->sin6_port);
    testrun(0 == memcmp(&a.sin6_addr, &mapped->sin6_addr,
                        sizeof(struct in6_addr)));

    /* A check of a user nobody knows */

    n = build_request(request, sizeof(request),
                      (Request){.user = "nobody:" TEST_UFRAG,
                                .pass = TEST_WRONG_PASS,
                                .priority = true,
                                .role = 2,
                                .tiebreaker = 1,
                                .fingerprint = true});

    memcpy(buffer, request, n);
    testrun(io_external_stun(proxy, buffer, n, &remote));

    r = receive(s, 1);
    testrun(1 == r.packets);
    testrun(1 == r.errors);
    testrun(401 == r.code);
    testrun(same_transaction(request, r.response));

    close(s);
    testrun(NULL == ov_ice_proxy_generic_free(generic));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int timer_failures = 0;

static uint32_t (*timer_set)(ov_event_loop *self, uint64_t relative_usec,
                             void *data,
                             bool (*callback)(uint32_t id, void *data)) = NULL;

/* The loop has no timer left, for the next calls */
static uint32_t failing_timer(ov_event_loop *self, uint64_t relative_usec,
                              void *data,
                              bool (*callback)(uint32_t id, void *data)) {

    if (timer_failures > 0) {
        timer_failures--;
        return OV_TIMER_INVALID;
    }

    return timer_set(self, relative_usec, data, callback);
}

/*----------------------------------------------------------------------------*/

/* An IPv6 candidate is the address its packets come from, however the peer
 * spells it: each response was ignored but with the spelling of inet_ntop */
int test_ipv6_candidate_spelled(void) {

    const char *spelled[] = {"::1", "0:0:0:0:0:0:0:1", "::0001",
                             "0000:0000:0000:0000:0000:0000:0000:0001"};

    ov_socket_data any = {0};
    int probe = udp6_socket(&any);
    if (-1 == probe) {
        testrun_log("no IPv6 loopback: not tested");
        return testrun_log_success();
    }
    close(probe);

    for (size_t i = 0; i < sizeof(spelled) / sizeof(spelled[0]); i++) {

        g_ipv6 = spelled[i];

        Setup t = {0};
        testrun(setup(&t, false));
        testrun(0 == strcmp("::1", t.pair->remote.socket.host));

        // another spelling is no other pair
        for (size_t k = 0; k < sizeof(spelled) / sizeof(spelled[0]); k++) {

            ov_ice_candidate c = {.type = OV_ICE_HOST,
                                  .transport = UDP,
                                  .component_id = 1,
                                  .port = t.remote.port};
            strcpy(c.addr, spelled[k]);
            testrun(t.pair == get_pair_by_candidate(t.stream, &c));
        }

        testrun(send_stun_binding_request(t.proxy, t.pair));
        Received r = receive(t.socket, 1);
        testrun(1 == r.requests);
        testrun(response_in(&t, r.request, valid_response, &t.remote));
        testrun(1 == t.pair->success_count);

        // a check of the peer is one of this pair
        testrun(request_in(&t, valid_request(&t), &t.remote));
        testrun(NULL == ov_node_next(t.stream->pairs));

        setup_clear(&t);
    }

    g_ipv6 = NULL;
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_checks_without_timer(void) {

    Setup t = {0};
    testrun(setup(&t, false));

    Session *session = t.session;
    Stream *stream = t.stream;
    Pair *pair = t.pair;

    stop_connectivity(&t);

    timer_set = t.loop->timer.set;
    t.loop->timer.set = failing_timer;

    /* The check of a pair is sent, the next one cannot be scheduled */

    pair->state = OV_ICE_PAIR_WAITING;

    timer_failures = 1;
    testrun(!perform_connectivity_check(stream));
    testrun(0 == timer_failures);
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(1 == receive(t.socket, 1).requests);

    /* Nothing to check, and the next run of the checklists cannot be
     * scheduled */

    timer_failures = 1;
    testrun(!perform_connectivity_check(stream));
    testrun(0 == timer_failures);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(0 == receive(t.socket, 0).packets);

    timer_failures = 1;
    testrun(!session_checklists_run(session));
    testrun(0 == timer_failures);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);

    // the checklists of a session in error do not run, a timer is not asked for
    session->state = OV_ICE_PROXY_GENERIC_ERROR;
    timer_failures = 1;
    testrun(!session_checklists_run(session));
    testrun(1 == timer_failures);

    // the ones of a session completed are done
    session->state = OV_ICE_PROXY_GENERIC_COMPLETED;
    testrun(session_checklists_run(session));
    testrun(1 == timer_failures);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);

    session->state = OV_ICE_PROXY_GENERIC_RUNNING;

    /* The timer of the checks: the session fails, which is reported once */

    testrun(OV_TIMER_INVALID == session->timer.report);
    testrun(0 == events.failed);

    timer_failures = 1;
    testrun(!connectivity_check_send_next(OV_TIMER_INVALID, stream));
    testrun(0 == timer_failures);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == session->state);
    testrun(OV_TIMER_INVALID != session->timer.report);

    // the report is on its way
    uint32_t report = session->timer.report;
    timer_failures = 1;
    testrun(!connectivity_check_send_next(OV_TIMER_INVALID, stream));
    testrun(report == session->timer.report);

    for (int i = 0; (i < 100) && (0 == events.failed); i++)
        t.loop->run(t.loop, 2000);

    testrun(1 == events.failed);
    testrun(OV_TIMER_INVALID == session->timer.report);

    // reported
    timer_failures = 1;
    testrun(!connectivity_check_send_next(OV_TIMER_INVALID, stream));
    testrun(OV_TIMER_INVALID == session->timer.report);

    t.loop->run(t.loop, 2000);
    testrun(1 == events.failed);

    timer_failures = 0;
    t.loop->timer.set = timer_set;

    setup_clear(&t);
    return testrun_log_success();
}

int test_check_without_memory(void) {

    /* No memory for the transaction of a check: the check is lost, as one
     * which was not sent. The pair failed at once, and with it the session. */

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    Pair *pair = t.session->streams->pairs;

    ov_dict *transactions = proxy->transactions;
    proxy->transactions = NULL;
    const bool sent = send_stun_binding_request(proxy, pair);
    proxy->transactions = transactions;

    testrun(sent);
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(0 != pair->progress.started);
    testrun(0 != pair->progress.last);
    testrun(0 == ov_dict_count(proxy->transactions));

    // the next one is sent, and answered
    testrun(send_stun_binding_request(proxy, pair));
    testrun(1 == ov_dict_count(proxy->transactions));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_timers_of_sessions_lost(void) {

    /* The timer of the consent checks, or of the report of the state, could
     * not be set: the session failed, or was never reported (and kept). */

    Setup t = {0};
    testrun(setup(&t, false));

    ov_ice_proxy *proxy = t.proxy;
    Session *session = t.session;
    Stream *stream = session->streams;
    Pair *pair = stream->pairs;

    stream->selected = pair;
    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_COMPLETED;
    pair->state = OV_ICE_PAIR_SUCCESS;

    const uint64_t now = ov_time_get_current_time_usecs();
    pair->consent_last = now;

    timer_set = t.loop->timer.set;
    t.loop->timer.set = failing_timer;

    // (1) the timer of the consent checks: the session goes on

    testrun(0 == proxy->timer.sessions_lost_usec);

    timer_failures = 1000;
    testrun(consent_check(0, stream));
    testrun(OV_TIMER_INVALID == stream->consent.timer);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.stun);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == session->state);
    testrun(0 != proxy->timer.sessions_lost_usec);

    // not again and again, but after a while
    timer_failures = 0;
    sessions_timers_retry(proxy);
    testrun(OV_TIMER_INVALID == stream->consent.timer);

    // still none
    timer_failures = 1000;
    proxy->timer.sessions_lost_usec = 1;
    sessions_timers_retry(proxy);
    testrun(OV_TIMER_INVALID == stream->consent.timer);
    testrun(1 < proxy->timer.sessions_lost_usec);

    /* Set, with some time for the peer to answer: it was not asked in the
     * meantime */
    timer_failures = 0;
    proxy->timer.sessions_lost_usec = 1;
    pair->consent_last = 1;
    sessions_timers_retry(proxy);
    testrun(OV_TIMER_INVALID != stream->consent.timer);
    testrun(0 == proxy->timer.sessions_lost_usec);
    testrun(pair->consent_last + proxy->consent.timeout_usecs > now);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == session->state);

    // (2) the report of a session which failed

    timer_failures = 1000;
    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_FAILED;
    stream_state_change(stream);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == session->state);
    testrun(OV_TIMER_INVALID == session->timer.report);
    testrun(0 != proxy->timer.sessions_lost_usec);

    timer_failures = 0;
    proxy->timer.sessions_lost_usec = 1;
    sessions_timers_retry(proxy);
    testrun(OV_TIMER_INVALID != session->timer.report);
    testrun(0 == proxy->timer.sessions_lost_usec);

    t.loop->timer.set = timer_set;
    sessions_timers_retry(NULL);
    session_timer_lost(NULL);

    setup_clear(&t);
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

/* A check of the peer overtakes its answer (UDP, and websocket with a server in
 * between): there are no credentials to check the pair with yet */
static bool check_too_early(Setup *t) {

    t->session = ov_dict_get(t->proxy->sessions, t->id);
    t->stream = t->session->streams;
    snprintf(t->user, sizeof(t->user), "%s:%s", t->stream->uuid, TEST_UFRAG);

    if (!request_in(t, valid_request(t), &t->remote) || !t->stream->pairs ||
        (OV_ICE_PAIR_WAITING != t->stream->pairs->state))
        return false;

    for (size_t i = 0; i < 5; i++)
        ov_event_loop_run(t->loop, 10000);

    return OV_ICE_PAIR_WAITING == t->stream->pairs->state;
}

static int test_check_before_answer(void) {

    for (int end = 0; end < 2; end++) {

        Setup t = {0};
        before_answer = check_too_early;
        testrun(setup(&t, 0 != end));
        before_answer = NULL;

        testrun(t.stream->pairs);
        testrun(OV_ICE_PAIR_FAILED != t.stream->pairs->state);

        // checked now, and the peer answers
        for (size_t i = 0; (i < 200) &&
                           (OV_ICE_PROXY_GENERIC_COMPLETED !=
                            t.stream->state_protocol.stun);
             i++) {

            ov_event_loop_run(t.loop, 10000);

            uint8_t in[2048] = {0};
            ssize_t bytes = 0;

            while (0 < (bytes = recv(t.socket, in, sizeof(in), 0))) {

                if (ov_stun_frame_is_valid(in, (size_t)bytes) &&
                    ov_stun_frame_class_is_request(in, (size_t)bytes))
                    testrun(response_in(&t, in, valid_response, &t.remote));
            }

            testrun(0 == events.failed);
            testrun(0 == events.drops);
        }

        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == t.stream->state_protocol.stun);
        testrun(OV_ICE_PAIR_SUCCESS == t.stream->pairs->state);
        setup_clear(&t);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool keep_checks(Setup *t) {

    UNUSED(t);
    return true;
}

/*----------------------------------------------------------------------------*/

int test_checks_start_with_answer(void) {

    /* The answer has the credentials and a candidate of the peer: the proxy
     * checks at once (RFC 8445 6.1.4). It waited for a check of the peer,
     * and a peer which waited for ours never got any. */

    Setup t = {0};
    before_answer = keep_checks;
    testrun(setup(&t, false));
    before_answer = NULL;

    testrun(OV_TIMER_INVALID != t.session->timer.connectivity);
    testrun(OV_ICE_PAIR_PROGRESS == t.pair->state);
    testrun(1 == receive(t.socket, 1).requests);

    /* ... and with a candidate trickled once the checks were stopped */

    checks_undo(t.proxy, t.session, t.socket);
    testrun(OV_TIMER_INVALID == t.session->timer.connectivity);

    ov_socket_data other = {0};
    int s2 = udp_socket(&other);
    testrun(-1 != s2);

    ov_ice_candidate c = {.type = OV_ICE_HOST,
                          .transport = UDP,
                          .component_id = 1,
                          .port = other.port,
                          .priority = 100};
    strcpy(c.addr, "127.0.0.1");

    testrun(ov_ice_proxy_generic_stream_candidate_in(t.generic, t.id, 0, &c));
    testrun(OV_TIMER_INVALID != t.session->timer.connectivity);
    testrun(1 == receive(t.socket, 1).requests);

    close(s2);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_consent(void) {

    /* The pair selected is used as long as the peer answers our checks
     * (RFC 7675). Nothing was sent once STUN was done: a peer which was
     * gone kept the session completed forever. */

    Setup t = {0};
    testrun(setup(&t, false));

    Session *session = t.session;
    Stream *stream = t.stream;
    Pair *pair = t.pair;

    t.proxy->consent.interval_min_usecs = 10 * 1000;
    t.proxy->consent.interval_max_usecs = 20 * 1000;
    t.proxy->consent.timeout_usecs = 200 * 1000;

    testrun(OV_TIMER_INVALID == stream->consent.timer);

    // checks until the proxy selected the pair
    testrun(session_checklists_run(session));

    for (int i = 0; (i < 10) && !stream->selected; i++) {

        Received r = receive(t.socket, 1);
        testrun(1 == r.requests);
        testrun(response_in(&t, r.request, valid_response, &t.remote));

        if (!stream->selected)
            testrun(fire_connectivity(&t, stream));
    }

    testrun(pair == stream->selected);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.stun);
    testrun(OV_TIMER_INVALID != stream->consent.timer);

    /* A check of the consent, which the peer answers */

    uint32_t id = stream->consent.timer;
    ov_event_loop_timer_unset(t.loop, id, NULL);
    pair->consent_last = ov_time_get_current_time_usecs();
    testrun(consent_check(id, stream));
    testrun(OV_TIMER_INVALID != stream->consent.timer);

    Received r = receive(t.socket, 1);
    testrun(1 == r.requests);

    uint64_t before = ov_time_get_current_time_usecs();
    testrun(response_in(&t, r.request, valid_response, &t.remote));
    testrun(pair->consent_last >= before);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.stun);

    /* No answer for the time of the consent: the stream failed, and the
     * session with it, which is told */

    id = stream->consent.timer;
    ov_event_loop_timer_unset(t.loop, id, NULL);
    pair->consent_last = ov_time_get_current_time_usecs() - 300 * 1000;

    testrun(consent_check(id, stream));
    testrun(OV_TIMER_INVALID == stream->consent.timer);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state_protocol.stun);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == session->state);

    for (int i = 0; (i < 10) && (0 == events.failed); i++)
        ov_event_loop_run(t.loop, 10 * 1000);

    testrun(1 == events.failed);

    /* With the loop: no answer at all, the timeout fails it */

    setup_clear(&t);
    testrun(setup(&t, false));

    t.proxy->consent.interval_min_usecs = 10 * 1000;
    t.proxy->consent.interval_max_usecs = 20 * 1000;
    t.proxy->consent.timeout_usecs = 200 * 1000;

    testrun(session_checklists_run(t.session));

    for (int i = 0; (i < 10) && !t.stream->selected; i++) {

        Received rx = receive(t.socket, 1);
        testrun(1 == rx.requests);
        testrun(response_in(&t, rx.request, valid_response, &t.remote));

        if (!t.stream->selected)
            testrun(fire_connectivity(&t, t.stream));
    }

    testrun(t.stream->selected);

    const uint64_t start = ov_time_get_current_time_usecs();
    const uint64_t last = t.stream->selected->consent_last;

    // (nothing but a defect reaches the deadline)
    while ((0 == events.failed) &&
           (ov_time_get_current_time_usecs() - start < 60 * 1000 * 1000))
        ov_event_loop_run(t.loop, 10 * 1000);

    testrun(1 == events.failed);
    testrun(ov_time_get_current_time_usecs() - last >= 200 * 1000);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == t.stream->state_protocol.stun);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_checks_start_with_answer);
    testrun_test(test_consent);

    testrun_test(test_transactions);
    testrun_test(test_transactions_drop_pair);
    testrun_test(test_invalidate_transactions);
    testrun_test(test_invalidate_transactions_timer_fails);
    testrun_test(test_send_stun_binding_request);
    testrun_test(test_proxy_auth_lookup);
    testrun_test(test_binding_request_valid);
    testrun_test(test_binding_request_unauthorized);
    testrun_test(test_binding_request_without_priority);
    testrun_test(test_binding_request_peer_reflexive);
    testrun_test(test_binding_request_private_source_denied);
    testrun_test(test_binding_request_role_conflict_source_checked);
    testrun_test(test_binding_request_unanswered_pairs_expire);
    testrun_test(test_binding_request_replayed_from_fresh_addresses);
    testrun_test(test_binding_request_spoofer_exhausts_window);
    testrun_test(test_unanswered_pair_with_handshake_stays);
    testrun_test(test_binding_request_use_candidate);
    testrun_test(test_binding_request_role_conflict);
    testrun_test(test_success_response);
    testrun_test(test_success_response_nomination);
    testrun_test(test_error_response);
    testrun_test(test_unauthenticated_rate_limit);
    testrun_test(test_unauthenticated_rate_limit_per_source);
    testrun_test(test_stream_update_stun);
    testrun_test(test_session_unfreeze);
    testrun_test(test_session_checklists_run);
    testrun_test(test_perform_connectivity_check);
    testrun_test(test_session_update_stun);
    testrun_test(test_io_external_stun_ignored);
    testrun_test(test_stun_of_the_socket);
    testrun_test(test_session_update_stun_failed_and_nomination_rearm);
    testrun_test(test_remote_of_another_stream);
    testrun_test(test_selected_pair_adopts_dtls);
    testrun_test(test_selected_pair_leaves_handshake);
    testrun_test(test_checklist_details);
    testrun_test(test_response_handlers_invalid);
    testrun_test(test_transaction_iterators);
    testrun_test(test_stun_ipv6);
    testrun_test(test_ipv6_candidate_spelled);
    testrun_test(test_checks_without_timer);
    testrun_test(test_check_before_answer);
    testrun_test(test_check_without_memory);
    testrun_test(test_timers_of_sessions_lost);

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
