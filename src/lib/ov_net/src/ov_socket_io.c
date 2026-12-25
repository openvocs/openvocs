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
        @file           ov_socket_io.c
        @author         Michael Beer
        @author         Markus Toepfer

        @date           2018-12-14

        @ingroup        ov_socket

        @brief          Socket creation, options, connect/unconnect, local UNIX sockets and handle state.

        ------------------------------------------------------------------------
*/
#include <poll.h>
#include <sys/stat.h>
#include "../include/ov_socket.h"

#include <arpa/inet.h>
#include <math.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <ifaddrs.h>
#include <inttypes.h>
#include <limits.h>
#include <netdb.h>
#include <ov_arch/ov_arch_compile.h>
#include <ov_arch/ov_arch_socket.h>
#include <ov_log/ov_log.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <libproc.h>
#endif

#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_utils.h>
#include "netinet/tcp.h"

#define OV_KEY_SOCKET_TYPE "type"
#define OV_KEY_SOCKET_HOST "host"
#define OV_KEY_SOCKET_PORT "port"

#define OV_SOCKET_TYPE_STRING_TCP "TCP"
#define OV_SOCKET_TYPE_STRING_UDP "UDP"
#define OV_SOCKET_TYPE_STRING_TLS "TLS"
#define OV_SOCKET_TYPE_STRING_DTLS "DTLS"
#define OV_SOCKET_TYPE_STRING_LOCAL "LOCAL"

#define OV_SOCKET_MSG_MAX 2500


/******************************************************************************
 *                                  HELPERS
 ******************************************************************************/

static int open_local_client_socket(const char *path, size_t length,
                             bool nonblocking, ov_socket_error *err_return) {
    int socket_fd = -1;

    /* Set before the first goto error: the jump over the initialization
     * left e with whatever was on the stack, which was returned to the
     * caller as the error. */
    ov_socket_error e = {0};

    // (sun_path: 108 bytes on Linux, 104 on macOS)
    if (!path || length < 1 ||
        length >= sizeof(((struct sockaddr_un *)0)->sun_path)) {
        e.err = EINVAL;
        goto error;
    }

    struct sockaddr_un addr;
    socklen_t len_sa = sizeof(addr);

    memset(&addr, 0, len_sa);

    socket_fd = ov_arch_socket_cloexec(AF_UNIX, SOCK_STREAM, 0);
    if (socket_fd < 0) {
        e.err = errno;
        goto error;
    }

    addr.sun_family = AF_UNIX;

    /* length < sizeof(sun_path) was checked, addr is zeroed: the path
     * is terminated */
    memcpy(addr.sun_path, path, length);

    if (nonblocking && !ov_socket_ensure_nonblocking(socket_fd)) {
        e.err = errno;
        goto error;
    }

    if (0 != connect(socket_fd, (struct sockaddr *)&addr, len_sa)) {
        e.err = errno;
        goto error;
    }

    return socket_fd;

error:
    if (socket_fd != -1)
        close(socket_fd);

    if (err_return)
        *err_return = e;
    return -1;
}

/*---------------------------------------------------------------------------*/

/* Whether a server listens at the socket of addr: 0 if not, or the error for
 * the one who wants to bind there */
