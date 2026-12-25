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
        @file           ov_ice_proxy_generic_test.c
        @author         Markus

        @date           2024-07-26


        ------------------------------------------------------------------------
*/
#include "ov_ice_proxy_generic.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

/* A proxy of its own type, counting what the generic interface called */

typedef struct {

    ov_ice_proxy_generic public;
    int calls;
    const char *session;
    uint32_t stream;
    size_t size;

} Fake;

static Fake *fake(ov_ice_proxy_generic *self) { return (Fake *)self; }

static ov_ice_proxy_generic *fake_free(ov_ice_proxy_generic *self) {
    fake(self)->calls++;
    return NULL;
}

static const char *fake_create(ov_ice_proxy_generic *self,
                               ov_sdp_session *sdp) {
    UNUSED(sdp);
    fake(self)->calls++;
    return "session";
}

static bool fake_drop(ov_ice_proxy_generic *self, const char *id) {
    fake(self)->calls++;
    fake(self)->session = id;
    return true;
}

static bool fake_update(ov_ice_proxy_generic *self, const char *id,
                        const ov_sdp_session *sdp) {
    UNUSED(sdp);
    fake(self)->calls++;
    fake(self)->session = id;
    return true;
}

static bool fake_candidate_in(ov_ice_proxy_generic *self, const char *id,
                              uint32_t stream, const ov_ice_candidate *c) {
    UNUSED(c);
    fake(self)->calls++;
    fake(self)->session = id;
    fake(self)->stream = stream;
    return true;
}

static bool fake_end_of_candidates_in(ov_ice_proxy_generic *self,
                                      const char *id, uint32_t stream) {
    fake(self)->calls++;
    fake(self)->session = id;
    fake(self)->stream = stream;
    return true;
}

static uint32_t fake_get_ssrc(ov_ice_proxy_generic *self, const char *id,
                              uint32_t stream) {
    fake(self)->calls++;
    fake(self)->session = id;
    return 1000 + stream;
}

static ssize_t fake_send(ov_ice_proxy_generic *self, const char *id,
                         uint32_t stream, uint8_t *buffer, size_t size) {
    UNUSED(buffer);
    fake(self)->calls++;
    fake(self)->session = id;
    fake(self)->stream = stream;
    fake(self)->size = size;
    return (ssize_t)size;
}

