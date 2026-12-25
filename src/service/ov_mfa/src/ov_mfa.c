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
        @file           ov_mfa.c
        @author         Töpfer, Markus

        @date           2026-09-17


        ------------------------------------------------------------------------
*/

#define CONFIG_PATH                                                            \
    OPENVOCS_ROOT                                                              \
    "/src/service/ov_mfa/config/default_config.json"

#include <ov_net/ov_config.h>
#include <ov_value/ov_config_log.h>
#include <ov_net/ov_event_loop.h>
#include <ov_net/ov_thread_loop.h>
#include <ov_base/ov_id.h>
#include <ov_value/ov_value.h>
#include <ov_os/ov_os.h>
#include <ov_os/ov_os_event_loop.h>

#include <ov_auth/ov_auth_throttle.h>
#include <ov_value/ov_value_api.h>
#include <ov_io/ov_io.h>

#include <ov_vocs_db/ov_vocs_db.h>
#include <ov_vocs_db/ov_vocs_db_persistance.h>

#include <ov_webauthn/ov_webauthn.h>

#include <ov_base/ov_base64.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_time.h>
#include <ov_net/ov_timer_keep.h>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <stdatomic.h>
#include <time.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      LIMITS
 *
 *      ------------------------------------------------------------------------
 */

/* The steps of a login: the password, then the second factor. Each step
 * after the password needs the session the password step returned, on the
 * same connection. */

typedef enum {

    SESSION_PASSWORD = 1, // password checked, second factor missing
    SESSION_AUTHENTICATED // both factors checked

} session_state;

#define SESSION_TIMEOUT_USECS (5 * 60 * 1000 * 1000ULL)
#define SESSION_MAX 10000
#define SESSION_MAX_PER_USER 5
#define SESSION_TOKEN_OCTETS 32
#define SESSION_TOKEN_MAX 64
#define SESSION_KEY_HASH_BYTES 32
#define SESSION_KEY_MAX (SESSION_KEY_HASH_BYTES * 2 + 1)

/* Longest clientDataJSON (base64url) of a WebAuthn response */
#define CLIENT_DATA_MAX 16384

/* Passwords could be tried without any limit. After LOGIN_FAILURES_FREE
 * failures in a row a user name is refused for 5 s, each further failure
 * doubles that, up to 5 min - whether the name exists or not. During that a
 * peer without failures gets one reserved check of the name each 5 min (of
 * all peers together). A connection is refused after CONNECTION_FAILURES_MAX
 * failures, whatever the names. */

#define LOGIN_FAILURES_FREE 5
#define LOGIN_BLOCK_FIRST_USECS (5 * 1000 * 1000ULL)
#define LOGIN_BLOCK_MAX_USECS (5 * 60 * 1000 * 1000ULL)
#define LOGIN_FAILURES_FORGET_USECS (60 * 60 * 1000 * 1000ULL)
#define LOGIN_FAILURES_MAX 10000
#define CONNECTION_FAILURES_MAX 10
#define USER_NAME_MAX 255
#define PASSWORD_MAX 1023

#define CLEANUP_TIMER_USECS (10 * 1000 * 1000)

/* Checking a password (scrypt) takes long: done in LOGIN_THREADS threads, not
 * in the loop, which stalled every connection meanwhile. One check of a
 * connection at a time, LOGIN_CHECKS_MAX in all (a full queue of the thread
 * loop drops messages), LOGIN_CHECKS_PER_IP_MAX of a peer: its failures are
 * counted once the checks are done, many at once would bypass the block. */

#define LOGIN_THREADS 2
#define LOGIN_CHECKS_MAX 100
#define LOGIN_CHECKS_PER_IP_MAX LOGIN_FAILURES_FREE
/* A check pending longer was lost (its answer could not be queued back to
 * the loop): dropped, the connection may log in again. As long as a check
 * at the throttle which was never ended. */
#define LOGIN_PENDING_MAX_USECS (2 * 60 * 1000 * 1000ULL)
#define MFA_MSG_LOGIN_CHECK (OV_THREAD_MESSAGE_START_USER_TYPES + 1)

/* Error codes of the responses */

typedef enum {

    MFA_ERROR_PARAMETER = 1,
    MFA_ERROR_PASSWORD = 2,
    MFA_ERROR_PROCESSING = 3,
    MFA_ERROR_NOT_AUTHENTICATED = 4,
    MFA_ERROR_REGISTRATION = 5,
    MFA_ERROR_CHALLENGE = 6,
    MFA_ERROR_SECOND_FACTOR = 7,
    MFA_ERROR_TOO_MANY_ATTEMPTS = 8,
    MFA_ERROR_UNKNOWN_EVENT = 9

} mfa_error;

/*----------------------------------------------------------------------------*/

/* A check in work (sent to a thread, not answered yet), with the IP it was
 * begun for: the checks of a peer are limited by these, not by the pending
 * entries of the connections, which are dropped as stale after
 * LOGIN_PENDING_MAX_USECS while the check may still be in work. The IP is
 * written by the loop only, while the slot is not busy; busy is cleared by
 * whoever ends the check (loop or thread). */
typedef struct {

    _Atomic bool busy;
    char ip[OV_HOST_NAME_MAX];

} check_slot;

typedef struct mfa_service {

    ov_event_loop *loop;
    ov_io *io;
    ov_vocs_db *db;
    ov_webauthn *auth;

    /* sha256(token) -> {token_hash, user, state, socket, expires_usecs} */
    ov_value *sessions;

    /* Unified auth throttle (user, IP, and connection failure limits) */
    ov_auth_throttle *throttle;

    uint32_t cleanup_timer;

    /* Password checks off the loop, NULL: checked in place (tests) */
    ov_thread_loop *tloop;

    /* socket -> {ticket, ip}: the check pending for the connection. Gone
     * with the connection: an answer without its ticket is dropped. */
    ov_value *pending;
    uint64_t tickets;

    /* checks sent to the threads, not answered yet - with those of
     * connections closed meanwhile */
    _Atomic size_t checks;

    /* checks whose answer was lost (not queued back by a thread), and
     * pending entries dropped as stale for them */
    _Atomic size_t lost;
    size_t stale;

    /* the checks in work, see check_slot */
    check_slot check_slots[LOGIN_CHECKS_MAX];

} mfa_service;

/*
 *      ------------------------------------------------------------------------
 *
 *      HELPERS
 *
 *      ------------------------------------------------------------------------
 */

