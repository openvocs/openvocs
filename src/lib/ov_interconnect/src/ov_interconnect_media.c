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
        @file           ov_interconnect_media.c
        @author         Töpfer, Markus

        @date           2026-01-15

        External UDP/STUN/DTLS/SRTP and loop media IO.

        ------------------------------------------------------------------------
*/
#include "ov_interconnect_internal.h"
#include <errno.h>


/*
 *      ------------------------------------------------------------------------
 *
 *      #IO FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/* buffer of size bytes with a message of bytes */
static bool io_stun(ov_interconnect *self, int socket, uint8_t *buffer,
                    size_t size, size_t bytes, ov_socket_data *remote) {

    socklen_t len = sizeof(struct sockaddr_in);
    if (remote->sa.ss_family == AF_INET6)
        len = sizeof(struct sockaddr_in6);

    if (!ov_stun_frame_is_valid(buffer, bytes))
        goto ignore;
    if (!ov_stun_frame_has_magic_cookie(buffer, bytes))
        goto ignore;
    if (ov_stun_frame_class_is_success_response(buffer, bytes)) {

        if (!ov_stun_method_is_binding(buffer, bytes))
            goto ignore;

        ov_log_debug("Received STUN response from %s:%i", remote->host,
                     remote->port);

        ov_interconnect_session *session =
            ov_interconnect_i_get_session_by_media_remote(self, remote);
        if (!session)
            goto ignore;

        /* Whoever is on the path reads the transaction id of a request and
         * sends from the address of the remote: only a response with the
         * MESSAGE-INTEGRITY of the session is an answer of the remote. */

        if (!ov_interconnect_session_keepalive_verify(session, buffer,
                                                      bytes)) {
            ov_log_debug("STUN response from %s:%i without valid "
                         "MESSAGE-INTEGRITY - ignoring",
                         remote->host, remote->port);
            goto ignore;
        }

        uint8_t *tx_id = ov_stun_frame_get_transaction_id(buffer, bytes);
        if (tx_id)
            ov_interconnect_session_check_keepalive_response(session, tx_id,
                                                             12);

        goto ignore;
    }
    if (!ov_stun_frame_class_is_request(buffer, bytes))
        goto ignore;
    if (!ov_stun_method_is_binding(buffer, bytes))
        goto ignore;

    /* Binding requests are the keepalive of a session, which is sent to
     * the media address of the remote of the session. Anybody else got an
     * answer to whatever (spoofed) address the request came from. */

    ov_interconnect_session *session =
        ov_interconnect_i_get_session_by_media_remote(self, remote);

    if (!session)
        goto ignore;

    if (!ov_interconnect_session_keepalive_verify(session, buffer, bytes)) {
        ov_log_debug("STUN request from %s:%i without valid "
                     "MESSAGE-INTEGRITY - ignoring",
                     remote->host, remote->port);
        goto ignore;
    }

    if (!ov_stun_frame_set_success_response(buffer, bytes))
        goto error;

    /* The address is written behind the header, whatever the length of
     * the request was: a request without attributes (20 bytes) had no
     * space for it and was not answered. */

    if (size < 20)
        goto error;

    if (!ov_stun_xor_mapped_address_encode(buffer + 20, size - 20, buffer,
                                           NULL, &remote->sa))
        goto error;

    size_t out = 20 + ov_stun_xor_mapped_address_encoding_length(&remote->sa);

    if (out > size)
        goto error;

    if (!ov_stun_frame_set_length(buffer, size, (uint16_t)(out - 20)))
        goto error;

    // just to be sure, we nullify the rest of the request
    if (bytes > out)
        memset(buffer + out, 0, bytes - out);

    // signed with the key of the session, if it has one
    uint8_t *next = NULL;

    if (!ov_interconnect_session_keepalive_sign(session, buffer, size,
                                                buffer + out, &next))
        goto error;

    out = (size_t)(next - buffer);

    ssize_t send = sendto(socket, buffer, out, 0,
                          (const struct sockaddr *)&remote->sa, len);

    ov_log_debug("Send STUN response to %s:%i", remote->host, remote->port);
    UNUSED(send);
ignore:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool io_external_media_rtp(ov_interconnect *self, uint8_t *buffer,
                                  size_t bytes, ov_socket_data *remote) {

    ov_interconnect_session *session = NULL;

    if (!self || !buffer || !bytes || !remote)
        goto error;

    session = ov_interconnect_i_get_session_by_media_remote(self, remote);
    if (!session) {

        ov_log_debug("Got RTP from %s:%i - no session ignoring", remote->host,
                     remote->port);

        goto done;
    }

    ov_interconnect_session_media_io_external(session, buffer, bytes, remote);

done:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool io_external_media_ssl(ov_interconnect *self, uint8_t *buffer,
                                  size_t bytes, ov_socket_data *remote) {

    ov_interconnect_session *session = NULL;

    if (!self || !buffer || !bytes || !remote)
        goto error;

    session = ov_interconnect_i_get_session_by_media_remote(self, remote);
    if (!session) {

        ov_log_debug("Got SSL from %s:%i - no session ignoring", remote->host,
                     remote->port);

        goto done;
    }

    ov_interconnect_session_media_io_ssl_external(session, buffer, bytes,
                                                  remote);

done:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_i_io_external_media(int socket, uint8_t events, void *userdata) {

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS + SRTP_MAX_TRAILER_LEN] = {0};
    ov_socket_data remote = {};

    ov_interconnect *self = ov_interconnect_cast(userdata);
    if (!self)
        goto error;

    if ((events & OV_EVENT_IO_CLOSE) || (events & OV_EVENT_IO_ERR)) {

        // the socket stays in use: not called again for the same error
        ov_log_debug("%i - error %i", socket, ov_socket_take_error(socket));
        return true;
    }

    struct iovec iov = {.iov_base = buffer, .iov_len = sizeof(buffer)};
    struct msghdr msg = {0};
    ssize_t bytes = 0;

    do {
        memset(&msg, 0, sizeof(msg));
        msg.msg_name = &remote.sa;
        msg.msg_namelen = (socklen_t)sizeof(remote.sa);
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        bytes = recvmsg(socket, &msg, 0);
    } while ((bytes < 0) && (EINTR == errno));

    if (bytes < 1) {
        if ((bytes < 0) && ((errno == EAGAIN) || (errno == EWOULDBLOCK)))
            return true;
        goto error;
    }

    if (msg.msg_flags & MSG_TRUNC) {
        ov_log_debug("%i - dropped datagram larger than %zu bytes", socket,
                     sizeof(buffer));
        return true;
    }

    if (!ov_socket_parse_sockaddr_storage(&remote.sa, remote.host,
                                          OV_HOST_NAME_MAX, &remote.port))
        goto error;

    /*  -----------------------------------------------------------------
     *      RFC 7983 paket forwarding
     *
     *                        BYTE 1
     *                  +----------------+
     *                  |        [0..3] -+--> forward to STUN
     *                  |                |
     *                  |      [16..19] -+--> forward to ZRTP
     *                  |                |
     *      packet -->  |      [20..63] -+--> forward to DTLS
     *                  |                |
     *                  |      [64..79] -+--> forward to TURN Channel
     *                  |                |
     *                  |    [128..191] -+--> forward to RTP/RTCP
     *                  +----------------+
     *   -----------------------------------------------------------------
     *
     *      We will get ANY non STUN non DTLS data here.
     *
     *      If some SSL header is present,
     *      process SSL
     */

    if (buffer[0] <= 3)
        return io_stun(self, socket, buffer, sizeof(buffer), (size_t)bytes,
                       &remote);

    if (buffer[0] <= 63 && buffer[0] >= 20) {

        return io_external_media_ssl(self, buffer, (size_t)bytes, &remote);
    }

    if (buffer[0] <= 191 && buffer[0] >= 128) {

        return io_external_media_rtp(self, buffer, (size_t)bytes, &remote);
    }

    return true;
error:
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      IO FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

struct container1 {

    ov_interconnect *self;
    const ov_interconnect_loop *loop;
    uint8_t *buffer;
    size_t size;
};

/*----------------------------------------------------------------------------*/

static bool forward_loop_io_to_session(const void *key, void *val, void *data) {

    if (!key)
        return true;
    ov_interconnect_session *session = (ov_interconnect_session *)val;
    struct container1 *container = (struct container1 *)data;

    /* The result of one session is not the result of the others: a
     * session which failed to send ended the loop over the sessions, so
     * whatever session came after it got nothing. */

    ov_interconnect_session_forward_loop_io(session, container->loop,
                                            container->buffer, container->size);

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_loop_io(ov_interconnect *self, ov_interconnect_loop *loop,
                             uint8_t *buffer, size_t size) {

    if (!self || !loop || !buffer)
        goto error;

    struct container1 container = (struct container1){
        .self = self, .loop = loop, .buffer = buffer, .size = size};

    return ov_dict_for_each(self->session.by_media_remote, &container,
                            forward_loop_io_to_session);

error:
    return false;
}