static Fake fake_proxy(void) {

    Fake f = {0};
    f.public.magic_bytes = OV_ICE_PROXY_GENERIC_MAGIC_BYTES;
    f.public.type = 0x4242;
    f.public.free = fake_free;
    f.public.session.create = fake_create;
    f.public.session.drop = fake_drop;
    f.public.session.update = fake_update;
    f.public.stream.candidate_in = fake_candidate_in;
    f.public.stream.end_of_candidates_in = fake_end_of_candidates_in;
    f.public.stream.get_ssrc = fake_get_ssrc;
    f.public.stream.send = fake_send;
    return f;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_generic_cast(void) {

    Fake f = fake_proxy();
    uint16_t other = 0x1234;

    testrun(!ov_ice_proxy_generic_cast(NULL));
    testrun(!ov_ice_proxy_generic_cast(&other));
    testrun(&f.public == ov_ice_proxy_generic_cast(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_generic_free(void) {

    Fake f = fake_proxy();

    testrun(!ov_ice_proxy_generic_free(NULL));

    // not a proxy: returned, not freed
    f.public.magic_bytes = 0;
    testrun(&f.public == ov_ice_proxy_generic_free(&f.public));
    testrun(0 == f.calls);

    f.public.magic_bytes = OV_ICE_PROXY_GENERIC_MAGIC_BYTES;
    testrun(!ov_ice_proxy_generic_free(&f.public));
    testrun(1 == f.calls);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_generic_functions(void) {

    Fake f = fake_proxy();
    ov_ice_proxy_generic *p = &f.public;

    ov_sdp_session *sdp = ov_sdp_session_create();
    testrun(sdp);
    ov_ice_candidate candidate = {0};
    uint8_t buffer[10] = {0};

    // invalid input never reaches the implementation
    testrun(!ov_ice_proxy_generic_create_session(NULL, sdp));
    testrun(!ov_ice_proxy_generic_create_session(p, NULL));
    testrun(!ov_ice_proxy_generic_drop_session(NULL, "s"));
    testrun(!ov_ice_proxy_generic_drop_session(p, NULL));
    testrun(!ov_ice_proxy_generic_update_session(NULL, "s", sdp));
    testrun(!ov_ice_proxy_generic_update_session(p, NULL, sdp));
    testrun(!ov_ice_proxy_generic_update_session(p, "s", NULL));
    testrun(!ov_ice_proxy_generic_stream_candidate_in(NULL, "s", 1, &candidate));
    testrun(!ov_ice_proxy_generic_stream_candidate_in(p, NULL, 1, &candidate));
    testrun(!ov_ice_proxy_generic_stream_candidate_in(p, "s", 1, NULL));
    testrun(!ov_ice_proxy_generic_stream_end_of_candidates_in(NULL, "s", 1));
    testrun(!ov_ice_proxy_generic_stream_end_of_candidates_in(p, NULL, 1));
    testrun(0 == ov_ice_proxy_generic_stream_get_ssrc(NULL, "s", 1));
    testrun(0 == ov_ice_proxy_generic_stream_get_ssrc(p, NULL, 1));
    testrun(0 == ov_ice_proxy_generic_stream_send(NULL, "s", 1, buffer, 10));
    testrun(0 == ov_ice_proxy_generic_stream_send(p, NULL, 1, buffer, 10));
    testrun(0 == ov_ice_proxy_generic_stream_send(p, "s", 1, NULL, 10));
    testrun(0 == ov_ice_proxy_generic_stream_send(p, "s", 1, buffer, 0));
    testrun(0 == f.calls);

    // valid input is passed on
    testrun(0 == strcmp("session",
                        ov_ice_proxy_generic_create_session(p, sdp)));
    testrun(1 == f.calls);

    testrun(ov_ice_proxy_generic_drop_session(p, "a"));
    testrun(0 == strcmp("a", f.session));

    testrun(ov_ice_proxy_generic_update_session(p, "b", sdp));
    testrun(0 == strcmp("b", f.session));

    testrun(ov_ice_proxy_generic_stream_candidate_in(p, "c", 3, &candidate));
    testrun(0 == strcmp("c", f.session));
    testrun(3 == f.stream);

    testrun(ov_ice_proxy_generic_stream_end_of_candidates_in(p, "d", 4));
    testrun(0 == strcmp("d", f.session));
    testrun(4 == f.stream);

    testrun(1005 == ov_ice_proxy_generic_stream_get_ssrc(p, "e", 5));
    testrun(0 == strcmp("e", f.session));

    testrun(7 == ov_ice_proxy_generic_stream_send(p, "f", 6, buffer, 7));
    testrun(0 == strcmp("f", f.session));
    testrun(6 == f.stream);
    testrun(7 == f.size);

    testrun(7 == f.calls);

    sdp = ov_sdp_session_free(sdp);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_value *turn_config(size_t user, size_t pass) {

    char u[1000] = {0};
    char p[1000] = {0};
    memset(u, 'u', user);
    memset(p, 'p', pass);

    char buffer[3000];
    snprintf(buffer, sizeof(buffer),
             "{\"dynamic\":{\"turn\":{\"user\":\"%s\","
             "\"password\":\"%s\"}}}",
             u, p);

    return ov_value_json_decode(buffer);
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_generic_config_from_value(void) {

    ov_value *v = turn_config(5, 6);
    testrun(v);
    ov_ice_proxy_generic_config c = ov_ice_proxy_generic_config_from_value(v);
    testrun(0 == strcmp("uuuuu", c.dynamic.turn.username));
    testrun(0 == strcmp("pppppp", c.dynamic.turn.password));
    v = ov_value_free(v);

    /* strncpy with the size of the buffers: the longest credentials were
     * not terminated */

    v = turn_config(OV_ICE_PROXY_GENERIC_TURN_USERNAME_MAX - 1,
                    OV_ICE_PROXY_GENERIC_TURN_PASSWORD_MAX - 1);
    c = ov_ice_proxy_generic_config_from_value(v);
    testrun(OV_ICE_PROXY_GENERIC_TURN_USERNAME_MAX - 1 ==
            strnlen(c.dynamic.turn.username, sizeof(c.dynamic.turn.username)));
    testrun(OV_ICE_PROXY_GENERIC_TURN_PASSWORD_MAX - 1 ==
            strnlen(c.dynamic.turn.password, sizeof(c.dynamic.turn.password)));
    v = ov_value_free(v);

    v = turn_config(OV_ICE_PROXY_GENERIC_TURN_USERNAME_MAX,
                    OV_ICE_PROXY_GENERIC_TURN_PASSWORD_MAX + 100);
    c = ov_ice_proxy_generic_config_from_value(v);
    testrun(0 == c.dynamic.turn.username[0]);
    testrun(0 == c.dynamic.turn.password[0]);
    v = ov_value_free(v);

    // UDP only, whatever is asked for
    v = ov_value_json_decode("{\"dynamic\":{\"turn\":{\"server\":{\"host\":"
                             "\"10.0.0.2\",\"port\":3479,\"type\":\"TLS\"}}}}");
    testrun(v);
    c = ov_ice_proxy_generic_config_from_value(v);
    testrun(UDP == c.dynamic.turn.server.type);
    testrun(0 == strcmp("10.0.0.2", c.dynamic.turn.server.host));
    testrun(0 == c.dynamic.stun.server.host[0]);
    v = ov_value_free(v);

    // empty or no input: all 0
    c = ov_ice_proxy_generic_config_from_value(NULL);
    testrun(0 == c.external.host[0]);
    testrun(0 == c.dynamic.ports.min);
    testrun(0 == c.config.dtls.cert[0]);

    // everything, below "proxy"
    v = ov_value_json_decode(
        "{\"proxy\":{"
        "\"external\":{\"host\":\"127.0.0.1\",\"port\":1234,"
        "\"type\":\"UDP\"},"
        "\"dynamic\":{"
        "\"stun\":{\"server\":{\"host\":\"10.0.0.1\",\"port\":3478,"
        "\"type\":\"UDP\"}},"
        "\"turn\":{\"server\":{\"host\":\"10.0.0.2\",\"port\":3479,"
        "\"type\":\"UDP\"},\"user\":\"u\",\"password\":\"p\"},"
        "\"port\":{\"min\":40000,\"max\":40100}},"
        "\"ssl\":{\"certificate\":\"" OV_TEST_CERT "\","
        "\"key\":\"" OV_TEST_CERT_KEY "\"},"
        "\"limits\":{\"transaction lifetime (usec)\":1000,"
        "\"deny_private_candidates\":true,"
        "\"allow_plain_stun\":true},"
        "\"timeouts\":{\"connectivity pace (usec)\":2000,"
        "\"keepalive pace (usec)\":4000,"
        "\"session\":3000}}}");
    testrun(v);
    c = ov_ice_proxy_generic_config_from_value(v);
    v = ov_value_free(v);

    testrun(0 == strcmp("127.0.0.1", c.external.host));
    testrun(1234 == c.external.port);
    testrun(0 == strcmp("10.0.0.1", c.dynamic.stun.server.host));
    testrun(3478 == c.dynamic.stun.server.port);
    testrun(0 == strcmp("10.0.0.2", c.dynamic.turn.server.host));
    testrun(3479 == c.dynamic.turn.server.port);
    testrun(0 == strcmp("u", c.dynamic.turn.username));
    testrun(0 == strcmp("p", c.dynamic.turn.password));
    testrun(40000 == c.dynamic.ports.min);
    testrun(40100 == c.dynamic.ports.max);
    testrun(0 == strcmp(OV_TEST_CERT, c.config.dtls.cert));
    testrun(0 == strcmp(OV_TEST_CERT_KEY, c.config.dtls.key));
    testrun(1000 == c.config.limits.transaction_lifetime_usecs);
    testrun(c.config.limits.deny_private_candidates);
    testrun(c.config.limits.allow_plain_stun);
    testrun(2000 == c.config.timeouts.stun.connectivity_pace_usecs);
    testrun(3000 == c.config.timeouts.stun.session_timeout_usecs);
    testrun(4000 == c.config.timeouts.stun.keepalive_usecs);

    // numbers out of range, negative, of another type are 0
    v = ov_value_json_decode(
        "{\"dynamic\":{\"port\":{\"min\":-1,\"max\":70000}},"
        "\"limits\":{\"transaction lifetime (usec)\":\"1000\"},"
        "\"timeouts\":{\"connectivity pace (usec)\":-5,"
        "\"session\":1e300}}");
    testrun(v);
    c = ov_ice_proxy_generic_config_from_value(v);
    v = ov_value_free(v);

    testrun(0 == c.dynamic.ports.min);
    testrun(0 == c.dynamic.ports.max);
    testrun(0 == c.config.limits.transaction_lifetime_usecs);
    testrun(!c.config.limits.deny_private_candidates);
    testrun(!c.config.limits.allow_plain_stun);
    testrun(0 == c.config.timeouts.stun.connectivity_pace_usecs);
    testrun(0 == c.config.timeouts.stun.keepalive_usecs);
    testrun(0 == c.config.timeouts.stun.session_timeout_usecs);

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
    testrun_test(test_ov_ice_proxy_generic_cast);
    testrun_test(test_ov_ice_proxy_generic_free);
    testrun_test(test_ov_ice_proxy_generic_functions);
    testrun_test(test_ov_ice_proxy_generic_config_from_value);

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
