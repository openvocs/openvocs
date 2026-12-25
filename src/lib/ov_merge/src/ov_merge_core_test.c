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
        @file           ov_merge_core_test.c
        @author         Markus Töpfer
        @date           2026-12-22

        ------------------------------------------------------------------------
*/
#ifndef _GNU_SOURCE
#define _GNU_SOURCE // unshare
#endif

#include "ov_merge_core.c"

#include <ov_test/ov_test_multicast.h>
#include <ov_test/testrun.h>

#ifdef __linux__
#include <sched.h>
#include <sys/wait.h>
#endif

#define SSRC 0x01020304

/*----------------------------------------------------------------------------*/

typedef struct {

    size_t calls;
    size_t on;
    char last[100];

} Told;

static void cb_state(void *userdata, const char *id, bool active) {

    Told *told = userdata;
    told->calls++;
    if (active) told->on++;
    snprintf(told->last, sizeof(told->last), "%s", id);
}

static ov_event_loop *loop_create(void) {
    return ov_event_loop_default(ov_event_loop_config_default());
}

/* Another port each time, so another group */
static ov_socket_configuration group(void) {

    return ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = UDP, .host = "239.255.42.1"});
}

static void run_msec(ov_event_loop *loop, uint64_t msec) {

    const uint64_t end = now_usec() + msec * 1000;
    while (now_usec() < end) ov_event_loop_run(loop, 5000);
}

static void rtp(uint8_t out[20], uint32_t ssrc, uint8_t sequence) {

    memset(out, 0, 20);
    out[0] = 0x80;
    out[1] = 100;
    out[3] = sequence;
    out[8] = (uint8_t)(ssrc >> 24);
    out[9] = (uint8_t)(ssrc >> 16);
    out[10] = (uint8_t)(ssrc >> 8);
    out[11] = (uint8_t)ssrc;
    memcpy(out + 12, "payload", 8);
}

