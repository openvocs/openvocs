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
        @file           ov_app_mfa.c
        @author         Markus Töpfer

        @date           2026-11-06

        WebAuthn/FIDO2 MFA challenge state, registration and MFA login handlers.

        ------------------------------------------------------------------------
*/
#include "ov_app_internal.h"

#include <openssl/crypto.h>


bool ov_app_i_auth_store_challenge(ov_app *self, int socket,
                                 const ov_value *mfa, const char *type) {

    const char *challenge =
        ov_value_get_string(ov_value_object_get(mfa, "challenge"));
    if (!challenge || !type) return false;

    ov_value *data = ov_app_i_login_get(self, socket);
    if (!data) return false;

    ov_value *v_ch = ov_value_string(challenge);
    if (!v_ch || !ov_value_object_set(data, AUTH_KEY_CHALLENGE, v_ch)) {
        ov_value_free(v_ch);
        ov_value_free(data);
        return false;
    }

    ov_value *v_ty = ov_value_string(type);
    if (!v_ty || !ov_value_object_set(data, AUTH_KEY_CHALLENGE_TYPE, v_ty)) {
        ov_value_free(v_ty);
        ov_value_free(data);
        return false;
    }

    bool ok = ov_app_i_login_set(self, socket, &data);
    ov_value_free(data);
    return ok;
}

/*----------------------------------------------------------------------------*/

/**
    Check that the clientDataJSON of a webauthn response answers exactly
    the challenge issued on this socket. The stored challenge is consumed
    (single use) whatever the result.
*/
bool ov_app_i_auth_consume_challenge(ov_app *self, int socket,
                                   const ov_value *params,
                                   const char *type) {

    bool ok = false;
    uint8_t *padded = NULL;
    size_t padded_len = 0;
    uint8_t *decoded = NULL;
    size_t decoded_len = 0;
    ov_value *client_data = NULL;

    ov_value *data = ov_app_i_login_get(self, socket);
    if (!data) goto done;

    const char *expected =
        ov_value_get_string(ov_value_object_get(data, AUTH_KEY_CHALLENGE));
    const char *expected_type =
        ov_value_get_string(ov_value_object_get(data, AUTH_KEY_CHALLENGE_TYPE));

    if (!expected || !expected_type) goto consume;
    if (0 != ov_string_compare(expected_type, type)) goto consume;

    const char *raw = ov_value_get_string(
        ov_value_pointer_get(params, "/response/clientDataJSON"));
    if (!raw) goto consume;

    size_t raw_len = strnlen(raw, OV_APP_MFA_MAX_CLIENT_DATA_CHARS + 1);
    if ((0 == raw_len) || (raw_len > OV_APP_MFA_MAX_CLIENT_DATA_CHARS))
        goto consume;

    while ((raw_len > 0) && ('=' == raw[raw_len - 1])) raw_len--;
    if (0 == raw_len) goto consume;

    if (!ov_base64_url_add_equals((const uint8_t *)raw, raw_len,
                                  &padded, &padded_len))
        goto consume;

    if (!ov_base64_url_decode(padded, padded_len, &decoded, &decoded_len))
        goto consume;

    client_data = ov_value_json_parse((const char *)decoded, decoded_len,
                                      ov_value_config_default(), NULL);
    if (!client_data) goto consume;

    const char *received =
        ov_value_get_string(ov_value_object_get(client_data, "challenge"));
    const char *received_type =
        ov_value_get_string(ov_value_object_get(client_data, "type"));

    if (received && received_type &&
        (strlen(received) == strlen(expected)) &&
        (0 == CRYPTO_memcmp(received, expected, strlen(expected))) &&
        (0 == ov_string_compare(received_type, type)))
        ok = true;

consume:

    if (data) {
        ov_value_object_del(data, AUTH_KEY_CHALLENGE);
        ov_value_object_del(data, AUTH_KEY_CHALLENGE_TYPE);
        if (!ov_app_i_login_set(self, socket, &data)) ok = false;
    }

done:
    ov_value_free(data);
    ov_value_free(client_data);
    ov_data_pointer_free(padded);
    ov_data_pointer_free(decoded);
    return ok;
}

/*----------------------------------------------------------------------------*/

