/***
        ------------------------------------------------------------------------

        Copyright (c) 2018 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_socket.h
        @author         Michael Beer
        @author         Markus Toepfer

        @date           2018-12-14

        @ingroup        ov_socket

        @brief          Definition of a ov_base socket interface.


        ------------------------------------------------------------------------
*/
#ifndef ov_socket_h
#define ov_socket_h

#include <limits.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <ov_base/ov_constants.h>
#include <ov_base/ov_list.h>
#include <ov_value/ov_value.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Maximum buffer length for a formatted socket 5-tuple string. */
#define OV_5TUPLE_LEN 2 * OV_HOST_NAME_MAX + 20

/*----------------------------------------------------------------------------*/

/**
 * Supported network transport protocols for openvocs sockets.
 */
typedef enum {

    NETWORK_TRANSPORT_TYPE_ERROR = 0, /**< Unspecified or invalid transport type. */
    TCP,                              /**< Stream-oriented TCP transport. */
    UDP,                              /**< Datagram-oriented UDP transport. */
    TLS,                              /**< TLS over TCP transport. */
    DTLS,                             /**< DTLS over UDP transport. */
    LOCAL,                            /**< Local Unix domain socket transport. */
    NETWORK_TRANSPORT_TYPE_OOB        /**< Sentinel out-of-bounds enum value. */

} ov_socket_transport;

/*---------------------------------------------------------------------------*/

/**
 * Socket endpoint configuration specifying host, port, and transport protocol.
 *
 * The layout is frozen: no member is added within version 4.
 */
typedef struct {

    char host[OV_HOST_NAME_MAX]; /**< Hostname, IP address, or local socket path. */
    uint16_t port;               /**< Port number in host byte order. */

    ov_socket_transport type; /**< Transport protocol type. */

} ov_socket_configuration;

/*---------------------------------------------------------------------------*/

/**
 * Error container carrying getaddrinfo and system errno codes from socket operations.
 *
 * The layout is frozen: no member is added within version 4.
 */
typedef struct {

    int gai; /**< getaddrinfo() error code (0 if none). */
    int err; /**< System errno value (0 if none). */

} ov_socket_error;

/*---------------------------------------------------------------------------*/

/**
        ov_socket_data may be used to pass the sockaddr_storage,
        as well as parsed host and port data as pointer between functions.
 *
 * The layout is frozen: no member is added within version 4.
 */
typedef struct {

    struct sockaddr_storage sa; /**< Raw socket address storage. */

    char host[OV_HOST_NAME_MAX]; /**< Parsed host string from sa. */
    uint16_t port;               /**< Parsed port number from sa. */

} ov_socket_data;

/*---------------------------------------------------------------------------*/

/**
 * Openvocs standard method to open or connect a socket.
 *
 * Example to create an IPv4/IPv6 (depending on 'host' string
 * format) UDP server socket:
 *
 * ```c
 * r = ov_socket_create((ov_socket_configuration){ .type = UDP }, false, NULL);
 * ```
 *
 * @param config           configuration to be used
 * @param as_client        set to true if the socket shall be connected
 * @param err_return       (optional) container for error messages
 * @returns                socket file descriptor on success, or -1 on error
 */
int ov_socket_create(ov_socket_configuration config, bool as_client,
                     ov_socket_error *err_return);

/*
 *      ------------------------------------------------------------------------
 *
 *      SOCKET OPTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
    Get the send buffer size of some socket.

    @returns -1 on error
*/
int ov_socket_get_send_buffer_size(int socket);

/*---------------------------------------------------------------------------*/

/**
    Get the recv buffer size of some socket.

    @returns -1 on error
*/
int ov_socket_get_recv_buffer_size(int socket);

/*
 *      ------------------------------------------------------------------------
 *
 *      GET CONFIG FROM SOCKET
 *
 *      ------------------------------------------------------------------------
 */

/**
        Get the data from a sockaddr_storage struct and convert it to
        ov_socket_config.
*/
bool ov_socket_config_from_sockaddr_storage(const struct sockaddr_storage *sa,
                                            ov_socket_configuration *config,
                                            ov_socket_error *err_return);

/*---------------------------------------------------------------------------*/

/**
        Get ov_socket_config parameter of a socket.

        @note this function is not able to parse any data of the server section.

        @param socket_fd        socket to retrieve information from
        @param local            (optional) config for the local end
        @param remote           (optional) config for the remote end
        @param err_return       (optional) container for error messages
        @returns                true if provided configs was filled
*/
bool ov_socket_get_config(int socket_fd, ov_socket_configuration *local,
                          ov_socket_configuration *remote,
                          ov_socket_error *err_return);

/*---------------------------------------------------------------------------*/

