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
        @file           ov_mc_sender_test.c
        @date           2026-12-22

        ------------------------------------------------------------------------
*/
#ifndef _GNU_SOURCE
#define _GNU_SOURCE // unshare
#endif

#include "ov_mc_sender.c"

#include <ov_test/testrun.h>

#include <poll.h>

#ifdef __linux__
#include <sched.h>
#include <sys/wait.h>
#endif

/*----------------------------------------------------------------------------*/

int test_ov_mc_sender_address(void) {

    struct sockaddr_storage sa = {0};
    socklen_t length = 0;
    ov_socket_configuration to = {.host = "239.1.2.3", .port = 1234};

    testrun(!ov_mc_sender_address(AF_INET, NULL, &sa, &length));
    testrun(!ov_mc_sender_address(AF_INET, &to, NULL, &length));
    testrun(!ov_mc_sender_address(AF_INET, &to, &sa, NULL));

    // an IPv4 group, whatever the family of the internal address is
    testrun(ov_mc_sender_address(AF_INET6, &to, &sa, &length));
    testrun(AF_INET == sa.ss_family);
    testrun(sizeof(struct sockaddr_in) == length);
    testrun(is_ipv4_group(&sa));

    strcpy(to.host, "127.0.0.1");
    testrun(!ov_mc_sender_address(AF_INET6, &to, &sa, &length));
    testrun(ov_mc_sender_address(AF_INET, &to, &sa, &length));
    testrun(!is_ipv4_group(&sa));

    strcpy(to.host, "ff15::1");
    testrun(ov_mc_sender_address(AF_INET6, &to, &sa, &length));
    testrun(AF_INET6 == sa.ss_family);
    testrun(sizeof(struct sockaddr_in6) == length);
    testrun(!is_ipv4_group(&sa));

    strcpy(to.host, "not an address");
    testrun(!ov_mc_sender_address(AF_INET, &to, &sa, &length));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mc_sender_send(void) {

    const uint8_t data[10] = {0x80};
    ov_mc_sender sender = {0};
    ov_socket_data local = {0};
    struct sockaddr_storage sa = {0};
    socklen_t length = 0;

    const ov_socket_configuration loopback = {.type = UDP,
                                              .host = "127.0.0.1"};
    int fd = ov_socket_create(loopback, false, NULL);
    testrun(-1 < fd);
    testrun(ov_socket_get_data(fd, &local, NULL));

    const ov_socket_configuration self = {.host = "127.0.0.1",
                                          .port = local.port};
    testrun(ov_mc_sender_address(AF_INET, &self, &sa, &length));

    testrun(!ov_mc_sender_send(NULL, fd, &local, &sa, length, data, 10));
    testrun(!ov_mc_sender_send(&sender, fd, NULL, &sa, length, data, 10));
    testrun(!ov_mc_sender_send(&sender, fd, &local, NULL, length, data, 10));
    testrun(!ov_mc_sender_send(&sender, fd, &local, &sa, length, NULL, 10));
    testrun(EINVAL == errno);

    // no group: sent by the socket itself
    testrun(ov_mc_sender_send(&sender, fd, &local, &sa, length, data, 10));
    testrun(!sender.open);

    uint8_t buffer[20] = {0};
    struct pollfd in = {.fd = fd, .events = POLLIN};
    testrun(1 == poll(&in, 1, 10000));
    testrun(10 == recv(fd, buffer, sizeof(buffer), 0));

    // no interface has the address: tried once per second
    const ov_socket_configuration group = {.host = "239.1.2.3", .port = 1234};
    testrun(ov_mc_sender_address(AF_INET, &group, &sa, &length));
    testrun(ov_mc_socket_set_interface("192.0.2.77"));

    errno = 0;
    testrun(!ov_mc_sender_send(&sender, fd, &local, &sa, length, data, 10));
    testrun(0 != errno);
    testrun(errno == sender.error);
    testrun(!sender.open);
    const uint64_t opened = sender.opened_usec;
    testrun(0 != opened);

    errno = 0;
    testrun(!ov_mc_sender_send(&sender, fd, &local, &sa, length, data, 10));
    testrun(errno == sender.error);
    testrun(opened == sender.opened_usec);
    testrun(ov_mc_socket_set_interface(NULL));

    ov_mc_sender_close(NULL);
    ov_mc_sender_close(&sender);
    close(fd);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A buffer which stays full is a socket which does not work */
int check_full(void) {

    ov_mc_sender sender = {0};

    testrun(!is_full(&sender, ENETUNREACH));
    testrun(0 == sender.full_usec);

    testrun(is_full(&sender, EAGAIN));
    const uint64_t since = sender.full_usec;
    testrun(0 != since);
    testrun(is_full(&sender, ENOBUFS));
    testrun(since == sender.full_usec);

    // once more after a pause, e.g. of a talker: begins again
    sender.full_usec -= OPEN_USEC;
    sender.last_usec -= FULL_USEC;
    testrun(is_full(&sender, EAGAIN));
    testrun(since <= sender.full_usec);

    // for a second: opened again, and sent with the new one
    sender.full_usec -= OPEN_USEC;
    testrun(!is_full(&sender, EAGAIN));

    const ov_socket_data local = {.sa.ss_family = AF_INET};
    testrun(open_again(&sender, &local));
    testrun(0 == sender.full_usec);
    testrun(is_full(&sender, EAGAIN));

    // from the same port, else ov_merge takes it for another talker
    const uint16_t port = sender.port;
    testrun(0 != port);
    sender.opened_usec = 0;
    testrun(open_again(&sender, &local));
    testrun(port == sender.port);
    ov_socket_data data = {0};
    testrun(ov_socket_get_data(sender.fd, &data, NULL));
    testrun(port == data.port);

    // which is in use meanwhile: another one
    ov_mc_sender_close(&sender);
    ov_mc_sender other = {.port = port};
    testrun(open_again(&other, &local));
    testrun(port == other.port);
    // (at once: it was closed by the user of it)
    testrun(open_again(&sender, &local));
    testrun((0 != sender.port) && (port != sender.port));

    ov_mc_sender_close(&other);
    ov_mc_sender_close(&sender);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mc_sender_log_due(void) {

    ov_mc_sender_log log = {0};
    uint64_t failed = 0;

    testrun(!ov_mc_sender_log_due(NULL, &failed));
    testrun(!ov_mc_sender_log_due(&log, NULL));

    testrun(ov_mc_sender_log_due(&log, &failed));
    testrun(1 == failed);
    testrun(!ov_mc_sender_log_due(&log, &failed));
    testrun(!ov_mc_sender_log_due(&log, &failed));

    log.logged_usec -= LOG_USEC;
    testrun(ov_mc_sender_log_due(&log, &failed));
    testrun(3 == failed);

    // the clock was set back
    log.logged_usec += 1000 * LOG_USEC;
    testrun(ov_mc_sender_log_due(&log, &failed));
    testrun(1 == failed);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#ifdef __linux__

static bool ip(const char *command) { return 0 == system(command); }

#define IP_DUMMY(name, net)                                                    \
    "ip link add " name " type dummy && ip addr add " net ".1/24 dev " name    \
    " && ip link set " name " up multicast on"

#define IP_NETWORK                                                             \
    "ip link set lo up && " IP_DUMMY("dummy0", "10.99.0") " && "               \
    IP_DUMMY("dummy1", "10.98.0") " && ip route add default dev dummy0"

#define NETRUN(x)                                                              \
    do {                                                                       \
        if (!(x)) {                                                            \
            fprintf(stderr, "%s:%i failed: %s\n", __func__, __LINE__, #x);     \
            return 1;                                                          \
        }                                                                      \
    } while (0)

/* Member of the group at the interface with this address only */
static int join_group(const char *address,
                      const ov_socket_configuration *group) {

    struct ip_mreq request = {0};
    struct sockaddr_in sa = {.sin_family = AF_INET,
                             .sin_port = htons(group->port)};

    inet_pton(AF_INET, group->host, &sa.sin_addr);
    request.imr_multiaddr = sa.sin_addr;
    inet_pton(AF_INET, address, &request.imr_interface);

    const int on = 1;
    const int off = 0;

    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);

    if ((-1 < fd) &&
        ((0 != setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on))) ||
         (0 != setsockopt(fd, IPPROTO_IP, IP_MULTICAST_ALL, &off,
                          sizeof(off))) ||
         (0 != bind(fd, (const struct sockaddr *)&sa, sizeof(sa))) ||
         (0 != setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &request,
                          sizeof(request))))) {
        close(fd);
        fd = -1;
    }

    return fd;
}

/*----------------------------------------------------------------------------*/

static bool received(int member) {

    uint8_t buffer[20] = {0};
    struct pollfd in = {.fd = member, .events = POLLIN};

    return (1 == poll(&in, 1, 100)) &&
           (10 == recv(member, buffer, sizeof(buffer), 0));
}

/*----------------------------------------------------------------------------*/

static int groups_of_the_network(void) {

    const uint8_t data[10] = {0x80};
    const ov_socket_configuration group = {
        .type = UDP, .host = "239.1.2.3", .port = 12345};

    struct sockaddr_storage sa = {0};
    socklen_t length = 0;
    NETRUN(ov_mc_sender_address(AF_INET, &group, &sa, &length));

    int member = join_group("10.99.0.1", &group);
    int member1 = join_group("10.98.0.1", &group);
    NETRUN((-1 < member) && (-1 < member1));

    static const struct {
        const char *internal;
        const char *interface;
        bool first; // at dummy0, else dummy1
    } cases[] = {{"127.0.0.1", NULL, true},
                 {"::1", NULL, true},
                 {"10.98.0.1", NULL, false},
                 {"127.0.0.1", "10.98.0.1", false},
                 {"10.98.0.1", "10.99.0.1", true}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        ov_mc_sender sender = {0};
        ov_socket_data local = {0};
        ov_socket_configuration internal = {.type = UDP};
        snprintf(internal.host, sizeof(internal.host), "%s",
                 cases[i].internal);

        int fd = ov_socket_create(internal, false, NULL);
        NETRUN(-1 < fd);
        NETRUN(ov_socket_get_data(fd, &local, NULL));
        NETRUN(ov_mc_socket_set_interface(cases[i].interface));

        NETRUN(ov_mc_sender_send(&sender, fd, &local, &sa, length, data, 10));
        NETRUN(received(cases[i].first ? member : member1));
        NETRUN(!received(cases[i].first ? member1 : member));

        ov_mc_sender_close(&sender);
        NETRUN(!sender.open);
        close(fd);
    }

    close(member);
    close(member1);
    return 0;
}

#endif /* __linux__ */

/*----------------------------------------------------------------------------*/

int check_groups_of_the_network(void) {

#ifdef __linux__

    fflush(NULL);
    pid_t pid = fork();
    testrun(-1 != pid);

    if (0 == pid) {

        if ((0 != geteuid()) || (0 != unshare(CLONE_NEWNET)) ||
            !ip("{ " IP_NETWORK "; } 2>/dev/null"))
            _exit(77);

        int result = groups_of_the_network();
        fflush(NULL);
        _exit(result);
    }

    int status = -1;
    testrun(pid == waitpid(pid, &status, 0));
    testrun(WIFEXITED(status));

    if (77 == WEXITSTATUS(status)) {
        fprintf(stdout, "no network of its own (not root?): skipped\n");
        return testrun_log_success();
    }

    testrun(0 == WEXITSTATUS(status));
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
    testrun_test(test_ov_mc_sender_address);
    testrun_test(test_ov_mc_sender_send);
    testrun_test(check_full);
    testrun_test(test_ov_mc_sender_log_due);
    testrun_test(check_groups_of_the_network);

    return testrun_counter;
}

testrun_run(all_tests);
