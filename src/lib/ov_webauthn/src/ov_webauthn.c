/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_webauthn.c
        @author         Töpfer, Markus

        @date           2026-09-14


        ------------------------------------------------------------------------
*/
#include "../include/ov_webauthn.h"
#include <ov_base/ov_utils.h>

#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <strings.h>
#include <time.h>

#include <ov_base/ov_base64.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_time.h>
#include <ov_net/ov_timer_keep.h>

#include <openssl/core_names.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

/*----------------------------------------------------------------------------*/

#define OV_WEBAUTHN_MAGIC_BYTES 0xef56

#define PURPOSE_REGISTER "register"
#define PURPOSE_LOGIN "login"

#define KEY_AUTH "auth"

/* "/auth/" and a credential id, which has at most 1023 bytes, base64url */
#define OV_WEBAUTHN_CREDENTIAL_POINTER_MAX 1400
#define KEY_USER_ID "webauthn_user_id"

#define CHALLENGE_OCTETS 32
#define USER_ID_OCTETS 32

/* Largest base64url input accepted from a client: attestation objects of
 * an ES256 key without certificates are a few hundred octets */
#define MAX_INPUT_CHARS 16384

/* WebAuthn: credential IDs are at most 1023 octets */
#define MAX_CREDENTIAL_ID_OCTETS 1023

/* DER encoded ECDSA P-256 signatures are at most 72 octets */
#define MAX_SIGNATURE_OCTETS 128

/* authenticator data: rpIdHash (32), flags (1), signCount (4) */
#define AUTH_DATA_MIN_OCTETS 37
/* attested credential data: aaguid (16), credential id length (2) */
#define ATTESTED_DATA_MIN_OCTETS (AUTH_DATA_MIN_OCTETS + 16 + 2)

#define FLAG_USER_PRESENT 0x01
#define FLAG_USER_VERIFIED 0x04
#define FLAG_ATTESTED_DATA 0x40
#define FLAG_EXTENSIONS 0x80

#define TIMER_INTERVAL_USECS (1000 * 1000)

/* Per-user caps prevent a single user from exhausting the global challenge
 * table or bloating DB storage with unbounded credentials. */
#define MAX_CHALLENGES_PER_USER 8
#define MAX_CREDENTIALS_PER_USER 32
#define MAX_DOMAIN_CHARS 255
#define OV_WEBAUTHN_MAX_CHALLENGES_CAP 100000
#define OV_WEBAUTHN_MAX_CHALLENGE_TIMEOUT_USECS (86400ULL * 1000000ULL)

/*----------------------------------------------------------------------------*/

struct ov_webauthn {

    uint16_t magic_bytes;
    struct ov_webauthn *lifecycle_next;
    pthread_mutex_t lock;
    bool lock_init;
    bool freeing;
    size_t active_callbacks;
    ov_webauthn_config config;

    char *rp_name;

    /* challenge -> {user, domain, purpose, created_usecs[, user_id]}
     * A challenge is removed when used, whatever the result */
    ov_value *challenges;

    /* user -> {challenge -> created_usecs}: the challenges of each user,
     * kept with self->challenges (challenge_store, challenge_forget) */
    ov_value *user_challenges;

    /* Optional (ov_webauthn_set_relying_party): arrays of strings, NULL for
     * no restriction */
    ov_value *rp_ids;
    ov_value *allowed_origins;

    struct {

        uint32_t challenge_drop;

    } timer;
};

/*
 *      ------------------------------------------------------------------------
 *
 *      HELPERS
 *
 *      ------------------------------------------------------------------------
 */

static uint64_t monotonic_usecs(void) {

    struct timespec ts = {0};
    if (0 != clock_gettime(CLOCK_MONOTONIC, &ts)) {
        return ov_time_get_current_time_usecs();
    }
    return ((uint64_t)ts.tv_sec * 1000000ULL) +
           ((uint64_t)ts.tv_nsec / 1000ULL);
}

/*----------------------------------------------------------------------------*/

static bool normalize_domain(const char *domain, char *out, size_t out_size) {

    if (!domain || !domain[0] || !out || (out_size < 2)) return false;

    size_t len = strnlen(domain, out_size);
    if ((0 == len) || (len >= out_size)) return false;

    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)domain[i];
        if ((c <= 0x20) || (c >= 0x7f) || ('/' == c) || (':' == c) ||
            ('?' == c) || ('#' == c) || ('@' == c) || ('\\' == c)) {
            return false;
        }
        out[i] = (char)tolower(c);
    }
    out[len] = 0;
    return true;
}

/*----------------------------------------------------------------------------*/

static void sanitize_for_log(const char *in, char *out, size_t out_size) {

    if (!out || 0 == out_size) return;

    if (!in) {
        out[0] = 0;
        return;
    }

    size_t i = 0;
    for (; (i + 1 < out_size) && (0 != in[i]); ++i) {
        unsigned char c = (unsigned char)in[i];
        out[i] = (c < 0x20 || c == 0x7f) ? '?' : (char)c;
    }
    out[i] = 0;
}

/* base64url without padding, NUL terminated, owned by the caller */
static char *b64url_encode(const uint8_t *buffer, size_t length) {

    uint8_t *out = NULL;
    size_t out_length = 0;

    if (!buffer || 0 == length) return NULL;

    if (!ov_base64_url_encode(buffer, length, &out, &out_length)) return NULL;

    ov_base64_url_strip_equals(out, &out_length);
    return (char *)out;
}

/*----------------------------------------------------------------------------*/

/* Decodes base64url with or without padding, owned by the caller */
static uint8_t *b64url_decode(const char *str, size_t *length) {

    uint8_t *temp = NULL;
    size_t templen = 0;
    uint8_t *out = NULL;

    if (!str || !length) return NULL;

    size_t len = strnlen(str, MAX_INPUT_CHARS + 1);
    if ((0 == len) || (MAX_INPUT_CHARS < len)) return NULL;

    // without the padding, if there is
    while ((0 < len) && ('=' == str[len - 1])) {
        --len;
    }

    if (!ov_base64_url_add_equals((const uint8_t *)str, len, &temp, &templen))
        return NULL;

    if (!ov_base64_url_decode(temp, templen, &out, length)) {
        out = NULL;
    }

    temp = ov_data_pointer_free(temp);
    return out;
}

/*----------------------------------------------------------------------------*/

static bool random_b64url(size_t octets, char **out) {

    uint8_t bytes[64] = {0};

    if (!out || (sizeof(bytes) < octets)) return false;

    /* Unchecked before: a failing RNG left the challenge predictable */
    if (1 != RAND_bytes(bytes, (int)octets)) {
        ERR_clear_error();
        ov_log_error("No random octets for WebAuthn");
        return false;
    }

    *out = b64url_encode(bytes, octets);
    OPENSSL_cleanse(bytes, sizeof(bytes));

    return (NULL != *out);
}

/*----------------------------------------------------------------------------*/

static void rp_id_hash_of(const char *domain, uint8_t hash[32]) {

    SHA256((const uint8_t *)domain, strlen(domain), hash);
}

/*----------------------------------------------------------------------------*/

static uint32_t uint32_from_be(const uint8_t *ptr) {

    return ((uint32_t)ptr[0] << 24) | ((uint32_t)ptr[1] << 16) |
           ((uint32_t)ptr[2] << 8) | (uint32_t)ptr[3];
}

/*----------------------------------------------------------------------------*/

/* Sets a new value, which is freed if it cannot be set */
static bool set_new(ov_value *obj, const char *key, ov_value *val) {

    if (val && ov_value_object_set(obj, key, val)) return true;

    val = ov_value_free(val);
    return false;
}

/*----------------------------------------------------------------------------*/

static ov_value *get_user_data(ov_webauthn *self, const char *user) {

    return ov_vocs_db_get_user_data(self->config.db, user);
}

/*----------------------------------------------------------------------------*/

