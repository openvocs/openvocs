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
        @file           ov_sip_transport.h
        @author         Markus Töpfer

        @date           2026-12-10

        Transport layer of SIP (RFC 3261 section 18) over UDP, TCP and TLS.

        Sending (18.1.1, 18.2.2)

            Requests are sent to a peer: over UDP as one datagram, over
            TCP and TLS over the connection to the peer, which is opened
            if there is none and reused as long as it is open. What is
            sent while a connection is opened is sent once it is open.

            Responses are sent the way their topmost Via and the source
            of the request say: over the connection the request was
            received at if it is still open, to the source of the request
            otherwise (TCP, TLS). Over UDP to "received" (and "rport",
            RFC 3581), to sent-by otherwise. "maddr" of the Via is
            ignored: a sender could have the response sent to a
            multicast group.

            A TLS connection is reused for the name only its certificate
            was verified for (domain of the peer).

        Receiving (18.1.2, 18.2.1, 18.3)

            Datagrams are one message each. Streams are framed with
            Content-Length, empty lines between messages are ignored, a
            double CRLF (keep alive ping of RFC 5626 3.5.1) is answered
            with a single CRLF. Messages which are no valid SIP
            (ov_sip_message_validate) are dropped: a request is answered
            with 400 (or 505), a connection which sends what cannot be
            framed is closed. The source of a datagram may be forged: a
            UDP source gets a few of these answers per second at most,
            and only a small number of sources at a time.

            The topmost Via of a request gets "received" if its sent-by
            is not the address the request came from, and the port within
            "rport" if the request asks for it (RFC 3581).

            A response whose topmost Via is not one of this transport
            (sent-by is not the own address) is dropped.

        All functions are to be called by the thread of the event loop,
        the callbacks are called by it.

        ------------------------------------------------------------------------
*/
#ifndef ov_sip_transport_h
#define ov_sip_transport_h

#include <ov_base/ov_constants.h>
#include <ov_io/ov_io.h>
#include <ov_net/ov_event_loop.h>
#include <ov_net/ov_socket.h>

#include "ov_sip_header.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Default max bytes of a message received over a stream (TCP, TLS), if
 * ov_sip_transport_config.message.buffer.max_size is 0 */
#define OV_SIP_TRANSPORT_STREAM_MAX_MESSAGE (64 * 1024)

/** SIP transport protocol type. */
typedef enum {

    OV_SIP_TRANSPORT_NONE = 0, /**< No transport */
    OV_SIP_TRANSPORT_UDP,      /**< UDP datagram transport */
    OV_SIP_TRANSPORT_TCP,      /**< TCP stream transport */
    OV_SIP_TRANSPORT_TLS       /**< TLS over TCP transport */

} ov_sip_transport_type;

/*----------------------------------------------------------------------------*/

