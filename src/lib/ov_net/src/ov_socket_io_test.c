/***
        ------------------------------------------------------------------------

        Copyright (c) 2018 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_socket_io_test.c
        @author         Michael Beer
        @author         Markus Toepfer

        @date           2018-12-14

        Unit tests for ov_socket_io.c.

        ------------------------------------------------------------------------
*/
#include <sys/stat.h>
#include <netdb.h>
#include <stdio.h>

/* check_create_closes_failed_candidates needs a host with more than one
 * address, of which the first ones fail. getaddrinfo of ov_socket.c is
 * replaced by a function which puts the same host with another port in
 * front of the result, if such a port is set. */

static const char *check_candidate_port = NULL;

static int check_getaddrinfo(const char *node, const char *service,
                             const struct addrinfo *hints,
                             struct addrinfo **res) {

    int result = getaddrinfo(node, service, hints, res);

    if ((0 != result) || !check_candidate_port)
        return result;

    struct addrinfo *first = NULL;

    if (0 != getaddrinfo(node, check_candidate_port, hints, &first))
        return result;

    struct addrinfo *last = first;
    while (last->ai_next)
        last = last->ai_next;

    last->ai_next = *res;
    *res = first;

    return result;
}

#define getaddrinfo check_getaddrinfo
#include "ov_socket_io.c"
#undef getaddrinfo
#include <ov_test/ov_test.h>

#include <signal.h>
#include <sys/wait.h>

#include "../include/ov_event_loop.h"

#ifndef OV_TEST_RESOURCE_DIR
#error "Must provide -D OV_TEST_RESOURCE_DIR=value while compiling this file."
#endif

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

bool check_hostname_localhost(const char *name) {

    if (0 == strncmp(name, "127.0.0.1", strlen("127.0.0.1")))
        return true;

    if (0 == strncmp(name, "::1", strlen("::1")))
        return true;

    return false;
}

/*---------------------------------------------------------------------------*/

