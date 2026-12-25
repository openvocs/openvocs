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
        @file           ov_stun_ice_auth.c
        @author         Markus Töpfer

        @ingroup        ov_ice

        @brief          Shared ICE STUN authentication, role-conflict check,
                        and wire encoding for ov_ice and ov_ice_proxy.

        ------------------------------------------------------------------------
*/
#include "../include/ov_stun_ice_auth.h"

#include "../include/ov_stun_attributes_rfc5245.h"
#include "../include/ov_stun_attributes_rfc5389.h"
#include "../include/ov_stun_binding.h"
#include "../include/ov_stun_error_code.h"
#include "../include/ov_stun_fingerprint.h"
#include "../include/ov_stun_frame.h"
#include "../include/ov_stun_message_integrity.h"
#include "../include/ov_stun_username.h"
#include "../include/ov_stun_xor_mapped_address.h"

#include <stdio.h>
#include <string.h>

/* "remote:local" of two ufrags of at most 256 characters (RFC 8839 5.4):
 * 513 bytes, the most of a USERNAME (RFC 8489 14.3), and the zero */
#define IMPL_STUN_UFRAG_MAX 256
#define IMPL_STUN_USER_MAX (2 * IMPL_STUN_UFRAG_MAX + 1 + 1)

/*----------------------------------------------------------------------------*/

