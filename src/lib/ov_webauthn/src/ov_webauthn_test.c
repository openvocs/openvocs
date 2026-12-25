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
        @file           ov_webauthn_test.c
        @author         Töpfer, Markus

        @date           2026-09-14

        The tests act as browser and authenticator: they create P-256 keys,
        attestation objects and signed assertions.

        ------------------------------------------------------------------------
*/
#include "ov_webauthn.c"
#include <ov_test/ov_test.h>

#include <openssl/ec.h>

#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <ov_base/ov_dir.h>
#include <ov_base/ov_thread_lock.h>

/* (the lock of the persistance is taken by a test, to hold a save back
 * until the DB was changed by another thread) */
#include "../../ov_vocs_db/src/ov_vocs_db_persistance_internal.h"

/*----------------------------------------------------------------------------*/

// (also defined by math.h of macOS)
#undef DOMAIN
#define DOMAIN "example.com"
#define ORIGIN "https://example.com"

/*
 *      ------------------------------------------------------------------------
 *
 *      AUTHENTICATOR
 *
 *      ------------------------------------------------------------------------
 */

typedef struct {

    EVP_PKEY *key;
    uint8_t x[32];
    uint8_t y[32];
    uint8_t id[16];
    char *id_b64;

} authenticator;

static bool authenticator_create(authenticator *a, uint8_t id_octet) {

    *a = (authenticator){0};

    a->key = EVP_EC_gen("P-256");
    if (!a->key) return false;

    uint8_t point[65] = {0};
    size_t len = 0;

    if (1 != EVP_PKEY_get_octet_string_param(a->key, OSSL_PKEY_PARAM_PUB_KEY,
                                             point, sizeof(point), &len) ||
        (65 != len))
        return false;

    memcpy(a->x, point + 1, 32);
    memcpy(a->y, point + 33, 32);
    memset(a->id, id_octet, sizeof(a->id));

    a->id_b64 = b64url_encode(a->id, sizeof(a->id));
    return 0 != a->id_b64;
}

static void authenticator_clear(authenticator *a) {
    EVP_PKEY_free(a->key);
    a->id_b64 = ov_data_pointer_free(a->id_b64);
}

/*----------------------------------------------------------------------------*/

static char *client_data_b64(const char *type, const char *challenge,
                             const char *origin) {

    char json[1024] = {0};
    snprintf(json, sizeof(json),
             "{\"type\":\"%s\",\"challenge\":\"%s\",\"origin\":\"%s\"}", type,
             challenge, origin);

    return b64url_encode((uint8_t *)json, strlen(json));
}

/*----------------------------------------------------------------------------*/

typedef struct {

    const char *rp;       // domain hashed as RP ID
    uint8_t flags;        // 0 for UP | AT
    uint32_t sign_count;
    uint16_t id_length;   // claimed credential ID length, 0 for the real one
    const char *fmt;      // 0 for "none"
    bool bad_point;       // a key which is no point of the curve
    size_t cut_auth_data; // octets of authData given, 0 for all
    const uint8_t *extensions;
    size_t extensions_len;

} reg_opts;

/* The attestation object of authenticator a, base64url */
static char *attestation_b64(const authenticator *a, reg_opts opts) {

    uint8_t auth[256] = {0};
    size_t n = 0;

    rp_id_hash_of(OV_OR_DEFAULT(opts.rp, DOMAIN), auth);
    n = 32;
    auth[n++] = OV_OR_DEFAULT(opts.flags, FLAG_USER_PRESENT | FLAG_ATTESTED_DATA);
    auth[n++] = opts.sign_count >> 24;
    auth[n++] = opts.sign_count >> 16;
    auth[n++] = opts.sign_count >> 8;
    auth[n++] = opts.sign_count;
    n += 16; // aaguid
    uint16_t id_length = OV_OR_DEFAULT(opts.id_length, sizeof(a->id));
    auth[n++] = id_length >> 8;
    auth[n++] = id_length & 0xff;
    memcpy(auth + n, a->id, sizeof(a->id));
    n += sizeof(a->id);

    // COSE key {1:2, 3:-7, -1:1, -2:x, -3:y}
    uint8_t cose_head[] = {0xa5, 0x01, 0x02, 0x03, 0x26, 0x20, 0x01};
    memcpy(auth + n, cose_head, sizeof(cose_head));
    n += sizeof(cose_head);
    auth[n++] = 0x21;
    auth[n++] = 0x58;
    auth[n++] = 32;
    memcpy(auth + n, a->x, 32);
    if (opts.bad_point) memset(auth + n, 0x01, 32);
    n += 32;
    auth[n++] = 0x22;
    auth[n++] = 0x58;
    auth[n++] = 32;
    memcpy(auth + n, a->y, 32);
    n += 32;

    if (opts.extensions && (opts.extensions_len > 0)) {
        memcpy(auth + n, opts.extensions, opts.extensions_len);
        n += opts.extensions_len;
    }

    if (opts.cut_auth_data) n = opts.cut_auth_data;

    const char *fmt = OV_OR_DEFAULT(opts.fmt, "none");

    uint8_t att[512] = {0};
    size_t m = 0;

    att[m++] = 0xa3;
    att[m++] = 0x63;
    memcpy(att + m, "fmt", 3);
    m += 3;
    att[m++] = 0x60 + strlen(fmt);
    memcpy(att + m, fmt, strlen(fmt));
    m += strlen(fmt);
    att[m++] = 0x67;
    memcpy(att + m, "attStmt", 7);
    m += 7;
    att[m++] = 0xa0;
    att[m++] = 0x68;
    memcpy(att + m, "authData", 8);
    m += 8;
    att[m++] = 0x58;
    att[m++] = n;
    memcpy(att + m, auth, n);
    m += n;

    return b64url_encode(att, m);
}

/*----------------------------------------------------------------------------*/

static ov_value *registration_response(const authenticator *a,
                                            const char *challenge,
                                            const char *origin, reg_opts opts) {

    char *cd = client_data_b64("webauthn.create", challenge, origin);
    char *att = attestation_b64(a, opts);

    ov_value *out = ov_value_object();
    ov_value *response = ov_value_object();
    ov_value_object_set(out, "id", ov_value_string(a->id_b64));
    ov_value_object_set(out, "response", response);
    ov_value_object_set(response, "clientDataJSON", ov_value_string(cd));
    ov_value_object_set(response, "attestationObject", ov_value_string(att));

    cd = ov_data_pointer_free(cd);
    att = ov_data_pointer_free(att);
    return out;
}

/*----------------------------------------------------------------------------*/

typedef struct {

    const char *type;     // 0 for "webauthn.get"
    const char *origin;   // 0 for ORIGIN
    const char *rp;       // 0 for DOMAIN
    uint8_t flags;        // 0 for UP
    uint32_t sign_count;
    EVP_PKEY *signer;     // 0 for the key of the authenticator
    bool corrupt;         // flip a bit of the signed data after signing

} login_opts;

