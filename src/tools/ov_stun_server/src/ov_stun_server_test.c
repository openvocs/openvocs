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
        @file           ov_stun_server_test.c
        @author         Markus Töpfer

        @date           2026-12-05


        ------------------------------------------------------------------------
*/

#define main ov_stun_server_main
#include "ov_stun_server.c"
#undef main

#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER                                                     #HELPER
 *
 *      ------------------------------------------------------------------------
 */

static int udp_socket(uint16_t *port) {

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

    return s;
}

/*----------------------------------------------------------------------------*/

static ssize_t request(int server, uint16_t server_port, int client,
                       const uint8_t *msg, size_t len, ov_event_loop *loop,
                       uint8_t *response, size_t size) {

    struct sockaddr_in sa = {.sin_family = AF_INET,
                             .sin_port = htons(server_port),
                             .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};

    if ((ssize_t)len !=
        sendto(client, msg, len, 0, (struct sockaddr *)&sa, sizeof(sa)))
        return -2;

    if (!process_stun(server, OV_EVENT_IO_IN, loop))
        return -3;

    return recv(client, response, size, 0);
}

/*----------------------------------------------------------------------------*/

static ov_value *config(const char *str) {

    return ov_value_json_parse(str, strlen(str), ov_value_config_default(), NULL);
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
    ov_value *val = NULL;

    testrun(!port_from_value(NULL, &port));

    const char *invalid[] = {"0",   "-1",     "65536", "70000", "1e12",
                             "1.5", "\"80\"", "null",  "-1e300"};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        val = config(invalid[i]);
        testrun(val);
        testrun(!port_from_value(val, &port));
        val = ov_value_free(val);
    }

    val = config("65535");
    testrun(port_from_value(val, &port));
    testrun(65535 == port);
    val = ov_value_free(val);

    val = config("1");
    testrun(port_from_value(val, &port));
    testrun(1 == port);
    val = ov_value_free(val);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_start_ports(void) {

    ov_event_loop *loop = ov_os_event_loop(ov_event_loop_config_default());
    testrun(loop);

    // the range ran up to 70000, port by port truncated to 16 bit
    ov_value *conf =
        config("{\"stun\":{\"socket\":{\"host\":\"127.0.0.1\",\"port\":1,"
               "\"type\":\"UDP\"},\"range\":{\"start\":65530,\"end\":70000}}}");
    testrun(conf);
    testrun(!start_ports(loop, conf));
    conf = ov_value_free(conf);

    conf = config("{\"stun\":{\"socket\":{\"host\":\"127.0.0.1\",\"port\":1,"
                  "\"type\":\"UDP\"},\"range\":{\"start\":-1,\"end\":2}}}");
    testrun(!start_ports(loop, conf));
    conf = ov_value_free(conf);

    conf = config("{\"stun\":{\"socket\":{\"host\":\"127.0.0.1\",\"port\":1,"
                  "\"type\":\"UDP\"},\"range\":{\"start\":3,\"end\":2}}}");
    testrun(!start_ports(loop, conf));
    conf = ov_value_free(conf);

    // some socket of the array which cannot be opened was ignored
    conf = config("{\"stun\":{\"socket\":{\"host\":\"127.0.0.1\",\"port\":0,"
                  "\"type\":\"UDP\"},\"sockets\":[{\"host\":\"192.0.2.1\","
                  "\"port\":41480}]}}");
    testrun(!start_ports(loop, conf));
    conf = ov_value_free(conf);

    // some socket of the array without port was opened at any port
    conf = config("{\"stun\":{\"socket\":{\"host\":\"127.0.0.1\",\"port\":0,"
                  "\"type\":\"UDP\"},\"sockets\":[{\"host\":\"127.0.0.1\"}]}}");
    testrun(!start_ports(loop, conf));
    conf = ov_value_free(conf);

    // TCP is no STUN socket of this server
    conf = config("{\"stun\":{\"socket\":{\"host\":\"127.0.0.1\",\"port\":0,"
                  "\"type\":\"TCP\"}}}");
    testrun(!start_ports(loop, conf));
    conf = ov_value_free(conf);

    conf = config("{\"stun\":{\"socket\":{\"host\":\"127.0.0.1\",\"port\":0,"
                  "\"type\":\"UDP\"},\"sockets\":[]}}");
    testrun(start_ports(loop, conf));
    conf = ov_value_free(conf);

    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_process_stun(void) {

    ov_event_loop *loop = ov_os_event_loop(ov_event_loop_config_default());
    testrun(loop);

    uint16_t port = 0;
    int server = udp_socket(&port);
    int client = udp_socket(NULL);
    testrun(server >= 0);
    testrun(client >= 0);

    uint8_t msg[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t res[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t tid[13] = {0};
    uint8_t *next = NULL;

    testrun(ov_stun_frame_generate_transaction_id(tid));
    testrun(ov_stun_generate_binding_request_plain(msg, sizeof(msg), &next, tid,
                                                   NULL, 0, true));

    size_t len = next - msg;

    // a valid request is answered with the address of the client
    ssize_t out =
        request(server, port, client, msg, len, loop, res, sizeof(res));
    testrun(out > 20);
    testrun(ov_stun_frame_is_valid(res, out));
    testrun(ov_stun_frame_class_is_success_response(res, out));
    testrun(0 == memcmp(ov_stun_frame_get_transaction_id(res, out), tid, 12));

    // an attribute which may be ignored is, a login too
    uint8_t more[64] = {0};
    memcpy(more, msg, 20);
    more[3] = 16;
    memcpy(more + 20, "\x80\x2b\x00\x04" "abcd" "\x00\x06\x00\x04" "user", 16);
    out = request(server, port, client, more, 36, loop, res, sizeof(res));
    testrun(out > 20);
    testrun(ov_stun_frame_class_is_success_response(res, out));

    // any other is refused, with its type
    memcpy(more + 20, "\x00\x03\x00\x04", 4);
    out = request(server, port, client, more, 36, loop, res, sizeof(res));
    testrun(out > 20);
    testrun(ov_stun_frame_is_valid(res, out));
    testrun(ov_stun_frame_class_is_error_response(res, out));
    testrun(0 == memcmp(ov_stun_frame_get_transaction_id(res, out),
                        ov_stun_frame_get_transaction_id(more, 36), 12));

    uint8_t *attr[10] = {0};
    testrun(ov_stun_frame_slice(res, out, attr, 10));
    testrun(ov_stun_check_fingerprint(res, out, attr, 10, true));
    uint8_t *code = ov_stun_attributes_get_type(attr, 10, STUN_ERROR_CODE);
    uint8_t *types =
        ov_stun_attributes_get_type(attr, 10, STUN_UNKNOWN_ATTRIBUTES);
    testrun(code && types);
    testrun(420 == ov_stun_error_code_decode_code(code, res + out - code));
    testrun(2 == types[3]);
    testrun((0 == types[4]) && (3 == types[5]));

    // no answer to anything else, the server goes on
    uint8_t bad[64] = {0};
    memcpy(bad, msg, len);
    bad[3] = 200; // length beyond the datagram
    testrun(-1 ==
            request(server, port, client, bad, len, loop, res, sizeof(res)));

    testrun(-1 ==
            request(server, port, client, msg, 3, loop, res, sizeof(res)));

    // a response is not answered
    memcpy(bad, res, out);
    testrun(-1 ==
            request(server, port, client, bad, out, loop, res, sizeof(res)));

    out = request(server, port, client, msg, len, loop, res, sizeof(res));
    testrun(out > 20);

    close(server);
    close(client);
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_source_port(void) {

    struct sockaddr_storage sa = {0};
    testrun(0 == source_port(&sa));

    struct sockaddr_in *in = (struct sockaddr_in *)&sa;
    in->sin_family = AF_INET;
    testrun(0 == source_port(&sa));
    in->sin_port = htons(1234);
    testrun(1234 == source_port(&sa));

    struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&sa;
    memset(&sa, 0, sizeof(sa));
    in6->sin6_family = AF_INET6;
    in6->sin6_port = htons(4321);
    testrun(4321 == source_port(&sa));

    sa.ss_family = AF_UNIX;
    testrun(0 == source_port(&sa));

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
    testrun_test(test_start_ports);
    testrun_test(test_process_stun);
    testrun_test(test_source_port);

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
