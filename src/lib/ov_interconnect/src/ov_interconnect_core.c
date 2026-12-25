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
        @file           ov_interconnect_core.c
        @author         Töpfer, Markus

        @date           2026-01-15

        Core lifecycle, configuration, session maps and loop definitions.

        ------------------------------------------------------------------------
*/
#include "ov_interconnect_internal.h"
#include "ov_interconnect_session_internal.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <ov_app/ov_peer_login.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_utils.h>
#include <ov_encryption/ov_sdes_srtp.h>

static bool media_remote_key(char *buf, size_t size,
                             const ov_socket_data *remote) {

    if (!buf || !remote)
        return false;

    // the host is not terminated if it fills the buffer
    if (!memchr(remote->host, 0, OV_HOST_NAME_MAX))
        return false;

    /* A media socket of both stacks reports an IPv4 remote as
     * ::ffff:a.b.c.d, the peer tells a.b.c.d: one key for both. */

    const char *host = remote->host;
    char v4[INET_ADDRSTRLEN] = {0};
    struct in6_addr v6 = {0};

    if ((1 == inet_pton(AF_INET6, host, &v6)) && IN6_IS_ADDR_V4MAPPED(&v6) &&
        inet_ntop(AF_INET, &v6.s6_addr[12], v4, sizeof(v4))) {
        host = v4;
    }

    int r = snprintf(buf, size, "%s:%i", host, remote->port);

    return ((r > 0) && ((size_t)r < size));
}

/*----------------------------------------------------------------------------*/

