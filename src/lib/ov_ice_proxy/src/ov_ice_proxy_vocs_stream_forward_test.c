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
        @file           ov_ice_proxy_vocs_stream_forward_test.c
        @author         Markus

        @date           2024-05-08


        ------------------------------------------------------------------------
*/
#include "ov_ice_proxy_vocs_stream_forward.c"
#include <ov_test/testrun.h>

static ov_value *resmgr_example_response(void) {

    char *str = "{"
                "\"uuid\": \"afd4ede6-e0a1-11eb-90f4-533d5ed30e37\","
                "\"request\": {"
                "\"parameter\": {"
                "\"media\": {"
                "\"port\": 21001,"
                "\"host\": \"127.0.0.1\","
                "\"type\": \"UDP\""
                "},"
                "\"msid\": 23,"
                "\"stream_parameters\": {"
                "\"codec\": {"
                "\"law\": \"ulaw\","
                "\"sample_rate_hz\": 48000,"
                "\"codec\": \"opus\""
                "}"
                "},"
                "\"name\": \"USER_NAME\""
                "},"
                "\"uuid\": \"afd4ede6-e0a1-11eb-90f4-533d5ed30e37\","
                "\"protocol\": 1,"
                "\"event\": \"acquire_user\","
                "\"type\": \"unicast\""
                "},"
                "\"response\": {"
                "\"media\": {"
                "\"port\": 38737,"
                "\"host\": \"10.61.11.225\","
                "\"type\": \"UDP\""
                "},"
                "\"msid\": 32000"
                "},"
                "\"event\": \"acquire_user\""
                "}";

    return ov_value_json_parse(str, strlen(str), ov_value_config_default(), NULL);
}
/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_ice_proxy_vocs_stream_forward_data_from_resmgr_response(void) {

    ov_value *in = resmgr_example_response();
    testrun(in);

    ov_ice_proxy_vocs_stream_forward_data data =
        ov_ice_proxy_vocs_stream_forward_data_from_resmgr_response(in);

    testrun(1 == data.id);
    testrun(32000 == data.ssrc);
    testrun(38737 == data.socket.port);
    testrun(UDP == data.socket.type);
    testrun(0 == strcmp(data.socket.host, "10.61.11.225"));

    ov_value *val = ov_value_api_get_response(in);
    data = (ov_ice_proxy_vocs_stream_forward_data){0};
    data = ov_ice_proxy_vocs_stream_forward_data_from_resmgr_response(val);

    testrun(1 == data.id);
    testrun(32000 == data.ssrc);
    testrun(38737 == data.socket.port);
    testrun(UDP == data.socket.type);
    testrun(0 == strcmp(data.socket.host, "10.61.11.225"));

    in = ov_value_free(in);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_stream_forward_data_to_value(void) {

    ov_value *out = ov_ice_proxy_vocs_stream_forward_data_to_value(
        (ov_ice_proxy_vocs_stream_forward_data){0});

    testrun(!out);

    /* set min valid input */
    out = ov_ice_proxy_vocs_stream_forward_data_to_value((
        ov_ice_proxy_vocs_stream_forward_data){
        .socket.host = "127.0.0.1", .socket.port = 1234, .socket.type = UDP});

    testrun(out);

    testrun(3 == ov_value_object_count(out));
    testrun(0 == ov_value_get_number(ov_value_object_get(out, OV_KEY_ID)));
    testrun(0 == ov_value_get_number(ov_value_object_get(out, OV_KEY_SSRC)));
    testrun(1234 == ov_value_get_number(
                        ov_value_pointer_get(out, "/" OV_KEY_SOCKET "/" OV_KEY_PORT)));
    testrun(0 ==
            strcasecmp("UDP", ov_value_get_string(ov_value_pointer_get(
                                  out, "/" OV_KEY_SOCKET "/" OV_KEY_TYPE))));
    testrun(0 == strcasecmp("127.0.0.1",
                            ov_value_get_string(ov_value_pointer_get(
                                out, "/" OV_KEY_SOCKET "/" OV_KEY_HOST))));
    out = ov_value_free(out);

    out = ov_ice_proxy_vocs_stream_forward_data_to_value(
        (ov_ice_proxy_vocs_stream_forward_data){.id = 123,
                                                .ssrc = 456,
                                                .socket.host = "127.0.0.1",
                                                .socket.port = 1234,
                                                .socket.type = UDP});

    testrun(out);

    testrun(3 == ov_value_object_count(out));
    testrun(123 == ov_value_get_number(ov_value_object_get(out, OV_KEY_ID)));
    testrun(456 == ov_value_get_number(ov_value_object_get(out, OV_KEY_SSRC)));
    testrun(1234 == ov_value_get_number(
                        ov_value_pointer_get(out, "/" OV_KEY_SOCKET "/" OV_KEY_PORT)));
    testrun(0 ==
            strcasecmp("UDP", ov_value_get_string(ov_value_pointer_get(
                                  out, "/" OV_KEY_SOCKET "/" OV_KEY_TYPE))));
    testrun(0 == strcasecmp("127.0.0.1",
                            ov_value_get_string(ov_value_pointer_get(
                                out, "/" OV_KEY_SOCKET "/" OV_KEY_HOST))));
    out = ov_value_free(out);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_stream_forward_data_from_value(void) {

    ov_value *in = ov_ice_proxy_vocs_stream_forward_data_to_value(
        (ov_ice_proxy_vocs_stream_forward_data){.id = 123,
                                                .ssrc = 456,
                                                .socket.host = "127.0.0.1",
                                                .socket.port = 1234,
                                                .socket.type = UDP});

    testrun(in);

    ov_ice_proxy_vocs_stream_forward_data out =
        ov_ice_proxy_vocs_stream_forward_data_from_value(in);

    in = ov_value_free(in);
    testrun(out.id == 123);
    testrun(out.ssrc == 456);
    testrun(out.socket.type == UDP);
    testrun(out.socket.port == 1234);
    testrun(0 == strcmp("127.0.0.1", out.socket.host));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_stream_forward_data_invalid_input(void) {

    ov_ice_proxy_vocs_stream_forward_data data =
        ov_ice_proxy_vocs_stream_forward_data_from_resmgr_response(NULL);
    testrun(0 == data.id);
    testrun(0 == data.ssrc);

    data = ov_ice_proxy_vocs_stream_forward_data_from_value(NULL);
    testrun(0 == data.id);
    testrun(0 == data.socket.host[0]);

    // numbers which are no uint32 are 0
    ov_value *in = ov_value_json_decode(
        "{\"id\":-1,\"ssrc\":5000000000,\"socket\":"
        "{\"host\":\"127.0.0.1\",\"port\":1,\"type\":\"UDP\"}}");
    testrun(in);
    data = ov_ice_proxy_vocs_stream_forward_data_from_value(in);
    in = ov_value_free(in);
    testrun(0 == data.id);
    testrun(0 == data.ssrc);
    testrun(1 == data.socket.port);

    in = ov_value_json_decode("{\"id\":\"1\",\"ssrc\":[1]}");
    testrun(in);
    data = ov_ice_proxy_vocs_stream_forward_data_from_value(in);
    in = ov_value_free(in);
    testrun(0 == data.id);
    testrun(0 == data.ssrc);

    // a response without msid
    in = ov_value_json_decode(
        "{\"response\":{\"media\":{\"host\":\"127.0.0.1\",\"port\":2,"
        "\"type\":\"UDP\"}}}");
    testrun(in);
    data = ov_ice_proxy_vocs_stream_forward_data_from_resmgr_response(in);
    in = ov_value_free(in);
    testrun(1 == data.id);
    testrun(0 == data.ssrc);
    testrun(2 == data.socket.port);
    testrun(!ov_ice_proxy_vocs_stream_forward_data_check_valid(&data));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_stream_forward_data_check_valid(void) {

    ov_ice_proxy_vocs_stream_forward_data data = {
        .ssrc = 1,
        .socket = {.host = "127.0.0.1", .port = 1234, .type = UDP}};

    testrun(!ov_ice_proxy_vocs_stream_forward_data_check_valid(NULL));
    testrun(ov_ice_proxy_vocs_stream_forward_data_check_valid(&data));

    ov_ice_proxy_vocs_stream_forward_data d = data;
    d.ssrc = 0;
    testrun(!ov_ice_proxy_vocs_stream_forward_data_check_valid(&d));

    d = data;
    d.socket.host[0] = 0;
    testrun(!ov_ice_proxy_vocs_stream_forward_data_check_valid(&d));

    d = data;
    d.socket.port = 0;
    testrun(!ov_ice_proxy_vocs_stream_forward_data_check_valid(&d));

    d = data;
    d.socket.type = NETWORK_TRANSPORT_TYPE_ERROR;
    testrun(!ov_ice_proxy_vocs_stream_forward_data_check_valid(&d));

    d = data;
    d.socket.type = NETWORK_TRANSPORT_TYPE_OOB;
    testrun(!ov_ice_proxy_vocs_stream_forward_data_check_valid(&d));

    d = data;
    d.socket.type = TCP;
    testrun(ov_ice_proxy_vocs_stream_forward_data_check_valid(&d));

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
    testrun_test(
        test_ov_ice_proxy_vocs_stream_forward_data_from_resmgr_response);
    testrun_test(test_ov_ice_proxy_vocs_stream_forward_data_to_value);
    testrun_test(test_ov_ice_proxy_vocs_stream_forward_data_from_value);
    testrun_test(test_ov_ice_proxy_vocs_stream_forward_data_invalid_input);
    testrun_test(test_ov_ice_proxy_vocs_stream_forward_data_check_valid);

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