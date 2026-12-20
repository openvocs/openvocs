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
        @file           ov_ice_proxy_vocs_session_data_test.c
        @author         Markus

        @date           2024-05-08


        ------------------------------------------------------------------------
*/
#include "ov_ice_proxy_vocs_session_data.c"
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

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_session_data_clear(void) {

    ov_ice_proxy_vocs_session_data data = {0};
    ov_ice_proxy_vocs_session_data empty = {0};

    data = ov_ice_proxy_vocs_session_data_clear(NULL);
    testrun(0 == memcmp(&data, &empty, sizeof(data)));

    // without description
    data.ssrc = 1;
    data = ov_ice_proxy_vocs_session_data_clear(&data);
    testrun(0 == memcmp(&data, &empty, sizeof(data)));

    // the description is freed
    data.ssrc = 1;
    data.desc = ov_sdp_parse(TEST_SDP, strlen(TEST_SDP));
    testrun(data.desc);
    data = ov_ice_proxy_vocs_session_data_clear(&data);
    testrun(0 == memcmp(&data, &empty, sizeof(data)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_session_data_description_to_value(void) {

    ov_ice_proxy_vocs_session_data data = {0};

    testrun(!ov_ice_proxy_vocs_session_data_description_to_value(NULL));
    testrun(!ov_ice_proxy_vocs_session_data_description_to_value(&data));

    data.desc = ov_sdp_parse(TEST_SDP, strlen(TEST_SDP));
    testrun(data.desc);

    ov_value *out = ov_ice_proxy_vocs_session_data_description_to_value(&data);
    testrun(out);
    testrun(ov_value_is_string(out));

    // the SDP as string
    const char *string = ov_value_get_string(out);
    ov_sdp_session *back = ov_sdp_parse(string, strlen(string));
    testrun(back);
    testrun(back->description);
    testrun(0 == strcmp("audio", back->description->media.name));
    testrun(1 == ov_node_count(back->description->media.formats));
    back = ov_sdp_session_free(back);

    out = ov_value_free(out);
    data = ov_ice_proxy_vocs_session_data_clear(&data);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_session_data_to_value(void) {

    testrun(!ov_ice_proxy_vocs_session_data_to_value(NULL));
    testrun(!stream_create_proxy_data(NULL));

    ov_ice_proxy_vocs_session_data data = {.ssrc = 12345};
    strcpy(data.proxy.host, "127.0.0.1");
    data.proxy.port = 4000;

    ov_value *out = ov_ice_proxy_vocs_session_data_to_value(&data);
    testrun(out);
    testrun(1 == ov_value_array_count(out));

    ov_ice_proxy_vocs_stream_forward_data fwd =
        ov_ice_proxy_vocs_stream_forward_data_from_value(
            ov_value_array_get(out, 0));

    testrun(12345 == fwd.ssrc);
    testrun(4000 == fwd.socket.port);
    testrun(UDP == fwd.socket.type);
    testrun(0 == strcmp("127.0.0.1", fwd.socket.host));
    testrun(ov_ice_proxy_vocs_stream_forward_data_check_valid(&fwd));

    out = ov_value_free(out);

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
    testrun_test(test_ov_ice_proxy_vocs_session_data_clear);
    testrun_test(test_ov_ice_proxy_vocs_session_data_description_to_value);
    testrun_test(test_ov_ice_proxy_vocs_session_data_to_value);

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
