/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_mc_loop_data_test.c
        @author         Markus

        @date           2022-11-10


        ------------------------------------------------------------------------
*/
#include "ov_mc_loop_data.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_mc_loop_data_from_value(void) {

    ov_value *val =
        ov_mc_loop_data_to_value((ov_mc_loop_data){.socket.host = "229.0.0.1",
                                                  .socket.port = 12345,
                                                  .socket.type = UDP,
                                                  .name = "loop1",
                                                  .volume = 50});

    testrun(val);

    ov_mc_loop_data data = ov_mc_loop_data_from_value(val);
    testrun(0 == strcmp("229.0.0.1", data.socket.host));
    testrun(12345 == data.socket.port);
    testrun(UDP == data.socket.type);
    testrun(0 == strcmp("loop1", data.name));
    testrun(50 == data.volume);

    val = ov_value_free(val);

    // no input

    data = ov_mc_loop_data_from_value(NULL);
    testrun(0 == data.name[0]);
    testrun(0 == data.socket.host[0]);

    // longest name: 254 characters and the terminator

    char name[OV_MC_LOOP_NAME_MAX + 50] = {0};
    char str[1000] = {0};

    memset(name, 'A', OV_MC_LOOP_NAME_MAX - 1);

    snprintf(str, sizeof(str),
             "{\"name\":\"%s\",\"volume\":50,"
             "\"socket\":{\"host\":\"229.0.0.1\",\"port\":1,"
             "\"type\":\"UDP\"}}",
             name);

    val = ov_value_json_parse(str, strlen(str), ov_value_config_default(), NULL);
    testrun(val);

    data = ov_mc_loop_data_from_value(val);
    testrun(0 != memchr(data.name, 0, sizeof(data.name)));
    testrun(0 == strcmp(name, data.name));
    testrun(50 == data.volume);
    testrun(0 == strcmp("229.0.0.1", data.socket.host));
    val = ov_value_free(val);

    // a name which does not fit is an error, it was left unterminated

    for (size_t len = OV_MC_LOOP_NAME_MAX; len < OV_MC_LOOP_NAME_MAX + 40;
         len += 13) {

        memset(name, 0, sizeof(name));
        memset(name, 'A', len);

        snprintf(str, sizeof(str),
                 "{\"name\":\"%s\",\"volume\":50,"
                 "\"socket\":{\"host\":\"229.0.0.1\",\"port\":1,"
                 "\"type\":\"UDP\"}}",
                 name);

        val = ov_value_json_parse(str, strlen(str), ov_value_config_default(), NULL);
        testrun(val);

        data = ov_mc_loop_data_from_value(val);
        testrun(0 != memchr(data.name, 0, sizeof(data.name)));
        testrun(0 == data.name[0]);
        testrun(0 == data.socket.host[0]);
        testrun(0 == data.volume);
        testrun(0 == ov_mc_loop_data_to_value(data));
        val = ov_value_free(val);
    }

    // volume is clamped to 0 .. 100, a negative one was the maximum

    struct {
        const char *in;
        uint8_t out;
    } volumes[] = {{"-5", 0},      {"-1e30", 0}, {"0", 0},   {"1", 1},
                   {"99.9", 99},   {"100", 100}, {"101", 100},
                   {"1e30", 100},  {"\"50\"", 0}, {"null", 0},
                   {"true", 0}};

    for (size_t i = 0; i < sizeof(volumes) / sizeof(volumes[0]); i++) {

        snprintf(str, sizeof(str), "{\"name\":\"x\",\"volume\":%s}",
                 volumes[i].in);

        val = ov_value_json_parse(str, strlen(str), ov_value_config_default(), NULL);
        testrun(val);
        data = ov_mc_loop_data_from_value(val);
        testrun(volumes[i].out == data.volume);
        testrun(0 == strcmp("x", data.name));
        val = ov_value_free(val);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mc_loop_data_to_value(void) {

    ov_value *val =
        ov_mc_loop_data_to_value((ov_mc_loop_data){.socket.host = "229.0.0.1",
                                                  .socket.port = 12345,
                                                  .socket.type = UDP,
                                                  .name = "loop1",
                                                  .volume = 50});

    testrun(val);
    testrun(ov_value_pointer_get(val, "/" OV_KEY_SOCKET));
    testrun(ov_value_pointer_get(val, "/" OV_KEY_NAME));
    testrun(ov_value_pointer_get(val, "/" OV_KEY_VOLUME));

    val = ov_value_free(val);

    testrun(0 == ov_mc_loop_data_to_value((ov_mc_loop_data){0}));

    // a name without terminator is not read beyond the array

    ov_mc_loop_data *data = calloc(1, sizeof(ov_mc_loop_data));
    testrun(data);
    strcpy(data->socket.host, "229.0.0.1");
    data->socket.port = 12345;
    data->socket.type = UDP;
    memset(data->name, 'A', sizeof(data->name));
    data->volume = 50;

    val = ov_mc_loop_data_to_value(*data);
    testrun(val);
    testrun(OV_MC_LOOP_NAME_MAX - 1 ==
            strlen(ov_value_get_string(ov_value_pointer_get(val, "/" OV_KEY_NAME))));

    val = ov_value_free(val);
    free(data);

    // socket type NETWORK_TRANSPORT_TYPE_ERROR fails ov_socket_configuration_to_value
    testrun(0 == ov_mc_loop_data_to_value(
                     (ov_mc_loop_data){.socket.host = "229.0.0.1",
                                       .socket.port = 12345,
                                       .socket.type = NETWORK_TRANSPORT_TYPE_ERROR,
                                       .name = "loop1",
                                       .volume = 50}));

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
    testrun_test(test_ov_mc_loop_data_from_value);
    testrun_test(test_ov_mc_loop_data_to_value);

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