static ov_value *login_response(const authenticator *a,
                                     const char *challenge, login_opts opts) {

    uint8_t auth[37] = {0};
    rp_id_hash_of(OV_OR_DEFAULT(opts.rp, DOMAIN), auth);
    auth[32] = OV_OR_DEFAULT(opts.flags, FLAG_USER_PRESENT);
    auth[33] = opts.sign_count >> 24;
    auth[34] = opts.sign_count >> 16;
    auth[35] = opts.sign_count >> 8;
    auth[36] = opts.sign_count;

    char json[1024] = {0};
    snprintf(json, sizeof(json),
             "{\"type\":\"%s\",\"challenge\":\"%s\",\"origin\":\"%s\"}",
             OV_OR_DEFAULT(opts.type, "webauthn.get"), challenge,
             OV_OR_DEFAULT(opts.origin, ORIGIN));

    uint8_t msg[37 + 32] = {0};
    memcpy(msg, auth, 37);
    SHA256((uint8_t *)json, strlen(json), msg + 37);

    uint8_t sig[128] = {0};
    size_t sig_len = sizeof(sig);

    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    EVP_DigestSignInit(ctx, NULL, EVP_sha256(), NULL,
                       OV_OR_DEFAULT(opts.signer, a->key));
    EVP_DigestSign(ctx, sig, &sig_len, msg, sizeof(msg));
    EVP_MD_CTX_free(ctx);

    if (opts.corrupt) auth[36] ^= 0x01;

    char *auth_b64 = b64url_encode(auth, sizeof(auth));
    char *cd_b64 = b64url_encode((uint8_t *)json, strlen(json));
    char *sig_b64 = b64url_encode(sig, sig_len);

    ov_value *out = ov_value_object();
    ov_value *response = ov_value_object();
    ov_value_object_set(out, "id", ov_value_string(a->id_b64));
    ov_value_object_set(out, "response", response);
    ov_value_object_set(response, "clientDataJSON", ov_value_string(cd_b64));
    ov_value_object_set(response, "authenticatorData", ov_value_string(auth_b64));
    ov_value_object_set(response, "signature", ov_value_string(sig_b64));

    auth_b64 = ov_data_pointer_free(auth_b64);
    cd_b64 = ov_data_pointer_free(cd_b64);
    sig_b64 = ov_data_pointer_free(sig_b64);
    return out;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      HELPERS
 *
 *      ------------------------------------------------------------------------
 */

typedef struct {

    ov_event_loop *loop;
    ov_vocs_db *db;
    ov_webauthn *auth;

} env;

static env env_create(ov_webauthn_config config) {

    env e = {0};
    e.loop = ov_event_loop_default(ov_event_loop_config_default());
    e.db = ov_vocs_db_create((ov_vocs_db_config){0});
    ov_vocs_db_create_entity(e.db, OV_VOCS_DB_DOMAIN, DOMAIN,
                             OV_VOCS_DB_SCOPE_DOMAIN, NULL);
    ov_vocs_db_create_entity(e.db, OV_VOCS_DB_USER, "alice",
                             OV_VOCS_DB_SCOPE_DOMAIN, DOMAIN);
    ov_vocs_db_create_entity(e.db, OV_VOCS_DB_USER, "bob",
                             OV_VOCS_DB_SCOPE_DOMAIN, DOMAIN);

    config.loop = e.loop;
    config.db = e.db;
    e.auth = ov_webauthn_create(config);
    return e;
}

static void env_free(env e) {
    ov_webauthn_free(e.auth);
    ov_vocs_db_free(e.db);
    ov_event_loop_free(e.loop);
}

/* Challenge of options, a copy */
static char *challenge_of(const ov_value *options) {
    return ov_string_dup(
        ov_value_get_string(ov_value_object_get(options, "challenge")));
}

/* Registers a for user, returns the result */
static bool do_register(env e, const char *user, const authenticator *a,
                        reg_opts opts) {

    ov_value *options =
        ov_webauthn_create_registration_challenge(e.auth, user, DOMAIN);
    if (!options) return false;

    char *challenge = challenge_of(options);
    ov_value *response = registration_response(a, challenge, ORIGIN, opts);

    bool result =
        ov_webauthn_process_registration_challenge(e.auth, user, response);

    options = ov_value_free(options);
    response = ov_value_free(response);
    challenge = ov_data_pointer_free(challenge);
    return result;
}

static bool do_login(env e, const char *user, const authenticator *a,
                     login_opts opts) {

    ov_value *options =
        ov_webauthn_create_login_challenge(e.auth, user, DOMAIN);
    if (!options) return false;

    char *challenge = challenge_of(options);
    ov_value *response = login_response(a, challenge, opts);

    bool result = ov_webauthn_process_login_challenge(e.auth, user, response);

    options = ov_value_free(options);
    response = ov_value_free(response);
    challenge = ov_data_pointer_free(challenge);
    return result;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

static int test_check_origin(void) {

    testrun(!check_origin(NULL, "example.com"));
    testrun(!check_origin("https://example.com", NULL));
    testrun(!check_origin("https://example.com", ""));

    testrun(check_origin("https://example.com", "example.com"));
    testrun(check_origin("https://example.com:8443", "example.com"));

    /* scheme only must not be sufficient */
    testrun(!check_origin("https://evil.com", "example.com"));
    testrun(!check_origin("https://evil.com:443", "example.com"));
    testrun(!check_origin("http://example.com", "example.com"));
    testrun(!check_origin("https://example.com.evil.com", "example.com"));
    testrun(!check_origin("https://example.comx", "example.com"));
    testrun(!check_origin("https://example.com:", "example.com"));
    testrun(!check_origin("https://example.com:80x", "example.com"));
    testrun(!check_origin("https://example.com/path", "example.com"));
    testrun(!check_origin("https://exam", "example.com"));

    char norm[64] = {0};
    testrun(normalize_origin("HTTPS://Example.COM:443", norm, sizeof(norm)));
    testrun(0 == strcmp("https://example.com", norm));
    testrun(normalize_origin("https://example.com:8443", norm, sizeof(norm)));
    testrun(0 == strcmp("https://example.com:8443", norm));
    testrun(normalize_origin("https://example.com:4430", norm, sizeof(norm)));
    testrun(0 == strcmp("https://example.com:4430", norm));
    testrun(!normalize_origin(NULL, norm, sizeof(norm)));
    testrun(!normalize_origin("https://example.com", norm, 5));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_create(void) {

    testrun(0 == ov_webauthn_create((ov_webauthn_config){0}));

    env e = env_create((ov_webauthn_config){0});
    testrun(0 != e.auth);

    /* The timer was left when freed: it fired on the freed memory */
    e.auth = ov_webauthn_free(e.auth);
    e.loop->run(e.loop, 1500 * 1000);

    env_free(e);

    ov_value *json = ov_value_json_parse(
        "{\"webauthn\":{\"rp_name\":\"vocs\",\"challenge_timeout_secs\":5,"
        "\"max_challenges\":7}}",
        77, ov_value_config_default(), NULL);
    testrun(json);

    ov_webauthn_config config = ov_webauthn_config_from_value(json);
    testrun(0 == strcmp("vocs", config.rp_name));
    testrun(5 * 1000 * 1000 == config.challenge_timeout_usecs);
    testrun(7 == config.max_challenges);

    json = ov_value_free(json);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_register_and_login(void) {

    env e = env_create((ov_webauthn_config){0});
    testrun(e.auth);

    authenticator a = {0};
    testrun(authenticator_create(&a, 0xa1));

    testrun(!ov_webauthn_user_has_credentials(e.auth, "alice"));
    testrun(0 == ov_webauthn_create_login_challenge(e.auth, "alice", DOMAIN));

    testrun(do_register(e, "alice", &a, (reg_opts){.sign_count = 0}));
    testrun(ov_webauthn_user_has_credentials(e.auth, "alice"));

    // The user handle is kept
    ov_value *userdata = ov_vocs_db_get_user_data(e.db, "alice");
    const char *user_id =
        ov_value_get_string(ov_value_object_get(userdata, KEY_USER_ID));
    testrun(user_id);

    ov_value *options =
        ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    testrun(0 == strcmp(user_id, ov_value_get_string(ov_value_pointer_get(
                                     options, "/user/id"))));
    testrun(1 == ov_value_array_count(
                     ov_value_pointer_get(options, "/excludeCredentials")));
    options = ov_value_free(options);
    userdata = ov_value_free(userdata);

    // An existing credential was overwritten, its counter reset
    testrun(!do_register(e, "alice", &a, (reg_opts){0}));

    testrun(do_login(e, "alice", &a, (login_opts){.sign_count = 1}));

    // The counter: was never stored
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = 1}));
    testrun(do_login(e, "alice", &a, (login_opts){.sign_count = 2}));

    userdata = ov_vocs_db_get_user_data(e.db, "alice");
    char path[256] = {0};
    snprintf(path, sizeof(path), "/auth/%s/sign_count", a.id_b64);
    testrun(2 == ov_value_get_number(ov_value_pointer_get(userdata, path)));
    userdata = ov_value_free(userdata);

    authenticator_clear(&a);
    env_free(e);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* User verification: optional (as before) unless configured */
static int test_user_verification(void) {

    authenticator a = {0};
    authenticator b = {0};
    testrun(authenticator_create(&a, 0xa1));
    testrun(authenticator_create(&b, 0xb2));

    const uint8_t present = FLAG_USER_PRESENT | FLAG_ATTESTED_DATA;
    const uint8_t verified = present | FLAG_USER_VERIFIED;

    /* --- off: user presence is enough ------------------------------------ */

    env e = env_create((ov_webauthn_config){0});
    testrun(e.auth);

    ov_value *options =
        ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    testrun(options);
    testrun(!ov_value_object_get(options, "authenticatorSelection"));
    options = ov_value_free(options);

    testrun(do_register(e, "alice", &a, (reg_opts){.flags = present}));
    testrun(do_login(e, "alice", &a, (login_opts){.sign_count = 1}));
    testrun(do_login(e, "alice", &a,
                     (login_opts){.sign_count = 2,
                                  .flags = FLAG_USER_PRESENT |
                                           FLAG_USER_VERIFIED}));

    options = ov_webauthn_create_login_challenge(e.auth, "alice", DOMAIN);
    testrun(0 == ov_string_compare("preferred",
                                   ov_value_get_string(ov_value_object_get(
                                       options, "userVerification"))));
    options = ov_value_free(options);
    env_free(e);

    /* --- on: the UV flag is required ------------------------------------- */

    e = env_create((ov_webauthn_config){.require_user_verification = true});
    testrun(e.auth);

    options = ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    testrun(options);
    testrun(0 == ov_string_compare(
                     "required", ov_value_get_string(ov_value_pointer_get(
                                     options,
                                     "/authenticatorSelection/userVerification"))));
    options = ov_value_free(options);

    testrun(!do_register(e, "alice", &a, (reg_opts){.flags = present}));
    testrun(!ov_webauthn_user_has_credentials(e.auth, "alice"));
    testrun(do_register(e, "alice", &a, (reg_opts){.flags = verified}));

    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = 1}));
    testrun(do_login(e, "alice", &a,
                     (login_opts){.sign_count = 1,
                                  .flags = FLAG_USER_PRESENT |
                                           FLAG_USER_VERIFIED}));
    // verified, but not present
    testrun(!do_login(e, "alice", &a,
                      (login_opts){.sign_count = 2,
                                   .flags = FLAG_USER_VERIFIED}));

    options = ov_webauthn_create_login_challenge(e.auth, "alice", DOMAIN);
    testrun(0 == ov_string_compare("required",
                                   ov_value_get_string(ov_value_object_get(
                                       options, "userVerification"))));
    options = ov_value_free(options);
    env_free(e);

    /* --- read from the configuration ------------------------------------- */

    ov_value *json =
        ov_value_json_decode("{\"webauthn\":{\"require_user_verification\":true}}");
    testrun(json);
    testrun(ov_webauthn_config_from_value(json).require_user_verification);
    json = ov_value_free(json);
    json = ov_value_json_decode("{\"webauthn\":{}}");
    testrun(!ov_webauthn_config_from_value(json).require_user_verification);
    json = ov_value_free(json);

    authenticator_clear(&a);
    authenticator_clear(&b);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_login_refused(void) {

    env e = env_create((ov_webauthn_config){0});
    testrun(e.auth);

    authenticator a = {0};
    authenticator other = {0};
    testrun(authenticator_create(&a, 0xa1));
    testrun(authenticator_create(&other, 0xb2));

    testrun(do_register(e, "alice", &a, (reg_opts){0}));
    testrun(do_register(e, "bob", &other, (reg_opts){0}));

    /* Every failure of the signature check was a valid signature */
    testrun(!do_login(e, "alice", &a,
                      (login_opts){.sign_count = 1, .corrupt = true}));
    testrun(!do_login(e, "alice", &a,
                      (login_opts){.sign_count = 1, .signer = other.key}));

    testrun(!do_login(e, "alice", &a,
                      (login_opts){.sign_count = 1, .rp = "evil.com"}));
    testrun(!do_login(e, "alice", &a,
                      (login_opts){.sign_count = 1, .origin = "https://evil.com"}));
    testrun(!do_login(e, "alice", &a,
                      (login_opts){.sign_count = 1, .flags = 0x04}));
    testrun(!do_login(e, "alice", &a,
                      (login_opts){.sign_count = 1, .type = "webauthn.create"}));

    // bob's credential is no credential of alice
    testrun(!do_login(e, "alice", &other, (login_opts){.sign_count = 1}));

    /* A challenge is used once: kept, it could be replayed */
    ov_value *options =
        ov_webauthn_create_login_challenge(e.auth, "alice", DOMAIN);
    char *challenge = challenge_of(options);
    ov_value *response =
        login_response(&a, challenge, (login_opts){.sign_count = 5});
    testrun(ov_webauthn_process_login_challenge(e.auth, "alice", response));
    testrun(!ov_webauthn_process_login_challenge(e.auth, "alice", response));
    options = ov_value_free(options);
    response = ov_value_free(response);
    challenge = ov_data_pointer_free(challenge);

    /* The user was taken from the challenge: bob's challenge answered as
     * alice */
    options = ov_webauthn_create_login_challenge(e.auth, "bob", DOMAIN);
    challenge = challenge_of(options);
    response = login_response(&a, challenge, (login_opts){.sign_count = 6});
    testrun(!ov_webauthn_process_login_challenge(e.auth, "alice", response));
    options = ov_value_free(options);
    response = ov_value_free(response);
    challenge = ov_data_pointer_free(challenge);

    /* A registration challenge - available without password - for a
     * login */
    options = ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    challenge = challenge_of(options);
    response = login_response(&a, challenge, (login_opts){.sign_count = 7});
    testrun(!ov_webauthn_process_login_challenge(e.auth, "alice", response));
    options = ov_value_free(options);
    response = ov_value_free(response);
    challenge = ov_data_pointer_free(challenge);

    // Nothing of the above counted
    testrun(do_login(e, "alice", &a, (login_opts){.sign_count = 8}));

    authenticator_clear(&a);
    authenticator_clear(&other);
    env_free(e);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_registration_refused(void) {

    env e = env_create((ov_webauthn_config){0});
    testrun(e.auth);

    authenticator a = {0};
    testrun(authenticator_create(&a, 0xa1));

    /* authData was read without bounds */
    testrun(!do_register(e, "alice", &a, (reg_opts){.cut_auth_data = 1}));
    testrun(!do_register(e, "alice", &a, (reg_opts){.cut_auth_data = 40}));
    testrun(!do_register(e, "alice", &a, (reg_opts){.id_length = 0xffff}));
    testrun(!do_register(e, "alice", &a, (reg_opts){.id_length = 1000}));

    // The comparison with "none" took the length of the input
    testrun(!do_register(e, "alice", &a, (reg_opts){.fmt = ""}));
    testrun(!do_register(e, "alice", &a, (reg_opts){.fmt = "nonexyz"}));

    // Stored unchecked
    testrun(!do_register(e, "alice", &a, (reg_opts){.rp = "evil.com"}));
    testrun(!do_register(e, "alice", &a, (reg_opts){.flags = FLAG_ATTESTED_DATA}));
    testrun(!do_register(e, "alice", &a, (reg_opts){.bad_point = true}));

    // Wrong origin, other user's challenge
    ov_value *options =
        ov_webauthn_create_registration_challenge(e.auth, "bob", DOMAIN);
    char *challenge = challenge_of(options);
    ov_value *response =
        registration_response(&a, challenge, ORIGIN, (reg_opts){0});
    testrun(!ov_webauthn_process_registration_challenge(e.auth, "alice",
                                                        response));
    options = ov_value_free(options);
    response = ov_value_free(response);
    challenge = ov_data_pointer_free(challenge);

    options = ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    challenge = challenge_of(options);
    response = registration_response(&a, challenge, "https://evil.com",
                                     (reg_opts){0});
    testrun(!ov_webauthn_process_registration_challenge(e.auth, "alice",
                                                        response));
    options = ov_value_free(options);
    response = ov_value_free(response);
    challenge = ov_data_pointer_free(challenge);

    /* CBOR claiming a byte string of 4 GiB: the limits of ov_cbor were set
     * process wide for this, the input is limited now */
    uint8_t huge[] = {0xa3, 0x63, 'f',  'm',  't',  0x64, 'n',  'o',  'n',
                      'e',  0x67, 'a',  't',  't',  'S',  't',  'm',  't',
                      0xa0, 0x68, 'a',  'u',  't',  'h',  'D',  'a',  't',
                      'a',  0x5a, 0xff, 0xff, 0xff, 0xff, 0x00};

    char *huge_b64 = b64url_encode(huge, sizeof(huge));
    options = ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    challenge = challenge_of(options);
    response = registration_response(&a, challenge, ORIGIN, (reg_opts){0});
    ov_value_object_set(ov_value_object_get(response, "response"),
                       "attestationObject", ov_value_string(huge_b64));
    testrun(!ov_webauthn_process_registration_challenge(e.auth, "alice",
                                                        response));
    options = ov_value_free(options);
    response = ov_value_free(response);
    challenge = ov_data_pointer_free(challenge);
    huge_b64 = ov_data_pointer_free(huge_b64);

    testrun(!ov_webauthn_user_has_credentials(e.auth, "alice"));
    testrun(!ov_webauthn_user_has_credentials(e.auth, "bob"));

    testrun(do_register(e, "alice", &a, (reg_opts){0}));

    authenticator_clear(&a);
    env_free(e);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_challenges_limited(void) {

    env e = env_create((ov_webauthn_config){.max_challenges = 3,
                                            .challenge_timeout_usecs = 200000});
    testrun(e.auth);

    authenticator a = {0};
    testrun(authenticator_create(&a, 0xa1));
    testrun(do_register(e, "alice", &a, (reg_opts){0}));

    /* Kept a minute each, without limit */
    ov_value *options[4] = {0};

    for (size_t i = 0; i < 3; ++i) {
        options[i] = ov_webauthn_create_login_challenge(e.auth, "alice", DOMAIN);
        testrun(options[i]);
    }

    testrun(0 == ov_webauthn_create_login_challenge(e.auth, "alice", DOMAIN));

    // Expired challenges are refused, and dropped
    char *challenge = challenge_of(options[0]);
    ov_value *response =
        login_response(&a, challenge, (login_opts){.sign_count = 1});

    e.loop->run(e.loop, 1500 * 1000);

    testrun(!ov_webauthn_process_login_challenge(e.auth, "alice", response));
    testrun(0 == ov_value_object_count(e.auth->challenges));

    options[3] = ov_webauthn_create_login_challenge(e.auth, "alice", DOMAIN);
    testrun(options[3]);

    for (size_t i = 0; i < 4; ++i) {
        options[i] = ov_value_free(options[i]);
    }

    response = ov_value_free(response);
    challenge = ov_data_pointer_free(challenge);
    authenticator_clear(&a);
    env_free(e);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_replay_and_malformed_inputs(void) {

    env e = env_create((ov_webauthn_config){0});
    testrun(e.auth);

    authenticator a = {0};
    testrun(authenticator_create(&a, 0xb2));
    testrun(do_register(e, "alice", &a, (reg_opts){0}));

    /* Single-use challenge replay MUST be rejected */
    ov_value *options = ov_webauthn_create_login_challenge(e.auth, "alice", DOMAIN);
    testrun(options);
    char *challenge = challenge_of(options);
    ov_value *response =
        login_response(&a, challenge, (login_opts){.sign_count = 5});
    testrun(ov_webauthn_process_login_challenge(e.auth, "alice", response));
    testrun(!ov_webauthn_process_login_challenge(e.auth, "alice", response));
    response = ov_value_free(response);
    options = ov_value_free(options);
    challenge = ov_data_pointer_free(challenge);

    /* SignCount rollback (clone detection) MUST be rejected */
    options = ov_webauthn_create_login_challenge(e.auth, "alice", DOMAIN);
    testrun(options);
    challenge = challenge_of(options);
    response = login_response(&a, challenge, (login_opts){.sign_count = 4});
    testrun(!ov_webauthn_process_login_challenge(e.auth, "alice", response));
    response = ov_value_free(response);
    options = ov_value_free(options);
    challenge = ov_data_pointer_free(challenge);

    /* Non-object / empty / malformed JSON inputs fail cleanly */
    ov_value *empty = ov_value_object();
    testrun(!ov_webauthn_process_login_challenge(e.auth, "alice", empty));
    testrun(!ov_webauthn_process_registration_challenge(e.auth, "alice", empty));
    testrun(!ov_webauthn_process_login_challenge(e.auth, NULL, empty));
    testrun(!ov_webauthn_process_registration_challenge(e.auth, NULL, empty));
    empty = ov_value_free(empty);

    authenticator_clear(&a);
    env_free(e);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_registration_extensions(void) {

    env e = env_create((ov_webauthn_config){0});
    testrun(e.auth);

    authenticator a = {0};
    testrun(authenticator_create(&a, 0xc3));

    /* ED flag set with valid CBOR extensions map (e.g. {"credProtect": 2}) */
    const uint8_t valid_ext[] = {0xa1, 0x6b, 'c', 'r', 'e', 'd', 'P', 'r',
                                 'o',  't',  'e', 'c', 't', 0x02};
    testrun(do_register(
        e, "alice", &a,
        (reg_opts){.flags = FLAG_USER_PRESENT | FLAG_ATTESTED_DATA |
                            FLAG_EXTENSIONS,
                   .extensions = valid_ext,
                   .extensions_len = sizeof(valid_ext)}));

    /* ED flag set without extension bytes MUST be rejected */
    authenticator b = {0};
    testrun(authenticator_create(&b, 0xc4));
    testrun(!do_register(
        e, "bob", &b,
        (reg_opts){.flags = FLAG_USER_PRESENT | FLAG_ATTESTED_DATA |
                            FLAG_EXTENSIONS}));

    /* ED flag set with non-map CBOR extension (integer 1) MUST be rejected */
    const uint8_t non_map_ext[] = {0x01};
    testrun(!do_register(
        e, "bob", &b,
        (reg_opts){.flags = FLAG_USER_PRESENT | FLAG_ATTESTED_DATA |
                            FLAG_EXTENSIONS,
                   .extensions = non_map_ext,
                   .extensions_len = sizeof(non_map_ext)}));

    /* Trailing bytes without ED flag MUST be rejected */
    testrun(!do_register(e, "bob", &b,
                         (reg_opts){.extensions = valid_ext,
                                    .extensions_len = sizeof(valid_ext)}));

    authenticator_clear(&a);
    authenticator_clear(&b);
    env_free(e);
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      UNITS
 *
 *      ------------------------------------------------------------------------
 */

static int test_helpers(void) {

    char out[32] = {0};

    /* normalize_domain: lower case, and nothing which is no host name */

    testrun(normalize_domain("Example.COM", out, sizeof(out)));
    testrun(0 == strcmp("example.com", out));
    testrun(normalize_domain("a", out, sizeof(out)));
    testrun(0 == strcmp("a", out));
    testrun(normalize_domain("xn--mnchen-3ya.de", out, sizeof(out)));

    testrun(!normalize_domain(NULL, out, sizeof(out)));
    testrun(!normalize_domain("", out, sizeof(out)));
    testrun(!normalize_domain("example.com", NULL, sizeof(out)));
    testrun(!normalize_domain("example.com", out, 0));
    testrun(!normalize_domain("example.com", out, 1));

    testrun(!normalize_domain("example.com/path", out, sizeof(out)));
    testrun(!normalize_domain("example.com:443", out, sizeof(out)));
    testrun(!normalize_domain("example.com?x", out, sizeof(out)));
    testrun(!normalize_domain("example.com#x", out, sizeof(out)));
    testrun(!normalize_domain("user@example.com", out, sizeof(out)));
    testrun(!normalize_domain("example\\com", out, sizeof(out)));
    testrun(!normalize_domain("example .com", out, sizeof(out)));
    testrun(!normalize_domain("example\tcom", out, sizeof(out)));
    testrun(!normalize_domain("example.com\n", out, sizeof(out)));
    testrun(!normalize_domain("ex\x7f" "ample.com", out, sizeof(out)));
    testrun(!normalize_domain("m\xc3\xbcnchen.de", out, sizeof(out)));

    // exactly fitting, and one too long for the buffer
    char small[12] = {0};
    testrun(normalize_domain("example.com", small, sizeof(small)));
    testrun(0 == strcmp("example.com", small));
    testrun(!normalize_domain("example.com", small, sizeof(small) - 1));

    /* sanitize_for_log: control characters are replaced, the output is
     * terminated within its buffer */

    sanitize_for_log("alice", out, sizeof(out));
    testrun(0 == strcmp("alice", out));

    sanitize_for_log("a\r\nINJECTED\x1b[0m\x7f", out, sizeof(out));
    testrun(0 == strcmp("a??INJECTED?[0m?", out));

    sanitize_for_log(NULL, out, sizeof(out));
    testrun(0 == out[0]);

    char tiny[4] = {'x', 'x', 'x', 'x'};
    sanitize_for_log("abcdef", tiny, sizeof(tiny));
    testrun(0 == strcmp("abc", tiny));

    tiny[0] = 'x';
    sanitize_for_log("abcdef", tiny, 1);
    testrun(0 == tiny[0]);

    // no buffer: nothing is written
    sanitize_for_log("abcdef", NULL, 10);
    tiny[0] = 'x';
    sanitize_for_log("abcdef", tiny, 0);
    testrun('x' == tiny[0]);

    /* uint32_from_be */

    const uint8_t be[] = {0x01, 0x02, 0x03, 0x04, 0xff, 0xff, 0xff, 0xff};
    testrun(0x01020304 == uint32_from_be(be));
    testrun(UINT32_MAX == uint32_from_be(be + 4));
    testrun(0x04ffffff == uint32_from_be(be + 3));

    /* base64url without padding */

    const uint8_t bytes[] = {0xfb, 0xff, 0xfe, 0x01};

    testrun(NULL == b64url_encode(NULL, 4));
    testrun(NULL == b64url_encode(bytes, 0));

    char *enc = b64url_encode(bytes, 1);
    testrun(enc);
    testrun(0 == strcmp("-w", enc));
    enc = ov_data_pointer_free(enc);

    enc = b64url_encode(bytes, 2);
    testrun(0 == strcmp("-_8", enc));
    enc = ov_data_pointer_free(enc);

    enc = b64url_encode(bytes, 3);
    testrun(0 == strcmp("-__-", enc));
    enc = ov_data_pointer_free(enc);

    enc = b64url_encode(bytes, 4);
    testrun(0 == strcmp("-__-AQ", enc));

    size_t len = 0;
    uint8_t *dec = b64url_decode(enc, &len);
    testrun(dec);
    testrun(4 == len);
    testrun(0 == memcmp(dec, bytes, 4));
    dec = ov_data_pointer_free(dec);
    enc = ov_data_pointer_free(enc);

    // with padding too
    dec = b64url_decode("-w==", &len);
    testrun(dec);
    testrun(1 == len);
    testrun(0xfb == dec[0]);
    dec = ov_data_pointer_free(dec);

    dec = b64url_decode("-_8=", &len);
    testrun(dec);
    testrun(2 == len);
    dec = ov_data_pointer_free(dec);

    testrun(NULL == b64url_decode(NULL, &len));
    testrun(NULL == b64url_decode("-w", NULL));
    testrun(NULL == b64url_decode("", &len));

    /* the limit of what is taken from a client */

    char *big = calloc(1, MAX_INPUT_CHARS + 2);
    testrun(big);

    memset(big, 'A', MAX_INPUT_CHARS);
    dec = b64url_decode(big, &len);
    testrun(dec);
    testrun(MAX_INPUT_CHARS / 4 * 3 == len);
    dec = ov_data_pointer_free(dec);

    big[MAX_INPUT_CHARS] = 'A';
    testrun(NULL == b64url_decode(big, &len));

    free(big);

    /* random_b64url */

    char *one = NULL;
    char *two = NULL;

    testrun(!random_b64url(32, NULL));
    testrun(!random_b64url(65, &one));
    testrun(NULL == one);

    testrun(random_b64url(32, &one));
    testrun(random_b64url(32, &two));
    testrun(one && two);
    testrun(43 == strlen(one));
    testrun(0 != strcmp(one, two));
    testrun(NULL == strchr(one, '='));
    testrun(NULL == strchr(one, '+'));
    testrun(NULL == strchr(one, '/'));

    one = ov_data_pointer_free(one);
    two = ov_data_pointer_free(two);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_parse_auth_data(void) {

    auth_data ad = {0};

    uint8_t bytes[128] = {0};

    for (size_t i = 0; i < 32; i++)
        bytes[i] = (uint8_t)(i + 1);

    bytes[32] = FLAG_USER_PRESENT;
    bytes[33] = 0x00;
    bytes[34] = 0x00;
    bytes[35] = 0x01;
    bytes[36] = 0x02;

    /* an assertion: exactly rpIdHash, flags and signCount */

    testrun(!parse_auth_data(NULL, AUTH_DATA_MIN_OCTETS, false, &ad));
    testrun(!parse_auth_data(bytes, 0, false, &ad));
    testrun(!parse_auth_data(bytes, AUTH_DATA_MIN_OCTETS - 1, false, &ad));

    testrun(parse_auth_data(bytes, AUTH_DATA_MIN_OCTETS, false, &ad));
    testrun(0 == memcmp(ad.rp_id_hash, bytes, 32));
    testrun(FLAG_USER_PRESENT == ad.flags);
    testrun(0x0102 == ad.sign_count);

    // trailing octets without the flag for extensions
    testrun(!parse_auth_data(bytes, AUTH_DATA_MIN_OCTETS + 1, false, &ad));

    // attested data is none of an assertion
    bytes[32] = FLAG_USER_PRESENT | FLAG_ATTESTED_DATA;
    testrun(!parse_auth_data(bytes, AUTH_DATA_MIN_OCTETS, false, &ad));

    /* extensions: a CBOR map which is all of the rest */

    bytes[32] = FLAG_USER_PRESENT | FLAG_EXTENSIONS;

    testrun(!parse_auth_data(bytes, AUTH_DATA_MIN_OCTETS, false, &ad));

    bytes[37] = 0xa0; // {}
    testrun(parse_auth_data(bytes, AUTH_DATA_MIN_OCTETS + 1, false, &ad));

    bytes[38] = 0xa0; // something behind the map
    testrun(!parse_auth_data(bytes, AUTH_DATA_MIN_OCTETS + 2, false, &ad));

    bytes[37] = 0x01; // an int is no map
    testrun(!parse_auth_data(bytes, AUTH_DATA_MIN_OCTETS + 1, false, &ad));

    bytes[37] = 0xa1; // a map which is cut
    testrun(!parse_auth_data(bytes, AUTH_DATA_MIN_OCTETS + 1, false, &ad));

    /* an attestation: aaguid, credential id and key */

    memset(bytes + 37, 0, sizeof(bytes) - 37);
    memset(bytes + 37, 0xaa, 16);

    bytes[32] = FLAG_USER_PRESENT | FLAG_ATTESTED_DATA;
    bytes[53] = 0x00;
    bytes[54] = 0x04; // credential id of 4 octets
    memset(bytes + 55, 0xcc, 4);
    bytes[59] = 0xa0;

    ad = (auth_data){0};
    testrun(parse_auth_data(bytes, 60, true, &ad));
    testrun(0xaa == ad.aaguid[0]);
    testrun(0xaa == ad.aaguid[15]);
    testrun(bytes + 55 == ad.credential_id);
    testrun(4 == ad.credential_id_length);
    testrun(bytes + 59 == ad.cose);
    testrun(1 == ad.cose_length);

    testrun(parse_auth_data(bytes, 70, true, &ad));
    testrun(11 == ad.cose_length);

    // no octet left for the key
    testrun(!parse_auth_data(bytes, 59, true, &ad));
    // the id is cut
    testrun(!parse_auth_data(bytes, 58, true, &ad));
    // the header of the attested data is cut
    testrun(!parse_auth_data(bytes, ATTESTED_DATA_MIN_OCTETS - 1, true, &ad));
    testrun(!parse_auth_data(bytes, ATTESTED_DATA_MIN_OCTETS, true, &ad));

    // no flag for attested data
    bytes[32] = FLAG_USER_PRESENT;
    testrun(!parse_auth_data(bytes, 60, true, &ad));
    bytes[32] = FLAG_USER_PRESENT | FLAG_ATTESTED_DATA;

    // a credential id without octets, and one which is too long
    bytes[54] = 0x00;
    testrun(!parse_auth_data(bytes, 60, true, &ad));

    uint8_t *big = calloc(1, 2048);
    testrun(big);
    memcpy(big, bytes, 55);

    big[53] = (uint8_t)(MAX_CREDENTIAL_ID_OCTETS >> 8);
    big[54] = (uint8_t)(MAX_CREDENTIAL_ID_OCTETS & 0xff);
    testrun(parse_auth_data(big, 55 + MAX_CREDENTIAL_ID_OCTETS + 1, true, &ad));
    testrun(MAX_CREDENTIAL_ID_OCTETS == ad.credential_id_length);
    testrun(1 == ad.cose_length);

    big[53] = (uint8_t)((MAX_CREDENTIAL_ID_OCTETS + 1) >> 8);
    big[54] = (uint8_t)((MAX_CREDENTIAL_ID_OCTETS + 1) & 0xff);
    testrun(!parse_auth_data(big, 2048, true, &ad));

    // a length which is beyond the data
    big[53] = 0xff;
    big[54] = 0xff;
    testrun(!parse_auth_data(big, 2048, true, &ad));

    free(big);

    /* check_rp: the hash of the domain, and the user is present */

    ad = (auth_data){.flags = FLAG_USER_PRESENT};
    rp_id_hash_of(DOMAIN, ad.rp_id_hash);

    testrun(check_rp(&ad, DOMAIN, false));
    testrun(!check_rp(&ad, "example.org", false));
    testrun(!check_rp(&ad, "sub." DOMAIN, false));

    // user verification, if required
    testrun(!check_rp(&ad, DOMAIN, true));
    ad.flags = FLAG_USER_PRESENT | FLAG_USER_VERIFIED;
    testrun(check_rp(&ad, DOMAIN, true));
    testrun(check_rp(&ad, DOMAIN, false));
    ad.flags = FLAG_USER_VERIFIED;
    testrun(!check_rp(&ad, DOMAIN, true));

    ad.flags = FLAG_ATTESTED_DATA | FLAG_EXTENSIONS;
    testrun(!check_rp(&ad, DOMAIN, false));

    ad.flags = FLAG_USER_PRESENT;
    ad.rp_id_hash[31] ^= 0x01;
    testrun(!check_rp(&ad, DOMAIN, false));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_value *cose_of(const authenticator *a) {

    ov_value *cose = ov_value_object();

    if (!set_new(cose, "1", ov_value_int(2)) ||
        !set_new(cose, "3", ov_value_int(-7)) ||
        !set_new(cose, "-1", ov_value_int(1)) ||
        !set_new(cose, "-2", ov_value_bytes(a->x, 32)) ||
        !set_new(cose, "-3", ov_value_bytes(a->y, 32)))
        return ov_value_free(cose);

    return cose;
}

/*----------------------------------------------------------------------------*/

static int test_keys(void) {

    authenticator a = {0};
    testrun(authenticator_create(&a, 0x11));

    /* es256_key: a point of the curve only */

    EVP_PKEY *pkey = es256_key(a.x, a.y);
    testrun(pkey);
    testrun(1 == EVP_PKEY_eq(pkey, a.key));
    EVP_PKEY_free(pkey);

    uint8_t zero[32] = {0};
    testrun(NULL == es256_key(zero, zero));
    testrun(NULL == es256_key(a.x, zero));

    uint8_t off[32] = {0};
    memcpy(off, a.y, 32);
    off[31] ^= 0x01;
    testrun(NULL == es256_key(a.x, off));

    // x and y are not interchangeable
    if (0 != memcmp(a.x, a.y, 32))
        testrun(NULL == es256_key(a.y, a.x));

    /* cose_to_value: an ES256 key and nothing else */

    ov_value *cose = cose_of(&a);
    testrun(cose);

    ov_value *stored = cose_to_value(cose);
    testrun(stored);
    testrun(5 == ov_value_object_count(stored));
    testrun(2 == ov_value_get_number(ov_value_object_get(stored, "type")));
    testrun(-7 == ov_value_get_number(ov_value_object_get(stored, "alg")));
    testrun(1 == ov_value_get_number(ov_value_object_get(stored, "crv")));

    char *x64 = b64url_encode(a.x, 32);
    char *y64 = b64url_encode(a.y, 32);
    testrun(0 == strcmp(x64, ov_value_get_string(
                                 ov_value_object_get(stored, "x"))));
    testrun(0 == strcmp(y64, ov_value_get_string(
                                 ov_value_object_get(stored, "y"))));
    x64 = ov_data_pointer_free(x64);
    y64 = ov_data_pointer_free(y64);

    testrun(NULL == cose_to_value(NULL));

    ov_value *other = ov_value_string("no map");
    testrun(NULL == cose_to_value(other));
    other = ov_value_free(other);

    // one item more
    testrun(set_new(cose, "4", ov_value_int(1)));
    testrun(NULL == cose_to_value(cose));
    cose = ov_value_free(cose);

    // each item missing, or of another kind
    const char *keys[] = {"1", "3", "-1", "-2", "-3"};

    for (size_t i = 0; i < 5; i++) {

        cose = cose_of(&a);
        ov_value_free(ov_value_object_remove(cose, keys[i]));
        testrun(NULL == cose_to_value(cose));

        // the count is right again, the item is not
        testrun(set_new(cose, "9", ov_value_int(1)));
        testrun(NULL == cose_to_value(cose));
        cose = ov_value_free(cose);

        cose = cose_of(&a);
        testrun(set_new(cose, keys[i], ov_value_string("x")));
        testrun(NULL == cose_to_value(cose));
        cose = ov_value_free(cose);
    }

    // another key type, algorithm, curve
    cose = cose_of(&a);
    testrun(set_new(cose, "1", ov_value_int(3)));
    testrun(NULL == cose_to_value(cose));
    cose = ov_value_free(cose);

    cose = cose_of(&a);
    testrun(set_new(cose, "3", ov_value_int(-257)));
    testrun(NULL == cose_to_value(cose));
    cose = ov_value_free(cose);

    cose = cose_of(&a);
    testrun(set_new(cose, "-1", ov_value_int(2)));
    testrun(NULL == cose_to_value(cose));
    cose = ov_value_free(cose);

    // coordinates of another size, and a point which is none of the curve
    cose = cose_of(&a);
    testrun(set_new(cose, "-2", ov_value_bytes(a.x, 31)));
    testrun(NULL == cose_to_value(cose));
    cose = ov_value_free(cose);

    cose = cose_of(&a);
    testrun(set_new(cose, "-3", ov_value_bytes(off, 32)));
    testrun(NULL == cose_to_value(cose));
    cose = ov_value_free(cose);

    /* stored_key: the key of what was stored */

    ov_value *key_data = ov_value_object();
    testrun(set_new(key_data, "certificate", stored));
    stored = NULL;

    pkey = stored_key(key_data);
    testrun(pkey);
    testrun(1 == EVP_PKEY_eq(pkey, a.key));
    EVP_PKEY_free(pkey);

    testrun(NULL == stored_key(NULL));

    ov_value *empty = ov_value_object();
    testrun(NULL == stored_key(empty));
    empty = ov_value_free(empty);

    ov_value *cert = ov_value_object_get(key_data, "certificate");
    testrun(cert);

    testrun(set_new(cert, "alg", ov_value_number(-8)));
    testrun(NULL == stored_key(key_data));
    testrun(set_new(cert, "alg", ov_value_number(-7)));

    testrun(set_new(cert, "type", ov_value_number(1)));
    testrun(NULL == stored_key(key_data));
    testrun(set_new(cert, "type", ov_value_number(2)));

    testrun(set_new(cert, "crv", ov_value_number(2)));
    testrun(NULL == stored_key(key_data));
    testrun(set_new(cert, "crv", ov_value_number(1)));

    pkey = stored_key(key_data);
    testrun(pkey);
    EVP_PKEY_free(pkey);

    // a coordinate which is too short, none, or no base64 at all
    char *shorter = b64url_encode(a.y, 31);
    testrun(set_new(cert, "y", ov_value_string(shorter)));
    shorter = ov_data_pointer_free(shorter);
    testrun(NULL == stored_key(key_data));

    testrun(set_new(cert, "y", ov_value_string("")));
    testrun(NULL == stored_key(key_data));

    testrun(set_new(cert, "y", ov_value_number(1)));
    testrun(NULL == stored_key(key_data));

    ov_value_free(ov_value_object_remove(cert, "y"));
    testrun(NULL == stored_key(key_data));

    // a point which is none of the curve
    char *off64 = b64url_encode(off, 32);
    testrun(set_new(cert, "y", ov_value_string(off64)));
    off64 = ov_data_pointer_free(off64);
    testrun(NULL == stored_key(key_data));

    key_data = ov_value_free(key_data);
    authenticator_clear(&a);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_challenge_expired_and_config(void) {

    ov_webauthn self = {.config.challenge_timeout_usecs = 1000};

    ov_value *entry = ov_value_object();
    testrun(entry);

    /* without (usable) time of creation a challenge is expired */

    testrun(challenge_expired(&self, entry, 5000));
    testrun(challenge_expired(&self, NULL, 5000));

    testrun(set_new(entry, "created_usecs", ov_value_number(0)));
    testrun(challenge_expired(&self, entry, 5000));

    testrun(set_new(entry, "created_usecs", ov_value_number(-1)));
    testrun(challenge_expired(&self, entry, 5000));

    testrun(set_new(entry, "created_usecs", ov_value_string("4000")));
    testrun(challenge_expired(&self, entry, 5000));

    testrun(set_new(entry, "created_usecs", ov_value_number(1e30)));
    testrun(challenge_expired(&self, entry, 5000));

    /* valid for the timeout, the last microsecond included */

    testrun(set_new(entry, "created_usecs", ov_value_number(4000)));
    testrun(!challenge_expired(&self, entry, 4000));
    testrun(!challenge_expired(&self, entry, 4999));
    testrun(!challenge_expired(&self, entry, 5000));
    testrun(challenge_expired(&self, entry, 5001));
    testrun(challenge_expired(&self, entry, UINT64_MAX));

    // created in the future: the clock went back, or the entry is forged
    testrun(challenge_expired(&self, entry, 3999));
    testrun(challenge_expired(&self, entry, 0));

    testrun(1 == timeout_msecs(&self));
    self.config.challenge_timeout_usecs = 999;
    testrun(0 == timeout_msecs(&self));
    self.config.challenge_timeout_usecs = 60 * 1000 * 1000;
    testrun(60000 == timeout_msecs(&self));

    entry = ov_value_free(entry);

    /* ov_webauthn_config_from_value: values out of range are not taken */

    ov_webauthn_config config = ov_webauthn_config_from_value(NULL);
    testrun(NULL == config.rp_name);
    testrun(0 == config.challenge_timeout_usecs);
    testrun(0 == config.max_challenges);

    // without the object "webauthn" the input is the config
    ov_value *json = ov_value_json_decode(
        "{\"rp_name\":\"direct\",\"challenge_timeout_secs\":1.5,"
        "\"max_challenges\":7}");
    testrun(json);
    config = ov_webauthn_config_from_value(json);
    testrun(0 == strcmp("direct", config.rp_name));
    testrun(1500 * 1000 == config.challenge_timeout_usecs);
    testrun(7 == config.max_challenges);
    json = ov_value_free(json);

    const char *out_of_range[] = {
        "{\"challenge_timeout_secs\":0,\"max_challenges\":0}",
        "{\"challenge_timeout_secs\":-5,\"max_challenges\":-1}",
        "{\"challenge_timeout_secs\":86400,\"max_challenges\":100001}",
        "{\"challenge_timeout_secs\":86400,\"max_challenges\":1e9}",
        "{\"challenge_timeout_secs\":1e300,\"max_challenges\":1e300}",
        "{\"challenge_timeout_secs\":\"5\",\"max_challenges\":\"5\"}",
        "{\"rp_name\":5}",
        "{}",
        "[]",
        "5"};

    for (size_t i = 0; i < sizeof(out_of_range) / sizeof(out_of_range[0]);
         i++) {

        json = ov_value_json_decode(out_of_range[i]);
        testrun(json);
        config = ov_webauthn_config_from_value(json);
        testrun(NULL == config.rp_name);
        testrun(0 == config.challenge_timeout_usecs);
        testrun(0 == config.max_challenges);
        json = ov_value_free(json);
    }

    // the largest values taken
    json = ov_value_json_decode(
        "{\"challenge_timeout_secs\":86399,\"max_challenges\":100000}");
    testrun(json);
    config = ov_webauthn_config_from_value(json);
    testrun(86399ULL * 1000 * 1000 == config.challenge_timeout_usecs);
    testrun(100000 == config.max_challenges);
    json = ov_value_free(json);

    /* ov_webauthn_cast */

    env e = env_create((ov_webauthn_config){0});
    testrun(e.auth);
    testrun(e.auth == ov_webauthn_cast(e.auth));
    testrun(NULL == ov_webauthn_cast(NULL));

    uint16_t other = 0;
    testrun(NULL == ov_webauthn_cast(&other));

    /* nothing without instance or user */

    testrun(!ov_webauthn_user_has_credentials(NULL, "alice"));
    testrun(!ov_webauthn_user_has_credentials(e.auth, NULL));
    testrun(!ov_webauthn_user_has_credentials(e.auth, ""));
    testrun(!ov_webauthn_user_has_credentials(e.auth, "nobody"));

    testrun(NULL == ov_webauthn_create_registration_challenge(NULL, "alice",
                                                              DOMAIN));
    testrun(NULL == ov_webauthn_create_login_challenge(NULL, "alice", DOMAIN));
    testrun(NULL == ov_webauthn_create_login_challenge(e.auth, NULL, DOMAIN));

    // no credential, no challenge to log in with
    testrun(NULL ==
            ov_webauthn_create_login_challenge(e.auth, "alice", DOMAIN));

    env_free(e);

    testrun(NULL == ov_webauthn_free(NULL));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      FLOWS WITH CRAFTED INPUT
 *
 *      ------------------------------------------------------------------------
 */

/* Sets (or with val 0 deletes) key of the object at path of the stored data
 * of a user */
static bool stored_change(env e, const char *user, const char *path,
                          const char *key, ov_value *val) {

    bool result = false;

    ov_value *userdata = ov_vocs_db_get_user_data(e.db, user);
    ov_value *obj = ov_value_pointer_get(userdata, path);

    if (!ov_value_is_object(obj)) {
        val = ov_value_free(val);
        goto done;
    }

    if (val) {
        if (!set_new(obj, key, val)) goto done;
    } else {
        ov_value_object_del(obj, key);
    }

    result = ov_vocs_db_set_user_data(e.db, user, userdata);

done:
    userdata = ov_value_free(userdata);
    return result;
}

/*----------------------------------------------------------------------------*/

static double stored_sign_count(env e, const char *user,
                                const authenticator *a) {

    char path[256] = {0};
    snprintf(path, sizeof(path), "/auth/%s/sign_count", a->id_b64);

    ov_value *userdata = ov_vocs_db_get_user_data(e.db, user);
    double count = ov_value_get_number(ov_value_pointer_get(userdata, path));
    userdata = ov_value_free(userdata);
    return count;
}

/*----------------------------------------------------------------------------*/

/* A login with one member of the response changed: "id", or a member of
 * "response". val 0 removes it. */
static bool do_login_changed(env e, const char *user, const authenticator *a,
                             login_opts opts, const char *member,
                             ov_value *val) {

    ov_value *options =
        ov_webauthn_create_login_challenge(e.auth, user, DOMAIN);
    if (!options) {
        val = ov_value_free(val);
        return false;
    }

    char *challenge = challenge_of(options);
    ov_value *response = login_response(a, challenge, opts);

    ov_value *target = (0 == strcmp(member, "id"))
                           ? response
                           : ov_value_object_get(response, "response");

    if (val) {
        set_new(target, member, val);
    } else {
        ov_value_object_del(target, member);
    }

    bool result = ov_webauthn_process_login_challenge(e.auth, user, response);

    options = ov_value_free(options);
    response = ov_value_free(response);
    challenge = ov_data_pointer_free(challenge);
    return result;
}

/*----------------------------------------------------------------------------*/

static ov_value *b64_value(const uint8_t *bytes, size_t length) {

    char *b64 = b64url_encode(bytes, length);
    ov_value *val = ov_value_string(b64);
    b64 = ov_data_pointer_free(b64);
    return val;
}

/*----------------------------------------------------------------------------*/

static int test_login_response_members(void) {

    env e = env_create((ov_webauthn_config){0});
    testrun(e.auth);

    authenticator a = {0};
    testrun(authenticator_create(&a, 0xa1));
    testrun(do_register(e, "alice", &a, (reg_opts){0}));

    uint32_t count = 1;

    testrun(do_login(e, "alice", &a, (login_opts){.sign_count = count}));
    testrun(count == stored_sign_count(e, "alice", &a));

    /* without the ID of the credential, or with some other one */

    testrun(!do_login_changed(e, "alice", &a,
                              (login_opts){.sign_count = count + 1}, "id", 0));
    testrun(!do_login_changed(e, "alice", &a,
                              (login_opts){.sign_count = count + 1}, "id",
                              ov_value_number(5)));
    testrun(!do_login_changed(e, "alice", &a,
                              (login_opts){.sign_count = count + 1}, "id",
                              ov_value_string("unknown")));
    testrun(!do_login_changed(e, "alice", &a,
                              (login_opts){.sign_count = count + 1}, "id",
                              ov_value_string("")));

    /* client data which is none */

    testrun(!do_login_changed(e, "alice", &a,
                              (login_opts){.sign_count = count + 1},
                              "clientDataJSON", 0));
    testrun(!do_login_changed(e, "alice", &a,
                              (login_opts){.sign_count = count + 1},
                              "clientDataJSON", ov_value_string("")));
    testrun(!do_login_changed(e, "alice", &a,
                              (login_opts){.sign_count = count + 1},
                              "clientDataJSON",
                              b64_value((const uint8_t *)"no json", 7)));
    testrun(!do_login_changed(e, "alice", &a,
                              (login_opts){.sign_count = count + 1},
                              "clientDataJSON",
                              b64_value((const uint8_t *)"[1,2]", 5)));

    /* authenticator data */

    uint8_t auth[64] = {0};
    rp_id_hash_of(DOMAIN, auth);
    auth[32] = FLAG_USER_PRESENT;
    auth[36] = (uint8_t)(count + 1);

    testrun(!do_login_changed(e, "alice", &a,
                              (login_opts){.sign_count = count + 1},
                              "authenticatorData", 0));
    testrun(!do_login_changed(e, "alice", &a,
                              (login_opts){.sign_count = count + 1},
                              "authenticatorData", ov_value_string("")));
    testrun(!do_login_changed(e, "alice", &a,
                              (login_opts){.sign_count = count + 1},
                              "authenticatorData", b64_value(auth, 36)));
    // more than authenticator data without extensions
    testrun(!do_login_changed(e, "alice", &a,
                              (login_opts){.sign_count = count + 1},
                              "authenticatorData", b64_value(auth, 38)));

    // attested credential data is no part of a login
    testrun(!do_login(e, "alice", &a,
                      (login_opts){.sign_count = count + 1,
                                   .flags = FLAG_USER_PRESENT |
                                            FLAG_ATTESTED_DATA}));

    // extensions announced, but none there
    testrun(!do_login(e, "alice", &a,
                      (login_opts){.sign_count = count + 1,
                                   .flags = FLAG_USER_PRESENT |
                                            FLAG_EXTENSIONS}));

    /* signature */

    uint8_t sig[200] = {0};
    memset(sig, 0x30, sizeof(sig));

    testrun(!do_login_changed(e, "alice", &a,
                              (login_opts){.sign_count = count + 1},
                              "signature", 0));
    testrun(!do_login_changed(e, "alice", &a,
                              (login_opts){.sign_count = count + 1},
                              "signature", ov_value_string("")));
    testrun(!do_login_changed(e, "alice", &a,
                              (login_opts){.sign_count = count + 1},
                              "signature", ov_value_number(1)));
    testrun(!do_login_changed(e, "alice", &a,
                              (login_opts){.sign_count = count + 1},
                              "signature", b64_value(sig, 70)));
    testrun(!do_login_changed(e, "alice", &a,
                              (login_opts){.sign_count = count + 1},
                              "signature",
                              b64_value(sig, MAX_SIGNATURE_OCTETS + 1)));
    testrun(!do_login_changed(e, "alice", &a,
                              (login_opts){.sign_count = count + 1},
                              "signature", b64_value(sig, 1)));

    /* nothing of it counted */

    testrun(count == stored_sign_count(e, "alice", &a));

    /* Each response which named its challenge used it. The ones without
     * ID of a credential (2) or without client data (4) named none. */
    testrun(6 == ov_value_object_count(e.auth->challenges));

    count++;
    testrun(do_login(e, "alice", &a, (login_opts){.sign_count = count}));
    testrun(count == stored_sign_count(e, "alice", &a));
    testrun(6 == ov_value_object_count(e.auth->challenges));

    /* a response which is refused before its challenge is looked at
     * leaves the challenge: the same challenge is answered then */

    ov_value *options =
        ov_webauthn_create_login_challenge(e.auth, "alice", DOMAIN);
    testrun(options);
    char *challenge = challenge_of(options);

    count++;
    ov_value *response =
        login_response(&a, challenge, (login_opts){.sign_count = count});
    ov_value *id = ov_value_object_remove(response, "id");
    testrun(id);

    testrun(!ov_webauthn_process_login_challenge(e.auth, "alice", response));
    testrun(7 == ov_value_object_count(e.auth->challenges));

    testrun(ov_value_object_set(response, "id", id));
    testrun(!ov_webauthn_process_login_challenge(e.auth, "", response));
    testrun(!ov_webauthn_process_login_challenge(NULL, "alice", response));
    testrun(!ov_webauthn_process_login_challenge(e.auth, "alice", NULL));
    testrun(7 == ov_value_object_count(e.auth->challenges));

    testrun(ov_webauthn_process_login_challenge(e.auth, "alice", response));
    testrun(6 == ov_value_object_count(e.auth->challenges));
    testrun(count == stored_sign_count(e, "alice", &a));

    options = ov_value_free(options);
    response = ov_value_free(response);
    challenge = ov_data_pointer_free(challenge);

    authenticator_clear(&a);
    env_free(e);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_login_stored_credential(void) {

    env e = env_create((ov_webauthn_config){0});
    testrun(e.auth);

    authenticator a = {0};
    testrun(authenticator_create(&a, 0xa1));
    testrun(do_register(e, "alice", &a, (reg_opts){0}));

    char credential[256] = {0};
    char certificate[256] = {0};
    snprintf(credential, sizeof(credential), "/auth/%s", a.id_b64);
    snprintf(certificate, sizeof(certificate), "/auth/%s/certificate",
             a.id_b64);

    ov_value *userdata = ov_vocs_db_get_user_data(e.db, "alice");
    ov_value *original = NULL;
    testrun(ov_value_copy((void **)&original,
                          ov_value_pointer_get(userdata, credential)));
    userdata = ov_value_free(userdata);
    testrun(original);

    char *rp_hash = ov_string_dup(
        ov_value_get_string(ov_value_object_get(original, "rp_id_hash")));
    char *x = ov_string_dup(
        ov_value_get_string(ov_value_pointer_get(original, "/certificate/x")));
    char *y = ov_string_dup(
        ov_value_get_string(ov_value_pointer_get(original, "/certificate/y")));
    testrun(rp_hash && x && y);

    /* Authenticators without counter send 0 each time */

    testrun(0 == stored_sign_count(e, "alice", &a));
    testrun(do_login(e, "alice", &a, (login_opts){.sign_count = 0}));
    testrun(do_login(e, "alice", &a, (login_opts){.sign_count = 0}));
    testrun(0 == stored_sign_count(e, "alice", &a));

    /* A stored counter which is missing or corrupted fails closed */

    testrun(stored_change(e, "alice", credential, "sign_count",
                          ov_value_string("12")));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = 0}));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = 1}));

    testrun(stored_change(e, "alice", credential, "sign_count",
                          ov_value_number(-5)));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = 0}));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = 1}));

    testrun(stored_change(e, "alice", credential, "sign_count", 0));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = 3}));

    /* Restore valid counter 0 and verify normal counter progression */
    testrun(stored_change(e, "alice", credential, "sign_count",
                          ov_value_number(0)));
    testrun(do_login(e, "alice", &a, (login_opts){.sign_count = 3}));
    testrun(3 == stored_sign_count(e, "alice", &a));

    /* the counter has to grow: once one was used, 0 is none any more */

    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = 0}));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = 2}));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = 3}));
    testrun(3 == stored_sign_count(e, "alice", &a));

    testrun(stored_change(e, "alice", credential, "sign_count",
                          ov_value_number(4294967295.0)));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = 4294967295u}));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = 1}));

    testrun(stored_change(e, "alice", credential, "sign_count",
                          ov_value_number(4294967294.0)));
    testrun(do_login(e, "alice", &a, (login_opts){.sign_count = 4294967295u}));
    testrun(4294967295.0 == stored_sign_count(e, "alice", &a));

    testrun(stored_change(e, "alice", credential, "sign_count",
                          ov_value_number(10)));

    uint32_t count = 10;

    /* the relying party of the stored credential */

    testrun(stored_change(e, "alice", credential, "rp_id_hash", 0));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = count + 1}));

    testrun(stored_change(e, "alice", credential, "rp_id_hash",
                          ov_value_number(1)));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = count + 1}));

    testrun(stored_change(e, "alice", credential, "rp_id_hash",
                          ov_value_string("AAAA")));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = count + 1}));

    testrun(stored_change(e, "alice", credential, "rp_id_hash",
                          ov_value_string("")));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = count + 1}));

    uint8_t other_rp[32] = {0};
    rp_id_hash_of("other.example", other_rp);
    testrun(stored_change(e, "alice", credential, "rp_id_hash",
                          b64_value(other_rp, 32)));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = count + 1}));

    // and the other way round: asked for by the other relying party
    testrun(!do_login(e, "alice", &a,
                      (login_opts){.sign_count = count + 1,
                                   .rp = "other.example"}));

    testrun(stored_change(e, "alice", credential, "rp_id_hash",
                          ov_value_string(rp_hash)));
    count++;
    testrun(do_login(e, "alice", &a, (login_opts){.sign_count = count}));

    /* the stored key */

    testrun(stored_change(e, "alice", certificate, "x", 0));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = count + 1}));

    testrun(stored_change(e, "alice", certificate, "x", ov_value_string(x)));
    testrun(stored_change(e, "alice", certificate, "y", 0));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = count + 1}));

    testrun(stored_change(e, "alice", certificate, "y", ov_value_number(7)));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = count + 1}));

    // coordinates longer than any
    char long_coordinate[200] = {0};
    memset(long_coordinate, 'A', 128);
    testrun(stored_change(e, "alice", certificate, "y",
                          ov_value_string(long_coordinate)));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = count + 1}));

    testrun(stored_change(e, "alice", certificate, "y", ov_value_string(y)));
    testrun(stored_change(e, "alice", certificate, "x",
                          ov_value_string(long_coordinate)));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = count + 1}));

    // no point of the curve
    long_coordinate[43] = 0;
    testrun(stored_change(e, "alice", certificate, "x",
                          ov_value_string(long_coordinate)));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = count + 1}));

    // some other algorithm
    testrun(stored_change(e, "alice", certificate, "x", ov_value_string(x)));
    testrun(stored_change(e, "alice", certificate, "alg", ov_value_number(-8)));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = count + 1}));
    testrun(stored_change(e, "alice", certificate, "alg", ov_value_number(-7)));

    // the key of some other authenticator
    authenticator other = {0};
    testrun(authenticator_create(&other, 0xb2));

    ov_value *other_x = b64_value(other.x, 32);
    ov_value *other_y = b64_value(other.y, 32);
    testrun(stored_change(e, "alice", certificate, "x", other_x));
    testrun(stored_change(e, "alice", certificate, "y", other_y));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = count + 1}));

    // which is the one to log in with now
    count++;
    testrun(do_login(e, "alice", &a,
                     (login_opts){.sign_count = count, .signer = other.key}));

    testrun(stored_change(e, "alice", certificate, "x", ov_value_string(x)));
    testrun(stored_change(e, "alice", certificate, "y", ov_value_string(y)));

    /* a credential which is no credential */

    testrun(stored_change(e, "alice", "/auth", a.id_b64, ov_value_number(1)));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = count + 1}));

    testrun(stored_change(e, "alice", "/auth", a.id_b64, ov_value_object()));
    testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = count + 1}));

    // the credential again
    ov_value *copy = NULL;
    testrun(ov_value_copy((void **)&copy, original));
    testrun(set_new(copy, "sign_count", ov_value_number(count)));
    testrun(stored_change(e, "alice", "/auth", a.id_b64, copy));

    count++;
    testrun(do_login(e, "alice", &a, (login_opts){.sign_count = count}));
    testrun(count == stored_sign_count(e, "alice", &a));

    /* credentials which are no object: no credential, no challenge */

    testrun(stored_change(e, "alice", "", KEY_AUTH, ov_value_number(1)));
    testrun(!ov_webauthn_user_has_credentials(e.auth, "alice"));
    testrun(NULL == ov_webauthn_create_login_challenge(e.auth, "alice", DOMAIN));
    testrun(0 == ov_value_object_count(e.auth->challenges));

    original = ov_value_free(original);
    rp_hash = ov_data_pointer_free(rp_hash);
    x = ov_data_pointer_free(x);
    y = ov_data_pointer_free(y);

    authenticator_clear(&a);
    authenticator_clear(&other);
    env_free(e);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A registration with the client data given */
