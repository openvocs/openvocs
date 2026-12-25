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
        @file           ov_ice_proxy_vocs_msg_test.c
        @author         Markus

        @date           2024-05-08


        ------------------------------------------------------------------------
*/
#include "ov_ice_proxy_vocs_msg.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_ice_proxy_vocs_msg_create_session(void) {

    ov_value *msg = NULL;

    msg = ov_ice_proxy_vocs_msg_create_session();
    testrun(ov_value_api_event_is(msg, OV_KEY_ICE_SESSION_CREATE));
    testrun(ov_value_pointer_get(msg, "/" OV_KEY_UUID));

    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_msg_session_failed(void) {

    ov_value *msg = NULL;

    testrun(!ov_ice_proxy_vocs_msg_session_failed(NULL));

    msg = ov_ice_proxy_vocs_msg_session_failed("1");
    testrun(ov_value_api_event_is(msg, OV_KEY_ICE_SESSION_FAILED));
    testrun(ov_value_pointer_get(msg, "/" OV_KEY_UUID));
    testrun(0 ==
            strcmp("1", ov_value_get_string(ov_value_pointer_get(
                            msg, "/" OV_KEY_PARAMETER "/" OV_KEY_SESSION))));

    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_msg_drop_session(void) {

    ov_value *msg = NULL;

    testrun(!ov_ice_proxy_vocs_msg_drop_session(NULL));

    msg = ov_ice_proxy_vocs_msg_drop_session("1");
    testrun(ov_value_api_event_is(msg, OV_KEY_ICE_SESSION_DROP));
    testrun(ov_value_pointer_get(msg, "/" OV_KEY_UUID));
    testrun(0 ==
            strcmp("1", ov_value_get_string(ov_value_pointer_get(
                            msg, "/" OV_KEY_PARAMETER "/" OV_KEY_SESSION))));

    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_value *msg_client_request(void) {

    ov_value *out = ov_value_api_message_create(
        OV_VALUE_API_MEDIA, NULL, ov_ice_proxy_vocs_API_VERSION);
    return out;
}

/*----------------------------------------------------------------------------*/

static ov_value *msg_session_response(void) {

    ov_value *out = ov_value_api_message_create(
        OV_KEY_ICE_SESSION_CREATE, NULL, ov_ice_proxy_vocs_API_VERSION);
    ov_value *par = ov_value_api_set_parameter(out);
    ov_value *val = ov_value_string("sdp");
    ov_value_object_set(par, OV_KEY_SDP, val);

    ov_value_api_set_type(par, ov_media_type_to_string(OV_MEDIA_OFFER));

    ov_value *response = ov_value_api_create_success_response(out);
    out = ov_value_free(out);
    ov_value *res = ov_value_api_get_response(response);

    val = ov_value_string("sdp");
    ov_value_object_set(res, OV_KEY_SDP, val);

    val = ov_value_string("1");
    ov_value_object_set(res, OV_KEY_SESSION, val);

    ov_value_api_set_type(res, ov_media_type_to_string(OV_MEDIA_OFFER));

    return response;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_msg_client_response_from_ice_session_create(void) {

    ov_value *msg = NULL;

    ov_value *client_request = msg_client_request();
    ov_value *session_response = msg_session_response();

    testrun(!ov_ice_proxy_vocs_msg_client_response_from_ice_session_create(
        NULL, NULL));
    testrun(!ov_ice_proxy_vocs_msg_client_response_from_ice_session_create(
        client_request, NULL));
    testrun(!ov_ice_proxy_vocs_msg_client_response_from_ice_session_create(
        NULL, session_response));

    msg = ov_ice_proxy_vocs_msg_client_response_from_ice_session_create(
        client_request, session_response);

    testrun(ov_value_api_event_is(msg, OV_VALUE_API_MEDIA));
    testrun(ov_value_pointer_get(msg, "/" OV_KEY_UUID));
    testrun(0 ==
            strcmp("1", ov_value_get_string(ov_value_pointer_get(
                            msg, "/" OV_KEY_RESPONSE "/" OV_KEY_SESSION))));
    testrun(0 == strcmp("sdp", ov_value_get_string(ov_value_pointer_get(
                                   msg, "/" OV_KEY_RESPONSE "/" OV_KEY_SDP))));
    testrun(0 == strcmp("offer",
                        ov_value_get_string(ov_value_pointer_get(msg, "/" OV_KEY_RESPONSE
                                                            "/" OV_KEY_TYPE))));

    msg = ov_value_free(msg);

    // the inputs leaked
    client_request = ov_value_free(client_request);
    session_response = ov_value_free(session_response);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_msg_register(void) {

    ov_value *msg = NULL;

    testrun(!ov_ice_proxy_vocs_msg_register(NULL));

    msg = ov_ice_proxy_vocs_msg_register("1");
    testrun(ov_value_api_event_is(msg, OV_VALUE_API_REGISTER));
    testrun(ov_value_pointer_get(msg, "/" OV_KEY_UUID));
    testrun(0 == strcmp("1", ov_value_get_string(ov_value_pointer_get(
                                 msg, "/" OV_KEY_PARAMETER "/" OV_KEY_UUID))));
    testrun(OV_APP_PROTOCOL_SAME == ov_app_protocol_check(msg, "x", 1));

    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_msg_get_session_id(void) {

    ov_value *msg = ov_value_api_message_create("event", NULL, 0);
    ov_value *par = ov_value_api_set_parameter(msg);
    ov_value *val = ov_value_string("1");
    ov_value_object_set(par, OV_KEY_SESSION, val);

    const char *id = ov_ice_proxy_vocs_msg_get_session_id(msg);
    testrun(id);
    testrun(0 == strcmp(id, "1"));

    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_msg_get_response_session_id(void) {

    ov_value *msg = ov_value_api_message_create("event", NULL, 0);
    ov_value *par = ov_value_api_set_parameter(msg);
    ov_value *val = ov_value_string("1");
    ov_value_object_set(par, OV_KEY_SESSION, val);
    ov_value *res = ov_value_object();
    ov_value_object_set(msg, OV_KEY_RESPONSE, res);
    val = ov_value_string("2");
    ov_value_object_set(res, OV_KEY_SESSION, val);

    const char *id = ov_ice_proxy_vocs_msg_get_response_session_id(msg);
    testrun(id);
    testrun(0 == strcmp(id, "2"));

    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_msg_forward_stream(void) {

    ov_value *msg = ov_ice_proxy_vocs_msg_forward_stream(
        "1", (ov_ice_proxy_vocs_stream_forward_data){.id = 2,
                                                     .ssrc = 3,
                                                     .socket.type = UDP,
                                                     .socket.host = "127.0.0.1",
                                                     .socket.port = 12345});

    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_ICE_SESSION_FORWARD_STREAM));

    const char *id = ov_ice_proxy_vocs_msg_get_session_id(msg);
    testrun(id);
    testrun(0 == strcmp(id, "1"));

    ov_value *par = ov_value_api_get_parameter(msg);
    testrun(ov_value_object_get(par, OV_KEY_STREAM));

    testrun(2 == ov_value_get_number(
                     ov_value_pointer_get(par, "/" OV_KEY_STREAM "/" OV_KEY_ID)));
    testrun(3 == ov_value_get_number(
                     ov_value_pointer_get(par, "/" OV_KEY_STREAM "/" OV_KEY_SSRC)));
    testrun(12345 ==
            ov_value_get_number(ov_value_pointer_get(
                par, "/" OV_KEY_STREAM "/" OV_KEY_SOCKET "/" OV_KEY_PORT)));
    testrun(0 == strcmp("127.0.0.1",
                        ov_value_get_string(ov_value_pointer_get(par, "/" OV_KEY_STREAM
                                                            "/" OV_KEY_SOCKET
                                                            "/" OV_KEY_HOST))));

    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_msg_candidate(void) {

    ov_ice_candidate_info info = (ov_ice_candidate_info){
        .candidate = "924991635 1 udp 2122260223 129.247.221.83 37842 typ host",
        .SDPMlineIndex = 1,
        .SDPMid = 0,
        .ufrag = "username"};

    ov_value *msg = ov_ice_proxy_vocs_msg_candidate("1", &info);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_ICE_STRING_CANDIDATE));

    const char *id = ov_ice_proxy_vocs_msg_get_session_id(msg);
    testrun(id);
    testrun(0 == strcmp(id, "1"));

    testrun(ov_value_pointer_get(msg, "/" OV_KEY_PARAMETER "/" OV_ICE_STRING_SDP_MID));
    testrun(ov_value_pointer_get(msg,
                        "/" OV_KEY_PARAMETER "/" OV_ICE_STRING_SDP_MLINEINDEX));
    testrun(ov_value_pointer_get(msg, "/" OV_KEY_PARAMETER "/" OV_ICE_STRING_UFRAG));
    testrun(ov_value_pointer_get(msg, "/" OV_KEY_PARAMETER "/" OV_ICE_STRING_CANDIDATE));

    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_msg_end_of_candidates(void) {

    ov_value *msg = ov_ice_proxy_vocs_msg_end_of_candidates("1");
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_ICE_STRING_END_OF_CANDIDATES));

    const char *id = ov_ice_proxy_vocs_msg_get_session_id(msg);
    testrun(id);
    testrun(0 == strcmp(id, "1"));

    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_msg_media(void) {

    ov_value *msg =
        ov_ice_proxy_vocs_msg_media("1", OV_MEDIA_OFFER, "sdp");
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_MEDIA));

    const char *id = ov_ice_proxy_vocs_msg_get_session_id(msg);
    testrun(id);
    testrun(0 == strcmp(id, "1"));

    testrun(ov_value_pointer_get(msg, "/" OV_KEY_PARAMETER "/" OV_KEY_TYPE));
    testrun(ov_value_pointer_get(msg, "/" OV_KEY_PARAMETER "/" OV_KEY_SDP));

    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_msg_session_completed(void) {

    ov_value *msg =
        ov_ice_proxy_vocs_msg_session_completed("1", OV_ICE_COMPLETED);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_ICE_SESSION_COMPLETED));

    const char *id = ov_ice_proxy_vocs_msg_get_session_id(msg);
    testrun(id);
    testrun(0 == strcmp(id, "1"));

    testrun(ov_value_pointer_get(msg, "/" OV_KEY_PARAMETER "/" OV_KEY_STATE));

    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static const char *param_string(const ov_value *msg, const char *key) {

    return ov_value_get_string(
        ov_value_object_get(ov_value_api_get_parameter(msg), key));
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_msg_create_session_with_sdp(void) {

    testrun(!ov_ice_proxy_vocs_msg_create_session_with_sdp(NULL, NULL));
    testrun(!ov_ice_proxy_vocs_msg_create_session_with_sdp("1", NULL));
    testrun(!ov_ice_proxy_vocs_msg_create_session_with_sdp(NULL, "sdp"));

    ov_value *msg = ov_ice_proxy_vocs_msg_create_session_with_sdp("1", "sdp");
    testrun(ov_value_api_event_is(msg, OV_KEY_ICE_SESSION_CREATE));
    testrun(0 == strcmp("1", ov_value_api_get_uuid(msg)));
    testrun(ov_ice_proxy_vocs_API_VERSION == ov_value_api_get_version(msg));
    testrun(0 == strcmp("sdp", param_string(msg, OV_KEY_SDP)));
    testrun(OV_MEDIA_OFFER == ov_media_type_from_string(ov_value_api_get_type(
                                  ov_value_api_get_parameter(msg))));
    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_msg_client_response_invalid(void) {

    ov_value *request = msg_client_request();
    ov_value *response = msg_session_response();
    ov_value *res = ov_value_api_get_response(response);

    // not an offer
    testrun(ov_value_api_set_type(res, ov_media_type_to_string(OV_MEDIA_ANSWER)));
    testrun(!ov_ice_proxy_vocs_msg_client_response_from_ice_session_create(
        request, response));

    // no sdp
    testrun(ov_value_api_set_type(res, ov_media_type_to_string(OV_MEDIA_OFFER)));
    ov_value *sdp = ov_value_object_remove(res, OV_KEY_SDP);
    testrun(sdp);
    testrun(!ov_ice_proxy_vocs_msg_client_response_from_ice_session_create(
        request, response));

    // no session
    testrun(ov_value_object_set(res, OV_KEY_SDP, sdp));
    ov_value *session = ov_value_object_remove(res, OV_KEY_SESSION);
    testrun(session);
    testrun(!ov_ice_proxy_vocs_msg_client_response_from_ice_session_create(
        request, response));
    testrun(ov_value_object_set(res, OV_KEY_SESSION, session));

    // complete again
    ov_value *msg = ov_ice_proxy_vocs_msg_client_response_from_ice_session_create(
        request, response);
    testrun(msg);
    msg = ov_value_free(msg);

    // no response at all
    ov_value *noresponse = ov_value_api_message_create("x", NULL, 0);
    testrun(!ov_ice_proxy_vocs_msg_client_response_from_ice_session_create(
        request, noresponse));
    noresponse = ov_value_free(noresponse);

    // an error response
    ov_value *error = ov_value_api_create_error_response(request, 1, "error");
    testrun(error);
    testrun(!ov_ice_proxy_vocs_msg_client_response_from_ice_session_create(
        request, error));
    error = ov_value_free(error);

    request = ov_value_free(request);
    response = ov_value_free(response);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_msg_get_ids_invalid(void) {

    testrun(!ov_ice_proxy_vocs_msg_get_session_id(NULL));
    testrun(!ov_ice_proxy_vocs_msg_get_response_session_id(NULL));

    ov_value *msg = ov_value_api_message_create("event", NULL, 0);
    testrun(!ov_ice_proxy_vocs_msg_get_session_id(msg));
    testrun(!ov_ice_proxy_vocs_msg_get_response_session_id(msg));
    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_msg_forward_stream_invalid(void) {

    ov_ice_proxy_vocs_stream_forward_data data =
        (ov_ice_proxy_vocs_stream_forward_data){.id = 2,
                                                .ssrc = 3,
                                                .socket.type = UDP,
                                                .socket.host = "127.0.0.1",
                                                .socket.port = 12345};

    ov_ice_proxy_vocs_stream_forward_data d = data;
    d.socket.host[0] = 0;
    testrun(!ov_ice_proxy_vocs_msg_forward_stream("1", d));

    d = data;
    d.socket.port = 0;
    testrun(!ov_ice_proxy_vocs_msg_forward_stream("1", d));

    d = data;
    d.ssrc = 0;
    testrun(!ov_ice_proxy_vocs_msg_forward_stream("1", d));

    // without session
    ov_value *msg = ov_ice_proxy_vocs_msg_forward_stream(NULL, data);
    testrun(msg);
    testrun(!ov_ice_proxy_vocs_msg_get_session_id(msg));
    testrun(ov_value_pointer_get(msg, "/" OV_KEY_PARAMETER "/" OV_KEY_STREAM));
    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_msg_candidate_invalid(void) {

    ov_ice_candidate_info info = (ov_ice_candidate_info){
        .candidate = "924991635 1 udp 2122260223 129.247.221.83 37842 typ host",
        .SDPMlineIndex = 1,
        .SDPMid = 2,
        .ufrag = "username"};

    testrun(!ov_ice_proxy_vocs_msg_candidate("1", NULL));

    ov_ice_candidate_info i = info;
    i.ufrag = NULL;
    testrun(!ov_ice_proxy_vocs_msg_candidate("1", &i));

    i = info;
    i.candidate = NULL;
    testrun(!ov_ice_proxy_vocs_msg_candidate("1", &i));

    ov_value *msg = ov_ice_proxy_vocs_msg_candidate(NULL, &info);
    testrun(msg);
    testrun(!ov_ice_proxy_vocs_msg_get_session_id(msg));
    testrun(0 == strcmp("username", param_string(msg, OV_ICE_STRING_UFRAG)));
    testrun(2 == ov_value_get_number(ov_value_pointer_get(
                     msg, "/" OV_KEY_PARAMETER "/" OV_ICE_STRING_SDP_MID)));
    testrun(1 == ov_value_get_number(ov_value_pointer_get(
                     msg, "/" OV_KEY_PARAMETER "/" OV_ICE_STRING_SDP_MLINEINDEX)));
    msg = ov_value_free(msg);

    msg = ov_ice_proxy_vocs_msg_end_of_candidates(NULL);
    testrun(ov_value_api_event_is(msg, OV_ICE_STRING_END_OF_CANDIDATES));
    testrun(!ov_ice_proxy_vocs_msg_get_session_id(msg));
    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_msg_media_invalid(void) {

    testrun(!ov_ice_proxy_vocs_msg_media("1", OV_MEDIA_OFFER, NULL));
    testrun(!ov_ice_proxy_vocs_msg_media("1", OV_MEDIA_REQUEST, "sdp"));
    testrun(!ov_ice_proxy_vocs_msg_media("1", OV_MEDIA_ERROR, "sdp"));

    ov_value *msg = ov_ice_proxy_vocs_msg_media(NULL, OV_MEDIA_ANSWER, "sdp");
    testrun(msg);
    testrun(!ov_ice_proxy_vocs_msg_get_session_id(msg));
    testrun(0 == strcmp("answer", param_string(msg, OV_KEY_TYPE)));
    testrun(0 == strcmp("sdp", param_string(msg, OV_KEY_SDP)));
    msg = ov_value_free(msg);

    testrun(!ov_ice_proxy_vocs_msg_session_completed(NULL, OV_ICE_COMPLETED));
    msg = ov_ice_proxy_vocs_msg_session_completed("1", OV_ICE_FAILED);
    testrun(0 == strcmp(ov_ice_state_to_string(OV_ICE_FAILED),
                        param_string(msg, OV_KEY_STATE)));
    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_msg_update_session(void) {

    testrun(!ov_ice_proxy_vocs_msg_update_session(NULL, "s", OV_MEDIA_ANSWER,
                                                  "sdp"));
    testrun(
        !ov_ice_proxy_vocs_msg_update_session("1", "s", OV_MEDIA_ANSWER, NULL));

    // no valid type: whatever is sent, it is no media type
    ov_value *invalid =
        ov_ice_proxy_vocs_msg_update_session("1", "s", OV_MEDIA_ERROR, "sdp");
    testrun(OV_MEDIA_ERROR == ov_media_type_from_string(
                                  param_string(invalid, OV_KEY_TYPE)));
    invalid = ov_value_free(invalid);

    // without session: an empty session string
    ov_value *msg =
        ov_ice_proxy_vocs_msg_update_session("1", NULL, OV_MEDIA_ANSWER, "sdp");
    testrun(msg);
    testrun(0 == strcmp("", ov_ice_proxy_vocs_msg_get_session_id(msg)));
    msg = ov_value_free(msg);

    msg =
        ov_ice_proxy_vocs_msg_update_session("1", "s", OV_MEDIA_ANSWER, "sdp");
    testrun(ov_value_api_event_is(msg, OV_KEY_ICE_SESSION_UPDATE));
    testrun(0 == strcmp("1", ov_value_api_get_uuid(msg)));
    testrun(0 == strcmp("s", ov_ice_proxy_vocs_msg_get_session_id(msg)));
    testrun(0 == strcmp("sdp", param_string(msg, OV_KEY_SDP)));
    testrun(0 == strcmp("answer", param_string(msg, OV_KEY_TYPE)));
    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_msg_talk(void) {

    ov_mc_loop_data data = {
        .socket = {.host = "224.0.0.1", .port = 12345, .type = UDP},
        .name = "loop",
        .volume = 50};

    testrun(!ov_ice_proxy_vocs_msg_talk(NULL, "s", true, data));
    testrun(!ov_ice_proxy_vocs_msg_talk("1", NULL, true, data));

    ov_mc_loop_data d = data;
    d.socket.host[0] = 0;
    testrun(!ov_ice_proxy_vocs_msg_talk("1", "s", true, d));

    d = data;
    d.name[0] = 0;
    testrun(!ov_ice_proxy_vocs_msg_talk("1", "s", true, d));

    ov_value *msg = ov_ice_proxy_vocs_msg_talk("1", "s", true, data);
    testrun(ov_value_api_event_is(msg, OV_KEY_TALK));
    testrun(0 == strcmp("s", ov_ice_proxy_vocs_msg_get_session_id(msg)));
    testrun(ov_value_is_true(
        ov_value_pointer_get(msg, "/" OV_KEY_PARAMETER "/" OV_KEY_ON)));
    testrun(0 == strcmp("loop", ov_value_get_string(ov_value_pointer_get(
                                    msg, "/" OV_KEY_PARAMETER "/" OV_KEY_LOOP
                                         "/" OV_KEY_NAME))));
    msg = ov_value_free(msg);

    msg = ov_ice_proxy_vocs_msg_talk("1", "s", false, data);
    testrun(ov_value_is_false(
        ov_value_pointer_get(msg, "/" OV_KEY_PARAMETER "/" OV_KEY_ON)));
    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_msg_session_state(void) {

    testrun(!ov_ice_proxy_vocs_msg_session_state(NULL));

    ov_value *msg = ov_ice_proxy_vocs_msg_session_state("s");
    testrun(ov_value_api_event_is(msg, OV_KEY_ICE_SESSION_STATE));
    testrun(0 == strcmp("s", ov_ice_proxy_vocs_msg_get_session_id(msg)));
    msg = ov_value_free(msg);

    testrun(!api_message_create(NULL));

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
    testrun_test(test_ov_ice_proxy_vocs_msg_create_session);
    testrun_test(test_ov_ice_proxy_vocs_msg_session_failed);
    testrun_test(test_ov_ice_proxy_vocs_msg_drop_session);
    testrun_test(
        test_ov_ice_proxy_vocs_msg_client_response_from_ice_session_create);
    testrun_test(test_ov_ice_proxy_vocs_msg_register);
    testrun_test(test_ov_ice_proxy_vocs_msg_get_session_id);
    testrun_test(test_ov_ice_proxy_vocs_msg_get_response_session_id);
    testrun_test(test_ov_ice_proxy_vocs_msg_forward_stream);
    testrun_test(test_ov_ice_proxy_vocs_msg_candidate);
    testrun_test(test_ov_ice_proxy_vocs_msg_end_of_candidates);
    testrun_test(test_ov_ice_proxy_vocs_msg_media);
    testrun_test(test_ov_ice_proxy_vocs_msg_session_completed);
    testrun_test(test_ov_ice_proxy_vocs_msg_create_session_with_sdp);
    testrun_test(test_ov_ice_proxy_vocs_msg_client_response_invalid);
    testrun_test(test_ov_ice_proxy_vocs_msg_get_ids_invalid);
    testrun_test(test_ov_ice_proxy_vocs_msg_forward_stream_invalid);
    testrun_test(test_ov_ice_proxy_vocs_msg_candidate_invalid);
    testrun_test(test_ov_ice_proxy_vocs_msg_media_invalid);
    testrun_test(test_ov_ice_proxy_vocs_msg_update_session);
    testrun_test(test_ov_ice_proxy_vocs_msg_talk);
    testrun_test(test_ov_ice_proxy_vocs_msg_session_state);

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