static ov_auth_throttle_config mfa_throttle_config(void) {

    return (ov_auth_throttle_config){
        .free_failures = LOGIN_FAILURES_FREE,
        .first_delay_usec = LOGIN_BLOCK_FIRST_USECS,
        .max_delay_usec = LOGIN_BLOCK_MAX_USECS,
        .forget_usec = LOGIN_FAILURES_FORGET_USECS,
        .max_entries_per_bucket = LOGIN_FAILURES_MAX,
        .connection_failures_max = CONNECTION_FAILURES_MAX,
    };
}

static uint64_t mfa_now_usecs(void) {

    return ov_auth_throttle_now_usec();
}

/*----------------------------------------------------------------------------*/

static bool set_new(ov_value *obj, const char *key, ov_value *val) {

    if (val && ov_value_object_set(obj, key, val))
        return true;

    ov_value_free(val);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool valid_username(const char *user) {

    if (!user || !user[0])
        return false;

    size_t len = strnlen(user, USER_NAME_MAX + 1);
    if ((0 == len) || (len > USER_NAME_MAX))
        return false;

    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)user[i];
        if ((c < 0x20) || (0x7f == c))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static uint64_t number_of(const ov_value *object, const char *key) {

    double value = ov_value_get_number(ov_value_object_get(object, key));
    return (value > 0) ? (uint64_t)value : 0;
}

/*----------------------------------------------------------------------------*/

typedef bool (*entry_filter)(const ov_value *entry, const void *arg,
                             uint64_t now);

typedef struct {

    entry_filter filter;
    const void *arg;
    uint64_t now;
    ov_value *keys;

} drop_context;

static bool collect_key(const char *key, ov_value *value, void *data) {

    drop_context *ctx = data;

    if (key && ctx->filter(value, ctx->arg, ctx->now))
        set_new(ctx->keys, key, ov_value_null());

    return true;
}

static bool drop_key(const char *key, ov_value *value, void *object) {

    UNUSED(value);
    if (key)
        ov_value_object_del(object, key);
    return true;
}

/* Deletes all entries of object filter matches, the keys copied first
 * @returns the number of entries deleted */
static size_t drop_entries(ov_value *object, entry_filter filter,
                           const void *arg, uint64_t now) {

    size_t count = 0;

    drop_context ctx = {
        .filter = filter, .arg = arg, .now = now, .keys = ov_value_object()};

    if (!object || !ctx.keys)
        goto done;

    ov_value_object_for_each(object, &ctx, collect_key);
    count = ov_value_object_count(ctx.keys);
    ov_value_object_for_each(ctx.keys, object, drop_key);

done:
    ctx.keys = ov_value_free(ctx.keys);
    return count;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      SESSIONS
 *
 *      ------------------------------------------------------------------------
 */

static bool session_expired(const ov_value *session, const void *arg,
                            uint64_t now) {

    UNUSED(arg);
    uint64_t expires = number_of(session, "expires_usecs");
    return (0 == expires) || (now > expires);
}

static int session_socket(const ov_value *session) {
    return (int)ov_value_get_number(ov_value_object_get(session, "socket"));
}

static bool session_of_socket(const ov_value *session, const void *arg,
                              uint64_t now) {

    UNUSED(now);
    return session_socket(session) == *(const int *)arg;
}

static const char *session_user(const ov_value *session) {
    return ov_value_get_string(ov_value_object_get(session, "user"));
}

static session_state session_state_of(const ov_value *session) {
    return (session_state)number_of(session, "state");
}

/*----------------------------------------------------------------------------*/

/* SHA-256 hex digest of a session token, used as the key in mfa->sessions so
 * plaintext bearer tokens are neither stored nor compared directly. */
static bool session_token_key(const char *token,
                              char key_out[SESSION_KEY_MAX]) {

    if (!token || !token[0] || !key_out)
        return false;

    uint8_t digest[SESSION_KEY_HASH_BYTES] = {0};
    unsigned int digest_len = 0;

    if ((1 != EVP_Digest(token, strlen(token), digest, &digest_len,
                         EVP_sha256(), NULL)) ||
        (SESSION_KEY_HASH_BYTES != digest_len)) {
        OPENSSL_cleanse(digest, sizeof(digest));
        return false;
    }

    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < SESSION_KEY_HASH_BYTES; ++i) {
        key_out[i * 2] = hex[(digest[i] >> 4) & 0x0f];
        key_out[i * 2 + 1] = hex[digest[i] & 0x0f];
    }
    key_out[SESSION_KEY_HASH_BYTES * 2] = 0;

    OPENSSL_cleanse(digest, sizeof(digest));
    return true;
}

/*----------------------------------------------------------------------------*/

typedef struct {

    const char *user;
    size_t count;
    uint64_t oldest;
    char key[SESSION_KEY_MAX];

} user_sessions;

static bool count_user_sessions(const char *key, ov_value *value, void *data) {

    user_sessions *u = data;

    if (!key || (0 != ov_string_compare(session_user(value), u->user)))
        return true;

    uint64_t expires = number_of(value, "expires_usecs");

    if ((0 == u->count) || (expires < u->oldest)) {
        u->oldest = expires;
        ov_string_copy(u->key, key, sizeof(u->key));
    }

    u->count++;
    return true;
}

/* A user had any number of sessions: the oldest beyond the limit go */
static void limit_user_sessions(mfa_service *mfa, const char *user) {

    while (true) {

        user_sessions u = {.user = user};
        ov_value_object_for_each(mfa->sessions, &u, count_user_sessions);

        if (u.count < SESSION_MAX_PER_USER)
            return;

        if (!ov_value_object_del(mfa->sessions, u.key))
            return;
    }
}

/*----------------------------------------------------------------------------*/

/* Creates a session for user with the given state, its token copied to token */
static bool session_create_with_state(mfa_service *mfa, int socket,
                                      const char *user, session_state state,
                                      char token_out[SESSION_TOKEN_MAX]) {

    uint8_t bytes[SESSION_TOKEN_OCTETS] = {0};
    char key[SESSION_KEY_MAX] = {0};
    uint8_t *token = NULL;
    size_t token_length = 0;
    ov_value *session = NULL;

    uint64_t now = mfa_now_usecs();

    /* One session per connection: each login created another, any number
     * of them - one user blocked all logins for 5 min. */

    drop_entries(mfa->sessions, session_of_socket, &socket, now);
    limit_user_sessions(mfa, user);

    if (ov_value_object_count(mfa->sessions) >= SESSION_MAX)
        drop_entries(mfa->sessions, session_expired, NULL, now);

    if (ov_value_object_count(mfa->sessions) >= SESSION_MAX) {
        ov_log_error("MFA - too many sessions");
        goto error;
    }

    if ((1 != RAND_bytes(bytes, sizeof(bytes))) ||
        !ov_base64_url_encode(bytes, sizeof(bytes), &token, &token_length))
        goto error;

    OPENSSL_cleanse(bytes, sizeof(bytes));
    ov_base64_url_strip_equals(token, &token_length);

    if (token_length >= SESSION_TOKEN_MAX)
        goto error;

    memcpy(token_out, token, token_length);
    token_out[token_length] = 0;

    if (!session_token_key(token_out, key))
        goto error;

    session = ov_value_object();

    if (!session || !set_new(session, "user", ov_value_string(user)) ||
        !set_new(session, "token_hash", ov_value_string(key)) ||
        !set_new(session, "state", ov_value_number(state)) ||
        !set_new(session, "socket", ov_value_number(socket)) ||
        !set_new(session, "expires_usecs",
                 ov_value_number((double)(now + SESSION_TIMEOUT_USECS))) ||
        !ov_value_object_set(mfa->sessions, key, session))
        goto error;

    OPENSSL_cleanse(key, sizeof(key));
    OPENSSL_cleanse(token, token_length);
    token = ov_data_pointer_free(token);
    return true;

error:
    OPENSSL_cleanse(bytes, sizeof(bytes));
    OPENSSL_cleanse(key, sizeof(key));
    if (token)
        OPENSSL_cleanse(token, token_length);
    OPENSSL_cleanse(token_out, SESSION_TOKEN_MAX);
    session = ov_value_free(session);
    token = ov_data_pointer_free(token);
    return false;
}

/*----------------------------------------------------------------------------*/

/* Creates a session for user, its token copied to token */
static bool session_create(mfa_service *mfa, int socket, const char *user,
                           char token_out[SESSION_TOKEN_MAX]) {
    return session_create_with_state(mfa, socket, user, SESSION_PASSWORD,
                                     token_out);
}

/*----------------------------------------------------------------------------*/

/* The session of a request, if valid and of this connection */
static ov_value *session_of(mfa_service *mfa, int socket,
                                 const ov_value *msg) {

    const char *token =
        ov_value_get_string(ov_value_pointer_get(msg, "/parameter/session"));

    char key[SESSION_KEY_MAX] = {0};
    if (!session_token_key(token, key))
        return NULL;

    ov_value *session = ov_value_object_get(mfa->sessions, key);
    if (!session) {
        OPENSSL_cleanse(key, sizeof(key));
        return NULL;
    }

    const char *stored =
        ov_value_get_string(ov_value_object_get(session, "token_hash"));
    if (!stored || (SESSION_KEY_HASH_BYTES * 2 != strlen(stored)) ||
        (0 != CRYPTO_memcmp(stored, key, SESSION_KEY_HASH_BYTES * 2))) {
        OPENSSL_cleanse(key, sizeof(key));
        return NULL;
    }

    if (session_expired(session, NULL, mfa_now_usecs())) {
        ov_value_object_del(mfa->sessions, key);
        OPENSSL_cleanse(key, sizeof(key));
        return NULL;
    }

    OPENSSL_cleanse(key, sizeof(key));

    if (socket != session_socket(session))
        return NULL;

    return session;
}

/*----------------------------------------------------------------------------*/

static void session_drop(mfa_service *mfa, ov_value *session) {

    char key[SESSION_KEY_MAX] = {0};

    const char *k =
        ov_value_get_string(ov_value_object_get(session, "token_hash"));
    if (!k)
        return;

    ov_string_copy(key, k, sizeof(key));
    ov_value_object_del(mfa->sessions, key);
    OPENSSL_cleanse(key, sizeof(key));
}

/*----------------------------------------------------------------------------*/

static void session_drop_by_token(mfa_service *mfa, const char *token) {

    char key[SESSION_KEY_MAX] = {0};
    if (!session_token_key(token, key))
        return;

    ov_value_object_del(mfa->sessions, key);
    OPENSSL_cleanse(key, sizeof(key));
}

/*----------------------------------------------------------------------------*/

static ov_value *session_by_token(mfa_service *mfa, const char *token) {

    char key[SESSION_KEY_MAX] = {0};
    if (!session_token_key(token, key))
        return NULL;

    ov_value *session = ov_value_object_get(mfa->sessions, key);
    OPENSSL_cleanse(key, sizeof(key));
    return session;
}

/*----------------------------------------------------------------------------*/

/* A challenge of ov_webauthn is bound to its user only: whoever has the
 * password of the user (a session of its own) answered the challenge issued
 * for another session of it. The challenge issued is kept with the session,
 * the answer has to be the one of it. */
static bool session_set_challenge(ov_value *session, const ov_value *options) {

    const char *challenge =
        ov_value_get_string(ov_value_object_get(options, "challenge"));

    if (!session || !challenge)
        return false;

    ov_value *val = ov_value_string(challenge);
    if (!val || !ov_value_object_set(session, "challenge", val)) {
        ov_value_free(val);
        return false;
    }

    return true;
}

/* Whether the clientDataJSON of a WebAuthn response (params) answers the
 * challenge of the session. The challenge is used once, whatever the result. */
static bool session_take_challenge(ov_value *session, const ov_value *params) {

    bool ok = false;
    uint8_t *padded = NULL;
    size_t padded_len = 0;
    uint8_t *decoded = NULL;
    size_t decoded_len = 0;
    ov_value *client_data = NULL;

    const char *expected =
        ov_value_get_string(ov_value_object_get(session, "challenge"));

    const char *raw = ov_value_get_string(
        ov_value_pointer_get(params, "/response/clientDataJSON"));

    if (!expected || !raw)
        goto done;

    size_t raw_len = strnlen(raw, CLIENT_DATA_MAX + 1);
    if ((0 == raw_len) || (raw_len > CLIENT_DATA_MAX))
        goto done;

    while ((raw_len > 0) && ('=' == raw[raw_len - 1]))
        raw_len--;

    if ((0 == raw_len) ||
        !ov_base64_url_add_equals((const uint8_t *)raw, raw_len, &padded,
                                  &padded_len) ||
        !ov_base64_url_decode(padded, padded_len, &decoded, &decoded_len))
        goto done;

    client_data = ov_value_json_parse((const char *)decoded, decoded_len,
                                      ov_value_config_default(), NULL);

    const char *received =
        ov_value_get_string(ov_value_object_get(client_data, "challenge"));

    ok = received && (strlen(received) == strlen(expected)) &&
         (0 == CRYPTO_memcmp(received, expected, strlen(expected)));

done:
    if (session)
        ov_value_object_del(session, "challenge");
    client_data = ov_value_free(client_data);
    padded = ov_data_pointer_free(padded);
    decoded = ov_data_pointer_free(decoded);
    return ok;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      FAILED LOGINS
 *
 *      ------------------------------------------------------------------------
 */

/* The peer: its connection, its IP and, if it failed, its network. The
 * backoff of a user name, which anybody can cause, counts where a password
 * check begins (event_login, with a reserved check for a peer without
 * failures, see ov_auth_throttle_begin). The second factor is no guessable
 * secret and follows a password checked for the connection: the peer only. */
static bool attempt_blocked(mfa_service *mfa, int socket, uint64_t now) {

    char ip[OV_HOST_NAME_MAX] = {0};
    const char *peer_ip = ov_auth_peer_ip(socket, ip) ? ip : NULL;
    return ov_auth_throttle_is_peer_blocked_at(mfa->throttle, socket, peer_ip,
                                               now);
}

/* socket < 0: the connection is gone, counted for user and ip only */
static void record_failure_of(mfa_service *mfa, int socket, const char *user,
                              const char *ip, uint64_t now) {

    ov_auth_throttle_record_failure_at(mfa->throttle, socket,
                                       (ip && ip[0]) ? ip : NULL, user, now);
}

static void record_failure(mfa_service *mfa, int socket, const char *user,
                           uint64_t now) {

    char ip[OV_HOST_NAME_MAX] = {0};
    if (!ov_auth_peer_ip(socket, ip))
        ip[0] = 0;
    record_failure_of(mfa, socket, user, ip, now);
}

/* logged_in: with the second factor, or with the first one registered -
 * not with the password alone, even of a user without a second factor: it
 * may never get one (no allowance of an admin to register it), its
 * connection was kept as one logged in (ov_io_set_authenticated) */
static void record_success(mfa_service *mfa, int socket, const char *user,
                           bool reset_user, bool logged_in) {

    char ip[OV_HOST_NAME_MAX] = {0};
    const char *peer_ip = ov_auth_peer_ip(socket, ip) ? ip : NULL;
    ov_auth_throttle_record_success(mfa->throttle, socket, peer_ip, user,
                                    reset_user);

    if (logged_in)
        ov_io_set_authenticated(mfa->io, socket, 0, true);
}

/*----------------------------------------------------------------------------*/

static bool pending_stale(const ov_value *entry, const void *arg,
                          uint64_t now) {

    UNUSED(arg);
    uint64_t since = number_of(entry, "since");
    return (since > now) || (now - since >= LOGIN_PENDING_MAX_USECS);
}

/* A check whose answer was lost left its connection "login pending" for
 * good: dropped after LOGIN_PENDING_MAX_USECS, counted. An answer which
 * still comes is dropped then, as one of a connection closed meanwhile. */
static void drop_stale_pending(mfa_service *mfa, uint64_t now) {

    size_t dropped = drop_entries(mfa->pending, pending_stale, NULL, now);
    if (0 == dropped)
        return;

    mfa->stale += dropped;
    ov_log_error("MFA - %zu login check(s) without an answer dropped "
                 "(%zu so far, %zu answers lost)",
                 dropped, mfa->stale, (size_t)atomic_load(&mfa->lost));
}

static void cleanup(mfa_service *mfa) {

    uint64_t now = mfa_now_usecs();

    drop_entries(mfa->sessions, session_expired, NULL, now);
    drop_stale_pending(mfa, now);
    ov_auth_throttle_cleanup_at(mfa->throttle, now);
}

static bool cleanup_timer(uint32_t id, void *userdata) {

    UNUSED(id);
    mfa_service *mfa = userdata;

    ov_timer_keep_set(mfa->loop, CLEANUP_TIMER_USECS, mfa, cleanup_timer,
                      &mfa->cleanup_timer);

    cleanup(mfa);
    return true;
}

/*----------------------------------------------------------------------------*/

/* Sessions outlived their connection, bound to its socket number only -
 * which the next connection got. */
static void connection_closed(void *userdata, int socket) {

    mfa_service *mfa = userdata;
    if (!mfa)
        return;

    drop_entries(mfa->sessions, session_of_socket, &socket, 0);
    ov_auth_throttle_connection_closed(mfa->throttle, socket);

    // a check still running is answered to nobody, see login_finish
    char key[32] = {0};
    snprintf(key, sizeof(key), "%i", socket);
    ov_value_object_del(mfa->pending, key);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS - each returns its response (a login once checked)
 *
 *      ------------------------------------------------------------------------
 */

static ov_value *error_response(const ov_value *msg, mfa_error code,
                                const char *text) {

    ov_value *sanitized = ov_auth_sanitize_request(msg);
    ov_value *out = sanitized
                        ? ov_value_api_create_error_response(sanitized, code,
                                                             text)
                        : NULL;
    sanitized = ov_value_free(sanitized);

    if (!out) {
        out = ov_value_api_create_error(code, text);
    }

    return out;
}

/*----------------------------------------------------------------------------*/

static ov_value *success_response(const ov_value *msg) {

    ov_value *sanitized = ov_auth_sanitize_request(msg);
    if (!sanitized) return NULL;

    ov_value *out = ov_value_api_create_success_response(sanitized);
    sanitized = ov_value_free(sanitized);
    return out;
}

/*----------------------------------------------------------------------------*/

static ov_value *event_register(mfa_service *mfa, int socket,
                                     const char *domain,
                                     const ov_value *msg) {

    ov_value *session = session_of(mfa, socket, msg);
    const char *user = session_user(session);

    /* After the password if the user has no authenticator yet, else after
     * both factors. */

    if (!session || !user || !domain)
        return error_response(msg, MFA_ERROR_NOT_AUTHENTICATED,
                              "not authenticated");

    if (SESSION_AUTHENTICATED != session_state_of(session)) {
        if (ov_webauthn_user_has_credentials(mfa->auth, user))
            return error_response(msg, MFA_ERROR_NOT_AUTHENTICATED,
                                  "second factor required to register another");
        if (!ov_webauthn_user_may_enrol(mfa->auth, user))
            return error_response(msg, MFA_ERROR_NOT_AUTHENTICATED,
                                  "enrolment not allowed");
    }

    ov_log_debug("MFA - REGISTER for user %s", ov_string_sanitize(user));

    ov_value *val =
        ov_webauthn_create_registration_challenge(mfa->auth, user, domain);

    if (!val)
        return error_response(msg, MFA_ERROR_PROCESSING, "processing error.");

    ov_value *out = success_response(msg);

    if (!session_set_challenge(session, val) ||
        !ov_value_object_set(ov_value_api_get_response(out), "challenge", val)) {
        val = ov_value_free(val);
        out = ov_value_free(out);
        return error_response(msg, MFA_ERROR_PROCESSING, "processing error.");
    }

    return out;
}

/*----------------------------------------------------------------------------*/

static ov_value *event_mfa_register(mfa_service *mfa, int socket,
                                         const ov_value *msg) {

    ov_value *session = session_of(mfa, socket, msg);
    const char *user = session_user(session);

    if (!session || !user)
        return error_response(msg, MFA_ERROR_NOT_AUTHENTICATED,
                              "not authenticated");

    /* The same as for the challenge: was not checked again */

    bool require_first_enrolment =
        (SESSION_AUTHENTICATED != session_state_of(session));

    if (require_first_enrolment) {
        if (ov_webauthn_user_has_credentials(mfa->auth, user))
            return error_response(msg, MFA_ERROR_NOT_AUTHENTICATED,
                                  "second factor required to register another");
        if (!ov_webauthn_user_may_enrol(mfa->auth, user))
            return error_response(msg, MFA_ERROR_NOT_AUTHENTICATED,
                                  "enrolment not allowed");
    }

    const ov_value *params = ov_value_api_get_parameter(msg);

    if (!session_take_challenge(session, params) ||
        !ov_webauthn_process_registration_challenge_ex(
            mfa->auth, user, params, require_first_enrolment))
        return error_response(msg, MFA_ERROR_REGISTRATION,
                              "MFA registration failed.");

    /* End onboarding (password-only) session after first authenticator
     * registration so the user must perform full two-factor login. The
     * connection is the one of a user now. */
    if (SESSION_PASSWORD == session_state_of(session)) {
        record_success(mfa, socket, user, true, true);
        session_drop(mfa, session);
    }

    ov_value *out = success_response(msg);
    return out ? out
               : error_response(msg, MFA_ERROR_PROCESSING, "processing error.");
}

/*----------------------------------------------------------------------------*/

/* A password to check, from the loop to a thread and back. Its secret is
 * wiped once checked, at the latest when freed. */

typedef struct {

    ov_thread_message public; // json_message: the request, without secrets

    uint64_t ticket;
    char *user;
    char *password;
    char *domain;
    char ip[OV_HOST_NAME_MAX];
    bool valid;

    bool has_slot; // slot of mfa->check_slots taken while in work
    size_t slot;

} login_check;

static void wipe_string(char **str) {

    if (!str || !*str)
        return;

    OPENSSL_cleanse(*str, strlen(*str));
    *str = ov_data_pointer_free(*str);
}

static login_check *login_check_cast(ov_thread_message *msg) {

    if (!OV_THREAD_MESSAGE_VALID(msg) || (MFA_MSG_LOGIN_CHECK != msg->type))
        return NULL;

    return (login_check *)msg;
}

static ov_thread_message *login_check_free(ov_thread_message *msg) {

    login_check *check = login_check_cast(msg);
    if (!check)
        return msg;

    wipe_string(&check->password);
    check->user = ov_data_pointer_free(check->user);
    check->domain = ov_data_pointer_free(check->domain);
    check->public.json_message = ov_value_free(check->public.json_message);
    free(check);
    return NULL;
}

static login_check *login_check_create(int socket, const ov_value *msg,
                                       const char *user, const char *password,
                                       const char *domain) {

    login_check *check = calloc(1, sizeof(login_check));
    if (!check)
        return NULL;

    check->public = (ov_thread_message){
        .magic_bytes = OV_THREAD_MESSAGE_MAGIC_BYTES,
        .type = MFA_MSG_LOGIN_CHECK,
        .socket = socket,
        .json_message = ov_auth_sanitize_request(msg),
        .free = login_check_free};

    check->user = ov_string_dup(user);
    check->password = ov_string_dup(password);
    check->domain = ov_string_dup(domain);
    if (!ov_auth_peer_ip(socket, check->ip))
        check->ip[0] = 0;

    if (!check->public.json_message || !check->user || !check->password ||
        !check->domain)
        return (login_check *)login_check_free(&check->public);

    return check;
}

/*----------------------------------------------------------------------------*/

/* The checks in work begun for ip */
static size_t checks_of_ip(mfa_service *mfa, const char *ip) {

    size_t count = 0;

    for (size_t i = 0; i < LOGIN_CHECKS_MAX; ++i) {

        check_slot *slot = &mfa->check_slots[i];
        if (atomic_load(&slot->busy) && (0 == strcmp(slot->ip, ip)))
            ++count;
    }

    return count;
}

/* In the loop: a slot for the check, false if none is free */
static bool check_begin(mfa_service *mfa, login_check *check) {

    for (size_t i = 0; i < LOGIN_CHECKS_MAX; ++i) {

        check_slot *slot = &mfa->check_slots[i];
        if (atomic_load(&slot->busy))
            continue;

        ov_string_copy(slot->ip, check->ip, sizeof(slot->ip));
        atomic_store(&slot->busy, true);

        check->has_slot = true;
        check->slot = i;
        atomic_fetch_add(&mfa->checks, 1);
        return true;
    }

    return false;
}

/* The check is no more in work: answered, lost or not sent. Called in the
 * loop or in a thread. */
static void check_done(mfa_service *mfa, login_check *check) {

    if (check->has_slot && (check->slot < LOGIN_CHECKS_MAX))
        atomic_store(&mfa->check_slots[check->slot].busy, false);

    check->has_slot = false;

    size_t prev = atomic_load(&mfa->checks);
    while (prev > 0 &&
           !atomic_compare_exchange_weak(&mfa->checks, &prev, prev - 1)) {
    }
}

/* Refused while too many checks are open: NULL else */
static const char *login_check_refused(mfa_service *mfa, int socket,
                                       const char *ip) {

    char key[32] = {0};
    snprintf(key, sizeof(key), "%i", socket);

    // not to wait for the cleanup timer
    drop_stale_pending(mfa, mfa_now_usecs());

    if (ov_value_object_get(mfa->pending, key))
        return "login pending, try again later";

    if (atomic_load(&mfa->checks) >= LOGIN_CHECKS_MAX)
        return "too many logins, try again later";

    /* The checks in work, not the pending entries: a stale one is dropped
     * while its check may be in work still */
    if (ip && ip[0] && (checks_of_ip(mfa, ip) >= LOGIN_CHECKS_PER_IP_MAX))
        return "too many logins, try again later";

    return NULL;
}

static bool pending_set(mfa_service *mfa, login_check *check) {

    char key[32] = {0};
    snprintf(key, sizeof(key), "%i", check->public.socket);

    check->ticket = ++mfa->tickets;

    ov_value *entry = ov_value_object();

    if (!entry || !set_new(entry, "ticket", ov_value_number(check->ticket)) ||
        !set_new(entry, "ip", ov_value_string(check->ip)) ||
        !set_new(entry, "since", ov_value_number((double)mfa_now_usecs())) ||
        !ov_value_object_set(mfa->pending, key, entry)) {

        entry = ov_value_free(entry);
        return false;
    }

    return true;
}

/* true if the check is the one pending at its connection, taken away then:
 * else the connection was closed meanwhile */
static bool pending_take(mfa_service *mfa, const login_check *check) {

    char key[32] = {0};
    snprintf(key, sizeof(key), "%i", check->public.socket);

    if (check->ticket !=
        number_of(ov_value_object_get(mfa->pending, key), "ticket"))
        return false;

    ov_value_object_del(mfa->pending, key);
    return true;
}

/*----------------------------------------------------------------------------*/

/* In a thread: the password only, nothing of the service but the DB */
static void login_check_password(ov_vocs_db *db, login_check *check) {

    check->valid = ov_vocs_db_authenticate(db, check->user, check->password);
    wipe_string(&check->password);
}

/*----------------------------------------------------------------------------*/

/* Back in the loop: the response, NULL if the connection is gone */
static ov_value *login_finish(mfa_service *mfa, login_check *check) {

    char token[SESSION_TOKEN_MAX] = {0};
    ov_value *out = NULL;

    check_done(mfa, check);

    int socket = check->public.socket;
    const ov_value *msg = check->public.json_message;
    const char *user = check->user;
    const char *domain = check->domain;

    bool open = pending_take(mfa, check);

    ov_auth_throttle_end(mfa->throttle, check->ip[0] ? check->ip : NULL, user);

    if (!check->valid) {
        // from the end of the check: it takes its time. Counted for the user
        // and the peer even if the connection was closed meanwhile.
        record_failure_of(mfa, open ? socket : -1, user, check->ip,
                          mfa_now_usecs());

        if (!open)
            return NULL;

        return error_response(msg, MFA_ERROR_PASSWORD,
                              "wrong password or user");
    }

    if (!open) {
        ov_log_info("MFA - login of %s dropped: connection closed",
                    ov_string_sanitize(user));
        return NULL;
    }

    bool has_mfa = ov_webauthn_user_has_credentials(mfa->auth, user);

    /* Only reset failure count here when no second factor exists yet; when
     * MFA is enrolled, keep failure tracking until the second factor succeeds
     * so repeated password logins cannot reset MFA brute-force lockout. */
    record_success(mfa, socket, user, !has_mfa, false);

    if (!session_create(mfa, socket, user, token))
        return error_response(msg, MFA_ERROR_PROCESSING, "processing error.");

    out = success_response(msg);
    ov_value *res = ov_value_api_get_response(out);

    if (!res || !set_new(res, "session", ov_value_string(token)))
        goto error;

    if (!has_mfa) {

        // First login: an authenticator is to be registered
        if (!set_new(res, "mfa_registration_required", ov_value_true()))
            goto error;

        OPENSSL_cleanse(token, sizeof(token));
        return out;
    }

    ov_value *val =
        ov_webauthn_create_login_challenge(mfa->auth, user, domain);

    if (!val || !session_set_challenge(session_by_token(mfa, token), val) ||
        !ov_value_object_set(res, "mfa", val)) {

        val = ov_value_free(val);
        out = ov_value_free(out);

        // the session was kept, of no use
        session_drop_by_token(mfa, token);
        OPENSSL_cleanse(token, sizeof(token));

        return error_response(msg, MFA_ERROR_CHALLENGE,
                              "MFA CHALLENGE FAILED.");
    }

    OPENSSL_cleanse(token, sizeof(token));
    return out;

error:
    out = ov_value_free(out);
    session_drop_by_token(mfa, token);
    OPENSSL_cleanse(token, sizeof(token));
    return error_response(msg, MFA_ERROR_PROCESSING, "processing error.");
}

/*----------------------------------------------------------------------------*/

static void send_response(mfa_service *mfa, int socket, ov_value *out) {

    char *str = ov_value_json_encode(out);

    if (str) {
        size_t len = strlen(str);
        ov_io_send(mfa->io, socket,
                   (ov_memory_pointer){.start = (uint8_t *)str, .length = len});
        OPENSSL_cleanse(str, len);
    }

    str = ov_data_pointer_free(str);
}

/* In a thread: the answer of a check done could not be queued back to the
 * loop. The connection stays "login pending" until closed or the entry is
 * stale (drop_stale_pending), but the throttle in-flight slot is released so
 * the user/IP is not stuck. A wrong password is counted as a failure for the
 * user and the IP (as login_finish does, the connection is left to the loop),
 * a right one is not counted at all: no success without its answer. */
static void login_check_lost(mfa_service *mfa, login_check *check) {

    atomic_fetch_add(&mfa->lost, 1);

    ov_auth_throttle_end(mfa->throttle, check->ip[0] ? check->ip : NULL,
                         check->user);

    if (!check->valid)
        record_failure_of(mfa, -1, check->user, check->ip, mfa_now_usecs());

    check_done(mfa, check);
    ov_log_error("MFA - result of a login check lost");
}

static bool login_check_in_thread(ov_thread_loop *tloop,
                                  ov_thread_message *msg) {

    mfa_service *mfa = ov_thread_loop_get_data(tloop);
    login_check *check = login_check_cast(msg);

    if (!mfa || !check) {
        ov_thread_message_free(msg);
        return false;
    }

    login_check_password(mfa->db, check);

    if (ov_thread_loop_send_message(tloop, msg, OV_RECEIVER_EVENT_LOOP))
        return true;

    login_check_lost(mfa, check);
    ov_thread_message_free(msg);
    return false;
}

static bool login_check_in_loop(ov_thread_loop *tloop,
                                ov_thread_message *msg) {

    mfa_service *mfa = ov_thread_loop_get_data(tloop);
    login_check *check = login_check_cast(msg);

    if (mfa && check) {

        ov_value *out = login_finish(mfa, check);

        if (out)
            send_response(mfa, check->public.socket, out);

        out = ov_value_free(out);
    }

    ov_thread_message_free(msg);
    return true;
}

/*----------------------------------------------------------------------------*/

/* The response, NULL if sent later, once the password was checked */
static ov_value *event_login(mfa_service *mfa, int socket,
                                  const char *domain,
                                  const ov_value *msg) {

    const char *user = ov_value_get_string(ov_value_pointer_get(msg, "/parameter/user"));
    const char *pass =
        ov_value_get_string(ov_value_pointer_get(msg, "/parameter/password"));

    if (!valid_username(user) || !pass || !pass[0] ||
        (strnlen(pass, PASSWORD_MAX + 1) > PASSWORD_MAX) || !domain)
        return error_response(msg, MFA_ERROR_PARAMETER, "parameter error");

    ov_log_debug("MFA - AUTH 1 - PASSWORD for user %s",
                 ov_string_sanitize(user));

    uint64_t now = mfa_now_usecs();

    /* Not even checked while blocked: a right guess would show */

    if (attempt_blocked(mfa, socket, now)) {
        ov_log_info("MFA - login of %s refused: too many attempts",
                    ov_string_sanitize(user));
        return error_response(msg, MFA_ERROR_TOO_MANY_ATTEMPTS,
                              "too many attempts, try again later");
    }

    login_check *check = login_check_create(socket, msg, user, pass, domain);

    if (!check || !mfa->pending)
        goto error;

    const char *refused = login_check_refused(mfa, socket, check->ip);

    if (refused) {
        ov_log_info("MFA - login of %s refused: %s", ov_string_sanitize(user),
                    refused);
        login_check_free(&check->public);
        return error_response(msg, MFA_ERROR_TOO_MANY_ATTEMPTS, refused);
    }

    /* Begun at the throttle: failures are counted when a check is done,
     * and checks of one name over several addresses got through at once
     * before the first one was (ended by login_finish). Refuses a name in
     * backoff too. */
    if (!ov_auth_throttle_begin_at(mfa->throttle, socket,
                                   check->ip[0] ? check->ip : NULL, user,
                                   now)) {
        ov_log_info("MFA - login of %s refused: too many attempts",
                    ov_string_sanitize(user));
        login_check_free(&check->public);
        return error_response(msg, MFA_ERROR_TOO_MANY_ATTEMPTS,
                              "too many attempts, try again later");
    }

    if (!pending_set(mfa, check)) {
        ov_auth_throttle_end(mfa->throttle, check->ip[0] ? check->ip : NULL,
                             user);
        goto error;
    }

    if (!check_begin(mfa, check)) {
        pending_take(mfa, check);
        ov_auth_throttle_end(mfa->throttle, check->ip[0] ? check->ip : NULL,
                             user);
        login_check_free(&check->public);
        return error_response(msg, MFA_ERROR_TOO_MANY_ATTEMPTS,
                              "too many logins, try again later");
    }

    if (!mfa->tloop) {

        login_check_password(mfa->db, check);
        ov_value *out = login_finish(mfa, check);
        login_check_free(&check->public);
        return out;
    }

    if (ov_thread_loop_send_message(mfa->tloop, &check->public,
                                    OV_RECEIVER_THREAD))
        return NULL;

    check_done(mfa, check);
    pending_take(mfa, check);
    ov_auth_throttle_end(mfa->throttle, check->ip[0] ? check->ip : NULL, user);

error:
    if (check)
        login_check_free(&check->public);
    return error_response(msg, MFA_ERROR_PROCESSING, "processing error.");
}

/*----------------------------------------------------------------------------*/

static ov_value *event_mfa_login(mfa_service *mfa, int socket,
                                      const ov_value *msg) {

    char new_token[SESSION_TOKEN_MAX] = {0};
    char user_copy[USER_NAME_MAX + 1] = {0};
    ov_value *out = NULL;

    ov_value *session = session_of(mfa, socket, msg);
    const char *user = session_user(session);

    ov_log_debug("MFA - AUTH 2 - WEBAUTHN");

    if (!session || !user || (SESSION_PASSWORD != session_state_of(session)))
        return error_response(msg, MFA_ERROR_NOT_AUTHENTICATED,
                              "not authenticated");

    uint64_t now = mfa_now_usecs();

    if (attempt_blocked(mfa, socket, now)) {
        session_drop(mfa, session);
        return error_response(msg, MFA_ERROR_TOO_MANY_ATTEMPTS,
                              "too many attempts, try again later");
    }

    ov_string_copy(user_copy, user, sizeof(user_copy));

    const ov_value *params = ov_value_api_get_parameter(msg);

    // (the challenge is checked first: one of another session is not used up)
    if (!session_take_challenge(session, params) ||
        !ov_webauthn_process_login_challenge(mfa->auth, user_copy, params)) {

        /* Counts as a failed login, the password is needed again */
        record_failure(mfa, socket, user_copy, mfa_now_usecs());
        session_drop(mfa, session);

        return error_response(msg, MFA_ERROR_SECOND_FACTOR,
                              "second factor error");
    }

    /* Rotate session token on privilege elevation (prevents session fixation) */
    if (!session_create_with_state(mfa, socket, user_copy,
                                   SESSION_AUTHENTICATED, new_token))
        return error_response(msg, MFA_ERROR_PROCESSING, "processing error.");

    out = success_response(msg);
    ov_value *res = ov_value_api_get_response(out);

    if (!res || !set_new(res, "session", ov_value_string(new_token)) ||
        !set_new(res, "user", ov_value_string(user_copy)) ||
        !set_new(res, "authenticated", ov_value_true())) {

        session_drop_by_token(mfa, new_token);
        OPENSSL_cleanse(new_token, sizeof(new_token));
        out = ov_value_free(out);
        return error_response(msg, MFA_ERROR_PROCESSING, "processing error.");
    }

    record_success(mfa, socket, user_copy, true, true);
    OPENSSL_cleanse(new_token, sizeof(new_token));
    return out;
}

/*----------------------------------------------------------------------------*/

static ov_value *event_handle(mfa_service *mfa, int socket,
                                   const char *domain,
                                   const ov_value *msg) {

    if (ov_value_api_event_is(msg, "register"))
        return event_register(mfa, socket, domain, msg);

    if (ov_value_api_event_is(msg, "login"))
        return event_login(mfa, socket, domain, msg);

    if (ov_value_api_event_is(msg, "mfa_register"))
        return event_mfa_register(mfa, socket, msg);

    if (ov_value_api_event_is(msg, "mfa_login"))
        return event_mfa_login(mfa, socket, msg);

    /* Was not answered at all - the client waited forever */
    return error_response(msg, MFA_ERROR_UNKNOWN_EVENT, "unknown event");
}

/*----------------------------------------------------------------------------*/

static void callback_event(void *userdata, int socket, ov_value *msg) {

    mfa_service *mfa = userdata;

    if (!mfa || !msg || (0 > socket))
        goto done;

    ov_value *out = event_handle(
        mfa, socket, ov_io_get_socket_domain(mfa->io, socket), msg);

    // none yet for a login: sent once its password is checked
    if (out)
        send_response(mfa, socket, out);

    out = ov_value_free(out);

done:
    ov_auth_cleanse_request_secrets(msg);
    ov_value_free(msg);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      MAIN
 *
 *      ------------------------------------------------------------------------
 */

int main(int argc, char **argv) {

    /* Block same-UID ptrace and core dumps (holds auth DB and session tokens) */
    ov_os_protect_process();

    int retval = EXIT_FAILURE;

    mfa_service mfa = {0};

    ov_event_loop *loop = NULL;
    ov_value *json_config = NULL;
    ov_vocs_db *db = NULL;
    ov_vocs_db_persistance *db_persistance = NULL;
    ov_io *io = NULL;

    ov_event_loop_config loop_config = (ov_event_loop_config){
        .max.sockets = ov_socket_get_max_supported_runtime_sockets(0),
        .max.timers = ov_socket_get_max_supported_runtime_sockets(0)};

    const char *path = ov_config_path_from_command_line(argc, argv);

    // -v: the version was all that was asked for
    if (path == VERSION_REQUEST_ONLY)
        return EXIT_SUCCESS;

    // e.g. -C for -c: not with the default config instead of the one meant
    if (path == OV_CONFIG_ARGS_INVALID)
        goto error;

    if (!path)
        path = CONFIG_PATH;

    json_config = ov_config_load(path);
    if (!json_config) {
        ov_log_error("Failed to load config from %s", path);
        goto error;
    } else {
        ov_log_debug("Config load from PATH %s", path);
    }

    if (!ov_config_log_from_value(json_config))
        goto error;

    loop = ov_os_event_loop(loop_config);

    if (!loop) {
        ov_log_error("Failed to create eventloop");
        goto error;
    }

    if (!ov_event_loop_setup_signals(loop))
        goto error;

    const char *domain = ov_value_get_string(ov_value_object_get(
        (ov_value_object_get(json_config, "mfa")), OV_KEY_DOMAIN));

    if (!domain) {
        ov_log_error("No domain input to enable mfa module");
        goto error;
    }

    ov_io_config io_config = ov_io_config_from_value(json_config);
    io_config.loop = loop;

    io = ov_io_create(io_config);
    if (!io)
        goto error;

    /* Create DB instance */

    db = ov_vocs_db_create(ov_vocs_db_config_from_value(json_config));
    if (!db) {
        ov_log_error("Failed to create db");
        goto error;
    }

    ov_vocs_db_persistance_config db_persistance_config =
        ov_vocs_db_persistance_config_from_value(json_config);

    db_persistance_config.db = db;
    db_persistance_config.loop = loop;
    db_persistance = ov_vocs_db_persistance_create(db_persistance_config);
    if (!db_persistance) {
        ov_log_error("Failed to create db_persistance");
        goto error;
    }

    /* Not with an empty DB instead of one which cannot be loaded: every
     * login failed. Nothing saved yet (the first start) is no error. */
    ov_vocs_db_load_result loaded = ov_vocs_db_persistance_load(db_persistance);

    // (nor without the state: it holds the authenticators of the users)
    if ((OV_VOCS_DB_LOAD_FAILED == loaded) ||
        (OV_VOCS_DB_LOAD_NO_STATE == loaded)) {
        ov_log_error("Failed to load the DB - not started.");
        goto error;
    }

    if (OV_VOCS_DB_LOAD_EMPTY == loaded)
        ov_log_warning("No DB at %s - started without users",
                       db_persistance_config.path);

    if (!ov_vocs_db_set_persistance(db, db_persistance))
        goto error;

    /* Create webauthn instance */

    ov_webauthn_config auth_config = ov_webauthn_config_from_value(json_config);
    auth_config.loop = loop;
    auth_config.db = db;

    mfa.auth = ov_webauthn_create(auth_config);

    if (!mfa.auth) {
        ov_log_error("Failed to create webauthn");
        goto error;
    }

    if (!ov_webauthn_set_relying_party(mfa.auth, json_config)) {
        ov_log_error("webauthn: invalid rp_id or allowed_origins");
        goto error;
    }

    mfa.loop = loop;
    mfa.io = io;
    mfa.db = db;
    mfa.sessions = ov_value_object();
    mfa.throttle = ov_auth_throttle_create(mfa_throttle_config());
    mfa.pending = ov_value_object();
    mfa.cleanup_timer =
        ov_event_loop_timer_set(loop, CLEANUP_TIMER_USECS, &mfa, cleanup_timer);

    if (!mfa.sessions || !mfa.throttle || !mfa.pending ||
        (OV_TIMER_INVALID == mfa.cleanup_timer)) {
        ov_log_error("Failed to create sessions");
        goto error;
    }

    /* Threads checking the passwords */

    mfa.tloop = ov_thread_loop_create(
        loop,
        (ov_thread_loop_callbacks){
            .handle_message_in_thread = login_check_in_thread,
            .handle_message_in_loop = login_check_in_loop},
        &mfa);

    if (!mfa.tloop ||
        !ov_thread_loop_reconfigure(
            mfa.tloop,
            (ov_thread_loop_config){
                // more than ever used: a full queue drops messages
                .message_queue_capacity = LOGIN_CHECKS_MAX + 2,
                .num_threads = LOGIN_THREADS}) ||
        !ov_thread_loop_start_threads(mfa.tloop)) {
        ov_log_error("Failed to start the login threads");
        goto error;
    }

    /* Create webserver environment */

    ov_io_https_config https_config =
        ov_io_https_config_from_value(json_config);
    https_config.callbacks.userdata = &mfa;
    https_config.callbacks.close = connection_closed;

    int webserver = ov_io_open_https(io, https_config);
    if (-1 == webserver) {
        ov_log_error("Failed to create Webserver.");
        goto error;
    }

    if (!ov_io_enable_websocket_events(io, domain, "/", &mfa, callback_event))
        goto error;

    /*  Run event loop */
    ov_os_systemd_ready(loop);
    loop->run(loop, OV_RUN_MAX);
    ov_os_systemd_stopping(loop);

    retval = EXIT_SUCCESS;

error:

    ov_timer_keep_unset(loop, mfa.cleanup_timer, &mfa, cleanup_timer);

    /* Joins the threads, which use the DB; checks not answered are freed */
    mfa.tloop = ov_thread_loop_free(mfa.tloop);

    /* The threads could not be stopped and still use the DB: nothing
     * is freed, the process ends */
    if (mfa.tloop) {
        ov_log_error("MFA threads still run - exit without cleanup");
        return EXIT_FAILURE;
    }

    /* Closing the connections calls connection_closed, which drops the
     * sessions of each connection: they are freed afterwards */
    io = ov_io_free(io);

    mfa.sessions = ov_value_free(mfa.sessions);
    mfa.throttle = ov_auth_throttle_free(mfa.throttle);
    mfa.pending = ov_value_free(mfa.pending);
    mfa.auth = ov_webauthn_free(mfa.auth);

    json_config = ov_value_free(json_config);
    if (db)
        ov_vocs_db_set_persistance(db, NULL);
    db_persistance = ov_vocs_db_persistance_free(db_persistance);
    db = ov_vocs_db_free(db);
    loop = ov_event_loop_free(loop);

    return retval;
}