/**
        Get struct sockaddr_storage parameter of a socket.

        This function is a wrapper around getpeername and getsockname.

        @param fd               socket to retrieve information from
        @param local            (optional) sa for the local end
        @param remote           (optional) sa for the remote end
        @param err_return       (optional) container for error messages
        @returns                true if provided configs was filled
*/

bool ov_socket_get_sockaddr_storage(int fd, struct sockaddr_storage *local,
                                    struct sockaddr_storage *remote,
                                    ov_socket_error *err_return);

/*
 *      ------------------------------------------------------------------------
 *
 *      GET CONFIG FROM JSON
 *
 *      ------------------------------------------------------------------------
 */

/**
        Parse a json object into a socket configuration.

        Expected JSON input

                {
                        "type" : "UDP",
                        "port" : 1234,
                        "host" : "localhost"
                }
*/
ov_socket_configuration
ov_socket_configuration_from_value(const ov_value *object,
                                  const ov_socket_configuration default_values);

/*---------------------------------------------------------------------------*/

/**
 * Create a JSON object based on config.
 * This function has 2 modes:
 *
 * (1) Fill an existing object pointer at *object
 * (2) Create and fill a new object pointer *object
 *
 * The object created / filled will look like:
 * ```json
 * {
 *         "type" : "UDP",
 *         "port" : 1234,
 *         "host" : "localhost"
 * }
 * ```
 *
 * @param config   config used to create the JSON object
 * @param object   pointer to pointer of existing JSON object (FILL MODE)
 *                 or to NULL (CREATE MODE)
 */
bool ov_socket_configuration_to_value(const ov_socket_configuration config,
                                     ov_value **object);

/*----------------------------------------------------------------------------*/

/** Return true if two socket configurations have identical host, port, and transport type. */
bool ov_socket_configuration_equals(ov_socket_configuration cfg1,
                                    ov_socket_configuration cfg2);

/*---------------------------------------------------------------------------*/

/** Serialize an ov_socket_data structure to an ov_value object. */
ov_value *ov_socket_data_to_value(const ov_socket_data *data);

/*---------------------------------------------------------------------------*/

/** Deserialize an ov_socket_data structure from an ov_value object. */
ov_socket_data ov_socket_data_from_value(const ov_value *value);

/*----------------------------------------------------------------------------*/

/** Format an ov_socket_data as a human-readable "host:port" string into target. */
bool ov_socket_data_to_string(char *target, size_t target_max_len_bytes,
                              ov_socket_data const *sd);

/*
 *      ------------------------------------------------------------------------
 *
 *      SOCKADDR STORAGE ENCODING / DECODING
 *
 *      ------------------------------------------------------------------------
 */

/**
        Parse IP string and PORT out of a sockaddr_storage.

        @param sa       source  to be parsed
        @param ip       pointer to buffer to write IP
        @param ip_len   length of ip buffer
        @param port     pointer to port
 */
bool ov_socket_parse_sockaddr_storage(const struct sockaddr_storage *sa,
                                      char *ip, size_t ip_len, uint16_t *port);

/*----------------------------------------------------------------------------*/

/**
        Create ov_socket_data from a given
        sockaddr_storage
 */
ov_socket_data
ov_socket_data_from_sockaddr_storage(const struct sockaddr_storage *sa);

/*----------------------------------------------------------------------------*/

/**
        Create ov_socket_data from a given
        sockaddr_storage
 */
bool ov_socket_get_data(int socket, ov_socket_data *local,
                        ov_socket_data *remote);

/*----------------------------------------------------------------------------*/

/**
        Fill a sockaddr_storage with IP and PORT

        @param sa       pointer to sa
        @param family   IP family to create (AF_INET AF_INET&)
        @param ip       buffer of ip
        @param port     port to be used
        @return         true if the sockaddr_storage was filled with data
 */
bool ov_socket_fill_sockaddr_storage(struct sockaddr_storage *sa,
                                     sa_family_t family, const char *ip,
                                     uint16_t port);

/*
 *      ------------------------------------------------------------------------
 *
 *      HELPER FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Close a socket descriptor if fd >= 0. Does not unlink local sockets (use ov_socket_close_local). Returns -1 when fd >= 0, or fd unchanged when fd < 0. */
int ov_socket_close(int fd);

/**
        Close a socket and unlink its path if it is a listening local one.

        The descriptor is closed whatever it is (a local socket, a socket of
        another family, no socket at all). The path of a local socket is
        removed only if the socket listens at it: a connection accepted
        there, or a client, has the same name.

        @returns 0 if the socket was closed and its path removed,
                 1 if it was closed and no path removed (no listening local
                   socket, an abstract one, or unlink failed),
                -1 if socket < 0 or close failed (e.g. not open).
*/
int ov_socket_close_local(int socket);

/*---------------------------------------------------------------------------*/

