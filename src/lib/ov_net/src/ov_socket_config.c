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
        @file           ov_socket_config.c
        @author         Michael Beer
        @author         Markus Toepfer

        @date           2018-12-14

        @ingroup        ov_socket

        @brief          Socket transport strings, JSON serialization, logging and configuration lists.

        ------------------------------------------------------------------------
*/
#include <sys/stat.h>
#include "../include/ov_socket.h"

#include <arpa/inet.h>
#include <math.h>
#include <errno.h>
#include <ov_arch/ov_arch_compile.h>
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

#define OV_SOCKET_TYPE_STRING_LOWER_TCP "tcp"
#define OV_SOCKET_TYPE_STRING_LOWER_UDP "udp"
#define OV_SOCKET_TYPE_STRING_LOWER_TLS "tls"
#define OV_SOCKET_TYPE_STRING_LOWER_DTLS "dtls"
#define OV_SOCKET_TYPE_STRING_LOWER_LOCAL "local"

/*---------------------------------------------------------------------------*/

const char *ov_socket_transport_to_string(ov_socket_transport type) {
    switch (type) {
    case TCP:
        return OV_SOCKET_TYPE_STRING_TCP;

    case UDP:
        return OV_SOCKET_TYPE_STRING_UDP;

    case TLS:
        return OV_SOCKET_TYPE_STRING_TLS;

    case DTLS:
        return OV_SOCKET_TYPE_STRING_DTLS;

    case LOCAL:
        return OV_SOCKET_TYPE_STRING_LOCAL;

    default:
        return NULL;
    }

    return NULL;
}

/*---------------------------------------------------------------------------*/

const char *ov_socket_transport_to_string_lower(ov_socket_transport type) {
    switch (type) {
    case TCP:
        return OV_SOCKET_TYPE_STRING_LOWER_TCP;

    case UDP:
        return OV_SOCKET_TYPE_STRING_LOWER_UDP;

    case TLS:
        return OV_SOCKET_TYPE_STRING_LOWER_TLS;

    case DTLS:
        return OV_SOCKET_TYPE_STRING_LOWER_DTLS;

    case LOCAL:
        return OV_SOCKET_TYPE_STRING_LOWER_LOCAL;

    default:
        return NULL;
    }

    return NULL;
}

/*---------------------------------------------------------------------------*/

ov_socket_transport ov_socket_transport_from_string(const char *string) {
    if (!string)
        goto error;

    /* The name of a transport, not a start of one: the length of the
     * string given was compared, "" and "t" were TCP and "U" was UDP. */

    for (ov_socket_transport i = NETWORK_TRANSPORT_TYPE_ERROR + 1;
         i < NETWORK_TRANSPORT_TYPE_OOB; i++) {
        if (0 == strcasecmp(ov_socket_transport_to_string(i), string))
            return i;
    }

error:
    return NETWORK_TRANSPORT_TYPE_ERROR;
}

/*---------------------------------------------------------------------------*/

ov_socket_transport ov_socket_transport_parse_string(const char *string,
                                                     size_t length) {
    if (!string)
        goto error;

    if (0 == strncasecmp(OV_SOCKET_TYPE_STRING_TCP, string, length))
        if (length == strlen(OV_SOCKET_TYPE_STRING_TCP))
            return TCP;

    if (0 == strncasecmp(OV_SOCKET_TYPE_STRING_UDP, string, length))
        if (length == strlen(OV_SOCKET_TYPE_STRING_UDP))
            return UDP;

    if (0 == strncasecmp(OV_SOCKET_TYPE_STRING_TLS, string, length))
        if (length == strlen(OV_SOCKET_TYPE_STRING_TLS))
            return TLS;

    if (0 == strncasecmp(OV_SOCKET_TYPE_STRING_DTLS, string, length))
        if (length == strlen(OV_SOCKET_TYPE_STRING_DTLS))
            return DTLS;

    if (0 == strncasecmp(OV_SOCKET_TYPE_STRING_LOCAL, string, length))
        if (length == strlen(OV_SOCKET_TYPE_STRING_LOCAL))
            return LOCAL;

error:
    return NETWORK_TRANSPORT_TYPE_ERROR;
}

