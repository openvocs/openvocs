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
        @file           ov_ice_server_test.c
        @author         Markus

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#include "ov_ice_server.c"
#include <ov_test/testrun.h>

int test_ov_ice_server_type(void) {

    testrun(0 == strcmp(OV_ICE_STRING_STUN,
                        ov_ice_server_type_to_string(OV_ICE_STUN_SERVER)));
    testrun(0 == strcmp(OV_ICE_STRING_TURN,
                        ov_ice_server_type_to_string(OV_ICE_TURN_SERVER)));
    testrun(NULL == ov_ice_server_type_to_string((ov_ice_server_type)9));

    testrun(OV_ICE_TURN_SERVER ==
            ov_ice_server_type_from_string(OV_ICE_STRING_TURN));
    testrun(OV_ICE_STUN_SERVER ==
            ov_ice_server_type_from_string(OV_ICE_STRING_STUN));
    testrun(OV_ICE_STUN_SERVER == ov_ice_server_type_from_string(NULL));
    testrun(OV_ICE_STUN_SERVER == ov_ice_server_type_from_string("other"));

    // all of the name: a TURN server needs credentials, a typo is none
    char buffer[100] = {0};
    snprintf(buffer, sizeof(buffer), "%sx", OV_ICE_STRING_TURN);
    testrun(OV_ICE_STUN_SERVER == ov_ice_server_type_from_string(buffer));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_server_config_json(void) {

    testrun(NULL == ov_ice_server_config_to_value(NULL));

    ov_ice_server config = {
        .type = OV_ICE_TURN_SERVER,
        .socket = {.type = UDP, .host = "192.168.1.2", .port = 3478}};

    strcpy(config.auth.user, "user");
    strcpy(config.auth.pass, "secret");

    ov_value *json = ov_ice_server_config_to_value(&config);
    testrun(json);

    ov_ice_server out = ov_ice_server_config_from_value(json);
    testrun(OV_ICE_TURN_SERVER == out.type);
    testrun(UDP == out.socket.type);
    testrun(3478 == out.socket.port);
    testrun(0 == strcmp("192.168.1.2", out.socket.host));
    testrun(0 == strcmp("user", out.auth.user));
    testrun(0 == strcmp("secret", out.auth.pass));

    // below "server" as well
    ov_value *outer = ov_value_object();
    testrun(ov_value_object_set(outer, OV_KEY_SERVER, json));

    out = ov_ice_server_config_from_value(outer);
    testrun(OV_ICE_TURN_SERVER == out.type);
    testrun(0 == strcmp("user", out.auth.user));

    /* Credentials which are longer than their field: they were copied
     * without a terminator, and read behind the field afterwards */

    char *big = calloc(1, 2000);
    testrun(big);

    memset(big, 'a', OV_ICE_STUN_USER_MAX - 1);
    testrun(ov_value_object_set(json, OV_KEY_USER, ov_value_string(big)));
    out = ov_ice_server_config_from_value(json);
    testrun(OV_ICE_STUN_USER_MAX - 1 == strlen(out.auth.user));
    testrun(0 == strcmp("secret", out.auth.pass));

    memset(big, 'a', OV_ICE_STUN_USER_MAX);
    testrun(ov_value_object_set(json, OV_KEY_USER, ov_value_string(big)));
    out = ov_ice_server_config_from_value(json);
    testrun(0 == out.auth.user[0]);
    testrun(0 == out.auth.pass[0]);
    testrun(0 == out.socket.host[0]);

    testrun(ov_value_object_set(json, OV_KEY_USER, ov_value_string("user")));
    memset(big, 'a', 1999);
    testrun(ov_value_object_set(json, OV_KEY_PASSWORD, ov_value_string(big)));
    out = ov_ice_server_config_from_value(json);
    testrun(0 == out.auth.user[0]);
    testrun(0 == out.auth.pass[0]);

    free(big);

    out = ov_ice_server_config_from_value(NULL);
    testrun(OV_ICE_STUN_SERVER == out.type);
    testrun(0 == out.socket.host[0]);

    outer = ov_value_free(outer);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_server_create(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_ice_server *server = ov_ice_server_create(loop);
    testrun(server);
    testrun(ov_ice_server_cast(server));
    testrun(server->loop == loop);
    testrun(OV_TIMER_INVALID == server->timer.keepalive);

    testrun(NULL == ov_ice_server_cast(NULL));

    ov_node other = {.type = 1};
    testrun(NULL == ov_ice_server_cast(&other));
    testrun(&other == ov_ice_server_free(&other));

    testrun(NULL == ov_ice_server_free(server));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool server_test_timer(uint32_t id, void *data) {

    UNUSED(id);
    int *called = data;
    *called += 1;
    return true;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_server_stun(void) {

    /* A STUN server has no credentials: none are written, none are read */

    ov_ice_server config = {
        .type = OV_ICE_STUN_SERVER,
        .socket = {.type = UDP, .host = "192.0.2.1", .port = 3478}};

    ov_value *json = ov_ice_server_config_to_value(&config);
    testrun(json);

    testrun(0 == strcmp(OV_ICE_STRING_STUN,
                        ov_value_get_string(
                            ov_value_object_get(json, OV_KEY_TYPE))));
    testrun(ov_value_object_get(json, OV_KEY_SOCKET));
    testrun(NULL == ov_value_object_get(json, OV_KEY_USER));
    testrun(NULL == ov_value_object_get(json, OV_KEY_PASSWORD));

    ov_ice_server out = ov_ice_server_config_from_value(json);
    testrun(OV_ICE_STUN_SERVER == out.type);
    testrun(3478 == out.socket.port);
    testrun(0 == strcmp("192.0.2.1", out.socket.host));
    testrun(0 == out.auth.user[0]);
    testrun(0 == out.auth.pass[0]);

    json = ov_value_free(json);

    // a user without password is written as it is
    config.type = OV_ICE_TURN_SERVER;
    strcpy(config.auth.user, "user");

    json = ov_ice_server_config_to_value(&config);
    testrun(json);
    testrun(0 == strcmp(OV_ICE_STRING_TURN,
                        ov_value_get_string(
                            ov_value_object_get(json, OV_KEY_TYPE))));
    testrun(0 == strcmp("user", ov_value_get_string(
                                    ov_value_object_get(json, OV_KEY_USER))));
    testrun(NULL == ov_value_object_get(json, OV_KEY_PASSWORD));

    out = ov_ice_server_config_from_value(json);
    testrun(OV_ICE_TURN_SERVER == out.type);
    testrun(0 == strcmp("user", out.auth.user));
    testrun(0 == out.auth.pass[0]);

    json = ov_value_free(json);

    // nothing of a server in there
    json = ov_value_object();
    out = ov_ice_server_config_from_value(json);
    testrun(OV_ICE_STUN_SERVER == out.type);
    testrun(0 == out.socket.host[0]);
    testrun(0 == out.socket.port);
    json = ov_value_free(json);

    /* A server which is freed: its keepalive is not called any longer */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    int called = 0;

    ov_ice_server *server = ov_ice_server_create(loop);
    testrun(server);

    server->timer.keepalive =
        loop->timer.set(loop, 5 * 1000, &called, server_test_timer);
    testrun(OV_TIMER_INVALID != server->timer.keepalive);

    testrun(NULL == ov_ice_server_free(server));

    loop->run(loop, 20 * 1000);
    testrun(0 == called);

    testrun(NULL == ov_event_loop_free(loop));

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
    testrun_test(test_ov_ice_server_type);
    testrun_test(test_ov_ice_server_config_json);
    testrun_test(test_ov_ice_server_create);
    testrun_test(test_ov_ice_server_stun);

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
