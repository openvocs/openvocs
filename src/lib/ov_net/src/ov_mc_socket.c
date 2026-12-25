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
        @file           ov_mc_socket.c
        @author         Markus Töpfer

        @date           2022-11-09


        ------------------------------------------------------------------------
*/
#include "../include/ov_mc_socket.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

/* The interface groups are joined on (s_addr, network order), INADDR_ANY:
 * the one of the routing table for the group */
static _Atomic uint32_t g_interface = 0;

static bool get_membership(int socket, struct ip_mreq *command);

/*----------------------------------------------------------------------------*/

bool ov_mc_socket_set_interface(const char *address) {

    if (!address || (0 == address[0])) {
        atomic_store(&g_interface, htonl(INADDR_ANY));
        return true;
    }

    struct in_addr in = {0};
    if ((1 != inet_pton(AF_INET, address, &in)) ||
        (htonl(INADDR_ANY) == in.s_addr) || IN_MULTICAST(ntohl(in.s_addr)))
        return false;

    atomic_store(&g_interface, in.s_addr);
    return true;
}

/*----------------------------------------------------------------------------*/

int ov_mc_socket(ov_socket_configuration config) {

    int socket = -1;

    if (!config.host[0])
        goto error;

    config.type = UDP;

    int loop = 1;
    // not static: shared by all threads which join or leave a group
    struct ip_mreq command = {0};

    socket = ov_socket_create(config, false, NULL);
    if (-1 == socket)
        goto error;

    if (!ov_socket_ensure_nonblocking(socket))
        goto error;
    if (!ov_socket_set_reuseaddress(socket))
        goto error;

    /* allow broadcast on the machine */

    if (setsockopt(socket, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof(loop)) <
        0) {
        goto error;
    }

    /* join the broadcast group */

    if (1 != inet_pton(AF_INET, config.host, &command.imr_multiaddr)) {
        goto error;
    }
    command.imr_interface.s_addr = atomic_load(&g_interface);

    /* Not the interface of the routing table: multicast of the group is
     * sent from it as well */
    if ((htonl(INADDR_ANY) != command.imr_interface.s_addr) &&
        (setsockopt(socket, IPPROTO_IP, IP_MULTICAST_IF,
                    &command.imr_interface,
                    sizeof(command.imr_interface)) < 0)) {
        goto error;
    }

    if (setsockopt(socket, IPPROTO_IP, IP_ADD_MEMBERSHIP, &command,
                   sizeof(command)) < 0) {
        goto error;
    }

#ifdef IP_MULTICAST_ALL
    /* Linux: the group as joined by this socket only, on its interface. By
     * default a socket bound to the group gets it of each interface any
     * socket of the host joined it on. */
    int all = 0;
    if (setsockopt(socket, IPPROTO_IP, IP_MULTICAST_ALL, &all, sizeof(all)) <
        0) {
        goto error;
    }
#endif

    return socket;

error:
    if (-1 != socket)
        close(socket);
    return -1;
}

/*----------------------------------------------------------------------------*/

int ov_mc_socket_sender_any(const char *otherwise) {

    struct in_addr interface = {.s_addr = atomic_load(&g_interface)};
    const int loop = 1;

    if ((htonl(INADDR_ANY) == interface.s_addr) && otherwise &&
        (1 != inet_pton(AF_INET, otherwise, &interface))) {
        errno = EINVAL;
        return -1;
    }

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (-1 == fd) return -1;

    if ((0 != fcntl(fd, F_SETFD, FD_CLOEXEC)) ||
        !ov_socket_ensure_nonblocking(fd) ||
        (0 != setsockopt(fd, IPPROTO_IP, IP_MULTICAST_LOOP, &loop,
                         sizeof(loop))))
        goto error;

    if ((htonl(INADDR_ANY) != interface.s_addr) &&
        (0 != setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &interface,
                         sizeof(interface))))
        goto error;

    return fd;

error:;
    // of what failed, not of close
    const int error = errno;
    close(fd);
    errno = error;
    return -1;
}

/*----------------------------------------------------------------------------*/

int ov_mc_socket_sender(ov_socket_configuration config) {

    struct sockaddr_in group = {.sin_family = AF_INET,
                                .sin_port = htons(config.port)};

    if ((0 == config.port) ||
        (1 != inet_pton(AF_INET, config.host, &group.sin_addr)) ||
        !IN_MULTICAST(ntohl(group.sin_addr.s_addr)))
        return -1;

    int fd = ov_mc_socket_sender_any(NULL);
    if (-1 == fd) return -1;

    if (0 != connect(fd, (const struct sockaddr *)&group, sizeof(group))) {
        const int error = errno;
        close(fd);
        errno = error;
        return -1;
    }

    return fd;
}

/*----------------------------------------------------------------------------*/

bool ov_mc_socket_drop_membership(int socket) {

    // not static: shared by all threads which join or leave a group
    struct ip_mreq command = {0};

    return get_membership(socket, &command) &&
           (0 == setsockopt(socket, IPPROTO_IP, IP_DROP_MEMBERSHIP, &command,
                            sizeof(command)));
}

/*----------------------------------------------------------------------------*/

/* The group of a socket, and the interface it was joined on */
static bool get_membership(int socket, struct ip_mreq *command) {

    ov_socket_data data = {0};
    if (!ov_socket_get_data(socket, &data, NULL))
        return false;

    if (1 != inet_pton(AF_INET, data.host, &command->imr_multiaddr))
        return false;

    /* The interface it was joined on, not the one set since: the one of
     * IP_MULTICAST_IF, which is set for it (else INADDR_ANY) */
    struct in_addr joined = {.s_addr = htonl(INADDR_ANY)};
    socklen_t length = sizeof(joined);
    if ((0 != getsockopt(socket, IPPROTO_IP, IP_MULTICAST_IF, &joined,
                         &length)) ||
        (sizeof(joined) != length))
        joined.s_addr = htonl(INADDR_ANY);

    command->imr_interface = joined;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_mc_socket_membership_lost(int socket) {

    struct ip_mreq command = {0};

    if (!get_membership(socket, &command) ||
        !IN_MULTICAST(ntohl(command.imr_multiaddr.s_addr)))
        return false;

    /* The kernel knows the membership by the index of the interface: joined
     * once more, it is refused with EADDRINUSE as long as it is there */

    return 0 == setsockopt(socket, IPPROTO_IP, IP_ADD_MEMBERSHIP, &command,
                           sizeof(command));
}
