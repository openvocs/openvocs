/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_ice_base_core.c
        @author         Markus

        @date           2024-09-18

        ICE base lifecycle, send helpers and external DTLS/RTP/RTCP/STUN dispatch.

        ------------------------------------------------------------------------
*/
#include "ov_ice_base_internal.h"
#include <errno.h>
#include <inttypes.h>
#include <ov_base/ov_time.h>
#include <ov_encryption/ov_dtls.h>
#include <sys/socket.h>
#include <sys/uio.h>

/* At most one log message for packets of unknown addresses each second */
#define FOREIGN_LOG_USECS 1000000

/*----------------------------------------------------------------------------*/

bool ov_ice_base_i_pair_on_path(const ov_ice_base *base, const ov_ice_pair *pair) {

    /* The pairs a packet at `base` is for: the ones of the relayed
     * candidate if it arrived over the TURN server, the ones which use the
     * socket itself otherwise. */

    if (!base || !pair || !pair->local)
        return false;

    if (base->relay)
        return (pair->local == base->relay);

    return (pair->local->base == base) && (OV_ICE_RELAYED != pair->local->type);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_base_i_sender_is_server(const ov_ice_candidate *candidate,
                             const ov_socket_data *remote) {

    // the address of the server was resolved when gathering started
    return (candidate->server.socket.port == remote->port) &&
           (0 == strncmp(candidate->server.socket.host, remote->host,
                         OV_HOST_NAME_MAX));
}

/*----------------------------------------------------------------------------*/

bool ov_ice_base_i_response_is_for_base(const ov_ice_base *base, void *data,
                                 const ov_socket_data *remote) {

    /* Transactions are kept for all sessions of the ice instance. A
     * response is for `base` if it came from where the request went: the
     * STUN server of a candidate of this base, the remote candidate of a
     * pair of this stream on this path. Otherwise the pair of some other
     * session ended up within the valid list or as the selected pair of
     * this stream and was used after it was freed with its session. */

    ov_ice_candidate *candidate = ov_ice_candidate_cast(data);

    if (candidate)
        return (candidate->base == base) && ov_ice_base_i_sender_is_server(candidate, remote);

    ov_ice_pair *pair = ov_ice_pair_cast(data);

    if (!pair || !pair->remote || (pair->stream != base->stream))
        return false;

    if (!ov_ice_base_i_pair_on_path(base, pair))
        return false;

    return (pair->remote->port == remote->port) &&
           (0 == strncmp(pair->remote->addr, remote->host, OV_HOST_NAME_MAX));
}

/*----------------------------------------------------------------------------*/

ssize_t ov_ice_base_i_send_to_server(ov_ice_base *base,
                              const ov_ice_candidate *candidate,
                              const uint8_t *buffer, size_t size) {

    struct sockaddr_storage dest = {0};

    if (!ov_socket_fill_sockaddr_storage(&dest, base->local.data.sa.ss_family,
                                         candidate->server.socket.host,
                                         candidate->server.socket.port))
        return -1;

    socklen_t len = sizeof(struct sockaddr_in);
    if (dest.ss_family == AF_INET6)
        len = sizeof(struct sockaddr_in6);

    return sendto(base->socket, buffer, size, 0, (struct sockaddr *)&dest, len);
}

/*----------------------------------------------------------------------------*/

ssize_t ov_ice_base_i_send(ov_ice_base *base, const ov_socket_data *remote,
                         const uint8_t *buffer, size_t size) {

    /* To `remote`, the way its packet arrived */

    if (base->relay) {

        uint8_t out[OV_UDP_PAYLOAD_OCTETS] = {0};
        uint8_t transaction_id[13] = {0};
        uint8_t *next = NULL;

        if (!ov_stun_frame_generate_transaction_id(transaction_id))
            return -1;

        if (!ov_turn_create_send(out, OV_UDP_PAYLOAD_OCTETS, &next,
                                 transaction_id, &remote->sa, buffer, size,
                                 false))
            return -1;

        return ov_ice_base_i_send_to_server(base, base->relay, out, (size_t)(next - out));
    }

    socklen_t len = sizeof(struct sockaddr_in);
    if (remote->sa.ss_family == AF_INET6)
        len = sizeof(struct sockaddr_in6);

    return sendto(base->socket, buffer, size, 0,
                  (const struct sockaddr *)&remote->sa, len);
}

/*----------------------------------------------------------------------------*/

static bool io_external_ssl(ov_ice_base *base, const uint8_t *buffer,
                            size_t size, const ov_socket_data *remote) {

    OV_ASSERT(base);
    OV_ASSERT(remote);

    if (!base || !remote)
        goto error;

    ov_ice_stream *stream = base->stream;

    /* DTLS is accepted from the addresses of the remote candidates only.
     * The pair of this socket is preferred, the selected pair first. */

    ov_ice_pair *match = NULL;
    ov_ice_pair *pair = stream->pairs;

    while (pair) {

        if (pair->remote && pair->local &&
            ((NULL != base->relay) == (OV_ICE_RELAYED == pair->local->type)) &&
            (!base->relay || (pair->local == base->relay)) &&
            (pair->remote->port == remote->port) &&
            (0 ==
             strncmp(pair->remote->addr, remote->host, OV_HOST_NAME_MAX))) {

            if (pair == stream->selected) {
                match = pair;
                break;
            }

            if (!match ||
                ((match->local->base != base) && (pair->local->base == base)))
                match = pair;
        }

        pair = ov_node_next(pair);
    }

    if (!match) {

        /* Anybody may send to the port: a line for each packet filled the
         * log, and delayed the media */
        uint64_t now = ov_time_get_current_time_usecs();
        base->foreign.count++;

        if (now - base->foreign.logged_usec >= FOREIGN_LOG_USECS) {
            ov_log_error("got input from %s:%i, not a valid remote candidate "
                         "(%" PRIu64 " since the last message)",
                         remote->host, remote->port, base->foreign.count);
            base->foreign.logged_usec = now;
            base->foreign.count = 0;
        }

        goto ignore;
    }

    /* A DTLS association is the one of the address which started it: it is
     * held by a pair of that address, and gets what that address sends.
     * There was one association for the stream, whoever started it: with a
     * pair for some address (a captured Binding request sent again from
     * there) and a handshake which is not completed, the ClientHello of
     * the peer was given to the association of somebody else, and never
     * answered. A verified association moves to the selected pair. */

    ov_ice_pair *own = match->dtls.ssl ? match : NULL;

    for (pair = stream->pairs; pair && !own; pair = ov_node_next(pair)) {

        if (pair->dtls.ssl && pair->remote &&
            (pair->remote->port == remote->port) &&
            (0 == strncmp(pair->remote->addr, remote->host, OV_HOST_NAME_MAX)))
            own = pair;
    }

    /* Somebody else sent a ClientHello with the address of the peer: it does
     * not keep the one of the peer out (for OV_ICE_PAIR_HANDSHAKE_USEC) */
    if (own && ov_ice_pair_dtls_is_unfinished(own) &&
        ov_dtls_starts_other_handshake(own->dtls.ssl, buffer, size))
        return ov_ice_pair_handshake_passive(own, buffer, size);

    if (own &&
        (own->dtls.handshaked || (OV_ICE_DTLS_ACTIVE == own->dtls.type)))
        return ov_ice_pair_dtls_io(own, buffer, size);

    /* The client waits for the answer to its ClientHello: whatever arrives
     * before it sent one is not for it */

    if (OV_ICE_DTLS_ACTIVE == stream->type)
        goto ignore;

    if (own)
        match = own;

    if (!own && (match == stream->selected)) {

        /* The selected pair has no association yet. The peer may have
         * started its handshake over another pair before this one was
         * selected, and go on from here: with its next flight, or with its
         * ClientHello again (after a HelloVerifyRequest or a
         * HelloRetryRequest of the other address, or sent again). Such a
         * ClientHello has the random of the handshake it belongs to (RFC
         * 8446 4.1.2, RFC 6347 4.2.1).
         *
         * The random alone does not tell whose handshake it is: whoever
         * reads along gets the random of the first ClientHello of the peer
         * and starts a handshake of that random at a pair of its own (with
         * a cookie of its own address). The ClientHello of the peer was
         * given to that handshake and never answered. So a ClientHello
         * which starts a handshake (message_seq 0), or returns a cookie of
         * the address of this pair, is always one of this pair
         * (ov_ice_pair_dtls_hello_is_own).
         *
         * A ClientHello which returns the cookie of another address (the
         * peer got its HelloVerifyRequest there, and this pair was
         * selected then) is one of the handshake of its random only if
         * that handshake is the one of the address of the cookie
         * (ov_ice_pair_dtls_has_client_hello); else it starts the
         * handshake of this pair, which takes that cookie
         * (ov_ice_dtls_cookie_verify).
         *
         * What does not start a handshake of its own is offered to the
         * handshakes of the stream which are not done. Only the one it
         * belongs to takes it (and moves here once it is done); a record
         * of another handshake is dropped by OpenSSL, or fails that
         * handshake, which is dropped then - never completed. */

        bool is_new = (NULL != ov_dtls_client_hello_random(buffer, size));
        bool is_own =
            is_new && ov_ice_pair_dtls_hello_is_own(match, buffer, size);

        for (pair = stream->pairs; pair && is_new && !is_own;
             pair = ov_node_next(pair)) {

            if (ov_ice_pair_dtls_is_unfinished(pair) &&
                ov_ice_pair_dtls_has_client_hello(pair, buffer, size))
                is_new = false;
        }

        if (!is_new) {

            pair = stream->pairs;

            while (pair && stream->selected && !stream->selected->dtls.ssl) {

                ov_ice_pair *next = ov_node_next(pair);

                if (ov_ice_pair_dtls_is_unfinished(pair))
                    ov_ice_pair_dtls_io(pair, buffer, size);

                pair = next;
            }

            goto ignore;
        }
    }

    if (ov_ice_debug_dtls(base->stream->session->ice))
        ov_log_debug("DTLS handshake at pair %p %s|%i %s %" PRIu64
                     " %s:%i <-> %s:%i %s",
                     match, base->stream->session->uuid, base->stream->index,
                     ov_ice_candidate_type_to_string(match->local->type),
                     match->priority, match->local->addr, match->local->port,
                     match->remote->addr, match->remote->port,
                     ov_ice_pair_state_to_string(match->state));

    return ov_ice_pair_handshake_passive(match, buffer, size);

ignore:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* true if libsrtp has keys for the SSRC, of whichever stream of the
 * session */
static bool ssrc_in_use(ov_ice_session *session, uint32_t ssrc) {

    for (ov_ice_stream *stream = session->streams; stream;
         stream = ov_node_next(stream)) {

        if (ssrc == stream->local.ssrc)
            return true;

        if ((0 != stream->remote.ssrc) && (ssrc == stream->remote.ssrc))
            return true;

        if (stream->remote.ssrc_is_seen && (ssrc == stream->remote.ssrc_seen))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* true if `remote` is an address the peer was seen at: the remote candidate
 * of the selected pair, or of a pair whose connectivity check succeeded
 * (answered with the password of the peer), on the path the packet took */
static bool sender_is_checked(const ov_ice_base *base,
                              const ov_socket_data *remote) {

    const ov_ice_stream *stream = base->stream;

    for (const ov_ice_pair *pair = stream->pairs; pair;
         pair = ov_node_next((void *)pair)) {

        if (!pair->remote)
            continue;

        if ((pair != stream->selected) && (OV_ICE_PAIR_SUCCESS != pair->state))
            continue;

        if (!ov_ice_base_i_pair_on_path(base, pair))
            continue;

        if ((pair->remote->port == remote->port) &&
            (0 == strncmp(pair->remote->addr, remote->host, OV_HOST_NAME_MAX)))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool io_external_rtp(ov_ice_base *base, uint8_t *buffer, size_t size,
                            const ov_socket_data *remote) {

    if (!base || !buffer || !size || !remote)
        goto error;

    ov_ice_stream *stream = base->stream;

    // RTP header
    if ((size < 12) || (size > INT_MAX))
        goto ignore;

    int l = (int)size;

    srtp_t srtp_session = stream->session->srtp.session;

    if (!srtp_session)
        goto error;

    /* Keys of a stream which failed, or which are being set, are not used
     * (keys left behind within libsrtp are not decrypted with) */
    if (OV_ICE_COMPLETED != stream->srtp)
        goto ignore;

    /* A peer which did not announce its SSRC is taken with whatever SSRC
     * it uses, and libsrtp keeps a state for each one: with a new one in
     * each packet, they grew without end, and each packet of the session
     * walked through them. The first one authenticated is the one of the
     * stream. */

    uint32_t ssrc = 0;
    memcpy(&ssrc, buffer + 8, 4);
    ssrc = ntohl(ssrc);

    bool any_ssrc = (0 == stream->remote.ssrc);

    // unprotected while its SSRC is learned
    bool learned = false;

    if (any_ssrc) {

        if (stream->remote.ssrc_is_seen) {

            if (ssrc != stream->remote.ssrc_seen)
                goto ignore;

        } else {

            /* The SRTP session is shared by the streams of the ICE
             * session, each one with keys of its own: the keys of this
             * one are added for the SSRC of the first packet authenticated
             * with them. An SSRC which is in use within
             * the session is not added: the packet is dropped. (libsrtp
             * takes an SSRC twice, and removes whichever it finds: the
             * keys of the stream the SSRC is of.) */

            if (ssrc_in_use(stream->session, ssrc))
                goto ignore;

            /* Media is sent over pairs whose check succeeded (RFC 8445
             * 12.1), so this is where the first packet of the peer comes
             * from. The address is no proof of the peer (UDP is spoofed):
             * the packet is probed with the keys of the stream, which
             * costs no key derivation and changes nothing within libsrtp
             * for a packet which fails. No packet is skipped, so garbage
             * of a spoofed address cannot crowd out the peer's first one
             * (see ov_ice_srtp_probe). Only an SSRC the peer authenticated
             * gets keys of its own. */

            if (!sender_is_checked(base, remote))
                goto ignore;

            if (!ov_ice_srtp_learn(srtp_session, &stream->remote.ssrc_probe,
                                   &stream->local.policy, buffer, &l))
                goto ignore;

            /* The SSRC learned is kept in remote.ssrc_seen only: the
             * policy stays the one for any SSRC until an answer announces
             * one (stream_set_remote_ssrc). ov_ice_proxy keeps it in its
             * policy as well, see ov_ice/README. */

            stream->remote.ssrc_seen = ssrc;
            stream->remote.ssrc_is_seen = true;
            learned = true;
        }

    } else if (ssrc != stream->remote.ssrc) {
        goto ignore;
    }

    if (!learned &&
        (srtp_err_status_ok != srtp_unprotect(srtp_session, buffer, &l)))
        goto ignore;

    // what is left without the authentication tag
    if (l < 12)
        goto ignore;

    /* We change the SSRC to the proxy SSRC and forward the RTP Frame
     * internal */

    uint32_t u32 = htonl(stream->local.ssrc);
    memcpy(buffer + 8, &u32, 4);

    /* Forward to callback */

    ov_ice_stream_io_callback(stream->session->ice, stream->session->uuid,
                              stream->index, buffer, (size_t)l);
ignore:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

static bool io_external_stun(ov_ice_base *base, uint8_t *buffer, size_t size,
                             const ov_socket_data *remote) {

    size_t attr_size = IMPL_STUN_ATTR_FRAMES;
    uint8_t *attr[attr_size];
    memset(attr, 0, attr_size * sizeof(uint8_t *));

    if (!base || !buffer || !size || !remote)
        goto error;

    uint16_t method = ov_stun_frame_get_method(buffer, size);

    if (!ov_stun_frame_is_valid(buffer, size))
        goto ignore;

    if (!ov_stun_frame_has_magic_cookie(buffer, size))
        goto ignore;

    if (!ov_stun_frame_slice(buffer, size, attr, attr_size))
        goto ignore;

    if (!ov_stun_check_fingerprint(buffer, size, attr, attr_size, false))
        goto ignore;

    // a peer is no TURN server
    if (base->relay && (STUN_BINDING != method))
        goto ignore;

    switch (method) {

    case STUN_BINDING:
        return ov_ice_base_i_stun_process(base, remote, buffer, size, attr,
                                    attr_size);

    case TURN_ALLOCATE:
        return ov_ice_base_i_turn_process_allocate(base, remote, buffer, size, attr,
                                             attr_size);

    case TURN_REFRESH:
        return ov_ice_base_i_turn_process_refresh(base, remote, buffer, size, attr,
                                            attr_size);

    case TURN_DATA:
        return ov_ice_base_i_turn_process_data(base, remote, buffer, size, attr,
                                         attr_size);

    case TURN_CREATE_PERMISSION:
        return ov_ice_base_i_turn_process_create_permission(base, remote, buffer,
                                                      size, attr, attr_size);

    default:

        /* what anybody sends: no error of this side, and no log line
         * for each packet of a flood */
        ov_log_debug("ignoring unrecognized STUN method %" PRIu16, method);
    }

ignore:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* (Tests: calls of srtp_unprotect_rtcp, an RTCP packet dropped before it is
 * not counted) */
static size_t g_rtcp_unprotect_calls = 0;

static bool io_external_rtcp(ov_ice_base *base, uint8_t *buffer, size_t size,
                             const ov_socket_data *remote) {

    /* RTCP shares the port with RTP (a=rtcp-mux). It is authenticated and
     * decrypted as RTCP, and that is it: there is no user for the reports
     * of the peer. (As RTP it had failed its authentication, and the
     * replay protection of SRTCP never saw it.) */

    if (!base || !buffer || !remote)
        goto error;

    // header and SSRC, SRTCP index, at least some tag
    if ((size < 8 + 4 + 4) || (size > INT_MAX))
        goto ignore;

    if (!sender_is_checked(base, remote))
        goto ignore;

    ov_ice_stream *stream = base->stream;
    if (!stream || (OV_ICE_COMPLETED != stream->srtp))
        goto ignore;

    /* Verify RTCP sender SSRC ownership before invoking libsrtp on the
     * session-wide srtp_t shared across streams. */
    uint32_t ssrc = 0;
    memcpy(&ssrc, buffer + 4, 4);
    ssrc = ntohl(ssrc);

    if (0 != stream->remote.ssrc) {
        if (ssrc != stream->remote.ssrc)
            goto ignore;
    } else if (!stream->remote.ssrc_is_seen ||
               (ssrc != stream->remote.ssrc_seen)) {
        goto ignore;
    }

    srtp_t srtp_session = stream->session->srtp.session;
    if (!srtp_session)
        goto ignore;

    int l = (int)size;

    ++g_rtcp_unprotect_calls;
    if (srtp_err_status_ok != srtp_unprotect_rtcp(srtp_session, buffer, &l))
        goto ignore;

ignore:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool io_external(int socket, uint8_t events, void *userdata) {

    /*
     *      ANY IO recevied from external
     */

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};

    ov_socket_data remote = {};
    socklen_t src_addr_len = sizeof(remote.sa);

    ov_ice_base *base = ov_ice_base_cast(userdata);

    if (!base)
        goto error;

    OV_ASSERT(socket == base->socket);

    if (socket < 0)
        goto error;

    if ((events & OV_EVENT_IO_CLOSE) || (events & OV_EVENT_IO_ERR)) {

        ov_log_error("ICE BASE %i - closing", socket);

        /* The pair in use is gone with its base: there is no media any more,
         * which the session has to tell. */
        ov_ice_stream *stream = base->stream;
        const bool in_use = stream && stream->selected;
        ov_ice_session *session = stream ? stream->session : NULL;

        base = ov_ice_base_free(base);

        if (in_use && !stream->selected && session &&
            (OV_ICE_FAILED != session->state)) {

            session->state = OV_ICE_FAILED;
            ov_ice_session_drop_later(session);
            ov_ice_session_state_callback(session->ice, session->uuid,
                                          session->state);
        }

        return true;

    } else if ((events & OV_EVENT_IO_OUT)) {

        ov_log_warning("ICE BASE %i - unexpected OV_EVENT_IO_OUT event", socket);
        return true;
    }

    OV_ASSERT(events & OV_EVENT_IO_IN);

    /* recvmsg: a datagram larger than the buffer is cut, which recvfrom
     * does not tell (MSG_TRUNC of its flags is Linux only). A cut one is
     * dropped: DTLS records or SRTP of it failed anyway, a STUN message
     * cut at an attribute border would be parsed without its rest. */

    struct iovec iov = {.iov_base = buffer, .iov_len = OV_UDP_PAYLOAD_OCTETS};

    struct msghdr msg = {.msg_name = &remote.sa,
                         .msg_namelen = src_addr_len,
                         .msg_iov = &iov,
                         .msg_iovlen = 1};

    ssize_t bytes = 0;
    do {
        msg.msg_namelen = src_addr_len;
        msg.msg_flags = 0;
        bytes = recvmsg(socket, &msg, 0);
    } while ((bytes < 0) && (EINTR == errno));

    if (bytes < 1)
        goto error;

    if (msg.msg_flags & MSG_TRUNC) {
        ov_log_debug("ICE BASE %i - dropped datagram larger than %i bytes",
                     socket, OV_UDP_PAYLOAD_OCTETS);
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

    /* Whatever is done with the packet uses the session: if it is to be
     * dropped (by a callback, or because it failed), then once this is
     * done. */

    ov_ice *ice = base->stream->session->ice;
    bool result = true;

    ov_ice_callback_enter(ice);

    base->relay = NULL;
    result = ov_ice_base_i_io_dispatch(base, buffer, (size_t)bytes, &remote);

    ov_ice_callback_leave(ice);

    return result;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_base_i_io_dispatch(ov_ice_base *base, uint8_t *buffer, size_t bytes,
                        const ov_socket_data *remote) {

    /* A packet of `remote`: read from the socket, or taken out of a Data
     * indication of a TURN server (base->relay is set then) */

    if (!base || !buffer || (bytes < 1) || !remote)
        return false;

    if (buffer[0] <= 3)
        return io_external_stun(base, buffer, bytes, remote);

    if (buffer[0] <= 63 && buffer[0] >= 20)
        return io_external_ssl(base, buffer, bytes, remote);

    if (buffer[0] <= 191 && buffer[0] >= 128) {

        /* RTP or RTCP, told apart by what is the payload type of RTP:
         * the packet types of RTCP are 192 - 223 (RFC 5761 4) */

        if ((bytes > 1) && (buffer[1] >= 192) && (buffer[1] <= 223))
            return io_external_rtcp(base, buffer, bytes, remote);

        return io_external_rtp(base, buffer, bytes, remote);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

ov_ice_base *ov_ice_base_create(ov_ice_stream *stream, int socket) {

    /* The base owns the socket once it is created. If that fails the
     * socket still is the one of the caller. */

    ov_ice_base *base = NULL;
    bool registered = false;

    if (!stream || (socket < 0))
        goto error;

    ov_event_loop *loop = ov_ice_get_event_loop(stream->session->ice);
    if (!loop)
        goto error;

    base = calloc(1, sizeof(ov_ice_base));
    if (!base)
        goto error;

    base->node.type = OV_ICE_BASE_MAGIC_BYTES;
    base->socket = socket;
    base->stream = stream;
    ov_id_fill_with_uuid(base->uuid);

    base->candidates = ov_linked_list_create((ov_list_config){0});
    if (!base->candidates)
        goto error;

    if (!ov_socket_get_data(base->socket, &base->local.data, NULL))
        goto error;

    if (!ov_node_push((void **)&stream->bases, base))
        goto error;

    ov_ice_candidate *candidate = ov_ice_candidate_create(stream);
    if (!candidate)
        goto error;

    candidate->type = OV_ICE_HOST;
    snprintf(candidate->addr, OV_HOST_NAME_MAX, "%s", base->local.data.host);

    candidate->transport = UDP;
    candidate->port = base->local.data.port;
    candidate->component_id = 1;
    candidate->base = base;
    candidate->server.timer.keepalive = OV_TIMER_INVALID;
    candidate->gathering = OV_ICE_GATHERING_SUCCESS;

    // in the list of the base: freed with it
    if (!ov_list_push(base->candidates, candidate)) {
        candidate->base = NULL;
        candidate = ov_ice_candidate_free(candidate);
        goto error;
    }

    if (!ov_node_push((void **)&stream->candidates.local, candidate))
        goto error;

    ov_ice_candidate_calculate_priority(
        candidate, (uint32_t)ov_ice_get_interfaces(base->stream->session->ice));

    uint8_t event = OV_EVENT_IO_IN | OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE;

    if (!loop->callback.set(loop, base->socket, event, base, io_external))
        goto error;

    registered = true;

    if (!ov_ice_session_set_foundation(base->stream->session, candidate))
        goto error;

    ov_log_debug("created ICE base at %s:%i", base->local.data.host,
                 base->local.data.port);

    return base;
error:

    if (base) {

        if (registered)
            loop->callback.unset(loop, base->socket, NULL);

        // not closed: of the caller
        base->socket = -1;
        ov_ice_base_free(base);
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_ice_base *ov_ice_base_cast(const void *data) {

    if (!data)
        goto error;

    ov_node *node = (ov_node *)data;

    if (node->type == OV_ICE_BASE_MAGIC_BYTES)
        return (ov_ice_base *)data;
error:
    return NULL;
}


/*----------------------------------------------------------------------------*/

void *ov_ice_base_free(void *self) {

    ov_ice_base *base = ov_ice_base_cast(self);
    if (!base)
        return self;

    // with the socket still open
    ov_ice_base_i_turn_deallocate(base);

    /* The loop calls io_external with the base for whatever arrives at the
     * socket: neither MUST outlive the base. */

    if (-1 < base->socket) {

        ov_event_loop *loop = NULL;

        if (base->stream && base->stream->session)
            loop = ov_ice_get_event_loop(base->stream->session->ice);

        if (loop)
            loop->callback.unset(loop, base->socket, NULL);

        close(base->socket);
        base->socket = -1;
    }

    if (base->stream)
        ov_node_remove_if_included((void **)&base->stream->bases, base);

    // a candidate removes itself from the lists of base and stream
    ov_ice_candidate *candidate = ov_list_pop(base->candidates);
    while (candidate) {

        candidate = ov_ice_candidate_free(candidate);
        candidate = ov_list_pop(base->candidates);
    }

    base->candidates = ov_list_free(base->candidates);
    base = ov_data_pointer_free(base);
    return NULL;
}

/*----------------------------------------------------------------------------*/
