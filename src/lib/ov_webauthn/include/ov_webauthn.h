/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_webauthn.h
        @author         Töpfer, Markus

        @date           2026-09-14

        WebAuthn as second factor: registration of authenticators (ES256
        keys, attestation "none") and login with them.
        An authenticator without ES256 (RS256 only), or one which answers with
        another attestation than the "none" it is asked for (as "packed" of
        itself), cannot be registered.

        The relying party ID is the domain given, the origin of the browser
        must be `https://<domain>[:port]`. ov_webauthn_set_relying_party
        restricts both to the ones configured.

        A challenge is valid once, for the purpose and the user it was created
        for, for challenge_timeout_usecs. Both registration and login are
        checked against the user the caller expects - the user it
        authenticated with a password before: a challenge of another user is
        refused.

        Per user, the user data of ov_vocs_db carries

            "webauthn_user_id" : "<base64url of 32 random octets>",
            "auth" :
            {
                "<base64url credential id>" :
                {
                    "credential_id" : "<base64url>",
                    "sign_count"    : <number>,
                    "rp_id_hash"    : "<base64url of SHA-256 of the RP ID>",
                    "aaguid"        : "<base64url>",
                    "certificate"   : { "type":2, "alg":-7, "crv":1,
                                        "x":"<base64url>", "y":"<base64url>" }
                }
            }

        All binary members of the browser's data are expected as base64url
        without padding, as the browser's ArrayBuffers encoded by the client.

        Thread safe (internal challenge mutex + ov_vocs_db lock).

        ------------------------------------------------------------------------
*/
#ifndef ov_webauthn_h
#define ov_webauthn_h

#include <limits.h>
#include <stdint.h>
#include <ov_net/ov_event_loop.h>
#include <ov_value/ov_value.h>
#include <ov_vocs_db/ov_vocs_db.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Default WebAuthn relying-party display name. */
#define OV_WEBAUTHN_DEFAULT_RP_NAME "openvocs"
/** Default challenge validity window in microseconds (60 s). */
#define OV_WEBAUTHN_DEFAULT_CHALLENGE_TIMEOUT_USECS (60 * 1000 * 1000)
/** Default maximum number of concurrent outstanding challenges. */
#define OV_WEBAUTHN_DEFAULT_MAX_CHALLENGES 10000

/*----------------------------------------------------------------------------*/

/** Opaque WebAuthn second-factor authenticator manager. */
typedef struct ov_webauthn ov_webauthn;

/*----------------------------------------------------------------------------*/

