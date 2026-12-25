/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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
        @author         Michael Beer

        @date           2020-04-05

        @ingroup        ov_test

        ------------------------------------------------------------------------
*/
#include "../include/ov_test_tcp.h"

#include <ov_arch/ov_arch_compile.h>

/*----------------------------------------------------------------------------*/

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

#include <stdio.h>
#include <stdlib.h>

#include <fcntl.h>
#include <limits.h>

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <assert.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <sys/wait.h>
#include <time.h>
#if defined __linux__
#include <sys/prctl.h>
#endif

/*----------------------------------------------------------------------------*/

static bool log_to_file = false;

#define ERR(...) err(__LINE__, __VA_ARGS__)
#define OUT(...) out(__LINE__, __VA_ARGS__)

static FILE *g_log_file = 0;

/*----------------------------------------------------------------------------*/

/* The log file of the server process pid: written by that process, removed
 * by the one which stops it. */
static char *log_file_name_of(pid_t pid, char *buf, size_t len) {

    snprintf(buf, len, "/tmp/test_tcp-%i.log", (int)pid);
    return buf;
}

/*----------------------------------------------------------------------------*/

static char *make_log_file_name(char *buf, size_t len) {

    if (0 == buf) {
        return "/tmp/test_tcp.log";
    } else {
        return log_file_name_of(getpid(), buf, len);
    }
}

/*----------------------------------------------------------------------------*/

