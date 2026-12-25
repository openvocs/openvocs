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
        @file           ov_auth.h
        @author         Markus Töpfer

        @date           2026-11-05


        ------------------------------------------------------------------------
*/
#ifndef ov_auth_h
#define ov_auth_h

#include <ov_net/ov_event_loop.h>
#include <ov_vocs_db/ov_vocs_db.h>
#include <ov_ldap/ov_ldap.h>
#include <ov_value/ov_value.h>

#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/**
    The functions may be called by any thread, with one exception: passwords are
    to be checked with LDAP by the thread of the event loop, which calls back
    with the result.

    ov_webauthn and ov_vocs_db synchronize their own internal state.
*/
typedef struct ov_auth ov_auth;

/*----------------------------------------------------------------------------*/

/** Configuration for creating an ov_auth instance. */
typedef struct ov_auth_config {

    ov_event_loop *loop; /**< Event loop used for LDAP and WebAuthn timers/I/O */
    ov_vocs_db *db;      /**< VOCS database for local passwords and MFA credentials */

    /** Optional LDAP backend configuration for password authentication. */
    struct {

        bool enabled;          /**< Enable LDAP password verification instead of DB passwords */
        ov_ldap_config config; /**< LDAP server and bind configuration */

    } ldap; /**< Optional LDAP backend configuration */

    /** Options of the WebAuthn MFA (with a db), 0: the defaults */
    struct {

        /** see ov_webauthn_config.require_user_verification. Read from
         * "webauthn"/"require_user_verification" by
         * ov_auth_config_from_value. */
        bool require_user_verification;

    } webauthn; /**< Optional WebAuthn MFA verification policy */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_auth_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a new ov_auth instance. */
ov_auth *ov_auth_create(ov_auth_config config);

/** Free an ov_auth instance and its LDAP/WebAuthn backends. */
ov_auth *ov_auth_free(ov_auth *self);

/** Cast a generic pointer to ov_auth if its magic bytes match, else NULL. */
ov_auth *ov_auth_cast(const void *data);

/** Parse an ov_auth_config from a JSON/value configuration object. */
ov_auth_config ov_auth_config_from_value(const ov_value *input);

/*
 *      ------------------------------------------------------------------------
 *
 *      AUTHENTICATE FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 * Whether the password of user is checked by LDAP: LDAP is enabled, and the
 * user is one of its import ("ldap" : true), or there is no DB. Else the DB
 * checks it, synchronously (a slow hash): not within the event loop.
 */
bool ov_auth_uses_ldap(const ov_auth *self, const char *user);

/**
 * Authenticate a user password via LDAP (if enabled) or the VOCS DB and
 * invoke callback.
 *
 * The backend is chosen at the time of the call (ov_auth_uses_ldap).
 * Call it from the thread of the event loop of the auth (config.loop): LDAP
 * runs there only and refuses other threads (false, no callback). The DB
 * check is synchronous with a slow hash, which stalls the loop: a service
 * with many logins checks the users of the DB within a worker and the ones
 * of LDAP within the loop. A user an LDAP import changes meanwhile may move
 * from one backend to the other between ov_auth_uses_ldap and this call.
 *
 * @returns false if not checked (no callback will come)
 */
bool ov_auth_authenticate_password(ov_auth *self, 
    const char *uuid,
    const char *user,
    const char *password,
    ov_ldap_auth_callback callback);

/*---------------------------------------------------------------------------*/

/** Return true if the user has at least one registered WebAuthn MFA credential. */
bool ov_auth_user_has_mfa(ov_auth *self, const char *user);

/*---------------------------------------------------------------------------*/

/** Optional relying party of the WebAuthn MFA ("webauthn"/"rp_id",
 * "allowed_origins" of config), see ov_webauthn_set_relying_party. true
 * without MFA (no db). */
bool ov_auth_set_webauthn_relying_party(ov_auth *self, const ov_value *config);

/*---------------------------------------------------------------------------*/

/** Whether the user may register its first WebAuthn MFA credential with its
 * password alone: allowed by an admin (see OV_WEBAUTHN_KEY_ENROL). */
bool ov_auth_user_may_enrol_mfa(ov_auth *self, const char *user);

/*---------------------------------------------------------------------------*/

/** Remove all WebAuthn MFA credentials of the user, false if not saved. The
 * next one may be registered with the password alone (see
 * ov_webauthn_remove_credentials). */
bool ov_auth_reset_mfa(ov_auth *self, const char *user);

/*---------------------------------------------------------------------------*/

/** Create a WebAuthn MFA registration challenge for user and domain. */
ov_value *ov_auth_create_mfa_registration_challenge(ov_auth *self,
    const char *user, 
    const char *domain);

/*---------------------------------------------------------------------------*/

/** Create a WebAuthn MFA login challenge for user and domain. */
ov_value *ov_auth_create_mfa_login_challenge(ov_auth *self,
    const char *user, 
    const char *domain);

/*---------------------------------------------------------------------------*/

/**
 * @param self authentication instance
 * @param user the user the caller authenticated, the challenge must have
 * been created for this user
 * @param data MFA registration response payload
 */
bool ov_auth_register_mfa(ov_auth *self, const char *user,
                              const ov_value *data);

/**
 * Same as ov_auth_register_mfa, atomically requiring under the DB lock that
 * user has no MFA credentials registered yet (prevents cross-connection TOCTOU
 * during first-time enrollment).
 */
bool ov_auth_register_mfa_first(ov_auth *self, const char *user,
                                const ov_value *data);

/*---------------------------------------------------------------------------*/

/**
 * @param self authentication instance
 * @param user the user the caller authenticated with its password, the
 * challenge must have been created for this user
 * @param data MFA authentication assertion payload
 */
bool ov_auth_authenticate_mfa(ov_auth *self, const char *user,
                                  const ov_value *data);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_auth_h */