static int local_socket_refused(const struct sockaddr_un *addr,
                                socklen_t len) {

    int fd = ov_arch_socket_cloexec(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return errno;

    int result = EADDRINUSE;

    // (its queue may be full: not waited for)
    if (!ov_socket_ensure_nonblocking(fd)) {

        result = errno ? errno : EIO;

    } else if (0 != connect(fd, (const struct sockaddr *)addr, len)) {

        // left behind, or gone meanwhile
        if ((ECONNREFUSED == errno) || (ENOENT == errno))
            result = 0;

        // nobody can tell: the cause is another one than a server
        if ((EACCES == errno) || (EPERM == errno))
            result = errno;
    }

    close(fd);
    return result;
}

/*---------------------------------------------------------------------------*/

static int local_socket_in_use(const struct sockaddr_un *addr, socklen_t len) {

    int result = local_socket_refused(addr, len);

#ifdef __APPLE__

    /* A server with a full queue refuses as well here (EAGAIN on Linux): it
     * lost its socket. It empties the queue sooner or later. */

    for (size_t i = 0; (0 == result) && (i < 10); i++) {

        if (0 != access(addr->sun_path, F_OK))
            break;

        (void)poll(NULL, 0, 10);
        result = local_socket_refused(addr, len);
    }

#endif

    return result;
}

/*---------------------------------------------------------------------------*/

static int open_local_server_socket(const char *path, size_t length,
                             ov_socket_error *err_return) {
    int socket_fd = -1;

    // set before the first goto error, see open_local_client_socket
    ov_socket_error e = {0};

    // (sun_path: 108 bytes on Linux, 104 on macOS)
    if (!path || length < 1 ||
        length >= sizeof(((struct sockaddr_un *)0)->sun_path)) {
        e.err = EINVAL;
        goto error;
    }

    struct sockaddr_un addr;
    socklen_t len_sa = sizeof(addr);

    memset(&addr, 0, len_sa);

    socket_fd = ov_arch_socket_cloexec(AF_UNIX, SOCK_STREAM, 0);
    if (socket_fd < 0) {
        e.err = errno;
        goto error;
    }

    addr.sun_family = AF_UNIX;

    /* length < sizeof(sun_path) was checked, addr is zeroed: the path
     * is terminated */
    memcpy(addr.sun_path, path, length);

    /* A socket left at the path (by a former run) is removed. Whatever
     * else is there is not ours: a regular file, a directory or a link
     * was unlinked as well, for a path which came out of a config. */

    struct stat at_path = {0};

    if (0 == lstat(addr.sun_path, &at_path)) {

        if (!S_ISSOCK(at_path.st_mode)) {
            e.err = EEXIST;
            goto error;
        }

        /* Nor is the one of a server which runs: it got no connection any
         * more, and did not know */
        e.err = local_socket_in_use(&addr, len_sa);
        if (0 != e.err)
            goto error;

        if ((0 != unlink(addr.sun_path)) && (ENOENT != errno)) {
            e.err = errno;
            goto error;
        }
    }

    if (0 != bind(socket_fd, (struct sockaddr *)&addr, len_sa)) {
        e.err = errno;
        goto error;
    }

    if (0 != listen(socket_fd, SOMAXCONN)) {
        e.err = errno;
        goto error;
    }

    return socket_fd;

error:
    if (socket_fd != -1)
        close(socket_fd);

    if (err_return)
        *err_return = e;

    return -1;
}

/*---------------------------------------------------------------------------*/

int ov_socket_close(int fd) {
    if (-1 < fd) {
        close(fd);
        return -1;

    } else {
        return fd;
    }
}

/*----------------------------------------------------------------------------*/

static bool is_listening(int fd) {

#if defined(__APPLE__)

    // SO_ACCEPTCONN cannot be read with getsockopt on macOS

    struct socket_fdinfo info = {0};

    return ((int)sizeof(info) == proc_pidfdinfo(getpid(), fd,
                                                PROC_PIDFDSOCKETINFO, &info,
                                                sizeof(info))) &&
           (0 != (info.psi.soi_options & SO_ACCEPTCONN));

#else

    int listening = 0;
    socklen_t len = sizeof(listening);

    return (0 ==
            getsockopt(fd, SOL_SOCKET, SO_ACCEPTCONN, &listening, &len)) &&
           (0 != listening);

#endif
}

/*---------------------------------------------------------------------------*/

int ov_socket_close_local(int socket) {
    if (socket < 0)
        goto error;

    struct sockaddr_un addr;
    socklen_t len = sizeof(struct sockaddr_un);
    memset(&addr, 0, len);

    int r = 0;

    r = getsockname(socket, (struct sockaddr *)&addr, &len);
    if (r < 0)
        goto close_anyway;

    // (no local socket: closed as well, nothing to unlink)
    if (addr.sun_family != AF_UNIX)
        goto close_anyway;

    /* The path belongs to the socket which listens at it. The name of a
     * connection accepted there is the same path: closing one connection
     * removed the path of the listener, no client could connect any
     * more. */

    if (!is_listening(socket))
        goto close_anyway;

    /* Abstract Linux Unix sockets start with NUL and have no filesystem path.
     * Ensure NUL termination before unlink(). */
    if ('\0' != addr.sun_path[0]) {
        char path[sizeof(addr.sun_path) + 1];
        memcpy(path, addr.sun_path, sizeof(addr.sun_path));
        path[sizeof(addr.sun_path)] = '\0';
        r = unlink(path);
        if (r < 0)
            goto close_anyway;
    }

    r = close(socket);
    if (r < 0)
        goto error;

    return 0;

close_anyway:

    r = close(socket);
    if (r < 0)
        goto error;

    return 1;

error:
    return -1;
}

/*---------------------------------------------------------------------------*/

static int socket_create_local(ov_socket_configuration config, bool as_client,
                        ov_socket_error *err_return) {
    if (config.host[0] == 0)
        return -1;

    if (as_client)
        return open_local_client_socket(config.host, strlen(config.host),
                                        false, err_return);

    return open_local_server_socket(config.host, strlen(config.host),
                                    err_return);
}

/*---------------------------------------------------------------------------*/

int ov_socket_connect_nonblocking_local(const char *path,
                                        ov_socket_error *err_return) {

    return open_local_client_socket(path, path ? strlen(path) : 0, true,
                                    err_return);
}

/*---------------------------------------------------------------------------*/

static bool is_multicast(const struct sockaddr *sa) {

    if (!sa)
        return false;

    /* copied out: sa needs not be aligned as a sockaddr_in(6) */

    if (AF_INET == sa->sa_family) {
        struct sockaddr_in in = {0};
        memcpy(&in, sa, sizeof(in));
        return IN_MULTICAST(ntohl(in.sin_addr.s_addr));
    }

    if (AF_INET6 == sa->sa_family) {
        struct sockaddr_in6 in6 = {0};
        memcpy(&in6, sa, sizeof(in6));
        return IN6_IS_ADDR_MULTICAST(&in6.sin6_addr);
    }

    return false;
}

/*---------------------------------------------------------------------------*/

static int setup_server_socket_nocheck(int fd,
                                       const struct addrinfo *addrinfo) {

    /* SO_REUSEADDR for streams, to listen again on a port with
     * connections in TIME_WAIT, and for a multicast group, which each
     * member binds. On a unicast datagram socket (Linux) it lets each
     * other socket with it bind the same address and port: the bind of a
     * port in use did not fail, each ICE session of a port range got its
     * first port, and the newest socket took the unicast of all of them. */

    if ((SOCK_STREAM == addrinfo->ai_socktype) ||
        is_multicast(addrinfo->ai_addr))
        ov_socket_set_reuseaddress(fd);

    int backlog = 2048;

    if (0 != bind(fd, addrinfo->ai_addr, addrinfo->ai_addrlen)) {
        goto error;

    } else {
        // bind successful

        switch (addrinfo->ai_socktype) {
        case SOCK_STREAM:
        case SOCK_SEQPACKET:

            if (0 != listen(fd, backlog)) {
                goto error;
            }

            break;
        default:
            break;
        }
    }

    return 0;

error:

    return errno;
}

/*----------------------------------------------------------------------------*/

int ov_socket_create(ov_socket_configuration config, bool as_client,
                     ov_socket_error *err_return) {
    if (config.type == LOCAL)
        return socket_create_local(config, as_client, err_return);

    // reset errno
    errno = 0;
    ov_socket_error e = {0};

    char portstring[6];
    memset(portstring, 0, 6);

    struct addrinfo hints, *res = NULL;

    int fd = -1;

    if (as_client) {
        if (strlen(config.host) < 1 || config.port < 1) {
            e.err = EINVAL;
            goto error;
        }
    }

    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;

    switch (config.type) {
    case TCP:
    case TLS:

        hints.ai_socktype = SOCK_STREAM;
        break;

    case UDP:
    case DTLS:

        hints.ai_socktype = SOCK_DGRAM;
        break;

    default:

        goto error;
    }

    int n = snprintf(portstring, sizeof(portstring), "%" PRIu16, config.port);
    if ((n < 0) || ((size_t)n >= sizeof(portstring)))
        goto error;

    if (config.host[0] != 0) {
        /* Try numeric IP literal first without DNS I/O, then fall back to
         * synchronous name resolution for hostnames. Callers running on an
         * event loop thread should use ov_socket_async_resolve() or
         * ov_socket_async_connect() instead. */
        hints.ai_flags = AI_NUMERICHOST;
        e.gai = getaddrinfo(config.host, portstring, &hints, &res);
        if (0 != e.gai) {
            hints.ai_flags = 0;
            e.gai = getaddrinfo(config.host, portstring, &hints, &res);
        }

    } else if (!as_client) {
        hints.ai_flags = AI_PASSIVE;
        e.gai = getaddrinfo(NULL, portstring, &hints, &res);
    } else {
        e.gai = getaddrinfo("::", portstring, &hints, &res);
    }

    if (0 != e.gai)
        goto error;

    int opt = 0;
    socklen_t optlen = sizeof(opt);

    /* Every candidate gets its own socket. The socket of a candidate
     * which failed was left open when the next one was tried, e.g. one fd
     * per connect to a host with an IPv6 address which is not reachable
     * and an IPv4 address which is. */

    for (struct addrinfo *current = res; 0 != current;
         current = current->ai_next) {

        if (fd > -1) {
            close(fd);
            fd = -1;
        }

        // (no socket is handed on to a process which is started)
        fd = ov_arch_socket_cloexec(current->ai_family, current->ai_socktype,
                                    current->ai_protocol);

        if (fd < 0) {
            e.err = errno;
            continue;
        }

        // check if the socket returned is a valid fd and ok
        if (0 != getsockopt(fd, SOL_SOCKET, SO_TYPE, &opt, &optlen)) {
            e.err = errno;
            continue;
        }

        // check if the socket fd has some error
        if (0 != getsockopt(fd, SOL_SOCKET, SO_ERROR, &opt, &optlen)) {
            e.err = errno;
            continue;
        }

        // ov_socket_dump_addrinfo(stdout, current);

        if (as_client) {
            // connect a client socket (POSIX: do not re-call connect() on EINTR)

            int rc = connect(fd, current->ai_addr, current->ai_addrlen);
            if ((0 != rc) && (EINTR == errno)) {
                struct pollfd pfd = {.fd = fd, .events = POLLOUT};
                int pr = -1;
                do {
                    pr = poll(&pfd, 1, -1);
                } while ((pr < 0) && (EINTR == errno));
                if (pr > 0) {
                    int so_err = 0;
                    socklen_t so_len = sizeof(so_err);
                    if ((0 == getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err,
                                         &so_len)) &&
                        (0 == so_err)) {
                        rc = 0;
                    } else {
                        errno = (so_err > 0) ? so_err : errno;
                    }
                }
            }

            if (0 != rc) {
                e.err = errno;
                continue;

            } else {
                e.err = 0;
            }

        } else {
            e.err = setup_server_socket_nocheck(fd, current);

            if (0 != e.err) {
                continue;
            }
        }

        break;
    }

    if (0 != e.err)
        goto error;

    // no candidate at all
    if (fd < 0) {
        e.err = EADDRNOTAVAIL;
        goto error;
    }

    if (res)
        freeaddrinfo(res);

    res = NULL;

    if (err_return)
        *err_return = e;

    if (fd >= 0)
        return fd;
error:
    if (err_return)
        *err_return = e;

    if (res)
        freeaddrinfo(res);

    if (fd > -1)
        close(fd);

    return -1;
}

