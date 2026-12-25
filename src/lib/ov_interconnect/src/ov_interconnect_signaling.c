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
        @file           ov_interconnect_signaling.c
        @author         Töpfer, Markus

        @date           2026-01-15

        Signaling and control-channel (CC) event handlers.

        ------------------------------------------------------------------------
*/
#include "ov_interconnect_internal.h"
#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <openssl/sha.h>


/* A connection which cannot go on is closed: the client role connects again
 * and starts anew. Without it the peer stayed registered, but without media,
 * until somebody restarted one of both. Drops the peer and its session, none
 * of them MUST be used afterwards. */
static void signaling_failed(ov_interconnect *self, int socket,
                             const char *what) {

    ov_log_error("signaling at %i: %s - closing the connection", socket, what);
    ov_app_close(self->app.signaling, socket);
}

/*----------------------------------------------------------------------------*/

/* Send the answer of a request, or close the connection: whoever asked waits
 * for it without end. out is freed. @see signaling_failed */
static void signaling_answer(ov_interconnect *self, int socket, ov_value *out) {

    if (!out || !ov_app_send(self->app.signaling, socket, out))
        signaling_failed(self, socket, "no answer sent");

    ov_value_free(out);
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_cb_cc_close(void *userdata, int socket) {

    ov_interconnect *self = ov_interconnect_cast(userdata);
    if (!self)
        return;

    ov_dict_del(self->registered, (void *)(intptr_t)socket);
    ov_auth_throttle_connection_closed(self->throttle, socket);

    if (socket == self->socket.cc)
        self->socket.cc = -1;

    return;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_cb_signaling_close(void *userdata, int socket) {

    ov_interconnect *self = ov_interconnect_cast(userdata);
    if (!self)
        return;

    /* Everything kept for the socket number is dropped: the registration
     * of the peer stayed, so the next connection which got the same socket
     * number was registered without a password. */

    ov_dict_del(self->peers, (void *)(intptr_t)socket);
    ov_interconnect_i_drop_session_by_signaling_socket(self, socket);
    ov_auth_throttle_connection_closed(self->throttle, socket);

    // the listener, or the connection of the client role
    if (socket == self->socket.signaling)
        self->socket.signaling = -1;

    ov_interconnect_i_mixer_supervise(self);

    return;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_cb_signaling_connected(void *userdata, int socket) {

    ov_value *msg = NULL;

    ov_interconnect *self = ov_interconnect_cast(userdata);
    if (!self)
        goto error;

    ov_log_debug("opened connection %i to %s:%i", socket,
                 self->config.socket.signaling.host,
                 self->config.socket.signaling.port);

    /* The socket changes with each reconnect, state of some former
     * connection with the same number is void. */

    ov_dict_del(self->peers, (void *)(intptr_t)socket);
    ov_interconnect_i_drop_session_by_signaling_socket(self, socket);

    self->socket.signaling = socket;

    Peer *peer = ov_interconnect_i_peer_create(self, socket);
    if (!peer)
        goto error;

    // whoever is connected to is the server
    peer->identity = ov_interconnect_i_server_identity(self);
    if (!peer->identity)
        goto error;

    msg = ov_interconnect_msg_register(self->config.name,
                                       peer->identity->password);

    if (!ov_interconnect_msg_set_capabilities(
            ov_value_api_get_parameter(msg)))
        goto error;

    // only the response of a request which was sent is used
    if (!ov_app_send(self->app.signaling, socket, msg))
        goto error;

    peer->sent.reg = true;

    ov_auth_cleanse_request_secrets(msg);
    ov_value_free(msg);
    return;
error:
    ov_auth_cleanse_request_secrets(msg);
    ov_value_free(msg);

    if (self)
        signaling_failed(self, socket, "register not sent");
    return;
}



void ov_interconnect_i_event_cc_register(void *userdata, const char *event_name,
                              int socket, const ov_value *input) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *res = NULL;
    ov_value *sanitized = NULL;
    char peer_ip[OV_HOST_NAME_MAX] = {0};

    ov_interconnect *self = ov_interconnect_cast(userdata);
    if (!self || !event_name || !input)
        goto error;

    sanitized = ov_auth_sanitize_request(input);
    if (!sanitized)
        goto error;

    const char *ip = ov_auth_peer_ip(socket, peer_ip) ? peer_ip : NULL;

    if (ov_auth_throttle_is_blocked(self->throttle, socket, ip, NULL)) {

        out = ov_value_api_create_error_response(sanitized, OV_ERROR_CODE_AUTH,
                                                 OV_ERROR_DESC_AUTH);
        goto send_response;
    }

    const char *pass = ov_value_get_string(
        ov_value_pointer_get(input, "/" OV_KEY_PARAMETER "/" OV_KEY_PASSWORD));

    if (!pass) {

        out = ov_value_api_create_error_response(sanitized,
                                                 OV_ERROR_CODE_PARAMETER_ERROR,
                                                 OV_ERROR_DESC_PARAMETER_ERROR);

        goto send_response;
    }

    if (!ov_interconnect_i_password_is_valid(self, pass)) {

        ov_dict_del(self->registered, (void *)(intptr_t)socket);
        ov_io_set_authenticated(self->config.io, socket, 0, false);
        ov_auth_throttle_record_failure(self->throttle, socket, ip, NULL);

        out = ov_value_api_create_error_response(sanitized, OV_ERROR_CODE_AUTH,
                                                 OV_ERROR_DESC_AUTH);

        goto send_response;
    }

    ov_auth_throttle_record_success(self->throttle, socket, ip, NULL, true);

    intptr_t key = (intptr_t)socket;
    if (!ov_dict_set(self->registered, (void *)key, NULL, NULL))
        goto processing_error;

    out = ov_value_api_create_success_response(sanitized);
    res = ov_value_api_get_response(out);
    val = ov_value_string(self->config.name);
    if (!ov_value_object_set(res, OV_KEY_NAME, val)) {
        // not registered: the client is told it failed
        ov_dict_del(self->registered, (void *)key);
        ov_io_set_authenticated(self->config.io, socket, 0, false);
        goto processing_error;
    }
    val = NULL;

    // the io does not close it for being idle
    ov_io_set_authenticated(self->config.io, socket, 0, true);

send_response:

    ov_app_send(self->app.cc, socket, out);
    ov_value_free(out);
    ov_value_free(sanitized);

    return;

processing_error:

    /* Some answer in any case: the client waited forever */
    out = ov_value_free(out);
    val = ov_value_free(val);
    out = ov_value_api_create_error_response(sanitized,
                                             OV_ERROR_CODE_PROCESSING_ERROR,
                                             OV_ERROR_DESC_PROCESSING_ERROR);
    goto send_response;

error:
    ov_value_free(out);
    ov_value_free(val);
    ov_value_free(sanitized);
    return;
}

/*----------------------------------------------------------------------------*/

struct sockets {

    size_t count;
    size_t size;
    int *array;
};

/*----------------------------------------------------------------------------*/

static bool collect_socket(const void *key, void *val, void *data) {

    if (!key)
        return true;
    UNUSED(val);

    struct sockets *sockets = (struct sockets *)data;

    if (sockets->count < sockets->size)
        sockets->array[sockets->count++] = (int)(intptr_t)key;

    return true;
}

/*----------------------------------------------------------------------------*/

/* Closes each connection of the signaling socket, with whatever is kept for
 * it. The client role connects again by itself (auto reconnect of the io),
 * the clients of the server role do the same. The listener stays open: it
 * was closed and opened again, which left the connections it accepted as
 * they were, and the instance without a listener if the port was not to be
 * opened again. The client role closed whatever socket number its first
 * connection had. */
static bool restart_signaling(ov_interconnect *self) {

    struct sockets sockets = {0};

    if (!self)
        goto error;

    sockets.size = (size_t)ov_dict_count(self->peers) +
                   (size_t)ov_dict_count(self->session.by_signaling);

    if (0 == sockets.size)
        return true;

    sockets.array = calloc(sockets.size, sizeof(int));
    if (!sockets.array)
        goto error;

    // closing changes the dicts, so the sockets are collected first
    ov_dict_for_each(self->peers, &sockets, collect_socket);
    ov_dict_for_each(self->session.by_signaling, &sockets, collect_socket);

    for (size_t i = 0; i < sockets.count; i++) {

        // done twice for a socket of both dicts, the second is a noop
        ov_app_close(self->app.signaling, sockets.array[i]);
    }

    sockets.array = ov_data_pointer_free(sockets.array);
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_event_cc_restart(void *userdata, const char *event_name, int socket,
                             const ov_value *input) {

    ov_value *out = NULL;

    ov_interconnect *self = ov_interconnect_cast(userdata);
    if (!self || !event_name || !input)
        goto error;

    if (!ov_dict_is_set(self->registered, (void *)(intptr_t)socket)) {

        out = ov_value_api_create_error_response(input, OV_ERROR_CODE_AUTH,
                                                 OV_ERROR_DESC_AUTH);

        goto send_response;
    }

    if (restart_signaling(self)) {

        ov_log_info("restarted the signaling connections");
        out = ov_value_api_create_success_response(input);

    } else {

        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PROCESSING_ERROR,
            OV_ERROR_DESC_PROCESSING_ERROR);
    }

send_response:

    ov_app_send(self->app.cc, socket, out);
    ov_value_free(out);

    return;
error:
    ov_value_free(out);
    return;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_event_cc_loop(void *userdata, const char *event_name, int socket,
                          const ov_value *input) {

    ov_value *out = NULL;

    ov_interconnect *self = ov_interconnect_cast(userdata);
    if (!self || !event_name || !input)
        goto error;

    if (!ov_dict_is_set(self->registered, (void *)(intptr_t)socket)) {

        out = ov_value_api_create_error_response(input, OV_ERROR_CODE_AUTH,
                                                 OV_ERROR_DESC_AUTH);

        goto send_response;
    }

    const ov_value *on_val = ov_value_pointer_get(input, "/parameter/on");
    if (!ov_value_is_true(on_val) && !ov_value_is_false(on_val)) {

        out = ov_value_api_create_error_response(input,
                                                 OV_ERROR_CODE_PARAMETER_ERROR,
                                                 OV_ERROR_DESC_PARAMETER_ERROR);

        goto send_response;
    }

    bool on = ov_value_is_true(on_val);

    const char *loop1 =
        ov_value_get_string(ov_value_pointer_get(input, "/parameter/loop1"));
    const char *loop2 =
        ov_value_get_string(ov_value_pointer_get(input, "/parameter/loop2"));

    if (!loop1 || !loop2 || (0 == strcmp(loop1, loop2))) {

        out = ov_value_api_create_error_response(input,
                                                 OV_ERROR_CODE_PARAMETER_ERROR,
                                                 OV_ERROR_DESC_PARAMETER_ERROR);

        goto send_response;
    }

    ov_interconnect_loop *loopA = ov_dict_get(self->loops, loop1);
    ov_interconnect_loop *loopB = ov_dict_get(self->loops, loop2);

    if (!loopA || !loopB) {

        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PARAMETER_ERROR, "loop not found.");

        goto send_response;
    }

    ov_mc_loop_data dataA = ov_interconnect_loop_get_loop_data(loopA);
    ov_mc_loop_data dataB = ov_interconnect_loop_get_loop_data(loopB);

    const bool to_b = ov_interconnect_loop_duplicate(loopA, dataB, on);
    const bool to_a = ov_interconnect_loop_duplicate(loopB, dataA, on);

    if (!to_a || !to_b) {

        // both directions or none
        ov_interconnect_loop_duplicate(loopA, dataB, false);
        ov_interconnect_loop_duplicate(loopB, dataA, false);

        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PROCESSING_ERROR,
            "loops cannot be connected.");

        goto send_response;
    }

    out = ov_value_api_create_success_response(input);

    ov_log_info("bridging Loop %s and %s %s", loop1, loop2, on ? "On" : "Off");

send_response:

    ov_app_send(self->app.cc, socket, out);
    ov_value_free(out);

    return;
error:
    ov_value_free(out);
    return;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #SIGNALING #EVENTS
 *
 *      ------------------------------------------------------------------------
 */


/* A string of some message which fits, with its terminator, a buffer of
 * size bytes. Longer strings were copied without terminator. */
static const char *json_get_string(const ov_value *val, size_t size) {

    const char *str = ov_value_get_string(val);

    if (!str || (0 == str[0]) || (strlen(str) >= size))
        return NULL;

    return str;
}

/*----------------------------------------------------------------------------*/

/* The key of the keepalives of a session, out of what the client role and
 * the server role added: none of them chooses it alone. Both parts are sent
 * within signaling only. */
static void set_keepalive_key(ov_interconnect_session_config *config,
                              const uint8_t *client, const uint8_t *server) {

    static const char label[] = "ov_interconnect keepalive";

    _Static_assert(OV_INTERCONNECT_KEEPALIVE_KEY_SIZE == SHA256_DIGEST_LENGTH,
                   "the key is a SHA-256");

    uint8_t input[sizeof(label) + 2 * OV_INTERCONNECT_KEEPALIVE_KEY_SIZE] = {0};

    memcpy(input, label, sizeof(label));
    memcpy(input + sizeof(label), client, OV_INTERCONNECT_KEEPALIVE_KEY_SIZE);
    memcpy(input + sizeof(label) + OV_INTERCONNECT_KEEPALIVE_KEY_SIZE, server,
           OV_INTERCONNECT_KEEPALIVE_KEY_SIZE);

    SHA256(input, sizeof(input), config->keepalive.key);
    config->keepalive.length = SHA256_DIGEST_LENGTH;

    OPENSSL_cleanse(input, sizeof(input));
}

/*----------------------------------------------------------------------------*/

static bool send_connect_media(ov_interconnect *self, int socket, Peer *peer) {

    ov_value *out = NULL;

    if (!self || !peer)
        goto error;

    peer->keepalive.set = false;

    if (1 != RAND_bytes(peer->keepalive.part, sizeof(peer->keepalive.part)))
        goto error;

    /* The fingerprint of the certificate this instance uses for DTLS: the
     * remote is the DTLS server and verifies the certificate of the
     * handshake against it. */

    out = ov_interconnect_msg_connect_media(
        self->config.name, OV_INTERCONNECT_DEFAULT_CODEC,
        self->config.socket.media.host, self->config.socket.media.port,
        ov_dtls_get_fingerprint(self->dtls));

    if (!ov_interconnect_msg_set_keepalive_key(
            ov_value_object_get(out, OV_KEY_PARAMETER), peer->keepalive.part,
            sizeof(peer->keepalive.part)))
        goto error;

    if (!ov_app_send(self->app.signaling, socket, out))
        goto error;

    peer->keepalive.set = true;
    peer->sent.media = true;

    ov_log_debug("SEND msg connect.");

    ov_value_free(out);
    return true;
error:
    if (peer)
        OPENSSL_cleanse(peer->keepalive.part, sizeof(peer->keepalive.part));
    ov_value_free(out);
    return false;
}

/*----------------------------------------------------------------------------*/

/* What the remote tells of itself with its register, or the response */
static void peer_told(Peer *peer, int socket, const ov_value *object) {

    peer->version = ov_interconnect_msg_get_version(object);

    ov_log_info("remote at %i speaks version %" PRIu32 " of the signaling",
                socket, peer->version);
}

/*----------------------------------------------------------------------------*/

static void event_register_response(ov_interconnect *self, int socket,
                                    const ov_value *input) {

    if (!self || !input)
        goto error;

    /* Anybody connected to the listener sent a "response": it was used
     * without any registration. */

    Peer *peer = ov_interconnect_i_peer_get(self, socket);

    if (!peer || !peer->sent.reg) {
        ov_log_error("register response at %i without request - ignoring",
                     socket);
        goto error;
    }

    peer->sent.reg = false;

    uint64_t error_code = ov_value_api_get_error_code(input);
    const char *error_desc = ov_value_api_get_error_desc(input);

    if (0 != error_code) {
        ov_log_error("Register error %" PRIu64 "|%s", error_code,
                     error_desc ? error_desc : "");
        ov_app_close(self->app.signaling, socket);
        goto error;
    }

    const char *name = ov_value_get_string(
        ov_value_pointer_get(input, "/" OV_KEY_RESPONSE "/" OV_KEY_NAME));

    /* The password of a peer was sent to it: the remote is that peer or
     * the config is wrong. (The legacy identity has no name.) */

    if (peer->identity && !peer->identity->legacy &&
        (!name || (0 != strcmp(name, peer->identity->name)))) {

        ov_log_error("REGISTER at %i: remote |%.255s| is not the peer |%s| "
                     "configured",
                     socket, name ? ov_string_sanitize(name) : "",
                     peer->identity->name);
        ov_app_close(self->app.signaling, socket);
        goto error;
    }

    ov_log_debug("REGISTER SUCCESS at %i remote |%s|", socket,
                 ov_string_sanitize(name));

    peer_told(peer, socket, ov_value_api_get_response(input));

    if (!ov_interconnect_i_get_session_by_signaling_socket(self, socket) &&
        !send_connect_media(self, socket, peer))
        signaling_failed(self, socket, "connect_media not sent");

    return;
error:
    return;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_event_signaling_register(void *userdata, const char *event_name,
                                     int socket, const ov_value *input) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *res = NULL;
    ov_value *sanitized = NULL;

    ov_interconnect *self = ov_interconnect_cast(userdata);
    if (!self || !event_name || !input)
        goto error;

    if (ov_value_api_get_response(input) || ov_value_api_get_error(input)) {
        event_register_response(self, socket, input);
        return;
    }

    sanitized = ov_auth_sanitize_request(input);
    if (!sanitized)
        goto error;

    char peer_ip[OV_HOST_NAME_MAX] = {0};
    const char *ip = ov_auth_peer_ip(socket, peer_ip) ? peer_ip : NULL;

    if (ov_auth_throttle_is_blocked(self->throttle, socket, ip, NULL)) {

        out = ov_value_api_create_error_response(sanitized, OV_ERROR_CODE_AUTH,
                                                 OV_ERROR_DESC_AUTH);
        goto send_response;
    }

    const char *name = ov_value_get_string(
        ov_value_pointer_get(input, "/" OV_KEY_PARAMETER "/" OV_KEY_NAME));

    const char *pass = ov_value_get_string(
        ov_value_pointer_get(input, "/" OV_KEY_PARAMETER "/" OV_KEY_PASSWORD));

    if (!name || !pass) {

        out = ov_value_api_create_error_response(sanitized,
                                                 OV_ERROR_CODE_PARAMETER_ERROR,
                                                 OV_ERROR_DESC_PARAMETER_ERROR);

        goto send_response;
    }

    const Identity *identity = ov_interconnect_i_authenticate(self, name, pass);

    if (!identity) {

        /* A former registration of the connection is void, and so is the
         * session it set up: else its media and SRTP went on for a remote
         * which failed to authenticate */
        Peer *known = ov_interconnect_i_peer_get(self, socket);
        if (known) {
            known->registered = false;
            known->identity = NULL;
        }

        ov_interconnect_i_drop_session_by_signaling_socket(self, socket);

        ov_io_set_authenticated(self->config.io, socket, 0, false);
        ov_auth_throttle_record_failure(self->throttle, socket, ip, NULL);
        ov_log_error("REGISTER at %i with wrong name or password", socket);

        out = ov_value_api_create_error_response(sanitized, OV_ERROR_CODE_AUTH,
                                                 OV_ERROR_DESC_AUTH);

        goto send_response;
    }

    ov_auth_throttle_record_success(self->throttle, socket, ip, NULL, true);

    Peer *peer = ov_interconnect_i_peer_create(self, socket);
    if (!peer)
        goto processing_error;

    // a session is the session of the peer which asked for it
    if (peer->identity && (peer->identity != identity))
        ov_interconnect_i_drop_session_by_signaling_socket(self, socket);

    peer->identity = identity;
    peer->registered = true;

    ov_log_debug("REGISTER at %i remote |%.255s|", socket,
                 ov_string_sanitize(name));

    peer_told(peer, socket, ov_value_api_get_parameter(input));

    out = ov_value_api_create_success_response(sanitized);
    res = ov_value_api_get_response(out);
    val = ov_value_string(self->config.name);
    if (!ov_value_object_set(res, OV_KEY_NAME, val)) {
        // not registered: the remote is told it failed
        peer->registered = false;
        ov_io_set_authenticated(self->config.io, socket, 0, false);
        goto processing_error;
    }
    val = NULL;

    if (!ov_interconnect_msg_set_capabilities(res)) {
        peer->registered = false;
        ov_io_set_authenticated(self->config.io, socket, 0, false);
        goto processing_error;
    }

    /* Signaling is silent once the loops are connected (the keepalive is
     * STUN at the media socket): the io does not close it for being idle,
     * which dropped the session with its media. */
    ov_io_set_authenticated(self->config.io, socket, 0, true);

send_response:

    signaling_answer(self, socket, out);
    ov_value_free(sanitized);

    return;

processing_error:

    /* Some answer in any case: the remote waited forever */
    out = ov_value_free(out);
    val = ov_value_free(val);
    out = ov_value_api_create_error_response(sanitized,
                                             OV_ERROR_CODE_PROCESSING_ERROR,
                                             OV_ERROR_DESC_PROCESSING_ERROR);
    goto send_response;

error:
    ov_value_free(out);
    ov_value_free(val);
    ov_value_free(sanitized);

    // (only without memory for the answer)
    if (self && event_name && input)
        signaling_failed(self, socket, "no answer to the register");
    return;
}



static bool canonicalize_ip_host(const char *host, uint16_t port, char *out,
                                 size_t out_size) {

    if (!host || !out || (0 == out_size) || (0 == port))
        return false;

    int type = AF_INET;
    if (!ov_socket_destination_address_type(host, &type))
        return false;

    struct sockaddr_storage sa = {0};
    if (!ov_socket_fill_sockaddr_storage(&sa, (sa_family_t)type, host, port))
        return false;

    uint16_t parsed_port = 0;
    if (!ov_socket_parse_sockaddr_storage(&sa, out, out_size, &parsed_port))
        return false;

    return (parsed_port == port);
}

/*----------------------------------------------------------------------------*/


static void event_connect_media_response(ov_interconnect *self, int socket,
                                         const ov_value *input) {

    char fingerprint[OV_DTLS_FINGERPRINT_MAX] = {0};

    ov_interconnect_session *session = NULL;

    if (!self || !input)
        goto error;

    /* Anybody connected to the listener sent a "response" with some
     * address: a session was created and a DTLS handshake started to that
     * address, without any registration. */

    Peer *peer = ov_interconnect_i_peer_get(self, socket);

    if (!peer || !peer->sent.media) {
        ov_log_error("connect_media response at %i without request "
                     "- ignoring",
                     socket);
        goto error;
    }

    peer->sent.media = false;

    uint64_t error_code = ov_value_api_get_error_code(input);
    const char *error_desc = ov_value_api_get_error_desc(input);

    if (0 != error_code) {
        ov_log_error("MEDIA error %" PRIu64 "|%s", error_code,
                     error_desc ? error_desc : "");
        ov_app_close(self->app.signaling, socket);
        goto error;
    }

    const char *host = json_get_string(
        ov_value_pointer_get(input, "/" OV_KEY_RESPONSE "/" OV_KEY_HOST),
        OV_HOST_NAME_MAX);

    const char *name = json_get_string(
        ov_value_pointer_get(input, "/" OV_KEY_RESPONSE "/" OV_KEY_NAME),
        OV_INTERCONNECT_INTERFACE_NAME_MAX);

    const char *finger = json_get_string(
        ov_value_pointer_get(input, "/" OV_KEY_RESPONSE "/" OV_KEY_FINGERPRINT),
        OV_DTLS_FINGERPRINT_MAX);

    uint64_t port = 0;

    if (!host || !name || !finger ||
        !json_get_uint(ov_value_pointer_get(input, "/" OV_KEY_RESPONSE "/" OV_KEY_PORT),
                       1, UINT16_MAX, &port)) {

        ov_log_error("MEDIA response parameter missing or invalid.");
        ov_app_close(self->app.signaling, socket);
        goto error;
    }

    ov_log_debug("got remote media parameter |%s| %s:%" PRIu64,
                 ov_string_sanitize(name), ov_string_sanitize(host), port);

    if (ov_interconnect_i_get_session_by_signaling_socket(self, socket))
        goto error;

    // start DTLS active to remote

    ov_interconnect_session_config config = (ov_interconnect_session_config){
        .base = self,
        .loop = self->config.loop,
        .dtls = self->dtls,
        .internal = self->config.socket.internal,
        .reconnect_interval_usecs = 100000,
        .keepalive_trigger_usec = self->config.limits.keepalive_trigger_usec};

    ov_socket_data remote = (ov_socket_data){0};
    if (!ov_socket_get_data(socket, NULL, &remote)) {
        signaling_failed(self, socket, "address of the remote unknown");
        goto error;
    }

    config.remote.signaling = remote;
    config.signaling = socket;

    if (!canonicalize_ip_host(host, (uint16_t)port, config.remote.media.host,
                              sizeof(config.remote.media.host))) {
        ov_log_error("MEDIA response host %s invalid.",
                     ov_string_sanitize(host));
        ov_app_close(self->app.signaling, socket);
        goto error;
    }

    if (!ov_interconnect_i_media_address_allowed(peer->identity, &remote,
                                                 config.remote.media.host)) {
        ov_log_error("MEDIA response host %s is neither the address of the "
                     "signaling connection nor of the media network "
                     "configured for the peer - refused.",
                     config.remote.media.host);
        ov_app_close(self->app.signaling, socket);
        goto error;
    }

    uint8_t server_part[OV_INTERCONNECT_KEEPALIVE_KEY_SIZE] = {0};

    if (peer->keepalive.set &&
        ov_interconnect_msg_get_keepalive_key(
            ov_value_api_get_response(input), server_part,
            sizeof(server_part))) {

        set_keepalive_key(&config, peer->keepalive.part, server_part);

    } else if (self->config.require_signed_keepalive) {

        ov_log_error("remote |%s| does not sign its keepalives, which "
                     "require_signed_keepalive demands - refused.",
                     ov_string_sanitize(name));

        OPENSSL_cleanse(server_part, sizeof(server_part));
        OPENSSL_cleanse(&peer->keepalive, sizeof(peer->keepalive));
        ov_app_close(self->app.signaling, socket);
        goto error;

    } else {

        ov_log_warning("remote |%s| does not sign its keepalives (STUN "
                       "without MESSAGE-INTEGRITY): update it.",
                       ov_string_sanitize(name));
    }

    OPENSSL_cleanse(server_part, sizeof(server_part));
    OPENSSL_cleanse(&peer->keepalive, sizeof(peer->keepalive));

    config.remote.media.port = (uint16_t)port;
    snprintf(config.remote.interface, sizeof(config.remote.interface), "%s",
             name);

    session = ov_interconnect_i_session_create(self, config, socket);
    OPENSSL_cleanse(&config.keepalive, sizeof(config.keepalive));

    if (!session) {
        ov_app_close(self->app.signaling, socket);
        goto error;
    }

    // the session reads a buffer of the whole size
    snprintf(fingerprint, sizeof(fingerprint), "%s", finger);

    if (!ov_interconnect_session_handshake_active(session, fingerprint)) {

        ov_log_error("failed to start the DTLS handshake to %s:%" PRIu64,
                     ov_string_sanitize(host), port);

        ov_interconnect_i_drop_session_by_signaling_socket(self, socket);
        ov_app_close(self->app.signaling, socket);
        goto error;
    }

    return;
error:
    return;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_event_signaling_connect_media(void *userdata,
                                          const char *event_name, int socket,
                                          const ov_value *input) {

    char fingerprint[OV_DTLS_FINGERPRINT_MAX] = {0};

    /* The parts of the key the keepalives are signed with: cleansed on each
     * way out */
    uint8_t client_part[OV_INTERCONNECT_KEEPALIVE_KEY_SIZE] = {0};
    uint8_t server_part[OV_INTERCONNECT_KEEPALIVE_KEY_SIZE] = {0};

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *res = NULL;

    ov_interconnect_session *session = NULL;

    ov_interconnect *self = ov_interconnect_cast(userdata);
    if (!self || !event_name || !input)
        goto error;

    if (ov_value_api_get_response(input) || ov_value_api_get_error(input)) {
        event_connect_media_response(self, socket, input);
        return;
    }

    if (!ov_interconnect_i_peer_is_registered(self, socket)) {

        ov_log_error("GOT MEDIA - client not registered yet.");

        out = ov_value_api_create_error_response(input, OV_ERROR_CODE_AUTH,
                                                 OV_ERROR_DESC_AUTH);

        goto send_response;
    }

    const char *name = json_get_string(
        ov_value_pointer_get(input, "/" OV_KEY_PARAMETER "/" OV_KEY_NAME),
        OV_INTERCONNECT_INTERFACE_NAME_MAX);

    const char *codec = ov_value_get_string(
        ov_value_pointer_get(input, "/" OV_KEY_PARAMETER "/" OV_KEY_CODEC));

    const char *host = json_get_string(
        ov_value_pointer_get(input, "/" OV_KEY_PARAMETER "/" OV_KEY_HOST),
        OV_HOST_NAME_MAX);

    const ov_value *finger_value =
        ov_value_pointer_get(input, "/" OV_KEY_PARAMETER "/" OV_KEY_FINGERPRINT);

    const char *finger = json_get_string(finger_value, OV_DTLS_FINGERPRINT_MAX);

    uint64_t port = 0;

    if (!name || !codec || !host || (finger_value && !finger) ||
        !json_get_uint(ov_value_pointer_get(input, "/" OV_KEY_PARAMETER "/" OV_KEY_PORT),
                       1, UINT16_MAX, &port)) {

        out = ov_value_api_create_error_response(input,
                                                 OV_ERROR_CODE_PARAMETER_ERROR,
                                                 OV_ERROR_DESC_PARAMETER_ERROR);

        goto send_response;
    }

    /* This instance is the DTLS server of the session. Without the
     * fingerprint of the certificate of the client whoever sends a DTLS
     * handshake from the media address is the client. */

    if (!finger && ov_interconnect_is_encrypted(self)) {

        ov_log_error("GOT MEDIA without fingerprint - refused");

        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PARAMETER_ERROR, "fingerprint missing.");

        goto send_response;
    }

    if (0 != strcmp(codec, OV_INTERCONNECT_DEFAULT_CODEC)) {

        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_CODEC_ERROR, OV_ERROR_DESC_CODEC_ERROR);

        goto send_response;
    }

    ov_interconnect_session_config config = (ov_interconnect_session_config){
        .base = self,
        .loop = self->config.loop,
        .dtls = self->dtls,
        .keepalive_trigger_usec = self->config.limits.keepalive_trigger_usec};

    ov_socket_data remote = (ov_socket_data){0};
    if (!ov_socket_get_data(socket, NULL, &remote))
        goto error;

    config.remote.signaling = remote;
    config.signaling = socket;

    if (!canonicalize_ip_host(host, (uint16_t)port, config.remote.media.host,
                              sizeof(config.remote.media.host))) {
        out = ov_value_api_create_error_response(input,
                                                 OV_ERROR_CODE_PARAMETER_ERROR,
                                                 OV_ERROR_DESC_PARAMETER_ERROR);
        goto send_response;
    }

    Peer *peer = ov_interconnect_i_peer_get(self, socket);
    if (!peer)
        goto error;

    /* Keepalives and the DTLS handshake are sent to the media address: a
     * peer which is free to choose it has them sent to anybody. */

    if (!ov_interconnect_i_media_address_allowed(peer->identity, &remote,
                                                 config.remote.media.host)) {

        ov_log_error("GOT MEDIA of peer |%s| at %i with host %s, which is "
                     "neither the address of its signaling connection nor "
                     "of its media network - refused",
                     peer->identity ? peer->identity->name : "", socket,
                     config.remote.media.host);

        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PARAMETER_ERROR,
            "media address not allowed.");

        goto send_response;
    }

    /* Each session has lanes, i.e. mixer processes, of its own. (A second
     * session of the connection is refused below.) */

    if (!ov_interconnect_i_get_session_by_signaling_socket(self, socket) &&
        !ov_interconnect_i_session_allowed(self, peer->identity)) {

        ov_log_error("GOT MEDIA of peer |%s| at %i, which has all of its "
                     "sessions in use - refused",
                     peer->identity ? peer->identity->name : "", socket);

        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_MAX_ERROR, OV_ERROR_DESC_MAX_ERROR);

        goto send_response;
    }

    const bool keepalive_key = ov_interconnect_msg_get_keepalive_key(
        ov_value_object_get(input, OV_KEY_PARAMETER), client_part,
        sizeof(client_part));

    if (keepalive_key) {

        if (1 != RAND_bytes(server_part, sizeof(server_part)))
            goto error;

        set_keepalive_key(&config, client_part, server_part);

    } else if (self->config.require_signed_keepalive) {

        ov_log_error("GOT MEDIA of |%s| without keepalive key, which "
                     "require_signed_keepalive demands - refused",
                     ov_string_sanitize(name));

        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PARAMETER_ERROR, "keepalive key missing.");

        goto send_response;

    } else {

        ov_log_warning("remote |%s| does not sign its keepalives (STUN "
                       "without MESSAGE-INTEGRITY): update it.",
                       ov_string_sanitize(name));
    }

    OPENSSL_cleanse(client_part, sizeof(client_part));

    config.remote.media.port = (uint16_t)port;
    snprintf(config.remote.interface, sizeof(config.remote.interface), "%s",
             name);

    session = ov_interconnect_i_session_create(self, config, socket);
    OPENSSL_cleanse(&config.keepalive, sizeof(config.keepalive));

    if (session && finger) {

        snprintf(fingerprint, sizeof(fingerprint), "%s", finger);

        if (!ov_interconnect_session_set_remote_fingerprint(session,
                                                            fingerprint)) {

            ov_interconnect_i_drop_session_by_signaling_socket(self, socket);
            session = NULL;
        }
    }

    if (!session) {

        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PROCESSING_ERROR,
            OV_ERROR_DESC_PROCESSING_ERROR);

        goto send_response;
    }

    out = ov_value_api_create_success_response(input);
    res = ov_value_api_get_response(out);
    val = ov_value_number(self->config.socket.media.port);
    if (!ov_value_object_set(res, OV_KEY_PORT, val))
        goto error;
    val = ov_value_string(self->config.socket.media.host);
    if (!ov_value_object_set(res, OV_KEY_HOST, val))
        goto error;
    val = ov_value_string(ov_dtls_get_fingerprint(self->dtls));
    if (!ov_value_object_set(res, OV_KEY_FINGERPRINT, val))
        goto error;
    val = ov_value_string(self->config.name);
    if (!ov_value_object_set(res, OV_KEY_NAME, val))
        goto error;
    val = NULL;

    if (keepalive_key &&
        !ov_interconnect_msg_set_keepalive_key(res, server_part,
                                               sizeof(server_part)))
        goto error;

    OPENSSL_cleanse(server_part, sizeof(server_part));

    ov_log_info("GOT MEDIA INVITE |%s| %s:%" PRIu64,
                ov_string_sanitize(name), ov_string_sanitize(host), port);

