/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_ice_proxy_vocs.c
        @author         Markus

        @date           2024-05-08


        ------------------------------------------------------------------------
*/
#include "../include/ov_ice_proxy_vocs.h"
#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <ov_arch/ov_arch.h>
#include <ov_base/ov_utils.h>
#include "../include/ov_ice_config_from_generic.h"
#include "../include/ov_ice_proxy_dynamic.h"
#include "../include/ov_ice_proxy_multiplexing.h"
#include "ov_ice_proxy_recv.h"

#include <ov_loop/ov_mc_loop_data.h>
#include <ov_net/ov_mc_sender.h>

#define OV_ICE_PROXY_VOCS_MAGIC_BYTES 0x1ce9

#define OV_ICE_PROXY_VOCS_DEFAULT_SDP                                          \
    "v=0\r\n"                                                                  \
    "o=- 0 0 IN IP4 0.0.0.0\r\n"                                               \
    "s=-\r\n"                                                                  \
    "t=0 0\r\n"                                                                \
    "m=audio 0 UDP/TLS/RTP/SAVPF 100\r\n"                                      \
    "a=rtpmap:100 opus/48000/2\r\n"                                            \
    "a=fmtp:100 "                                                              \
    "maxplaybackrate=48000;stereo=1;"                                          \
    "useinbandfec=1\r\n"

/*----------------------------------------------------------------------------*/

struct ov_ice_proxy_vocs {

    uint16_t magic_bytes;
    ov_ice_proxy_vocs_config config;

    ov_ice_proxy_generic *proxy;

    ov_dict *sessions;

    // of all sessions
    ov_mc_sender_log not_sent;

    // to the peers, of all sessions
    ov_mc_sender_log not_sent_peer;
};

/*----------------------------------------------------------------------------*/

typedef struct Session {

    ov_id id;
    ov_ice_proxy_vocs *proxy;

    int socket;
    ov_socket_data local;

    /* Sends to the loops, socket receives the mix. One for each session: a
     * merge tells talkers with the same SSRC by their address and port. */
    ov_mc_sender sender;

    ov_dict *talk;

} Session;

/*----------------------------------------------------------------------------*/

static bool io_internal(int socket, uint8_t events, void *userdata) {

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};
    ov_socket_data remote = {};

    Session *session = (Session *)userdata;
    if (!session || (socket < 0) || !events)
        goto error;

    if (events & (OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE)) {

        // the socket stays in use: not called again for the same error
        ov_log_debug("%i - error %i", socket, ov_socket_take_error(socket));
        goto close;
    }

    if (!(events & OV_EVENT_IO_IN)) goto close;

    OV_ASSERT(events & OV_EVENT_IO_IN);

    bool truncated = false;
    ssize_t bytes = ov_ice_proxy_recv_datagram(
        socket, buffer, OV_UDP_PAYLOAD_OCTETS, &remote.sa, &truncated);

    if (bytes < 1) {
        // nothing (more) to read or interrupted: no error (as io_external)
        if ((bytes < 0) &&
            ((errno == EAGAIN) || (errno == EWOULDBLOCK) || (errno == EINTR)))
            goto close;
        goto error;
    }

    // cut by the buffer: not forwarded
    if (truncated)
        goto close;

    // RTP version 2 with its header, anything else is not forwarded
    if ((bytes < 12) || (0x80 != (buffer[0] & 0xC0)))
        goto close;

    if (!ov_socket_parse_sockaddr_storage(&remote.sa, remote.host,
                                          OV_HOST_NAME_MAX, &remote.port))
        goto error;

    /* The sender is not checked: the configuration names no address of the
     * mixer which sends to this socket (the loops of talk are where RTP of
     * the peer goes to, not where RTP for it comes from). Whoever reaches
     * the internal socket sends RTP to the peer: the socket is to be bound
     * to an address of the internal network only (socket.internal). */

    /* Before the session is completed nothing is sent, and -1 returned: this
     * is no error, and tells none (errno stays 0). A failure of SRTP is logged
     * by the proxy itself. */

    errno = 0;

    if ((0 > ov_ice_proxy_generic_stream_send(session->proxy->proxy,
                                              session->id, 0, buffer,
                                              (size_t)bytes)) &&
        (0 != errno)) {

        const int error = errno;
        uint64_t failed = 0;

        if (ov_mc_sender_log_due(&session->proxy->not_sent_peer, &failed)) {

            char errbuf[128] = {0};
            ov_log_warning("Audio was not sent to the peer of session %s: %s "
                           "(%" PRIu64 " frames of all sessions since the last "
                           "message)",
                           session->id,
                           ov_arch_strerror(error, errbuf, sizeof(errbuf)),
                           failed);
        }
    }

close:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static void *session_free(void *self) {

    Session *session = (Session *)self;
    if (!session)
        return NULL;

    /* Every session dropped was reported as failed, also when dropped by
     * request. A session which ends within the proxy is reported in
     * session_drop. */

    ov_ice_proxy_generic_drop_session(session->proxy->proxy, session->id);

    if (-1 != session->socket) {

        ov_event_loop_unset(session->proxy->config.loop, session->socket, NULL);

        close(session->socket);
        session->socket = -1;
    }

    ov_mc_sender_close(&session->sender);

    session->talk = ov_dict_free(session->talk);
    session = ov_data_pointer_free(session);
    return session;
}

/*----------------------------------------------------------------------------*/

/* :: and the IPv4-mapped wildcard ::ffff:0.0.0.0 (a socket bound to it
 * receives on all IPv4 addresses on Linux) */
static bool in6_is_wildcard(const struct in6_addr *a) {

    if (IN6_IS_ADDR_UNSPECIFIED(a))
        return true;

    if (!IN6_IS_ADDR_V4MAPPED(a))
        return false;

    return (0 == a->s6_addr[12]) && (0 == a->s6_addr[13]) &&
           (0 == a->s6_addr[14]) && (0 == a->s6_addr[15]);
}

/*----------------------------------------------------------------------------*/

static bool internal_host_is_wildcard(const char *host) {

    /* No host binds to all interfaces as well (getaddrinfo(NULL) with
     * AI_PASSIVE in ov_socket_create) */
    if (!host || (0 == host[0]))
        return true;

    /* inet_aton accepts the short forms getaddrinfo accepts as well,
     * e.g. "0", "0x0" or "0.0" */
    struct in_addr v4 = {0};
    if (0 != inet_aton(host, &v4))
        return (INADDR_ANY == v4.s_addr);

    struct in6_addr v6 = {0};
    if (1 == inet_pton(AF_INET6, host, &v6))
        return in6_is_wildcard(&v6);

    /* A name: what it resolves to is checked after the bind
     * (socket_is_bound_to_wildcard) */
    return false;
}

/*----------------------------------------------------------------------------*/

