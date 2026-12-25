/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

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

        @file   ov_rtp_app.h
        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

        ------------------------------------------------------------------------
*/
#ifndef OV_RTP_APP_H
#define OV_RTP_APP_H
/*----------------------------------------------------------------------------*/

#include <ov_base/ov_constants.h>
#include <ov_net/ov_event_loop.h>
#include "ov_rtp_frame.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

struct ov_rtp_app;
/**
 * Opaque RTP application handle managing an RTP socket on an event loop.
 */
typedef struct ov_rtp_app ov_rtp_app;

/**
 * Configuration for creating an ov_rtp_app instance.
 */
typedef struct {

    bool multicast;                     /**< True to join rtp_socket as a multicast group. */
    ov_socket_configuration rtp_socket; /**< Local socket configuration for RTP traffic. */
    /**
     * Callback invoked for each received RTP frame, in the thread of the
     * event loop. The frame becomes the handler's: it must free it
     * (ov_rtp_frame_free) or hand it on, also if it fails. The return value
     * is ignored.
     */
    bool (*rtp_handler)(ov_rtp_frame *rtp_frame, void *userdata);
    void *rtp_handler_userdata;         /**< Opaque user pointer passed to rtp_handler. */

    /**
     * Optional: called in the thread of the event loop when the socket was
     * taken out of the event loop (see ov_rtp_app_create), with the
     * rtp_handler_userdata: no frame is received any more. error is the
     * error of the socket (an errno value), 0 if the peer hung up. The app
     * MAY be freed within.
     */
    void (*socket_dropped)(int fd, int error, void *userdata);

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_rtp_app_config;

/*----------------------------------------------------------------------------*/

/**
 * Create and start an RTP application attached to the given event loop.
 *
 * Errors of the socket (same policy as ov_rtp_buffering_io): a transient
 * error - ECONNREFUSED (the answer to a datagram sent from this socket to a
 * port nobody listens at), EAGAIN, EINTR, ENOBUFS, EHOSTUNREACH,
 * ENETUNREACH - is cleared and the socket stays in use. With any other
 * error the socket is taken out of the event loop: no frame is received any
 * more, the handler is not told, cfg.socket_dropped is (if set). The socket
 * stays open (and usable to send from) until ov_rtp_app_free.
 */
ov_rtp_app *ov_rtp_app_create(ov_event_loop *loop, ov_rtp_app_config cfg);

/**
 * Stop and free an RTP application instance, returning NULL.
 */
ov_rtp_app *ov_rtp_app_free(ov_rtp_app *self);

/*----------------------------------------------------------------------------*/

/**
 * Retrieve the bound local RTP socket configuration.
 */
bool ov_rtp_app_get_rtp_socket(ov_rtp_app const *self,
                               ov_socket_configuration *scfg);

/**
 * Return the file descriptor of the underlying RTP socket, or -1 on error.
 */
int ov_rtp_app_get_rtp_sd(ov_rtp_app const *self);

/*----------------------------------------------------------------------------*/

/**
 * Send an RTP frame over sd_to_send_from to the specified sockaddr destination.
 */
bool ov_rtp_app_send_to_sockaddr(int sd_to_send_from, ov_rtp_frame const *frame,
                                 struct sockaddr *dest, socklen_t dest_len);

/**
 * IP address family selector for sending RTP frames.
 */
typedef enum {
    IPV4 = AF_INET,  /**< IPv4 address family (AF_INET). */
    IPV6 = AF_INET6, /**< IPv6 address family (AF_INET6). */
} ov_ip_version;

/**
 * Send an RTP frame over sd_to_send_from to a target socket configuration.
 */
bool ov_rtp_app_send_socket(int sd_to_send_from, ov_rtp_frame const *frame,
                            ov_socket_configuration target,
                            ov_ip_version ip_version);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