static FILE *try_open_log_file(char const *fname) {

    if (0 == fname) {

        return 0;

    } else {

        /* Never follow a symlink or clobber a pre-existing file in /tmp */
        int logfd = open(
            fname,
            O_WRONLY | O_CLOEXEC | O_CREAT | O_EXCL | O_NOFOLLOW,
            S_IRUSR | S_IWUSR);

        if (0 > logfd) {
            char errbuf[128] = {0};
            fprintf(stderr, "Could not open log file: %s\n",
                    ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
            return 0;
        }

        FILE *f = fdopen(logfd, "w");

        if (0 == f) {
            close(logfd);
        }

        return f;
    }
}

/*----------------------------------------------------------------------------*/

static FILE *open_log_file(char const *fname) {

    FILE *f = try_open_log_file(fname);

    if (0 == f) {

        return stdout;

    } else {

        g_log_file = f;
        return f;
    }
}

/*----------------------------------------------------------------------------*/

static FILE *get_log_file(void) {

    if (0 != g_log_file) {

        return g_log_file;

    } else if (log_to_file) {

        char buf[300] = {0};

        return open_log_file(make_log_file_name(buf, sizeof(buf)));

    } else {

        return stdout;
    }
}

/*----------------------------------------------------------------------------*/

static bool no_output = false;

static void log_formatted(char const *prefix, int lineno, char const *msg,
                          va_list va) __attribute__((format(printf, 3, 0)));

static void log_formatted(char const *prefix, int lineno, char const *msg,
                          va_list va) {

    if (no_output || (0 == msg)) {
        return;
    }

    int saved_errno = errno;
    char errbuf[128] = {0};
    FILE *log_file = get_log_file();
    fprintf(log_file, "%7i - %s [errno: %i  %s] ", lineno, prefix, saved_errno,
            ov_arch_strerror(saved_errno, errbuf, sizeof(errbuf)));
    vfprintf(log_file, msg, va);
    fputc('\n', log_file);
}

/*----------------------------------------------------------------------------*/

static void err(int lineno, char const *msg, ...)
    __attribute__((format(printf, 2, 3)));

static void err(int lineno, char const *msg, ...) {

    va_list va;
    va_start(va, msg);
    log_formatted("ERROR", lineno, msg, va);
    va_end(va);
}

/*----------------------------------------------------------------------------*/

static void out(int lineno, char const *msg, ...)
    __attribute__((format(printf, 2, 3)));

static void out(int lineno, char const *msg, ...) {

    va_list va;
    va_start(va, msg);
    log_formatted("INFO ", lineno, msg, va);
    va_end(va);
}

/*----------------------------------------------------------------------------*/

static int socket_cloexec(int domain, int type) {

#if defined(__linux__) && defined(SOCK_CLOEXEC)
    int fd = socket(domain, type | SOCK_CLOEXEC, 0);
#else
    int fd = socket(domain, type, 0);
    if (0 <= fd)
        (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif

    return fd;
}

/*----------------------------------------------------------------------------*/

static int bound_port(int type, int port) {

    /* Binds a socket of type to port of all interfaces (INADDR_ANY; 0: one
     * chosen by the system) and returns the port it got, -1 if it could not.
     * A port in use on any IPv4 address (the loopback, one of the host)
     * cannot be bound so: the caller may bind the port returned to any
     * IPv4 address, INADDR_ANY included. Nothing listens, it is closed
     * again at once. */

    int fd = socket_cloexec(AF_INET, type);

    if (0 > fd)
        return -1;

    struct sockaddr_in sa = {
        .sin_family = AF_INET,
        .sin_port = htons((uint16_t)port),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };

    socklen_t len = sizeof(sa);
    int result = -1;

    if ((0 == bind(fd, (struct sockaddr *)&sa, sizeof(sa))) &&
        (0 == getsockname(fd, (struct sockaddr *)&sa, &len))) {

        result = ntohs(sa.sin_port);
    }

    close(fd);

    return result;
}

/*----------------------------------------------------------------------------*/

/* The same for IPv6 (in6addr_any, IPV6_V6ONLY: the IPv4 side is checked by
 * bound_port). -2 if the host has no IPv6: no socket of it to be had, or
 * the wildcard address cannot be bound (EADDRNOTAVAIL, a kernel without an
 * IPv6 address) */
static int bound_port6(int type, int port) {

    int fd = socket_cloexec(AF_INET6, type);

    if (0 > fd) {
        return ((EAFNOSUPPORT == errno) || (EPROTONOSUPPORT == errno))
                   ? -2
                   : -1;
    }

    int on = 1;
    (void)setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &on, sizeof(on));

    struct sockaddr_in6 sa = {
        .sin6_family = AF_INET6,
        .sin6_port = htons((uint16_t)port),
        .sin6_addr = in6addr_any,
    };

    socklen_t len = sizeof(sa);
    int result = -1;

    if ((0 == bind(fd, (struct sockaddr *)&sa, sizeof(sa))) &&
        (0 == getsockname(fd, (struct sockaddr *)&sa, &len))) {

        result = ntohs(sa.sin6_port);

    } else if (EADDRNOTAVAIL == errno) {

        result = -2;
    }

    close(fd);

    return result;
}

/*----------------------------------------------------------------------------*/

/* port is free for TCP and UDP on all IPv4 addresses, and on all IPv6 ones
 * if the host has IPv6 */
static bool port_is_free(int port) {

    if ((0 >= port) || (port != bound_port(SOCK_STREAM, port)) ||
        (port != bound_port(SOCK_DGRAM, port)))
        return false;

    const int types[] = {SOCK_STREAM, SOCK_DGRAM};

    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {

        int got = bound_port6(types[i], port);
        if ((-2 != got) && (port != got))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static int unchecked_random_port(void) {

    uint32_t r = 0;
    FILE *urand = fopen("/dev/urandom", "rb");
    if (urand) {
        if (1 != fread(&r, sizeof(r), 1, urand)) {
            r = (uint32_t)getpid();
        }
        fclose(urand);
    } else {
        r = (uint32_t)getpid();
    }

    return (int)(1024U + (r % (UINT16_MAX - 1024U)));
}

/*----------------------------------------------------------------------------*/

int ov_test_get_random_port(void) {

    /* A port the system handed out for TCP, which could be bound for UDP
     * as well, on IPv4 and IPv6 (if the host has it). The port was a random
     * number nobody had checked: now and then it was one in use, and the test
     * using it failed.
     * It is free again when returned, so somebody else may still get it
     * before the caller binds it. */

    for (size_t i = 0; i < 16; i++) {

        int port = bound_port(SOCK_STREAM, 0);

        if (port_is_free(port))
            return port;
    }

    // no socket to be had: as good as it gets
    return unchecked_random_port();
}

/*----------------------------------------------------------------------------*/

int ov_test_bind_random_port(int type, int *port) {

    if (port)
        *port = -1;

    if ((SOCK_STREAM != type) && (SOCK_DGRAM != type))
        return -1;

#if defined(__linux__) && defined(SOCK_CLOEXEC)
    int fd = socket(AF_INET, type | SOCK_CLOEXEC, 0);
#else
    int fd = socket(AF_INET, type, 0);
#endif

    if (0 > fd)
        return -1;

#if !defined(__linux__) || !defined(SOCK_CLOEXEC)
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif

    struct sockaddr_in sa = {
        .sin_family = AF_INET,
        .sin_port = 0,
        .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
    };

    socklen_t len = sizeof(sa);

    if ((0 != bind(fd, (struct sockaddr *)&sa, sizeof(sa))) ||
        ((SOCK_STREAM == type) && (0 != listen(fd, SOMAXCONN))) ||
        (0 != getsockname(fd, (struct sockaddr *)&sa, &len)) ||
        (0 == sa.sin_port)) {

        close(fd);
        return -1;
    }

    if (port)
        *port = ntohs(sa.sin_port);

    return fd;
}

/*----------------------------------------------------------------------------*/

int ov_test_tcp_disable_nagls_alg(int fd) {

    int flag = 1;
    int result =
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (char *)&flag, sizeof(int));

    return result;
}

/*----------------------------------------------------------------------------*/

int ov_test_tcp_read_int(int fd, int *target) {

    if ((0 > fd) || (0 == target)) {
        return -1;
    }

    size_t read_octets = 0;

    unsigned char *target_ptr = (unsigned char *)target;

    while (sizeof(int) > read_octets) {

        ssize_t retval = read(fd, target_ptr, sizeof(int) - read_octets);

        if (0 == retval) {
            /* EOF - the fd is the caller's, it is not closed here */
            return 0;
        }

        if ((0 > retval) && (EINTR == errno)) {
            continue;
        }

        if (0 > retval) {

            return (int)retval;
        }

        read_octets += (size_t)retval;
        target_ptr += retval;
    }

    return (int)read_octets;
}

/*----------------------------------------------------------------------------*/

static bool did_write_succeed(ssize_t v) {

    if (0 > v) {

        ERR("Could not send");
        return false;

    } else {

        return true;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_test_tcp_send(int fd, char *msg) {

    if ((0 > fd) || (0 == msg)) {

        return false;
    }

    size_t len = strlen(msg);

    /* write(2) might send less than asked for */
    while (0 < len) {

        ssize_t written = write(fd, msg, len);

        if ((0 > written) && (EINTR == errno)) {
            continue;
        }

        if ((0 == written) || !did_write_succeed(written)) {
            return false;
        }

        msg += written;
        len -= (size_t)written;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static void *sfree(void *ptr) {

    if (0 != ptr) {
        free(ptr);
        return 0;
    } else {
        return ptr;
    }
}

/*----------------------------------------------------------------------------*/

static size_t string_length(char const *str) {

    if (0 != str) {
        return strlen(str);
    } else {
        return 0;
    }
}

/*----------------------------------------------------------------------------*/

static bool mem_equals(void const *ptr1, void const *ptr2, size_t len) {

    if (0 == ptr1) {

        return 0 == ptr2;

    } else if (0 == ptr2) {

        assert(0 != ptr1);
        return false;

    } else if (0 == len) {

        assert((0 != ptr1) && (0 != ptr2));
        return true;

    } else {

        assert((0 != ptr1) && (0 != ptr2) && (0 < len));
        return 0 == memcmp(ptr1, ptr2, len);
    }
}

/*----------------------------------------------------------------------------*/

static bool setsockettimeouts(int fd) {

    struct timeval timeout = {
        .tv_sec = 100,
        .tv_usec = 0,
    };

    if (0 > fd) {

        ERR("invalid fd");
        return false;

    } else if (0 > setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout,
                              sizeof timeout)) {

        ERR("Could not set Read timeout");
        return false;

    } else if (0 > setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout,
                              sizeof timeout)) {

        ERR("Could not set Send timeout");
        return false;

    } else {

        return true;
    }
}

/*----------------------------------------------------------------------------*/

/* How long from_socket waits for all of its bytes: a variable for the
 * tests only. */
static int64_t g_receive_timeout_msecs = 100 * 1000;

static int64_t monotonic_msecs(void) {

    struct timespec ts = {0};

    if (0 != clock_gettime(CLOCK_MONOTONIC, &ts)) {
        return -1;
    }

    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / (1000 * 1000);
}

/*----------------------------------------------------------------------------*/

static uint8_t *from_socket(int fd, size_t len) {

    if (!setsockettimeouts(fd)) {

        return 0;

    } else if (0 == len) {

        ERR("len is zero");
        return 0;

    } else {

        uint8_t *buf = calloc(1, len);
        uint8_t *wr_ptr = buf;

        if (0 == buf) {
            return 0;
        }

        /* One deadline for all of the bytes: the timeout started again
         * with each chunk, a peer sending a byte now and then kept the
         * test waiting for good. */
        const int64_t start = monotonic_msecs();

        if (0 > start) {
            free(buf);
            return 0;
        }

        while (len > 0) {

            /* The fd might be non blocking: Wait for data, up to the
             * deadline */
            struct pollfd pfd = {.fd = fd, .events = POLLIN};

            const int64_t now = monotonic_msecs();
            int64_t left = 0;

            // the monotonic clock does not go back: now >= start
            if ((now >= start) && (now - start < g_receive_timeout_msecs)) {
                left = g_receive_timeout_msecs - (now - start);
            }

            int ready = 0;

            if (0 < left) {
                ready = poll(&pfd, 1, (left > INT_MAX) ? INT_MAX : (int)left);
            }

            if ((0 > ready) && (EINTR == errno)) {
                continue;
            }

            if (0 >= ready) {
                ERR("No data within the timeout");
                free(buf);
                return 0;
            }

            ssize_t nbytes = read(fd, wr_ptr, len);

            if ((0 > nbytes) && ((EINTR == errno) || (EAGAIN == errno) ||
                                 (EWOULDBLOCK == errno))) {
                continue;
            }

            if (0 >= nbytes) {

                /* 0: The peer closed before all was sent */
                ERR("Read failed");
                free(buf);
                return 0;
            }

            wr_ptr += nbytes;
            len -= (size_t)nbytes;
        }

        return buf;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_test_tcp_received(int fd, char const *msg) {

    if ((0 > fd) || (0 == msg)) {
        return false;
    }

    size_t len = string_length(msg);
    if (0 == len) {
        return true;
    }

    uint8_t *received = from_socket(fd, len);
    bool have_received = mem_equals(msg, received, len);
    received = sfree(received);

    if (have_received) {

        OUT("received %s", msg);
        return true;

    } else {

        ERR("Did not receive %s", msg);
        return false;
    }
}

/*****************************************************************************
                                   TCP Server
 ****************************************************************************/

static int port_from_addr(struct sockaddr *sa) {

    if (0 == sa) {
        return -1;
    }

    switch (sa->sa_family) {

    case AF_INET:
        return (int)ntohs(((struct sockaddr_in *)sa)->sin_port);

    case AF_INET6:
        return (int)ntohs(((struct sockaddr_in6 *)sa)->sin6_port);

    default:
        return -1;
    }
}

/******************************************************************************
 *                              TCP Test Server
 ******************************************************************************/

static void *cb_client_fd_userdata = 0;

static void (*cb_serve_client)(int fd, void *userdata);

/*----------------------------------------------------------------------------*/

static volatile sig_atomic_t stop_requested = 0;

static void sighandler_stop(int signum) {

    (void)(signum);
    stop_requested = 1;
}

/*----------------------------------------------------------------------------*/

static void handle_client_connection(int fd) {

    if (fd < 0)
        return;

    ov_test_tcp_disable_nagls_alg(fd);
    cb_serve_client(fd, cb_client_fd_userdata);
}

/*----------------------------------------------------------------------------*/

/* parent: ends as well once it is another one, as this one died */
static void serve_to_kill(int fd, pid_t parent) {

    struct sockaddr_storage sa = {0};
    socklen_t sa_len = 0;

    stop_requested = 0;

    struct sigaction sigact = {

        .sa_handler = sighandler_stop,

    };
    sigemptyset(&sigact.sa_mask);

    sigaction(SIGTERM, &sigact, 0);

    while (!stop_requested) {

        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        int ready = poll(&pfd, 1, 100);

        if (0 > ready) {
            if (EINTR == errno) {
                continue;
            }
            OUT("Poll failed - terminating");
            break;
        }

        if (0 == ready) {
            if (parent != getppid()) break;
            continue;
        }

        OUT("Waiting for another round...");

        sa_len = sizeof(sa);
        int client_fd = accept(fd, (void *)&sa, &sa_len);

        if ((0 > client_fd) && (EINTR == errno) && !stop_requested) {
            continue;
        }

        if (0 > client_fd) {
            OUT("Accept failed - terminating");
            break;
        }

        handle_client_connection(client_fd);
        close(client_fd);

        OUT("Connection done - next round...");
    }

    close(fd);
}

/*----------------------------------------------------------------------------*/

enum cb_loopback_state { WAITING, Q, U, I, T };

static enum cb_loopback_state propagate_state(enum cb_loopback_state state,
                                              char *buf, size_t nbytes) {

    assert(0 != buf);

    for (size_t i = 0; i < nbytes; ++i) {

        char c = buf[i];

        switch (state) {

        case WAITING:

            if ('q' == c) {
                state = Q;
            } else {
                state = WAITING;
            }

            break;

        case Q:

            if ('u' == c) {
                state = U;
            } else {
                state = ('q' == c) ? Q : WAITING;
            }
            break;

        case U:

            if ('i' == c) {
                state = I;
            } else {
                state = ('q' == c) ? Q : WAITING;
            }
            break;

        case I:

            if ('t' == c) {
                state = T;
            } else {
                state = ('q' == c) ? Q : WAITING;
            }
            break;

        case T:
            break;
        }

        if (T == state) {
            break;
        }
    }

    return state;
}

/*----------------------------------------------------------------------------*/

void ov_test_tcp_server_loopback(int fd, void *unused) {

    do {
        (void)(unused);
    } while (0);

    enum cb_loopback_state state = WAITING;

    char buf[512];

    while (T != state) {

        OUT("Server waiting for data...");

        ssize_t nbytes = read(fd, &buf, sizeof(buf));

        if ((0 > nbytes) && (EINTR == errno)) {
            continue;
        }

        if (nbytes < 0) {
            ERR("Read failed");
            state = T;
        } else if (0 == nbytes) {
            OUT("Client closed the connection");
            return;
        } else {

            state = propagate_state(state, buf, (size_t)nbytes);
            size_t total = (size_t)nbytes;
            size_t sent = 0;
            while (sent < total) {
                ssize_t wr = write(fd, buf + sent, total - sent);
                if ((0 > wr) && (EINTR == errno)) {
                    continue;
                }
                if ((0 >= wr) || !did_write_succeed(wr)) {
                    state = T;
                    break;
                }
                sent += (size_t)wr;
            }
        }
    }

    OUT("Received `quit` - Terminating connection...");
}

/*----------------------------------------------------------------------------*/

static void dummy_tcp_handler(int fd, void *unused) {

    do {
        (void)(unused);
    } while (0);

    size_t total_bytes_read = 0;
    ssize_t num_bytes_read = 0;

    char buf[512];

    for (;;) {
        num_bytes_read = read(fd, &buf, sizeof(buf));
        if ((0 > num_bytes_read) && (EINTR == errno)) {
            continue;
        }
        if (0 >= num_bytes_read) {
            break;
        }
        total_bytes_read += (size_t)num_bytes_read;
    }

    OUT("Read %zu bytes", total_bytes_read);

    if (0 > num_bytes_read) {

        ERR("Could not read from socket");
    }
}

/*----------------------------------------------------------------------------*/

static char const *port_to_str(char *buf, size_t buflen, int port) {

    if (0 == port) {

        OUT("Using arbitrary port to bind to");
        return 0;

    } else if (0 == buf) {

        ERR("No buffer given");
        return 0;

    } else {

        snprintf(buf, buflen, "%i", port);
        return buf;
    }
}

/*----------------------------------------------------------------------------*/

typedef struct server_socket {
    int fd;
    int port;
} ServerSocket;

static ServerSocket open_server_socket(int port) {

    ServerSocket sock = {
        .fd = -1,
        .port = 0,
    };

#if defined __linux__
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
#else
    int fd = socket(AF_INET, SOCK_STREAM, 0);
#endif

    while (0 == fd) {
        // We do not want an fd == 0 since this is usually stdout...
        int fd_old = fd;

#if defined __linux__
        fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
#else
        fd = socket(AF_INET, SOCK_STREAM, 0);
#endif
        close(fd_old);
    }

    if (0 > fd) {
        ERR("Could not create socket");
        return sock;
    }

#if !defined __linux__
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif

    int enable = 1;

    if (0 !=
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable))) {
        ERR("Could not enable socket reuse");
        close(fd);
        return sock;
    }

    // room for any int: the compiler does not know that a port is 16 bit
    char port_str[12] = {0};

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_flags = AI_PASSIVE;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo *result;

    if (0 != getaddrinfo("127.0.0.1",
                         port_to_str(port_str, sizeof(port_str), port), &hints,
                         &result)) {
        close(fd);
        return sock;
    }

    int bound = bind(fd, result->ai_addr, result->ai_addrlen);
    freeaddrinfo(result);
    result = 0;

    if (0 != bound) {
        ERR("Could not bind fd");
        close(fd);
        return sock;
    }

    if (0 != listen(fd, 50)) {
        ERR("Could not listen on %i", fd);
        close(fd);
        return sock;
    }

    struct sockaddr_storage sas;
    socklen_t sa_len = sizeof(sas);

    /* Unfortunately, ov_socket_config_from_sockaddr_storage does only
     * parse addr->sin_port / sin6_port
     * thus we cannot use it here
     */
    if (0 != getsockname(fd, (struct sockaddr *)&sas, &sa_len)) {
        ERR("Could not get socket name");
        close(fd);
        return sock;
    }

    struct sockaddr *sa = (struct sockaddr *)&sas;

    int server_port = port_from_addr(sa);

    fprintf(stderr, "Opened server port on %i, expected %i\n", server_port,
            port);

    sock.fd = fd;
    sock.port = server_port;

    return sock;
}

/*----------------------------------------------------------------------------*/

static void ensure_we_die_with_parent(void) {

#if defined __linux__
    prctl(PR_SET_PDEATHSIG, SIGHUP);
#endif
    // (elsewhere serve_to_kill looks for its parent)
}

/*----------------------------------------------------------------------------*/

/* The servers started by ov_test_tcp_server and not stopped yet. Tests are
 * single threaded, there is no lock. A server which finds no place is not
 * remembered: its log file stays when it is stopped. */
#define SERVER_PIDS_MAX 64

static pid_t g_server_pids[SERVER_PIDS_MAX] = {0};

/*----------------------------------------------------------------------------*/

static bool remember_server_pid(pid_t pid) {

    if (0 >= pid)
        return false;

    for (size_t i = 0; i < SERVER_PIDS_MAX; i++) {

        if (0 == g_server_pids[i]) {
            g_server_pids[i] = pid;
            return true;
        }
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool forget_server_pid(pid_t pid) {

    if (0 >= pid)
        return false;

    for (size_t i = 0; i < SERVER_PIDS_MAX; i++) {

        if (pid == g_server_pids[i]) {
            g_server_pids[i] = 0;
            return true;
        }
    }

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_test_tcp_server(pid_t *server_pid, int *server_port,
                        ov_test_tcp_server_config cfg) {

    if (0 == server_port) {
        return false;
    }

    if (0 > *server_port) {
        *server_port = 0;
    }

    if (0 == cfg.serve_client_callback) {
        cfg.serve_client_callback = dummy_tcp_handler;
    }

    ServerSocket ss = open_server_socket(*server_port);

    if (0 > ss.fd) {
        ERR("Could not open server socket");
        return false;
    }

    fflush(0);

    const pid_t parent = getpid();
    pid_t pid = fork();

    if (0 > pid) {

        ERR("Could not fork");
        close(ss.fd);
        return false;

    } else if (0 == pid) {

        log_to_file = true;
        ensure_we_die_with_parent();
        cb_client_fd_userdata = cfg.userdata;
        cb_serve_client = cfg.serve_client_callback;
        serve_to_kill(ss.fd, parent);

        if (0 != g_log_file) {
            fflush(g_log_file);
        }

        fflush(0);

        /* Not exit(3): The atexit handlers of the parent (e.g. its leak
         * checks) are not ours */
        _exit(EXIT_SUCCESS);

    } else {

        /* We are the parent process */

        close(ss.fd);
        ss.fd = -1;

        remember_server_pid(pid);

        if (0 != server_pid) {
            *server_pid = pid;
        }

        *server_port = ss.port;

        return true;
    }
}

/*----------------------------------------------------------------------------*/

static void remove_log_file_of(pid_t pid) {

    /* The log of a server process (make_log_file_name) is of no use once
     * the process was stopped by its test: one file for each server which
     * was ever started was left in /tmp. Called once the process was
     * reaped, it does not write any more.
     *
     * Of the servers started here only: any process may be stopped with
     * ov_test_tcp_stop_process, and the file with the pid of another one
     * in its name is not ours. */

    if (!forget_server_pid(pid))
        return;

    char name[64] = {0};
    unlink(log_file_name_of(pid, name, sizeof(name)));
}

/*----------------------------------------------------------------------------*/

bool ov_test_tcp_stop_process(pid_t pid) {

    /* kill(2) signals our process group for 0 and every process we may
     * signal for -1 */
    if (0 >= pid) {
        ERR("Refusing to stop process %i", pid);
        return false;
    }

    OUT("We are %i", getpid());

    int wstat = 0;

    /* Only a child of ours is signalled: the pid of any other process may
     * have been taken by someone else since. A child which ended is not
     * reaped yet (0 or pid here), its pid stays ours until waitpid. */
    pid_t state = -1;
    do {
        state = waitpid(pid, &wstat, WNOHANG);
    } while ((0 > state) && (EINTR == errno));

    if (pid == state) {
        OUT("TCP Server process exited");
        remove_log_file_of(pid);
        return true;
    }

    if (0 > state) {
        ERR("Refusing to stop %i: not a child of ours", pid);
        remove_log_file_of(pid);
        return false;
    }

    OUT("Sending SIGTERM to %i", pid);
    kill(pid, SIGTERM);

    /* Up to 2 seconds to terminate on its own */
    for (size_t i = 0; i < 200; ++i) {

        pid_t done = waitpid(pid, &wstat, WNOHANG);

        if ((0 > done) && (EINTR == errno)) {
            continue;
        }

        if (pid == done) {
            OUT("TCP Server process exited");
            remove_log_file_of(pid);
            return true;
        }

        if (0 > done) {
            /* ECHILD: not ours (any more), reaped elsewhere. Remembered,
             * its pid was taken by another process some day, and the
             * stop of that one removed the file of its name. */
            ERR("Could not wait for tcp server process to terminate");
            remove_log_file_of(pid);
            return false;
        }

        usleep(10 * 1000);
    }

    OUT("Sending SIGKILL to %i", pid);
    kill(pid, SIGKILL);

    pid_t done = -1;
    do {
        done = waitpid(pid, &wstat, 0);
    } while ((0 > done) && (EINTR == errno));

    if (0 > done) {

        ERR("Could not wait for tcp server process to terminate");
        remove_log_file_of(pid);
        return false;

    } else {

        OUT("TCP Server process exited");
        remove_log_file_of(pid);
        return true;
    }
}

/*----------------------------------------------------------------------------*/