/*---------------------------------------------------------------------------*/

ov_socket_configuration ov_socket_configuration_from_value(
    const ov_value *object, const ov_socket_configuration default_values) {
    if (!ov_value_is_object(object))
        goto error;

    ov_socket_configuration config = default_values;

    ov_value *value =
        ov_value_object_get((ov_value *)object, OV_KEY_SOCKET_TYPE);

    if (value) {
        ov_socket_transport transport =
            ov_socket_transport_from_string(ov_value_get_string(value));

        if (transport == NETWORK_TRANSPORT_TYPE_ERROR)
            goto error;

        config.type = transport;
    }

    value = ov_value_object_get((ov_value *)object, OV_KEY_SOCKET_HOST);

    if (value) {
        const char *content = ov_value_get_string(value);
        if (!content)
            goto error;

        /* A name which does not fit is no host: it was copied without
         * terminator, and read as a string later. */
        size_t len = strlen(content);
        if (len >= OV_HOST_NAME_MAX)
            goto error;

        memcpy(config.host, content, len + 1);
    }

    value = ov_value_object_get((ov_value *)object, OV_KEY_SOCKET_PORT);

    if (value) {
        if (!ov_value_is_number(value))
            goto error;

        double port = ov_value_get_number(value);
        if (!isfinite(port) || port < 0 || port > UINT16_MAX)
            goto error;

        if (port != floor(port))
            goto error;

        config.port = (uint16_t)port;
    }

    return config;
error:
    // none at all is no error, a broken one cannot be told from it otherwise
    if (object && !ov_value_is_null(object))
        ov_log_error("socket config broken (type, host or port) - ignored");
    return default_values;
}

/*----------------------------------------------------------------------------*/