static ov_value *registration_response_json(const authenticator *a,
                                            const char *json) {

    ov_value *out = registration_response(a, "unused", ORIGIN, (reg_opts){0});

    set_new(ov_value_object_get(out, "response"), "clientDataJSON",
            b64_value((const uint8_t *)json, strlen(json)));

    return out;
}

/*----------------------------------------------------------------------------*/

/* Answers a new registration challenge of alice with the client data of
 * the format given: %s is the challenge */
static bool register_with_client_data(env e, const authenticator *a,
                                      const char *format) {

    ov_value *options =
        ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    if (!options) return false;

    char *challenge = challenge_of(options);

    char json[1024] = {0};
    const char *mark = strstr(format, "%s");
    if (mark) {
        snprintf(json, sizeof(json), "%.*s%s%s", (int)(mark - format), format,
                 challenge, mark + 2);
    } else {
        snprintf(json, sizeof(json), "%s", format);
    }

    ov_value *response = registration_response_json(a, json);

    bool result =
        ov_webauthn_process_registration_challenge(e.auth, "alice", response);

    options = ov_value_free(options);
    response = ov_value_free(response);
    challenge = ov_data_pointer_free(challenge);
    return result;
}

/*----------------------------------------------------------------------------*/

/* A new registration challenge of alice, its entry changed (val 0 removes
 * the key), answered as it should be */