/*---------------------------------------------------------------------------*/

static __attribute__((unused)) int
ov_socket_create_at_interface(struct ifaddrs *interface,
                                  ov_socket_configuration config,
                                  ov_socket_error *err_return) {
    // set before the first goto error, see open_local_client_socket
    ov_socket_error e = {0};

    /* An interface without address (as one of a tunnel, getifaddrs
     * returns these with ifa_addr of NULL) or with one of another family
     * (AF_PACKET) has no IP to bind to. The address was dereferenced, and
     * each family but AF_INET read as AF_INET6. */

    if (!interface || !interface->ifa_addr ||
        ((AF_INET != interface->ifa_addr->sa_family) &&
         (AF_INET6 != interface->ifa_addr->sa_family))) {
        e.err = EINVAL;
        goto error;
    }

    switch (config.type) {
    case UDP:
    case TCP:
    case TLS:
    case DTLS:
        break;
    default:
        e.err = EINVAL;
        goto error;
    }

    memset(&config.host, 0, OV_HOST_NAME_MAX);

    int sfd;

    // get the interface IP
    e.gai = getnameinfo(interface->ifa_addr,
                        (AF_INET == interface->ifa_addr->sa_family)
                            ? sizeof(struct sockaddr_in)
                            : sizeof(struct sockaddr_in6),
                        config.host, OV_HOST_NAME_MAX, NULL, 0, NI_NUMERICHOST);

    if (e.gai != 0)
        goto error;

    sfd = ov_socket_create(config, false, &e);
    if (sfd < 0)
        goto error;

    if (err_return)
        *err_return = e;

    return sfd;
error:
    if (err_return)
        *err_return = e;
    return -1;
}

