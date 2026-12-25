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
        @file           ov_arch_socket.h

        @brief          Sockets which are closed on exec

        Linux sets close-on-exec with the creation of a socket
        (SOCK_CLOEXEC). Where this is not available (e.g. macOS), it is set
        right after the creation.

        ------------------------------------------------------------------------
*/
#ifndef OV_ARCH_SOCKET_H
#define OV_ARCH_SOCKET_H

#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/**
 * socket(2) with close-on-exec set.
 */
static inline int ov_arch_socket_cloexec(int domain, int type, int protocol) {

#if defined(SOCK_CLOEXEC)

    return socket(domain, type | SOCK_CLOEXEC, protocol);

#else

    int fd = socket(domain, type, protocol);

    if ((-1 < fd) && (0 > fcntl(fd, F_SETFD, FD_CLOEXEC))) {

        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }

    return fd;

#endif
}

/*----------------------------------------------------------------------------*/

/**
 * socketpair(2) with close-on-exec set for both sockets.
 */
static inline int ov_arch_socketpair_cloexec(int domain, int type,
                                             int protocol, int fds[2]) {

#if defined(SOCK_CLOEXEC)

    return socketpair(domain, type | SOCK_CLOEXEC, protocol, fds);

#else

    if (0 != socketpair(domain, type, protocol, fds))
        return -1;

    if ((0 > fcntl(fds[0], F_SETFD, FD_CLOEXEC)) ||
        (0 > fcntl(fds[1], F_SETFD, FD_CLOEXEC))) {

        int saved = errno;
        close(fds[0]);
        close(fds[1]);
        fds[0] = fds[1] = -1;
        errno = saved;
        return -1;
    }

    return 0;

#endif
}


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* OV_ARCH_SOCKET_H */