static bool register_with_entry(env e, const authenticator *a, const char *key,
                                ov_value *val) {

    ov_value *options =
        ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    if (!options) {
        val = ov_value_free(val);
        return false;
    }

    char *challenge = challenge_of(options);

    ov_value *entry = ov_value_object_get(e.auth->challenges, challenge);

    if (val) {
        set_new(entry, key, val);
    } else {
        ov_value_object_del(entry, key);
    }

    ov_value *response =
        registration_response(a, challenge, ORIGIN, (reg_opts){0});

    bool result =
        ov_webauthn_process_registration_challenge(e.auth, "alice", response);

    options = ov_value_free(options);
    response = ov_value_free(response);
    challenge = ov_data_pointer_free(challenge);
    return result;
}

/*----------------------------------------------------------------------------*/

static int test_client_data_and_challenge(void) {

    env e = env_create((ov_webauthn_config){.rp_name = "vocs test"});
    testrun(e.auth);

    authenticator a = {0};
    testrun(authenticator_create(&a, 0xa1));

    /* The options of a registration */

    ov_value *options =
        ov_webauthn_create_registration_challenge(e.auth, "alice", "EXAMPLE.com");
    testrun(options);

    testrun(0 == strcmp("example.com", ov_value_get_string(ov_value_pointer_get(
                                           options, "/rp/id"))));
    testrun(0 == strcmp("vocs test", ov_value_get_string(ov_value_pointer_get(
                                         options, "/rp/name"))));
    testrun(0 == strcmp("alice", ov_value_get_string(ov_value_pointer_get(
                                     options, "/user/name"))));
    testrun(0 == strcmp("alice", ov_value_get_string(ov_value_pointer_get(
                                     options, "/user/displayName"))));
    testrun(0 == strcmp("none", ov_value_get_string(ov_value_pointer_get(
                                    options, "/attestation"))));
    testrun(60000 ==
            ov_value_get_number(ov_value_pointer_get(options, "/timeout")));

    const ov_value *params = ov_value_pointer_get(options, "/pubKeyCredParams");
    testrun(1 == ov_value_array_count(params));
    testrun(-7 == ov_value_get_number(ov_value_object_get(
                      ov_value_array_get(params, 0), "alg")));
    testrun(0 == strcmp("public-key",
                        ov_value_get_string(ov_value_object_get(
                            ov_value_array_get(params, 0), "type"))));
    testrun(0 == ov_value_array_count(
                     ov_value_pointer_get(options, "/excludeCredentials")));

    // 32 random octets each, base64url without padding
    char *challenge = challenge_of(options);
    testrun(challenge);
    testrun(43 == strlen(challenge));
    testrun(43 == strlen(ov_value_get_string(
                      ov_value_pointer_get(options, "/user/id"))));
    testrun(NULL == strchr(challenge, '='));

    // the challenge as stored
    const ov_value *entry = ov_value_object_get(e.auth->challenges, challenge);
    testrun(entry);
    testrun(0 == strcmp("alice", ov_value_get_string(
                                     ov_value_object_get(entry, "user"))));
    testrun(0 == strcmp("example.com", ov_value_get_string(ov_value_object_get(
                                           entry, "domain"))));
    testrun(0 == strcmp(PURPOSE_REGISTER, ov_value_get_string(
                                              ov_value_object_get(
                                                  entry, "purpose"))));
    testrun(0 == strcmp(ov_value_get_string(
                            ov_value_pointer_get(options, "/user/id")),
                        ov_value_get_string(
                            ov_value_object_get(entry, "user_id"))));

    /* Client data which is refused before the challenge is looked at:
     * the challenge is left */

    ov_value *response = registration_response_json(&a, "no json at all");
    testrun(!ov_webauthn_process_registration_challenge(e.auth, "alice",
                                                        response));
    response = ov_value_free(response);

    response = registration_response_json(&a, "\"a string\"");
    testrun(!ov_webauthn_process_registration_challenge(e.auth, "alice",
                                                        response));
    response = ov_value_free(response);

    response = registration_response(&a, challenge, ORIGIN, (reg_opts){0});
    testrun(!ov_webauthn_process_registration_challenge(e.auth, "", response));
    testrun(!ov_webauthn_process_registration_challenge(NULL, "alice",
                                                        response));
    testrun(!ov_webauthn_process_registration_challenge(e.auth, "alice", NULL));
    testrun(1 == ov_value_object_count(e.auth->challenges));

    /* Client data of the wrong type, or without challenge: the challenge
     * is not named, so it is left too */

    char json[1024] = {0};
    ov_value *wrong = NULL;

    snprintf(json, sizeof(json),
             "{\"challenge\":\"%s\",\"origin\":\"" ORIGIN "\"}", challenge);
    wrong = registration_response_json(&a, json);
    testrun(
        !ov_webauthn_process_registration_challenge(e.auth, "alice", wrong));
    wrong = ov_value_free(wrong);

    snprintf(json, sizeof(json),
             "{\"type\":7,\"challenge\":\"%s\",\"origin\":\"" ORIGIN "\"}",
             challenge);
    wrong = registration_response_json(&a, json);
    testrun(
        !ov_webauthn_process_registration_challenge(e.auth, "alice", wrong));
    wrong = ov_value_free(wrong);

    wrong = registration_response_json(
        &a, "{\"type\":\"webauthn.create\",\"origin\":\"" ORIGIN "\"}");
    testrun(
        !ov_webauthn_process_registration_challenge(e.auth, "alice", wrong));
    wrong = ov_value_free(wrong);

    wrong = registration_response_json(
        &a, "{\"type\":\"webauthn.create\",\"challenge\":5,\"origin\":\""
            ORIGIN "\"}");
    testrun(
        !ov_webauthn_process_registration_challenge(e.auth, "alice", wrong));
    wrong = ov_value_free(wrong);

    // some challenge nobody created
    wrong = registration_response_json(
        &a, "{\"type\":\"webauthn.create\",\"challenge\":\"AAAA\","
            "\"origin\":\"" ORIGIN "\"}");
    testrun(
        !ov_webauthn_process_registration_challenge(e.auth, "alice", wrong));
    wrong = ov_value_free(wrong);

    testrun(1 == ov_value_object_count(e.auth->challenges));
    testrun(!ov_webauthn_user_has_credentials(e.auth, "alice"));

    // the challenge is still to be answered
    testrun(ov_webauthn_process_registration_challenge(e.auth, "alice",
                                                       response));
    testrun(0 == ov_value_object_count(e.auth->challenges));
    testrun(ov_webauthn_user_has_credentials(e.auth, "alice"));

    // once
    testrun(!ov_webauthn_process_registration_challenge(e.auth, "alice",
                                                        response));

    response = ov_value_free(response);
    options = ov_value_free(options);
    challenge = ov_data_pointer_free(challenge);

    /* cross origin, and the port of the origin */

    authenticator next[8] = {0};
    for (size_t i = 0; i < 8; i++)
        testrun(authenticator_create(&next[i], (uint8_t)(0x10 + i)));

    testrun(!register_with_client_data(
        e, &next[0],
        "{\"type\":\"webauthn.create\",\"challenge\":\"%s\","
        "\"origin\":\"" ORIGIN "\",\"crossOrigin\":true}"));
    testrun(!register_with_client_data(
        e, &next[0],
        "{\"type\":\"webauthn.create\",\"challenge\":\"%s\","
        "\"origin\":\"" ORIGIN "\",\"crossOrigin\":\"false\"}"));
    testrun(!register_with_client_data(
        e, &next[0],
        "{\"type\":\"webauthn.create\",\"challenge\":\"%s\","
        "\"origin\":\"" ORIGIN "\",\"crossOrigin\":null}"));
    testrun(register_with_client_data(
        e, &next[0],
        "{\"type\":\"webauthn.create\",\"challenge\":\"%s\","
        "\"origin\":\"" ORIGIN "\",\"crossOrigin\":false}"));

    testrun(!register_with_client_data(
        e, &next[1],
        "{\"type\":\"webauthn.create\",\"challenge\":\"%s\"}"));
    testrun(!register_with_client_data(
        e, &next[1],
        "{\"type\":\"webauthn.create\",\"challenge\":\"%s\",\"origin\":5}"));
    testrun(!register_with_client_data(
        e, &next[1],
        "{\"type\":\"webauthn.create\",\"challenge\":\"%s\","
        "\"origin\":\"" ORIGIN ":0\"}"));
    testrun(!register_with_client_data(
        e, &next[1],
        "{\"type\":\"webauthn.create\",\"challenge\":\"%s\","
        "\"origin\":\"" ORIGIN ":65536\"}"));
    testrun(!register_with_client_data(
        e, &next[1],
        "{\"type\":\"webauthn.get\",\"challenge\":\"%s\","
        "\"origin\":\"" ORIGIN "\"}"));
    testrun(register_with_client_data(
        e, &next[1],
        "{\"type\":\"webauthn.create\",\"challenge\":\"%s\","
        "\"origin\":\"" ORIGIN ":65535\"}"));

    // (the challenge of the response of the wrong type was not used)
    testrun(1 == ov_value_object_count(e.auth->challenges));

    /* A challenge which does not know what it was created for */

    testrun(!register_with_entry(e, &next[2], "purpose", 0));
    testrun(!register_with_entry(e, &next[2], "purpose",
                                 ov_value_string(PURPOSE_LOGIN)));
    testrun(!register_with_entry(e, &next[2], "user", 0));
    testrun(!register_with_entry(e, &next[2], "user", ov_value_string("bob")));
    testrun(!register_with_entry(e, &next[2], "domain", 0));
    testrun(!register_with_entry(e, &next[2], "domain",
                                 ov_value_string("other.example")));
    testrun(!register_with_entry(e, &next[2], "created_usecs", 0));
    testrun(!register_with_entry(e, &next[2], "created_usecs",
                                 ov_value_number(1)));
    testrun(!register_with_entry(
        e, &next[2], "created_usecs",
        ov_value_number((double)monotonic_usecs() + 1e12)));

    testrun(1 == ov_value_object_count(e.auth->challenges));

    // an entry which is left as it is
    testrun(register_with_entry(e, &next[2], "unused", ov_value_number(1)));

    ov_value *userdata = ov_vocs_db_get_user_data(e.db, "alice");
    testrun(4 == ov_value_object_count(ov_value_object_get(userdata, KEY_AUTH)));
    userdata = ov_value_free(userdata);

    /* check_origin */

    testrun(check_origin("https://example.com:1", "example.com"));
    testrun(check_origin("https://example.com:65535", "example.com"));
    testrun(check_origin("https://example.com:443", "example.com"));
    testrun(!check_origin("https://example.com:0", "example.com"));
    testrun(!check_origin("https://example.com:00", "example.com"));
    testrun(!check_origin("https://example.com:0443", "example.com"));
    testrun(!check_origin("https://example.com:65536", "example.com"));
    testrun(!check_origin("https://example.com:99999999999", "example.com"));
    testrun(!check_origin("https://example.com:-1", "example.com"));
    testrun(!check_origin("https://example.com:44 3", "example.com"));
    testrun(!check_origin("https://example.com:443/", "example.com"));
    testrun(!check_origin("https://example.com@evil.com", "example.com"));
    testrun(!check_origin("", "example.com"));
    testrun(!check_origin("https://", "example.com"));

    // a domain longer than any origin
    char long_domain[1100] = {0};
    char long_origin[1200] = {0};
    memset(long_domain, 'a', 1050);
    snprintf(long_origin, sizeof(long_origin), "https://%s", long_domain);
    testrun(!check_origin(long_origin, long_domain));

    for (size_t i = 0; i < 8; i++)
        authenticator_clear(&next[i]);

    authenticator_clear(&a);
    env_free(e);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The index of the challenges of each user follows the store */
static int test_user_challenge_index(void) {

    env e = env_create((ov_webauthn_config){0});
    testrun(e.auth);

    ov_value *a1 =
        ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    ov_value *a2 = ov_webauthn_create_login_challenge(e.auth, "alice", DOMAIN);
    ov_value *b1 =
        ov_webauthn_create_registration_challenge(e.auth, "bob", DOMAIN);
    testrun(a1 && b1);
    testrun(NULL == a2); // no credentials: no login challenge

    char *ca = challenge_of(a1);
    char *cb = challenge_of(b1);

    testrun(1 == ov_value_object_count(
                     ov_value_object_get(e.auth->user_challenges, "alice")));
    testrun(ov_value_pointer_get(e.auth->user_challenges, "/bob"));
    testrun(2 == ov_value_object_count(e.auth->user_challenges));

    // a challenge used (even a wrong answer) leaves the index
    authenticator a = {0};
    testrun(authenticator_create(&a, 0xa1));
    ov_value *response = registration_response(&a, ca, ORIGIN, (reg_opts){0});
    testrun(ov_webauthn_process_registration_challenge(e.auth, "alice",
                                                       response));
    response = ov_value_free(response);
    testrun(!ov_value_object_get(e.auth->user_challenges, "alice"));
    testrun(ov_value_object_get(e.auth->user_challenges, "bob"));

    // the limit of a user, without scan of the others
    for (size_t i = 0; i < 3 * MAX_CHALLENGES_PER_USER; i++) {
        ov_value *o =
            ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
        testrun(o);
        ov_value_free(o);
    }
    testrun(MAX_CHALLENGES_PER_USER ==
            ov_value_object_count(
                ov_value_object_get(e.auth->user_challenges, "alice")));
    testrun(MAX_CHALLENGES_PER_USER + 1 ==
            ov_value_object_count(e.auth->challenges));

    // outdated ones leave it as well
    drop_outdated_challenges_now(e.auth);
    testrun(MAX_CHALLENGES_PER_USER + 1 ==
            ov_value_object_count(e.auth->challenges));

    authenticator_clear(&a);
    ov_data_pointer_free(ca);
    ov_data_pointer_free(cb);
    ov_value_free(a1);
    ov_value_free(b1);
    env_free(e);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* An entry of allowed_origins with the default port :443 is replaced by the
 * origin without it, as a string of its own (its length the one of the
 * string), at its place; the others are kept as they are */
static int test_allowed_origins_default_port(void) {

    env e = env_create((ov_webauthn_config){0});
    testrun(e.auth);

    ov_value *conf = ov_value_json_decode(
        "{\"allowed_origins\":[\"https://a.example.com:8443\","
        "\"https://example.com:443\",\"https://b.example.com\","
        "\"https://c.example.com:443\"]}");
    testrun(conf);
    testrun(ov_webauthn_set_relying_party(e.auth, conf));
    conf = ov_value_free(conf);

    const char *expect[] = {"https://a.example.com:8443", "https://example.com",
                            "https://b.example.com", "https://c.example.com"};

    testrun(4 == ov_value_array_count(e.auth->allowed_origins));

    for (size_t i = 0; i < 4; i++) {

        const ov_value *v = ov_value_array_get(e.auth->allowed_origins, i);
        const char *str = ov_value_get_string(v);
        testrun(str);
        testrun(0 == strcmp(expect[i], str));
        testrun(strlen(expect[i]) == ov_value_get_string_len(v));

        ov_value *same = ov_value_string(expect[i]);
        testrun(ov_value_equals(v, same));
        same = ov_value_free(same);
    }

    // valid_origin of the array itself: the element is replaced in place
    ov_value *origins = ov_value_array();
    testrun(origins);
    testrun(ov_value_array_push(origins, ov_value_string("https://x.org:443")));
    testrun(
        ov_value_array_push(origins, ov_value_string("https://y.org:4430")));
    testrun(valid_origin(0, ov_value_array_get(origins, 0), origins));
    testrun(valid_origin(1, ov_value_array_get(origins, 1), origins));
    testrun(2 == ov_value_array_count(origins));
    testrun(0 == strcmp("https://x.org",
                        ov_value_get_string(ov_value_array_get(origins, 0))));
    testrun(strlen("https://x.org") ==
            ov_value_get_string_len(ov_value_array_get(origins, 0)));
    testrun(0 == strcmp("https://y.org:4430",
                        ov_value_get_string(ov_value_array_get(origins, 1))));
    origins = ov_value_free(origins);

    env_free(e);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* rp_id and allowed_origins: optional restrictions */
static int test_relying_party(void) {

    env e = env_create((ov_webauthn_config){0});
    testrun(e.auth);

    testrun(!ov_webauthn_set_relying_party(NULL, NULL));

    // nothing configured: as before
    testrun(ov_webauthn_set_relying_party(e.auth, NULL));
    testrun(NULL == e.auth->rp_ids);
    testrun(NULL == e.auth->allowed_origins);

    ov_value *o =
        ov_webauthn_create_registration_challenge(e.auth, "alice", "other.org");
    testrun(o);
    o = ov_value_free(o);

    // invalid values change nothing
    const char *invalid[] = {
        "{\"rp_id\":1}",
        "{\"rp_id\":\"\"}",
        "{\"rp_id\":[]}",
        "{\"rp_id\":[\"a b\"]}",
        "{\"rp_id\":\"example.com/x\"}",
        "{\"allowed_origins\":\"http://example.com\"}",
        "{\"allowed_origins\":[\"https://\"]}",
        "{\"allowed_origins\":[\"https://example.com:0\"]}",
        "{\"allowed_origins\":[\"https://example.com/\"]}",
        "{\"allowed_origins\":[\"https://example.com:443x\"]}",
        NULL};

    for (size_t i = 0; invalid[i]; i++) {
        ov_value *conf = ov_value_json_decode(invalid[i]);
        testrun(conf);
        testrun(!ov_webauthn_set_relying_party(e.auth, conf));
        testrun(NULL == e.auth->rp_ids);
        testrun(NULL == e.auth->allowed_origins);
        ov_value_free(conf);
    }

    // rp_id: challenges for it only (without regard to case)
    ov_value *conf = ov_value_json_decode(
        "{\"webauthn\":{\"rp_id\":[\"EXAMPLE.com\",\"b.example\"]}}");
    testrun(ov_webauthn_set_relying_party(e.auth, conf));
    conf = ov_value_free(conf);

    testrun(NULL == ov_webauthn_create_registration_challenge(
                        e.auth, "alice", "other.org"));
    o = ov_webauthn_create_registration_challenge(e.auth, "alice", "Example.COM");
    testrun(o);
    o = ov_value_free(o);
    o = ov_webauthn_create_registration_challenge(e.auth, "alice", "b.example");
    testrun(o);
    o = ov_value_free(o);

    // allowed_origins: a domain one of them is of, the origin one of them
    conf = ov_value_json_decode(
        "{\"rp_id\":\"example.com\","
        "\"allowed_origins\":[\"https://example.com:8443\"]}");
    testrun(ov_webauthn_set_relying_party(e.auth, conf));
    conf = ov_value_free(conf);

    testrun(NULL == ov_webauthn_create_registration_challenge(
                        e.auth, "alice", "b.example"));

    authenticator a = {0};
    testrun(authenticator_create(&a, 0xa1));

    o = ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    testrun(o);
    char *challenge = challenge_of(o);
    o = ov_value_free(o);

    // https://example.com is of the domain, but no allowed origin
    ov_value *response =
        registration_response(&a, challenge, ORIGIN, (reg_opts){0});
    testrun(!ov_webauthn_process_registration_challenge(e.auth, "alice",
                                                        response));
    response = ov_value_free(response);
    challenge = ov_data_pointer_free(challenge);

    o = ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    testrun(o);
    challenge = challenge_of(o);
    o = ov_value_free(o);

    response = registration_response(&a, challenge, "https://example.com:8443",
                                     (reg_opts){0});
    testrun(ov_webauthn_process_registration_challenge(e.auth, "alice",
                                                       response));
    response = ov_value_free(response);
    challenge = ov_data_pointer_free(challenge);

    /* an entry with the default port is the origin without it, and the
     * origin of the browser is compared without regard to case and to
     * the default port, as against the domain */
    conf = ov_value_json_decode(
        "{\"allowed_origins\":[\"https://EXAMPLE.com:443\"]}");
    testrun(ov_webauthn_set_relying_party(e.auth, conf));
    conf = ov_value_free(conf);
    testrun(0 == strcmp("https://example.com",
                        ov_value_get_string(
                            ov_value_array_get(e.auth->allowed_origins, 0))));

    const char *spellings[] = {ORIGIN, "https://Example.COM",
                               "https://example.com:443", "HTTPS://EXAMPLE.COM:443"};
    for (size_t i = 0; i < sizeof(spellings) / sizeof(spellings[0]); i++) {

        // (a credential is registered once: one of its own each time)
        authenticator other = {0};
        testrun(authenticator_create(&other, (uint8_t)(0xb0 + i)));

        o = ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
        testrun(o);
        challenge = challenge_of(o);
        o = ov_value_free(o);

        response = registration_response(&other, challenge, spellings[i],
                                         (reg_opts){0});
        bool ok = ov_webauthn_process_registration_challenge(e.auth, "alice",
                                                             response);
        response = ov_value_free(response);
        challenge = ov_data_pointer_free(challenge);
        authenticator_clear(&other);
        testrun(ok);
    }

    // another port is another origin
    o = ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    testrun(o);
    challenge = challenge_of(o);
    o = ov_value_free(o);
    response = registration_response(&a, challenge, "https://example.com:8443",
                                     (reg_opts){0});
    testrun(!ov_webauthn_process_registration_challenge(e.auth, "alice",
                                                        response));
    response = ov_value_free(response);
    challenge = ov_data_pointer_free(challenge);

    /* a challenge created for an rp_id which is no longer one of them when
     * it is answered: refused (and gone), whatever its origin */
    conf = ov_value_json_decode("{\"rp_id\":[\"example.com\",\"b.example\"]}");
    testrun(ov_webauthn_set_relying_party(e.auth, conf));
    conf = ov_value_free(conf);

    o = ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    testrun(o);
    challenge = challenge_of(o);
    o = ov_value_free(o);
    testrun(ov_value_object_get(e.auth->challenges, challenge));

    conf = ov_value_json_decode("{\"rp_id\":\"b.example\"}");
    testrun(ov_webauthn_set_relying_party(e.auth, conf));
    conf = ov_value_free(conf);

    authenticator later = {0};
    testrun(authenticator_create(&later, 0xc1));
    response = registration_response(&later, challenge, ORIGIN, (reg_opts){0});
    testrun(!ov_webauthn_process_registration_challenge(e.auth, "alice",
                                                        response));
    response = ov_value_free(response);
    testrun(NULL == ov_value_object_get(e.auth->challenges, challenge));
    challenge = ov_data_pointer_free(challenge);

    // the same for a login (alice has credentials of a by now)
    conf = ov_value_json_decode("{\"rp_id\":\"example.com\"}");
    testrun(ov_webauthn_set_relying_party(e.auth, conf));
    conf = ov_value_free(conf);
    testrun(do_login(e, "alice", &a, (login_opts){.sign_count = 1}));
    o = ov_webauthn_create_login_challenge(e.auth, "alice", DOMAIN);
    testrun(o);
    challenge = challenge_of(o);
    o = ov_value_free(o);
    testrun(ov_value_object_get(e.auth->challenges, challenge));

    conf = ov_value_json_decode("{\"rp_id\":\"b.example\"}");
    testrun(ov_webauthn_set_relying_party(e.auth, conf));
    conf = ov_value_free(conf);

    response = login_response(&a, challenge, (login_opts){.sign_count = 2});
    testrun(!ov_webauthn_process_login_challenge(e.auth, "alice", response));
    response = ov_value_free(response);
    testrun(NULL == ov_value_object_get(e.auth->challenges, challenge));
    challenge = ov_data_pointer_free(challenge);
    authenticator_clear(&later);

    // absent keys: no restriction any more
    conf = ov_value_json_decode("{}");
    testrun(ov_webauthn_set_relying_party(e.auth, conf));
    conf = ov_value_free(conf);
    testrun(NULL == e.auth->rp_ids);
    testrun(NULL == e.auth->allowed_origins);

    o = ov_webauthn_create_registration_challenge(e.auth, "alice", "other.org");
    testrun(o);
    o = ov_value_free(o);

    authenticator_clear(&a);
    env_free(e);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_challenge_caps(void) {

    env e = env_create((ov_webauthn_config){0});
    testrun(e.auth);

    /* nothing is created for nobody */

    testrun(NULL ==
            ov_webauthn_create_registration_challenge(e.auth, NULL, DOMAIN));
    testrun(NULL ==
            ov_webauthn_create_registration_challenge(e.auth, "", DOMAIN));
    testrun(NULL ==
            ov_webauthn_create_registration_challenge(e.auth, "alice", NULL));
    testrun(NULL ==
            ov_webauthn_create_registration_challenge(e.auth, "alice", ""));
    testrun(NULL == ov_webauthn_create_registration_challenge(
                        e.auth, "alice", "example.com/path"));
    testrun(NULL == ov_webauthn_create_registration_challenge(e.auth, "nobody",
                                                              DOMAIN));

    char long_domain[MAX_DOMAIN_CHARS + 2] = {0};
    memset(long_domain, 'a', MAX_DOMAIN_CHARS + 1);
    testrun(NULL == ov_webauthn_create_registration_challenge(e.auth, "alice",
                                                              long_domain));
    long_domain[MAX_DOMAIN_CHARS] = 0;
    ov_value *longest = ov_webauthn_create_registration_challenge(
        e.auth, "alice", long_domain);
    testrun(longest);
    testrun(0 == strcmp(long_domain, ov_value_get_string(ov_value_pointer_get(
                                         longest, "/rp/id"))));
    char *longest_challenge = challenge_of(longest);
    testrun(ov_value_object_del(e.auth->challenges, longest_challenge));
    longest_challenge = ov_data_pointer_free(longest_challenge);
    longest = ov_value_free(longest);

    testrun(NULL == ov_webauthn_create_login_challenge(e.auth, "", DOMAIN));
    testrun(NULL == ov_webauthn_create_login_challenge(e.auth, "alice", NULL));
    testrun(NULL ==
            ov_webauthn_create_login_challenge(e.auth, "alice", "a b"));
    testrun(NULL ==
            ov_webauthn_create_login_challenge(e.auth, "nobody", DOMAIN));

    testrun(0 == ov_value_object_count(e.auth->challenges));

    /* The open challenges of one user are limited: the oldest one is
     * replaced, the ones of other users are not touched */

    ov_value *bob =
        ov_webauthn_create_registration_challenge(e.auth, "bob", DOMAIN);
    testrun(bob);
    char *bob_challenge = challenge_of(bob);

    char *challenges[MAX_CHALLENGES_PER_USER + 3] = {0};

    for (size_t i = 0; i < MAX_CHALLENGES_PER_USER; i++) {

        ov_value *options =
            ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
        testrun(options);
        challenges[i] = challenge_of(options);
        options = ov_value_free(options);

        /* created within the same microsecond the oldest one would be
         * any of them: one microsecond apart */
        testrun(set_new(ov_value_object_get(e.auth->challenges, challenges[i]),
                        "created_usecs",
                        ov_value_number((double)monotonic_usecs() -
                                        1000.0 * (MAX_CHALLENGES_PER_USER - i))));
    }

    testrun(MAX_CHALLENGES_PER_USER + 1 ==
            ov_value_object_count(e.auth->challenges));

    for (size_t i = 0; i < MAX_CHALLENGES_PER_USER; i++)
        testrun(ov_value_object_get(e.auth->challenges, challenges[i]));

    // one more: the first one is gone
    ov_value *options =
        ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    testrun(options);
    challenges[MAX_CHALLENGES_PER_USER] = challenge_of(options);
    options = ov_value_free(options);

    testrun(MAX_CHALLENGES_PER_USER + 1 ==
            ov_value_object_count(e.auth->challenges));
    testrun(!ov_value_object_get(e.auth->challenges, challenges[0]));
    testrun(ov_value_object_get(e.auth->challenges, challenges[1]));
    testrun(ov_value_object_get(e.auth->challenges,
                                challenges[MAX_CHALLENGES_PER_USER]));
    testrun(ov_value_object_get(e.auth->challenges, bob_challenge));

    /* A challenge without (usable) time of creation is the oldest one */

    testrun(set_new(ov_value_object_get(e.auth->challenges, challenges[5]),
                    "created_usecs", ov_value_string("now")));

    options = ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    testrun(options);
    challenges[MAX_CHALLENGES_PER_USER + 1] = challenge_of(options);
    options = ov_value_free(options);

    testrun(!ov_value_object_get(e.auth->challenges, challenges[5]));
    testrun(ov_value_object_get(e.auth->challenges, challenges[1]));
    testrun(MAX_CHALLENGES_PER_USER + 1 ==
            ov_value_object_count(e.auth->challenges));

    /* An entry without user belongs to nobody: it is not counted, and
     * not the one which is replaced */

    ov_value_object_del(ov_value_object_get(e.auth->challenges, challenges[1]),
                        "user");

    options = ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    testrun(options);
    challenges[MAX_CHALLENGES_PER_USER + 2] = challenge_of(options);
    options = ov_value_free(options);

    // 7 of alice were left, which is one less than the limit
    testrun(MAX_CHALLENGES_PER_USER + 2 ==
            ov_value_object_count(e.auth->challenges));
    testrun(ov_value_object_get(e.auth->challenges, challenges[1]));
    testrun(ov_value_object_get(e.auth->challenges, challenges[2]));

    // the challenge which was replaced is no challenge any more
    authenticator a = {0};
    testrun(authenticator_create(&a, 0xa1));

    ov_value *response =
        registration_response(&a, challenges[0], ORIGIN, (reg_opts){0});
    testrun(!ov_webauthn_process_registration_challenge(e.auth, "alice",
                                                        response));
    response = ov_value_free(response);

    response = registration_response(&a, challenges[2], ORIGIN, (reg_opts){0});
    testrun(ov_webauthn_process_registration_challenge(e.auth, "alice",
                                                       response));
    response = ov_value_free(response);

    for (size_t i = 0; i < MAX_CHALLENGES_PER_USER + 3; i++)
        challenges[i] = ov_data_pointer_free(challenges[i]);

    bob = ov_value_free(bob);
    bob_challenge = ov_data_pointer_free(bob_challenge);
    env_free(e);

    /* All challenges are limited: outdated ones make room, others do
     * not */

    e = env_create((ov_webauthn_config){.max_challenges = 2});
    testrun(e.auth);

    ov_value *first =
        ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    ov_value *second =
        ov_webauthn_create_registration_challenge(e.auth, "bob", DOMAIN);
    testrun(first && second);

    testrun(NULL ==
            ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN));
    testrun(NULL ==
            ov_webauthn_create_registration_challenge(e.auth, "bob", DOMAIN));
    testrun(2 == ov_value_object_count(e.auth->challenges));

    testrun(do_register(e, "alice", &a, (reg_opts){0}) == false);

    char *first_challenge = challenge_of(first);
    char *second_challenge = challenge_of(second);

    // the one of bob is outdated
    testrun(set_new(ov_value_object_get(e.auth->challenges, second_challenge),
                    "created_usecs", ov_value_number(1)));

    ov_value *third =
        ov_webauthn_create_registration_challenge(e.auth, "bob", DOMAIN);
    testrun(third);
    testrun(2 == ov_value_object_count(e.auth->challenges));
    testrun(ov_value_object_get(e.auth->challenges, first_challenge));
    testrun(!ov_value_object_get(e.auth->challenges, second_challenge));

    // with a credential: the same for the challenges of a login
    response = registration_response(&a, first_challenge, ORIGIN, (reg_opts){0});
    testrun(ov_webauthn_process_registration_challenge(e.auth, "alice",
                                                       response));
    response = ov_value_free(response);
    testrun(1 == ov_value_object_count(e.auth->challenges));

    ov_value *login =
        ov_webauthn_create_login_challenge(e.auth, "alice", "Example.Com");
    testrun(login);
    testrun(2 == ov_value_object_count(e.auth->challenges));

    testrun(0 == strcmp("example.com", ov_value_get_string(ov_value_pointer_get(
                                           login, "/rpId"))));
    testrun(0 == strcmp("preferred", ov_value_get_string(ov_value_pointer_get(
                                         login, "/userVerification"))));
    testrun(60000 ==
            ov_value_get_number(ov_value_pointer_get(login, "/timeout")));

    const ov_value *allowed = ov_value_pointer_get(login, "/allowCredentials");
    testrun(1 == ov_value_array_count(allowed));
    testrun(0 == strcmp(a.id_b64,
                        ov_value_get_string(ov_value_object_get(
                            ov_value_array_get(allowed, 0), "id"))));
    testrun(0 == strcmp("public-key",
                        ov_value_get_string(ov_value_object_get(
                            ov_value_array_get(allowed, 0), "type"))));

    char *login_challenge = challenge_of(login);
    const ov_value *entry =
        ov_value_object_get(e.auth->challenges, login_challenge);
    testrun(entry);
    testrun(0 == strcmp(PURPOSE_LOGIN, ov_value_get_string(ov_value_object_get(
                                           entry, "purpose"))));
    testrun(!ov_value_object_get(entry, "user_id"));

    testrun(NULL == ov_webauthn_create_login_challenge(e.auth, "alice", DOMAIN));
    testrun(2 == ov_value_object_count(e.auth->challenges));

    first = ov_value_free(first);
    second = ov_value_free(second);
    third = ov_value_free(third);
    login = ov_value_free(login);
    first_challenge = ov_data_pointer_free(first_challenge);
    second_challenge = ov_data_pointer_free(second_challenge);
    login_challenge = ov_data_pointer_free(login_challenge);

    authenticator_clear(&a);
    env_free(e);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_challenge_timer(void) {

    env e = env_create((ov_webauthn_config){0});
    env other = env_create((ov_webauthn_config){0});
    testrun(e.auth && other.auth);

    /* the timer of something which is no (living) instance */

    ov_webauthn no_instance = {.magic_bytes = OV_WEBAUTHN_MAGIC_BYTES};

    testrun(!drop_outdated_challenges(0, NULL));
    testrun(!drop_outdated_challenges(0, &no_instance));
    testrun(!drop_outdated_challenges(0, &e));

    pthread_mutex_lock(&g_webauthn_lifecycle_lock);
    testrun(webauthn_is_live_locked(e.auth));
    testrun(webauthn_is_live_locked(other.auth));
    testrun(!webauthn_is_live_locked(&no_instance));
    testrun(!webauthn_is_live_locked(NULL));

    // registered once
    webauthn_register_live_locked(e.auth);
    webauthn_register_live_locked(NULL);
    testrun(other.auth == g_live_webauthn);
    testrun(e.auth == other.auth->lifecycle_next);
    testrun(NULL == e.auth->lifecycle_next);

    // nothing happens for one which is not registered
    webauthn_unregister_live_locked(&no_instance);
    testrun(other.auth == g_live_webauthn);
    testrun(e.auth == other.auth->lifecycle_next);
    pthread_mutex_unlock(&g_webauthn_lifecycle_lock);

    /* The timer drops the outdated challenges and nothing else, and is
     * set again */

    ov_value *options[3] = {0};
    char *challenges[3] = {0};

    options[0] =
        ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    options[1] =
        ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    options[2] =
        ov_webauthn_create_registration_challenge(e.auth, "bob", DOMAIN);

    for (size_t i = 0; i < 3; i++) {
        testrun(options[i]);
        challenges[i] = challenge_of(options[i]);
    }

    testrun(set_new(ov_value_object_get(e.auth->challenges, challenges[0]),
                    "created_usecs", ov_value_number(1)));
    ov_value_object_del(ov_value_object_get(e.auth->challenges, challenges[2]),
                        "created_usecs");

    uint32_t timer = e.auth->timer.challenge_drop;
    testrun(OV_TIMER_INVALID != timer);
    testrun(ov_event_loop_timer_unset(e.loop, timer, NULL));

    testrun(drop_outdated_challenges(timer, e.auth));

    testrun(1 == ov_value_object_count(e.auth->challenges));
    testrun(ov_value_object_get(e.auth->challenges, challenges[1]));
    testrun(OV_TIMER_INVALID != e.auth->timer.challenge_drop);
    testrun(0 == e.auth->active_callbacks);

    // the challenges of the other instance are its own
    testrun(0 == ov_value_object_count(other.auth->challenges));

    // nothing outdated: nothing dropped
    timer = e.auth->timer.challenge_drop;
    testrun(ov_event_loop_timer_unset(e.loop, timer, NULL));
    testrun(drop_outdated_challenges(timer, e.auth));
    testrun(1 == ov_value_object_count(e.auth->challenges));

    /* an instance which is about to be freed */

    pthread_mutex_lock(&g_webauthn_lifecycle_lock);
    e.auth->freeing = true;
    pthread_mutex_unlock(&g_webauthn_lifecycle_lock);

    timer = e.auth->timer.challenge_drop;
    testrun(!drop_outdated_challenges(timer, e.auth));
    testrun(timer == e.auth->timer.challenge_drop);
    testrun(1 == ov_value_object_count(e.auth->challenges));

    pthread_mutex_lock(&g_webauthn_lifecycle_lock);
    e.auth->freeing = false;
    pthread_mutex_unlock(&g_webauthn_lifecycle_lock);

    /* freed: the first one which was created is the last one of the
     * living ones */

    ov_webauthn *freed = e.auth;
    e.auth = ov_webauthn_free(e.auth);
    testrun(NULL == e.auth);

    pthread_mutex_lock(&g_webauthn_lifecycle_lock);
    testrun(!webauthn_is_live_locked(freed));
    testrun(webauthn_is_live_locked(other.auth));
    testrun(other.auth == g_live_webauthn);
    testrun(NULL == other.auth->lifecycle_next);
    pthread_mutex_unlock(&g_webauthn_lifecycle_lock);

    testrun(!drop_outdated_challenges(0, freed));

    for (size_t i = 0; i < 3; i++) {
        options[i] = ov_value_free(options[i]);
        challenges[i] = ov_data_pointer_free(challenges[i]);
    }

    env_free(other);
    env_free(e);

    pthread_mutex_lock(&g_webauthn_lifecycle_lock);
    testrun(NULL == g_live_webauthn);
    pthread_mutex_unlock(&g_webauthn_lifecycle_lock);

    /* create: the name of the relying party */

    e = env_create((ov_webauthn_config){.rp_name = ""});
    testrun(e.auth);
    testrun(0 == strcmp(OV_WEBAUTHN_DEFAULT_RP_NAME, e.auth->rp_name));
    testrun(OV_WEBAUTHN_DEFAULT_CHALLENGE_TIMEOUT_USECS ==
            e.auth->config.challenge_timeout_usecs);
    testrun(OV_WEBAUTHN_DEFAULT_MAX_CHALLENGES == e.auth->config.max_challenges);

    // without db, without loop
    testrun(NULL ==
            ov_webauthn_create((ov_webauthn_config){.loop = e.loop}));
    testrun(NULL == ov_webauthn_create((ov_webauthn_config){.db = e.db}));

    // something which is no instance is not freed
    uint16_t no_magic = 0;
    testrun((ov_webauthn *)&no_magic ==
            ov_webauthn_free((ov_webauthn *)&no_magic));

    env_free(e);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* authenticator data with attested credential data of a, the COSE key
 * (and what follows it) as given */
static size_t auth_data_with(const authenticator *a, uint8_t flags,
                             const uint8_t *cose, size_t cose_len,
                             uint8_t *out) {

    size_t n = 0;

    rp_id_hash_of(DOMAIN, out);
    n = 32;
    out[n++] = flags;
    out[n++] = 0;
    out[n++] = 0;
    out[n++] = 0;
    out[n++] = 9;
    memset(out + n, 0xaa, 16);
    n += 16;
    out[n++] = 0;
    out[n++] = sizeof(a->id);
    memcpy(out + n, a->id, sizeof(a->id));
    n += sizeof(a->id);

    if (cose_len) memcpy(out + n, cose, cose_len);
    n += cose_len;

    return n;
}

/*----------------------------------------------------------------------------*/

/* The COSE key of a */
static size_t cose_key_of(const authenticator *a, uint8_t *out) {

    size_t n = 0;

    const uint8_t head[] = {0xa5, 0x01, 0x02, 0x03, 0x26, 0x20, 0x01};
    memcpy(out, head, sizeof(head));
    n += sizeof(head);
    out[n++] = 0x21;
    out[n++] = 0x58;
    out[n++] = 32;
    memcpy(out + n, a->x, 32);
    n += 32;
    out[n++] = 0x22;
    out[n++] = 0x58;
    out[n++] = 32;
    memcpy(out + n, a->y, 32);
    n += 32;

    return n;
}

/*----------------------------------------------------------------------------*/

/* An attestation object of the CBOR items given, each item which is 0 is
 * left out. base64url, owned by the caller */
static char *attestation_of(const uint8_t *fmt, size_t fmt_len,
                            const uint8_t *stmt, size_t stmt_len,
                            const uint8_t *auth, size_t auth_len) {

    uint8_t att[1024] = {0};
    size_t m = 0;

    att[m++] = (uint8_t)(0xa0 + (fmt ? 1 : 0) + (stmt ? 1 : 0) + (auth ? 1 : 0));

    if (fmt) {
        att[m++] = 0x63;
        memcpy(att + m, "fmt", 3);
        m += 3;
        memcpy(att + m, fmt, fmt_len);
        m += fmt_len;
    }

    if (stmt) {
        att[m++] = 0x67;
        memcpy(att + m, "attStmt", 7);
        m += 7;
        memcpy(att + m, stmt, stmt_len);
        m += stmt_len;
    }

    if (auth) {
        att[m++] = 0x68;
        memcpy(att + m, "authData", 8);
        m += 8;
        memcpy(att + m, auth, auth_len);
        m += auth_len;
    }

    return b64url_encode(att, m);
}

/*----------------------------------------------------------------------------*/

/* true if the attestation object of the items is refused, and no ID of a
 * credential is left */
static bool attestation_refused(const uint8_t *fmt, size_t fmt_len,
                                const uint8_t *stmt, size_t stmt_len,
                                const uint8_t *auth, size_t auth_len) {

    char *id = NULL;
    char *att = attestation_of(fmt, fmt_len, stmt, stmt_len, auth, auth_len);
    if (!att) return false;

    ov_value *credential = credential_from_attestation(att, DOMAIN, false, &id);

    bool refused = (NULL == credential) && (NULL == id);

    credential = ov_value_free(credential);
    id = ov_data_pointer_free(id);
    att = ov_data_pointer_free(att);
    return refused;
}

/*----------------------------------------------------------------------------*/

/* a CBOR byte string of the bytes */
static size_t cbor_bytes(const uint8_t *bytes, size_t length, uint8_t *out) {

    size_t n = 0;
    out[n++] = 0x59;
    out[n++] = (uint8_t)(length >> 8);
    out[n++] = (uint8_t)length;
    memcpy(out + n, bytes, length);
    return n + length;
}

/*----------------------------------------------------------------------------*/

static int test_attestation_objects(void) {

    authenticator a = {0};
    testrun(authenticator_create(&a, 0xa1));

    const uint8_t fmt_none[] = {0x64, 'n', 'o', 'n', 'e'};
    const uint8_t stmt_empty[] = {0xa0};

    uint8_t cose[128] = {0};
    size_t cose_len = cose_key_of(&a, cose);
    testrun(77 == cose_len);

    uint8_t auth[512] = {0};
    uint8_t item[600] = {0};

    size_t auth_len = auth_data_with(
        &a, FLAG_USER_PRESENT | FLAG_ATTESTED_DATA, cose, cose_len, auth);
    size_t item_len = cbor_bytes(auth, auth_len, item);

    /* the credential of an attestation object */

    char *id = NULL;
    char *att = attestation_of(fmt_none, sizeof(fmt_none), stmt_empty,
                               sizeof(stmt_empty), item, item_len);
    testrun(att);

    ov_value *credential = credential_from_attestation(att, DOMAIN, false, &id);
    testrun(credential);
    testrun(id);
    testrun(0 == strcmp(id, a.id_b64));

    testrun(5 == ov_value_object_count(credential));
    testrun(9 == ov_value_get_number(
                     ov_value_object_get(credential, "sign_count")));
    testrun(0 == strcmp(a.id_b64, ov_value_get_string(ov_value_object_get(
                                      credential, "credential_id"))));

    uint8_t rp_hash[32] = {0};
    rp_id_hash_of(DOMAIN, rp_hash);
    char *rp_b64 = b64url_encode(rp_hash, 32);
    testrun(0 == strcmp(rp_b64, ov_value_get_string(ov_value_object_get(
                                    credential, "rp_id_hash"))));
    rp_b64 = ov_data_pointer_free(rp_b64);

    uint8_t aaguid[16] = {0};
    memset(aaguid, 0xaa, sizeof(aaguid));
    char *aaguid_b64 = b64url_encode(aaguid, 16);
    testrun(0 == strcmp(aaguid_b64, ov_value_get_string(ov_value_object_get(
                                        credential, "aaguid"))));
    aaguid_b64 = ov_data_pointer_free(aaguid_b64);

    // the key which is stored is the key of the authenticator
    EVP_PKEY *pkey = stored_key(credential);
    testrun(pkey);
    testrun(1 == EVP_PKEY_eq(pkey, a.key));
    EVP_PKEY_free(pkey);

    credential = ov_value_free(credential);
    id = ov_data_pointer_free(id);

    // for some other relying party it is none
    testrun(NULL == credential_from_attestation(att, "other.example", false, &id));
    testrun(NULL == id);

    att = ov_data_pointer_free(att);

    /* no attestation object at all */

    testrun(NULL == credential_from_attestation(NULL, DOMAIN, false, &id));
    testrun(NULL == credential_from_attestation("", DOMAIN, false, &id));
    testrun(NULL == credential_from_attestation("!!!!", DOMAIN, false, &id));
    testrun(NULL == credential_from_attestation("AA", DOMAIN, false, &id));
    testrun(NULL == id);

    // CBOR, but no map
    const uint8_t no_maps[][2] = {{0x80, 0x00}, {0x01, 0x00}, {0x60, 0x00},
                                  {0xf6, 0x00}, {0xff, 0x00}};

    for (size_t i = 0; i < sizeof(no_maps) / sizeof(no_maps[0]); i++) {

        char *b64 = b64url_encode(no_maps[i], 1);
        testrun(b64);
        testrun(NULL == credential_from_attestation(b64, DOMAIN, false, &id));
        testrun(NULL == id);
        b64 = ov_data_pointer_free(b64);
    }

    /* members which are missing */

    testrun(attestation_refused(NULL, 0, stmt_empty, sizeof(stmt_empty), item,
                                item_len));
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), NULL, 0, item,
                                item_len));
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                sizeof(stmt_empty), NULL, 0));
    testrun(attestation_refused(NULL, 0, NULL, 0, NULL, 0));

    /* fmt: the string "none" */

    const uint8_t fmt_int[] = {0x04};
    const uint8_t fmt_bytes[] = {0x44, 'n', 'o', 'n', 'e'};
    const uint8_t fmt_upper[] = {0x64, 'N', 'O', 'N', 'E'};
    const uint8_t fmt_short[] = {0x63, 'n', 'o', 'n'};
    const uint8_t fmt_packed[] = {0x66, 'p', 'a', 'c', 'k', 'e', 'd'};
    const uint8_t fmt_zero[] = {0x65, 'n', 'o', 'n', 'e', 0x00};

    testrun(attestation_refused(fmt_int, sizeof(fmt_int), stmt_empty,
                                sizeof(stmt_empty), item, item_len));
    testrun(attestation_refused(fmt_bytes, sizeof(fmt_bytes), stmt_empty,
                                sizeof(stmt_empty), item, item_len));
    testrun(attestation_refused(fmt_upper, sizeof(fmt_upper), stmt_empty,
                                sizeof(stmt_empty), item, item_len));
    testrun(attestation_refused(fmt_short, sizeof(fmt_short), stmt_empty,
                                sizeof(stmt_empty), item, item_len));
    testrun(attestation_refused(fmt_packed, sizeof(fmt_packed), stmt_empty,
                                sizeof(stmt_empty), item, item_len));
    testrun(attestation_refused(fmt_zero, sizeof(fmt_zero), stmt_empty,
                                sizeof(stmt_empty), item, item_len));

    /* attStmt: an empty map */

    const uint8_t stmt_array[] = {0x80};
    const uint8_t stmt_int[] = {0x00};
    const uint8_t stmt_member[] = {0xa1, 0x63, 's', 'i', 'g', 0x41, 0x00};

    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_array,
                                sizeof(stmt_array), item, item_len));
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_int,
                                sizeof(stmt_int), item, item_len));
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_member,
                                sizeof(stmt_member), item, item_len));

    /* authData: a byte string */

    const uint8_t auth_text[] = {0x64, 'd', 'a', 't', 'a'};
    const uint8_t auth_int[] = {0x18, 0x40};
    const uint8_t auth_map[] = {0xa0};
    const uint8_t auth_empty[] = {0x40};

    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                sizeof(stmt_empty), auth_text,
                                sizeof(auth_text)));
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                sizeof(stmt_empty), auth_int, sizeof(auth_int)));
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                sizeof(stmt_empty), auth_map, sizeof(auth_map)));
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                sizeof(stmt_empty), auth_empty,
                                sizeof(auth_empty)));

    /* flags of the authenticator data */

    uint8_t flags[] = {FLAG_ATTESTED_DATA, FLAG_USER_PRESENT, 0,
                       FLAG_ATTESTED_DATA | FLAG_EXTENSIONS};

    for (size_t i = 0; i < sizeof(flags); i++) {

        auth_len = auth_data_with(&a, flags[i], cose, cose_len, auth);
        item_len = cbor_bytes(auth, auth_len, item);
        testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                    sizeof(stmt_empty), item, item_len));
    }

    /* the COSE key */

    const uint8_t attested = FLAG_USER_PRESENT | FLAG_ATTESTED_DATA;

    // nothing, no CBOR, CBOR which is no key
    const uint8_t cose_break[] = {0xff};
    const uint8_t cose_array[] = {0x80};
    const uint8_t cose_empty[] = {0xa0};
    const uint8_t cose_text[] = {0x63, 'k', 'e', 'y'};

    auth_len = auth_data_with(&a, attested, NULL, 0, auth);
    item_len = cbor_bytes(auth, auth_len, item);
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                sizeof(stmt_empty), item, item_len));

    auth_len = auth_data_with(&a, attested, cose_break, 1, auth);
    item_len = cbor_bytes(auth, auth_len, item);
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                sizeof(stmt_empty), item, item_len));

    auth_len = auth_data_with(&a, attested, cose_array, 1, auth);
    item_len = cbor_bytes(auth, auth_len, item);
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                sizeof(stmt_empty), item, item_len));

    auth_len = auth_data_with(&a, attested, cose_empty, 1, auth);
    item_len = cbor_bytes(auth, auth_len, item);
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                sizeof(stmt_empty), item, item_len));

    auth_len = auth_data_with(&a, attested, cose_text, 4, auth);
    item_len = cbor_bytes(auth, auth_len, item);
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                sizeof(stmt_empty), item, item_len));

    // a key which ends before its end
    for (size_t cut = 1; cut < cose_len; cut += 7) {

        auth_len = auth_data_with(&a, attested, cose, cut, auth);
        item_len = cbor_bytes(auth, auth_len, item);
        testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                    sizeof(stmt_empty), item, item_len));
    }

    // some other algorithm (-8), key type (1), curve (2)
    uint8_t changed[128] = {0};

    memcpy(changed, cose, cose_len);
    changed[4] = 0x27;
    auth_len = auth_data_with(&a, attested, changed, cose_len, auth);
    item_len = cbor_bytes(auth, auth_len, item);
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                sizeof(stmt_empty), item, item_len));

    memcpy(changed, cose, cose_len);
    changed[2] = 0x01;
    auth_len = auth_data_with(&a, attested, changed, cose_len, auth);
    item_len = cbor_bytes(auth, auth_len, item);
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                sizeof(stmt_empty), item, item_len));

    memcpy(changed, cose, cose_len);
    changed[6] = 0x02;
    auth_len = auth_data_with(&a, attested, changed, cose_len, auth);
    item_len = cbor_bytes(auth, auth_len, item);
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                sizeof(stmt_empty), item, item_len));

    // one bit of a coordinate: no point of the curve
    memcpy(changed, cose, cose_len);
    changed[cose_len - 1] ^= 0x01;
    auth_len = auth_data_with(&a, attested, changed, cose_len, auth);
    item_len = cbor_bytes(auth, auth_len, item);
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                sizeof(stmt_empty), item, item_len));

    // something behind the key
    memcpy(changed, cose, cose_len);
    changed[cose_len] = 0x00;
    auth_len = auth_data_with(&a, attested, changed, cose_len + 1, auth);
    item_len = cbor_bytes(auth, auth_len, item);
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                sizeof(stmt_empty), item, item_len));

    /* extensions behind the key: one map, and nothing else */

    const uint8_t with_ed = attested | FLAG_EXTENSIONS;

    // {"a": 1}
    const uint8_t ext[] = {0xa1, 0x61, 'a', 0x01};

    memcpy(changed, cose, cose_len);
    memcpy(changed + cose_len, ext, sizeof(ext));

    auth_len =
        auth_data_with(&a, with_ed, changed, cose_len + sizeof(ext), auth);
    item_len = cbor_bytes(auth, auth_len, item);

    att = attestation_of(fmt_none, sizeof(fmt_none), stmt_empty,
                         sizeof(stmt_empty), item, item_len);
    credential = credential_from_attestation(att, DOMAIN, false, &id);
    testrun(credential);
    testrun(id && (0 == strcmp(id, a.id_b64)));
    credential = ov_value_free(credential);
    id = ov_data_pointer_free(id);
    att = ov_data_pointer_free(att);

    // the map, and one more byte
    changed[cose_len + sizeof(ext)] = 0x00;
    auth_len =
        auth_data_with(&a, with_ed, changed, cose_len + sizeof(ext) + 1, auth);
    item_len = cbor_bytes(auth, auth_len, item);
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                sizeof(stmt_empty), item, item_len));

    // a map which ends before its end
    auth_len =
        auth_data_with(&a, with_ed, changed, cose_len + sizeof(ext) - 1, auth);
    item_len = cbor_bytes(auth, auth_len, item);
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                sizeof(stmt_empty), item, item_len));

    // an array
    changed[cose_len] = 0x80;
    auth_len = auth_data_with(&a, with_ed, changed, cose_len + 1, auth);
    item_len = cbor_bytes(auth, auth_len, item);
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                sizeof(stmt_empty), item, item_len));

    // announced, but the key is the end
    auth_len = auth_data_with(&a, with_ed, cose, cose_len, auth);
    item_len = cbor_bytes(auth, auth_len, item);
    testrun(attestation_refused(fmt_none, sizeof(fmt_none), stmt_empty,
                                sizeof(stmt_empty), item, item_len));

    /* Trailing bytes appended after the outer attestation CBOR map must be
     * rejected (consumed == attestation_length). */
    auth_len = auth_data_with(&a, attested, cose, cose_len, auth);
    item_len = cbor_bytes(auth, auth_len, item);
    att = attestation_of(fmt_none, sizeof(fmt_none), stmt_empty,
                         sizeof(stmt_empty), item, item_len);
    testrun(att);
    {
        size_t raw_len = 0;
        uint8_t *raw = b64url_decode(att, &raw_len);
        testrun(raw && raw_len > 0);
        uint8_t *with_trailing = calloc(1, raw_len + 2);
        testrun(with_trailing);
        memcpy(with_trailing, raw, raw_len);
        with_trailing[raw_len] = 0x00;
        char *att_trailing = b64url_encode(with_trailing, raw_len + 1);
        testrun(att_trailing);
        char *trail_id = NULL;
        testrun(NULL ==
                credential_from_attestation(att_trailing, DOMAIN, false,
                                            &trail_id));
        testrun(NULL == trail_id);
        free(att_trailing);
        free(with_trailing);
        free(raw);
    }
    att = ov_data_pointer_free(att);

    authenticator_clear(&a);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool register_ex(env e, const char *user, const authenticator *a,
                        bool first) {

    ov_value *options =
        ov_webauthn_create_registration_challenge(e.auth, user, DOMAIN);
    if (!options) return false;

    char *challenge = challenge_of(options);
    ov_value *response =
        registration_response(a, challenge, ORIGIN, (reg_opts){0});

    bool result = ov_webauthn_process_registration_challenge_ex(
        e.auth, user, response, first);

    options = ov_value_free(options);
    response = ov_value_free(response);
    challenge = ov_data_pointer_free(challenge);
    return result;
}

