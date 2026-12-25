/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)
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
*/
#include "ov_ice_internal.h"

#include "ov_ice_base_internal.h"

/* Retransmission of the requests to STUN and TURN servers (RFC 8489 6.2.1):
 * the first one is repeated after the RTO, which is doubled with each
 * repetition. After the last request the answer is waited for 16 times the
 * initial RTO. */
#define OV_ICE_GATHER_RTO_USECS 500000
#define OV_ICE_GATHER_REQUESTS_MAX 7
#define OV_ICE_GATHER_LAST_WAIT_USECS (16 * OV_ICE_GATHER_RTO_USECS)

/*----------------------------------------------------------------------------*/

static bool interface_permit_ipv4(const struct sockaddr_in *sock) {

    OV_ASSERT(sock);

    if (!sock)
        goto error;

    char host[OV_HOST_NAME_MAX + 1] = {0};

    if (!inet_ntop(AF_INET, &sock->sin_addr, host, OV_HOST_NAME_MAX))
        goto error;
    /*
     *      ignore local IP4 interfaces
     */

    if (0 == strncmp("127", host, 3))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool interface_permit_ipv6(const struct sockaddr_in6 *sock) {

    OV_ASSERT(sock);

    if (!sock)
        goto error;

    char host[OV_HOST_NAME_MAX + 1] = {0};

    if (!inet_ntop(AF_INET6, &sock->sin6_addr, host, OV_HOST_NAME_MAX))
        goto error;

    /*
     *      (1) ignore local / non-unicast IPv6 interfaces (RFC 4291)
     */

    // Multicast (ff00::/8)
    if (0xFF == sock->sin6_addr.s6_addr[0])
        goto error;

    if (0xFE == sock->sin6_addr.s6_addr[0]) {

        // Link-Local IPv6 Unicast Addresses (fe80::/10)
        if (0x80 == (sock->sin6_addr.s6_addr[1] & 0xC0))
            goto error;

        // Site-Local IPv6 Unicast Addresses (fec0::/10)
        if (0xC0 == (sock->sin6_addr.s6_addr[1] & 0xC0))
            goto error;
    }

    bool zero = true;
    for (size_t i = 0; i < 10; i++) {

        if (sock->sin6_addr.s6_addr[i] != 0x00) {
            zero = false;
            break;
        }
    }

    if (zero) {

        // ignore IPv4 compatible
        if ((sock->sin6_addr.s6_addr[10] == 0x00) &&
            (sock->sin6_addr.s6_addr[11] == 0x00))
            goto error;

        // ignore IPv4 mapped
        if ((sock->sin6_addr.s6_addr[10] == 0xFF) &&
            (sock->sin6_addr.s6_addr[11] == 0xFF))
            goto error;

        for (size_t i = 10; i < 15; i++) {

            if (sock->sin6_addr.s6_addr[i] != 0x00) {
                zero = false;
                break;
            }
        }

        if (zero) {

            // loopback address ::1 or unspecified address ::
            if ((0x01 == sock->sin6_addr.s6_addr[15]) ||
                (0x00 == sock->sin6_addr.s6_addr[15]))
                goto error;
        }
    }

    // done:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* the address of an interface of the family AF_INET (AF_INET6) has the size
 * of a sockaddr_in (sockaddr_in6): copied out, no cast of the alignment */

static bool interface_addr_permit_ipv4(const struct sockaddr *sa) {

    struct sockaddr_in sin = {0};
    memcpy(&sin, sa, sizeof(sin));
    return interface_permit_ipv4(&sin);
}

/*----------------------------------------------------------------------------*/

static bool interface_addr_permit_ipv6(const struct sockaddr *sa) {

    struct sockaddr_in6 sin6 = {0};
    memcpy(&sin6, sa, sizeof(sin6));
    return interface_permit_ipv6(&sin6);
}

/*----------------------------------------------------------------------------*/

static int socket_create_range(ov_ice *core, ov_socket_configuration config) {

    if (!core)
        goto error;

    int socket = -1;

    if (0 != core->ports.min) {

        /* The range includes its max: a range of one port is one port.
         * The search starts behind the port taken last (a rotating cursor):
         * from min each time, each socket probed all ports in use before
         * it, and a port freed was taken again at once. */

        uint32_t min = core->ports.min;
        uint32_t max = core->ports.max;

        if (max > UINT16_MAX)
            max = UINT16_MAX;

        if (max < min)
            goto error;

        uint32_t count = max - min + 1;
        uint32_t start = core->ports.next;

        if ((start < min) || (start > max))
            start = min;

        for (uint32_t k = 0; k < count; k++) {

            uint32_t port = min + ((start - min + k) % count);

            config.port = (uint16_t)port;
            socket = ov_socket_create(config, false, NULL);

            if (-1 != socket) {
                core->ports.next = (port < max) ? port + 1 : min;
                return socket;
            }
        }

        goto error;
    }

    config.port = 0;
    socket = ov_socket_create(config, false, NULL);

    return socket;

error:
    return -1;
}

/*----------------------------------------------------------------------------*/

static bool core_gather_autodiscovery(ov_ice *self, ov_ice_stream *stream) {

    ov_ice_base *base = NULL;

    struct ifaddrs *ifaddr, *ifa;

    if (!self || !stream)
        goto error;

    ov_socket_configuration socket_config = {0};
    int socket = -1, n = 0;

    if (getifaddrs(&ifaddr) == -1) {
        goto error;
    }

    for (ifa = ifaddr, n = 0; ifa != NULL; ifa = ifa->ifa_next, n++) {

        if (ifa->ifa_addr == NULL)
            continue;

        socket = -1;
        socket_config = (ov_socket_configuration){0};
        socket_config.type = UDP;

        bool ignore = true;

        switch (ifa->ifa_addr->sa_family) {

        case AF_INET:

            if (interface_addr_permit_ipv4(ifa->ifa_addr)) {

                if (0 == getnameinfo(ifa->ifa_addr, sizeof(struct sockaddr_in),
                                     socket_config.host, OV_HOST_NAME_MAX, NULL,
                                     0, NI_NUMERICHOST)) {

                    ignore = false;
                }
            }

            break;

        case AF_INET6:

            if (interface_addr_permit_ipv6(ifa->ifa_addr)) {

                if (0 == getnameinfo(ifa->ifa_addr, sizeof(struct sockaddr_in6),
                                     socket_config.host, OV_HOST_NAME_MAX, NULL,
                                     0, NI_NUMERICHOST)) {

                    ignore = false;
                }
            }

            break;

        default:
            break;
        }

        if (ignore)
            continue;

        if (0 == socket_config.host[0])
            continue;

        socket = socket_create_range(self, socket_config);

        if (-1 == socket) {

            continue;

        } else {

            base = ov_ice_base_create(stream, socket);

            if (!base) {
                close(socket);
                freeifaddrs(ifaddr);
                goto error;
            }
        }
    }

    freeifaddrs(ifaddr);
    ifaddr = NULL;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

struct container {

    ov_ice *core;
    ov_ice_stream *stream;
};

/*----------------------------------------------------------------------------*/

static bool gather_interface(const void *key, void *value, void *data) {

    if (!key)
        return true;
    UNUSED(value);

    struct container *container = (struct container *)data;

    ov_socket_configuration config = {.type = UDP};
    strncpy(config.host, key, OV_HOST_NAME_MAX - 1);
    config.host[OV_HOST_NAME_MAX - 1] = 0;

    int socket = socket_create_range(container->core, config);
    if (-1 == socket) {

        ov_log_error("failed to gather socket at interface %s in range %i:%i",
                     (const char *)key, container->core->ports.min,
                     container->core->ports.max);

        return true;
    }

    ov_ice_base *base = ov_ice_base_create(container->stream, socket);
    if (!base) {

        close(socket);

        ov_log_error("failed to gather base at interface %s in range %i:%i",
                     (const char *)key, container->core->ports.min,
                     container->core->ports.max);

        return true;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Time left until the gathering of the candidate ends, whatever the number of
 * transactions it needs: the lifetime of a transaction, counted from the start
 * of the gathering. */
static uint64_t gather_time_left(const ov_ice_candidate *candidate) {

    const ov_ice_config *config =
        ov_ice_config_of(candidate->base->stream->session->ice);

    uint64_t lifetime = config->limits.transaction_lifetime_usecs;
    uint64_t elapsed =
        ov_time_get_current_time_usecs() - candidate->gather.started_usecs;

    return (elapsed < lifetime) ? lifetime - elapsed : 0;
}

/*----------------------------------------------------------------------------*/

static bool gather_timeout(uint32_t id, void *userdata);

/*----------------------------------------------------------------------------*/

static bool gather_timer_set(ov_ice_candidate *candidate) {

    ov_event_loop *loop =
        ov_ice_get_event_loop(candidate->base->stream->session->ice);

    uint64_t left = gather_time_left(candidate);
    uint64_t wait = left;

    if (OV_ICE_GATHER_REQUESTS_MAX <= candidate->gather.requests) {
        wait = OV_ICE_GATHER_LAST_WAIT_USECS;
    } else if (0 < candidate->gather.requests) {
        wait = candidate->gather.rto_usecs;
    }

    if (wait > left)
        wait = left;

    if (OV_TIMER_INVALID != candidate->gather.timer)
        loop->timer.unset(loop, candidate->gather.timer, NULL);

    candidate->gather.timer =
        loop->timer.set(loop, wait, candidate, gather_timeout);

    return (OV_TIMER_INVALID != candidate->gather.timer);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_gather_i_request_sent(ov_ice_candidate *candidate) {

    /* The first request of a new transaction */

    if (!candidate || !candidate->base)
        return false;

    candidate->gather.requests = 1;
    candidate->gather.rto_usecs = OV_ICE_GATHER_RTO_USECS;

    return gather_timer_set(candidate);
}

/*----------------------------------------------------------------------------*/

static void gather_failed(ov_ice_candidate *candidate) {

    /* The candidate is dropped by its session, which tells the end of the
     * candidates then (start_nominate) */

    ov_ice_transaction_drop(candidate->base->stream->session->ice, candidate);
    candidate->gathering = OV_ICE_GATHERING_FAILED;
}

/*----------------------------------------------------------------------------*/

static bool gather_resend(ov_ice_candidate *candidate) {

    /* The same request with the same transaction id: whichever is answered,
     * the answer is the one waited for */

    if (OV_ICE_RELAYED == candidate->type)
        return ov_ice_base_i_turn_allocate_resend(candidate->base, candidate);

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t *next = NULL;

    if (!ov_stun_generate_binding_request_plain(
            buffer, OV_UDP_PAYLOAD_OCTETS, &next, candidate->transaction_id,
            NULL, 0, false))
        return false;

    return 0 < ov_ice_base_i_send_to_server(candidate->base, candidate, buffer,
                                            (size_t)(next - buffer));
}

/*----------------------------------------------------------------------------*/

static bool gather_timeout(uint32_t id, void *userdata) {

    UNUSED(id);

    ov_ice_candidate *candidate = ov_ice_candidate_cast(userdata);
    if (!candidate || !candidate->base)
        return false;

    candidate->gather.timer = OV_TIMER_INVALID;

    if (OV_ICE_GATHERING != candidate->gathering)
        return true;

    if ((0 == candidate->gather.requests) ||
        (OV_ICE_GATHER_REQUESTS_MAX <= candidate->gather.requests) ||
        (0 == gather_time_left(candidate))) {

        ov_log_error("ICE %s|%i no answer of server %s:%i",
                     candidate->base->stream->session->uuid,
                     candidate->base->stream->index,
                     candidate->server.socket.host,
                     candidate->server.socket.port);

        gather_failed(candidate);
        return true;
    }

    // a request which cannot be sent is as good as a lost one
    gather_resend(candidate);

    candidate->gather.requests++;
    candidate->gather.rto_usecs *= 2;

    if (!gather_timer_set(candidate))
        gather_failed(candidate);

    return true;
}

/*----------------------------------------------------------------------------*/

static ov_ice_candidate *gather_candidate_create(ov_ice *ice, ov_ice_base *base,
                                                 const ov_ice_server *server,
                                                 ov_ice_candidate_type type) {

    ov_ice_candidate *candidate = ov_ice_candidate_create(base->stream);
    if (!candidate)
        return NULL;

    candidate->base = base;
    candidate->gathering = OV_ICE_GATHERING;
    candidate->gather.started_usecs = ov_time_get_current_time_usecs();
    candidate->server = *server;

    candidate->server.timer.keepalive = OV_TIMER_INVALID;
    candidate->server.limits.keepalive_time_usecs =
        ice->config.limits.stun.keepalive_usecs;

    candidate->type = type;
    candidate->transport = UDP;
    candidate->component_id = 1;
    candidate->rport = base->local.data.port;
    memcpy(candidate->raddr, base->local.data.host, OV_HOST_NAME_MAX);
    ov_ice_candidate_calculate_priority(
        candidate, (uint32_t)ov_ice_get_interfaces(base->stream->session->ice));

    ov_node_push((void **)&base->stream->candidates.local, candidate);
    ov_list_push(base->candidates, candidate);

    return candidate;
}

/*----------------------------------------------------------------------------*/

static bool gather_candidate_start(ov_ice_base *base,
                                   ov_ice_candidate *candidate,
                                   const ov_socket_data *server) {

    /* The address the name of the server was resolved to: what requests
     * are sent to, and what answers are accepted from */

    memset(candidate->server.socket.host, 0, OV_HOST_NAME_MAX);
    snprintf(candidate->server.socket.host, OV_HOST_NAME_MAX, "%s",
             server->host);
    candidate->server.socket.port = server->port;

    if (!ov_ice_session_set_foundation(base->stream->session, candidate))
        return false;

    switch (candidate->server.type) {

    case OV_ICE_STUN_SERVER:

        if (!ov_ice_base_send_stun_binding_request(base, candidate))
            return false;
        break;

    case OV_ICE_TURN_SERVER:

        if (!ov_ice_base_send_turn_allocate_request(base, candidate))
            return false;
        break;

    default:
        ov_log_error("Failure in remote server config (type %d).",
                     (int)candidate->server.type);
        return false;
    }

    return ov_ice_gather_i_request_sent(candidate);
}

/*----------------------------------------------------------------------------*/

/* Address of the server, as reached with the socket type of the base.
 * server_data is left empty if there is nothing to gather at. */
static bool gather_server_address(const ov_ice_base *base,
                                  const ov_ice_server *server,
                                  const char *server_ip, uint16_t server_port,
                                  ov_socket_data *server_data) {

    if (!server_ip || (0 == server_ip[0]) || (0 == server_port))
        return false;

    ov_socket_configuration probe_cfg = server->socket;
    memset(probe_cfg.host, 0, sizeof(probe_cfg.host));
    snprintf(probe_cfg.host, sizeof(probe_cfg.host), "%s", server_ip);
    probe_cfg.port = server_port;

    bool in_progress = false;
    int socket =
        ov_socket_connect_nonblocking_literal(probe_cfg, &in_progress, NULL);
    if ((socket < 0) || in_progress) {
        if (socket >= 0)
            close(socket);
        return true;
    }

    ov_socket_data local = {0};
    ov_socket_data remote = {0};

    if (!ov_socket_get_data(socket, &local, &remote)) {
        close(socket);
        return false;
    }

    close(socket);

    if ((base->local.data.sa.ss_family == local.sa.ss_family) &&
        (0 != remote.host[0]) && (0 != remote.port))
        *server_data = remote;

    return true;
}

/*----------------------------------------------------------------------------*/

static bool base_gather_remote_resolved(ov_ice *ice, ov_ice_base *base,
                                        const ov_ice_server *server,
                                        ov_ice_candidate_type type,
                                        const char *server_ip,
                                        uint16_t server_port) {

    ov_socket_data server_data = {0};

    if (!gather_server_address(base, server, server_ip, server_port,
                               &server_data))
        return false;

    if (0 == server_data.host[0])
        return true;

    /* We found some base with the same socket type as the remote server */

    ov_ice_candidate *candidate =
        gather_candidate_create(ice, base, server, type);
    if (!candidate)
        return false;

    if (!gather_candidate_start(base, candidate, &server_data)) {
        ov_ice_candidate_free(candidate);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* The candidate which waits for the name of its server is the one of the
 * transaction: none is left if the candidate, or its session, is gone. */
typedef struct {
    ov_ice *ice;
    uint8_t transaction_id[13];
} AsyncGatherReq;

static void async_gather_cancel(void *userdata) { free(userdata); }

static void async_gather_done(void *userdata, bool ok,
                              const struct sockaddr_storage *addr,
                              socklen_t addrlen, const char *ip, uint16_t port,
                              ov_socket_error err) {

    UNUSED(addrlen);
    UNUSED(err);

    AsyncGatherReq *req = userdata;
    if (!req)
        return;

    ov_ice *ice = ov_ice_cast(req->ice);
    ov_ice_candidate *candidate =
        ice ? ov_ice_candidate_cast(
                  ov_ice_transaction_get(ice, req->transaction_id))
            : NULL;

    free(req);

    if (!candidate || (OV_ICE_GATHERING != candidate->gathering))
        return;

    ov_ice_base *base = candidate->base;
    ov_socket_data server_data = {0};

    if (!ok || !addr || (base->local.data.sa.ss_family != addr->ss_family) ||
        !gather_server_address(base, &candidate->server, ip,
                               port ? port : candidate->server.socket.port,
                               &server_data) ||
        (0 == server_data.host[0]) ||
        !gather_candidate_start(base, candidate, &server_data))
        gather_failed(candidate);
}

/*----------------------------------------------------------------------------*/

static bool base_gather_remote(ov_ice *ice, ov_ice_base *base,
                               const ov_ice_server *server) {

    if (!ice || !base || !server)
        goto error;

    ov_ice_candidate_type type = OV_ICE_INVALID;

    switch (server->type) {

    case OV_ICE_STUN_SERVER:

        type = OV_ICE_SERVER_REFLEXIVE;

        break;

    case OV_ICE_TURN_SERVER:

        type = OV_ICE_RELAYED;

        if ((0 == server->auth.user[0]) || (0 == server->auth.pass[0])) {

            ov_log_error("No auth data for TURN server, skipping %s",
                         server->socket.host);

            goto done;
        }

        break;

    default:
        ov_log_error("Failure in remote server config (type %d).",
                     (int)server->type);
        goto error;
    }

    if ((0 == server->socket.host[0]) || (0 == server->socket.port))
        goto done;

    /* Fast-path numeric STUN/TURN IP literals without DNS; offload hostnames
     * asynchronously so candidate gathering never blocks the event loop. */
    struct sockaddr_storage sa = {0};
    socklen_t sa_len = 0;
    char server_ip[OV_HOST_NAME_MAX] = {0};

    if (ov_socket_resolve_numeric(server->socket.host, server->socket.port, &sa,
                                  &sa_len, server_ip, sizeof(server_ip))) {
        if (base->local.data.sa.ss_family != sa.ss_family)
            goto done;
        return base_gather_remote_resolved(ice, base, server, type, server_ip,
                                           server->socket.port);
    }

    if (!ice->resolver) {
        ice->resolver = ov_socket_async_create(ice->config.loop, 128, 1);
        if (!ice->resolver)
            goto error;
    }

    /* The candidate is there while the name is resolved: the gathering is
     * not over before */

    ov_ice_candidate *candidate =
        gather_candidate_create(ice, base, server, type);
    if (!candidate)
        goto error;

    AsyncGatherReq *req = calloc(1, sizeof(AsyncGatherReq));

    if (!req ||
        !ov_ice_transaction_create(ice, candidate->transaction_id, 13,
                                   candidate) ||
        !gather_timer_set(candidate)) {
        free(req);
        ov_ice_candidate_free(candidate);
        goto error;
    }

    req->ice = ice;
    memcpy(req->transaction_id, candidate->transaction_id,
           sizeof(req->transaction_id));

    if (!ov_socket_async_resolve(
            ice->resolver, server->socket.host, server->socket.port,
            server->socket.type, base->local.data.sa.ss_family, req,
            async_gather_done, async_gather_cancel)) {
        free(req);
        ov_ice_candidate_free(candidate);
    }

done:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool start_gather_remote_candidates(ov_ice *self,
                                           ov_ice_stream *stream) {

    if (!self || !stream)
        goto error;

    ov_ice_base *base = stream->bases;
    ov_ice_server *server = NULL;

    while (base) {

        server = self->server;
        while (server) {

            base_gather_remote(self, base, server);
            server = ov_node_next(server);
        }

        base = ov_node_next(base);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_gather_candidates(ov_ice *self, ov_ice_stream *stream) {

    bool local_gathering = false;

    if (!self || !stream)
        goto error;

    if (self->autodiscovery) {

        local_gathering = core_gather_autodiscovery(self, stream);

    } else {

        struct container container = (struct container){

            .core = self, .stream = stream};

        local_gathering =
            ov_dict_for_each(self->interfaces, &container, gather_interface);
    }

    /* An interface without socket is skipped, but if there are interfaces
     * to gather at and none of them gave a base, gathering failed: there
     * is nothing to offer, and nothing to check with. (Without any
     * interface and without autodiscovery nothing was asked for.) */

    bool asked = self->autodiscovery ||
                 (self->interfaces && (0 < ov_dict_count(self->interfaces)));

    if (local_gathering && asked && !stream->bases) {

        ov_log_error("ICE gathering failed: no local socket could be opened");
        local_gathering = false;
    }

    if (local_gathering) {

        start_gather_remote_candidates(self, stream);
    }

    return local_gathering;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

static int interfaces_count(const ov_ice *core) {

    OV_ASSERT(core);
    if (!core)
        goto error;

    struct ifaddrs *ifaddr, *ifa;

    if (getifaddrs(&ifaddr) == -1) {
        ov_log_error("getifaddrs failed");
        goto error;
    }

    char hostname[OV_HOST_NAME_MAX + 1] = {0};
    int counter = 0;
    int n = 0;

    for (ifa = ifaddr, n = 0; ifa != NULL; ifa = ifa->ifa_next, n++) {

        if (ifa->ifa_addr == NULL)
            continue;

        memset(hostname, 0, OV_HOST_NAME_MAX);

        switch (ifa->ifa_addr->sa_family) {

        case AF_INET:

            if (!interface_addr_permit_ipv4(ifa->ifa_addr))
                continue;

            if (0 != getnameinfo(ifa->ifa_addr, sizeof(struct sockaddr_in),
                                 hostname, OV_HOST_NAME_MAX, NULL, 0,
                                 NI_NUMERICHOST)) {
                continue;
            }

            counter++;
            break;

        case AF_INET6:

            if (!interface_addr_permit_ipv6(ifa->ifa_addr))
                continue;

            if (0 != getnameinfo(ifa->ifa_addr, sizeof(struct sockaddr_in6),
                                 hostname, OV_HOST_NAME_MAX, NULL, 0,
                                 NI_NUMERICHOST)) {
                continue;
            }

            counter++;
            break;

        default:
            break;
        }
    }

    freeifaddrs(ifaddr);
    return counter;

error:
    return 0;
}

/*----------------------------------------------------------------------------*/

int ov_ice_get_interfaces(const ov_ice *self) {

    if (!self)
        goto error;

    if (self->autodiscovery)
        return interfaces_count(self);

    return (int)ov_dict_count(self->interfaces);

error:
    return 0;
}

/*----------------------------------------------------------------------------*/

