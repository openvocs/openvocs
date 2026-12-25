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
        @file           ov_socket_addr_test.c
        @author         Michael Beer
        @author         Markus Toepfer

        @date           2018-12-14

        Unit tests for ov_socket_addr.c.

        ------------------------------------------------------------------------
*/
#include "ov_socket_addr.c"
#include <ov_test/ov_test.h>

#include <signal.h>
#include <sys/wait.h>

#include "../include/ov_event_loop.h"

#ifndef OV_TEST_RESOURCE_DIR
#error "Must provide -D OV_TEST_RESOURCE_DIR=value while compiling this file."
#endif


bool check_hostname_localhost(const char *name) {

    if (0 == strncmp(name, "127.0.0.1", strlen("127.0.0.1")))
        return true;

    if (0 == strncmp(name, "::1", strlen("::1")))
        return true;

    return false;
}

/*---------------------------------------------------------------------------*/


/* A path for a local socket in a directory of its own: one left behind by a
 * run of another user failed the test */
static bool local_socket_path(char *dir, size_t dir_size, char *path,
                              size_t path_size) {

    snprintf(dir, dir_size, "/tmp/ov_socket_test_XXXXXX");
    if (!mkdtemp(dir))
        return false;

    int n = snprintf(path, path_size, "%s/socket", dir);
    return (0 < n) && ((size_t)n < path_size);
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_config_from_sockaddr_storage(void) {

    ov_socket_configuration cfg;
    memset(&cfg, 0, sizeof(cfg));
    ov_socket_configuration res;
    memset(&res, 0, sizeof(res));

    struct sockaddr_storage sa = {0};
    socklen_t len_sa = sizeof(sa);

    int socket = 0;

    // start a socket at localhost
    cfg = (ov_socket_configuration){

        .type = UDP, .host = "localhost"};

    socket = ov_socket_create(cfg, false, NULL);
    testrun(socket);
    // parse sa
    testrun(0 == getsockname(socket, (struct sockaddr *)&sa, &len_sa));

    testrun(!ov_socket_config_from_sockaddr_storage(NULL, NULL, NULL));
    testrun(!ov_socket_config_from_sockaddr_storage(&sa, NULL, NULL));
    testrun(!ov_socket_config_from_sockaddr_storage(NULL, &res, NULL));

    testrun(ov_socket_config_from_sockaddr_storage(&sa, &res, NULL));
    testrun(res.type == NETWORK_TRANSPORT_TYPE_ERROR);
    testrun(check_hostname_localhost(res.host));
    testrun(res.port > 0);

    close(socket);

    // start a local socket
    cfg = (ov_socket_configuration){

        .type = LOCAL};

    char dir[64] = {0};
    testrun(local_socket_path(dir, sizeof(dir), cfg.host, sizeof(cfg.host)));

    socket = ov_socket_create(cfg, false, NULL);
    testrun(socket >= 0);
    // parse sa (the length is the one of the address before)
    len_sa = sizeof(sa);
    testrun(0 == getsockname(socket, (struct sockaddr *)&sa, &len_sa));
    testrun(ov_socket_config_from_sockaddr_storage(&sa, &res, NULL));
    testrun(res.type == LOCAL);
    fprintf(stdout, "%s\n%s\n", res.host, cfg.host);
    testrun(0 == strncmp(res.host, cfg.host, strlen(cfg.host)));
    testrun(res.port == 0);

    close(socket);
    testrun(0 == unlink(cfg.host));
    testrun(0 == rmdir(dir));
    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_ov_socket_get_config(void) {

    ov_socket_configuration cfg;
    memset(&cfg, 0, sizeof(cfg));
    ov_socket_configuration loc;
    memset(&loc, 0, sizeof(loc));
    ov_socket_configuration rem;
    memset(&rem, 0, sizeof(rem));
    ov_socket_error err = {0};

    int socket = 0, client = 0;

    // start a socket at localhost
    cfg = (ov_socket_configuration){

        .type = UDP, .host = "localhost"};

    socket = ov_socket_create(cfg, false, &err);
    testrun(socket);

    testrun(!ov_socket_get_config(-1, NULL, NULL, NULL));

    testrun(!ov_socket_get_config(0, NULL, NULL, NULL));
    testrun(ov_socket_get_config(socket, NULL, NULL, NULL));

    // fill everything
    testrun(ov_socket_get_config(socket, &loc, &rem, &err));
    testrun(loc.type == cfg.type);
    testrun(check_hostname_localhost(loc.host));
    testrun(loc.port > 0);
    testrun(rem.type == 0);
    testrun(rem.host[0] == 0);
    testrun(rem.port == 0);

    close(socket);

    // start a socket at localhost
    cfg = (ov_socket_configuration){

        .type = LOCAL};

    char dir[64] = {0};
    testrun(local_socket_path(dir, sizeof(dir), cfg.host, sizeof(cfg.host)));

    socket = ov_socket_create(cfg, false, &err);
    testrun(socket);
    testrun(ov_socket_get_config(socket, &loc, &rem, &err));
    testrun(loc.type == cfg.type);
    testrun(0 == strncmp(loc.host, cfg.host, strlen(cfg.host)));
    testrun(loc.port == 0);
    testrun(rem.type == 0);
    testrun(rem.host[0] == 0);
    testrun(rem.port == 0);

    close(socket);
    testrun(0 == unlink(cfg.host));
    testrun(0 == rmdir(dir));

    // start a socket at localhost
    cfg = (ov_socket_configuration){

        .type = TCP, .host = "localhost"};

    socket = ov_socket_create(cfg, false, &err);
    testrun(socket);
    testrun(ov_socket_get_config(socket, &loc, &rem, &err));
    testrun(loc.type == cfg.type);
    testrun(check_hostname_localhost(loc.host));
    testrun(loc.port > 0);
    testrun(rem.type == 0);
    testrun(rem.host[0] == 0);
    testrun(rem.port == 0);

    ov_socket_configuration cfg_client = loc;

    pid_t pid1 = -1;

    switch (pid1 = fork()) {
    case -1: // failure fork
        testrun(1 == 0, "failure fork");
        break;

    case 0:
        // child1
        // let the socket run here

        /* ... until the parent kills this process. The child returned
         * from the test: it ran the tests which follow, too, at the
         * sockets and files of the parent, and wrote a summary of its
         * own if it was faster than the kill. The alarm ends it if the
         * parent fails before the kill. */
        alarm(60);

        for (;;)
            pause();

        _exit(0);
        break;
    default:
        // parent
        // create client config from server

        client = ov_socket_create(cfg_client, true, &err);
        testrun(client);
        testrun(ov_socket_get_config(client, &loc, &rem, &err));
        testrun(loc.type == cfg_client.type);
        testrun(check_hostname_localhost(loc.host));
        testrun(loc.port > 0);
        testrun(rem.type == loc.type);
        testrun(check_hostname_localhost(rem.host));
        testrun(rem.port == cfg_client.port);

        close(socket);
        close(client);

        kill(pid1, SIGKILL);
        waitpid(pid1, NULL, 0);

        return testrun_log_success();
        break;
    }

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_ov_socket_get_sockaddr_storage(void) {

    ov_socket_configuration cfg;
    memset(&cfg, 0, sizeof(cfg));
    struct sockaddr_storage loc = {0};
    struct sockaddr_storage rem = {0};
    ov_socket_error err = {0};

    int socket = 0, client = 0;

    char ip[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;

    // start a socket at localhost
    cfg = (ov_socket_configuration){

        .type = UDP,
        .host = "localhost",
    };

    socket = ov_socket_create(cfg, false, &err);
    testrun(socket);

    testrun(!ov_socket_get_sockaddr_storage(-1, NULL, NULL, NULL));

    testrun(ov_socket_get_sockaddr_storage(0, NULL, NULL, NULL));
    testrun(ov_socket_get_sockaddr_storage(socket, NULL, NULL, NULL));

    // fill everything
    testrun(ov_socket_get_sockaddr_storage(socket, &loc, &rem, &err));
    testrun((loc.ss_family == AF_INET) || (loc.ss_family == AF_INET6));
    // quick check with parse
    testrun(
        ov_socket_parse_sockaddr_storage(&loc, ip, OV_HOST_NAME_MAX, &port));
    testrun(port > 0);
    testrun(check_hostname_localhost(ip));
    close(socket);

    // start a socket at localhost
    cfg = (ov_socket_configuration){

        .type = TCP, .host = "localhost"};

    socket = ov_socket_create(cfg, false, &err);
    testrun(socket);

    // get client config from server config
    ov_socket_configuration cfg_client;
    memset(&cfg_client, 0, sizeof(cfg_client));
    testrun(ov_socket_get_config(socket, &cfg_client, NULL, NULL));

    pid_t pid1 = -1;

    switch (pid1 = fork()) {
    case -1: // failure fork
        testrun(1 == 0, "failure fork");
        break;

    case 0:
        // child1
        // let the socket run here

        /* ... until the parent kills this process. The child returned
         * from the test: it ran the tests which follow, too, at the
         * sockets and files of the parent, and wrote a summary of its
         * own if it was faster than the kill. The alarm ends it if the
         * parent fails before the kill. */
        alarm(60);

        for (;;)
            pause();

        _exit(0);
        break;
    default:
        // parent
        // create client

        client = ov_socket_create(cfg_client, true, &err);
        testrun(client);

        testrun(ov_socket_get_sockaddr_storage(client, &loc, &rem, &err));
        // quick check with parse
        memset(ip, 0, OV_HOST_NAME_MAX);
        port = 0;
        testrun(ov_socket_parse_sockaddr_storage(&loc, ip, OV_HOST_NAME_MAX,
                                                 &port));
        testrun(port > 0);
        testrun(check_hostname_localhost(ip));
        memset(ip, 0, OV_HOST_NAME_MAX);
        port = 0;
        testrun(ov_socket_parse_sockaddr_storage(&rem, ip, OV_HOST_NAME_MAX,
                                                 &port));
        testrun(port > 0);
        testrun(check_hostname_localhost(ip));

        close(socket);
        close(client);

        kill(pid1, SIGKILL);
        waitpid(pid1, NULL, 0);

        return testrun_log_success();
        break;
    }

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *                         ENCODING / DECODING
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_socket_parse_sockaddr_storage(void) {

    struct sockaddr_storage s = {0};

    struct sockaddr_in6 *sock6 = (struct sockaddr_in6 *)&s;
    struct sockaddr_in *sock4 = (struct sockaddr_in *)&s;

    char ip[INET6_ADDRSTRLEN] = {0};
    uint16_t port = 0;

    s.ss_family = AF_INET;

    testrun(!ov_socket_parse_sockaddr_storage(NULL, NULL, 0, NULL));
    testrun(
        !ov_socket_parse_sockaddr_storage(NULL, ip, INET6_ADDRSTRLEN, &port));
    testrun(
        !ov_socket_parse_sockaddr_storage(&s, NULL, INET6_ADDRSTRLEN, &port));
    testrun(!ov_socket_parse_sockaddr_storage(&s, ip, 0, &port));
    testrun(!ov_socket_parse_sockaddr_storage(&s, ip, INET6_ADDRSTRLEN, NULL));

    testrun(ov_socket_parse_sockaddr_storage(&s, ip, INET6_ADDRSTRLEN, &port));
    testrun(port == 0);
    testrun(0 == strncmp(ip, "0.0.0.0", strlen("0.0.0.0")));

    s.ss_family = AF_INET6;
    testrun(ov_socket_parse_sockaddr_storage(&s, ip, INET6_ADDRSTRLEN, &port));
    testrun(port == 0);
    testrun(0 == strncmp(ip, "::", strlen("::")));

    // AF_INET6
    s.ss_family = AF_INET6;
    sock6->sin6_family = AF_INET6;
    sock6->sin6_port = htons(1234);
    testrun(1 == inet_pton(AF_INET6, "2001:db8:85a3:8d3:1319:8a2e:370:7348",
                           &sock6->sin6_addr));

    testrun(ov_socket_parse_sockaddr_storage(&s, ip, INET6_ADDRSTRLEN, &port));
    testrun(port == 1234);
    testrun(0 == strncmp(ip, "2001:db8:85a3:8d3:1319:8a2e:370:7348",
                         strlen("2001:db8:85a3:8d3:1319:8a2e:370:7348")));

    // AF_INET
    s.ss_family = AF_INET;
    sock4->sin_family = AF_INET;
    sock4->sin_port = htons(444);
    testrun(1 == inet_pton(AF_INET, "127.0.0.1", &sock4->sin_addr));

    testrun(ov_socket_parse_sockaddr_storage(&s, ip, INET6_ADDRSTRLEN, &port));
    testrun(port == 444);
    testrun(0 == strncmp(ip, "127.0.0.1", strlen("127.0.0.1")));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_data_from_sockaddr_storage(void) {

    struct sockaddr_storage s = {0};

    struct sockaddr_in6 *sock6 = (struct sockaddr_in6 *)&s;
    struct sockaddr_in *sock4 = (struct sockaddr_in *)&s;

    s.ss_family = AF_INET;

    ov_socket_data empty;
    memset(&empty, 0, sizeof(empty));
    ov_socket_data data;
    memset(&data, 0, sizeof(data));

    data = ov_socket_data_from_sockaddr_storage(NULL);
    testrun(0 == memcmp(&data, &empty, sizeof(ov_socket_data)));

    data = ov_socket_data_from_sockaddr_storage(&s);
    testrun(0 != memcmp(&data, &empty, sizeof(ov_socket_data)));
    testrun(0 == data.port);
    testrun(0 == strncmp(data.host, "0.0.0.0", strlen("0.0.0.0")));

    s.ss_family = AF_INET6;
    data = ov_socket_data_from_sockaddr_storage(&s);
    testrun(0 != memcmp(&data, &empty, sizeof(ov_socket_data)));
    testrun(0 == data.port);
    testrun(0 == strncmp(data.host, "::", strlen("::")));

    // AF_INET6
    s.ss_family = AF_INET6;
    sock6->sin6_family = AF_INET6;
    sock6->sin6_port = htons(1234);
    testrun(1 == inet_pton(AF_INET6, "2001:db8:85a3:8d3:1319:8a2e:370:7348",
                           &sock6->sin6_addr));

    data = ov_socket_data_from_sockaddr_storage(&s);
    testrun(1234 == data.port);
    testrun(0 == strncmp(data.host, "2001:db8:85a3:8d3:1319:8a2e:370:7348",
                         strlen("2001:db8:85a3:8d3:1319:8a2e:370:7348")));

    // AF_INET
    s.ss_family = AF_INET;
    sock4->sin_family = AF_INET;
    sock4->sin_port = htons(444);
    testrun(1 == inet_pton(AF_INET, "127.0.0.1", &sock4->sin_addr));

    data = ov_socket_data_from_sockaddr_storage(&s);
    testrun(444 == data.port);
    testrun(0 == strncmp(data.host, "127.0.0.1", strlen("127.0.0.1")));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_get_data(void) {

    ov_socket_configuration config = {.type = UDP, .host = "0.0.0.0"};

    int server = ov_socket_create(config, false, NULL);
    testrun(server);
    testrun(ov_socket_get_config(server, &config, NULL, NULL));
    int client = ov_socket_create(config, true, NULL);
    testrun(client);

    ov_socket_data local;
    memset(&local, 0, sizeof(local));
    ov_socket_data remote;
    memset(&remote, 0, sizeof(remote));

    struct sockaddr_storage sa_local = {0};
    struct sockaddr_storage sa_remote = {0};

    testrun(
        ov_socket_get_sockaddr_storage(client, &sa_local, &sa_remote, NULL));

    testrun(!ov_socket_get_data(-1, NULL, NULL));
    testrun(ov_socket_get_data(client, NULL, NULL));

    testrun(ov_socket_get_data(client, &local, &remote));
    testrun(0 == memcmp(&local.sa, &sa_local, sizeof(struct sockaddr_storage)));
    testrun(0 ==
            memcmp(&remote.sa, &sa_remote, sizeof(struct sockaddr_storage)));

    testrun(0 != local.host[0]);
    testrun(0 != remote.host[0]);
    testrun(0 == strncmp(remote.host, local.host, strlen(remote.host)));

    testrun(0 != local.port);
    testrun(0 != remote.port);

    close(client);
    close(server);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_socket_fill_sockaddr_storage(void) {

    struct sockaddr_storage s = {0};

    struct sockaddr_in6 *sock6 = NULL;
    struct sockaddr_in *sock4 = NULL;

    char *ip = "::";
    uint16_t port = 123;
    char data[INET6_ADDRSTRLEN] = {0};

    testrun(!ov_socket_fill_sockaddr_storage(NULL, 0, NULL, 0));
    testrun(!ov_socket_fill_sockaddr_storage(&s, 0, ip, 0));
    testrun(!ov_socket_fill_sockaddr_storage(&s, AF_INET6, NULL, 0));
    testrun(!ov_socket_fill_sockaddr_storage(NULL, AF_INET6, ip, 0));

    testrun(ov_socket_fill_sockaddr_storage(&s, AF_INET6, ip, port));
    testrun(s.ss_family == AF_INET6);
    sock6 = (struct sockaddr_in6 *)&s;
    testrun(sock6->sin6_family == AF_INET6);
    testrun(sock6->sin6_port == htons(123));
    testrun(sock6->sin6_flowinfo == 0);
    testrun(sock6->sin6_scope_id == 0);
    testrun(inet_ntop(AF_INET6, &sock6->sin6_addr, data, INET6_ADDRSTRLEN));
    testrun(0 == strncmp(ip, "::", strlen("::")));

    ip = "2001:db8:85a3:8d3:1319:8a2e:370:7348";
    port = 12345;

    testrun(ov_socket_fill_sockaddr_storage(&s, AF_INET6, ip, port));
    testrun(s.ss_family == AF_INET6);
    sock6 = (struct sockaddr_in6 *)&s;
    testrun(sock6->sin6_family == AF_INET6);
    testrun(sock6->sin6_port == htons(port));
    testrun(sock6->sin6_flowinfo == 0);
    testrun(sock6->sin6_scope_id == 0);
    testrun(inet_ntop(AF_INET6, &sock6->sin6_addr, data, INET6_ADDRSTRLEN));
    testrun(0 == strncmp(ip, "2001:db8:85a3:8d3:1319:8a2e:370:7348",
                         strlen("2001:db8:85a3:8d3:1319:8a2e:370:7348")));

    // AF_INET
    ip = "127.0.0.1";

    // wrong string for type
    testrun(!ov_socket_fill_sockaddr_storage(&s, AF_INET6, ip, port));

    testrun(ov_socket_fill_sockaddr_storage(&s, AF_INET, ip, port));
    s.ss_family = AF_INET;
    sock4 = (struct sockaddr_in *)&s;
    testrun(sock4->sin_family == AF_INET);
    testrun(sock4->sin_port == htons(port));
    testrun(inet_ntop(AF_INET, &sock4->sin_addr, data, INET6_ADDRSTRLEN));
    testrun(0 == strncmp(ip, "127.0.0.1", strlen("127.0.0.1")));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


int test_ov_socket_generate_5tuple(void) {

    size_t max_transport = 10;
    size_t max = (2 * OV_HOST_NAME_MAX) + 2 + 10 + max_transport + 1;
    char expect[max];
    memset(expect, 0, max);

    char *dest = NULL;
    size_t dest_len = 0;

    const char *transport = NULL;

    ov_socket_configuration socket_config =
        (ov_socket_configuration){.type = TCP, .host = "0.0.0.0"};

    ov_socket_data remote;
    memset(&remote, 0, sizeof(remote));

    int server = ov_socket_create(socket_config, false, NULL);
    testrun(server >= 0);
    testrun(ov_socket_get_config(server, &socket_config, NULL, NULL));
    int client = ov_socket_create(socket_config, true, NULL);
    testrun(ov_socket_get_data(client, &remote, NULL));
    transport = ov_socket_transport_to_string(socket_config.type);

    testrun(!ov_socket_generate_5tuple(NULL, NULL, 0, NULL));

    testrun(!ov_socket_generate_5tuple(NULL, &dest_len, server, &remote));
    testrun(!ov_socket_generate_5tuple(&dest, NULL, server, &remote));
    testrun(!ov_socket_generate_5tuple(&dest, &dest_len, server, NULL));

    testrun(snprintf(expect, max, "%s:%i%s%s:%i", socket_config.host,
                     socket_config.port, transport, remote.host, remote.port));

    testrun(ov_socket_generate_5tuple(&dest, &dest_len, server, &remote));
    testrun(dest);
    testrun(0 == strncmp(expect, dest, strlen(expect)));

    close(client);
    close(server);

    socket_config = (ov_socket_configuration){.type = UDP};

    server = ov_socket_create(socket_config, false, NULL);
    testrun(server >= 0);
    testrun(ov_socket_get_config(server, &socket_config, NULL, NULL));
    client = ov_socket_create(socket_config, true, NULL);
    testrun(ov_socket_get_data(client, &remote, NULL));
    transport = ov_socket_transport_to_string(socket_config.type);

    testrun(snprintf(expect, max, "%s:%i%s%s:%i", socket_config.host,
                     socket_config.port, transport, remote.host, remote.port));

    testrun(ov_socket_generate_5tuple(&dest, &dest_len, server, &remote));
    testrun(dest);
    testrun(0 == strncmp(expect, dest, strlen(expect)));

    close(client);
    close(server);

    free(dest);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


int test_ov_socket_destination_address_type(void) {

    int type = 0;

    testrun(!ov_socket_destination_address_type(NULL, NULL));
    testrun(!ov_socket_destination_address_type("127.0.0.1", NULL));
    testrun(!ov_socket_destination_address_type(NULL, &type));

    testrun(ov_socket_destination_address_type("127.0.0.1", &type));
    testrun(type == AF_INET);
    testrun(ov_socket_destination_address_type("192.168.0.1", &type));
    testrun(type == AF_INET);
    testrun(ov_socket_destination_address_type("129.247.12.1", &type));
    testrun(type == AF_INET);
    testrun(ov_socket_destination_address_type("8.8.8.8", &type));
    testrun(type == AF_INET);
    testrun(ov_socket_destination_address_type("0.0.0.0", &type));
    testrun(type == AF_INET);
    testrun(ov_socket_destination_address_type("255.255.255.255", &type));
    testrun(type == AF_INET);

    testrun(ov_socket_destination_address_type("::", &type));
    testrun(type == AF_INET6);
    testrun(ov_socket_destination_address_type("::1", &type));
    testrun(type == AF_INET6);
    testrun(
        ov_socket_destination_address_type("fe80::5b8a:bf71:8968:ea0b", &type));
    testrun(type == AF_INET6);
    testrun(ov_socket_destination_address_type("2001:db8::1", &type));
    testrun(type == AF_INET6);

    testrun(!ov_socket_destination_address_type("0.0:0.0", &type));
    testrun(type == AF_UNSPEC);
    testrun(!ov_socket_destination_address_type("::1::", &type));
    testrun(type == AF_UNSPEC);

    return testrun_log_success();
}
/*----------------------------------------------------------------------------*/


int test_ov_socket_configuration_to_sockaddr(void) {

    // bool ov_socket_configuration_to_sockaddr(const ov_socket_configuration
    // in,
    //                                          struct sockaddr_storage
    //                                          *sockaddr, socklen_t
    //                                          *sockaddr_len);

    ov_socket_configuration socket_conf = {

        .host = "localhost",
        .port = 2133,
        .type = UDP,

    };

    testrun(!ov_socket_configuration_to_sockaddr(socket_conf, 0, 0));

    struct sockaddr_storage soa = {0};

    socklen_t soa_len = sizeof(soa);

    testrun(!ov_socket_configuration_to_sockaddr(socket_conf, &soa, 0));
    testrun(!ov_socket_configuration_to_sockaddr(socket_conf, 0, &soa_len));
    testrun(ov_socket_configuration_to_sockaddr(socket_conf, &soa, &soa_len));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_config_from_sockaddr_families(void) {

    struct sockaddr_storage sa = {0};
    ov_socket_configuration config = {0};
    ov_socket_error err;

    testrun(!ov_socket_config_from_sockaddr_storage(NULL, NULL, NULL));
    testrun(!ov_socket_config_from_sockaddr_storage(&sa, NULL, NULL));
    testrun(!ov_socket_config_from_sockaddr_storage(NULL, &config, NULL));

    memset(&err, 0x5a, sizeof(err));
    testrun(!ov_socket_config_from_sockaddr_storage(NULL, &config, &err));
    testrun(0 == err.err);
    testrun(0 == err.gai);

    // no family: the host is cleared, nothing else
    strcpy(config.host, "something");
    config.port = 12;
    config.type = TCP;

    testrun(!ov_socket_config_from_sockaddr_storage(&sa, &config, NULL));
    testrun(0 == config.host[0]);
    testrun(12 == config.port);
    testrun(TCP == config.type);

    // IPv4
    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET, "10.1.2.3", 65535));
    testrun(ov_socket_config_from_sockaddr_storage(&sa, &config, NULL));
    testrun(0 == strcmp("10.1.2.3", config.host));
    testrun(65535 == config.port);
    testrun(TCP == config.type);

    // IPv6
    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET6, "fe80::1", 1));
    testrun(ov_socket_config_from_sockaddr_storage(&sa, &config, &err));
    testrun(0 == strcmp("fe80::1", config.host));
    testrun(1 == config.port);
    testrun(TCP == config.type);

    // a local socket: its path, no port, the type is set
    memset(&sa, 0, sizeof(sa));
    struct sockaddr_un *un = (struct sockaddr_un *)&sa;
    un->sun_family = AF_UNIX;
    strcpy(un->sun_path, "/tmp/some/path");

    testrun(ov_socket_config_from_sockaddr_storage(&sa, &config, NULL));
    testrun(0 == strcmp("/tmp/some/path", config.host));
    testrun(0 == config.port);
    testrun(LOCAL == config.type);

    // a path without terminator
    memset(un->sun_path, 'x', sizeof(un->sun_path));
    memset(&config, 0x5a, sizeof(config));

    testrun(ov_socket_config_from_sockaddr_storage(&sa, &config, NULL));
    testrun(sizeof(un->sun_path) == strlen(config.host));
    testrun(strlen(config.host) < OV_HOST_NAME_MAX);

    for (size_t i = 0; i < sizeof(un->sun_path); i++)
        testrun('x' == config.host[i]);

    testrun(0 == config.port);
    testrun(LOCAL == config.type);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_get_config_cases(void) {

    ov_socket_configuration local = {0};
    ov_socket_configuration remote = {0};
    ov_socket_error err;

    int fds[2] = {-1, -1};
    testrun(0 == pipe(fds));

    /* A socket of a family without host and port (if there is one to be
     * had here): no config */

    int no_ip = -1;

#if defined(AF_NETLINK)
    no_ip = socket(AF_NETLINK, SOCK_RAW, 0);
#elif defined(AF_ROUTE)
    no_ip = socket(AF_ROUTE, SOCK_RAW, 0);
#endif

    if (-1 < no_ip) {

        testrun(!ov_socket_get_config(no_ip, &local, &remote, &err));
        testrun(!ov_socket_get_config(no_ip, &local, NULL, NULL));
        testrun(0 == local.host[0]);
        testrun(0 == local.port);
        testrun(0 == remote.host[0]);
        close(no_ip);
    }

    memset(&err, 0x5a, sizeof(err));
    testrun(!ov_socket_get_config(-1, &local, &remote, &err));
    testrun(0 == err.err);
    testrun(0 == err.gai);
    testrun(!ov_socket_get_config(-1, &local, &remote, NULL));

    // no socket
    memset(&err, 0x5a, sizeof(err));
    testrun(!ov_socket_get_config(fds[0], &local, &remote, &err));
    testrun(ENOTSOCK == err.err);
    testrun(0 == err.gai);
    testrun(!ov_socket_get_config(fds[0], &local, &remote, NULL));

    // UDP, not connected: no remote
    ov_socket_configuration config = {.type = UDP, .host = "127.0.0.1"};

    int udp = ov_socket_create(config, false, NULL);
    testrun(-1 < udp);

    memset(&remote, 0, sizeof(remote));
    memset(&err, 0x5a, sizeof(err));
    testrun(ov_socket_get_config(udp, &local, &remote, &err));
    testrun(ENOTCONN == err.err);
    testrun(UDP == local.type);
    testrun(0 == strcmp("127.0.0.1", local.host));
    testrun(0 != local.port);
    testrun(0 == remote.host[0]);
    testrun(0 == remote.port);
    testrun(NETWORK_TRANSPORT_TYPE_ERROR == remote.type);

    // nothing asked for
    memset(&err, 0x5a, sizeof(err));
    testrun(ov_socket_get_config(udp, NULL, NULL, &err));
    testrun(0 == err.err);
    testrun(ov_socket_get_config(udp, NULL, NULL, NULL));

    // UDP, connected
    int peer = ov_socket_create(local, true, NULL);
    testrun(-1 < peer);

    ov_socket_configuration peer_local = {0};
    memset(&err, 0x5a, sizeof(err));
    testrun(ov_socket_get_config(peer, &peer_local, &remote, &err));
    testrun(0 == err.err);
    testrun(UDP == remote.type);
    testrun(local.port == remote.port);
    testrun(0 == strcmp("127.0.0.1", remote.host));
    testrun(UDP == peer_local.type);
    testrun(0 != peer_local.port);
    testrun(peer_local.port != local.port);

    // the remote only
    memset(&remote, 0, sizeof(remote));
    testrun(ov_socket_get_config(peer, NULL, &remote, NULL));
    testrun(UDP == remote.type);
    testrun(local.port == remote.port);

    close(peer);
    close(udp);

    // TCP
    config.type = TCP;
    int tcp = ov_socket_create(config, false, NULL);
    testrun(-1 < tcp);

    testrun(ov_socket_get_config(tcp, &local, NULL, NULL));
    testrun(TCP == local.type);
    testrun(0 != local.port);

    int client = ov_socket_create(local, true, NULL);
    testrun(-1 < client);

    memset(&remote, 0, sizeof(remote));
    testrun(ov_socket_get_config(client, &peer_local, &remote, NULL));
    testrun(TCP == peer_local.type);
    testrun(TCP == remote.type);
    testrun(local.port == remote.port);
    testrun(0 == strcmp("127.0.0.1", remote.host));

    close(client);
    close(tcp);

    // a local socket
    char dir[] = "/tmp/ov_socket_test_XXXXXX";
    testrun(mkdtemp(dir));

    config = (ov_socket_configuration){.type = LOCAL};
    snprintf(config.host, sizeof(config.host), "%s/s", dir);

    int server = ov_socket_create(config, false, NULL);
    testrun(-1 < server);

    memset(&local, 0, sizeof(local));
    memset(&remote, 0, sizeof(remote));
    testrun(ov_socket_get_config(server, &local, &remote, NULL));
    testrun(LOCAL == local.type);
    testrun(0 == local.port);
    testrun(0 == strcmp(config.host, local.host));
    testrun(0 == remote.host[0]);

    client = ov_socket_create(config, true, NULL);
    testrun(-1 < client);

    memset(&local, 0, sizeof(local));
    memset(&remote, 0, sizeof(remote));
    testrun(ov_socket_get_config(client, &local, &remote, NULL));
    testrun(LOCAL == local.type);
    testrun(LOCAL == remote.type);
    testrun(0 == remote.port);
    testrun(0 == strcmp(config.host, remote.host));

    close(client);
    close(server);
    testrun(0 == unlink(config.host));
    testrun(0 == rmdir(dir));

    close(fds[0]);
    close(fds[1]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_get_sockaddr_storage_cases(void) {

    struct sockaddr_storage local = {0};
    struct sockaddr_storage remote = {0};
    ov_socket_error err;

    int fds[2] = {-1, -1};
    testrun(0 == pipe(fds));

    memset(&err, 0x5a, sizeof(err));
    testrun(!ov_socket_get_sockaddr_storage(-1, &local, &remote, &err));
    testrun(0 == err.err);
    testrun(0 == err.gai);

    // no socket: local side
    memset(&err, 0x5a, sizeof(err));
    testrun(!ov_socket_get_sockaddr_storage(fds[0], &local, NULL, &err));
    testrun(ENOTSOCK == err.err);
    testrun(!ov_socket_get_sockaddr_storage(fds[0], &local, NULL, NULL));

    // no socket: remote side
    memset(&err, 0x5a, sizeof(err));
    testrun(!ov_socket_get_sockaddr_storage(fds[0], NULL, &remote, &err));
    testrun(ENOTSOCK == err.err);
    testrun(!ov_socket_get_sockaddr_storage(fds[0], NULL, &remote, NULL));

    // nothing asked for
    memset(&err, 0x5a, sizeof(err));
    testrun(ov_socket_get_sockaddr_storage(fds[0], NULL, NULL, &err));
    testrun(0 == err.err);

    // not connected: the remote side is cleared
    ov_socket_configuration config = {.type = UDP, .host = "127.0.0.1"};
    int udp = ov_socket_create(config, false, NULL);
    testrun(-1 < udp);

    memset(&remote, 0x5a, sizeof(remote));
    memset(&err, 0x5a, sizeof(err));
    testrun(ov_socket_get_sockaddr_storage(udp, &local, &remote, &err));
    testrun(ENOTCONN == err.err);
    testrun(AF_INET == local.ss_family);
    testrun(AF_UNSPEC == remote.ss_family);

    struct sockaddr_storage zero = {0};
    testrun(0 == memcmp(&zero, &remote, sizeof(zero)));

    // the same without a place for the error
    testrun(ov_socket_get_sockaddr_storage(udp, NULL, &remote, NULL));

    close(udp);
    close(fds[0]);
    close(fds[1]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_parse_sockaddr_families(void) {

    struct sockaddr_storage sa = {0};
    char ip[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;

    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET, "1.2.3.4", 1234));

    testrun(!ov_socket_parse_sockaddr_storage(NULL, ip, sizeof(ip), &port));
    testrun(!ov_socket_parse_sockaddr_storage(&sa, NULL, sizeof(ip), &port));
    testrun(!ov_socket_parse_sockaddr_storage(&sa, ip, sizeof(ip), NULL));
    testrun(!ov_socket_parse_sockaddr_storage(&sa, ip, 0, &port));
    testrun(
        !ov_socket_parse_sockaddr_storage(&sa, ip, INET_ADDRSTRLEN - 1, &port));
    testrun(0 == ip[0]);
    testrun(0 == port);

    // the least buffer for IPv4
    testrun(ov_socket_parse_sockaddr_storage(&sa, ip, INET_ADDRSTRLEN, &port));
    testrun(0 == strcmp("1.2.3.4", ip));
    testrun(1234 == port);

    // IPv6 needs more
    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET6, "fe80::1:2", 4321));

    memset(ip, 0, sizeof(ip));
    port = 0;

    testrun(!ov_socket_parse_sockaddr_storage(&sa, ip, INET_ADDRSTRLEN, &port));
    testrun(!ov_socket_parse_sockaddr_storage(&sa, ip, INET6_ADDRSTRLEN - 1,
                                              &port));
    testrun(0 == ip[0]);
    testrun(0 == port);

    testrun(ov_socket_parse_sockaddr_storage(&sa, ip, INET6_ADDRSTRLEN, &port));
    testrun(0 == strcmp("fe80::1:2", ip));
    testrun(4321 == port);

    // a local socket: the path, without port
    memset(&sa, 0, sizeof(sa));
    struct sockaddr_un *un = (struct sockaddr_un *)&sa;
    un->sun_family = AF_UNIX;
    strcpy(un->sun_path, "/tmp/a_path_of_a_local_socket");

    memset(ip, 0, sizeof(ip));
    port = 99;

    testrun(ov_socket_parse_sockaddr_storage(&sa, ip, sizeof(ip), &port));
    testrun(0 == strcmp("/tmp/a_path_of_a_local_socket", ip));
    testrun(0 == port);

    // the path does not fit
    size_t length = strlen(un->sun_path);
    testrun(length >= INET_ADDRSTRLEN);

    memset(ip, 0, sizeof(ip));
    port = 99;
    testrun(!ov_socket_parse_sockaddr_storage(&sa, ip, length, &port));
    testrun(0 == ip[0]);
    testrun(99 == port);

    testrun(ov_socket_parse_sockaddr_storage(&sa, ip, length + 1, &port));
    testrun(0 == strcmp("/tmp/a_path_of_a_local_socket", ip));
    testrun(0 == port);

    // no family, and another one
    memset(&sa, 0, sizeof(sa));
    memset(ip, 0, sizeof(ip));
    port = 99;

    testrun(!ov_socket_parse_sockaddr_storage(&sa, ip, sizeof(ip), &port));
    testrun(0 == ip[0]);
    testrun(99 == port);

    sa.ss_family = AF_MAX;
    testrun(!ov_socket_parse_sockaddr_storage(&sa, ip, sizeof(ip), &port));
    testrun(0 == ip[0]);

    // ... as socket data
    ov_socket_data data = ov_socket_data_from_sockaddr_storage(&sa);
    testrun(0 == data.host[0]);
    testrun(0 == data.port);
    testrun(AF_UNSPEC == data.sa.ss_family);

    data = ov_socket_data_from_sockaddr_storage(NULL);
    testrun(0 == data.host[0]);
    testrun(0 == data.port);

    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET6, "::1", 7));
    data = ov_socket_data_from_sockaddr_storage(&sa);
    testrun(0 == strcmp("::1", data.host));
    testrun(7 == data.port);
    testrun(0 == memcmp(&sa, &data.sa, sizeof(sa)));

    // data of a descriptor
    int fds[2] = {-1, -1};
    testrun(0 == pipe(fds));

    testrun(!ov_socket_get_data(-1, &data, &data));
    testrun(!ov_socket_get_data(fds[0], &data, &data));
    testrun(!ov_socket_get_data(fds[0], NULL, NULL));

    close(fds[0]);
    close(fds[1]);

    ov_socket_configuration config = {.type = UDP, .host = "127.0.0.1"};
    int udp = ov_socket_create(config, false, NULL);
    testrun(-1 < udp);

    testrun(ov_socket_get_data(udp, NULL, NULL));

    ov_socket_data remote;
    memset(&remote, 0x5a, sizeof(remote));
    testrun(ov_socket_get_data(udp, &data, &remote));
    testrun(0 == strcmp("127.0.0.1", data.host));
    testrun(0 != data.port);
    testrun(0 == remote.host[0]);
    testrun(0 == remote.port);

    close(udp);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_fill_sockaddr_cases(void) {

    struct sockaddr_storage sa;
    memset(&sa, 0x5a, sizeof(sa));

    testrun(!ov_socket_fill_sockaddr_storage(NULL, AF_INET, "127.0.0.1", 1));
    testrun(!ov_socket_fill_sockaddr_storage(&sa, AF_INET, NULL, 1));

    // families without IP leave the storage as it is
    testrun(!ov_socket_fill_sockaddr_storage(&sa, AF_UNIX, "127.0.0.1", 1));
    testrun(!ov_socket_fill_sockaddr_storage(&sa, AF_UNSPEC, "127.0.0.1", 1));
    testrun(0x5a == ((uint8_t *)&sa)[sizeof(sa) - 1]);

    // an address of the other family, and none
    testrun(!ov_socket_fill_sockaddr_storage(&sa, AF_INET, "::1", 1));
    testrun(!ov_socket_fill_sockaddr_storage(&sa, AF_INET, "1.2.3", 1));
    testrun(!ov_socket_fill_sockaddr_storage(&sa, AF_INET, "1.2.3.256", 1));
    testrun(!ov_socket_fill_sockaddr_storage(&sa, AF_INET, "", 1));
    testrun(!ov_socket_fill_sockaddr_storage(&sa, AF_INET, "localhost", 1));
    testrun(!ov_socket_fill_sockaddr_storage(&sa, AF_INET6, "127.0.0.1", 1));
    testrun(!ov_socket_fill_sockaddr_storage(&sa, AF_INET6, ":::1", 1));
    testrun(!ov_socket_fill_sockaddr_storage(&sa, AF_INET6, "", 1));

    // IPv4
    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET, "192.168.1.2", 258));

    struct sockaddr_in *in4 = (struct sockaddr_in *)&sa;
    testrun(AF_INET == in4->sin_family);
    testrun(htons(258) == in4->sin_port);

    uint8_t expect4[] = {192, 168, 1, 2};
    testrun(0 == memcmp(expect4, &in4->sin_addr, 4));

    // IPv6
    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET6, "102:304::506", 0));

    struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&sa;
    testrun(AF_INET6 == in6->sin6_family);
    testrun(0 == in6->sin6_port);

    uint8_t expect6[16] = {1, 2, 3, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 5, 6};
    testrun(0 == memcmp(expect6, &in6->sin6_addr, 16));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_generate_5tuple_buffer(void) {

    ov_socket_configuration config = {.type = UDP, .host = "127.0.0.1"};

    int udp = ov_socket_create(config, false, NULL);
    testrun(-1 < udp);
    testrun(ov_socket_get_config(udp, &config, NULL, NULL));

    ov_socket_data remote = {.host = "10.0.0.1", .port = 4567};

    char expect[200] = {0};
    snprintf(expect, sizeof(expect), "127.0.0.1:%iUDP10.0.0.1:4567",
             config.port);

    // what the function asks for
    size_t required = strlen("127.0.0.1") + strlen("UDP") +
                      strlen("10.0.0.1") + 2 + 10 + 1;

    // a buffer given which is too small is not replaced
    char buffer[200] = {0};
    memset(buffer, 'x', sizeof(buffer) - 1);

    char *dest = buffer;
    size_t dest_len = required - 1;

    testrun(!ov_socket_generate_5tuple(&dest, &dest_len, udp, &remote));
    testrun(dest == buffer);
    testrun(required - 1 == dest_len);
    testrun('x' == buffer[0]);

    dest_len = 0;
    testrun(!ov_socket_generate_5tuple(&dest, &dest_len, udp, &remote));
    testrun(dest == buffer);
    testrun('x' == buffer[0]);

    // a buffer given which fits is used
    dest_len = required;
    testrun(ov_socket_generate_5tuple(&dest, &dest_len, udp, &remote));
    testrun(dest == buffer);
    testrun(required == dest_len);
    testrun(0 == strcmp(expect, buffer));

    memset(buffer, 'x', sizeof(buffer) - 1);
    dest_len = sizeof(buffer);
    testrun(ov_socket_generate_5tuple(&dest, &dest_len, udp, &remote));
    testrun(dest == buffer);
    testrun(sizeof(buffer) == dest_len);
    testrun(0 == strcmp(expect, buffer));

    // a buffer is created with the length asked for
    dest = NULL;
    dest_len = 0;
    testrun(ov_socket_generate_5tuple(&dest, &dest_len, udp, &remote));
    testrun(dest);
    testrun(required == dest_len);
    testrun(0 == strcmp(expect, dest));
    free(dest);

    // no socket: nothing is created
    int fds[2] = {-1, -1};
    testrun(0 == pipe(fds));

    dest = NULL;
    dest_len = 0;
    testrun(!ov_socket_generate_5tuple(&dest, &dest_len, -1, &remote));
    testrun(NULL == dest);
    testrun(0 == dest_len);
    testrun(!ov_socket_generate_5tuple(&dest, &dest_len, fds[0], &remote));
    testrun(NULL == dest);
    testrun(0 == dest_len);

    close(fds[0]);
    close(fds[1]);
    close(udp);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_configuration_to_sockaddr_cases(void) {

    struct sockaddr_storage sa;
    socklen_t len = 0;

    // UDP, IPv4
    ov_socket_configuration config = {
        .type = UDP, .host = "127.0.0.1", .port = 4321};

    memset(&sa, 0x5a, sizeof(sa));
    testrun(ov_socket_configuration_to_sockaddr(config, &sa, &len));
    testrun(sizeof(struct sockaddr_in) == len);
    testrun(AF_INET == sa.ss_family);
    testrun(htons(4321) == ((struct sockaddr_in *)&sa)->sin_port);

    uint8_t expect4[] = {127, 0, 0, 1};
    testrun(0 == memcmp(expect4, &((struct sockaddr_in *)&sa)->sin_addr, 4));

    // the rest of the storage is cleared
    testrun(0 == ((uint8_t *)&sa)[sizeof(sa) - 1]);

    // TCP, IPv6
    config = (ov_socket_configuration){.type = TCP, .host = "::1", .port = 1};

    len = 0;
    testrun(ov_socket_configuration_to_sockaddr(config, &sa, &len));
    testrun(sizeof(struct sockaddr_in6) == len);
    testrun(AF_INET6 == sa.ss_family);
    testrun(htons(1) == ((struct sockaddr_in6 *)&sa)->sin6_port);

    // transports without address of their own
    ov_socket_transport types[] = {NETWORK_TRANSPORT_TYPE_ERROR, TLS, DTLS,
                                   LOCAL, NETWORK_TRANSPORT_TYPE_OOB};

    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {

        config = (ov_socket_configuration){
            .type = types[i], .host = "127.0.0.1", .port = 4321};

        memset(&sa, 0x5a, sizeof(sa));
        len = 77;

        testrun(!ov_socket_configuration_to_sockaddr(config, &sa, &len));
        testrun(77 == len);
        testrun(0x5a == ((uint8_t *)&sa)[0]);

        ov_socket_data data = ov_socket_configuration_to_socket_data(config);
        testrun(0 == data.host[0]);
        testrun(0 == data.port);
        testrun(AF_UNSPEC == data.sa.ss_family);
    }

    // the helper itself
    testrun(get_sockaddr(AF_INET, UDP, "127.0.0.1", 9, &sa, &len));
    testrun(AF_INET == sa.ss_family);
    testrun(sizeof(struct sockaddr_in) == len);

    // no address of the family asked for
    memset(&sa, 0x5a, sizeof(sa));
    len = 77;
    testrun(!get_sockaddr(AF_INET, TCP, "::1", 9, &sa, &len));
    testrun(77 == len);
    testrun(0x5a == ((uint8_t *)&sa)[0]);

    // socket data of a configuration
    config =
        (ov_socket_configuration){.type = UDP, .host = "127.0.0.1", .port = 88};

    ov_socket_data data = ov_socket_configuration_to_socket_data(config);
    testrun(0 == strcmp("127.0.0.1", data.host));
    testrun(88 == data.port);
    testrun(AF_INET == data.sa.ss_family);
    testrun(htons(88) == ((struct sockaddr_in *)&data.sa)->sin_port);

    config = (ov_socket_configuration){.type = TCP, .host = "::1", .port = 89};

    data = ov_socket_configuration_to_socket_data(config);
    testrun(0 == strcmp("::1", data.host));
    testrun(89 == data.port);
    testrun(AF_INET6 == data.sa.ss_family);

    // kind of an address
    int type = 77;
    testrun(!ov_socket_destination_address_type(NULL, &type));
    testrun(AF_UNSPEC == type);

    type = 77;
    testrun(!ov_socket_destination_address_type("", &type));
    testrun(AF_UNSPEC == type);

    type = 77;
    testrun(!ov_socket_destination_address_type("localhost", &type));
    testrun(AF_UNSPEC == type);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN(
    "ov_socket_addr",
    test_ov_socket_config_from_sockaddr_storage,
    test_ov_socket_get_config,
    test_ov_socket_get_sockaddr_storage,
    test_ov_socket_parse_sockaddr_storage,
    test_ov_socket_data_from_sockaddr_storage,
    test_ov_socket_get_data,
    test_ov_socket_fill_sockaddr_storage,
    test_ov_socket_generate_5tuple,
    test_ov_socket_destination_address_type,
    test_ov_socket_configuration_to_sockaddr,
    check_config_from_sockaddr_families,
    check_get_config_cases,
    check_get_sockaddr_storage_cases,
    check_parse_sockaddr_families,
    check_fill_sockaddr_cases,
    check_generate_5tuple_buffer,
    check_configuration_to_sockaddr_cases);
