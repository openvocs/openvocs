/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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

        The one policy of ov_rtp for errors of its UDP receive sockets, used
        by ov_rtp_app and ov_rtp_buffering_io (not a public header).

        An error of a UDP socket is, most of the time, the answer to a
        datagram sent before (ICMP "port unreachable" while the peer is not
        up yet) or a shortage which passes. Such an error is taken from the
        socket and the socket stays in use. Any other error means the socket
        cannot be read any more: it is taken out of the event loop, because
        the loops report it again and again otherwise.

        ------------------------------------------------------------------------
*/
#ifndef OV_RTP_SOCKET_ERROR_H
#define OV_RTP_SOCKET_ERROR_H

#include <errno.h>
#include <stdbool.h>
#include <sys/socket.h>

/*----------------------------------------------------------------------------*/

/* 0 is "no error": an error event whose error somebody else took already.
 *
 * What an ICMP message sets at a connected socket (of ov_rtp_buffering_io,
 * whose user may have connected it) is an answer to one datagram, whatever
 * its code, and anybody may send one: the socket was taken out of the loop
 * for the codes 2 (protocol), 4 (too big), 7 (host unknown) and 8 (host
 * isolated). A network which is down comes up again. */
static inline bool ov_rtp_socket_error_is_transient(int err) {

    switch (err) {

    case 0:
    case ECONNREFUSED:
    case EAGAIN:
#if EWOULDBLOCK != EAGAIN
    case EWOULDBLOCK:
#endif
    case EINTR:
    case ENOBUFS:
    case EHOSTUNREACH:
    case ENETUNREACH:
    case ENETDOWN:
    case EHOSTDOWN:
    case ENOPROTOOPT:
    case EMSGSIZE:
#ifdef ENONET
    case ENONET:
#endif
        return true;

    default:
        return false;
    }
}

/*----------------------------------------------------------------------------*/

/* Takes the error pending at fd (SO_ERROR clears it), and writes it to
 * *error (errno of getsockopt if fd is no socket any more).
 * @return true if the socket can stay in use. false if the error is not a
 * transient one, or if fd is no socket any more. */
static inline bool ov_rtp_socket_error_take_pending(int fd, int *error) {

    int pending = 0;
    socklen_t len = sizeof(pending);

    if (0 != getsockopt(fd, SOL_SOCKET, SO_ERROR, &pending, &len)) {
        *error = errno;
        return false;
    }

    *error = pending;
    return ov_rtp_socket_error_is_transient(pending);
}

/*----------------------------------------------------------------------------*/
#endif
