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
        @file           ov_vocs_turn.h
        @author         Markus Töpfer
        @date           2026-12-17

        Passwords with an end for a TURN server, handed out to the clients
        which are logged in (event "get_ice_servers", see ov_vocs_api.h).

        The TURN server (ov_turn_server, or any other one with the "REST API"
        or "use-auth-secret") shares a secret with the vocs. Both compute:

            username   = "<end, seconds since 1970>:<user of the login>"
            credential = base64(HMAC-SHA1(secret, username))

        The secret is the first line of its file (without CR or LF), as for
        ov_turn_server. The file is read for each request and wiped from
        memory afterwards: a new secret is used at once.

        Config ("turn" of ov_vocs_api_config_from_value):

            "turn" : {
                "secret" : { "path" : "/etc/openvocs/ov_turn_server/secret" },
                "ttl"    : 86400,
                "urls"   : [ "turn:192.0.2.1:3478",
                             "turns:turn.example.org:5349?transport=tcp" ]
            }

        Without secret/path or without urls nothing is handed out, the
        clients use the ICE servers of their own config.

        ------------------------------------------------------------------------
*/
#ifndef ov_vocs_turn_h
#define ov_vocs_turn_h

#include <ov_value/ov_value.h>

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Seconds a credential is valid, if not configured. */
#define OV_VOCS_TURN_TTL_DEFAULT (24ULL * 3600)

/** Least seconds of the config, less is set to this. */
#define OV_VOCS_TURN_TTL_MIN 60ULL

/** Most seconds of the config, more is set to this. */
#define OV_VOCS_TURN_TTL_MAX (30ULL * 24 * 3600)

/** URLs of the config, further ones are ignored. */
#define OV_VOCS_TURN_URLS_MAX 8

/** Bytes of an URL with its 0, longer ones are ignored. */
#define OV_VOCS_TURN_URL_MAX 256

/** Bytes of a username with its 0: STUN allows 513 (RFC 8489, 14.3). */
#define OV_VOCS_TURN_USERNAME_MAX 514

/** Bytes of a credential with its 0: base64 of 20 bytes is 28. */
#define OV_VOCS_TURN_CREDENTIAL_MAX 32

/** Event of the clients, answered with the ICE servers. */
#define OV_VOCS_TURN_EVENT "get_ice_servers"

/** Config of the credentials for a TURN server. */
typedef struct ov_vocs_turn_config {

    struct {

        char path[PATH_MAX]; /**< File of the secret, empty: none. */

    } secret; /**< Secret shared with the TURN server. */

    /** Seconds a credential is valid, 0: OV_VOCS_TURN_TTL_DEFAULT. */
    uint64_t ttl;

    size_t urls; /**< Number of url used. */

    /** URLs of the TURN servers, handed out to the clients. */
    char url[OV_VOCS_TURN_URLS_MAX][OV_VOCS_TURN_URL_MAX];

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_vocs_turn_config;

/** Read the config from input, the object "turn". Errors are logged, the
 * config is not used then (no secret). */
ov_vocs_turn_config ov_vocs_turn_config_from_value(const ov_value *input);

/** true if credentials are handed out: a secret and at least one url. */
bool ov_vocs_turn_enabled(const ov_vocs_turn_config *config);

/** Log a warning if the file of the secret is accessible by others, or is not
 * there. To be called once, when the config is used. */
void ov_vocs_turn_check(const ov_vocs_turn_config *config);

/**
    Compute username and credential, valid until end (seconds since 1970).

    @param secret       shared with the TURN server, not empty
    @param user         name of the user, may be empty
    @param end          seconds since 1970 the credential is valid until
    @param username     set to "<end>:<user>"
    @param credential   set to base64(HMAC-SHA1(secret, username))

    @returns false if user is too long, or on error (both are empty then)
*/
bool ov_vocs_turn_credential(const char *secret, const char *user, uint64_t end,
                             char username[OV_VOCS_TURN_USERNAME_MAX],
                             char credential[OV_VOCS_TURN_CREDENTIAL_MAX]);

/**
    The answer to the event, with a credential for user valid from now
    (seconds since 1970) for the ttl:

        {
            "ice_servers" : [ { "urls" : [ ... ],
                                "username" : "<end>:<user>",
                                "credential" : "..." } ],
            "ttl"     : <seconds>,
            "expires" : <end>
        }

    @returns NULL if not enabled, or if the secret cannot be read
*/
ov_value *ov_vocs_turn_ice_servers(const ov_vocs_turn_config *config,
                                   const char *user, uint64_t now);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_vocs_turn_h */