ov_stun_ice_auth_status ov_stun_ice_auth_verify_request(
    const uint8_t *buffer, size_t length, uint8_t *attr[], size_t attr_size,
    bool require_fingerprint, ov_stun_ice_auth_lookup lookup, void *userdata,
    ov_stun_ice_auth_request *out) {

    if (!buffer || (length < 20) || !attr || (0 == attr_size) || !lookup ||
        !out)
        return OV_STUN_ICE_AUTH_ERROR;

    memset(out, 0, sizeof(*out));

    uint8_t *attr_username =
        ov_stun_attributes_get_type(attr, attr_size, STUN_USERNAME);
    uint8_t *attr_integrity =
        ov_stun_attributes_get_type(attr, attr_size, STUN_MESSAGE_INTEGRITY);
    uint8_t *attr_priority =
        ov_stun_attributes_get_type(attr, attr_size, ICE_PRIORITY);
    uint8_t *attr_controlling =
        ov_stun_attributes_get_type(attr, attr_size, ICE_CONTROLLING);
    uint8_t *attr_controlled =
        ov_stun_attributes_get_type(attr, attr_size, ICE_CONTROLLED);

    if (!attr_username || !attr_integrity || !attr_priority)
        return OV_STUN_ICE_AUTH_BAD_REQUEST;

    if ((!attr_controlling && !attr_controlled) ||
        (attr_controlling && attr_controlled))
        return OV_STUN_ICE_AUTH_BAD_REQUEST;

    if (require_fingerprint &&
        !ov_stun_attributes_get_type(attr, attr_size, STUN_FINGERPRINT))
        return OV_STUN_ICE_AUTH_BAD_REQUEST;

    uint32_t priority = 0;
    if (!ov_stun_ice_priority_decode(
            attr_priority, length - (size_t)(attr_priority - buffer),
            &priority))
        return OV_STUN_ICE_AUTH_BAD_REQUEST;

    uint8_t *name_ptr = NULL;
    size_t name_length = 0;
    if (!ov_stun_username_decode(attr_username,
                                 length - (size_t)(attr_username - buffer),
                                 &name_ptr, &name_length))
        return OV_STUN_ICE_AUTH_BAD_REQUEST;

    uint8_t *colon = memchr(name_ptr, ':', name_length);
    if (!colon)
        return OV_STUN_ICE_AUTH_UNAUTHORIZED;

    ssize_t ufrag_len = colon - name_ptr;
    if (ufrag_len < 1)
        return OV_STUN_ICE_AUTH_BAD_REQUEST;

    ov_stun_ice_auth_credentials creds = {0};
    if (!lookup(userdata, (const char *)name_ptr, (size_t)ufrag_len, &creds))
        return OV_STUN_ICE_AUTH_UNAUTHORIZED;

    if (!creds.local_pass || (0 == creds.local_pass[0]))
        return OV_STUN_ICE_AUTH_UNAUTHORIZED;

    if (!ov_stun_check_message_integrity((uint8_t *)buffer, length, attr,
                                         attr_size, (uint8_t *)creds.local_pass,
                                         strlen(creds.local_pass), true))
        return OV_STUN_ICE_AUTH_UNAUTHORIZED;

    /* The password was looked up by the USERNAME: one behind the
     * MESSAGE-INTEGRITY is not covered by the HMAC, and was cleared from
     * attr[] by the check. The request is not authenticated then. */
    if (attr_username !=
        ov_stun_attributes_get_type(attr, attr_size, STUN_USERNAME))
        return OV_STUN_ICE_AUTH_UNAUTHORIZED;

    /* Populate local_pass as soon as authentication succeeds so authenticated
     * error responses (e.g. 487 Role Conflict) can sign MESSAGE-INTEGRITY. */
    out->local_pass = creds.local_pass;

    /* RFC 8489 §14.5: attributes after MESSAGE-INTEGRITY are not covered by
     * HMAC and were cleared from attr[] by ov_stun_check_message_integrity.
     * Re-fetch and re-decode every security-relevant attribute now. */
    attr_priority = ov_stun_attributes_get_type(attr, attr_size, ICE_PRIORITY);
    attr_controlling =
        ov_stun_attributes_get_type(attr, attr_size, ICE_CONTROLLING);
    attr_controlled =
        ov_stun_attributes_get_type(attr, attr_size, ICE_CONTROLLED);
    uint8_t *attr_use_candidate =
        ov_stun_attributes_get_type(attr, attr_size, ICE_USE_CANDIDATE);

    if (!attr_priority)
        return OV_STUN_ICE_AUTH_BAD_REQUEST;

    if (!ov_stun_ice_priority_decode(
            attr_priority, length - (size_t)(attr_priority - buffer),
            &priority))
        return OV_STUN_ICE_AUTH_BAD_REQUEST;

    if ((!attr_controlling && !attr_controlled) ||
        (attr_controlling && attr_controlled))
        return OV_STUN_ICE_AUTH_BAD_REQUEST;

    /* RFC 8445 §7.3.1.1: role conflict detection */
    uint64_t peer_tiebreaker = 0;
    bool role_change = false;

    if (creds.controlling) {

        if (attr_controlling) {

            if (!ov_stun_ice_controlling_decode(
                    attr_controlling,
                    length - (size_t)(attr_controlling - buffer),
                    &peer_tiebreaker))
                return OV_STUN_ICE_AUTH_BAD_REQUEST;

            if (creds.tiebreaker >= peer_tiebreaker)
                return OV_STUN_ICE_AUTH_ROLE_CONFLICT;

            role_change = true;
        }

    } else {

        if (attr_controlled) {

            if (!ov_stun_ice_controlled_decode(
                    attr_controlled,
                    length - (size_t)(attr_controlled - buffer),
                    &peer_tiebreaker))
                return OV_STUN_ICE_AUTH_BAD_REQUEST;

            if (creds.tiebreaker < peer_tiebreaker)
                return OV_STUN_ICE_AUTH_ROLE_CONFLICT;

            role_change = true;
        }
    }

    out->local_pass = creds.local_pass;
    out->priority = priority;
    out->use_candidate = (NULL != attr_use_candidate);
    out->role_change_needed = role_change;
    out->peer_tiebreaker = peer_tiebreaker;

    return OV_STUN_ICE_AUTH_OK;
}

/*----------------------------------------------------------------------------*/

bool ov_stun_ice_auth_verify_response(const uint8_t *buffer, size_t length,
                                      uint8_t *attr[], size_t attr_size,
                                      const char *peer_pass,
                                      bool require_fingerprint) {

    if (!buffer || (length < 20) || !attr || (0 == attr_size))
        return false;

    if (!peer_pass || (0 == peer_pass[0]))
        return false;

    if (require_fingerprint &&
        !ov_stun_attributes_get_type(attr, attr_size, STUN_FINGERPRINT))
        return false;

    return ov_stun_check_message_integrity((uint8_t *)buffer, length, attr,
                                           attr_size, (uint8_t *)peer_pass,
                                           strlen(peer_pass), true);
}

