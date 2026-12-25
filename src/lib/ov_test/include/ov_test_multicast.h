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

        Tells a test whether multicast is delivered at all on this host.

        Some environments accept the membership of a group and the send to
        it, but never deliver the datagrams (e.g. macOS for programs started
        from certain directories, hosts without a multicast route). A test
        which waits for multicast data fails or hangs there without any
        fault of the code under test.

        The check uses plain sockets only, none of the code under test.

        ------------------------------------------------------------------------
*/
#ifndef OV_TEST_MULTICAST_H
#define OV_TEST_MULTICAST_H
/*----------------------------------------------------------------------------*/

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/* OV_TEST_MULTICAST_SENT(), if defined before this header is included, is
 * evaluated for each datagram sent: the test of the header counts them
 * with it. Not part of the interface. */

/*----------------------------------------------------------------------------*/

/**
 * Sends datagrams to a multicast group on a port of its own and waits for
 * one of them, 2 seconds at most. The answer is kept for the process.
 *
 * @return true if a datagram sent to a multicast group arrived
 */
static inline bool ov_test_multicast_delivered(void) {

    static _Atomic int known = -1;

    int cached = atomic_load_explicit(&known, memory_order_acquire);
    if (-1 != cached)
        return (1 == cached);

    int detected = 0;

    int receiver = socket(AF_INET, SOCK_DGRAM, 0);
    int sender = socket(AF_INET, SOCK_DGRAM, 0);

    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);

    socklen_t len = sizeof(address);

    struct ip_mreq group;
    memset(&group, 0, sizeof(group));
    group.imr_multiaddr.s_addr = inet_addr("239.255.255.255");
    group.imr_interface.s_addr = htonl(INADDR_ANY);

    int on = 1;

    if ((receiver < 0) || (sender < 0))
        goto done;

    if ((0 != fcntl(receiver, F_SETFD, FD_CLOEXEC)) ||
        (0 != fcntl(sender, F_SETFD, FD_CLOEXEC)))
        goto done;

    /* The sender does not block either: where multicast is not delivered
     * the send itself may never return. */
    if ((0 != fcntl(receiver, F_SETFL, O_NONBLOCK)) ||
        (0 != fcntl(sender, F_SETFL, O_NONBLOCK)))
        goto done;

    if ((0 != setsockopt(receiver, SOL_SOCKET, SO_REUSEADDR, &on,
                         sizeof(on))) ||
        (0 != bind(receiver, (struct sockaddr *)&address, len)) ||
        (0 != getsockname(receiver, (struct sockaddr *)&address, &len)) ||
        (0 != setsockopt(receiver, IPPROTO_IP, IP_ADD_MEMBERSHIP, &group,
                         sizeof(group))))
        goto done;

    address.sin_addr = group.imr_multiaddr;

    // the first datagrams of a process may be lost: 20 tries, 100 ms each
    for (size_t i = 0; (0 == detected) && (i < 20); i++) {

        (void)sendto(sender, "ov", 2, 0, (struct sockaddr *)&address,
                     sizeof(address));
#ifdef OV_TEST_MULTICAST_SENT
        OV_TEST_MULTICAST_SENT();
#endif

        struct pollfd pfd = {.fd = receiver, .events = POLLIN};

        char buffer[8] = {0};

        if ((1 == poll(&pfd, 1, 100)) &&
            (2 == recv(receiver, buffer, sizeof(buffer), 0)) &&
            (0 == memcmp(buffer, "ov", 2)))
            detected = 1;
    }

done:

    atomic_store_explicit(&known, detected, memory_order_release);

    if (-1 < receiver)
        close(receiver);

    if (-1 < sender)
        close(sender);

    if (1 != detected)
        fprintf(stderr,
                "\t[SKIP]\tmulticast is not delivered on this host: tests "
                "which wait for multicast data are left out\n");

    return (1 == detected);
}

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