/* Datagrams which are there, the last one in buffer */
static size_t receive_all(int socket, uint8_t *buffer, size_t size,
                          ssize_t *last) {

    size_t count = 0;
    ssize_t bytes = -1;

    while (0 <= (bytes = recv(socket, buffer, size, 0))) {
        count++;
        if (last) *last = bytes;
    }

    return count;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_create(void) {

    uint16_t other = 0x1234;

    testrun(!ov_merge_core_create((ov_merge_core_config){0}));
    testrun(!ov_merge_core_cast(NULL));
    testrun(!ov_merge_core_cast(&other));
    testrun(!ov_merge_core_free(NULL));
    testrun((void *)&other == (void *)ov_merge_core_free((void *)&other));

    testrun(!ov_merge_core_update_begin(NULL));
    testrun(!ov_merge_core_update_end(NULL));
    testrun(0 == ov_merge_core_count(NULL));
    testrun(!ov_merge_core_is_active(NULL, "a"));
    ov_merge_core_report(NULL);

    ov_event_loop *loop = loop_create();
    ov_merge_core *self =
        ov_merge_core_create((ov_merge_core_config){.loop = loop});
    testrun(self);
    testrun(self == ov_merge_core_cast(self));
    ov_merge_core_report(self);
    testrun(!ov_merge_core_get_stats(self, "a", NULL));

    testrun(!ov_merge_core_free(self));
    testrun(!ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_add(void) {

    ov_event_loop *loop = loop_create();
    ov_merge_core *self =
        ov_merge_core_create((ov_merge_core_config){.loop = loop});
    testrun(self);

    const ov_socket_configuration a = {.host = "239.255.42.1", .port = 40000};
    const ov_socket_configuration b = {.host = "239.255.42.2", .port = 40000};
    const ov_socket_configuration none = {0};
    const ov_socket_configuration unicast = {.host = "127.0.0.1",
                                             .port = 40000};
    const ov_socket_configuration no_port = {.host = "239.255.42.2"};
    const ov_socket_configuration name = {.host = "localhost", .port = 1};

    testrun(ov_merge_core_update_begin(self));
    testrun(!ov_merge_core_add(NULL, "1", a, b));
    testrun(!ov_merge_core_add(self, NULL, a, b));
    testrun(!ov_merge_core_add(self, "", a, b));
    testrun(!ov_merge_core_add(self, "1", a, a));
    testrun(!ov_merge_core_add(self, "1", a, none));
    testrun(!ov_merge_core_add(self, "1", unicast, b));
    testrun(!ov_merge_core_add(self, "1", a, no_port));
    testrun(!ov_merge_core_add(self, "1", a, name));
    testrun(0 == ov_merge_core_count(self));

    // not more than there may be, the ones which are there may be added again
    char id[20] = {0};
    for (size_t i = 0; i < OV_MERGE_CORE_MAX_MERGES; i++) {
        snprintf(id, sizeof(id), "%zu", i);
        testrun(ov_merge_core_add(self, id, a, b));
    }

    testrun(!ov_merge_core_add(self, "more", a, b));
    testrun(ov_merge_core_add(self, "0", a, b));
    testrun(OV_MERGE_CORE_MAX_MERGES == ov_merge_core_count(self));

    // none is kept
    testrun(ov_merge_core_update_begin(self));
    testrun(ov_merge_core_update_end(self));
    testrun(0 == ov_merge_core_count(self));

    testrun(!ov_merge_core_free(self));
    testrun(!ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* What is forwarded, without any network */
int test_is_to_forward(void) {

    static Merge merge = {.id = "x"};
    memset(merge.talker, 0, sizeof(merge.talker));

    for (size_t i = 0; i < 2; i++) {
        merge.side[i] = (Side){.merge = &merge, .index = i};
        merge.side[i].source.sin_port = htons((uint16_t)(5000 + i));
        merge.side[i].source.sin_addr.s_addr = htonl(0x0a000001);
    }

    Side *a = &merge.side[0];
    Side *b = &merge.side[1];

    struct sockaddr_in alice = {.sin_port = htons(6000)};
    struct sockaddr_in bob = {.sin_port = htons(6001)};
    alice.sin_addr.s_addr = bob.sin_addr.s_addr = htonl(0x0a000001);

    uint64_t now = 1000000000;
    uint8_t data[20] = {0};
    rtp(data, SSRC, 1);

    testrun(is_to_forward(a, data, sizeof(data), &alice, now));

    // what we sent ourselves, at any of the groups, whatever it is
    testrun(!is_to_forward(a, data, sizeof(data), &a->source, now));
    testrun(!is_to_forward(b, data, sizeof(data), &a->source, now));
    testrun(!is_to_forward(a, data, 1, &b->source, now));
    testrun(3 == merge.stats.own);

    // no RTP
    testrun(!is_to_forward(a, data, 11, &alice, now));
    data[0] = 0x40;
    testrun(!is_to_forward(a, data, sizeof(data), &alice, now));
    data[0] = 0x80;
    data[1] = 200;
    testrun(!is_to_forward(a, data, sizeof(data), &alice, now));
    data[1] = 100 | 0x80; // the marker is fine
    data[3] = 2;
    testrun(3 == merge.stats.invalid);
    testrun(is_to_forward(a, data, sizeof(data), &alice, now));

    // the talker of another source, e.g. forwarded by another instance
    testrun(!is_to_forward(a, data, sizeof(data), &bob, now));
    testrun(!is_to_forward(b, data, sizeof(data), &bob, now));
    testrun(2 == merge.stats.foreign);

    // which does not keep it from the one it is of
    now += SILENT_USEC - 1;
    testrun(!is_to_forward(a, data, sizeof(data), &bob, now));
    now += 1;
    testrun(is_to_forward(a, data, sizeof(data), &bob, now));
    testrun(!is_to_forward(a, data, sizeof(data), &alice, now));

    // who talks in both loops is not forwarded, until this ends
    now += 20000;
    testrun(!is_to_forward(b, data, sizeof(data), &bob, now));
    testrun(!is_to_forward(a, data, sizeof(data), &bob, now));
    testrun(2 == merge.stats.both);
    now += DIRECT_USEC / 2;
    testrun(!is_to_forward(a, data, sizeof(data), &bob, now));
    now += DIRECT_USEC / 2;
    testrun(!is_to_forward(a, data, sizeof(data), &bob, now)); // (seen before)
    testrun(1 == merge.stats.repeated);
    data[3] = 3;
    testrun(is_to_forward(a, data, sizeof(data), &bob, now));

    // no more talkers than there is room for, until some are silent
    for (uint32_t i = 1; i < OV_MERGE_CORE_MAX_TALKERS; i++) {
        rtp(data, i, 1);
        testrun(is_to_forward(a, data, sizeof(data), &alice, now));
    }

    rtp(data, 1000, 1);
    testrun(!is_to_forward(a, data, sizeof(data), &alice, now));
    testrun(1 == merge.stats.refused);
    now += SILENT_USEC;
    testrun(is_to_forward(a, data, sizeof(data), &alice, now));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_forward(void) {

    if (!ov_test_multicast_delivered())
        return testrun_log_skipped("multicast is not delivered here");

    ov_event_loop *loop = loop_create();
    Told told = {0};
    ov_merge_core *self = ov_merge_core_create((ov_merge_core_config){
        .loop = loop,
        .callbacks.userdata = &told,
        .callbacks.state = cb_state});
    testrun(self);

    const ov_socket_configuration a = group();
    const ov_socket_configuration b = group();
    const ov_socket_configuration c = group();
    testrun((a.port != b.port) && (b.port != c.port) && (a.port != c.port));

    // loops as a mixer listens to them, and talkers
    int in_a = ov_mc_socket(a);
    int in_b = ov_mc_socket(b);
    int in_c = ov_mc_socket(c);
    int to_a = ov_mc_socket_sender(a);
    int to_b = ov_mc_socket_sender(b);
    testrun((-1 != in_a) && (-1 != in_b) && (-1 != in_c));
    testrun((-1 != to_a) && (-1 != to_b));

    uint8_t data[20] = {0};
    uint8_t got[100] = {0};
    ssize_t size = 0;
    ov_merge_core_stats stats = {0};

    testrun(ov_merge_core_update_begin(self));
    testrun(ov_merge_core_add(self, "ab", a, b));
    testrun(ov_merge_core_update_end(self));
    testrun(ov_merge_core_is_active(self, "ab"));
    testrun((1 == told.calls) && (1 == told.on));
    testrun(0 == strcmp("ab", told.last));

    // a -> b, once and unchanged
    for (uint8_t i = 0; i < 10; i++) {
        rtp(data, SSRC, i);
        testrun(sizeof(data) == send(to_a, data, sizeof(data), 0));
    }
    run_msec(loop, 200);
    testrun(10 == receive_all(in_b, got, sizeof(got), &size));
    testrun((sizeof(data) == size) && (0 == memcmp(data, got, sizeof(data))));
    testrun(10 == receive_all(in_a, got, sizeof(got), NULL));

    // b -> a
    rtp(data, SSRC + 1, 1);
    testrun(sizeof(data) == send(to_b, data, sizeof(data), 0));
    run_msec(loop, 200);
    testrun(1 == receive_all(in_a, got, sizeof(got), &size));
    testrun((sizeof(data) == size) && (0 == memcmp(data, got, sizeof(data))));
    testrun(1 == receive_all(in_b, got, sizeof(got), NULL));

    // what is not RTP, or too long
    static uint8_t large[OV_UDP_PAYLOAD_OCTETS + 1];
    rtp(large, SSRC + 2, 1);
    testrun(3 == send(to_a, "abc", 3, 0));
    testrun(sizeof(large) == send(to_a, large, sizeof(large), 0));
    run_msec(loop, 100);
    testrun(0 == receive_all(in_b, got, sizeof(got), NULL));

    testrun(ov_merge_core_get_stats(self, "ab", &stats));
    testrun(!ov_merge_core_get_stats(self, "ab", NULL));
    testrun(!ov_merge_core_get_stats(self, "ba", &stats));
    testrun(11 == stats.forwarded);
    testrun(11 == stats.own);
    testrun(2 == stats.invalid);

    /* Another merge with one of the groups waits: c gets nothing of a */
    testrun(ov_merge_core_update_begin(self));
    testrun(ov_merge_core_add(self, "ab", a, b));
    testrun(ov_merge_core_add(self, "bc", b, c));
    testrun(ov_merge_core_update_end(self));
    testrun(ov_merge_core_is_active(self, "ab"));
    testrun(!ov_merge_core_is_active(self, "bc"));
    testrun(1 == told.calls);

    ov_merge_core_report(self);
    testrun((3 == told.calls) && (2 == told.on));

    // until the group is free
    testrun(ov_merge_core_update_begin(self));
    testrun(ov_merge_core_add(self, "bc", b, c));
    testrun(ov_merge_core_update_end(self));
    testrun(1 == ov_merge_core_count(self));
    testrun(ov_merge_core_is_active(self, "bc"));

    rtp(data, SSRC, 20);
    testrun(sizeof(data) == send(to_a, data, sizeof(data), 0));
    run_msec(loop, 100);
    testrun(0 == receive_all(in_b, got, sizeof(got), NULL));
    testrun(0 == receive_all(in_c, got, sizeof(got), NULL));
    testrun(sizeof(data) == send(to_b, data, sizeof(data), 0));
    run_msec(loop, 100);
    testrun(1 == receive_all(in_c, got, sizeof(got), NULL));
    receive_all(in_a, got, sizeof(got), NULL);
    receive_all(in_b, got, sizeof(got), NULL);

    // the group of a loop is changed
    testrun(ov_merge_core_update_begin(self));
    testrun(ov_merge_core_add(self, "bc", b, a));
    testrun(ov_merge_core_update_end(self));
    testrun(ov_merge_core_is_active(self, "bc"));
    testrun(sizeof(data) == send(to_b, data, sizeof(data), 0));
    run_msec(loop, 100);
    testrun(1 == receive_all(in_a, got, sizeof(got), NULL));
    testrun(0 == receive_all(in_c, got, sizeof(got), NULL));

    // no merge any more
    testrun(ov_merge_core_update_begin(self));
    testrun(ov_merge_core_update_end(self));
    receive_all(in_b, got, sizeof(got), NULL);
    testrun(sizeof(data) == send(to_a, data, sizeof(data), 0));
    run_msec(loop, 100);
    testrun(0 == receive_all(in_b, got, sizeof(got), NULL));

    close(in_a);
    close(in_b);
    close(in_c);
    close(to_a);
    close(to_b);
    testrun(!ov_merge_core_free(self));
    testrun(!ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Two instances forward the same groups (e.g. two installations in one
 * network): their copies must not go in circles */
int test_two_instances(void) {

    if (!ov_test_multicast_delivered())
        return testrun_log_skipped("multicast is not delivered here");

    ov_event_loop *loop = loop_create();
    ov_merge_core *one =
        ov_merge_core_create((ov_merge_core_config){.loop = loop});
    ov_merge_core *two =
        ov_merge_core_create((ov_merge_core_config){.loop = loop});

    const ov_socket_configuration a = group();
    const ov_socket_configuration b = group();

    ov_merge_core *all[2] = {one, two};
    for (size_t i = 0; i < 2; i++) {
        testrun(ov_merge_core_update_begin(all[i]));
        testrun(ov_merge_core_add(all[i], "ab", a, b));
        testrun(ov_merge_core_update_end(all[i]));
        testrun(ov_merge_core_is_active(all[i], "ab"));
    }

    int talker = ov_mc_socket_sender(a);
    testrun(-1 != talker);

    uint8_t data[20] = {0};
    for (uint8_t i = 0; i < 10; i++) {
        rtp(data, SSRC, i);
        testrun(sizeof(data) == send(talker, data, sizeof(data), 0));
        run_msec(loop, 20);
    }
    run_msec(loop, 200);

    ov_merge_core_stats stats[2] = {0};
    testrun(ov_merge_core_get_stats(one, "ab", &stats[0]));
    testrun(ov_merge_core_get_stats(two, "ab", &stats[1]));

    // each one at most what was said, there is no storm
    testrun(10 >= stats[0].forwarded);
    testrun(10 >= stats[1].forwarded);
    testrun(10 <= stats[0].forwarded + stats[1].forwarded);

    close(talker);
    testrun(!ov_merge_core_free(one));
    testrun(!ov_merge_core_free(two));
    testrun(!ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* 20 ms after the former one, at the time now */
static bool first(Talker *talker, unsigned sequence, uint64_t now) {
    return is_first(talker, (uint16_t)sequence, 20000, now);
}

/* Each sequence number once, late ones as well */
int test_is_first(void) {

    Talker talker = {0};
    uint64_t now = 1000000;

    // the first one, whatever it is
    testrun(first(&talker, 0, now));
    testrun(!first(&talker, 0, now));

    // before and after the numbers start again
    testrun(first(&talker, 65535, now));
    testrun(!first(&talker, 65535, now));
    testrun(first(&talker, 3, now));
    testrun(first(&talker, 2, now));
    testrun(!first(&talker, 2, now));
    testrun(!first(&talker, 3, now));
    testrun(!first(&talker, 0, now));
    testrun(!first(&talker, 65535, now));
    testrun(first(&talker, 65534, now));

    // the last one which is remembered
    talker = (Talker){0};
    testrun(first(&talker, 100, now));
    testrun(first(&talker, 100 + SENT_MAX - 1, now));
    testrun(!first(&talker, 100, now));
    testrun(!first(&talker, 100 + SENT_MAX - 1, now));

    // a new sequence, further ahead or behind: once only within some time
    testrun(first(&talker, 30000, now));
    testrun(!first(&talker, 30000, now));
    testrun(first(&talker, 30001, now));
    testrun(!first(&talker, 500, now));
    testrun(!first(&talker, 50000, now + RESTART_USEC - 1));
    testrun(first(&talker, 30002, now));

    now += RESTART_USEC;
    testrun(first(&talker, 500, now));
    testrun(!first(&talker, 500, now));
    testrun(first(&talker, 501, now));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Datagrams with the address and SSRC of a talker, but numbers far off: the
 * talker is heard as before */
int test_restart_forged(void) {

    const uint64_t intervals[] = {10000, 100000, RESTART_USEC};

    for (size_t i = 0; i < sizeof(intervals) / sizeof(intervals[0]); i++) {

        Talker talker = {0};
        uint64_t now = 1000000;
        uint64_t next = now + 500000;
        unsigned forged = 30000;
        size_t taken = 0;

        for (unsigned n = 0; n < 5000; n++, now += 20000) {

            for (; next < now; next += intervals[i], forged += 1000)
                taken += first(&talker, 1000 + n + forged % 20000 + 20000, now);

            testrun(first(&talker, 1000 + n, now));
            testrun(!first(&talker, 1000 + n, now));
        }

        // (else nothing was tested)
        testrun(0 < taken);
    }

    // late ones as well, but what was sent long before does not matter
    Talker talker = {0};
    uint64_t now = 1000000;
    testrun(first(&talker, 100, now));
    testrun(first(&talker, 102, now));
    testrun(first(&talker, 30000, now));
    testrun(!first(&talker, 100, now));
    testrun(first(&talker, 101, now));
    testrun(first(&talker, 30001, now));

    now += RESTART_USEC;
    testrun(first(&talker, 100, now));
    testrun(!first(&talker, 100, now));
    testrun(first(&talker, 101, now));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Who starts again is heard from his first datagram on, however little he had
 * sent before */
int test_restart(void) {

    const unsigned sent[] = {1, 10, 55, 64, 100, 1000};

    for (size_t i = 0; i < sizeof(sent) / sizeof(sent[0]); i++) {

        Talker talker = {0};
        uint64_t now = 1000000;

        for (size_t round = 0; round < 3; round++) {

            // (number 5 was lost at the first time: it is no late one then)
            for (unsigned n = 0; n < sent[i]; n++, now += 20000) {
                if ((0 == round) && (5 == n)) continue;
                testrun(is_first(&talker, (uint16_t)(5 + n),
                                 (0 == n) ? RESTART_USEC : 20000, now));
            }

            now += RESTART_USEC;
        }

        // starts with the number which was lost, and after a short pause
        talker = (Talker){0};
        testrun(first(&talker, 4, now));
        testrun(first(&talker, 6, now));
        testrun(is_first(&talker, 5, PAUSE_USEC, now));
        testrun(first(&talker, 6, now));
        testrun(first(&talker, 7, now));

        // without any pause, if the numbers are far off
        talker = (Talker){0};
        for (unsigned n = 0; n < 200; n++, now += 20000)
            testrun(first(&talker, 60000 + n, now));
        for (unsigned n = 0; n < 200; n++, now += 20000)
            testrun(first(&talker, 100 + n, now));

        // who was silent for a while just goes on, this is no restart
        testrun(is_first(&talker, 300, 10 * PAUSE_USEC, now));
        testrun(first(&talker, 30000, now));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A network with some instances which forward the same groups, without sockets
 * and with a time of its own: each datagram arrives at all of them */

#define NET_INSTANCES 3
#define NET_DATAGRAMS 100000

typedef struct {

    size_t group;
    struct sockaddr_in source;
    uint8_t data[20];

} NetDatagram;

typedef struct {

    Merge merge[NET_INSTANCES];
    size_t read[NET_INSTANCES]; // datagrams it has seen
    size_t instances;

    NetDatagram *sent;
    size_t count;
    uint64_t now;

    uint64_t forge; // a datagram with a number far off that often (0: none)
    uint64_t forged_last;
    size_t forged;

} Net;

static struct sockaddr_in net_address(uint32_t host, uint16_t port) {

    return (struct sockaddr_in){.sin_family = AF_INET,
                                .sin_addr.s_addr = htonl(0x0a000000 + host),
                                .sin_port = htons(port)};
}

static bool net_create(Net *net, size_t instances) {

    *net = (Net){.instances = instances, .now = 1000000000};

    for (size_t i = 0; i < instances; i++) {
        net->merge[i].id = "net";
        for (size_t k = 0; k < 2; k++) {
            net->merge[i].side[k].merge = &net->merge[i];
            net->merge[i].side[k].index = k;
            net->merge[i].side[k].source =
                net_address((uint32_t)i + 1, (uint16_t)(1000 + k));
        }
    }

    net->sent = calloc(NET_DATAGRAMS, sizeof(NetDatagram));
    return NULL != net->sent;
}

static void net_send(Net *net, size_t group, struct sockaddr_in source,
                     const uint8_t *data) {

    if (NET_DATAGRAMS <= net->count) return;

    NetDatagram *out = &net->sent[net->count++];
    out->group = group;
    out->source = source;
    memcpy(out->data, data, sizeof(out->data));
}

static void net_talk(Net *net, uint32_t talker, unsigned sequence) {

    uint8_t data[20];
    rtp(data, SSRC + talker, (uint8_t)sequence);
    data[2] = (uint8_t)(sequence >> 8);
    net_send(net, 0, net_address(100 + talker, 5000), data);
}

/* The instance reads once, as with cb_io. @returns false if nothing is there */
static bool net_read(Net *net, size_t i) {

    if (net->read[i] >= net->count) return false;

    for (size_t n = 0; (n < READ_MAX) && (net->read[i] < net->count); n++) {

        const NetDatagram in = net->sent[net->read[i]++];
        Side *side = &net->merge[i].side[in.group];

        if (is_to_forward(side, in.data, sizeof(in.data), &in.source,
                          net->now))
            net_send(net, 1 - in.group,
                     net->merge[i].side[1 - in.group].source, in.data);
    }

    return true;
}

/* All of them read until nothing is there, the last one pauses each time */
static void net_run(Net *net, size_t instances, uint64_t pause) {

    bool more = true;

    while (more && (NET_DATAGRAMS > net->count)) {

        more = false;
        for (size_t i = 0; i < instances; i++) {

            if (i + 1 == net->instances) net->now += pause;
            if ((0 != net->forge) && (100 > net->forged) &&
                (net->now - net->forged_last >= net->forge)) {
                net_talk(net, 0, (unsigned)(20000 + 7919 * net->forged++));
                net->forged_last = net->now;
                more = true;
            }

            while (net_read(net, i)) {
                more = true;
                net->now += 100;
                if (0 == pause) break;
                if (NET_DATAGRAMS <= net->count) break;
            }
        }
    }
}

static int circles_of_burst(size_t instances, size_t talkers, uint64_t pause,
                            unsigned burst, uint64_t forge) {

    Net net;
    testrun(net_create(&net, instances));

    // (the numbers start again within the burst)
    for (unsigned n = 0; n < burst; n++)
        for (uint32_t t = 0; t < talkers; t++) net_talk(&net, t, 65500 + n);

    const size_t sent = net.count;

    // the last one stands still
    net_run(&net, instances - 1, 0);
    testrun(net.count == sent * instances);
    net.now += SILENT_USEC + 1000;

    net.forge = forge;
    net_run(&net, instances, pause);
    net.forge = 0;

    // two rounds, and each datagram of a round is sent by each instance once
    testrun(net.count <= (sent + net.forged) * (1 + 4 * instances));

    for (size_t i = 0; i < instances; i++)
        testrun(net.read[i] == net.count);

    // a talker is heard as before
    net.now += SILENT_USEC + 1000;
    const size_t before = net.count;
    net_talk(&net, 0, 7);
    net_run(&net, instances, 0);
    testrun(net.count == before + 1 + instances);

    free(net.sent);
    return testrun_log_success();
}

/* One of the instances stood still while others talked: the datagrams which
 * had waited do not go in circles, however many they are, and if it stands
 * still again each round */
int test_circles_of_bursts(void) {

    const unsigned bursts[] = {1, 60, 64, 65, 150, 1000};
    const uint64_t pauses[] = {0, PAUSE_USEC, 300000};

    for (size_t instances = 2; instances <= NET_INSTANCES; instances++) {
        for (size_t talkers = 1; talkers <= 5; talkers += 2) {
            for (size_t p = 0; p < sizeof(pauses) / sizeof(pauses[0]); p++) {
                for (size_t b = 0; b < sizeof(bursts) / sizeof(bursts[0]);
                     b++) {
                    testrun(0 <= circles_of_burst(instances, talkers,
                                                  pauses[p], bursts[b], 0));
                    testrun(0 <= circles_of_burst(instances, talkers,
                                                  pauses[p], bursts[b], 1000));
                    testrun(0 <= circles_of_burst(instances, talkers, pauses[p],
                                                  bursts[b], RESTART_USEC));
                }
            }
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Two instances which take each other for the talker: one of them stood still
 * with datagrams waiting, until the other one had forgotten the talker */
static int circles_of(unsigned count) {

    ov_event_loop *loop[2] = {loop_create(), loop_create()};
    ov_merge_core *self[2] = {0};
    ov_merge_core_stats stats[2] = {0};

    const ov_socket_configuration a = group();
    const ov_socket_configuration b = group();

    int talker = ov_mc_socket_sender(a);
    testrun(-1 != talker);
    uint8_t data[20] = {0};

    for (size_t i = 0; i < 2; i++) {

        self[i] =
            ov_merge_core_create((ov_merge_core_config){.loop = loop[i]});
        testrun(self[i]);
        testrun(ov_merge_core_update_begin(self[i]));
        testrun(ov_merge_core_add(self[i], "ab", a, b));
        testrun(ov_merge_core_update_end(self[i]));
        testrun(ov_merge_core_is_active(self[i], "ab"));

        // the second one comes too late for what the talker sent himself
        for (unsigned n = 0; (0 == i) && (n < count); n++) {
            rtp(data, SSRC, (uint8_t)n);
            testrun(sizeof(data) == send(talker, data, sizeof(data), 0));
        }

        // (macOS delivers later than send() returns: the last ones reached the
        // second one as well, which took the talker for the source then)
        if (0 == i) usleep(200000);
    }

    const uint64_t end = now_usec() + 10000000;
    while ((count > stats[0].forwarded) && (now_usec() < end)) {
        ov_event_loop_run(loop[0], 5000);
        testrun(ov_merge_core_get_stats(self[0], "ab", &stats[0]));
    }
    testrun(count == stats[0].forwarded);

    // the time the second one stood still
    Talker *known = &self[0]->merges->talker[0];
    testrun(known->used && (SSRC == known->ssrc));
    known->last -= SILENT_USEC;

    for (size_t i = 0; i < 200; i++) {
        ov_event_loop_run(loop[0], 1000);
        ov_event_loop_run(loop[1], 1000);
    }

    for (size_t i = 0; i < 2; i++)
        testrun(ov_merge_core_get_stats(self[i], "ab", &stats[i]));

    testrun(count <= stats[1].forwarded);
    testrun(2 * count >= stats[1].forwarded);
    testrun(3 * count >= stats[0].forwarded);

    close(talker);
    for (size_t i = 0; i < 2; i++) {
        testrun(!ov_merge_core_free(self[i]));
        testrun(!ov_event_loop_free(loop[i]));
    }
    return testrun_log_success();
}

int test_circles(void) {

    if (!ov_test_multicast_delivered())
        return testrun_log_skipped("multicast is not delivered here");

#ifdef __APPLE__
    /* 150 datagrams at once are too fast for a WLAN, which took 18 to 49 of
     * them, the others are lost: by the loopback interface, which has
     * multicast there */
    testrun(ov_mc_socket_set_interface("127.0.0.1"));
#endif

    const int one = circles_of(1);
    const int many = circles_of(150);

    testrun(ov_mc_socket_set_interface(NULL));

    testrun(0 <= one);
    testrun(0 <= many);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* An event loop which has no timer: tried again with the next update */
int test_no_timer(void) {

    ov_event_loop *loop = loop_create();
    ov_merge_core *self =
        ov_merge_core_create((ov_merge_core_config){.loop = loop});
    testrun(self);

    testrun(ov_event_loop_timer_unset(loop, self->timer, NULL));
    self->timer = OV_TIMER_INVALID;

    testrun(ov_merge_core_update_begin(self));
    testrun(ov_merge_core_update_end(self));
    testrun(OV_TIMER_INVALID != self->timer);

    // nobody comes by: the other one sets it
    testrun(ov_event_loop_timer_unset(loop, self->timer, NULL));
    self->timer = OV_TIMER_INVALID;

    const uint64_t end = now_usec() + SPARE_USEC + 10 * 1000 * 1000;
    while ((OV_TIMER_INVALID == self->timer) && (now_usec() < end))
        run_msec(loop, 50);

    testrun(OV_TIMER_INVALID != self->timer);
    testrun(OV_TIMER_INVALID != self->spare);

    testrun(!ov_merge_core_free(self));
    testrun(!ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Sockets which cannot be opened, or fail, are tried again */
int test_source_missing(void) {

    struct sockaddr_in source = {.sin_family = AF_INET,
                                 .sin_addr.s_addr = htonl(0x7f000001),
                                 .sin_port = htons(5000)};

    testrun(!source_missing(&source));

    // multicast is routed to lo only
    source.sin_addr.s_addr = htonl(INADDR_ANY);
    testrun(source_missing(&source));

    source.sin_addr.s_addr = htonl(0x7f000001);
    source.sin_port = 0;
    testrun(source_missing(&source));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_retry(void) {

    if (!ov_test_multicast_delivered())
        return testrun_log_skipped("multicast is not delivered here");

    ov_event_loop *loop = loop_create();
    Told told = {0};
    ov_merge_core *self = ov_merge_core_create((ov_merge_core_config){
        .loop = loop,
        .callbacks.userdata = &told,
        .callbacks.state = cb_state});

    const ov_socket_configuration a = group();
    const ov_socket_configuration b = group();

    // an interface the host does not have
    testrun(ov_mc_socket_set_interface("192.0.2.77"));
    testrun(ov_merge_core_update_begin(self));
    testrun(ov_merge_core_add(self, "ab", a, b));
    testrun(ov_merge_core_update_end(self));
    testrun(!ov_merge_core_is_active(self, "ab"));
    testrun(0 == told.calls);
    testrun(ov_mc_socket_set_interface(NULL));

    // not at once
    open_merges(self);
    testrun(!ov_merge_core_is_active(self, "ab"));

    // by the timer
    self->merges->retry = now_usec();
    run_msec(loop, 1300);
    testrun(ov_merge_core_is_active(self, "ab"));
    testrun((1 == told.calls) && (1 == told.on));

    // a socket which fails
    Side *side = &self->merges->side[0];
    testrun(!cb_io(side->receiver + 1, OV_EVENT_IO_IN, side));
    testrun(cb_io(side->receiver, OV_EVENT_IO_ERR, side));
    testrun(!ov_merge_core_is_active(self, "ab"));
    testrun((-1 == side->receiver) && (-1 == side->sender));
    testrun((2 == told.calls) && (1 == told.on));

    self->merges->retry = 0;
    open_merges(self);
    testrun(ov_merge_core_is_active(self, "ab"));

    // a socket which cannot send any more
    close(self->merges->side[1].sender);
    self->merges->side[1].sender = -1;
    forward(side, (const uint8_t *)"x", 1);
    testrun(!ov_merge_core_is_active(self, "ab"));

    // the group of a loop is changed, and cannot be opened: told as well
    self->merges->retry = 0;
    open_merges(self);
    testrun(ov_merge_core_is_active(self, "ab"));
    told = (Told){0};
    testrun(ov_mc_socket_set_interface("192.0.2.77"));
    testrun(ov_merge_core_update_begin(self));
    testrun(ov_merge_core_add(self, "ab", a, group()));
    testrun(ov_merge_core_update_end(self));
    testrun(ov_mc_socket_set_interface(NULL));
    testrun(!ov_merge_core_is_active(self, "ab"));
    testrun((1 == told.calls) && (0 == told.on));

    testrun(!ov_merge_core_free(self));
    testrun(!ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* An interface is deleted and created again: the merge goes on */

#ifdef __linux__

static bool ip(const char *command) { return 0 == system(command); }

#define IP_DUMMY                                                               \
    "ip link add dummy0 type dummy && ip addr add 10.99.0.1/24 dev dummy0 && " \
    "ip link set dummy0 up multicast on"

#define NETRUN(x)                                                              \
    do {                                                                       \
        if (!(x)) {                                                            \
            fprintf(stderr, "%s:%i failed: %s\n", __func__, __LINE__, #x);     \
            return 1;                                                          \
        }                                                                      \
    } while (0)

/* A datagram of a talker of the loop a is forwarded to b */
static bool is_forwarded(ov_event_loop *loop, ov_merge_core *self,
                         ov_socket_configuration a, uint8_t sequence,
                         uint64_t usec) {

    const uint8_t rtp[13] = {0x80, 100, 0, sequence, 0, 0, 0,
                             0,    0,   0, 0,        7, 1};
    ov_merge_core_stats before = {0};
    ov_merge_core_stats now = {0};

    int talker = ov_mc_socket_sender(a);
    if ((-1 == talker) || !ov_merge_core_get_stats(self, "ab", &before) ||
        (sizeof(rtp) != send(talker, rtp, sizeof(rtp), 0)))
        return false;

    const uint64_t end = now_usec() + usec;

    do {
        run_msec(loop, 20);
        ov_merge_core_get_stats(self, "ab", &now);
    } while ((now.forwarded == before.forwarded) && (now_usec() < end));

    close(talker);
    return now.forwarded == before.forwarded + 1;
}

static int check_created_again(const char *interface, const char *again) {

    const ov_socket_configuration a = {
        .type = UDP, .host = "224.1.2.3", .port = 12345};
    const ov_socket_configuration b = {
        .type = UDP, .host = "224.1.2.4", .port = 12345};

    NETRUN(ov_mc_socket_set_interface(interface));

    ov_event_loop *loop = loop_create();
    Told told = {0};
    ov_merge_core *self = ov_merge_core_create((ov_merge_core_config){
        .loop = loop,
        .callbacks.userdata = &told,
        .callbacks.state = cb_state});

    NETRUN(ov_merge_core_update_begin(self));
    NETRUN(ov_merge_core_add(self, "ab", a, b));
    NETRUN(ov_merge_core_update_end(self));
    NETRUN(ov_merge_core_is_active(self, "ab"));
    NETRUN(is_forwarded(loop, self, a, 1, 10 * 1000 * 1000));

    NETRUN(ip(again));
    NETRUN(!is_forwarded(loop, self, a, 2, 200 * 1000));

    // by the timer: told as lost, and as active again
    const uint64_t end = now_usec() + RETRY_USEC + 10 * 1000 * 1000;
    while ((3 > told.calls) && (now_usec() < end)) run_msec(loop, 50);

    NETRUN(3 == told.calls);
    NETRUN(ov_merge_core_is_active(self, "ab"));
    NETRUN(is_forwarded(loop, self, a, 3, 10 * 1000 * 1000));

    // it is a member: nothing happens
    self->merges->member = 0;
    open_merges(self);
    NETRUN(3 == told.calls);

    NETRUN(!ov_merge_core_free(self));
    NETRUN(!ov_event_loop_free(loop));
    return 0;
}

static int created_again(void) {

    if (0 != check_created_again("10.99.0.1", "ip link del dummy0 && " IP_DUMMY))
        return 1;

    // the interface of the routing table
    NETRUN(ip("ip route add default dev dummy0"));
    return check_created_again(NULL, "ip link del dummy0 && " IP_DUMMY
                                     " && ip route add default dev dummy0");
}

#endif

int test_created_again(void) {

    int result = 77;

#ifdef __linux__

    // in a network of its own: the interface is deleted there
    fflush(NULL);
    pid_t pid = fork();

    if (0 == pid) {

        if ((0 != geteuid()) || (0 != unshare(CLONE_NEWNET)) ||
            !ip("ip link set lo up 2>/dev/null && " IP_DUMMY " 2>/dev/null"))
            _exit(77);

        int code = created_again();
        fflush(NULL);
        _exit(code);
    }

    int status = -1;
    testrun((0 < pid) && (pid == waitpid(pid, &status, 0)));
    testrun(WIFEXITED(status));
    result = WEXITSTATUS(status);

#endif

    if (77 == result)
        return testrun_log_skipped("root on Linux with interfaces required");

    testrun(0 == result);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A buffer which is full all the time is a socket which does not work */
int test_stays_full(void) {

    Side side = {0};
    uint64_t now = 1000 * FULL_USEC;

    testrun(!stays_full(&side, now));
    testrun(!stays_full(&side, now + FULL_PAUSE_USEC - 1));
    testrun(!stays_full(&side, now + FULL_USEC - 2));
    testrun(stays_full(&side, now + FULL_USEC));

    // full before a pause and after it: not full meanwhile
    side = (Side){0};
    testrun(!stays_full(&side, now));
    testrun(!stays_full(&side, now + 2 * FULL_USEC));
    testrun(now + 2 * FULL_USEC == side.full);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_create);
    testrun_test(test_add);
    testrun_test(test_is_to_forward);
    testrun_test(test_forward);
    testrun_test(test_stays_full);
    testrun_test(test_two_instances);
    testrun_test(test_is_first);
    testrun_test(test_restart);
    testrun_test(test_restart_forged);
    testrun_test(test_circles_of_bursts);
    testrun_test(test_circles);
    testrun_test(test_no_timer);
    testrun_test(test_source_missing);
    testrun_test(test_retry);
    testrun_test(test_created_again);

    return testrun_counter;
}

testrun_run(all_tests);