/*----------------------------------------------------------------------------*/

bool ov_stun_ice_auth_decode_success_attrs(const uint8_t *buffer, size_t length,
                                           uint8_t *attr[], size_t attr_size,
                                           ov_socket_data *xor_mapped,
                                           uint32_t *priority) {

    if (!buffer || (length < 20) || !attr || (0 == attr_size) || !xor_mapped)
        return false;

    uint8_t *xmap =
        ov_stun_attributes_get_type(attr, attr_size, STUN_XOR_MAPPED_ADDRESS);
    if (!xmap)
        return false;

    ov_socket_data mapped = {0};
    struct sockaddr_storage *xor_ptr = &mapped.sa;

    if (!ov_stun_xor_mapped_address_decode(
            xmap, length - (size_t)(xmap - buffer), buffer, &xor_ptr))
        return false;

    mapped = ov_socket_data_from_sockaddr_storage(&mapped.sa);

    uint32_t prio_val = 0;
    uint8_t *prio = ov_stun_attributes_get_type(attr, attr_size, ICE_PRIORITY);
    if (prio) {
        if (!ov_stun_ice_priority_decode(prio, length - (size_t)(prio - buffer),
                                         &prio_val))
            return false;
    }

    *xor_mapped = mapped;
    if (priority)
        *priority = prio_val;

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_stun_ice_auth_decode_error_code(const uint8_t *buffer, size_t length,
                                        uint8_t *attr[], size_t attr_size,
                                        uint16_t *error_code) {

    if (!buffer || (length < 20) || !attr || (0 == attr_size) || !error_code)
        return false;

    uint8_t *err =
        ov_stun_attributes_get_type(attr, attr_size, STUN_ERROR_CODE);
    if (!err)
        return false;

    *error_code =
        ov_stun_error_code_decode_code(err, length - (size_t)(err - buffer));
    return (0 != *error_code);
}

/*----------------------------------------------------------------------------*/

size_t ov_stun_ice_encode_binding_request(
    uint8_t *buffer, size_t size, const uint8_t *transaction_id,
    const char *local_ufrag, const char *remote_ufrag, const char *remote_pass,
    uint32_t priority, bool controlling, uint64_t tiebreaker,
    bool use_candidate) {

    if (!buffer || (size < 20) || !transaction_id || !local_ufrag ||
        !local_ufrag[0] || !remote_ufrag || !remote_ufrag[0] || !remote_pass ||
        !remote_pass[0])
        return 0;

    char username[IMPL_STUN_USER_MAX] = {0};
    int username_len = snprintf(username, sizeof(username), "%s:%s",
                                remote_ufrag, local_ufrag);
    if ((username_len < 1) || ((size_t)username_len >= sizeof(username)))
        return 0;

    size_t required = 20;
    required += ov_stun_message_integrity_encoding_length();
    required += ov_stun_fingerprint_encoding_length();
    required += ov_stun_ice_priority_encoding_length();

    size_t ulen = ov_stun_username_encoding_length((uint8_t *)username,
                                                   (size_t)username_len);
    if (0 == ulen)
        return 0;
    required += ulen;

    if (use_candidate)
        required += ov_stun_ice_use_candidate_encoding_length();

    required += controlling ? ov_stun_ice_controlling_encoding_length()
                            : ov_stun_ice_controlled_encoding_length();

    if (required > size)
        return 0;

    memset(buffer, 0, required);

    uint8_t *start = buffer;
    uint8_t *ptr = buffer;

    if (!ov_stun_frame_set_request(start, required) ||
        !ov_stun_frame_set_method(start, required, STUN_BINDING) ||
        !ov_stun_frame_set_magic_cookie(start, required) ||
        !ov_stun_frame_set_length(start, required, (uint16_t)(required - 20)) ||
        !ov_stun_frame_set_transaction_id(start, required, transaction_id))
        return 0;

    ptr = start + 20;

    if (controlling) {
        if (!ov_stun_ice_controlling_encode(
                ptr, required - (size_t)(ptr - start), &ptr, tiebreaker))
            return 0;
    } else {
        if (!ov_stun_ice_controlled_encode(
                ptr, required - (size_t)(ptr - start), &ptr, tiebreaker))
            return 0;
    }

    if (use_candidate) {
        if (!ov_stun_ice_use_candidate_encode(
                ptr, required - (size_t)(ptr - start), &ptr))
            return 0;
    }

    if (!ov_stun_ice_priority_encode(ptr, required - (size_t)(ptr - start),
                                     &ptr, priority))
        return 0;

    if (!ov_stun_username_encode(ptr, required - (size_t)(ptr - start), &ptr,
                                 (uint8_t *)username, (size_t)username_len))
        return 0;

    if (!ov_stun_add_message_integrity(start, required, ptr, &ptr,
                                       (const uint8_t *)remote_pass,
                                       strlen(remote_pass)))
        return 0;

    if (!ov_stun_add_fingerprint(start, required, ptr, &ptr))
        return 0;

    return (size_t)(ptr - start);
}

/*----------------------------------------------------------------------------*/

size_t ov_stun_ice_encode_success_response(
    uint8_t *buffer, size_t size, const uint8_t *request, size_t request_len,
    const struct sockaddr_storage *remote_sa, const char *local_pass) {

    if (!buffer || (size < 20) || !request || (request_len < 20) ||
        !remote_sa || !local_pass || !local_pass[0])
        return 0;

    memset(buffer, 0, size);

    uint8_t *next = NULL;

    if (!ov_stun_frame_set_success_response(buffer, size) ||
        !ov_stun_frame_set_magic_cookie(buffer, size) ||
        !ov_stun_frame_set_method(buffer, size, STUN_BINDING) ||
        !ov_stun_frame_set_transaction_id(
            buffer, size,
            ov_stun_frame_get_transaction_id(request, request_len)))
        return 0;

    if (!ov_stun_xor_mapped_address_encode(buffer + 20, size - 20, buffer,
                                           &next, remote_sa))
        return 0;

    size_t len = (size_t)(next - buffer);
    if (!ov_stun_frame_set_length(buffer, size, (uint16_t)(len - 20)))
        return 0;

    if (!ov_stun_add_message_integrity(buffer, size, buffer + len, &next,
                                       (const uint8_t *)local_pass,
                                       strlen(local_pass)))
        return 0;

    len = (size_t)(next - buffer);

    if (!ov_stun_add_fingerprint(buffer, size, buffer + len, &next))
        return 0;

    return (size_t)(next - buffer);
}

/*----------------------------------------------------------------------------*/

size_t ov_stun_ice_encode_error_response(uint8_t *buffer, size_t size,
                                         const uint8_t *request,
                                         size_t request_len,
                                         ov_stun_ice_auth_status status,
                                         const char *local_pass) {

    if (!buffer || (size < 20) || !request || (request_len < 20))
        return 0;

    bool (*setter)(uint8_t *, size_t, uint8_t **) = NULL;

    switch (status) {
    case OV_STUN_ICE_AUTH_BAD_REQUEST:
        setter = ov_stun_error_code_set_bad_request;
        break;
    case OV_STUN_ICE_AUTH_UNAUTHORIZED:
        setter = ov_stun_error_code_set_unauthorized;
        break;
    case OV_STUN_ICE_AUTH_ROLE_CONFLICT:
        setter = ov_stun_error_code_set_ice_role_conflict;
        break;
    default:
        return 0;
    }

    memset(buffer, 0, size);

    size_t len = ov_stun_error_code_generate_response(request, request_len,
                                                      buffer, size, setter);
    if (0 == len)
        return 0;

    uint8_t *next = NULL;

    if (local_pass && local_pass[0]) {
        if (!ov_stun_add_message_integrity(buffer, size, buffer + len, &next,
                                           (const uint8_t *)local_pass,
                                           strlen(local_pass)))
            return 0;
        len = (size_t)(next - buffer);
    }

    if (!ov_stun_add_fingerprint(buffer, size, buffer + len, &next))
        return 0;

    return (size_t)(next - buffer);
}