bool ov_app_i_user_has_mfa_credentials(ov_app *self, const char *user) {

    return ov_auth_user_has_mfa(self->auth, user);
}


/**
    A new MFA credential may only be registered for the user authenticated
    by password on this socket, and only if that user has no credential yet
    and an admin allowed it (first enrolment, OV_WEBAUTHN_KEY_ENROL), or
    passed MFA on this socket within OV_APP_MFA_ADD_KEY_USEC (additional
    key).
*/
char *ov_app_i_auth_user_may_register(ov_app *self, int socket,
                                    const ov_value *input) {

    char *user = ov_app_i_auth_password_user(self, socket);
    if (!user) goto error;

    const char *requested =
        ov_value_get_string(ov_value_pointer_get(input, "/parameter/user"));
    if (requested && (0 != ov_string_compare(requested, user))) goto error;

    if (ov_app_i_user_has_mfa_credentials(self, user)) {
        if (!ov_app_i_auth_mfa_recent(self, socket)) goto error;
    } else if (!ov_auth_user_may_enrol_mfa(self->auth, user)) {
        // the first one with the password alone: allowed by an admin only
        goto error;
    }

    return user;
error:
    ov_data_pointer_free(user);
    return NULL;
}

/*----------------------------------------------------------------------------*/

void ov_app_i_cb_event_login_request_mfa_challenge(void *userdata, const char *name, int socket,
    const ov_value *input){

    ov_value *out = NULL;
    ov_value *val = NULL;
    char *user = NULL;

    ov_app *self = ov_app_cast(userdata);
    if (!self || !name || !input) goto error;

    user = ov_app_i_auth_user_may_register(self, socket, input);
    if (!user) {
        ov_app_i_send_auth_error(self, socket, input);
        goto error;
    }

    const char *domain = ov_app_i_socket_domain(self, socket);

    val = ov_auth_create_mfa_registration_challenge(self->auth, user, domain);

    ov_value *sanitized = ov_auth_sanitize_request(input);
    const ov_value *safe_input = sanitized ? sanitized : input;

    if (!val || !ov_app_i_auth_store_challenge(self, socket, val, MFA_TYPE_CREATE)) {

        out = ov_value_api_create_error_response(
            safe_input,
            OV_ERROR_CODE_PROCESSING_ERROR,
            OV_ERROR_DESC_PROCESSING_ERROR);

    } else {

        out = ov_value_api_create_success_response(safe_input);
        ov_value *res = ov_value_api_get_response(out);
        if (res && ov_value_object_set(res, "mfa", val)) {
            val = NULL;
        } else {
            ov_value_free(out);
            out = ov_value_api_create_error_response(
                safe_input, OV_ERROR_CODE_PROCESSING_ERROR,
                OV_ERROR_DESC_PROCESSING_ERROR);
        }
    }

    ov_value_free(sanitized);
    ov_app_send(self, socket, out);

error:
    ov_value_free(out);
    ov_value_free(val);
    ov_data_pointer_free(user);
    return;
}

/*----------------------------------------------------------------------------*/

