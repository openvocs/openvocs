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
        @file           ov_ice_base_turn.c
        @author         Markus

        @date           2024-09-18

        ICE TURN allocation, challenge/auth, refresh, data indication and permissions.

        ------------------------------------------------------------------------
*/
#include "ov_ice_base_internal.h"

/*
 *      ------------------------------------------------------------------------
 *
 *      #TURN client (RFC 5766)
 *
 *      Allocate with the long term credential of the server config, keep
 *      the allocation with Refresh, receive what peers send to the relayed
 *      address within Data indications. Permissions are created by the
 *      pairs of the relayed candidate (ov_ice_pair.c), what they send is
 *      wrapped in Send indications.
 *
 *      Channels are not used.
 *
 *      ------------------------------------------------------------------------
 */

bool ov_ice_base_turn_challenge(ov_ice_candidate *candidate,
                                const uint8_t *buffer, size_t length,
                                uint8_t *attr[], size_t attr_size) {

    unsigned char md[EVP_MAX_MD_SIZE] = {0};
    unsigned int md_len = 0;
    char *input = NULL;
    bool result = false;

    if (!candidate || !buffer || !attr)
        goto done;

    uint8_t *attr_realm =
        ov_stun_attributes_get_type(attr, attr_size, STUN_REALM);
    uint8_t *attr_nonce =
        ov_stun_attributes_get_type(attr, attr_size, STUN_NONCE);

    if (!attr_realm || !attr_nonce)
        goto done;

    uint8_t *realm = NULL;
    uint8_t *nonce = NULL;
    size_t realm_len = 0;
    size_t nonce_len = 0;

    if (!ov_stun_realm_decode(attr_realm, length - ((size_t)(attr_realm - buffer)),
                              &realm, &realm_len))
        goto done;

    if (!ov_stun_nonce_decode(attr_nonce, length - ((size_t)(attr_nonce - buffer)),
                              &nonce, &nonce_len))
        goto done;

    // 763 octets is what the RFC allows
    if (!realm || !nonce || (0 == realm_len) || (0 == nonce_len) ||
        (realm_len > 763) || (nonce_len > 763))
        goto done;

    // used as strings
    if (memchr(realm, 0, realm_len) || memchr(nonce, 0, nonce_len))
        goto done;

    /* Once a TURN allocation is live, pin the authenticated realm so an
     * on-path attacker cannot poison candidate->turn.key via a forged 438. */
    if ((OV_ICE_GATHERING_SUCCESS == candidate->gathering) &&
        candidate->turn.realm) {
        if ((strlen(candidate->turn.realm) != realm_len) ||
            (0 != memcmp(candidate->turn.realm, realm, realm_len)))
            goto done;
    }

    char *new_realm = NULL;
    char *new_nonce = NULL;

    new_realm = strndup((char *)realm, realm_len);
    new_nonce = strndup((char *)nonce, nonce_len);

    if (!new_realm || !new_nonce) {
        free(new_realm);
        free(new_nonce);
        goto done;
    }

    /* key = MD5(username ":" realm ":" password), RFC 5389 15.4 */

    size_t size = strlen(candidate->server.auth.user) + realm_len +
                  strlen(candidate->server.auth.pass) + 3;

    input = calloc(1, size);
    if (!input) {
        free(new_realm);
        free(new_nonce);
        goto done;
    }

    snprintf(input, size, "%s:%s:%s", candidate->server.auth.user, new_realm,
             candidate->server.auth.pass);

    if (1 != EVP_Digest(input, strlen(input), md, &md_len, EVP_md5(), NULL)) {
        free(new_realm);
        free(new_nonce);
        goto done;
    }

    if (md_len != sizeof(candidate->turn.key)) {
        free(new_realm);
        free(new_nonce);
        goto done;
    }

    candidate->turn.realm = ov_data_pointer_free(candidate->turn.realm);
    candidate->turn.nonce = ov_data_pointer_free(candidate->turn.nonce);
    candidate->turn.realm = new_realm;
    candidate->turn.nonce = new_nonce;

    memcpy(candidate->turn.key, md, sizeof(candidate->turn.key));
    candidate->turn.key_valid = true;
    result = true;

done:
    if (input) {
        OPENSSL_cleanse(input, strlen(input));
        free(input);
    }
    OPENSSL_cleanse(md, sizeof(md));
    return result;
}

