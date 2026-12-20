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

        @author         Michael J. Beer, DLR/GSOC

        ------------------------------------------------------------------------
*/

#include <errno.h>
#include <ov_net/ov_socket.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <ov_net/ov_mc_socket.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

static int recv_socket(char const *mc_group, int port) {

    ov_socket_configuration scfg = {.port = port, .type = UDP};

    size_t max_hostlen = sizeof(scfg.host);

    strncpy(scfg.host, mc_group, max_hostlen);
    scfg.host[max_hostlen - 1] = 0;

    int fd = ov_mc_socket(scfg);

    if (0 > fd)
        return fd;

    /* ov_mc_socket is nonblocking: the receive loop spun with EAGAIN at
     * full CPU load. */
    int flags = fcntl(fd, F_GETFL);

    if ((-1 == flags) || (-1 == fcntl(fd, F_SETFL, flags & ~O_NONBLOCK))) {
        close(fd);
        return -1;
    }

    return fd;
}

/*----------------------------------------------------------------------------*/

static int parse_port(char const *str) {

    /* atoi took e.g. "abc" as 0 and 70000 as 4464 */

    char *end = NULL;
    errno = 0;

    unsigned long port = strtoul(str, &end, 10);

    if ((0 != errno) || (end == str) || (0 != *end) || ('-' == str[0]) ||
        (0 == port) || (port > UINT16_MAX)) {

        fprintf(stderr, "Invalid port: %s\n", str);
        return -1;
    }

    return (int)port;
}

/*----------------------------------------------------------------------------*/

static int send_socket(void) {

    ov_socket_configuration scfg = {
        .host = "0.0.0.0", .port = 0, .type = UDP};

    return ov_socket_create(scfg, false, 0);
}

/*----------------------------------------------------------------------------*/

static void receive_from(int fd) {

    char buf[1001] = {0};

    while (true) {

        ssize_t read_octets = recv(fd, buf, sizeof(buf) - 1, 0);

        if (read_octets >= 0) {

            buf[(size_t)read_octets] = 0;
            fprintf(stdout, "    GOT: %s\n", buf);
            // to a pipe, the lines came late or were lost at the end
            fflush(stdout);

        } else if ((EAGAIN != errno) && (EINTR != errno)) {

            // the error was printed again and again
            fprintf(stderr, "Could not read from socket: %s\n",
                    strerror(errno));
            return;
        }
    }
}

/*----------------------------------------------------------------------------*/

static void send_to(int fd, const struct sockaddr *dest, socklen_t destlen) {

    uint64_t counter = 0;
    char buf[31] = {0};

    while (true) {

        snprintf(buf, sizeof(buf), "Paket no %18" PRIu64, ++counter);

        if (sizeof(buf) != sendto(fd, buf, sizeof(buf), 0, dest, destlen)) {
            fprintf(stderr, "Could not send: %s\n", strerror(errno));
        } else {
            fprintf(stderr, "Sent %s\n", buf);
        }

        sleep(1);
    };
}

/*----------------------------------------------------------------------------*/

static void loopback(int read_fd, int fd, const struct sockaddr *dest,
                     socklen_t destlen) {

    char buf[1001] = {0};

    while (true) {

        ssize_t read_octets = recv(read_fd, buf, sizeof(buf) - 1, 0);

        if (read_octets >= 0) {

            buf[(size_t)read_octets] = 0;
            fprintf(stdout, "     GOT: %s\n", buf);
            fflush(stdout);

            if (read_octets ==
                sendto(fd, buf, (size_t)read_octets, 0, dest, destlen)) {

                fprintf(stderr, "Sent %s\n", buf);

            } else {

                fprintf(stderr, "Could not send: %s\n", strerror(errno));
            }

        } else if ((errno != EAGAIN) && (EINTR != errno)) {

            // the error was printed again and again
            fprintf(stderr, "Could not read from socket: %s\n",
                    strerror(errno));
            return;
        }
    }
}

/*----------------------------------------------------------------------------*/

int main(int argc, char const **argv) {

    bool help = (argc > 1) && ((0 == strcmp(argv[1], "-h")) ||
                               (0 == strcmp(argv[1], "--help")));

    // e.g. --lopback was ignored, and with it the mode asked for
    bool invalid = (4 > argc) || (5 < argc) ||
                   ((5 == argc) && (0 != strcmp("--loopback", argv[4])));

    if (help || invalid) {

        fprintf(help ? stdout : stderr,
                " Multicast test server/client\n\n"
                " Joins multicast group and prints any payload received by "
                "this group to stdout.\n"
                " Simultaneously, loop infinitly and send an increasing "
                "sequence number via UDP to another mutlicast group, one "
                "packet per second.\n\n"
                "     Usage: %s OUR_MULTICAST_IP THEIR_MULTICAST_IP PORT "
                "[--loopback]\n"
                "\n\n"
                "          --loopback Loopback - mode: Don't send "
                "continuously, but wait for incoming data and send it back to "
                "sender unaltered\n",
                argv[0]);

        return help ? EXIT_SUCCESS : EXIT_FAILURE;

    } else {

        int port = parse_port(argv[3]);
        if (0 > port)
            return EXIT_FAILURE;

        struct sockaddr_storage dest = {0};

        // an invalid IP was sent to without any notice
        if (!ov_socket_fill_sockaddr_storage(&dest, AF_INET, argv[2],
                                             (uint16_t)port)) {

            fprintf(stderr, "Invalid IPv4 address: %s\n", argv[2]);
            return EXIT_FAILURE;
        }

        socklen_t destlen = sizeof(struct sockaddr_in);

        int recv_fd = recv_socket(argv[1], port);
        int send_fd = send_socket();

        pid_t pid = 0;

        if ((0 > recv_fd) || (0 > send_fd)) {

            fprintf(stderr, "Could not open socket: %s\n", strerror(errno));
            if (0 <= recv_fd)
                close(recv_fd);
            if (0 <= send_fd)
                close(send_fd);
            return EXIT_FAILURE;

        } else if (5 == argc) {

            loopback(recv_fd, send_fd, (struct sockaddr *)&dest, destlen);
            close(send_fd);
            close(recv_fd);

        } else if (0 > (pid = fork())) {

            // went on as parent, which sends only
            fprintf(stderr, "Could not fork: %s\n", strerror(errno));
            close(send_fd);
            close(recv_fd);
            return EXIT_FAILURE;

        } else if (0 == pid) {
            close(send_fd);
            receive_from(recv_fd);
            close(recv_fd);
        } else {
            close(recv_fd);
            send_to(send_fd, (struct sockaddr *)&dest, destlen);
            close(send_fd);
        }

        // the loops end on errors only
        return EXIT_FAILURE;
    }
}
