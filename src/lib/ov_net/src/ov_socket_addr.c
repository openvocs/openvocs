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
        @file           ov_socket_addr.c
        @author         Michael Beer
        @author         Markus Toepfer

        @date           2018-12-14

        @ingroup        ov_socket

        @brief          sockaddr_storage, ov_socket_data, 5-tuple and address conversion helpers.

        ------------------------------------------------------------------------
*/
#include <sys/stat.h>
#include "../include/ov_socket.h"

#include <arpa/inet.h>
#include <math.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <ifaddrs.h>
#include <inttypes.h>
#include <netdb.h>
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



bool ov_socket_config_from_sockaddr_storage(const struct sockaddr_storage *sa,
                                            ov_socket_configuration *config,
                                            ov_socket_error *err_return) {
    ov_socket_error e = {0};

    if (!sa || !config)
        goto error;

    int port = -1;

    memset(config->host, 0, OV_HOST_NAME_MAX);

    struct sockaddr_in *sock4 = NULL;
    struct sockaddr_in6 *sock6 = NULL;
    struct sockaddr_un *so_un = NULL;

    switch (sa->ss_family) {
    case AF_INET:

        sock4 = (struct sockaddr_in *)sa;
        port = ntohs(sock4->sin_port);

        if (0 == inet_ntop(AF_INET, &sock4->sin_addr, config->host,
                           OV_HOST_NAME_MAX)) {
            e.err = errno;
            goto error;
        }

        break;

    case AF_INET6:

        sock6 = (struct sockaddr_in6 *)sa;
        port = ntohs(sock6->sin6_port);

        if (0 == inet_ntop(AF_INET6, &sock6->sin6_addr, config->host,
                           OV_HOST_NAME_MAX)) {
            e.err = errno;
            goto error;
        }

        break;

    case AF_UNIX: {

        config->type = LOCAL;
        so_un = (struct sockaddr_un *)sa;
        port = 0;
        size_t max_sun = sizeof(so_un->sun_path);
        if (max_sun > OV_HOST_NAME_MAX - 1)
            max_sun = OV_HOST_NAME_MAX - 1;
        size_t n = strnlen(so_un->sun_path, max_sun);
        memcpy(config->host, so_un->sun_path, n);
        config->host[n] = 0;
        break;
    }

    default:

        return false;
    }

    if (0 > port)
        goto error;
    if (UINT16_MAX < port)
        goto error;
    config->port = (uint16_t)port;

    return true;
error:
    if (err_return)
        *err_return = e;
    return false;
}

/*---------------------------------------------------------------------------*/

bool ov_socket_get_config(int fd, ov_socket_configuration *local,
                          ov_socket_configuration *remote,
                          ov_socket_error *err_return) {
    errno = 0;

    ov_socket_error e = {0};

    if (fd < 0)
        goto error;

    ov_socket_transport transport = NETWORK_TRANSPORT_TYPE_ERROR;

    int type = 0;
    socklen_t typelen = sizeof(type);

    if (0 != getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &typelen)) {
        e.err = errno;
        goto error;
    }

    struct sockaddr_storage sa = {0};
    socklen_t len_sa = sizeof(sa);

    if (0 != getsockname(fd, (struct sockaddr *)&sa, &len_sa)) {
        e.err = errno;
        goto error;
    }

    switch (sa.ss_family) {
    case AF_UNIX:

        transport = LOCAL;
        break;

    case AF_INET:
    case AF_INET6:

        if (type == SOCK_STREAM)
            transport = TCP;
        if (type == SOCK_DGRAM)
            transport = UDP;
        break;

    default:
        goto error;
    }

    if (0 != local) {
        local->type = transport;

        if (!ov_socket_config_from_sockaddr_storage(&sa, local, &e))
            goto error;
    }

    sa = (struct sockaddr_storage){0};
    len_sa = sizeof(sa);

    if (0 != remote) {
        if (0 != getpeername(fd, (struct sockaddr *)&sa, &len_sa)) {
            e.err = errno;
            if (errno == ENOTCONN)
                goto done;

            goto error;
        }

        if (!ov_socket_config_from_sockaddr_storage(&sa, remote, &e))
            goto error;

        remote->type = transport;
    }

done:
    if (err_return)
        *err_return = e;
    return true;

error:
    if (err_return)
        *err_return = e;
    return false;
}

/*---------------------------------------------------------------------------*/