/*----------------------------------------------------------------------------*/

static bool turn_refresh(uint32_t id, void *userdata);

/*----------------------------------------------------------------------------*/

/* A Refresh without answer is sent again after this time */
#define TURN_REFRESH_RETRY_SECONDS 2

static bool turn_refresh_schedule(ov_ice_candidate *candidate) {

    ov_event_loop *loop =
        ov_ice_get_event_loop(candidate->base->stream->session->ice);

    if (OV_TIMER_INVALID != candidate->turn.timer_refresh)
        loop->timer.unset(loop, candidate->turn.timer_refresh, NULL);

    /* Well before the allocation expires. If there is no answer to a Refresh
     * the next one is sent soon: after the same time again the allocation was
     * expired, with one datagram lost. Once it is expired for sure there is
     * no need to hurry. */

    uint64_t seconds = candidate->turn.lifetime / 2;

    if ((0 < candidate->turn.refresh_unanswered) &&
        (TURN_REFRESH_RETRY_SECONDS < seconds) &&
        ((uint64_t)candidate->turn.refresh_unanswered *
             TURN_REFRESH_RETRY_SECONDS <=
         seconds))
        seconds = TURN_REFRESH_RETRY_SECONDS;

    if (0 == seconds)
        seconds = 1;

    candidate->turn.timer_refresh =
        loop->timer.set(loop, seconds * 1000 * 1000, candidate, turn_refresh);

    if (OV_TIMER_INVALID != candidate->turn.timer_refresh)
        return true;

    ov_log_error("ICE could not set the timer for the refresh of a TURN "
                 "allocation, tried again with the next answer of the server");
    return false;
}

/*----------------------------------------------------------------------------*/