/** Set the IP don't-fragment option on socket. */
bool ov_socket_set_dont_fragment(int socket);
/** Set the O_NONBLOCK flag on socket. */
bool ov_socket_ensure_nonblocking(int socket);
/** Enable SO_REUSEADDR on socket. */
bool ov_socket_set_reuseaddress(int socket);

/** Disable Nagle's algorithm (TCP_NODELAY) on socket. */
bool ov_socket_disable_nagl(int socket);
/**
    Notice a TCP peer which is gone without closing the connection (host off,
    cable or route gone): about idle_sec + count * interval_sec after the last
    packet, whether something is sent meanwhile or not. Without, a connection
    on which nothing is sent stays open forever.
*/
bool ov_socket_set_keepalive(int socket, int idle_sec, int interval_sec,
                             int count);

/** Disable delayed TCP ACKs on socket where supported by the platform. */
bool ov_socket_disable_delayed_ack(int socket);

/** Return the uppercase string name for an ov_socket_transport enum value. */
const char *ov_socket_transport_to_string(ov_socket_transport type);
/** Return the lowercase string name for an ov_socket_transport enum value. */
const char *ov_socket_transport_to_string_lower(ov_socket_transport type);
/** Parse a NUL-terminated transport name string into an ov_socket_transport value. */
ov_socket_transport ov_socket_transport_from_string(const char *string);
/** Parse a length-delimited transport name string into an ov_socket_transport value. */
ov_socket_transport ov_socket_transport_parse_string(const char *string,
                                                     size_t length);

/*---------------------------------------------------------------------------*/

/** Log a socket error together with the associated socket configuration. */
bool ov_socket_log_error_with_config(ov_socket_configuration config,
                                     ov_socket_error err);

/*---------------------------------------------------------------------------*/

