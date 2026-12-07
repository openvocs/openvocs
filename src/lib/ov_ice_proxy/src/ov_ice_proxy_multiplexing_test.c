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
        @file           ov_ice_proxy_multiplexing_test.c
        @author         Markus

        @date           2024-07-26


        ------------------------------------------------------------------------
*/
#include "ov_ice_proxy_multiplexing.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

static Session *create_test_session(ov_ice_proxy *proxy) {
    Session *session = calloc(1, sizeof(Session));
    if (!session)
        return NULL;

    session->proxy = proxy;
    session->timer.session_timeout = OV_TIMER_INVALID;
    session->timer.connectivity = OV_TIMER_INVALID;
    ov_id_fill_with_uuid(session->uuid);
    char *key = ov_string_dup(session->uuid);
    if (!key || !ov_dict_set(proxy->sessions, key, session, NULL)) {
        free(key);
        free(session);
        return NULL;
    }

    return session;
}

static int test_session_teardown_removes_stream_lookup(void) {
    ov_ice_proxy proxy = {0};
    proxy.public.magic_bytes = OV_ICE_PROXY_GENERIC_MAGIC_BYTES;
    proxy.public.type = OV_ICE_PROXY_MAGIC_BYTES;
    ov_dict_config config = ov_dict_string_key_config(255);
    proxy.streams = ov_dict_create(config);
    config.value.data_function.free = session_free;
    proxy.sessions = ov_dict_create(config);
    testrun(proxy.streams && proxy.sessions);

    Session *dropped = create_test_session(&proxy);
    Session *expired = create_test_session(&proxy);
    testrun(dropped && expired);
    Stream *dropped_stream = stream_create(dropped, 0);
    Stream *expired_stream = stream_create(expired, 0);
    testrun(dropped_stream && expired_stream);
    ov_id dropped_ufrag = {0};
    ov_id expired_ufrag = {0};
    memcpy(dropped_ufrag, dropped_stream->uuid, sizeof(dropped_ufrag));
    memcpy(expired_ufrag, expired_stream->uuid, sizeof(expired_ufrag));
    testrun(dropped_stream == get_stream_by_ufrag(
                                 &proxy, dropped_ufrag, strlen(dropped_ufrag)));
    testrun(expired_stream == get_stream_by_ufrag(
                                 &proxy, expired_ufrag, strlen(expired_ufrag)));

    testrun(ov_ice_proxy_session_drop(&proxy.public, dropped->uuid));
    testrun(NULL == get_stream_by_ufrag(&proxy, dropped_ufrag,
                                       strlen(dropped_ufrag)));
    testrun(expired_stream == get_stream_by_ufrag(
                                 &proxy, expired_ufrag, strlen(expired_ufrag)));

    testrun(timeout_session(0, expired));
    testrun(NULL == get_stream_by_ufrag(&proxy, expired_ufrag,
                                       strlen(expired_ufrag)));
    testrun(NULL == ov_dict_free(proxy.sessions));
    testrun(NULL == ov_dict_free(proxy.streams));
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

int all_tests() {

    testrun_init();
    testrun_test(test_session_teardown_removes_stream_lookup);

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