void ov_app_i_cb_event_login_mfa_credential(void *userdata, const char *name, int socket,
    const ov_value *input){

    ov_value *out = NULL;
    char *user = NULL;

    ov_app *self = ov_app_cast(userdata);
    if (!self || !name || !input) goto error;

    const ov_value *params = ov_value_api_get_parameter(input);

    user = ov_app_i_auth_user_may_register(self, socket, NULL);

    /* The backoff of the peer only, not the one of the name: anybody can
     * cause that one, and the password of the user was checked for this
     * connection. Nothing is guessed at this step: an answer is signed by
     * an authenticator, for a challenge used once. Failures count for the
     * peer and the name. Refused unchecked (blocked) is no failure. */
    bool blocked = user && ov_app_i_auth_peer_is_blocked(self, socket);

    if (!user || blocked ||
        !ov_app_i_auth_consume_challenge(self, socket, params, MFA_TYPE_CREATE)) {

        if (!blocked)
            ov_app_i_auth_throttle_record_failure(self, socket, user);
        ov_app_i_login_tell(self, socket, user, OV_APP_LOGIN_MFA,
                            blocked ? OV_APP_LOGIN_BLOCKED
                                    : OV_APP_LOGIN_REJECTED);
        ov_app_i_send_auth_error(self, socket, input);
        goto error;
    }

    bool mfa_passed = ov_app_i_auth_mfa_passed(self, socket);
    bool registered = mfa_passed
                          ? ov_auth_register_mfa(self->auth, user, params)
                          : ov_auth_register_mfa_first(self->auth, user, params);

    ov_value *sanitized = ov_auth_sanitize_request(input);
    const ov_value *safe_input = sanitized ? sanitized : input;

    if (!registered) {

        ov_app_i_auth_throttle_record_failure(self, socket, user);
        ov_app_i_login_tell(self, socket, user, OV_APP_LOGIN_MFA,
                            OV_APP_LOGIN_REJECTED);
        out = ov_value_api_create_error_response(
            safe_input, OV_ERROR_CODE_PROCESSING_ERROR,
            OV_ERROR_DESC_PROCESSING_ERROR);

    } else {

        char safe_user[128] = {0};
        sanitize_log_str(user, safe_user, sizeof(safe_user));
        ov_log_info("registered new MFA credential for user %s", safe_user);
        out = ov_value_api_create_success_response(safe_input);
    }

    ov_value_free(sanitized);
    ov_app_send(self, socket, out);

error:
    ov_value_free(out);
    ov_data_pointer_free(user);
    return;
}

/*----------------------------------------------------------------------------*/

void ov_app_i_cb_event_login_request_mfa_login(void *userdata, const char *name, int socket,
    const ov_value *input){

    ov_value *out = NULL;
    ov_value *val = NULL;
    char *user = NULL;

    ov_app *self = ov_app_cast(userdata);
    if (!self || !name || !input) goto error;

    /* the MFA login is always for the user authenticated by password */
    user = ov_app_i_auth_password_user(self, socket);

    const char *requested =
        ov_value_get_string(ov_value_pointer_get(input, "/parameter/user"));

    if (!user || (requested && (0 != ov_string_compare(requested, user)))) {
        ov_app_i_send_auth_error(self, socket, input);
        goto error;
    }

    const char *domain = ov_app_i_socket_domain(self, socket);

    val = ov_auth_create_mfa_login_challenge(self->auth, user, domain);

    ov_value *sanitized = ov_auth_sanitize_request(input);
    const ov_value *safe_input = sanitized ? sanitized : input;

    if (!val || !ov_app_i_auth_store_challenge(self, socket, val, MFA_TYPE_GET)) {

        out = ov_value_api_create_error_response(
            safe_input,
            OV_ERROR_CODE_PROCESSING_ERROR,
            OV_ERROR_DESC_PROCESSING_ERROR);

    } else {

        out = ov_value_api_create_success_response(safe_input);
        ov_value *res = ov_value_api_get_response(out);
        if (res && ov_value_object_set(res, "mfa", val)) {
            val = NULL;
        } else {
            ov_value_free(out);
            out = ov_value_api_create_error_response(
                safe_input, OV_ERROR_CODE_PROCESSING_ERROR,
                OV_ERROR_DESC_PROCESSING_ERROR);
        }
    }

    ov_value_free(sanitized);
    ov_app_send(self, socket, out);

error:
    ov_value_free(out);
    ov_value_free(val);
    ov_data_pointer_free(user);
    return;
}

/*----------------------------------------------------------------------------*/

/* Marks the password login of user on socket as passed the second factor.
 * drops: of the app before the login was read, see login_outdated.
 * client_id is set to the client of the login (allocated), if any.
 * @returns 0, OV_ERROR_CODE_AUTH if the login is another one now,
 *          OV_ERROR_CODE_AUTH_BUSY if users were dropped meanwhile (the login
 *          is reset then), OV_ERROR_CODE_PROCESSING_ERROR */