ov_interconnect_session *
ov_interconnect_i_get_session_by_media_remote(ov_interconnect *self, ov_socket_data *remote) {

    char buf[OV_HOST_NAME_MAX + 20] = {0};

    if (!self || !media_remote_key(buf, sizeof(buf), remote))
        goto error;

    return ov_dict_get(self->session.by_media_remote, buf);
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* The media address is the address of the session which registered it. It
 * is left alone if some other session is the owner of it. */
static bool drop_session_by_media_remote(ov_interconnect *self,
                                         const ov_interconnect_session *session,
                                         ov_socket_data *remote) {

    char buf[OV_HOST_NAME_MAX + 20] = {0};

    if (!self || !session || !media_remote_key(buf, sizeof(buf), remote))
        goto error;

    if (session != ov_dict_get(self->session.by_media_remote, buf))
        goto error;

    return ov_dict_del(self->session.by_media_remote, buf);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_interconnect_session *
ov_interconnect_i_get_session_by_signaling_socket(ov_interconnect *self, int socket) {

    if (!self)
        goto error;

    return ov_dict_get(self->session.by_signaling, (void *)(intptr_t)socket);
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* Drops the session of the socket out of both dicts, the connection is left
 * as it is. */
bool ov_interconnect_i_drop_session_by_signaling_socket(ov_interconnect *self,
                                             int socket) {

    if (!self)
        goto error;

    ov_interconnect_session *session = ov_dict_remove(
        self->session.by_signaling, (void *)(intptr_t)socket);

    if (!session)
        goto error;

    ov_socket_data media = ov_interconnect_session_get_media_remote(session);
    drop_session_by_media_remote(self, session, &media);

    session = ov_interconnect_session_free(session);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

Peer *ov_interconnect_i_peer_get(ov_interconnect *self, int socket) {

    if (!self)
        return NULL;

    return ov_dict_get(self->peers, (void *)(intptr_t)socket);
}

/*----------------------------------------------------------------------------*/

/* A peer holds a part of the key its keepalives are signed with: cleansed
 * before the memory is given back */
static void *peer_free(void *data) {

    Peer *peer = data;

    if (peer) {
        OPENSSL_cleanse(peer, sizeof(*peer));
        free(peer);
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

Peer *ov_interconnect_i_peer_create(ov_interconnect *self, int socket) {

    if (!self || (socket < 0))
        return NULL;

    Peer *peer = ov_interconnect_i_peer_get(self, socket);
    if (peer)
        return peer;

    peer = calloc(1, sizeof(Peer));
    if (!peer)
        return NULL;

    if (!ov_dict_set(self->peers, (void *)(intptr_t)socket, peer, NULL))
        peer = peer_free(peer);

    return peer;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_i_peer_is_registered(ov_interconnect *self, int socket) {

    Peer *peer = ov_interconnect_i_peer_get(self, socket);
    return (peer && peer->registered);
}

/*----------------------------------------------------------------------------*/

/* Whether pass is the password secret. The time of the comparison does not
 * tell how many characters of the password are right (see
 * ov_peer_login_check), nor whether there is a secret at all. */
static bool secret_matches(const char *secret, const char *pass) {

    if (!secret || !pass)
        return false;

    size_t size = strnlen(secret, OV_INTERCONNECT_PASSWORD_MAX);

    // no password, or some password without terminator, is no login
    bool usable = (0 != size) && (size < OV_INTERCONNECT_PASSWORD_MAX);

    if (!usable)
        size = 0;

    unsigned char h_pass[SHA256_DIGEST_LENGTH] = {0};
    unsigned char h_cfg[SHA256_DIGEST_LENGTH] = {0};

    SHA256((const unsigned char *)pass, strlen(pass), h_pass);
    SHA256((const unsigned char *)secret, size, h_cfg);

    bool match = (0 == CRYPTO_memcmp(h_pass, h_cfg, sizeof(h_pass)));
    OPENSSL_cleanse(h_pass, sizeof(h_pass));
    OPENSSL_cleanse(h_cfg, sizeof(h_cfg));
    return usable && match;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_i_password_is_valid(const ov_interconnect *self, const char *pass) {

    if (!self || !pass)
        return false;

    return secret_matches(self->command_password, pass);
}

/*----------------------------------------------------------------------------*/

const Identity *ov_interconnect_i_authenticate(const ov_interconnect *self,
                                               const char *name,
                                               const char *pass) {

    if (!self || !name || !pass)
        return NULL;

    const Identity *identity = self->legacy;

    if (!identity)
        identity = ov_dict_get(self->identities, name);

    // a name which is not known takes the time of one which is
    bool match = secret_matches(identity ? identity->password : "", pass);

    return match ? identity : NULL;
}

/*----------------------------------------------------------------------------*/

static bool first_identity(const void *key, void *val, void *data) {

    const Identity **out = data;

    if (key && !*out)
        *out = val;

    return true;
}

/*----------------------------------------------------------------------------*/

const Identity *ov_interconnect_i_server_identity(const ov_interconnect *self) {

    const Identity *identity = NULL;

    if (!self)
        return NULL;

    if (self->legacy)
        return self->legacy;

    // exactly one (load_identities)
    ov_dict_for_each(self->identities, &identity, first_identity);
    return identity;
}

/*----------------------------------------------------------------------------*/

void *ov_interconnect_i_identity_free(void *data) {

    Identity *identity = data;

    if (!identity)
        return NULL;

    identity->loops = ov_dict_free(identity->loops);
    OPENSSL_cleanse(identity->password, sizeof(identity->password));
    free(identity);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool identity_allows(const Identity *identity, const char *name) {

    if (!identity || !name)
        return false;

    return !identity->loops || ov_dict_is_set(identity->loops, name);
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_i_loop_allowed(Peer *peer, int socket, const char *name) {

    if (!peer || !name)
        return false;

    if (identity_allows(peer->identity, name))
        return true;

    const uint64_t now = ov_time_get_current_time_usecs();

    if (peer->refused.logged &&
        ((now < peer->refused.last_usec) ||
         (now - peer->refused.last_usec < IMPL_REFUSED_LOG_INTERVAL_USEC))) {

        peer->refused.suppressed++;
        return false;
    }

    ov_log_error("loop |%.255s| is not a loop of peer |%s| at %i - refused "
                 "(%" PRIu64 " more loops refused without message)",
                 ov_string_sanitize(name),
                 peer->identity ? peer->identity->name : "", socket,
                 peer->refused.suppressed);

    peer->refused.suppressed = 0;
    peer->refused.last_usec = now;
    peer->refused.logged = true;
    return false;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_unconnected_add(Unconnected *loops, const char *name) {

    if (!loops || !name)
        return;

    loops->count++;

    const size_t used = strlen(loops->names);
    const char *text = ov_string_sanitize(name);
    const char *separator = (0 == used) ? "" : ", ";

    // whole names only, unless it is the first one
    if ((0 == used) ||
        (used + strlen(separator) + strlen(text) < sizeof(loops->names)))
        snprintf(loops->names + used, sizeof(loops->names) - used, "%s%s",
                 separator, text);
}

/*----------------------------------------------------------------------------*/

struct unconnected_search {

    const Identity *identity;
    const ov_interconnect_session *session;
    Unconnected *loops;
};

/*----------------------------------------------------------------------------*/

static bool find_unconnected(const void *key, void *val, void *data) {

    UNUSED(val);

    struct unconnected_search *search = data;

    // (those which are not for this remote were not asked for)
    if (key && identity_allows(search->identity, key) &&
        !ov_dict_is_set(search->session->loops, key))
        ov_interconnect_i_unconnected_add(search->loops, key);

    return true;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_unconnected_find(ov_interconnect *self, const Peer *peer,
                                        const ov_interconnect_session *session,
                                        Unconnected *loops) {

    if (!self || !peer || !session || !loops)
        return;

    struct unconnected_search search = {
        .identity = peer->identity, .session = session, .loops = loops};

    ov_dict_for_each(self->loops, &search, find_unconnected);
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_i_unconnected_log(Peer *peer, int socket,
                                       const char *reason,
                                       const Unconnected *loops) {

    if (!peer || !reason || !loops || (0 == loops->count))
        return false;

    const uint64_t now = ov_time_get_current_time_usecs();

    if (peer->unconnected.logged && (now >= peer->unconnected.last_usec) &&
        (now - peer->unconnected.last_usec <
         IMPL_UNCONNECTED_LOG_INTERVAL_USEC))
        return false;

    ov_log_warning("%zu loops without audio at the connection %i with |%s|, "
                   "%s: %s",
                   loops->count, socket,
                   peer->identity ? peer->identity->name : "", reason,
                   loops->names);

    peer->unconnected.last_usec = now;
    peer->unconnected.logged = true;
    return true;
}

/*----------------------------------------------------------------------------*/

struct identity_sessions {

    ov_interconnect *self;
    const Identity *identity;
    uint64_t count;
    bool probe;
};

/*----------------------------------------------------------------------------*/

static bool identity_session(const void *key, void *val, void *data) {

    struct identity_sessions *sessions = data;

    if (!key)
        return true;

    Peer *peer =
        ov_interconnect_i_peer_get(sessions->self, (int)(intptr_t)key);

    if (!peer || (peer->identity != sessions->identity))
        return true;

    sessions->count++;

    if (sessions->probe)
        ov_interconnect_session_i_probe(val);

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_i_session_allowed(ov_interconnect *self,
                                       const Identity *identity) {

    if (!self || !identity)
        return false;

    struct identity_sessions sessions = {.self = self, .identity = identity};

    ov_dict_for_each(self->session.by_signaling, &sessions, identity_session);

    if (sessions.count < identity->sessions)
        return true;

    /* The remote of one of them may be the one which asks: its connection
     * dropped without a close, and it connected again. */
    sessions.probe = true;
    ov_dict_for_each(self->session.by_signaling, &sessions, identity_session);

    return false;
}



/* The address of a host as bytes: an IPv4 address mapped into IPv6
 * (::ffff:a.b.c.d, as a dual stack socket reports an IPv4 peer) is the
 * IPv4 address. false for anything which is no IP address. */
static bool host_address(const char *host, uint8_t out[16], size_t *len) {

    struct in_addr v4 = {0};
    struct in6_addr v6 = {0};

    if (1 == inet_pton(AF_INET, host, &v4)) {
        memcpy(out, &v4, 4);
        *len = 4;
        return true;
    }

    if (1 != inet_pton(AF_INET6, host, &v6))
        return false;

    if (IN6_IS_ADDR_V4MAPPED(&v6)) {
        memcpy(out, &v6.s6_addr[12], 4);
        *len = 4;
    } else {
        memcpy(out, &v6, 16);
        *len = 16;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Same host, whichever way the address is written. Names, or addresses
 * with a scope, are compared as strings. Both strings are terminated. */
static bool same_host(const char *a, const char *b) {

    uint8_t addr_a[16] = {0};
    uint8_t addr_b[16] = {0};
    size_t len_a = 0;
    size_t len_b = 0;

    if (!a || !b || (0 == a[0]) || (0 == b[0]))
        return false;

    if (host_address(a, addr_a, &len_a) && host_address(b, addr_b, &len_b))
        return (len_a == len_b) && (0 == memcmp(addr_a, addr_b, len_a));

    return (0 == strcmp(a, b));
}

/*----------------------------------------------------------------------------*/

static bool address_is_loopback(const uint8_t *address, size_t len) {

    static const uint8_t v6[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};

    if (4 == len)
        return (127 == address[0]);

    return (0 == memcmp(address, v6, sizeof(v6)));
}

/*----------------------------------------------------------------------------*/

/* No address of some instance: unspecified, multicast, broadcast, reserved */
static bool address_is_no_host(const uint8_t *address, size_t len) {

    static const uint8_t zero[16] = {0};

    if (4 == len)
        return (0 == address[0]) || (224 <= address[0]);

    return (0 == memcmp(address, zero, sizeof(zero))) || (0xff == address[0]);
}

/*----------------------------------------------------------------------------*/

static bool address_in_network(const uint8_t *address, const uint8_t *network,
                               uint8_t prefix) {

    const size_t bytes = prefix / 8;
    const uint8_t bits = prefix % 8;

    if (0 != memcmp(address, network, bytes))
        return false;

    if (0 == bits)
        return true;

    const uint8_t mask = (uint8_t)(0xff << (8 - bits));

    return ((address[bytes] & mask) == (network[bytes] & mask));
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_i_media_address_allowed(const Identity *identity,
                                             const ov_socket_data *signaling,
                                             const char *host) {

    uint8_t media[16] = {0};
    uint8_t remote[16] = {0};
    size_t media_len = 0;
    size_t remote_len = 0;

    if (!signaling || !host || !memchr(signaling->host, 0, OV_HOST_NAME_MAX))
        return false;

    if (!host_address(host, media, &media_len) ||
        !host_address(signaling->host, remote, &remote_len))
        return false;

    if (address_is_no_host(media, media_len))
        return false;

    // datagrams sent there would stay at this host
    if (address_is_loopback(media, media_len) &&
        !address_is_loopback(remote, remote_len))
        return false;

    if ((media_len == remote_len) && (0 == memcmp(media, remote, media_len)))
        return true;

    return identity && identity->media.set &&
           (media_len == identity->media.length) &&
           address_in_network(media, identity->media.address,
                              identity->media.prefix);
}

/*----------------------------------------------------------------------------*/

/* The media address a peer tells is its own word. It is backed if it is on
 * the host the peer's signaling connection comes from. Peers may tell
 * another host (NAT, another interface), hence an address which is not
 * backed is taken as well - but must not keep the peer which is on that
 * host from its media. */
static bool media_claim_backed(int signaling_socket,
                               const ov_socket_data *media) {

    ov_socket_data remote = {0};

    if (!media || (0 > signaling_socket) ||
        !memchr(media->host, 0, sizeof(media->host)) ||
        !ov_socket_get_data(signaling_socket, NULL, &remote)) {
        return false;
    }

    remote.host[sizeof(remote.host) - 1] = 0;

    return same_host(remote.host, media->host);
}

/*----------------------------------------------------------------------------*/

/* A session with the media address of `config` exists, `socket` asks for
 * one as well. Any registered peer could claim the media address of
 * another peer first and so block its session, hence the new claim wins if
 * it is backed - but only over a claim which is neither backed nor in use:
 * a peer behind a NAT, or with media on another interface, tells some
 * address which is not backed, and keeps it once its handshake with that
 * address is done. Some other peer on that host must not take it then. */
static bool media_claim_overrides(ov_interconnect_session *existing,
                                  int socket,
                                  const ov_interconnect_session_config *config) {

    if (!existing || !config || !media_claim_backed(socket, &config->remote.media))
        return false;

    if (ov_interconnect_session_i_handshaked(existing))
        return false;

    ov_socket_data media = ov_interconnect_session_get_media_remote(existing);

    return !media_claim_backed(
        ov_interconnect_session_get_signaling_socket(existing), &media);
}

/*----------------------------------------------------------------------------*/

/* A session which lost its media address is dropped together with its
 * connection: the peer learns it is gone and starts again with the
 * register (client role), instead of keeping a connection without media. */
static void evict_session(ov_interconnect *self, int socket) {

    ov_interconnect_i_drop_session_by_signaling_socket(self, socket);
    ov_app_close(self->app.signaling, socket);
}

/*----------------------------------------------------------------------------*/

/* One session for a connection, one session for a media address.
 *
 * A second session of the same connection replaced the first within the
 * dict of the connections, which freed it, but left it within the dict of
 * the media addresses. A second session with the media address of some
 * other connection took over the media of it - unless the address is the
 * one the second connection comes from, and the first session neither
 * comes from there nor uses the address yet (media_claim_overrides): the
 * first session and its connection are dropped then, once the new session
 * exists. */
ov_interconnect_session *
ov_interconnect_i_session_create(ov_interconnect *self, ov_interconnect_session_config config,
               int socket) {

    char buf[OV_HOST_NAME_MAX + 20] = {0};
    char *key = NULL;
    ov_interconnect_session *session = NULL;

    if (!self)
        goto error;

    if (!media_remote_key(buf, sizeof(buf), &config.remote.media))
        goto error;

    if (ov_interconnect_i_get_session_by_signaling_socket(self, socket)) {
        ov_log_error("session of connection %i exists", socket);
        goto error;
    }

    ov_interconnect_session *existing =
        ov_dict_get(self->session.by_media_remote, buf);

    if (existing && !media_claim_overrides(existing, socket, &config)) {

        /* Any registered peer may claim the address again and again: the
         * first claim is logged, the next ones once per interval */
        uint64_t suppressed = 0;
        if (ov_interconnect_session_i_claim_log_due(
                existing, ov_time_get_current_time_usecs(), &suppressed)) {
            ov_log_error("media address %s is the address of some other "
                         "session (%" PRIu64 " more claims without message)",
                         buf, suppressed);
        }

        /* The peer of a session which uses the address might be the one
         * which asks: its connection dropped without a close, and it
         * connected again. Its old session would keep the address until
         * its keepalives are missed (about 150 s by default) - it is
         * probed now, and reset within seconds if nobody answers. */
        if (ov_interconnect_session_i_handshaked(existing))
            ov_interconnect_session_i_probe(existing);

        goto error;
    }

    ov_socket_get_data(socket, NULL, &config.remote.signaling);

    session = ov_interconnect_session_create(config);
    if (!session)
        goto error;

    key = ov_string_dup(buf);
    if (!key)
        goto error;

    /* The new session is in both dicts before the one it takes the
     * address of is evicted: it was evicted first, and if one of the dicts
     * failed, both peers had no session. */

    if (!ov_dict_set(self->session.by_signaling, (void *)(intptr_t)socket,
                     session, NULL))
        goto error;

    // the existing one, if any, is replaced - not freed by the dict
    if (!ov_dict_set(self->session.by_media_remote, key, session, NULL)) {

        // ours again (removed, not freed by the dict)
        ov_dict_remove(self->session.by_signaling, (void *)(intptr_t)socket);
        goto error;
    }

    // owned by the dict
    key = NULL;

    if (existing) {

        int other = ov_interconnect_session_get_signaling_socket(existing);

        ov_log_error("media address %s claimed by connection %i, which is "
                     "on that host - connection %i is not and is closed",
                     buf, socket, other);

        /* The address is the one of the new session by now: the drop
         * leaves it (drop_session_by_media_remote) */
        evict_session(self, other);
        existing = NULL;
    }

    return session;
error:
    ov_data_pointer_free(key);
    ov_interconnect_session_free(session);
    return NULL;
}


/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static bool open_sockets(ov_interconnect *self) {

    if (!self)
        goto error;

    // step 1 open signaling socket

    ov_io_socket_config sig =
        (ov_io_socket_config){.auto_reconnect = true,
                              .socket = self->config.socket.signaling,
                              .callbacks =
                                  (ov_io_callback){
                                      .userdata = self,
                                      .accept = NULL,
                                      .io = NULL, // done in app
                                      .close = ov_interconnect_i_cb_signaling_close,
                                      .connected = ov_interconnect_i_cb_signaling_connected,
                                  },
                              .ssl = (ov_io_ssl_config){0}};

    if (self->config.socket.client) {

        /* To verify the server with. Not for the listener: ov_io refuses a CA
         * for one which has its certificates from the domains.
         * (the strings are terminated (check_config), sig.ssl is zeroed) */

        snprintf(sig.ssl.domain, sizeof(sig.ssl.domain), "%s",
                 self->config.tls.client.domain);
        snprintf(sig.ssl.ca.file, sizeof(sig.ssl.ca.file), "%s",
                 self->config.tls.client.ca.file);
        snprintf(sig.ssl.ca.path, sizeof(sig.ssl.ca.path), "%s",
                 self->config.tls.client.ca.path);

        /* -1 if the remote is not there yet. The socket of the connection
         * changes with each reconnect, it is set with the connected
         * callback. */

        self->socket.signaling =
            ov_app_open_connection(self->app.signaling, sig);

    } else {

        sig.auto_reconnect = false;
        self->socket.signaling =
            ov_app_open_listener(self->app.signaling, sig);

        if (-1 == self->socket.signaling) {

            ov_log_error("Could not open signaling socket %s:%i",
                         self->config.socket.signaling.host,
                         self->config.socket.signaling.port);

            goto error;

        } else {

            ov_log_info("opened signaling socket %s:%i",
                        self->config.socket.signaling.host,
                        self->config.socket.signaling.port);
        }
    }

    // step 2 open mixer socket

    ov_io_socket_config mixer = (ov_io_socket_config){
        .auto_reconnect = false,
        .socket = self->config.socket.mixer,
        .callbacks = (ov_io_callback){.userdata = self,
                                      .accept = NULL,
                                      .io = NULL, // done in app
                                      .close = ov_interconnect_i_cb_mixer_close,
                                      .connected = NULL},
        .ssl = (ov_io_ssl_config){0}};

    self->socket.mixer = ov_app_open_listener(self->app.mixer, mixer);

    if (-1 == self->socket.mixer) {

        ov_log_error("Could not open mixer socket %s:%i",
                     self->config.socket.mixer.host,
                     self->config.socket.mixer.port);

        goto error;

    } else {

        ov_log_info("opened mixer socket %s:%i", self->config.socket.mixer.host,
                    self->config.socket.mixer.port);
    }

    // step 3 open media socket

    self->socket.media =
        ov_socket_create(self->config.socket.media, false, NULL);

    if (-1 == self->socket.media) {

        ov_log_error("Could not open media socket %s:%i",
                     self->config.socket.media.host,
                     self->config.socket.media.port);

        goto error;
    }

    if (!ov_socket_ensure_nonblocking(self->socket.media))
        goto error;

    if (!ov_event_loop_set(self->config.loop, self->socket.media,
                           OV_EVENT_IO_IN | OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE,
                           self, ov_interconnect_i_io_external_media))
        goto error;

    ov_log_info("opened media socket %s:%i", self->config.socket.media.host,
                self->config.socket.media.port);

    // step 4 open cc socket, if there is one

    if (0 != self->config.socket.cc.host[0]) {

        ov_io_socket_config cc = (ov_io_socket_config){
            .auto_reconnect = false,
            .socket = self->config.socket.cc,
            .callbacks = (ov_io_callback){.userdata = self,
                                      .accept = NULL,
                                      .io = NULL, // done in app
                                      .close = ov_interconnect_i_cb_cc_close,
                                      .connected = NULL},
            .ssl = (ov_io_ssl_config){0}};

        self->socket.cc = ov_app_open_listener(self->app.cc, cc);

        if (-1 == self->socket.cc) {

            ov_log_error("Could not open cc socket %s:%i",
                         self->config.socket.cc.host,
                         self->config.socket.cc.port);

            goto error;
        }

        ov_log_info("opened cc socket %s:%i", self->config.socket.cc.host,
                    self->config.socket.cc.port);
    }

    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool register_events(ov_interconnect *self) {

    if (!self)
        goto error;

    // events interconnect signaling

    if (!ov_app_register(self->app.signaling, "register", self,
                               ov_interconnect_i_event_signaling_register))
        goto error;

    if (!ov_app_register(self->app.signaling, "connect_media", self,
                               ov_interconnect_i_event_signaling_connect_media))
        goto error;

    if (!ov_app_register(self->app.signaling, "connect_loops", self,
                               ov_interconnect_i_event_signaling_connect_loops))
        goto error;

    // events mixer signaling

    if (!ov_app_register(self->app.mixer, "register", self,
                               ov_interconnect_i_event_mixer_register))
        goto error;

    if (!ov_app_register(self->app.mixer, "acquire", self,
                               ov_interconnect_i_event_mixer_acquire))
        goto error;

    // events cc signaling

    if (!ov_app_register(self->app.cc, "register", self,
                               ov_interconnect_i_event_cc_register))
        goto error;

    if (!ov_app_register(self->app.cc, "loop", self,
                               ov_interconnect_i_event_cc_loop))
        goto error;

    if (!ov_app_register(self->app.cc, "restart", self,
                               ov_interconnect_i_event_cc_restart))
        goto error;

    /*
        if (!ov_app_register(
            self->app.mixer,
            "forward",
            self,
            event_mixer_forward)) goto error;
    */
    if (!ov_app_register(self->app.mixer, "join", self, ov_interconnect_i_event_mixer_join))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* Whether host is a loopback address, or none (the default, localhost) */
static bool internal_host_is_loopback(const char *host) {

    if (!host || (0 == host[0]) || (0 == strcmp(host, "localhost")))
        return true;

    struct in_addr v4 = {0};
    if (1 == inet_pton(AF_INET, host, &v4))
        return 127 == (ntohl(v4.s_addr) >> 24);

    struct in6_addr v6 = {0};
    if (1 != inet_pton(AF_INET6, host, &v6)) return false;

    if (IN6_IS_ADDR_LOOPBACK(&v6)) return true;

    return IN6_IS_ADDR_V4MAPPED(&v6) && (127 == v6.s6_addr[12]);
}

/*----------------------------------------------------------------------------*/

static bool string_is_terminated(const char *string, size_t size) {

    return (NULL != memchr(string, 0, size));
}

/*----------------------------------------------------------------------------*/

/* Each reason for which the instance is not created is to be found within
 * the log. */
static bool check_config(ov_interconnect_config *config) {

    if (!config->loop || !config->io) {
        ov_log_error("interconnect config without eventloop or io.");
        goto error;
    }

    if (!string_is_terminated(config->name, sizeof(config->name)) ||
        !string_is_terminated(config->password, sizeof(config->password)) ||
        !string_is_terminated(config->tls.domains,
                              sizeof(config->tls.domains)) ||
        !string_is_terminated(config->tls.client.domain,
                              sizeof(config->tls.client.domain)) ||
        !string_is_terminated(config->tls.client.ca.file,
                              sizeof(config->tls.client.ca.file)) ||
        !string_is_terminated(config->tls.client.ca.path,
                              sizeof(config->tls.client.ca.path)) ||
        !string_is_terminated(config->mixer_process.binary,
                              sizeof(config->mixer_process.binary)) ||
        !string_is_terminated(config->mixer_process.password,
                              sizeof(config->mixer_process.password)) ||
        !string_is_terminated(config->mixer_process.control,
                              sizeof(config->mixer_process.control)) ||
        !string_is_terminated(config->command.password,
                              sizeof(config->command.password)) ||
        !string_is_terminated(config->socket.signaling.host,
                              OV_HOST_NAME_MAX) ||
        !string_is_terminated(config->socket.media.host, OV_HOST_NAME_MAX) ||
        !string_is_terminated(config->socket.internal.host, OV_HOST_NAME_MAX) ||
        !string_is_terminated(config->socket.mixer.host, OV_HOST_NAME_MAX) ||
        !string_is_terminated(config->socket.cc.host, OV_HOST_NAME_MAX)) {

        ov_log_error("interconnect config with some string without "
                     "terminator (too long).");
        goto error;
    }

    if (0 == config->socket.signaling.host[0]) {
        ov_log_error("interconnect config without signaling socket.");
        goto error;
    }

    if (0 == config->socket.media.host[0]) {
        ov_log_error("interconnect config without media socket.");
        goto error;
    }

    config->socket.media.type = UDP;

    if (0 == config->socket.mixer.host[0]) {
        ov_log_error("interconnect config without mixer socket.");
        goto error;
    }

    if (!ov_peer_login_socket_allowed(&config->socket.mixer, config->plaintext,
                                      "interconnect mixer socket"))
        goto error;

    /* The socket of a loop takes RTP of any port of the host of its mixer
     * or of this address, unauthenticated: on another address than a
     * loopback one, whoever can send from there talks into the loops (and
     * with net.ipv4.conf.*.accept_local, or on other systems, whoever sends
     * with the address of the host as source). */
    if (!internal_host_is_loopback(config->socket.internal.host))
        ov_log_warning("interconnect socket/internal %s is no loopback "
                       "address: the RTP of the loops is unauthenticated, "
                       "use 127.0.0.1 or ::1 (docs/configuration.md)",
                       config->socket.internal.host);

    if (0 == config->name[0]) {
        ov_log_error("interconnect config without name.");
        goto error;
    }

    const bool peers = ov_value_is_object(config->peers) &&
                       (0 != ov_value_object_count(config->peers));

    if (config->peers && !ov_value_is_object(config->peers)) {
        ov_log_error("interconnect config with peers which are no object.");
        goto error;
    }

    if (!peers && (0 == config->password[0])) {
        ov_log_error("interconnect config without peers (and without the "
                     "deprecated password of all instances).");
        goto error;
    }

    if (TLS != config->socket.signaling.type) {

        if (!ov_peer_login_socket_allowed(&config->socket.signaling,
                                          config->plaintext,
                                          "interconnect signaling socket"))
            goto error;

    } else if (config->socket.client &&
               (0 == config->tls.client.ca.file[0]) &&
               (0 == config->tls.client.ca.path[0])) {

        // the io refuses each connection attempt without it
        ov_log_error("interconnect client config without CA file or CA path "
                     "to verify the server.");
        goto error;
    }

    /* Not refused: it was accepted before. But the client verifies the
     * certificate of the server with it, and refuses each one without. */
    if (config->socket.client && (0 == config->dtls.ca.file[0]) &&
        (0 == config->dtls.ca.path[0]))
        ov_log_error("interconnect client config without CA file or CA path "
                     "of the media (tls/dtls): each DTLS handshake will fail, "
                     "there will be no audio.");

    if ((0 != config->socket.cc.host[0]) &&
        !ov_peer_login_socket_allowed(&config->socket.cc, config->plaintext,
                                      "interconnect cc socket"))
        goto error;

    if ((0 != config->socket.cc.host[0]) &&
        (0 == config->command.password[0]) && (0 == config->password[0])) {
        ov_log_error("interconnect config with cc socket, but without "
                     "password file of it (command/password/path).");
        goto error;
    }

    if (config->volume > 100) {
        ov_log_error("interconnect config with volume %" PRIu64 " > 100.",
                     config->volume);
        goto error;
    }

    if (0 == config->mixer_process.password[0]) {
        ov_log_error("interconnect config without password file of the "
                     "mixers (mixer_process/password/path): each process "
                     "on this host could join the loops as mixer.");
        goto error;
    }

    if (0 == config->mixer_process.binary[0])
        snprintf(config->mixer_process.binary,
                 sizeof(config->mixer_process.binary), "%s",
                 OV_INTERCONNECT_MIXER_BINARY);

    /* Without a mixer the instance ran, but no loop was ever mixed. The
     * processes run within another directory: a relative path is made
     * absolute. */

    if (!config->mixer_process.disabled) {

        char binary[PATH_MAX] = {0};

        if (!realpath(config->mixer_process.binary, binary) ||
            !path_is_regular_file(binary) || (0 != access(binary, X_OK))) {
            ov_log_error("interconnect mixer binary %s not found or not "
                         "executable (mixer_process/binary).",
                         config->mixer_process.binary);
            goto error;
        }

        memcpy(config->mixer_process.binary, binary, PATH_MAX);
    }

    if (0 == config->limits.keepalive_trigger_usec)
        config->limits.keepalive_trigger_usec = 30000000;

    /* Media between sites is always DTLS/SRTP: a config (or a caller which
     * left it 0) cannot switch it off */
    config->encryption = true;

    config->dtls.loop = config->loop;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool ensure_srtp_initialized(void) {

    return ov_sdes_srtp_init();
}

/*----------------------------------------------------------------------------*/

/* The password of a file: its first line, without the end of the line. The
 * file is opened as the one of the mixers is: a regular file, no symbolic
 * link. Too long for a password is no password. */
static bool read_password_file(const char *path, char *out, size_t size) {

    char buffer[OV_INTERCONNECT_PASSWORD_MAX + 2] = {0};
    bool result = false;

    if (!path || (0 == path[0]) || !out || (size < 2) ||
        (size > OV_INTERCONNECT_PASSWORD_MAX))
        return false;

    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    struct stat st = {0};

    if ((0 > fd) || (0 != fstat(fd, &st)) || !S_ISREG(st.st_mode))
        goto done;

    size_t total = 0;

    while (total < sizeof(buffer) - 1) {

        ssize_t bytes = read(fd, buffer + total, sizeof(buffer) - 1 - total);

        if (0 == bytes)
            break;

        if (0 > bytes) {
            if (EINTR == errno)
                continue;
            goto done;
        }

        total += (size_t)bytes;
    }

    buffer[total] = 0;

    size_t length = strcspn(buffer, "\r\n");

    // a line which does not end within the buffer is longer than that
    if ((0 == length) || (length >= size) ||
        ((length == total) && (total == sizeof(buffer) - 1)))
        goto done;

    memcpy(out, buffer, length);
    out[length] = 0;
    result = true;

done:
    if (0 <= fd)
        close(fd);

    OPENSSL_cleanse(buffer, sizeof(buffer));
    return result;
}

/*----------------------------------------------------------------------------*/

/* "<ip>" or "<ip>/<prefix length>" */
static bool parse_network(const char *string, Identity *identity) {

    char buffer[OV_HOST_NAME_MAX] = {0};

    if (!string || !identity || (strlen(string) >= sizeof(buffer)))
        return false;

    snprintf(buffer, sizeof(buffer), "%s", string);

    char *prefix = strchr(buffer, '/');
    if (prefix)
        *prefix++ = 0;

    if (!host_address(buffer, identity->media.address,
                      &identity->media.length))
        return false;

    unsigned long bits = identity->media.length * 8;

    if (prefix) {

        char *end = NULL;
        errno = 0;
        bits = strtoul(prefix, &end, 10);

        // 0 bits are each address there is
        if ((0 != errno) || (end == prefix) || (0 != *end) ||
            (prefix[0] < '0') || (prefix[0] > '9') || (0 == bits) ||
            (bits > identity->media.length * 8))
            return false;
    }

    identity->media.prefix = (uint8_t)bits;
    identity->media.set = true;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool add_identity_loop(size_t index, ov_value *item, void *data) {

    UNUSED(index);

    Identity *identity = data;
    const char *name = ov_value_get_string(item);

    if (!identity || !name || (0 == name[0]))
        return false;

    if (ov_dict_is_set(identity->loops, name))
        return true;

    char *key = ov_string_dup(name);

    if (!key || !ov_dict_set(identity->loops, key, NULL, NULL)) {
        ov_data_pointer_free(key);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

struct identity_password {

    const Identity *identity;
    bool used;
};

/*----------------------------------------------------------------------------*/

static bool password_is_used(const void *key, void *val, void *data) {

    struct identity_password *search = data;
    const Identity *other = val;

    if (key && other && (other != search->identity) &&
        (0 == strcmp(other->password, search->identity->password)))
        search->used = true;

    return true;
}

/*----------------------------------------------------------------------------*/

/* One of "peers". Each reason for which it is refused is logged. */
static bool add_identity(const char *key, ov_value *val, void *data) {

    Identity *identity = NULL;
    char *name = NULL;

    ov_interconnect *self = ov_interconnect_cast(data);

    if (!key)
        return true;

    if (!self)
        goto error;

    if ((0 == key[0]) || (strlen(key) >= OV_INTERCONNECT_INTERFACE_NAME_MAX) ||
        !ov_value_is_object(val)) {
        ov_log_error("interconnect peer |%.255s| without valid name or "
                     "config.",
                     ov_string_sanitize(key));
        goto error;
    }

    if ((size_t)ov_dict_count(self->identities) >= OV_INTERCONNECT_PEERS_MAX) {
        ov_log_error("interconnect config with more than %i peers.",
                     OV_INTERCONNECT_PEERS_MAX);
        goto error;
    }

    identity = calloc(1, sizeof(Identity));
    if (!identity)
        goto error;

    snprintf(identity->name, sizeof(identity->name), "%s", key);

    const char *path = ov_value_get_string(
        ov_value_pointer_get(val, "/" OV_KEY_PASSWORD "/" OV_KEY_PATH));

    if (!read_password_file(path, identity->password,
                            sizeof(identity->password))) {
        ov_log_error("interconnect peer |%s|: cannot read a password of "
                     "at most %i characters from its password file %s "
                     "(password/path).",
                     key, OV_INTERCONNECT_PASSWORD_MAX - 1,
                     path ? ov_string_sanitize(path) : "");
        goto error;
    }

    ov_peer_login_check_file(path);

    // a password tells who the remote is
    struct identity_password search = {.identity = identity};
    ov_dict_for_each(self->identities, &search, password_is_used);

    if (search.used) {
        ov_log_error("interconnect peer |%s| has the password of another "
                     "peer.",
                     key);
        goto error;
    }

    const ov_value *loops = ov_value_object_get(val, OV_KEY_LOOPS);

    identity->loops = ov_dict_create(ov_dict_string_key_config(255));

    if (!identity->loops || !ov_value_is_array(loops) ||
        !ov_value_array_for_each(loops, identity, add_identity_loop)) {
        ov_log_error("interconnect peer |%s| without the array of its loop "
                     "names (loops).",
                     key);
        goto error;
    }

    identity->sessions = IMPL_PEER_SESSIONS_DEFAULT;

    const ov_value *sessions = ov_value_object_get(val, "sessions");

    if (sessions &&
        !json_get_uint(sessions, 1, IMPL_LOOP_LANES_MAX, &identity->sessions)) {
        ov_log_error("interconnect peer |%s|: sessions is not a number of "
                     "1 ... %i.",
                     key, IMPL_LOOP_LANES_MAX);
        goto error;
    }

    const ov_value *media = ov_value_object_get(val, OV_KEY_MEDIA);

    if (media && !parse_network(ov_value_get_string(media), identity)) {
        ov_log_error("interconnect peer |%s|: media is neither an IP "
                     "address nor a network (<ip>/<prefix length>).",
                     key);
        goto error;
    }

    name = ov_string_dup(key);

    if (!name || !ov_dict_set(self->identities, name, identity, NULL))
        goto error;

    return true;
error:
    ov_data_pointer_free(name);
    ov_interconnect_i_identity_free(identity);
    return false;
}

/*----------------------------------------------------------------------------*/

/* Who the remotes are and the password of the cc socket, out of the config
 * of the instance (which is checked). */
static bool load_identities(ov_interconnect *self, const ov_value *peers) {

    if (!self)
        goto error;

    const bool cc = (0 != self->config.socket.cc.host[0]);

    if (0 != self->config.command.password[0]) {

        if (!read_password_file(self->config.command.password,
                                self->command_password,
                                sizeof(self->command_password))) {
            ov_log_error("interconnect cannot read a password of at most %i "
                         "characters from the password file of the cc "
                         "socket %s (command/password/path).",
                         OV_INTERCONNECT_PASSWORD_MAX - 1,
                         self->config.command.password);
            goto error;
        }

        ov_peer_login_check_file(self->config.command.password);

    } else {

        if (cc)
            ov_log_warning("interconnect: the cc socket uses the password "
                           "of the instances, which is DEPRECATED - set a "
                           "password file of its own "
                           "(command/password/path).");

        snprintf(self->command_password, sizeof(self->command_password), "%s",
                 self->config.password);
    }

    if (!peers || (0 == ov_value_object_count(peers))) {

        ov_log_warning("interconnect: one password for all instances is "
                       "DEPRECATED - whoever knows it gets each loop, under "
                       "any name. Configure the remote instances (peers), "
                       "each with a password and loops of its own.");

        self->legacy = calloc(1, sizeof(Identity));
        if (!self->legacy)
            goto error;

        self->legacy->legacy = true;
        self->legacy->sessions = IMPL_LOOP_LANES_MAX;
        snprintf(self->legacy->password, sizeof(self->legacy->password), "%s",
                 self->config.password);

        return true;
    }

    if (!ov_value_object_for_each(peers, self, add_identity))
        goto error;

    if (self->config.socket.client && (1 != ov_dict_count(self->identities))) {
        ov_log_error("interconnect client config with more than one peer: "
                     "the only one is its server.");
        goto error;
    }

    if (0 != self->command_password[0]) {

        Identity command = {0};
        snprintf(command.password, sizeof(command.password), "%s",
                 self->command_password);

        struct identity_password search = {.identity = &command};
        ov_dict_for_each(self->identities, &search, password_is_used);
        OPENSSL_cleanse(&command, sizeof(command));

        if (search.used) {
            ov_log_error("interconnect: the password of the cc socket is "
                         "the password of a peer.");
            goto error;
        }
    }

    if (0 != self->config.password[0])
        ov_log_warning("interconnect: the password of the instances is not "
                       "used for the peers configured.");

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_interconnect *ov_interconnect_create(ov_interconnect_config config) {

    ov_interconnect *self = NULL;

    if (!check_config(&config))
        goto error;

    // checked before anything is allocated
    char mixer_login[PATH_MAX] = {0};

    {
        int pw_fd = open(config.mixer_process.password,
                         O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
        struct stat pw_st = {0};
        bool pw_ok = (0 <= pw_fd) && (0 == fstat(pw_fd, &pw_st)) &&
                     S_ISREG(pw_st.st_mode);
        if (0 <= pw_fd) close(pw_fd);

        if (!pw_ok ||
            !realpath(config.mixer_process.password, mixer_login) ||
            !path_is_regular_file(mixer_login) ||
            (0 != access(mixer_login, R_OK))) {
            ov_log_error("interconnect cannot read the password file of the "
                         "mixers %s",
                         config.mixer_process.password);
            goto error;
        }
    }

    self = calloc(1, sizeof(ov_interconnect));
    if (!self)
        goto error;

    self->magic_byte = OV_INTERCONNECT_MAGIC_BYTES;
    self->config = config;

    // read below, and not valid any longer than that
    self->config.peers = NULL;

    /* 0 is a socket: whatever was not opened was closed as socket 0 when
     * the instance was freed. */

    self->socket.signaling = -1;
    self->socket.media = -1;
    self->socket.mixer = -1;
    self->socket.cc = -1;

    self->respawn.timer = OV_TIMER_INVALID;
    self->ignore.timer = OV_TIMER_INVALID;
    self->spare_timer = OV_TIMER_INVALID;
    ov_interconnect_i_spare_timer(self);

    memcpy(self->mixer_login, mixer_login, sizeof(self->mixer_login));

    self->dtls = ov_dtls_create(self->config.dtls);
    if (!self->dtls)
        goto error;

    ov_app_config app_config =
        (ov_app_config){
            .loop = config.loop,
            .io = config.io,
            .events_in_loop = true,
            .callbacks.userdata = self,
            .callbacks.connected = ov_interconnect_i_cb_signaling_connected,
            .callbacks.close = ov_interconnect_i_cb_signaling_close};

    strncat(app_config.name, "INTERCONNECT", OV_HOST_NAME_MAX -1);


    self->app.signaling = ov_app_create(app_config);
    if (!self->app.signaling)
        goto error;

    ov_app_connect_cc(self->app.signaling, self->config.cc);

    app_config =
        (ov_app_config){
            .loop = config.loop,
            .io = config.io,
            .events_in_loop = true,
            .callbacks.userdata = self,
            .callbacks.close = ov_interconnect_i_cb_mixer_close};

    strncat(app_config.name, "INTERCONNECT MIXER", OV_HOST_NAME_MAX -1);

    // only mixers which know the password are listened to
    snprintf(app_config.peer.password_path,
             sizeof(app_config.peer.password_path), "%s", self->mixer_login);

    self->app.mixer = ov_app_create(app_config);
    if (!self->app.mixer)
        goto error;

    ov_app_connect_cc(self->app.mixer, self->config.cc);

    // an app without loop is not created, so no instance was created

    app_config = (ov_app_config){.loop = config.loop,
                                 .io = config.io,
                                 .events_in_loop = true,
                                 .callbacks.userdata = self,
                                 .callbacks.close = ov_interconnect_i_cb_cc_close};

    strncat(app_config.name, "INTERCONNECT CC", OV_HOST_NAME_MAX - 1);

    self->app.cc = ov_app_create(app_config);
    if (!self->app.cc)
        goto error;

    ov_dict_config d_config = ov_dict_string_key_config(255);
    d_config.value.data_function.free = ov_interconnect_loop_free;

    self->loops = ov_dict_create(d_config);
    if (!self->loops)
        goto error;

    d_config = ov_dict_string_key_config(255);
    d_config.value.data_function.free = NULL;

    self->session.by_media_remote = ov_dict_create(d_config);
    if (!self->session.by_media_remote)
        goto error;

    d_config = ov_dict_intptr_key_config(255);
    d_config.value.data_function.free = ov_interconnect_session_free;

    self->session.by_signaling = ov_dict_create(d_config);
    if (!self->session.by_signaling)
        goto error;

    d_config = ov_dict_intptr_key_config(255);
    d_config.value.data_function.free = NULL;

    self->registered = ov_dict_create(d_config);
    if (!self->registered)
        goto error;

    d_config = ov_dict_intptr_key_config(255);
    d_config.value.data_function.free = peer_free;

    self->peers = ov_dict_create(d_config);
    if (!self->peers)
        goto error;

    d_config = ov_dict_string_key_config(OV_INTERCONNECT_PEERS_MAX);
    d_config.value.data_function.free = ov_interconnect_i_identity_free;

    self->identities = ov_dict_create(d_config);
    if (!self->identities)
        goto error;

    if (!load_identities(self, config.peers))
        goto error;

    self->mixers = ov_mixer_registry_create((ov_mixer_registry_config){0});
    if (!self->mixers)
        goto error;

    self->throttle = ov_auth_throttle_create(ov_auth_throttle_config_default());
    if (!self->throttle)
        goto error;

    if (!ov_interconnect_dtls_filter_init())
        goto error;
    self->dtls_filter_init = true;

    if (!ensure_srtp_initialized())
        goto error;

    if (!open_sockets(self))
        goto error;

    if (!register_events(self))
        goto error;

    OPENSSL_cleanse(config.password, sizeof(config.password));
    return self;
error:
    OPENSSL_cleanse(config.password, sizeof(config.password));
    // free gives back what it could not free: the analyzer cannot see the
    // magic bytes it checks
    free(ov_interconnect_free(self));
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool register_pending(const void *key, void *loop, void *data) {

    UNUSED(data);

    if (key && loop)
        ov_interconnect_i_loop_register_pending(loop);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool cb_spare_timer(uint32_t timer, void *data) {

    UNUSED(timer);

    ov_interconnect *self = ov_interconnect_cast(data);
    if (!self)
        return false;

    self->spare_timer = OV_TIMER_INVALID;

    if (self->closing)
        return true;

    ov_interconnect_i_spare_timer(self);
    ov_interconnect_i_mixer_supervise(self);
    ov_interconnect_i_for_each_lane(self->loops, NULL, register_pending);

    // unless its timer does it
    if (OV_TIMER_INVALID == self->ignore.timer)
        ov_interconnect_i_ignore_update(self);

    return true;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_spare_timer(ov_interconnect *self) {

    if (!self || self->closing || (OV_TIMER_INVALID != self->spare_timer))
        return;

    self->spare_timer = ov_event_loop_timer_set(
        self->config.loop, IMPL_SPARE_TIMER_USEC, self, cb_spare_timer);
}

/*----------------------------------------------------------------------------*/

uint32_t ov_interconnect_i_timer_set(ov_interconnect *self, uint64_t usec,
                                     void *data,
                                     bool (*callback)(uint32_t id,
                                                      void *data)) {

    if (!self)
        return OV_TIMER_INVALID;

    uint32_t id =
        ov_event_loop_timer_set(self->config.loop, usec, data, callback);

    if ((OV_TIMER_INVALID != id) || (OV_TIMER_INVALID == self->spare_timer))
        return id;

    ov_event_loop_timer_unset(self->config.loop, self->spare_timer, NULL);
    self->spare_timer = OV_TIMER_INVALID;

    return ov_event_loop_timer_set(self->config.loop, usec, data, callback);
}

/*----------------------------------------------------------------------------*/

ov_interconnect *ov_interconnect_free(ov_interconnect *self) {

    if (!ov_interconnect_cast(self))
        goto error;

    // nothing is started again from here on
    self->closing = true;
    ov_interconnect_i_mixer_stop_all(self);

    if (OV_TIMER_INVALID != self->respawn.timer) {
        ov_event_loop_timer_unset(self->config.loop, self->respawn.timer,
                                  NULL);
        self->respawn.timer = OV_TIMER_INVALID;
    }

    if (OV_TIMER_INVALID != self->spare_timer) {
        ov_event_loop_timer_unset(self->config.loop, self->spare_timer, NULL);
        self->spare_timer = OV_TIMER_INVALID;
    }

    if (OV_TIMER_INVALID != self->ignore.timer) {
        ov_event_loop_timer_unset(self->config.loop, self->ignore.timer, NULL);
        self->ignore.timer = OV_TIMER_INVALID;
    }

    if (-1 != self->socket.media) {
        ov_event_loop_unset(self->config.loop, self->socket.media, NULL);
        close(self->socket.media);
        self->socket.media = -1;
    }

    /* Free event apps BEFORE dicts so open connections/listeners close
     * without invoking callbacks re-entrantly or queuing reconnects. */
    self->app.cc = ov_app_free(self->app.cc);
    self->app.signaling = ov_app_free(self->app.signaling);
    self->app.mixer = ov_app_free(self->app.mixer);

    self->loops = ov_dict_free(self->loops);
    ov_mc_sender_close(&self->sender);
    self->session.by_signaling = ov_dict_free(self->session.by_signaling);
    self->session.by_media_remote = ov_dict_free(self->session.by_media_remote);
    self->peers = ov_dict_free(self->peers);
    self->registered = ov_dict_free(self->registered);
    self->identities = ov_dict_free(self->identities);
    self->legacy = ov_interconnect_i_identity_free(self->legacy);

    self->dtls = ov_dtls_free(self->dtls);
    self->mixers = ov_mixer_registry_free(self->mixers);
    self->throttle = ov_auth_throttle_free(self->throttle);

    if (self->dtls_filter_init) {
        ov_interconnect_dtls_filter_deinit();
        self->dtls_filter_init = false;
    }

    OPENSSL_cleanse(self->config.password, sizeof(self->config.password));
    OPENSSL_cleanse(self->command_password, sizeof(self->command_password));
    self->magic_byte = 0;
    self = ov_data_pointer_free(self);
error:
    return self;
}

/*----------------------------------------------------------------------------*/

ov_interconnect *ov_interconnect_cast(const void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) != OV_INTERCONNECT_MAGIC_BYTES)
        return NULL;

    return (ov_interconnect *)data;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      CONFIG FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/* Copies a string of the config, false if it does not fit: it was cut
 * (some other path or name was used), or copied without terminator. */
static bool config_string(const ov_value *conf, const char *pointer,
                          char *out, size_t size) {

    const ov_value *val = ov_value_pointer_get(conf, pointer);
    if (!val)
        return true;

    const char *str = ov_value_get_string(val);

    if (!str) {
        ov_log_error("interconnect config %s is not a string.", pointer);
        return false;
    }

    if (strlen(str) >= size) {
        ov_log_error("interconnect config %s is longer than %zu characters.",
                     pointer, size - 1);
        return false;
    }

    snprintf(out, size, "%s", str);
    return true;
}

/*----------------------------------------------------------------------------*/

/* A number of the config within its range. The default is used if nothing
 * is configured, anything else which is not such a number is an error. */
static bool config_number(const ov_value *conf, const char *pointer,
                          uint64_t min, uint64_t max, uint64_t *out) {

    const ov_value *val = ov_value_pointer_get(conf, pointer);
    if (!val)
        return true;

    if (!json_get_uint(val, min, max, out)) {

        ov_log_error("interconnect config %s is not a number of %" PRIu64
                     " ... %" PRIu64 ".",
                     pointer, min, max);

        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* A socket of the config. Something configured which is no socket was
 * replaced by the default without a word. */
static bool config_socket(const ov_value *conf, const char *pointer,
                          ov_socket_configuration default_values,
                          ov_socket_configuration *out) {

    const ov_value *val = ov_value_pointer_get(conf, pointer);

    *out = default_values;

    if (!val)
        return true;

    ov_socket_configuration invalid = {0};
    *out = ov_socket_configuration_from_value(val, invalid);

    if (!ov_value_is_object(val) ||
        ((0 == out->host[0]) && (0 == out->port) &&
         (NETWORK_TRANSPORT_TYPE_ERROR == out->type))) {

        ov_log_error("interconnect config %s is not a socket config.",
                     pointer);

        return false;
    }

    // whatever is not set is the default
    *out = ov_socket_configuration_from_value(val, default_values);
    return true;
}

/*----------------------------------------------------------------------------*/

ov_interconnect_config
ov_interconnect_config_from_value(const ov_value *val) {

    ov_interconnect_config config = {0};
    if (!val)
        goto error;

    const ov_value *conf = ov_value_object_get(val, OV_KEY_INTERCONNECT);
    if (!conf)
        conf = val;

    if (ov_value_is_true(
            ov_value_pointer_get(conf, "/" OV_KEY_SOCKET "/" OV_KEY_CLIENT))) {
        config.socket.client = true;
    } else {
        config.socket.client = false;
    }

    config.cc = ov_io_socket_config_from_value(ov_value_object_get(conf, "cc"));

    if (!config_socket(conf, "/" OV_KEY_SOCKET "/" OV_KEY_SIGNALING,
                       (ov_socket_configuration){
                           .type = TLS, .host = "localhost", .port = 11606},
                       &config.socket.signaling))
        goto error;

    /* Not the port of the signaling: one of the two listeners could never
     * be opened with the defaults. TCP: the mixers started by the
     * interconnect connect with TCP (ov_cc_mixer -h -p) */
    if (!config_socket(conf, "/" OV_KEY_SOCKET "/mixer",
                       (ov_socket_configuration){
                           .type = TCP, .host = "localhost", .port = 11609},
                       &config.socket.mixer))
        goto error;

    if (!config_socket(conf, "/" OV_KEY_SOCKET "/" OV_KEY_MEDIA,
                       (ov_socket_configuration){
                           .type = UDP, .host = "localhost", .port = 11607},
                       &config.socket.media))
        goto error;

    if (!config_socket(conf, "/" OV_KEY_SOCKET "/" OV_KEY_INTERNAL,
                       (ov_socket_configuration){
                           .type = UDP, .host = "localhost", .port = 11608},
                       &config.socket.internal))
        goto error;

    /* No cc socket without a config of it. The default was some UDP socket
     * at localhost, which is no socket to listen at: each instance failed
     * to open it. */

    if (!config_socket(conf, "/" OV_KEY_SOCKET "/cc",
                       (ov_socket_configuration){.type = TCP},
                       &config.socket.cc))
        goto error;

    if (!config_string(conf, "/" OV_KEY_TLS "/" OV_KEY_DOMAINS,
                       config.tls.domains, sizeof(config.tls.domains)))
        goto error;

    if (!config_string(conf,
                       "/" OV_KEY_TLS "/" OV_KEY_CLIENT "/" OV_KEY_DOMAIN,
                       config.tls.client.domain,
                       sizeof(config.tls.client.domain)))
        goto error;

    if (!config_string(conf,
                       "/" OV_KEY_TLS "/" OV_KEY_CLIENT "/" OV_KEY_CA_FILE,
                       config.tls.client.ca.file,
                       sizeof(config.tls.client.ca.file)))
        goto error;

    if (!config_string(conf,
                       "/" OV_KEY_TLS "/" OV_KEY_CLIENT "/" OV_KEY_CA_PATH,
                       config.tls.client.ca.path,
                       sizeof(config.tls.client.ca.path)))
        goto error;

    if (!config_string(conf, "/" OV_KEY_NAME, config.name,
                       sizeof(config.name)))
        goto error;

    if (!config_string(conf, "/" OV_KEY_PASSWORD, config.password,
                       sizeof(config.password)))
        goto error;

    config.peers = ov_value_object_get(conf, "peers");

    if (config.peers && !ov_value_is_object(config.peers)) {
        ov_log_error("interconnect config /peers is not an object.");
        goto error;
    }

    if (!config_string(conf, "/command/" OV_KEY_PASSWORD "/" OV_KEY_PATH,
                       config.command.password,
                       sizeof(config.command.password)))
        goto error;

    if (!config_string(conf, "/mixer_process/binary",
                       config.mixer_process.binary,
                       sizeof(config.mixer_process.binary)))
        goto error;

    if (ov_value_is_true(ov_value_pointer_get(conf, "/mixer_process/disabled")))
        config.mixer_process.disabled = true;

    if (!config_string(conf, "/mixer_process/password/path",
                       config.mixer_process.password,
                       sizeof(config.mixer_process.password)))
        goto error;

    /* "reconnect_interval_secs" of the limits was read, but never used:
     * the reconnect of the signaling is done by the io. The key is
     * ignored. */

    uint64_t keepalive_sec = 0;

    if (!config_number(conf, "/" OV_KEY_LIMITS "/" OV_KEY_KEEPALIVE_SEC, 1,
                       1000000, &keepalive_sec))
        goto error;

    config.limits.keepalive_trigger_usec = keepalive_sec * 1000000;

    /* No volume was volume 0: each loop of the instance was silent. */

    config.volume = 100;

    if (!config_number(conf, "/volume", 0, 100, &config.volume))
        goto error;

    /* The object itself: ov_dtls searches "interconnect" below of what it
     * gets, and did not find it within conf, which is "interconnect". */
    const ov_value *dtls =
        ov_value_pointer_get(conf, "/" OV_KEY_TLS "/" OV_KEY_DTLS);

    config.dtls = ov_dtls_config_from_value(dtls ? dtls : val);

    config.mixer_configure =
        ov_value_is_object(ov_value_object_get(conf, OV_KEY_MIXER));

    if (config.mixer_configure)
        config.mixer = ov_mixer_config_from_value(conf);

    // refused by each mixer: they would come and go without end
    if (config.mixer.agc.enabled && !ov_pcm_agc_config_valid(config.mixer.agc)) {
        ov_log_error("invalid agc config of the mixers");
        goto error;
    }

    if (0 < config.mixer.comfort_noise_max_amplitude) {
        ov_log_error("config of the mixers with a noise above 0 dB");
        goto error;
    }

    // always: there is no option to switch it off any more
    if (ov_value_pointer_get(conf, "/encryption_off"))
        ov_log_warning("interconnect: \"encryption_off\" is ignored, the "
                       "media is always encrypted (DTLS/SRTP)");

    config.encryption = true;
    config.plaintext = ov_value_is_true(ov_value_object_get(conf, "plaintext"));
    // only an explicit false lets peers of former versions in (default true)
    config.require_signed_keepalive = !ov_value_is_false(
        ov_value_object_get(conf, "require_signed_keepalive"));

    if (!config.require_signed_keepalive)
        ov_log_warning("interconnect: require_signed_keepalive is false: "
                       "peers which do not sign their keepalives (before "
                       "4.5.7) get a session, whose keepalives anybody on "
                       "the path of the media may answer");

    return config;

error:

    /* No config at all: ov_interconnect_create fails with it. An invalid
     * item was skipped, the instance started with something else than
     * what was configured. */

    OPENSSL_cleanse(config.password, sizeof(config.password));
    ov_log_error("interconnect config invalid.");
    return (ov_interconnect_config){0};
}

/*----------------------------------------------------------------------------*/

struct lanes {

    void *data;
    bool (*function)(const void *key, void *loop, void *data);
};

/*----------------------------------------------------------------------------*/

static bool for_additional_lanes(const void *key, void *val, void *data) {

    struct lanes *lanes = data;

    if (!key || !val)
        return true;

    ov_interconnect_loop *lane = ov_interconnect_i_loop_next_lane(val);

    while (lane) {

        ov_interconnect_loop *next = ov_interconnect_i_loop_next_lane(lane);

        if (!lanes->function(key, lane, lanes->data))
            return false;

        lane = next;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_i_for_each_lane(ov_dict *loops, void *data,
                                     bool (*function)(const void *key,
                                                      void *loop,
                                                      void *data)) {

    if (!loops || !function)
        return false;

    /* The loops first: if there are less mixers than lanes, each loop is
     * connected with one remote at least */

    struct lanes lanes = {.data = data, .function = function};

    return ov_dict_for_each(loops, data, function) &&
           ov_dict_for_each(loops, &lanes, for_additional_lanes);
}

/*----------------------------------------------------------------------------*/

struct ssrc_search {

    const ov_interconnect_loop *loop;
    bool found;
};

/*----------------------------------------------------------------------------*/

static bool search_ssrc(const void *key, void *val, void *data) {

    struct ssrc_search *search = data;

    if (key && val && (val != search->loop) &&
        (ov_interconnect_loop_get_ssrc(val) ==
         ov_interconnect_loop_get_ssrc(search->loop)))
        search->found = true;

    return true;
}

/*----------------------------------------------------------------------------*/

/* True if some other loop or lane has the SSRC of this one */
static bool ssrc_is_used(ov_dict *loops, const ov_interconnect_loop *loop) {

    struct ssrc_search search = {.loop = loop};

    ov_interconnect_i_for_each_lane(loops, &search, search_ssrc);
    return search.found;
}

/*----------------------------------------------------------------------------*/

ov_interconnect_loop *
ov_interconnect_i_get_lane(ov_interconnect *self,
                           const ov_interconnect_session *session,
                           const char *name, bool create) {

    if (!self || !session || !name)
        return NULL;

    ov_interconnect_loop *loop = ov_dict_get(self->loops, name);
    ov_interconnect_loop *lane =
        ov_interconnect_i_loop_get_lane(loop, session);

    if (!loop || lane || !create)
        return lane;

    lane = ov_interconnect_i_loop_add_lane(loop, session);

    if (!lane) {
        ov_log_error("loop %s: no lane for a further session", name);
        return NULL;
    }

    while (ssrc_is_used(self->loops, lane))
        ov_interconnect_i_loop_new_ssrc(lane);

    ov_log_info("loop %s is used by a further session, with a SSRC and a "
                "mixer of its own",
                name);

    // a mixer which has no loop, or a new one
    if (!ov_interconnect_loop_assign_mixer(lane)) {

        if (self->config.mixer_process.disabled)
            ov_log_error("loop %s: no mixer for a further session, its "
                         "remote gets no audio until one registers",
                         name);

        ov_interconnect_i_mixer_start_missing(self);
    }

    return lane;
}

/*----------------------------------------------------------------------------*/

struct lane_search {

    const ov_interconnect_session *session;
    ov_interconnect_loop *lane;
};

/*----------------------------------------------------------------------------*/

static bool release_lane(const void *key, void *val, void *data) {

    struct lane_search *search = data;

    if (key && !search->lane)
        search->lane =
            ov_interconnect_i_loop_release_lane(val, search->session);

    return true;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_release_lanes(ov_interconnect *self,
                                     const ov_interconnect_session *session) {

    if (!self || !self->loops || !session)
        return;

    struct lane_search search = {.session = session};

    /* One by one: a lane which is freed closes its mixer, whose close
     * callback walks through the loops. */

    do {

        search.lane = NULL;
        ov_dict_for_each(self->loops, &search, release_lane);
        ov_interconnect_loop_free(search.lane);

    } while (search.lane);
}

/*----------------------------------------------------------------------------*/

/* Puts loop under the name `key` into `loops` (which takes the key). A loop
 * it replaces is freed only after it is out of the dict: freeing it closes
 * its mixer, whose close callback walks through the loops. */
static bool put_loop(ov_dict *loops, char *key, ov_interconnect_loop *loop) {

    void *replaced = NULL;

    if (!loops || !key || !loop || !ov_dict_set(loops, key, loop, &replaced))
        return false;

    // the sessions stay
    ov_interconnect_i_loop_take_lanes(loop, replaced);

    ov_interconnect_loop_free(replaced);
    return true;
}

/*----------------------------------------------------------------------------*/

/* Creates the loop `key` configured by `val` and puts it into `into` */
static bool load_loop_into(ov_interconnect *self, ov_dict *into,
                           const char *key, ov_value *val) {

    if (!val || !self || !into)
        goto error;

    const char *name = key;

    ov_socket_configuration socket_config =
        ov_socket_configuration_from_value(val, (ov_socket_configuration){0});

    socket_config.type = UDP;

    if (!name || (0 == name[0]) || (strlen(name) >= OV_HOST_NAME_MAX) ||
        (0 == socket_config.host[0]) || (0 == socket_config.port)) {

        ov_log_error("loop %s without valid name, host or port.", name);
        goto error;
    }

    ov_interconnect_loop_config config =
        (ov_interconnect_loop_config){.loop = self->config.loop, .base = self};

    snprintf(config.name, sizeof(config.name), "%s", name);
    config.multicast = socket_config;
    config.internal = self->config.socket.internal;

    ov_interconnect_loop *loop = ov_interconnect_loop_create(config);

    if (!loop)
        goto error;

    while (ssrc_is_used(self->loops, loop) || ssrc_is_used(into, loop))
        ov_interconnect_i_loop_new_ssrc(loop);

    char *k = ov_string_dup(name);

    if (!put_loop(into, k, loop)) {
        k = ov_data_pointer_free(k);
        loop = ov_interconnect_loop_free(loop);
        goto error;
    }

    ov_log_debug("loaded loop %s|%s:%i", name, socket_config.host,
                 socket_config.port);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* The loops of one load, which are not the loops of the instance yet */
struct staged_loops {

    ov_interconnect *self;
    ov_dict *loops;
};

/*----------------------------------------------------------------------------*/

static bool stage_loop(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    struct staged_loops *staged = data;
    if (!staged)
        return false;

    return load_loop_into(staged->self, staged->loops, key, val);
}

/*----------------------------------------------------------------------------*/

static bool free_staged_loop(const void *key, void *val, void *data) {

    UNUSED(data);

    if (key)
        ov_interconnect_loop_free(val);

    return true;
}

/*----------------------------------------------------------------------------*/

struct moved_loop {

    const char *name;
    ov_socket_configuration socket;
};

static bool move_bridge(const void *key, void *val, void *data) {

    const struct moved_loop *moved = data;

    if (key)
        ov_interconnect_i_loop_bridge_moved(val, moved->name, moved->socket);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool commit_staged_loop(const void *key, void *val, void *data) {

    if (!key)
        return true;

    ov_interconnect *self = ov_interconnect_cast(data);
    char *k = ov_string_dup(key);

    if (!self || !put_loop(self->loops, k, val)) {
        ov_log_error("loop %s lost", (const char *)key);
        ov_data_pointer_free(k);
        ov_interconnect_loop_free(val);
        return true;
    }

    // (each loop put later takes its bridges from one which has the address)
    struct moved_loop moved = {
        .name = key, .socket = ov_interconnect_i_loop_get_multicast(val)};
    ov_dict_for_each(self->loops, &moved, move_bridge);

    return true;
}

/*----------------------------------------------------------------------------*/

struct loops_of_server {

    const ov_value *loaded;
    const Identity *identity;
    size_t count;
};

static bool count_loaded_loop(const char *key, ov_value *val, void *data) {

    UNUSED(val);
    struct loops_of_server *c = data;

    if (key && identity_allows(c->identity, key))
        c->count++;
    return true;
}

static bool count_present_loop(const void *key, void *val, void *data) {

    UNUSED(val);
    struct loops_of_server *c = data;

    if (key && identity_allows(c->identity, key) &&
        !ov_value_object_get(c->loaded, key))
        c->count++;
    return true;
}

/* A client sends all loops of its server at once, a session has
 * OV_INTERCONNECT_SESSION_LOOPS_MAX at most: the server refused more of them,
 * the client connected again, without end. */
static bool loops_fit_session(const ov_interconnect *self,
                              const ov_value *loops) {

    if (!self->config.socket.client)
        return true;

    struct loops_of_server c = {.loaded = loops,
                                .identity =
                                    ov_interconnect_i_server_identity(self)};

    ov_value_object_for_each((ov_value *)loops, &c, count_loaded_loop);
    ov_dict_for_each(self->loops, &c, count_present_loop);

    if (c.count <= OV_INTERCONNECT_SESSION_LOOPS_MAX)
        return true;

    ov_log_error("interconnect client with %zu loops for its server, a "
                 "session has %i at most: none is loaded. Name the loops of "
                 "the server (loops of the peer), or use more than one client.",
                 c.count, OV_INTERCONNECT_SESSION_LOOPS_MAX);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_load_loops(ov_interconnect *self,
                                const ov_value *config) {

    struct staged_loops staged = {0};

    if (!self || !config)
        goto error;

    const ov_value *loops =
        ov_value_pointer_get(config, "/" OV_KEY_INTERCONNECT "/" OV_KEY_LOOPS);

    if (!loops)
        goto done;

    if (!ov_value_is_object(loops)) {
        ov_log_error("interconnect loops are not an object.");
        goto error;
    }

    if (!loops_fit_session(self, loops))
        goto error;

    /* The loops are loaded first: the mixers were started before, and were
     * left alone with a config which was not to be loaded.
     *
     * They are loaded aside, and become the loops of the instance only once
     * all of them and their mixers are there: a load which failed half way
     * kept the loops up to there. (The dict of the staged loops does not
     * free them: they are either moved or freed by hand.) */

    ov_dict_config staged_config = ov_dict_string_key_config(255);
    staged = (struct staged_loops){
        .self = self, .loops = ov_dict_create(staged_config)};

    if (!staged.loops ||
        !ov_value_object_for_each(loops, &staged, stage_loop))
        goto error;

    uint64_t count = ov_value_object_count(loops);

    /* A mixer which cannot be started is an error: terminate any mixers
     * spawned in this partial load so no orphan processes remain. */

    /* Where the mixers of this load start is kept with the PIDs: starting
     * a mixer drops the PIDs of mixers which ended, an index kept here did
     * not point to the first mixer of this load any more then. */

    self->spawned_mixers.load_start = self->spawned_mixers.count;

    for (size_t i = 0; i < count; i++) {

        if (!ov_interconnect_i_mixer_spawn(self)) {
            ov_interconnect_i_mixer_stop_from(
                self, self->spawned_mixers.load_start);
            goto error;
        }
    }

    self->spawned_mixers.load_start = self->spawned_mixers.count;

    ov_dict_for_each(staged.loops, self, commit_staged_loop);
    staged.loops = ov_dict_free(staged.loops);

    // until each of the mixers started is registered
    ov_interconnect_i_mixer_supervise(self);

done:
    return true;
error:
    if (staged.loops) {
        ov_dict_for_each(staged.loops, NULL, free_staged_loop);
        staged.loops = ov_dict_free(staged.loops);
    }
    return false;
}



int ov_interconnect_get_media_socket(const ov_interconnect *self) {

    if (!self)
        return -1;

    return self->socket.media;
}

/*----------------------------------------------------------------------------*/

const ov_interconnect_loop *
ov_interconnect_get_loop(const ov_interconnect *self, const char *name) {

    if (!self || !name)
        goto error;

    return ov_dict_get(self->loops, name);
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

struct loop_definitions {

    ov_value *array;
    const Identity *identity;
};

/*----------------------------------------------------------------------------*/

static bool add_loop_definition(const void *key, void *value, void *data) {

    ov_value *out = NULL;
    ov_value *val = NULL;

    if (!key)
        return true;

    ov_interconnect_loop *loop = (ov_interconnect_loop *)(value);
    struct loop_definitions *definitions = data;

    if (!loop || !definitions || !ov_value_is_array(definitions->array))
        goto error;

    // not a loop of the remote
    if (!identity_allows(definitions->identity,
                         ov_interconnect_loop_get_name(loop)))
        return true;

    out = ov_value_object();
    if (!out)
        goto error;

    val = ov_value_number(ov_interconnect_loop_get_ssrc(loop));
    if (!ov_value_object_set(out, OV_KEY_SSRC, val))
        goto error;

    val = ov_value_string(ov_interconnect_loop_get_name(loop));
    if (!ov_value_object_set(out, OV_KEY_NAME, val))
        goto error;

    val = NULL;

    if (!ov_value_array_push(definitions->array, out))
        goto error;

    return true;
error:
    ov_value_free(out);
    ov_value_free(val);
    return false;
}

/*----------------------------------------------------------------------------*/

/* The loops of this instance its remote identity is connected with */
static ov_value *ov_interconnect_get_loop_definitions(ov_interconnect *self,
                                                      const Identity *identity) {

    ov_value *out = ov_value_array();

    if (!self)
        goto error;

    struct loop_definitions definitions = {.array = out, .identity = identity};

    if (!ov_dict_for_each(self->loops, &definitions, add_loop_definition))
        goto error;

    return out;
error:
    ov_value_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_srtp_ready(ov_interconnect *self,
                                ov_interconnect_session *session) {

    ov_value *out = NULL;
    ov_value *par = NULL;

    if (!self || !session)
        goto error;

    if (!self->config.socket.client)
        goto error;

    if (ov_interconnect_session_loops_added(session))
        goto done;

    int socket = ov_interconnect_session_get_signaling_socket(session);

    Peer *peer = ov_interconnect_i_peer_get(self, socket);
    if (!peer)
        goto error;

    // connect the loops of the server from client to server

    ov_value *loops = ov_interconnect_get_loop_definitions(self, peer->identity);
    if (!loops)
        goto error;

    ov_log_info("Connecting the loops from client to server.");

    out = ov_interconnect_msg_connect_loops();
    par = ov_value_api_set_parameter(out);

    if (!ov_value_object_set(par, OV_KEY_LOOPS, loops)) {
        loops = ov_value_free(loops);
        goto error;
    }

    if (!ov_app_send(self->app.signaling, socket, out))
        goto error;

    // the response is used as long as the request is outstanding
    peer->sent.loops = true;

    out = ov_value_free(out);
    ov_interconnect_session_added_loops(session);
done:
    return true;
error:
    ov_value_free(out);
    return false;
}

/*----------------------------------------------------------------------------*/

uint64_t ov_interconnect_get_volume(const ov_interconnect *self) {

    if (!self)
        return 0;
    return self->config.volume;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_is_encrypted(const ov_interconnect *self) {

    if (!self)
        return false;
    return self->config.encryption;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_reset_session(ov_interconnect *self, const char *id,
                                   int socket) {

    if (!self || !id)
        goto error;

    ov_log_info("RESET session %s", id);

    /* The connection is closed with the session: the client role connects
     * again (auto reconnect of the io) and starts with the register, which
     * sets up the whole session again. The close drops whatever is kept
     * for the socket (ov_interconnect_i_cb_signaling_close), the session is dropped before,
     * in case the socket is not known to the io any longer. */

    ov_interconnect_i_drop_session_by_signaling_socket(self, socket);
    ov_app_close(self->app.signaling, socket);

    return true;
error:
    return false;
}
