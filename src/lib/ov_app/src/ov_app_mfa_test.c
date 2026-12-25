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
        @file           ov_app_mfa_test.c
        @author         Markus Töpfer

        @date           2026-11-06

        Unit tests for ov_app_mfa.c.

        ------------------------------------------------------------------------
*/
#include <ov_test/testrun.h>
#include "ov_app_mfa.c"
#include "ov_app_test_helper.h"

#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/sha.h>
#include <ov_webauthn/ov_webauthn.h>

int test_auth_consume_challenge(void){

    ov_event_loop *loop = ov_event_loop_default(
        ov_event_loop_config_default());
    testrun(loop);

    ov_app app = {0};
    stub_app_init(&app);
    app.logins = ov_app_i_create_value_socket_dict();
    testrun(app.logins);

    int s1 = 11;
    int s2 = 12;

    ov_value *c1 = challenge_json("challengeOne");
    ov_value *ok_get = mfa_params(MFA_TYPE_GET, "challengeOne");
    ov_value *ok_create = mfa_params(MFA_TYPE_CREATE, "challengeOne");
    ov_value *wrong = mfa_params(MFA_TYPE_GET, "challengeOther");

    /* nothing issued on socket */
    testrun(!ov_app_i_auth_consume_challenge(&app, s1, ok_get, MFA_TYPE_GET));

    /* matching challenge and type, exactly once */
    testrun(ov_app_i_auth_store_challenge(&app, s1, c1, MFA_TYPE_GET));
    testrun(ov_app_i_auth_consume_challenge(&app, s1, ok_get, MFA_TYPE_GET));
    testrun(!ov_app_i_auth_consume_challenge(&app, s1, ok_get, MFA_TYPE_GET));

    /* challenge issued on another socket is not accepted */
    testrun(ov_app_i_auth_store_challenge(&app, s2, c1, MFA_TYPE_GET));
    testrun(!ov_app_i_auth_consume_challenge(&app, s1, ok_get, MFA_TYPE_GET));
    testrun(ov_app_i_auth_consume_challenge(&app, s2, ok_get, MFA_TYPE_GET));

    /* wrong challenge consumes the stored one */
    testrun(ov_app_i_auth_store_challenge(&app, s1, c1, MFA_TYPE_GET));
    testrun(!ov_app_i_auth_consume_challenge(&app, s1, wrong, MFA_TYPE_GET));
    testrun(!ov_app_i_auth_consume_challenge(&app, s1, ok_get, MFA_TYPE_GET));

    /* registration challenge cannot be used for login and vice versa */
    testrun(ov_app_i_auth_store_challenge(&app, s1, c1, MFA_TYPE_CREATE));
    testrun(!ov_app_i_auth_consume_challenge(&app, s1, ok_get, MFA_TYPE_GET));
    testrun(ov_app_i_auth_store_challenge(&app, s1, c1, MFA_TYPE_CREATE));
    testrun(!ov_app_i_auth_consume_challenge(&app, s1, ok_get, MFA_TYPE_CREATE));
    testrun(ov_app_i_auth_store_challenge(&app, s1, c1, MFA_TYPE_CREATE));
    testrun(ov_app_i_auth_consume_challenge(&app, s1, ok_create, MFA_TYPE_CREATE));

    /* garbage input */
    ov_value *empty = ov_value_object();
    testrun(ov_app_i_auth_store_challenge(&app, s1, c1, MFA_TYPE_GET));
    testrun(!ov_app_i_auth_consume_challenge(&app, s1, empty, MFA_TYPE_GET));
    testrun(!ov_app_i_auth_store_challenge(&app, s1, empty, MFA_TYPE_GET));

    ov_value_free(empty);
    ov_value_free(c1);
    ov_value_free(ok_get);
    ov_value_free(ok_create);
    ov_value_free(wrong);
    app.logins = ov_dict_free(app.logins);
    stub_app_clear(&app);
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_cb_event_mfa_wire_errors(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    void (*handlers[])(void *, const char *, int, const ov_value *) = {
        ov_app_i_cb_event_login_request_mfa_challenge, ov_app_i_cb_event_login_mfa_credential,
        ov_app_i_cb_event_login_request_mfa_login, ov_app_i_cb_event_login_perform_mfa_login};

    const char *names[] = {
        "login_request_mfa_challenge", "login_register_mfa_credential",
        "login_request_mfa_login", "login_perform_mfa_login"};

    for (size_t i = 0; i < 4; ++i) {

        ov_value *msg = user_msg(names[i], "alice");

        /* invalid input, nothing sent */
        handlers[i](NULL, names[i], f.conn, msg);
        handlers[i](f.app, NULL, f.conn, msg);
        handlers[i](f.app, names[i], f.conn, NULL);
        testrun(client_recv_nothing(&f));

        /* no password login on the socket */
        handlers[i](f.app, names[i], f.conn, msg);
        ov_value *in = client_recv(&f);
        testrun(is_error(in, OV_ERROR_CODE_AUTH));
        testrun(0 == strcmp("u-1", ov_value_api_get_uuid(in)));
        in = ov_value_free(in);
        msg = ov_value_free(msg);
    }

    /* Fresh fixture for post-login MFA error paths so the 4 unauthenticated
     * failures above (which legitimately throttle peer IP 127.0.0.1) do not
     * mask the attestation-error check below. */
    fixture_teardown(&f);
    testrun(fixture_setup(&f, NULL, 500000));

    /* password user on socket, no db: nobody allowed a first registration */
    ov_value *grant_msg = login_params_msg("m-1", "alice", "secret");
    ov_value_object_set(
        grant_msg, ASYNC_KEY_CONNECTION,
        ov_value_int((int64_t)ov_app_i_connection_id(f.app, f.conn)));
    ov_app_i_process_auth_result(
        f.app, (AppAsyncData){.socket = f.conn, .value = grant_msg},
        OV_LDAP_AUTH_GRANTED);
    ov_value *grant_in = client_recv(&f);
    testrun(is_success(grant_in, "m-1"));
    grant_in = ov_value_free(grant_in);

    ov_value *msg = user_msg("login_request_mfa_challenge", "alice");
    ov_app_i_cb_event_login_request_mfa_challenge(f.app, "x", f.conn, msg);
    ov_value *in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(!has_challenge(f.app, f.conn));
    msg = ov_value_free(msg);

    /* without explicit user the password user is used */
    msg = user_msg("login_request_mfa_login", NULL);
    ov_app_i_cb_event_login_request_mfa_login(f.app, "x", f.conn, msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_PROCESSING_ERROR));
    in = ov_value_free(in);
    msg = ov_value_free(msg);

    /* other user is refused */
    msg = user_msg("login_request_mfa_challenge", "bob");
    ov_app_i_cb_event_login_request_mfa_challenge(f.app, "x", f.conn, msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    msg = ov_value_free(msg);

    /* credential registration without issued challenge */
    msg = ov_value_api_message_create("login_register_mfa_credential", "m-2",
                                      0);
    ov_value *params = mfa_params(MFA_TYPE_CREATE, "challengeX");
    ov_value_object_set(msg, "parameter", params);
    ov_app_i_cb_event_login_mfa_credential(f.app, "x", f.conn, msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);

    /* matching challenge, but no first registration allowed (no DB): the
     * attestation is not even looked at */
    ov_value *c = challenge_json("challengeX");
    testrun(ov_app_i_auth_store_challenge(f.app, f.conn, c, MFA_TYPE_CREATE));
    c = ov_value_free(c);
    ov_app_i_cb_event_login_mfa_credential(f.app, "x", f.conn, msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(has_challenge(f.app, f.conn)); // (of no use without allowance)
    msg = ov_value_free(msg);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* An admin allows the first registration of user (OV_WEBAUTHN_KEY_ENROL) */
static bool allow_enrol(ov_vocs_db *db, const char *user) {

    ov_value *yes = ov_value_true();
    bool ok = ov_vocs_db_update_entity_key(db, OV_VOCS_DB_USER, user,
                                           OV_WEBAUTHN_KEY_ENROL, yes);
    ov_value_free(yes);
    return ok;
}

/*----------------------------------------------------------------------------*/

int test_auth_user_may_register(void) {

    ov_vocs_db *db = app_test_db();
    testrun(db);

    FIXTURE(f);
    testrun(fixture_setup(&f, db, 500000));

    int s = 51;
    testrun(NULL == ov_app_i_auth_user_may_register(f.app, s, NULL));

    set_password_user(f.app, s, "alice");

    /* first enrolment: no credentials yet, allowed by an admin only */
    testrun(!ov_app_i_user_has_mfa_credentials(f.app, "alice"));
    testrun(NULL == ov_app_i_auth_user_may_register(f.app, s, NULL));

    ov_value *yes = ov_value_true();
    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_USER, "alice",
                                         OV_WEBAUTHN_KEY_ENROL, yes));
    yes = ov_value_free(yes);

    char *user = ov_app_i_auth_user_may_register(f.app, s, NULL);
    testrun(user && 0 == strcmp(user, "alice"));
    user = ov_data_pointer_free(user);

    /* user has credentials: MFA must be passed first */
    const char *str = "{\"auth\":{\"cred1\":{}}}";
    ov_value *userdata = ov_value_json_parse(str, strlen(str), ov_value_config_default(), NULL);
    testrun(userdata);
    testrun(ov_vocs_db_set_user_data(db, "alice", userdata));
    userdata = ov_value_free(userdata);

    testrun(ov_app_i_user_has_mfa_credentials(f.app, "alice"));
    testrun(!ov_app_i_user_has_mfa_credentials(f.app, "bob"));
    testrun(!ov_app_i_user_has_mfa_credentials(f.app, NULL));
    testrun(NULL == ov_app_i_auth_user_may_register(f.app, s, NULL));

    // MFA passed, but when is unknown: no further key
    ov_value *data = ov_app_i_login_get(f.app, s);
    ov_value_object_set(data, AUTH_KEY_MFA, ov_value_true());
    testrun(ov_app_i_login_set(f.app, s, &data));
    testrun(NULL == ov_app_i_auth_user_may_register(f.app, s, NULL));

    // just now
    uint64_t now = ov_time_get_current_time_usecs();
    data = ov_app_i_login_get(f.app, s);
    ov_value_object_set(data, AUTH_KEY_MFA_USEC, ov_value_number((double)now));
    testrun(ov_app_i_login_set(f.app, s, &data));

    user = ov_app_i_auth_user_may_register(f.app, s, NULL);
    testrun(user && 0 == strcmp(user, "alice"));
    user = ov_data_pointer_free(user);

    // too long ago
    data = ov_app_i_login_get(f.app, s);
    ov_value_object_set(data, AUTH_KEY_MFA_USEC,
                        ov_value_number((double)(now - OV_APP_MFA_ADD_KEY_USEC -
                                                 1000000)));
    testrun(ov_app_i_login_set(f.app, s, &data));
    testrun(NULL == ov_app_i_auth_user_may_register(f.app, s, NULL));

    fixture_teardown(&f);
    db = ov_vocs_db_free(db);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      SOFTWARE AUTHENTICATOR
 *
 *      A P-256 key which answers webauthn challenges as a browser would:
 *      attestation "none" for the registration, a signed assertion for the
 *      login. The RP ID is the domain of the test db.
 *
 *      ------------------------------------------------------------------------
 */

#define MFA_DOMAIN "domain1"
#define MFA_ORIGIN "https://domain1"

typedef struct {

    EVP_PKEY *key;
    uint8_t x[32];
    uint8_t y[32];
    uint8_t id[16];
    char *id_b64;

} authenticator;

/*----------------------------------------------------------------------------*/

static char *b64url(const uint8_t *in, size_t len) {

    uint8_t *out = NULL;
    size_t n = 0;
    if (!ov_base64_url_encode(in, len, &out, &n)) return NULL;
    ov_base64_url_strip_equals(out, &n);
    return (char *)out;
}

/*----------------------------------------------------------------------------*/

static bool authenticator_create(authenticator *a, uint8_t id_octet) {

    *a = (authenticator){0};

    a->key = EVP_EC_gen("P-256");
    if (!a->key) return false;

    uint8_t point[65] = {0};
    size_t len = 0;

    if (1 != EVP_PKEY_get_octet_string_param(a->key, OSSL_PKEY_PARAM_PUB_KEY,
                                             point, sizeof(point), &len))
        return false;

    memcpy(a->x, point + 1, 32);
    memcpy(a->y, point + 33, 32);
    memset(a->id, id_octet, sizeof(a->id));

    a->id_b64 = b64url(a->id, sizeof(a->id));
    return (65 == len) && (NULL != a->id_b64);
}

/*----------------------------------------------------------------------------*/

static void authenticator_clear(authenticator *a) {

    EVP_PKEY_free(a->key);
    a->id_b64 = ov_data_pointer_free(a->id_b64);
}

/*----------------------------------------------------------------------------*/

/* Parameter of login_register_mfa_credential for challenge */
static ov_value *registration_params(const authenticator *a,
                                     const char *challenge) {

    char json[1024] = {0};
    snprintf(json, sizeof(json),
             "{\"type\":\"%s\",\"challenge\":\"%s\",\"origin\":\"%s\"}",
             MFA_TYPE_CREATE, challenge, MFA_ORIGIN);

    /* authData: rpIdHash, flags UP | AT, signCount 0, aaguid, credential id,
     * COSE key {1:2, 3:-7, -1:1, -2:x, -3:y} */

    uint8_t auth[256] = {0};
    size_t n = 0;

    SHA256((const uint8_t *)MFA_DOMAIN, strlen(MFA_DOMAIN), auth);
    n = 32;
    auth[n++] = 0x01 | 0x40;
    n += 4;
    n += 16;
    auth[n++] = 0;
    auth[n++] = sizeof(a->id);
    memcpy(auth + n, a->id, sizeof(a->id));
    n += sizeof(a->id);

    uint8_t cose_head[] = {0xa5, 0x01, 0x02, 0x03, 0x26, 0x20, 0x01};
    memcpy(auth + n, cose_head, sizeof(cose_head));
    n += sizeof(cose_head);
    auth[n++] = 0x21;
    auth[n++] = 0x58;
    auth[n++] = 32;
    memcpy(auth + n, a->x, 32);
    n += 32;
    auth[n++] = 0x22;
    auth[n++] = 0x58;
    auth[n++] = 32;
    memcpy(auth + n, a->y, 32);
    n += 32;

    /* attestation object {"fmt":"none","attStmt":{},"authData":<auth>} */

    uint8_t att[512] = {0};
    size_t m = 0;

    att[m++] = 0xa3;
    att[m++] = 0x63;
    memcpy(att + m, "fmt", 3);
    m += 3;
    att[m++] = 0x64;
    memcpy(att + m, "none", 4);
    m += 4;
    att[m++] = 0x67;
    memcpy(att + m, "attStmt", 7);
    m += 7;
    att[m++] = 0xa0;
    att[m++] = 0x68;
    memcpy(att + m, "authData", 8);
    m += 8;
    att[m++] = 0x58;
    att[m++] = (uint8_t)n;
    memcpy(att + m, auth, n);
    m += n;

    char *cd_b64 = b64url((const uint8_t *)json, strlen(json));
    char *att_b64 = b64url(att, m);

    ov_value *out = ov_value_object();
    ov_value *response = ov_value_object();
    ov_value_object_set(out, "id", ov_value_string(a->id_b64));
    ov_value_object_set(out, "response", response);
    ov_value_object_set(response, "clientDataJSON", ov_value_string(cd_b64));
    ov_value_object_set(response, "attestationObject",
                        ov_value_string(att_b64));

    ov_data_pointer_free(cd_b64);
    ov_data_pointer_free(att_b64);
    return out;
}

/*----------------------------------------------------------------------------*/

/* Parameter of login_perform_mfa_login for challenge, signed by signer */
static ov_value *assertion_params(const authenticator *a, EVP_PKEY *signer,
                                  const char *challenge,
                                  uint32_t sign_count) {

    uint8_t auth[37] = {0};
    SHA256((const uint8_t *)MFA_DOMAIN, strlen(MFA_DOMAIN), auth);
    auth[32] = 0x01;
    auth[33] = (uint8_t)(sign_count >> 24);
    auth[34] = (uint8_t)(sign_count >> 16);
    auth[35] = (uint8_t)(sign_count >> 8);
    auth[36] = (uint8_t)sign_count;

    char json[1024] = {0};
    snprintf(json, sizeof(json),
             "{\"type\":\"%s\",\"challenge\":\"%s\",\"origin\":\"%s\"}",
             MFA_TYPE_GET, challenge, MFA_ORIGIN);

    uint8_t signed_data[37 + 32] = {0};
    memcpy(signed_data, auth, 37);
    SHA256((const uint8_t *)json, strlen(json), signed_data + 37);

    uint8_t sig[128] = {0};
    size_t sig_len = sizeof(sig);

    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    EVP_DigestSignInit(ctx, NULL, EVP_sha256(), NULL, signer);
    EVP_DigestSign(ctx, sig, &sig_len, signed_data, sizeof(signed_data));
    EVP_MD_CTX_free(ctx);

    char *auth_b64 = b64url(auth, sizeof(auth));
    char *cd_b64 = b64url((const uint8_t *)json, strlen(json));
    char *sig_b64 = b64url(sig, sig_len);

    ov_value *out = ov_value_object();
    ov_value *response = ov_value_object();
    ov_value_object_set(out, "id", ov_value_string(a->id_b64));
    ov_value_object_set(out, "response", response);
    ov_value_object_set(response, "clientDataJSON", ov_value_string(cd_b64));
    ov_value_object_set(response, "authenticatorData",
                        ov_value_string(auth_b64));
    ov_value_object_set(response, "signature", ov_value_string(sig_b64));

    ov_data_pointer_free(auth_b64);
    ov_data_pointer_free(cd_b64);
    ov_data_pointer_free(sig_b64);
    return out;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      FLOW HELPERS
 *
 *      ------------------------------------------------------------------------
 */

/* The domain of a connection is the one of TLS: the raw TCP client of the
 * fixture has none, so the test works as the worker of the connection does,
 * with the domain in its context. */
static void context_set(fixture *f, const char *domain) {

    ov_app_i_context =
        (Context){.app = f->app,
                  .socket = f->conn,
                  .connection = ov_io_get_connection_id(f->io, f->conn),
                  .domain = domain};
}

/*----------------------------------------------------------------------------*/

/* Failures are counted for the IP of the peer too, and those are never reset
 * by a login: the client of the fixture is throttled as a connection and as
 * a user only, as a peer without a known IP is. */
static bool forget_peer_ip(fixture *f) {

    Connection *conn =
        ov_dict_get(f->app->connections.dict, (void *)(intptr_t)f->conn);
    if (!conn) return false;

    conn->peer_ip[0] = 0;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Result of the password check of user on the connection of the fixture.
 * @returns the answer sent to the client */
static ov_value *password_step(fixture *f, const char *uuid, const char *user,
                               const char *client,
                               ov_ldap_auth_result result) {

    ov_value *msg = ov_value_api_message_create("login", uuid, 0);
    if (client) ov_value_object_set(msg, "client", ov_value_string(client));
    ov_value *par = ov_value_api_set_parameter(msg);
    ov_value_object_set(par, "user", ov_value_string(user));

    ov_value_object_set(
        msg, ASYNC_KEY_CONNECTION,
        ov_value_int((int64_t)ov_io_get_connection_id(f->io, f->conn)));
    ov_value_object_set(msg, ASYNC_KEY_DOMAIN, ov_value_string(MFA_DOMAIN));

    ov_app_i_process_auth_result(
        f->app, (AppAsyncData){.socket = f->conn, .value = msg}, result);

    return client_recv(f);
}

/*----------------------------------------------------------------------------*/

typedef void (*mfa_handler)(void *, const char *, int, const ov_value *);

/* Some MFA event of the client of the fixture, params are taken.
 * @returns the answer sent to the client */
static ov_value *mfa_event(fixture *f, mfa_handler handler, const char *event,
                           const char *uuid, ov_value *params) {

    ov_value *msg = ov_value_api_message_create(event, uuid, 0);
    if (params) ov_value_object_set(msg, "parameter", params);

    handler(f->app, event, f->conn, msg);
    msg = ov_value_free(msg);

    return client_recv(f);
}

/*----------------------------------------------------------------------------*/

/* Copy of the challenge of an answer with MFA options, false if none */
static bool challenge_of(const ov_value *answer, char *out, size_t size) {

    const char *challenge = ov_value_get_string(ov_value_pointer_get(
        ov_value_api_get_response(answer), "/mfa/challenge"));

    if (!challenge) return false;

    snprintf(out, size, "%s", challenge);
    return true;
}

/*----------------------------------------------------------------------------*/

/* Challenge and its type as stored for the connection of the fixture */
static bool stored_challenge_is(fixture *f, const char *challenge,
                                const char *type) {

    ov_value *data = ov_app_i_login_get(f->app, f->conn);

    bool same =
        (0 == ov_string_compare(challenge,
                                ov_value_get_string(ov_value_object_get(
                                    data, AUTH_KEY_CHALLENGE)))) &&
        (0 == ov_string_compare(type,
                                ov_value_get_string(ov_value_object_get(
                                    data, AUTH_KEY_CHALLENGE_TYPE))));

    ov_value_free(data);
    return same;
}

/*----------------------------------------------------------------------------*/

static bool session_is_valid(fixture *f, const char *client, const char *user,
                             const char *session) {

    char key[256] = {0};
    snprintf(key, sizeof(key), "%zu:%s/%s", strlen(user), user, client);
    return ov_event_session_verify(f->app->sessions, key, user, session);
}

/*----------------------------------------------------------------------------*/

int test_mfa_enrolment_and_login(void) {

    ov_vocs_db *db = app_test_db();
    testrun(db);

    FIXTURE(f);
    testrun(fixture_setup(&f, db, 500000));
    f.app->config.mfa = true;
    testrun(forget_peer_ip(&f));

    authenticator key = {0};
    authenticator other = {0};
    testrun(authenticator_create(&key, 0xa1));
    testrun(authenticator_create(&other, 0xb2));

    char challenge[256] = {0};

    context_set(&f, MFA_DOMAIN);

    /* --- password: first factor only, nothing to answer yet ------------ */

    ov_value *in =
        password_step(&f, "p-1", "alice", "client-1", OV_LDAP_AUTH_GRANTED);
    testrun(is_success(in, "p-1"));
    testrun(NULL == ov_value_pointer_get(in, "/response/mfa"));
    testrun(NULL == ov_value_pointer_get(in, "/response/session"));
    // said as such, not by a session missing
    testrun(ov_value_is_true(ov_value_pointer_get(in, "/response/mfa_required")));
    in = ov_value_free(in);

    testrun(!ov_app_is_authenticated(f.app, f.conn));
    testrun(NULL == ov_app_get_user(f.app, f.conn));
    testrun(!has_challenge(f.app, f.conn));

    /* no key registered: there is no login challenge */
    in = mfa_event(&f, ov_app_i_cb_event_login_request_mfa_login,
                   "login_request_mfa_login", "e-0", NULL);
    testrun(is_error(in, OV_ERROR_CODE_PROCESSING_ERROR));
    testrun(0 == strcmp("e-0", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);
    testrun(!has_challenge(f.app, f.conn));

    /* --- first enrolment ------------------------------------------------ */

    // not allowed by an admin: none
    in = mfa_event(&f, ov_app_i_cb_event_login_request_mfa_challenge,
                   "login_request_mfa_challenge", "e-1", NULL);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(!has_challenge(f.app, f.conn));

    ov_value *yes = ov_value_true();
    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_USER, "alice",
                                         OV_WEBAUTHN_KEY_ENROL, yes));
    yes = ov_value_free(yes);

    in = mfa_event(&f, ov_app_i_cb_event_login_request_mfa_challenge,
                   "login_request_mfa_challenge", "e-1", NULL);
    testrun(is_success(in, "e-1"));
    testrun(challenge_of(in, challenge, sizeof(challenge)));
    testrun(0 == ov_string_compare(
                     MFA_DOMAIN, ov_value_get_string(ov_value_pointer_get(
                                     in, "/response/mfa/rp/id"))));
    in = ov_value_free(in);
    testrun(stored_challenge_is(&f, challenge, MFA_TYPE_CREATE));

    /* a registration challenge is no login challenge: refused, and used up */
    in = mfa_event(&f, ov_app_i_cb_event_login_perform_mfa_login,
                   "login_perform_mfa_login", "e-2",
                   assertion_params(&key, key.key, challenge, 1));
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(!has_challenge(f.app, f.conn));
    testrun(!ov_app_i_auth_mfa_passed(f.app, f.conn));

    in = mfa_event(&f, ov_app_i_cb_event_login_request_mfa_challenge,
                   "login_request_mfa_challenge", "e-3", NULL);
    testrun(is_success(in, "e-3"));
    testrun(challenge_of(in, challenge, sizeof(challenge)));
    in = ov_value_free(in);

    in = mfa_event(&f, ov_app_i_cb_event_login_mfa_credential,
                   "login_register_mfa_credential", "e-4",
                   registration_params(&key, challenge));
    testrun(is_success(in, "e-4"));
    in = ov_value_free(in);

    testrun(ov_app_i_user_has_mfa_credentials(f.app, "alice"));
    testrun(!has_challenge(f.app, f.conn));

    /* registered, not logged in */
    testrun(!ov_app_i_auth_mfa_passed(f.app, f.conn));
    testrun(!ov_app_is_authenticated(f.app, f.conn));

    /* with a key registered, the password alone registers no further one */
    in = mfa_event(&f, ov_app_i_cb_event_login_request_mfa_challenge,
                   "login_request_mfa_challenge", "e-5", NULL);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(!has_challenge(f.app, f.conn));

    /* --- login with the second factor ----------------------------------- */

    ov_value *user_param = ov_value_object();
    ov_value_object_set(user_param, "user", ov_value_string("alice"));
    in = mfa_event(&f, ov_app_i_cb_event_login_request_mfa_login,
                   "login_request_mfa_login", "l-1", user_param);
    testrun(is_success(in, "l-1"));
    testrun(challenge_of(in, challenge, sizeof(challenge)));
    testrun(0 == ov_string_compare(
                     MFA_DOMAIN, ov_value_get_string(ov_value_pointer_get(
                                     in, "/response/mfa/rpId"))));
    in = ov_value_free(in);
    testrun(stored_challenge_is(&f, challenge, MFA_TYPE_GET));

    /* signed by a key which is not the registered one */
    in = mfa_event(&f, ov_app_i_cb_event_login_perform_mfa_login,
                   "login_perform_mfa_login", "l-2",
                   assertion_params(&key, other.key, challenge, 1));
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    testrun(0 == strcmp("l-2", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);
    testrun(!ov_app_i_auth_mfa_passed(f.app, f.conn));
    testrun(!ov_app_is_authenticated(f.app, f.conn));

    /* ... which used the challenge up: the right key is late */
    testrun(!has_challenge(f.app, f.conn));
    in = mfa_event(&f, ov_app_i_cb_event_login_perform_mfa_login,
                   "login_perform_mfa_login", "l-3",
                   assertion_params(&key, key.key, challenge, 1));
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(!ov_app_is_authenticated(f.app, f.conn));

    /* (failures of the tests so far are not to delay the next ones) */
    ov_auth_throttle_record_success(f.app->throttle, f.conn, NULL, "alice",
                                    true);

    in = mfa_event(&f, ov_app_i_cb_event_login_request_mfa_login,
                   "login_request_mfa_login", "l-4", NULL);
    testrun(is_success(in, "l-4"));
    testrun(challenge_of(in, challenge, sizeof(challenge)));
    in = ov_value_free(in);

    in = mfa_event(&f, ov_app_i_cb_event_login_perform_mfa_login,
                   "login_perform_mfa_login", "l-5",
                   assertion_params(&key, key.key, challenge, 1));
    testrun(is_success(in, "l-5"));

    /* the session is issued now, for the client of the password login */
    const char *session =
        ov_value_get_string(ov_value_pointer_get(in, "/response/session"));
    testrun(session);
    testrun(session_is_valid(&f, "client-1", "alice", session));
    testrun(!session_is_valid(&f, "client-2", "alice", session));
    in = ov_value_free(in);

    testrun(ov_app_i_auth_mfa_passed(f.app, f.conn));
    testrun(ov_app_is_authenticated(f.app, f.conn));
    testrun(!has_challenge(f.app, f.conn));

    char *user = ov_app_get_user(f.app, f.conn);
    testrun(user && (0 == strcmp("alice", user)));
    user = ov_data_pointer_free(user);

    /* the same assertion again logs nobody in */
    in = mfa_event(&f, ov_app_i_cb_event_login_perform_mfa_login,
                   "login_perform_mfa_login", "l-6",
                   assertion_params(&key, key.key, challenge, 2));
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);

    /* --- logged in completely: a further key may be registered ---------- */

    in = mfa_event(&f, ov_app_i_cb_event_login_request_mfa_challenge,
                   "login_request_mfa_challenge", "a-1", NULL);
    testrun(is_success(in, "a-1"));
    testrun(challenge_of(in, challenge, sizeof(challenge)));
    testrun(1 == ov_value_array_count(ov_value_pointer_get(
                     in, "/response/mfa/excludeCredentials")));
    in = ov_value_free(in);

    in = mfa_event(&f, ov_app_i_cb_event_login_mfa_credential,
                   "login_register_mfa_credential", "a-2",
                   registration_params(&other, challenge));
    testrun(is_success(in, "a-2"));
    in = ov_value_free(in);

    ov_value *userdata = ov_vocs_db_get_user_data(db, "alice");
    testrun(2 == ov_value_object_count(ov_value_object_get(userdata, "auth")));
    userdata = ov_value_free(userdata);

    /* --- the next password login starts over, and brings the challenge -- */

    in = password_step(&f, "p-2", "alice", NULL, OV_LDAP_AUTH_GRANTED);
    testrun(is_success(in, "p-2"));
    testrun(challenge_of(in, challenge, sizeof(challenge)));
    testrun(2 == ov_value_array_count(ov_value_pointer_get(
                     in, "/response/mfa/allowCredentials")));
    testrun(NULL == ov_value_pointer_get(in, "/response/session"));
    testrun(ov_value_is_true(ov_value_pointer_get(in, "/response/mfa_required")));
    in = ov_value_free(in);

    testrun(!ov_app_i_auth_mfa_passed(f.app, f.conn));
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    testrun(stored_challenge_is(&f, challenge, MFA_TYPE_GET));

    /* the second key logs in too; without a client there is no session */
    in = mfa_event(&f, ov_app_i_cb_event_login_perform_mfa_login,
                   "login_perform_mfa_login", "l-7",
                   assertion_params(&other, other.key, challenge, 1));
    testrun(is_success(in, "l-7"));
    testrun(NULL == ov_value_pointer_get(in, "/response/session"));
    in = ov_value_free(in);
    testrun(ov_app_is_authenticated(f.app, f.conn));

    /* --- MFA not required by the app: a key may be used nevertheless,
     *     the session is the one of the password then ---------------------- */

    f.app->config.mfa = false;

    in = password_step(&f, "p-2b", "alice", "client-7", OV_LDAP_AUTH_GRANTED);
    testrun(is_success(in, "p-2b"));
    testrun(NULL == ov_value_pointer_get(in, "/response/mfa"));
    session = ov_value_get_string(ov_value_pointer_get(in, "/response/session"));
    testrun(session);
    testrun(session_is_valid(&f, "client-7", "alice", session));
    in = ov_value_free(in);
    testrun(ov_app_is_authenticated(f.app, f.conn));
    testrun(!ov_app_i_auth_mfa_passed(f.app, f.conn));

    in = mfa_event(&f, ov_app_i_cb_event_login_request_mfa_login,
                   "login_request_mfa_login", "l-7b", NULL);
    testrun(is_success(in, "l-7b"));
    testrun(challenge_of(in, challenge, sizeof(challenge)));
    in = ov_value_free(in);

    in = mfa_event(&f, ov_app_i_cb_event_login_perform_mfa_login,
                   "login_perform_mfa_login", "l-7c",
                   assertion_params(&key, key.key, challenge, 5));
    testrun(is_success(in, "l-7c"));
    testrun(NULL == ov_value_pointer_get(in, "/response/session"));
    in = ov_value_free(in);
    testrun(ov_app_i_auth_mfa_passed(f.app, f.conn));

    f.app->config.mfa = true;
    testrun(ov_app_is_authenticated(f.app, f.conn));

    /* --- reset of the authenticators ends all logins of the user -------- */

    testrun(!ov_app_reset_mfa(NULL, "alice"));
    testrun(!ov_app_reset_mfa(f.app, NULL));
    testrun(!ov_app_reset_mfa(f.app, "unknown"));
    testrun(ov_app_is_authenticated(f.app, f.conn));
    testrun(ov_app_i_user_has_mfa_credentials(f.app, "alice"));
    testrun(NULL == ov_app_get_password_user(NULL, f.conn));

    // connections of alice and of bob, which are not known to the io
    const char *names[] = {"alice", "bob"};
    for (int i = 0; i < 2; i++) {
        ov_value *login = ov_value_object();
        ov_value_object_set(login, AUTH_KEY_USER, ov_value_string(names[i]));
        ov_value_object_set(login, AUTH_KEY_PASSWORD, ov_value_true());
        ov_value_object_set(login, AUTH_KEY_MFA, ov_value_true());
        testrun(ov_app_i_login_set(f.app, 5000 + i, &login));
        testrun(ov_app_is_authenticated(f.app, 5000 + i));
    }

    testrun(0 < ov_event_session_delete_user(f.app->sessions, "alice"));
    ov_id id = {0};
    testrun(ov_app_i_session_init(f.app, "client-1", "alice", id));
    testrun(session_is_valid(&f, "client-1", "alice", id));

    testrun(ov_app_reset_mfa(f.app, "alice"));

    testrun(!ov_app_i_user_has_mfa_credentials(f.app, "alice"));
    testrun(!session_is_valid(&f, "client-1", "alice", id));
    testrun(!ov_app_is_authenticated(f.app, 5000));
    testrun(ov_app_is_authenticated(f.app, 5001));
    testrun(ov_app_logout(f.app, 5001));

    // the one which asked for it is where it was after the password
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    user = ov_app_get_password_user(f.app, f.conn);
    testrun(user && (0 == strcmp("alice", user)));
    user = ov_data_pointer_free(user);

    in = mfa_event(&f, ov_app_i_cb_event_login_request_mfa_challenge,
                   "login_request_mfa_challenge", "r-1", NULL);
    testrun(is_success(in, "r-1"));
    testrun(challenge_of(in, challenge, sizeof(challenge)));
    in = ov_value_free(in);

    in = mfa_event(&f, ov_app_i_cb_event_login_mfa_credential,
                   "login_register_mfa_credential", "r-2",
                   registration_params(&other, challenge));
    testrun(is_success(in, "r-2"));
    in = ov_value_free(in);
    testrun(ov_app_i_user_has_mfa_credentials(f.app, "alice"));

    // again, before the MFA login: a login challenge is void
    in = mfa_event(&f, ov_app_i_cb_event_login_request_mfa_login,
                   "login_request_mfa_login", "r-3", NULL);
    testrun(is_success(in, "r-3"));
    testrun(challenge_of(in, challenge, sizeof(challenge)));
    in = ov_value_free(in);
    testrun(has_challenge(f.app, f.conn));
    testrun(ov_app_reset_mfa(f.app, "alice"));
    testrun(!has_challenge(f.app, f.conn));
    testrun(!ov_app_i_user_has_mfa_credentials(f.app, "alice"));
    testrun(!ov_app_is_authenticated(f.app, f.conn));

    /* --- a rejected password drops the login ---------------------------- */

    in = password_step(&f, "p-3", "alice", "client-1", OV_LDAP_AUTH_REJECTED);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    testrun(NULL == ov_app_i_auth_password_user(f.app, f.conn));

    in = mfa_event(&f, ov_app_i_cb_event_login_request_mfa_login,
                   "login_request_mfa_login", "l-8", NULL);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);

    ov_app_i_context = (Context){0};

    authenticator_clear(&key);
    authenticator_clear(&other);
    fixture_teardown(&f);
    db = ov_vocs_db_free(db);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_mfa_refused(void) {

    ov_vocs_db *db = app_test_db();
    testrun(db);

    FIXTURE(f);
    testrun(fixture_setup(&f, db, 500000));
    testrun(allow_enrol(db, "alice")); // by an admin
    f.app->config.mfa = true;
    testrun(forget_peer_ip(&f));

    authenticator key = {0};
    authenticator late = {0};
    testrun(authenticator_create(&key, 0xc3));
    testrun(authenticator_create(&late, 0xd4));

    char challenge[256] = {0};
    char second[256] = {0};

    context_set(&f, MFA_DOMAIN);

    ov_value *in =
        password_step(&f, "p-1", "alice", "client-1", OV_LDAP_AUTH_GRANTED);
    testrun(is_success(in, "p-1"));
    in = ov_value_free(in);

    /* --- a connection without domain gets no challenge ------------------ */

    context_set(&f, NULL);

    in = mfa_event(&f, ov_app_i_cb_event_login_request_mfa_challenge,
                   "login_request_mfa_challenge", "d-1", NULL);
    testrun(is_error(in, OV_ERROR_CODE_PROCESSING_ERROR));
    in = ov_value_free(in);
    testrun(!has_challenge(f.app, f.conn));

    context_set(&f, MFA_DOMAIN);

    /* --- two enrolments begun, one key only is the first ---------------- */

    /* some other connection of alice, password checked, enrolment begun */
    int other = 4242;
    set_password_user(f.app, other, "alice");
    ov_value *c = ov_auth_create_mfa_registration_challenge(
        f.app->auth, "alice", MFA_DOMAIN);
    testrun(c);
    snprintf(second, sizeof(second), "%s",
             ov_value_get_string(ov_value_object_get(c, "challenge")));
    testrun(ov_app_i_auth_store_challenge(f.app, other, c, MFA_TYPE_CREATE));
    c = ov_value_free(c);

    in = mfa_event(&f, ov_app_i_cb_event_login_request_mfa_challenge,
                   "login_request_mfa_challenge", "r-1", NULL);
    testrun(is_success(in, "r-1"));
    testrun(challenge_of(in, challenge, sizeof(challenge)));
    in = ov_value_free(in);

    /* the answer to the challenge of the other connection is none here */
    in = mfa_event(&f, ov_app_i_cb_event_login_mfa_credential,
                   "login_register_mfa_credential", "r-2",
                   registration_params(&key, second));
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(!ov_app_i_user_has_mfa_credentials(f.app, "alice"));
    testrun(!has_challenge(f.app, f.conn));

    in = mfa_event(&f, ov_app_i_cb_event_login_request_mfa_challenge,
                   "login_request_mfa_challenge", "r-3", NULL);
    testrun(is_success(in, "r-3"));
    testrun(challenge_of(in, challenge, sizeof(challenge)));
    in = ov_value_free(in);

    in = mfa_event(&f, ov_app_i_cb_event_login_mfa_credential,
                   "login_register_mfa_credential", "r-4",
                   registration_params(&key, challenge));
    testrun(is_success(in, "r-4"));
    in = ov_value_free(in);
    testrun(ov_app_i_user_has_mfa_credentials(f.app, "alice"));

    /* the other connection is late: it has the password only, which must
     * not add a key to the one registered */
    ov_value *msg = ov_value_api_message_create(
        "login_register_mfa_credential", "r-5", 0);
    ov_value_object_set(msg, "parameter", registration_params(&late, second));
    ov_app_i_context = (Context){0};
    ov_app_i_cb_event_login_mfa_credential(f.app, "x", other, msg);
    msg = ov_value_free(msg);
    context_set(&f, MFA_DOMAIN);

    ov_value *userdata = ov_vocs_db_get_user_data(db, "alice");
    testrun(1 == ov_value_object_count(ov_value_object_get(userdata, "auth")));
    char path[256] = {0};
    snprintf(path, sizeof(path), "/auth/%s", key.id_b64);
    testrun(ov_value_pointer_get(userdata, path));
    userdata = ov_value_free(userdata);

    /* --- too many failures: the right key is refused too ---------------- */

    ov_auth_throttle_record_success(f.app->throttle, f.conn, NULL, "alice",
                                    true);

    in = mfa_event(&f, ov_app_i_cb_event_login_request_mfa_login,
                   "login_request_mfa_login", "t-1", NULL);
    testrun(is_success(in, "t-1"));
    testrun(challenge_of(in, challenge, sizeof(challenge)));
    in = ov_value_free(in);

    testrun(!ov_app_i_auth_throttle_is_blocked(f.app, f.conn, "alice"));
    for (size_t i = 0; i < LOGIN_FREE_FAILURES; ++i)
        ov_app_i_auth_throttle_record_failure(f.app, f.conn, "alice");
    testrun(ov_app_i_auth_throttle_is_blocked(f.app, f.conn, "alice"));

    in = mfa_event(&f, ov_app_i_cb_event_login_perform_mfa_login,
                   "login_perform_mfa_login", "t-2",
                   assertion_params(&key, key.key, challenge, 1));
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(!ov_app_i_auth_mfa_passed(f.app, f.conn));
    testrun(!ov_app_is_authenticated(f.app, f.conn));

    /* refused before the challenge was looked at: it is still the one */
    testrun(stored_challenge_is(&f, challenge, MFA_TYPE_GET));

    /* as is the registration of a key */
    c = challenge_json("challengeR");
    testrun(ov_app_i_auth_store_challenge(f.app, f.conn, c, MFA_TYPE_CREATE));
    c = ov_value_free(c);
    ov_value *data = ov_app_i_login_get(f.app, f.conn);
    ov_value_object_set(data, AUTH_KEY_MFA, ov_value_true());
    testrun(ov_app_i_login_set(f.app, f.conn, &data));

    in = mfa_event(&f, ov_app_i_cb_event_login_mfa_credential,
                   "login_register_mfa_credential", "t-3",
                   registration_params(&late, "challengeR"));
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(stored_challenge_is(&f, "challengeR", MFA_TYPE_CREATE));

    userdata = ov_vocs_db_get_user_data(db, "alice");
    testrun(1 == ov_value_object_count(ov_value_object_get(userdata, "auth")));
    userdata = ov_value_free(userdata);

    ov_app_i_context = (Context){0};

    authenticator_clear(&key);
    authenticator_clear(&late);
    fixture_teardown(&f);
    db = ov_vocs_db_free(db);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Others keep the name in backoff: the second factor of a connection whose
 * password was checked is not refused. A peer in backoff itself is, which
 * is no further failure. */
int test_mfa_name_blocked(void) {

    ov_vocs_db *db = app_test_db();
    testrun(db);

    FIXTURE(f);
    testrun(fixture_setup(&f, db, 500000));
    testrun(allow_enrol(db, "alice")); // by an admin
    f.app->config.mfa = true;
    testrun(forget_peer_ip(&f));

    authenticator key = {0};
    testrun(authenticator_create(&key, 0xe5));
    char challenge[256] = {0};

    context_set(&f, MFA_DOMAIN);

    ov_value *in =
        password_step(&f, "p-1", "alice", "client-1", OV_LDAP_AUTH_GRANTED);
    testrun(is_success(in, "p-1"));
    in = ov_value_free(in);

    for (size_t i = 0; i < LOGIN_FREE_FAILURES + 5; ++i)
        ov_auth_throttle_record_failure(f.app->throttle, -1, "192.0.2.77",
                                        "alice");

    testrun(ov_app_i_auth_throttle_is_blocked(f.app, f.conn, "alice"));
    testrun(!ov_auth_throttle_is_peer_blocked(f.app->throttle, f.conn, NULL));

    in = mfa_event(&f, ov_app_i_cb_event_login_request_mfa_challenge,
                   "login_request_mfa_challenge", "r-1", NULL);
    testrun(is_success(in, "r-1"));
    testrun(challenge_of(in, challenge, sizeof(challenge)));
    in = ov_value_free(in);

    in = mfa_event(&f, ov_app_i_cb_event_login_mfa_credential,
                   "login_register_mfa_credential", "r-2",
                   registration_params(&key, challenge));
    testrun(is_success(in, "r-2"));
    in = ov_value_free(in);

    in = mfa_event(&f, ov_app_i_cb_event_login_request_mfa_login,
                   "login_request_mfa_login", "l-1", NULL);
    testrun(is_success(in, "l-1"));
    testrun(challenge_of(in, challenge, sizeof(challenge)));
    in = ov_value_free(in);

    // the peer itself: refused unchecked
    uint64_t start = ov_auth_throttle_now_usec();
    for (size_t i = 0; i < LOGIN_FREE_FAILURES + 5; ++i)
        ov_auth_throttle_record_failure(f.app->throttle, f.conn, NULL, NULL);
    testrun(ov_auth_throttle_is_peer_blocked(f.app->throttle, f.conn, NULL));

    in = mfa_event(&f, ov_app_i_cb_event_login_perform_mfa_login,
                   "login_perform_mfa_login", "l-2",
                   assertion_params(&key, key.key, challenge, 1));
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(stored_challenge_is(&f, challenge, MFA_TYPE_GET));
    testrun(ov_auth_throttle_user_last_seen(f.app->throttle, "alice") <=
            start);

    ov_auth_throttle_connection_closed(f.app->throttle, f.conn);

    in = mfa_event(&f, ov_app_i_cb_event_login_perform_mfa_login,
                   "login_perform_mfa_login", "l-3",
                   assertion_params(&key, key.key, challenge, 1));
    testrun(is_success(in, "l-3"));
    in = ov_value_free(in);
    testrun(ov_app_is_authenticated(f.app, f.conn));

    ov_app_i_context = (Context){0};
    authenticator_clear(&key);
    fixture_teardown(&f);
    db = ov_vocs_db_free(db);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_consume_challenge_client_data(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_app app = {0};
    stub_app_init(&app);
    app.logins = ov_app_i_create_value_socket_dict();
    testrun(app.logins);

    int s = 31;
    ov_value *c = challenge_json("abc");

    struct {
        const char *json; // clientDataJSON as sent by the client
        bool padded;      // sent with the padding of base64
        bool accepted;
    } cases[] = {
        {"{\"type\":\"webauthn.get\",\"challenge\":\"abc\"}", false, true},
        /* the padding of the encoding is accepted: 41 and 43 octets */
        {"{\"type\":\"webauthn.get\",\"challenge\":\"abc\"}", true, true},
        {"{\"type\":\"webauthn.get\",\"challenge\":\"abc\"  }", true, true},
        /* no challenge, no type, another type, another challenge */
        {"{\"type\":\"webauthn.get\"}", false, false},
        {"{\"challenge\":\"abc\"}", false, false},
        {"{\"type\":\"webauthn.create\",\"challenge\":\"abc\"}", false, false},
        {"{\"type\":\"webauthn.get\",\"challenge\":\"abd\"}", false, false},
        /* members of the wrong type */
        {"{\"type\":1,\"challenge\":\"abc\"}", false, false},
        {"{\"type\":\"webauthn.get\",\"challenge\":[\"abc\"]}", false, false},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {

        uint8_t *enc = NULL;
        size_t len = 0;
        testrun(ov_base64_url_encode((const uint8_t *)cases[i].json,
                                     strlen(cases[i].json), &enc, &len));
        if (cases[i].padded) {
            testrun('=' == enc[len - 1]);
        } else {
            ov_base64_url_strip_equals(enc, &len);
        }

        ov_value *params = ov_value_object();
        ov_value *res = ov_value_object();
        ov_value_object_set(params, "response", res);
        ov_value_object_set(res, "clientDataJSON",
                            ov_value_string((char *)enc));
        enc = ov_data_pointer_free(enc);

        testrun(ov_app_i_auth_store_challenge(&app, s, c, MFA_TYPE_GET));
        testrun(cases[i].accepted ==
                ov_app_i_auth_consume_challenge(&app, s, params, MFA_TYPE_GET));

        /* used up, whatever the result */
        testrun(!has_challenge(&app, s));
        testrun(!ov_app_i_auth_consume_challenge(&app, s, params, MFA_TYPE_GET));

        params = ov_value_free(params);
    }

    /* nothing but padding, nothing at all, more than is ever read */

    char *huge = calloc(1, OV_APP_MFA_MAX_CLIENT_DATA_CHARS + 2);
    testrun(huge);
    memset(huge, 'A', OV_APP_MFA_MAX_CLIENT_DATA_CHARS + 1);

    const char *raw[] = {"==", "", huge};

    for (size_t i = 0; i < sizeof(raw) / sizeof(raw[0]); ++i) {

        ov_value *params = ov_value_object();
        ov_value *res = ov_value_object();
        ov_value_object_set(params, "response", res);
        ov_value_object_set(res, "clientDataJSON", ov_value_string(raw[i]));

        testrun(ov_app_i_auth_store_challenge(&app, s, c, MFA_TYPE_GET));
        testrun(!ov_app_i_auth_consume_challenge(&app, s, params, MFA_TYPE_GET));
        testrun(!has_challenge(&app, s));

        params = ov_value_free(params);
    }

    huge = ov_data_pointer_free(huge);

    /* a challenge stored without its type answers nothing */
    ov_value *params = mfa_params(MFA_TYPE_GET, "abc");
    ov_value *data = ov_app_i_login_get(&app, s);
    ov_value_object_set(data, AUTH_KEY_CHALLENGE, ov_value_string("abc"));
    testrun(ov_app_i_login_set(&app, s, &data));
    testrun(has_challenge(&app, s));
    testrun(!ov_app_i_auth_consume_challenge(&app, s, params, MFA_TYPE_GET));
    testrun(!has_challenge(&app, s));

    /* the rest of the login state is kept when a challenge is used up */
    set_password_user(&app, s, "alice");
    testrun(ov_app_i_auth_store_challenge(&app, s, c, MFA_TYPE_GET));
    testrun(ov_app_i_auth_consume_challenge(&app, s, params, MFA_TYPE_GET));
    char *user = ov_app_i_auth_password_user(&app, s);
    testrun(user && (0 == strcmp("alice", user)));
    user = ov_data_pointer_free(user);

    params = ov_value_free(params);
    c = ov_value_free(c);
    app.logins = ov_dict_free(app.logins);
    stub_app_clear(&app);
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


/*----------------------------------------------------------------------------*/

int test_app_require_user_verification(void) {

    /* The webauthn of the app asks for user verification if its config
     * says so: unreachable before, ov_auth was created without it. */

    ov_vocs_db *db = app_test_db();
    testrun(db);

    char dir[] = "/tmp/ov_app_uv_test_XXXXXX";
    testrun(mkdtemp(dir));

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    for (int required = 0; required < 2; required++) {

        ov_app_config config = {.loop = loop, .io = io, .db = db, .mfa = true};
        config.limits.threads = 1;
        config.webauthn.require_user_verification = (1 == required);
        snprintf(config.name, sizeof(config.name), "%s", "uv_app");
        snprintf(config.session, sizeof(config.session), "%s", dir);

        ov_app *app = ov_app_create(config);
        testrun(app);

        ov_value *c = ov_auth_create_mfa_registration_challenge(
            app->auth, "alice", MFA_DOMAIN);
        testrun(c);

        const char *uv = ov_value_get_string(ov_value_pointer_get(
            c, "/authenticatorSelection/userVerification"));

        if (required) {
            testrun(uv && (0 == strcmp("required", uv)));
        } else {
            testrun(NULL == uv);
        }

        c = ov_value_free(c);
        app = ov_app_free(app);
    }

    io = ov_io_free(io);
    loop = ov_event_loop_free(loop);
    db = ov_vocs_db_free(db);

    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/uv_app", dir);
    unlink(path);
    rmdir(dir);

    return testrun_log_success();
}

/* A user dropped between the read and the write of the login (e.g. the
 * password changed) is not logged in by the second factor */
int test_mfa_mark_passed_outdated(void) {

    ov_vocs_db *db = app_test_db();
    testrun(db);

    FIXTURE(f);
    testrun(fixture_setup(&f, db, 500000));
    f.app->config.mfa = true;

    ov_value *login = ov_value_object();
    ov_value_object_set(login, AUTH_KEY_USER, ov_value_string("alice"));
    ov_value_object_set(login, AUTH_KEY_PASSWORD, ov_value_true());
    testrun(ov_app_i_login_set(f.app, f.conn, &login));

    char *client = NULL;
    int64_t drops = (int64_t)atomic_load(&f.app->drops);

    // another user of the login
    testrun(OV_ERROR_CODE_AUTH ==
            mfa_mark_passed(f.app, f.conn, "bob", drops, &client));
    testrun(!ov_app_i_auth_mfa_passed(f.app, f.conn));

    // dropped meanwhile: refused, nothing left of the login
    ov_app_drop_sessions(f.app, "alice");
    testrun(OV_ERROR_CODE_AUTH_BUSY ==
            mfa_mark_passed(f.app, f.conn, "alice", drops, &client));
    client = ov_data_pointer_free(client);
    testrun(!ov_app_i_auth_mfa_passed(f.app, f.conn));
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    testrun(NULL == ov_app_i_auth_password_user(f.app, f.conn));

    // without a drop the second factor is passed
    login = ov_value_object();
    ov_value_object_set(login, AUTH_KEY_USER, ov_value_string("alice"));
    ov_value_object_set(login, AUTH_KEY_PASSWORD, ov_value_true());
    ov_value_object_set(login, "client", ov_value_string("client-1"));
    testrun(ov_app_i_login_set(f.app, f.conn, &login));

    drops = (int64_t)atomic_load(&f.app->drops);
    testrun(0 == mfa_mark_passed(f.app, f.conn, "alice", drops, &client));
    testrun(client && (0 == strcmp("client-1", client)));
    client = ov_data_pointer_free(client);
    testrun(ov_app_i_auth_mfa_passed(f.app, f.conn));

    fixture_teardown(&f);
    db = ov_vocs_db_free(db);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

        testrun_init();
        signal(SIGPIPE, SIG_IGN);
        testrun_test(test_auth_consume_challenge);
        testrun_test(test_cb_event_mfa_wire_errors);
        testrun_test(test_auth_user_may_register);
        testrun_test(test_mfa_enrolment_and_login);
        testrun_test(test_mfa_mark_passed_outdated);
        testrun_test(test_mfa_refused);
        testrun_test(test_mfa_name_blocked);
        testrun_test(test_consume_challenge_client_data);
        testrun_test(test_app_require_user_verification);

        return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

testrun_run(all_tests);