bool ov_socket_configuration_to_value(const ov_socket_configuration config,
                                     ov_value **destination) {
    bool created = false;
    ov_value *value = NULL;
    if (!destination)
        goto error;

    if (!*destination) {
        *destination = ov_value_object();
        if (!*destination)
            goto error;

        created = true;
    }

    ov_value *object = ov_value_cast(*destination);
    if (!ov_value_clear(object))
        goto error;

    if (config.host[0]) {
        value = ov_value_string(config.host);
        if (0 == value)
            goto error;

    } else {
        value = ov_value_null();
    }

    if (!value)
        goto error;

    if (!ov_value_object_set(object, OV_KEY_SOCKET_HOST, value))
        goto error;
    value = NULL;

    value = ov_value_number(config.port);

    if (0 == value)
        goto error;

    if (!ov_value_object_set(object, OV_KEY_SOCKET_PORT, value))
        goto error;
    value = NULL;

    const char *type = ov_socket_transport_to_string(config.type);
    if (!type)
        goto error;

    value = ov_value_string(type);
    if (0 == value)
        goto error;

    if (!ov_value_object_set(object, OV_KEY_SOCKET_TYPE, value))
        goto error;
    value = NULL;

    return true;
error:
    ov_value_free(value);
    if (created)
        *destination = ov_value_free(*destination);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_socket_configuration_equals(ov_socket_configuration cfg1,
                                    ov_socket_configuration cfg2) {
    if (cfg1.port != cfg2.port)
        return false;

    if (cfg1.type != cfg2.type)
        return false;

    if (0 != strncmp(cfg1.host, cfg2.host, OV_HOST_NAME_MAX))
        return false;

    return true;
}

/*------------------------------------------------------------------*/

ov_value *ov_socket_data_to_value(const ov_socket_data *data) {
    ov_value *out = NULL;
    ov_value *val = NULL;

    if (!data)
        goto error;

    out = ov_value_object();
    if (!out)
        goto error;

    if (0 == data->host[0]) {
        val = ov_value_null();
    } else {
        val = ov_value_string(data->host);
    }
    if (!ov_value_object_set(out, OV_KEY_HOST, val))
        goto error;

    val = ov_value_number(data->port);
    if (!ov_value_object_set(out, OV_KEY_PORT, val))
        goto error;

    return out;
error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*------------------------------------------------------------------*/

ov_socket_data ov_socket_data_from_value(const ov_value *value) {
    ov_socket_data data;
    memset(&data, 0, sizeof(ov_socket_data));
    if (!value)
        goto error;

    const char *host =
        ov_value_get_string(ov_value_object_get(value, OV_KEY_HOST));

    if (host) {

        // not terminated if the name does not fit
        size_t len = strlen(host);
        if (len >= OV_HOST_NAME_MAX)
            goto error;

        memcpy(data.host, host, len + 1);
    }

    const ov_value *port_value = ov_value_object_get(value, OV_KEY_PORT);

    if (port_value) {

        /* The number was cast to 16 bit whatever it was (which is
         * undefined out of the range): 70000 was port 4464. */

        double port = ov_value_get_number(port_value);

        if (!ov_value_is_number(port_value) || !(port >= 0) ||
            (port > UINT16_MAX) || (port != floor(port)))
            goto error;

        data.port = (uint16_t)port;
    }

    return data;
error:
    memset(&data, 0, sizeof(ov_socket_data));
    return data;
}

/*----------------------------------------------------------------------------*/

bool ov_socket_data_to_string(char *target, size_t target_max_len_bytes,
                              ov_socket_data const *sd) {
    if ((0 == target) || (0 == target_max_len_bytes)) {
        goto error;
    }

    char const *host = 0;
    uint16_t port = 0;

    if (0 == sd) {
        strncpy(target, "INVALID_SOCKET", target_max_len_bytes);

    } else {
        host = sd->host;
        port = sd->port;

        if (0 == host[0]) {
            host = "UNKNOWN_HOST";
        }

        snprintf(target, target_max_len_bytes, "%s:%" PRIu16, host, port);
    }

    target[target_max_len_bytes - 1] = 0;

    return true;

error:

    return false;
}

/*------------------------------------------------------------------*/

bool ov_socket_log_error_with_config(ov_socket_configuration config,
                                     ov_socket_error err) {
    char errbuf[128] = {0};
    return ov_log_error("Failed to open socket\n"
                        "HOST:PORT|TYPE %s:%i|%s\n"
                        "errno          %i|%s\n"
                        "gaierror       %i|%s\n",
                        config.host, config.port,
                        ov_socket_transport_to_string(config.type), err.err,
                        ov_arch_strerror(err.err, errbuf, sizeof(errbuf)),
                        err.gai, gai_strerror(err.gai));
}

/*---------------------------------------------------------------------------*/

bool ov_socket_log(int socket, const char *message, ...) {
    if (socket < 0)
        return false;

    struct sockaddr_storage remote_sa = {0};
    struct sockaddr_storage local_sa = {0};

    char local_ip[OV_HOST_NAME_MAX] = {0};
    char remote_ip[OV_HOST_NAME_MAX] = {0};

    uint16_t local_port = 0;
    uint16_t remote_port = 0;

    char msg[OV_SOCKET_MSG_MAX] = {0};

    if (message) {
        va_list args;
        va_start(args, message);
        vsnprintf(msg, OV_SOCKET_MSG_MAX, message, args);
        va_end(args);
    }

    // get local SA
    if (ov_socket_get_sockaddr_storage(socket, &local_sa, &remote_sa, NULL)) {
        // parse debug logging data
        switch (local_sa.ss_family) {
        case AF_INET:
        case AF_INET6:

            if (!ov_socket_parse_sockaddr_storage(
                    &local_sa, local_ip, OV_HOST_NAME_MAX, &local_port)) {
                ov_log_error("Failed to parse data "
                             "from socket fd %i",
                             socket);
                return false;
            }

            // no remote side if the socket is not connected
            if ((AF_UNSPEC != remote_sa.ss_family) &&
                !ov_socket_parse_sockaddr_storage(
                    &remote_sa, remote_ip, OV_HOST_NAME_MAX, &remote_port)) {
                ov_log_error("Failed to parse data "
                             "from socket fd %i",
                             socket);
                return false;
            }

            break;

        case AF_UNIX:

            break;

        default:
            ov_log_error("Family %i not supported", local_sa.ss_family);
            break;
        }

        if (local_ip[0] != 0) {
            ov_log_debug("socket fd %i | "
                         "LOCAL %s:%i REMOTE %s:%i | %s",
                         socket, local_ip, local_port, remote_ip, remote_port,
                         msg);

        } else if (AF_UNIX == local_sa.ss_family) {
            const struct sockaddr_un *un = (const struct sockaddr_un *)&local_sa;
            ov_log_debug("socket fd %i | "
                         "PATH %.*s | %s",
                         socket, (int)sizeof(un->sun_path), un->sun_path, msg);
        } else {
            ov_log_debug("socket fd %i | family %i | %s", socket,
                         (int)local_sa.ss_family, msg);
        }

    } else {
        ov_log_debug("socket fd %i | %s", socket, msg);
    }

    return true;
}

/*---------------------------------------------------------------------------*/

static void *socket_configuration_free(void *data) {
    if (data)
        free(data);
    return NULL;
}

/*---------------------------------------------------------------------------*/

static bool socket_configuration_clear(void *data) {
    if (!data)
        return false;

    memset(data, 0, sizeof(ov_socket_configuration));
    return true;
}

/*---------------------------------------------------------------------------*/

static void *socket_configuration_copy(void **dest, const void *src) {
    bool created = false;

    if (!dest || !src)
        goto error;

    if (!*dest) {
        *dest = calloc(1, sizeof(ov_socket_configuration));
        if (!*dest)
            goto error;

        created = true;
    }

    if (!memcpy(*dest, src, sizeof(ov_socket_configuration)))
        goto error;

    return *dest;
error:
    if (created) {
        free(*dest);
        *dest = NULL;
    }
    return NULL;
}

/*---------------------------------------------------------------------------*/

static bool socket_configuration_dump(FILE *stream, const void *data) {
    if (!stream || !data)
        return false;

    ov_socket_configuration *config = (ov_socket_configuration *)data;

    if (!fprintf(stream, "HOST:PORT | type %s:%i | %i", config->host,
                 config->port, config->type))
        return false;

    return true;
}

/*---------------------------------------------------------------------------*/

ov_list *ov_socket_configuration_list(void) {
    ov_list *list = ov_list_create((ov_list_config){

        .item.free = socket_configuration_free,
        .item.clear = socket_configuration_clear,
        .item.copy = socket_configuration_copy,
        .item.dump = socket_configuration_dump});

    return list;
}



ov_value *ov_socket_state_to_value(ov_socket_state ss) {
    ov_value *peer = 0;
    ov_value *local = 0;
    ov_socket_configuration_to_value(ss.peer, &peer);
    ov_socket_configuration_to_value(ss.local, &local);

    ov_value *state = ov_value_object();
    ov_value *conn = NULL;

    if (!ov_ptr_valid(peer, "Cannot turn socket state to JSON") ||
        !ov_ptr_valid(local, "Cannot turn socket state to JSON"))
        goto error;

    if (!ov_value_object_set(state, OV_KEY_LOCAL, local))
        goto error;
    local = NULL;

    if (!ov_value_object_set(state, OV_KEY_PEER, peer))
        goto error;
    peer = NULL;

    conn = ov_value_bool(ss.connected);
    if (!ov_value_object_set(state, OV_KEY_CONNECTION, conn))
        goto error;
    conn = NULL;

    return state;

error:
    ov_value_free(peer);
    ov_value_free(local);
    ov_value_free(conn);

    ov_value *connected = ov_value_false();
    if (!ov_value_object_set(state, OV_KEY_CONNECTION, connected))
        connected = ov_value_free(connected);

    return state;
}

/*----------------------------------------------------------------------------*/
