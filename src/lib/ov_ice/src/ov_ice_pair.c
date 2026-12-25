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
        @file           ov_ice_pair.c
        @author         Markus

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#include "../include/ov_ice_pair.h"

#include <errno.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_utils.h>
#include <ov_encryption/ov_dtls.h>
#include <ov_encryption/ov_dtls_cookie.h>
#include <strings.h>

#include <openssl/conf.h>
#include <openssl/err.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>

#include "../include/ov_stun_attributes_rfc5245.h" // RFC ICE
#include "../include/ov_stun_attributes_rfc5389.h" // RFC STUN
#include "../include/ov_stun_attributes_rfc8489.h"
#include "../include/ov_stun_attributes_rfc8656.h"
#include "../include/ov_stun_binding.h"
#include "../include/ov_stun_frame.h"
#include "../include/ov_stun_ice_auth.h"
#include "../include/ov_turn_allocate.h"
#include "../include/ov_turn_channel_bind.h"
#include "../include/ov_turn_create_permission.h"
#include "../include/ov_turn_data.h"
#include "../include/ov_turn_permission.h"
#include "../include/ov_turn_refresh.h"
#include "../include/ov_turn_send.h"

#include <ov_encryption/ov_hash.h>

#include "ov_ice_internal.h"
#include "ov_ice_session_internal.h"

/* SRTP key export is consolidated in ov_encryption/ov_dtls.h */

#define OV_ICE_SSL_ERROR_STRING_BUFFER_SIZE 200

bool ov_ice_pair_calculate_priority(ov_ice_pair *pair,
                                    ov_ice_session *session) {

    if (!pair || !session)
        return false;

    uint32_t g = 0;
    uint32_t d = 0;
    uint32_t min = 0;
    uint32_t max = 0;
    uint32_t add = 0;

    if (!session->controlling) {

        g = pair->remote->priority;
        d = pair->local->priority;

    } else {

        d = pair->remote->priority;
        g = pair->local->priority;
    }

    min = d;
    max = d;
    add = 0;

    if (g > d) {

        add = 1;
        max = g;
        min = d;

    } else {

        max = d;
        min = g;
    }

    /* In 64 bit: twice the priority of a host candidate does not fit 32 */

    pair->priority = ((uint64_t)min << 32) + (2 * (uint64_t)max) + add;
    return true;
}
/*
 *      ------------------------------------------------------------------------
 *
 *      #FINGERPRINT
 *
 *      ------------------------------------------------------------------------
 */

/* RFC 8122 fingerprinting is consolidated in ov_encryption/ov_dtls.h */

/*----------------------------------------------------------------------------*/

static bool create_turn_permission(ov_ice_pair *pair);

/* Retry of a permission request which failed or was not answered */
#define OV_ICE_PAIR_PERMISSION_RETRY_USEC (10 * 1000 * 1000)
/* Renewal of a permission the server confirmed (it lasts 5 minutes) */
#define OV_ICE_PAIR_PERMISSION_RENEW_USEC (4ULL * 60 * 1000 * 1000)

/*----------------------------------------------------------------------------*/

static bool renew_permission(uint32_t timer, void *data);

/* (Again) after usec. One which could not be set was never set again, and the
 * permission ended after 5 minutes: it is tried again later. */