/** Configuration for ov_webauthn_create(). */
typedef struct ov_webauthn_config {

    ov_event_loop *loop; /**< Required event loop used for challenge expiry timers. */
    ov_vocs_db *db;      /**< Required user credential database. */

    /**
     * Name of the relying party shown by the authenticator (copied).
     * NULL selects OV_WEBAUTHN_DEFAULT_RP_NAME.
     */
    const char *rp_name;

    /**
     * Challenge lifetime in microseconds; 0 selects
     * OV_WEBAUTHN_DEFAULT_CHALLENGE_TIMEOUT_USECS.
     */
    uint64_t challenge_timeout_usecs;

    /**
     * Maximum concurrent open challenges; 0 selects
     * OV_WEBAUTHN_DEFAULT_MAX_CHALLENGES. Further challenges are refused once
     * this limit is reached.
     */
    size_t max_challenges;

    /**
     * Require user verification (PIN, biometrics: the UV flag of the
     * authenticator data) at registration and login, and ask for it
     * ("userVerification": "required"). false (default): user presence is
     * enough, user verification is "preferred". Read from
     * "require_user_verification" by ov_webauthn_config_from_value.
     */
    bool require_user_verification;

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_webauthn_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 * Create a new WebAuthn manager instance.
 *
 * @param config Configuration (loop and db are required).
 * @return Newly allocated ov_webauthn instance, or NULL on error.
 */
ov_webauthn *ov_webauthn_create(ov_webauthn_config config);
/** Free a WebAuthn manager and all pending challenges (NULL is safe). */
ov_webauthn *ov_webauthn_free(ov_webauthn *self);
/** Cast an untyped pointer to ov_webauthn if magic bytes match. */
ov_webauthn *ov_webauthn_cast(const void *data);

/*----------------------------------------------------------------------------*/

/**
 * Reads the object "webauthn" of input (or input itself):
 *
 *      { "rp_name" : "...", "challenge_timeout_secs" : 60,
 *        "max_challenges" : 10000, "require_user_verification" : false }
 *
 * rp_name points into input. loop and db are to be set by the caller.
 */
ov_webauthn_config ov_webauthn_config_from_value(const ov_value *input);

/**
 * Restricts the relying party (optional): reads the object "webauthn" of
 * input (or input itself):
 *
 *      { "rp_id"           : "example.com" | [ "a.example", "b.example" ],
 *        "allowed_origins" : [ "https://example.com",
 *                              "https://example.com:8443" ] }
 *
 * Without them (the default) the RP ID is whatever domain the caller
 * gives, the origin has to be https://DOMAIN[:PORT].
 *
 * With "rp_id", a challenge is created only for a domain which is one of
 * them (without regard to case). With "allowed_origins", a challenge is
 * created only for a domain one of them is of, and the origin of the
 * browser has to be one of them (exactly, besides the case).
 *
 * A key which is absent removes its restriction. Each call replaces the
 * former restrictions; to be called before the first challenge best.
 *
 * @return false for a value which is no host name / https origin (or a
 *         list of them): nothing changed then.
 */
bool ov_webauthn_set_relying_party(ov_webauthn *self, const ov_value *input);

/*----------------------------------------------------------------------------*/

/**
 * Options for navigator.credentials.create() to register an authenticator
 * for user. The caller MUST have authenticated user before.
 * Credentials the user has already are listed as excludeCredentials.
 *
 * @return options, owned by the caller, or 0 on error
 */
ov_value *ov_webauthn_create_registration_challenge(ov_webauthn *self,
                                                         const char *user,
                                                         const char *domain);

/*----------------------------------------------------------------------------*/

/**
 * Checks and stores the credential returned by navigator.credentials.create()
 * - {"id":..., "response":{"clientDataJSON":..., "attestationObject":...}}
 * for a registration challenge created for user.
 *
 * @param self WebAuthn instance
 * @param user the user the caller authenticated - a challenge created for
 * another user is refused
 * @param data registration response JSON from navigator.credentials.create()
 * @return true if the credential was stored
 */
bool ov_webauthn_process_registration_challenge(ov_webauthn *self,
                                                const char *user,
                                                const ov_value *data);

/** Key of a user (of the DB, which admins change, not the user): true lets
 * it register its first authenticator with its password alone, once. */
#define OV_WEBAUTHN_KEY_ENROL OV_VOCS_DB_KEY_MFA_ENROL

/**
 * Same as ov_webauthn_process_registration_challenge, optionally requiring
 * atomically under the DB lock that user has no existing credentials yet
 * (prevents cross-connection TOCTOU during first-time MFA enrollment), and
 * that an admin allowed it (OV_WEBAUTHN_KEY_ENROL true, removed with the
 * registration): else a stolen password would be enough to register an
 * authenticator of the thief.
 */
bool ov_webauthn_process_registration_challenge_ex(ov_webauthn *self,
                                                   const char *user,
                                                   const ov_value *data,
                                                   bool require_first_enrolment);

/*----------------------------------------------------------------------------*/

/**
 * Options for navigator.credentials.get() to log in user with one of its
 * registered authenticators. The caller MUST have authenticated user with
 * its password before.
 *
 * @return options, owned by the caller, or 0 on error, or if user has no
 * authenticator registered
 */
ov_value *ov_webauthn_create_login_challenge(ov_webauthn *self,
                                                  const char *user,
                                                  const char *domain);

/*----------------------------------------------------------------------------*/

/**
 * Checks the assertion returned by navigator.credentials.get() -
 * {"id":..., "response":{"clientDataJSON":..., "authenticatorData":...,
 * "signature":...}} - for a login challenge created for user: challenge,
 * origin, relying party, user presence, signature and signature counter.
 * The new counter is stored.
 *
 * @param self WebAuthn instance
 * @param user the user the caller authenticated with its password - a
 * challenge created for another user is refused
 * @param data authentication assertion JSON from navigator.credentials.get()
 * @return true if user is authenticated by its authenticator
 */
bool ov_webauthn_process_login_challenge(ov_webauthn *self, const char *user,
                                         const ov_value *data);

/*----------------------------------------------------------------------------*/

/**
 * @return true if user may register its first authenticator with its
 * password alone (OV_WEBAUTHN_KEY_ENROL true, see
 * ov_webauthn_process_registration_challenge_ex)
 */
bool ov_webauthn_user_may_enrol(ov_webauthn *self, const char *user);

/*----------------------------------------------------------------------------*/

/**
 * @return true if user has at least one authenticator registered
 */
bool ov_webauthn_user_has_credentials(ov_webauthn *self, const char *user);

/*----------------------------------------------------------------------------*/

/**
 * Remove all authenticators of user, e.g. lost ones: the next one is
 * registered as the first one was, and is allowed (OV_WEBAUTHN_KEY_ENROL set
 * true, an admin removes them). Saved at once.
 *
 * @return true if user has none (any more), false if user is unknown, or if
 * it could not be saved: the authenticators are kept then
 */
bool ov_webauthn_remove_credentials(ov_webauthn *self, const char *user);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_webauthn_h */
