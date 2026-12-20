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
        @file           ov_ice_proxy_dynamic_test.c
        @author         Markus

        @date           2024-07-29


        ------------------------------------------------------------------------
*/
#include "ov_ice_proxy_dynamic.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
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

typedef struct {

    int drops;
    int states;
    int io;
    int candidates;
    int end_of_candidates;
    ov_ice_proxy_generic_state state;
    char last[100];

} Events;

static Events events = {0};

/*----------------------------------------------------------------------------*/

static void cb_drop(void *userdata, const char *uuid) {

    UNUSED(userdata);
    events.drops++;
    snprintf(events.last, sizeof(events.last), "%s", uuid);
}

/*----------------------------------------------------------------------------*/

static void cb_state(void *userdata, const char *uuid,
                     ov_ice_proxy_generic_state state) {

    UNUSED(userdata);
    events.states++;
    events.state = state;
    snprintf(events.last, sizeof(events.last), "%s", uuid);
}

/*----------------------------------------------------------------------------*/

static void cb_io(void *userdata, const char *session_id, int stream_id,
                  uint8_t *buffer, size_t size) {

    UNUSED(userdata);
    UNUSED(session_id);
    UNUSED(stream_id);
    UNUSED(buffer);
    events.io += (int)size;
}

/*----------------------------------------------------------------------------*/

static bool cb_candidate(void *userdata, ov_value *info) {

    UNUSED(userdata);
    if (info)
        events.candidates++;
    ov_value_free(info);
    return true;
}

/*----------------------------------------------------------------------------*/

static void cb_end_of_candidates(void *userdata, const char *session_id) {

    UNUSED(userdata);
    UNUSED(session_id);
    events.end_of_candidates++;
}

/*----------------------------------------------------------------------------*/