static bool permission_timer_set(ov_ice_pair *pair, uint64_t usec) {

    ov_ice *ice = pair->local->base->stream->session->ice;
    ov_event_loop *loop = ov_ice_get_event_loop(ice);
    if (!loop)
        return false;

    if (OV_TIMER_INVALID != pair->timer.permission_renew)
        loop->timer.unset(loop, pair->timer.permission_renew, NULL);

    pair->timer.permission_renew =
        loop->timer.set(loop, usec, pair, renew_permission);

    if (OV_TIMER_INVALID != pair->timer.permission_renew)
        return true;

    ov_ice_i_timer_lost(ice);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool renew_permission(uint32_t timer, void *data) {

    UNUSED(timer);

    ov_ice_pair *pair = ov_ice_pair_cast(data);
    if (!pair)
        return false;

    pair->timer.permission_renew = OV_TIMER_INVALID;

    if (create_turn_permission(pair))
        return true;

    /* A failed renewal (no transaction, no send) is tried again soon,
     * well within the 5 minutes the current permission lasts: else one
     * transient failure ends the relayed media of the pair. */

    if (!pair->local || (OV_ICE_RELAYED != pair->local->type) ||
        !pair->local->base)
        return false;

    return permission_timer_set(pair, OV_ICE_PAIR_PERMISSION_RETRY_USEC);
}

/*----------------------------------------------------------------------------*/

static bool create_turn_permission(ov_ice_pair *pair) {

    /* The TURN server forwards what the remote candidate sends to the
     * relayed address only with a permission, which lasts 5 minutes (RFC
     * 5766 8): it is created again every 4. */

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t *next = NULL;

    if (!pair || !pair->local || !pair->remote)
        goto error;

    if (pair->local->type != OV_ICE_RELAYED)
        goto error;

    const ov_ice_candidate *local = pair->local;
    const ov_ice_candidate *remote = pair->remote;

    if (!local->base)
        goto error;

    ov_ice *ice = local->base->stream->session->ice;

    if (!local->turn.key_valid || !local->turn.nonce || !local->turn.realm)
        goto error;

    struct sockaddr_storage address = {0};
    struct sockaddr_storage dest = {0};

    if (!ov_socket_fill_sockaddr_storage(&address,
                                         local->base->local.data.sa.ss_family,
                                         remote->addr, remote->port))
        goto error;

    if (!ov_socket_fill_sockaddr_storage(
            &dest, local->base->local.data.sa.ss_family,
            local->server.socket.host, local->server.socket.port))
        goto error;

    // one request at a time
    ov_ice_transaction_unset(ice, pair->permission_transaction_id);

    if (!ov_ice_transaction_create(ice, pair->permission_transaction_id, 13, pair))
        goto error;

    if (!ov_turn_create_permission(
            buffer, OV_UDP_PAYLOAD_OCTETS, &next, pair->permission_transaction_id, NULL, 0,
            (uint8_t *)local->server.auth.user, strlen(local->server.auth.user),
            (uint8_t *)local->turn.realm, strlen(local->turn.realm),
            (uint8_t *)local->turn.nonce, strlen(local->turn.nonce),
            local->turn.key, sizeof(local->turn.key), &address, true)) {

        ov_ice_transaction_unset(ice, pair->permission_transaction_id);
        goto error;
    }

    socklen_t len = sizeof(struct sockaddr_in);
    if (dest.ss_family == AF_INET6)
        len = sizeof(struct sockaddr_in6);

    ssize_t out = sendto(local->base->socket, buffer, (size_t)(next - buffer), 0,
                         (struct sockaddr *)&dest, len);

    if (out <= 0)
        ov_ice_transaction_unset(ice, pair->permission_transaction_id);

    /* Sent again soon, unless the server confirms the permission
     * (ov_ice_pair_turn_permission_confirmed): a request which was not
     * sent, or not answered, is no permission for 4 minutes. */

    return permission_timer_set(pair, OV_ICE_PAIR_PERMISSION_RETRY_USEC);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static void *pair_destroy(ov_ice_pair *pair);

/*----------------------------------------------------------------------------*/

ov_ice_pair *ov_ice_pair_create(ov_ice_stream *stream,
                                const ov_ice_candidate *local,
                                const ov_ice_candidate *remote) {

    ov_ice_pair *pair = NULL;

    if (!stream || !local || !remote || !local->base)
        goto error;

    /* Both candidates of a pair are of the same IP version. The address of
     * the remote candidate is given by the peer: it is compared as what it
     * is, an address. (A socket was created for the comparison, which
     * resolved names - and blocked while it did so.) */

    int family = ov_ice_candidate_address_family(remote);

    if ((AF_UNSPEC == family) ||
        (family != local->base->local.data.sa.ss_family))
        goto error;

    size_t pairs = 0;
    for (ov_ice_pair *p = stream->pairs; p; p = ov_node_next(p))
        pairs++;

    if (pairs >= OV_ICE_PAIRS_MAX)
        goto error;

    pair = calloc(1, sizeof(ov_ice_pair));
    if (!pair)
        goto error;

    pair->node.type = OV_ICE_PAIR_MAGIC_BYTES;

    pair->state = OV_ICE_PAIR_FROZEN;
    pair->stream = stream;
    pair->local = local;
    pair->remote = remote;
    pair->priority = 0;
    pair->success_count = 0;

    if (!ov_ice_pair_calculate_priority(pair, stream->session))
        goto error;

    if (!ov_node_push((void **)&stream->pairs, pair))
        goto error;

    switch (local->type) {

    case OV_ICE_RELAYED:

        // create permission for remote at TURN server
        create_turn_permission(pair);

        break;

    default:
        break;
    }

    ov_log_info("ICE session %s|%i created pair %s:%i remote %s:%i %s:%i %s",
                stream->session->uuid, stream->index, pair->local->addr,
                pair->local->port, pair->remote->addr, pair->remote->port,
                pair->remote->raddr, pair->remote->rport,
                ov_ice_candidate_type_to_string(pair->local->type));

    return pair;

error:
    pair_destroy(pair);
    return NULL;
}

/*----------------------------------------------------------------------------*/

const char *ov_ice_pair_state_to_string(ov_ice_pair_state state) {

    switch (state) {

    case OV_ICE_PAIR_FROZEN:
        return OV_KEY_FROZEN;

    case OV_ICE_PAIR_WAITING:
        return OV_KEY_WAITING;

    case OV_ICE_PAIR_PROGRESS:
        return OV_KEY_PROGRESS;

    case OV_ICE_PAIR_SUCCESS:
        return OV_KEY_SUCCESS;

    case OV_ICE_PAIR_FAILED:
        return OV_KEY_FAILED;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_ice_pair *ov_ice_pair_cast(const void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) == OV_ICE_PAIR_MAGIC_BYTES)
        return (ov_ice_pair *)data;

    return NULL;
}

/*----------------------------------------------------------------------------*/

static void dtls_reset(ov_ice_pair *pair) {

    /* Drop the DTLS association of the pair, and what was derived of it */

    if (!pair)
        return;

    if (pair->stream && pair->stream->session &&
        (OV_TIMER_INVALID != pair->timer.handshake)) {

        ov_event_loop *loop = ov_ice_get_event_loop(pair->stream->session->ice);

        if (loop)
            loop->timer.unset(loop, pair->timer.handshake, NULL);
    }

    pair->timer.handshake = OV_TIMER_INVALID;

    if (pair->dtls.ssl) {

        // frees the BIOs as well
        SSL_free(pair->dtls.ssl);
    }

    pair->dtls.ssl = NULL;
    pair->dtls.read = NULL;
    pair->dtls.write = NULL;
    pair->dtls.handshaked = false;
    pair->dtls.verified = false;
    pair->dtls.handshake_deadline_usec = 0;

    pair->srtp.ready = false;
    pair->srtp.profile = ov_data_pointer_free(pair->srtp.profile);

    OPENSSL_cleanse(&pair->srtp.server, sizeof(pair->srtp.server));
    OPENSSL_cleanse(&pair->srtp.client, sizeof(pair->srtp.client));
}

/*----------------------------------------------------------------------------*/

/* Frees it without the magic-bytes check, used by create and free (the
 * analyzer cannot follow the magic bytes through ov_magic_u16 and would
 * report the partly created instance as leaked) */
static void *pair_destroy(ov_ice_pair *pair) {

    if (!pair)
        return NULL;

    if (pair->stream) {

        ov_node_remove_if_included((void **)&pair->stream->pairs, pair);
        ov_list_remove_if_included(pair->stream->valid, pair);
        ov_list_remove_if_included(pair->stream->trigger, pair);
        if (pair == pair->stream->selected)
            pair->stream->selected = NULL;

        ov_ice *ice = pair->stream->session->ice;
        ov_event_loop *loop = ov_ice_get_event_loop(ice);

        /* Requests which wait for their answer point to the pair */

        ov_ice_transaction_drop(ice, pair);

        if (OV_TIMER_INVALID != pair->timer.permission_renew) {

            loop->timer.unset(loop, pair->timer.permission_renew, NULL);
            pair->timer.permission_renew = OV_TIMER_INVALID;
        }

        if (OV_TIMER_INVALID != pair->timer.keepalive) {

            loop->timer.unset(loop, pair->timer.keepalive, NULL);
            pair->timer.keepalive = OV_TIMER_INVALID;
        }

        if (OV_TIMER_INVALID != pair->consent.timer) {

            loop->timer.unset(loop, pair->consent.timer, NULL);
            pair->consent.timer = OV_TIMER_INVALID;
        }
    }

    dtls_reset(pair);

    if (pair->dtls.ctx) {
        SSL_CTX_free(pair->dtls.ctx);
        pair->dtls.ctx = NULL;
    }

    pair->node.type = 0;
    pair = ov_data_pointer_free(pair);
    return NULL;
}

/*----------------------------------------------------------------------------*/

void *ov_ice_pair_free(void *self) {

    ov_ice_pair *pair = ov_ice_pair_cast(self);
    if (!pair)
        return self;

    return pair_destroy(pair);
}

/*----------------------------------------------------------------------------*/

static ssize_t pair_send_turn(const ov_ice_pair *pair, const uint8_t *input,
                             size_t size) {

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t transaction_id[13] = {0};

    if (!pair || !input || (size < 1))
        goto error;

    ov_ice_base *base = pair->local->base;

    OV_ASSERT(base);
    OV_ASSERT(pair->stream);
    OV_ASSERT(pair->stream->session);
    OV_ASSERT(pair->stream->session->ice);

    struct sockaddr_storage dest = {0};
    struct sockaddr_storage turn = {0};

    if (!ov_socket_fill_sockaddr_storage(&turn, base->local.data.sa.ss_family,
                                         pair->local->server.socket.host,
                                         pair->local->server.socket.port))
        goto error;

    if (!ov_socket_fill_sockaddr_storage(&dest, base->local.data.sa.ss_family,
                                         pair->remote->addr,
                                         pair->remote->port))
        goto error;

    socklen_t len = sizeof(struct sockaddr_in);
    if (turn.ss_family == AF_INET6)
        len = sizeof(struct sockaddr_in6);

    uint8_t *next = NULL;

    if (!ov_stun_frame_generate_transaction_id(transaction_id))
        goto error;

    if (!ov_turn_create_send(buffer, OV_UDP_PAYLOAD_OCTETS, &next,
                             transaction_id, &dest, input, size, false))
        goto error;

    ssize_t out = sendto(base->socket, buffer, (size_t)(next - buffer), 0,
                         (struct sockaddr *)&turn, len);

    return out;

error:
    return -1;
}

/*----------------------------------------------------------------------------*/

ssize_t ov_ice_pair_send(ov_ice_pair *pair, const uint8_t *buffer,
                         size_t size) {

    if (!pair || !buffer || !size)
        goto error;

    if (!pair->local)
        goto error;
    if (!pair->remote)
        goto error;

    ov_ice_base *base = pair->local->base;
    if (!base)
        goto error;

    if (OV_ICE_RELAYED == pair->local->type)
        return pair_send_turn(pair, buffer, size);

    struct sockaddr_storage dest = {0};

    if (!ov_socket_fill_sockaddr_storage(&dest, base->local.data.sa.ss_family,
                                         pair->remote->addr,
                                         pair->remote->port))
        goto error;

    socklen_t len = sizeof(struct sockaddr_in);
    if (dest.ss_family == AF_INET6)
        len = sizeof(struct sockaddr_in6);

    ssize_t out =
        sendto(base->socket, buffer, size, 0, (struct sockaddr *)&dest, len);

    return out;

error:
    return -1;
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      #DTLS
 *
 *      A stream uses one DTLS association, the one of its selected pair.
 *      A handshake belongs to the address which started it, and is held by
 *      a pair of that address until it is done. Whoever completes it is the
 *      peer of the SDP if, and only if, the certificate it presents has the
 *      fingerprint of the SDP (RFC 8842 5.1): no keys are used before that
 *      is checked, in either role, and only a verified association moves to
 *      the selected pair.
 *
 *      ------------------------------------------------------------------------
 */

static void log_ssl_error(const ov_ice_pair *pair, const char *what) {

    char errorstring[OV_ICE_SSL_ERROR_STRING_BUFFER_SIZE] = {0};

    unsigned long errorcode = ERR_get_error();
    ERR_error_string_n(errorcode, errorstring,
                       OV_ICE_SSL_ERROR_STRING_BUFFER_SIZE);

    ov_log_error("ICE %s|%i DTLS %s failed at pair %s:%i | %s:%i - %s",
                 pair->stream->session->uuid, pair->stream->index, what,
                 pair->local->addr, pair->local->port, pair->remote->addr,
                 pair->remote->port, errorstring);

    ERR_clear_error();
}

/*----------------------------------------------------------------------------*/

bool ov_ice_pair_certificate_matches(const ov_ice_pair *pair, X509 *cert) {

    if (!pair || !cert || !pair->stream)
        return false;

    return ov_dtls_verify_peer_fingerprint(cert,
                                           pair->stream->remote.fingerprint);
}

/*----------------------------------------------------------------------------*/

static bool fingerprint_matches(ov_ice_pair *pair) {

    if (!pair || !pair->dtls.ssl)
        return false;

    X509 *cert = SSL_get_peer_certificate(pair->dtls.ssl);
    if (!cert)
        return false;

    bool result = ov_ice_pair_certificate_matches(pair, cert);

    X509_free(cert);
    return result;
}

/*---------------------------------------------------------------------------*/

static bool export_srtp_keys(ov_ice_pair *pair) {

    if (!pair || !pair->dtls.ssl)
        return false;

    uint32_t keylen = OV_ICE_SRTP_KEY_MAX;
    uint32_t saltlen = OV_ICE_SRTP_SALT_MAX;

    const char *profile_name = ov_dtls_export_srtp_keys(
        pair->dtls.ssl, &keylen, &saltlen, pair->srtp.server.key,
        pair->srtp.server.salt, pair->srtp.client.key, pair->srtp.client.salt);
    if (!profile_name)
        return false;

    pair->srtp.key_len = keylen;
    pair->srtp.salt_len = saltlen;

    pair->srtp.profile = ov_data_pointer_free(pair->srtp.profile);
    pair->srtp.profile = ov_string_dup(profile_name);
    if (!pair->srtp.profile)
        return false;

    pair->srtp.ready = true;
    return true;
}

/*----------------------------------------------------------------------------*/

/* A passive handshake which is not done within this time is dropped, with
 * the association of its pair only */
#define OV_ICE_PAIR_HANDSHAKE_USEC (15ULL * 1000 * 1000)

/* An active handshake which failed is started again after this time */
#define OV_ICE_PAIR_HANDSHAKE_RETRY_USEC (1000ULL * 1000)

static bool handshake_timer(uint32_t id, void *userdata);

/*----------------------------------------------------------------------------*/

/* true if the association of the pair, which is gone, is to be started
 * again by us: nobody else does. The peer, passive, waits for a ClientHello,
 * and select_pair started one only when the pair was selected. */
static bool handshake_active_is_to_retry(const ov_ice_pair *pair) {

    const ov_ice_stream *stream = pair->stream;

    return !pair->dtls.ssl && (OV_ICE_DTLS_ACTIVE == pair->dtls.type) &&
           stream && (stream->selected == pair) &&
           (OV_ICE_DTLS_ACTIVE == stream->type) &&
           (OV_ICE_COMPLETED != stream->dtls) &&
           (0 != stream->remote.fingerprint[0]) &&
           (pair->handshake_attempts < OV_ICE_PAIR_HANDSHAKE_ACTIVE_MAX);
}

/*----------------------------------------------------------------------------*/

static void handshake_active_retry(ov_ice_pair *pair) {

    if (!handshake_active_is_to_retry(pair) ||
        (OV_TIMER_INVALID != pair->timer.handshake))
        return;

    ov_event_loop *loop = ov_ice_get_event_loop(pair->stream->session->ice);
    if (!loop)
        return;

    pair->timer.handshake = loop->timer.set(
        loop, OV_ICE_PAIR_HANDSHAKE_RETRY_USEC, pair, handshake_timer);
}

/*----------------------------------------------------------------------------*/

static bool handshake_timer_set(ov_ice_pair *pair) {

    ov_ice *ice = pair->stream->session->ice;
    ov_event_loop *loop = ov_ice_get_event_loop(ice);
    const ov_ice_config *config = ov_ice_config_of(ice);

    if (OV_TIMER_INVALID != pair->timer.handshake)
        return true;

    pair->timer.handshake = loop->timer.set(
        loop, config->dtls.reconnect_interval_usec, pair, handshake_timer);

    return (OV_TIMER_INVALID != pair->timer.handshake);
}

/*----------------------------------------------------------------------------*/

/* The timer of an association which is not done is its deadline as well:
 * without it the association is kept for as long as the session. If it
 * cannot be set, the association is dropped at once. */
static void handshake_timer_set_or_reset(ov_ice_pair *pair) {

    if (!handshake_timer_set(pair))
        dtls_reset(pair);
}

/*----------------------------------------------------------------------------*/

/* Deadline of an association which is done and waits for the answer: none but
 * the one of the session */
#define DEADLINE_OF_SESSION UINT64_MAX

static bool handshake_done(ov_ice_pair *pair) {

    ov_ice_stream *stream = pair->stream;

    if (0 == stream->remote.fingerprint[0]) {

        /* The peer was faster than its answer: nothing to check the
         * certificate with yet. The association is kept unverified until then
         * (ov_ice_pair_fingerprint_known), as long as the session waits to be
         * completed: the peer does not start again. It was dropped, while the
         * peer was done: there was no audio. */

        pair->dtls.handshake_deadline_usec = DEADLINE_OF_SESSION;

        return true;
    }

    if (!fingerprint_matches(pair)) {

        /* Someone completed a handshake, but not with the certificate of
         * the SDP: not the peer. Nothing of this association is used. */

        ov_log_error("ICE %s|%i DTLS fingerprint of peer does not match SDP "
                     "at pair %s:%i | %s:%i - dropping DTLS",
                     stream->session->uuid, stream->index, pair->local->addr,
                     pair->local->port, pair->remote->addr, pair->remote->port);

        dtls_reset(pair);
        return false;
    }

    if (!export_srtp_keys(pair)) {

        ov_log_error("ICE %s|%i no SRTP keys of DTLS at pair %s:%i | %s:%i",
                     stream->session->uuid, stream->index, pair->local->addr,
                     pair->local->port, pair->remote->addr, pair->remote->port);

        dtls_reset(pair);
        return false;
    }

    pair->dtls.verified = true;
    stream->dtls = OV_ICE_COMPLETED;

    if (OV_TIMER_INVALID != pair->timer.handshake) {

        ov_event_loop *loop = ov_ice_get_event_loop(stream->session->ice);
        loop->timer.unset(loop, pair->timer.handshake, NULL);
        pair->timer.handshake = OV_TIMER_INVALID;
    }

    ov_log_info("ICE %s|%i completed DTLS on pair %s %s:%i %s:%i",
                stream->session->uuid, stream->index,
                ov_ice_candidate_type_to_string(pair->local->type),
                pair->local->addr, pair->local->port, pair->remote->addr,
                pair->remote->port);

    if (stream->selected && (pair != stream->selected)) {

        /* Done over another pair than the selected one (e.g. the pair was
         * selected while the handshake was running): the certificate is the
         * one of the SDP, so it is the association of the peer, and moves
         * to the selected pair, as a verified one does when a pair is
         * selected afterwards. An association the selected pair had is
         * replaced: this is a new one of the peer (RFC 5763 6.6), which no
         * longer has the old keys. Nobody else gets here: a handshake is
         * not completed with replayed datagrams. */

        if (!ov_ice_pair_adopt_dtls(stream->selected, pair)) {
            dtls_reset(pair);
            return false;
        }
    }

    if (stream->selected && stream->selected->dtls.verified)
        ov_ice_stream_cb_selected_srtp_ready(stream);

    ov_ice_session_update(stream->session);
    return true;
}

/*----------------------------------------------------------------------------*/

/* Starts the window of passive DTLS 1.3 handshakes again once it is over */
static void passive_window_update(ov_ice_pair *pair) {

    uint64_t now = ov_time_get_current_time_usecs();

    if (now - pair->passive_handshake_window >=
        OV_ICE_PAIR_HANDSHAKE_PASSIVE_WINDOW_USEC) {
        pair->passive_handshake_window = now;
        pair->passive_handshake_attempts = 0;
    }
}

/* A passive DTLS 1.3 handshake counts once the peer returned our cookie: it
 * receives at its address. ClientHellos which only claim the address of the
 * peer (spoofed) do not use up its attempts: 5 of them in the window had kept
 * the peer from any handshake at the pair. */
static void count_passive_handshake(ov_ice_pair *pair) {

    if (!pair->passive_handshake_uncounted || !pair->dtls.ssl ||
        !ov_dtls_cookie_is_returned(pair->dtls.ssl))
        return;

    pair->passive_handshake_uncounted = false;
    passive_window_update(pair);
    pair->passive_handshake_attempts++;
}

static bool handshake_continue(ov_ice_pair *pair) {

    if (!pair || !pair->dtls.ssl)
        return false;

    if (pair->dtls.verified)
        return true;

    // done, see handshake_done
    if (DEADLINE_OF_SESSION == pair->dtls.handshake_deadline_usec)
        return handshake_done(pair);

    ERR_clear_error();

    int r = SSL_do_handshake(pair->dtls.ssl);

    count_passive_handshake(pair);

    if (1 == r)
        return handshake_done(pair);

    switch (SSL_get_error(pair->dtls.ssl, r)) {

    case SSL_ERROR_WANT_READ:
    case SSL_ERROR_WANT_WRITE:
    case SSL_ERROR_WANT_CONNECT:
    case SSL_ERROR_WANT_ACCEPT:
    case SSL_ERROR_WANT_X509_LOOKUP:
    case SSL_ERROR_WANT_ASYNC:
    case SSL_ERROR_WANT_ASYNC_JOB:
    case SSL_ERROR_WANT_CLIENT_HELLO_CB:

        // to be continued with the next packet, or by the timer
        return true;

    default:
        break;
    }

    log_ssl_error(pair, "handshake");
    dtls_reset(pair);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool handshake_timer(uint32_t id, void *userdata) {

    ov_ice_pair *pair = ov_ice_pair_cast(userdata);
    if (!pair)
        return false;

    UNUSED(id);
    pair->timer.handshake = OV_TIMER_INVALID;

    if (!pair->dtls.ssl) {

        // a retry, see handshake_active_retry
        if (handshake_active_is_to_retry(pair))
            ov_ice_pair_handshake_active(pair);

        return true;
    }

    if (pair->dtls.verified)
        return true;

    ov_ice *ice = pair->stream->session->ice;

    /* A handshake which is completed here completes the session, which
     * calls out */

    ov_ice_callback_enter(ice);

    /* Send the last flight again, if it is time to do so. OpenSSL gives up
     * after some attempts. */

    /* Bound passive DTLS handshakes (e.g. DTLS 1.3 HRR where OpenSSL does
     * not retransmit and DTLSv1_handle_timeout() stays 0) so an uncompleted
     * handshake cannot pin the stream's DTLS slot indefinitely. */
    if ((0 != pair->dtls.handshake_deadline_usec) &&
        (ov_time_get_current_time_usecs() >=
         pair->dtls.handshake_deadline_usec)) {

        dtls_reset(pair);

    } else if ((0 > DTLSv1_handle_timeout(pair->dtls.ssl)) &&
               (DEADLINE_OF_SESSION != pair->dtls.handshake_deadline_usec)) {

        /* (one which is done and waits for the SDP answer has the deadline of
         * the session only: a last flight which cannot be sent again is no
         * reason to drop it) */

        log_ssl_error(pair, "retransmission");
        dtls_reset(pair);

    } else if (handshake_continue(pair) && pair->dtls.ssl &&
               !pair->dtls.verified) {

        handshake_timer_set_or_reset(pair);
    }

    if (!pair->dtls.ssl)
        handshake_active_retry(pair);

    ov_ice_callback_leave(ice);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool dtls_create(ov_ice_pair *pair, SSL_CTX *ctx,
                        ov_ice_dtls_type type) {

    if (!pair || !ctx)
        return false;

    dtls_reset(pair);

    pair->dtls.type = type;
    pair->passive_handshake_uncounted = false;

    pair->dtls.ssl = SSL_new(ctx);
    if (!pair->dtls.ssl)
        goto error;

    BIO *read = BIO_new(BIO_s_mem());
    BIO *write = ov_ice_dtls_filter_pair_bio_create(pair);

    if (!read || !write) {
        BIO_free(read);
        BIO_free(write);
        goto error;
    }

    BIO_set_mem_eof_return(read, -1);

    // the BIOs are of the SSL from here on
    SSL_set_bio(pair->dtls.ssl, read, write);

    pair->dtls.read = read;
    pair->dtls.write = write;

    switch (type) {

    case OV_ICE_DTLS_ACTIVE:
        SSL_set_connect_state(pair->dtls.ssl);
        break;

    default:
        SSL_set_accept_state(pair->dtls.ssl);
        SSL_set_options(pair->dtls.ssl, SSL_OP_COOKIE_EXCHANGE);
        break;
    }

    return true;
error:
    dtls_reset(pair);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_pair_handshake_passive(ov_ice_pair *pair, const uint8_t *buffer,
                                   size_t size) {

    if (!pair || !buffer || !size || (size > INT_MAX))
        goto error;

    ov_ice *ice = pair->stream->session->ice;

    /* Each packet is a new start, until one has a cookie we handed out:
     * no state is kept for whoever did not show to receive at its
     * address. */

    if (!dtls_create(pair, ov_ice_get_dtls_ctx(ice), OV_ICE_DTLS_PASSIVE))
        goto error;

    if (0 >= BIO_write(pair->dtls.read, buffer, (int)size)) {
        dtls_reset(pair);
        goto error;
    }

#ifdef DTLS1_3_VERSION
    /* Route genuine DTLS 1.3 ClientHellos via SSL_do_handshake() to negotiate
     * DTLS 1.3 + hybrid PQC (X25519MLKEM768); route DTLS 1.2 ClientHellos and
     * malformed packets through DTLSv1_listen() to preserve stateless cookie
     * exchange and prevent DTLS slot seizure. */
    if (ov_dtls_client_hello_offers_dtls13(buffer, size)) {
        /* Counted in a window: counted for the lifetime of the pair, 5
         * handshakes broken off refused DTLS 1.3 at it for good. Counted
         * once our cookie is returned (count_passive_handshake). */
        passive_window_update(pair);

        if (pair->passive_handshake_attempts >=
            OV_ICE_PAIR_HANDSHAKE_PASSIVE_MAX) {
            dtls_reset(pair);
            goto error;
        }
        pair->passive_handshake_uncounted = true;

        if (!handshake_continue(pair))
            return true;

        if (pair->dtls.ssl) {

            /* handshaked: the handshake started, not done (see
             * ov_ice_pair.h): what the address sends goes to this
             * association from now on - the HelloRetryRequest is answered
             * by it, without a cookie checked so far. The deadline below
             * bounds how long it is kept. */
            pair->dtls.handshaked = true;
            if (!pair->dtls.verified) {
                if (DEADLINE_OF_SESSION != pair->dtls.handshake_deadline_usec)
                    pair->dtls.handshake_deadline_usec =
                        ov_time_get_current_time_usecs() +
                        OV_ICE_PAIR_HANDSHAKE_USEC;
                handshake_timer_set_or_reset(pair);
            }
        }

        return true;
    }
#endif
    BIO_ADDR *peer_bio = BIO_ADDR_new();
    if (!peer_bio) {
        dtls_reset(pair);
        goto error;
    }

    ERR_clear_error();

    int r = DTLSv1_listen(pair->dtls.ssl, peer_bio);

    BIO_ADDR_free(peer_bio);

    if (r < 1) {

        /* 0: a HelloVerifyRequest was sent, the peer is to answer with the
         * cookie. < 0: no ClientHello at all. */

        ERR_clear_error();
        dtls_reset(pair);
        return true;
    }

    pair->dtls.handshaked = true;

    // the answer to the ClientHello
    if (!handshake_continue(pair))
        return true;

    if (pair->dtls.ssl && !pair->dtls.verified) {

        /* As for DTLS 1.3 above: whoever returned the cookie and nothing
         * else kept the association as long as OpenSSL sent its flight
         * again. It is given the same time, then the association of this
         * pair is dropped (handshake_timer). */

        if (DEADLINE_OF_SESSION != pair->dtls.handshake_deadline_usec)
            pair->dtls.handshake_deadline_usec =
                ov_time_get_current_time_usecs() + OV_ICE_PAIR_HANDSHAKE_USEC;

        handshake_timer_set_or_reset(pair);
    }

    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_pair_dtls_io(ov_ice_pair *pair, const uint8_t *buffer,
                         size_t size) {

    char buf[OV_ICE_SSL_BUFFER_SIZE];

    if (!pair || !buffer || (size < 1) || (size > INT_MAX))
        goto error;

    if (!pair->dtls.ssl || !pair->dtls.read)
        goto error;

    /* Cap buffered unread bytes so a peer cannot grow the memory BIO
     * unbounded while still allowing fragmented DTLS 1.3 PQC ClientHellos. */
    if (BIO_ctrl_pending(pair->dtls.read) > 65536) {
        dtls_reset(pair);
        goto error;
    }

    if (0 >= BIO_write(pair->dtls.read, buffer, (int)size))
        goto error;

    /* One which is done and waits for the SDP answer is read below: what was
     * left unread filled the BIO until the association was dropped, and the
     * last flight, if lost, was not sent again */
    const bool waits = !pair->dtls.verified &&
                       (DEADLINE_OF_SESSION == pair->dtls.handshake_deadline_usec);

    if (!pair->dtls.verified && !waits) {

        handshake_continue(pair);

        // an alert of the peer, or a certificate not of the SDP
        if (!pair->dtls.ssl)
            handshake_active_retry(pair);

        return true;
    }

    /* Nothing is expected over DTLS itself, but alerts and retransmissions
     * of the peer are to be processed */

    for (;;) {
        ERR_clear_error();

        int out = SSL_read(pair->dtls.ssl, buf, OV_ICE_SSL_BUFFER_SIZE);

        if (out > 0) {
            ov_log_debug("%i bytes of unexpected SSL data received at pair "
                         "%s:%i | %s:%i",
                         out, pair->local->addr, pair->local->port,
                         pair->remote->addr, pair->remote->port);
            continue;
        }

        int err = SSL_get_error(pair->dtls.ssl, out);
        bool no_reason = (0 > out) && (0 == ERR_peek_error());
        ERR_clear_error();

        if ((SSL_ERROR_SYSCALL == err) && no_reason) {

            /* A record nobody of the association wrote. OpenSSL 3.1 (as of
             * openSUSE Leap 15) reads nothing any more afterwards: the media
             * goes on with its keys, else whoever knows the address of the
             * peer ends it with one datagram. What is not read is dropped. */
            (void)BIO_reset(pair->dtls.read);
            break;
        }

        if (SSL_ERROR_WANT_READ == err || SSL_ERROR_WANT_WRITE == err)
            break;

        if ((SSL_ERROR_SSL == err) &&
            (0 == (SSL_RECEIVED_SHUTDOWN & SSL_get_shutdown(pair->dtls.ssl)))) {

            /* No alert of the peer: a record OpenSSL cannot read is no reason
             * to end the media either, as in ov_ice_proxy */
            (void)BIO_reset(pair->dtls.read);
            break;
        }

        if (SSL_ERROR_ZERO_RETURN == err || SSL_ERROR_SSL == err ||
            SSL_ERROR_SYSCALL == err) {
            dtls_reset(pair);
            if (waits)
                handshake_active_retry(pair);
            goto error;
        }
        break;
    }

    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_pair_dtls_is_unfinished(const ov_ice_pair *pair) {

    return pair && pair->dtls.ssl && !pair->dtls.verified &&
           (OV_ICE_DTLS_PASSIVE == pair->dtls.type);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_pair_dtls_has_client_hello(const ov_ice_pair *pair,
                                       const uint8_t *buffer, size_t size) {

    uint8_t random[OV_DTLS_CLIENT_RANDOM_SIZE] = {0};

    if (!pair || !pair->dtls.ssl)
        return false;

    const uint8_t *hello = ov_dtls_client_hello_random(buffer, size);
    if (!hello)
        return false;

    if ((sizeof(random) !=
         SSL_get_client_random(pair->dtls.ssl, random, sizeof(random))) ||
        (0 != memcmp(random, hello, sizeof(random))))
        return false;

    /* The random alone is read by whoever reads along. A ClientHello which
     * returns a cookie (DTLS 1.2) is one of the handshake of the pair only
     * if the cookie is one of the address of the pair: the association was
     * started with such a cookie, the client sends it again with each
     * ClientHello of the handshake. The ClientHello of the peer which
     * returns the cookie of another address is not one of it. */

    uint16_t message_seq = 0;
    const uint8_t *cookie = NULL;
    size_t cookie_len = 0;

    if (!ov_dtls_client_hello_cookie(buffer, size, &message_seq, &cookie,
                                     &cookie_len) ||
        !cookie)
        return true;

    if (!pair->remote || !pair->stream || !pair->stream->session)
        return false;

    return ov_ice_dtls_cookie_store_verify(
        ov_ice_get_dtls_cookies(pair->stream->session->ice), pair->remote->addr,
        pair->remote->port, cookie, cookie_len);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_pair_dtls_hello_is_own(const ov_ice_pair *pair,
                                   const uint8_t *buffer, size_t size) {

    uint16_t message_seq = 0;
    const uint8_t *cookie = NULL;
    size_t cookie_len = 0;

    if (!pair || !pair->remote || !pair->stream || !pair->stream->session)
        return false;

    if (!ov_dtls_client_hello_cookie(buffer, size, &message_seq, &cookie,
                                     &cookie_len))
        return false;

    if (0 == message_seq)
        return true;

    if (!cookie)
        return false;

    return ov_ice_dtls_cookie_store_verify(
        ov_ice_get_dtls_cookies(pair->stream->session->ice), pair->remote->addr,
        pair->remote->port, cookie, cookie_len);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_pair_handshake_active(ov_ice_pair *pair) {

    if (!pair)
        goto error;

    ov_ice *ice = pair->stream->session->ice;

    // no fingerprint, nothing to identify the peer with
    if (0 == pair->stream->remote.fingerprint[0])
        goto error;

    // each one counts, also one which could not be created
    pair->handshake_attempts++;

    if (!dtls_create(pair, ov_ice_get_dtls_client_ctx(ice), OV_ICE_DTLS_ACTIVE))
        goto error;

    // sends the ClientHello
    if (!handshake_continue(pair))
        goto error;

    if (!handshake_timer_set(pair)) {
        dtls_reset(pair);
        goto error;
    }

    return true;
error:
    if (pair)
        handshake_active_retry(pair);
    return false;
}

/*----------------------------------------------------------------------------*/

void ov_ice_pair_fingerprint_known(ov_ice_pair *pair) {

    if (!pair || !pair->dtls.ssl || pair->dtls.verified ||
        ((DEADLINE_OF_SESSION != pair->dtls.handshake_deadline_usec) &&
         !SSL_is_init_finished(pair->dtls.ssl)))
        return;

    /* Not at once: the answer is still processed, and whoever is told that
     * the session is completed may drop it */

    ov_event_loop *loop = ov_ice_get_event_loop(pair->stream->session->ice);

    if (OV_TIMER_INVALID != pair->timer.handshake)
        loop->timer.unset(loop, pair->timer.handshake, NULL);

    pair->timer.handshake = loop->timer.set(loop, 1, pair, handshake_timer);

    if (OV_TIMER_INVALID == pair->timer.handshake)
        dtls_reset(pair);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_pair_adopt_dtls(ov_ice_pair *pair, ov_ice_pair *from) {

    if (!pair || !from || (pair == from) || !from->dtls.ssl)
        return false;

    if (pair->stream != from->stream)
        return false;

    dtls_reset(pair);

    ov_event_loop *loop = ov_ice_get_event_loop(pair->stream->session->ice);

    if (OV_TIMER_INVALID != from->timer.handshake) {
        loop->timer.unset(loop, from->timer.handshake, NULL);
        from->timer.handshake = OV_TIMER_INVALID;
    }

    pair->dtls.ssl = from->dtls.ssl;
    pair->dtls.read = from->dtls.read;
    pair->dtls.write = from->dtls.write;
    pair->dtls.type = from->dtls.type;
    pair->dtls.handshaked = from->dtls.handshaked;
    pair->dtls.verified = from->dtls.verified;
    pair->dtls.handshake_deadline_usec = from->dtls.handshake_deadline_usec;

    pair->srtp.ready = from->srtp.ready;
    pair->srtp.profile = from->srtp.profile;
    pair->srtp.key_len = from->srtp.key_len;
    pair->srtp.salt_len = from->srtp.salt_len;
    pair->srtp.server = from->srtp.server;
    pair->srtp.client = from->srtp.client;

    from->dtls.ssl = NULL;
    from->srtp.profile = NULL;
    dtls_reset(from);

    // what the association sends goes over the new pair
    BIO_set_data(pair->dtls.write, pair);

    if (!pair->dtls.verified)
        handshake_timer_set_or_reset(pair);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool send_keepalive(uint32_t id, void *userdata) {

    /* A Binding Indication over the selected pair (RFC 8445 11): what
     * keeps the bindings of NATs on the path when no media is sent. There
     * is no answer to it. */

    uint8_t buffer[64] = {0};
    uint8_t transaction_id[13] = {0};

    UNUSED(id);

    ov_ice_pair *pair = ov_ice_pair_cast(userdata);
    if (!pair)
        return false;

    pair->timer.keepalive = OV_TIMER_INVALID;

    // the pair of the media only
    if (!pair->stream || (pair->stream->selected != pair))
        return true;

    size_t size = sizeof(buffer);

    if (ov_stun_frame_generate_transaction_id(transaction_id) &&
        ov_stun_frame_set_indication(buffer, size) &&
        ov_stun_frame_set_method(buffer, size, STUN_BINDING) &&
        ov_stun_frame_set_magic_cookie(buffer, size) &&
        ov_stun_frame_set_transaction_id(buffer, size, transaction_id) &&
        ov_stun_frame_set_length(buffer, size,
                                 (uint16_t)ov_stun_fingerprint_encoding_length()) &&
        ov_stun_add_fingerprint(buffer, size, buffer + 20, NULL)) {

        ov_ice_pair_send(pair, buffer,
                         20 + ov_stun_fingerprint_encoding_length());
    }

    return ov_ice_pair_keepalive_start(pair);
}

/*----------------------------------------------------------------------------*/

static bool consent_check(uint32_t id, void *userdata);

/*----------------------------------------------------------------------------*/

static bool consent_set_timer(ov_ice_pair *pair) {

    ov_ice *ice = pair->stream->session->ice;
    ov_event_loop *loop = ov_ice_get_event_loop(ice);

    uint64_t min = 0;
    uint64_t max = 0;
    uint64_t timeout = 0;

    if (!loop || !ov_ice_i_consent(ice, &min, &max, &timeout))
        return false;

    // randomized, the checks of many sessions do not go out at once
    uint64_t interval = (max > min) ? ov_random_range(min, max) : min;

    pair->consent.timer = loop->timer.set(loop, interval, pair, consent_check);
    return (OV_TIMER_INVALID != pair->consent.timer);
}

/*----------------------------------------------------------------------------*/

static bool consent_check(uint32_t id, void *userdata) {

    /* Consent freshness (RFC 7675): media goes to the selected pair only as
     * long as the peer answers our checks. The keepalive (an Indication)
     * gets no answer: a peer which was gone kept the session completed
     * forever, its media went to an address nobody listens at. */

    UNUSED(id);

    ov_ice_pair *pair = ov_ice_pair_cast(userdata);
    if (!pair)
        return false;

    pair->consent.timer = OV_TIMER_INVALID;

    // the pair of the media only
    if (!pair->stream || (pair->stream->selected != pair))
        return true;

    ov_ice_stream *stream = pair->stream;
    ov_ice_session *session = stream->session;

    if (OV_ICE_FAILED == session->state)
        return true;

    uint64_t min = 0;
    uint64_t max = 0;
    uint64_t timeout = 0;

    if (!ov_ice_i_consent(session->ice, &min, &max, &timeout))
        return false;

    uint64_t now = ov_time_get_current_time_usecs();

    if (now - pair->consent.last_usec >= timeout) {

        ov_log_error("ICE %s|%i consent of the peer lost - session failed",
                     session->uuid, stream->index);

        stream->state = OV_ICE_FAILED;
        ov_ice_session_i_fail(session);
        return true;
    }

    /* A send which fails is a check without answer: the consent is lost by
     * its timeout, not by one lost datagram */
    ov_ice_pair_send_stun_binding_request(pair);

    // (set again later, the session goes on)
    if (!consent_set_timer(pair))
        ov_ice_i_timer_lost(session->ice);

    return true;
}

/*----------------------------------------------------------------------------*/

void ov_ice_pair_i_consent_granted(ov_ice_pair *pair) {

    if (pair)
        pair->consent.last_usec = ov_time_get_current_time_usecs();
}

/*----------------------------------------------------------------------------*/

static bool consent_start(ov_ice_pair *pair) {

    if (OV_TIMER_INVALID != pair->consent.timer)
        return true;

    // granted with the check which selected the pair
    ov_ice_pair_i_consent_granted(pair);
    return consent_set_timer(pair);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_pair_keepalive_start(ov_ice_pair *pair) {

    if (!pair || !pair->stream || !pair->stream->session)
        return false;

    ov_ice *ice = pair->stream->session->ice;

    if (!consent_start(pair)) {
        ov_log_error("ICE %s|%i no consent checks at the pair selected",
                     pair->stream->session->uuid, pair->stream->index);
        ov_ice_i_timer_lost(ice);
    }

    if (OV_TIMER_INVALID != pair->timer.keepalive)
        return true;

    ov_event_loop *loop = ov_ice_get_event_loop(ice);
    const ov_ice_config *config = ov_ice_config_of(ice);

    if (!loop)
        return false;

    uint64_t interval = config->limits.stun.keepalive_usecs;
    if (0 == interval)
        interval = OV_ICE_DEFAULT_KEEPALIVE_USECS;

    pair->timer.keepalive =
        loop->timer.set(loop, interval, pair, send_keepalive);

    if (OV_TIMER_INVALID != pair->timer.keepalive)
        return true;

    ov_ice_i_timer_lost(ice);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_pair_i_timers_ensure(ov_ice_pair *pair) {

    if (!pair || !pair->stream || !pair->stream->session || !pair->local)
        return true;

    bool ok = true;

    if ((OV_ICE_RELAYED == pair->local->type) && pair->local->base &&
        (OV_ICE_PAIR_FAILED != pair->state) &&
        (OV_TIMER_INVALID == pair->timer.permission_renew) &&
        !permission_timer_set(pair, OV_ICE_PAIR_PERMISSION_RETRY_USEC))
        ok = false;

    // the pair of the media, once its checks were started
    if ((pair->stream->selected != pair) || (0 == pair->consent.last_usec))
        return ok;

    if (OV_TIMER_INVALID == pair->consent.timer) {

        uint64_t min = 0;
        uint64_t max = 0;
        uint64_t timeout = 0;
        const uint64_t now = ov_time_get_current_time_usecs();

        /* The peer was not asked meanwhile, its consent is not lost: it has
         * half of the timeout to answer the checks which are sent again */
        if (ov_ice_i_consent(pair->stream->session->ice, &min, &max,
                             &timeout) &&
            (now > timeout / 2) &&
            (pair->consent.last_usec < now - timeout / 2))
            pair->consent.last_usec = now - timeout / 2;

        if (!consent_set_timer(pair))
            return false;
    }

    return ov_ice_pair_keepalive_start(pair) && ok;
}

/*----------------------------------------------------------------------------*/

/* Whether a check which could not be sent is like one which got lost: no
 * room right now, or no way to the peer right now (an interface goes down
 * and comes up, a route or an address changes). Others say that the
 * address cannot be sent to at all. */
static bool send_error_is_loss(int err) {

    switch (err) {

    case EAGAIN:
#if EWOULDBLOCK != EAGAIN
    case EWOULDBLOCK:
#endif
    case ENOBUFS:
    case EINTR:
    case ENETUNREACH:
    case EHOSTUNREACH:
    case ENETDOWN:
    case EHOSTDOWN:
    case EADDRNOTAVAIL:
    case EPERM: // dropped by a rule of the local firewall
        return true;

    default:
        return false;
    }
}

/*----------------------------------------------------------------------------*/

/* A pair whose checks cannot be sent (no route to the candidate) took the turn
 * of the others up to 100 times. After some errors in a row it waits, longer
 * each time, up to the maximum, and is given up after some 28 seconds: about
 * as long as the consent of a session which runs lasts, so a network which is
 * gone for a while during the setup does not end all pairs. */
#define SEND_ERRORS_AT_ONCE 3
#define SEND_ERRORS_MAX 60
#define SEND_ERROR_WAIT_MIN_USECS (100 * 1000)
#define SEND_ERROR_WAIT_MAX_USECS (500 * 1000)

static void check_not_sent(ov_ice_pair *pair, uint64_t now) {

    if (pair->send.errors < UINT16_MAX)
        pair->send.errors++;

    pair->send.not_before_usec = 0;

    if (pair->send.errors < SEND_ERRORS_AT_ONCE)
        return;

    uint64_t wait = SEND_ERROR_WAIT_MIN_USECS;

    for (uint16_t i = SEND_ERRORS_AT_ONCE;
         (i < pair->send.errors) && (wait < SEND_ERROR_WAIT_MAX_USECS); i++)
        wait *= 2;

    if (wait > SEND_ERROR_WAIT_MAX_USECS)
        wait = SEND_ERROR_WAIT_MAX_USECS;

    pair->send.not_before_usec = now + wait;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_pair_send_stun_binding_request(ov_ice_pair *pair) {

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};

    if (!pair)
        goto error;

    ov_ice_base *base = pair->local->base;
    ov_ice_stream *stream = base->stream;
    ov_ice_session *session = stream->session;
    bool lost = false;

    /* A check of the peer may be faster than its credentials: the pair failed
     * for good. It is checked once they are there. */
    if ((0 == stream->remote.user[0]) || (0 == stream->remote.pass[0])) {

        if (OV_ICE_PAIR_SUCCESS != pair->state)
            pair->state = OV_ICE_PAIR_WAITING;

        return true;
    }

    /* No memory for it right now: a check which got lost, as one which cannot
     * be sent */
    if (!ov_ice_transaction_create(session->ice, pair->transaction_id, 13,
                                   pair)) {
        lost = true;
        goto sent;
    }

    // a 487 to the request switches to the opposite of this role
    ov_ice_transaction_set_controlling(session->ice, pair->transaction_id,
                                       session->controlling);

    bool usecandidate = session->controlling ? pair->nominated : false;

    /* PRIORITY: the priority the local candidate had as peer reflexive
     * candidate (RFC 8445 7.1.1) - same local preference and component,
     * type preference of a peer reflexive candidate. */
    uint32_t priority_prflx =
        (110u << 24) | (pair->local->priority & 0x00FFFFFF);

    size_t encoded = ov_stun_ice_encode_binding_request(
        buffer, sizeof(buffer), pair->transaction_id, stream->uuid,
        stream->remote.user, stream->remote.pass, priority_prflx,
        session->controlling, session->tiebreaker, usecandidate);

    if (0 == encoded) {
        ov_ice_transaction_unset(session->ice, pair->transaction_id);
        goto error;
    }

    errno = 0;
    ssize_t out = ov_ice_pair_send(pair, buffer, encoded);

    /* A check which got lost is repeated, until the pair has had its number
     * of checks (or the consent of the peer is lost). The pair failed for
     * good with it, also the selected one of a session. */
    lost = (out < 0) && send_error_is_loss(errno);

    if ((out < 0) && !lost) {

        ov_ice_transaction_unset(session->ice, pair->transaction_id);
        goto error;
    }

    // no answer to it is awaited
    if (lost)
        ov_ice_transaction_unset(session->ice, pair->transaction_id);

    if (ov_ice_debug_stun(session->ice))
        ov_log_debug("STUN send binding request from %s:%i to %s:%i",
                     base->local.data.host, base->local.data.port,
                     pair->remote->addr, pair->remote->port);

sent:
    pair->progress_count++;
    pair->last_check_usec = ov_time_get_current_time_usecs();

    if (lost) {
        check_not_sent(pair, pair->last_check_usec);
    } else {
        pair->send.errors = 0;
        pair->send.not_before_usec = 0;
    }

    if (pair->state != OV_ICE_PAIR_SUCCESS)
        pair->state = OV_ICE_PAIR_PROGRESS;

    if (pair->progress_count > 100)
        goto error;

    /* (one which succeeded before is given up by its number of checks, or by
     * the consent of the peer) */
    if ((OV_ICE_PAIR_PROGRESS == pair->state) &&
        (pair->send.errors >= SEND_ERRORS_MAX))
        goto error;

    return true;
error:
    if (pair)
        pair->state = OV_ICE_PAIR_FAILED;
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_pair_turn_permission_confirmed(ov_ice_pair *pair) {

    /* The permission lasts 5 minutes (RFC 8656 9), it is created again
     * every 4 */

    if (!pair || !pair->local || (OV_ICE_RELAYED != pair->local->type) ||
        !pair->local->base)
        return false;

    return permission_timer_set(pair, OV_ICE_PAIR_PERMISSION_RENEW_USEC);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_pair_create_turn_permission(ov_ice_pair *pair) {

    /* Called again after a 438 (Stale Nonce), with the new nonce */
    return create_turn_permission(pair);
}