static bool turn_refresh_send(ov_ice_candidate *candidate) {

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t *next = NULL;

    ov_ice_base *base = candidate->base;
    ov_ice *ice = base->stream->session->ice;

    if (!candidate->turn.key_valid || !candidate->turn.realm ||
        !candidate->turn.nonce)
        return false;

    // one request at a time
    ov_ice_transaction_unset(ice, candidate->transaction_id);

    if (!ov_ice_transaction_create(ice, candidate->transaction_id, 13,
                                   candidate))
        return false;

    if (!ov_turn_refresh_generate_request_long_term(
            buffer, OV_UDP_PAYLOAD_OCTETS, &next, candidate->transaction_id,
            NULL, 0, (uint8_t *)candidate->server.auth.user,
            strlen(candidate->server.auth.user),
            (uint8_t *)candidate->turn.realm, strlen(candidate->turn.realm),
            (uint8_t *)candidate->turn.nonce, strlen(candidate->turn.nonce),
            candidate->turn.key, sizeof(candidate->turn.key), true) ||
        (0 >= ov_ice_base_i_send_to_server(base, candidate, buffer, (size_t)(next - buffer)))) {

        ov_ice_transaction_unset(ice, candidate->transaction_id);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool turn_refresh(uint32_t id, void *userdata) {

    UNUSED(id);

    ov_ice_candidate *candidate = ov_ice_candidate_cast(userdata);
    if (!candidate || !candidate->base)
        return false;

    candidate->turn.timer_refresh = OV_TIMER_INVALID;

    if (OV_ICE_GATHERING_SUCCESS != candidate->gathering)
        return true;

    candidate->turn.refresh_attempts = 0;

    if (UINT32_MAX > candidate->turn.refresh_unanswered)
        candidate->turn.refresh_unanswered++;

    turn_refresh_send(candidate);
    return turn_refresh_schedule(candidate);
}

/*----------------------------------------------------------------------------*/

static void turn_allocation_lost(ov_ice_base *base,
                                 ov_ice_candidate *candidate) {

    /* No relay, nothing to send over it */

    ov_event_loop *loop = ov_ice_get_event_loop(base->stream->session->ice);

    candidate->gathering = OV_ICE_GATHERING_FAILED;

    if (OV_TIMER_INVALID != candidate->turn.timer_refresh)
        loop->timer.unset(loop, candidate->turn.timer_refresh, NULL);

    candidate->turn.timer_refresh = OV_TIMER_INVALID;

    for (ov_ice_pair *pair = base->stream->pairs; pair;
         pair = ov_node_next(pair)) {

        if ((pair->local == candidate) && (pair != base->stream->selected))
            pair->state = OV_ICE_PAIR_FAILED;
    }

    /* The media went over the relay: there is none any more, which the
     * session has to tell (as for a lost socket, see ov_ice_base_core.c) */
    ov_ice_session *session = base->stream->session;

    if (base->stream->selected && (candidate == base->stream->selected->local) &&
        (OV_ICE_FAILED != session->state)) {

        session->state = OV_ICE_FAILED;
        ov_ice_session_drop_later(session);
        ov_ice_session_state_callback(session->ice, session->uuid,
                                      session->state);
    }
}

/*----------------------------------------------------------------------------*/

static ov_ice_candidate *
turn_candidate_of_response(ov_ice_base *base, const ov_socket_data *remote,
                           const uint8_t *buffer, size_t length) {

    /* Peek the relayed candidate waiting for this response without consuming
     * the transaction yet: callers unset the transaction only after validating
     * sender, state, and MESSAGE-INTEGRITY / challenge rules. */

    if (ov_stun_frame_class_is_request(buffer, length) ||
        ov_stun_frame_class_is_indication(buffer, length))
        return NULL;

    ov_ice_candidate *candidate = ov_ice_candidate_cast(ov_ice_transaction_peek(
        base->stream->session->ice,
        ov_stun_frame_get_transaction_id(buffer, length)));

    if (!candidate || (OV_ICE_RELAYED != candidate->type) ||
        (candidate->base != base) || !ov_ice_base_i_sender_is_server(candidate, remote))
        return NULL;

    return candidate;
}

/*----------------------------------------------------------------------------*/

static uint16_t turn_error_code(const uint8_t *buffer, size_t length,
                                uint8_t *attr[], size_t attr_size) {

    uint8_t *error =
        ov_stun_attributes_get_type(attr, attr_size, STUN_ERROR_CODE);

    if (!error)
        return 0;

    return ov_stun_error_code_decode_code(error, length - ((size_t)(error - buffer)));
}

/*----------------------------------------------------------------------------*/

bool ov_ice_base_i_turn_process_allocate(ov_ice_base *base,
                                          const ov_socket_data *remote,
                                          const uint8_t *buffer, size_t length,
                                          uint8_t *attr[], size_t attr_size) {

    if (!base || !remote || !buffer || !length || !attr || !attr_size)
        goto error;

    ov_ice_candidate *candidate =
        turn_candidate_of_response(base, remote, buffer, length);

    if (!candidate || (OV_ICE_GATHERING != candidate->gathering))
        goto ignore;

    const uint8_t *tid = ov_stun_frame_get_transaction_id(buffer, length);

    if (ov_stun_frame_class_is_error_response(buffer, length)) {

        /* 401: the server asks for the credential, with realm and nonce.
         * 438: the nonce is not valid any longer, here is the next. */

        uint16_t code = turn_error_code(buffer, length, attr, attr_size);

        if ((401 == code) || (438 == code)) {

            if (candidate->turn.attempts >= 3) {
                /* RFC 5389 10.2.2: 401/438 error responses do not carry
                 * MESSAGE-INTEGRITY; fail once authentication retries are
                 * exhausted. */
                ov_ice_transaction_unset(base->stream->session->ice, tid);

                ov_log_error(
                    "ICE %s|%i TURN allocation at %s:%i failed with %i",
                    base->stream->session->uuid, base->stream->index,
                    remote->host, remote->port, code);

                candidate->gathering = OV_ICE_GATHERING_FAILED;
                goto ignore;
            }

            if (!ov_ice_base_turn_challenge(candidate, buffer, length, attr,
                                            attr_size))
                goto ignore;

            ov_ice_transaction_unset(base->stream->session->ice, tid);
            candidate->turn.attempts++;

            if (!ov_ice_base_send_turn_allocate_request(base, candidate) ||
                !ov_ice_gather_i_request_sent(candidate))
                candidate->gathering = OV_ICE_GATHERING_FAILED;

            goto ignore;
        }

        /* Once credentials have been established, require MESSAGE-INTEGRITY
         * before failing the allocation on a non-challenge error response. */
        if (candidate->turn.key_valid &&
            !ov_stun_check_message_integrity((uint8_t *)buffer, length, attr,
                                             attr_size, candidate->turn.key,
                                             sizeof(candidate->turn.key), true))
            goto ignore;

        ov_ice_transaction_unset(base->stream->session->ice, tid);

        ov_log_error("ICE %s|%i TURN allocation at %s:%i failed with %i",
                     base->stream->session->uuid, base->stream->index,
                     remote->host, remote->port, code);

        candidate->gathering = OV_ICE_GATHERING_FAILED;
        goto ignore;
    }

    /* Success - of the server which knows the credential */

    if (!candidate->turn.key_valid ||
        !ov_stun_check_message_integrity((uint8_t *)buffer, length, attr,
                                         attr_size, candidate->turn.key,
                                         sizeof(candidate->turn.key), true))
        goto ignore;

    ov_ice_transaction_unset(base->stream->session->ice, tid);

    uint8_t *attr_relayed =
        ov_stun_attributes_get_type(attr, attr_size, TURN_XOR_RELAYED_ADDRESS);

    /* The transaction is done, so the answer is final: a success without
     * (usable) relayed address is an allocation which failed, the
     * candidate would stay in gathering forever otherwise. */

    if (!attr_relayed) {

        ov_log_error("ICE %s|%i TURN allocation at %s:%i without relayed "
                     "address",
                     base->stream->session->uuid, base->stream->index,
                     remote->host, remote->port);

        candidate->gathering = OV_ICE_GATHERING_FAILED;
        goto ignore;
    }

    ov_socket_data relayed = {0};
    struct sockaddr_storage *ptr = &relayed.sa;

    if (!ov_turn_attr_xor_relayed_address_decode(
            attr_relayed, length - ((size_t)(attr_relayed - buffer)), buffer, &ptr)) {

        ov_log_error("ICE %s|%i TURN allocation at %s:%i with a relayed "
                     "address which cannot be decoded",
                     base->stream->session->uuid, base->stream->index,
                     remote->host, remote->port);

        candidate->gathering = OV_ICE_GATHERING_FAILED;
        goto ignore;
    }

    relayed = ov_socket_data_from_sockaddr_storage(&relayed.sa);

    if (0 == relayed.host[0])
        goto ignore;

    memset(candidate->addr, 0, OV_HOST_NAME_MAX);
    snprintf(candidate->addr, OV_HOST_NAME_MAX, "%s", relayed.host);
    candidate->port = relayed.port;

    /* The related address of a relayed candidate is the mapped address
     * (RFC 8445 5.1.1.2) */

    uint8_t *attr_mapped =
        ov_stun_attributes_get_type(attr, attr_size, STUN_XOR_MAPPED_ADDRESS);

    if (attr_mapped) {

        ov_socket_data mapped = {0};
        ptr = &mapped.sa;

        if (ov_stun_xor_mapped_address_decode(
                attr_mapped, length - ((size_t)(attr_mapped - buffer)), buffer, &ptr)) {

            mapped = ov_socket_data_from_sockaddr_storage(&mapped.sa);

            if (0 != mapped.host[0]) {
                memset(candidate->raddr, 0, OV_HOST_NAME_MAX);
                snprintf(candidate->raddr, OV_HOST_NAME_MAX, "%s", mapped.host);
                candidate->rport = mapped.port;
            }
        }
    }

    candidate->turn.lifetime = 600;

    uint8_t *attr_lifetime =
        ov_stun_attributes_get_type(attr, attr_size, TURN_LIFETIME);

    if (attr_lifetime)
        ov_turn_attr_lifetime_decode(attr_lifetime,
                                     length - ((size_t)(attr_lifetime - buffer)),
                                     &candidate->turn.lifetime);

    candidate->gathering = OV_ICE_GATHERING_SUCCESS;

    turn_refresh_schedule(candidate);

    ov_log_debug("ICE %s|%i TURN allocation %s:%i at server %s:%i",
                 base->stream->session->uuid, base->stream->index,
                 candidate->addr, candidate->port, remote->host, remote->port);

    ov_ice_stream_process_remote_gathered(base->stream, candidate);

ignore:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_base_i_turn_process_refresh(ov_ice_base *base,
                                         const ov_socket_data *remote,
                                         const uint8_t *buffer, size_t length,
                                         uint8_t *attr[], size_t attr_size) {

    if (!base || !remote || !buffer || !length || !attr || !attr_size)
        goto error;

    ov_ice_candidate *candidate =
        turn_candidate_of_response(base, remote, buffer, length);

    if (!candidate || (OV_ICE_GATHERING_SUCCESS != candidate->gathering))
        goto ignore;

    const uint8_t *tid = ov_stun_frame_get_transaction_id(buffer, length);

    if (ov_stun_frame_class_is_error_response(buffer, length)) {

        uint16_t code = turn_error_code(buffer, length, attr, attr_size);

        // a new nonce: retry at most twice with pinned realm
        if ((438 == code) && (candidate->turn.refresh_attempts < 2) &&
            ov_ice_base_turn_challenge(candidate, buffer, length, attr,
                                       attr_size)) {

            ov_ice_transaction_unset(base->stream->session->ice, tid);
            candidate->turn.refresh_attempts++;
            if (turn_refresh_send(candidate))
                goto ignore;
        }

        /* Require MESSAGE-INTEGRITY before tearing down a live TURN allocation
         * so a forged/unauthenticated error packet cannot kill the relay. */
        if (!ov_stun_check_message_integrity((uint8_t *)buffer, length, attr,
                                             attr_size, candidate->turn.key,
                                             sizeof(candidate->turn.key), true))
            goto ignore;

        ov_ice_transaction_unset(base->stream->session->ice, tid);

        ov_log_error("ICE %s|%i TURN refresh at %s:%i failed with %i",
                     base->stream->session->uuid, base->stream->index,
                     remote->host, remote->port, code);

        turn_allocation_lost(base, candidate);
        goto ignore;
    }

    if (!ov_stun_check_message_integrity((uint8_t *)buffer, length, attr,
                                         attr_size, candidate->turn.key,
                                         sizeof(candidate->turn.key), true))
        goto ignore;

    ov_ice_transaction_unset(base->stream->session->ice, tid);
    candidate->turn.refresh_attempts = 0;

    const bool retrying = (0 != candidate->turn.refresh_unanswered);
    candidate->turn.refresh_unanswered = 0;

    uint8_t *attr_lifetime =
        ov_stun_attributes_get_type(attr, attr_size, TURN_LIFETIME);

    uint32_t lifetime = 0;

    if (attr_lifetime &&
        ov_turn_attr_lifetime_decode(
            attr_lifetime, length - ((size_t)(attr_lifetime - buffer)), &lifetime) &&
        (0 != lifetime) && (lifetime != candidate->turn.lifetime)) {

        candidate->turn.lifetime = lifetime;
        turn_refresh_schedule(candidate);

    } else if (retrying ||
               (OV_TIMER_INVALID == candidate->turn.timer_refresh)) {

        // the timer is the one to send it again, or it could not be set
        turn_refresh_schedule(candidate);
    }

ignore:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_base_i_turn_process_data(ov_ice_base *base,
                                      const ov_socket_data *remote,
                                      const uint8_t *buffer, size_t length,
                                      uint8_t *attr[], size_t attr_size) {

    /* What a peer sent to the relayed address, forwarded by the server */

    if (!base || !remote || !buffer || !length || !attr || !attr_size)
        goto error;

    if (!ov_stun_frame_class_is_indication(buffer, length))
        goto ignore;

    // no Data within Data
    if (base->relay)
        goto ignore;

    /* Of the server of an allocation of this socket, nobody else */

    ov_ice_candidate *candidate = NULL;

    void *next = base->candidates->iter(base->candidates);

    while (next) {

        ov_ice_candidate *c = NULL;
        next = base->candidates->next(base->candidates, next, (void **)&c);

        if (c && (OV_ICE_RELAYED == c->type) &&
            (OV_ICE_GATHERING_SUCCESS == c->gathering) &&
            ov_ice_base_i_sender_is_server(c, remote)) {

            candidate = c;
            break;
        }
    }

    if (!candidate)
        goto ignore;

    uint8_t *attr_peer =
        ov_stun_attributes_get_type(attr, attr_size, TURN_XOR_PEER_ADDRESS);

    uint8_t *attr_data =
        ov_stun_attributes_get_type(attr, attr_size, TURN_ATTR_DATA);

    if (!attr_peer || !attr_data)
        goto ignore;

    ov_socket_data peer = {0};
    struct sockaddr_storage *ptr = &peer.sa;

    if (!ov_turn_attr_xor_peer_address_decode(
            attr_peer, length - ((size_t)(attr_peer - buffer)), buffer, &ptr))
        goto ignore;

    struct sockaddr_storage sa = peer.sa;
    peer = ov_socket_data_from_sockaddr_storage(&sa);
    peer.sa = sa;

    if (0 == peer.host[0])
        goto ignore;

    const uint8_t *data = NULL;
    size_t size = 0;

    if (!ov_turn_attr_data_decode(attr_data, length - ((size_t)(attr_data - buffer)),
                                  &data, &size))
        goto ignore;

    if (!data || (0 == size) || (data < buffer) ||
        (data + size > buffer + length))
        goto ignore;

    /* The data is part of the buffer of io_external */

    base->relay = candidate;
    ov_ice_base_i_io_dispatch(base, (uint8_t *)data, size, &peer);
    base->relay = NULL;

ignore:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_base_i_turn_process_create_permission(
    ov_ice_base *base, const ov_socket_data *remote, const uint8_t *buffer,
    size_t length, uint8_t *attr[], size_t attr_size) {

    if (!base || !remote || !buffer || !length || !attr || !attr_size)
        goto error;

    if (ov_stun_frame_class_is_request(buffer, length) ||
        ov_stun_frame_class_is_indication(buffer, length))
        goto ignore;

    const uint8_t *tid = ov_stun_frame_get_transaction_id(buffer, length);

    ov_ice_pair *pair = ov_ice_pair_cast(
        ov_ice_transaction_peek(base->stream->session->ice, tid));

    if (!pair || !pair->local || (OV_ICE_RELAYED != pair->local->type) ||
        (pair->local->base != base) || !ov_ice_base_i_sender_is_server(pair->local, remote))
        goto ignore;

    if (ov_stun_frame_class_is_success_response(buffer, length)) {

        // (the candidates of a pair are the ones of the stream)
        ov_ice_candidate *relayed = (ov_ice_candidate *)pair->local;

        if (ov_stun_check_message_integrity((uint8_t *)buffer, length, attr,
                                            attr_size, relayed->turn.key,
                                            sizeof(relayed->turn.key), true)) {
            ov_ice_transaction_unset(base->stream->session->ice, tid);
            pair->permission_attempts = 0;
            ov_ice_pair_turn_permission_confirmed(pair);
        }

        goto ignore;
    }

    if (!ov_stun_frame_class_is_error_response(buffer, length))
        goto ignore;

    uint16_t code = turn_error_code(buffer, length, attr, attr_size);

    /* The candidates of a pair are the ones of the stream, the pair just
     * does not change them */

    ov_ice_candidate *local = (ov_ice_candidate *)pair->local;

    if ((438 == code) && (pair->permission_attempts < 2) &&
        ov_ice_base_turn_challenge(local, buffer, length, attr, attr_size)) {

        ov_ice_transaction_unset(base->stream->session->ice, tid);
        pair->permission_attempts++;
        if (ov_ice_pair_create_turn_permission(pair))
            goto ignore;
    }

    /* Require MESSAGE-INTEGRITY before failing a pair on a TURN permission
     * error so an unauthenticated spoofed packet cannot tear down the pair. */
    if (!ov_stun_check_message_integrity((uint8_t *)buffer, length, attr,
                                         attr_size, local->turn.key,
                                         sizeof(local->turn.key), true))
        goto ignore;

    ov_ice_transaction_unset(base->stream->session->ice, tid);

    ov_log_error("ICE %s|%i TURN permission for %s:%i failed with %i",
                 base->stream->session->uuid, base->stream->index,
                 pair->remote->addr, pair->remote->port, code);

    if (pair != base->stream->selected)
        pair->state = OV_ICE_PAIR_FAILED;

ignore:
    return true;
error:
    return false;
}


/*----------------------------------------------------------------------------*/

void ov_ice_base_i_turn_deallocate(ov_ice_base *base) {

    /* A Refresh with a lifetime of 0 deletes the allocation (RFC 8656
     * 7.1). Without it the relay stays open at the server, for whoever
     * knows its address, until the lifetime is over. Nobody waits for the
     * answer: this is sent once, with the socket about to be closed. */

    if (!base->candidates || (0 > base->socket))
        return;

    size_t items = ov_list_count(base->candidates);

    for (size_t i = 1; i <= items; i++) {

        ov_ice_candidate *candidate =
            ov_ice_candidate_cast(ov_list_get(base->candidates, i));

        if (!candidate || (candidate->base != base))
            continue;

        if ((OV_ICE_GATHERING_SUCCESS != candidate->gathering) ||
            !candidate->turn.key_valid || !candidate->turn.realm ||
            !candidate->turn.nonce)
            continue;

        uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};
        uint8_t transaction_id[13] = {0};
        uint8_t *next = NULL;

        if (!ov_random_bytes(transaction_id, 12))
            continue;

        if (!ov_turn_refresh_generate_request_lifetime(
                buffer, OV_UDP_PAYLOAD_OCTETS, &next, transaction_id, NULL, 0,
                (uint8_t *)candidate->server.auth.user,
                strlen(candidate->server.auth.user),
                (uint8_t *)candidate->turn.realm, strlen(candidate->turn.realm),
                (uint8_t *)candidate->turn.nonce, strlen(candidate->turn.nonce),
                candidate->turn.key, sizeof(candidate->turn.key), true, 0))
            continue;

        ov_ice_base_i_send_to_server(base, candidate, buffer, (size_t)(next - buffer));
    }
}


/*----------------------------------------------------------------------------*/

bool ov_ice_base_i_turn_allocate_resend(ov_ice_base *base,
                                        ov_ice_candidate *candidate) {

    /* The request of the transaction of the candidate */

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t *ptr = buffer;
    uint8_t *nxt = NULL;
    bool ok = false;

    if (candidate->turn.key_valid && candidate->turn.realm &&
        candidate->turn.nonce) {

        ok = ov_turn_allocate_generate_request_long_term(
            ptr, OV_UDP_PAYLOAD_OCTETS, &nxt, candidate->transaction_id, NULL,
            0, (uint8_t *)candidate->server.auth.user,
            strlen(candidate->server.auth.user),
            (uint8_t *)candidate->turn.realm, strlen(candidate->turn.realm),
            (uint8_t *)candidate->turn.nonce, strlen(candidate->turn.nonce),
            candidate->turn.key, sizeof(candidate->turn.key), true);

    } else {

        /* Without, to be told realm and nonce (RFC 5766 6.1) */

        ok = ov_turn_allocate_generate_request(ptr, OV_UDP_PAYLOAD_OCTETS, &nxt,
                                               candidate->transaction_id, NULL,
                                               0, true);
    }

    return ok && (0 < ov_ice_base_i_send_to_server(base, candidate, ptr,
                                                   (size_t)(nxt - ptr)));
}

/*----------------------------------------------------------------------------*/

bool ov_ice_base_send_turn_allocate_request(ov_ice_base *base,
                                            ov_ice_candidate *candidate) {

    if (!base || !candidate)
        goto error;

    if (candidate->base != base)
        goto error;

    ov_ice *ice = base->stream->session->ice;

    if (!ov_ice_transaction_create(ice, candidate->transaction_id, 13,
                                   candidate))
        goto error;

    if (!ov_ice_base_i_turn_allocate_resend(base, candidate)) {

        ov_ice_transaction_unset(ice, candidate->transaction_id);
        goto error;
    }

    return true;
error:
    return false;
}
