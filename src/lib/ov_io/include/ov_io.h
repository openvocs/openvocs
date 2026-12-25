/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_io.h
        @author         Markus Töpfer

        @date           2024-12-20


        ------------------------------------------------------------------------
*/
#ifndef ov_io_h
#define ov_io_h

#include "ov_domain.h"

#include <ov_net/ov_event_loop.h>
#include <ov_value/ov_value.h>
#include <ov_base/ov_memory_pointer.h>
#include <ov_net/ov_socket.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Opaque I/O manager handling sockets, TLS, HTTPS, and WebSockets. */
typedef struct ov_io ov_io;
typedef struct ov_io_callback ov_io_callback;
typedef struct ov_io_ssl_config ov_io_ssl_config;
typedef struct ov_io_https_config ov_io_https_config;
typedef struct ov_io_socket_config ov_io_socket_config;

/*----------------------------------------------------------------------------*/

/** Default maximum queued outgoing bytes per connection (16 MiB). */
#define OV_IO_DEFAULT_MAX_SEND_QUEUE_BYTES (16 * 1024 * 1024)
/** Default maximum receive buffer size for an incomplete message (4 MiB). */
#define OV_IO_DEFAULT_MAX_RECV_BUFFER_BYTES (4 * 1024 * 1024)
/** Default maximum reassembled WebSocket message size (4 MiB). */
#define OV_IO_DEFAULT_MAX_WEBSOCKET_MESSAGE_BYTES (4 * 1024 * 1024)
/** Default of limits.max_unauthenticated_bytes */
#define OV_IO_DEFAULT_MAX_UNAUTHENTICATED_BYTES (64 * 1024)
/** Default time an outgoing connection is waited for, per address (5 s) */
#define OV_IO_DEFAULT_CONNECT_TIMEOUT_USEC (5ULL * 1000 * 1000)
/** Default time an accepted connection may hold an incomplete message (60 s) */
#define OV_IO_DEFAULT_INCOMPLETE_TIMEOUT_USEC (60ULL * 1000 * 1000)
/** Default idle timeout for established accepted connections of peers which
 * are not authenticated (5 min) */
#define OV_IO_DEFAULT_IDLE_TIMEOUT_USEC (300ULL * 1000 * 1000)
/** Default global max of accepted connections across all peers */
#define OV_IO_DEFAULT_MAX_CONNECTIONS 4096
/** Default global maximum queued outgoing bytes across all connections (256 MiB). */
#define OV_IO_DEFAULT_MAX_TOTAL_BUFFER_BYTES (256ULL * 1024 * 1024)

/**
 * Configuration for creating an ov_io instance.
 */