/** Log a formatted message prefixed with local and remote endpoints of socket. */
bool ov_socket_log(int socket, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

/*---------------------------------------------------------------------------*/

/**
        Create a list to store socket configurations.
*/
ov_list *ov_socket_configuration_list(void);

/*---------------------------------------------------------------------------*/

/**
        Generate a 5 tuple string in form:

        `<localhost>:<localport><transport><remotehost>:<remoteport>`
        e.g. 127.0.0.1:12345udp127.0.0.1:12346

        @param dest             pointer to buffer to be written/filled
        @param dest_len         length at *dest if *dest is set
        @param socket           local socket
        @param remote           ov_socket_date generate of remote using
                                @see ov_socket_data_from_sockaddr_storage
*/
bool ov_socket_generate_5tuple(char **dest, size_t *dest_len, int socket,
                               const ov_socket_data *remote);

/*---------------------------------------------------------------------------*/

/**
        Check if a socket is a dgram socket.
*/
bool ov_socket_is_dgram(int socket);

/*---------------------------------------------------------------------------*/

/**
        Get type of an socket e.g. SOCK_DGRAM SOCK_STREAM
*/
int ov_socket_get_type(int socket);

/*---------------------------------------------------------------------------*/

/**
        This function will check if 2 sockets are similar.
        The MUST have the same type, as well as the same transmission
        method.

        e.g.    AF_INET SOCK_STREAM == AF_INET SOCK_STREAM
                AF_INET SOCK_DGRAM  != AF_INET SOCK_STREAM
                AF_INET SOCK_DGRAM  == AF_INET SOCK_DGRAM
                AF_LOCAL SOCK_DGRAM == AF_LOCAL SOCK_DGRAM
                AF_INET6 SOCK_DGRAM != AF_INET SOCK_DGRAM

*/
bool ov_sockets_are_similar(int socket1, int socket2);

/*---------------------------------------------------------------------------*/

/**
        Get the destination type (AF_INET | AF_INET6)
        from a host.

        @param host     host to check
        @param type     type to set
*/
bool ov_socket_destination_address_type(const char *host, int *type);

/*---------------------------------------------------------------------------*/

/**
        Connect a socket to a remote destination.
        @param fd            socket fd
        @param remote   remote address. AF_UNIX: a path (NUL terminated
                        unless it fills sun_path), or on Linux an abstract
                        name (sun_path[0] is 0), which ends with the first
                        NUL after the leading one (a name with a NUL
                        within cannot be given).
 */
bool ov_socket_connect(int fd, const struct sockaddr_storage *remote);

/*---------------------------------------------------------------------------*/

/**
       Unconnect a socket.
       @param fd            socket fd
*/
bool ov_socket_unconnect(int fd);

/*---------------------------------------------------------------------------*/

/**
 * Will try to open a server socket as described in `scfg`.
 * If scfg->port == 0, an arbitrary port will be chosen.
 * The actual socket bound to will be written into `scfg`.
 * @return the opened socket descriptor or -1 in case of error.
 */
int ov_socket_open_server(ov_socket_configuration *scfg);

/*----------------------------------------------------------------------------*/

/**
    Create some dynamic port for some socket configuration.
    This function will open some dynamic port, set the port in the configuration
    and imediately close the port.
    So this function may be used during testing to identify some unused port.

    This function is not reliable - it is not guaranteed that the port will stay
    unused ...

    It might just be replaced by choosing a random port.

    This function contains a race condition:
    As it does not actually keep the socket open, by the time you try to bind to
    the host:port returned, it might not be available any longer.

    Better use ov_socket_open_server instead.

    @param config   prepared config with host and type, port will be overriden
*/
ov_socket_configuration
ov_socket_load_dynamic_port(ov_socket_configuration config);

/*---------------------------------------------------------------------------*/

/**
    This function will return the maximum amount of supportet sockets
    of the process calling the function.

    @param sockets  (optional) user limit for sockets

    The result is never more than the limit of open files of the process,
    and never more than 1048576, whatever is asked for.
*/
uint32_t ov_socket_get_max_supported_runtime_sockets(uint32_t sockets);

/*----------------------------------------------------------------------------*/

/** Convert an ov_socket_configuration into a sockaddr_storage and its length. */
bool ov_socket_configuration_to_sockaddr(const ov_socket_configuration in,
                                         struct sockaddr_storage *sockaddr,
                                         socklen_t *sockaddr_len);

/*----------------------------------------------------------------------------*/

/** Convert an ov_socket_configuration into an ov_socket_data structure. */
ov_socket_data
ov_socket_configuration_to_socket_data(const ov_socket_configuration in);

/*----------------------------------------------------------------------------*/

/**
 * Snapshot of a socket's local endpoint, remote peer, and connection state.
 *
 * The layout is frozen: no member is added within version 4.
 */
typedef struct {

    ov_socket_configuration peer;  /**< Remote peer endpoint configuration. */
    ov_socket_configuration local; /**< Local bound endpoint configuration. */
    bool connected;                /**< True if the socket is connected to a peer. */

} ov_socket_state;

/** Populate state with the local, peer, and connection status of socket_handle. */
bool ov_socket_state_from_handle(int socket_handle, ov_socket_state *state);

/** Serialize an ov_socket_state snapshot to an ov_value object. */
ov_value *ov_socket_state_to_value(ov_socket_state ss);

/**
 * Parse a numeric IPv4 or IPv6 literal (with optional "[...]" IPv6 brackets)
 * without performing any DNS resolution.
 *
 * @param host        numeric IP literal string
 * @param port        port in host byte order
 * @param sa          (optional) populated sockaddr_storage
 * @param sa_len      (optional) populated sockaddr length
 * @param ip_out      (optional) normalized canonical IP string output buffer
 * @param ip_out_size size of ip_out in bytes
 * @returns           true if host is a valid numeric IP literal, false otherwise
 */
bool ov_socket_resolve_numeric(const char *host, uint16_t port,
                               struct sockaddr_storage *sa, socklen_t *sa_len,
                               char *ip_out, size_t ip_out_size);

/**
 * Take the error which is pending at a socket (SO_ERROR): it is cleared.
 *
 * epoll and poll report an error as long as it is pending. A callback which
 * keeps the socket has to take the error, it is called again at once (and
 * with 100 % CPU) otherwise.
 *
 * @param fd  socket
 * @returns   the errno, 0 if there is no error pending
 */
int ov_socket_take_error(int fd);

/**
 * Create a CLOEXEC non-blocking socket and initiate connect() for a numeric
 * IP literal without DNS lookup or blocking wait.
 *
 * If connect() completes synchronously, *in_progress is set to false.
 * If connect() returns EINPROGRESS, *in_progress is set to true and the
 * caller must monitor the descriptor for write readiness and inspect SO_ERROR.
 *
 * @param config      socket configuration with a numeric IP literal host
 * @param in_progress (optional) set to true if connect() is still in progress
 * @param err_return  (optional) error details on failure
 * @returns           non-blocking socket fd on success/in-progress, or -1
 */
int ov_socket_connect_nonblocking_literal(ov_socket_configuration config,
                                          bool *in_progress,
                                          ov_socket_error *err_return);

/**
 * Create a CLOEXEC non-blocking local (unix domain) stream socket and connect
 * it to the listener at path, without waiting for the listener.
 *
 * @param path       path of the listener
 * @param err_return (optional) error details on failure; err is EAGAIN if the
 *                   backlog of the listener is full (Linux): there is no
 *                   descriptor to wait for, the connect is to be tried again
 * @returns          connected non-blocking socket fd, or -1
 */
int ov_socket_connect_nonblocking_local(const char *path,
                                        ov_socket_error *err_return);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_socket_h */
