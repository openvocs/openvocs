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
#include "ov_mc_socket.c"
#include <ov_test/ov_test_multicast.h>
#include <ov_test/testrun.h>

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
    testrun_test(check_no_group);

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