/*----------------------------------------------------------------------------*/

/* An admin allows the first registration of user (OV_WEBAUTHN_KEY_ENROL) */
static bool allow_enrol(env e, const char *user) {

    ov_value *yes = ov_value_true();
    bool ok = ov_vocs_db_update_entity_key(e.db, OV_VOCS_DB_USER, user,
                                           OV_WEBAUTHN_KEY_ENROL, yes);
    ov_value_free(yes);
    return ok;
}

/*----------------------------------------------------------------------------*/

static int test_registration_limits(void) {

    env e = env_create((ov_webauthn_config){0});
    testrun(e.auth);

    authenticator a = {0};
    authenticator b = {0};
    authenticator c = {0};
    testrun(authenticator_create(&a, 0xa1));
    testrun(authenticator_create(&b, 0xb2));
    testrun(authenticator_create(&c, 0xc3));

    /* The first enrolment needs no login: it is the first one only, and
     * one an admin allowed. Allowed once. */

    testrun(!ov_webauthn_user_may_enrol(NULL, "alice"));
    testrun(!ov_webauthn_user_may_enrol(e.auth, NULL));
    testrun(!ov_webauthn_user_may_enrol(e.auth, "alice"));
    testrun(!register_ex(e, "alice", &a, true));
    testrun(!ov_webauthn_user_has_credentials(e.auth, "alice"));

    testrun(allow_enrol(e, "alice"));
    testrun(ov_webauthn_user_may_enrol(e.auth, "alice"));
    testrun(register_ex(e, "alice", &a, true));
    testrun(ov_webauthn_user_has_credentials(e.auth, "alice"));
    testrun(!ov_webauthn_user_may_enrol(e.auth, "alice"));
    testrun(allow_enrol(e, "alice"));

    testrun(!register_ex(e, "alice", &b, true));
    testrun(!register_ex(e, "alice", &a, true));

    ov_value *userdata = ov_vocs_db_get_user_data(e.db, "alice");
    testrun(1 == ov_value_object_count(ov_value_object_get(userdata, KEY_AUTH)));
    userdata = ov_value_free(userdata);

    // bob has none
    testrun(allow_enrol(e, "bob"));
    testrun(register_ex(e, "bob", &b, true));

    // the credential of bob is none of alice
    testrun(!register_ex(e, "alice", &b, false));

    // one more, once logged in
    testrun(register_ex(e, "alice", &c, false));

    userdata = ov_vocs_db_get_user_data(e.db, "alice");
    testrun(2 == ov_value_object_count(ov_value_object_get(userdata, KEY_AUTH)));
    userdata = ov_value_free(userdata);

    // each one is a credential to log in with, and none to register again
    ov_value *options =
        ov_webauthn_create_login_challenge(e.auth, "alice", DOMAIN);
    testrun(options);
    testrun(2 == ov_value_array_count(
                     ov_value_pointer_get(options, "/allowCredentials")));
    options = ov_value_free(options);

    options = ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    testrun(options);
    testrun(2 == ov_value_array_count(
                     ov_value_pointer_get(options, "/excludeCredentials")));
    options = ov_value_free(options);

    testrun(do_login(e, "alice", &a, (login_opts){.sign_count = 1}));
    testrun(do_login(e, "alice", &c, (login_opts){.sign_count = 1}));
    testrun(!do_login(e, "alice", &b, (login_opts){.sign_count = 1}));

    // a credential of alice is none of bob
    testrun(do_login(e, "bob", &b, (login_opts){.sign_count = 1}));
    testrun(!do_login(e, "bob", &a, (login_opts){.sign_count = 1}));

    /* A response without attestation object */

    options = ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    testrun(options);
    char *challenge = challenge_of(options);
    ov_value *response =
        registration_response(&a, challenge, ORIGIN, (reg_opts){0});
    ov_value_object_del(ov_value_object_get(response, "response"),
                        "attestationObject");
    testrun(!ov_webauthn_process_registration_challenge(e.auth, "alice",
                                                        response));
    options = ov_value_free(options);
    response = ov_value_free(response);
    challenge = ov_data_pointer_free(challenge);

    env_free(e);

    /* The handle of the user comes with the challenge of the first
     * registration: without it nothing is stored */

    e = env_create((ov_webauthn_config){0});
    testrun(e.auth);

    options = ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
    testrun(options);
    challenge = challenge_of(options);

    ov_value_object_del(ov_value_object_get(e.auth->challenges, challenge),
                        "user_id");

    response = registration_response(&a, challenge, ORIGIN, (reg_opts){0});
    testrun(!ov_webauthn_process_registration_challenge(e.auth, "alice",
                                                        response));
    testrun(!ov_webauthn_user_has_credentials(e.auth, "alice"));

    userdata = ov_vocs_db_get_user_data(e.db, "alice");
    testrun(!ov_value_object_get(userdata, KEY_USER_ID));
    userdata = ov_value_free(userdata);

    options = ov_value_free(options);
    response = ov_value_free(response);
    challenge = ov_data_pointer_free(challenge);

    /* The credentials of one user are limited */

    authenticator many = a;

    for (size_t i = 0; i < MAX_CREDENTIALS_PER_USER; i++) {

        memset(many.id, 0, sizeof(many.id));
        many.id[0] = (uint8_t)(i + 1);
        many.id_b64 = b64url_encode(many.id, sizeof(many.id));
        testrun(many.id_b64);

        testrun(do_register(e, "alice", &many, (reg_opts){0}));

        many.id_b64 = ov_data_pointer_free(many.id_b64);
    }

    userdata = ov_vocs_db_get_user_data(e.db, "alice");
    testrun(MAX_CREDENTIALS_PER_USER ==
            ov_value_object_count(ov_value_object_get(userdata, KEY_AUTH)));
    userdata = ov_value_free(userdata);

    memset(many.id, 0xee, sizeof(many.id));
    many.id_b64 = b64url_encode(many.id, sizeof(many.id));
    testrun(many.id_b64);

    testrun(!do_register(e, "alice", &many, (reg_opts){0}));

    userdata = ov_vocs_db_get_user_data(e.db, "alice");
    testrun(MAX_CREDENTIALS_PER_USER ==
            ov_value_object_count(ov_value_object_get(userdata, KEY_AUTH)));
    testrun(!ov_value_pointer_get(userdata, "/auth/7u7u7u7u7u7u7u7u7u7u7g"));
    userdata = ov_value_free(userdata);

    // which is no limit of some other user
    testrun(do_register(e, "bob", &many, (reg_opts){0}));

    // all of them are offered for a login
    options = ov_webauthn_create_login_challenge(e.auth, "alice", DOMAIN);
    testrun(options);
    testrun(MAX_CREDENTIALS_PER_USER ==
            ov_value_array_count(
                ov_value_pointer_get(options, "/allowCredentials")));
    options = ov_value_free(options);

    many.id_b64 = ov_data_pointer_free(many.id_b64);

    authenticator_clear(&a);
    authenticator_clear(&b);
    authenticator_clear(&c);
    env_free(e);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      SAVES WHICH FAIL, TIMERS WHICH ARE NOT SET
 *
 *      ------------------------------------------------------------------------
 */

static void nap_usecs(long usecs) {

    struct timespec ts = {.tv_sec = 0, .tv_nsec = usecs * 1000L};
    nanosleep(&ts, NULL);
}

/*----------------------------------------------------------------------------*/

/* A persistance of the DB of an env, whose root may be blocked by a file:
 * nothing is saved then */
typedef struct {

    char tmp[PATH_MAX];
    char root[PATH_MAX];
    ov_vocs_db_persistance *persistance;

} store;

static bool store_create(env e, store *s) {

    *s = (store){0};

    snprintf(s->tmp, sizeof(s->tmp), "/tmp/ov_webauthn_test.XXXXXX");
    if (!mkdtemp(s->tmp)) return false;

    if ((int)sizeof(s->root) <=
        snprintf(s->root, sizeof(s->root), "%s/root", s->tmp))
        return false;

    ov_vocs_db_persistance_config config = {.loop = e.loop, .db = e.db};
    config.timeout.thread_lock_usec = 5 * 1000 * 1000;
    strncpy(config.path, s->root, PATH_MAX - 1);

    s->persistance = ov_vocs_db_persistance_create(config);
    return NULL != s->persistance;
}

static bool store_block(store *s) {

    struct stat st = {0};

    if ((0 == stat(s->root, &st)) && !ov_dir_tree_remove(s->root)) return false;

    int fd = open(s->root, O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (-1 == fd) return false;
    close(fd);
    return true;
}

static bool store_unblock(store *s) { return 0 == unlink(s->root); }

static bool store_has_state(const store *s) {

    char path[PATH_MAX] = {0};
    struct stat st = {0};

    if ((int)sizeof(path) <=
        snprintf(path, sizeof(path), "%s/state.json", s->root))
        return false;

    return (0 == stat(path, &st)) && S_ISREG(st.st_mode) && (0 < st.st_size);
}

static bool store_free(store *s) {

    s->persistance = ov_vocs_db_persistance_free(s->persistance);
    return (NULL == s->persistance) && ov_dir_tree_remove(s->tmp);
}

/*----------------------------------------------------------------------------*/

/* The stored credential of a, a copy (0 if there is none) */
static ov_value *stored_credential(env e, const char *user,
                                   const authenticator *a) {

    char path[256] = {0};
    snprintf(path, sizeof(path), "/auth/%s", a->id_b64);

    ov_value *out = NULL;
    ov_value *userdata = ov_vocs_db_get_user_data(e.db, user);
    const ov_value *credential = ov_value_pointer_get(userdata, path);
    if (credential) ov_value_copy((void **)&out, credential);
    userdata = ov_value_free(userdata);
    return out;
}

static bool stored_has(env e, const char *user, const authenticator *a) {

    ov_value *credential = stored_credential(e, user, a);
    bool result = ov_value_is_object(credential);
    credential = ov_value_free(credential);
    return result;
}

/*----------------------------------------------------------------------------*/

static int test_remove_credentials(void) {

    env e = env_create((ov_webauthn_config){0});
    testrun(e.auth);

    authenticator a1 = {0};
    authenticator a2 = {0};
    authenticator a3 = {0};
    testrun(authenticator_create(&a1, 0x61));
    testrun(authenticator_create(&a2, 0x62));
    testrun(authenticator_create(&a3, 0x63));

    testrun(!ov_webauthn_remove_credentials(NULL, "alice"));
    testrun(!ov_webauthn_remove_credentials(e.auth, NULL));
    testrun(!ov_webauthn_remove_credentials(e.auth, ""));
    testrun(!ov_webauthn_remove_credentials(e.auth, "unknown"));

    // none yet (and the first one is allowed then)
    testrun(!ov_webauthn_user_may_enrol(e.auth, "alice"));
    testrun(ov_webauthn_remove_credentials(e.auth, "alice"));
    testrun(ov_webauthn_user_may_enrol(e.auth, "alice"));
    testrun(ov_vocs_db_delete_entity_key(e.db, OV_VOCS_DB_USER, "alice",
                                         OV_WEBAUTHN_KEY_ENROL));

    testrun(do_register(e, "alice", &a1, (reg_opts){0}));
    testrun(do_register(e, "alice", &a2, (reg_opts){0}));
    testrun(do_register(e, "bob", &a3, (reg_opts){0}));

    // other data of the user is kept
    ov_value *userdata = ov_vocs_db_get_user_data(e.db, "alice");
    testrun(ov_value_object_set(userdata, "other", ov_value_number(1)));
    testrun(ov_vocs_db_set_user_data(e.db, "alice", userdata));
    userdata = ov_value_free(userdata);

    // not saved: all as before
    store s = {0};
    testrun(store_create(e, &s));
    testrun(store_block(&s));
    testrun(ov_vocs_db_set_persistance(e.db, s.persistance));
    testrun(!ov_webauthn_remove_credentials(e.auth, "alice"));
    testrun(stored_has(e, "alice", &a1));
    testrun(stored_has(e, "alice", &a2));
    testrun(!ov_webauthn_user_may_enrol(e.auth, "alice"));

    testrun(store_unblock(&s));
    testrun(ov_webauthn_remove_credentials(e.auth, "alice"));
    testrun(store_has_state(&s));
    testrun(!ov_webauthn_user_has_credentials(e.auth, "alice"));
    testrun(ov_webauthn_user_may_enrol(e.auth, "alice"));
    testrun(!do_login(e, "alice", &a1, (login_opts){.sign_count = 5}));

    userdata = ov_vocs_db_get_user_data(e.db, "alice");
    testrun(1 == ov_value_get_number(ov_value_object_get(userdata, "other")));
    userdata = ov_value_free(userdata);

    // of this user only
    testrun(do_login(e, "bob", &a3, (login_opts){.sign_count = 5}));

    // a new one, as the first
    testrun(do_register(e, "alice", &a2, (reg_opts){0}));
    testrun(do_login(e, "alice", &a2, (login_opts){.sign_count = 5}));

    authenticator_clear(&a1);
    authenticator_clear(&a2);
    authenticator_clear(&a3);

    testrun(ov_vocs_db_set_persistance(e.db, NULL));
    testrun(store_free(&s));
    env_free(e);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_save_fails(void) {

    env e = env_create((ov_webauthn_config){0});
    testrun(e.auth);

    store s = {0};
    testrun(store_create(e, &s));

    authenticator a1 = {0};
    authenticator a2 = {0};
    authenticator a3 = {0};
    testrun(authenticator_create(&a1, 0x51));
    testrun(authenticator_create(&a2, 0x52));
    testrun(authenticator_create(&a3, 0x53));

    // (without persistance there is nothing to save)
    testrun(do_register(e, "alice", &a1, (reg_opts){0}));
    testrun(stored_has(e, "alice", &a1));

    testrun(store_block(&s));
    testrun(ov_vocs_db_set_persistance(e.db, s.persistance));
    testrun(!ov_vocs_db_save_state(e.db));

    /* A credential which cannot be saved is not registered: neither a
     * further one ... */

    testrun(!do_register(e, "alice", &a2, (reg_opts){0}));
    testrun(!stored_has(e, "alice", &a2));
    testrun(stored_has(e, "alice", &a1));
    testrun(ov_webauthn_user_has_credentials(e.auth, "alice"));

    // ... nor the first one of a user
    testrun(!do_register(e, "bob", &a3, (reg_opts){0}));
    testrun(!stored_has(e, "bob", &a3));
    testrun(!ov_webauthn_user_has_credentials(e.auth, "bob"));
    testrun(NULL == ov_webauthn_create_login_challenge(e.auth, "bob", DOMAIN));

    // ... and a first one which an admin allowed keeps the allowance
    authenticator a4 = {0};
    testrun(authenticator_create(&a4, 0x54));
    testrun(ov_vocs_db_create_entity(e.db, OV_VOCS_DB_USER, "carol",
                                     OV_VOCS_DB_SCOPE_DOMAIN, DOMAIN));
    testrun(allow_enrol(e, "carol"));
    testrun(ov_webauthn_user_may_enrol(e.auth, "carol"));
    testrun(!register_ex(e, "carol", &a4, true));
    testrun(!ov_webauthn_user_has_credentials(e.auth, "carol"));
    testrun(ov_webauthn_user_may_enrol(e.auth, "carol"));

    /* A counter which cannot be saved is not counted, and the login
     * fails */

    testrun(0 == stored_sign_count(e, "alice", &a1));
    testrun(!do_login(e, "alice", &a1, (login_opts){.sign_count = 5}));
    testrun(0 == stored_sign_count(e, "alice", &a1));
    testrun(!do_login(e, "alice", &a1, (login_opts){.sign_count = 6}));
    testrun(0 == stored_sign_count(e, "alice", &a1));

    // a login which does not count has nothing to save
    testrun(do_login(e, "alice", &a1, (login_opts){.sign_count = 0}));
    testrun(!store_has_state(&s));

    /* Once the state is saved again all of it works, with the values
     * refused before */

    testrun(store_unblock(&s));

    testrun(do_login(e, "alice", &a1, (login_opts){.sign_count = 5}));
    testrun(5 == stored_sign_count(e, "alice", &a1));
    testrun(store_has_state(&s));

    testrun(do_register(e, "alice", &a2, (reg_opts){0}));
    testrun(stored_has(e, "alice", &a2));
    testrun(do_register(e, "bob", &a3, (reg_opts){0}));
    testrun(ov_webauthn_user_has_credentials(e.auth, "bob"));
    testrun(register_ex(e, "carol", &a4, true));
    testrun(!ov_webauthn_user_may_enrol(e.auth, "carol"));
    authenticator_clear(&a4);
    testrun(do_login(e, "bob", &a3, (login_opts){.sign_count = 1}));
    testrun(1 == stored_sign_count(e, "bob", &a3));

    // ... and blocked again
    testrun(store_block(&s));
    testrun(!do_login(e, "bob", &a3, (login_opts){.sign_count = 2}));
    testrun(1 == stored_sign_count(e, "bob", &a3));
    testrun(!do_login(e, "alice", &a1, (login_opts){.sign_count = 9}));
    testrun(5 == stored_sign_count(e, "alice", &a1));

    authenticator_clear(&a1);
    authenticator_clear(&a2);
    authenticator_clear(&a3);

    ov_webauthn_free(e.auth);
    e.auth = NULL;
    testrun(store_free(&s));
    env_free(e);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef enum {

    MEDDLE_COUNTER_OTHER,   // the counter is set to 99
    MEDDLE_COUNTER_STRING,  // the counter becomes a string
    MEDDLE_CREDENTIAL_GONE, // the credential is deleted
    MEDDLE_AUTH_GONE,       // all credentials are deleted (a registration)

} meddle_mode;

/* Another thread, which holds the save of the DB back until what the
 * login (or registration) of the test changed is in the DB, and changes it
 * again: the save fails afterwards, and what is rolled back was changed by
 * someone else meanwhile */
typedef struct {

    env e;
    store *s;
    const char *user;
    const authenticator *a;
    meddle_mode mode;
    double count; // counter the login sets

    atomic_bool ready;
    bool locked;
    bool seen;
    bool changed;

} meddler;

static void *meddle(void *arg) {

    meddler *m = arg;

    char credential[256] = {0};
    snprintf(credential, sizeof(credential), "/auth/%s", m->a->id_b64);

    m->locked = ov_thread_lock_lock(&m->s->persistance->lock);
    atomic_store(&m->ready, true);

    if (!m->locked) return NULL;

    // at most 3 seconds
    for (size_t i = 0; (i < 15000) && !m->seen; i++) {

        if (MEDDLE_AUTH_GONE == m->mode) {
            m->seen = stored_has(m->e, m->user, m->a);
        } else {
            m->seen = (m->count == stored_sign_count(m->e, m->user, m->a));
        }

        if (!m->seen) nap_usecs(200);
    }

    if (m->seen) {

        switch (m->mode) {

            case MEDDLE_COUNTER_OTHER:
                m->changed = stored_change(m->e, m->user, credential,
                                           "sign_count", ov_value_number(99));
                break;

            case MEDDLE_COUNTER_STRING:
                m->changed = stored_change(m->e, m->user, credential,
                                           "sign_count", ov_value_string("x"));
                break;

            case MEDDLE_CREDENTIAL_GONE:
                m->changed =
                    stored_change(m->e, m->user, "/auth", m->a->id_b64, 0);
                break;

            case MEDDLE_AUTH_GONE: {
                ov_value *userdata = ov_vocs_db_get_user_data(m->e.db, m->user);
                ov_value_object_del(userdata, KEY_AUTH);
                m->changed =
                    ov_vocs_db_set_user_data(m->e.db, m->user, userdata);
                userdata = ov_value_free(userdata);
            } break;
        }
    }

    ov_thread_lock_unlock(&m->s->persistance->lock);
    return NULL;
}

/* Runs a login with counter count (or a registration, for MEDDLE_AUTH_GONE)
 * of a while the meddler holds the save back. Returns its result, *meddled
 * is whether the meddler did what it is for. */
static bool do_meddled(env e, store *s, const char *user,
                       const authenticator *a, meddle_mode mode,
                       uint32_t count, bool *meddled) {

    meddler m = {.e = e, .s = s, .user = user, .a = a, .mode = mode,
                 .count = count};
    atomic_init(&m.ready, false);

    pthread_t thread;
    *meddled = false;

    if (0 != pthread_create(&thread, NULL, meddle, &m)) return false;

    while (!atomic_load(&m.ready)) nap_usecs(100);

    bool result = false;

    if (MEDDLE_AUTH_GONE == mode) {
        result = do_register(e, user, a, (reg_opts){0});
    } else {
        result = do_login(e, user, a, (login_opts){.sign_count = count});
    }

    pthread_join(thread, NULL);

    *meddled = m.locked && m.seen && m.changed;
    return result;
}

/*----------------------------------------------------------------------------*/

/* A snapshot holds the persistance and waits for the DB (auth_eject) */
typedef struct {

    env e;
    store *s;
    const authenticator *a;

    atomic_bool ready;
    bool locked;
    bool seen;
    uint64_t waited_usecs; // for the DB, with the persistance held

} snapshot;

static void *snapshot_run(void *arg) {

    snapshot *snap = arg;

    snap->locked = ov_thread_lock_lock(&snap->s->persistance->lock);
    atomic_store(&snap->ready, true);
    if (!snap->locked) return NULL;

    uint64_t start = ov_time_get_current_time_usecs();

    // at most 3 seconds
    for (size_t i = 0; (i < 15000) && !snap->seen; i++) {
        snap->seen = stored_has(snap->e, "dave", snap->a);
        if (!snap->seen) nap_usecs(200);
    }

    snap->waited_usecs = ov_time_get_current_time_usecs() - start;
    ov_thread_lock_unlock(&snap->s->persistance->lock);
    return NULL;
}

/* The first enrolment does not save with the DB locked: a snapshot, which
 * holds the persistance and waits for the DB, would wait for it, and it for
 * the snapshot (until the timeout of the persistance, 5 seconds here) */
static int test_first_enrolment_lock_order(void) {

    env e = env_create((ov_webauthn_config){0});
    testrun(e.auth);

    store s = {0};
    testrun(store_create(e, &s));
    testrun(ov_vocs_db_set_persistance(e.db, s.persistance));

    authenticator a = {0};
    testrun(authenticator_create(&a, 0x71));
    testrun(ov_vocs_db_create_entity(e.db, OV_VOCS_DB_USER, "dave",
                                     OV_VOCS_DB_SCOPE_DOMAIN, DOMAIN));
    testrun(allow_enrol(e, "dave"));

    snapshot snap = {.e = e, .s = &s, .a = &a};
    atomic_init(&snap.ready, false);

    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, snapshot_run, &snap));
    while (!atomic_load(&snap.ready)) nap_usecs(100);

    bool registered = register_ex(e, "dave", &a, true);
    testrun(0 == pthread_join(thread, NULL));

    testrun(snap.locked);
    testrun(snap.seen);
    testrun(snap.waited_usecs < 2 * 1000 * 1000);
    testrun(registered);
    testrun(stored_has(e, "dave", &a));
    testrun(!ov_webauthn_user_may_enrol(e.auth, "dave"));
    testrun(store_has_state(&s));

    authenticator_clear(&a);
    testrun(ov_vocs_db_set_persistance(e.db, NULL));
    testrun(store_free(&s));
    env_free(e);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_save_fails_after_change(void) {

    env e = env_create((ov_webauthn_config){0});
    testrun(e.auth);

    store s = {0};
    testrun(store_create(e, &s));

    authenticator a1 = {0};
    authenticator a2 = {0};
    testrun(authenticator_create(&a1, 0x61));
    testrun(authenticator_create(&a2, 0x62));

    testrun(do_register(e, "alice", &a1, (reg_opts){0}));
    testrun(do_register(e, "alice", &a2, (reg_opts){0}));

    testrun(store_block(&s));
    testrun(ov_vocs_db_set_persistance(e.db, s.persistance));

    bool meddled = false;

    /* Only the counter this login set is rolled back: one someone else set
     * meanwhile is kept, whatever it is */

    testrun(!do_meddled(e, &s, "alice", &a1, MEDDLE_COUNTER_OTHER, 5,
                        &meddled));
    testrun(meddled);
    testrun(99 == stored_sign_count(e, "alice", &a1));
    testrun(0 == stored_sign_count(e, "alice", &a2));

    // (the counter someone else set is the one which counts)
    testrun(!do_login(e, "alice", &a1, (login_opts){.sign_count = 99}));
    testrun(99 == stored_sign_count(e, "alice", &a1));

    testrun(!do_meddled(e, &s, "alice", &a1, MEDDLE_COUNTER_STRING, 100,
                        &meddled));
    testrun(meddled);

    ov_value *credential = stored_credential(e, "alice", &a1);
    testrun(credential);
    const ov_value *counter = ov_value_object_get(credential, "sign_count");
    testrun(ov_value_is_string(counter));
    testrun(0 == strcmp("x", ov_value_get_string(counter)));
    credential = ov_value_free(credential);

    /* Restore a valid numeric sign_count so the next login can reach save() */
    char cred_path[256] = {0};
    snprintf(cred_path, sizeof(cred_path), "/auth/%s", a1.id_b64);
    testrun(stored_change(e, "alice", cred_path, "sign_count",
                          ov_value_number(0)));

    /* A credential deleted meanwhile is not created again by the roll
     * back */

    testrun(!do_meddled(e, &s, "alice", &a1, MEDDLE_CREDENTIAL_GONE, 7,
                        &meddled));
    testrun(meddled);
    testrun(!stored_has(e, "alice", &a1));
    testrun(stored_has(e, "alice", &a2));
    testrun(0 == stored_sign_count(e, "alice", &a2));

    /* A registration is rolled back: if the credentials were deleted
     * meanwhile, there is nothing to take the new one from */

    testrun(!do_meddled(e, &s, "alice", &a1, MEDDLE_AUTH_GONE, 0, &meddled));
    testrun(meddled);
    testrun(!stored_has(e, "alice", &a1));
    testrun(!stored_has(e, "alice", &a2));
    testrun(!ov_webauthn_user_has_credentials(e.auth, "alice"));

    ov_value *userdata = ov_vocs_db_get_user_data(e.db, "alice");
    testrun(userdata);
    testrun(!ov_value_object_get(userdata, KEY_AUTH));
    userdata = ov_value_free(userdata);

    testrun(!store_has_state(&s));

    // saved again
    testrun(store_unblock(&s));
    testrun(do_register(e, "alice", &a1, (reg_opts){0}));
    testrun(stored_has(e, "alice", &a1));
    testrun(store_has_state(&s));

    authenticator_clear(&a1);
    authenticator_clear(&a2);

    ov_webauthn_free(e.auth);
    e.auth = NULL;
    testrun(store_free(&s));
    env_free(e);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef enum {

    SPY_PLAIN,
    SPY_FREEING,   // the instance is about to be freed when the timer is set
    SPY_WAIT_FREE, // the timer is set once the instance is about to be freed

} spy_mode;

/* An event loop which sets no timer, but records what it was asked for */
static struct {

    ov_event_loop loop;
    spy_mode mode;
    uint32_t next; // id of the next timer set

    int set_calls;
    uint64_t set_usecs;
    void *set_data;
    bool (*set_callback)(uint32_t, void *);

    int unset_calls;
    uint32_t unset_id;

    atomic_bool entered;

} spy;

static bool spy_freeing(ov_webauthn *self) {

    pthread_mutex_lock(&g_webauthn_lifecycle_lock);
    bool freeing = self->freeing;
    pthread_mutex_unlock(&g_webauthn_lifecycle_lock);
    return freeing;
}

static uint32_t spy_timer_set(ov_event_loop *loop, uint64_t usecs, void *data,
                              bool (*callback)(uint32_t, void *)) {

    UNUSED(loop);

    spy.set_calls++;
    spy.set_usecs = usecs;
    spy.set_data = data;
    spy.set_callback = callback;

    ov_webauthn *self = data;

    if (SPY_FREEING == spy.mode) {

        pthread_mutex_lock(&g_webauthn_lifecycle_lock);
        self->freeing = true;
        pthread_mutex_unlock(&g_webauthn_lifecycle_lock);

    } else if (SPY_WAIT_FREE == spy.mode) {

        atomic_store(&spy.entered, true);

        // at most 3 seconds
        for (size_t i = 0; (i < 15000) && !spy_freeing(self); i++) {
            nap_usecs(200);
        }

        // (the one who frees waits for this callback meanwhile)
        nap_usecs(2000);
    }

    return spy.next;
}

static bool spy_timer_unset(ov_event_loop *loop, uint32_t id, void **userdata) {

    UNUSED(loop);
    UNUSED(userdata);

    spy.unset_calls++;
    spy.unset_id = id;
    return true;
}

static void spy_reset(spy_mode mode, uint32_t next) {

    memset(&spy.loop, 0, sizeof(spy.loop));
    spy.loop.timer.set = spy_timer_set;
    spy.loop.timer.unset = spy_timer_unset;
    spy.mode = mode;
    spy.next = next;
    spy.set_calls = 0;
    spy.set_usecs = 0;
    spy.set_data = NULL;
    spy.set_callback = NULL;
    spy.unset_calls = 0;
    spy.unset_id = OV_TIMER_INVALID;
    atomic_store(&spy.entered, false);
}

static bool outdated_challenge_add(ov_webauthn *self, const char *key) {

    ov_value *entry = ov_value_object();

    return set_new(entry, "user", ov_value_string("alice")) &&
           set_new(entry, "created_usecs", ov_value_number(1)) &&
           set_new(self->challenges, key, entry);
}

typedef struct {

    ov_webauthn *self;
    uint32_t id;
    bool result;

} timer_call;

static void *run_timer(void *arg) {

    timer_call *call = arg;
    call->result = drop_outdated_challenges(call->id, call->self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static int test_timer_not_set(void) {

    env e = env_create((ov_webauthn_config){0});
    testrun(e.auth);

    /* create: no instance without its timer */

    spy_reset(SPY_PLAIN, OV_TIMER_INVALID);

    testrun(NULL == ov_webauthn_create((ov_webauthn_config){
                        .loop = &spy.loop, .db = e.db}));
    testrun(1 == spy.set_calls);
    testrun(0 == spy.unset_calls);

    pthread_mutex_lock(&g_webauthn_lifecycle_lock);
    testrun(e.auth == g_live_webauthn);
    testrun(NULL == e.auth->lifecycle_next);
    pthread_mutex_unlock(&g_webauthn_lifecycle_lock);

    spy_reset(SPY_PLAIN, 11);

    ov_webauthn *self = ov_webauthn_create(
        (ov_webauthn_config){.loop = &spy.loop, .db = e.db});
    testrun(self);
    testrun(11 == self->timer.challenge_drop);
    testrun(1 == spy.set_calls);
    testrun(TIMER_INTERVAL_USECS == spy.set_usecs);
    testrun(self == spy.set_data);
    testrun(drop_outdated_challenges == spy.set_callback);

    /* The timer which cannot be set again: the outdated challenges are
     * dropped nevertheless, and it is tried again */

    testrun(outdated_challenge_add(self, "old"));

    spy_reset(SPY_PLAIN, OV_TIMER_INVALID);
    testrun(drop_outdated_challenges(11, self));
    // (tried again by a thread, until it is unset)
    ov_timer_keep_unset(&spy.loop, OV_TIMER_INVALID, self,
                        drop_outdated_challenges);
    testrun(1 <= spy.set_calls);
    testrun(0 == spy.unset_calls);
    testrun(OV_TIMER_INVALID == self->timer.challenge_drop);
    testrun(0 == self->active_callbacks);
    testrun(0 == ov_value_object_count(self->challenges));

    spy_reset(SPY_PLAIN, 12);
    testrun(drop_outdated_challenges(0, self));
    testrun(1 == spy.set_calls);
    testrun(0 == spy.unset_calls);
    testrun(12 == self->timer.challenge_drop);

    /* Something alive which is no instance (any more) */

    self->magic_bytes = 0;
    spy_reset(SPY_PLAIN, 13);
    testrun(!drop_outdated_challenges(12, self));
    testrun(0 == spy.set_calls);
    testrun(12 == self->timer.challenge_drop);
    self->magic_bytes = OV_WEBAUTHN_MAGIC_BYTES;

    /* The instance is about to be freed when the timer is set again: the
     * new timer is not kept, but unset */

    testrun(outdated_challenge_add(self, "old"));

    spy_reset(SPY_FREEING, 21);
    testrun(drop_outdated_challenges(12, self));
    testrun(1 == spy.set_calls);
    testrun(1 == spy.unset_calls);
    testrun(21 == spy.unset_id);
    testrun(OV_TIMER_INVALID == self->timer.challenge_drop);
    testrun(0 == self->active_callbacks);
    testrun(0 == ov_value_object_count(self->challenges));
    testrun(self->freeing);

    // ... and no timer runs any more
    spy_reset(SPY_PLAIN, 22);
    testrun(!drop_outdated_challenges(21, self));
    testrun(0 == spy.set_calls);

    // one of two callbacks which are running: the other one is still counted
    pthread_mutex_lock(&g_webauthn_lifecycle_lock);
    self->freeing = false;
    self->active_callbacks = 1;
    pthread_mutex_unlock(&g_webauthn_lifecycle_lock);

    spy_reset(SPY_FREEING, 23);
    testrun(drop_outdated_challenges(0, self));
    testrun(1 == spy.unset_calls);
    testrun(23 == spy.unset_id);
    testrun(1 == self->active_callbacks);

    pthread_mutex_lock(&g_webauthn_lifecycle_lock);
    self->freeing = false;
    self->active_callbacks = 0;
    pthread_mutex_unlock(&g_webauthn_lifecycle_lock);

    /* The instance is about to be freed while its challenges are dropped:
     * no timer is set at all */

    testrun(outdated_challenge_add(self, "old"));
    spy_reset(SPY_PLAIN, 31);

    timer_call call = {.self = self, .id = 5};
    pthread_t thread;

    pthread_mutex_lock(&self->lock);
    testrun(0 == pthread_create(&thread, NULL, run_timer, &call));

    // (the callback waits for the lock of the challenges)
    size_t active = 0;
    for (size_t i = 0; (i < 15000) && (0 == active); i++) {
        pthread_mutex_lock(&g_webauthn_lifecycle_lock);
        active = self->active_callbacks;
        pthread_mutex_unlock(&g_webauthn_lifecycle_lock);
        if (0 == active) nap_usecs(200);
    }

    pthread_mutex_lock(&g_webauthn_lifecycle_lock);
    self->freeing = true;
    pthread_mutex_unlock(&g_webauthn_lifecycle_lock);

    pthread_mutex_unlock(&self->lock);
    testrun(0 == pthread_join(thread, NULL));

    testrun(1 == active);
    testrun(call.result);
    testrun(0 == spy.set_calls);
    testrun(0 == spy.unset_calls);
    testrun(OV_TIMER_INVALID == self->timer.challenge_drop);
    testrun(0 == self->active_callbacks);
    testrun(0 == ov_value_object_count(self->challenges));

    pthread_mutex_lock(&g_webauthn_lifecycle_lock);
    self->freeing = false;
    pthread_mutex_unlock(&g_webauthn_lifecycle_lock);

    /* Freed while its timer runs: free waits for the callback, whose new
     * timer is unset */

    spy_reset(SPY_WAIT_FREE, 41);
    call = (timer_call){.self = self, .id = 6};

    testrun(0 == pthread_create(&thread, NULL, run_timer, &call));

    for (size_t i = 0; (i < 15000) && !atomic_load(&spy.entered); i++) {
        nap_usecs(200);
    }
    testrun(atomic_load(&spy.entered));

    testrun(NULL == ov_webauthn_free(self));

    // (the callback is done with the instance, not yet with the loop)
    testrun(0 == pthread_join(thread, NULL));

    testrun(call.result);
    testrun(1 == spy.set_calls);
    testrun(1 == spy.unset_calls);
    testrun(41 == spy.unset_id);

    pthread_mutex_lock(&g_webauthn_lifecycle_lock);
    testrun(!webauthn_is_live_locked(self));
    testrun(e.auth == g_live_webauthn);
    pthread_mutex_unlock(&g_webauthn_lifecycle_lock);

    env_free(e);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The entry of key in store is (a copy of) entry, then it is scanned */
static bool scan_one(ov_value *store, const char *key, const ov_value *entry,
                     struct user_challenge_scan *scan) {

    ov_value *copy = NULL;
    if (!ov_value_copy((void **)&copy, entry) ||
        !ov_value_object_set(store, key, copy)) {
        ov_value_free(copy);
        return false;
    }
    return scan_user_challenges(key, NULL, scan);
}

/*----------------------------------------------------------------------------*/

static int test_unusable_values(void) {

    /* b64url_decode: nothing but padding */

    size_t length = 0;
    testrun(NULL == b64url_decode("=", &length));
    testrun(NULL == b64url_decode("==", &length));

    /* challenge_expired: a time of creation which is no time */

    ov_webauthn expiring = {.config.challenge_timeout_usecs = 1000};

    ov_value *entry = ov_value_object();
    testrun(entry);

    testrun(set_new(entry, "created_usecs", ov_value_number(4000)));
    testrun(!challenge_expired(&expiring, entry, 5000));
    testrun(set_new(entry, "created_usecs", ov_value_number(INFINITY)));
    testrun(challenge_expired(&expiring, entry, 5000));
    testrun(challenge_expired(&expiring, entry, UINT64_MAX));
    testrun(set_new(entry, "created_usecs", ov_value_number(-INFINITY)));
    testrun(challenge_expired(&expiring, entry, 5000));
    testrun(set_new(entry, "created_usecs", ov_value_number(NAN)));
    testrun(challenge_expired(&expiring, entry, 5000));
    testrun(set_new(entry, "created_usecs",
                    ov_value_number(18446744073709551616.0)));
    testrun(challenge_expired(&expiring, entry, UINT64_MAX));

    /* scan_user_challenges: counts the challenges of the user (of the
     * index, as they are in the store), and finds the oldest one - one
     * without usable time is the oldest */

    ov_value *store = ov_value_object();
    testrun(store);
    ov_webauthn fake = {.challenges = store};
    struct user_challenge_scan scan = {.self = &fake, .user = "alice"};

    testrun(set_new(entry, "user", ov_value_string("alice")));
    testrun(set_new(entry, "created_usecs", ov_value_number(100)));

    testrun(scan_user_challenges(NULL, entry, &scan));
    testrun(scan_user_challenges("k0", NULL, &scan));
    testrun(scan_user_challenges("k0", entry, NULL));
    testrun(0 == scan.count);
    testrun(NULL == scan.oldest_key);

    const char *k1 = "k1";
    const char *k2 = "k2";
    const char *k3 = "k3";

    testrun(scan_one(store, k1, entry, &scan));
    testrun(1 == scan.count);
    testrun(k1 == scan.oldest_key);
    testrun(100 == scan.oldest_usecs);

    // younger
    testrun(set_new(entry, "created_usecs", ov_value_number(200)));
    testrun(scan_one(store, k2, entry, &scan));
    testrun(2 == scan.count);
    testrun(k1 == scan.oldest_key);
    testrun(100 == scan.oldest_usecs);

    // of another user, of none
    testrun(set_new(entry, "user", ov_value_string("bob")));
    testrun(set_new(entry, "created_usecs", ov_value_number(1)));
    testrun(scan_one(store, k3, entry, &scan));
    ov_value_object_del(entry, "user");
    testrun(scan_one(store, k3, entry, &scan));
    testrun(set_new(entry, "user", ov_value_number(1)));
    testrun(scan_one(store, k3, entry, &scan));
    testrun(2 == scan.count);
    testrun(k1 == scan.oldest_key);

    testrun(set_new(entry, "user", ov_value_string("alice")));

    double no_time[] = {INFINITY, -INFINITY, NAN, -5, 0, 1e30,
                        18446744073709551616.0};

    for (size_t i = 0; i < sizeof(no_time) / sizeof(no_time[0]); i++) {

        scan = (struct user_challenge_scan){.self = &fake, .user = "alice"};

        testrun(set_new(entry, "created_usecs", ov_value_number(100)));
        testrun(scan_one(store, k1, entry, &scan));
        testrun(k1 == scan.oldest_key);

        testrun(set_new(entry, "created_usecs", ov_value_number(no_time[i])));
        testrun(scan_one(store, k2, entry, &scan));
        testrun(2 == scan.count);
        testrun(k2 == scan.oldest_key);
        testrun(0 == scan.oldest_usecs);
    }

    // without any time
    scan = (struct user_challenge_scan){.self = &fake, .user = "alice"};
    ov_value_object_del(entry, "created_usecs");
    testrun(scan_one(store, k3, entry, &scan));
    testrun(1 == scan.count);
    testrun(k3 == scan.oldest_key);
    testrun(0 == scan.oldest_usecs);

    store = ov_value_free(store);
    entry = ov_value_free(entry);

    /* check_origin: a domain which is longer than any origin */

    char domain[1100] = {0};
    char origin[1200] = {0};

    memset(domain, 'a', 1000);
    snprintf(origin, sizeof(origin), "https://%s", domain);
    testrun(check_origin(origin, domain));

    memset(domain, 'a', 1015);
    snprintf(origin, sizeof(origin), "https://%s", domain);
    testrun(check_origin(origin, domain));

    memset(domain, 'a', 1016);
    snprintf(origin, sizeof(origin), "https://%s", domain);
    testrun(!check_origin(origin, domain));

    memset(domain, 'a', sizeof(domain) - 1);
    snprintf(origin, sizeof(origin), "https://%s", domain);
    testrun(!check_origin(origin, domain));

    /* cose_to_value: coordinates of another size */

    authenticator a = {0};
    testrun(authenticator_create(&a, 0x71));

    uint8_t longer[33] = {0};
    memcpy(longer, a.y, 32);

    ov_value *cose = cose_of(&a);
    testrun(set_new(cose, "-3", ov_value_bytes(a.y, 31)));
    testrun(NULL == cose_to_value(cose));
    testrun(set_new(cose, "-3", ov_value_bytes(longer, 33)));
    testrun(NULL == cose_to_value(cose));
    testrun(set_new(cose, "-3", ov_value_bytes(a.y, 0)));
    testrun(NULL == cose_to_value(cose));
    testrun(set_new(cose, "-3", ov_value_bytes(a.y, 32)));

    testrun(set_new(cose, "-2", ov_value_bytes(a.x, 0)));
    testrun(NULL == cose_to_value(cose));
    memcpy(longer, a.x, 32);
    testrun(set_new(cose, "-2", ov_value_bytes(longer, 33)));
    testrun(NULL == cose_to_value(cose));
    testrun(set_new(cose, "-2", ov_value_bytes(a.x, 32)));

    ov_value *stored = cose_to_value(cose);
    testrun(stored);
    cose = ov_value_free(cose);

    /* stored_key: an x which is too short, too long, or none */

    ov_value *key_data = ov_value_object();
    testrun(set_new(key_data, "certificate", stored));
    ov_value *cert = ov_value_object_get(key_data, "certificate");
    testrun(cert);

    EVP_PKEY *pkey = stored_key(key_data);
    testrun(pkey);
    testrun(1 == EVP_PKEY_eq(pkey, a.key));
    EVP_PKEY_free(pkey);

    char *x64 = b64url_encode(a.x, 32);
    char *other = b64url_encode(a.x, 31);
    testrun(set_new(cert, "x", ov_value_string(other)));
    other = ov_data_pointer_free(other);
    testrun(NULL == stored_key(key_data));

    other = b64url_encode(longer, 33);
    testrun(set_new(cert, "x", ov_value_string(other)));
    other = ov_data_pointer_free(other);
    testrun(NULL == stored_key(key_data));

    testrun(set_new(cert, "x", ov_value_string("")));
    testrun(NULL == stored_key(key_data));

    ov_value_object_del(cert, "x");
    testrun(NULL == stored_key(key_data));

    testrun(set_new(cert, "x", ov_value_string(x64)));
    x64 = ov_data_pointer_free(x64);

    pkey = stored_key(key_data);
    testrun(pkey);
    EVP_PKEY_free(pkey);

    // both of another size
    other = b64url_encode(a.y, 31);
    testrun(set_new(cert, "x", ov_value_string(other)));
    testrun(set_new(cert, "y", ov_value_string(other)));
    other = ov_data_pointer_free(other);
    testrun(NULL == stored_key(key_data));

    key_data = ov_value_free(key_data);

    /* A user deleted after the challenge was created has no credential
     * registered */

    env e = env_create((ov_webauthn_config){0});
    testrun(e.auth);

    ov_value *options =
        ov_webauthn_create_registration_challenge(e.auth, "bob", DOMAIN);
    testrun(options);
    char *challenge = challenge_of(options);
    testrun(1 == ov_value_object_count(e.auth->challenges));

    testrun(ov_vocs_db_delete_entity(e.db, OV_VOCS_DB_USER, "bob"));

    ov_value *response =
        registration_response(&a, challenge, ORIGIN, (reg_opts){0});
    testrun(!ov_webauthn_process_registration_challenge(e.auth, "bob",
                                                        response));
    testrun(0 == ov_value_object_count(e.auth->challenges));
    testrun(!ov_webauthn_user_has_credentials(e.auth, "bob"));
    testrun(NULL == ov_vocs_db_get_user_data(e.db, "bob"));

    options = ov_value_free(options);
    response = ov_value_free(response);
    challenge = ov_data_pointer_free(challenge);

    /* A stored counter which is corrupted (NaN/Inf/out-of-range) fails closed */

    testrun(do_register(e, "alice", &a, (reg_opts){0}));

    char credential[256] = {0};
    snprintf(credential, sizeof(credential), "/auth/%s", a.id_b64);

    double no_counter[] = {INFINITY, -INFINITY, NAN, -1.0, 1e30,
                           18446744073709551616.0};

    for (size_t i = 0; i < sizeof(no_counter) / sizeof(no_counter[0]); i++) {

        testrun(stored_change(e, "alice", credential, "sign_count",
                              ov_value_number(no_counter[i])));
        testrun(!do_login(e, "alice", &a, (login_opts){.sign_count = 0}));
        testrun(!do_login(e, "alice", &a,
                          (login_opts){.sign_count = (uint32_t)(i + 1)}));
    }

    /* Mismatched JSON /id during registration is rejected */
    {
        authenticator a2 = {0};
        testrun(authenticator_create(&a2, 0xa2));
        ov_value *reg_opts_val =
            ov_webauthn_create_registration_challenge(e.auth, "alice", DOMAIN);
        testrun(reg_opts_val);
        char *ch = challenge_of(reg_opts_val);
        ov_value *resp =
            registration_response(&a2, ch, ORIGIN, (reg_opts){0});
        testrun(ov_value_object_set(resp, "id", ov_value_string("wrong_id")));
        testrun(!ov_webauthn_process_registration_challenge(e.auth, "alice",
                                                            resp));
        ov_value_free(reg_opts_val);
        ov_value_free(resp);
        ov_data_pointer_free(ch);
        authenticator_clear(&a2);
    }

    /* Fractional (0,1) max_challenges ignored; programmatic timeout capped */
    {
        ov_value *j = ov_value_json_decode(
            "{\"webauthn\":{\"max_challenges\":0.5}}");
        testrun(j);
        ov_webauthn_config c = ov_webauthn_config_from_value(j);
        testrun(0 == c.max_challenges);
        ov_value_free(j);

        env e_cap = env_create((ov_webauthn_config){
            .challenge_timeout_usecs = UINT64_MAX});
        testrun(e_cap.auth);
        testrun(OV_WEBAUTHN_MAX_CHALLENGE_TIMEOUT_USECS ==
                e_cap.auth->config.challenge_timeout_usecs);
        env_free(e_cap);
    }

    authenticator_clear(&a);
    env_free(e);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_webauthn", test_check_origin, test_create,
            test_register_and_login, test_login_refused, test_user_verification,
            test_registration_refused, test_challenges_limited,
            test_replay_and_malformed_inputs, test_registration_extensions,
            test_helpers, test_parse_auth_data, test_keys,
            test_challenge_expired_and_config, test_login_response_members,
            test_login_stored_credential, test_client_data_and_challenge,
            test_challenge_caps, test_user_challenge_index, test_relying_party,
            test_allowed_origins_default_port, test_challenge_timer,
            test_attestation_objects, test_registration_limits,
            test_remove_credentials, test_first_enrolment_lock_order,
            test_save_fails, test_save_fails_after_change, test_timer_not_set,
            test_unusable_values);