/*---------------------------------------------------------------------------*/

int ov_socket_get_send_buffer_size(int socket) {
    int size = 0;
    socklen_t len = sizeof(size);

    if (0 != getsockopt(socket, SOL_SOCKET, SO_SNDBUF, &size, &len))
        goto error;

    return size;
error:
    return -1;
}

/*---------------------------------------------------------------------------*/

int ov_socket_get_recv_buffer_size(int socket) {
    int size = 0;
    socklen_t len = sizeof(size);

    if (0 != getsockopt(socket, SOL_SOCKET, SO_RCVBUF, &size, &len))
        goto error;

    return size;
error:
    return -1;
}

/*---------------------------------------------------------------------------*/

bool ov_socket_set_dont_fragment(int socket) {
    if (socket < 0)
        goto error;

    int r = 0;
    int on = 0;

#if defined(IP_DONTFRAG)
    on = 1;
    r = setsockopt(socket, IPPROTO_IP, IP_DONTFRAG, (const void *)&on,
                   sizeof(on));
#elif defined(IP_MTU_DISCOVER)
    on = IP_PMTUDISC_DO;
    r = setsockopt(socket, IPPROTO_IP, IP_MTU_DISCOVER, (const void *)&on,
                   sizeof(on));
#else
    /* just some code using on */
    on = 1;
#endif

    if (r < 0)
        goto error;

    return true;

error:
    return false;
}