static uint64_t mfa_mark_passed(ov_app *self, int socket, const char *user,
                                int64_t drops, char **client_id) {

    uint64_t code = OV_ERROR_CODE_PROCESSING_ERROR;
    ov_value *data = ov_app_i_login_get(self, socket);

    /* the password user must not have changed in between */
    const char *current =
        ov_value_get_string(ov_value_object_get(data, AUTH_KEY_USER));

    if (!data || !current || (0 != ov_string_compare(current, user))) {
        code = OV_ERROR_CODE_AUTH;
        goto done;
    }

    const char *client_str =
        ov_value_get_string(ov_value_object_get(data, "client"));
    if (client_str) *client_id = ov_string_dup(client_str);

    ov_value *mfa_flag = ov_value_true();
    if (!mfa_flag || !ov_value_object_set(data, AUTH_KEY_MFA, mfa_flag)) {
        ov_value_free(mfa_flag);
        goto done;
    }

    ov_value *mfa_usec =
        ov_value_number((double)ov_time_get_current_time_usecs());
    if (!mfa_usec || !ov_value_object_set(data, AUTH_KEY_MFA_USEC, mfa_usec)) {
        ov_value_free(mfa_usec);
        goto done;
    }

    if (!ov_app_i_login_set(self, socket, &data)) goto done;

    /* a drop of the user between the read and the write found the login
     * not passed yet, and the write restored it: as for the password */
    if (ov_app_i_login_outdated(self, socket, user, drops)) {
        code = OV_ERROR_CODE_AUTH_BUSY;
        goto done;
    }

    code = 0;
done:
    ov_value_free(data);
    return code;
}

/*----------------------------------------------------------------------------*/

void ov_app_i_cb_event_login_perform_mfa_login(void *userdata, const char *name, int socket,
    const ov_value *input){

    ov_value *out = NULL;
    char *user = NULL;
    char *client_id = NULL;

    ov_app *self = ov_app_cast(userdata);
    if (!self || !name || !input) goto error;

    // before the login is read, see login_outdated
    const int64_t drops = (int64_t)atomic_load(&self->drops);

    const ov_value *params = ov_value_api_get_parameter(input);

    /* The challenge was issued for the password user of this socket only,
     * webauthn resolves the user from that challenge, so a successful
     * check proves possession of a key of exactly this user. */

    user = ov_app_i_auth_password_user(self, socket);

    // the peer only, see the MFA credential
    bool blocked = user && ov_app_i_auth_peer_is_blocked(self, socket);

    if (!user || blocked ||
        !ov_app_i_auth_consume_challenge(self, socket, params, MFA_TYPE_GET) ||
        !ov_auth_authenticate_mfa(self->auth, user, params)) {

        if (!blocked)
            ov_app_i_auth_throttle_record_failure(self, socket, user);
        ov_app_i_login_tell(self, socket, user, OV_APP_LOGIN_MFA,
                            blocked ? OV_APP_LOGIN_BLOCKED
                                    : OV_APP_LOGIN_REJECTED);
        ov_app_i_send_auth_error(self, socket, input);
        goto error;
    }

    uint64_t code = mfa_mark_passed(self, socket, user, drops, &client_id);

    if (OV_ERROR_CODE_AUTH == code) {
        ov_app_i_send_auth_error(self, socket, input);
        goto error;
    }

    ov_value *sanitized = ov_auth_sanitize_request(input);
    const ov_value *safe_input = sanitized ? sanitized : input;

    if (0 != code) {
        out = ov_value_api_create_error_response(
            safe_input, code,
            (OV_ERROR_CODE_AUTH_BUSY == code)
                ? OV_ERROR_DESC_AUTH_BUSY
                : OV_ERROR_DESC_PROCESSING_ERROR);
        ov_value_free(sanitized);
        ov_app_send(self, socket, out);
        goto error;
    }

    ov_app_i_auth_record_authenticated(self, socket, user);
    ov_app_i_login_tell(self, socket, user, OV_APP_LOGIN_MFA,
                        OV_APP_LOGIN_GRANTED);

    out = ov_value_api_create_success_response(safe_input);
    ov_value_free(sanitized);

    if (self->config.mfa && client_id) {
        ov_id session = {0};
        if (ov_app_i_session_init(self, client_id, user, session)) {
            ov_value *sval = ov_value_string(session);
            if (!sval || !ov_value_object_set(ov_value_api_get_response(out),
                                              "session", sval)) {
                ov_value_free(sval);
            }
        }
        ov_arch_explicit_bzero(session, sizeof(session));
    }

    ov_app_send(self, socket, out);

error:
    ov_value_free(out);
    ov_data_pointer_free(client_id);
    ov_data_pointer_free(user);
    return;
}

