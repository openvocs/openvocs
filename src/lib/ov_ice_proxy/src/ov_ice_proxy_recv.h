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
*/
#ifndef ov_ice_proxy_recv_h
#define ov_ice_proxy_recv_h

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/uio.h>

/**
 * Reads one datagram of a socket with recvmsg: a datagram larger than the
 * buffer is cut, which recvfrom does not tell (MSG_TRUNC of its flags is
 * Linux only). A cut one is to be dropped by the caller (SRTP or DTLS of
 * it fails anyway, a STUN message cut at an attribute border would be
 * parsed without its rest).
 *
 * @param socket     socket to read
 * @param buffer     buffer
 * @param size       size of the buffer
 * @param sa         sender address, may be NULL
 * @param truncated  set true if the datagram was larger than size
 * @returns bytes read (of the buffer), < 0 on error (errno)
 */
static inline ssize_t ov_ice_proxy_recv_datagram(int socket, uint8_t *buffer,
                                                 size_t size,
                                                 struct sockaddr_storage *sa,
                                                 bool *truncated) {

    if (truncated)
        *truncated = false;

    if (!buffer || !truncated) {
        errno = EINVAL;
        return -1;
    }

    struct iovec iov = {.iov_base = buffer, .iov_len = size};
    struct msghdr msg = {0};

    ssize_t bytes = 0;

    do {
        memset(&msg, 0, sizeof(msg));
        msg.msg_name = sa;
        msg.msg_namelen = sa ? (socklen_t)sizeof(*sa) : 0;
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        bytes = recvmsg(socket, &msg, 0);
    } while ((bytes < 0) && (EINTR == errno));

    if ((bytes >= 0) && (msg.msg_flags & MSG_TRUNC))
        *truncated = true;

    return bytes;
}

#endif /* ov_ice_proxy_recv_h */
