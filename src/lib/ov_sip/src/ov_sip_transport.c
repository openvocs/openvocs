/***
        ------------------------------------------------------------------------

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
        @file           ov_sip_transport.c
        @author         Markus Töpfer

        @date           2026-12-10

        Transport layer of SIP (RFC 3261 section 18, RFC 3581, the keep
        alive answer of RFC 5626 3.5.1) over UDP, TCP and TLS.

        UDP is a socket of its own at the event loop, TCP and TLS are
        connections of an ov_io. Each connection which received something,
        or which was opened to send something, has a stream here: it is
        found by its socket and connection id (the socket alone is used
        again by the next connection) and by the address of its peer.

        ------------------------------------------------------------------------
*/
#include "../include/ov_sip_transport.h"
#include "../include/ov_sip_io_buffer.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#include <ov_base/ov_buffer.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_utils.h>
#include <ov_net/ov_socket_async.h>

#include "ov_sip_timer_internal.h"

#define OV_SIP_TRANSPORT_MAGIC_BYTE 0x5354

/* Biggest datagram which is received, and biggest payload UDP over IPv4 is
 * able to carry */
#define IMPL_UDP_MAX_RECV 65535
#define IMPL_UDP_MAX_SEND 65507

/* Datagrams read per event of the socket, whatever else is waiting at the
 * loop gets its turn in between */
#define IMPL_UDP_BURST 16

/* What is kept for a connection which is not open yet, and how many of
 * them are opened at once */
#define IMPL_QUEUE_MAX_BYTES (1024 * 1024)
#define IMPL_PENDING_MAX 64

/* Lookups of names: the names which a peer has chosen (Contact,
 * Record-Route) go to a resolver of their own with IMPL_LOOKUP_PEER_MAX
 * slots and its own worker, the names of the application (and the sent-by
 * of a response) to another one with IMPL_PENDING_MAX slots: a worker does
 * one lookup after the other, slow names of a peer would delay each
 * lookup of the application queued behind them. A lookup which is not
 * done after IMPL_LOOKUP_TIMEOUT_USEC is answered as failed, its slot
 * stays taken until the resolver returns it. This is checked each
 * IMPL_LOOKUP_TICK_USEC.
 *
 * A worker of a resolver gets one lookup at a time, the others wait in
 * the list of the transport: freeing a resolver waits for the lookup its worker is
 * doing (it cannot be interrupted), the next one it had in its queue was
 * started by the other worker while the loop waited for the first one, and
 * waited for afterwards. With one each, both are waited for at the same
 * time: one stall at most. A lookup which is given up before it is handed
 * on is never handed on, its slot is free at once.
 *
 * A peer chooses its names, and how long their lookup takes (a name
 * server of its own which does not answer). With one worker one such
 * name held each other name of a peer until the worker was done with it,
 * the waiting ones failed after IMPL_LOOKUP_TIMEOUT_USEC. So the resolver
 * of peers has IMPL_LOOKUP_PEER_WORKERS workers and is given at most one
 * of them each:
 *
 * - one lookup is handed on as long as none it has runs shorter than
 *   IMPL_LOOKUP_SLOW_USEC: names which are answered fast go one after the
 *   other as before, one which takes longer steps aside for the next one
 *   (until all workers are stuck);
 * - a name which a worker is resolving is not handed on again, the
 *   lookups of that name wait for its result and get it (coalescing): a
 *   repeated slow name takes one worker, not all;
 * - a name whose lookup failed after it ran IMPL_LOOKUP_SLOW_USEC or more
 *   (or which was not done by the deadline) fails at once for
 *   IMPL_LOOKUP_NEGATIVE_USEC (negative cache of IMPL_LOOKUP_NEGATIVE_MAX
 *   names): it does not take a worker again.
 *
 * Freeing the resolver waits 50 ms at most for the lookups its workers are
 * doing, a worker still busy then is detached (ov_socket_async_free). */
#define IMPL_LOOKUP_PEER_MAX (IMPL_PENDING_MAX / 2)
#define IMPL_LOOKUP_TIMEOUT_USEC (10ULL * 1000 * 1000)
#define IMPL_LOOKUP_TICK_USEC (100ULL * 1000)
#define IMPL_LOOKUP_PEER_WORKERS 4
#define IMPL_LOOKUP_SLOW_USEC (2ULL * 1000 * 1000)
#define IMPL_LOOKUP_NEGATIVE_USEC (30ULL * 1000 * 1000)
#define IMPL_LOOKUP_NEGATIVE_MAX 16

/* Monotonic clock of the negative cache, to be replaced by a test */
#ifndef IMPL_NOW_USEC
#define IMPL_NOW_USEC ov_time_get_current_time_usecs
#endif

/* The functions which hand a name to a resolver and free a resolver, to
 * be replaced by a test */
#ifndef IMPL_ASYNC_RESOLVE
#define IMPL_ASYNC_RESOLVE ov_socket_async_resolve
#endif

#ifndef IMPL_ASYNC_FREE
#define IMPL_ASYNC_FREE ov_socket_async_free
#endif

/* Time a connection has to be opened, the io tries in the background for
 * a connection which is not opened at once and does not tell a failure */
#define IMPL_CONNECT_TIMEOUT_USEC (10ULL * 1000 * 1000)

/* Keep alive answers per input of a connection */
#define IMPL_PONGS_MAX 8

/* Stateless answers (400, 505) to one UDP source within
 * IMPL_REJECT_WINDOW_USEC at most. The source of a datagram may be forged:
 * the answers are not to flood it. IMPL_REJECT_SOURCES are counted at a time,
 * a source which finds no free slot gets no answer. */
#define IMPL_REJECT_MAX 10
#define IMPL_REJECT_WINDOW_USEC (1000ULL * 1000)
#define IMPL_REJECT_SOURCES 16

#define IMPL_PORT_SIP 5060
#define IMPL_PORT_SIPS 5061

/*----------------------------------------------------------------------------*/

typedef struct {

    int socket;
    int family;

    /* bound to any address: no address to compare a sent-by with */
    bool wildcard;

    char host[OV_HOST_NAME_MAX];
    uint16_t port;

} Local;

/*----------------------------------------------------------------------------*/

typedef struct Stream Stream;

struct Stream {

    Stream *next;
    ov_sip_transport *transport;

    ov_sip_transport_type type;

    /* the peer: numeric address and port */
    char host[OV_HOST_NAME_MAX];
    uint16_t port;

    /* TLS: the name the certificate of the peer was verified for, empty if
     * there is none (the connection was accepted, or opened without) */
    char domain[OV_HOST_NAME_MAX];

    /* -1 and 0 as long as the connection is not opened */
    int socket;
    uint64_t id;

    /* open: what is sent is sent at once */
    bool connected;

    /* what is to be sent once the connection is open */
    ov_buffer *queue;
    uint32_t timer;

    /* Framing of the input: bytes of a message which is not complete yet
     * (0: the next byte is the first of a message or of an empty line),
     * and how much of CRLF CRLF was received between messages. */
    size_t partial;
    uint8_t crlf;
};

/*----------------------------------------------------------------------------*/

/* Input of a stream which is processed right now */
struct rx {

    int socket;
    uint64_t id;

    const uint8_t *data;
    size_t length;

    /* where the message which is parsed now starts within data, negative
     * if it started within some input before */
    int64_t start;

    /* next byte to look at between messages */
    size_t offset;

    size_t pongs;
    bool error;
};

/*----------------------------------------------------------------------------*/

struct ov_sip_transport {

    uint16_t magic_byte;

    ov_sip_transport_config config;
    ov_sip_message_config message;

    /* Callbacks of the loop and the io which are running. The transport
     * may be freed by a callback of its user: freed is set, everything is
     * closed, and the memory is released when the last one returned. */
    uint32_t depth;
    bool freed;

    /* the io was freed before the transport */
    bool io_gone;

    Local udp;
    Local tcp;
    Local tls;

    uint8_t *datagram;

    ov_sip_io_buffer *io_buffer;

    Stream *streams;
    size_t pending;

    /* names of the application, names chosen by a peer */
    ov_socket_async *resolver;
    ov_socket_async *resolver_peer;

    /* Lookups which are not answered or which a resolver still has.
     * A resolver may give up a lookup in its worker thread, so the list
     * and the counters are guarded by the lock. Everything else of a
     * lookup, and each of its callbacks, belongs to the thread of the
     * loop. */
    struct {

        pthread_mutex_t lock;
        struct lookup *list;

        /* slots which are taken: of the resolver of the application, of
         * the resolver of peers */
        size_t held;
        size_t held_peer;

        /* lookups a resolver has (of the application: 1 at most, of
         * peers: IMPL_LOOKUP_PEER_WORKERS at most) */
        size_t busy;
        size_t busy_peer;

        uint32_t timer;
        bool timer_failed;
        uint64_t timeout_usec;
        uint64_t tick_usec;
        uint64_t slow_usec;

        /* names of peers which fail at once until (IMPL_NOW_USEC) */
        struct {
            char host[OV_HOST_NAME_MAX];
            int family;
            uint64_t until_usec;
        } negative[IMPL_LOOKUP_NEGATIVE_MAX];

    } lookup;

    uint64_t connect_timeout_usec;

    /* UDP sources which got a stateless answer within the window */
    struct {
        char host[OV_HOST_NAME_MAX];
        uint64_t since_usec;
        size_t count;
    } reject[IMPL_REJECT_SOURCES];

    struct rx *rx;

    ov_sip_timer timer;
};

/*
 *      ------------------------------------------------------------------------
 *
 *      ADDRESSES
 *
 *      ------------------------------------------------------------------------
 */

static uint16_t default_port(ov_sip_transport_type type) {

    return (OV_SIP_TRANSPORT_TLS == type) ? IMPL_PORT_SIPS : IMPL_PORT_SIP;
}

/*----------------------------------------------------------------------------*/

/* A numeric address as socket address, no lookup of any kind */
static bool address_parse(const char *host, uint16_t port,
                          struct sockaddr_storage *sa) {

    if (!host || !sa)
        return false;

    memset(sa, 0, sizeof(*sa));

    struct sockaddr_in *in4 = (struct sockaddr_in *)sa;
    struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)sa;

    if (1 == inet_pton(AF_INET, host, &in4->sin_addr)) {

        in4->sin_family = AF_INET;
        in4->sin_port = htons(port);
#ifdef __APPLE__
        in4->sin_len = sizeof(struct sockaddr_in);
#endif
        return true;
    }

    memset(sa, 0, sizeof(*sa));

    if (1 == inet_pton(AF_INET6, host, &in6->sin6_addr)) {

        in6->sin6_family = AF_INET6;
        in6->sin6_port = htons(port);
#ifdef __APPLE__
        in6->sin6_len = sizeof(struct sockaddr_in6);
#endif
        return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* Address and port of a socket address. An IPv4 address which is mapped to
 * IPv6 (socket for both) is the IPv4 address. */
static bool address_to_string(const struct sockaddr_storage *sa, char *host,
                              size_t size, uint16_t *port) {

    if (!sa || !host || (size < INET6_ADDRSTRLEN))
        return false;

    host[0] = 0;

    switch (sa->ss_family) {

    case AF_INET: {

        const struct sockaddr_in *in4 = (const struct sockaddr_in *)sa;

        if (!inet_ntop(AF_INET, &in4->sin_addr, host, (socklen_t)size))
            return false;

        if (port)
            *port = ntohs(in4->sin_port);

        return true;
    }

    case AF_INET6: {

        const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)sa;

        if (IN6_IS_ADDR_V4MAPPED(&in6->sin6_addr)) {

            struct in_addr in4 = {0};
            memcpy(&in4, &in6->sin6_addr.s6_addr[12], sizeof(in4));

            if (!inet_ntop(AF_INET, &in4, host, (socklen_t)size))
                return false;

        } else if (!inet_ntop(AF_INET6, &in6->sin6_addr, host,
                              (socklen_t)size)) {

            return false;
        }

        if (port)
            *port = ntohs(in6->sin6_port);

        return true;
    }

    default:
        return false;
    }
}

/*----------------------------------------------------------------------------*/

/* One way to write a numeric address, false if host is none */
static bool host_normalize(const char *host, char *out, size_t size) {

    struct sockaddr_storage sa = {0};

    return address_parse(host, 0, &sa) &&
           address_to_string(&sa, out, size, NULL);
}

