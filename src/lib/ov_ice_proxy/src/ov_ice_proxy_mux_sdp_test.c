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
        @file           ov_ice_proxy_mux_sdp_test.c
        @author         Markus

        @date           2026-12-10

        Tests of the SDP part of the multiplexing ICE proxy: the offer of a
        session, the answer of the peer, and trickled candidates.

        ------------------------------------------------------------------------
*/
#include "ov_ice_proxy_mux_sdp.c"
#include <fcntl.h>
#include <ov_test/testrun.h>
#include <poll.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HARNESS
 *
 *      ------------------------------------------------------------------------
 */

#define HEAD "v=0\r\no=- 0 0 IN IP4 0.0.0.0\r\ns=-\r\nt=0 0\r\n"
#define MEDIA "m=audio 0 UDP/TLS/RTP/SAVPF 100\r\n"
#define TEST_SDP HEAD MEDIA "a=rtpmap:100 opus/48000/2\r\n"

#define TEST_UFRAG "abcd"
#define TEST_PASS "0123456789012345678901"
#define TEST_FINGERPRINT                                                       \
    "sha-256 00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:"                 \
    "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF"

/* The parts of an answer */

#define A_HEAD "v=0\r\no=- 1 1 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n"
#define A_MEDIA "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\nc=IN IP4 127.0.0.1\r\n"
#define TRICKLE "a=ice-options:trickle\r\n"
#define UFRAG "a=ice-ufrag:" TEST_UFRAG "\r\n"
#define PASS "a=ice-pwd:" TEST_PASS "\r\n"
#define CREDENTIALS UFRAG PASS
#define SETUP "a=setup:active\r\n"
#define FINGERPRINT "a=fingerprint:" TEST_FINGERPRINT "\r\n"
#define SSRC "a=ssrc:12345 cname:x\r\n"
#define CANDIDATE                                                              \
    "a=candidate:1 1 UDP 2130706431 127.0.0.1 40000 typ host\r\n"

#define A_ATTRIBUTES CREDENTIALS SETUP FINGERPRINT SSRC

typedef struct {

    ov_event_loop *loop;
    ov_ice_proxy_generic *generic;
    ov_ice_proxy *proxy;
    ov_sdp_session *offer;

    // a copy, the id of the proxy goes with the session
    ov_id id;

    Session *session;
    Stream *stream;

} Setup;

/*----------------------------------------------------------------------------*/

static bool setup_proxy(Setup *t) {

    memset(t, 0, sizeof(Setup));

    t->loop = ov_event_loop_default(ov_event_loop_config_default());
    if (!t->loop)
        return false;

    ov_ice_proxy_generic_config c = {0};
    c.loop = t->loop;
    c.external =
        (ov_socket_configuration){.host = "127.0.0.1", .type = UDP, .port = 0};
    strcpy(c.config.dtls.cert, OV_TEST_CERT);
    strcpy(c.config.dtls.key, OV_TEST_CERT_KEY);

    t->generic = ov_ice_proxy_multiplexing_create(c);
    t->proxy = as_ice_proxy(t->generic);
    return NULL != t->proxy;
}

/*----------------------------------------------------------------------------*/