int test_ov_socket_create(void) {

    ov_socket_configuration cfg;
    memset(&cfg, 0, sizeof(cfg));
    ov_socket_error err = {0};

    char ip[INET6_ADDRSTRLEN];

    size_t size = 100;
    char host[size];
    char service[size];
    memset(host, 0, size);
    memset(service, 0, size);

    socklen_t ss_len = sizeof(struct sockaddr_storage);
    struct sockaddr_storage ss = {0};
    struct sockaddr_in6 *sock6 = NULL;
    struct sockaddr_in *sock4 = NULL;

    int client = 0;
    int socket, so_opt = 0;
    size_t i = 0;
    socklen_t so_len = sizeof(so_opt);

    int tcp4, udp4, tcp6, udp6 = 0;
    bool created = false;

    // open an UDP server at a given port
    created = false;
    for (i = 2000; i < 65000; i += 11) {

        cfg = (ov_socket_configuration){

            .type = UDP,
            .host[0] = 0,
            .port = i,

        };

        socket = ov_socket_create(cfg, false, &err);

        if (socket > -1) {
            created = true;
            break;
        }
    }

    // check created socket
    memset(&ss, 0, sizeof(struct sockaddr_storage));
    memset(ip, 0, INET6_ADDRSTRLEN);
    testrun(created);
    testrun(0 == getsockopt(socket, SOL_SOCKET, SO_ERROR, &so_opt, &so_len));
    testrun(so_opt == 0);
    testrun(0 == getsockopt(socket, SOL_SOCKET, SO_TYPE, &so_opt, &so_len));
    testrun(so_opt == SOCK_DGRAM);
    testrun(0 == getsockname(socket, (struct sockaddr *)&ss, &ss_len));
    if (AF_INET != ss.ss_family)
        testrun(AF_INET6 == ss.ss_family);
    sock4 = (struct sockaddr_in *)&ss;
    testrun(i == ntohs(sock4->sin_port));
    testrun(0 != inet_ntop(AF_INET, &sock4->sin_addr, ip, INET6_ADDRSTRLEN));
    testrun(0 == strncmp("0.0.0.0", ip, strlen("0.0.0.0")));
    close(socket);

    // open an UDP (DTLS) server at a given port
    created = false;
    for (i = 2000; i < 65000; i += 11) {

        cfg = (ov_socket_configuration){

            .type = DTLS,
            .host[0] = 0,
            .port = i,

        };

        socket = ov_socket_create(cfg, false, &err);

        if (socket > -1) {
            created = true;
            break;
        }
    }

    // check created socket
    memset(&ss, 0, sizeof(struct sockaddr_storage));
    memset(ip, 0, INET6_ADDRSTRLEN);
    testrun(created);
    testrun(0 == getsockopt(socket, SOL_SOCKET, SO_ERROR, &so_opt, &so_len));
    testrun(so_opt == 0);
    testrun(0 == getsockopt(socket, SOL_SOCKET, SO_TYPE, &so_opt, &so_len));
    testrun(so_opt == SOCK_DGRAM);
    testrun(0 == getsockname(socket, (struct sockaddr *)&ss, &ss_len));
    if (AF_INET != ss.ss_family)
        testrun(AF_INET6 == ss.ss_family);
    sock4 = (struct sockaddr_in *)&ss;
    testrun(i == ntohs(sock4->sin_port));
    testrun(0 != inet_ntop(AF_INET, &sock4->sin_addr, ip, INET6_ADDRSTRLEN));
    testrun(0 == strncmp("0.0.0.0", ip, strlen("0.0.0.0")));
    close(socket);

    // open an TCP server at a given port
    created = false;
    for (i = 2000; i < 65000; i += 11) {

        cfg = (ov_socket_configuration){

            .type = TCP,
            .host[0] = 0,
            .port = i,

        };

        socket = ov_socket_create(cfg, false, &err);

        if (socket > -1) {
            created = true;
            break;
        }
    }

    // check created socket
    memset(&ss, 0, sizeof(struct sockaddr_storage));
    memset(ip, 0, INET6_ADDRSTRLEN);
    testrun(created);
    testrun(0 == getsockopt(socket, SOL_SOCKET, SO_ERROR, &so_opt, &so_len));
    testrun(so_opt == 0);
    testrun(0 == getsockopt(socket, SOL_SOCKET, SO_TYPE, &so_opt, &so_len));
    testrun(so_opt == SOCK_STREAM);
    testrun(0 == getsockname(socket, (struct sockaddr *)&ss, &ss_len));

    /*
     *  Default socket may be AF_INET or AF_INET6
     */

    if (AF_INET == ss.ss_family) {

        sock4 = (struct sockaddr_in *)&ss;
        testrun(i == ntohs(sock4->sin_port));
        testrun(0 !=
                inet_ntop(AF_INET, &sock4->sin_addr, ip, INET6_ADDRSTRLEN));
        testrun(0 == strncmp("0.0.0.0", ip, strlen("0.0.0.0")));

    } else {

        testrun(AF_INET6 == ss.ss_family);
        sock6 = (struct sockaddr_in6 *)&ss;
        testrun(i == ntohs(sock6->sin6_port));
        testrun(0 !=
                inet_ntop(AF_INET6, &sock6->sin6_addr, ip, INET6_ADDRSTRLEN));
        testrun(0 == strncmp("::", ip, strlen("::")));
    }

    close(socket);

    // open an TCP (TLS) server at a given port
    created = false;
    for (tcp4 = 2000; tcp4 < 65000; tcp4 += 11) {

        cfg = (ov_socket_configuration){

            .type = TLS,
            .host[0] = 0,
            .port = tcp4,

        };

        socket = ov_socket_create(cfg, false, &err);

        if (socket > -1) {
            created = true;
            break;
        }
    }

    // check created socket
    memset(&ss, 0, sizeof(struct sockaddr_storage));
    memset(ip, 0, INET6_ADDRSTRLEN);
    testrun(created);
    testrun(0 == getsockopt(socket, SOL_SOCKET, SO_ERROR, &so_opt, &so_len));
    testrun(so_opt == 0);
    testrun(0 == getsockopt(socket, SOL_SOCKET, SO_TYPE, &so_opt, &so_len));
    testrun(so_opt == SOCK_STREAM);
    testrun(0 == getsockname(socket, (struct sockaddr *)&ss, &ss_len));
    if (AF_INET == ss.ss_family) {

        sock4 = (struct sockaddr_in *)&ss;
        testrun(i == ntohs(sock4->sin_port));
        testrun(0 !=
                inet_ntop(AF_INET, &sock4->sin_addr, ip, INET6_ADDRSTRLEN));
        testrun(0 == strncmp("0.0.0.0", ip, strlen("0.0.0.0")));

    } else {

        testrun(AF_INET6 == ss.ss_family);
        sock6 = (struct sockaddr_in6 *)&ss;
        testrun(i == ntohs(sock6->sin6_port));
        testrun(0 !=
                inet_ntop(AF_INET6, &sock6->sin6_addr, ip, INET6_ADDRSTRLEN));
        testrun(0 == strncmp("::", ip, strlen("::")));
    }
    close(socket);

    // open UDP (IPv4) server at a given host and port
    created = false;
    for (udp4 = 2000; udp4 < 65000; udp4 += 11) {

        cfg = (ov_socket_configuration){

            .type = UDP,
            .host = "127.0.0.1",
            .port = udp4,

        };

        socket = ov_socket_create(cfg, false, &err);

        if (socket > -1) {
            created = true;
            break;
        }
    }

    // check created socket
    memset(&ss, 0, sizeof(struct sockaddr_storage));
    memset(ip, 0, INET6_ADDRSTRLEN);
    testrun(created);
    testrun(0 == getsockopt(socket, SOL_SOCKET, SO_ERROR, &so_opt, &so_len));
    testrun(so_opt == 0);
    testrun(0 == getsockopt(socket, SOL_SOCKET, SO_TYPE, &so_opt, &so_len));
    testrun(so_opt == SOCK_DGRAM);
    testrun(0 == getsockname(socket, (struct sockaddr *)&ss, &ss_len));
    testrun(AF_INET == ss.ss_family);
    sock4 = (struct sockaddr_in *)&ss;
    testrun(udp4 == ntohs(sock4->sin_port));
    testrun(0 != inet_ntop(AF_INET, &sock4->sin_addr, ip, INET6_ADDRSTRLEN));
    testrun(check_hostname_localhost(ip));

    // open client udp4
    client = ov_socket_create(cfg, true, &err);
    memset(&ss, 0, sizeof(struct sockaddr_storage));
    memset(ip, 0, INET6_ADDRSTRLEN);
    testrun(created);
    testrun(0 == getsockopt(client, SOL_SOCKET, SO_ERROR, &so_opt, &so_len));
    testrun(so_opt == 0);
    testrun(0 == getsockopt(client, SOL_SOCKET, SO_TYPE, &so_opt, &so_len));
    testrun(so_opt == SOCK_DGRAM);
    testrun(0 == getsockname(client, (struct sockaddr *)&ss, &ss_len));
    testrun(AF_INET == ss.ss_family);
    sock4 = (struct sockaddr_in *)&ss;
    testrun(udp4 != ntohs(sock4->sin_port));
    testrun(0 != inet_ntop(AF_INET, &sock4->sin_addr, ip, INET6_ADDRSTRLEN));
    testrun(check_hostname_localhost(ip));

    close(client);
    close(socket);

    // open client UDP no server up
    client = ov_socket_create(cfg, true, &err);
    testrun(client > 0);
    close(client);

    // open UDP (IPv6) server at a given host and port
    created = false;
    for (udp6 = 2000; udp6 < 65000; udp6 += 11) {

        cfg = (ov_socket_configuration){

            .type = UDP,
            .host = "::",
            .port = udp6,

        };

        socket = ov_socket_create(cfg, false, &err);

        if (socket > -1) {
            created = true;
            break;
        }
    }

    // check created socket
    memset(&ss, 0, sizeof(struct sockaddr_storage));
    memset(ip, 0, INET6_ADDRSTRLEN);
    testrun(created);
    testrun(0 == getsockopt(socket, SOL_SOCKET, SO_ERROR, &so_opt, &so_len));
    testrun(so_opt == 0);
    testrun(0 == getsockopt(socket, SOL_SOCKET, SO_TYPE, &so_opt, &so_len));
    testrun(so_opt == SOCK_DGRAM);
    testrun(0 == getsockname(socket, (struct sockaddr *)&ss, &ss_len));
    testrun(AF_INET6 == ss.ss_family);
    sock6 = (struct sockaddr_in6 *)&ss;
    testrun(udp6 == ntohs(sock6->sin6_port));
    testrun(0 != inet_ntop(AF_INET6, &sock6->sin6_addr, ip, INET6_ADDRSTRLEN));
    testrun(0 == strncmp("::", ip, strlen("::")));

    // open client udp6
    client = ov_socket_create(cfg, true, &err);
    memset(&ss, 0, sizeof(struct sockaddr_storage));
    memset(ip, 0, INET6_ADDRSTRLEN);
    testrun(created);
    testrun(0 == getsockopt(client, SOL_SOCKET, SO_ERROR, &so_opt, &so_len));
    testrun(so_opt == 0);
    testrun(0 == getsockopt(client, SOL_SOCKET, SO_TYPE, &so_opt, &so_len));
    testrun(so_opt == SOCK_DGRAM);
    testrun(0 == getsockname(client, (struct sockaddr *)&ss, &ss_len));
    testrun(AF_INET6 == ss.ss_family);
    sock6 = (struct sockaddr_in6 *)&ss;
    testrun(udp6 != ntohs(sock6->sin6_port));
    testrun(0 != inet_ntop(AF_INET6, &sock6->sin6_addr, ip, INET6_ADDRSTRLEN));
    testrun(0 == strncmp("::", ip, strlen("::")));

    close(client);
    close(socket);

    // open client UDP no server upp6
    client = ov_socket_create(cfg, true, &err);
    testrun(client > 0);
    close(client);

    // open UDP (IPv4) server at a given host and port
    created = false;
    for (udp4 = 2000; udp4 < 65000; udp4 += 11) {

        cfg = (ov_socket_configuration){

            .type = UDP,
            .host = "127.0.0.1",
            .port = udp4,

        };

        socket = ov_socket_create(cfg, false, &err);

        if (socket > -1) {
            created = true;
            break;
        }
    }

    // check created socket
    memset(&ss, 0, sizeof(struct sockaddr_storage));
    memset(ip, 0, INET6_ADDRSTRLEN);
    testrun(created);
    testrun(0 == getsockopt(socket, SOL_SOCKET, SO_ERROR, &so_opt, &so_len));
    testrun(so_opt == 0);
    testrun(0 == getsockopt(socket, SOL_SOCKET, SO_TYPE, &so_opt, &so_len));
    testrun(so_opt == SOCK_DGRAM);
    testrun(0 == getsockname(socket, (struct sockaddr *)&ss, &ss_len));
    testrun(AF_INET == ss.ss_family);
    sock4 = (struct sockaddr_in *)&ss;
    testrun(udp4 == ntohs(sock4->sin_port));
    testrun(0 != inet_ntop(AF_INET, &sock4->sin_addr, ip, INET6_ADDRSTRLEN));
    testrun(check_hostname_localhost(ip));

    // open client udp4
    client = ov_socket_create(cfg, true, &err);
    memset(&ss, 0, sizeof(struct sockaddr_storage));
    memset(ip, 0, INET6_ADDRSTRLEN);
    testrun(created);
    testrun(0 == getsockopt(client, SOL_SOCKET, SO_ERROR, &so_opt, &so_len));
    testrun(so_opt == 0);
    testrun(0 == getsockopt(client, SOL_SOCKET, SO_TYPE, &so_opt, &so_len));
    testrun(so_opt == SOCK_DGRAM);
    testrun(0 == getsockname(client, (struct sockaddr *)&ss, &ss_len));
    testrun(AF_INET == ss.ss_family);
    sock4 = (struct sockaddr_in *)&ss;
    testrun(udp4 != ntohs(sock4->sin_port));
    testrun(0 != inet_ntop(AF_INET, &sock4->sin_addr, ip, INET6_ADDRSTRLEN));
    testrun(check_hostname_localhost(ip));

    close(client);
    close(socket);

    // open client UDP no server up
    client = ov_socket_create(cfg, true, &err);
    testrun(client > 0);
    close(client);

    // open TCP (IPv6) server at a given host and port
    created = false;
    for (tcp6 = 2000; tcp6 < 65000; tcp6 += 11) {

        cfg = (ov_socket_configuration){

            .type = TCP,
            .host = "::",
            .port = tcp6,

        };

        socket = ov_socket_create(cfg, false, &err);

        if (socket > -1) {
            created = true;
            break;
        }
    }

    // check created socket
    memset(&ss, 0, sizeof(struct sockaddr_storage));
    memset(ip, 0, INET6_ADDRSTRLEN);
    testrun(created);
    testrun(0 == getsockopt(socket, SOL_SOCKET, SO_ERROR, &so_opt, &so_len));
    testrun(so_opt == 0);
    testrun(0 == getsockopt(socket, SOL_SOCKET, SO_TYPE, &so_opt, &so_len));
    testrun(so_opt == SOCK_STREAM);
    testrun(0 == getsockname(socket, (struct sockaddr *)&ss, &ss_len));
    testrun(AF_INET6 == ss.ss_family);
    sock6 = (struct sockaddr_in6 *)&ss;
    testrun(tcp6 == ntohs(sock6->sin6_port));
    testrun(0 != inet_ntop(AF_INET6, &sock6->sin6_addr, ip, INET6_ADDRSTRLEN));
    testrun(0 == strncmp("::", ip, strlen("::")));

    // open client tcp6
    client = ov_socket_create(cfg, true, &err);
    memset(&ss, 0, sizeof(struct sockaddr_storage));
    memset(ip, 0, INET6_ADDRSTRLEN);
    testrun(created);
    testrun(0 == getsockopt(client, SOL_SOCKET, SO_ERROR, &so_opt, &so_len));
    testrun(so_opt == 0);
    testrun(0 == getsockopt(client, SOL_SOCKET, SO_TYPE, &so_opt, &so_len));
    testrun(so_opt == SOCK_STREAM);
    testrun(0 == getsockname(client, (struct sockaddr *)&ss, &ss_len));
    testrun(AF_INET6 == ss.ss_family);
    sock6 = (struct sockaddr_in6 *)&ss;
    testrun(tcp6 != ntohs(sock6->sin6_port));
    testrun(0 != inet_ntop(AF_INET6, &sock6->sin6_addr, ip, INET6_ADDRSTRLEN));
    testrun(0 == strncmp("::", ip, strlen("::")));

    close(client);
    close(socket);

    // open client TCP no server tcp6
    client = ov_socket_create(cfg, true, &err);
    testrun(client < 0);
    close(client);

    // open a local server socket
    char *path = "/tmp/testsocket_path";
    unlink(path);

    cfg =
        (ov_socket_configuration){.type = LOCAL, .host = "/tmp/testsocket_path"

        };

    socket = ov_socket_create(cfg, false, &err);
    testrun(socket > -1);
    testrun(0 == access(path, F_OK));
    close(socket);
    unlink(path);

    socket = 0;
    testrun(-1 == access(path, F_OK));

    // reopen server socket
    socket = ov_socket_create(cfg, false, &err);
    testrun(socket > -1);
    testrun(0 == access(path, F_OK));

    // open client socket
    client = ov_socket_create(cfg, true, &err);
    testrun(socket > -1);

    close(socket);
    close(client);
    unlink(path);

    // try to open local without server
    socket = ov_socket_create(cfg, true, &err);
    testrun(socket == -1);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_ov_socket_create_udp_port_in_use(void) {

    /* A UDP port in use is not bound again (SO_REUSEADDR is for TCP
     * only): ICE takes the next port of its range when a bind fails. */

    ov_socket_configuration udp = {.type = UDP, .host = "127.0.0.1"};

    int first = ov_socket_create(udp, false, NULL);
    testrun(-1 != first);

    ov_socket_data local = {0};
    testrun(ov_socket_get_data(first, &local, NULL));
    testrun(0 != local.port);

    udp.port = local.port;
    testrun(-1 == ov_socket_create(udp, false, NULL));

    int opt = 0;
    socklen_t len = sizeof(opt);
    testrun(0 == getsockopt(first, SOL_SOCKET, SO_REUSEADDR, &opt, &len));
    testrun(0 == opt);

    // a TCP listener sets it
    ov_socket_configuration tcp = {.type = TCP, .host = "127.0.0.1"};
    int listener = ov_socket_create(tcp, false, NULL);
    testrun(-1 != listener);
    len = sizeof(opt);
    testrun(0 == getsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &opt, &len));
    testrun(0 != opt);

    // members of a multicast group bind its port each
    ov_socket_configuration mc = {.type = UDP, .host = "229.0.0.1"};
    int member = ov_socket_create(mc, false, NULL);
    testrun(-1 != member);
    testrun(ov_socket_get_data(member, &local, NULL));
    mc.port = local.port;
    int other = ov_socket_create(mc, false, NULL);
    testrun(-1 != other);

    close(member);
    close(other);
    close(first);
    close(listener);
    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_ov_socket_close(void) {

    testrun(0 > ov_socket_close(-1));
    testrun(0 > ov_socket_close(-13));

    ov_socket_configuration cfg = (ov_socket_configuration){

        .type = LOCAL, .host = "/tmp/testsocket_path"

    };

    int fd = ov_socket_create(cfg, false, NULL);

    testrun(0 > ov_socket_close(fd));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_close_local(void) {

    char *path = "/tmp/testsocket_path";

    ov_socket_configuration cfg = (ov_socket_configuration){

        .type = LOCAL, .host = "/tmp/testsocket_path"

    };

    int socket = ov_socket_create(cfg, false, NULL);
    testrun(socket > -1);
    testrun(0 == access(path, F_OK));
    close(socket);
    testrun(0 == access(path, F_OK));

    // use close with unlink
    socket = ov_socket_create(cfg, false, NULL);
    testrun(socket > -1);
    testrun(0 == access(path, F_OK));
    testrun(0 == ov_socket_close_local(socket));
    testrun(0 != access(path, F_OK));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_set_dont_fragment(void) {

    ov_socket_configuration cfg;
    memset(&cfg, 0, sizeof(cfg));

    int socket, so_opt = 0;
    socklen_t so_len = sizeof(so_opt);

    testrun(so_len > 0);

    // start some socket
    cfg = (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"};

    socket = ov_socket_create(cfg, false, NULL);
    testrun(socket > -1);

#if defined(IP_DONTFRAG)
    testrun(0 == getsockopt(socket, IPPROTO_IP, IP_DONTFRAG, &so_opt, &so_len));
    testrun(0 == so_opt);
    testrun(ov_socket_set_dont_fragment(socket));
    testrun(0 == getsockopt(socket, IPPROTO_IP, IP_DONTFRAG, &so_opt, &so_len));
    testrun(1 == so_opt);
#elif defined(IP_MTU_DISCOVER)
    testrun(0 ==
            getsockopt(socket, IPPROTO_IP, IP_MTU_DISCOVER, &so_opt, &so_len));
    testrun(1 == so_opt);
    testrun(ov_socket_set_dont_fragment(socket));
    testrun(0 ==
            getsockopt(socket, IPPROTO_IP, IP_MTU_DISCOVER, &so_opt, &so_len));
    testrun(IP_PMTUDISC_DO == so_opt);
#endif

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_ensure_nonblocking(void) {

    ov_socket_configuration cfg;
    memset(&cfg, 0, sizeof(cfg));

    int socket;

    // start some socket
    cfg = (ov_socket_configuration){.type = UDP};

    socket = ov_socket_create(cfg, false, NULL);
    testrun(socket > -1);

    int flags = 0;

    testrun(!(O_NONBLOCK & fcntl(socket, F_GETFL, flags)));
    testrun(ov_socket_ensure_nonblocking(socket));
    testrun((O_NONBLOCK & fcntl(socket, F_GETFL, flags)));
    testrun(ov_socket_ensure_nonblocking(socket));
    testrun((O_NONBLOCK & fcntl(socket, F_GETFL, flags)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_set_reuseaddress(void) {

    ov_socket_configuration cfg;
    memset(&cfg, 0, sizeof(cfg));

    int socket, so_opt = 0;
    socklen_t so_len = sizeof(so_opt);

    // start some socket
    cfg = (ov_socket_configuration){.type = TCP};

    socket = ov_socket_create(cfg, false, NULL);
    testrun(socket > -1);

    so_opt = 0;
    setsockopt(socket, SOL_SOCKET, SO_REUSEADDR, &so_opt, so_len);

    testrun(0 ==
            getsockopt(socket, SOL_SOCKET, SO_REUSEADDR, &so_opt, &so_len));
    testrun(0 == so_opt);
    testrun(ov_socket_set_reuseaddress(socket));
    testrun(0 ==
            getsockopt(socket, SOL_SOCKET, SO_REUSEADDR, &so_opt, &so_len));

    /*
     *  macOS returns 4 instead of 1
     */
    testrun(0 < so_opt);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_create_at_interface(void) {

    ov_socket_configuration cfg;
    memset(&cfg, 0, sizeof(cfg));
    ov_socket_configuration empty;
    memset(&empty, 0, sizeof(empty));

    char ip[INET6_ADDRSTRLEN];
    memset(&ip, 0, INET6_ADDRSTRLEN);

    socklen_t ss_len = sizeof(struct sockaddr_storage);
    struct sockaddr_storage ss = {0};
    struct sockaddr_in *sock4 = NULL;

    struct ifaddrs *if_lo_addr = NULL;
    struct ifaddrs *ifaddr = NULL, *ifa = NULL;

    char *if_lo = "lo";
    int socket = 0, n = 0, family = 0;

    // prepare and get localhost IPv4 or IPv6

    testrun(getifaddrs(&ifaddr) != -1);
    for (ifa = ifaddr, n = 0; ifa != NULL; ifa = ifa->ifa_next, n++) {

        if (ifa->ifa_addr == NULL)
            continue;

        family = ifa->ifa_addr->sa_family;
        if (family == AF_INET || family == AF_INET6) {

            if (0 == strncmp(if_lo, ifa->ifa_name, strlen(if_lo))) {
                if_lo_addr = ifa;
                break;
            }
        }
    }

    testrun(if_lo_addr != NULL);

    // create socket at interface localhost
    cfg = (ov_socket_configuration){.type = UDP};

    testrun(-1 == ov_socket_create_at_interface(NULL, empty, NULL));
    testrun(-1 == ov_socket_create_at_interface(if_lo_addr, empty, NULL));
    testrun(-1 == ov_socket_create_at_interface(NULL, cfg, NULL));

    socket = ov_socket_create_at_interface(if_lo_addr, cfg, NULL);
    testrun(socket >= 0);
    // check socket ip
    testrun(0 == getsockname(socket, (struct sockaddr *)&ss, &ss_len));
    testrun(AF_INET == ss.ss_family);
    sock4 = (struct sockaddr_in *)&ss;
    testrun(0 < ntohs(sock4->sin_port));
    testrun(0 != inet_ntop(AF_INET, &sock4->sin_addr, ip, INET6_ADDRSTRLEN));
    testrun(check_hostname_localhost(ip));
    close(socket);
    free(ifaddr);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/


int test_ov_socket_is_dgram(void) {

    ov_socket_configuration config = {.type = UDP};

    int udp = ov_socket_create(config, false, NULL);
    config.type = TCP;
    int tcp = ov_socket_create(config, false, NULL);

    testrun(udp >= 0);
    testrun(tcp >= 0);

    testrun(ov_socket_is_dgram(udp));
    testrun(!ov_socket_is_dgram(tcp));
    testrun(!ov_socket_is_dgram(-1));

    close(udp);
    close(tcp);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_open_server(void) {

    testrun(0 > ov_socket_open_server(0));

    ov_socket_configuration scfg = {0};

    testrun(0 > ov_socket_open_server(&scfg));

    strcpy(scfg.host, "localhost");
    testrun(0 > ov_socket_open_server(&scfg));

    scfg.type = TCP;

    int sfd = ov_socket_open_server(&scfg);
    testrun(-1 < sfd);
    testrun(0 != scfg.port);

    // try to actually connect to the presumedly opened port...
    int client = ov_socket_create(scfg, true, 0);
    testrun(-1 < client);

    close(client);
    close(sfd);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/


int test_ov_socket_connect(void) {

    ov_socket_configuration config1 =
        (ov_socket_configuration){.host = "0.0.0.0", .type = UDP};

    ov_socket_configuration config2 =
        (ov_socket_configuration){.host = "0.0.0.0", .type = UDP};

    int socket1 = ov_socket_create(config1, false, NULL);
    int socket2 = ov_socket_create(config2, false, NULL);

    testrun(socket1 >= 0);
    testrun(socket2 >= 0);

    ov_socket_data data1 = {0};
    ov_socket_data data2 = {0};
    ov_socket_data data3 = {0};

    testrun(ov_socket_get_data(socket1, &data1, NULL));
    testrun(ov_socket_get_data(socket2, &data2, NULL));

    // connect socket2 to socket1

    testrun(!ov_socket_connect(-1, &data1.sa));
    testrun(!ov_socket_connect(socket2, NULL));
    testrun(!ov_socket_connect(-1, NULL));

    testrun(ov_socket_connect(socket2, &data1.sa));
    testrun(ov_socket_get_data(socket2, NULL, &data3));

    testrun(data1.sa.ss_family == data3.sa.ss_family);
    testrun(data1.port == data3.port);
    // Here will will get a specific IP interface
    // fprintf(stdout, "data3 %s\n", data3.host);
    // testrun(0 == strncmp(data1.host, data3.host, OV_HOST_NAME_MAX));

    data3 = (ov_socket_data){0};
    testrun(ov_socket_unconnect(socket2));
    testrun(ov_socket_get_data(socket2, &data3, NULL));

    testrun(data1.sa.ss_family == data2.sa.ss_family);
    testrun(data2.port == data3.port);
    // Here may get a specific IP interface
    // fprintf(stdout, "data3 %s\n", data3.host);
    // testrun(0 == strncmp(data2.host, data3.host, OV_HOST_NAME_MAX));

    testrun(ov_socket_unconnect(socket1));
    testrun(ov_socket_get_data(socket1, &data3, NULL));

    testrun(data1.sa.ss_family == data2.sa.ss_family);
    testrun(data1.port == data3.port);
    testrun(0 == strncmp(data1.host, data3.host, OV_HOST_NAME_MAX));

    close(socket2);
    config2 = (ov_socket_configuration){.host = "::1", .type = UDP};
    socket2 = ov_socket_create(config2, false, NULL);
    testrun(ov_socket_get_data(socket2, &data2, NULL));

    testrun(!ov_socket_connect(socket1, &data2.sa));
    close(socket1);
    config1 = (ov_socket_configuration){.host = "::1", .type = UDP};
    socket1 = ov_socket_create(config1, false, NULL);
    testrun(ov_socket_get_data(socket1, &data1, NULL));

    testrun(ov_socket_connect(socket1, &data2.sa));
    testrun(ov_socket_get_data(socket1, NULL, &data3));

    testrun(data1.sa.ss_family == data3.sa.ss_family);
    testrun(data2.port == data3.port);
    testrun(0 == strncmp(data2.host, data3.host, OV_HOST_NAME_MAX));

    testrun(ov_socket_unconnect(socket1));
    testrun(ov_socket_unconnect(socket2));

    // check we can send between unconnected sockets

    testrun(ov_socket_ensure_nonblocking(socket1));
    testrun(ov_socket_ensure_nonblocking(socket2));

    int r = -1;
    errno = EAGAIN;

    size_t len = sizeof(struct sockaddr_in6);

    while ((r == -1) && (errno == EAGAIN)) {

        r = sendto(socket1, "test", 4, 0, (struct sockaddr *)&data2.sa, len);
    }

    testrun(r == 4);

    char buf[10] = {0};

    r = -1;
    errno = EAGAIN;

    struct sockaddr_storage sa = {0};
    socklen_t sa_len = sizeof(sa);

    while ((r == -1) && (errno == EAGAIN)) {

        r = recvfrom(socket2, buf, 10, 0, (struct sockaddr *)&sa, &sa_len);
    }

    testrun(r == 4);
    testrun(0 == strncmp(buf, "test", 4));

    r = -1;
    errno = EAGAIN;

    while ((r == -1) && (errno == EAGAIN)) {

        r = sendto(socket2, "abcd", 4, 0, (struct sockaddr *)&data1.sa, len);
    }

    testrun(r == 4);

    memset(buf, 0, 10);

    r = -1;
    errno = EAGAIN;

    while ((r == -1) && (errno == EAGAIN)) {

        r = recvfrom(socket1, buf, 10, 0, (struct sockaddr *)&sa, &sa_len);
    }

    testrun(r == 4);
    testrun(0 == strncmp(buf, "abcd", 4));

    close(socket1);
    close(socket2);

    config1 = (ov_socket_configuration){.host = "::1", .type = UDP};
    socket1 = ov_socket_create(config1, false, NULL);
    testrun(ov_socket_get_data(socket1, &data1, NULL));

    config2 = (ov_socket_configuration){.host = "::1", .type = TCP};
    socket2 = ov_socket_create(config2, false, NULL);
    testrun(ov_socket_get_data(socket2, &data2, NULL));

    // we can connect a UDP to an TCP socket
    testrun(ov_socket_connect(socket1, &data2.sa));
    // we cannot connect a TCP to an UDP socket
    testrun(!ov_socket_connect(socket2, &data1.sa));

    close(socket1);
    close(socket2);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_unconnect(void) {

    ov_socket_configuration config1 =
        (ov_socket_configuration){.host = "127.0.0.1", .type = UDP};

    ov_socket_configuration config2 =
        (ov_socket_configuration){.host = "127.0.0.1", .type = UDP};

    int socket1 = ov_socket_create(config1, false, NULL);
    int socket2 = ov_socket_create(config2, false, NULL);

    testrun(socket1 >= 0);
    testrun(socket2 >= 0);

    ov_socket_data data1 = {0};
    ov_socket_data data2 = {0};
    ov_socket_data data3 = {0};

    testrun(ov_socket_get_data(socket1, &data1, NULL));
    testrun(ov_socket_get_data(socket2, &data2, NULL));
    testrun(0 != data1.port);
    testrun(0 != data2.port);

    testrun(!ov_socket_unconnect(-1));

    // unconnected socket
    testrun(ov_socket_unconnect(socket1));
    testrun(ov_socket_unconnect(socket2));

    // check port still set
    testrun(ov_socket_get_data(socket1, &data3, NULL));
    testrun(data3.port == data1.port);
    testrun(ov_socket_get_data(socket2, &data3, NULL));
    testrun(data3.port == data2.port);

    // connect socket2 to socket1
    testrun(ov_socket_connect(socket2, &data1.sa));

    testrun(ov_socket_get_data(socket2, NULL, &data3));
    testrun(data1.sa.ss_family == data3.sa.ss_family);
    testrun(data1.port == data3.port);
    testrun(0 == strncmp(data1.host, data3.host, OV_HOST_NAME_MAX));

    testrun(ov_socket_unconnect(socket2));
    testrun(ov_socket_get_data(socket2, &data3, NULL));

    testrun(data1.sa.ss_family == data2.sa.ss_family);
    testrun(data2.port == data3.port);
    // unconnect will set to all interfaces
    if (0 != strncmp("0.0.0.0", data3.host, OV_HOST_NAME_MAX))
        testrun(0 == strncmp("127.0.0.1", data3.host, OV_HOST_NAME_MAX));
            close(socket1);
    close(socket2);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool unix_connect_and_send(int server, const struct sockaddr_un *addr) {

    int client = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (client < 0) return false;

    struct sockaddr_storage remote = {0};
    memcpy(&remote, addr, sizeof(*addr));

    char buffer[8] = {0};
    bool ok = ov_socket_connect(client, &remote) &&
              (4 == send(client, "ping", 4, 0)) &&
              (4 == recv(server, buffer, sizeof(buffer), 0)) &&
              (0 == memcmp(buffer, "ping", 4));

    close(client);
    return ok;
}

/* AF_UNIX: a path, and on Linux an abstract name, which matches with its
 * exact length only (up to 4.6.6 sizeof(struct sockaddr_un) was passed) */
int test_ov_socket_connect_unix(void) {

    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    snprintf(addr.sun_path, sizeof(addr.sun_path),
             "/tmp/ov_socket_connect_unix_%ld", (long)getpid());
    unlink(addr.sun_path);

    int server = socket(AF_UNIX, SOCK_DGRAM, 0);
    testrun(0 <= server);
    testrun(0 == bind(server, (struct sockaddr *)&addr,
                      (socklen_t)(offsetof(struct sockaddr_un, sun_path) +
                                  strlen(addr.sun_path) + 1)));
    testrun(unix_connect_and_send(server, &addr));

    // nobody there
    unlink(addr.sun_path);
    int client = socket(AF_UNIX, SOCK_DGRAM, 0);
    testrun(0 <= client);
    struct sockaddr_storage remote = {0};
    memcpy(&remote, &addr, sizeof(addr));
    testrun(!ov_socket_connect(client, &remote));
    close(client);
    close(server);

#if defined(__linux__)

    struct sockaddr_un abstract = {.sun_family = AF_UNIX};
    int len = snprintf(abstract.sun_path + 1, sizeof(abstract.sun_path) - 1,
                       "ov_socket_connect_unix_%ld", (long)getpid());
    testrun(0 < len);

    server = socket(AF_UNIX, SOCK_DGRAM, 0);
    testrun(0 <= server);
    testrun(0 == bind(server, (struct sockaddr *)&abstract,
                      (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 +
                                  (size_t)len)));
    testrun(unix_connect_and_send(server, &abstract));
    close(server);

#endif

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_get_send_buffer_size(void) {

    ov_socket_configuration config =
        (ov_socket_configuration){.host = "127.0.0.1", .type = UDP};

    int socket = ov_socket_create(config, false, NULL);
    testrun(0 < socket);

    testrun(-1 == ov_socket_get_send_buffer_size(-1));
    int r = ov_socket_get_send_buffer_size(socket);
    testrun(r > 0);

    close(socket);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_get_recv_buffer_size(void) {

    ov_socket_configuration config =
        (ov_socket_configuration){.host = "127.0.0.1", .type = UDP};

    int socket = ov_socket_create(config, false, NULL);
    testrun(0 < socket);

    testrun(-1 == ov_socket_get_recv_buffer_size(-1));
    int r = ov_socket_get_recv_buffer_size(socket);
    testrun(r > 0);

    close(socket);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


static int test_ov_socket_state_from_handle(void) {

    // bool ov_socket_state_from_handle(int socket_handle, ov_socket_state
    // *state);

    testrun(!ov_socket_state_from_handle(-1, 0));

    ov_socket_state state = {0};
    testrun(!ov_socket_state_from_handle(-1, &state));

    int s = socket(AF_INET, SOCK_DGRAM, 0);

    struct sockaddr_in saddr = {

        .sin_family = AF_INET,
        .sin_addr.s_addr = INADDR_ANY,

    };

    testrun(0 == bind(s, (struct sockaddr *)&saddr, sizeof(saddr)));

    memset(&state, 0, sizeof(state));

    testrun(ov_socket_state_from_handle(s, &state));
    testrun(!state.connected);

    saddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    saddr.sin_port = htons(9);
    testrun(0 == connect(s, (struct sockaddr *)&saddr, sizeof(saddr)));
    testrun(ov_socket_state_from_handle(s, &state));
    testrun(state.connected);
    testrun(9 == state.peer.port);

    close(s);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


static size_t check_count_open_fds(void) {

    size_t count = 0;

    for (int fd = 0; fd < 1024; fd++) {
        if (-1 != fcntl(fd, F_GETFD))
            count++;
    }

    return count;
}

/*----------------------------------------------------------------------------*/

int check_create_closes_failed_candidates(void) {

    /* ov_socket_create tries every address of a host. The socket of an
     * address which failed was left open when the next one was tried,
     * e.g. one fd per connect to a host with an IPv6 address which is not
     * reachable and an IPv4 address which is. */

    ov_socket_configuration config = {.host = "127.0.0.1", .type = TCP};

    int server = ov_socket_create(config, false, NULL);
    testrun(server > -1);

    struct sockaddr_in sa = {0};
    socklen_t len = sizeof(sa);
    testrun(0 == getsockname(server, (struct sockaddr *)&sa, &len));

    config.port = ntohs(sa.sin_port);

    // a port nobody listens at: bound, but no listen
    int refused = socket(AF_INET, SOCK_STREAM, 0);
    testrun(refused > -1);

    struct sockaddr_in refused_sa = {.sin_family = AF_INET};
    refused_sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    testrun(0 ==
            bind(refused, (struct sockaddr *)&refused_sa, sizeof(refused_sa)));
    len = sizeof(refused_sa);
    testrun(0 == getsockname(refused, (struct sockaddr *)&refused_sa, &len));

    char refused_port[8] = {0};
    snprintf(refused_port, sizeof(refused_port), "%u",
             ntohs(refused_sa.sin_port));

#if defined(__APPLE__)
    // macOS drops a connect to a port which is bound without listen, instead
    // of refusing it
    close(refused);
    refused = -1;
#endif

    // the first address is refused, the second one connects
    check_candidate_port = refused_port;

    size_t before = check_count_open_fds();

    for (size_t i = 0; i < 10; i++) {

        int client = ov_socket_create(config, true, NULL);

        if (client < 0)
            check_candidate_port = NULL;

        testrun(client > -1);

        int accepted = accept(server, NULL, NULL);
        testrun(accepted > -1);

        close(accepted);
        close(client);
    }

    size_t after = check_count_open_fds();
    check_candidate_port = NULL;
    testrun(before == after);

    // every address fails
    config.port = ntohs(refused_sa.sin_port);
    check_candidate_port = refused_port;
    before = check_count_open_fds();

    for (size_t i = 0; i < 10; i++) {

        ov_socket_error error = {0};
        int client = ov_socket_create(config, true, &error);

        if ((client > -1) || (0 == error.err))
            check_candidate_port = NULL;

        testrun(-1 == client);
        testrun(0 != error.err);
    }

    after = check_count_open_fds();
    check_candidate_port = NULL;
    testrun(before == after);

    if (-1 < refused)
        close(refused);

    close(server);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/
int check_socket_values(void) {

    /* ------------------------------------------------------------------
     * The name of a transport: a start of one was one
     * ------------------------------------------------------------------ */

    testrun(TCP == ov_socket_transport_from_string("TCP"));
    testrun(TCP == ov_socket_transport_from_string("tcp"));
    testrun(UDP == ov_socket_transport_from_string("UDP"));
    testrun(NETWORK_TRANSPORT_TYPE_ERROR ==
            ov_socket_transport_from_string(""));
    testrun(NETWORK_TRANSPORT_TYPE_ERROR ==
            ov_socket_transport_from_string("t"));
    testrun(NETWORK_TRANSPORT_TYPE_ERROR ==
            ov_socket_transport_from_string("U"));
    testrun(NETWORK_TRANSPORT_TYPE_ERROR ==
            ov_socket_transport_from_string("TCPX"));
    testrun(NETWORK_TRANSPORT_TYPE_ERROR ==
            ov_socket_transport_from_string(NULL));

    /* ------------------------------------------------------------------
     * Each family but AF_INET was read as AF_INET6
     * ------------------------------------------------------------------ */

    struct sockaddr_storage sa = {0};
    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 7;

    // not set: this was "::"
    testrun(!ov_socket_parse_sockaddr_storage(&sa, host, sizeof(host), &port));

    struct sockaddr_un *local = (struct sockaddr_un *)&sa;
    local->sun_family = AF_UNIX;
    strcpy(local->sun_path, "/tmp/ov_socket_test_path");

    // this was 2f74:6d70:2f6f:765f:736f:636b:6574:5f74 with a port
    testrun(ov_socket_parse_sockaddr_storage(&sa, host, sizeof(host), &port));
    testrun(0 == strcmp(host, "/tmp/ov_socket_test_path"));
    testrun(0 == port);

    memset(&sa, 0, sizeof(sa));
    struct sockaddr_in *in4 = (struct sockaddr_in *)&sa;
    in4->sin_family = AF_INET;
    in4->sin_port = htons(1234);
    testrun(1 == inet_pton(AF_INET, "127.0.0.1", &in4->sin_addr));
    testrun(ov_socket_parse_sockaddr_storage(&sa, host, sizeof(host), &port));
    testrun(0 == strcmp(host, "127.0.0.1"));
    testrun(1234 == port);

    // a buffer for IPv4 is one
    char small[INET_ADDRSTRLEN] = {0};
    testrun(ov_socket_parse_sockaddr_storage(&sa, small, sizeof(small), &port));
    testrun(0 == strcmp(small, "127.0.0.1"));

    memset(&sa, 0, sizeof(sa));
    struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&sa;
    in6->sin6_family = AF_INET6;
    in6->sin6_port = htons(4321);
    testrun(1 == inet_pton(AF_INET6, "::1", &in6->sin6_addr));
    testrun(ov_socket_parse_sockaddr_storage(&sa, host, sizeof(host), &port));
    testrun(0 == strcmp(host, "::1"));
    testrun(4321 == port);
    testrun(
        !ov_socket_parse_sockaddr_storage(&sa, small, sizeof(small), &port));

    /* ------------------------------------------------------------------
     * The server of a local socket: the path configured was replaced by
     * such an "address"
     * ------------------------------------------------------------------ */

    char path[] = "/tmp/ov_socket_test_local_XXXXXX";
    int fd = mkstemp(path);
    testrun(-1 < fd);
    close(fd);
    unlink(path);

    ov_socket_configuration config = {.type = LOCAL};
    strcpy(config.host, path);

    int server = ov_socket_open_server(&config);
    testrun(-1 < server);
    testrun(0 == strcmp(config.host, path));
    testrun(0 == config.port);
    testrun(LOCAL == config.type);

    ov_socket_data data = {0};
    testrun(ov_socket_get_data(server, &data, NULL));
    testrun(0 == strcmp(data.host, path));
    testrun(0 == data.port);

    close(server);
    unlink(path);

    // ... and the port chosen for a TCP server is still set
    config = (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"};
    server = ov_socket_open_server(&config);
    testrun(-1 < server);
    testrun(0 == strcmp(config.host, "127.0.0.1"));
    testrun(0 != config.port);
    testrun(ov_socket_log(server, "not connected"));
    close(server);

    /* ------------------------------------------------------------------
     * Host and port of a JSON
     * ------------------------------------------------------------------ */

    const char *json_string = "{\"host\":\"127.0.0.1\",\"port\":70000}";
    ov_value *json =
        ov_value_json_parse(json_string, strlen(json_string), ov_value_config_default(), NULL);
    testrun(json);

    // this was port 4464
    data = ov_socket_data_from_value(json);
    testrun(0 == data.port);
    testrun(0 == data.host[0]);
    json = ov_value_free(json);

    const char *no_port[] = {"-1", "1.5", "\"80\"", "65536"};

    for (size_t i = 0; i < sizeof(no_port) / sizeof(no_port[0]); i++) {

        char buffer[128] = {0};
        snprintf(buffer, sizeof(buffer), "{\"host\":\"h\",\"port\":%s}",
                 no_port[i]);

        json = ov_value_json_parse(buffer, strlen(buffer), ov_value_config_default(), NULL);
        testrun(json);
        data = ov_socket_data_from_value(json);
        testrun(0 == data.port);
        testrun(0 == data.host[0]);
        json = ov_value_free(json);
    }

    json_string = "{\"host\":\"127.0.0.1\",\"port\":65535}";
    json = ov_value_json_parse(json_string, strlen(json_string), ov_value_config_default(), NULL);
    testrun(json);
    data = ov_socket_data_from_value(json);
    testrun(65535 == data.port);
    testrun(0 == strcmp(data.host, "127.0.0.1"));
    json = ov_value_free(json);

    // a host which does not fit was copied without terminator
    char *large = calloc(1, OV_HOST_NAME_MAX + 64);
    testrun(large);

    for (size_t length = OV_HOST_NAME_MAX - 1; length <= OV_HOST_NAME_MAX + 1;
         length++) {

        char name[OV_HOST_NAME_MAX + 2] = {0};
        memset(name, 'a', length);

        snprintf(large, OV_HOST_NAME_MAX + 64,
                 "{\"host\":\"%s\",\"port\":80,\"type\":\"TCP\"}", name);

        json = ov_value_json_parse(large, strlen(large), ov_value_config_default(), NULL);
        testrun(json);

        data = ov_socket_data_from_value(json);
        config = ov_socket_configuration_from_value(
            json, (ov_socket_configuration){.type = UDP, .port = 1});

        testrun(0 == data.host[OV_HOST_NAME_MAX - 1]);
        testrun(0 == config.host[OV_HOST_NAME_MAX - 1]);

        if (length < OV_HOST_NAME_MAX) {

            testrun(length == strlen(data.host));
            testrun(length == strlen(config.host));
            testrun(80 == config.port);

        } else {

            // no host: the data is empty, the config the default
            testrun(0 == data.host[0]);
            testrun(0 == config.host[0]);
            testrun(1 == config.port);
            testrun(UDP == config.type);
        }

        json = ov_value_free(json);
    }

    free(large);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/
int check_socket_errors(void) {

    /* The error of a call which fails at its arguments was not set: it
     * was whatever the stack held. */

    ov_socket_error err;

    memset(&err, 0x5a, sizeof(err));
    testrun(-1 == open_local_client_socket(NULL, 5, false, &err));
    testrun(EINVAL == err.err);
    testrun(0 == err.gai);

    memset(&err, 0x5a, sizeof(err));
    testrun(-1 == open_local_client_socket("/tmp/x", 0, false, &err));
    testrun(EINVAL == err.err);
    testrun(0 == err.gai);

    memset(&err, 0x5a, sizeof(err));
    testrun(-1 == open_local_server_socket(NULL, 5, &err));
    testrun(EINVAL == err.err);
    testrun(0 == err.gai);

    char long_path[200] = {0};
    memset(long_path, 'a', sizeof(long_path) - 1);
    memset(&err, 0x5a, sizeof(err));
    testrun(-1 == open_local_server_socket(long_path, strlen(long_path), &err));
    testrun(EINVAL == err.err);
    testrun(0 == err.gai);

    // no listener at the path
    memset(&err, 0x5a, sizeof(err));
    const char *nothing = "/tmp/ov_socket_test_no_such_socket";
    unlink(nothing);
    testrun(-1 == open_local_client_socket(nothing, strlen(nothing), false, &err));
    testrun(ENOENT == err.err);
    testrun(0 == err.gai);

    ov_socket_configuration config = {.type = UDP};

    memset(&err, 0x5a, sizeof(err));
    testrun(-1 == ov_socket_create_at_interface(NULL, config, &err));
    testrun(EINVAL == err.err);
    testrun(0 == err.gai);

    /* An interface without address, and one whose address is no IP. */

    struct ifaddrs interface = {.ifa_name = "none", .ifa_addr = NULL};

    memset(&err, 0x5a, sizeof(err));
    testrun(-1 == ov_socket_create_at_interface(&interface, config, &err));
    testrun(EINVAL == err.err);

    struct sockaddr_storage sa = {.ss_family = AF_UNIX};
    interface.ifa_addr = (struct sockaddr *)&sa;

    memset(&err, 0x5a, sizeof(err));
    testrun(-1 == ov_socket_create_at_interface(&interface, config, &err));
    testrun(EINVAL == err.err);

    // ... and the loopback interface
    struct sockaddr_in *in4 = (struct sockaddr_in *)&sa;
    memset(&sa, 0, sizeof(sa));
    in4->sin_family = AF_INET;
    testrun(1 == inet_pton(AF_INET, "127.0.0.1", &in4->sin_addr));

    memset(&err, 0x5a, sizeof(err));
    int fd = ov_socket_create_at_interface(&interface, config, &err);
    testrun(-1 < fd);
    testrun(0 == err.err);
    testrun(0 == err.gai);
    close(fd);

    // the state of a socket as JSON
    ov_socket_state state = {
        .peer = {.type = TCP, .host = "127.0.0.1", .port = 1},
        .local = {.type = TCP, .host = "127.0.0.1", .port = 2},
        .connected = true,
    };

    ov_value *json = ov_socket_state_to_value(state);
    testrun(json);
    testrun(ov_value_is_true(ov_value_pointer_get(json, "/" OV_KEY_CONNECTION)));
    testrun(ov_value_pointer_get(json, "/" OV_KEY_LOCAL));
    testrun(ov_value_pointer_get(json, "/" OV_KEY_PEER));
    json = ov_value_free(json);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/
int check_local_paths(void) {

    char dir[] = "/tmp/ov_socket_test_XXXXXX";
    testrun(mkdtemp(dir));

    char path[200] = {0};
    snprintf(path, sizeof(path), "%s/socket", dir);

    /* A regular file at the path of a server is not removed. */

    FILE *file = fopen(path, "w");
    testrun(file);
    testrun(0 < fputs("content", file));
    testrun(0 == fclose(file));

    ov_socket_error err = {0};
    testrun(-1 == open_local_server_socket(path, strlen(path), &err));
    testrun(EEXIST == err.err);

    struct stat sb = {0};
    testrun(0 == stat(path, &sb));
    testrun(S_ISREG(sb.st_mode));
    testrun(7 == sb.st_size);
    testrun(0 == unlink(path));

    /* A socket left there is replaced. */

    int server = open_local_server_socket(path, strlen(path), &err);
    testrun(-1 < server);
    close(server);
    testrun(0 == stat(path, &sb));
    testrun(S_ISSOCK(sb.st_mode));

    server = open_local_server_socket(path, strlen(path), &err);
    testrun(-1 < server);

    /* The one of a server which runs is not. */

    testrun(-1 == open_local_server_socket(path, strlen(path), &err));
    testrun(EADDRINUSE == err.err);
    testrun(0 == stat(path, &sb));

    /* One nobody may connect to: told so, whatever listens there */

    if (0 != geteuid()) {
        testrun(0 == chmod(path, 0));
        testrun(-1 == open_local_server_socket(path, strlen(path), &err));
        testrun((EACCES == err.err) || (EPERM == err.err));
        testrun(0 == stat(path, &sb));
        testrun(0 == chmod(path, 0700));
    }

    // (the attempt was a connection)
    int probe = accept(server, NULL, NULL);
    testrun(-1 < probe);
    close(probe);

    /* The close of an accepted connection keeps the path of the
     * listener. */

    int client = open_local_client_socket(path, strlen(path), false, &err);
    testrun(-1 < client);

    int accepted = accept(server, NULL, NULL);
    testrun(-1 < accepted);

    testrun(1 == ov_socket_close_local(accepted));
    testrun(0 == stat(path, &sb));
    testrun(S_ISSOCK(sb.st_mode));
    close(client);

    // still to be connected to
    client = open_local_client_socket(path, strlen(path), false, &err);
    testrun(-1 < client);
    close(client);

    // the listener removes its path
    testrun(0 == ov_socket_close_local(server));
    testrun(0 != stat(path, &sb));

    testrun(0 == rmdir(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_local_arguments(void) {

    ov_socket_error err;

    // a path which does not fit sun_path, as client
    char long_path[200] = {0};
    memset(long_path, 'a', sizeof(long_path) - 1);

    memset(&err, 0x5a, sizeof(err));
    testrun(-1 ==
            open_local_client_socket(long_path, strlen(long_path), false, &err));
    testrun(EINVAL == err.err);
    testrun(0 == err.gai);

    // the longest path which does not fit
    size_t max = sizeof(((struct sockaddr_un *)0)->sun_path);
    memset(&err, 0x5a, sizeof(err));
    testrun(-1 == open_local_client_socket(long_path, max, false, &err));
    testrun(EINVAL == err.err);

    // no length, as server
    memset(&err, 0x5a, sizeof(err));
    testrun(-1 == open_local_server_socket("/tmp/x", 0, &err));
    testrun(EINVAL == err.err);
    testrun(0 == err.gai);

    memset(&err, 0x5a, sizeof(err));
    testrun(-1 == open_local_server_socket(long_path, max, &err));
    testrun(EINVAL == err.err);

    // without a place for the error
    testrun(-1 == open_local_client_socket(NULL, 0, false, NULL));
    testrun(-1 == open_local_server_socket(NULL, 0, NULL));

    // the directory of the path does not exist: bind fails
    const char *nowhere = "/tmp/ov_socket_test_no_such_dir/socket";
    memset(&err, 0x5a, sizeof(err));
    testrun(-1 == open_local_server_socket(nowhere, strlen(nowhere), &err));
    testrun(ENOENT == err.err);
    testrun(0 == err.gai);

    // a local socket without path
    ov_socket_configuration config = {.type = LOCAL};

    testrun(-1 == socket_create_local(config, true, NULL));
    testrun(-1 == socket_create_local(config, false, NULL));
    testrun(-1 == ov_socket_create(config, true, NULL));
    testrun(-1 == ov_socket_create(config, false, NULL));

    // server and client over ov_socket_create
    char dir[] = "/tmp/ov_socket_test_XXXXXX";
    testrun(mkdtemp(dir));
    snprintf(config.host, sizeof(config.host), "%s/s", dir);

    // nobody listens yet
    memset(&err, 0x5a, sizeof(err));
    testrun(-1 == ov_socket_create(config, true, &err));
    testrun(ENOENT == err.err);

    int server = ov_socket_create(config, false, &err);
    testrun(-1 < server);

    struct stat sb = {0};
    testrun(0 == stat(config.host, &sb));
    testrun(S_ISSOCK(sb.st_mode));

    int client = ov_socket_create(config, true, &err);
    testrun(-1 < client);

    int accepted = accept(server, NULL, NULL);
    testrun(-1 < accepted);

    testrun(3 == send(client, "abc", 3, 0));
    char buffer[10] = {0};
    testrun(3 == recv(accepted, buffer, sizeof(buffer), 0));
    testrun(0 == memcmp(buffer, "abc", 3));

    close(client);
    close(accepted);
    testrun(0 == ov_socket_close_local(server));
    testrun(0 != stat(config.host, &sb));
    testrun(0 == rmdir(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_close_local_cases(void) {

    testrun(-1 == ov_socket_close_local(-1));
    testrun(-1 == ov_socket_close_local(-100));

    // a socket which is not local is closed as well (it leaked)
    ov_socket_configuration config = {.type = UDP, .host = "127.0.0.1"};
    int udp = ov_socket_create(config, false, NULL);
    testrun(-1 < udp);

    testrun(1 == ov_socket_close_local(udp));
    errno = 0;
    testrun(-1 == close(udp));
    testrun(EBADF == errno);

    // no socket at all: closed anyway
    int fds[2] = {-1, -1};
    testrun(0 == pipe(fds));

    testrun(1 == ov_socket_close_local(fds[0]));
    errno = 0;
    testrun(-1 == close(fds[0]));
    testrun(EBADF == errno);

    testrun(0 == close(fds[1]));

    // a descriptor which is not open
    testrun(-1 == ov_socket_close_local(fds[1]));

    // a client keeps the path of the listener it is connected to
    char dir[] = "/tmp/ov_socket_test_XXXXXX";
    testrun(mkdtemp(dir));

    config = (ov_socket_configuration){.type = LOCAL};
    snprintf(config.host, sizeof(config.host), "%s/s", dir);

    int server = ov_socket_create(config, false, NULL);
    testrun(-1 < server);

    int client = ov_socket_create(config, true, NULL);
    testrun(-1 < client);

    testrun(!is_listening(client));
    testrun(is_listening(server));
    testrun(!is_listening(-1));

    testrun(1 == ov_socket_close_local(client));

    struct stat sb = {0};
    testrun(0 == stat(config.host, &sb));

    // the path was removed by somebody else: the listener is closed anyway
    testrun(0 == unlink(config.host));
    testrun(1 == ov_socket_close_local(server));
    errno = 0;
    testrun(-1 == close(server));
    testrun(EBADF == errno);

    testrun(0 == rmdir(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_is_multicast(void) {

    testrun(!is_multicast(NULL));

    struct sockaddr_storage sa = {0};
    struct sockaddr_in *in4 = (struct sockaddr_in *)&sa;
    struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&sa;

    in4->sin_family = AF_INET;
    testrun(1 == inet_pton(AF_INET, "224.0.0.1", &in4->sin_addr));
    testrun(is_multicast((struct sockaddr *)&sa));

    testrun(1 == inet_pton(AF_INET, "239.255.255.255", &in4->sin_addr));
    testrun(is_multicast((struct sockaddr *)&sa));

    testrun(1 == inet_pton(AF_INET, "223.255.255.255", &in4->sin_addr));
    testrun(!is_multicast((struct sockaddr *)&sa));

    testrun(1 == inet_pton(AF_INET, "240.0.0.1", &in4->sin_addr));
    testrun(!is_multicast((struct sockaddr *)&sa));

    testrun(1 == inet_pton(AF_INET, "127.0.0.1", &in4->sin_addr));
    testrun(!is_multicast((struct sockaddr *)&sa));

    memset(&sa, 0, sizeof(sa));
    in6->sin6_family = AF_INET6;
    testrun(1 == inet_pton(AF_INET6, "ff02::1", &in6->sin6_addr));
    testrun(is_multicast((struct sockaddr *)&sa));

    testrun(1 == inet_pton(AF_INET6, "::1", &in6->sin6_addr));
    testrun(!is_multicast((struct sockaddr *)&sa));

    testrun(1 == inet_pton(AF_INET6, "fe80::1", &in6->sin6_addr));
    testrun(!is_multicast((struct sockaddr *)&sa));

    // the same bytes as another family are no multicast address
    memset(&sa, 0xff, sizeof(sa));
    sa.ss_family = AF_UNIX;
    testrun(!is_multicast((struct sockaddr *)&sa));

    sa.ss_family = AF_UNSPEC;
    testrun(!is_multicast((struct sockaddr *)&sa));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_create_arguments(void) {

    ov_socket_error err;

    // a client needs host and port
    ov_socket_configuration config = {.type = TCP};

    memset(&err, 0x5a, sizeof(err));
    testrun(-1 == ov_socket_create(config, true, &err));
    testrun(EINVAL == err.err);
    testrun(0 == err.gai);

    strcpy(config.host, "127.0.0.1");
    memset(&err, 0x5a, sizeof(err));
    testrun(-1 == ov_socket_create(config, true, &err));
    testrun(EINVAL == err.err);
    testrun(0 == err.gai);

    config = (ov_socket_configuration){.type = UDP, .port = 1234};
    memset(&err, 0x5a, sizeof(err));
    testrun(-1 == ov_socket_create(config, true, &err));
    testrun(EINVAL == err.err);

    // no transport
    config = (ov_socket_configuration){.host = "127.0.0.1", .port = 1234};

    memset(&err, 0x5a, sizeof(err));
    testrun(-1 == ov_socket_create(config, false, &err));
    testrun(0 == err.err);
    testrun(0 == err.gai);

    config.type = NETWORK_TRANSPORT_TYPE_OOB;
    memset(&err, 0x5a, sizeof(err));
    testrun(-1 == ov_socket_create(config, true, &err));
    testrun(0 == err.err);
    testrun(0 == err.gai);

    testrun(-1 == ov_socket_create(config, false, NULL));

    // TLS is a stream, DTLS datagrams
    config = (ov_socket_configuration){.type = TLS, .host = "127.0.0.1"};

    memset(&err, 0x5a, sizeof(err));
    int tls = ov_socket_create(config, false, &err);
    testrun(-1 < tls);
    testrun(0 == err.err);
    testrun(0 == err.gai);
    testrun(SOCK_STREAM == ov_socket_get_type(tls));
    testrun(is_listening(tls));

    config.type = DTLS;
    int dtls = ov_socket_create(config, false, NULL);
    testrun(-1 < dtls);
    testrun(SOCK_DGRAM == ov_socket_get_type(dtls));
    testrun(!is_listening(dtls));

    // a client of the TLS listener
    ov_socket_data data = {0};
    testrun(ov_socket_get_data(tls, &data, NULL));
    testrun(0 != data.port);

    config.type = TLS;
    config.port = data.port;

    memset(&err, 0x5a, sizeof(err));
    int client = ov_socket_create(config, true, &err);
    testrun(-1 < client);
    testrun(0 == err.err);
    testrun(0 == err.gai);

    ov_socket_data remote = {0};
    testrun(ov_socket_get_data(client, NULL, &remote));
    testrun(remote.port == data.port);
    testrun(0 == strcmp(remote.host, "127.0.0.1"));

    close(client);

    // nobody listens at the port any more
    close(tls);

    memset(&err, 0x5a, sizeof(err));
    testrun(-1 == ov_socket_create(config, true, &err));
    testrun(ECONNREFUSED == err.err);
    testrun(0 == err.gai);

    close(dtls);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_create_at_interface_transport(void) {

    struct sockaddr_storage sa = {0};
    struct sockaddr_in *in4 = (struct sockaddr_in *)&sa;
    in4->sin_family = AF_INET;
    testrun(1 == inet_pton(AF_INET, "127.0.0.1", &in4->sin_addr));

    struct ifaddrs interface = {.ifa_name = "lo",
                                .ifa_addr = (struct sockaddr *)&sa};

    ov_socket_error err;

    // transports without IP
    ov_socket_configuration config = {.type = LOCAL, .host = "/tmp/unused"};

    memset(&err, 0x5a, sizeof(err));
    testrun(-1 == ov_socket_create_at_interface(&interface, config, &err));
    testrun(EINVAL == err.err);
    testrun(0 == err.gai);

    config.type = NETWORK_TRANSPORT_TYPE_ERROR;
    memset(&err, 0x5a, sizeof(err));
    testrun(-1 == ov_socket_create_at_interface(&interface, config, &err));
    testrun(EINVAL == err.err);

    testrun(-1 == ov_socket_create_at_interface(&interface, config, NULL));

    struct stat sb = {0};
    testrun(0 != stat("/tmp/unused", &sb));

    // the host of the config is replaced by the address of the interface
    ov_socket_transport types[] = {TCP, TLS, DTLS, UDP};

    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {

        config = (ov_socket_configuration){.type = types[i],
                                           .host = "256.256.256.256"};

        memset(&err, 0x5a, sizeof(err));
        int fd = ov_socket_create_at_interface(&interface, config, &err);
        testrun(-1 < fd);
        testrun(0 == err.err);
        testrun(0 == err.gai);

        ov_socket_data data = {0};
        testrun(ov_socket_get_data(fd, &data, NULL));
        testrun(0 == strcmp("127.0.0.1", data.host));
        testrun(0 != data.port);

        if ((TCP == types[i]) || (TLS == types[i])) {
            testrun(SOCK_STREAM == ov_socket_get_type(fd));
        } else {
            testrun(SOCK_DGRAM == ov_socket_get_type(fd));
        }

        close(fd);
    }

    // an IPv6 interface
    struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&sa;
    memset(&sa, 0, sizeof(sa));
    in6->sin6_family = AF_INET6;
#if defined(__APPLE__)
    in6->sin6_len = sizeof(struct sockaddr_in6);
#endif
    testrun(1 == inet_pton(AF_INET6, "::1", &in6->sin6_addr));

    config = (ov_socket_configuration){.type = UDP};
    int fd6 = ov_socket_create_at_interface(&interface, config, &err);

    // (hosts without IPv6 loopback have no socket here)
    if (-1 < fd6) {

        ov_socket_data data = {0};
        testrun(ov_socket_get_data(fd6, &data, NULL));
        testrun(AF_INET6 == data.sa.ss_family);
        testrun(0 == strcmp("::1", data.host));
        close(fd6);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_socket_options(void) {

    int fds[2] = {-1, -1};
    testrun(0 == pipe(fds));

    ov_socket_configuration config = {.type = TCP, .host = "127.0.0.1"};
    int tcp = ov_socket_create(config, false, NULL);
    testrun(-1 < tcp);

    config.type = UDP;
    int udp = ov_socket_create(config, false, NULL);
    testrun(-1 < udp);

    // type
    testrun(-1 == ov_socket_get_type(-1));
    testrun(-1 == ov_socket_get_type(fds[0]));
    testrun(SOCK_STREAM == ov_socket_get_type(tcp));
    testrun(SOCK_DGRAM == ov_socket_get_type(udp));

    testrun(!ov_socket_is_dgram(-1));
    testrun(!ov_socket_is_dgram(fds[0]));
    testrun(!ov_socket_is_dgram(tcp));
    testrun(ov_socket_is_dgram(udp));

    // dont fragment
    testrun(!ov_socket_set_dont_fragment(-1));
    testrun(!ov_socket_set_dont_fragment(fds[0]));
    testrun(ov_socket_set_dont_fragment(udp));

    // nonblocking
    testrun(!ov_socket_ensure_nonblocking(-1));
    testrun(!ov_socket_ensure_nonblocking(fds[0]));
    testrun(0 == (O_NONBLOCK & fcntl(fds[0], F_GETFL, 0)));

    testrun(0 == (O_NONBLOCK & fcntl(udp, F_GETFL, 0)));
    testrun(ov_socket_ensure_nonblocking(udp));
    testrun(0 != (O_NONBLOCK & fcntl(udp, F_GETFL, 0)));
    // ... and again
    testrun(ov_socket_ensure_nonblocking(udp));
    testrun(0 != (O_NONBLOCK & fcntl(udp, F_GETFL, 0)));

    // reuse address
    testrun(!ov_socket_set_reuseaddress(-1));
    testrun(!ov_socket_set_reuseaddress(fds[0]));

    int opt = 0;
    socklen_t len = sizeof(opt);

    testrun(0 == getsockopt(udp, SOL_SOCKET, SO_REUSEADDR, &opt, &len));
    testrun(0 == opt);
    testrun(ov_socket_set_reuseaddress(udp));
    testrun(0 == getsockopt(udp, SOL_SOCKET, SO_REUSEADDR, &opt, &len));
    testrun(0 != opt);

    // nagle
    testrun(!ov_socket_disable_nagl(-1));
    testrun(!ov_socket_disable_nagl(fds[0]));

    opt = 1;
    len = sizeof(opt);
    testrun(0 == getsockopt(tcp, IPPROTO_TCP, TCP_NODELAY, &opt, &len));
    testrun(0 == opt);
    testrun(ov_socket_disable_nagl(tcp));
    testrun(0 == getsockopt(tcp, IPPROTO_TCP, TCP_NODELAY, &opt, &len));
    testrun(0 != opt);

    // keepalive
    testrun(!ov_socket_set_keepalive(-1, 20, 5, 4));
    testrun(!ov_socket_set_keepalive(fds[0], 20, 5, 4));
    testrun(!ov_socket_set_keepalive(tcp, 0, 5, 4));
    testrun(!ov_socket_set_keepalive(tcp, 20, 0, 4));
    testrun(!ov_socket_set_keepalive(tcp, 20, 5, 0));

    len = sizeof(opt);
    testrun(0 == getsockopt(tcp, SOL_SOCKET, SO_KEEPALIVE, &opt, &len));
    testrun(0 == opt);
    testrun(ov_socket_set_keepalive(tcp, 20, 5, 4));
    testrun(0 == getsockopt(tcp, SOL_SOCKET, SO_KEEPALIVE, &opt, &len));
    testrun(0 != opt);
    testrun(0 == getsockopt(tcp, IPPROTO_TCP, TCP_KEEPINTVL, &opt, &len));
    testrun(5 == opt);
    testrun(0 == getsockopt(tcp, IPPROTO_TCP, TCP_KEEPCNT, &opt, &len));
    testrun(4 == opt);

    // delayed ack
    testrun(!ov_socket_disable_delayed_ack(-1));
    testrun(!ov_socket_disable_delayed_ack(fds[0]));

#if defined __linux__
    testrun(ov_socket_disable_delayed_ack(tcp));
#else
    testrun(!ov_socket_disable_delayed_ack(tcp));
#endif

    // buffer sizes
    testrun(-1 == ov_socket_get_send_buffer_size(-1));
    testrun(-1 == ov_socket_get_send_buffer_size(fds[0]));
    testrun(0 < ov_socket_get_send_buffer_size(udp));
    testrun(-1 == ov_socket_get_recv_buffer_size(-1));
    testrun(-1 == ov_socket_get_recv_buffer_size(fds[0]));
    testrun(0 < ov_socket_get_recv_buffer_size(udp));

    close(fds[0]);
    close(fds[1]);
    close(tcp);
    close(udp);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_sockets_are_similar(void) {

    int fds[2] = {-1, -1};
    testrun(0 == pipe(fds));

    ov_socket_configuration config = {.type = UDP, .host = "127.0.0.1"};

    int udp4 = ov_socket_create(config, false, NULL);
    int udp4_too = ov_socket_create(config, false, NULL);
    config.type = TCP;
    int tcp4 = ov_socket_create(config, false, NULL);

    testrun(-1 < udp4);
    testrun(-1 < udp4_too);
    testrun(-1 < tcp4);

    testrun(!ov_sockets_are_similar(-1, -1));
    testrun(!ov_sockets_are_similar(-1, udp4));
    testrun(!ov_sockets_are_similar(udp4, -1));

    // no socket
    testrun(!ov_sockets_are_similar(fds[0], udp4));
    testrun(!ov_sockets_are_similar(udp4, fds[0]));
    testrun(!ov_sockets_are_similar(fds[0], fds[1]));

    // same family and type
    testrun(ov_sockets_are_similar(udp4, udp4));
    testrun(ov_sockets_are_similar(udp4, udp4_too));
    testrun(ov_sockets_are_similar(udp4_too, udp4));
    testrun(ov_sockets_are_similar(tcp4, tcp4));

    // same family, another type
    testrun(!ov_sockets_are_similar(udp4, tcp4));
    testrun(!ov_sockets_are_similar(tcp4, udp4));

    // another family
    config = (ov_socket_configuration){.type = UDP, .host = "::1"};
    int udp6 = ov_socket_create(config, false, NULL);

    if (-1 < udp6) {

        testrun(ov_sockets_are_similar(udp6, udp6));
        testrun(!ov_sockets_are_similar(udp4, udp6));
        testrun(!ov_sockets_are_similar(udp6, udp4));
        testrun(!ov_sockets_are_similar(udp6, tcp4));
        close(udp6);
    }

    close(fds[0]);
    close(fds[1]);
    close(udp4);
    close(udp4_too);
    close(tcp4);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_connect_unconnect_cases(void) {

    int fds[2] = {-1, -1};
    testrun(0 == pipe(fds));

    ov_socket_configuration config = {.type = UDP, .host = "127.0.0.1"};
    int udp4 = ov_socket_create(config, false, NULL);
    int peer4 = ov_socket_create(config, false, NULL);
    testrun(-1 < udp4);
    testrun(-1 < peer4);

    ov_socket_data local4 = {0};
    ov_socket_data remote4 = {0};
    testrun(ov_socket_get_data(udp4, &local4, NULL));
    testrun(ov_socket_get_data(peer4, &remote4, NULL));

    // connect: arguments
    testrun(!ov_socket_connect(-1, &remote4.sa));
    testrun(!ov_socket_connect(0, &remote4.sa));
    testrun(!ov_socket_connect(udp4, NULL));
    testrun(!ov_socket_connect(fds[0], &remote4.sa));

    // connect: a remote of another family
    struct sockaddr_storage sa6 = {0};
    testrun(ov_socket_fill_sockaddr_storage(&sa6, AF_INET6, "::1", 1234));
    testrun(!ov_socket_connect(udp4, &sa6));

    ov_socket_data data = {0};
    testrun(ov_socket_get_data(udp4, NULL, &data));
    testrun(0 == data.port);
    testrun(0 == data.host[0]);

    // unconnect: no socket, and no IP socket
    testrun(!ov_socket_unconnect(fds[0]));

    char dir[] = "/tmp/ov_socket_test_XXXXXX";
    testrun(mkdtemp(dir));

    config = (ov_socket_configuration){.type = LOCAL};
    snprintf(config.host, sizeof(config.host), "%s/s", dir);

    int local = ov_socket_create(config, false, NULL);
    testrun(-1 < local);
    testrun(!ov_socket_unconnect(local));
    testrun(0 == ov_socket_close_local(local));
    testrun(0 == rmdir(dir));

    // IPv6: connect and unconnect
    config = (ov_socket_configuration){.type = UDP, .host = "::1"};
    int udp6 = ov_socket_create(config, false, NULL);
    int peer6 = ov_socket_create(config, false, NULL);

    if ((-1 < udp6) && (-1 < peer6)) {

        ov_socket_data local6 = {0};
        ov_socket_data remote6 = {0};
        testrun(ov_socket_get_data(udp6, &local6, NULL));
        testrun(ov_socket_get_data(peer6, &remote6, NULL));
        testrun(0 != local6.port);
        testrun(0 != remote6.port);

        // a remote of another family
        testrun(!ov_socket_connect(udp6, &remote4.sa));

        testrun(ov_socket_connect(udp6, &remote6.sa));

        testrun(ov_socket_get_data(udp6, NULL, &data));
        testrun(AF_INET6 == data.sa.ss_family);
        testrun(remote6.port == data.port);
        testrun(0 == strcmp("::1", data.host));

        testrun(ov_socket_unconnect(udp6));

        // not connected, at the same port
        testrun(ov_socket_get_data(udp6, &data, NULL));
        testrun(local6.port == data.port);
        testrun(AF_INET6 == data.sa.ss_family);

        memset(&data, 0, sizeof(data));
        testrun(ov_socket_get_data(udp6, NULL, &data));
        testrun(0 == data.port);

        // a socket which never was connected
        testrun(ov_socket_unconnect(peer6));
        testrun(ov_socket_get_data(peer6, &data, NULL));
        testrun(remote6.port == data.port);
    }

    if (-1 < udp6)
        close(udp6);
    if (-1 < peer6)
        close(peer6);

    close(fds[0]);
    close(fds[1]);
    close(udp4);
    close(peer4);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_open_server_cases(void) {

    testrun(-1 == ov_socket_open_server(NULL));

    // no transport: no socket, the config is kept
    ov_socket_configuration config = {.host = "127.0.0.1", .port = 0};
    testrun(-1 == ov_socket_open_server(&config));
    testrun(0 == config.port);
    testrun(0 == strcmp(config.host, "127.0.0.1"));

    // host and port are the ones bound
    config = (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"};
    int udp = ov_socket_open_server(&config);
    testrun(-1 < udp);
    testrun(0 != config.port);
    testrun(UDP == config.type);
    testrun(0 == strcmp(config.host, "127.0.0.1"));

    ov_socket_data data = {0};
    testrun(ov_socket_get_data(udp, &data, NULL));
    testrun(data.port == config.port);

    close(udp);

    // a local socket keeps its path
    char dir[] = "/tmp/ov_socket_test_XXXXXX";
    testrun(mkdtemp(dir));

    config = (ov_socket_configuration){.type = LOCAL, .port = 17};
    snprintf(config.host, sizeof(config.host), "%s/s", dir);

    char path[OV_HOST_NAME_MAX] = {0};
    strcpy(path, config.host);

    int local = ov_socket_open_server(&config);
    testrun(-1 < local);
    testrun(LOCAL == config.type);
    testrun(17 == config.port);
    testrun(0 == strcmp(path, config.host));
    testrun(is_listening(local));

    testrun(0 == ov_socket_close_local(local));
    testrun(0 == rmdir(dir));

    // the port a server gets
    config = (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"};
    ov_socket_configuration loaded = ov_socket_load_dynamic_port(config);
    testrun(0 != loaded.port);
    testrun(TCP == loaded.type);
    testrun(0 == strcmp(loaded.host, "127.0.0.1"));

    // ... which is free again
    int tcp = ov_socket_create(loaded, false, NULL);
    testrun(-1 < tcp);
    close(tcp);

    // a set port is kept
    config.port = loaded.port;
    ov_socket_configuration same = ov_socket_load_dynamic_port(config);
    testrun(same.port == loaded.port);

    // no socket: nothing
    config = (ov_socket_configuration){.host = "127.0.0.1", .port = 1};
    loaded = ov_socket_load_dynamic_port(config);
    testrun(0 == loaded.port);
    testrun(0 == loaded.host[0]);
    testrun(NETWORK_TRANSPORT_TYPE_ERROR == loaded.type);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_max_supported_runtime_sockets(void) {

    struct rlimit saved = {0};
    testrun(0 == getrlimit(RLIMIT_NOFILE, &saved));

    struct rlimit limited = saved;
    limited.rlim_cur = 200;

    if ((RLIM_INFINITY != saved.rlim_max) && (saved.rlim_max < 200))
        limited.rlim_cur = saved.rlim_max;

    testrun(0 == setrlimit(RLIMIT_NOFILE, &limited));

    uint32_t limit = (uint32_t)limited.rlim_cur;

    uint32_t none = ov_socket_get_max_supported_runtime_sockets(0);
    uint32_t less = ov_socket_get_max_supported_runtime_sockets(limit - 1);
    uint32_t one = ov_socket_get_max_supported_runtime_sockets(1);
    uint32_t same = ov_socket_get_max_supported_runtime_sockets(limit);
    uint32_t more = ov_socket_get_max_supported_runtime_sockets(limit + 1);
    uint32_t most = ov_socket_get_max_supported_runtime_sockets(UINT32_MAX);

    testrun(0 == setrlimit(RLIMIT_NOFILE, &saved));

    testrun(limit == none);
    testrun(limit - 1 == less);
    testrun(1 == one);
    testrun(limit == same);
    testrun(limit == more);
    testrun(limit == most);

    // without a limit of the system the number asked for is used, up to
    // IMPL_MAX_SOCKETS
    struct rlimit current = {0};
    testrun(0 == getrlimit(RLIMIT_NOFILE, &current));

    if (RLIM_INFINITY == current.rlim_cur) {

        testrun(IMPL_MAX_SOCKETS_WITHOUT_LIMIT ==
                ov_socket_get_max_supported_runtime_sockets(0));
        testrun(77 == ov_socket_get_max_supported_runtime_sockets(77));
        testrun(IMPL_MAX_SOCKETS ==
                ov_socket_get_max_supported_runtime_sockets(UINT32_MAX));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_max_sockets_for_limit(void) {

    /* The result is used as the amount of sockets and timers of event
     * loops and broadcasts, which allocate that many slots: "no limit"
     * MUST NOT become UINT32_MAX slots. */

    uint32_t none = max_sockets_for_limit(true, RLIM_INFINITY, 0);

    testrun(IMPL_MAX_SOCKETS_WITHOUT_LIMIT == none);
    testrun(none > 0U);
    testrun(none <= 1024U * 1024U);

    // what the caller asks for is kept
    testrun(1U == max_sockets_for_limit(true, RLIM_INFINITY, 1));
    testrun(77 == max_sockets_for_limit(true, RLIM_INFINITY, 77));
    testrun(none + 1 == max_sockets_for_limit(true, RLIM_INFINITY, none + 1));

    /* ... up to IMPL_MAX_SOCKETS: more was returned as asked for without a
     * limit of the system, and a huge limit of the system as it is (some
     * containers have one of 2^30) */
    testrun(none < IMPL_MAX_SOCKETS);
    testrun(IMPL_MAX_SOCKETS ==
            max_sockets_for_limit(true, RLIM_INFINITY, IMPL_MAX_SOCKETS));
    testrun(IMPL_MAX_SOCKETS ==
            max_sockets_for_limit(true, RLIM_INFINITY, IMPL_MAX_SOCKETS + 1));
    testrun(IMPL_MAX_SOCKETS ==
            max_sockets_for_limit(true, RLIM_INFINITY, UINT32_MAX));
    testrun(IMPL_MAX_SOCKETS ==
            max_sockets_for_limit(false, 0, UINT32_MAX));
    testrun(IMPL_MAX_SOCKETS ==
            max_sockets_for_limit(true, (rlim_t)UINT32_MAX, 0));
    testrun(IMPL_MAX_SOCKETS ==
            max_sockets_for_limit(true, (rlim_t)UINT32_MAX, UINT32_MAX));
    testrun(IMPL_MAX_SOCKETS ==
            max_sockets_for_limit(true, (rlim_t)IMPL_MAX_SOCKETS + 1, 0));
    testrun(IMPL_MAX_SOCKETS - 1 ==
            max_sockets_for_limit(true, (rlim_t)UINT32_MAX,
                                  IMPL_MAX_SOCKETS - 1));

    // a limit of the system
    testrun(200 == max_sockets_for_limit(true, 200, 0));
    testrun(199 == max_sockets_for_limit(true, 200, 199));
    testrun(200 == max_sockets_for_limit(true, 200, 200));
    testrun(200 == max_sockets_for_limit(true, 200, 201));
    testrun(200 == max_sockets_for_limit(true, 200, UINT32_MAX));
    testrun(none + 1 == max_sockets_for_limit(true, (rlim_t)none + 1, 0));

    // limit unknown
    testrun(1024 == max_sockets_for_limit(false, 0, 0));
    testrun(77 == max_sockets_for_limit(false, 0, 77));
    testrun(1024 == max_sockets_for_limit(false, RLIM_INFINITY, 0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

int check_connect_nonblocking_local(void) {

    /* A listener with a full backlog: the connect returns at once, it does
     * not wait until a connection is accepted */

    ov_socket_error err = {0};

    testrun(-1 == ov_socket_connect_nonblocking_local(NULL, &err));
    testrun(EINVAL == err.err);
    testrun(-1 == ov_socket_connect_nonblocking_local("", NULL));

    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    snprintf(addr.sun_path, sizeof(addr.sun_path), "/tmp/ov_backlog_%i",
             (int)getpid());
    unlink(addr.sun_path);

    testrun(-1 == ov_socket_connect_nonblocking_local(addr.sun_path, &err));
    testrun(ENOENT == err.err);

    int server = socket(AF_UNIX, SOCK_STREAM, 0);
    testrun(-1 != server);
    testrun(0 == bind(server, (struct sockaddr *)&addr, sizeof(addr)));
    testrun(0 == listen(server, 1));

    int clients[64] = {0};
    size_t count = 0;

    alarm(30);

    while (count < 64) {

        err = (ov_socket_error){0};
        clients[count] =
            ov_socket_connect_nonblocking_local(addr.sun_path, &err);
        if (-1 == clients[count])
            break;

        testrun(O_NONBLOCK & fcntl(clients[count], F_GETFL));
        testrun(FD_CLOEXEC & fcntl(clients[count], F_GETFD));
        count++;
    }

    alarm(0);

    testrun(0 < count);
    testrun(count < 64);
#if defined(__linux__)
    testrun(EAGAIN == err.err);
#else
    testrun(0 != err.err);
#endif

    while (count > 0)
        close(clients[--count]);

    close(server);
    unlink(addr.sun_path);
    return testrun_log_success();
}

OV_TEST_RUN(
    "ov_socket_io",
    test_ov_socket_create,
    test_ov_socket_create_udp_port_in_use,
    test_ov_socket_close,
    test_ov_socket_close_local,
    test_ov_socket_set_dont_fragment,
    test_ov_socket_ensure_nonblocking,
    test_ov_socket_set_reuseaddress,
    test_ov_socket_create_at_interface,
    test_ov_socket_is_dgram,
    test_ov_socket_open_server,
    test_ov_socket_connect,
    test_ov_socket_connect_unix,
    test_ov_socket_unconnect,
    test_ov_socket_get_send_buffer_size,
    test_ov_socket_get_recv_buffer_size,
    test_ov_socket_state_from_handle,
    check_create_closes_failed_candidates,
    check_socket_values,
    check_socket_errors,
    check_local_paths,
    check_local_arguments,
    check_close_local_cases,
    check_connect_nonblocking_local,
    check_is_multicast,
    check_create_arguments,
    check_create_at_interface_transport,
    check_socket_options,
    check_sockets_are_similar,
    check_connect_unconnect_cases,
    check_open_server_cases,
    check_max_supported_runtime_sockets,
    check_max_sockets_for_limit);