typedef struct ov_io_config {

    ov_event_loop *loop; /**< Event loop driving all socket and timer I/O. */

    char name[PATH_MAX]; /**< Instance name used for logging and identification. */

    /** Domain configuration directory settings. */
    struct {

        char path[PATH_MAX]; /**< Directory path containing domain JSON configuration files. */

    } domain; /**< Domain configuration directory settings. */

    /** Connection timeouts, buffer bounds, and rate limits. */
    struct {

        /** Interval in microseconds between client reconnect attempts. Up to
         * an eighth is added at random: the clients of a server which was
         * restarted do not come back all at the same time. */
        uint64_t reconnect_interval_usec;

        /** Time an outgoing connection is waited for, per address of the
         * host (default OV_IO_DEFAULT_CONNECT_TIMEOUT_USEC). It has to cover
         * the round trip to the peer, and a SYN sent again. Another target
         * is not delayed by one which does not answer. */
        uint64_t connect_timeout_usec;
        /** Time a new connection has to become established, it is closed
         * otherwise (default 3 seconds):
         *
         *  accepted TCP / local    first input (or first ov_io_send)
         *  accepted TLS            TLS handshake done
         *  accepted HTTPS          TLS handshake done and
         *                          first HTTP request received
         *  outgoing TLS            TLS handshake done
         *
         * It is checked each timeout_usec, a connection is closed
         * between 1 and 2 times timeout_usec after it was opened. */
        uint64_t timeout_usec;

        uint64_t threadlock_timeout_usec; /**< Lock acquisition timeout in microseconds. */

        /** ov_io_send fails and the connection is closed, once more than
         * this is waiting to be sent to a peer which does not read
         * (default OV_IO_DEFAULT_MAX_SEND_QUEUE_BYTES). A single send
         * MAY be larger. For a connection this side opened, it is the only
         * limit: the time a slow reader is given is for accepted ones. */
        uint64_t max_send_queue_bytes;

        /** Max size of a HTTP message or websocket frame which is not
         * received completely yet (default
         * OV_IO_DEFAULT_MAX_RECV_BUFFER_BYTES). The connection is closed
         * beyond, a HTTP request is answered with 413 or 431 before.
         *
         * NOTE The limits of http_message count for a HTTP message as well,
         * e.g. body.max_bytes: the smaller one is the limit. */
        uint64_t max_recv_buffer_bytes;

        /** Max size of a websocket message which is sent in fragments,
         * the connection is closed beyond
         * (default OV_IO_DEFAULT_MAX_WEBSOCKET_MESSAGE_BYTES). */
        uint64_t max_websocket_message_bytes;

        /** An accepted connection which holds the start of a message (a
         * HTTP message, websocket message or JSON value) and completes no
         * message for this long is closed: else a peer which sends a
         * message slowly, never to finish it, holds its buffer forever
         * (default OV_IO_DEFAULT_INCOMPLETE_TIMEOUT_USEC). It is checked
         * each timeout_usec. */
        uint64_t incomplete_timeout_usec;

        /** Global maximum number of accepted connections across all peers
         * (default OV_IO_DEFAULT_MAX_CONNECTIONS). By default there is no
         * limit for one peer, see max_connections_per_ip for one; an
         * address with too many failed logins is banned by fail2ban, see
         * ov_fail2ban_plugin of the professional edition. All of them
         * taken, a new peer gets the longest idle connection, not authenticated
         * (ov_io_set_authenticated), of the peer with the most of them, if
         * that one has more than the new one would have. */
        uint64_t max_connections;

        /** Idle timeout for established accepted connections with no I/O
         * activity (default OV_IO_DEFAULT_IDLE_TIMEOUT_USEC). Never applied
         * to an authenticated peer: one which logged in
         * (ov_io_set_authenticated), or which presented a certificate of
         * ssl.ca.client_ca. Also the time output queued for any accepted
         * connection (authenticated or not) may stay without progress
         * before it is closed, a slow reader; a file streamed waits
         * timeout_usec instead, 30 s at least. 0 is the default: neither
         * one can be switched off. */
        uint64_t idle_timeout_usec;

        /** An accepted connection which is not authenticated
         * (ov_io_set_authenticated) this long after it was accepted is
         * closed: else peers which never log in hold connections as long
         * as they send something. 0 (default): never. For a service whose
         * peers log in (ov_app, ov_mfa); it is checked each timeout_usec. */
        uint64_t auth_timeout_usec;

        /** Optional hard limit on accepted connections from a single peer IP
         * (or IPv6 /64 bucket). 0 (default): disabled / unlimited. */
        uint64_t max_connections_per_ip;

        /** Global maximum queued outgoing bytes across all connections
         * (default OV_IO_DEFAULT_MAX_TOTAL_BUFFER_BYTES). Outgoing only:
         * what is received is limited per connection, see
         * max_unauthenticated_bytes. */
        uint64_t max_total_buffer_bytes;

        /** What an accepted websocket connection which is not authenticated
         * (ov_io_set_authenticated, or a client certificate of
         * ssl.ca.client_ca) may hold of a message: a websocket message, a
         * JSON value not complete yet, and twice this of a frame received
         * in part (default OV_IO_DEFAULT_MAX_UNAUTHENTICATED_BYTES). A login
         * is small; without, each of max_connections held about 3 x
         * max_websocket_message_bytes before anybody logged in. Not larger
         * than max_websocket_message_bytes. */
        uint64_t max_unauthenticated_bytes;

    } limits; /**< Connection timeouts, buffer bounds, and rate limits. */

    ov_http_message_config http_message; /**< HTTP message parser configuration. */
    ov_websocket_frame_config frame;     /**< WebSocket frame parser configuration. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_io_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      THREAD AFFINITY: Unless explicitly noted otherwise, ALL ov_io_*
 *      functions operate on the internal state owned by the event loop and
 *      MUST be called exclusively from the thread running config.loop (or
 *      before the loop starts / after it stops). Calling ov_io_* concurrently
 *      from other threads is undefined behavior.
 *
 *      ------------------------------------------------------------------------
 */

/** Create a new ov_io instance with the given configuration.
 *  Must be called on the event-loop thread (or before the loop starts). */
ov_io *ov_io_create(ov_io_config config);
/** Close all sockets and free an ov_io instance. Returns NULL on success.
 *  Must be called from the thread of the event loop (safe to call re-entrantly
 *  from a close callback; destruction is deferred until callbacks unwind). */
ov_io *ov_io_free(ov_io *self);
/** Cast a generic pointer to ov_io if its magic byte matches, else NULL. */
ov_io *ov_io_cast(const void *data);

/*----------------------------------------------------------------------------*/

/** Parse an ov_io_config from an ov_value object. */
ov_io_config ov_io_config_from_value(const ov_value *input);

/*
 *      ------------------------------------------------------------------------
 *
 *      SOCKET FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 * Callbacks invoked for listener and connection I/O lifecycle events.
 */
struct ov_io_callback {

    void *userdata; /**< Opaque user pointer passed to all callbacks. */

    /** Invoked when a listener accepts a new client connection. */
    bool (*accept)(void *userdata, int listener, int connection);

    /** Invoked when data is received on a connection (optional_domain is set for TLS). */
    bool (*io)(void *userdata, int connection,
               const char *optional_domain,
               const ov_memory_pointer data);

    /** Invoked when a connection is closed.
     *
     * The socket is closed already: connection tells which one it was, it
     * MUST NOT be used as a socket (read, shutdown, close) any more. The
     * number may be the one of another connection as soon as something is
     * opened, by the callback too.
     *
     * An outgoing connection which could not be set up is told by this as
     * well, without a connected callback before; see
     * ov_io_open_connection. */
    void (*close)(void *userdata, int connection);

    /** Invoked when an outgoing client connection is connected.
     *
     * With TLS this is BEFORE the handshake: the peer is not verified yet. What
     * is sent by ov_io_send is queued, and sent once the peer is verified. If
     * the handshake fails the connection is closed (close callback), nothing
     * was sent. */
    void (*connected)(void *userdata, int connection);

    /** For later versions, MUST be NULL. */
    void (*reserved[4])(void);
};

/*----------------------------------------------------------------------------*/

/**
 * TLS/SSL configuration for a listener or client socket.
 */
struct ov_io_ssl_config {

    /** Hostname to use in handshake.
     *
     * A client verifies that the certificate of the peer is one for this
     * name. Without domain the certificate has to be one for the host of
     * the socket (as IP address, if the host is one).
     *
     * A listener with a certificate of its own accepts clients which ask
     * for this name (SNI, case ignored) and clients which ask for no name.
     * Any other name is rejected within the handshake (unrecognized_name).
     * Without domain ONLY clients which ask for no name are accepted, e.g.
     * the ones which connect to an IP address: set domain for a listener
     * which is reached by a name. (The domain is what Host and Origin of a
     * request are checked against, so it is never taken from the client.)
     * Unused for a listener without certificate, which serves the domains
     * of the io. */
    char domain[PATH_MAX];

    /** Certificate and private key file paths. */
    struct {

        char cert[PATH_MAX]; /**< Path to the PEM certificate file. */
        char key[PATH_MAX];  /**< Path to the PEM private key file. */

    } certificate; /**< Certificate and private key file paths. */

    /** Certificate authority verification paths. */
    struct {

        char file[PATH_MAX]; /**< Path to the CA verification file. */
        char path[PATH_MAX]; /**< Path to the directory of CA certificates. */

        /** Client CA to request for certificate auth: if set at a
         * listener, a client MUST present a certificate of this CA (and of
         * no other: file and path are not used for clients then). */
        char client_ca[PATH_MAX];

    } ca; /**< Certificate authority verification paths. */

    uint8_t verify_depth; /**< Maximum certificate chain verification depth. */

    /** Post-quantum cryptography policy (default: OV_PQC_POLICY_HYBRID). */
    ov_pqc_policy pqc;

    /** Clients require TLS 1.3 by default; set true only for legacy TLS 1.2. */
    bool allow_tls12;

    /** Listener does not request or verify client certificates (SSL_VERIFY_NONE).
     *  Allows opening a TLS listener without ca.file/ca.path when client certs
     *  are not used (incompatible with ca.client_ca). */
    bool no_client_cert;

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
};

/** ov_io_ssl_config has the member no_client_cert, for the modules */
#define OV_IO_SSL_NO_CLIENT_CERT 1

/*----------------------------------------------------------------------------*/

/**
 * Configuration for opening a listener or client socket via ov_io.
 */
struct ov_io_socket_config {

    bool auto_reconnect; /**< Automatically reconnect on disconnect (clients only). */

    ov_socket_configuration socket; /**< Underlying socket address, port, and transport. */

    ov_io_callback callbacks; /**< I/O event callbacks for the socket. */

    ov_io_ssl_config ssl; /**< Optional TLS configuration for the socket. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
};

/*----------------------------------------------------------------------------*/

/**
 * Whether socket is a connection accepted by a listener (not one opened
 * with ov_io_open_connection). To be called by the thread of the loop.
 *
 * @param self  io
 * @param socket socket of the connection
 * @param id    its connection id (ov_io_get_connection_id), 0 for any
 * @returns true if accepted and open (with that id)
 */
bool ov_io_is_accepted(ov_io *self, int socket, uint64_t id);

/**
 * Mark an accepted connection as one of a peer which logged in (or not
 * any more, after a logout): all connections taken (limits.max_connections),
 * a connection of a new peer is taken from those which are not. The
 * connection is not closed for being idle (limits.idle_timeout_usec) as long
 * as it is marked: a service which checks a login itself MUST call this.
 *
 * Within the thread of the event loop of the io only.
 *
 * @param self          the io
 * @param socket        of the accepted connection
 * @param id            of the connection (ov_io_get_connection_id), 0 for
 *                      the one of the socket
 * @param authenticated logged in (completely, e.g. second factor too)
 * @return false if there is no such accepted connection
 */
bool ov_io_set_authenticated(ov_io *self, int socket, uint64_t id,
                             bool authenticated);

/*----------------------------------------------------------------------------*/

/** What happened to a peer of a listener, see ov_io_subscribe_peers */
typedef enum ov_io_peer_event_type {

    OV_IO_PEER_ACCEPTED = 1, /**< connection accepted */
    OV_IO_PEER_REFUSED,      /**< not accepted, see reason */
    OV_IO_PEER_CLOSED        /**< accepted connection closed, see reason */

} ov_io_peer_event_type;

/** Why a connection was refused or closed by the io. Closed for anything
 * else (by the peer, the service, a logout) is OV_IO_PEER_REASON_NONE. */
typedef enum ov_io_peer_reason {

    OV_IO_PEER_REASON_NONE = 0,
    OV_IO_PEER_REASON_CONNECTION_LIMIT,   /**< limits.max_connections */
    OV_IO_PEER_REASON_IP_LIMIT,           /**< limits.max_connections_per_ip */
    OV_IO_PEER_REASON_EVICTED,            /**< given up for another peer */
    OV_IO_PEER_REASON_HANDSHAKE_TIMEOUT,  /**< not established in time */
    OV_IO_PEER_REASON_INCOMPLETE_TIMEOUT, /**< a message never completed */
    OV_IO_PEER_REASON_AUTH_TIMEOUT,       /**< limits.auth_timeout_usec */
    OV_IO_PEER_REASON_IDLE,               /**< limits.idle_timeout_usec */
    OV_IO_PEER_REASON_SLOW_READER,        /**< output not taken */
    OV_IO_PEER_REASON_TOO_LARGE,          /**< a message over a limit */
    OV_IO_PEER_REASON_PROTOCOL,           /**< invalid HTTP (400, 501) or
                                               websocket, not 403/405 */
    OV_IO_PEER_REASON_TLS                 /**< TLS handshake failed */

} ov_io_peer_reason;

/**
 * An event of a peer. Valid within the callback only.
 *
 * Allocated by the library only: members are appended in later versions,
 * sizeof is no contract.
 */
typedef struct ov_io_peer_event {

    /** what happened */
    ov_io_peer_event_type type;

    /** why the peer was refused or closed, OV_IO_PEER_REASON_NONE if not */
    ov_io_peer_reason reason;

    /** address of the peer, numeric */
    const char *host;

    /** port of the peer */
    uint16_t port;

    /** socket of the connection, -1 if refused */
    int socket;

    /** OV_IO_PEER_CLOSED: logged in (ov_io_set_authenticated) or with a
     * verified client certificate when it was closed */
    bool authenticated;

    /** OV_IO_PEER_CLOSED: how long it was open */
    uint64_t duration_usec;

} ov_io_peer_event;

/** Name of a reason, e.g. "too_large", "none" */
const char *ov_io_peer_reason_name(ov_io_peer_reason reason);

/** Most subscribers of ov_io_subscribe_peers of an io */
#define OV_IO_PEER_SUBSCRIBERS_MAX 4

/**
 * Be told of the peers of the listeners (TCP and TLS, not local sockets) of
 * an io: each connection accepted, refused (limits), and closed, with the
 * reason the io had, e.g. to detect a flood of connections of one address.
 *
 * The callback is called by the thread of the event loop, within the io: it
 * must not block, and must not open, close or free anything of the io.
 * Within the thread of the event loop only (it is not locked): to be undone
 * before userdata is gone, at the latest before the io is freed.
 *
 * @returns false if there are OV_IO_PEER_SUBSCRIBERS_MAX already
 */
bool ov_io_subscribe_peers(ov_io *self, void *userdata,
                           void (*callback)(void *userdata,
                                            const ov_io_peer_event *event));

/** Undo ov_io_subscribe_peers of userdata and callback.
 * @returns false if there was none */
bool ov_io_unsubscribe_peers(ov_io *self, void *userdata,
                             void (*callback)(void *userdata,
                                              const ov_io_peer_event *event));

/** Parse an ov_io_socket_config from an ov_value object. */
ov_io_socket_config ov_io_socket_config_from_value(const ov_value *val);
/** Serialize an ov_io_socket_config to an ov_value object. */
ov_value *ov_io_socket_config_to_value(ov_io_socket_config config);

/*----------------------------------------------------------------------------*/

/**
 *  Open a listener socket.
 *
 *  If config.ssl contains a cert this dedicated cert configuration will be
 *  used. It will build a context with certificate based authentication instead
 *  of the common SNI based Domain authentication configured.
 *
 *  Must be called from the thread of the event loop.
 *
 *  @returns the socket of the listener, -1 if it could not be opened: no
 *  callback is called for it then
 */
int ov_io_open_listener(ov_io *self, ov_io_socket_config config);

/*----------------------------------------------------------------------------*/

/**
 *  Open a connection.
 *
 *  This function does not wait for the peer. A LOCAL socket and a loopback
 *  address are connected at once. Any other host is connected in the
 *  background, starting at once, for limits.connect_timeout_usec per address
 *  of the host. No callback is called from within this function, neither
 *  connected nor close, but by the event loop afterwards: a connection which
 *  fails while it is set up (e.g. a CA file which cannot be read) returns -1,
 *  and its close callback is called later on, unless its userdata was closed
 *  by ov_io_close_userdata.
 *
 *  If the connection is not opened it is tried again in the background
 *  (once if it was tried at once before, or each reconnect interval if
 *  config.auto_reconnect is set); the connected callback tells the socket
 *  then.
 *
 *  To be called from the thread of the event loop.
 *
 *  @returns the socket of the connection, or -1 if it is not connected
 *  (yet)
 */
int ov_io_open_connection(ov_io *self, ov_io_socket_config config);

/*----------------------------------------------------------------------------*/

/** Close a socket managed by ov_io and invoke its close callback.
 *  A client connection opened with auto_reconnect is connected AGAIN
 *  afterwards: use ov_io_close_permanent, or ov_io_close_userdata, to get rid
 *  of it.
 *  Must be called from the thread of the event loop. */
bool ov_io_close(ov_io *self, int socket);

/** Close a socket managed by ov_io only if its connection id matches.
 *  If id is 0, closes regardless of id (same as ov_io_close).
 *  Must be called from the thread of the event loop. */
bool ov_io_close_if(ov_io *self, int socket, uint64_t id);

/** Close a socket managed by ov_io permanently, clearing auto_reconnect so a
 *  client connection is not queued to reconnect afterwards. Called by the
 *  close callback of the connection it does the latter, and returns true.
 *  Once the close callback returned the reconnect is queued, only
 *  ov_io_close_userdata finds it.
 *  Must be called from the thread of the event loop. */
bool ov_io_close_permanent(ov_io *self, int socket);

/*----------------------------------------------------------------------------*/

/**
    Close all listeners and connections which were opened with userdata,
    connections accepted at such a listener included, and forget their
    reconnects.

    To be called by whoever opened sockets with itself as userdata BEFORE it
    is freed: the callbacks of the sockets were called with the freed
    userdata otherwise, at the latest by ov_io_free.

    The close callbacks of the sockets are called. The userdata is no owner
    any more (see ov_io_register_owner).

    It MAY be called by a close callback, the one of a socket of userdata
    included: this socket is closed already (not called back nor counted
    again), its reconnect is forgotten. A connection opened with userdata
    afterwards, by the callback too, is a new one.

    It needs no memory: also without any left userdata is not used any more
    once this returned.

    Must be called from the thread of the event loop.

    @returns the number of sockets closed, -1 on error
*/
ssize_t ov_io_close_userdata(ov_io *self, const void *userdata);

/*----------------------------------------------------------------------------*/

/**
    Tell the io who keeps a pointer to it. ov_io_free calls io_freed for
    each owner, after all sockets are closed: the owner MUST NOT use the io
    any more, in particular not call ov_io_close_userdata when it is freed
    itself.

    With this an io and its owners can be freed in any order.
    Must be called from the thread of the event loop.
*/
bool ov_io_register_owner(ov_io *self, void *userdata,
                          void (*io_freed)(void *userdata));

/*----------------------------------------------------------------------------*/

/** Send data on a socket managed by ov_io, queuing if the socket would block.

    To a websocket connection buffer is sent as one TEXT message (it MUST be
    UTF-8 then, RFC 6455 5.6), in frames of at most 1000 bytes of payload
    each: there is no way to send a binary message.

    Must be called from the thread of the event loop. */
bool ov_io_send(ov_io *self, int socket, const ov_memory_pointer buffer);

/** Send data on a socket managed by ov_io only if its connection id matches
 *  (preventing FD-reuse misdelivery). If id is 0, behaves like ov_io_send.
 *  Must be called from the thread of the event loop. */
bool ov_io_send_to(ov_io *self, int socket, uint64_t id,
                   const ov_memory_pointer buffer);

/*----------------------------------------------------------------------------*/

/** Look up a configured ov_domain by name. @returns NULL if there is none, or
    without name: there is no fallback to the default domain. Valid until the
    next ov_io_enable_domain or ov_io_free: not to be kept.
    Must be called from the thread of the event loop. */
ov_domain *ov_io_get_domain(ov_io *self, const char *name);

/*----------------------------------------------------------------------------*/

/** Return the TLS SNI domain name associated with an open socket, or NULL.
 *  Must be called from the thread of the event loop. */
const char *ov_io_get_socket_domain(ov_io *self, int socket);

/*----------------------------------------------------------------------------*/

/**
    The id of the connection of some socket. Other than the socket it is never
    used again for another connection of the io.

    To be called from the thread of the event loop.

    @returns the id, 0 if there is no such connection
*/
uint64_t ov_io_get_connection_id(ov_io *self, int socket);

/*----------------------------------------------------------------------------*/

/**
    Octets which wait to be sent to the peer of some socket, without the ones
    the system has taken already. Whoever sends something which is of no use
    later (audio) drops it while the peer is slow.

    To be called from the thread of the event loop.

    @returns the number of octets, 0 if there is no such connection
*/
size_t ov_io_get_send_queue(ov_io *self, int socket);

/*----------------------------------------------------------------------------*/

/**
    Load the certificate of a TLS listener again, e.g. because it was renewed.
    Connections which exist go on with the former one.

    Only for a listener which was opened with a certificate of its own. To be
    called from the thread of the event loop.

    @param self     instance
    @param socket   the listener, as returned by ov_io_open_listener
    @param ssl      certificate, key, CA and domain to use from now on
    @returns false if they cannot be used, the listener is unchanged then
*/
bool ov_io_update_certificate(ov_io *self, int socket,
                              const ov_io_ssl_config *ssl);

/*----------------------------------------------------------------------------*/

/**
    Wait for max_usec at most until something can be read from or written to
    the connection of socket, and do so: the callback of its input is called.
    Nothing else of the event loop is run.

    For the end of a program, when the loop does not run any more: whatever is
    waiting to be sent is dropped if the connection is closed, or the io freed.

    To be called from the thread of the event loop, not within a callback.

    @returns false if there is no connection (any more)
*/
bool ov_io_poll(ov_io *self, int socket, uint64_t max_usec);

/*
 *      ------------------------------------------------------------------------
 *
 *      HTTPS FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 * Configuration for opening an HTTPS/WebSocket listener socket via ov_io.
 */
struct ov_io_https_config {

    ov_socket_configuration socket; /**< Underlying listener socket configuration. */

    /** Optional HTTPS request and connection close callbacks (defaults to serving GET/HEAD). */
    struct {

        void *userdata; /**< Opaque user pointer passed to HTTPS callbacks. */

        /** Invoked for incoming HTTP requests on an HTTPS connection. */
        bool (*callback)(
            void *userdata,
            int socket,
            const char *domain,
            const char *path,
            const ov_http_message *msg);

        /** Invoked when an HTTPS connection is closed. */
        void (*close)(
            void *userdata,
            int socket);

    } callbacks; /**< Optional HTTPS request and connection close callbacks. */

    /** WebSocket upgrade requests without an Origin header are refused,
     * unless this is true (non-browser clients; "require_origin" false of
     * ov_io_https_config_from_value). A configuration of zeros refuses them.
     * Any present Origin header is strictly validated against the domain. */
    bool allow_missing_origin;

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
};

/*----------------------------------------------------------------------------*/

/** Open an HTTPS listener socket using configured SNI domains. Returns fd or -1.
 *  Must be called from the thread of the event loop. */
int ov_io_open_https(ov_io *self, ov_io_https_config config);

/*----------------------------------------------------------------------------*/

/** Parse an ov_io_https_config from an ov_value object. */
ov_io_https_config ov_io_https_config_from_value(const ov_value *input);

/*
 *      ------------------------------------------------------------------------
 *
 *      URI FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 * Register a JSON event callback for WebSocket upgrades matching domain and uri.
 * Must be called from the thread of the event loop.
 *
 * Called again for the same domain and uri with the same userdata, only the
 * callback is replaced: the ones of ov_io_set_websocket_close and
 * ov_io_set_websocket_input stay. With another userdata the uri is the one of
 * the new userdata, without close and input callbacks (a warning is logged if
 * the former one had some).
 */
bool ov_io_enable_websocket_events(ov_io *self,
                                       const char *domain,
                                       const char *uri,
                                       void *userdata,
                                       void(*callback)(
                                            void *userdata,
                                            int socket,
                                            ov_value *msg));

/**
    Set the callback to be called when a websocket connection of domain and uri
    is closed. The events MUST have been enabled with the same userdata before.
    Must be called from the thread of the event loop.
*/
bool ov_io_set_websocket_close(ov_io *self,
                               const char *domain,
                               const char *uri,
                               void *userdata,
                               void (*close)(void *userdata, int socket));

/**
    Get the messages of the websocket connections of domain and uri as they
    were received, in place of the JSON of the callback of the events. The
    events MUST have been enabled with the same userdata before.

    The content is to be copied by the callback, which is called by the thread
    of the event loop and MAY close the socket.
    Must be called from the thread of the event loop.
*/
bool ov_io_set_websocket_input(ov_io *self,
                               const char *domain,
                               const char *uri,
                               void *userdata,
                               bool (*input)(void *userdata,
                                             int socket,
                                             const ov_memory_pointer content));

/**
    Forget all websocket callbacks with userdata. To be called before userdata
    is freed. Must be called from the thread of the event loop.
*/
bool ov_io_disable_websocket_events(ov_io *self, const void *userdata);

/** Enable or disable verbose WebSocket debug logging.
 *  Must be called from the thread of the event loop. */
bool ov_io_debug_websocket(ov_io *self, bool on);
/** Enable or disable verbose SSL/TLS debug logging.
 *  Must be called from the thread of the event loop. */
bool ov_io_debug_ssl(ov_io *self, bool on);

/*
 *      ------------------------------------------------------------------------
 *
 *      DOMAIN FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 * Dynamically add and enable a TLS/HTTPS domain at runtime.
 * On success each ov_domain got from ov_io_get_domain before is invalid: the
 * domains are moved, with their callbacks and TLS contexts.
 * Must be called from the thread of the event loop.
 */
bool ov_io_enable_domain(ov_io *self,
    const char *name,
    const char *cert,
    const char *key,
    const char *path,
    const char *ca_file,
    const char *ca_path);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_io_h */
