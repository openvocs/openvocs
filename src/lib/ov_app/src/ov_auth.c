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
        @file           ov_auth.c
        @author         Markus Töpfer

        @date           2026-11-05


        ------------------------------------------------------------------------
*/
#include "../include/ov_auth.h"
#include "ov_auth_internal.h"
#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_utils.h>

#include <ov_value/ov_value.h>
#include <ov_webauthn/ov_webauthn.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

#define MAGIC_BYTES 0xaaa2

/*----------------------------------------------------------------------------*/

struct ov_auth {

    uint16_t magic_bytes;
    ov_auth_config config;

    ov_ldap *ldap;

    ov_webauthn *webauthn;

};

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static bool init_config(ov_auth_config *config){

    if (!config || !config->loop) goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* frees an instance without the magic-bytes check, used by create and free
 * (the analyzer cannot follow the magic bytes through ov_magic_u16 and would
 * report the partly created instance as leaked) */
static ov_auth *auth_destroy(ov_auth *self){

    if (!self) return NULL;

    self->ldap = ov_ldap_free(self->ldap);
    self->webauthn = ov_webauthn_free(self->webauthn);
    ov_arch_explicit_bzero(self->config.ldap.config.pass,
                           sizeof(self->config.ldap.config.pass));
    self->magic_bytes = 0;

    return ov_data_pointer_free(self);
}

/*----------------------------------------------------------------------------*/

ov_auth *ov_auth_create(ov_auth_config config){

    ov_auth *self = NULL;
    if (!init_config(&config)) goto error;

    self = calloc(1, sizeof(ov_auth));
    if (!self) goto error;

    self->magic_bytes = MAGIC_BYTES;
    self->config = config;

    /* The ldap keeps its own copy of the bind password, for its reconnects:
     * it is not used here again. */
    ov_arch_explicit_bzero(self->config.ldap.config.pass,
                           sizeof(self->config.ldap.config.pass));

    if (self->config.ldap.enabled){

        ov_ldap_config ldap = config.ldap.config;
        ldap.loop = self->config.loop;

        self->ldap = ov_ldap_create(ldap);
        ov_arch_explicit_bzero(ldap.pass, sizeof(ldap.pass));

        if (!self->ldap) {
            ov_log_error("Failed to initiate ldap.");
            goto error;
        }
    }

    /* the authenticators of the users are stored in the db, without a db
     * there is no MFA */

    if (config.db) {

        ov_webauthn_config webauthn = (ov_webauthn_config){
            .loop = config.loop,
            .db = config.db,
            .require_user_verification =
                config.webauthn.require_user_verification};

        self->webauthn = ov_webauthn_create(webauthn);
        if (!self->webauthn)
            goto error;

    } else {

        ov_log_info("no db - MFA disabled");
    }

    ov_arch_explicit_bzero(config.ldap.config.pass,
                           sizeof(config.ldap.config.pass));
    return self;
error:
    ov_arch_explicit_bzero(config.ldap.config.pass,
                           sizeof(config.ldap.config.pass));
    auth_destroy(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_auth *ov_auth_free(ov_auth *self){

    if (!ov_auth_cast(self)) return self;

    return auth_destroy(self);
}

/*----------------------------------------------------------------------------*/

ov_auth *ov_auth_cast(const void *self){

    if (!self) goto error;

    if (ov_magic_u16(self) == MAGIC_BYTES) return (ov_auth *)self;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_auth_config ov_auth_config_from_value(const ov_value *input){

    ov_auth_config out = {0};

    const ov_value *config = ov_value_object_get(input, "auth");
    if (!config) config = input;

    out.ldap.config = ov_ldap_config_from_value(config);
    out.ldap.enabled = false;

    if (ov_value_is_true(ov_value_pointer_get(config, "/ldap/enabled")))
        out.ldap.enabled = true;

    out.webauthn.require_user_verification = ov_value_is_true(
        ov_value_pointer_get(config, "/webauthn/require_user_verification"));

    return out;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      AUTHENTICATE FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

bool ov_auth_uses_ldap(const ov_auth *self, const char *user) {

    if (!ov_auth_cast(self) || !user || !self->config.ldap.enabled)
        return false;

    if (!self->config.db)
        return true;

    /* A user of the config of the service (reserved, any ASCII case) is
     * never one of the directory, even if the DB has one of LDAP of the
     * name: its owner logged in with the rights of the user of the config */
    if (ov_vocs_db_user_is_ldap_reserved(self->config.db, user))
        return false;

    return ov_vocs_db_user_is_ldap(self->config.db, user);
}

/*----------------------------------------------------------------------------*/

bool ov_auth_i_authenticate_password(ov_auth *self,
    const char *uuid,
    const char *user,
    const char *password,
    bool use_ldap,
    ov_ldap_auth_callback callback){

    if (!ov_auth_cast(self) || !uuid || !user || !password) goto error;

    const bool now_ldap = ov_auth_uses_ldap(self, user);

    /* Ensure the caller's routed backend matches the current user state so
     * an LDAP import toggling a user's backend mid-flight neither stalls the
     * event loop with slow PBKDF2/scrypt nor invokes LDAP from a worker. */
    if (use_ldap != now_ldap) goto error;

    if (use_ldap)
        return ov_ldap_authenticate_password(
            self->ldap,
            user,
            password,
            uuid,
            callback);

    // authenticate against db

    if (!self->config.db){

        goto error;

    } else {

        bool authenticated =
            ov_vocs_db_authenticate(self->config.db, user, password);

        ov_ldap_auth_result result = OV_LDAP_AUTH_REJECTED;
        if (authenticated){
            result = OV_LDAP_AUTH_GRANTED;
        }

        if (callback.callback)
            callback.callback(callback.userdata,
                uuid,
                result);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_ldap *ov_auth_i_swap_ldap(ov_auth *self, ov_ldap *ldap) {

    if (!ov_auth_cast(self)) return NULL;

    ov_ldap *former = self->ldap;
    self->ldap = ldap;
    self->config.ldap.enabled = (NULL != ldap);
    return former;
}

/*----------------------------------------------------------------------------*/

bool ov_auth_authenticate_password(ov_auth *self, 
    const char *uuid,
    const char *user,
    const char *password,
    ov_ldap_auth_callback callback){

    if (!ov_auth_cast(self) || !uuid || !user || !password) goto error;

    /* LDAP vouches for the users it was imported with only ("ldap" : true):
     * a local user of the domain of the LDAP (e.g. admin) is no uid of the
     * directory, whose owner would log in as that one, and keeps the
     * password of the DB. Without a DB all logins are the ones of LDAP. */
    return ov_auth_i_authenticate_password(
        self, uuid, user, password, ov_auth_uses_ldap(self, user), callback);
error:
    return false;
}

/*---------------------------------------------------------------------------*/

bool ov_auth_user_has_mfa(ov_auth *self, const char *user) {

    if (!ov_auth_cast(self) || !self->webauthn || !user) return false;

    return ov_webauthn_user_has_credentials(self->webauthn, user);
}

/*---------------------------------------------------------------------------*/

bool ov_auth_set_webauthn_relying_party(ov_auth *self,
                                        const ov_value *config) {

    if (!ov_auth_cast(self)) return false;

    // without db no MFA: nothing to restrict
    if (!self->webauthn) return true;

    return ov_webauthn_set_relying_party(self->webauthn, config);
}

/*---------------------------------------------------------------------------*/

bool ov_auth_user_may_enrol_mfa(ov_auth *self, const char *user) {

    if (!ov_auth_cast(self) || !self->webauthn || !user) return false;

    return ov_webauthn_user_may_enrol(self->webauthn, user);
}

/*---------------------------------------------------------------------------*/

bool ov_auth_reset_mfa(ov_auth *self, const char *user) {

    if (!ov_auth_cast(self) || !self->webauthn || !user) return false;

    return ov_webauthn_remove_credentials(self->webauthn, user);
}

/*---------------------------------------------------------------------------*/

ov_value *ov_auth_create_mfa_registration_challenge(ov_auth *self,
    const char *user, 
    const char *domain){

    if (!ov_auth_cast(self) || !self->webauthn || !user || !domain)
        return NULL;

    return ov_webauthn_create_registration_challenge(self->webauthn, user,
                                                     domain);
}

/*---------------------------------------------------------------------------*/

ov_value *ov_auth_create_mfa_login_challenge(ov_auth *self,
    const char *user, 
    const char *domain){

    if (!ov_auth_cast(self) || !self->webauthn || !user || !domain)
        return NULL;

    return ov_webauthn_create_login_challenge(self->webauthn, user, domain);
}

/*---------------------------------------------------------------------------*/

bool ov_auth_register_mfa(ov_auth *self, const char *user,
                              const ov_value *data) {

    if (!ov_auth_cast(self) || !self->webauthn || !user || !data)
        return false;

    return ov_webauthn_process_registration_challenge(self->webauthn, user,
                                                      data);
}

/*---------------------------------------------------------------------------*/

bool ov_auth_register_mfa_first(ov_auth *self, const char *user,
                                const ov_value *data) {

    if (!ov_auth_cast(self) || !self->webauthn || !user || !data)
        return false;

    return ov_webauthn_process_registration_challenge_ex(self->webauthn, user,
                                                         data, true);
}

/*---------------------------------------------------------------------------*/

bool ov_auth_authenticate_mfa(ov_auth *self, const char *user,
                                  const ov_value *data) {

    if (!ov_auth_cast(self) || !self->webauthn || !user || !data)
        return false;

    return ov_webauthn_process_login_challenge(self->webauthn, user, data);
}