static ov_ice_proxy_generic_config test_config(ov_event_loop *loop) {

    ov_ice_proxy_generic_config c = {0};
    c.loop = loop;
    c.external =
        (ov_socket_configuration){.host = "127.0.0.1", .type = UDP, .port = 0};
    strcpy(c.config.dtls.cert, OV_TEST_CERT);
    strcpy(c.config.dtls.key, OV_TEST_CERT_KEY);
    return c;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_dynamic_create(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    // no external host
    ov_ice_proxy_generic_config c = test_config(loop);
    c.external.host[0] = 0;
    testrun(!ov_ice_proxy_dynamic_create(c));

    // no loop: the core is not created
    c = test_config(NULL);
    testrun(!ov_ice_proxy_dynamic_create(c));

    // a STUN server without port is refused
    c = test_config(loop);
    strcpy(c.dynamic.stun.server.host, "127.0.0.1");
    testrun(!ov_ice_proxy_dynamic_create(c));

    // a TURN server without credentials is refused
    c = test_config(loop);
    strcpy(c.dynamic.turn.server.host, "127.0.0.1");
    c.dynamic.turn.server.port = 3478;
    testrun(!ov_ice_proxy_dynamic_create(c));

    // all set
    c = test_config(loop);
    c.dynamic.ports.min = 40000;
    c.dynamic.ports.max = 40100;
    strcpy(c.dynamic.stun.server.host, "127.0.0.1");
    c.dynamic.stun.server.port = 3478;
    strcpy(c.dynamic.turn.server.host, "127.0.0.1");
    c.dynamic.turn.server.port = 3478;
    strcpy(c.dynamic.turn.username, "user");
    strcpy(c.dynamic.turn.password, "pass");

    ov_ice_proxy_generic *proxy = ov_ice_proxy_dynamic_create(c);
    testrun(proxy);
    testrun(ov_ice_proxy_generic_cast(proxy) == proxy);
    testrun(as_ice_proxy_dynamic(proxy) == (ov_ice_proxy_dynamic *)proxy);
    testrun(OV_ICE_PROXY_DYNAMIC_MAGIC_BYTES == proxy->type);
    testrun(!ov_ice_proxy_generic_free(proxy));

    testrun(!ov_ice_proxy_dynamic_free(NULL));

    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_dynamic_functions(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_ice_proxy_generic *proxy = ov_ice_proxy_dynamic_create(test_config(loop));
    testrun(proxy);

    // something else than a dynamic proxy
    ov_ice_proxy_generic other = {.magic_bytes = OV_ICE_PROXY_GENERIC_MAGIC_BYTES,
                                  .type = 0x1234};
    testrun(!as_ice_proxy_dynamic(NULL));
    testrun(!as_ice_proxy_dynamic(&other));
    testrun(&other == proxy_free(&other));

    ov_sdp_session *sdp = ov_sdp_parse(TEST_SDP, strlen(TEST_SDP));
    testrun(sdp);

    uint8_t buffer[100] = {0};
    ov_ice_candidate candidate = {0};

    testrun(!proxy_session_create(NULL, sdp));
    testrun(!proxy_session_create(&other, sdp));
    testrun(!proxy_session_create(proxy, NULL));

    testrun(!proxy_session_drop(NULL, "x"));
    testrun(!proxy_session_drop(proxy, NULL));

    testrun(!proxy_session_update(NULL, "x", sdp));
    testrun(!proxy_session_update(proxy, NULL, sdp));
    testrun(!proxy_session_update(proxy, "x", NULL));
    testrun(!proxy_session_update(proxy, "unknown", sdp));

    testrun(!proxy_stream_candidate_in(NULL, "x", 0, &candidate));
    testrun(!proxy_stream_candidate_in(proxy, NULL, 0, &candidate));
    testrun(!proxy_stream_candidate_in(proxy, "x", 0, NULL));
    testrun(!proxy_stream_candidate_in(proxy, "unknown", 0, &candidate));

    testrun(!proxy_stream_end_of_candidates_in(NULL, "x", 0));
    testrun(!proxy_stream_end_of_candidates_in(proxy, NULL, 0));
    testrun(!proxy_stream_end_of_candidates_in(proxy, "unknown", 0));

    testrun(0 == proxy_stream_get_ssrc(NULL, "x", 0));
    testrun(0 == proxy_stream_get_ssrc(proxy, NULL, 0));
    testrun(0 == proxy_stream_get_ssrc(proxy, "unknown", 0));

    testrun(-1 == proxy_stream_send(NULL, "x", 0, buffer, 10));
    testrun(-1 == proxy_stream_send(proxy, NULL, 0, buffer, 10));
    testrun(-1 == proxy_stream_send(proxy, "x", 0, NULL, 10));
    testrun(-1 == proxy_stream_send(proxy, "x", 0, buffer, 0));
    testrun(0 >= proxy_stream_send(proxy, "unknown", 0, buffer, 10));

    // a session of the core, through the generic interface
    const char *id = ov_ice_proxy_generic_create_session(proxy, sdp);
    testrun(id);

    char session[100] = {0};
    snprintf(session, sizeof(session), "%s", id);

    testrun(0 != ov_ice_proxy_generic_stream_get_ssrc(proxy, session, 0));
    testrun(ov_ice_proxy_generic_stream_end_of_candidates_in(proxy, session, 0));
    testrun(!ov_ice_proxy_generic_stream_end_of_candidates_in(proxy, session,
                                                              5));
    testrun(ov_ice_proxy_generic_drop_session(proxy, session));
    testrun(0 == ov_ice_proxy_generic_stream_get_ssrc(proxy, session, 0));

    sdp = ov_sdp_session_free(sdp);
    testrun(!ov_ice_proxy_generic_free(proxy));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_dynamic_core_callbacks(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_ice_proxy_generic *proxy = ov_ice_proxy_dynamic_create(test_config(loop));
    testrun(proxy);

    ov_ice_proxy_generic other = {.magic_bytes = OV_ICE_PROXY_GENERIC_MAGIC_BYTES,
                                  .type = 0x1234};

    uint8_t buffer[10] = {0};
    ov_ice_candidate candidate = {0};
    memset(&events, 0, sizeof(events));

    // without callbacks of the user nothing happens, nothing leaks
    core_cb_session_drop(proxy, "s1");
    core_cb_session_state(proxy, "s1", OV_ICE_COMPLETED);
    core_cb_stream_io(proxy, "s1", 0, buffer, sizeof(buffer));
    testrun(core_cb_candidates_new(proxy, "s1", "ufrag", 0, candidate));
    testrun(core_cb_end_of_candidates(proxy, "s1", 0));

    // invalid input is ignored
    core_cb_session_drop(NULL, "s1");
    core_cb_session_drop(&other, "s1");
    core_cb_session_drop(proxy, NULL);
    core_cb_session_state(NULL, "s1", OV_ICE_COMPLETED);
    core_cb_session_state(proxy, NULL, OV_ICE_COMPLETED);
    core_cb_stream_io(NULL, "s1", 0, buffer, sizeof(buffer));
    core_cb_stream_io(proxy, NULL, 0, buffer, sizeof(buffer));
    testrun(core_cb_candidates_new(NULL, "s1", "u", 0, candidate));
    testrun(core_cb_candidates_new(proxy, NULL, "u", 0, candidate));
    testrun(core_cb_end_of_candidates(NULL, "s1", 0));
    testrun(core_cb_end_of_candidates(proxy, NULL, 0));

    testrun(0 == events.drops);
    testrun(0 == events.states);

    proxy->config.callbacks.session.drop = cb_drop;
    proxy->config.callbacks.session.state = cb_state;
    proxy->config.callbacks.stream.io = cb_io;
    proxy->config.callbacks.candidate.send = cb_candidate;
    proxy->config.callbacks.candidate.end_of_candidates = cb_end_of_candidates;

    core_cb_session_drop(proxy, "s1");
    testrun(1 == events.drops);
    testrun(0 == strcmp("s1", events.last));

    core_cb_session_state(proxy, "s2", OV_ICE_COMPLETED);
    testrun(1 == events.states);
    testrun(0 == strcmp("s2", events.last));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == events.state);

    core_cb_session_state(proxy, "s2", OV_ICE_FAILED);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == events.state);

    core_cb_stream_io(proxy, "s1", 0, buffer, sizeof(buffer));
    testrun(10 == events.io);

    // the core trickles candidates with their string
    char string[] = "1 1 UDP 2130706431 127.0.0.1 5000 typ host";
    candidate.string = string;
    testrun(core_cb_candidates_new(proxy, "s1", "ufrag", 0, candidate));
    testrun(1 == events.candidates);

    testrun(core_cb_end_of_candidates(proxy, "s1", 0));
    testrun(1 == events.end_of_candidates);

    testrun(!ov_ice_proxy_generic_free(proxy));
    loop = ov_event_loop_free(loop);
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
    testrun_test(test_ov_ice_proxy_dynamic_create);
    testrun_test(test_ov_ice_proxy_dynamic_functions);
    testrun_test(test_ov_ice_proxy_dynamic_core_callbacks);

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