send_response:

    OPENSSL_cleanse(client_part, sizeof(client_part));
    OPENSSL_cleanse(server_part, sizeof(server_part));

    signaling_answer(self, socket, out);

    return;
error:

    OPENSSL_cleanse(client_part, sizeof(client_part));
    OPENSSL_cleanse(server_part, sizeof(server_part));

    ov_value_free(out);
    ov_value_free(val);

    // no session without the response which tells the remote of it
    if (self && event_name && input) {
        ov_interconnect_i_drop_session_by_signaling_socket(self, socket);
        signaling_failed(self, socket, "no answer to the connect_media");
    }
    return;
}

/*----------------------------------------------------------------------------*/

struct container {

    ov_value *array;
    ov_interconnect *self;
    ov_interconnect_session *session;
    ov_dict *seen;

    // add_loops_response: loops added to the session
    size_t added;

    // whose loops these are
    Peer *peer;
    int socket;

    // loops this instance has not
    Unconnected unconnected;

    /* add_loops: the SSRC of the remote for each item of array */
    uint32_t *remote_ssrcs;
    size_t remote_ssrcs_capacity;
};

/*----------------------------------------------------------------------------*/

static bool add_loops_response(size_t index, ov_value *value, void *data) {
    UNUSED(index);

    ov_value *item = ov_value_cast(value);

    struct container *c = (struct container *)data;
    if (!item || !data)
        goto error;

    const char *name =
        ov_value_get_string(ov_value_object_get(item, OV_KEY_NAME));

    uint64_t ssrc = 0;

    if (!name || !json_get_uint(ov_value_object_get(item, OV_KEY_SSRC), 1,
                                UINT32_MAX, &ssrc))
        goto error;

    ov_interconnect_loop *loop = ov_dict_get(c->self->loops, name);
    if (!loop) {
        ov_interconnect_i_unconnected_add(&c->unconnected, name);
        goto done;
    }

    // only the loops of the server, whatever it answers
    if (!ov_interconnect_i_loop_allowed(c->peer, c->socket, name))
        goto done;

    if (ov_interconnect_session_add(c->session, name, (uint32_t)ssrc))
        c->added++;

done:
    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

static void event_connect_loops_response(ov_interconnect *self, int socket,
                                         const ov_value *input) {

    if (!self || !input)
        goto error;

    Peer *peer = ov_interconnect_i_peer_get(self, socket);

    if (!peer || !peer->sent.loops) {
        ov_log_error("connect_loops response at %i without request "
                     "- ignoring",
                     socket);
        goto error;
    }

    peer->sent.loops = false;

    uint64_t error_code = ov_value_api_get_error_code(input);
    if (0 != error_code) {
        const char *error_desc = ov_value_api_get_error_desc(input);
        ov_log_error("LOOPS error %" PRIu64 "|%s", error_code,
                     error_desc ? error_desc : "");
        ov_app_close(self->app.signaling, socket);
        goto error;
    }

    const ov_value *loops =
        ov_value_pointer_get(input, "/" OV_KEY_RESPONSE "/" OV_KEY_LOOPS);
    if (!loops || !ov_value_is_array(loops) ||
        (ov_value_array_count(loops) > OV_INTERCONNECT_SESSION_LOOPS_MAX)) {
        signaling_failed(self, socket, "LOOPS response without loops");
        goto error;
    }

    ov_interconnect_session *session =
        ov_interconnect_i_get_session_by_signaling_socket(self, socket);

    if (!session) {
        signaling_failed(self, socket, "LOOPS response without session");
        goto error;
    }

    struct container container = (struct container){
        .self = self, .session = session, .peer = peer, .socket = socket};

    if (!ov_value_array_for_each(loops, &container, add_loops_response)) {

        // (the loops in front of the invalid item are connected)
        if (0 == container.added) {
            signaling_failed(self, socket, "LOOPS response invalid");
            goto error;
        }

        ov_log_error("LOOPS response at %i with an invalid loop: %zu loops "
                     "in front of it are connected",
                     socket, container.added);
    }

    if (!ov_interconnect_i_unconnected_log(
            peer, socket, "this instance has no loop of this name",
            &container.unconnected)) {

        Unconnected missing = {0};
        ov_interconnect_i_unconnected_find(self, peer, session, &missing);

        // (it does not tell which of both)
        ov_interconnect_i_unconnected_log(
            peer, socket,
            "the remote has no loop of this name, or does not allow it",
            &missing);
    }

    return;

error:
    return;
}

/*----------------------------------------------------------------------------*/

static bool validate_loop_item(size_t index, ov_value *item, void *data) {
    UNUSED(index);
    UNUSED(data);
    if (!item)
        return false;

    const char *name =
        ov_value_get_string(ov_value_object_get(item, OV_KEY_NAME));

    uint64_t ssrc = 0;

    return (name != NULL) &&
           json_get_uint(ov_value_object_get(item, OV_KEY_SSRC), 1, UINT32_MAX,
                         &ssrc);
}

/*----------------------------------------------------------------------------*/

/* Collects the loops to be added into c->array (the response) and
 * c->remote_ssrcs. The session is not touched: a request which failed half
 * way left the loops added up to there in the session - and told the remote
 * that none was. @see apply_added_loops */
static bool add_loops(size_t index, ov_value *item, void *data) {
    UNUSED(index);

    ov_value *out = NULL;
    ov_value *val = NULL;

    struct container *c = (struct container *)data;
    if (!item || !data)
        goto error;

    const char *name =
        ov_value_get_string(ov_value_object_get(item, OV_KEY_NAME));

    uint64_t ssrc = 0;

    if (!name || !json_get_uint(ov_value_object_get(item, OV_KEY_SSRC), 1,
                                UINT32_MAX, &ssrc))
        goto error;

    if (c->seen) {
        if (ov_dict_is_set(c->seen, name))
            goto done;
        char *seen_key = ov_string_dup(name);
        if (!seen_key || !ov_dict_set(c->seen, seen_key, NULL, NULL)) {
            ov_data_pointer_free(seen_key);
            goto error;
        }
    }

    ov_interconnect_loop *loop = ov_dict_get(c->self->loops, name);
    if (!loop) {
        ov_interconnect_i_unconnected_add(&c->unconnected, name);
        goto done;
    }

    /* A loop which is not one of the peer is left out as one which is not
     * configured: the peer is not told which loops there are. */
    if (!ov_interconnect_i_loop_allowed(c->peer, c->socket, name))
        goto done;

    const size_t slot = ov_value_array_count(c->array);

    if (!c->remote_ssrcs || (slot >= c->remote_ssrcs_capacity))
        goto error;

    uint32_t local_ssrc = ov_interconnect_loop_get_ssrc(loop);

    out = ov_value_object();
    val = ov_value_string(name);

    if (!ov_value_object_set(out, OV_KEY_NAME, val))
        goto error;
    val = ov_value_number(local_ssrc);

    if (!ov_value_object_set(out, OV_KEY_SSRC, val))
        goto error;
    val = NULL;

    if (!ov_value_array_push(c->array, out))
        goto error;

    c->remote_ssrcs[slot] = (uint32_t)ssrc;

done:
    return true;

error:
    ov_value_free(val);
    ov_value_free(out);
    return false;
}

/*----------------------------------------------------------------------------*/

/* Adds the loops add_loops collected to the session. Those the session
 * refuses are taken out of the response. Allocates nothing: it cannot fail
 * half way. */
static bool apply_added_loops(struct container *c) {

    if (!c || !c->session || !c->array || !c->remote_ssrcs ||
        (ov_value_array_count(c->array) > c->remote_ssrcs_capacity))
        return false;

    size_t i = 0;
    /* each turn takes one item collected: kept (i + 1) or deleted */
    size_t collected = 0;

    while (i < ov_value_array_count(c->array)) {

        const char *name = ov_value_get_string(
            ov_value_object_get(ov_value_array_get(c->array, i), OV_KEY_NAME));

        const uint32_t remote_ssrc = c->remote_ssrcs[collected];
        ++collected;

        if (name && ov_interconnect_session_add(c->session, name, remote_ssrc)) {
            ++i;
            continue;
        }

        ov_value_array_del(c->array, i);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_event_signaling_connect_loops(void *userdata, const char *name,
                                          int socket,
                                          const ov_value *input) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *res = NULL;

    ov_interconnect *self = ov_interconnect_cast(userdata);
    if (!self || !input || !name)
        goto error;

    if (ov_value_api_get_response(input) || ov_value_api_get_error(input)) {
        event_connect_loops_response(self, socket, input);
        return;
    }

    if (!ov_interconnect_i_peer_is_registered(self, socket)) {

        out = ov_value_api_create_error_response(input, OV_ERROR_CODE_AUTH,
                                                 OV_ERROR_DESC_AUTH);

        goto send_response;
    }

    const ov_value *loops =
        ov_value_pointer_get(input, "/" OV_KEY_PARAMETER "/" OV_KEY_LOOPS);

    if (!ov_value_is_array(loops) ||
        (ov_value_array_count(loops) > OV_INTERCONNECT_SESSION_LOOPS_MAX)) {

        out = ov_value_api_create_error_response(input,
                                                 OV_ERROR_CODE_PARAMETER_ERROR,
                                                 OV_ERROR_DESC_PARAMETER_ERROR);

        goto send_response;
    }

    ov_interconnect_session *session =
        ov_interconnect_i_get_session_by_signaling_socket(self, socket);

    if (!session) {

        out = ov_value_api_create_error_response(input,
                                                 OV_ERROR_CODE_SESSION_UNKNOWN,
                                                 OV_ERROR_DESC_SESSION_UNKNOWN);

        goto send_response;
    }

    if (!ov_value_array_for_each(loops, NULL, validate_loop_item)) {

        out = ov_value_api_create_error_response(input,
                                                 OV_ERROR_CODE_PARAMETER_ERROR,
                                                 OV_ERROR_DESC_PARAMETER_ERROR);

        goto send_response;
    }

    val = ov_value_array();
    if (!val)
        goto error;

    ov_dict *seen = ov_dict_create(ov_dict_string_key_config(64));
    if (!seen)
        goto error;

    /* At most OV_INTERCONNECT_SESSION_LOOPS_MAX (checked above) */
    const size_t num_loops = ov_value_array_count(loops);
    uint32_t *remote_ssrcs =
        calloc((0 < num_loops) ? num_loops : 1, sizeof(uint32_t));

    struct container container = (struct container){0};
    container.array = val;
    container.session = session;
    container.self = self;
    container.seen = seen;
    container.peer = ov_interconnect_i_peer_get(self, socket);
    container.socket = socket;
    container.remote_ssrcs = remote_ssrcs;
    container.remote_ssrcs_capacity = remote_ssrcs ? num_loops : 0;

    bool added = remote_ssrcs &&
                 ov_value_array_for_each(loops, &container, add_loops) &&
                 apply_added_loops(&container);

    ov_interconnect_i_unconnected_log(container.peer, socket,
                                      "this instance has no loop of this name",
                                      &container.unconnected);

    seen = ov_dict_free(seen);
    free(remote_ssrcs);
    remote_ssrcs = NULL;

    if (!added) {

        val = ov_value_free(val);

        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PROCESSING_ERROR,
            OV_ERROR_DESC_PROCESSING_ERROR);

        goto send_response;
    }

    out = ov_value_api_create_success_response(input);
    res = ov_value_api_get_response(out);
    if (!ov_value_object_set(res, OV_KEY_LOOPS, val))
        goto error;
    val = NULL;

send_response:

    signaling_answer(self, socket, out);
    return;
error:
    ov_value_free(out);
    ov_value_free(val);

    if (self && input && name)
        signaling_failed(self, socket, "no answer to the connect_loops");
    return;
}
