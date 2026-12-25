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
        @file           ov_ice_proxy_vocs_test.c
        @author         Markus

        @date           2024-05-08


        ------------------------------------------------------------------------
*/
#ifndef _GNU_SOURCE
#define _GNU_SOURCE // unshare
#endif

#include "ov_ice_proxy_vocs.c"
#include <ov_net/ov_mc_socket.h>
#include <ov_test/testrun.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#ifdef __linux__
#include <sched.h>
#include <sys/wait.h>
#endif

/*----------------------------------------------------------------------------*/

static struct {

    int completed;
    int failed;

} reports = {0};

/*----------------------------------------------------------------------------*/

static bool cb_session_completed(void *userdata, const char *uuid,
                                 ov_ice_state state) {

    UNUSED(userdata);
    UNUSED(uuid);

    if (OV_ICE_FAILED == state)
        reports.failed++;
    else if (OV_ICE_COMPLETED == state)
        reports.completed++;

    return true;
}

/*----------------------------------------------------------------------------*/

static ov_ice_proxy_vocs_config test_config(ov_event_loop *loop) {

    ov_ice_proxy_vocs_config c = {0};
    c.loop = loop;
    c.multiplexing = true;
    c.socket.internal =
        (ov_socket_configuration){.host = "127.0.0.1", .type = UDP};
    c.proxy.external =
        (ov_socket_configuration){.host = "127.0.0.1", .type = UDP};
    strcpy(c.proxy.config.dtls.cert, OV_TEST_CERT);
    strcpy(c.proxy.config.dtls.key, OV_TEST_CERT_KEY);
    c.callback.session_completed = cb_session_completed;
    return c;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_case(void) {
    testrun(1 == 1);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_default_sdp(void) {

    /* rtpmap ended with an escaped "\\r\\n", so rtpmap and fmtp were one
     * attribute line, with literal backslashes in the rtpmap value */

    const char *sdp = OV_ICE_PROXY_VOCS_DEFAULT_SDP;

    testrun(NULL == strchr(sdp, '\\'));
    testrun(ov_sdp_validate(sdp, strlen(sdp)));

    ov_sdp_session *session = ov_sdp_parse(sdp, strlen(sdp));
    testrun(session);
    testrun(session->description);
    testrun(NULL == ov_node_next(session->description));

    const ov_sdp_list *attributes = session->description->attributes;
    testrun(attributes);

    const char *rtpmap = ov_sdp_attribute_get(attributes, "rtpmap");
    testrun(rtpmap);
    testrun(0 == strcmp(rtpmap, "100 opus/48000/2"));

    const char *fmtp = ov_sdp_attribute_get(attributes, "fmtp");
    testrun(fmtp);
    testrun(0 == strcmp(fmtp, "100 maxplaybackrate=48000;stereo=1;"
                              "useinbandfec=1"));

    session = ov_sdp_session_free(session);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_drop_session(void) {

    /* Each session dropped was reported as failed, also if dropped by
     * request */

    memset(&reports, 0, sizeof(reports));

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice_proxy_vocs *vocs = ov_ice_proxy_vocs_create(test_config(loop));
    testrun(vocs);

    ov_ice_proxy_vocs_session_data data =
        ov_ice_proxy_vocs_create_session(vocs);
    testrun(data.uuid[0]);
    testrun(1 == ov_dict_count(vocs->sessions));

    testrun(ov_ice_proxy_vocs_drop_session(vocs, data.uuid));
    testrun(0 == ov_dict_count(vocs->sessions));
    testrun(0 == reports.failed);

    loop->run(loop, 10000);
    testrun(0 == reports.failed);

    ov_ice_proxy_vocs_session_data_clear(&data);

    // sessions left end with the proxy, as before
    data = ov_ice_proxy_vocs_create_session(vocs);
    testrun(data.uuid[0]);
    ov_ice_proxy_vocs_session_data_clear(&data);

    testrun(NULL == ov_ice_proxy_vocs_free(vocs));
    testrun(1 == reports.failed);

    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_drop_sessions(void) {

    memset(&reports, 0, sizeof(reports));

    testrun(!ov_ice_proxy_vocs_drop_sessions(NULL));
    testrun(0 == ov_ice_proxy_vocs_count_sessions(NULL));

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice_proxy_vocs *vocs = ov_ice_proxy_vocs_create(test_config(loop));
    testrun(vocs);

    testrun(ov_ice_proxy_vocs_drop_sessions(vocs));
    testrun(0 == ov_ice_proxy_vocs_count_sessions(vocs));

    ov_ice_proxy_vocs_session_data data[3] = {0};

    for (size_t i = 0; i < 3; i++) {
        data[i] = ov_ice_proxy_vocs_create_session(vocs);
        testrun(data[i].uuid[0]);
        testrun(0 != ov_ice_proxy_generic_stream_get_ssrc(vocs->proxy,
                                                          data[i].uuid, 0));
    }

    testrun(3 == ov_ice_proxy_vocs_count_sessions(vocs));

    // All of them are gone, in the proxy as well - and not reported
    testrun(ov_ice_proxy_vocs_drop_sessions(vocs));
    testrun(0 == ov_ice_proxy_vocs_count_sessions(vocs));

    for (size_t i = 0; i < 3; i++) {
        testrun(0 == ov_ice_proxy_generic_stream_get_ssrc(vocs->proxy,
                                                          data[i].uuid, 0));
        ov_ice_proxy_vocs_session_data_clear(&data[i]);
    }

    loop->run(loop, 10000);
    testrun(0 == reports.failed);

    // the proxy goes on with new sessions
    data[0] = ov_ice_proxy_vocs_create_session(vocs);
    testrun(data[0].uuid[0]);
    testrun(1 == ov_ice_proxy_vocs_count_sessions(vocs));
    ov_ice_proxy_vocs_session_data_clear(&data[0]);

    testrun(NULL == ov_ice_proxy_vocs_free(vocs));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_timeout(void) {

    /* A session which ends within the proxy is reported failed, once */

    memset(&reports, 0, sizeof(reports));

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice_proxy_vocs_config config = test_config(loop);
    config.proxy.config.timeouts.stun.session_timeout_usecs = 20000;

    ov_ice_proxy_vocs *vocs = ov_ice_proxy_vocs_create(config);
    testrun(vocs);

    ov_ice_proxy_vocs_session_data data =
        ov_ice_proxy_vocs_create_session(vocs);
    testrun(data.uuid[0]);

    loop->run(loop, 100000);

    testrun(0 == ov_dict_count(vocs->sessions));
    testrun(1 == reports.failed);

    // dropping it again changes nothing
    ov_ice_proxy_vocs_drop_session(vocs, data.uuid);
    testrun(1 == reports.failed);

    ov_ice_proxy_vocs_session_data_clear(&data);
    testrun(NULL == ov_ice_proxy_vocs_free(vocs));
    testrun(1 == reports.failed);

    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_talk(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice_proxy_vocs *vocs = ov_ice_proxy_vocs_create(test_config(loop));
    testrun(vocs);

    ov_ice_proxy_vocs_session_data data =
        ov_ice_proxy_vocs_create_session(vocs);
    testrun(data.uuid[0]);

    ov_mc_loop_data loopdata = {0};
    strcpy(loopdata.name, "loop1");
    strcpy(loopdata.socket.host, "127.0.0.1");
    loopdata.socket.port = 12345;
    loopdata.socket.type = UDP;

    testrun(ov_ice_proxy_vocs_talk(vocs, data.uuid, true, loopdata));

    Session *session = ov_dict_get(vocs->sessions, data.uuid);
    ov_mc_loop_data *stored = ov_dict_get(session->talk, "loop1");
    testrun(stored);
    testrun(0 == strcmp("127.0.0.1", stored->socket.host));
    testrun(12345 == stored->socket.port);

    testrun(ov_ice_proxy_vocs_talk(vocs, data.uuid, false, loopdata));
    testrun(NULL == ov_dict_get(session->talk, "loop1"));

    ov_ice_proxy_vocs_session_data_clear(&data);
    testrun(NULL == ov_ice_proxy_vocs_free(vocs));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static struct {

    int candidates;
    int end_of_candidates;
    int states;
    ov_ice_state last;

} sent = {0};

static bool cb_send_candidate(void *userdata, ov_value *out) {

    UNUSED(userdata);
    sent.candidates++;
    ov_value_free(out);
    return true;
}

static bool cb_send_end_of_candidates(void *userdata, const char *id) {

    UNUSED(userdata);
    UNUSED(id);
    sent.end_of_candidates++;
    return true;
}

static bool cb_state(void *userdata, const char *uuid, ov_ice_state state) {

    UNUSED(userdata);
    UNUSED(uuid);
    sent.states++;
    sent.last = state;
    return true;
}

/*----------------------------------------------------------------------------*/

static int loop_socket(uint16_t *port) {

    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET};
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(s, (struct sockaddr *)&a, sizeof(a));
    socklen_t l = sizeof(a);
    getsockname(s, (struct sockaddr *)&a, &l);
    *port = ntohs(a.sin_port);
    ov_socket_ensure_nonblocking(s);
    return s;
}

/*----------------------------------------------------------------------------*/

static ssize_t loop_recv(int s, uint8_t *buffer, size_t size) {

    struct pollfd pfd = {.fd = s, .events = POLLIN};
    if (1 == poll(&pfd, 1, 10))
        return recv(s, buffer, size, 0);
    return -1;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_create_invalid(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());

    // no loop
    ov_ice_proxy_vocs_config config = test_config(loop);
    config.loop = NULL;
    testrun(!ov_ice_proxy_vocs_create(config));

    // multiplexing without certificate
    config = test_config(loop);
    config.proxy.config.dtls.cert[0] = 0;
    testrun(!ov_ice_proxy_vocs_create(config));

    // dynamic without external host
    config = test_config(loop);
    config.multiplexing = false;
    config.proxy.external.host[0] = 0;
    testrun(!ov_ice_proxy_vocs_create(config));

    /* internal RTP is unauthenticated: no host, the wildcard address or
     * a short form of it would bind it to all interfaces */
    const char *wildcards[] = {"",
                               "0.0.0.0",
                               "0",
                               "0x0",
                               "0.0",
                               "::",
                               "0:0::0",
                               "::ffff:0.0.0.0",
                               "::ffff:0:0",
                               "::FFFF:0.0.0.0"};
    for (size_t i = 0; i < sizeof(wildcards) / sizeof(wildcards[0]); ++i) {
        config = test_config(loop);
        memset(config.socket.internal.host, 0,
               sizeof(config.socket.internal.host));
        strcpy(config.socket.internal.host, wildcards[i]);
        testrun(internal_host_is_wildcard(wildcards[i]));
        testrun(!ov_ice_proxy_vocs_create(config));
    }

    testrun(internal_host_is_wildcard(NULL));
    testrun(!internal_host_is_wildcard("127.0.0.1"));
    testrun(!internal_host_is_wildcard("::1"));
    testrun(!internal_host_is_wildcard("::ffff:127.0.0.1"));
    testrun(!internal_host_is_wildcard("::ffff:0.0.0.1"));
    testrun(!internal_host_is_wildcard("localhost"));

    testrun(NULL == ov_ice_proxy_vocs_free(NULL));
    testrun(NULL == ov_ice_proxy_vocs_cast(NULL));

    uint16_t other = 0x1234;
    testrun(NULL == ov_ice_proxy_vocs_cast(&other));

    // not a vocs proxy, returned as is
    testrun((void *)&other == (void *)ov_ice_proxy_vocs_free(
                                  (ov_ice_proxy_vocs *)&other));

    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_socket_is_bound_to_wildcard(void) {

    /* a name resolving to the wildcard address passes the check of the
     * configuration: the socket bound is checked */
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    testrun(-1 != s);
    struct sockaddr_in sa = {.sin_family = AF_INET};
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    testrun(0 == bind(s, (struct sockaddr *)&sa, sizeof(sa)));
    testrun(socket_is_bound_to_wildcard(s));
    close(s);

    s = socket(AF_INET, SOCK_DGRAM, 0);
    testrun(-1 != s);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    testrun(0 == bind(s, (struct sockaddr *)&sa, sizeof(sa)));
    testrun(!socket_is_bound_to_wildcard(s));
    close(s);

    s = socket(AF_INET6, SOCK_DGRAM, 0);
    if (-1 != s) {
        struct sockaddr_in6 sa6 = {.sin6_family = AF_INET6};
        sa6.sin6_addr = in6addr_any;
        if (0 == bind(s, (struct sockaddr *)&sa6, sizeof(sa6)))
            testrun(socket_is_bound_to_wildcard(s));
        close(s);
    }

    /* the IPv4-mapped wildcard ::ffff:0.0.0.0 (all IPv4 addresses on
     * Linux) */
    s = socket(AF_INET6, SOCK_DGRAM, 0);
    if (-1 != s) {
        int off = 0;
        setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof(off));
        struct sockaddr_in6 sa6 = {.sin6_family = AF_INET6};
        testrun(1 == inet_pton(AF_INET6, "::ffff:0.0.0.0", &sa6.sin6_addr));
        if (0 == bind(s, (struct sockaddr *)&sa6, sizeof(sa6)))
            testrun(socket_is_bound_to_wildcard(s));
        close(s);
    }

    /* the IPv4-mapped loopback is no wildcard */
    s = socket(AF_INET6, SOCK_DGRAM, 0);
    if (-1 != s) {
        int off = 0;
        setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof(off));
        struct sockaddr_in6 sa6 = {.sin6_family = AF_INET6};
        testrun(1 == inet_pton(AF_INET6, "::ffff:127.0.0.1", &sa6.sin6_addr));
        if (0 == bind(s, (struct sockaddr *)&sa6, sizeof(sa6)))
            testrun(!socket_is_bound_to_wildcard(s));
        close(s);
    }

    // no socket
    testrun(socket_is_bound_to_wildcard(-1));

    /* a session of a proxy whose internal host name resolves: bound to
     * the address, not the wildcard */
    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice_proxy_vocs_config config = test_config(loop);
    memset(config.socket.internal.host, 0, sizeof(config.socket.internal.host));
    strcpy(config.socket.internal.host, "localhost");
    ov_ice_proxy_vocs *vocs = ov_ice_proxy_vocs_create(config);
    testrun(vocs);
    ov_ice_proxy_vocs_session_data data =
        ov_ice_proxy_vocs_create_session(vocs);
    if (0 != data.uuid[0]) {
        Session *session = ov_dict_get(vocs->sessions, data.uuid);
        testrun(session);
        testrun(!socket_is_bound_to_wildcard(session->socket));
    }
    data.desc = ov_sdp_session_free(data.desc);
    testrun(NULL == ov_ice_proxy_vocs_free(vocs));
    loop = ov_event_loop_free(loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_create_dynamic(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());

    ov_ice_proxy_vocs_config config = test_config(loop);
    config.multiplexing = false;

    ov_ice_proxy_vocs *vocs = ov_ice_proxy_vocs_create(config);
    testrun(vocs);
    testrun(ov_ice_proxy_vocs_cast(vocs));
    testrun(0 == ov_ice_proxy_vocs_count_sessions(vocs));
    testrun(NULL == ov_ice_proxy_vocs_free(vocs));

    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_config_from_value(void) {

    ov_ice_proxy_vocs_config config = ov_ice_proxy_vocs_config_from_value(NULL);
    testrun(!config.multiplexing);
    testrun(0 == config.socket.internal.host[0]);

    const char *str =
        "{\"proxy\":{\"multiplexing\":true,"
        "\"internal\":{\"host\":\"127.0.0.1\",\"port\":1234,\"type\":\"UDP\"},"
        "\"external\":{\"host\":\"127.0.0.2\",\"port\":4321,\"type\":\"UDP\"}"
        "}}";

    ov_value *json = ov_value_json_decode(str);
    testrun(json);

    config = ov_ice_proxy_vocs_config_from_value(json);
    testrun(config.multiplexing);
    testrun(0 == strcmp("127.0.0.1", config.socket.internal.host));
    testrun(1234 == config.socket.internal.port);
    testrun(UDP == config.socket.internal.type);
    json = ov_value_free(json);

    // the content of proxy without the key, multiplexing false
    str = "{\"multiplexing\":false,"
          "\"internal\":{\"host\":\"127.0.0.3\",\"port\":1,\"type\":\"UDP\"}}";

    json = ov_value_json_decode(str);
    testrun(json);
    config = ov_ice_proxy_vocs_config_from_value(json);
    testrun(!config.multiplexing);
    testrun(0 == strcmp("127.0.0.3", config.socket.internal.host));
    json = ov_value_free(json);

    // omitting multiplexing defaults to true (safer for internet deployment)
    str = "{\"internal\":{\"host\":\"127.0.0.3\",\"port\":1,\"type\":\"UDP\"}}";
    json = ov_value_json_decode(str);
    testrun(json);
    config = ov_ice_proxy_vocs_config_from_value(json);
    testrun(config.multiplexing);
    json = ov_value_free(json);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_invalid_args(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice_proxy_vocs *vocs = ov_ice_proxy_vocs_create(test_config(loop));
    testrun(vocs);

    ov_ice_proxy_vocs_session_data data = ov_ice_proxy_vocs_create_session(NULL);
    testrun(0 == data.uuid[0]);
    testrun(NULL == data.desc);

    testrun(!ov_ice_proxy_vocs_drop_session(NULL, "x"));
    testrun(!ov_ice_proxy_vocs_drop_session(vocs, NULL));
    // unknown: nothing to drop, nothing reported
    memset(&reports, 0, sizeof(reports));
    ov_ice_proxy_vocs_drop_session(vocs, "unknown");
    testrun(0 == ov_ice_proxy_vocs_count_sessions(vocs));
    testrun(0 == reports.failed);

    ov_sdp_session *sdp = ov_sdp_parse(OV_ICE_PROXY_VOCS_DEFAULT_SDP,
                                       strlen(OV_ICE_PROXY_VOCS_DEFAULT_SDP));
    testrun(sdp);
    testrun(!ov_ice_proxy_vocs_update_answer(NULL, "x", sdp));
    testrun(!ov_ice_proxy_vocs_update_answer(vocs, NULL, sdp));
    testrun(!ov_ice_proxy_vocs_update_answer(vocs, "x", NULL));
    testrun(!ov_ice_proxy_vocs_update_answer(vocs, "unknown", sdp));
    sdp = ov_sdp_session_free(sdp);

    ov_ice_candidate candidate = {0};
    testrun(!ov_ice_proxy_vocs_candidate_in(NULL, "x", 0, &candidate));
    testrun(!ov_ice_proxy_vocs_candidate_in(vocs, NULL, 0, &candidate));
    testrun(!ov_ice_proxy_vocs_candidate_in(vocs, "x", 0, NULL));
    testrun(!ov_ice_proxy_vocs_candidate_in(vocs, "unknown", 0, &candidate));

    testrun(!ov_ice_proxy_vocs_end_of_candidates_in(NULL, "x", 0));
    testrun(!ov_ice_proxy_vocs_end_of_candidates_in(vocs, NULL, 0));
    testrun(!ov_ice_proxy_vocs_end_of_candidates_in(vocs, "unknown", 0));

    ov_mc_loop_data loopdata = {0};
    strcpy(loopdata.name, "loop1");
    strcpy(loopdata.socket.host, "127.0.0.1");
    loopdata.socket.port = 12345;

    testrun(!ov_ice_proxy_vocs_talk(NULL, "x", true, loopdata));
    testrun(!ov_ice_proxy_vocs_talk(vocs, NULL, true, loopdata));
    testrun(!ov_ice_proxy_vocs_talk(vocs, "unknown", true, loopdata));

    ov_mc_loop_data noname = loopdata;
    noname.name[0] = 0;
    testrun(!ov_ice_proxy_vocs_talk(vocs, "unknown", true, noname));

    testrun(NULL == ov_ice_proxy_vocs_free(vocs));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_create_session_internal_socket(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());

    /* no internal socket: the session is dropped in the proxy as well.
     * Its id, of the session of the proxy, was used after the drop to drop
     * it again (heap-use-after-free under ASan). */
    ov_ice_proxy_vocs_config config = test_config(loop);
    config.socket.internal.type = NETWORK_TRANSPORT_TYPE_ERROR;

    ov_ice_proxy_vocs *vocs = ov_ice_proxy_vocs_create(config);
    testrun(vocs);

    ov_ice_proxy_vocs_session_data data = ov_ice_proxy_vocs_create_session(vocs);
    testrun(0 == data.uuid[0]);
    testrun(NULL == data.desc);
    testrun(0 == ov_ice_proxy_vocs_count_sessions(vocs));
    testrun(0 == ov_dict_count(ov_ice_proxy_vocs_cast(vocs)->sessions));

    testrun(NULL == ov_ice_proxy_vocs_free(vocs));

    testrun(!create_session(NULL, "x"));

    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_talk_states(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice_proxy_vocs *vocs = ov_ice_proxy_vocs_create(test_config(loop));
    testrun(vocs);

    ov_ice_proxy_vocs_session_data data = ov_ice_proxy_vocs_create_session(vocs);
    testrun(data.uuid[0]);
    testrun(data.desc);
    testrun(0 != data.ssrc);
    testrun(0 != data.proxy.port);

    ov_mc_loop_data loopdata = {0};
    strcpy(loopdata.name, "loop1");
    strcpy(loopdata.socket.host, "127.0.0.1");
    loopdata.socket.port = 12345;

    Session *session = ov_dict_get(vocs->sessions, data.uuid);
    testrun(session);

    // talk on without host or port
    ov_mc_loop_data d = loopdata;
    d.socket.host[0] = 0;
    testrun(!ov_ice_proxy_vocs_talk(vocs, data.uuid, true, d));
    d = loopdata;
    d.socket.port = 0;
    testrun(!ov_ice_proxy_vocs_talk(vocs, data.uuid, true, d));
    testrun(0 == ov_dict_count(session->talk));

    // off of a loop not talked to changes nothing
    ov_ice_proxy_vocs_talk(vocs, data.uuid, false, loopdata);
    testrun(0 == ov_dict_count(session->talk));

    // on twice replaces the loop
    testrun(ov_ice_proxy_vocs_talk(vocs, data.uuid, true, loopdata));
    loopdata.socket.port = 23456;
    testrun(ov_ice_proxy_vocs_talk(vocs, data.uuid, true, loopdata));
    testrun(1 == ov_dict_count(session->talk));
    ov_mc_loop_data *stored = ov_dict_get(session->talk, "loop1");
    testrun(23456 == stored->socket.port);

    strcpy(loopdata.name, "loop2");
    testrun(ov_ice_proxy_vocs_talk(vocs, data.uuid, true, loopdata));
    testrun(2 == ov_dict_count(session->talk));

    ov_ice_proxy_vocs_session_data_clear(&data);
    testrun(NULL == ov_ice_proxy_vocs_free(vocs));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_stream_io(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice_proxy_vocs *vocs = ov_ice_proxy_vocs_create(test_config(loop));
    testrun(vocs);

    ov_ice_proxy_vocs_session_data data = ov_ice_proxy_vocs_create_session(vocs);
    testrun(data.uuid[0]);

    uint16_t port = 0;
    int s = loop_socket(&port);
    testrun(s > 0);

    ov_mc_loop_data loopdata = {0};
    strcpy(loopdata.name, "loop1");
    strcpy(loopdata.socket.host, "127.0.0.1");
    loopdata.socket.port = port;
    testrun(ov_ice_proxy_vocs_talk(vocs, data.uuid, true, loopdata));

    uint8_t rtp[20] = {0x80, 100, 0, 1};
    for (size_t i = 12; i < sizeof(rtp); i++)
        rtp[i] = i;

    uint8_t in[100] = {0};

    // invalid input is not forwarded
    stream_io(NULL, data.uuid, 0, rtp, sizeof(rtp));
    stream_io(vocs, NULL, 0, rtp, sizeof(rtp));
    stream_io(vocs, data.uuid, 0, NULL, sizeof(rtp));
    stream_io(vocs, data.uuid, 0, rtp, 11);
    stream_io(vocs, data.uuid, 1, rtp, sizeof(rtp));
    stream_io(vocs, "unknown", 0, rtp, sizeof(rtp));

    // RTCP of RFC 5761 neither
    uint8_t rtcp[20] = {0x80, 200};
    stream_io(vocs, data.uuid, 0, rtcp, sizeof(rtcp));

    testrun(-1 == loop_recv(s, in, sizeof(in)));

    // RTP is sent to each loop talked to
    stream_io(vocs, data.uuid, 0, rtp, sizeof(rtp));
    testrun(sizeof(rtp) == loop_recv(s, in, sizeof(in)));
    testrun(0 == memcmp(in, rtp, sizeof(rtp)));
    testrun(-1 == loop_recv(s, in, sizeof(in)));

    // a loop which cannot be addressed is skipped
    Session *session = ov_dict_get(vocs->sessions, data.uuid);
    ov_mc_loop_data *stored = ov_dict_get(session->talk, "loop1");
    strcpy(stored->socket.host, "not an address");
    stream_io(vocs, data.uuid, 0, rtp, sizeof(rtp));
    testrun(-1 == loop_recv(s, in, sizeof(in)));

    struct container_talk container = {.session = session};
    testrun(send_to_loop(NULL, stored, &container));

    // talk off, nothing sent
    testrun(ov_ice_proxy_vocs_talk(vocs, data.uuid, false, loopdata));
    stream_io(vocs, data.uuid, 0, rtp, sizeof(rtp));
    testrun(-1 == loop_recv(s, in, sizeof(in)));

    close(s);
    ov_ice_proxy_vocs_session_data_clear(&data);
    testrun(NULL == ov_ice_proxy_vocs_free(vocs));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_io_internal(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice_proxy_vocs *vocs = ov_ice_proxy_vocs_create(test_config(loop));
    testrun(vocs);

    ov_ice_proxy_vocs_session_data data = ov_ice_proxy_vocs_create_session(vocs);
    testrun(data.uuid[0]);

    Session *session = ov_dict_get(vocs->sessions, data.uuid);
    testrun(session);

    testrun(!io_internal(session->socket, OV_EVENT_IO_IN, NULL));
    testrun(!io_internal(-1, OV_EVENT_IO_IN, session));
    testrun(!io_internal(session->socket, 0, session));

    // closed or errors: kept
    testrun(io_internal(session->socket, OV_EVENT_IO_ERR, session));
    testrun(io_internal(session->socket, OV_EVENT_IO_CLOSE, session));

    // nothing to read (EAGAIN): no error, as for the external socket
    testrun(io_internal(session->socket, OV_EVENT_IO_IN, session));

    // an error of the read (no socket at all) is one
    int nofd = open("/dev/null", O_RDONLY);
    testrun(nofd >= 0);
    close(nofd);
    testrun(!io_internal(nofd, OV_EVENT_IO_IN, session));

    uint16_t port = 0;
    int s = loop_socket(&port);
    testrun(s > 0);

    struct sockaddr_in to = {.sin_family = AF_INET};
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    to.sin_port = htons(session->local.port);

    uint8_t rtp[20] = {0x80, 100, 0, 1};

    struct pollfd pfd = {.fd = session->socket, .events = POLLIN};

    // too short, not RTP, RTP: read and dropped or sent (no peer yet)
    testrun(5 == sendto(s, rtp, 5, 0, (struct sockaddr *)&to, sizeof(to)));
    testrun(1 == poll(&pfd, 1, 100));
    testrun(io_internal(session->socket, OV_EVENT_IO_IN, session));

    uint8_t other[20] = {0x40};
    testrun(20 == sendto(s, other, 20, 0, (struct sockaddr *)&to, sizeof(to)));
    testrun(1 == poll(&pfd, 1, 100));
    testrun(io_internal(session->socket, OV_EVENT_IO_IN, session));

    testrun(20 == sendto(s, rtp, 20, 0, (struct sockaddr *)&to, sizeof(to)));
    testrun(1 == poll(&pfd, 1, 100));
    testrun(io_internal(session->socket, OV_EVENT_IO_IN, session));

    // all read: nothing more (EAGAIN), no error
    testrun(io_internal(session->socket, OV_EVENT_IO_IN, session));

    // larger than the buffer: read and dropped
    uint8_t big[OV_UDP_PAYLOAD_OCTETS + 100] = {0x80, 100, 0, 2};
    testrun(sizeof(big) ==
            (size_t)sendto(s, big, sizeof(big), 0, (struct sockaddr *)&to,
                           sizeof(to)));
    testrun(1 == poll(&pfd, 1, 100));
    testrun(io_internal(session->socket, OV_EVENT_IO_IN, session));
    testrun(io_internal(session->socket, OV_EVENT_IO_IN, session));

    // the cut is told by ov_ice_proxy_recv_datagram
    uint8_t small[20] = {0};
    bool truncated = true;
    struct sockaddr_storage sa = {0};
    testrun(0 > ov_ice_proxy_recv_datagram(session->socket, NULL, 20, &sa,
                                           &truncated));
    testrun(!truncated);
    testrun(0 > ov_ice_proxy_recv_datagram(session->socket, small, 20, &sa,
                                           NULL));
    testrun(sizeof(big) ==
            (size_t)sendto(s, big, sizeof(big), 0, (struct sockaddr *)&to,
                           sizeof(to)));
    testrun(1 == poll(&pfd, 1, 100));
    testrun(20 == ov_ice_proxy_recv_datagram(session->socket, small,
                                             sizeof(small), &sa, &truncated));
    testrun(truncated);
    testrun(0x80 == small[0]);
    testrun(20 == sendto(s, rtp, 20, 0, (struct sockaddr *)&to, sizeof(to)));
    testrun(1 == poll(&pfd, 1, 100));
    testrun(20 == ov_ice_proxy_recv_datagram(session->socket, small,
                                             sizeof(small), NULL, &truncated));
    testrun(!truncated);

    close(s);
    ov_ice_proxy_vocs_session_data_clear(&data);
    testrun(NULL == ov_ice_proxy_vocs_free(vocs));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int send_error = 0;

static ssize_t send_fails(ov_ice_proxy_generic *self, const char *session_id,
                          uint32_t stream_id, uint8_t *buffer, size_t size) {

    UNUSED(self);
    UNUSED(session_id);
    UNUSED(stream_id);
    UNUSED(buffer);
    UNUSED(size);

    if (0 != send_error)
        errno = send_error;

    return -1;
}

/*----------------------------------------------------------------------------*/

int check_audio_not_sent_to_peer(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice_proxy_vocs *vocs = ov_ice_proxy_vocs_create(test_config(loop));
    testrun(vocs);

    ov_ice_proxy_vocs_session_data data = ov_ice_proxy_vocs_create_session(vocs);
    Session *session = ov_dict_get(vocs->sessions, data.uuid);
    testrun(session);

    uint16_t port = 0;
    int s = loop_socket(&port);
    testrun(s > 0);

    struct sockaddr_in to = {.sin_family = AF_INET};
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    to.sin_port = htons(session->local.port);

    uint8_t rtp[20] = {0x80, 100, 0, 1};
    struct pollfd pfd = {.fd = session->socket, .events = POLLIN};

    // not completed: no error, whatever errno was before
    testrun(20 == sendto(s, rtp, 20, 0, (struct sockaddr *)&to, sizeof(to)));
    testrun(1 == poll(&pfd, 1, 10000));
    errno = EPERM;
    testrun(io_internal(session->socket, OV_EVENT_IO_IN, session));
    testrun(0 == vocs->not_sent_peer.logged_usec);
    testrun(0 == vocs->not_sent_peer.failed);

    // logged with the first one, the others are counted
    vocs->proxy->stream.send = send_fails;
    send_error = ENETUNREACH;
    uint64_t logged = 0;

    for (uint64_t i = 0; i < 5; i++) {

        testrun(20 ==
                sendto(s, rtp, 20, 0, (struct sockaddr *)&to, sizeof(to)));
        testrun(1 == poll(&pfd, 1, 10000));
        testrun(io_internal(session->socket, OV_EVENT_IO_IN, session));

        if (0 == i)
            logged = vocs->not_sent_peer.logged_usec;

        testrun(0 != logged);

        // (once in 10 s)
        if (logged == vocs->not_sent_peer.logged_usec)
            testrun(i == vocs->not_sent_peer.failed);
    }

    // the ones to the loops are counted on their own
    testrun(0 == vocs->not_sent.logged_usec);

    close(s);
    ov_ice_proxy_vocs_session_data_clear(&data);
    testrun(NULL == ov_ice_proxy_vocs_free(vocs));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_callbacks(void) {

    memset(&sent, 0, sizeof(sent));
    memset(&reports, 0, sizeof(reports));

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());

    ov_ice_proxy_vocs_config config = test_config(loop);
    config.callback.session_completed = cb_state;
    config.callback.send_candidate = cb_send_candidate;
    config.callback.send_end_of_candidates = cb_send_end_of_candidates;

    ov_ice_proxy_vocs *vocs = ov_ice_proxy_vocs_create(config);
    testrun(vocs);

    // candidates are forwarded
    testrun(!candidates_send(NULL, ov_value_object()));
    testrun(!candidates_send(vocs, NULL));
    testrun(0 == sent.candidates);
    testrun(candidates_send(vocs, ov_value_object()));
    testrun(1 == sent.candidates);

    end_of_candidates_send(NULL, "x");
    end_of_candidates_send(vocs, NULL);
    testrun(0 == sent.end_of_candidates);
    end_of_candidates_send(vocs, "x");
    testrun(1 == sent.end_of_candidates);

    session_state(NULL, "x", OV_ICE_PROXY_GENERIC_COMPLETED);
    session_state(vocs, NULL, OV_ICE_PROXY_GENERIC_COMPLETED);
    testrun(0 == sent.states);
    session_state(vocs, "x", OV_ICE_PROXY_GENERIC_COMPLETED);
    testrun(1 == sent.states);
    testrun(OV_ICE_COMPLETED == sent.last);

    // unknown sessions are not reported dropped
    session_drop(NULL, "x");
    session_drop(vocs, NULL);
    session_drop(vocs, "unknown");
    testrun(1 == sent.states);

    ov_ice_proxy_vocs_session_data data = ov_ice_proxy_vocs_create_session(vocs);
    testrun(data.uuid[0]);

    // the proxy dropped a session: reported failed, gone
    session_drop(vocs, data.uuid);
    testrun(2 == sent.states);
    testrun(OV_ICE_FAILED == sent.last);
    testrun(0 == ov_ice_proxy_vocs_count_sessions(vocs));

    ov_ice_proxy_vocs_session_data_clear(&data);
    testrun(NULL == ov_ice_proxy_vocs_free(vocs));

    // without callbacks
    config = test_config(loop);
    config.callback.session_completed = NULL;
    vocs = ov_ice_proxy_vocs_create(config);
    testrun(vocs);
    testrun(!candidates_send(vocs, ov_value_object()));
    end_of_candidates_send(vocs, "x");
    session_state(vocs, "x", OV_ICE_PROXY_GENERIC_COMPLETED);
    data = ov_ice_proxy_vocs_create_session(vocs);
    session_drop(vocs, data.uuid);
    testrun(0 == ov_ice_proxy_vocs_count_sessions(vocs));
    ov_ice_proxy_vocs_session_data_clear(&data);
    testrun(NULL == ov_ice_proxy_vocs_free(vocs));

    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_internal_wildcard_rejected(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_ice_proxy_vocs_config config = test_config(loop);
    snprintf(config.socket.internal.host, sizeof(config.socket.internal.host),
             "0.0.0.0");
    testrun(NULL == ov_ice_proxy_vocs_create(config));

    snprintf(config.socket.internal.host, sizeof(config.socket.internal.host),
             "::");
    testrun(NULL == ov_ice_proxy_vocs_create(config));

    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#ifdef __linux__

static bool ip(const char *command) { return 0 == system(command); }

#define IP_DUMMY(name, net)                                                    \
    "ip link add " name " type dummy && ip addr add " net ".1/24 dev " name    \
    " && ip link set " name " up multicast on"

#define IP_NETWORK                                                             \
    "ip link set lo up && " IP_DUMMY("dummy0", "10.99.0") " && "               \
    IP_DUMMY("dummy1", "10.98.0") " && ip route add default dev dummy0"

#define NETRUN(x)                                                              \
    do {                                                                       \
        if (!(x)) {                                                            \
            fprintf(stderr, "%s:%i failed: %s\n", __func__, __LINE__, #x);     \
            return 1;                                                          \
        }                                                                      \
    } while (0)

/* Member of the group at the interface with this address only */
static int join_group(const char *address,
                      const ov_socket_configuration *group) {

    struct ip_mreq request = {0};
    struct sockaddr_in sa = {.sin_family = AF_INET,
                             .sin_port = htons(group->port)};

    inet_pton(AF_INET, group->host, &sa.sin_addr);
    request.imr_multiaddr = sa.sin_addr;
    inet_pton(AF_INET, address, &request.imr_interface);

    const int on = 1;
    const int off = 0;

    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);

    if ((-1 < fd) &&
        ((0 != setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on))) ||
         (0 != setsockopt(fd, IPPROTO_IP, IP_MULTICAST_ALL, &off,
                          sizeof(off))) ||
         (0 != bind(fd, (const struct sockaddr *)&sa, sizeof(sa))) ||
         (0 != setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &request,
                          sizeof(request))))) {
        close(fd);
        fd = -1;
    }

    return fd;
}

/*----------------------------------------------------------------------------*/

/* @returns the port of the sender, 0: nothing received */
static uint16_t received_from(int member) {

    uint8_t buffer[30] = {0};
    struct sockaddr_in from = {0};
    socklen_t length = sizeof(from);
    struct pollfd in = {.fd = member, .events = POLLIN};

    if ((1 != poll(&in, 1, 100)) ||
        (20 != recvfrom(member, buffer, sizeof(buffer), 0,
                        (struct sockaddr *)&from, &length)))
        return 0;

    return ntohs(from.sin_port);
}

/*----------------------------------------------------------------------------*/

static int groups_of_the_network(void) {

    uint8_t rtp[20] = {0x80, 100, 0, 1};

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    NETRUN(loop);

    ov_mc_loop_data to = {
        .name = "loop1",
        .socket = {.type = UDP, .host = "239.1.2.3", .port = 12345}};

    int member = join_group("10.99.0.1", &to.socket);
    int member1 = join_group("10.98.0.1", &to.socket);
    NETRUN((-1 < member) && (-1 < member1));

    for (size_t i = 0; i < 2; i++) {

        // of the example configuration: internal at 127.0.0.1
        ov_ice_proxy_vocs_config config = test_config(loop);
        config.multiplexing = (0 == i);

        ov_ice_proxy_vocs *vocs = ov_ice_proxy_vocs_create(config);
        NETRUN(vocs);

        ov_ice_proxy_vocs_session_data data[2] = {
            ov_ice_proxy_vocs_create_session(vocs),
            ov_ice_proxy_vocs_create_session(vocs)};

        uint16_t port[2] = {0};

        NETRUN(ov_mc_socket_set_interface(NULL));

        for (size_t k = 0; k < 2; k++) {

            NETRUN(ov_ice_proxy_vocs_talk(vocs, data[k].uuid, true, to));
            stream_io(vocs, data[k].uuid, 0, rtp, sizeof(rtp));
            port[k] = received_from(member);
            NETRUN(0 != port[k]);
            NETRUN(0 == received_from(member1));

            // the mix is received at the internal address as before
            NETRUN(0 == strcmp("127.0.0.1", data[k].proxy.host));
        }

        // talkers with the same SSRC are told apart by it
        NETRUN(port[0] != port[1]);

        // no route, then another one
        NETRUN(ip("ip route del default"));
        stream_io(vocs, data[0].uuid, 0, rtp, sizeof(rtp));
        NETRUN(0 != vocs->not_sent.logged_usec);
        NETRUN(0 == received_from(member));
        NETRUN(ip("ip route add default dev dummy1"));
        stream_io(vocs, data[0].uuid, 0, rtp, sizeof(rtp));
        NETRUN(0 != received_from(member1));
        NETRUN(ip("ip route replace default dev dummy0"));

        ov_ice_proxy_vocs_session_data_clear(&data[0]);
        ov_ice_proxy_vocs_session_data_clear(&data[1]);
        NETRUN(!ov_ice_proxy_vocs_free(vocs));
    }

    close(member);
    close(member1);
    ov_event_loop_free(loop);
    return 0;
}

#endif /* __linux__ */

/*----------------------------------------------------------------------------*/

/* The socket at the internal address sent to the groups as well: from a
 * loopback address, the one of the example, nobody on the network got it. */
int check_groups_of_the_network(void) {

#ifdef __linux__

    fflush(NULL);
    pid_t pid = fork();
    testrun(-1 != pid);

    if (0 == pid) {

        if ((0 != geteuid()) || (0 != unshare(CLONE_NEWNET)) ||
            !ip("{ " IP_NETWORK "; } 2>/dev/null"))
            _exit(77);

        int result = groups_of_the_network();
        fflush(NULL);
        _exit(result);
    }

    int status = -1;
    testrun(pid == waitpid(pid, &status, 0));
    testrun(WIFEXITED(status));

    if (77 == WEXITSTATUS(status)) {
        fprintf(stdout, "no network of its own (not root?): skipped\n");
        return testrun_log_success();
    }

    testrun(0 == WEXITSTATUS(status));
#endif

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
    testrun_test(test_case);
    testrun_test(test_default_sdp);
    testrun_test(test_drop_session);
    testrun_test(test_drop_sessions);
    testrun_test(test_session_timeout);
    testrun_test(test_ov_ice_proxy_vocs_talk);
    testrun_test(test_ov_ice_proxy_vocs_create_invalid);
    testrun_test(test_ov_ice_proxy_vocs_socket_is_bound_to_wildcard);
    testrun_test(test_ov_ice_proxy_vocs_create_dynamic);
    testrun_test(test_ov_ice_proxy_vocs_config_from_value);
    testrun_test(test_ov_ice_proxy_vocs_invalid_args);
    testrun_test(test_ov_ice_proxy_vocs_create_session_internal_socket);
    testrun_test(test_ov_ice_proxy_vocs_talk_states);
    testrun_test(test_ov_ice_proxy_vocs_stream_io);
    testrun_test(check_groups_of_the_network);
    testrun_test(test_ov_ice_proxy_vocs_io_internal);
    testrun_test(check_audio_not_sent_to_peer);
    testrun_test(test_ov_ice_proxy_vocs_callbacks);
    testrun_test(test_ov_ice_proxy_vocs_internal_wildcard_rejected);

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
