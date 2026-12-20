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
        @file           ov_stun_client_test.c
        @author         Markus Töpfer

        @date           2026-12-05


        ------------------------------------------------------------------------
*/

#define main ov_stun_client_main
#include "ov_stun_client.c"
#undef main

#include <ov_arch/ov_getopt.h>
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER                                                     #HELPER
 *
 *      ------------------------------------------------------------------------
 */

static int udp_socket(uint16_t *port, struct sockaddr_storage *local) {

    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0)
        return -1;

    struct sockaddr_in sa = {.sin_family = AF_INET,
                             .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};

    socklen_t len = sizeof(sa);

    if ((0 != bind(s, (struct sockaddr *)&sa, sizeof(sa))) ||
        (0 != getsockname(s, (struct sockaddr *)&sa, &len))) {
        close(s);
        return -1;
    }

    struct timeval tv = {.tv_usec = 200000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    if (port)
        *port = ntohs(sa.sin_port);

    if (local) {
        memset(local, 0, sizeof(*local));
        memcpy(local, &sa, sizeof(sa));
    }

    return s;
}

/*----------------------------------------------------------------------------*/

/* Answers a request received at server, as ov_stun_server does */
static bool add_others = false; // attributes the client does not need

static ssize_t answer(int server, bool success, const uint8_t *other_id) {

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t size = sizeof(buffer);
    struct sockaddr_storage sa = {0};
    socklen_t sa_len = sizeof(sa);

    ssize_t in =
        recvfrom(server, buffer, size, 0, (struct sockaddr *)&sa, &sa_len);

    if (in < 20)
        return -1;

    if (other_id)
        memcpy(buffer + 8, other_id, 12);

    if (success) {
        if (!ov_stun_frame_set_success_response(buffer, in))
            return -1;
    } else {
        if (!ov_stun_frame_set_error_response(buffer, in))
            return -1;
    }

    if (!ov_stun_xor_mapped_address_encode(buffer + 20, size - 20, buffer, NULL,
                                           &sa))
        return -1;

    size_t out = 20 + ov_stun_xor_mapped_address_encoding_length(&sa);

    if (add_others) {
        // MAPPED-ADDRESS and RESPONSE-ORIGIN
        memcpy(buffer + out,
               "\x00\x01\x00\x08\x00\x01\x00\x01\x7f\x00\x00\x01"
               "\x80\x2b\x00\x08\x00\x01\x00\x01\x7f\x00\x00\x01", 24);
        out += 24;
    }

    if (!ov_stun_frame_set_length(buffer, size, out - 20))
        return -1;

    if (!ov_stun_add_fingerprint(buffer, size, buffer + out, NULL))
        return -1;

    out += ov_stun_fingerprint_encoding_length();

    return sendto(server, buffer, out, 0, (struct sockaddr *)&sa, sa_len);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_port_from_value(void) {

    uint16_t port = 0;

    const char *invalid[] = {"0", "-1", "65536", "1e12", "1.5", "\"80\""};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        ov_value *val =
            ov_value_json_parse(invalid[i], strlen(invalid[i]), ov_value_config_default(), NULL);
        testrun(val);
        testrun(!port_from_value(val, &port));
        val = ov_value_free(val);
    }

    ov_value *val = ov_value_json_parse("3478", 4, ov_value_config_default(), NULL);
    testrun(port_from_value(val, &port));
    testrun(3478 == port);
    val = ov_value_free(val);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_resolve(void) {

    struct sockaddr_storage sa = {0};
    socklen_t len = 0;

    ov_socket_configuration config = {
        .host = "localhost", .port = 3478, .type = UDP};

    // the family of the client socket (localhost MAY be ::1 first)
    testrun(resolve(config, AF_INET, &sa, &len));
    testrun(AF_INET == sa.ss_family);
    testrun(sizeof(struct sockaddr_in) == len);
    testrun(3478 == ntohs(((struct sockaddr_in *)&sa)->sin_port));

    config.port = 0;
    testrun(!resolve(config, AF_INET, &sa, &len));

    config.port = 3478;
    config.type = TCP;
    testrun(!resolve(config, AF_INET, &sa, &len));

    config.type = UDP;
    config.host[0] = 0;
    testrun(!resolve(config, AF_INET, &sa, &len));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_transactions(void) {

    ov_event_loop *loop = ov_os_event_loop(ov_event_loop_config_default());
    testrun(loop);

    global_transactions = ov_dict_create(ov_dict_string_key_config(255));
    testrun(global_transactions);
    global_send_failed = 0;
    stop_on_finished = false;

    uint16_t port = 0;
    struct sockaddr_storage local = {0};
    int server = udp_socket(&port, NULL);
    int client = udp_socket(NULL, &local);
    testrun(server >= 0);
    testrun(client >= 0);

    ov_socket_configuration config = {
        .host = "127.0.0.1", .port = port, .type = UDP};

    // an error response is no answer of the server
    testrun(check_server(loop, client, &local, config));
    testrun(1 == ov_dict_count(global_transactions));
    testrun(answer(server, false, NULL) > 0);
    testrun(process_stun(client, OV_EVENT_IO_IN, loop));
    testrun(1 == ov_dict_count(global_transactions));
    ov_dict_clear(global_transactions);

    // some response of another transaction
    uint8_t other[12] = {0};
    memset(other, 'x', sizeof(other));
    testrun(check_server(loop, client, &local, config));
    testrun(answer(server, true, other) > 0);
    testrun(process_stun(client, OV_EVENT_IO_IN, loop));
    testrun(1 == ov_dict_count(global_transactions));

    /* The answer to all requests sent so far closed the socket, while
     * more were to be sent. */
    testrun(answer(server, true, NULL) == -1); // nothing pending
    ov_dict_clear(global_transactions);

    testrun(check_server(loop, client, &local, config));
    testrun(answer(server, true, NULL) > 0);
    testrun(process_stun(client, OV_EVENT_IO_IN, loop));
    testrun(0 == ov_dict_count(global_transactions));

    // still open, and attributes which are not needed are no reason to fail
    testrun(check_server(loop, client, &local, config));
    add_others = true;
    testrun(answer(server, true, NULL) > 0);
    add_others = false;
    testrun(process_stun(client, OV_EVENT_IO_IN, loop));
    testrun(0 == ov_dict_count(global_transactions));
    testrun(0 == global_send_failed);

    // some server which cannot be resolved is a failure (was not counted)
    config.port = 0;
    testrun(!check_server(loop, client, &local, config));
    testrun(1 == global_send_failed);
    testrun(0 == ov_dict_count(global_transactions));

    close(server);
    close(client);
    global_transactions = ov_dict_free(global_transactions);
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_main(void) {

    char *version[] = {"x", "-v", NULL};
    ov_reset_getopt();
    testrun(EXIT_SUCCESS == ov_stun_client_main(2, version));

    char *invalid[] = {"x", "-X", NULL};
    ov_reset_getopt();
    opterr = 0;
    testrun(EXIT_FAILURE == ov_stun_client_main(2, invalid));

    // no server at all: nothing was checked, it is no success
    const char *without[] = {"{}", "{\"stun\":{}}",
                             "{\"stun\":{\"servers\":[]}}",
                             "{\"stun\":{\"servers\":{\"host\":\"x\"}}}"};

    for (size_t i = 0; i < sizeof(without) / sizeof(without[0]); i++) {

        ov_event_loop *loop =
            ov_os_event_loop((ov_event_loop_config){.max.sockets = 10,
                                                    .max.timers = 10});
        ov_value *config = ov_value_json_decode(without[i]);
        testrun(loop && config);
        testrun(!check_ports(loop, config));
        ov_value_free(config);
        testrun(NULL == ov_event_loop_free(loop));
    }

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
    testrun_test(test_port_from_value);
    testrun_test(test_resolve);
    testrun_test(test_transactions);
    testrun_test(test_main);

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
