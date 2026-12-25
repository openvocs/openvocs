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
        @file           ov_mc_socket_test.c
        @author         Markus Töpfer

        @date           2022-11-09


        ------------------------------------------------------------------------
*/
#ifndef _GNU_SOURCE
#define _GNU_SOURCE // unshare
#endif

#include "ov_mc_socket.c"
#include <ov_test/ov_test_multicast.h>
#include <ov_test/testrun.h>

#ifdef __linux__
#include <sched.h>
#include <sys/wait.h>
#endif

#include "../include/ov_mc_test_common.h"

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_mc_socket(void) {

    // nothing to wait for where multicast is not delivered
    if (!ov_test_multicast_delivered())
        return testrun_log_success();

    ov_socket_configuration config = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = UDP, .host = "239.255.255.255"});

    /* The sender is not bound to an address: the system then picks the
     * interface for the group the same way it does for the membership of
     * the receiver (INADDR_ANY). A sender bound to the address of the first
     * interface sends there, and on a host with several interfaces the
     * receiver may have joined on another one - it never got the data. */
    int server = socket(AF_INET, SOCK_DGRAM, 0);
    testrun(-1 != server);

    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = inet_addr(config.host);
    address.sin_port = htons(config.port);

    int client = ov_mc_socket(config);
    testrun(-1 != client);

    char *out = "test";
    char buffer[1024] = {0};

    ssize_t bytes = sendto(server, out, 4, 0, (struct sockaddr *)&address,
                           sizeof(struct sockaddr_in));

    testrun(4 == bytes);

    bytes = -1;

    struct sockaddr_in in = {0};
    socklen_t in_len;

    // the client does not block: wait for the data, 5 seconds at most
    for (size_t i = 0; (-1 == bytes) && (i < 5000); i++) {

        in_len = sizeof(in);
        bytes =
            recvfrom(client, buffer, 1024, 0, (struct sockaddr *)&in, &in_len);

        if (-1 == bytes)
            usleep(1000);
    }

    testrun(4 == bytes);
    testrun(0 == strcmp(buffer, out));

    testrun(ov_mc_socket_drop_membership(client));
    close(client);
    close(server);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mc_socket_set_interface(void) {

    testrun(htonl(INADDR_ANY) == atomic_load(&g_interface));

    // no unicast IPv4 address: refused, the former one kept
    testrun(!ov_mc_socket_set_interface("eth0"));
    testrun(!ov_mc_socket_set_interface("0.0.0.0"));
    testrun(!ov_mc_socket_set_interface("239.1.1.1"));
    testrun(!ov_mc_socket_set_interface("::1"));
    testrun(htonl(INADDR_ANY) == atomic_load(&g_interface));

    // an address no interface of the host has: no group is joined there
    testrun(ov_mc_socket_set_interface("192.0.2.77"));
    testrun(inet_addr("192.0.2.77") == atomic_load(&g_interface));

    ov_socket_configuration config = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = UDP, .host = "239.255.255.254"});
    testrun(-1 == ov_mc_socket(config));

    // the one of the routing table again
    testrun(ov_mc_socket_set_interface(NULL));
    testrun(htonl(INADDR_ANY) == atomic_load(&g_interface));
    testrun(ov_mc_socket_set_interface("192.0.2.77"));
    testrun(ov_mc_socket_set_interface(""));
    testrun(htonl(INADDR_ANY) == atomic_load(&g_interface));

    if (ov_test_multicast_delivered()) {
        int s = ov_mc_socket(config);
        testrun(-1 != s);

        // left on the interface it was joined on, whatever is set since
        testrun(ov_mc_socket_set_interface("192.0.2.77"));
        testrun(ov_mc_socket_drop_membership(s));
        testrun(ov_mc_socket_set_interface(NULL));
        close(s);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mc_socket_sender(void) {

    // no group to send to, and nothing is left open
    int lowest = dup(0);
    testrun(-1 < lowest);
    close(lowest);

    testrun(-1 == ov_mc_socket_sender((ov_socket_configuration){0}));
    testrun(-1 == ov_mc_socket_sender((ov_socket_configuration){
                      .type = UDP, .host = "127.0.0.1", .port = 12345}));
    testrun(-1 == ov_mc_socket_sender((ov_socket_configuration){
                      .type = UDP, .host = "::1", .port = 12345}));
    testrun(-1 == ov_mc_socket_sender((ov_socket_configuration){
                      .type = UDP, .host = "239.255.255.253"}));

    ov_socket_configuration config = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = UDP, .host = "239.255.255.253"});

    // an interface the host does not have
    testrun(ov_mc_socket_set_interface("192.0.2.77"));
    testrun(-1 == ov_mc_socket_sender(config));
    testrun(ov_mc_socket_set_interface(NULL));

    int again = dup(0);
    testrun(lowest == again);
    close(again);

    if (!ov_test_multicast_delivered())
        return testrun_log_success();

    int receiver = ov_mc_socket(config);
    int sender = ov_mc_socket_sender(config);
    testrun(-1 != receiver);
    testrun(-1 != sender);

    struct sockaddr_in local = {0};
    struct sockaddr_in source = {0};
    socklen_t length = sizeof(local);
    testrun(0 == getsockname(sender, (struct sockaddr *)&local, &length));
    testrun(0 != local.sin_port);

    char buffer[100] = {0};
    ssize_t bytes = -1;

    // the first datagrams may be lost, see ov_test_multicast.h
    for (size_t i = 0; (-1 == bytes) && (i < 5000); i++) {
        if (0 == i % 100) testrun(4 == send(sender, "test", 4, 0));
        length = sizeof(source);
        bytes = recvfrom(receiver, buffer, sizeof(buffer), 0,
                         (struct sockaddr *)&source, &length);
        if (-1 == bytes) usleep(1000);
    }

    // the source is the address the sender has
    testrun(4 == bytes);
    testrun(source.sin_port == local.sin_port);
    testrun(source.sin_addr.s_addr == local.sin_addr.s_addr);

    // it is no member of the group
    testrun(-1 == recv(sender, buffer, sizeof(buffer), 0));

    testrun(ov_mc_socket_drop_membership(receiver));
    close(receiver);
    close(sender);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mc_socket_sender_any(void) {

    // no address, or one no interface has: nothing is left open
    int lowest = dup(0);
    testrun(-1 < lowest);
    close(lowest);

    errno = 0;
    testrun(-1 == ov_mc_socket_sender_any("lo"));
    testrun(EINVAL == errno);
    testrun(-1 == ov_mc_socket_sender_any("::1"));

    errno = 0;
    testrun(-1 == ov_mc_socket_sender_any("192.0.2.77"));
    testrun(0 != errno);

    testrun(ov_mc_socket_set_interface("192.0.2.77"));
    testrun(-1 == ov_mc_socket_sender_any(NULL));
    testrun(-1 == ov_mc_socket_sender_any("127.0.0.1"));
    testrun(ov_mc_socket_set_interface(NULL));

    int fd = ov_mc_socket_sender_any(NULL);
    testrun(lowest == fd);
    testrun(FD_CLOEXEC & fcntl(fd, F_GETFD));
    testrun(O_NONBLOCK & fcntl(fd, F_GETFL));

    // not connected
    struct sockaddr_in peer = {0};
    socklen_t length = sizeof(peer);
    testrun(0 != getpeername(fd, (struct sockaddr *)&peer, &length));
    close(fd);

    // the interface given, unless another one is set
    struct in_addr interface = {0};
    length = sizeof(interface);
    fd = ov_mc_socket_sender_any("127.0.0.1");
    testrun(-1 < fd);
    testrun(0 == getsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &interface,
                            &length));
    testrun(htonl(INADDR_LOOPBACK) == interface.s_addr);
    close(fd);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_no_group(void) {

    /* Hosts which are no IPv4 group: no socket, and none is left open. */

    int lowest = dup(0);
    testrun(-1 < lowest);
    close(lowest);

    testrun(-1 == ov_mc_socket((ov_socket_configuration){0}));
    testrun(-1 == ov_mc_socket((ov_socket_configuration){.type = UDP}));

    // an address of a host is no group to join
    testrun(-1 == ov_mc_socket((ov_socket_configuration){
                      .type = UDP, .host = "127.0.0.1"}));

    // whatever the type says, the socket is UDP
    testrun(-1 == ov_mc_socket((ov_socket_configuration){
                      .type = TCP, .host = "127.0.0.1"}));

    // IPv6
    testrun(-1 == ov_mc_socket(
                      (ov_socket_configuration){.type = UDP, .host = "::1"}));

    int again = dup(0);
    testrun(lowest == again);
    close(again);

    /* Sockets which are in no group. */

    testrun(!ov_mc_socket_drop_membership(-1));

    int fds[2] = {-1, -1};
    testrun(0 == pipe(fds));
    testrun(!ov_mc_socket_drop_membership(fds[0]));
    close(fds[0]);
    close(fds[1]);

    int udp = ov_socket_create(
        (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"}, false,
        NULL);
    testrun(-1 < udp);
    testrun(!ov_mc_socket_drop_membership(udp));

    // still a socket of its address
    ov_socket_data data = {0};
    testrun(ov_socket_get_data(udp, &data, NULL));
    testrun(0 == strcmp("127.0.0.1", data.host));
    close(udp);

    udp = ov_socket_create(
        (ov_socket_configuration){.type = UDP, .host = "::1"}, false, NULL);

    if (-1 < udp) {
        testrun(!ov_mc_socket_drop_membership(udp));
        close(udp);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#ifdef __linux__

static bool ip(const char *command) { return 0 == system(command); }

#define IP_DUMMY                                                               \
    "ip link add dummy0 type dummy && ip addr add 10.99.0.1/24 dev dummy0 && " \
    "ip link set dummy0 up multicast on"

#define IP_DUMMY_AGAIN "ip link del dummy0 && " IP_DUMMY

/* Run a check in a network of its own: interfaces are deleted there.
 *
 * @return what the check returned, 77 if there is none to be had */
static int in_network(int (*check)(void)) {

    fflush(NULL);

    pid_t pid = fork();

    if (0 == pid) {

        if ((0 != geteuid()) || (0 != unshare(CLONE_NEWNET)) ||
            !ip("ip link set lo up 2>/dev/null && " IP_DUMMY " 2>/dev/null"))
            _exit(77);

        int result = check();
        fflush(NULL);
        _exit(result);
    }

    int status = -1;
    if ((0 > pid) || (pid != waitpid(pid, &status, 0)) || !WIFEXITED(status))
        return -1;

    return WEXITSTATUS(status);
}

#define NETRUN(x)                                                              \
    do {                                                                       \
        if (!(x)) {                                                            \
            fprintf(stderr, "%s:%i failed: %s\n", __func__, __LINE__, #x);     \
            return 1;                                                          \
        }                                                                      \
    } while (0)

static bool sent_and_received(int from, int to) {

    struct sockaddr_in group = {.sin_family = AF_INET,
                                .sin_port = htons(12345)};
    char buffer[8] = {0};

    if ((1 != inet_pton(AF_INET, "224.1.2.3", &group.sin_addr)) ||
        (1 != sendto(from, "x", 1, 0, (struct sockaddr *)&group,
                     sizeof(group))))
        return false;

    for (size_t i = 0; i < 1000; i++) {
        if (1 == recv(to, buffer, sizeof(buffer), 0))
            return true;
        usleep(1000);
    }

    return false;
}

static int created_again(void) {

    const ov_socket_configuration config = {
        .type = UDP, .host = "224.1.2.3", .port = 12345};

    NETRUN(ov_mc_socket_set_interface("10.99.0.1"));

    int fd = ov_mc_socket(config);
    NETRUN(-1 < fd);
    NETRUN(sent_and_received(fd, fd));
    NETRUN(!ov_mc_socket_membership_lost(fd));

    // nothing of it ends the membership
    NETRUN(ip("ip link set dummy0 down && ip link set dummy0 up"));
    NETRUN(!ov_mc_socket_membership_lost(fd));

    // no interface: cannot be joined
    NETRUN(ip("ip link del dummy0"));
    NETRUN(!ov_mc_socket_membership_lost(fd));

    NETRUN(ip(IP_DUMMY));
    NETRUN(!sent_and_received(fd, fd));
    NETRUN(ov_mc_socket_membership_lost(fd));
    close(fd);

    fd = ov_mc_socket(config);
    NETRUN(-1 < fd);
    NETRUN(sent_and_received(fd, fd));
    NETRUN(!ov_mc_socket_membership_lost(fd));
    close(fd);

    // the interface of the routing table
    NETRUN(ov_mc_socket_set_interface(NULL));
    NETRUN(ip("ip route add default dev dummy0"));
    fd = ov_mc_socket(config);
    NETRUN(-1 < fd);
    NETRUN(!ov_mc_socket_membership_lost(fd));
    NETRUN(ip(IP_DUMMY_AGAIN " && ip route add default dev dummy0"));
    NETRUN(ov_mc_socket_membership_lost(fd));
    close(fd);
    return 0;
}

#endif /* __linux__ */

/*----------------------------------------------------------------------------*/

static int check_membership_there(void) {

    // no group can be joined on a host without a route for multicast
    if (ov_test_multicast_delivered()) {

        int fd = ov_mc_socket(ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = UDP, .host = "239.255.255.252"}));
        testrun(-1 < fd);
        testrun(!ov_mc_socket_membership_lost(fd));
        testrun(!ov_mc_socket_membership_lost(fd));

        // left: it is none any more
        testrun(ov_mc_socket_drop_membership(fd));
        testrun(ov_mc_socket_membership_lost(fd));
        close(fd);
    }

    int udp = ov_socket_create(
        (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"}, false,
        NULL);
    testrun(-1 < udp);
    testrun(!ov_mc_socket_membership_lost(udp));
    testrun(!ov_mc_socket_membership_lost(-1));
    close(udp);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_interface_created_again(void) {

#ifdef __linux__
    int result = in_network(created_again);
    if (77 == result) {
        fprintf(stdout, "no network of its own (not root?): skipped\n");
        return testrun_log_success();
    }
    testrun(0 == result);
#endif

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
    testrun_test(test_ov_mc_socket);
    testrun_test(test_ov_mc_socket_set_interface);
    testrun_test(test_ov_mc_socket_sender);
    testrun_test(test_ov_mc_socket_sender_any);
    testrun_test(check_no_group);
    testrun_test(check_membership_there);
    testrun_test(check_interface_created_again);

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