/* The credentials of user data, created if create */
static ov_value *credentials_of(ov_value *userdata, bool create) {

    ov_value *auth = ov_value_object_get(userdata, KEY_AUTH);

    if (auth || !create) return ov_value_is_object(auth) ? auth : NULL;

    auth = ov_value_object();

    if (!ov_value_object_set(userdata, KEY_AUTH, auth)) {
        auth = ov_value_free(auth);
        return NULL;
    }

    return auth;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      CHALLENGES
 *
 *      ------------------------------------------------------------------------
 */

static bool challenge_expired(ov_webauthn *self, const ov_value *entry,
                              uint64_t now_usecs) {

    double created = ov_value_get_number(ov_value_pointer_get(entry, "/created_usecs"));

    if (!isfinite(created) || (created <= 0.0) || (created >= 18446744073709551616.0))
        return true;

    uint64_t created_usecs = (uint64_t)created;

    return (now_usecs < created_usecs) ||
           (now_usecs - created_usecs > self->config.challenge_timeout_usecs);
}

/*----------------------------------------------------------------------------*/

/* the timeout of the options sent to the browser, in whole milliseconds */
static double timeout_msecs(const ov_webauthn *self) {

    uint64_t msecs = self->config.challenge_timeout_usecs / 1000;
    return (double)msecs;
}

/*----------------------------------------------------------------------------*/

/* "userVerification" of the options sent to the browser */
static const char *user_verification(const ov_webauthn *self) {

    return self->config.require_user_verification ? "required" : "preferred";
}

/*----------------------------------------------------------------------------*/

struct outdated {

    ov_webauthn *self;
    uint64_t now_usecs;
    ov_list *keys;
};

static bool catch_outdated(const char *key, ov_value *val, void *data) {

    struct outdated *outdated = data;

    if (!key) return true;

    if (challenge_expired(outdated->self, val, outdated->now_usecs)) {
        char *copy = strdup((const char *)key);
        if (copy && !ov_list_push(outdated->keys, copy)) {
            free(copy);
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* The index of the challenges of a user (self->user_challenges).
 * Caller must hold self->lock. */

static void index_forget(ov_webauthn *self, const ov_value *entry,
                         const char *challenge) {

    const char *user = ov_value_get_string(ov_value_object_get(entry, "user"));
    if (!user || !challenge) return;

    ov_value *of_user = ov_value_object_get(self->user_challenges, user);
    if (!of_user) return;

    ov_value_object_del(of_user, challenge);
    if (0 == ov_value_object_count(of_user))
        ov_value_object_del(self->user_challenges, user);
}

static bool index_add(ov_webauthn *self, const char *user,
                      const char *challenge, uint64_t created_usecs) {

    ov_value *of_user = ov_value_object_get(self->user_challenges, user);

    if (!of_user) {
        of_user = ov_value_object();
        if (!of_user || !ov_value_object_set(self->user_challenges, user,
                                             of_user)) {
            ov_value_free(of_user);
            return false;
        }
    }

    ov_value *created = ov_value_number((double)created_usecs);
    if (!created || !ov_value_object_set(of_user, challenge, created)) {
        ov_value_free(created);
        if (0 == ov_value_object_count(of_user))
            ov_value_object_del(self->user_challenges, user);
        return false;
    }

    return true;
}

/* Takes a challenge out of the store and the index, NULL if unknown.
 * Caller must hold self->lock. */
static ov_value *challenge_remove(ov_webauthn *self, const char *challenge) {

    if (!challenge) return NULL;

    ov_value *entry = ov_value_object_remove(self->challenges, challenge);
    if (entry) index_forget(self, entry, challenge);
    return entry;
}

/* Caller must hold self->lock. */
static void challenge_delete(ov_webauthn *self, const char *challenge) {

    ov_value_free(challenge_remove(self, challenge));
}

/*----------------------------------------------------------------------------*/

static bool drop_outdated(void *item, void *data) {

    char *key = (char *)item;
    // (not the challenge itself: it is valid until it is deleted here)
    ov_log_debug("Delete outdated challenge");
    challenge_delete((ov_webauthn *)data, key);
    return true;
}

/*----------------------------------------------------------------------------*/

static void drop_outdated_challenges_now(ov_webauthn *self) {

    struct outdated outdated = {
        .self = self,
        .now_usecs = monotonic_usecs(),
        .keys = ov_list_create(
            (ov_list_config){.item.free = ov_data_pointer_free}),
    };

    if (!outdated.keys) return;

    ov_value_object_for_each(self->challenges, &outdated, catch_outdated);
    ov_list_for_each(outdated.keys, self, drop_outdated);
    outdated.keys = ov_list_free(outdated.keys);
}

/*----------------------------------------------------------------------------*/

static pthread_mutex_t g_webauthn_lifecycle_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_webauthn_lifecycle_cond = PTHREAD_COND_INITIALIZER;
static ov_webauthn *g_live_webauthn = NULL;

static bool webauthn_is_live_locked(const void *ptr) {
    for (ov_webauthn *cur = g_live_webauthn; cur; cur = cur->lifecycle_next) {
        if (cur == ptr)
            return true;
    }
    return false;
}

static void webauthn_register_live_locked(ov_webauthn *self) {
    if (!self || webauthn_is_live_locked(self))
        return;
    self->lifecycle_next = g_live_webauthn;
    g_live_webauthn = self;
}

static void webauthn_unregister_live_locked(ov_webauthn *self) {
    ov_webauthn **pp = &g_live_webauthn;
    while (*pp) {
        if (*pp == self) {
            *pp = self->lifecycle_next;
            self->lifecycle_next = NULL;
            break;
        }
        pp = &(*pp)->lifecycle_next;
    }
}

static bool drop_outdated_challenges(uint32_t timer, void *userdata) {

    UNUSED(timer);

    pthread_mutex_lock(&g_webauthn_lifecycle_lock);
    if (!webauthn_is_live_locked(userdata)) {
        pthread_mutex_unlock(&g_webauthn_lifecycle_lock);
        return false;
    }
    ov_webauthn *self = ov_webauthn_cast(userdata);
    if (!self || self->freeing) {
        pthread_mutex_unlock(&g_webauthn_lifecycle_lock);
        return false;
    }
    self->timer.challenge_drop = OV_TIMER_INVALID;
    self->active_callbacks++;
    ov_event_loop *loop = self->config.loop;
    pthread_mutex_unlock(&g_webauthn_lifecycle_lock);

    pthread_mutex_lock(&self->lock);
    drop_outdated_challenges_now(self);
    pthread_mutex_unlock(&self->lock);

    pthread_mutex_lock(&g_webauthn_lifecycle_lock);
    bool freeing = self->freeing;
    pthread_mutex_unlock(&g_webauthn_lifecycle_lock);

    uint32_t new_timer = OV_TIMER_INVALID;
    if (!freeing) {
        if (!ov_timer_keep_set(loop, TIMER_INTERVAL_USECS, self,
                               drop_outdated_challenges, &new_timer))
            ov_log_error("Could not rearm timer: challenges expire on use only");
    }

    pthread_mutex_lock(&g_webauthn_lifecycle_lock);
    if (!self->freeing) {
        self->timer.challenge_drop = new_timer;
    } else if (!freeing) {
        /* Freed meanwhile: before the count tells that this is done, self
         * and maybe the loop are gone then */
        pthread_mutex_unlock(&g_webauthn_lifecycle_lock);
        ov_timer_keep_unset(loop, new_timer, self, drop_outdated_challenges);
        pthread_mutex_lock(&g_webauthn_lifecycle_lock);
    }
    if (self->active_callbacks > 0)
        self->active_callbacks--;
    if (self->freeing && (0 == self->active_callbacks))
        pthread_cond_broadcast(&g_webauthn_lifecycle_cond);
    pthread_mutex_unlock(&g_webauthn_lifecycle_lock);

    return true;
}

/*----------------------------------------------------------------------------*/

struct user_challenge_scan {

    ov_webauthn *self;
    const char *user;
    size_t count;
    const char *oldest_key;
    uint64_t oldest_usecs;
    ov_value *stale; // keys of the index without challenge of the user
};

/* Over the index of the challenges of a user: the time of creation is the
 * one of the challenge in the store, a key of the index whose challenge
 * is gone (or of another user) is stale */
static bool scan_user_challenges(const char *key, ov_value *val, void *data) {

    UNUSED(val);
    if (!key || !data) return true;

    struct user_challenge_scan *scan = data;
    const ov_value *entry = ov_value_object_get(scan->self->challenges, key);
    const char *u = ov_value_get_string(ov_value_object_get(entry, "user"));

    if (!u || !ov_string_equal(u, scan->user)) {
        ov_value *k = ov_value_string(key);
        if (k && !ov_value_array_push(scan->stale, k)) ov_value_free(k);
        return true;
    }

    scan->count++;

    double created =
        ov_value_get_number(ov_value_object_get(entry, "created_usecs"));
    uint64_t ts = (isfinite(created) && (created > 0.0) &&
                   (created < 18446744073709551616.0))
                      ? (uint64_t)created
                      : 0;

    if (!scan->oldest_key || (ts < scan->oldest_usecs)) {
        scan->oldest_key = (const char *)key;
        scan->oldest_usecs = ts;
    }

    return true;
}

static bool drop_stale_cb(size_t index, ov_value *val, void *data) {

    UNUSED(index);
    ov_value_object_del((ov_value *)data, ov_value_get_string(val));
    return true;
}

/*----------------------------------------------------------------------------*/

static bool string_in(const ov_value *array, const char *str) {

    size_t count = ov_value_array_count(array);
    for (size_t i = 0; i < count; ++i) {
        const char *item = ov_value_get_string(ov_value_array_get(array, i));
        if (item && str && (0 == strcasecmp(item, str))) return true;
    }
    return false;
}

/* The host of an origin https://<host>[:port] is domain */
static bool origin_of_domain(const char *origin, const char *domain) {

    const char *prefix = "https://";
    size_t prefix_len = strlen(prefix);

    if (!origin || !domain || (0 != strncmp(origin, prefix, prefix_len)))
        return false;

    const char *host = origin + prefix_len;
    size_t len = strlen(domain);
    if ((0 == len) || (0 != strncmp(host, domain, len))) return false;

    return (0 == host[len]) || (':' == host[len]);
}

struct origin_of_domain_scan {

    const char *domain;
    bool found;
};

static bool any_origin_of_domain(size_t index, ov_value *val, void *data) {

    UNUSED(index);
    struct origin_of_domain_scan *scan = data;
    if (origin_of_domain(ov_value_get_string(val), scan->domain))
        scan->found = true;
    return true;
}

/* A challenge for domain is allowed by the configured relying party.
 * Caller must hold self->lock. */
static bool relying_party_allowed(ov_webauthn *self, const char *domain) {

    if (self->rp_ids && !string_in(self->rp_ids, domain)) {
        ov_log_error("WebAuthn: domain %s is not a configured rp_id",
                     ov_string_sanitize(domain));
        return false;
    }

    if (self->allowed_origins) {
        struct origin_of_domain_scan scan = {.domain = domain};
        ov_value_array_for_each(self->allowed_origins, &scan,
                                any_origin_of_domain);
        if (!scan.found) {
            ov_log_error("WebAuthn: no allowed origin of domain %s",
                         ov_string_sanitize(domain));
            return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Creates a challenge, stored in self->challenges.
 * Caller must hold self->lock.
 * @return the challenge, owned by the store */
static const char *create_challenge(ov_webauthn *self, const char *purpose,
                                    const char *user, const char *domain,
                                    const char *user_id) {

    char *challenge = NULL;
    ov_value *store = NULL;

    /* Every request created a challenge, kept for a minute without limit */
    if (ov_value_object_count(self->challenges) >= self->config.max_challenges) {
        drop_outdated_challenges_now(self);
    }

    if (ov_value_object_count(self->challenges) >= self->config.max_challenges) {
        ov_log_error("Too many open WebAuthn challenges");
        goto error;
    }

    if (!relying_party_allowed(self, domain)) goto error;

    /* Enforce per-user pending challenge cap by evicting the user's oldest
     * pending challenge when above MAX_CHALLENGES_PER_USER: of the index of
     * the user's challenges, not of all of them */
    ov_value *of_user = ov_value_object_get(self->user_challenges, user);
    if (ov_value_object_count(of_user) >= MAX_CHALLENGES_PER_USER) {

        struct user_challenge_scan scan = {
            .self = self, .user = user, .stale = ov_value_array()};

        if (!scan.stale) goto error;
        ov_value_object_for_each(of_user, &scan, scan_user_challenges);

        if ((scan.count >= MAX_CHALLENGES_PER_USER) && scan.oldest_key) {
            char *evict = strdup(scan.oldest_key);
            if (evict) {
                challenge_delete(self, evict);
                free(evict);
            }
        }

        // (of_user is gone if the evicted one was its last key)
        of_user = ov_value_object_get(self->user_challenges, user);
        if (of_user) {
            ov_value_array_for_each(scan.stale, of_user, drop_stale_cb);
            if (0 == ov_value_object_count(of_user))
                ov_value_object_del(self->user_challenges, user);
        }
        ov_value_free(scan.stale);
    }

    if (!random_b64url(CHALLENGE_OCTETS, &challenge)) goto error;

    store = ov_value_object();
    uint64_t created_usecs = monotonic_usecs();

    if (!store || !set_new(store, "challenge", ov_value_string(challenge)) ||
        !set_new(store, "user", ov_value_string(user)) ||
        !set_new(store, "domain", ov_value_string(domain)) ||
        !set_new(store, "purpose", ov_value_string(purpose)) ||
        !set_new(store, "created_usecs",
                 ov_value_number((double)created_usecs)))
        goto error;

    if (user_id && !set_new(store, "user_id", ov_value_string(user_id)))
        goto error;

    ov_value *entry = store;

    if (!index_add(self, user, challenge, created_usecs)) goto error;

    if (!ov_value_object_set(self->challenges, challenge, store)) {
        ov_value *of_new = ov_value_object_get(self->user_challenges, user);
        ov_value_object_del(of_new, challenge);
        if (0 == ov_value_object_count(of_new))
            ov_value_object_del(self->user_challenges, user);
        goto error;
    }

    store = NULL;
    challenge = ov_data_pointer_free(challenge);

    return ov_value_get_string(ov_value_pointer_get(entry, "/challenge"));

error:
    store = ov_value_free(store);
    challenge = ov_data_pointer_free(challenge);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* An origin as it is compared: lowercase (scheme and host are without case)
 * and without the default port of https (":443"), as a browser serializes it.
 * false if it does not fit into out. */
static bool normalize_origin(const char *origin, char *out, size_t size) {

    if (!origin || !out || (0 == size) || (strlen(origin) >= size))
        return false;

    size_t len = strlen(origin);
    for (size_t i = 0; i < len; ++i)
        out[i] = (char)tolower((unsigned char)origin[i]);
    out[len] = 0;

    const char *port = ":443";
    size_t port_len = strlen(port);
    if ((len > 8 + port_len) && (0 == strncmp(out, "https://", 8)) &&
        (0 == strcmp(out + len - port_len, port)) &&
        (strchr(out + 8, ':') == out + len - port_len))
        out[len - port_len] = 0;

    return true;
}

static bool check_origin(const char *origin, const char *domain) {

    /* domain is stored lowercase without scheme and port, so the origin
     * must be exactly https://<domain> or https://<domain>:<1..65535> */

    if (!origin || !domain || 0 == domain[0]) return false;

    char data[1024] = {0};
    int r = snprintf(data, sizeof(data), "https://%s", domain);
    if (r < 0 || (size_t)r >= sizeof(data)) return false;

    size_t len = (size_t)r;
    if (0 != strncmp(origin, data, len)) return false;

    const char *rest = origin + len;
    if (0 == rest[0]) return true;
    if (':' != rest[0] || 0 == rest[1]) return false;

    /* Reject leading zeros and out-of-range ports (must be 1..65535) */
    if ('0' == rest[1]) return false;

    uint32_t port = 0;
    for (const char *p = rest + 1; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        port = port * 10 + (uint32_t)(*p - '0');
        if (port > 65535) return false;
    }

    return (port >= 1) && (port <= 65535);
}

/*----------------------------------------------------------------------------*/

/* Takes the challenge of client data out of the store - a challenge is used
 * once, whatever the result: challenges were kept, and could be replayed
 * until they expired. Checks type, purpose, user, age and origin.
 * Caller must hold self->lock.
 * @return the entry of the challenge, owned by the caller */
static ov_value *take_challenge(ov_webauthn *self,
                                     const ov_value *client_data,
                                     const char *type, const char *purpose,
                                     const char *user) {

    ov_value *entry = NULL;

    const char *str = ov_value_get_string(ov_value_pointer_get(client_data, "/type"));
    if (!str || !ov_string_equal(str, type)) {
        ov_log_error("WebAuthn: client data of wrong type");
        goto error;
    }

    str = ov_value_get_string(ov_value_pointer_get(client_data, "/challenge"));
    if (!str) goto error;

    entry = challenge_remove(self, str);

    if (!entry) {
        ov_log_error("WebAuthn: unknown challenge");
        goto error;
    }

    /* The challenge did not know what it was created for: one created for
     * a registration - without password - was taken for a login */
    const char *entry_purpose =
        ov_value_get_string(ov_value_pointer_get(entry, "/purpose"));
    if (!entry_purpose || !ov_string_equal(purpose, entry_purpose)) {
        ov_log_error("WebAuthn: challenge created for another purpose");
        goto error;
    }

    /* The user was taken from the challenge, whoever answered it */
    const char *entry_user = ov_value_get_string(ov_value_pointer_get(entry, "/user"));
    if (!entry_user || !ov_string_equal(user, entry_user)) {
        ov_log_error("WebAuthn: challenge created for another user");
        goto error;
    }

    if (challenge_expired(self, entry, monotonic_usecs())) {
        ov_log_error("WebAuthn: challenge expired");
        goto error;
    }

    str = ov_value_get_string(ov_value_pointer_get(client_data, "/origin"));
    const char *domain = ov_value_get_string(ov_value_pointer_get(entry, "/domain"));

    if (self->rp_ids && !string_in(self->rp_ids, domain)) {
        ov_log_error("WebAuthn: challenge domain %s is no longer an allowed rp_id",
                     ov_string_sanitize(domain));
        goto error;
    }

    // the same origin, however its case and the default port are spelled
    char origin[1024] = {0};
    if (!normalize_origin(str, origin, sizeof(origin)) ||
        !check_origin(origin, domain)) {
        ov_log_error("WebAuthn: wrong origin");
        goto error;
    }

    if (self->allowed_origins && !string_in(self->allowed_origins, origin)) {
        ov_log_error("WebAuthn: origin not allowed");
        goto error;
    }

    const ov_value *cross_origin =
        ov_value_pointer_get(client_data, "/crossOrigin");
    if (cross_origin && !ov_value_is_false(cross_origin)) {
        ov_log_error("WebAuthn: cross origin request refused");
        goto error;
    }

    return entry;
error:
    entry = ov_value_free(entry);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* The decoded client data JSON of a response, raw octets and parsed */
typedef struct {

    uint8_t *raw;
    size_t raw_length;
    ov_value *json;

} client_data;

static void client_data_clear(client_data *cd) {

    cd->raw = ov_data_pointer_free(cd->raw);
    cd->json = ov_value_free(cd->json);
    cd->raw_length = 0;
}

static bool client_data_decode(const ov_value *data, client_data *cd) {

    const char *str = ov_value_get_string(
        ov_value_pointer_get(data, "/response/clientDataJSON"));

    cd->raw = b64url_decode(str, &cd->raw_length);
    if (!cd->raw) return false;

    cd->json = ov_value_json_parse((char *)cd->raw, cd->raw_length, ov_value_config_default(), NULL);
    return ov_value_is_object(cd->json);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      KEYS
 *
 *      ------------------------------------------------------------------------
 */

/* An ES256 public key from its coordinates on P-256, 0 if they are no point
 * of the curve (checked) */
static EVP_PKEY *es256_key(const uint8_t x[32], const uint8_t y[32]) {

    EVP_PKEY *pkey = NULL;
    EVP_PKEY_CTX *ctx = NULL;

    uint8_t point[65] = {0};
    point[0] = 0x04;
    memcpy(point + 1, x, 32);
    memcpy(point + 33, y, 32);

    char group[] = "prime256v1";

    OSSL_PARAM params[] = {
        OSSL_PARAM_utf8_string(OSSL_PKEY_PARAM_GROUP_NAME, group, 0),
        OSSL_PARAM_octet_string(OSSL_PKEY_PARAM_PUB_KEY, point, sizeof(point)),
        OSSL_PARAM_END};

    ctx = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
    if (!ctx) goto done;

    if ((1 != EVP_PKEY_fromdata_init(ctx)) ||
        (1 != EVP_PKEY_fromdata(ctx, &pkey, EVP_PKEY_PUBLIC_KEY, params))) {
        pkey = NULL;
        goto done;
    }

    EVP_PKEY_CTX_free(ctx);

    /* fromdata does not check the point is on the curve */
    ctx = EVP_PKEY_CTX_new_from_pkey(NULL, pkey, NULL);
    if (!ctx || (1 != EVP_PKEY_public_check(ctx))) {
        EVP_PKEY_free(pkey);
        pkey = NULL;
    }

done:
    if (!pkey)
        ERR_clear_error();
    EVP_PKEY_CTX_free(ctx);
    return pkey;
}

/*----------------------------------------------------------------------------*/

/* The ES256 key of a COSE key as stored, 0 if it is none */
static ov_value *cose_to_value(const ov_value *cose) {

    ov_value *out = NULL;
    char *xb64 = NULL;
    char *yb64 = NULL;
    EVP_PKEY *pkey = NULL;

    // Standard COSE Map Keys for ES256

    if (!ov_value_is_object(cose) || (ov_value_object_count(cose) != 5))
        goto error;

    const ov_value *type = ov_value_object_get(cose, "1");
    const ov_value *alg = ov_value_object_get(cose, "3");
    const ov_value *crv = ov_value_object_get(cose, "-1");
    const ov_value *xcbor = ov_value_object_get(cose, "-2");
    const ov_value *ycbor = ov_value_object_get(cose, "-3");

    if (!type || !alg || !crv || !xcbor || !ycbor) goto error;

    // kty EC2, alg ES256, crv P-256
    if (!ov_value_is_int(type) || (2 != ov_value_get_int(type))) goto error;
    if (!ov_value_is_int(alg) || (-7 != ov_value_get_int(alg))) goto error;
    if (!ov_value_is_int(crv) || (1 != ov_value_get_int(crv))) goto error;
    if (!ov_value_is_bytes(xcbor) || !ov_value_is_bytes(ycbor)) goto error;

    size_t len = 0;
    const uint8_t *x = ov_value_get_bytes(xcbor, &len);
    if (!x || (len != 32)) goto error;

    const uint8_t *y = ov_value_get_bytes(ycbor, &len);
    if (!y || (len != 32)) goto error;

    // A point of the curve - garbage was stored as key
    pkey = es256_key(x, y);
    if (!pkey) goto error;

    xb64 = b64url_encode(x, 32);
    yb64 = b64url_encode(y, 32);
    if (!xb64 || !yb64) goto error;

    out = ov_value_object();
    if (!out) goto error;

    if (!set_new(out, "type", ov_value_number(2)) ||
        !set_new(out, "alg", ov_value_number(-7)) ||
        !set_new(out, "crv", ov_value_number(1)) ||
        !set_new(out, "x", ov_value_string(xb64)) ||
        !set_new(out, "y", ov_value_string(yb64)))
        goto error;

    xb64 = ov_data_pointer_free(xb64);
    yb64 = ov_data_pointer_free(yb64);
    EVP_PKEY_free(pkey);
    return out;

error:
    out = ov_value_free(out);
    xb64 = ov_data_pointer_free(xb64);
    yb64 = ov_data_pointer_free(yb64);
    EVP_PKEY_free(pkey);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* The key of a stored credential */
static EVP_PKEY *stored_key(const ov_value *key_data) {

    EVP_PKEY *pkey = NULL;
    size_t xlen = 0;
    size_t ylen = 0;

    const ov_value *cert = ov_value_object_get(key_data, "certificate");

    if ((-7 != ov_value_get_number(ov_value_pointer_get(cert, "/alg"))) ||
        (2 != ov_value_get_number(ov_value_pointer_get(cert, "/type"))) ||
        (1 != ov_value_get_number(ov_value_pointer_get(cert, "/crv"))))
        return NULL;

    uint8_t *x =
        b64url_decode(ov_value_get_string(ov_value_pointer_get(cert, "/x")), &xlen);
    uint8_t *y =
        b64url_decode(ov_value_get_string(ov_value_pointer_get(cert, "/y")), &ylen);

    // A failed decode was copied from 0
    if (x && y && (32 == xlen) && (32 == ylen)) {
        pkey = es256_key(x, y);
    }

    x = ov_data_pointer_free(x);
    y = ov_data_pointer_free(y);
    return pkey;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_webauthn *ov_webauthn_create(ov_webauthn_config config) {

    ov_webauthn *self = NULL;

    /* Neither was checked: the first request crashed */
    if (!config.loop || !config.db) {
        ov_log_error("WebAuthn needs a loop and a db");
        goto error;
    }

    self = calloc(1, sizeof(ov_webauthn));
    if (!self) goto error;

    self->magic_bytes = OV_WEBAUTHN_MAGIC_BYTES;
    if (0 != pthread_mutex_init(&self->lock, NULL)) goto error;
    self->lock_init = true;

    self->config = config;
    self->timer.challenge_drop = OV_TIMER_INVALID;

    self->config.challenge_timeout_usecs =
        OV_OR_DEFAULT(config.challenge_timeout_usecs,
                      OV_WEBAUTHN_DEFAULT_CHALLENGE_TIMEOUT_USECS);
    if (self->config.challenge_timeout_usecs >
        OV_WEBAUTHN_MAX_CHALLENGE_TIMEOUT_USECS)
        self->config.challenge_timeout_usecs =
            OV_WEBAUTHN_MAX_CHALLENGE_TIMEOUT_USECS;
    self->config.max_challenges =
        OV_OR_DEFAULT(config.max_challenges, OV_WEBAUTHN_DEFAULT_MAX_CHALLENGES);
    if (self->config.max_challenges > OV_WEBAUTHN_MAX_CHALLENGES_CAP)
        self->config.max_challenges = OV_WEBAUTHN_MAX_CHALLENGES_CAP;

    const char *rp = (config.rp_name && config.rp_name[0])
                         ? config.rp_name
                         : OV_WEBAUTHN_DEFAULT_RP_NAME;
    self->rp_name = strdup(rp);
    self->config.rp_name = self->rp_name;

    self->challenges = ov_value_object();
    self->user_challenges = ov_value_object();

    if (!self->rp_name || !self->challenges || !self->user_challenges)
        goto error;

    pthread_mutex_lock(&g_webauthn_lifecycle_lock);
    webauthn_register_live_locked(self);
    pthread_mutex_unlock(&g_webauthn_lifecycle_lock);

    self->timer.challenge_drop = ov_event_loop_timer_set(
        self->config.loop, TIMER_INTERVAL_USECS, self, drop_outdated_challenges);

    if (OV_TIMER_INVALID == self->timer.challenge_drop) goto error;

    /* The CBOR limits were configured here - for the whole process, every
     * user of ov_cbor. The inputs are limited by MAX_INPUT_CHARS instead. */

    return self;
error:
    ov_webauthn_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_webauthn *ov_webauthn_free(ov_webauthn *self) {

    if (!ov_webauthn_cast(self)) return self;

    pthread_mutex_lock(&g_webauthn_lifecycle_lock);
    webauthn_unregister_live_locked(self);
    self->freeing = true;
    uint32_t timer_id = self->timer.challenge_drop;
    self->timer.challenge_drop = OV_TIMER_INVALID;
    pthread_mutex_unlock(&g_webauthn_lifecycle_lock);

    /* Unset timer outside locks so any in-flight callback can finish cleanly
     * without deadlocking. */
    ov_timer_keep_unset(self->config.loop, timer_id, self,
                        drop_outdated_challenges);

    /* Wait for any already-entered timer callback to finish, and clear magic
     * under g_webauthn_lifecycle_lock before destroying self->lock. */
    pthread_mutex_lock(&g_webauthn_lifecycle_lock);
    while (self->active_callbacks > 0) {
        pthread_cond_wait(&g_webauthn_lifecycle_cond,
                          &g_webauthn_lifecycle_lock);
    }
    self->magic_bytes = 0;
    pthread_mutex_unlock(&g_webauthn_lifecycle_lock);

    if (self->lock_init) {
        pthread_mutex_destroy(&self->lock);
        self->lock_init = false;
    }

    self->challenges = ov_value_free(self->challenges);
    self->user_challenges = ov_value_free(self->user_challenges);
    self->rp_ids = ov_value_free(self->rp_ids);
    self->allowed_origins = ov_value_free(self->allowed_origins);
    self->rp_name = ov_data_pointer_free(self->rp_name);

    self = ov_data_pointer_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_webauthn *ov_webauthn_cast(const void *data) {

    if (!data) goto error;

    if (ov_magic_u16(data) == OV_WEBAUTHN_MAGIC_BYTES)
        return (ov_webauthn *)data;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* A copy of the strings of val (a string or an array of strings) as an
 * array, each lowercase if lower, NULL in *out for none. false for a value
 * which is neither, an empty string or one longer than max. */
static bool string_list_of(const ov_value *val, bool lower, size_t max,
                           ov_value **out) {

    *out = NULL;
    if (!val) return true;

    ov_value *list = ov_value_array();
    if (!list) return false;

    size_t count = ov_value_is_array(val) ? ov_value_array_count(val) : 1;
    if (!ov_value_is_array(val) && !ov_value_get_string(val)) goto error;

    for (size_t i = 0; i < count; ++i) {

        const ov_value *item =
            ov_value_is_array(val) ? ov_value_array_get(val, i) : val;
        const char *str = ov_value_get_string(item);
        if (!str || !str[0] || (strlen(str) > max)) goto error;

        ov_value *copy = ov_value_string(str);
        if (!copy) goto error;

        if (lower) {
            char *c = (char *)ov_value_get_string(copy); // our own copy
            for (; c && *c; ++c)
                *c = (char)tolower((unsigned char)*c);
        }

        if (!ov_value_array_push(list, copy)) {
            ov_value_free(copy);
            goto error;
        }
    }

    if (0 == ov_value_array_count(list)) goto error;

    *out = list;
    return true;
error:
    ov_value_free(list);
    return false;
}

static bool valid_rp_id(size_t index, ov_value *val, void *data) {

    UNUSED(index);
    UNUSED(data);
    char norm[MAX_DOMAIN_CHARS + 1] = {0};
    return normalize_domain(ov_value_get_string(val), norm, sizeof(norm));
}

static bool valid_origin(size_t index, ov_value *val, void *data) {

    ov_value *origins = data;

    /* https://<host>[:port], nothing else: the origin of a browser */
    const char *origin = ov_value_get_string(val);
    if (!origin || (0 != strncmp(origin, "https://", 8))) return false;

    char host[MAX_DOMAIN_CHARS + 1] = {0};
    const char *colon = strchr(origin + 8, ':');
    size_t len = colon ? (size_t)(colon - origin - 8) : strlen(origin + 8);
    if ((0 == len) || (len > MAX_DOMAIN_CHARS)) return false;
    memcpy(host, origin + 8, len);

    char norm[MAX_DOMAIN_CHARS + 1] = {0};
    if (!normalize_domain(host, norm, sizeof(norm))) return false;
    if (!colon) return true;

    if (!check_origin(origin, norm)) return false;

    /* The default port is no part of the origin a browser tells: an entry
     * with ":443" never matched. Replace the element cleanly so ov_value.size
     * matches strlen(). */
    if (0 == strcmp(colon, ":443")) {
        char stripped[MAX_DOMAIN_CHARS + 16] = {0};
        size_t slen = (size_t)(colon - origin);
        if (slen >= sizeof(stripped)) return false;
        memcpy(stripped, origin, slen);
        stripped[slen] = '\0';
        ov_value *rep = ov_value_string(stripped);
        if (!rep) return false;
        if (!ov_value_array_set(origins, index, rep)) {
            ov_value_free(rep);
            return false;
        }
    }

    return true;
}

bool ov_webauthn_set_relying_party(ov_webauthn *self, const ov_value *input) {

    if (!ov_webauthn_cast(self)) return false;

    const ov_value *conf = ov_value_object_get(input, "webauthn");
    if (!conf) conf = input;

    ov_value *rp_ids = NULL;
    ov_value *origins = NULL;

    if (!string_list_of(ov_value_object_get(conf, "rp_id"), true,
                        MAX_DOMAIN_CHARS, &rp_ids) ||
        !string_list_of(ov_value_object_get(conf, "allowed_origins"), true,
                        MAX_DOMAIN_CHARS + 14, &origins) ||
        (rp_ids && !ov_value_array_for_each(rp_ids, NULL, valid_rp_id)) ||
        (origins && !ov_value_array_for_each(origins, origins, valid_origin))) {
        ov_log_error("WebAuthn: invalid rp_id or allowed_origins");
        ov_value_free(rp_ids);
        ov_value_free(origins);
        return false;
    }

    pthread_mutex_lock(&self->lock);
    ov_value_free(self->rp_ids);
    ov_value_free(self->allowed_origins);
    self->rp_ids = rp_ids;
    self->allowed_origins = origins;
    pthread_mutex_unlock(&self->lock);

    return true;
}

/*----------------------------------------------------------------------------*/

ov_webauthn_config ov_webauthn_config_from_value(const ov_value *input) {

    ov_webauthn_config config = {0};

    const ov_value *conf = ov_value_object_get(input, "webauthn");
    if (!conf) conf = input;

    /* Nothing was read */

    config.rp_name = ov_value_get_string(ov_value_pointer_get(conf, "/rp_name"));

    double timeout_secs =
        ov_value_get_number(ov_value_pointer_get(conf, "/challenge_timeout_secs"));

    if ((0 < timeout_secs) && (timeout_secs < 86400)) {
        config.challenge_timeout_usecs = (uint64_t)(timeout_secs * 1000 * 1000);
    }

    double max = ov_value_get_number(ov_value_pointer_get(conf, "/max_challenges"));

    if (isfinite(max) && (1.0 <= max) &&
        (max <= OV_WEBAUTHN_MAX_CHALLENGES_CAP)) {
        config.max_challenges = (size_t)max;
    }

    config.require_user_verification = ov_value_is_true(
        ov_value_pointer_get(conf, "/require_user_verification"));

    return config;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      REGISTRATION
 *
 *      ------------------------------------------------------------------------
 */

static bool add_credential_id(const char *key, ov_value *val, void *data) {

    if (!key) return true;
    UNUSED(val);

    ov_value *arr = ov_value_cast(data);
    ov_value *out = ov_value_object();

    if (!ov_value_array_push(arr, out)) {
        out = ov_value_free(out);
        return false;
    }

    if (!set_new(out, "type", ov_value_string("public-key")) ||
        !set_new(out, "id", ov_value_string((char *)key)))
        return false;
    return true;
}

/*----------------------------------------------------------------------------*/

static ov_value *credential_list(ov_value *userdata) {

    ov_value *arr = ov_value_array();
    ov_value *auth = credentials_of(userdata, false);

    if (arr && auth && !ov_value_object_for_each(auth, arr, add_credential_id)) {
        arr = ov_value_free(arr);
    }

    return arr;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_webauthn_create_registration_challenge(ov_webauthn *self,
                                                         const char *username,
                                                         const char *domain) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *userdata = NULL;
    char *new_user_id = NULL;
    char norm_domain[MAX_DOMAIN_CHARS + 1] = {0};
    char *stored_challenge = NULL;
    bool locked = false;

    if (!ov_webauthn_cast(self) || !username || !username[0] ||
        !normalize_domain(domain, norm_domain, sizeof(norm_domain)))
        goto error;

    userdata = get_user_data(self, username);
    if (!userdata) goto error;

    /* The user handle was a new UUID each time, never stored. It is
     * stored with the first credential now. */
    const char *userid =
        ov_value_get_string(ov_value_object_get(userdata, KEY_USER_ID));

    if (!userid) {
        if (!random_b64url(USER_ID_OCTETS, &new_user_id)) goto error;
        userid = new_user_id;
    }

    pthread_mutex_lock(&self->lock);
    locked = true;

    const char *challenge = create_challenge(self, PURPOSE_REGISTER, username,
                                             norm_domain, userid);

    if (!challenge) goto error;
    stored_challenge = strdup(challenge);
    if (!stored_challenge) {
        challenge_delete(self, challenge);
        goto error;
    }
    pthread_mutex_unlock(&self->lock);
    locked = false;

    out = ov_value_object();
    if (!out) goto error;

    ov_value *rp = NULL;
    ov_value *user = NULL;
    ov_value *params = NULL;

    if (!set_new(out, "rp", (rp = ov_value_object())) ||
        !set_new(out, "user", (user = ov_value_object())) ||
        !set_new(out, "pubKeyCredParams", (params = ov_value_array())) ||
        !set_new(out, "excludeCredentials", credential_list(userdata)))
        goto error;

    val = ov_value_object();
    if (!val || !ov_value_array_push(params, val)) goto error;
    ov_value *param = val;
    val = NULL; /* owned by params -> out */

    if (!set_new(out, "challenge", ov_value_string(stored_challenge)) ||
        !set_new(rp, "name", ov_value_string(self->rp_name)) ||
        !set_new(rp, "id", ov_value_string(norm_domain)) ||
        !set_new(user, "id", ov_value_string(userid)) ||
        !set_new(user, "name", ov_value_string(username)) ||
        !set_new(user, "displayName", ov_value_string(username)) ||
        !set_new(param, "type", ov_value_string("public-key")) ||
        !set_new(param, "alg", ov_value_number(-7)) ||
        !set_new(out, "attestation", ov_value_string("none")) ||
        !set_new(out, "timeout",
                 ov_value_number(timeout_msecs(self))))
        goto error;

    // (as before without: the default of the client is "preferred")
    if (self->config.require_user_verification) {

        ov_value *selection = ov_value_object();
        if (!set_new(out, "authenticatorSelection", selection) ||
            !set_new(selection, "userVerification",
                     ov_value_string(user_verification(self))))
            goto error;
    }

    stored_challenge = ov_data_pointer_free(stored_challenge);
    new_user_id = ov_data_pointer_free(new_user_id);
    userdata = ov_value_free(userdata);
    return out;
error:
    if (locked) {
        pthread_mutex_unlock(&self->lock);
    }
    if (stored_challenge) {
        pthread_mutex_lock(&self->lock);
        challenge_delete(self, stored_challenge);
        pthread_mutex_unlock(&self->lock);
    }
    stored_challenge = ov_data_pointer_free(stored_challenge);
    val = ov_value_free(val);
    new_user_id = ov_data_pointer_free(new_user_id);
    userdata = ov_value_free(userdata);
    out = ov_value_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

typedef struct {

    uint8_t rp_id_hash[32];
    uint8_t flags;
    uint32_t sign_count;

    // attested credential data
    uint8_t aaguid[16];
    const uint8_t *credential_id;
    size_t credential_id_length;
    const uint8_t *cose;
    size_t cose_length;

} auth_data;

/* Parses authenticator data: lengths are checked before each read, the
 * credential ID has 1 to MAX_CREDENTIAL_ID_OCTETS octets and is followed by
 * a COSE key. Extensions must be one CBOR map. */
static bool parse_auth_data(const uint8_t *bytes, size_t length,
                            bool attested, auth_data *out) {

    if (!bytes || (length < AUTH_DATA_MIN_OCTETS)) return false;

    memcpy(out->rp_id_hash, bytes, 32);
    out->flags = bytes[32];
    out->sign_count = uint32_from_be(bytes + 33);

    if (!attested) {
        if (out->flags & FLAG_ATTESTED_DATA) return false;
        if (!(out->flags & FLAG_EXTENSIONS)) {
            if (length != AUTH_DATA_MIN_OCTETS) return false;
            return true;
        }
        /* ED flag set: trailing bytes must be a valid CBOR map (extensions) */
        if (length <= AUTH_DATA_MIN_OCTETS) return false;
        size_t ext_len = length - AUTH_DATA_MIN_OCTETS;
        size_t ext_consumed = 0;
        ov_value_config ext_cfg = ov_value_config_default();
        ext_cfg.options.allow_int_map_keys = true;
        ov_value *ext = ov_value_cbor_parse(bytes + AUTH_DATA_MIN_OCTETS,
                                            ext_len, ext_cfg, &ext_consumed,
                                            NULL);
        bool valid_ext =
            ext && ov_value_is_object(ext) && (ext_consumed == ext_len);
        ov_value_free(ext);
        return valid_ext;
    }

    if (!(out->flags & FLAG_ATTESTED_DATA)) return false;

    if (length < ATTESTED_DATA_MIN_OCTETS) return false;

    memcpy(out->aaguid, bytes + AUTH_DATA_MIN_OCTETS, 16);

    const uint8_t *ptr = bytes + AUTH_DATA_MIN_OCTETS + 16;
    size_t id_length = ((size_t)ptr[0] << 8) | (size_t)ptr[1];
    ptr += 2;

    size_t rest = length - ATTESTED_DATA_MIN_OCTETS;

    if ((0 == id_length) || (MAX_CREDENTIAL_ID_OCTETS < id_length) ||
        (rest <= id_length))
        return false;

    out->credential_id = ptr;
    out->credential_id_length = id_length;
    out->cose = ptr + id_length;
    out->cose_length = rest - id_length;

    return true;
}

/*----------------------------------------------------------------------------*/

/* require_uv: the user must be verified too (require_user_verification) */
static bool check_rp(const auth_data *ad, const char *domain,
                        bool require_uv) {

    uint8_t expected[32] = {0};
    rp_id_hash_of(domain, expected);

    if (0 != CRYPTO_memcmp(expected, ad->rp_id_hash, 32)) {
        ov_log_error("WebAuthn: authenticator data of another relying party");
        return false;
    }

    if (!(ad->flags & FLAG_USER_PRESENT)) {
        ov_log_error("WebAuthn: user not present");
        return false;
    }

    if (require_uv && !(ad->flags & FLAG_USER_VERIFIED)) {
        ov_log_error("WebAuthn: user not verified");
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Checks the attestation object, returns the new credential as stored and
 * its ID */
static ov_value *credential_from_attestation(const char *data,
                                                const char *domain,
                                                bool require_uv,
                                                char **credential_id_b64) {

    uint8_t *attestation = NULL;
    size_t attestation_length = 0;
    ov_value *cbor = NULL;
    ov_value *cose = NULL;
    ov_value *credential = NULL;
    ov_value *cert = NULL;
    char *rp_hash_b64 = NULL;
    char *aaguid_b64 = NULL;

    attestation = b64url_decode(data, &attestation_length);
    if (!attestation) goto error;

    size_t att_consumed = 0;
    cbor = ov_value_cbor_parse(attestation, attestation_length,
                               ov_value_config_default(), &att_consumed, NULL);
    if (!cbor || (att_consumed != attestation_length) ||
        !ov_value_is_object(cbor))
        goto error;

    const ov_value *fmt = ov_value_object_get(cbor, "fmt");
    const ov_value *att_stmt = ov_value_object_get(cbor, "attStmt");
    const ov_value *auth_data_cbor = ov_value_object_get(cbor, "authData");

    if (!fmt || !att_stmt || !auth_data_cbor) goto error;

    /* "none" exactly: the comparison took the length of the input - "" was
     * accepted, longer strings read beyond "none" */
    if (!ov_value_is_string(fmt) || (4 != ov_value_get_string_len(fmt)) ||
        (0 != memcmp(ov_value_get_string(fmt), "none", 4)))
        goto error;

    if (!ov_value_is_object(att_stmt) || (0 != ov_value_object_count(att_stmt)))
        goto error;

    size_t bytes_length = 0;
    const uint8_t *bytes = ov_value_get_bytes(auth_data_cbor, &bytes_length);
    if (!ov_value_is_bytes(auth_data_cbor) || !bytes)
        goto error;

    auth_data ad = {0};

    if (!parse_auth_data(bytes, bytes_length, true, &ad)) {
        ov_log_error("WebAuthn: invalid authenticator data");
        goto error;
    }

    // The hash was stored as sent, unchecked, and compared to at login
    if (!check_rp(&ad, domain, require_uv)) goto error;

    /* Parse COSE public key; if ED (FLAG_EXTENSIONS) is set, a CBOR map of
     * authenticator extensions follows immediately after the COSE key. */
    ov_value_config cose_cfg = ov_value_config_default();
    cose_cfg.options.allow_int_map_keys = true;

    size_t consumed = 0;
    cose = ov_value_cbor_parse(ad.cose, ad.cose_length, cose_cfg, &consumed,
                               NULL);
    if (!cose) goto error;

    if (ad.flags & FLAG_EXTENSIONS) {
        if (consumed >= ad.cose_length) {
            ov_log_error("WebAuthn: ED flag set without extension data");
            goto error;
        }
        size_t ext_len = ad.cose_length - consumed;
        size_t ext_consumed = 0;
        ov_value *ext = ov_value_cbor_parse(ad.cose + consumed, ext_len,
                                            cose_cfg, &ext_consumed, NULL);
        bool valid_ext =
            ext && ov_value_is_object(ext) && (ext_consumed == ext_len);
        ov_value_free(ext);
        if (!valid_ext) {
            ov_log_error("WebAuthn: invalid CBOR authenticator extensions");
            goto error;
        }
    } else if (consumed != ad.cose_length) {
        ov_log_error("WebAuthn: unexpected trailing bytes after COSE key");
        goto error;
    }

    cert = cose_to_value(cose);
    if (!cert) {
        ov_log_error("WebAuthn: no valid ES256 key");
        goto error;
    }

    *credential_id_b64 = b64url_encode(ad.credential_id, ad.credential_id_length);
    rp_hash_b64 = b64url_encode(ad.rp_id_hash, 32);
    aaguid_b64 = b64url_encode(ad.aaguid, 16);

    if (!*credential_id_b64 || !rp_hash_b64 || !aaguid_b64) goto error;

    credential = ov_value_object();

    if (!credential ||
        !set_new(credential, "sign_count", ov_value_number(ad.sign_count)) ||
        !set_new(credential, "credential_id",
                 ov_value_string(*credential_id_b64)) ||
        !set_new(credential, "rp_id_hash", ov_value_string(rp_hash_b64)) ||
        !set_new(credential, "aaguid", ov_value_string(aaguid_b64)) ||
        !ov_value_object_set(credential, "certificate", cert)) {
        goto error;
    }

    cert = NULL;
    goto done;

error:
    credential = ov_value_free(credential);
    *credential_id_b64 = ov_data_pointer_free(*credential_id_b64);
done:
    cert = ov_value_free(cert);
    rp_hash_b64 = ov_data_pointer_free(rp_hash_b64);
    aaguid_b64 = ov_data_pointer_free(aaguid_b64);
    attestation = ov_data_pointer_free(attestation);
    cbor = ov_value_free(cbor);
    cose = ov_value_free(cose);
    return credential;
}

/*----------------------------------------------------------------------------*/

bool ov_webauthn_process_registration_challenge_ex(
    ov_webauthn *self, const char *user, const ov_value *data,
    bool require_first_enrolment) {

    bool result = false;
    bool db_locked = false;
    client_data cd = {0};
    ov_value *challenge = NULL;
    ov_value *userdata = NULL;
    ov_value *credential = NULL;
    char *credential_id = NULL;

    if (!ov_webauthn_cast(self) || !user || !user[0] || !data) goto done;

    if (!client_data_decode(data, &cd)) goto done;

    pthread_mutex_lock(&self->lock);
    challenge =
        take_challenge(self, cd.json, "webauthn.create", PURPOSE_REGISTER, user);
    pthread_mutex_unlock(&self->lock);
    if (!challenge) goto done;

    const char *domain = ov_value_get_string(ov_value_pointer_get(challenge, "/domain"));

    credential = credential_from_attestation(
        ov_value_get_string(ov_value_pointer_get(data, "/response/attestationObject")),
        domain, self->config.require_user_verification, &credential_id);

    if (!credential) goto done;

    const char *json_id = ov_value_get_string(ov_value_pointer_get(data, "/id"));
    if (!json_id || !ov_string_equal(json_id, credential_id)) {
        ov_log_error("WebAuthn: registration id does not match attestation "
                     "credential_id");
        goto done;
    }

    // changed, and stored again, below
    db_locked = ov_vocs_db_lock(self->config.db);
    if (!db_locked) goto done;

    userdata = get_user_data(self, user);
    if (!userdata) goto done;

    ov_value *auth = credentials_of(userdata, true);
    if (!auth) goto done;

    if (require_first_enrolment && (0 < ov_value_object_count(auth))) {
        ov_log_error("WebAuthn: user already has credentials registered");
        goto done;
    }

    if (require_first_enrolment && !ov_webauthn_user_may_enrol(self, user)) {
        ov_log_error("WebAuthn: first registration of a user without the "
                     "allowance of an admin (" OV_WEBAUTHN_KEY_ENROL ")");
        goto done;
    }

    if (ov_value_object_count(auth) >= MAX_CREDENTIALS_PER_USER) {
        ov_log_error("WebAuthn: maximum credentials per user reached");
        goto done;
    }

    // An existing credential was overwritten, its counter reset
    if (ov_value_object_get(auth, credential_id)) {
        ov_log_error("WebAuthn: credential registered already");
        goto done;
    }

    /* Not registered for any other user either (WebAuthn 7.1, step 22):
     * a credential is the one of one account */
    char pointer[OV_WEBAUTHN_CREDENTIAL_POINTER_MAX] = {0};
    int n = snprintf(pointer, sizeof(pointer), "/%s/%s", KEY_AUTH,
                     credential_id);
    if ((0 > n) || ((size_t)n >= sizeof(pointer))) goto done;

    bool find_err = false;
    char *other =
        ov_vocs_db_find_user_data_ex(self->config.db, pointer, &find_err);
    if (find_err || other) {
        ov_log_error(find_err ? "WebAuthn: failed to check credential uniqueness"
                              : "WebAuthn: credential registered for another user");
        free(other);
        goto done;
    }

    if (!ov_value_object_set(auth, credential_id, credential)) goto done;
    credential = NULL;

    if (!ov_value_object_get(userdata, KEY_USER_ID)) {

        const char *user_id =
            ov_value_get_string(ov_value_pointer_get(challenge, "/user_id"));

        if (!user_id || !set_new(userdata, KEY_USER_ID, ov_value_string(user_id)))
            goto done;
    }

    if (!ov_vocs_db_set_user_data(self->config.db, user, userdata)) {
        ov_log_error("WebAuthn: could not store credential");
        goto done;
    }

    result = true;
done:
    if (db_locked) ov_vocs_db_unlock(self->config.db);

    // the credential is saved now, not with the next snapshot
    if (result && !ov_vocs_db_save_state(self->config.db)) {
        ov_log_error("WebAuthn: could not save the credential");
        /* Roll back the newly added in-memory credential so state matches disk */
        if (ov_vocs_db_lock(self->config.db)) {
            ov_value *rb = get_user_data(self, user);
            ov_value *rb_auth = credentials_of(rb, false);
            if (rb_auth && credential_id) {
                ov_value_object_del(rb_auth, credential_id);
                ov_vocs_db_set_user_data(self->config.db, user, rb);
            }
            ov_value_free(rb);
            ov_vocs_db_unlock(self->config.db);
        }
        result = false;
    }

    /* Allowed once: the next one is registered with the first one only.
     * Deleted once the credential is saved - a first one which is not keeps
     * the allowance - and with the DB unlocked: the deletion saves auth,
     * which waits for the persistance, whose snapshot waits for the DB.
     * Another first enrolment meanwhile finds the credential and fails. */
    if (result && require_first_enrolment &&
        !ov_vocs_db_delete_entity_key(self->config.db, OV_VOCS_DB_USER, user,
                                      OV_WEBAUTHN_KEY_ENROL))
        ov_log_error("WebAuthn: allowance of the first registration of a "
                     "user not deleted (" OV_WEBAUTHN_KEY_ENROL ")");

    client_data_clear(&cd);
    challenge = ov_value_free(challenge);
    userdata = ov_value_free(userdata);
    credential = ov_value_free(credential);
    credential_id = ov_data_pointer_free(credential_id);
    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_webauthn_process_registration_challenge(ov_webauthn *self,
                                                const char *user,
                                                const ov_value *data) {

    return ov_webauthn_process_registration_challenge_ex(self, user, data,
                                                         false);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      LOGIN
 *
 *      ------------------------------------------------------------------------
 */

bool ov_webauthn_user_has_credentials(ov_webauthn *self, const char *user) {

    if (!ov_webauthn_cast(self) || !user || !user[0]) return false;

    ov_value *userdata = get_user_data(self, user);
    ov_value *auth = credentials_of(userdata, false);
    bool result = (auth && (0 < ov_value_object_count(auth)));
    userdata = ov_value_free(userdata);
    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_webauthn_user_may_enrol(ov_webauthn *self, const char *user) {

    if (!ov_webauthn_cast(self) || !user || !user[0]) return false;

    ov_value *enrol = ov_vocs_db_get_entity_key(
        self->config.db, OV_VOCS_DB_USER, user, OV_WEBAUTHN_KEY_ENROL);

    bool result = ov_value_is_true(enrol);
    ov_value_free(enrol);
    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_webauthn_remove_credentials(ov_webauthn *self, const char *user) {

    if (!ov_webauthn_cast(self) || !user || !user[0]) return false;

    ov_vocs_db *db = self->config.db;
    bool result = false;
    ov_value *former = NULL;

    if (!ov_vocs_db_lock(db)) return false;

    if (ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, user)) {

        ov_value *userdata = get_user_data(self, user);
        former = ov_value_object_remove(userdata, KEY_AUTH);

        // (the id of the user is kept: it is no secret, and no key)
        result = !former || ov_vocs_db_set_user_data(db, user, userdata);
        ov_value_free(userdata);
    }

    ov_vocs_db_unlock(db);

    if (result && former && !ov_vocs_db_save_state(db)) {

        ov_log_error("WebAuthn: could not save the removal of credentials");
        result = false;

        // as it is on disk, unless another one was registered meanwhile
        if (ov_vocs_db_lock(db)) {

            ov_value *userdata = get_user_data(self, user);

            if (userdata && !ov_value_object_get(userdata, KEY_AUTH) &&
                ov_value_object_set(userdata, KEY_AUTH, former)) {
                former = NULL;
                ov_vocs_db_set_user_data(db, user, userdata);
            }

            ov_value_free(userdata);
            ov_vocs_db_unlock(db);
        }
    }

    /* An admin removes them: the next one is registered as the first one.
     * (Not if they are kept, as one which could not be saved.) */
    if (result) {
        ov_value *yes = ov_value_true();
        result = ov_vocs_db_update_entity_key(db, OV_VOCS_DB_USER, user,
                                              OV_WEBAUTHN_KEY_ENROL, yes);
        ov_value_free(yes);
    }

    ov_value_free(former);
    return result;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_webauthn_create_login_challenge(ov_webauthn *self,
                                                  const char *user,
                                                  const char *domain) {

    ov_value *out = NULL;
    ov_value *arr = NULL;
    ov_value *userdata = NULL;
    char norm_domain[MAX_DOMAIN_CHARS + 1] = {0};
    char *stored_challenge = NULL;
    bool locked = false;

    if (!ov_webauthn_cast(self) || !user || !user[0] ||
        !normalize_domain(domain, norm_domain, sizeof(norm_domain)))
        goto error;

    userdata = get_user_data(self, user);
    if (!userdata) goto error;

    arr = credential_list(userdata);
    if (!arr || (0 == ov_value_array_count(arr))) goto error;

    pthread_mutex_lock(&self->lock);
    locked = true;

    const char *challenge =
        create_challenge(self, PURPOSE_LOGIN, user, norm_domain, NULL);
    if (!challenge) goto error;
    stored_challenge = strdup(challenge);
    if (!stored_challenge) {
        challenge_delete(self, challenge);
        goto error;
    }
    pthread_mutex_unlock(&self->lock);
    locked = false;

    out = ov_value_object();

    if (!out || !ov_value_object_set(out, "allowCredentials", arr)) goto error;
    arr = NULL;

    if (!set_new(out, "challenge", ov_value_string(stored_challenge)) ||
        !set_new(out, "rpId", ov_value_string(norm_domain)) ||
        !set_new(out, "userVerification",
                 ov_value_string(user_verification(self))) ||
        !set_new(out, "timeout",
                 ov_value_number(timeout_msecs(self))))
        goto error;

    stored_challenge = ov_data_pointer_free(stored_challenge);
    ov_value_free(userdata);
    return out;
error:
    if (locked) {
        pthread_mutex_unlock(&self->lock);
    }
    if (stored_challenge) {
        pthread_mutex_lock(&self->lock);
        challenge_delete(self, stored_challenge);
        pthread_mutex_unlock(&self->lock);
    }
    stored_challenge = ov_data_pointer_free(stored_challenge);
    ov_value_free(arr);
    ov_value_free(userdata);
    ov_value_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* Verifies the DER signature (base64url, decoded here) over the octets of
 * authenticatorData || SHA-256(clientDataJSON). Any failure is false. */
static bool check_signature(EVP_PKEY *pkey, const uint8_t *auth_bytes,
                            size_t auth_length, const client_data *cd,
                            const char *signature_b64) {

    bool result = false;
    EVP_MD_CTX *md_ctx = NULL;
    uint8_t *msg = NULL;
    size_t sig_length = 0;

    uint8_t *sig = b64url_decode(signature_b64, &sig_length);

    if (!sig || (0 == sig_length) || (MAX_SIGNATURE_OCTETS < sig_length))
        goto done;

    msg = calloc(1, auth_length + 32);
    if (!msg) goto done;

    memcpy(msg, auth_bytes, auth_length);
    SHA256(cd->raw, cd->raw_length, msg + auth_length);

    md_ctx = EVP_MD_CTX_new();
    if (!md_ctx) goto done;

    if (1 != EVP_DigestVerifyInit(md_ctx, NULL, EVP_sha256(), NULL, pkey))
        goto done;

    // WebAuthn ES256 signatures are DER encoded, as OpenSSL expects them
    result = (1 == EVP_DigestVerify(md_ctx, sig, sig_length, msg,
                                    auth_length + 32));

    if (!result) {
        ov_log_error("WebAuthn: signature verification failed");
    }

done:
    if (!result)
        ERR_clear_error();
    EVP_MD_CTX_free(md_ctx);
    msg = ov_data_pointer_free(msg);
    sig = ov_data_pointer_free(sig);
    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_webauthn_process_login_challenge(ov_webauthn *self, const char *user,
                                         const ov_value *data) {

    bool result = false;
    bool db_locked = false;
    bool counter_changed = false;
    client_data cd = {0};
    ov_value *challenge = NULL;
    ov_value *userdata = NULL;
    uint8_t *auth_bytes = NULL;
    size_t auth_length = 0;
    EVP_PKEY *pkey = NULL;

    if (!ov_webauthn_cast(self) || !user || !user[0] || !data) goto done;

    const char *key_id = ov_value_get_string(ov_value_pointer_get(data, "/id"));
    if (!key_id) goto done;

    if (!client_data_decode(data, &cd)) goto done;

    pthread_mutex_lock(&self->lock);
    challenge = take_challenge(self, cd.json, "webauthn.get", PURPOSE_LOGIN, user);
    pthread_mutex_unlock(&self->lock);
    if (!challenge) goto done;

    const char *domain = ov_value_get_string(ov_value_pointer_get(challenge, "/domain"));
    if (!domain) goto done;

    auth_bytes = b64url_decode(
        ov_value_get_string(ov_value_pointer_get(data, "/response/authenticatorData")),
        &auth_length);

    auth_data ad = {0};

    if (!parse_auth_data(auth_bytes, auth_length, false, &ad) ||
        !check_rp(&ad, domain, self->config.require_user_verification))
        goto done;

    /* Snapshot the stored credential under the DB lock, then release the lock
     * before running OpenSSL ECDSA signature verification so DB readers/writers
     * are not stalled during crypto verification. */
    db_locked = ov_vocs_db_lock(self->config.db);
    if (!db_locked) goto done;

    userdata = get_user_data(self, user);
    ov_value *auth = credentials_of(userdata, false);
    ov_value *key_data = ov_value_object_get(auth, key_id);

    if (!ov_value_is_object(key_data)) {
        ov_log_error("WebAuthn: unknown credential");
        goto done;
    }

    const char *stored_rp_b64 =
        ov_value_get_string(ov_value_pointer_get(key_data, "/rp_id_hash"));
    if (!stored_rp_b64) {
        ov_log_error("WebAuthn: stored credential missing rp_id_hash");
        goto done;
    }
    {
        size_t stored_rp_len = 0;
        uint8_t *stored_rp = b64url_decode(stored_rp_b64, &stored_rp_len);
        bool rp_match = stored_rp && (32 == stored_rp_len) &&
                        (0 == CRYPTO_memcmp(stored_rp, ad.rp_id_hash, 32));
        ov_data_pointer_free(stored_rp);
        if (!rp_match) {
            ov_log_error("WebAuthn: credential belongs to another relying party");
            goto done;
        }
    }

    char snap_x[128] = {0};
    char snap_y[128] = {0};
    const char *kx = ov_value_get_string(ov_value_pointer_get(key_data, "/certificate/x"));
    const char *ky = ov_value_get_string(ov_value_pointer_get(key_data, "/certificate/y"));
    if (!kx || !ky || (strlen(kx) >= sizeof(snap_x)) ||
        (strlen(ky) >= sizeof(snap_y))) {
        ov_log_error("WebAuthn: stored key coordinates invalid");
        goto done;
    }
    memcpy(snap_x, kx, strlen(kx) + 1);
    memcpy(snap_y, ky, strlen(ky) + 1);

    pkey = stored_key(key_data);
    userdata = ov_value_free(userdata);
    ov_vocs_db_unlock(self->config.db);
    db_locked = false;

    if (!pkey) {
        ov_log_error("WebAuthn: stored key invalid");
        goto done;
    }

    if (!check_signature(
            pkey, auth_bytes, auth_length, &cd,
            ov_value_get_string(ov_value_pointer_get(data, "/response/signature"))))
        goto done;

    /* Re-acquire the DB lock to verify the credential still exists with the
     * same public key and update its signature counter atomically. */
    db_locked = ov_vocs_db_lock(self->config.db);
    if (!db_locked) goto done;

    userdata = get_user_data(self, user);
    auth = credentials_of(userdata, false);
    key_data = ov_value_object_get(auth, key_id);

    if (!ov_value_is_object(key_data)) {
        ov_log_error("WebAuthn: credential removed during login");
        goto done;
    }

    const char *cur_x = ov_value_get_string(ov_value_pointer_get(key_data, "/certificate/x"));
    const char *cur_y = ov_value_get_string(ov_value_pointer_get(key_data, "/certificate/y"));
    if (!cur_x || !cur_y || !ov_string_equal(cur_x, snap_x) ||
        !ov_string_equal(cur_y, snap_y)) {
        ov_log_error("WebAuthn: credential modified during login");
        goto done;
    }

    /* The counter is checked once the signature is - it was updated before
     * any check, and never stored, which made the check useless */

    /* Fail closed if the stored signature counter is missing or corrupted
     * (non-number, NaN, Inf, negative, or out of uint32 range) */
    const ov_value *v_sc = ov_value_pointer_get(key_data, "/sign_count");
    if (!ov_value_is_number(v_sc)) {
        ov_log_error("WebAuthn: stored sign_count missing or invalid");
        goto done;
    }
    double stored = ov_value_get_number(v_sc);
    if (!isfinite(stored) || (stored < 0.0) || (stored > (double)UINT32_MAX)) {
        ov_log_error("WebAuthn: stored sign_count corrupted");
        goto done;
    }
    uint64_t sign_count_stored = (uint64_t)stored;

    if (((0 != ad.sign_count) || (0 != sign_count_stored)) &&
        (ad.sign_count <= sign_count_stored)) {
        char safe_user[256] = {0};
        sanitize_for_log(user, safe_user, sizeof(safe_user));
        ov_log_error("SECURITY ALERT: Possible cloned authenticator detected "
                     "for user %s",
                     safe_user);
        goto done;
    }

    if (ad.sign_count != sign_count_stored) {

        counter_changed = true;

        if (!set_new(key_data, "sign_count", ov_value_number(ad.sign_count)) ||
            !ov_vocs_db_set_user_data(self->config.db, user, userdata)) {
            ov_log_error("WebAuthn: could not store signature counter");
            goto done;
        }
    }

    result = true;
done:
    if (db_locked) ov_vocs_db_unlock(self->config.db);

    /* The counter is saved now: with the next snapshot only, a restart
     * meanwhile rolled it back, and a cloned authenticator was accepted
     * again (fails the login if not saved: else not counted at all) */
    if (result && counter_changed && !ov_vocs_db_save_state(self->config.db)) {
        ov_log_error("WebAuthn: could not save the signature counter");
        if (ov_vocs_db_lock(self->config.db)) {
            ov_value *rb = get_user_data(self, user);
            ov_value *rb_key =
                ov_value_object_get(credentials_of(rb, false), key_id);
            const ov_value *cur_cnt =
                ov_value_object_get(rb_key, "sign_count");
            if (rb_key && ov_value_is_number(cur_cnt) &&
                (ov_value_get_number(cur_cnt) == (double)ad.sign_count) &&
                set_new(rb_key, "sign_count",
                        ov_value_number((double)sign_count_stored))) {
                ov_vocs_db_set_user_data(self->config.db, user, rb);
            }
            ov_value_free(rb);
            ov_vocs_db_unlock(self->config.db);
        }
        result = false;
    }

    EVP_PKEY_free(pkey);
    client_data_clear(&cd);
    auth_bytes = ov_data_pointer_free(auth_bytes);
    challenge = ov_value_free(challenge);
    userdata = ov_value_free(userdata);
    return result;
}
