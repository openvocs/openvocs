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
        @file           ov_stun_ice_auth.h
        @author         Markus Töpfer

        @ingroup        ov_ice

        @brief          Shared ICE STUN authentication, role-conflict check,
                        and wire encoding for ov_ice and ov_ice_proxy.

        ------------------------------------------------------------------------
*/
#ifndef ov_stun_ice_auth_h
#define ov_stun_ice_auth_h

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <ov_net/ov_socket.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Authentication and validation outcome for an incoming ICE STUN request. */
typedef enum ov_stun_ice_auth_status {

    OV_STUN_ICE_AUTH_OK = 0,               /**< Authenticated and valid. */
    OV_STUN_ICE_AUTH_BAD_REQUEST = 400,    /**< Malformed STUN request (400). */
    OV_STUN_ICE_AUTH_UNAUTHORIZED = 401,   /**< Unknown user or bad integrity (401). */
    OV_STUN_ICE_AUTH_ROLE_CONFLICT = 487,  /**< ICE role conflict (487). */
    OV_STUN_ICE_AUTH_ERROR = -1            /**< Internal/argument error. */

} ov_stun_ice_auth_status;

/*----------------------------------------------------------------------------*/

/**
 * Local ICE stream credentials returned by ov_stun_ice_auth_lookup.
 *
 * Allocated by the library only: members are appended in later versions,
 * sizeof is no contract.
 */
typedef struct ov_stun_ice_auth_credentials {

    const char *local_pass; /**< Local ICE password for MESSAGE-INTEGRITY. */
    bool controlling;       /**< True if local agent is in controlling role. */
    uint64_t tiebreaker;    /**< Local ICE role tiebreaker value. */

} ov_stun_ice_auth_credentials;

/*----------------------------------------------------------------------------*/

/**
        Lookup callback resolving local ICE stream credentials for a STUN
        USERNAME local ufrag (the substring before ':').

        @returns true if a matching stream/session was found and out was filled
*/
typedef bool (*ov_stun_ice_auth_lookup)(void *userdata,
                                        const char *local_ufrag,
                                        size_t local_ufrag_len,
                                        ov_stun_ice_auth_credentials *out);

/*----------------------------------------------------------------------------*/

/** Authenticated attributes extracted from an incoming ICE STUN request. */
typedef struct ov_stun_ice_auth_request {

    const char *local_pass;  /**< Local ICE password used to authenticate. */
    uint32_t priority;       /**< Authenticated ICE PRIORITY attribute. */
    bool use_candidate;      /**< True if USE-CANDIDATE was authenticated. */
    bool role_change_needed; /**< True if local agent must switch ICE role. */
    uint64_t peer_tiebreaker;/**< Peer tiebreaker from CONTROLLING/CONTROLLED. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_stun_ice_auth_request;

/*----------------------------------------------------------------------------*/

/**
        Authenticate and validate an incoming ICE STUN Binding Request.

        Enforces RFC 8445 / RFC 8489 §14.5:
          - Verifies required attributes (USERNAME, MESSAGE-INTEGRITY,
            PRIORITY, exactly one of CONTROLLING / CONTROLLED, and optional
            FINGERPRINT).
          - Resolves local credentials via lookup callback and verifies
            mandatory non-empty password + MESSAGE-INTEGRITY.
          - Re-extracts PRIORITY, CONTROLLING/CONTROLLED, and USE-CANDIDATE
            only AFTER MESSAGE-INTEGRITY clears unauthenticated trailing
            attributes.
          - Performs ICE role conflict detection (RFC 8445 §7.3.1.1).
*/
ov_stun_ice_auth_status ov_stun_ice_auth_verify_request(
    const uint8_t *buffer, size_t length, uint8_t *attr[], size_t attr_size,
    bool require_fingerprint, ov_stun_ice_auth_lookup lookup, void *userdata,
    ov_stun_ice_auth_request *out);

/*----------------------------------------------------------------------------*/

/**
        Authenticate an incoming ICE STUN Binding Response (success or error).

        Enforces mandatory non-empty peer_pass and valid MESSAGE-INTEGRITY
        (RFC 8445 §7.2.5.2.2 / §7.2.5.2.4), and strips any attributes
        appearing after MESSAGE-INTEGRITY from attr[].
*/
bool ov_stun_ice_auth_verify_response(const uint8_t *buffer, size_t length,
                                      uint8_t *attr[], size_t attr_size,
                                      const char *peer_pass,
                                      bool require_fingerprint);

/*----------------------------------------------------------------------------*/

/**
        Decode XOR-MAPPED-ADDRESS (required) and ICE-PRIORITY (optional) from
        an already authenticated STUN Binding Success Response.
*/
bool ov_stun_ice_auth_decode_success_attrs(const uint8_t *buffer, size_t length,
                                           uint8_t *attr[], size_t attr_size,
                                           ov_socket_data *xor_mapped,
                                           uint32_t *priority);

/*----------------------------------------------------------------------------*/

/**
        Decode STUN ERROR-CODE from an already authenticated STUN Error
        Response.
*/
bool ov_stun_ice_auth_decode_error_code(const uint8_t *buffer, size_t length,
                                        uint8_t *attr[], size_t attr_size,
                                        uint16_t *error_code);

/*----------------------------------------------------------------------------*/

/**
        Encode an authenticated ICE STUN Binding Request (header,
        CONTROLLING/CONTROLLED, optional USE-CANDIDATE, PRIORITY,
        USERNAME="remote_ufrag:local_ufrag", MESSAGE-INTEGRITY, FINGERPRINT).

        @returns encoded byte length, or 0 on error.
*/
size_t ov_stun_ice_encode_binding_request(
    uint8_t *buffer, size_t size, const uint8_t *transaction_id,
    const char *local_ufrag, const char *remote_ufrag, const char *remote_pass,
    uint32_t priority, bool controlling, uint64_t tiebreaker,
    bool use_candidate);

/*----------------------------------------------------------------------------*/

/**
        Encode an authenticated ICE STUN Binding Success Response
        (XOR-MAPPED-ADDRESS + MESSAGE-INTEGRITY + FINGERPRINT).

        @returns encoded byte length, or 0 on error.
*/
size_t ov_stun_ice_encode_success_response(
    uint8_t *buffer, size_t size, const uint8_t *request, size_t request_len,
    const struct sockaddr_storage *remote_sa, const char *local_pass);

/*----------------------------------------------------------------------------*/

/**
        Encode an ICE STUN Binding Error Response (400 / 401 / 487) with
        optional MESSAGE-INTEGRITY (when @p local_pass is non-empty, e.g. for
        487 Role Conflict per RFC 8445 §7.3.1.1) and FINGERPRINT.

        @returns encoded byte length, or 0 on error.
*/
size_t ov_stun_ice_encode_error_response(uint8_t *buffer, size_t size,
                                         const uint8_t *request,
                                         size_t request_len,
                                         ov_stun_ice_auth_status status,
                                         const char *local_pass);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_stun_ice_auth_h */
