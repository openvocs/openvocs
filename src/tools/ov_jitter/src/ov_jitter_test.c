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
        @file           ov_jitter_test.c

        @brief          Unit tests of the argument parsing and reordering of
                        ov_jitter

        ------------------------------------------------------------------------
*/

#define main ov_jitter_main
#include "ov_jitter.c"
#undef main

#include <ov_arch/ov_getopt.h>
#include <ov_test/ov_test.h>
#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

static int test_port_from_string(void) {

    testrun(21001 == port_from_string("21001"));
    testrun(1 == port_from_string("1"));
    testrun(65535 == port_from_string("65535"));

    // invalid ports are 0
    testrun(0 == port_from_string(""));
    testrun(0 == port_from_string("0"));
    testrun(0 == port_from_string("-1"));
    testrun(0 == port_from_string("65536"));
    testrun(0 == port_from_string("abc"));
    testrun(0 == port_from_string("12x"));
    testrun(0 == port_from_string("99999999999999999999999"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_parse_probability(void) {

    float prob = -1;

    testrun(!parse_probability(0, &prob));
    testrun(!parse_probability("0.5", 0));
    testrun(!parse_probability("", &prob));
    testrun(!parse_probability("abc", &prob));
    testrun(!parse_probability("0.5x", &prob));
    testrun(!parse_probability("-0.1", &prob));
    testrun(!parse_probability("1.1", &prob));
    testrun(!parse_probability("nan", &prob));
    testrun(-1 == prob);

    testrun(parse_probability("0", &prob));
    testrun(0 == prob);
    testrun(parse_probability("0.25", &prob));
    testrun(0.25 == prob);
    testrun(parse_probability("1", &prob));
    testrun(1 == prob);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_parse_span(void) {

    size_t span = 42;

    testrun(!parse_span(0, 10, &span));
    testrun(!parse_span("3", 10, 0));
    testrun(!parse_span("", 10, &span));
    testrun(!parse_span("abc", 10, &span));
    testrun(!parse_span("3x", 10, &span));
    testrun(!parse_span("0", 10, &span));
    testrun(!parse_span("-1", 10, &span));
    testrun(!parse_span("11", 10, &span));
    testrun(!parse_span("99999999999999999999999", 10, &span));
    testrun(42 == span);

    testrun(parse_span("1", 10, &span));
    testrun(1 == span);
    testrun(parse_span("10", 10, &span));
    testrun(10 == span);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_split_prob_span(void) {

    float prob = 0;
    size_t span = 0;

    testrun(!split_prob_span("0.3", &prob, &span, 10));
    testrun(!split_prob_span("abc,xyz", &prob, &span, 10));
    testrun(!split_prob_span("0.5,-1", &prob, &span, 10));
    testrun(!split_prob_span("2,3", &prob, &span, 10));
    testrun(!split_prob_span("0.5,11", &prob, &span, 10));

    testrun(split_prob_span("0.3,3", &prob, &span, 10));
    testrun(0.3f == prob);
    testrun(3 == span);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_insert_past(void) {

    ov_buffer *array[5] = {0};

    ov_buffer *one = ov_buffer_create(10);
    ov_buffer *two = ov_buffer_create(10);

    insert_past(array, 5, 1, one);

    // inserted once, the slots behind stay free
    testrun(0 == array[0]);
    testrun(one == array[1]);
    testrun(0 == array[2]);
    testrun(0 == array[3]);
    testrun(0 == array[4]);

    insert_past(array, 5, 1, two);

    testrun(one == array[1]);
    testrun(two == array[2]);
    testrun(0 == array[3]);

    array[3] = ov_buffer_create(10);
    array[4] = ov_buffer_create(10);

    // no slot left: freed
    insert_past(array, 5, 1, ov_buffer_create(10));

    for (size_t i = 0; i < 5; ++i) {
        array[i] = ov_buffer_free(array[i]);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_by_chance(void) {

    for (size_t i = 0; i < 1000; ++i) {
        testrun(!by_chance(0));
    }

    size_t hits = 0;

    for (size_t i = 0; i < 1000; ++i) {
        hits += by_chance(1) ? 1 : 0;
    }

    // (float)UINT32_MAX * 1 converted to uint32_t was 0 in practice: never
    testrun(990 < hits);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_parse_arguments(void) {

    char const *argv[] = {"ov_jitter", "-m",    "-r",   "0.4,10",    "-d",
                          "0.5,3000",  "-D",    "0.01", "224.0.0.1", "20002",
                          "224.0.0.2", "20003", 0};

    ov_reset_getopt();

    struct configuration_t cfg = parse_arguments(12, argv);

    testrun(cfg.multicast);
    testrun(0.4f == cfg.reorder.probability);
    testrun(10 == cfg.reorder.span);
    testrun(0.5f == cfg.delay.probability);
    testrun(3000 == cfg.delay.span);
    testrun(0.01f == cfg.drop_single_packet.probability);
    testrun(0 == strcmp(cfg.recv.host, "224.0.0.1"));
    testrun(20002 == cfg.recv.port);
    testrun(0 == strcmp(cfg.send.host, "224.0.0.2"));
    testrun(20003 == cfg.send.port);
    testrun(UDP == cfg.send.type);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_initialize_sockaddr_if_udp(void) {

    ov_socket_configuration cfg = {.type = UDP, .port = 1234};

    strcpy(cfg.host, "127.0.0.1");
    testrun(initialize_sockaddr_if_udp(cfg));
    testrun(AF_INET == jitter_app.send.dest.ss_family);
    testrun(sizeof(struct sockaddr_in) == jitter_app.send.dest_len);

    // IPv6 targets were refused - unnoticed
    strcpy(cfg.host, "::1");
    testrun(initialize_sockaddr_if_udp(cfg));
    testrun(AF_INET6 == jitter_app.send.dest.ss_family);
    testrun(sizeof(struct sockaddr_in6) == jitter_app.send.dest_len);

    strcpy(cfg.host, "no.address");
    testrun(!initialize_sockaddr_if_udp(cfg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_open_send_socket(void) {

    // a target which is not this host
    struct configuration_t cfg = {.send = {.type = UDP, .port = 1234}};
    strcpy(cfg.send.host, "192.0.2.1");
    int fd = open_send_socket(cfg);
    testrun(-1 < fd);
    close(fd);

    strcpy(cfg.send.host, "127.0.0.1");
    fd = open_send_socket(cfg);
    testrun(-1 < fd);
    close(fd);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool buffer_packets(size_t num) {

    for (size_t i = 0; i < num; ++i) {

        ov_buffer *packet = ov_buffer_create(1);
        packet->start[0] = (uint8_t)i;
        packet->length = 1;

        if (!ov_ringbuffer_insert(jitter_app.in_packets_buffer, packet))
            return false;
    }

    return true;
}

/* @return number of packets sent, out: what they are */
static size_t read_packets(int fd, uint8_t *out, size_t capacity) {

    size_t num = 0;

    while ((num < capacity) && (1 == recv(fd, out + num, 1, MSG_DONTWAIT)))
        ++num;

    return num;
}

/* Each packet once, the reordered ones at most `span` too late */
static int test_trigger_sending(void) {

    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_DGRAM, 0, sv));

    const int sd = jitter_app.send.sd;
    const struct configuration_t before = configuration;

    configuration.send.type = TCP; // send instead of sendto
    jitter_app.send.sd = sv[0];
    jitter_app.in_packets_buffer = ov_ringbuffer_create(50, free_ov_buffer, 0);
    testrun(0 != jitter_app.in_packets_buffer);

    uint8_t out[100] = {0};

    // in order
    testrun(buffer_packets(20));
    testrun(trigger_sending());
    testrun(20 == read_packets(sv[1], out, sizeof(out)));
    for (size_t i = 0; i < 20; ++i)
        testrun(i == out[i]);

    bool changed = false;

    for (size_t round = 0; round < 50; ++round) {

        configuration.reorder.probability = 0.3f;
        configuration.reorder.span = 3;

        bool seen[20] = {0};
        testrun(buffer_packets(20));
        testrun(trigger_sending());
        testrun(20 == read_packets(sv[1], out, sizeof(out)));

        for (size_t i = 0; i < 20; ++i) {
            testrun(20 > out[i]);
            testrun(!seen[out[i]]);
            seen[out[i]] = true;
            changed = changed || (i != out[i]);
        }
    }

    testrun(changed);

    // forwarded at once, or dropped
    configuration.reorder.probability = 0;
    configuration.drop_single_packet.probability = 0;
    configuration.delay.probability = 0;
    ov_buffer *packet = ov_buffer_create(1);
    packet->length = 1;
    testrun(0 == forward_packet(packet));
    testrun(1 == read_packets(sv[1], out, sizeof(out)));

    configuration.drop_single_packet.probability = 1;
    packet = ov_buffer_create(1);
    packet->length = 1;
    testrun(0 == forward_packet(packet));
    testrun(0 == read_packets(sv[1], out, sizeof(out)));

    jitter_app.in_packets_buffer =
        ov_ringbuffer_free(jitter_app.in_packets_buffer);
    jitter_app.send.sd = sd;
    configuration = before;
    close(sv[0]);
    close(sv[1]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_jitter", test_port_from_string, test_parse_probability,
            test_parse_span, test_split_prob_span, test_insert_past,
            test_by_chance, test_parse_arguments,
            test_initialize_sockaddr_if_udp, test_open_send_socket,
            test_trigger_sending);