/*---------------------------------------------------------------------------*/

bool ov_socket_ensure_nonblocking(int socket) {
    int opt = 0;
    socklen_t opt_len = sizeof(opt);

    if (0 != getsockopt(socket, SOL_SOCKET, SO_TYPE, &opt, &opt_len)) {
        char errbuf[128] = {0};
        ov_log_error("Could not get type of socket %i errno %i | %s", socket,
                     errno, ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        goto error;
    }

    int flags, nflags;

    // Get the current flags
    flags = fcntl(socket, F_GETFL, 0);

    if (flags < 0)
        goto error;

    // add the non-blocking flag
    nflags = flags | O_NONBLOCK;

    // Set the new flags (force mode)
    if (fcntl(socket, F_SETFL, nflags) < 0)
        goto error;

    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_socket_set_reuseaddress(int socket) {
    int opt = 1;

    int r = setsockopt(socket, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    if (0 > r)
        goto error;

    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_socket_disable_nagl(int fh) {
    if (0 > fh) {
        return false;

    } else {
        int opt = 1;
        return (setsockopt(fh, IPPROTO_TCP, TCP_NODELAY, &opt, sizeof(opt)) ==
                0);
    }
}

/*----------------------------------------------------------------------------*/

static bool set_tcp(int socket, int option, int value) {

    return 0 ==
           setsockopt(socket, IPPROTO_TCP, option, &value, sizeof(value));
}

/*----------------------------------------------------------------------------*/

bool ov_socket_set_keepalive(int socket, int idle_sec, int interval_sec,
                             int count) {

    if ((0 > socket) || (1 > idle_sec) || (1 > interval_sec) || (1 > count))
        return false;

    const int on = 1;

#if defined(TCP_KEEPIDLE)
    const int idle_option = TCP_KEEPIDLE;
#else
    const int idle_option = TCP_KEEPALIVE; // macOS
#endif

    if (!set_tcp(socket, idle_option, idle_sec) ||
        !set_tcp(socket, TCP_KEEPINTVL, interval_sec) ||
        !set_tcp(socket, TCP_KEEPCNT, count) ||
        (0 != setsockopt(socket, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on))))
        return false;

    /* With data on its way there are no keepalives, the data is sent again
     * for about 15 minutes */

#if defined(TCP_USER_TIMEOUT)
    int64_t total_ms =
        ((int64_t)idle_sec + (int64_t)interval_sec * (int64_t)count) * 1000LL;
    if ((total_ms <= 0) || (total_ms > INT_MAX))
        return false;
    return set_tcp(socket, TCP_USER_TIMEOUT, (int)total_ms);
#elif defined(TCP_RXT_CONNDROPTIME)
    int64_t total_sec =
        (int64_t)idle_sec + (int64_t)interval_sec * (int64_t)count;
    if ((total_sec <= 0) || (total_sec > INT_MAX))
        return false;
    return set_tcp(socket, TCP_RXT_CONNDROPTIME, (int)total_sec);
#else
    return true;
#endif
}

/*----------------------------------------------------------------------------*/

bool ov_socket_disable_delayed_ack(int fh) {
    if (0 > fh) {
        return false;

    } else {

#if defined __linux__
        int opt = 1;
        return (setsockopt(fh, IPPROTO_TCP, TCP_QUICKACK, &opt, sizeof(opt)) ==
                0);

#endif
    }
    return false;
}

/*---------------------------------------------------------------------------*/

/*---------------------------------------------------------------------------*/

bool ov_socket_is_dgram(int socket) {
    if (socket < 0)
        goto error;

    int opt = 0;
    socklen_t optlen = sizeof(opt);

    if (0 != getsockopt(socket, SOL_SOCKET, SO_TYPE, &opt, &optlen))
        goto error;

    if (opt == SOCK_DGRAM)
        return true;
error:
    return false;
}

/*---------------------------------------------------------------------------*/

int ov_socket_get_type(int socket) {
    if (socket < 0)
        goto error;

    int opt = 0;
    socklen_t optlen = sizeof(opt);

    if (0 != getsockopt(socket, SOL_SOCKET, SO_TYPE, &opt, &optlen))
        goto error;

    return opt;
error:
    return -1;
}

/*---------------------------------------------------------------------------*/

bool ov_sockets_are_similar(int socket1, int socket2) {
    if (socket1 < 0 || socket2 < 0)
        goto error;

    struct sockaddr_storage sa1 = {0};
    struct sockaddr_storage sa2 = {0};

    if (!ov_socket_get_sockaddr_storage(socket1, &sa1, NULL, NULL))
        goto error;

    if (!ov_socket_get_sockaddr_storage(socket2, &sa2, NULL, NULL))
        goto error;

    if (sa1.ss_family != sa2.ss_family)
        goto error;

    int eins = ov_socket_get_type(socket1);
    int zwei = ov_socket_get_type(socket2);

    if (eins < 0 || zwei < 0)
        goto error;

    return (eins == zwei);
error:
    return false;
}

/*---------------------------------------------------------------------------*/

/* Length of an AF_UNIX address: the path with its NUL; an abstract name
 * (Linux, sun_path[0] is 0) is matched with its exact length, which ends
 * with the first NUL after the leading one (the rest of sun_path would be
 * part of the name else). */
static socklen_t unix_address_length(const struct sockaddr_un *un) {

    const size_t max = sizeof(un->sun_path);
    size_t len = 0;

    if (0 == un->sun_path[0]) {
        len = 1 + strnlen(un->sun_path + 1, max - 1);
    } else {
        len = strnlen(un->sun_path, max);
        if (len < max) len++;
    }

    return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + len);
}

bool ov_socket_connect(int fd, const struct sockaddr_storage *remote) {
    if (fd < 0 || !remote)
        goto error;

    ov_socket_data local = {0};

    if (!ov_socket_get_data(fd, &local, NULL))
        goto error;

    if (local.sa.ss_family != remote->ss_family)
        goto error;

    socklen_t len = 0;
    switch (local.sa.ss_family) {
    case AF_INET:
        len = (socklen_t)sizeof(struct sockaddr_in);
        break;
    case AF_INET6:
        len = (socklen_t)sizeof(struct sockaddr_in6);
        break;
    case AF_UNIX:
        len = unix_address_length((const struct sockaddr_un *)remote);
        break;
    default:
        goto error;
    }

    if (0 != connect(fd, (const struct sockaddr *)remote, len))
        goto error;

    return true;
error:
    return false;
}

/*---------------------------------------------------------------------------*/

bool ov_socket_unconnect(int fd) {
    if (fd < 0)
        goto error;

    struct sockaddr_in *in = NULL;
    struct sockaddr_in6 *in6 = NULL;

    struct sockaddr_storage sa_local = {0};
    struct sockaddr_storage sa_unset = {0};

    socklen_t len_sa = sizeof(struct sockaddr_storage);

    if (0 != getsockname(fd, (struct sockaddr *)&sa_local, &len_sa))
        goto error;

    switch (sa_local.ss_family) {
    case AF_INET:
        in = (struct sockaddr_in *)&sa_local;
        break;

    case AF_INET6:
        in6 = (struct sockaddr_in6 *)&sa_local;
        break;

    default:
        goto error;
    }

    sa_unset.ss_family = AF_UNSPEC;

    /*
     *  We ignore the connect result,
     *  as it may be different, based on the os.
     *
     *  (linux returns 0, macOS returns -1 and sets errno to EAFNOSUPPORT
     */
    if (0 != connect(fd, (struct sockaddr *)&sa_unset, len_sa)) {
        // ignored, see above
    }

    /*
     *  We do check the actual connected state instead
     */

    errno = 0;
    if (-1 != getpeername(fd, (struct sockaddr *)&sa_unset, &len_sa))
        goto error;

    if (errno != ENOTCONN)
        goto error;

    /*
     *  We perform a rebind (required on Linux, no issue on macOS)
     *  and check if the port is the same after rebinding.
     */

    if (0 != bind(fd, (struct sockaddr *)&sa_local, len_sa)) {
        if (0 != getsockname(fd, (struct sockaddr *)&sa_unset, &len_sa))
            goto error;

        if (in) {
            if (in->sin_port == ((struct sockaddr_in *)&sa_unset)->sin_port)
                goto done;

        } else if (in6) {
            if (in6->sin6_port == ((struct sockaddr_in6 *)&sa_unset)->sin6_port)
                goto done;
        }

        ov_log_critical(
            "local port could not be verified. for FD %i after unconnect", fd);

        goto error;
    }

done:
    return true;
error:
    if (fd != 0)
        ov_log_critical("Could not unconnect fd %i", fd);

    return false;
}

/*---------------------------------------------------------------------------*/

/*---------------------------------------------------------------------------*/

int ov_socket_open_server(ov_socket_configuration *scfg) {
    int sfd = -1;
    ov_socket_data us = {0};

    if (!ov_ptr_valid(scfg,
                      "Cannot open server socket: No socket configuration") ||
        (!ov_cond_valid(-1 < (sfd = ov_socket_create(*scfg, false, 0)),
                        "Opening server socket failed: IO error")) ||
        (!ov_cond_valid(ov_socket_get_data(sfd, &us, 0),
                        "Could not parse back server socket information")) ||
        (!ov_cond_valid(sizeof(scfg->host) > strlen(us.host),
                        "Host name too long to be kept in socket "
                        "configuration"))) {
        ov_socket_close(sfd);
        return -1;

    } else if (LOCAL == scfg->type) {

        // the path of a local socket is the one configured, without port
        return sfd;

    } else {
        strncpy(scfg->host, us.host, sizeof(scfg->host));
        scfg->host[sizeof(scfg->host) - 1] = 0;
        scfg->port = us.port;

        return sfd;
    }
}

/*----------------------------------------------------------------------------*/

ov_socket_configuration
ov_socket_load_dynamic_port(ov_socket_configuration config) {
    ov_socket_configuration actual = config;
    int sfd = ov_socket_open_server(&actual);
    ov_socket_close(sfd);

    if (-1 < sfd) {
        return actual;
    } else {
        return (ov_socket_configuration){0};
    }
}

/*---------------------------------------------------------------------------*/

/* Sockets offered if the system has no limit of open files and the caller
 * asks for none. The result is used as the amount of sockets and timers of
 * event loops and broadcasts, which allocate (and walk) that many slots:
 * UINT32_MAX of them cannot be allocated. */
#define IMPL_MAX_SOCKETS_WITHOUT_LIMIT 65536

/* ... and the most ever offered, whatever the system allows and the caller
 * asks for, for the same reason: a limit of open files of 2^30 (as some
 * containers have) is no amount of slots to allocate either. */
#define IMPL_MAX_SOCKETS (1024 * 1024)

static uint32_t max_sockets_for_limit(bool have_limit, rlim_t limit,
                                      uint32_t sockets) {

    uint32_t max_lim = IMPL_MAX_SOCKETS;

    if (have_limit && (limit != RLIM_INFINITY)) {

        if (limit < (rlim_t)IMPL_MAX_SOCKETS)
            max_lim = (uint32_t)limit;

        if (0 == sockets) {
            return max_lim;
        }
        if (sockets > max_lim) {
            ov_log_notice("Limited max sockets to system limit "
                          "of files open %" PRIu32,
                          max_lim);
            return max_lim;
        }
        return sockets;
    }

    if (0 == sockets) {
        return have_limit ? IMPL_MAX_SOCKETS_WITHOUT_LIMIT : 1024;
    }

    if (sockets > max_lim) {
        ov_log_notice("Limited max sockets to %" PRIu32, max_lim);
        return max_lim;
    }

    return sockets;
}

/*----------------------------------------------------------------------------*/

uint32_t ov_socket_get_max_supported_runtime_sockets(uint32_t sockets) {

    struct rlimit limit = {0};
    bool have_limit = false;

    // Limit config to system MAX

    if (0 == getrlimit(RLIMIT_NOFILE, &limit)) {
        have_limit = true;
    } else {
        ov_log_error("Failed to get system limit"
                     " of open files errno %i",
                     errno);
    }

    return max_sockets_for_limit(have_limit, limit.rlim_cur, sockets);
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

bool ov_socket_state_from_handle(int socket_handle, ov_socket_state *state) {
    ov_socket_data local = {0};
    ov_socket_data remote = {0};

    if (!ov_ptr_valid(state,
                      "Could get socket state: No target state object")) {
        return false;

    } else if (!ov_socket_get_data(socket_handle, &local, &remote)) {
        ov_log_error("Could not get state for socket handle %i", socket_handle);
        return false;

    } else {
        // a listener, or a socket which is not connected yet, has no peer
        struct sockaddr_storage peer = {0};
        socklen_t peer_len = sizeof(peer);
        const bool connected =
            (0 == getpeername(socket_handle, (struct sockaddr *)&peer,
                              &peer_len));

        *state = (ov_socket_state){
            .connected = connected,
            .peer.port = remote.port,
            .peer.type = TCP,
            .local.port = local.port,
            .local.type = TCP,

        };

        memcpy(state->peer.host, remote.host, sizeof(state->peer.host));
        memcpy(state->local.host, local.host, sizeof(state->local.host));

        return true;
    }
}

/*----------------------------------------------------------------------------*/