static bool setup_offer(Setup *t, const char *offer) {

    if (!setup_proxy(t))
        return false;

    t->offer = ov_sdp_parse(offer, strlen(offer));
    if (!t->offer)
        return false;

    const char *id = ov_ice_proxy_create_session(t->generic, t->offer);
    if (!id)
        return false;

    ov_id_set(t->id, id);

    t->session = ov_dict_get(t->proxy->sessions, t->id);
    if (!t->session || !t->session->streams)
        return false;

    t->stream = t->session->streams;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool setup(Setup *t) { return setup_offer(t, TEST_SDP); }

/*----------------------------------------------------------------------------*/

static void setup_clear(Setup *t) {

    t->generic = ov_ice_proxy_generic_free(t->generic);
    t->offer = ov_sdp_session_free(t->offer);
    if (t->loop)
        t->loop = ov_event_loop_free(t->loop);

    memset(t, 0, sizeof(Setup));
}

/*----------------------------------------------------------------------------*/

/* Updates the session with an answer: 1 if accepted, 0 if refused, -1 if
 * the answer is no SDP at all */
static int update(Setup *t, const char *sdp) {

    ov_sdp_session *answer = ov_sdp_parse(sdp, strlen(sdp));
    if (!answer)
        return -1;

    bool result = ov_ice_proxy_session_update(t->generic, t->id, answer);
    answer = ov_sdp_session_free(answer);
    return result ? 1 : 0;
}

/*----------------------------------------------------------------------------*/

/* Nothing of an answer was used for the stream */
static bool untouched(const Stream *stream) {

    return (0 == stream->remote.user[0]) && (0 == stream->remote.pass[0]) &&
           (0 == stream->remote.fingerprint[0]) &&
           (0 == stream->remote.ssrc) && !stream->remote.ssrc_known &&
           !stream->remote.gathered &&
           (NULL == stream->pairs);
}

/*----------------------------------------------------------------------------*/

/* The answer is SDP, refused, and nothing of it is used */
static bool refused(Setup *t, const char *sdp) {

    return (0 == update(t, sdp)) && untouched(t->stream);
}

/*----------------------------------------------------------------------------*/

/* Forget the answer, for the next one */
static void reset(Setup *t) {

    Stream *stream = t->stream;

    while (stream->pairs)
        pair_free(stream->pairs);

    memset(&stream->remote.user, 0, sizeof(stream->remote.user));
    memset(&stream->remote.pass, 0, sizeof(stream->remote.pass));
    memset(&stream->remote.fingerprint, 0, sizeof(stream->remote.fingerprint));
    stream->remote.ssrc = 0;
    stream->remote.ssrc_known = false;
    stream->remote.gathered = false;
}

/*----------------------------------------------------------------------------*/

/* The answer is accepted, with the credentials of the tests */
static bool accepted(Setup *t, const char *sdp) {

    reset(t);

    return (1 == update(t, sdp)) &&
           (0 == strcmp(TEST_UFRAG, t->stream->remote.user)) &&
           (0 == strcmp(TEST_PASS, t->stream->remote.pass)) &&
           (0 == strcmp(TEST_FINGERPRINT, t->stream->remote.fingerprint)) &&
           (12345 == t->stream->remote.ssrc) && t->stream->remote.ssrc_known;
}

/*----------------------------------------------------------------------------*/

static Pair *pair_of(Stream *stream, const char *host, uint16_t port) {

    for (Pair *pair = stream->pairs; pair; pair = ov_node_next(pair))
        if ((port == pair->remote.socket.port) &&
            (0 == strcmp(host, pair->remote.socket.host)))
            return pair;

    return NULL;
}

/*----------------------------------------------------------------------------*/

static size_t pairs(const Stream *stream) {

    return ov_node_count(stream->pairs);
}

/*----------------------------------------------------------------------------*/

static size_t count_key(const ov_sdp_list *list, const char *key) {

    size_t count = 0;

    for (const ov_sdp_list *a = list; a; a = ov_node_next((void *)a))
        if (a->key && (0 == strcmp(a->key, key)))
            count++;

    return count;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_ice_proxy_create_session(void) {

    Setup t = {0};
    testrun(setup_proxy(&t));

    ov_ice_proxy *proxy = t.proxy;

    ov_sdp_session *sdp = ov_sdp_parse(TEST_SDP, strlen(TEST_SDP));
    testrun(sdp);

    ov_ice_proxy_generic other = {.magic_bytes =
                                      OV_ICE_PROXY_GENERIC_MAGIC_BYTES,
                                  .type = 0x4242};

    testrun(NULL == ov_ice_proxy_create_session(NULL, sdp));
    testrun(NULL == ov_ice_proxy_create_session(&other, sdp));
    testrun(NULL == ov_ice_proxy_create_session(t.generic, NULL));
    testrun(0 == ov_dict_count(proxy->sessions));
    testrun(0 == ov_dict_count(proxy->streams));
    testrun(NULL == sdp->attributes);

    const char *id = ov_ice_proxy_create_session(t.generic, sdp);
    testrun(id);
    testrun(36 == strlen(id));

    /* The session, with a stream for the media description */

    testrun(1 == ov_dict_count(proxy->sessions));
    testrun(1 == ov_dict_count(proxy->streams));

    Session *session = ov_dict_get(proxy->sessions, id);
    testrun(session);
    testrun(0 == strcmp(id, session->uuid));
    testrun(1 == ov_node_count(session->streams));

    Stream *stream = session->streams;
    testrun(session == stream->session);
    testrun(100 == stream->format);
    testrun(0 != stream->local.ssrc);
    testrun(stream == ov_dict_get(proxy->streams, stream->uuid));
    testrun(untouched(stream));

    /* The offer: the name of the session is its id */

    testrun(0 == strcmp(id, sdp->name));
    testrun(0 == strcmp("-", sdp->origin.name));
    testrun(0 == strcmp("IN", sdp->origin.connection.nettype));
    testrun(0 == strcmp("IP4", sdp->origin.connection.addrtype));
    testrun(0 == strcmp("0.0.0.0", sdp->origin.connection.address));

    // trickle, once, for the session
    testrun(1 == count_key(sdp->attributes, "ice-options"));
    testrun(0 == strcmp("trickle",
                        ov_sdp_attribute_get(sdp->attributes, "ice-options")));

    /* The attributes of the media */

    ov_sdp_description *desc = sdp->description;
    const ov_sdp_list *attr = desc->attributes;

    // the attribute of the offer is kept
    testrun(0 ==
            strcmp("100 opus/48000/2", ov_sdp_attribute_get(attr, "rtpmap")));

    // ICE credentials (RFC 8445 5.3: ufrag of 4 or more, pwd of 22 or more)
    const char *ufrag = ov_sdp_attribute_get(attr, "ice-ufrag");
    const char *pwd = ov_sdp_attribute_get(attr, "ice-pwd");
    testrun(ufrag);
    testrun(pwd);
    testrun(0 == strcmp(stream->uuid, ufrag));
    testrun(0 == strcmp(stream->local.pass, pwd));
    testrun(4 <= strlen(ufrag));
    testrun(256 >= strlen(ufrag));
    testrun(22 <= strlen(pwd));
    testrun(256 >= strlen(pwd));
    testrun(1 == count_key(attr, "ice-ufrag"));
    testrun(1 == count_key(attr, "ice-pwd"));

    // DTLS: the proxy waits for the handshake of the peer
    testrun(1 == count_key(attr, "setup"));
    testrun(0 == strcmp("passive", ov_sdp_attribute_get(attr, "setup")));
    testrun(1 == count_key(attr, "fingerprint"));
    testrun(0 == strcmp(proxy->dtls.fingerprint,
                        ov_sdp_attribute_get(attr, "fingerprint")));
    testrun(0 == strncmp("sha-256 ", proxy->dtls.fingerprint, 8));

    testrun(ov_sdp_attribute_is_set(attr, "rtcp-mux"));

    // the address of the proxy
    testrun(desc->connection);
    testrun(0 == strcmp("IN", desc->connection->nettype));
    testrun(0 == strcmp("IP4", desc->connection->addrtype));
    testrun(0 == strcmp("127.0.0.1", desc->connection->address));
    testrun(0 != proxy->local.port);
    testrun(proxy->local.port == desc->media.port);

    // the SSRC of the stream
    char ssrc[100] = {0};
    snprintf(ssrc, sizeof(ssrc), "%" PRIu32 " cname:%s", stream->local.ssrc,
             stream->uuid);
    testrun(1 == count_key(attr, "ssrc"));
    testrun(0 == strcmp(ssrc, ov_sdp_attribute_get(attr, "ssrc")));

    // the candidate of the proxy, and no other one to come
    testrun(1 == count_key(attr, "candidate"));
    const char *candidate = ov_sdp_attribute_get(attr, "candidate");
    testrun(0 == strcmp(proxy->candidate.string, candidate));

    ov_ice_candidate *c =
        ov_ice_candidate_from_string(candidate, strlen(candidate));
    testrun(c);
    testrun(0 == strcmp("127.0.0.1", c->addr));
    testrun(proxy->local.port == c->port);
    testrun(1 == c->component_id);
    testrun(UDP == c->transport);
    c = ov_ice_candidate_free(c);

    testrun(ov_sdp_attribute_is_set(attr, "end-of-candidates"));
    testrun(!ov_sdp_attribute_is_set(attr, "end_of_candidates"));

    /* The offer is SDP, once written and read again */

    char *string = ov_sdp_stringify(sdp, false);
    testrun(string);
    testrun(NULL != strstr(string, "a=ice-options:trickle\r\n"));
    testrun(NULL != strstr(string, "a=setup:passive\r\n"));
    testrun(NULL != strstr(string, "a=end-of-candidates\r\n"));
    testrun(NULL != strstr(string, ufrag));

    ov_sdp_session *again = ov_sdp_parse(string, strlen(string));
    testrun(again);
    testrun(0 == strcmp(pwd, ov_sdp_attribute_get(
                                 again->description->attributes, "ice-pwd")));
    again = ov_sdp_session_free(again);
    string = ov_data_pointer_free(string);

    /* Another session: with credentials of its own */

    ov_sdp_session *sdp2 = ov_sdp_parse(TEST_SDP, strlen(TEST_SDP));
    testrun(sdp2);

    const char *id2 = ov_ice_proxy_create_session(t.generic, sdp2);
    testrun(id2);
    testrun(0 != strcmp(id, id2));
    testrun(2 == ov_dict_count(proxy->sessions));
    testrun(2 == ov_dict_count(proxy->streams));

    const ov_sdp_list *attr2 = sdp2->description->attributes;
    testrun(0 != strcmp(ufrag, ov_sdp_attribute_get(attr2, "ice-ufrag")));
    testrun(0 != strcmp(pwd, ov_sdp_attribute_get(attr2, "ice-pwd")));

    // the SDP is independent of the session
    testrun(ov_ice_proxy_session_drop(t.generic, id2));
    testrun(1 == ov_dict_count(proxy->sessions));
    testrun(1 == ov_dict_count(proxy->streams));
    testrun(36 == strlen(sdp2->name));
    testrun(36 == strlen(ov_sdp_attribute_get(attr2, "ice-ufrag")));
    testrun(22 <= strlen(ov_sdp_attribute_get(attr2, "ice-pwd")));

    sdp2 = ov_sdp_session_free(sdp2);
    sdp = ov_sdp_session_free(sdp);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_create_session_streams(void) {

    /* A stream for each media description, each with attributes of its
     * own */

    Setup t = {0};
    testrun(setup_offer(&t, HEAD "m=audio 0 UDP/TLS/RTP/SAVPF 100\r\n"
                                 "m=audio 0 UDP/TLS/RTP/SAVPF 101\r\n"
                                 "c=IN IP4 10.0.0.1\r\n"
                                 "m=audio 0 UDP/TLS/RTP/SAVPF 0\r\n"));

    testrun(1 == ov_dict_count(t.proxy->sessions));
    testrun(3 == ov_dict_count(t.proxy->streams));
    testrun(3 == ov_node_count(t.session->streams));
    testrun(3 == ov_node_count(t.offer->description));

    uint16_t formats[] = {100, 101, 0};
    const char *ufrags[3] = {0};
    uint32_t ssrcs[3] = {0};

    Stream *stream = t.session->streams;
    ov_sdp_description *desc = t.offer->description;

    for (size_t i = 0; i < 3; i++) {

        testrun(stream);
        testrun(desc);
        testrun((int)i == stream->index);
        testrun(formats[i] == stream->format);

        const ov_sdp_list *attr = desc->attributes;
        ufrags[i] = ov_sdp_attribute_get(attr, "ice-ufrag");
        ssrcs[i] = stream->local.ssrc;

        testrun(0 == strcmp(stream->uuid, ufrags[i]));
        testrun(0 == strcmp(stream->local.pass,
                            ov_sdp_attribute_get(attr, "ice-pwd")));
        testrun(1 == count_key(attr, "setup"));
        testrun(1 == count_key(attr, "fingerprint"));
        testrun(1 == count_key(attr, "candidate"));
        testrun(1 == count_key(attr, "ssrc"));
        testrun(ov_sdp_attribute_is_set(attr, "end-of-candidates"));

        // all streams use the socket of the proxy
        testrun(0 == strcmp("127.0.0.1", desc->connection->address));
        testrun(t.proxy->local.port == desc->media.port);

        testrun(stream->local.ssrc ==
                ov_ice_proxy_generic_stream_get_ssrc(t.generic, t.id, i));

        stream = ov_node_next(stream);
        desc = ov_node_next(desc);
    }

    testrun(NULL == stream);
    testrun(0 != strcmp(ufrags[0], ufrags[1]));
    testrun(0 != strcmp(ufrags[0], ufrags[2]));
    testrun(0 != strcmp(ufrags[1], ufrags[2]));
    testrun(ssrcs[0] != ssrcs[1]);
    testrun(ssrcs[0] != ssrcs[2]);
    testrun(ssrcs[1] != ssrcs[2]);

    // trickle once, for the session
    testrun(1 == count_key(t.offer->attributes, "ice-options"));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_create_session_invalid(void) {

    Setup t = {0};
    testrun(setup_proxy(&t));

    /* A stream has one format, a payload type of RTP */

    const char *invalid[] = {
        HEAD "m=audio 0 UDP/TLS/RTP/SAVPF 100 101\r\n",
        HEAD "m=audio 0 UDP/TLS/RTP/SAVPF 128\r\n",
        HEAD "m=audio 0 UDP/TLS/RTP/SAVPF 70000\r\n",
        HEAD "m=audio 0 UDP/TLS/RTP/SAVPF abc\r\n",
        HEAD "m=audio 0 UDP/TLS/RTP/SAVPF 1x\r\n",
        HEAD "m=audio 0 UDP/TLS/RTP/SAVPF 100\r\n"
             "m=audio 0 UDP/TLS/RTP/SAVPF 100 101\r\n",
        HEAD "m=audio 0 UDP/TLS/RTP/SAVPF 100\r\n"
             "m=audio 0 UDP/TLS/RTP/SAVPF 100\r\n"
             "m=audio 0 UDP/TLS/RTP/SAVPF 300\r\n",
    };

    size_t tested = 0;

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        ov_sdp_session *sdp = ov_sdp_parse(invalid[i], strlen(invalid[i]));
        if (!sdp)
            continue;

        tested++;

        testrun(NULL == ov_ice_proxy_create_session(t.generic, sdp));

        // nothing of the session is left
        testrun(0 == ov_dict_count(t.proxy->sessions));
        testrun(0 == ov_dict_count(t.proxy->streams));

        // the SDP is to be used, and freed, without the session
        char *string = ov_sdp_stringify(sdp, false);
        testrun(string);
        string = ov_data_pointer_free(string);

        sdp = ov_sdp_session_free(sdp);
    }

    testrun(3 <= tested);

    // the proxy still creates sessions
    ov_sdp_session *sdp = ov_sdp_parse(TEST_SDP, strlen(TEST_SDP));
    testrun(sdp);
    testrun(NULL != ov_ice_proxy_create_session(t.generic, sdp));
    testrun(1 == ov_dict_count(t.proxy->sessions));
    testrun(1 == ov_dict_count(t.proxy->streams));
    sdp = ov_sdp_session_free(sdp);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_create_session_not_persisted(void) {

    /* The SDP cannot be persisted (here: of a version which is not
     * written): the session fails. The result of ov_sdp_session_persist was
     * ignored: the session was returned, and its SDP referred to memory of
     * the stack. Nothing of the session is left, in the proxy nor in the
     * SDP. */

    Setup t = {0};
    testrun(setup_proxy(&t));

    ov_sdp_session *sdp = ov_sdp_parse(TEST_SDP, strlen(TEST_SDP));
    testrun(sdp);
    sdp->version = 1;

    testrun(NULL == ov_ice_proxy_create_session(t.generic, sdp));
    testrun(0 == ov_dict_count(t.proxy->sessions));
    testrun(0 == ov_dict_count(t.proxy->streams));

    testrun(0 == strcmp("-", sdp->name));

    for (ov_sdp_description *d = sdp->description; d; d = ov_node_next(d)) {
        testrun(NULL == ov_sdp_attribute_get(d->attributes, OV_ICE_STRING_USER));
        testrun(NULL == ov_sdp_attribute_get(d->attributes, OV_ICE_STRING_PASS));
        testrun(NULL == ov_sdp_attribute_get(d->attributes, OV_KEY_SSRC));
    }

    sdp = ov_sdp_session_free(sdp);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_session_drop(void) {

    Setup t = {0};
    testrun(setup(&t));

    ov_ice_proxy_generic other = {.magic_bytes =
                                      OV_ICE_PROXY_GENERIC_MAGIC_BYTES,
                                  .type = 0x4242};

    testrun(1 == update(&t, A_HEAD TRICKLE A_MEDIA A_ATTRIBUTES CANDIDATE));
    testrun(1 == pairs(t.stream));

    testrun(!ov_ice_proxy_session_drop(NULL, t.id));
    testrun(!ov_ice_proxy_session_drop(&other, t.id));
    testrun(!ov_ice_proxy_session_drop(t.generic, NULL));
    testrun(!ov_ice_proxy_session_drop(t.generic, "unknown"));
    testrun(!ov_ice_proxy_session_drop(t.generic, ""));
    testrun(1 == ov_dict_count(t.proxy->sessions));
    testrun(1 == ov_dict_count(t.proxy->streams));

    testrun(ov_ice_proxy_session_drop(t.generic, t.id));
    testrun(0 == ov_dict_count(t.proxy->sessions));
    testrun(0 == ov_dict_count(t.proxy->streams));
    testrun(0 == ov_dict_count(t.proxy->remote));
    testrun(0 == ov_dict_count(t.proxy->transactions));

    // once
    testrun(!ov_ice_proxy_session_drop(t.generic, t.id));

    /* Nothing of the session is to be used */

    ov_sdp_session *answer = ov_sdp_parse(
        A_HEAD TRICKLE A_MEDIA A_ATTRIBUTES,
        strlen(A_HEAD TRICKLE A_MEDIA A_ATTRIBUTES));
    testrun(answer);
    testrun(!ov_ice_proxy_session_update(t.generic, t.id, answer));
    answer = ov_sdp_session_free(answer);

    ov_ice_candidate candidate = {.port = 40000, .priority = 1};
    strcpy(candidate.addr, "127.0.0.1");
    testrun(!ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, &candidate));
    testrun(!ov_ice_proxy_stream_end_of_candidates_in(t.generic, t.id, 0));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_session_update(void) {

    Setup t = {0};
    testrun(setup(&t));

    Stream *stream = t.stream;

    const char *text = A_HEAD TRICKLE A_MEDIA A_ATTRIBUTES CANDIDATE;

    ov_sdp_session *answer = ov_sdp_parse(text, strlen(text));
    testrun(answer);

    ov_ice_proxy_generic other = {.magic_bytes =
                                      OV_ICE_PROXY_GENERIC_MAGIC_BYTES,
                                  .type = 0x4242};

    testrun(!ov_ice_proxy_session_update(NULL, t.id, answer));
    testrun(!ov_ice_proxy_session_update(&other, t.id, answer));
    testrun(!ov_ice_proxy_session_update(t.generic, NULL, answer));
    testrun(!ov_ice_proxy_session_update(t.generic, "", answer));
    testrun(!ov_ice_proxy_session_update(t.generic, "unknown", answer));
    testrun(!ov_ice_proxy_session_update(t.generic, t.id, NULL));
    testrun(untouched(stream));

    // the ufrag of the stream is no id of a session
    testrun(!ov_ice_proxy_session_update(t.generic, stream->uuid, answer));
    testrun(untouched(stream));

    /* A valid answer: what the peer is checked with is stored */

    size_t attributes = ov_node_count(answer->description->attributes);
    ov_sdp_list *first = answer->description->attributes;

    testrun(ov_ice_proxy_session_update(t.generic, t.id, answer));

    testrun(0 == strcmp(TEST_UFRAG, stream->remote.user));
    testrun(0 == strcmp(TEST_PASS, stream->remote.pass));
    testrun(0 == strcmp(TEST_FINGERPRINT, stream->remote.fingerprint));
    testrun(12345 == stream->remote.ssrc);
    testrun(!stream->remote.gathered);

    // a pair for the candidate
    testrun(1 == pairs(stream));
    Pair *pair = pair_of(stream, "127.0.0.1", 40000);
    testrun(pair);
    testrun(stream == pair->stream);
    testrun(2130706431 == pair->remote.priority);
    testrun(0 != pair->priority);
    testrun(!pair->nominated);
    testrun(NULL == stream->selected);
    testrun(NULL == pair->dtls.ssl);

    /* The answer does not make the address a known one: that is done by
     * an authenticated check (see register_pair) */

    testrun(0 == ov_dict_count(t.proxy->remote));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED != stream->state);
    testrun(OV_ICE_PROXY_GENERIC_FAILED != stream->state);

    // the SDP of the caller is as it was
    testrun(first == answer->description->attributes);
    testrun(attributes == ov_node_count(answer->description->attributes));
    testrun(1 == count_key(answer->description->attributes, "candidate"));
    testrun(0 == strcmp(TEST_UFRAG,
                        ov_sdp_attribute_get(answer->description->attributes,
                                             "ice-ufrag")));

    /* Again: nothing is added twice */

    testrun(ov_ice_proxy_session_update(t.generic, t.id, answer));
    testrun(1 == pairs(stream));
    testrun(pair == pair_of(stream, "127.0.0.1", 40000));
    answer = ov_sdp_session_free(answer);

    /* An answer with other values (e.g. an ICE restart of the peer) */

    testrun(1 ==
            update(&t, A_HEAD TRICKLE A_MEDIA
                   "a=ice-ufrag:wxyz\r\n"
                   "a=ice-pwd:abcdefghijklmnopqrstuvwxyz\r\n" SETUP
                   "a=fingerprint:sha-256 AA:BB\r\n"
                   "a=ssrc:777 cname:y\r\n"
                   "a=candidate:2 1 UDP 100 127.0.0.1 40001 typ host\r\n"
                   "a=end-of-candidates\r\n"));

    testrun(0 == strcmp("wxyz", stream->remote.user));
    testrun(0 == strcmp("abcdefghijklmnopqrstuvwxyz", stream->remote.pass));
    testrun(0 == strcmp("sha-256 AA:BB", stream->remote.fingerprint));
    testrun(777 == stream->remote.ssrc);
    testrun(stream->remote.gathered);
    testrun(2 == pairs(stream));
    testrun(pair_of(stream, "127.0.0.1", 40000));
    testrun(pair_of(stream, "127.0.0.1", 40001));

    /* An answer refused changes nothing */

    testrun(0 == update(&t, A_HEAD TRICKLE A_MEDIA UFRAG SETUP FINGERPRINT SSRC
                               "a=candidate:3 1 UDP 100 127.0.0.1 40002 typ "
                               "host\r\n"));

    testrun(0 == strcmp("wxyz", stream->remote.user));
    testrun(0 == strcmp("abcdefghijklmnopqrstuvwxyz", stream->remote.pass));
    testrun(0 == strcmp("sha-256 AA:BB", stream->remote.fingerprint));
    testrun(777 == stream->remote.ssrc);
    testrun(2 == pairs(stream));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_update_media(void) {

    Setup t = {0};
    testrun(setup(&t));

    /* The media descriptions are the ones of the offer */

    testrun(refused(&t, A_HEAD TRICKLE A_MEDIA A_ATTRIBUTES A_MEDIA
                            A_ATTRIBUTES));

    ov_sdp_session *none = ov_sdp_parse(A_HEAD TRICKLE, strlen(A_HEAD TRICKLE));
    if (none) {
        testrun(!ov_ice_proxy_session_update(t.generic, t.id, none));
        testrun(untouched(t.stream));
        none = ov_sdp_session_free(none);
    }

    /* The protocol: SRTP, keyed by DTLS */

    const char *protocols[] = {"RTP/AVP",  "RTP/SAVP", "RTP/SAVPF",
                               "RTP/AVPF", "UDP/TLS/RTP/AVP",
                               "udp/tls/rtp/savpf", "UDP", "TCP/TLS/RTP/SAVPF",
                               "UDP/DTLS/SCTP"};

    for (size_t i = 0; i < sizeof(protocols) / sizeof(protocols[0]); i++) {

        char sdp[1000] = {0};
        snprintf(sdp, sizeof(sdp),
                 A_HEAD TRICKLE "m=audio 9 %s 100\r\nc=IN IP4 127.0.0.1\r\n"
                                A_ATTRIBUTES,
                 protocols[i]);

        int r = update(&t, sdp);
        if (0 < r)
            testrun_log_failure("protocol %s accepted", protocols[i]);

        testrun(0 >= r);
        testrun(untouched(t.stream));
    }

    testrun(accepted(&t, A_HEAD TRICKLE
                         "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n" A_ATTRIBUTES));
    testrun(accepted(&t, A_HEAD TRICKLE
                         "m=audio 9 UDP/TLS/RTP/SAVP 100\r\n" A_ATTRIBUTES));

    /* The direction: one of them */

    testrun(accepted(&t, A_HEAD TRICKLE A_MEDIA A_ATTRIBUTES "a=sendrecv\r\n"));
    testrun(accepted(&t, A_HEAD TRICKLE A_MEDIA A_ATTRIBUTES "a=sendonly\r\n"));
    testrun(accepted(&t, A_HEAD TRICKLE A_MEDIA "a=recvonly\r\n" A_ATTRIBUTES));
    reset(&t);

    testrun(refused(&t, A_HEAD TRICKLE A_MEDIA A_ATTRIBUTES
                            "a=sendrecv\r\na=sendonly\r\n"));
    testrun(refused(&t, A_HEAD TRICKLE A_MEDIA A_ATTRIBUTES
                            "a=sendrecv\r\na=recvonly\r\n"));
    testrun(refused(&t, A_HEAD TRICKLE A_MEDIA "a=recvonly\r\n" A_ATTRIBUTES
                            "a=sendonly\r\n"));
    testrun(refused(&t, A_HEAD TRICKLE A_MEDIA
                            "a=sendonly\r\na=recvonly\r\na=sendrecv\r\n"
                            A_ATTRIBUTES));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_update_setup(void) {

    /* The proxy is passive: the peer MUST start the DTLS handshake
     * (RFC 5763 5) */

    Setup t = {0};
    testrun(setup(&t));

#define WITH_SETUP(x)                                                          \
    A_HEAD TRICKLE A_MEDIA CREDENTIALS x FINGERPRINT SSRC

    testrun(accepted(&t, WITH_SETUP("a=setup:active\r\n")));
    reset(&t);

    testrun(refused(&t, WITH_SETUP("a=setup:passive\r\n")));
    testrun(refused(&t, WITH_SETUP("a=setup:actpass\r\n")));
    testrun(refused(&t, WITH_SETUP("a=setup:holdconn\r\n")));
    testrun(refused(&t, WITH_SETUP("a=setup:ACTIVE\r\n")));
    testrun(refused(&t, WITH_SETUP("a=setup:active2\r\n")));
    testrun(refused(&t, WITH_SETUP("a=setup:activ\r\n")));
    testrun(refused(&t, WITH_SETUP("a=setup:passive\r\na=setup:active\r\n")));

    // without: active (RFC 4145 4)
    testrun(accepted(&t, WITH_SETUP("")));
    reset(&t);

    // the one of the session, if the media has none
#define OF_SESSION(x, y)                                                       \
    A_HEAD TRICKLE x A_MEDIA CREDENTIALS y FINGERPRINT SSRC

    testrun(accepted(&t, OF_SESSION("a=setup:active\r\n", "")));
    reset(&t);
    testrun(refused(&t, OF_SESSION("a=setup:passive\r\n", "")));
    testrun(refused(
        &t, OF_SESSION("a=setup:active\r\n", "a=setup:passive\r\n")));
    testrun(accepted(
        &t, OF_SESSION("a=setup:actpass\r\n", "a=setup:active\r\n")));
    reset(&t);

#undef OF_SESSION

#undef WITH_SETUP

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_update_ice_options(void) {

    /* Candidates are trickled (RFC 8840): the peer has to support it, for
     * the session or for the media */

    Setup t = {0};
    testrun(setup(&t));

    testrun(accepted(&t, A_HEAD TRICKLE A_MEDIA A_ATTRIBUTES));
    testrun(accepted(&t, A_HEAD A_MEDIA A_ATTRIBUTES TRICKLE));
    testrun(accepted(&t, A_HEAD A_MEDIA TRICKLE A_ATTRIBUTES));
    testrun(accepted(&t, A_HEAD TRICKLE A_MEDIA TRICKLE A_ATTRIBUTES));
    reset(&t);

    // not at all
    testrun(refused(&t, A_HEAD A_MEDIA A_ATTRIBUTES));

    // other options
    testrun(refused(&t, A_HEAD "a=ice-options:ice2\r\n" A_MEDIA A_ATTRIBUTES));
    testrun(refused(&t, A_HEAD A_MEDIA A_ATTRIBUTES "a=ice-options:ice2\r\n"));
    testrun(refused(&t, A_HEAD "a=ice-options:TRICKLE\r\n" A_MEDIA
                            A_ATTRIBUTES));
    testrun(refused(&t, A_HEAD "a=ice-options:trickl\r\n" A_MEDIA
                            A_ATTRIBUTES));
    testrun(refused(&t, A_HEAD A_MEDIA A_ATTRIBUTES
                            "a=ice-options:trickled\r\n"));

    // together with others, or at the other place
    testrun(accepted(&t, A_HEAD A_MEDIA A_ATTRIBUTES
                             "a=ice-options:ice2 trickle\r\n"));
    testrun(accepted(&t, A_HEAD "a=ice-options:trickle renomination\r\n" A_MEDIA
                             A_ATTRIBUTES));
    testrun(accepted(&t, A_HEAD TRICKLE A_MEDIA A_ATTRIBUTES
                             "a=ice-options:ice2\r\n"));
    testrun(accepted(&t, A_HEAD "a=ice-options:ice2\r\n" A_MEDIA A_ATTRIBUTES
                             TRICKLE));
    reset(&t);

    // without value
    int r = update(&t, A_HEAD A_MEDIA A_ATTRIBUTES "a=ice-options\r\n");
    testrun(0 >= r);
    testrun(untouched(t.stream));

    r = update(&t, A_HEAD "a=ice-options\r\n" A_MEDIA A_ATTRIBUTES);
    testrun(0 >= r);
    testrun(untouched(t.stream));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_update_credentials(void) {

    Setup t = {0};
    testrun(setup(&t));

    Stream *stream = t.stream;

#define REST SETUP FINGERPRINT SSRC

    /* Of the media, or of the session (RFC 8839 5.4) */

    testrun(accepted(&t, A_HEAD TRICKLE A_MEDIA CREDENTIALS REST));
    testrun(accepted(&t, A_HEAD TRICKLE CREDENTIALS A_MEDIA REST));
    testrun(accepted(&t, A_HEAD TRICKLE A_MEDIA PASS REST UFRAG));

    // the ones of the media count
    testrun(accepted(&t, A_HEAD TRICKLE
                         "a=ice-ufrag:session\r\n"
                         "a=ice-pwd:sessionsessionsessionsession\r\n" A_MEDIA
                             CREDENTIALS REST));
    reset(&t);

    /* Missing */

    testrun(refused(&t, A_HEAD TRICKLE A_MEDIA REST));
    testrun(refused(&t, A_HEAD TRICKLE A_MEDIA UFRAG REST));
    testrun(refused(&t, A_HEAD TRICKLE A_MEDIA PASS REST));
    testrun(refused(&t, A_HEAD TRICKLE UFRAG A_MEDIA REST));
    testrun(refused(&t, A_HEAD TRICKLE PASS A_MEDIA REST));

    // user and password are of the same level
    testrun(refused(&t, A_HEAD TRICKLE PASS A_MEDIA UFRAG REST));
    testrun(refused(&t, A_HEAD TRICKLE UFRAG A_MEDIA PASS REST));
    testrun(refused(&t, A_HEAD TRICKLE CREDENTIALS A_MEDIA UFRAG REST));
    testrun(refused(&t, A_HEAD TRICKLE CREDENTIALS A_MEDIA PASS REST));

    /* The sizes (RFC 8839 5.4): a ufrag of 4 to 256, a password of 22 to
     * 256 characters. The longest ones stored are of 255. */

    struct {

        size_t user;
        size_t pass;
        bool ok;

    } sizes[] = {{4, 22, true},     {3, 22, false},   {1, 22, false},
                 {4, 21, false},    {4, 1, false},    {5, 23, true},
                 {255, 22, true},   {4, 255, true},   {255, 255, true},
                 {256, 22, false},  {4, 256, false},  {300, 22, false},
                 {4, 300, false},   {1000, 22, false}, {4, 1000, false}};

    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {

        char user[1100] = {0};
        char pass[1100] = {0};
        char sdp[4000] = {0};

        memset(user, 'u', sizes[i].user);
        memset(pass, 'p', sizes[i].pass);

        snprintf(sdp, sizeof(sdp),
                 A_HEAD TRICKLE A_MEDIA
                 "a=ice-ufrag:%s\r\na=ice-pwd:%s\r\n" REST,
                 user, pass);

        reset(&t);
        int r = update(&t, sdp);

        if ((0 < r) != sizes[i].ok)
            testrun_log_failure("ufrag of %zu, password of %zu", sizes[i].user,
                                sizes[i].pass);

        if (sizes[i].ok) {

            testrun(1 == r);
            testrun(0 == strcmp(user, stream->remote.user));
            testrun(0 == strcmp(pass, stream->remote.pass));

            // each in its own buffer
            testrun(sizes[i].user == strlen(stream->remote.user));
            testrun(sizes[i].pass == strlen(stream->remote.pass));
            testrun(0 ==
                    strcmp(TEST_FINGERPRINT, stream->remote.fingerprint));

        } else {

            testrun(0 >= r);
            testrun(untouched(stream));
        }
    }

    /* A second attribute of the media is not used */

    testrun(accepted(&t, A_HEAD TRICKLE A_MEDIA CREDENTIALS
                         "a=ice-ufrag:other\r\n"
                         "a=ice-pwd:otherotherotherotherother\r\n" REST));

#undef REST

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_update_fingerprint(void) {

    Setup t = {0};
    testrun(setup(&t));

    Stream *stream = t.stream;

#define BEFORE A_HEAD TRICKLE
#define REST CREDENTIALS SETUP SSRC

    /* Of the media, or of the session (RFC 8122 5) */

    testrun(accepted(&t, BEFORE A_MEDIA REST FINGERPRINT));
    testrun(accepted(&t, BEFORE FINGERPRINT A_MEDIA REST));

    // the one of the media counts
    testrun(accepted(&t, BEFORE "a=fingerprint:sha-256 FF:FF\r\n" A_MEDIA
                             FINGERPRINT REST));
    reset(&t);

    /* Without fingerprint the peer cannot be verified */

    testrun(refused(&t, BEFORE A_MEDIA REST));
    testrun(refused(&t, BEFORE A_MEDIA REST "a=fingerprint\r\n"));

    /* The fingerprint is stored as it is, to be compared with the
     * certificate of the handshake */

    const char *sha512 =
        "sha-512 "
        "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:"
        "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:"
        "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:"
        "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF";

    char sdp[4000] = {0};
    snprintf(sdp, sizeof(sdp), BEFORE A_MEDIA REST "a=fingerprint:%s\r\n",
             sha512);
    testrun(1 == update(&t, sdp));
    testrun(0 == strcmp(sha512, stream->remote.fingerprint));
    testrun(strlen(sha512) < OV_ICE_DTLS_FINGERPRINT_MAX);

    /* Longer than any fingerprint supported */

    char fingerprint[1000] = {0};

    size_t sizes[] = {OV_ICE_DTLS_FINGERPRINT_MAX - 1,
                      OV_ICE_DTLS_FINGERPRINT_MAX,
                      OV_ICE_DTLS_FINGERPRINT_MAX + 1, 900};

    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {

        memset(fingerprint, 0, sizeof(fingerprint));
        memset(fingerprint, 'A', sizes[i]);
        memcpy(fingerprint, "sha-256 ", 8);

        snprintf(sdp, sizeof(sdp), BEFORE A_MEDIA REST "a=fingerprint:%s\r\n",
                 fingerprint);

        reset(&t);
        int r = update(&t, sdp);

        if (0 == i) {

            testrun(1 == r);
            testrun(0 == strcmp(fingerprint, stream->remote.fingerprint));
            testrun(0 == strcmp(TEST_UFRAG, stream->remote.user));

        } else {

            testrun(0 >= r);
            testrun(untouched(stream));
        }
    }

    /* The hash of a fingerprint is not checked with the answer.
     *
     * A fingerprint of a weak hash (sha-1, md5), or of an unknown one, is
     * accepted here. It is refused with the DTLS handshake of the peer,
     * where the stream fails (see ov_ice_proxy_mux_dtls_test.c
     * test_fingerprint). No assertion on the answer for these: to refuse
     * them here would be the earlier, and clearer, failure. */

    reset(&t);
    testrun(1 == update(&t, BEFORE A_MEDIA REST
                            "a=fingerprint:sha-1 "
                            "00:11:22:33:44:55:66:77:88:99:"
                            "AA:BB:CC:DD:EE:FF:00:11:22:33\r\n"));
    testrun(0 == strncmp("sha-1 ", stream->remote.fingerprint, 6));

#undef BEFORE
#undef REST

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_update_ssrc(void) {

    Setup t = {0};
    testrun(setup(&t));

    Stream *stream = t.stream;

#define WITH_SSRC(x)                                                           \
    A_HEAD TRICKLE A_MEDIA CREDENTIALS SETUP FINGERPRINT x

    testrun(accepted(&t, WITH_SSRC("a=ssrc:12345 cname:x\r\n")));

    reset(&t);
    testrun(1 == update(&t, WITH_SSRC("a=ssrc:1 cname:x\r\n")));
    testrun(1 == stream->remote.ssrc);

    reset(&t);
    testrun(1 == update(&t, WITH_SSRC("a=ssrc:4294967295 cname:some name\r\n")));
    testrun(UINT32_MAX == stream->remote.ssrc);

    /* The cname of several attributes of a SSRC (RFC 5576) */

    reset(&t);
    testrun(1 == update(&t, WITH_SSRC("a=ssrc:777 msid:a b\r\n"
                                      "a=ssrc:777 cname:x\r\n"
                                      "a=ssrc:777 label:b\r\n")));
    testrun(777 == stream->remote.ssrc);

    reset(&t);
    testrun(1 == update(&t, WITH_SSRC("a=ssrc:778 cname:x\r\n"
                                      "a=ssrc:779 cname:y\r\n")));
    testrun(778 == stream->remote.ssrc);
    testrun(stream->remote.ssrc_known);

    /* 0 is an SSRC too */

    reset(&t);
    testrun(1 == update(&t, WITH_SSRC("a=ssrc:0 cname:x\r\n")));
    testrun(0 == stream->remote.ssrc);
    testrun(stream->remote.ssrc_known);

    /* Without SSRC, e.g. recvonly of a browser without microphone, the
     * SSRC is learned from the media */

    reset(&t);
    testrun(1 == update(&t, WITH_SSRC("")));
    testrun(!stream->remote.ssrc_known);
    testrun(0 == strcmp(TEST_UFRAG, stream->remote.user));

    reset(&t);
    testrun(1 == update(&t, WITH_SSRC("a=recvonly\r\n")));
    testrun(!stream->remote.ssrc_known);

    // of the media, not of the session
    reset(&t);
    testrun(1 == update(&t, A_HEAD TRICKLE SSRC A_MEDIA CREDENTIALS SETUP
                                FINGERPRINT));
    testrun(!stream->remote.ssrc_known);

    /* An a=ssrc without cname is refused */

    reset(&t);
    testrun(refused(&t, WITH_SSRC("a=ssrc:12345\r\n")));
    testrun(refused(&t, WITH_SSRC("a=ssrc:12345 msid:a b\r\n")));
    testrun(refused(&t, WITH_SSRC("a=ssrc:12345 cnames:x\r\n")));
    testrun(refused(&t, WITH_SSRC("a=ssrc:12345 cnam:x\r\n")));
    testrun(refused(&t, WITH_SSRC("a=ssrc:12345 x\r\n")));
    testrun(refused(&t, WITH_SSRC("a=ssrc:abc cname:x\r\n")));
    testrun(refused(&t, WITH_SSRC("a=ssrc:12x cname:x\r\n")));
    testrun(refused(&t, WITH_SSRC("a=ssrc:-1 cname:x\r\n")));
    testrun(refused(&t, WITH_SSRC("a=ssrc:4294967296 cname:x\r\n")));
    testrun(refused(&t, WITH_SSRC("a=ssrc:99999999999999999999 cname:x\r\n")));
    testrun(refused(&t, WITH_SSRC("a=ssrc: cname:x\r\n")));
    testrun(refused(&t, WITH_SSRC("a=ssrc\r\n")));

#undef WITH_SSRC

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_update_candidates(void) {

    Setup t = {0};
    testrun(setup(&t));

    Stream *stream = t.stream;

#define ANSWER A_HEAD TRICKLE A_MEDIA A_ATTRIBUTES

    /* Without candidates: they are trickled */

    testrun(accepted(&t, ANSWER));
    testrun(0 == pairs(stream));
    testrun(!stream->remote.gathered);

    /* A pair for each candidate, ordered by priority */

    testrun(accepted(
        &t, ANSWER
        "a=candidate:1 1 UDP 100 127.0.0.1 40001 typ host\r\n"
        "a=candidate:2 1 UDP 2130706431 127.0.0.1 40002 typ host\r\n"
        "a=candidate:3 1 UDP 1694498815 192.0.2.1 40003 typ srflx raddr "
        "10.0.0.1 rport 40003\r\n"
        "a=candidate:4 1 UDP 16777215 192.0.2.2 40004 typ relay raddr "
        "192.0.2.1 rport 40003\r\n"));

    testrun(4 == pairs(stream));
    testrun(!stream->remote.gathered);

    Pair *pair = pair_of(stream, "127.0.0.1", 40001);
    testrun(pair);
    testrun(100 == pair->remote.priority);

    pair = pair_of(stream, "127.0.0.1", 40002);
    testrun(pair);
    testrun(2130706431 == pair->remote.priority);

    // the address of the candidate, not its related one
    pair = pair_of(stream, "192.0.2.1", 40003);
    testrun(pair);
    testrun(1694498815 == pair->remote.priority);
    testrun(NULL == pair_of(stream, "10.0.0.1", 40003));

    pair = pair_of(stream, "192.0.2.2", 40004);
    testrun(pair);
    testrun(16777215 == pair->remote.priority);

    testrun(pair_of(stream, "127.0.0.1", 40002) == stream->pairs);

    for (pair = stream->pairs; pair; pair = ov_node_next(pair)) {

        Pair *next = ov_node_next(pair);
        testrun(stream == pair->stream);
        testrun(0 != pair->priority);
        if (next)
            testrun(pair->priority >= next->priority);
    }

    /* Candidates which are none are left out, the others are used */

    testrun(accepted(
        &t, ANSWER
        "a=candidate:1 1 UDP 100 127.0.0.1 40001 typ host\r\n"
        "a=candidate\r\n"
        "a=candidate: \r\n"
        "a=candidate:garbage\r\n"
        "a=candidate:1 1 UDP 100 127.0.0.1\r\n"
        "a=candidate:1 1 UDP 100 127.0.0.1 typ host\r\n"
        "a=candidate:1 1 UDP 100 127.0.0.1 40005\r\n"
        "a=candidate:1 1 UDP abc 127.0.0.1 40006 typ host\r\n"
        "a=candidate:1 1 UDP 100 127.0.0.1 abc typ host\r\n"
        "a=candidate:1 1 UDP 100 127.0.0.1 70000 typ host\r\n"
        "a=candidate:1 1 UDP 100 127.0.0.1 0 typ host\r\n"
        "a=candidate:1 1 UDP 100 127.0.0.1 40007 typ unknown\r\n"
        "a=candidate:1 1 UDP 100 127.0.0.1 40008 host\r\n"
        // names are not resolved
        "a=candidate:1 1 UDP 100 localhost 40009 typ host\r\n"
        "a=candidate:1 1 UDP 100 example.local 40010 typ host\r\n"
        "a=candidate:1 1 UDP 100 999.1.1.1 40011 typ host\r\n"
        "a=candidate:1 1 UDP 100 127.0.0 40012 typ host\r\n"
        "a=candidate:2 1 UDP 200 127.0.0.1 40013 typ host\r\n"));

    for (pair = stream->pairs; pair; pair = ov_node_next(pair)) {

        if ((40001 != pair->remote.socket.port) &&
            (40013 != pair->remote.socket.port))
            testrun_log_failure("pair for %s:%i", pair->remote.socket.host,
                                pair->remote.socket.port);

        testrun(0 != pair->remote.socket.port);
        testrun(0 == strcmp("127.0.0.1", pair->remote.socket.host));
    }

    testrun(pair_of(stream, "127.0.0.1", 40001));
    testrun(pair_of(stream, "127.0.0.1", 40013));
    testrun(2 == pairs(stream));

    /* The same address again is the same pair */

    testrun(accepted(&t, ANSWER
                     "a=candidate:1 1 UDP 100 127.0.0.1 40001 typ host\r\n"
                     "a=candidate:1 1 UDP 100 127.0.0.1 40001 typ host\r\n"
                     "a=candidate:2 1 UDP 200 127.0.0.1 40001 typ host\r\n"
                     "a=candidate:3 1 UDP 100 127.0.0.1 40002 typ host\r\n"));

    testrun(2 == pairs(stream));
    pair = pair_of(stream, "127.0.0.1", 40001);
    testrun(pair);
    testrun(100 == pair->remote.priority);
    testrun(pair_of(stream, "127.0.0.1", 40002));

    /* IPv6 */

    testrun(accepted(&t, ANSWER
                     "a=candidate:1 1 UDP 100 ::1 40001 typ host\r\n"
                     "a=candidate:2 1 UDP 100 2001:db8::1 40002 typ host\r\n"));

    testrun(2 == pairs(stream));
    testrun(pair_of(stream, "::1", 40001));
    testrun(pair_of(stream, "2001:db8::1", 40002));

    /* The end of the candidates, as of RFC 8840 and as written before */

    testrun(accepted(&t, ANSWER CANDIDATE "a=end-of-candidates\r\n"));
    testrun(stream->remote.gathered);
    testrun(1 == pairs(stream));

    testrun(accepted(&t, ANSWER "a=end_of_candidates\r\n" CANDIDATE));
    testrun(stream->remote.gathered);
    testrun(1 == pairs(stream));

    testrun(accepted(&t, ANSWER "a=end-of-candidates\r\n"));
    testrun(stream->remote.gathered);
    testrun(0 == pairs(stream));

    testrun(accepted(&t, ANSWER CANDIDATE "a=end-of-candidate\r\n"));
    testrun(!stream->remote.gathered);

    // an answer without it does not take it back
    testrun(1 == update(&t, ANSWER "a=end-of-candidates\r\n"));
    testrun(1 == update(&t, ANSWER));
    testrun(stream->remote.gathered);

#undef ANSWER
#undef SECOND
#undef FIRST

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_update_candidates_max(void) {

    /* The pairs of a stream are limited: each one is checked, with
     * requests to an address anyone may name in an answer */

    Setup t = {0};
    testrun(setup(&t));

    Stream *stream = t.stream;

    char sdp[16000] = {0};
    size_t len = snprintf(sdp, sizeof(sdp),
                          A_HEAD TRICKLE A_MEDIA A_ATTRIBUTES);

    const size_t candidates = 3 * OV_ICE_PROXY_PAIRS_MAX;

    for (size_t i = 0; i < candidates; i++) {

        len += snprintf(sdp + len, sizeof(sdp) - len,
                        "a=candidate:%zu 1 UDP %zu 127.0.0.1 %zu typ host\r\n",
                        i + 1, 1000 + i, 40000 + i);
        testrun(len < sizeof(sdp));
    }

    snprintf(sdp + len, sizeof(sdp) - len, "a=end-of-candidates\r\n");

    testrun(1 == update(&t, sdp));
    testrun(OV_ICE_PROXY_PAIRS_MAX == pairs(stream));
    testrun(0 == strcmp(TEST_UFRAG, stream->remote.user));
    testrun(stream->remote.gathered);

    // the first ones of the answer
    for (size_t i = 0; i < candidates; i++) {

        Pair *pair = pair_of(stream, "127.0.0.1", 40000 + i);

        if (i < OV_ICE_PROXY_PAIRS_MAX) {
            testrun(pair);
            testrun(1000 + i == pair->remote.priority);
        } else {
            testrun(NULL == pair);
        }
    }

    /* Neither by another answer, nor by trickled candidates */

    testrun(1 == update(&t, sdp));
    testrun(OV_ICE_PROXY_PAIRS_MAX == pairs(stream));

    ov_ice_candidate candidate = {.port = 50000, .priority = 1};
    strcpy(candidate.addr, "127.0.0.1");

    testrun(!ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, &candidate));
    testrun(OV_ICE_PROXY_PAIRS_MAX == pairs(stream));
    testrun(NULL == pair_of(stream, "127.0.0.1", 50000));

    // a candidate known is fine
    candidate.port = 40000;
    testrun(ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, &candidate));
    testrun(OV_ICE_PROXY_PAIRS_MAX == pairs(stream));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_update_order(void) {

    /* The order of the attributes of an answer does not matter, nor do
     * attributes unknown to the proxy */

    Setup t = {0};
    testrun(setup(&t));

    Stream *stream = t.stream;

    const char *answers[] = {

        A_HEAD TRICKLE A_MEDIA UFRAG PASS SETUP FINGERPRINT SSRC CANDIDATE
        "a=end-of-candidates\r\n",

        A_HEAD TRICKLE A_MEDIA "a=end-of-candidates\r\n" CANDIDATE SSRC
            FINGERPRINT SETUP PASS UFRAG,

        A_HEAD A_MEDIA CANDIDATE "a=end-of-candidates\r\n" PASS SSRC TRICKLE
            UFRAG FINGERPRINT SETUP,

        // of the session and of the media
        A_HEAD FINGERPRINT PASS UFRAG TRICKLE A_MEDIA SSRC CANDIDATE SETUP
        "a=end-of-candidates\r\n",

        // between attributes of others
        A_HEAD "a=group:BUNDLE 0\r\n"
               "a=msid-semantic: WMS *\r\n" TRICKLE
               "a=extmap-allow-mixed\r\n" A_MEDIA
               "a=mid:0\r\n"
               "a=rtcp:9 IN IP4 0.0.0.0\r\n" CANDIDATE
               "a=sendrecv\r\n" UFRAG "a=rtcp-mux\r\n"
               "a=rtpmap:100 opus/48000/2\r\n" SETUP
               "a=fmtp:100 minptime=10;useinbandfec=1\r\n" PASS
               "a=extmap:1 urn:ietf:params:rtp-hdrext:ssrc-audio-level\r\n"
               "a=ssrc:12345 msid:stream track\r\n" FINGERPRINT SSRC
               "a=x-unknown:value\r\n"
               "a=end-of-candidates\r\n"
               "a=x-flag\r\n",
    };

    for (size_t i = 0; i < sizeof(answers) / sizeof(answers[0]); i++) {

        if (!accepted(&t, answers[i]))
            testrun_log_failure("answer %zu", i);

        testrun(0 == strcmp(TEST_UFRAG, stream->remote.user));
        testrun(0 == strcmp(TEST_PASS, stream->remote.pass));
        testrun(0 == strcmp(TEST_FINGERPRINT, stream->remote.fingerprint));
        testrun(12345 == stream->remote.ssrc);
        testrun(stream->remote.gathered);
        testrun(1 == pairs(stream));
        testrun(pair_of(stream, "127.0.0.1", 40000));
    }

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_update_streams(void) {

    /* Each stream with the values of its media description */

    Setup t = {0};
    testrun(setup_offer(&t, HEAD MEDIA MEDIA));

    Stream *one = t.session->streams;
    Stream *two = ov_node_next(one);
    testrun(two);

#define SECOND                                                                 \
    A_MEDIA "a=ice-ufrag:wxyz\r\n"                                             \
            "a=ice-pwd:abcdefghijklmnopqrstuvwxyz\r\n" SETUP                   \
            "a=fingerprint:sha-256 AA:BB\r\n"                                  \
            "a=ssrc:777 cname:y\r\n"                                           \
            "a=candidate:2 1 UDP 100 127.0.0.1 40001 typ host\r\n"             \
            "a=end-of-candidates\r\n"

    // an answer for one of them only
    testrun(0 == update(&t, A_HEAD TRICKLE A_MEDIA A_ATTRIBUTES CANDIDATE));
    testrun(untouched(one));
    testrun(untouched(two));

    testrun(1 == update(&t, A_HEAD TRICKLE A_MEDIA A_ATTRIBUTES CANDIDATE
                                SECOND));

    testrun(0 == strcmp(TEST_UFRAG, one->remote.user));
    testrun(0 == strcmp(TEST_PASS, one->remote.pass));
    testrun(0 == strcmp(TEST_FINGERPRINT, one->remote.fingerprint));
    testrun(12345 == one->remote.ssrc);
    testrun(!one->remote.gathered);
    testrun(1 == pairs(one));
    testrun(pair_of(one, "127.0.0.1", 40000));
    testrun(NULL == pair_of(one, "127.0.0.1", 40001));

    testrun(0 == strcmp("wxyz", two->remote.user));
    testrun(0 == strcmp("abcdefghijklmnopqrstuvwxyz", two->remote.pass));
    testrun(0 == strcmp("sha-256 AA:BB", two->remote.fingerprint));
    testrun(777 == two->remote.ssrc);
    testrun(two->remote.gathered);
    testrun(1 == pairs(two));
    testrun(pair_of(two, "127.0.0.1", 40001));
    testrun(two == pair_of(two, "127.0.0.1", 40001)->stream);

    setup_clear(&t);

    /* Values of the session are the ones of each media without its own */

    testrun(setup_offer(&t, HEAD MEDIA MEDIA));
    one = t.session->streams;
    two = ov_node_next(one);

    testrun(1 == update(&t, A_HEAD TRICKLE CREDENTIALS FINGERPRINT A_MEDIA SETUP
                                "a=ssrc:1 cname:x\r\n" A_MEDIA
                                "a=ice-ufrag:wxyz\r\n"
                                "a=ice-pwd:abcdefghijklmnopqrstuvwxyz\r\n"
                                "a=fingerprint:sha-256 AA:BB\r\n" SETUP
                                "a=ssrc:2 cname:x\r\n"));

    testrun(0 == strcmp(TEST_UFRAG, one->remote.user));
    testrun(0 == strcmp(TEST_PASS, one->remote.pass));
    testrun(0 == strcmp(TEST_FINGERPRINT, one->remote.fingerprint));
    testrun(1 == one->remote.ssrc);

    testrun(0 == strcmp("wxyz", two->remote.user));
    testrun(0 == strcmp("abcdefghijklmnopqrstuvwxyz", two->remote.pass));
    testrun(0 == strcmp("sha-256 AA:BB", two->remote.fingerprint));
    testrun(2 == two->remote.ssrc);

    // values of a media are not the ones of the next one
    setup_clear(&t);
    testrun(setup_offer(&t, HEAD MEDIA MEDIA));
    one = t.session->streams;
    two = ov_node_next(one);

    /* The answer is refused as a whole: the values of a valid first media
     * description were stored before the second one was checked, and
     * stayed with the answer refused. */

    testrun(0 == update(&t, A_HEAD TRICKLE A_MEDIA A_ATTRIBUTES CANDIDATE
                                A_MEDIA));
    testrun(untouched(one));
    testrun(untouched(two));

    testrun(0 == update(&t, A_HEAD A_MEDIA TRICKLE A_ATTRIBUTES A_MEDIA
                                A_ATTRIBUTES));
    testrun(untouched(one));
    testrun(untouched(two));

    testrun(0 == update(&t, A_HEAD TRICKLE A_MEDIA A_ATTRIBUTES A_MEDIA
                                CREDENTIALS SETUP SSRC));
    testrun(untouched(one));
    testrun(untouched(two));

    // an update of streams with values: a refused one changes none of them
    testrun(1 == update(&t, A_HEAD TRICKLE A_MEDIA A_ATTRIBUTES CANDIDATE
                                SECOND));
    testrun(0 == update(&t, A_HEAD TRICKLE A_MEDIA
                                "a=ice-ufrag:efgh\r\n"
                                "a=ice-pwd:zyxwvutsrqponmlkjihgfedcba\r\n" SETUP
                                FINGERPRINT "a=ssrc:99 cname:z\r\n"
                                "a=candidate:3 1 UDP 100 127.0.0.1 40002 "
                                "typ host\r\n" A_MEDIA CREDENTIALS));
    testrun(0 == strcmp(TEST_UFRAG, one->remote.user));
    testrun(0 == strcmp(TEST_PASS, one->remote.pass));
    testrun(12345 == one->remote.ssrc);
    testrun(1 == pairs(one));
    testrun(NULL == pair_of(one, "127.0.0.1", 40002));
    testrun(0 == strcmp("wxyz", two->remote.user));
    testrun(777 == two->remote.ssrc);

#undef SECOND

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_update_ssrc_in_use(void) {

    /* An SSRC in use within the session is not taken for another stream:
     * the stream is one without an SSRC announced, as in ov_ice. */

    Setup t = {0};
    testrun(setup_offer(&t, HEAD MEDIA MEDIA));

    Stream *one = t.session->streams;
    Stream *two = ov_node_next(one);
    testrun(two);

#define FIRST A_HEAD TRICKLE A_MEDIA CREDENTIALS SETUP FINGERPRINT
#define SECOND A_MEDIA CREDENTIALS SETUP FINGERPRINT
#define ANSWER(a, b) FIRST a SECOND b

    // the SSRC the peer announced for another stream
    testrun(1 == update(&t, ANSWER("a=ssrc:777 cname:x\r\n",
                                   "a=ssrc:777 cname:y\r\n")));
    testrun(one->remote.ssrc_known);
    testrun(777 == one->remote.ssrc);
    testrun(!two->remote.ssrc_known);
    testrun(0 == two->remote.ssrc);

    // the one of the stream itself, announced again, is kept
    testrun(1 == update(&t, ANSWER("a=ssrc:777 cname:x\r\n",
                                   "a=ssrc:778 cname:y\r\n")));
    testrun(1 == update(&t, ANSWER("a=ssrc:777 cname:x\r\n",
                                   "a=ssrc:778 cname:y\r\n")));
    testrun(777 == one->remote.ssrc);
    testrun(one->remote.ssrc_known);
    testrun(778 == two->remote.ssrc);
    testrun(two->remote.ssrc_known);

    // an SSRC a stream sends with, of this stream or the other one
    char answer[2048] = {0};
    char a[64] = {0};
    char b[64] = {0};

    snprintf(a, sizeof(a), "a=ssrc:%" PRIu32 " cname:x\r\n", one->local.ssrc);
    snprintf(b, sizeof(b), "a=ssrc:%" PRIu32 " cname:y\r\n", one->local.ssrc);
    snprintf(answer, sizeof(answer), "%s%s%s%s", FIRST, a, SECOND, b);
    testrun(1 == update(&t, answer));
    testrun(!one->remote.ssrc_known);
    testrun(!two->remote.ssrc_known);

    snprintf(b, sizeof(b), "a=ssrc:%" PRIu32 " cname:y\r\n", two->local.ssrc);
    snprintf(answer, sizeof(answer), "%s%s%s", FIRST, SECOND, b);
    testrun(1 == update(&t, answer));
    testrun(!two->remote.ssrc_known);

    // the SSRC another stream learned from the media
    one->remote.ssrc_seen = 555;
    one->remote.ssrc_is_seen = true;
    testrun(1 == update(&t, ANSWER("", "a=ssrc:555 cname:y\r\n")));
    testrun(!one->remote.ssrc_known);
    testrun(one->remote.ssrc_is_seen);
    testrun(!two->remote.ssrc_known);
    testrun(0 == two->remote.ssrc);

    // the stream which learned it may announce it
    testrun(1 == update(&t, ANSWER("a=ssrc:555 cname:x\r\n", "")));
    testrun(one->remote.ssrc_known);
    testrun(555 == one->remote.ssrc);

#undef ANSWER
#undef SECOND
#undef FIRST

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_stream_candidate_in(void) {

    Setup t = {0};
    testrun(setup_offer(&t, HEAD MEDIA MEDIA));

    Stream *one = t.session->streams;
    Stream *two = ov_node_next(one);
    testrun(two);

    ov_ice_proxy_generic other = {.magic_bytes =
                                      OV_ICE_PROXY_GENERIC_MAGIC_BYTES,
                                  .type = 0x4242};

    ov_ice_candidate c = {.port = 40000, .priority = 2130706431};
    strcpy(c.addr, "127.0.0.1");

    testrun(!ov_ice_proxy_stream_candidate_in(NULL, t.id, 0, &c));
    testrun(!ov_ice_proxy_stream_candidate_in(&other, t.id, 0, &c));
    testrun(!ov_ice_proxy_stream_candidate_in(t.generic, NULL, 0, &c));
    testrun(!ov_ice_proxy_stream_candidate_in(t.generic, "unknown", 0, &c));
    testrun(!ov_ice_proxy_stream_candidate_in(t.generic, one->uuid, 0, &c));
    testrun(!ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, NULL));

    // no such stream
    testrun(!ov_ice_proxy_stream_candidate_in(t.generic, t.id, 2, &c));
    testrun(!ov_ice_proxy_stream_candidate_in(t.generic, t.id, 100, &c));
    testrun(!ov_ice_proxy_stream_candidate_in(t.generic, t.id, UINT32_MAX, &c));

    testrun(0 == pairs(one));
    testrun(0 == pairs(two));

    /* A candidate is a pair of its stream */

    testrun(ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, &c));
    testrun(1 == pairs(one));
    testrun(0 == pairs(two));

    Pair *pair = pair_of(one, "127.0.0.1", 40000);
    testrun(pair);
    testrun(one == pair->stream);
    testrun(2130706431 == pair->remote.priority);
    testrun(0 != pair->priority);
    testrun(!pair->nominated);
    testrun(0 == ov_dict_count(t.proxy->remote));

    // once
    testrun(ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, &c));
    testrun(1 == pairs(one));
    testrun(pair == one->pairs);

    // the same address may be a candidate of another stream
    testrun(ov_ice_proxy_stream_candidate_in(t.generic, t.id, 1, &c));
    testrun(1 == pairs(one));
    testrun(1 == pairs(two));
    testrun(two == pair_of(two, "127.0.0.1", 40000)->stream);

    c.port = 40001;
    c.priority = 5;
    testrun(ov_ice_proxy_stream_candidate_in(t.generic, t.id, 1, &c));
    testrun(1 == pairs(one));
    testrun(2 == pairs(two));
    testrun(5 == pair_of(two, "127.0.0.1", 40001)->remote.priority);

    strcpy(c.addr, "2001:db8::1");
    testrun(ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, &c));
    testrun(2 == pairs(one));
    testrun(pair_of(one, "2001:db8::1", 40001));

    /* No address to send to */

    const char *hosts[] = {"",          "localhost",  "example.local",
                           "999.1.1.1", "127.0.0",    "127.0.0.1.1",
                           " 127.0.0.1", "127.0.0.1 ", "127.0.0.1:40000",
                           "::g",       "[::1]"};

    for (size_t i = 0; i < sizeof(hosts) / sizeof(hosts[0]); i++) {

        c.port = 41000 + i;
        memset(c.addr, 0, sizeof(c.addr));
        strcpy(c.addr, hosts[i]);

        if (ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, &c))
            testrun_log_failure("candidate with host '%s'", hosts[i]);

        testrun(2 == pairs(one));
    }

    strcpy(c.addr, "127.0.0.1");
    c.port = 0;
    testrun(!ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, &c));
    testrun(2 == pairs(one));
    testrun(2 == pairs(two));

    /* Candidates may be trickled ahead of the answer, which keeps them */

    testrun(1 == update(&t, A_HEAD TRICKLE A_MEDIA A_ATTRIBUTES
                                "a=candidate:9 1 UDP 9 127.0.0.1 40009 typ "
                                "host\r\n" A_MEDIA A_ATTRIBUTES));

    testrun(3 == pairs(one));
    testrun(2 == pairs(two));
    testrun(pair_of(one, "127.0.0.1", 40000));
    testrun(pair_of(one, "2001:db8::1", 40001));
    testrun(pair_of(one, "127.0.0.1", 40009));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_stream_end_of_candidates_in(void) {

    Setup t = {0};
    testrun(setup_offer(&t, HEAD MEDIA MEDIA));

    Stream *one = t.session->streams;
    Stream *two = ov_node_next(one);
    testrun(two);

    ov_ice_proxy_generic other = {.magic_bytes =
                                      OV_ICE_PROXY_GENERIC_MAGIC_BYTES,
                                  .type = 0x4242};

    testrun(!ov_ice_proxy_stream_end_of_candidates_in(NULL, t.id, 0));
    testrun(!ov_ice_proxy_stream_end_of_candidates_in(&other, t.id, 0));
    testrun(!ov_ice_proxy_stream_end_of_candidates_in(t.generic, NULL, 0));
    testrun(!ov_ice_proxy_stream_end_of_candidates_in(t.generic, "unknown", 0));
    testrun(!ov_ice_proxy_stream_end_of_candidates_in(t.generic, t.id, 2));
    testrun(!ov_ice_proxy_stream_end_of_candidates_in(t.generic, t.id,
                                                      UINT32_MAX));

    testrun(!one->remote.gathered);
    testrun(!two->remote.gathered);

    // of the stream given
    testrun(ov_ice_proxy_stream_end_of_candidates_in(t.generic, t.id, 1));
    testrun(!one->remote.gathered);
    testrun(two->remote.gathered);

    testrun(ov_ice_proxy_stream_end_of_candidates_in(t.generic, t.id, 1));
    testrun(two->remote.gathered);

    testrun(ov_ice_proxy_stream_end_of_candidates_in(t.generic, t.id, 0));
    testrun(one->remote.gathered);

    // nothing else of the streams
    testrun(0 == pairs(one));
    testrun(0 == pairs(two));
    testrun(0 == one->remote.user[0]);
    testrun(0 == two->remote.user[0]);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_statics(void) {

    Setup t = {0};
    testrun(setup(&t));

    /* check_ice_trickle */

    bool trickle = true;
    testrun(!check_ice_trickle(NULL, NULL));

    testrun(check_ice_trickle(NULL, &trickle));
    testrun(!trickle);

    ov_sdp_session *sdp = ov_sdp_parse(A_HEAD TRICKLE A_MEDIA A_ATTRIBUTES,
                                       strlen(A_HEAD TRICKLE A_MEDIA
                                                  A_ATTRIBUTES));
    testrun(sdp);

    testrun(!check_ice_trickle(sdp->attributes, NULL));
    testrun(check_ice_trickle(sdp->attributes, &trickle));
    testrun(trickle);

    // no options are no error
    testrun(check_ice_trickle(sdp->description->attributes, &trickle));
    testrun(!trickle);

    /* sdp_verify_input */

    testrun(!sdp_verify_input(NULL, sdp));
    testrun(!sdp_verify_input(t.session, NULL));
    testrun(sdp_verify_input(t.session, sdp));

    const char *protocol = sdp->description->media.protocol;
    sdp->description->media.protocol = NULL;
    testrun(!sdp_verify_input(t.session, sdp));
    sdp->description->media.protocol = "RTP/AVP";
    testrun(!sdp_verify_input(t.session, sdp));
    sdp->description->media.protocol = protocol;
    testrun(sdp_verify_input(t.session, sdp));

    sdp = ov_sdp_session_free(sdp);

    /* stream_add_candidate */

    ov_ice_candidate c = {.port = 40000, .priority = 7};
    strcpy(c.addr, "127.0.0.1");

    testrun(!stream_add_candidate(NULL, &c));
    testrun(!stream_add_candidate(t.stream, NULL));
    testrun(0 == pairs(t.stream));

    testrun(stream_add_candidate(t.stream, &c));
    testrun(1 == pairs(t.stream));
    testrun(7 == pair_of(t.stream, "127.0.0.1", 40000)->remote.priority);

    /* get_connection */

    ov_sdp_description desc = {0};
    ov_sdp_connection connection = get_connection(t.proxy, &desc);
    testrun(0 == strcmp("IN", connection.nettype));
    testrun(0 == strcmp("IP4", connection.addrtype));
    testrun(0 == strcmp(t.proxy->local.host, connection.address));
    testrun(t.proxy->local.port == desc.media.port);

    /* NULL arguments and unsupported address family */
    ov_sdp_connection empty = get_connection(NULL, &desc);
    testrun(NULL == empty.nettype && NULL == empty.addrtype &&
            NULL == empty.address);
    empty = get_connection(t.proxy, NULL);
    testrun(NULL == empty.nettype && NULL == empty.addrtype &&
            NULL == empty.address);

    sa_family_t saved_family = t.proxy->local.sa.ss_family;
    t.proxy->local.sa.ss_family = AF_INET6;
    connection = get_connection(t.proxy, &desc);
    testrun(0 == strcmp("IN", connection.nettype));
    testrun(0 == strcmp("IP6", connection.addrtype));
    testrun(0 == strcmp(t.proxy->local.host, connection.address));

    t.proxy->local.sa.ss_family = AF_UNSPEC;
    empty = get_connection(t.proxy, &desc);
    testrun(NULL == empty.nettype && NULL == empty.addrtype &&
            NULL == empty.address);
    t.proxy->local.sa.ss_family = saved_family;

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_deny_private_candidates(void) {

    Setup t = {0};
    testrun(setup(&t));

    Stream *stream = t.stream;
    ov_ice_proxy *proxy = t.proxy;

    /* Non-unicast candidates are always rejected even when deny_private=false */
    ov_ice_candidate c = {.transport = UDP, .component_id = 1, .port = 40000};
    snprintf(c.addr, sizeof(c.addr), "0.0.0.0");
    testrun(!ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, &c));
    snprintf(c.addr, sizeof(c.addr), "224.0.0.1");
    testrun(!ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, &c));
    snprintf(c.addr, sizeof(c.addr), "ff02::1");
    testrun(!ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, &c));
    testrun(0 == pairs(stream));

    /* Enable deny_private_candidates (internet hardening profile) */
    proxy->public.config.config.limits.deny_private_candidates = true;

    snprintf(c.addr, sizeof(c.addr), "127.0.0.1");
    testrun(!ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, &c));
    snprintf(c.addr, sizeof(c.addr), "10.0.0.1");
    testrun(!ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, &c));
    snprintf(c.addr, sizeof(c.addr), "192.168.1.5");
    testrun(!ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, &c));
    snprintf(c.addr, sizeof(c.addr), "169.254.169.254");
    testrun(!ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, &c));
    snprintf(c.addr, sizeof(c.addr), "::1");
    testrun(!ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, &c));
    snprintf(c.addr, sizeof(c.addr), "fe80::1");
    testrun(!ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, &c));
    snprintf(c.addr, sizeof(c.addr), "::ffff:127.0.0.1");
    testrun(!ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, &c));
    testrun(0 == pairs(stream));

    /* Public unicast IPv4 and IPv6 candidates are accepted */
    snprintf(c.addr, sizeof(c.addr), "93.184.216.34");
    testrun(ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, &c));
    snprintf(c.addr, sizeof(c.addr), "2606:4700:4700::1111");
    testrun(ov_ice_proxy_stream_candidate_in(t.generic, t.id, 0, &c));
    testrun(2 == pairs(stream));

    setup_clear(&t);
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_ice_proxy_create_session);
    testrun_test(test_create_session_streams);
    testrun_test(test_create_session_invalid);
    testrun_test(test_create_session_not_persisted);
    testrun_test(test_ov_ice_proxy_session_drop);
    testrun_test(test_ov_ice_proxy_session_update);
    testrun_test(test_session_update_media);
    testrun_test(test_session_update_setup);
    testrun_test(test_session_update_ice_options);
    testrun_test(test_session_update_credentials);
    testrun_test(test_session_update_fingerprint);
    testrun_test(test_session_update_ssrc);
    testrun_test(test_session_update_candidates);
    testrun_test(test_session_update_candidates_max);
    testrun_test(test_session_update_order);
    testrun_test(test_session_update_streams);
    testrun_test(test_session_update_ssrc_in_use);
    testrun_test(test_ov_ice_proxy_stream_candidate_in);
    testrun_test(test_ov_ice_proxy_stream_end_of_candidates_in);
    testrun_test(test_statics);
    testrun_test(test_deny_private_candidates);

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