static bool socket_is_bound_to_wildcard(int socket) {

    struct sockaddr_storage sa = {0};
    socklen_t len = sizeof(sa);

    if (0 != getsockname(socket, (struct sockaddr *)&sa, &len))
        return true;

    switch (sa.ss_family) {

    case AF_INET:
        return (INADDR_ANY == ((struct sockaddr_in *)&sa)->sin_addr.s_addr);

    case AF_INET6:
        return in6_is_wildcard(&((struct sockaddr_in6 *)&sa)->sin6_addr);

    default:
        break;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static Session *create_session(ov_ice_proxy_vocs *proxy, const char *uuid) {

    Session *self = NULL;
    if (!proxy || !uuid)
        goto error;

    self = calloc(1, sizeof(Session));
    if (!self)
        goto error;

    self->proxy = proxy;

    // was 0 from calloc, the error path closed stdin
    self->socket = -1;

    ov_id_set(self->id, uuid);
    self->socket = ov_socket_create(proxy->config.socket.internal, false, NULL);
    if (-1 == self->socket)
        goto error;

    /* A name of the configuration may resolve to the wildcard address */
    if (socket_is_bound_to_wildcard(self->socket)) {
        ov_log_error("ICE Proxy internal RTP socket for %s bound to the "
                     "wildcard address (host '%s') - refused",
                     uuid, proxy->config.socket.internal.host);
        goto error;
    }

    ov_socket_get_data(self->socket, &self->local, NULL);
    ov_socket_ensure_nonblocking(self->socket);

    uint8_t event = OV_EVENT_IO_IN | OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE;

    if (!ov_event_loop_set(proxy->config.loop, self->socket, event, self,
                           io_internal))
        goto error;

    ov_dict_config d_config = ov_dict_string_key_config(255);
    d_config.value.data_function.free = ov_data_pointer_free;

    self->talk = ov_dict_create(d_config);
    if (!self->talk)
        goto error;

    char *key = strdup(self->id);
    if (!key || !ov_dict_set(proxy->sessions, key, self, NULL)) {
        key = ov_data_pointer_free(key);
        goto error;
    }

    return self;
error:
    session_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static void session_drop(void *userdata, const char *uuid) {

    ov_ice_proxy_vocs *self = ov_ice_proxy_vocs_cast(userdata);
    if (!self || !uuid)
        goto error;

    /* Still known if the proxy ended the session, e.g. with its timeout,
     * not if dropped with ov_ice_proxy_vocs_drop_session. */

    if (!ov_dict_get(self->sessions, uuid))
        goto error;

    ov_id id = {0};
    ov_id_set(id, uuid);

    ov_dict_del(self->sessions, id);

    if (self->config.callback.session_completed)
        self->config.callback.session_completed(self->config.callback.userdata,
                                                id, OV_ICE_FAILED);

error:
    return;
}

/*----------------------------------------------------------------------------*/

static void session_state(void *userdata, const char *uuid,
                          ov_ice_proxy_generic_state state) {

    ov_ice_proxy_vocs *self = ov_ice_proxy_vocs_cast(userdata);
    if (!self || !uuid)
        goto error;

    if (self->config.callback.session_completed)
        self->config.callback.session_completed(self->config.callback.userdata,
                                                uuid, (ov_ice_state)state);

error:
    return;
}

/*----------------------------------------------------------------------------*/

struct container_talk {

    const uint8_t *ptr;
    size_t len;

    Session *session;
};

/*----------------------------------------------------------------------------*/

static bool send_to_loop(const void *key, void *val, void *data) {

    if (!key)
        return true;

    const ov_mc_loop_data *loopdata = val;
    const struct container_talk *container = data;
    Session *session = container->session;

    struct sockaddr_storage sa = {0};
    socklen_t length = 0;
    uint64_t failed = 0;
    int error = EDESTADDRREQ;

    if (ov_mc_sender_address(session->local.sa.ss_family, &loopdata->socket,
                             &sa, &length)) {

        if (ov_mc_sender_send(&session->sender, session->socket,
                              &session->local, &sa, length, container->ptr,
                              container->len))
            return true;

        error = errno;
    }

    if (ov_mc_sender_log_due(&session->proxy->not_sent, &failed)) {

        char errbuf[128] = {0};
        ov_log_error("Audio of session %s was not sent to loop %s at %s:%i: %s "
                     "(%" PRIu64 " frames of all sessions since the last "
                     "message)",
                     session->id, loopdata->name, loopdata->socket.host,
                     loopdata->socket.port,
                     ov_arch_strerror(error, errbuf, sizeof(errbuf)), failed);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static void stream_io(void *userdata, const char *session_id, int stream_id,
                      uint8_t *buffer, size_t size) {

    ov_ice_proxy_vocs *self = ov_ice_proxy_vocs_cast(userdata);
    if (!self || !session_id || !buffer || (size < 12))
        goto error;
    if (0 != stream_id)
        goto ignore;

    Session *session = ov_dict_get(self->sessions, session_id);
    if (!session)
        goto ignore;

    /* Ignore RFC 5761 RTCP packet types 192..223 */
    if ((buffer[1] >= 192) && (buffer[1] <= 223))
        goto ignore;

    struct container_talk container = (struct container_talk){

        .ptr = buffer, .len = size, .session = session};

    ov_dict_for_each(session->talk, &container, send_to_loop);

ignore:
error:
    return;
}

/*----------------------------------------------------------------------------*/

static bool candidates_send(void *userdata, ov_value *out) {

    ov_ice_proxy_vocs *self = ov_ice_proxy_vocs_cast(userdata);
    if (!self || !out)
        goto error;

    if (self->config.callback.send_candidate)
        return self->config.callback.send_candidate(
            self->config.callback.userdata, out);

error:
    ov_value_free(out);
    return false;
}

/*----------------------------------------------------------------------------*/

static void end_of_candidates_send(void *userdata, const char *session_id) {

    ov_ice_proxy_vocs *self = ov_ice_proxy_vocs_cast(userdata);
    if (!self || !session_id)
        goto error;

    if (self->config.callback.send_end_of_candidates)
        self->config.callback.send_end_of_candidates(
            self->config.callback.userdata, session_id);

error:
    return;
}

/*----------------------------------------------------------------------------*/

ov_ice_proxy_vocs *ov_ice_proxy_vocs_create(ov_ice_proxy_vocs_config config) {

    ov_ice_proxy_vocs *self = NULL;

    if (!ov_ptr_valid(config.loop, "Cannot create ICE Proxy - no loop"))
        goto error;

    if (internal_host_is_wildcard(config.socket.internal.host)) {
        ov_log_error("Cannot create ICE Proxy - internal RTP socket needs "
                     "the address of an internal interface, not '%s' "
                     "(empty or wildcard binds to all interfaces)",
                     config.socket.internal.host);
        goto error;
    }

    if (ov_ice_candidate_ip_is_allowed(config.socket.internal.host, true)) {
        ov_log_warning("ICE Proxy internal RTP socket is bound to public IP "
                       "'%s' — internal RTP is unauthenticated and must be "
                       "isolated to trusted mixers",
                       config.socket.internal.host);
    }

    config.proxy.loop = config.loop;

    self = calloc(1, sizeof(ov_ice_proxy_vocs));
    if (!self)
        goto error;

    self->magic_bytes = OV_ICE_PROXY_VOCS_MAGIC_BYTES;

    config.proxy.callbacks.userdata = self;
    config.proxy.callbacks.session.drop = session_drop;
    config.proxy.callbacks.session.state = session_state;
    config.proxy.callbacks.stream.io = stream_io;
    config.proxy.callbacks.candidate.send = candidates_send;
    config.proxy.callbacks.candidate.end_of_candidates = end_of_candidates_send;

    self->config = config;

    if (config.multiplexing) {
        self->proxy = ov_ice_proxy_multiplexing_create(config.proxy);
    } else {

        self->proxy = ov_ice_proxy_dynamic_create(config.proxy);
    }

    if (!ov_ptr_valid(self->proxy,
                      "Cannot create ICE Proxy - Could not create Proxy"))
        goto error;

    ov_dict_config d_config = ov_dict_string_key_config(255);
    d_config.value.data_function.free = session_free;

    self->sessions = ov_dict_create(d_config);
    if (!ov_ptr_valid(self->sessions,
                      "Cannot create ICE Proxy - Could not create sessions db"))
        goto error;

    return self;
error:
    ov_ice_proxy_vocs_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_ice_proxy_vocs *ov_ice_proxy_vocs_free(ov_ice_proxy_vocs *self) {

    if (!ov_ice_proxy_vocs_cast(self))
        goto error;

    /* The proxy drops its sessions, which drops them here as well */
    self->proxy = ov_ice_proxy_generic_free(self->proxy);

    ov_dict *sessions = self->sessions;
    self->sessions = NULL;
    sessions = ov_dict_free(sessions);

    self->magic_bytes = 0;
    self = ov_data_pointer_free(self);
error:
    return self;
}

/*----------------------------------------------------------------------------*/

ov_ice_proxy_vocs *ov_ice_proxy_vocs_cast(const void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) != OV_ICE_PROXY_VOCS_MAGIC_BYTES)
        return NULL;

    return (ov_ice_proxy_vocs *)data;
}

/*----------------------------------------------------------------------------*/

ov_ice_proxy_vocs_config
ov_ice_proxy_vocs_config_from_value(const ov_value *input) {

    ov_ice_proxy_vocs_config out = {0};

    if (ov_ptr_valid(input, "Cannot read ICE proxy vocs config - no config")) {

        const ov_value *config = ov_value_object_get(input, OV_KEY_PROXY);
        if (!config)
            config = input;

        out.socket.internal = ov_socket_configuration_from_value(
            ov_value_pointer_get(config, "/" OV_KEY_INTERNAL),
            (ov_socket_configuration){0});

        out.proxy = ov_ice_proxy_generic_config_from_value(config);

        const ov_value *mux =
            ov_value_pointer_get(config, "/" OV_KEY_MULTIPLEXING);
        out.multiplexing = !ov_value_is_false(mux);
    }

    return out;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      EXTERNAL FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/*----------------------------------------------------------------------------*/

ov_ice_proxy_vocs_session_data
ov_ice_proxy_vocs_create_session(ov_ice_proxy_vocs *self) {

    ov_sdp_session *sdp = NULL;

    ov_ice_proxy_vocs_session_data data = {0};

    if (!self)
        goto error;

    sdp = ov_sdp_parse(OV_ICE_PROXY_VOCS_DEFAULT_SDP,
                       strlen(OV_ICE_PROXY_VOCS_DEFAULT_SDP));

    if (!sdp)
        goto error;

    const char *id = ov_ice_proxy_generic_create_session(self->proxy, sdp);
    if (!id)
        goto error;

    data.ssrc = ov_ice_proxy_generic_stream_get_ssrc(self->proxy, id, 0);
    ov_id_set(data.uuid, id);
    data.desc = sdp;

    /* id is the one of the session of the proxy: freed with it, also by
     * create_session failed (session_free drops it in the proxy) */
    Session *session = create_session(self, data.uuid);
    if (!session) {
        ov_ice_proxy_generic_drop_session(self->proxy, data.uuid);
        goto error;
    }

    data.proxy = session->local;

    return data;
error:
    sdp = ov_sdp_session_free(sdp);
    return (ov_ice_proxy_vocs_session_data){0};
}

/*----------------------------------------------------------------------------*/

bool ov_ice_proxy_vocs_drop_session(ov_ice_proxy_vocs *self, const char *uuid) {

    if (!self || !uuid)
        return false;
    return ov_dict_del(self->sessions, uuid);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_proxy_vocs_drop_sessions(ov_ice_proxy_vocs *self) {

    if (!ov_ice_proxy_vocs_cast(self) || !self->sessions)
        return false;

    /* A session freed drops it in the proxy, which reports the drop
     * (session_drop): with the new empty dict it is not known there. */

    ov_dict_config d_config = ov_dict_string_key_config(255);
    d_config.value.data_function.free = session_free;

    ov_dict *sessions = ov_dict_create(d_config);
    if (!sessions)
        return false;

    ov_dict *old = self->sessions;
    self->sessions = sessions;
    old = ov_dict_free(old);

    return true;
}

/*----------------------------------------------------------------------------*/

size_t ov_ice_proxy_vocs_count_sessions(const ov_ice_proxy_vocs *self) {

    if (!ov_ice_proxy_vocs_cast(self))
        return 0;

    return (size_t)ov_dict_count(self->sessions);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_proxy_vocs_update_answer(ov_ice_proxy_vocs *self,
                                     const char *session_id,
                                     ov_sdp_session *sdp) {

    if (!self || !session_id || !sdp)
        return false;
    return ov_ice_proxy_generic_update_session(self->proxy, session_id, sdp);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_proxy_vocs_candidate_in(ov_ice_proxy_vocs *self,
                                    const char *session_id, uint32_t stream_id,
                                    const ov_ice_candidate *candidate) {

    if (!self || !session_id || !candidate)
        goto error;
    return ov_ice_proxy_generic_stream_candidate_in(self->proxy, session_id,
                                                    stream_id, candidate);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_proxy_vocs_end_of_candidates_in(ov_ice_proxy_vocs *self,
                                            const char *session_id,
                                            uint32_t stream_id) {

    if (!self || !session_id)
        goto error;
    return ov_ice_proxy_generic_stream_end_of_candidates_in(
        self->proxy, session_id, stream_id);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_proxy_vocs_talk(ov_ice_proxy_vocs *self, const char *session_id,
                            bool on, ov_mc_loop_data data) {

    bool result = false;

    if (!self || !session_id || (0 == data.name[0]))
        goto error;

    Session *session = ov_dict_get(self->sessions, session_id);
    if (!session)
        goto error;

    if (!on) {

        result = ov_dict_del(session->talk, data.name);

    } else {

        if ((0 == data.socket.host[0]) || (0 == data.socket.port))
            goto error;

        ov_mc_loop_data *t_data = calloc(1, sizeof(ov_mc_loop_data));

        if (t_data) {

            *t_data = data;

            char *key = strdup(data.name);

            if (!key || !ov_dict_set(session->talk, key, t_data, NULL)) {
                t_data = ov_data_pointer_free(t_data);
                key = ov_data_pointer_free(key);
            } else {
                result = true;
            }
        }
    }

    return result;

error:
    return false;
}