/*----------------------------------------------------------------------------*/

static bool address_is_multicast(const struct sockaddr_storage *sa);
static bool address_is_unspecified(const struct sockaddr_storage *sa);

/* The address of a host: a numeric one as it is, a name is looked up
 * (blocking) and its first allowed address taken. Multicast and unspecified
 * addresses are rejected for both numeric hosts and DNS results.
 *
 * @param family    AF_INET or AF_INET6: the first address of that family
 *                  if there is one (the family a socket is able to send
 *                  to), AF_UNSPEC: the first address */
static bool host_resolve(const char *host, ov_sip_transport_type type,
                         int family, char *out, size_t size) {

    if (!host || (0 == host[0]) || !out)
        return false;

    struct sockaddr_storage numeric = {0};
    if (address_parse(host, 0, &numeric)) {
        if (address_is_multicast(&numeric) || address_is_unspecified(&numeric))
            return false;
        return address_to_string(&numeric, out, size, NULL);
    }

    struct addrinfo hints = {0};
    struct addrinfo *result = NULL;

    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype =
        (OV_SIP_TRANSPORT_UDP == type) ? SOCK_DGRAM : SOCK_STREAM;

    if ((0 != getaddrinfo(host, NULL, &hints, &result)) || !result)
        return false;

    const struct addrinfo *first_allowed = NULL;
    const struct addrinfo *use = NULL;

    for (const struct addrinfo *item = result; item; item = item->ai_next) {

        if (!item->ai_addr ||
            (item->ai_addrlen > sizeof(struct sockaddr_storage)))
            continue;

        struct sockaddr_storage sa = {0};
        memcpy(&sa, item->ai_addr, item->ai_addrlen);

        if (address_is_multicast(&sa) || address_is_unspecified(&sa))
            continue;

        if (!first_allowed)
            first_allowed = item;

        if ((AF_UNSPEC == family) || (item->ai_family == family)) {
            use = item;
            break;
        }
    }

    if (!use)
        use = first_allowed;

    bool ok = false;

    if (use && use->ai_addr &&
        (use->ai_addrlen <= sizeof(struct sockaddr_storage))) {

        struct sockaddr_storage sa = {0};
        memcpy(&sa, use->ai_addr, use->ai_addrlen);

        ok = address_to_string(&sa, out, size, NULL);
    }

    freeaddrinfo(result);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool pointer_to_string(ov_memory_pointer ptr, char *out, size_t size) {

    if (!ptr.start || (0 == ptr.length) || !out || (ptr.length >= size))
        return false;

    if (memchr(ptr.start, 0, ptr.length))
        return false;

    memcpy(out, ptr.start, ptr.length);
    out[ptr.length] = 0;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Whether host (of a sent-by) is the numeric address */
static bool pointer_is_address(ov_memory_pointer host, const char *address) {

    char string[INET6_ADDRSTRLEN] = {0};
    char normalized[INET6_ADDRSTRLEN] = {0};
    char other[INET6_ADDRSTRLEN] = {0};

    if (!address || !pointer_to_string(host, string, sizeof(string)))
        return false;

    if (!host_normalize(string, normalized, sizeof(normalized)) ||
        !host_normalize(address, other, sizeof(other)))
        return false;

    return 0 == strcmp(normalized, other);
}

/*----------------------------------------------------------------------------*/

static bool local_init(Local *local, int socket) {

    struct sockaddr_storage sa = {0};
    socklen_t len = sizeof(sa);

    if (!local || (socket < 0))
        return false;

    if (0 != getsockname(socket, (struct sockaddr *)&sa, &len))
        return false;

    if (!address_to_string(&sa, local->host, sizeof(local->host),
                           &local->port))
        return false;

    local->family = sa.ss_family;
    local->socket = socket;

    local->wildcard = (0 == strcmp(local->host, "0.0.0.0")) ||
                      (0 == strcmp(local->host, "::"));

    return true;
}

/*----------------------------------------------------------------------------*/

static const Local *local_get(const ov_sip_transport *self,
                              ov_sip_transport_type type) {

    if (!self || self->freed)
        return NULL;

    const Local *local = NULL;

    switch (type) {

    case OV_SIP_TRANSPORT_UDP:
        local = &self->udp;
        break;

    case OV_SIP_TRANSPORT_TCP:
        local = &self->tcp;
        break;

    case OV_SIP_TRANSPORT_TLS:
        local = &self->tls;
        break;

    default:
        return NULL;
    }

    if (local->socket < 0)
        return NULL;

    if ((OV_SIP_TRANSPORT_UDP != type) &&
        (self->io_gone || !self->config.io))
        return NULL;

    return local;
}

/* The family of the addresses a name is to be resolved to: the one the
 * socket of UDP is able to send to, any for a connection. */
static int resolve_family(const ov_sip_transport *self,
                          ov_sip_transport_type type) {

    if ((OV_SIP_TRANSPORT_UDP == type) && (self->udp.socket >= 0))
        return self->udp.family;

    return AF_UNSPEC;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      LIFETIME
 *
 *      ------------------------------------------------------------------------
 */

static void enter(ov_sip_transport *self) { self->depth++; }

/*----------------------------------------------------------------------------*/

static void release(ov_sip_transport *self) {

    self->io_buffer = ov_sip_io_buffer_free(self->io_buffer);
    self->datagram = ov_data_pointer_free(self->datagram);

    /* A resolver which could not be freed (its worker could not be
     * stopped) may still hand back a lookup, in its worker or in the
     * loop, and that uses the lock and the transport: both are kept
     * (leaked) rather than used after they were freed. */

    if (self->resolver || self->resolver_peer) {
        ov_log_error("SIP transport: resolver could not be stopped - "
                     "transport not freed");
        self->magic_byte = 0;
        return;
    }

    pthread_mutex_destroy(&self->lookup.lock);
    self->magic_byte = 0;
    free(self);
}

/*----------------------------------------------------------------------------*/

static void lookup_timer(ov_sip_transport *self);

/* To be called by whatever called enter, self MUST NOT be used afterwards */
static void leave(ov_sip_transport *self) {

    if (!self->freed) {

        ov_sip_timer_restore(&self->timer);

        if (self->lookup.timer_failed)
            lookup_timer(self);
    }

    if (self->depth > 0)
        self->depth--;

    if ((0 == self->depth) && self->freed)
        release(self);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      STREAMS
 *
 *      ------------------------------------------------------------------------
 */

static ov_sip_peer stream_peer(const Stream *stream) {

    ov_sip_peer peer = {
        .transport = stream->type,
        .port = stream->port,
        .socket = (stream->socket < 0) ? 0 : stream->socket,
        .connection = stream->id,
    };

    snprintf(peer.host, sizeof(peer.host), "%s", stream->host);
    return peer;
}

/*----------------------------------------------------------------------------*/

static Stream *stream_find_socket(const ov_sip_transport *self, int socket) {

    if (socket < 0)
        return NULL;

    for (Stream *stream = self->streams; stream; stream = stream->next) {

        if (stream->socket == socket)
            return stream;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

static Stream *stream_find(const ov_sip_transport *self, int socket,
                           uint64_t id) {

    if (0 == id)
        return NULL;

    Stream *stream = stream_find_socket(self, socket);

    if (!stream || (stream->id != id))
        return NULL;

    return stream;
}

/*----------------------------------------------------------------------------*/

/* A stream to a peer, an open one before one which is being opened.
 * @param unopened only one which has no socket yet */
static Stream *stream_find_peer(const ov_sip_transport *self,
                                ov_sip_transport_type type, const char *host,
                                uint16_t port, bool unopened) {

    Stream *found = NULL;

    for (Stream *stream = self->streams; stream; stream = stream->next) {

        if ((stream->type != type) || (stream->port != port) ||
            (0 != strcmp(stream->host, host)))
            continue;

        if (unopened) {

            if (stream->socket < 0)
                return stream;

            continue;
        }

        if (stream->connected)
            return stream;

        if (!found)
            found = stream;
    }

    return found;
}

/*----------------------------------------------------------------------------*/

/* A stream over which something may be sent to a peer with that name: several
 * names may have the same address (a hosting provider), a connection verified
 * for one of them is none to the other. */
static Stream *stream_find_named(const ov_sip_transport *self,
                                 ov_sip_transport_type type, const char *host,
                                 uint16_t port, const char *domain,
                                 bool *other_pending) {

    Stream *found = NULL;
    *other_pending = false;

    if ((OV_SIP_TRANSPORT_TLS != type) || !domain || (0 == domain[0]) ||
        (0 != self->config.ssl.domain[0]))
        return stream_find_peer(self, type, host, port, false);

    for (Stream *stream = self->streams; stream; stream = stream->next) {

        if ((stream->type != type) || (stream->port != port) ||
            (0 != strcmp(stream->host, host)))
            continue;

        if (0 != strcasecmp(stream->domain, domain)) {

            if (stream->socket < 0)
                *other_pending = true;

            continue;
        }

        if (stream->connected)
            return stream;

        if (!found)
            found = stream;
    }

    return found;
}

/*----------------------------------------------------------------------------*/

static Stream *stream_create(ov_sip_transport *self,
                             ov_sip_transport_type type, const char *host,
                             uint16_t port) {

    Stream *stream = calloc(1, sizeof(Stream));
    if (!stream)
        return NULL;

    stream->transport = self;
    stream->type = type;
    stream->port = port;
    stream->socket = -1;
    stream->timer = OV_TIMER_INVALID;

    snprintf(stream->host, sizeof(stream->host), "%s", host);

    stream->next = self->streams;
    self->streams = stream;

    return stream;
}

/*----------------------------------------------------------------------------*/

/* Forget a stream. Its connection is NOT closed and nobody is told. */
static void stream_free(ov_sip_transport *self, Stream *stream) {

    if (!self || !stream)
        return;

    for (Stream **ptr = &self->streams; *ptr; ptr = &(*ptr)->next) {

        if (*ptr == stream) {
            *ptr = stream->next;
            break;
        }
    }

    if (OV_TIMER_INVALID != stream->timer) {
        ov_event_loop_timer_unset(self->config.loop, stream->timer, NULL);
        stream->timer = OV_TIMER_INVALID;
    }

    if (!stream->connected && (self->pending > 0))
        self->pending--;

    /* The next connection with this socket would start with what is left
     * of this one */

    if (stream->socket >= 0)
        ov_sip_io_buffer_drop(self->io_buffer, stream->socket);

    stream->queue = ov_buffer_free(stream->queue);
    free(stream);
}

/*----------------------------------------------------------------------------*/

/* Forget a stream and tell the user that its connection is gone */
static void stream_closed(ov_sip_transport *self, Stream *stream) {

    ov_sip_peer peer = stream_peer(stream);

    stream_free(self, stream);

    if (!self->freed && self->config.callbacks.closed)
        self->config.callbacks.closed(self->config.callbacks.userdata, &peer);
}

/*----------------------------------------------------------------------------*/

/* Mark the packets of a socket with the DSCP of the configuration (IPv4:
 * IP_TOS, IPv6: IPV6_TCLASS). Nothing to do for 0. */
static bool socket_mark(const ov_sip_transport *self, int socket) {

    const uint8_t dscp = self->config.dscp;

    if (0 == dscp)
        return true;

    struct sockaddr_storage sa = {0};
    socklen_t len = sizeof(sa);

    if ((socket < 0) ||
        (0 != getsockname(socket, (struct sockaddr *)&sa, &len)))
        return false;

    int value = dscp << 2;

    switch (sa.ss_family) {

    case AF_INET:
        return 0 ==
               setsockopt(socket, IPPROTO_IP, IP_TOS, &value, sizeof(value));

    case AF_INET6:

        if (0 != setsockopt(socket, IPPROTO_IPV6, IPV6_TCLASS, &value,
                            sizeof(value)))
            return false;

        // (IPv4 mapped to a socket of IPv6: marked as IPv4, if it may)
        (void)setsockopt(socket, IPPROTO_IP, IP_TOS, &value, sizeof(value));
        return true;

    default:
        return false;
    }
}

/*----------------------------------------------------------------------------*/

static void socket_mark_or_log(const ov_sip_transport *self, int socket) {

    if (!socket_mark(self, socket))
        ov_log_warning("SIP transport: socket %i not marked with DSCP %u",
                       socket, (unsigned)self->config.dscp);
}

/*----------------------------------------------------------------------------*/

/* The stream of a connection the io accepted, at its first input */
static Stream *stream_accepted(ov_sip_transport *self,
                               ov_sip_transport_type type, int socket,
                               uint64_t id) {

    struct sockaddr_storage sa = {0};
    socklen_t len = sizeof(sa);

    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;

    if (0 != getpeername(socket, (struct sockaddr *)&sa, &len))
        return NULL;

    if (!address_to_string(&sa, host, sizeof(host), &port))
        return NULL;

    Stream *stream = stream_create(self, type, host, port);
    if (!stream)
        return NULL;

    stream->socket = socket;
    stream->id = id;
    stream->connected = true;

    socket_mark_or_log(self, socket);
    return stream;
}

/*----------------------------------------------------------------------------*/

static bool stream_connect_timeout(uint32_t timer, void *data) {

    Stream *stream = (Stream *)data;

    if (!stream || !stream->transport || (stream->timer != timer))
        return false;

    ov_sip_transport *self = stream->transport;

    stream->timer = OV_TIMER_INVALID;

    ov_log_debug("SIP %s connection to %s:%i not opened in time",
                 ov_sip_transport_type_to_string(stream->type), stream->host,
                 stream->port);

    enter(self);
    stream_closed(self, stream);
    leave(self);

    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      SENDING
 *
 *      ------------------------------------------------------------------------
 */

static bool udp_send(ov_sip_transport *self, const char *host, uint16_t port,
                     const uint8_t *data, size_t length) {

    struct sockaddr_storage sa = {0};

    if (!self || (self->udp.socket < 0) || !data || (0 == length) ||
        (0 == port))
        return false;

    if (length > IMPL_UDP_MAX_SEND)
        return false;

    if (!address_parse(host, port, &sa))
        return false;

    socklen_t len = sizeof(struct sockaddr_in);

    if (AF_INET6 == sa.ss_family) {

        len = sizeof(struct sockaddr_in6);

    } else if (AF_INET6 == self->udp.family) {

        /* IPv4 over a socket of IPv6: as mapped address */

        struct sockaddr_in in4 = {0};
        memcpy(&in4, &sa, sizeof(in4));

        struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&sa;
        memset(&sa, 0, sizeof(sa));

        in6->sin6_family = AF_INET6;
        in6->sin6_port = in4.sin_port;
        in6->sin6_addr.s6_addr[10] = 0xff;
        in6->sin6_addr.s6_addr[11] = 0xff;
        memcpy(&in6->sin6_addr.s6_addr[12], &in4.sin_addr, 4);
#ifdef __APPLE__
        in6->sin6_len = sizeof(struct sockaddr_in6);
#endif
        len = sizeof(struct sockaddr_in6);
    }

    if (sa.ss_family != self->udp.family)
        return false;

    ssize_t bytes = sendto(self->udp.socket, data, length, 0,
                           (const struct sockaddr *)&sa, len);

    if ((bytes < 0) && (EINTR == errno))
        bytes = sendto(self->udp.socket, data, length, 0,
                       (const struct sockaddr *)&sa, len);

    if (bytes != (ssize_t)length) {

        ov_log_debug("SIP UDP failed to send %zu bytes to %s:%i", length,
                     host, port);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool cb_io_tcp(void *userdata, int socket, const char *domain,
                      const ov_memory_pointer data);
static bool cb_io_tls(void *userdata, int socket, const char *domain,
                      const ov_memory_pointer data);
static void cb_close(void *userdata, int socket);
static void cb_connected_tcp(void *userdata, int socket);
static void cb_connected_tls(void *userdata, int socket);

/*----------------------------------------------------------------------------*/

static ov_io_socket_config io_socket_config(ov_sip_transport *self,
                                            ov_sip_transport_type type,
                                            const char *host, uint16_t port,
                                            const char *domain) {

    bool tls = (OV_SIP_TRANSPORT_TLS == type);

    ov_io_socket_config config = {

        .auto_reconnect = false,
        .socket.type = tls ? TLS : TCP,
        .socket.port = port,
        .callbacks.userdata = self,
        .callbacks.io = tls ? cb_io_tls : cb_io_tcp,
        .callbacks.close = cb_close,
        .callbacks.connected = tls ? cb_connected_tls : cb_connected_tcp,
    };

    snprintf(config.socket.host, sizeof(config.socket.host), "%s", host);

    if (tls) {
        config.ssl = self->config.ssl;
        if ((0 == config.ssl.domain[0]) && domain && (0 != domain[0]))
            snprintf(config.ssl.domain, sizeof(config.ssl.domain), "%s",
                     domain);
    }

    return config;
}

/*----------------------------------------------------------------------------*/

/* Open a connection to a peer. Nothing is called back from within. */
static Stream *stream_open(ov_sip_transport *self, ov_sip_transport_type type,
                           const char *host, uint16_t port,
                           const char *domain) {

    if (self->pending >= IMPL_PENDING_MAX) {

        ov_log_error("SIP transport: %zu connections are being opened, no "
                     "connection to %s:%i",
                     self->pending, host, port);
        return NULL;
    }

    Stream *stream = stream_create(self, type, host, port);
    if (!stream)
        return NULL;

    if (domain)
        snprintf(stream->domain, sizeof(stream->domain), "%s", domain);

    self->pending++;

    int socket = ov_io_open_connection(
        self->config.io, io_socket_config(self, type, host, port, domain));

    if (socket >= 0) {

        /* Connected, the connected callback is to come. */

        stream->socket = socket;
        stream->id = ov_io_get_connection_id(self->config.io, socket);

        if (0 == stream->id)
            goto error;

        socket_mark_or_log(self, socket);
        return stream;
    }

    /* The io tries once more in the background, and does not tell if that
     * fails. */

    stream->timer = ov_sip_timer_set(&self->timer, self->connect_timeout_usec,
                                     stream, stream_connect_timeout);

    if (OV_TIMER_INVALID == stream->timer)
        goto error;

    return stream;

error:
    stream_free(self, stream);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* Send over the connection to a peer: an open one, or one which is opened
 * for it.
 *
 * @param host          numeric address, normalized
 * @param socket, id    connection to prefer (if open), 0 for none
 * @param out           (optional) set to the connection used */
static bool stream_send(ov_sip_transport *self, ov_sip_transport_type type,
                        const char *host, uint16_t port, const char *domain,
                        int socket, uint64_t id, const uint8_t *data,
                        size_t length, ov_sip_peer *out) {

    if (!local_get(self, type) || !data || (0 == length) || (0 == port))
        return false;

    Stream *stream = stream_find(self, socket, id);

    if (stream && (stream->type != type))
        stream = NULL;

    bool other_pending = false;

    if (!stream)
        stream =
            stream_find_named(self, type, host, port, domain, &other_pending);

    if (stream && (stream->socket >= 0) &&
        (ov_io_get_connection_id(self->config.io, stream->socket) !=
         stream->id)) {

        /* Closed without a word (not to happen) */

        stream_free(self, stream);
        stream =
            stream_find_named(self, type, host, port, domain, &other_pending);

        if (stream && (stream->socket >= 0) &&
            (ov_io_get_connection_id(self->config.io, stream->socket) !=
             stream->id))
            return false;
    }

    if (!stream && other_pending) {

        /* Once it is open a connection of the io is found by its address
         * only: it was not known which of the names it is for */

        ov_log_info("SIP transport: another connection to %s:%i is being "
                    "opened, none for %s",
                    host, port, domain);
        return false;
    }

    if (!stream)
        stream = stream_open(self, type, host, port, domain);

    if (!stream)
        return false;

    if (stream->connected) {

        if (!ov_io_send(self->config.io, stream->socket,
                        (ov_memory_pointer){.start = data, .length = length}))
            return false;

    } else {

        size_t queued = stream->queue ? stream->queue->length : 0;

        if ((length > IMPL_QUEUE_MAX_BYTES) ||
            (queued > IMPL_QUEUE_MAX_BYTES - length))
            return false;

        if (!stream->queue)
            stream->queue = ov_buffer_create(length);

        if (!stream->queue ||
            !ov_buffer_push(stream->queue, (void *)data, length))
            return false;
    }

    if (out) {
        out->socket = (stream->socket < 0) ? 0 : stream->socket;
        out->connection = stream->id;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Send to where something was received from: the answers of the transport
 * itself. */
static bool source_send(ov_sip_transport *self, const ov_sip_peer *source,
                        const uint8_t *data, size_t length) {

    if (OV_SIP_TRANSPORT_UDP == source->transport)
        return udp_send(self, source->host, source->port, data, length);

    Stream *stream = stream_find(self, source->socket, source->connection);

    if (!stream || !stream->connected || self->io_gone)
        return false;

    return ov_io_send(self->config.io, stream->socket,
                      (ov_memory_pointer){.start = data, .length = length});
}

/*
 *      ------------------------------------------------------------------------
 *
 *      RECEIVING
 *
 *      ------------------------------------------------------------------------
 */

static bool is_lws(uint8_t c) {

    return (' ' == c) || ('\t' == c) || ('\r' == c) || ('\n' == c);
}

/*----------------------------------------------------------------------------*/

/* The semicolon a parameter of a header value starts with */
static const uint8_t *param_start(const uint8_t *begin, const uint8_t *name) {

    if (!begin || !name)
        return NULL;

    while (name > begin) {

        name--;

        if (';' == *name)
            return name;

        if (!is_lws(*name))
            return NULL;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

struct writer {

    uint8_t *start;
    size_t size;
    size_t used;
};

/*----------------------------------------------------------------------------*/

static bool writer_add(struct writer *writer, const void *data,
                       size_t length) {

    if (!data || (length > writer->size - writer->used))
        return false;

    memcpy(writer->start + writer->used, data, length);
    writer->used += length;
    return true;
}

/*----------------------------------------------------------------------------*/

/*
 *      The topmost Via of a request as the responses are to be routed
 *      (RFC 3261 18.2.1, RFC 3581 4):
 *
 *      "received" with the address of the source, if sent-by is a name or
 *      some other address, and always with "rport", which gets the port
 *      of the source.
 *
 *      A "received" the request came with is never kept, and neither a
 *      port within "rport": the responses were sent to wherever the
 *      sender of the request wants them.
 *
 *      Everything else of the message stays as it was received.
 *
 *      @returns msg if there is nothing to change, a new message (msg is
 *      freed) otherwise, NULL on error (msg is freed)
 */
static ov_sip_message *request_set_received(ov_sip_message *msg,
                                            const ov_sip_peer *source) {

    uint8_t *bytes = NULL;
    uint8_t *value = NULL;

    ov_sip_value_iterator iter = {0};
    ov_memory_pointer item = {0};
    ov_sip_via via = {0};

    if (!msg || !msg->buffer || !msg->buffer->start || !source)
        goto error;

    if (!ov_sip_message_value_next(msg, OV_SIP_VIA, &iter, &item) ||
        !ov_sip_via_parse(item, &via))
        goto error;

    const uint8_t *begin = msg->buffer->start;
    const uint8_t *end = msg->buffer->start + msg->buffer->length;

    if (!item.start || (item.start < begin) || (item.length > (size_t)(end - item.start)))
        goto error;

    bool rport = (NULL != ov_sip_params_get(&via.params, "rport"));
    bool had_received = (NULL != ov_sip_params_get(&via.params, "received"));
    bool received = rport || !pointer_is_address(via.host, source->host);

    if (!received && !had_received)
        return msg;

    /* The new value of the Via */

    struct writer writer = {.size = item.length + OV_HOST_NAME_MAX + 64};

    value = calloc(1, writer.size);
    if (!value)
        goto error;

    writer.start = value;

    const uint8_t *item_end = item.start + item.length;
    const uint8_t *next = item_end;

    if (via.params.count > 0) {

        next = param_start(item.start, via.params.item[0].name.start);
        if (!next)
            goto error;
    }

    if (!writer_add(&writer, item.start, (size_t)(next - item.start)))
        goto error;

    for (size_t i = 0; i < via.params.count; i++) {

        const uint8_t *start = next;

        next = item_end;

        if (i + 1 < via.params.count) {

            next = param_start(start + 1, via.params.item[i + 1].name.start);
            if (!next)
                goto error;
        }

        if (ov_sip_pointer_equals_nocase(via.params.item[i].name,
                                         "received"))
            continue;

        if (ov_sip_pointer_equals_nocase(via.params.item[i].name, "rport")) {

            char string[32] = {0};

            int len = snprintf(string, sizeof(string), ";rport=%u",
                               (unsigned)source->port);

            if ((len < 1) || !writer_add(&writer, string, (size_t)len))
                goto error;

            continue;
        }

        if (!writer_add(&writer, start, (size_t)(next - start)))
            goto error;
    }

    if (received) {

        if (!writer_add(&writer, ";received=", 10) ||
            !writer_add(&writer, source->host, strlen(source->host)))
            goto error;
    }

    /* The message with the new value in place of the old one */

    size_t head = (size_t)(item.start - begin);
    size_t tail = (size_t)(end - item_end);
    size_t total = head + writer.used + tail;

    bytes = calloc(1, total + 1);
    if (!bytes)
        goto error;

    memcpy(bytes, begin, head);
    memcpy(bytes + head, writer.start, writer.used);
    memcpy(bytes + head + writer.used, item_end, tail);

    /* What was a valid message stays one with the parameters added */

    ov_sip_message_config config = msg->config;
    config.buffer.max_size += writer.used;
    config.header.max_bytes_line += writer.used;

    ov_sip_message *out = ov_sip_parse_datagram(bytes, total, config);

    if (out && !ov_sip_message_validate(out, NULL))
        out = ov_sip_message_free(out);

    free(bytes);
    free(value);
    ov_sip_message_free(msg);
    return out;

error:
    free(bytes);
    free(value);
    ov_sip_message_free(msg);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* Whether the sent-by of a Via is the one of this transport (18.1.2) */
static bool via_is_own(const ov_sip_transport *self,
                       ov_sip_transport_type type, const ov_sip_via *via) {

    const Local *local = local_get(self, type);

    if (!local || !via)
        return false;

    uint16_t port = via->port ? via->port : default_port(type);

    if (port != local->port)
        return false;

    const char *public_host = self->config.public_host;

    if (0 != public_host[0]) {

        /* an IPv6 address may be configured with or without brackets */

        ov_memory_pointer name = ov_sip_pointer_from_string(public_host);

        if ((name.length > 2) && ('[' == name.start[0]) &&
            (']' == name.start[name.length - 1])) {
            name.start++;
            name.length -= 2;
        }

        if (ov_sip_pointer_match_nocase(via->host, name))
            return true;

        char string[OV_HOST_NAME_MAX] = {0};

        if (pointer_to_string(name, string, sizeof(string)) &&
            pointer_is_address(via->host, string))
            return true;
    }

    if (local->wildcard) {

        /* Bound to any address, and nothing configured to tell which one
         * the peers know: there is no address to compare with. */

        return (0 == public_host[0]);
    }

    return pointer_is_address(via->host, local->host);
}

/*----------------------------------------------------------------------------*/

/* Whether a UDP source may get one more stateless answer now: it got less
 * than IMPL_REJECT_MAX within its window, or there is a slot for it */
static bool reject_allowed(ov_sip_transport *self, const char *host) {

    const uint64_t now = IMPL_NOW_USEC();
    size_t free_slot = IMPL_REJECT_SOURCES;

    for (size_t i = 0; i < IMPL_REJECT_SOURCES; i++) {

        bool current = (0 != self->reject[i].host[0]) &&
                       (now >= self->reject[i].since_usec) &&
                       (now - self->reject[i].since_usec <
                        IMPL_REJECT_WINDOW_USEC);

        if (current && (0 == strcmp(self->reject[i].host, host))) {

            if (self->reject[i].count >= IMPL_REJECT_MAX)
                return false;

            self->reject[i].count++;
            return true;
        }

        if (!current && (IMPL_REJECT_SOURCES == free_slot))
            free_slot = i;
    }

    if (IMPL_REJECT_SOURCES == free_slot)
        return false;

    snprintf(self->reject[free_slot].host, OV_HOST_NAME_MAX, "%s", host);
    self->reject[free_slot].since_usec = now;
    self->reject[free_slot].count = 1;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Answer a request which is no valid SIP, without state (RFC 3261 8.2.2) */
static void request_reject(ov_sip_transport *self, const ov_sip_message *msg,
                           uint16_t code, const ov_sip_peer *source) {

    /* An ACK is never answered */

    if (ov_sip_pointer_equals(msg->request.method, OV_SIP_METHOD_ACK))
        return;

    if ((400 != code) && (505 != code))
        code = 400;

    ov_sip_message *response =
        ov_sip_message_create_response(msg, code, NULL, NULL);

    if (!response)
        return;

    response = ov_sip_message_finish(response, NULL, (ov_memory_pointer){0});

    if (!response || !response->buffer)
        goto done;

    /* To where the request came from, whatever its Via tells */

    if ((OV_SIP_TRANSPORT_UDP == source->transport) &&
        !reject_allowed(self, source->host)) {

        ov_log_debug("SIP: no %u to %s, too many answers to it", code,
                     source->host);
        goto done;
    }

    source_send(self, source, response->buffer->start,
                response->buffer->length);

done:
    ov_sip_message_free(response);
}

/*----------------------------------------------------------------------------*/

/* Something which was parsed as message arrived. The user is called: the
 * transport may be freed and the connection closed afterwards. */
static void process_message(ov_sip_transport *self, ov_sip_message *msg,
                            const ov_sip_peer *source) {

    uint16_t code = 0;

    if (!self || !msg || !source || self->freed)
        goto drop;

    bool response = ov_sip_message_is_response(msg);

    if (!ov_sip_message_validate(msg, &code)) {

        ov_log_debug("SIP %s from %s:%i is not valid - dropped",
                     response ? "response" : "request", source->host,
                     source->port);

        if (!response)
            request_reject(self, msg, code, source);

        goto drop;
    }

    if (response) {

        ov_sip_via via = {0};

        if (!ov_sip_message_get_via(msg, &via) ||
            !via_is_own(self, source->transport, &via)) {

            ov_log_debug("SIP response from %s:%i with a Via of someone "
                         "else - dropped",
                         source->host, source->port);
            goto drop;
        }

    } else {

        msg = request_set_received(msg, source);

        if (!msg) {

            ov_log_debug("SIP request from %s:%i: failed to set received "
                         "- dropped",
                         source->host, source->port);
            return;
        }
    }

    self->config.callbacks.message(self->config.callbacks.userdata, msg,
                                   source);
    return;

drop:
    ov_sip_message_free(msg);
}

/*----------------------------------------------------------------------------*/

static bool cb_udp(int socket, uint8_t events, void *userdata) {

    ov_sip_transport *self = ov_sip_transport_cast(userdata);

    if (!self || self->freed || (socket != self->udp.socket) ||
        !self->datagram)
        return false;

    if (!(events & OV_EVENT_IO_IN))
        return true;

    enter(self);

    for (size_t i = 0; i < IMPL_UDP_BURST; i++) {

        struct sockaddr_storage sa = {0};
        socklen_t len = sizeof(sa);

        ssize_t bytes = recvfrom(socket, self->datagram, IMPL_UDP_MAX_RECV, 0,
                                 (struct sockaddr *)&sa, &len);

        if (bytes < 0) {

            if (EINTR == errno)
                continue;

            break;
        }

        if (0 == bytes)
            continue;

        ov_sip_peer source = {.transport = OV_SIP_TRANSPORT_UDP};

        if (!address_to_string(&sa, source.host, sizeof(source.host),
                               &source.port))
            continue;

        ov_sip_message *msg = ov_sip_parse_datagram(
            self->datagram, (size_t)bytes, self->message);

        if (!msg) {

            ov_log_debug("SIP UDP %zi bytes from %s:%i are no SIP message "
                         "- dropped",
                         bytes, source.host, source.port);
            continue;
        }

        process_message(self, msg, &source);

        if (self->freed || (socket != self->udp.socket))
            break;
    }

    leave(self);
    return true;
}

/*----------------------------------------------------------------------------*/

/* Between messages of a stream: empty lines are skipped, each CRLF CRLF
 * is a keep alive ping which is answered with CRLF (RFC 5626 3.5.1).
 *
 * @returns false if there is something which is neither */
static bool rx_boundary(ov_sip_transport *self, Stream *stream,
                        struct rx *rx) {

    bool ok = true;

    while (rx->offset < rx->length) {

        uint8_t c = rx->data[rx->offset];

        if (stream->crlf & 0x01) {

            if ('\n' != c) {
                ok = false;
                break;
            }

            stream->crlf++;
            rx->offset++;

            if (stream->crlf < 4)
                continue;

            stream->crlf = 0;

            if (rx->pongs < IMPL_PONGS_MAX) {

                rx->pongs++;

                ov_io_send(self->config.io, stream->socket,
                           (ov_memory_pointer){
                               .start = (const uint8_t *)"\r\n", .length = 2});
            }

            continue;
        }

        if ('\r' != c) {

            /* first byte of a message */
            stream->crlf = 0;
            break;
        }

        stream->crlf++;
        rx->offset++;
    }

    rx->start = (int64_t)rx->offset;
    return ok;
}

/*----------------------------------------------------------------------------*/

/* A message of the input which is pushed to the io buffer right now */
static void cb_stream_message(void *userdata, int socket,
                              ov_sip_message *msg) {

    ov_sip_transport *self = ov_sip_transport_cast(userdata);
    struct rx *rx = self ? self->rx : NULL;

    if (!self || self->freed || !rx || (rx->socket != socket) || rx->error ||
        !msg || !msg->buffer)
        goto drop;

    Stream *stream = stream_find(self, socket, rx->id);
    if (!stream)
        goto drop;

    /* RFC 3261 §18.3: Content-Length is mandatory on stream transports */
    if (!ov_sip_message_header(msg, OV_SIP_CONTENT_LENGTH))
        goto error;

    /* Where the message ends within the input is where the bytes between
     * the messages start. */

    int64_t end = rx->start + (int64_t)msg->buffer->length;

    if ((end <= 0) || (end > (int64_t)rx->length))
        goto error;

    rx->offset = (size_t)end;

    if (!rx_boundary(self, stream, rx)) {
        rx->error = true;
        // the rest of the input is not parsed (the connection is closed)
        ov_sip_io_buffer_drop(self->io_buffer, socket);
    }

    ov_sip_peer source = stream_peer(stream);

    // stream may be gone from here on
    process_message(self, msg, &source);
    return;

error:
    /* The framing of the stream is lost: the connection is closed, the rest
     * of the input is not parsed */
    rx->error = true;
    ov_sip_io_buffer_drop(self->io_buffer, socket);

drop:
    ov_sip_message_free(msg);
}

/*----------------------------------------------------------------------------*/

static void stream_input(ov_sip_transport *self, ov_sip_transport_type type,
                         int socket, const ov_memory_pointer data) {

    if (self->freed || self->io_gone || !data.start || (0 == data.length))
        return;

    const uint64_t id = ov_io_get_connection_id(self->config.io, socket);
    if (0 == id)
        return;

    Stream *stream = stream_find_socket(self, socket);

    if (stream && (stream->id != id)) {

        /* of a connection which was closed without a word (not to happen) */
        stream_free(self, stream);
        stream = NULL;
    }

    if (!stream) {

        // no stream without a socket for what was left of an old one
        ov_sip_io_buffer_drop(self->io_buffer, socket);
        stream = stream_accepted(self, type, socket, id);
    }

    if (!stream) {
        ov_io_close(self->config.io, socket);
        return;
    }

    struct rx rx = {
        .socket = socket,
        .id = id,
        .data = data.start,
        .length = data.length,
    };

    struct rx *outer = self->rx;
    self->rx = &rx;

    bool ok = true;

    if (0 == stream->partial) {

        /* Empty lines and keep alives are not given to the io buffer */

        ok = rx_boundary(self, stream, &rx);

        rx.data += rx.offset;
        rx.length -= rx.offset;
        rx.offset = 0;
        rx.start = 0;

    } else {

        rx.start = -(int64_t)stream->partial;
    }

    if (ok && (rx.length > 0))
        ok = ov_sip_io_buffer_push(
            self->io_buffer, socket,
            (ov_memory_pointer){.start = rx.data, .length = rx.length});

    self->rx = outer;

    /* The callbacks of the messages may have closed the connection, or
     * freed the transport. */

    if (self->freed || self->io_gone)
        return;

    stream = stream_find(self, socket, id);
    if (!stream)
        return;

    if (!ok || rx.error) {

        ov_log_debug("SIP %s input from %s:%i is no SIP - closing",
                     ov_sip_transport_type_to_string(stream->type),
                     stream->host, stream->port);

        // tells the user over the close callback
        ov_io_close(self->config.io, socket);
        return;
    }

    if (rx.start >= (int64_t)rx.length) {

        /* Nothing of a message is left. The io buffer may hold the CR of
         * an empty line which is not complete, which is counted here. */

        stream->partial = 0;
        ov_sip_io_buffer_drop(self->io_buffer, socket);

    } else {

        stream->partial = (size_t)((int64_t)rx.length - rx.start);
    }
}

/*----------------------------------------------------------------------------*/

static bool cb_io_tcp(void *userdata, int socket, const char *domain,
                      const ov_memory_pointer data) {

    UNUSED(domain);

    ov_sip_transport *self = ov_sip_transport_cast(userdata);
    if (!self)
        return false;

    enter(self);
    stream_input(self, OV_SIP_TRANSPORT_TCP, socket, data);
    leave(self);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool cb_io_tls(void *userdata, int socket, const char *domain,
                      const ov_memory_pointer data) {

    UNUSED(domain);

    ov_sip_transport *self = ov_sip_transport_cast(userdata);
    if (!self)
        return false;

    enter(self);
    stream_input(self, OV_SIP_TRANSPORT_TLS, socket, data);
    leave(self);

    return true;
}

/*----------------------------------------------------------------------------*/

static void cb_close(void *userdata, int socket) {

    ov_sip_transport *self = ov_sip_transport_cast(userdata);
    if (!self)
        return;

    enter(self);

    if (socket == self->tcp.socket)
        self->tcp.socket = -1;

    if (socket == self->tls.socket)
        self->tls.socket = -1;

    ov_sip_io_buffer_drop(self->io_buffer, socket);

    Stream *stream = stream_find_socket(self, socket);

    if (stream)
        stream_closed(self, stream);

    leave(self);
}

/*----------------------------------------------------------------------------*/

static void connected(ov_sip_transport *self, ov_sip_transport_type type,
                      int socket) {

    if (self->freed || self->io_gone)
        return;

    const uint64_t id = ov_io_get_connection_id(self->config.io, socket);

    Stream *stream = stream_find_socket(self, socket);

    if (stream && (stream->id != id)) {
        stream_free(self, stream);
        stream = NULL;
    }

    if (!stream && (0 != id)) {

        /* Opened by the io in the background: the stream which waits for
         * a connection to this peer. */

        struct sockaddr_storage sa = {0};
        socklen_t len = sizeof(sa);

        char host[OV_HOST_NAME_MAX] = {0};
        uint16_t port = 0;

        if ((0 == getpeername(socket, (struct sockaddr *)&sa, &len)) &&
            address_to_string(&sa, host, sizeof(host), &port))
            stream = stream_find_peer(self, type, host, port, true);

        if (stream) {

            stream->socket = socket;
            stream->id = id;

            // nothing of an old connection for the new one
            ov_sip_io_buffer_drop(self->io_buffer, socket);
            socket_mark_or_log(self, socket);
        }
    }

    if (!stream || (0 == id)) {

        /* Nobody waits for this connection (any more) */

        ov_io_close(self->config.io, socket);
        return;
    }

    if (stream->connected)
        return;

    if (OV_TIMER_INVALID != stream->timer) {
        ov_event_loop_timer_unset(self->config.loop, stream->timer, NULL);
        stream->timer = OV_TIMER_INVALID;
    }

    stream->connected = true;

    if (self->pending > 0)
        self->pending--;

    ov_buffer *queue = stream->queue;
    stream->queue = NULL;

    /* A send which fails is a connection the io closes, which is told
     * over the close callback. */

    if (queue && (queue->length > 0))
        ov_io_send(self->config.io, socket,
                   (ov_memory_pointer){.start = queue->start,
                                       .length = queue->length});

    ov_buffer_free(queue);
}

/*----------------------------------------------------------------------------*/

static void cb_connected_tcp(void *userdata, int socket) {

    ov_sip_transport *self = ov_sip_transport_cast(userdata);
    if (!self)
        return;

    enter(self);
    connected(self, OV_SIP_TRANSPORT_TCP, socket);
    leave(self);
}

/*----------------------------------------------------------------------------*/

static void cb_connected_tls(void *userdata, int socket) {

    ov_sip_transport *self = ov_sip_transport_cast(userdata);
    if (!self)
        return;

    enter(self);
    connected(self, OV_SIP_TRANSPORT_TLS, socket);
    leave(self);
}

/*----------------------------------------------------------------------------*/

/* The io is freed: its sockets are closed (and told as closed), it is not
 * to be used any more. */
static void cb_io_freed(void *userdata) {

    ov_sip_transport *self = ov_sip_transport_cast(userdata);
    if (!self)
        return;

    enter(self);

    self->io_gone = true;
    self->config.io = NULL;
    self->tcp.socket = -1;
    self->tls.socket = -1;

    /* What is left are connections which were not opened yet */

    while (self->streams && !self->freed)
        stream_closed(self, self->streams);

    leave(self);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_sip_transport *ov_sip_transport_cast(const void *self) {

    if (!self)
        return NULL;

    if (ov_magic_u16(self) == OV_SIP_TRANSPORT_MAGIC_BYTE)
        return (ov_sip_transport *)self;

    return NULL;
}

/*----------------------------------------------------------------------------*/

static void lookups_close(ov_sip_transport *self);

/* Close everything, nothing is called back from here on */
static void teardown(ov_sip_transport *self) {

    self->freed = true;

    ov_sip_timer_clear(&self->timer);

    if (self->udp.socket >= 0) {

        ov_event_loop_unset(self->config.loop, self->udp.socket, NULL);
        close(self->udp.socket);
        self->udp.socket = -1;
    }

    /* Calls the close callback for each socket, and takes the transport
     * out of the owners of the io. */

    if (self->config.io && !self->io_gone)
        ov_io_close_userdata(self->config.io, self);

    self->tcp.socket = -1;
    self->tls.socket = -1;

    while (self->streams)
        stream_free(self, self->streams);

    /* Each waits for the lookups its workers are doing. A worker has one
     * lookup at most (lookup_dispatch): the workers of the second one are
     * done with their lookups while the first one is waited for, and have
     * no other one to start, the waits overlap. */

    if (self->resolver)
        self->resolver = IMPL_ASYNC_FREE(self->resolver);

    if (self->resolver_peer)
        self->resolver_peer = IMPL_ASYNC_FREE(self->resolver_peer);

    lookups_close(self);
}

/*----------------------------------------------------------------------------*/

ov_sip_transport *ov_sip_transport_free(ov_sip_transport *self) {

    if (!ov_sip_transport_cast(self))
        return self;

    if (self->freed)
        return NULL;

    /* Within a callback the memory is released when the callback
     * returned, see leave. */

    enter(self);
    teardown(self);
    leave(self);

    return NULL;
}

/*----------------------------------------------------------------------------*/

static void timer_wake(void *owner) {

    ov_sip_transport *self = ov_sip_transport_cast(owner);
    if (!self)
        return;

    enter(self);
    leave(self);
}

/*----------------------------------------------------------------------------*/

static bool open_listener(ov_sip_transport *self, ov_sip_transport_type type,
                          ov_socket_configuration socket, Local *local) {

    ov_io_socket_config config =
        io_socket_config(self, type, socket.host, socket.port, NULL);

    int fd = ov_io_open_listener(self->config.io, config);

    if (fd < 0) {

        ov_log_error("SIP transport: failed to open %s listener %s:%i",
                     ov_sip_transport_type_to_string(type), socket.host,
                     socket.port);
        return false;
    }

    if (!local_init(local, fd)) {
        ov_io_close(self->config.io, fd);
        return false;
    }

    // (accepted connections take the class over, they are marked anyway)
    socket_mark_or_log(self, fd);
    return true;
}

/*----------------------------------------------------------------------------*/

ov_sip_transport *ov_sip_transport_create(ov_sip_transport_config config) {

    ov_sip_transport *self = NULL;

    bool udp = (0 != config.udp.host[0]);
    bool tcp = (0 != config.tcp.host[0]);
    bool tls = (0 != config.tls.host[0]);

    if (!ov_event_loop_cast(config.loop) || !config.callbacks.message)
        goto error;

    if (!udp && !tcp && !tls)
        goto error;

    if ((tcp || tls) && !ov_io_cast(config.io))
        goto error;

    if (tls && ((0 == config.ssl.certificate.cert[0]) ||
                (0 == config.ssl.certificate.key[0])))
        goto error;

    /* (the io opens no TLS listener without CAs, unless it is told that no
     * client certificates are used, see ov_io_ssl_config) */

    if (tls && !config.ssl.no_client_cert && (0 == config.ssl.ca.file[0]) &&
        (0 == config.ssl.ca.path[0]) && (0 == config.ssl.ca.client_ca[0])) {

        ov_log_error("SIP transport: TLS without CA file or path, nor "
                     "no_client_cert");
        goto error;
    }

    if (!memchr(config.public_host, 0, sizeof(config.public_host)))
        goto error;

    if (config.dscp > 63) {
        ov_log_error("SIP transport: DSCP %u is more than 63",
                     (unsigned)config.dscp);
        goto error;
    }

    self = calloc(1, sizeof(ov_sip_transport));
    if (!self)
        goto error;

    if (0 != pthread_mutex_init(&self->lookup.lock, NULL)) {
        free(self);
        self = NULL;
        goto error;
    }

    ov_sip_timer_init(&self->timer, config.loop, self, timer_wake);

    self->lookup.timer = OV_TIMER_INVALID;
    self->lookup.timeout_usec = IMPL_LOOKUP_TIMEOUT_USEC;
    self->lookup.tick_usec = IMPL_LOOKUP_TICK_USEC;
    self->lookup.slow_usec = IMPL_LOOKUP_SLOW_USEC;

    self->magic_byte = OV_SIP_TRANSPORT_MAGIC_BYTE;
    self->config = config;
    self->message = ov_sip_message_config_init(config.message);
    self->connect_timeout_usec = config.connect_timeout_usec
                                     ? config.connect_timeout_usec
                                     : IMPL_CONNECT_TIMEOUT_USEC;

    self->udp.socket = -1;
    self->tcp.socket = -1;
    self->tls.socket = -1;

    if (!tcp && !tls)
        self->config.io = NULL;

    /* A stream buffers a message for each connection until it is
     * complete: unless asked for, not the 1 MiB of the parser default */
    ov_sip_message_config stream_message = self->message;
    if (0 == config.message.buffer.max_size)
        stream_message.buffer.max_size = OV_SIP_TRANSPORT_STREAM_MAX_MESSAGE;

    self->io_buffer = ov_sip_io_buffer_create((ov_sip_io_buffer_config){
        .callback.userdata = self,
        .callback.success = cb_stream_message,
        .message = stream_message,
    });

    if (!self->io_buffer)
        goto error;

    if (udp) {

        self->datagram = calloc(1, IMPL_UDP_MAX_RECV + 1);
        if (!self->datagram)
            goto error;

        config.udp.type = UDP;

        int fd = ov_socket_create(config.udp, false, NULL);

        if (fd < 0) {

            ov_log_error("SIP transport: failed to open UDP socket %s:%i",
                         config.udp.host, config.udp.port);
            goto error;
        }

        if (!ov_socket_ensure_nonblocking(fd) ||
            !local_init(&self->udp, fd)) {
            close(fd);
            self->udp.socket = -1;
            goto error;
        }

        socket_mark_or_log(self, fd);

        if (!ov_event_loop_set(config.loop, fd, OV_EVENT_IO_IN, self,
                               cb_udp)) {
            close(fd);
            self->udp.socket = -1;
            goto error;
        }
    }

    if (self->config.io) {

        if (!ov_io_register_owner(self->config.io, self, cb_io_freed))
            goto error;

        if (tcp &&
            !open_listener(self, OV_SIP_TRANSPORT_TCP, config.tcp, &self->tcp))
            goto error;

        if (tls &&
            !open_listener(self, OV_SIP_TRANSPORT_TLS, config.tls, &self->tls))
            goto error;
    }

    if ((0 == self->config.public_host[0]) &&
        (self->udp.wildcard || self->tcp.wildcard || self->tls.wildcard))
        ov_log_warning("SIP transport: bound to any address, and no "
                       "public_host: peers are told %s, set the address they "
                       "reach this host at",
                       self->udp.wildcard   ? self->udp.host
                       : self->tcp.wildcard ? self->tcp.host
                                            : self->tls.host);

    return self;

error:
    ov_sip_transport_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

const char *ov_sip_transport_type_to_string(ov_sip_transport_type type) {

    switch (type) {

    case OV_SIP_TRANSPORT_UDP:
        return "UDP";

    case OV_SIP_TRANSPORT_TCP:
        return "TCP";

    case OV_SIP_TRANSPORT_TLS:
        return "TLS";

    default:
        return "NONE";
    }
}

/*----------------------------------------------------------------------------*/

ov_sip_transport_type ov_sip_transport_type_from_pointer(ov_memory_pointer p) {

    if (ov_sip_pointer_equals_nocase(p, "UDP"))
        return OV_SIP_TRANSPORT_UDP;

    if (ov_sip_pointer_equals_nocase(p, "TCP"))
        return OV_SIP_TRANSPORT_TCP;

    if (ov_sip_pointer_equals_nocase(p, "TLS"))
        return OV_SIP_TRANSPORT_TLS;

    return OV_SIP_TRANSPORT_NONE;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_transport_type_is_reliable(ov_sip_transport_type type) {

    return (OV_SIP_TRANSPORT_TCP == type) || (OV_SIP_TRANSPORT_TLS == type);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_transport_has(const ov_sip_transport *self,
                          ov_sip_transport_type type) {

    return ov_sip_transport_cast(self) && (NULL != local_get(self, type));
}

/*----------------------------------------------------------------------------*/

bool ov_sip_transport_sent_by(const ov_sip_transport *self,
                              ov_sip_transport_type type, char *host,
                              size_t size, uint16_t *port) {

    if (!ov_sip_transport_cast(self) || !host || (0 == size))
        return false;

    const Local *local = local_get(self, type);
    if (!local)
        return false;

    const char *name = self->config.public_host;

    if (0 == name[0])
        name = local->host;

    /* An IPv6 address is written as reference */

    bool brackets = (NULL != strchr(name, ':')) && ('[' != name[0]);

    int bytes = snprintf(host, size, "%s%s%s", brackets ? "[" : "", name,
                         brackets ? "]" : "");

    if ((bytes < 1) || ((size_t)bytes >= size)) {
        host[0] = 0;
        return false;
    }

    if (port)
        *port = local->port;

    return true;
}

/*----------------------------------------------------------------------------*/

static bool address_is_multicast(const struct sockaddr_storage *sa);
static bool address_is_unspecified(const struct sockaddr_storage *sa);

/*----------------------------------------------------------------------------*/

static bool resolve_extract(const ov_sip_transport *self, const ov_sip_uri *uri,
                            ov_sip_transport_type *out_type, char *host,
                            size_t host_size, uint16_t *out_port,
                            bool *is_numeric) {

    if (!ov_sip_transport_cast(self) || !uri || !out_type || !host ||
        !out_port || !is_numeric)
        return false;

    if (!uri->sip)
        return false;

    ov_sip_transport_type type = OV_SIP_TRANSPORT_NONE;

    const ov_sip_param *transport =
        ov_sip_params_get(&uri->params, "transport");

    if (uri->secure) {

        type = OV_SIP_TRANSPORT_TLS;

    } else if (transport) {

        /* some other transport (sctp, ws ...) is none of this one */

        type = ov_sip_transport_type_from_pointer(transport->value);

    } else if (local_get(self, OV_SIP_TRANSPORT_UDP)) {

        type = OV_SIP_TRANSPORT_UDP;

    } else {

        type = OV_SIP_TRANSPORT_TCP;
    }

    if (!local_get(self, type))
        return false;

    const ov_sip_param *maddr = ov_sip_params_get(&uri->params, "maddr");

    ov_memory_pointer name = uri->host;

    /* Security: URI;maddr is never honored (RFC 3261 19.1.1 would send
     * there). A Contact or Record-Route of anybody would redirect requests
     * to internal hosts, trigger DNS lookups, or, with a multicast group,
     * make each of its members a target of in-dialog requests and their
     * retransmissions. A multicast or unspecified maddr refuses the URI,
     * any other one is ignored (the host of the URI is used). */
    if (maddr && maddr->value.start && (maddr->value.length > 0)) {

        ov_memory_pointer maddr_val = maddr->value;

        /* an IPv6 reference within a parameter */

        if ((maddr_val.length > 2) && ('[' == maddr_val.start[0]) &&
            (']' == maddr_val.start[maddr_val.length - 1])) {
            maddr_val.start++;
            maddr_val.length -= 2;
        }

        char maddr_str[OV_HOST_NAME_MAX] = {0};
        struct sockaddr_storage maddr_sa = {0};
        if (pointer_to_string(maddr_val, maddr_str, sizeof(maddr_str)) &&
            address_parse(maddr_str, 0, &maddr_sa) &&
            (address_is_multicast(&maddr_sa) ||
             address_is_unspecified(&maddr_sa)))
            return false;
    }

    if (!pointer_to_string(name, host, host_size))
        return false;

    *out_type = type;
    *out_port = uri->port ? uri->port : default_port(type);

    /* An address is written as the one of whoever sends: "2001:DB8:0::1" in a
     * URI was another peer than 2001:db8::1 */

    struct sockaddr_storage sa = {0};
    *is_numeric = address_parse(host, 0, &sa);

    /* No request to a group or to "any" address (0.0.0.0 reaches this
     * host on some systems) */
    if (*is_numeric &&
        (address_is_multicast(&sa) || address_is_unspecified(&sa)))
        return false;

    return !*is_numeric || address_to_string(&sa, host, host_size, NULL);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_transport_resolve_numeric(const ov_sip_transport *self,
                                      const ov_sip_uri *uri, ov_sip_peer *out) {

    if (!out)
        return false;

    ov_sip_transport_type type = OV_SIP_TRANSPORT_NONE;
    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;
    bool is_numeric = false;

    if (!resolve_extract(self, uri, &type, host, sizeof(host), &port,
                         &is_numeric) ||
        !is_numeric)
        return false;

    *out = (ov_sip_peer){
        .transport = type,
        .port = port,
    };
    snprintf(out->host, sizeof(out->host), "%s", host);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_transport_resolve(const ov_sip_transport *self,
                              const ov_sip_uri *uri, ov_sip_peer *out) {

    if (!out)
        return false;

    ov_sip_transport_type type = OV_SIP_TRANSPORT_NONE;
    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;
    bool is_numeric = false;

    if (!resolve_extract(self, uri, &type, host, sizeof(host), &port,
                         &is_numeric))
        return false;

    *out = (ov_sip_peer){
        .transport = type,
        .port = port,
    };

    if (is_numeric) {
        snprintf(out->host, sizeof(out->host), "%s", host);
        return true;
    }

    if (!host_resolve(host, type, resolve_family(self, type), out->host,
                      sizeof(out->host))) {
        *out = (ov_sip_peer){0};
        return false;
    }

    snprintf(out->domain, sizeof(out->domain), "%s", host);
    return true;
}

/*----------------------------------------------------------------------------*/

/* A name which is looked up. It is in the list of the transport from
 * the moment it is started until both happened: its requester got an
 * answer (callback or on_cancel), and the resolver returned it (released),
 * or it was never handed to the resolver. */
typedef struct lookup {

    struct lookup *next;

    ov_sip_transport *transport;
    ov_sip_transport_type type;
    uint16_t port;
    char host[OV_HOST_NAME_MAX];
    char domain[OV_HOST_NAME_MAX];
    void *userdata;
    ov_sip_transport_resolve_cb callback;
    void (*on_cancel)(void *userdata);

    /* the name was chosen by a peer */
    bool peer_driven;

    /* address family the name is resolved to */
    int family;

    /* guarded by the lock of the transport */
    bool handed;
    bool answered;
    bool released;
    bool failed;
    uint64_t age_usec;

    /* time the resolver has it (up to slow_usec) */
    uint64_t run_usec;

    /* answered with the result of another lookup of the name */
    bool resolved;
    char ip[OV_HOST_NAME_MAX];

} Lookup;

/*----------------------------------------------------------------------------*/

/* Lookups of names of peers which get one result */
static bool lookup_same_name(const Lookup *a, const Lookup *b) {

    return (a != b) && a->peer_driven && b->peer_driven &&
           (a->family == b->family) && (0 == strcasecmp(a->host, b->host));
}

/*----------------------------------------------------------------------------*/

/* A name of a peer whose lookup failed slowly fails at once for a while.
 * In the thread of the loop. */
static bool negative_has(const ov_sip_transport *self, const char *host,
                         int family) {

    uint64_t now = IMPL_NOW_USEC();

    for (size_t i = 0; i < IMPL_LOOKUP_NEGATIVE_MAX; i++) {

        if ((self->lookup.negative[i].until_usec > now) &&
            (self->lookup.negative[i].family == family) &&
            (0 == strcasecmp(self->lookup.negative[i].host, host)))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* Takes the entry of the name, or one which expired, or the one which
 * expires first */
static void negative_add(ov_sip_transport *self, const char *host,
                         int family) {

    uint64_t now = IMPL_NOW_USEC();
    size_t use = 0;

    for (size_t i = 0; i < IMPL_LOOKUP_NEGATIVE_MAX; i++) {

        if ((self->lookup.negative[i].family == family) &&
            (0 == strcasecmp(self->lookup.negative[i].host, host))) {
            use = i;
            break;
        }

        if (self->lookup.negative[i].until_usec <
            self->lookup.negative[use].until_usec)
            use = i;
    }

    snprintf(self->lookup.negative[use].host,
             sizeof(self->lookup.negative[use].host), "%s", host);
    self->lookup.negative[use].family = family;
    self->lookup.negative[use].until_usec = now + IMPL_LOOKUP_NEGATIVE_USEC;
}

/*----------------------------------------------------------------------------*/

/* The lock MUST be held */
static void lookup_unlink(ov_sip_transport *self, Lookup *lookup) {

    for (Lookup **walk = &self->lookup.list; *walk; walk = &(*walk)->next) {

        if (*walk == lookup) {
            *walk = lookup->next;
            lookup->next = NULL;
            return;
        }
    }
}

/*----------------------------------------------------------------------------*/

/* The resolver returned the lookup (or never got it), its slot is free
 * again, and a lookup which was handed on leaves its resolver free for
 * the next one. The lock MUST be held. */
static void lookup_released(ov_sip_transport *self, Lookup *lookup) {

    if (lookup->released)
        return;

    lookup->released = true;

    if (lookup->peer_driven) {
        if (lookup->handed && (self->lookup.busy_peer > 0))
            self->lookup.busy_peer--;
        if (self->lookup.held_peer > 0)
            self->lookup.held_peer--;
    } else {
        if (lookup->handed && (self->lookup.busy > 0))
            self->lookup.busy--;
        if (self->lookup.held > 0)
            self->lookup.held--;
    }
}

/*----------------------------------------------------------------------------*/

static void lookup_done(void *userdata, bool ok,
                        const struct sockaddr_storage *addr, socklen_t addrlen,
                        const char *ip, uint16_t port, ov_socket_error err);

static void lookup_cancel(void *userdata);

/* The oldest lookup which waits and may be handed on: the resolver has
 * none (of peers: a worker is free and each lookup it has runs long), and
 * no worker resolves its name. The lock MUST be held. */
static Lookup *lookup_next(ov_sip_transport *self, bool peer_driven) {

    size_t busy = peer_driven ? self->lookup.busy_peer : self->lookup.busy;
    size_t workers = peer_driven ? IMPL_LOOKUP_PEER_WORKERS : 1;

    if (busy >= workers)
        return NULL;

    for (Lookup *lookup = self->lookup.list; lookup; lookup = lookup->next) {

        if ((lookup->peer_driven == peer_driven) && lookup->handed &&
            !lookup->released && (lookup->run_usec < self->lookup.slow_usec))
            return NULL;
    }

    Lookup *next = NULL;

    /* new ones are put first: the last one is the oldest */

    for (Lookup *lookup = self->lookup.list; lookup; lookup = lookup->next) {

        if ((lookup->peer_driven != peer_driven) || lookup->handed ||
            lookup->answered || lookup->released || lookup->failed)
            continue;

        bool running = false;

        for (Lookup *other = self->lookup.list; other && !running;
             other = other->next) {

            running = other->handed && !other->released &&
                      lookup_same_name(lookup, other);
        }

        if (!running)
            next = lookup;
    }

    return next;
}

/*----------------------------------------------------------------------------*/

/* Hands the oldest lookup which waits to its resolver, if it may be handed
 * on (lookup_next). In the thread of the loop.
 *
 * @param own   a lookup which is being started: if the resolver refuses
 *              it, it is taken out and freed, nobody is told
 * @return false if own was refused */
static bool lookup_dispatch(ov_sip_transport *self, bool peer_driven,
                            Lookup *own) {

    while (!self->freed) {

        ov_socket_async *resolver =
            peer_driven ? self->resolver_peer : self->resolver;

        if (!resolver)
            return true;

        pthread_mutex_lock(&self->lookup.lock);

        Lookup *next = lookup_next(self, peer_driven);

        if (next) {
            next->handed = true;
            if (peer_driven)
                self->lookup.busy_peer++;
            else
                self->lookup.busy++;
        }

        pthread_mutex_unlock(&self->lookup.lock);

        if (!next)
            return true;

        ov_socket_transport sock_type =
            (OV_SIP_TRANSPORT_UDP == next->type) ? UDP : TCP;

        if (IMPL_ASYNC_RESOLVE(resolver, next->host, next->port, sock_type,
                               resolve_family(self, next->type), next,
                               lookup_done, lookup_cancel))
            return true;

        /* Refused: a lookup which waited is answered as failed by the next
         * tick, the next one is tried */

        pthread_mutex_lock(&self->lookup.lock);

        lookup_released(self, next);

        if (next == own)
            lookup_unlink(self, next);
        else
            next->failed = true;

        pthread_mutex_unlock(&self->lookup.lock);

        if (next == own) {
            free(next);
            return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* The resolver discarded the lookup: it is freed, a result which it could
 * not hand over to the loop is lost, or the transport is closing.
 *
 * This MAY be the worker thread of the resolver, so nothing of the
 * requester is touched here: the lookup is marked as failed, and its
 * requester is told in the thread of the loop, with the callback by the
 * next tick, or with on_cancel if the transport is closing. */
static void lookup_cancel(void *userdata) {

    Lookup *lookup = userdata;
    if (!lookup)
        return;

    ov_sip_transport *self = lookup->transport;
    if (!self)
        return;

    bool done = false;

    pthread_mutex_lock(&self->lookup.lock);

    lookup_released(self, lookup);

    if (lookup->answered) {
        lookup_unlink(self, lookup);
        done = true;
    } else {
        lookup->failed = true;
    }

    pthread_mutex_unlock(&self->lookup.lock);

    if (done)
        free(lookup);
}

/*----------------------------------------------------------------------------*/

static void lookups_answer(ov_sip_transport *self);

static void lookup_done(void *userdata, bool ok,
                        const struct sockaddr_storage *addr, socklen_t addrlen,
                        const char *ip, uint16_t port, ov_socket_error err) {

    UNUSED(addr);
    UNUSED(addrlen);
    UNUSED(err);

    Lookup *lookup = userdata;
    if (!lookup)
        return;

    ov_sip_transport *self = lookup->transport;
    if (!self)
        return;

    if (self->freed) {

        /* on_cancel is called when the resolver is gone */

        lookup_cancel(lookup);
        return;
    }

    pthread_mutex_lock(&self->lookup.lock);

    lookup_released(self, lookup);

    /* Answered already: it took too long */

    bool tell = !lookup->answered;

    lookup->answered = true;
    lookup_unlink(self, lookup);

    /* The lookups of the name which waited for this one get its result
     * (also a late one), one which failed slowly fails at once for a
     * while */

    bool resolved = ok && ip && ip[0];
    if (resolved) {
        struct sockaddr_storage sa = {0};
        if (addr && (addrlen > 0)) {
            if (address_is_multicast(addr) || address_is_unspecified(addr))
                resolved = false;
        } else if (address_parse(ip, 0, &sa) &&
                   (address_is_multicast(&sa) ||
                    address_is_unspecified(&sa))) {
            resolved = false;
        }
    }

    if (lookup->peer_driven) {

        for (Lookup *other = self->lookup.list; other; other = other->next) {

            if (other->handed || other->answered || other->failed ||
                !lookup_same_name(lookup, other))
                continue;

            if (resolved) {
                other->resolved = true;
                snprintf(other->ip, sizeof(other->ip), "%s", ip);
            } else {
                other->failed = true;
            }
        }

        if (!resolved && (lookup->run_usec >= self->lookup.slow_usec))
            negative_add(self, lookup->host, lookup->family);
    }

    pthread_mutex_unlock(&self->lookup.lock);

    bool peer_driven = lookup->peer_driven;

    enter(self);

    if (tell) {

        ov_sip_peer peer = {0};
        bool success = false;

        if (resolved) {
            peer.transport = lookup->type;
            peer.port = port ? port : lookup->port;
            snprintf(peer.host, sizeof(peer.host), "%s", ip);
            if (lookup->domain[0])
                snprintf(peer.domain, sizeof(peer.domain), "%s",
                         lookup->domain);
            success = true;
        }

        if (lookup->callback)
            lookup->callback(lookup->userdata, success,
                             success ? &peer : NULL);
    }

    free(lookup);

    /* the resolver is free for the next one (not if the callback freed the
     * transport) */

    lookups_answer(self);
    lookup_dispatch(self, peer_driven, NULL);
    leave(self);
}

/*----------------------------------------------------------------------------*/

/* Next lookup whose requester is to be told: the resolver discarded it,
 * it took too long, or another lookup of its name was done. The lookup is
 * answered with this.
 *
 * @param peer  the result if ok is set
 * @return false if there is none */
static bool lookup_take_ready(ov_sip_transport *self,
                              ov_sip_transport_resolve_cb *callback,
                              void **userdata, bool *ok, ov_sip_peer *peer) {

    Lookup *found = NULL;
    bool done = false;

    *ok = false;

    pthread_mutex_lock(&self->lookup.lock);

    for (Lookup *lookup = self->lookup.list; lookup; lookup = lookup->next) {

        if (lookup->answered)
            continue;

        if (lookup->failed || lookup->resolved ||
            (lookup->age_usec >= self->lookup.timeout_usec)) {
            found = lookup;
            break;
        }
    }

    if (found) {

        found->answered = true;
        *callback = found->callback;
        *userdata = found->userdata;

        if (found->resolved && !found->failed) {

            *ok = true;
            *peer = (ov_sip_peer){0};
            peer->transport = found->type;
            peer->port = found->port;
            snprintf(peer->host, sizeof(peer->host), "%s", found->ip);
            if (found->domain[0])
                snprintf(peer->domain, sizeof(peer->domain), "%s",
                         found->domain);
        }

        /* A name of a peer which a worker had too long (and may still
         * have) fails at once for a while, the lookups which wait for it
         * as well */

        if (found->peer_driven && found->handed && !found->released &&
            ((found->run_usec >= self->lookup.slow_usec) ||
             (found->age_usec >= self->lookup.timeout_usec))) {

            negative_add(self, found->host, found->family);

            for (Lookup *other = self->lookup.list; other;
                 other = other->next) {

                if (!other->handed && !other->answered &&
                    lookup_same_name(found, other))
                    other->failed = true;
            }
        }

        /* If the resolver still has it, it stays until it is returned. One
         * which waited is never handed on. */

        if (!found->handed)
            lookup_released(self, found);

        if (found->released) {
            lookup_unlink(self, found);
            done = true;
        }
    }

    pthread_mutex_unlock(&self->lookup.lock);

    if (done)
        free(found);

    return (NULL != found);
}

/*----------------------------------------------------------------------------*/

/* Tells each requester whose lookup is ready. The callback may free the
 * transport, or start another lookup. */
static void lookups_answer(ov_sip_transport *self) {

    ov_sip_transport_resolve_cb callback = NULL;
    void *userdata = NULL;
    bool ok = false;
    ov_sip_peer peer = {0};

    while (!self->freed &&
           lookup_take_ready(self, &callback, &userdata, &ok, &peer)) {

        if (callback)
            callback(userdata, ok, ok ? &peer : NULL);
    }
}

/*----------------------------------------------------------------------------*/

static bool lookup_tick(uint32_t timer, void *data);

/* The next tick, if a lookup waits for its answer. Without a timer it is set
 * with the next event of the transport (leave): a lookup which was given up
 * was never answered otherwise. */
static void lookup_timer(ov_sip_transport *self) {

    bool waiting = false;

    pthread_mutex_lock(&self->lookup.lock);

    for (Lookup *lookup = self->lookup.list; lookup && !waiting;
         lookup = lookup->next)
        waiting = !lookup->answered;

    pthread_mutex_unlock(&self->lookup.lock);

    const bool failed = self->lookup.timer_failed;
    self->lookup.timer_failed = false;

    if (!waiting || (OV_TIMER_INVALID != self->lookup.timer))
        return;

    self->lookup.timer = ov_sip_timer_set(
        &self->timer, self->lookup.tick_usec, self, lookup_tick);

    if (OV_TIMER_INVALID != self->lookup.timer)
        return;

    self->lookup.timer_failed = true;

    if (!failed)
        ov_log_error("SIP transport: no timer for the lookup of names, they "
                     "are given up with the next event only");
}

/*----------------------------------------------------------------------------*/

static bool lookup_tick(uint32_t timer, void *data) {

    ov_sip_transport *self = data;

    if (!self || (self->lookup.timer != timer))
        return true;

    self->lookup.timer = OV_TIMER_INVALID;

    if (self->freed)
        return true;

    enter(self);

    pthread_mutex_lock(&self->lookup.lock);

    for (Lookup *lookup = self->lookup.list; lookup; lookup = lookup->next) {

        if (!lookup->answered &&
            (lookup->age_usec < self->lookup.timeout_usec))
            lookup->age_usec += self->lookup.tick_usec;

        if (lookup->handed && !lookup->released &&
            (lookup->run_usec < self->lookup.slow_usec))
            lookup->run_usec += self->lookup.tick_usec;
    }

    pthread_mutex_unlock(&self->lookup.lock);

    lookups_answer(self);

    /* A resolver which discarded its lookup in its worker is free again */

    lookup_dispatch(self, false, NULL);
    lookup_dispatch(self, true, NULL);

    if (!self->freed)
        lookup_timer(self);

    leave(self);
    return true;
}

/*----------------------------------------------------------------------------*/

/* The transport is closing and the resolvers are gone: on_cancel for
 * each requester which got no answer, in the thread of the loop. */
static void lookups_close(ov_sip_transport *self) {

    if (OV_TIMER_INVALID != self->lookup.timer) {
        ov_event_loop_timer_unset(self->config.loop, self->lookup.timer, NULL);
        self->lookup.timer = OV_TIMER_INVALID;
    }

    /* A resolver which could not be freed may still come back with what
     * it has, in its worker: such a lookup is answered here and left to
     * that resolver (lookup_cancel frees it then). What is needed of it
     * is taken under the lock, the worker may free it right after. */

    bool resolver_alive = self->resolver || self->resolver_peer;

    while (true) {

        pthread_mutex_lock(&self->lookup.lock);

        Lookup *lookup = self->lookup.list;
        bool answered = true;
        void (*on_cancel)(void *userdata) = NULL;
        void *userdata = NULL;
        bool release_it = false;

        if (lookup) {

            self->lookup.list = lookup->next;
            lookup->next = NULL;

            answered = lookup->answered;
            on_cancel = lookup->on_cancel;
            userdata = lookup->userdata;

            lookup->answered = true;
            release_it =
                lookup->released || !lookup->handed || !resolver_alive;
        }

        pthread_mutex_unlock(&self->lookup.lock);

        if (!lookup)
            break;

        if (release_it)
            free(lookup);

        if (!answered && on_cancel)
            on_cancel(userdata);
    }

    self->lookup.held = 0;
    self->lookup.held_peer = 0;
    self->lookup.busy = 0;
    self->lookup.busy_peer = 0;
}

/*----------------------------------------------------------------------------*/

/* The resolver for names of peers or of the application, created when
 * it is needed first */
static ov_socket_async *resolver_get(ov_sip_transport *self,
                                     bool peer_driven) {

    ov_socket_async **resolver =
        peer_driven ? &self->resolver_peer : &self->resolver;

    if (!*resolver)
        *resolver = ov_socket_async_create(
            self->config.loop,
            peer_driven ? IMPL_LOOKUP_PEER_MAX : IMPL_PENDING_MAX,
            peer_driven ? IMPL_LOOKUP_PEER_WORKERS : 1);

    return *resolver;
}

/*----------------------------------------------------------------------------*/

/* Hands host to the resolver of peers or of the application. Each lookup
 * is counted, and answered within the deadline. */
static bool lookup_start(ov_sip_transport *self, ov_sip_transport_type type,
                         const char *host, uint16_t port, bool is_numeric,
                         bool peer_driven, void *userdata,
                         ov_sip_transport_resolve_cb callback,
                         void (*on_cancel)(void *userdata)) {

    if (!host || (strlen(host) >= OV_HOST_NAME_MAX))
        return false;

    if (!resolver_get(self, peer_driven))
        return false;

    Lookup *lookup = calloc(1, sizeof(Lookup));
    if (!lookup)
        return false;

    lookup->transport = self;
    lookup->type = type;
    lookup->port = port;
    snprintf(lookup->host, sizeof(lookup->host), "%s", host);
    if (!is_numeric)
        snprintf(lookup->domain, sizeof(lookup->domain), "%s", host);
    lookup->userdata = userdata;
    lookup->callback = callback;
    lookup->on_cancel = on_cancel;
    lookup->peer_driven = peer_driven;
    lookup->family = resolve_family(self, type);

    /* A name of a peer which failed slowly a moment ago is not handed on,
     * it is answered as failed by the next tick */

    if (peer_driven && negative_has(self, lookup->host, lookup->family))
        lookup->failed = true;

    /* It is in the list before the resolver gets it: the resolver may
     * discard it in its thread at once. It waits there while the resolver
     * has another one. */

    bool room = false;

    pthread_mutex_lock(&self->lookup.lock);

    size_t *held = peer_driven ? &self->lookup.held_peer : &self->lookup.held;
    size_t max = peer_driven ? IMPL_LOOKUP_PEER_MAX : IMPL_PENDING_MAX;

    if (*held < max) {

        room = true;
        (*held)++;

        lookup->next = self->lookup.list;
        self->lookup.list = lookup;
    }

    pthread_mutex_unlock(&self->lookup.lock);

    if (!room) {
        free(lookup);
        return false;
    }

    if (!lookup_dispatch(self, peer_driven, lookup))
        return false;

    lookup_timer(self);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool resolve_async(ov_sip_transport *self, const ov_sip_uri *uri,
                          bool peer_driven, void *userdata,
                          ov_sip_transport_resolve_cb callback,
                          void (*on_cancel)(void *userdata)) {

    if (!ov_sip_transport_cast(self) || self->freed || !uri || !callback)
        return false;

    ov_sip_transport_type type = OV_SIP_TRANSPORT_NONE;
    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;
    bool is_numeric = false;

    if (!resolve_extract(self, uri, &type, host, sizeof(host), &port,
                         &is_numeric))
        return false;

    return lookup_start(self, type, host, port, is_numeric, peer_driven,
                        userdata, callback, on_cancel);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_transport_resolve_async(ov_sip_transport *self,
                                    const ov_sip_uri *uri, void *userdata,
                                    ov_sip_transport_resolve_cb callback,
                                    void (*on_cancel)(void *userdata)) {

    return resolve_async(self, uri, false, userdata, callback, on_cancel);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_transport_resolve_async_peer(ov_sip_transport *self,
                                         const ov_sip_uri *uri, void *userdata,
                                         ov_sip_transport_resolve_cb callback,
                                         void (*on_cancel)(void *userdata)) {

    return resolve_async(self, uri, true, userdata, callback, on_cancel);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_transport_send(ov_sip_transport *self, const ov_sip_message *msg,
                           ov_sip_peer *peer) {

    char host[OV_HOST_NAME_MAX] = {0};

    if (!ov_sip_transport_cast(self) || self->freed || !msg || !peer)
        return false;

    if (!msg->buffer || !msg->buffer->start || (0 == msg->buffer->length))
        return false;

    if (!local_get(self, peer->transport))
        return false;

    if (!memchr(peer->host, 0, sizeof(peer->host)) ||
        !host_normalize(peer->host, host, sizeof(host)))
        return false;

    if (OV_SIP_TRANSPORT_UDP == peer->transport) {

        if (!udp_send(self, host, peer->port, msg->buffer->start,
                      msg->buffer->length))
            return false;

        peer->socket = 0;
        peer->connection = 0;
        return true;
    }

    const char *domain =
        (memchr(peer->domain, 0, sizeof(peer->domain)) && peer->domain[0])
            ? peer->domain
            : NULL;

    return stream_send(self, peer->transport, host, peer->port, domain,
                       peer->socket, peer->connection, msg->buffer->start,
                       msg->buffer->length, peer);
}

/*----------------------------------------------------------------------------*/

/* The IPv4 address of ::ffff:a.b.c.d, which is sent to as this one */
static bool ipv4_of_mapped(const struct in6_addr *v6, struct in_addr *v4) {

    if (!IN6_IS_ADDR_V4MAPPED(v6)) return false;

    memcpy(v4, &v6->s6_addr[12], sizeof(*v4));
    return true;
}

/*----------------------------------------------------------------------------*/

static bool address_is_multicast(const struct sockaddr_storage *sa) {

    if (!sa)
        return false;

    if (AF_INET == sa->ss_family) {
        const struct sockaddr_in *in4 = (const struct sockaddr_in *)sa;
        return IN_MULTICAST(ntohl(in4->sin_addr.s_addr));
    }

    if (AF_INET6 == sa->ss_family) {
        const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)sa;
        struct in_addr v4 = {0};
        if (ipv4_of_mapped(&in6->sin6_addr, &v4))
            return IN_MULTICAST(ntohl(v4.s_addr));
        return IN6_IS_ADDR_MULTICAST(&in6->sin6_addr);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool address_is_unspecified(const struct sockaddr_storage *sa) {

    if (!sa)
        return false;

    if (AF_INET == sa->ss_family) {
        const struct sockaddr_in *in4 = (const struct sockaddr_in *)sa;
        return INADDR_ANY == ntohl(in4->sin_addr.s_addr);
    }

    if (AF_INET6 == sa->ss_family) {
        const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)sa;
        struct in_addr v4 = {0};
        if (ipv4_of_mapped(&in6->sin6_addr, &v4))
            return INADDR_ANY == ntohl(v4.s_addr);
        return IN6_IS_ADDR_UNSPECIFIED(&in6->sin6_addr);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* A response to be sent over UDP to a name: it is looked up as each name
 * of the application, counted and answered within the deadline */
typedef struct {
    ov_sip_transport *transport;
    ov_buffer *payload;
} AsyncUdpSendReq;

static void async_udp_send_cancel(void *userdata) {
    AsyncUdpSendReq *req = userdata;
    if (!req)
        return;
    ov_buffer_free(req->payload);
    free(req);
}

/* Called within enter / leave of the transport (lookup_done), or by the
 * tick with ok false */
static void async_udp_send_done(void *userdata, bool ok,
                                const ov_sip_peer *peer) {

    AsyncUdpSendReq *req = userdata;
    if (!req)
        return;

    ov_sip_transport *self = req->transport;
    if (self && !self->freed && ok && peer && peer->host[0] && req->payload &&
        req->payload->start && (req->payload->length > 0)) {
        udp_send(self, peer->host, peer->port, req->payload->start,
                 req->payload->length);
    }

    async_udp_send_cancel(req);
}

static bool udp_send_async_host(ov_sip_transport *self, const char *name,
                                uint16_t port, const uint8_t *data,
                                size_t length) {

    if (!self || !name || !data || (0 == length) ||
        (length > IMPL_UDP_MAX_SEND))
        return false;

    AsyncUdpSendReq *req = calloc(1, sizeof(AsyncUdpSendReq));
    if (!req)
        return false;

    req->transport = self;
    req->payload = ov_buffer_create(length);
    if (!req->payload || !ov_buffer_set(req->payload, data, length)) {
        async_udp_send_cancel(req);
        return false;
    }

    if (!lookup_start(self, OV_SIP_TRANSPORT_UDP, name, port, false, false,
                      req, async_udp_send_done, async_udp_send_cancel)) {
        async_udp_send_cancel(req);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_transport_send_response(ov_sip_transport *self,
                                    const ov_sip_message *msg,
                                    const ov_sip_peer *source) {

    char name[OV_HOST_NAME_MAX] = {0};
    char host[OV_HOST_NAME_MAX] = {0};

    ov_sip_via via = {0};

    if (!ov_sip_transport_cast(self) || self->freed || !msg || !source)
        return false;

    if (!msg->buffer || !msg->buffer->start || (0 == msg->buffer->length))
        return false;

    if (!ov_sip_message_is_response(msg) ||
        !ov_sip_message_get_via(msg, &via))
        return false;

    ov_sip_transport_type type = source->transport;

    if (OV_SIP_TRANSPORT_NONE == type)
        type = ov_sip_transport_type_from_pointer(via.transport);

    if (!local_get(self, type))
        return false;

    if (!memchr(source->host, 0, sizeof(source->host)))
        return false;

    const uint8_t *data = msg->buffer->start;
    const size_t length = msg->buffer->length;

    uint16_t port = via.port ? via.port : default_port(type);

    const ov_sip_param *received = ov_sip_params_get(&via.params, "received");
    const ov_sip_param *rport = ov_sip_params_get(&via.params, "rport");

    bool has_received =
        received && pointer_to_string(received->value, name, sizeof(name)) &&
        host_normalize(name, host, sizeof(host));

    if (ov_sip_transport_type_is_reliable(type)) {

        /* Over the connection of the request if it is still open, over a
         * connection to "received" (or the source) and the port of
         * sent-by otherwise. */

        Stream *stream =
            stream_find(self, source->socket, source->connection);

        if (stream && stream->connected && (stream->type == type))
            return ov_io_send(
                self->config.io, stream->socket,
                (ov_memory_pointer){.start = data, .length = length});

        /* Security: when the original reliable stream is closed, never perform
         * blocking DNS resolution or connect to an arbitrary Via sent-by host
         * (SSRF). Prefer the authoritative source IP from the accepted socket,
         * falling back to normalized Via;received only if source->host is unset. */
        if (!host_normalize(source->host, host, sizeof(host)) && !has_received)
            return false;

        return stream_send(self, type, host, port, NULL, 0, 0, data, length,
                           NULL);
    }

    /* Via;maddr is ignored (RFC 3261 18.2.2 would send there): whoever
     * sends a request would choose a multicast group the response is
     * sent to, a reflection to all of its members. The response goes
     * where the request came from. */

    if (has_received) {

        /* The port the request came from, if the request asked for it
         * (RFC 3581 4) */

        uint32_t number = 0;

        if (rport && ov_sip_number_parse(rport->value, &number) &&
            (number > 0) && (number <= UINT16_MAX))
            port = (uint16_t)number;

    } else {

        /* Without "received" sent-by is the address of the source for
         * each request which came over this transport
         * (request_set_received adds it for a name and for any other
         * address): numeric hosts send directly without DNS, and a
         * caller-constructed hostname is resolved asynchronously so the
         * event loop never blocks on DNS. */

        if (!pointer_to_string(via.host, name, sizeof(name)))
            return false;

        if (!host_normalize(name, host, sizeof(host)))
            return udp_send_async_host(self, name, port, data, length);
    }

    return udp_send(self, host, port, data, length);
}