/**
        The other end of a message: where a message is sent to, or where
        it was received from.
*/
typedef struct {

    ov_sip_transport_type transport; /**< Transport protocol */

    char host[OV_HOST_NAME_MAX];   /**< Numeric IPv4/IPv6 address (no brackets) */
    char domain[OV_HOST_NAME_MAX]; /**< Optional TLS SNI / verification hostname */
    uint16_t port;                 /**< Peer port */

    int socket;          /**< Connection socket FD for TCP/TLS (0 if none) */
    uint64_t connection; /**< Unique ov_io connection ID (0 if none) */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_sip_peer;

/*----------------------------------------------------------------------------*/

/** Opaque SIP transport layer handle. */
typedef struct ov_sip_transport ov_sip_transport;

/*----------------------------------------------------------------------------*/

/** Configuration for creating an ov_sip_transport instance. */
typedef struct {

    ov_event_loop *loop; /**< Event loop owning transport callbacks */

    /** Shared ov_io instance for TCP/TLS (mandatory if tcp or tls is set). */
    ov_io *io;

    ov_socket_configuration udp; /**< Optional local UDP socket config */
    ov_socket_configuration tcp; /**< Optional local TCP listener config */
    ov_socket_configuration tls; /**< Optional local TLS listener config */

    /** TLS certificate, key, and CA verification configuration. A listener
     * needs a CA, or no_client_cert; TLS to another host always needs one. */
    ov_io_ssl_config ssl;

    /** Optional public host or IP advertised in Via sent-by. */
    char public_host[OV_HOST_NAME_MAX];

    /** Parser limits for received messages (0 for defaults).
     *
     *  message.buffer.max_size 0: a message of a stream (TCP, TLS) is at
     *  most OV_SIP_TRANSPORT_STREAM_MAX_MESSAGE (64 KiB) - it is buffered
     *  for each connection until complete; one of a datagram is limited by
     *  the datagram. A larger max_size set here applies to streams too:
     *  keep it small (RFC 3261 messages are some KiB), each connection may
     *  hold that much. */
    ov_sip_message_config message;

    /** Time a connection has to be opened (0 for the default, 10 s). */
    uint64_t connect_timeout_usec;

    /** DSCP class of the signalling, 1 to 63 (0: not marked, more than 63
     * is an error). It marks the UDP socket, the TCP and TLS listeners, and
     * each connection, accepted or opened. An opened connection is marked
     * once the io handed it over: its first SYN may be unmarked. */
    uint8_t dscp;

    /** Transport event callbacks. */
    struct {

        void *userdata; /**< Opaque userdata passed to callbacks */

        /** Valid SIP message received (mandatory; callback owns msg). */
        void (*message)(void *userdata, ov_sip_message *msg,
                        const ov_sip_peer *source);

        /** Stream connection closed or failed to connect (optional). */
        void (*closed)(void *userdata, const ov_sip_peer *peer);

        /** For later versions, MUST be 0. */
        void (*reserved[4])(void);

    } callbacks; /**< Transport event callbacks */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_sip_transport_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a SIP transport layer instance. */
ov_sip_transport *ov_sip_transport_create(ov_sip_transport_config config);
/**
        Free a SIP transport layer instance and close its sockets.

        MUST be called in the thread of the event loop. Each lookup which
        is not answered gets its on_cancel within this call.

        Does not wait for the end of a lookup of a name (see
        ov_sip_transport_resolve_async): each of the two resolvers waits up
        to 50 ms for its workers. A worker which is still within the resolver
        of the system then is detached, it drops its result and frees what
        is left on its own (see ov_socket_async_free).

        Within a callback of the transport it is closed at once, its memory
        is released when the callback returned.

        @returns NULL, self if it is no transport
*/
ov_sip_transport *ov_sip_transport_free(ov_sip_transport *self);
/** Safely cast an opaque pointer to ov_sip_transport. */
ov_sip_transport *ov_sip_transport_cast(const void *self);

/*----------------------------------------------------------------------------*/

/** Return the canonical SIP transport token ("UDP", "TCP", "TLS"). */
const char *ov_sip_transport_type_to_string(ov_sip_transport_type type);

/** Parse "UDP", "tcp", "TLS" ... (case-insensitive) */
ov_sip_transport_type ov_sip_transport_type_from_pointer(ov_memory_pointer p);

/** TCP and TLS are reliable (RFC 3261: timers of transactions) */
bool ov_sip_transport_type_is_reliable(ov_sip_transport_type type);

/** Whether the transport has a local socket of that type */
bool ov_sip_transport_has(const ov_sip_transport *self,
                          ov_sip_transport_type type);

/*----------------------------------------------------------------------------*/

/**
        The sent-by of a Via for requests sent over a type of transport:
        public_host if configured, the address of the local socket
        otherwise, with the port of the local socket in both cases: a
        NAT in front of it has to use the same port.

        @param self     transport instance
        @param type     transport type to query
        @param host     buffer for the host, an IPv6 address is written
                        with brackets
        @param size     size of host
        @param port     optional output pointer for the local port
*/
bool ov_sip_transport_sent_by(const ov_sip_transport *self,
                              ov_sip_transport_type type, char *host,
                              size_t size, uint16_t *port);

/**
        Where to send a request for a URI (the procedures of RFC 3263
        without NAPTR and SRV: the address records of the host only).

        transport       TLS for a sips URI or transport=tls, the
                        transport parameter of the URI otherwise, UDP
                        without one (TCP if there is no UDP socket)
        host            the host of the URI: a numeric address (written as
                        the one of a sender is), a name is resolved
                        (blocking) to its first address. maddr is never
                        used: a multicast or unspecified one refuses the
                        URI, any other one is ignored. A multicast or
                        unspecified host refuses it as well.
        port            port of the URI, or the default of the transport

        The lookup of a name is done in the calling thread and blocks it
        as long as the resolver needs (seconds, if a name server does not
        answer): on the thread of the event loop nothing else is done
        meanwhile. It is meant for URIs of the configuration and of the
        user of the API (a registrar, the URI to call). For a URI which was
        taken from a received message (Contact, Record-Route) use
        ov_sip_transport_resolve_numeric and, for a name,
        ov_sip_transport_resolve_async: whoever sends the message chooses
        the name, and how long its lookup takes.

        @return false if the URI is no SIP URI, the transport is not
        configured, the host or maddr is a multicast or unspecified
        address, or the host cannot be resolved
*/
bool ov_sip_transport_resolve(const ov_sip_transport *self,
                              const ov_sip_uri *uri, ov_sip_peer *out);

/**
        Callback invoked on the event-loop thread when
        ov_sip_transport_resolve_async() finishes.

        @param userdata caller-provided context pointer
        @param ok       true if resolution succeeded, false otherwise
        @param peer     resolved peer (valid when ok is true)
*/
typedef void (*ov_sip_transport_resolve_cb)(void *userdata, bool ok,
                                            const ov_sip_peer *peer);

/**
        Resolve a SIP URI strictly without DNS (numeric IPv4/IPv6 literals
        only, see ov_sip_transport_resolve for maddr). Never blocks.

        @return false if the URI is invalid, transport is unavailable, or the
                host is a non-numeric hostname requiring DNS resolution
*/
bool ov_sip_transport_resolve_numeric(const ov_sip_transport *self,
                                      const ov_sip_uri *uri, ov_sip_peer *out);

/**
        Resolve a SIP URI asynchronously on a worker thread so the event-loop
        thread never blocks on DNS lookups (RFC 3263 host address lookup).
        For names of the configuration and of the user of the API (a
        registrar, the URI to call).

        The names of the application (and the sent-by of a response, see
        ov_sip_transport_send_response) go to one resolver with one worker
        and 64 lookups at most; the names of peers
        (ov_sip_transport_resolve_async_peer) to another one, so that they
        never wait behind each other. A worker gets one lookup at a time,
        the others wait in the transport (and take their slot). Each lookup
        is answered exactly once, always in the thread of the event loop
        and never within this call:

        - callback with the result, or with ok false if the name cannot be
          resolved, the resolver discarded the lookup, or it was not done
          within 10 seconds (counted from this call; the worker may still
          be busy with it then, and its slot stays taken until the worker is
          done; a lookup which still waited is dropped, its slot is free);
        - on_cancel instead, if the transport is freed before the answer
          (within ov_sip_transport_free, in the thread of the loop).

        @param self      transport instance
        @param uri       parsed SIP URI to resolve
        @param userdata  opaque context passed to callback / on_cancel
        @param callback  completion callback invoked on the event-loop thread
        @param on_cancel optional cleanup callback, see above
        @return true if queued, false on invalid input or no free slot
*/
bool ov_sip_transport_resolve_async(ov_sip_transport *self,
                                    const ov_sip_uri *uri, void *userdata,
                                    ov_sip_transport_resolve_cb callback,
                                    void (*on_cancel)(void *userdata));

/**
        Like ov_sip_transport_resolve_async, for a URI whose name a peer
        has chosen (Contact, Record-Route of a received message): such
        lookups are done by a resolver of their own, with 4 workers of its
        own and 32 lookups at most, so that names which take long to look
        up neither take the slots of the lookups of the application nor
        delay them.

        A peer chooses how long the lookup of its names takes, so:

        - a lookup which runs longer than 2 seconds lets the next one go
          to another worker (one lookup is handed on while the others run
          long, as long as a worker is free);
        - lookups of a name which a worker resolves wait for its result
          and get it (each with its own port), the name is not looked up
          twice at the same time;
        - a name whose lookup failed after 2 seconds or more, or which was
          not resolved within the 10 seconds, fails for 30 seconds without
          a lookup (still answered by the callback, never within this
          call), so do the lookups which waited for it.

        @return true if queued, false on invalid input, or if no slot is
        free for a name of a peer
*/
bool ov_sip_transport_resolve_async_peer(ov_sip_transport *self,
                                         const ov_sip_uri *uri, void *userdata,
                                         ov_sip_transport_resolve_cb callback,
                                         void (*on_cancel)(void *userdata));

/*----------------------------------------------------------------------------*/

/**
        Send a request (or an ACK, or a response which is to be sent to
        an explicit peer).

        @param self     transport instance
        @param msg      a complete (parsed) message, it is not changed
                        and may be freed afterwards
        @param peer     where to send to, socket and connection are set
                        to the connection used for TCP and TLS (as soon
                        as it is known)

        @return false if the message cannot be sent: no such transport,
        or a datagram which is bigger than the max of UDP. A connection
        which cannot be opened is told with callbacks.closed.
*/
bool ov_sip_transport_send(ov_sip_transport *self, const ov_sip_message *msg,
                           ov_sip_peer *peer);

/**
        Send a response (RFC 3261 18.2.2, RFC 3581 4).

        @param self     transport instance
        @param msg      a complete (parsed) response, with the Via of the
                        request as received
        @param source   where the request was received from

        Over UDP the response goes to "received" of the Via if there is
        one, and to sent-by otherwise. The transport adds "received" to
        each request whose sent-by is a name or not the address of the
        source, before the request is handed out: for the Via of a request
        as received, no name is ever looked up here. A sent-by which is a
        name without "received" (a Via the caller made itself) is looked
        up asynchronously, as a name of the application (it takes one of
        the 64 slots, and is given up after 10 seconds): the response is
        sent when the name is resolved and dropped if it is not.

        @return true if the response was sent, or (UDP to a name, a
        stream which is not connected yet) handed on to be sent: true
        does NOT mean that it was sent. false if it cannot be sent.
*/
bool ov_sip_transport_send_response(ov_sip_transport *self,
                                    const ov_sip_message *msg,
                                    const ov_sip_peer *source);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_sip_transport_h */