bool ov_socket_get_sockaddr_storage(int fd, struct sockaddr_storage *local,
                                    struct sockaddr_storage *remote,
                                    ov_socket_error *err_return) {
    errno = 0;

    ov_socket_error e = {0};

    if (fd < 0)
        goto error;

    socklen_t len_sa = 0;

    if (0 != local) {
        len_sa = sizeof(struct sockaddr_storage);
        memset(local, 0, len_sa);

        if (0 != getsockname(fd, (struct sockaddr *)local, &len_sa)) {
            e.err = errno;
            goto error;
        }
    }

    if (0 != remote) {
        len_sa = sizeof(struct sockaddr_storage);
        memset(remote, 0, len_sa);

        if (0 != getpeername(fd, (struct sockaddr *)remote, &len_sa)) {
            e.err = errno;
            if (errno == ENOTCONN)
                goto done;
            goto error;
        }
    }

done:
    if (err_return)
        *err_return = e;
    return true;

error:
    if (err_return)
        *err_return = e;
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *                         ENCODING / DECODING
 *
 *      ------------------------------------------------------------------------
 */

bool ov_socket_parse_sockaddr_storage(const struct sockaddr_storage *sa_master,
                                      char *ip, size_t ip_len, uint16_t *port) {
    if (!sa_master || !ip || ip_len < INET_ADDRSTRLEN || !port)
        return false;

    /* Each family but AF_INET was read as AF_INET6: the path of a local
     * socket was an IPv6 address made of its characters ("6c61:7564:..")
     * with a port made of two more, and a storage which is not set
     * (AF_UNSPEC, as the remote side of a socket which is not connected)
     * was "::". */

    switch (sa_master->ss_family) {

    case AF_INET: {

        const struct sockaddr_in *sock4 = (const struct sockaddr_in *)sa_master;
        *port = ntohs(sock4->sin_port);

        if (!inet_ntop(AF_INET, &sock4->sin_addr, ip, (socklen_t)ip_len))
            return false;

        return true;
    }

    case AF_INET6: {

        if (ip_len < INET6_ADDRSTRLEN)
            return false;

        const struct sockaddr_in6 *sock6 =
            (const struct sockaddr_in6 *)sa_master;
        *port = ntohs(sock6->sin6_port);

        if (!inet_ntop(AF_INET6, &sock6->sin6_addr, ip, (socklen_t)ip_len))
            return false;

        return true;
    }

    case AF_UNIX: {

        // the path of the socket, there is no port
        const struct sockaddr_un *local = (const struct sockaddr_un *)sa_master;
        size_t length = strnlen(local->sun_path, sizeof(local->sun_path));

        if (length >= ip_len)
            return false;

        memcpy(ip, local->sun_path, length);
        ip[length] = 0;
        *port = 0;

        return true;
    }

    default:
        break;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

ov_socket_data
ov_socket_data_from_sockaddr_storage(const struct sockaddr_storage *sa) {
    ov_socket_data data;
    memset(&data, 0, sizeof(ov_socket_data));

    if (!sa)
        goto error;

    if (!memcpy(&data.sa, sa, sizeof(struct sockaddr_storage)))
        goto error;

    if (!ov_socket_parse_sockaddr_storage(sa, data.host, OV_HOST_NAME_MAX,
                                          &data.port))
        goto error;

    return data;
error:
    memset(&data, 0, sizeof(ov_socket_data));
    return data;
}

/*----------------------------------------------------------------------------*/

bool ov_socket_get_data(int socket, ov_socket_data *local,
                        ov_socket_data *remote) {
    if (socket < 0)
        goto error;

    struct sockaddr_storage sa_local = {0};
    struct sockaddr_storage sa_remote = {0};

    if (!ov_socket_get_sockaddr_storage(socket, &sa_local, &sa_remote, NULL))
        goto error;

    if (local)
        *local = ov_socket_data_from_sockaddr_storage(&sa_local);

    if (remote)
        *remote = ov_socket_data_from_sockaddr_storage(&sa_remote);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_socket_fill_sockaddr_storage(struct sockaddr_storage *sa,
                                     sa_family_t family, const char *ip,
                                     uint16_t port) {
    if (!sa || !ip)
        return false;

    if ((family != AF_INET) && (family != AF_INET6))
        return false;

    if (!memset(sa, 0, sizeof(struct sockaddr_storage)))
        goto error;

    int r;

    struct sockaddr_in *sock4 = NULL;
    struct sockaddr_in6 *sock6 = NULL;

    sa->ss_family = family;

    if (sa->ss_family == AF_INET) {
        sock4 = (struct sockaddr_in *)sa;
        sock4->sin_family = AF_INET;
        sock4->sin_port = htons(port);
        r = inet_pton(AF_INET, ip, &sock4->sin_addr);

    } else if (sa->ss_family == AF_INET6) {
        sock6 = (struct sockaddr_in6 *)sa;
        sock6->sin6_family = AF_INET6;
        sock6->sin6_port = htons(port);
        r = inet_pton(AF_INET6, ip, &sock6->sin6_addr);

    } else {
        goto error;
    }

    if (r == 1)
        return true;

error:
    return false;
}

/*---------------------------------------------------------------------------*/

bool ov_socket_generate_5tuple(char **dest, size_t *dest_len, int socket,
                               const ov_socket_data *remote) {
    bool created = false;

    if (!dest || !remote || !dest_len)
        goto error;

    ov_socket_configuration local;
    memset(&local, 0, sizeof(ov_socket_configuration));

    if (!ov_socket_get_config(socket, &local, NULL, NULL))
        goto error;

    const char *transport = ov_socket_transport_to_string(local.type);
    if (!transport)
        goto error;

    size_t required = strlen(local.host) + strlen(transport) +
                      strlen(remote->host) + 2 + 10 + 1;

    if (*dest) {
        if (*dest_len < required)
            goto error;

    } else {
        *dest = calloc(required + 1, sizeof(char));
        if (!*dest)
            goto error;

        *dest_len = required;
        created = true;
    }

    int written = snprintf(*dest, required, "%s:%i%s%s:%i", local.host,
                           local.port, transport, remote->host, remote->port);
    if ((written < 0) || ((size_t)written >= required))
        goto error;

    return true;

error:
    if (created) {
        free(*dest);
        *dest = NULL;
    }
    return false;
}



bool ov_socket_destination_address_type(const char *host, int *type) {
    struct addrinfo hint, *result = NULL;
    memset(&hint, 0, sizeof(struct addrinfo));

    if (!host || !type)
        goto error;

    int r = 0;

    hint.ai_family = PF_UNSPEC;
    hint.ai_flags = AI_NUMERICHOST;

    r = getaddrinfo(host, NULL, &hint, &result);
    if (r != 0)
        goto error;

    *type = result->ai_family;
    freeaddrinfo(result);
    return true;
error:
    if (result)
        freeaddrinfo(result);
    if (type)
        *type = AF_UNSPEC;
    return false;
}



static bool get_sockaddr(int domain, ov_socket_transport transport,
                         const char *host, int port,
                         struct sockaddr_storage *sockaddr,
                         socklen_t *sockaddr_len) {
    if ((port < 0) || (port > UINT16_MAX)) {
        goto error;
    }

    struct addrinfo hints = {0};
    struct addrinfo *result = NULL;

    char portstring[6 + 1];
    if (1 > snprintf(portstring, sizeof(portstring), "%i", port)) {
        goto error;
    }
    portstring[6] = 0;

    int transport_int = SOCK_DGRAM;

    switch (transport) {
    case UDP:
        transport_int = SOCK_DGRAM;
        break;

    case TCP:
        transport_int = SOCK_STREAM;
        break;

    default:

        ov_log_error("Unsupported transport type");
        goto error;
    };

    hints.ai_family = domain;
    hints.ai_socktype = transport_int;
    // hints.ai_flags = AI_PASSIVE;

    int s = getaddrinfo(host, portstring, &hints, &result);

    if ((s != 0) || !result) {
        if (s != 0)
            ov_log_error("getaddrinfo: %s\n", gai_strerror(s));
        goto error;
    }

    if (result->ai_addrlen > sizeof(struct sockaddr_storage)) {
        freeaddrinfo(result);
        goto error;
    }

    memset(sockaddr, 0, sizeof(struct sockaddr_storage));
    *sockaddr_len = result->ai_addrlen;
    memcpy(sockaddr, result->ai_addr, *sockaddr_len);

    freeaddrinfo(result);
    result = 0;

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_socket_configuration_to_sockaddr(const ov_socket_configuration in,
                                         struct sockaddr_storage *sockaddr,
                                         socklen_t *sockaddr_len) {
    if (0 == sockaddr) {
        ov_log_error("Expected sockaddr_storage, got 0 pointer");
        goto error;
    }

    if (0 == sockaddr_len) {
        ov_log_error("Expected pointer to sockaddr_storage_len, got 0 pointer");
        goto error;
    }

    return get_sockaddr(AF_UNSPEC, in.type, in.host, in.port, sockaddr,
                        sockaddr_len);

error:

    return false;
}

/*----------------------------------------------------------------------------*/

ov_socket_data
ov_socket_configuration_to_socket_data(const ov_socket_configuration in) {
    ov_socket_data out = {0};

    socklen_t len = sizeof(out.sa);

    if (!ov_socket_configuration_to_sockaddr(in, &out.sa, &len))
        goto error;

    if (!ov_socket_parse_sockaddr_storage(&out.sa, out.host, OV_HOST_NAME_MAX,
                                          &out.port))
        goto error;

    return out;
error:
    return (ov_socket_data){0};
}

