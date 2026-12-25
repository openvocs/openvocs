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
        @file           ov_auth_throttle.c
        @author         Markus Töpfer

        @ingroup        ov_auth

        @brief          Unified authentication throttling and request secret
                        sanitization.

        ------------------------------------------------------------------------
*/
#include "../include/ov_auth_throttle.h"
#include "../include/ov_password.h"
#include "ov_auth_throttle_fold.h"
#include "ov_auth_throttle_fold_compat.h"

#include <arpa/inet.h>
#include <openssl/crypto.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_hash_functions.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_time.h>

/*----------------------------------------------------------------------------*/

typedef struct ThrottleEntry {

    char *key;
    int socket;
    uint32_t failures;
    uint64_t last_seen_usec;
    uint64_t not_before_usec;

    /* Checks begun and not ended (ov_auth_throttle_begin), each of them
     * may become a failure. Forgotten PENDING_TIMEOUT_USEC after the last
     * one was begun: an end which never comes blocks nobody for long. */
    uint32_t pending;
    uint64_t pending_since_usec;

    /* Of a name: when the next reserved check may begin (name_reserve), 0
     * if there was none. A name with a reserved check keeps its failures
     * until they are forgotten, see ov_auth_throttle_record_success_at. */
    uint64_t reserve_next_usec;

    /* The same for the peers whose network failed, but they did not */
    uint64_t reserve_net_next_usec;

    struct ThrottleEntry *prev;
    struct ThrottleEntry *next;

} ThrottleEntry;

typedef struct ThrottlePartition {

    ov_dict *map;
    ThrottleEntry *head; // oldest last_seen_usec
    ThrottleEntry *tail; // newest last_seen_usec
    size_t max_entries;

    // when a full table may be cleaned up again, see partition_cleanup_full
    uint64_t cleanup_next_usec;

} ThrottlePartition;

struct ov_auth_throttle {

    ov_auth_throttle_config config;
    pthread_mutex_t lock;

    ThrottlePartition users;
    ThrottlePartition ips;
    ThrottlePartition nets; // IPv4 /24, IPv6 /48, see net_key
    ov_dict *sockets;       // (void *)(intptr_t)socket -> ThrottleEntry *
    ThrottleEntry *sockets_head;
    ThrottleEntry *sockets_tail;
    size_t sockets_max;
    uint64_t sockets_cleanup_next_usec;
};

/*----------------------------------------------------------------------------*/

static void *entry_free(void *val) {

    ThrottleEntry *e = val;
    if (!e)
        return NULL;

    free(e->key);
    free(e);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static void lru_unlink(ThrottlePartition *p, ThrottleEntry *e) {

    if (!p || !e)
        return;

    if (e->prev)
        e->prev->next = e->next;
    else if (p->head == e)
        p->head = e->next;

    if (e->next)
        e->next->prev = e->prev;
    else if (p->tail == e)
        p->tail = e->prev;

    e->prev = NULL;
    e->next = NULL;
}

static void lru_append(ThrottlePartition *p, ThrottleEntry *e) {

    if (!p || !e)
        return;

    e->prev = p->tail;
    e->next = NULL;

    if (p->tail)
        p->tail->next = e;
    else
        p->head = e;

    p->tail = e;
}

static void partition_remove(ThrottlePartition *p, ThrottleEntry *e) {

    if (!p || !e || !e->key)
        return;

    lru_unlink(p, e);
    /* ov_dict_del frees both key and value via config.value.data_function */
    ov_dict_del(p->map, e->key);
}

/* The keys come from whoever logs in: hashed with the seeded SipHash of
 * ov_base, so they cannot be chosen to fall into one slot, with some
 * entries per slot at a full table */
#define PARTITION_SLOTS_MIN 256
#define PARTITION_SLOTS_MAX 16384

static size_t partition_slots(size_t max_entries) {

    size_t slots = max_entries / 4;
    if (slots < PARTITION_SLOTS_MIN)
        return PARTITION_SLOTS_MIN;
    if (slots > PARTITION_SLOTS_MAX)
        return PARTITION_SLOTS_MAX;
    return slots;
}

static bool partition_init(ThrottlePartition *p, size_t max_entries) {

    ov_dict_config cfg =
        ov_dict_string_key_config(partition_slots(max_entries));
    cfg.key.hash = ov_hash_c_string_64;
    cfg.value.data_function.free = entry_free;

    p->map = ov_dict_create(cfg);
    p->head = NULL;
    p->tail = NULL;
    p->max_entries = max_entries;
    return (NULL != p->map);
}

static void partition_clear(ThrottlePartition *p) {

    if (!p)
        return;

    p->head = NULL;
    p->tail = NULL;
    p->map = ov_dict_free(p->map);
}

#define PENDING_TIMEOUT_USEC (120 * 1000 * 1000ULL)

/* What a peer may have in work at once for an IP, compared to a name,
 * unless config.ip_pending_max says otherwise: several users log in from
 * one address (NAT) at the same time */
#define PENDING_IP_FACTOR 4

static uint32_t entry_pending(ThrottleEntry *e, uint64_t now_usec) {

    if (!e)
        return 0;

    if ((0 != e->pending) && (now_usec > e->pending_since_usec) &&
        ((now_usec - e->pending_since_usec) > PENDING_TIMEOUT_USEC))
        e->pending = 0;

    return e->pending;
}

static bool entry_is_forgotten(const ThrottleEntry *e, uint64_t now_usec,
                               uint64_t forget_usec) {

    if (!e || (0 == forget_usec))
        return false;

    if ((0 != e->pending) &&
        ((now_usec <= e->pending_since_usec) ||
         ((now_usec - e->pending_since_usec) <= PENDING_TIMEOUT_USEC)))
        return false;

    return (now_usec > e->last_seen_usec) &&
           ((now_usec - e->last_seen_usec) > forget_usec);
}

static void sockets_unlink(ov_auth_throttle *self, ThrottleEntry *e) {

    if (!self || !e)
        return;

    if (e->prev)
        e->prev->next = e->next;
    else if (self->sockets_head == e)
        self->sockets_head = e->next;

    if (e->next)
        e->next->prev = e->prev;
    else if (self->sockets_tail == e)
        self->sockets_tail = e->prev;

    e->prev = NULL;
    e->next = NULL;
}

static void sockets_append(ov_auth_throttle *self, ThrottleEntry *e) {

    if (!self || !e)
        return;

    e->prev = self->sockets_tail;
    e->next = NULL;

    if (self->sockets_tail)
        self->sockets_tail->next = e;
    else
        self->sockets_head = e;

    self->sockets_tail = e;
}

static void sockets_remove(ov_auth_throttle *self, ThrottleEntry *e) {

    if (!self || !e)
        return;

    int sock = e->socket;
    sockets_unlink(self, e);
    ov_dict_del(self->sockets, (void *)(intptr_t)sock);
}

static size_t sockets_count(const ov_auth_throttle *self) {

    if (!self || !self->sockets)
        return 0;

    int64_t n = ov_dict_count(self->sockets);
    return (n > 0) ? (size_t)n : 0;
}

/* Cleanup of a full table, at most once per CLEANUP_INTERVAL_USEC: it walks
 * all entries, and a table kept full had it done for each check. Skipped,
 * forgotten entries stay a little longer, which blocks more, not less. */
#define CLEANUP_INTERVAL_USEC (1000 * 1000ULL)

static ThrottleEntry *sockets_get(ov_auth_throttle *self, int socket,
                                  uint64_t now_usec) {

    if (!self || !self->sockets || (socket < 0))
        return NULL;

    ThrottleEntry *se = ov_dict_get(self->sockets, (void *)(intptr_t)socket);
    if (!se)
        return NULL;

    if (entry_is_forgotten(se, now_usec, self->config.forget_usec)) {
        sockets_remove(self, se);
        return NULL;
    }

    return se;
}

static void sockets_cleanup(ov_auth_throttle *self, uint64_t now_usec) {

    if (!self || !self->sockets || (0 == self->config.forget_usec))
        return;

    ThrottleEntry *cur = self->sockets_head;
    while (cur) {
        ThrottleEntry *next = cur->next;
        if (entry_is_forgotten(cur, now_usec, self->config.forget_usec))
            sockets_remove(self, cur);
        cur = next;
    }
}

static void sockets_cleanup_full(ov_auth_throttle *self, uint64_t now_usec) {

    if (!self)
        return;

    // (a time before the last cleanup runs it as well)
    if ((now_usec < self->sockets_cleanup_next_usec) &&
        (self->sockets_cleanup_next_usec - now_usec <= CLEANUP_INTERVAL_USEC))
        return;

    sockets_cleanup(self, now_usec);

    self->sockets_cleanup_next_usec =
        (now_usec > UINT64_MAX - CLEANUP_INTERVAL_USEC)
            ? UINT64_MAX
            : now_usec + CLEANUP_INTERVAL_USEC;
}

static ThrottleEntry *sockets_evictable(const ov_auth_throttle *self) {

    if (!self)
        return NULL;

    for (ThrottleEntry *cur = self->sockets_head; cur; cur = cur->next) {
        bool capped = (self->config.connection_failures_max > 0) &&
                      (cur->failures >= self->config.connection_failures_max);
        if (!capped && (cur->failures < self->config.free_failures))
            return cur;
    }

    return NULL;
}

static bool sockets_evict_one(ov_auth_throttle *self) {

    ThrottleEntry *victim = sockets_evictable(self);
    if (!victim)
        return false;

    sockets_remove(self, victim);
    return true;
}

static bool sockets_saturated(ov_auth_throttle *self, uint64_t now_usec) {

    if (!self || !self->sockets || (sockets_count(self) < self->sockets_max))
        return false;

    sockets_cleanup_full(self, now_usec);

    if (sockets_count(self) < self->sockets_max)
        return false;

    return NULL == sockets_evictable(self);
}

/*----------------------------------------------------------------------------*/

static void partition_cleanup(ThrottlePartition *p, uint64_t now_usec,
                              uint64_t forget_usec) {

    if (!p || !p->map || (0 == forget_usec))
        return;

    ThrottleEntry *cur = p->head;
    while (cur) {
        ThrottleEntry *next = cur->next;
        if (entry_is_forgotten(cur, now_usec, forget_usec))
            partition_remove(p, cur);
        cur = next;
    }
}

static void partition_cleanup_full(ThrottlePartition *p, uint64_t now_usec,
                                   uint64_t forget_usec) {

    // (a time before the last cleanup runs it as well)
    if ((now_usec < p->cleanup_next_usec) &&
        (p->cleanup_next_usec - now_usec <= CLEANUP_INTERVAL_USEC))
        return;

    partition_cleanup(p, now_usec, forget_usec);

    p->cleanup_next_usec = (now_usec > UINT64_MAX - CLEANUP_INTERVAL_USEC)
                               ? UINT64_MAX
                               : now_usec + CLEANUP_INTERVAL_USEC;
}

static ThrottleEntry *partition_get(ThrottlePartition *p, const char *key,
                                    uint64_t now_usec, uint64_t forget_usec) {

    if (!p || !p->map || !key || !key[0])
        return NULL;

    ThrottleEntry *e = ov_dict_get(p->map, key);
    if (!e)
        return NULL;

    if (entry_is_forgotten(e, now_usec, forget_usec)) {
        partition_remove(p, e);
        return NULL;
    }

    return e;
}

static size_t partition_count(const ThrottlePartition *p) {

    if (!p || !p->map)
        return 0;

    int64_t n = ov_dict_count(p->map);
    return (n > 0) ? (size_t)n : 0;
}

/* The entry to evict for a new one: of those within their free failures
 * and without a check in work, the one of the fewest failures, the oldest
 * of them. An entry close to its backoff is evicted last: else a table
 * filled with new keys reset it each time. */
static ThrottleEntry *partition_evictable(ThrottlePartition *p,
                                          uint32_t free_failures) {

    ThrottleEntry *best = NULL;

    for (ThrottleEntry *cur = p->head; cur; cur = cur->next) {

        if ((cur->failures >= free_failures) || (0 != cur->pending))
            continue;

        if (0 == cur->failures)
            return cur;

        if (!best || (cur->failures < best->failures))
            best = cur;
    }

    return best;
}

/*----------------------------------------------------------------------------*/

/* The table is full of entries which reached the backoff and are not
 * forgotten yet: a key which is not within it gets no entry. Such a key
 * is blocked (fail closed), else whoever filled the table guessed
 * the password of any other account without limit. */
static bool partition_saturated(ThrottlePartition *p, uint64_t now_usec,
                                uint64_t forget_usec, uint32_t free_failures) {

    if (partition_count(p) < p->max_entries)
        return false;

    partition_cleanup_full(p, now_usec, forget_usec);

    if (partition_count(p) < p->max_entries)
        return false;

    return NULL == partition_evictable(p, free_failures);
}

/*----------------------------------------------------------------------------*/

static ThrottleEntry *partition_get_or_create(ThrottlePartition *p,
                                              const char *key,
                                              uint64_t now_usec,
                                              uint64_t forget_usec,
                                              uint32_t free_failures) {

    if (!p || !p->map || !key || !key[0])
        return NULL;

    ThrottleEntry *e = partition_get(p, key, now_usec, forget_usec);
    if (e)
        return e;

    if (partition_count(p) >= p->max_entries)
        partition_cleanup_full(p, now_usec, forget_usec);

    if (partition_count(p) >= p->max_entries) {

        /* Only an entry still within its free failures is evicted (the
         * one of the fewest failures, the oldest of them, see
         * partition_evictable): one which reached the backoff is kept until it
         * is forgotten. Else whoever filled the table with keys of their own
         * evicted (and reset) the entry of an account the moment its
         * backoff was over. A table full of such entries takes no new key,
         * see partition_saturated. */

        ThrottleEntry *victim = partition_evictable(p, free_failures);
        if (!victim)
            return NULL;

        partition_remove(p, victim);
    }

    e = calloc(1, sizeof(ThrottleEntry));
    char *dict_key = ov_string_dup(key);
    char *entry_key = ov_string_dup(key);

    if (!e || !dict_key || !entry_key) {
        free(dict_key);
        free(entry_key);
        free(e);
        return NULL;
    }

    e->key = entry_key;
    e->last_seen_usec = now_usec;

    if (!ov_dict_set(p->map, dict_key, e, NULL)) {
        free(dict_key);
        entry_free(e);
        return NULL;
    }

    lru_append(p, e);
    return e;
}

/*----------------------------------------------------------------------------*/

/* The key of a peer IP: an IPv4 address mapped into IPv6 is the IPv4
 * address, an IPv6 address its /64 (one host has all of its /64, each
 * address of it got the free failures of its own). Anything else (a name)
 * is used as it is. */

#define IP_KEY_MAX (INET6_ADDRSTRLEN + 4)

/* appends suffix to the string in out (of size max), false if no room */
static bool key_append(char *out, size_t max, const char *suffix) {

    size_t len = strlen(out);
    size_t suffix_len = strlen(suffix);

    if (len + suffix_len >= max)
        return false;

    memcpy(out + len, suffix, suffix_len + 1);
    return true;
}

static const char *ip_key(const char *ip, char out[IP_KEY_MAX]) {

    if (!ip || !ip[0])
        return NULL;

    struct in6_addr a6;
    if (1 != inet_pton(AF_INET6, ip, &a6))
        return ip;

    static const uint8_t mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};

    if (0 == memcmp(a6.s6_addr, mapped, 12)) {
        if (!inet_ntop(AF_INET, a6.s6_addr + 12, out, IP_KEY_MAX))
            return ip;
        return out;
    }

    memset(a6.s6_addr + 8, 0, 8);

    if (!inet_ntop(AF_INET6, &a6, out, IP_KEY_MAX - 3))
        return ip;

    if (!key_append(out, IP_KEY_MAX, "/64"))
        return ip;
    return out;
}

/*----------------------------------------------------------------------------*/

/* The key of the network of a peer IP: IPv4 (mapped too) its /24, IPv6 its
 * /48. A /64 is one IP key, but anybody gets a /48 of 65536 of them (for
 * free, from a tunnel broker): without a bucket for the network each of
 * them got its own free failures, and enough of them filled the IP table.
 * A network has OV_AUTH_THROTTLE_NET_FREE_FACTOR times the free failures
 * of an IP. NULL for anything which is no IP address. */

#define NET_KEY_MAX (INET6_ADDRSTRLEN + 4)

static const char *net_key(const char *ip, char out[NET_KEY_MAX]) {

    if (!ip || !ip[0])
        return NULL;

    struct in_addr a4;
    struct in6_addr a6;

    if (1 == inet_pton(AF_INET, ip, &a4)) {
        ((uint8_t *)&a4)[3] = 0;
    } else if (1 == inet_pton(AF_INET6, ip, &a6)) {
        static const uint8_t mapped[12] = {0, 0, 0, 0, 0, 0,
                                           0, 0, 0, 0, 0xff, 0xff};
        if (0 == memcmp(a6.s6_addr, mapped, 12)) {
            memcpy(&a4, a6.s6_addr + 12, 4);
            ((uint8_t *)&a4)[3] = 0;
        } else {
            memset(a6.s6_addr + 6, 0, 10);
            if (!inet_ntop(AF_INET6, &a6, out, NET_KEY_MAX - 3))
                return NULL;
            if (!key_append(out, NET_KEY_MAX, "/48"))
                return NULL;
            return out;
        }
    } else {
        return NULL;
    }

    if (!inet_ntop(AF_INET, &a4, out, NET_KEY_MAX - 3))
        return NULL;
    if (!key_append(out, NET_KEY_MAX, "/24"))
        return NULL;
    return out;
}

/*----------------------------------------------------------------------------*/

static ov_auth_throttle_config net_config(const ov_auth_throttle_config *cfg) {

    ov_auth_throttle_config net = *cfg;
    uint64_t free = (uint64_t)cfg->free_failures *
                    OV_AUTH_THROTTLE_NET_FREE_FACTOR;
    net.free_failures = (free > UINT32_MAX) ? UINT32_MAX : (uint32_t)free;
    return net;
}

/*----------------------------------------------------------------------------*/

/* The key of a user name: a directory (LDAP) compares names without regard
 * to case and of spaces (caseIgnoreMatch, RFC 4518: leading and trailing
 * ones ignored, inner runs as one), so "alice", "Alice", " ALICE " and
 * "Alice  Smith" / "alice smith" are one account each and must share one
 * bucket. Otherwise each variant of a name gets its own free failures.
 *
 * The key is no exact RFC 4518 preparation, it is coarser on purpose: two
 * names a directory might take as one must share a key, two which share a
 * key only share a bucket (stricter throttling). By tables of its own,
 * independent of the locale:
 *
 *  - default ignorable code points (soft hyphen, zero width space / joiners,
 *    bidi marks and controls, word joiner, variation selectors, BOM, tags,
 *    Hangul fillers) and control characters are dropped,
 *  - white space (space, tab, line breaks, no-break space, the spaces of
 *    U+2000 .. U+200A, ideographic space, ...) is a space: leading and
 *    trailing ones are dropped, inner runs are one space,
 *  - combining marks (U+0300 .. U+036F, Cyrillic U+0483 .. U+0489,
 *    U+1AB0 .. U+1AFF, U+1DC0 .. U+1DFF, U+20D0 .. U+20FF, U+FE20 .. U+FE2F)
 *    are dropped: "e" + U+0301 is "e",
 *  - letters of Latin (with the extended blocks), Greek (with Greek
 *    Extended), Cyrillic, the Latin ligatures and fullwidth ASCII are mapped
 *    by ov_auth_throttle_fold.h (scripts/gen_auth_fold_table.py): accents
 *    dropped, full case folding, compatibility forms as their base ("É" "é"
 *    "e\u0301" are "e", final sigma is sigma, "ß" is "ss", fullwidth "Ａ" is
 *    "a"),
 *  - look-alikes of other blocks whose key is of those letters, digits or
 *    ASCII are mapped the same way by ov_auth_throttle_fold_compat.h
 *    (src/lib/ov_auth/tools/gen_auth_fold_compat.py): KELVIN SIGN is "k",
 *    the mathematical alphanumerics (bold "𝐤", ...) and enclosed ones
 *    (circled "ⓚ") are their letter or digit, "ª" "º" are "a" "o", the
 *    micro sign is mu, superscript digits are digits, Roman numerals their
 *    letters ("Ⅷ" is "viii").
 *
 * Bytes which are no UTF-8 are kept as they are. A name longer than the
 * buffer is cut: variants of the same long name still share their key. */

#define USER_KEY_MAX 256

/* Code points one is mapped to at most, by either table */
#define FOLD_KEY_MAX                                                           \
    ((FOLD_OUT_MAX > FOLD_COMPAT_OUT_MAX) ? FOLD_OUT_MAX : FOLD_COMPAT_OUT_MAX)

/* The code point at *s (advanced past it), or -1 for a byte which does not
 * start a valid sequence (*s advanced by one byte) */
static int32_t utf8_next(const unsigned char **s, const unsigned char *end) {

    const unsigned char *p = *s;
    unsigned char c = p[0];
    int32_t cp = -1;
    size_t n = 0;

    if (c < 0x80) {
        cp = c;
        n = 1;
    } else if ((c >= 0xC2) && (c <= 0xDF)) {
        cp = c & 0x1F;
        n = 2;
    } else if ((c >= 0xE0) && (c <= 0xEF)) {
        cp = c & 0x0F;
        n = 3;
    } else if ((c >= 0xF0) && (c <= 0xF4)) {
        cp = c & 0x07;
        n = 4;
    }

    if ((0 == n) || ((size_t)(end - p) < n)) {
        *s = p + 1;
        return -1;
    }

    for (size_t i = 1; i < n; ++i) {
        if (0x80 != (p[i] & 0xC0)) {
            *s = p + 1;
            return -1;
        }
        cp = (cp << 6) | (p[i] & 0x3F);
    }

    // overlong, surrogates, beyond Unicode
    if (((3 == n) && (cp < 0x800)) || ((4 == n) && (cp < 0x10000)) ||
        ((cp >= 0xD800) && (cp <= 0xDFFF)) || (cp > 0x10FFFF)) {
        *s = p + 1;
        return -1;
    }

    *s = p + n;
    return cp;
}

typedef struct {
    int32_t lo;
    int32_t hi;
} CodeRange;

static bool in_ranges(int32_t cp, const CodeRange *r, size_t n) {

    size_t lo = 0;
    size_t hi = n;

    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (cp < r[mid].lo) {
            hi = mid;
        } else if (cp > r[mid].hi) {
            lo = mid + 1;
        } else {
            return true;
        }
    }
    return false;
}

/* Default_Ignorable_Code_Point (Unicode DerivedCoreProperties) and the
 * control characters which are no white space (sorted) */
static const CodeRange IGNORABLE[] = {
    {0x0000, 0x0008}, {0x000E, 0x001F},   {0x007F, 0x0084},
    {0x0086, 0x009F}, {0x00AD, 0x00AD},   {0x034F, 0x034F},
    {0x061C, 0x061C}, {0x115F, 0x1160},   {0x17B4, 0x17B5},
    {0x180B, 0x180F}, {0x200B, 0x200F},   {0x202A, 0x202E},
    {0x2060, 0x206F}, {0x3164, 0x3164},   {0xFE00, 0xFE0F},
    {0xFEFF, 0xFEFF}, {0xFFA0, 0xFFA0},   {0xFFF0, 0xFFF8},
    {0x1BCA0, 0x1BCA3}, {0x1D173, 0x1D17A}, {0xE0000, 0xE0FFF},
};

/* White space (sorted) */
static const CodeRange SPACE[] = {
    {0x0009, 0x000D}, {0x0020, 0x0020}, {0x0085, 0x0085}, {0x00A0, 0x00A0},
    {0x1680, 0x1680}, {0x2000, 0x200A}, {0x2028, 0x2029}, {0x202F, 0x202F},
    {0x205F, 0x205F}, {0x3000, 0x3000},
};

/* Combining marks (sorted) */
static const CodeRange COMBINING[] = {
    {0x0300, 0x036F}, {0x0483, 0x0489}, {0x1AB0, 0x1AFF},
    {0x1DC0, 0x1DFF}, {0x20D0, 0x20FF}, {0xFE20, 0xFE2F},
};

#define RANGES(r) (r), (sizeof(r) / sizeof((r)[0]))

static bool is_ignorable(int32_t cp) {
    return in_ranges(cp, RANGES(IGNORABLE));
}

static bool is_space(int32_t cp) { return in_ranges(cp, RANGES(SPACE)); }

static bool is_combining(int32_t cp) {
    return in_ranges(cp, RANGES(COMBINING));
}

/* The key of a code point (not ignorable, no space, no combining mark):
 * written to out, the number of code points returned (1 .. FOLD_KEY_MAX) */
static size_t fold_cp(int32_t cp, int32_t out[FOLD_KEY_MAX]) {

    if ((cp >= 'A') && (cp <= 'Z')) {
        out[0] = cp + 0x20;
        return 1;
    }

    out[0] = cp;
    if (cp < 0xA0)
        return 1;

    if ((cp >= 0xC0) && (cp <= 0xFFFF)) {

        size_t lo = 0;
        size_t hi = sizeof(FOLD_TABLE) / sizeof(FOLD_TABLE[0]);

        while (lo < hi) {
            size_t mid = lo + (hi - lo) / 2;
            if (cp < FOLD_TABLE[mid].cp) {
                hi = mid;
            } else if (cp > FOLD_TABLE[mid].cp) {
                lo = mid + 1;
            } else {
                size_t n = 0;
                while ((n < FOLD_OUT_MAX) && (0 != FOLD_TABLE[mid].out[n])) {
                    out[n] = FOLD_TABLE[mid].out[n];
                    ++n;
                }
                return n;
            }
        }
    }

    /* Look-alikes outside of those blocks: KELVIN SIGN, mathematical and
     * enclosed alphanumerics, ordinal indicators, ... */

    size_t lo = 0;
    size_t hi = sizeof(FOLD_COMPAT_TABLE) / sizeof(FOLD_COMPAT_TABLE[0]);

    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if ((uint32_t)cp < FOLD_COMPAT_TABLE[mid].cp) {
            hi = mid;
        } else if ((uint32_t)cp > FOLD_COMPAT_TABLE[mid].cp) {
            lo = mid + 1;
        } else {
            size_t n = 0;
            while ((n < FOLD_COMPAT_OUT_MAX) &&
                   (0 != FOLD_COMPAT_TABLE[mid].out[n])) {
                out[n] = FOLD_COMPAT_TABLE[mid].out[n];
                ++n;
            }
            return n;
        }
    }
    return 1;
}

static size_t utf8_put(int32_t cp, char *out) {

    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static const char *user_key(const char *user, char out[USER_KEY_MAX]) {

    if (!user)
        return NULL;

    const unsigned char *s = (const unsigned char *)user;
    const unsigned char *end = s + strlen(user);

    size_t len = 0;
    bool space = false;

    while (s < end) {

        const unsigned char *start = s;
        int32_t cp = utf8_next(&s, end);

        if ((cp >= 0) && (is_ignorable(cp) || is_combining(cp)))
            continue;

        if ((cp >= 0) && is_space(cp)) {
            space = (len > 0); // leading ones are dropped
            continue;
        }

        char buf[1 + 4 * FOLD_KEY_MAX] = {0};
        size_t n = 0;

        if (space)
            buf[n++] = ' ';

        if (cp < 0) {
            buf[n++] = (char)*start;
        } else {
            int32_t folded[FOLD_KEY_MAX] = {0};
            size_t count = fold_cp(cp, folded);
            for (size_t i = 0; i < count; ++i) {
                n += utf8_put(folded[i], buf + n);
            }
        }

        if (len + n > USER_KEY_MAX - 1)
            break;

        memcpy(out + len, buf, n);
        len += n;
        space = false;
    }

    // (trailing spaces were never written)
    out[len] = 0;
    return out[0] ? out : NULL;
}

/*----------------------------------------------------------------------------*/

ov_auth_throttle_config ov_auth_throttle_config_default(void) {

    return (ov_auth_throttle_config){
        .free_failures = OV_AUTH_THROTTLE_DEFAULT_FREE_FAILURES,
        .first_delay_usec = OV_AUTH_THROTTLE_DEFAULT_FIRST_DELAY_USEC,
        .max_delay_usec = OV_AUTH_THROTTLE_DEFAULT_MAX_DELAY_USEC,
        .forget_usec = OV_AUTH_THROTTLE_DEFAULT_FORGET_USEC,
        .max_entries_per_bucket = OV_AUTH_THROTTLE_DEFAULT_MAX_ENTRIES,
        .connection_failures_max = 0,
    };
}

/*----------------------------------------------------------------------------*/

ov_auth_throttle *ov_auth_throttle_create(ov_auth_throttle_config config) {

    ov_auth_throttle *self = calloc(1, sizeof(ov_auth_throttle));
    if (!self)
        return NULL;

    if (0 == config.free_failures)
        config.free_failures = OV_AUTH_THROTTLE_DEFAULT_FREE_FAILURES;
    if (0 == config.first_delay_usec)
        config.first_delay_usec = OV_AUTH_THROTTLE_DEFAULT_FIRST_DELAY_USEC;
    if (0 == config.max_delay_usec)
        config.max_delay_usec = OV_AUTH_THROTTLE_DEFAULT_MAX_DELAY_USEC;
    if (config.max_delay_usec < config.first_delay_usec)
        config.max_delay_usec = config.first_delay_usec;
    if (0 == config.forget_usec)
        config.forget_usec = OV_AUTH_THROTTLE_DEFAULT_FORGET_USEC;
    if (0 == config.max_entries_per_bucket)
        config.max_entries_per_bucket = OV_AUTH_THROTTLE_DEFAULT_MAX_ENTRIES;
    if (0 == config.ip_pending_max)
        config.ip_pending_max =
            (config.free_failures > UINT32_MAX / PENDING_IP_FACTOR)
                ? UINT32_MAX
                : config.free_failures * PENDING_IP_FACTOR;

    self->config = config;

    if (0 != pthread_mutex_init(&self->lock, NULL)) {
        free(self);
        return NULL;
    }

    ov_dict_config scfg = ov_dict_intptr_key_config(64);
    scfg.value.data_function.free = entry_free;

    self->sockets = ov_dict_create(scfg);
    self->sockets_max = config.max_entries_per_bucket;

    if (!self->sockets ||
        !partition_init(&self->users, config.max_entries_per_bucket) ||
        !partition_init(&self->ips, config.max_entries_per_bucket) ||
        !partition_init(&self->nets, config.max_entries_per_bucket)) {
        return ov_auth_throttle_free(self);
    }

    return self;
}

/*----------------------------------------------------------------------------*/

ov_auth_throttle *ov_auth_throttle_free(ov_auth_throttle *self) {

    if (!self)
        return NULL;

    partition_clear(&self->users);
    partition_clear(&self->ips);
    partition_clear(&self->nets);
    self->sockets_head = NULL;
    self->sockets_tail = NULL;
    self->sockets = ov_dict_free(self->sockets);
    pthread_mutex_destroy(&self->lock);
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

uint64_t ov_auth_throttle_now_usec(void) {

    struct timespec ts = {0};
    if (0 != clock_gettime(CLOCK_MONOTONIC, &ts))
        return ov_time_get_current_time_usecs();

    return ((uint64_t)ts.tv_sec * 1000000ULL) +
           ((uint64_t)ts.tv_nsec / 1000ULL);
}

/*----------------------------------------------------------------------------*/

uint64_t ov_auth_throttle_delay_usec(const ov_auth_throttle_config *config,
                                     uint32_t failures) {

    ov_auth_throttle_config cfg =
        config ? *config : ov_auth_throttle_config_default();

    if (failures < cfg.free_failures)
        return 0;

    uint32_t shift = failures - cfg.free_failures;
    uint64_t delay = cfg.first_delay_usec;

    for (uint32_t i = 0; (i < shift) && (delay < cfg.max_delay_usec); ++i) {
        if (delay > (cfg.max_delay_usec / 2)) {
            delay = cfg.max_delay_usec;
            break;
        }
        delay *= 2;
    }

    if (delay > cfg.max_delay_usec)
        delay = cfg.max_delay_usec;

    return delay;
}

/*----------------------------------------------------------------------------*/

/* peer_only: the peer itself is asked for (its connection, its IP, and its
 * network if the peer failed before or cannot be told), no name. Without a
 * name and without peer_only a network in backoff blocks each peer of it. */
static bool is_blocked_at_locked(ov_auth_throttle *self, int socket,
                                 const char *peer_ip, const char *user,
                                 bool peer_only, uint64_t now_usec) {

    bool blocked = false;
    if (peer_only)
        user = NULL;
    char user_buf[USER_KEY_MAX];
    user = user_key(user, user_buf);
    char net_buf[NET_KEY_MAX];
    const char *net = net_key(peer_ip, net_buf);
    char ip_buf[IP_KEY_MAX];
    peer_ip = ip_key(peer_ip, ip_buf);

    ov_auth_throttle_config ncfg = net_config(&self->config);

    if (socket >= 0) {
        ThrottleEntry *se = sockets_get(self, socket, now_usec);
        if (se) {
            if ((self->config.connection_failures_max > 0) &&
                (se->failures >= self->config.connection_failures_max)) {
                blocked = true;
            } else if (now_usec < se->not_before_usec) {
                blocked = true;
            }
        } else if (sockets_saturated(self, now_usec)) {
            blocked = true;
        }
    }

    /* A peer is tracked by its IP, or, if the IP table is full of entries
     * in backoff and holds none for it, by its network. A peer neither
     * tracks (both tables full) fails closed: it could fail without its
     * failures counted anywhere. */

    ThrottleEntry *ie = NULL;
    ThrottleEntry *ne = NULL;
    bool has_ip = (peer_ip && peer_ip[0]);
    bool ip_tracked = false;
    bool net_tracked = false;

    if (has_ip) {
        ie = partition_get(&self->ips, peer_ip, now_usec,
                           self->config.forget_usec);
        ip_tracked = ie || !partition_saturated(&self->ips, now_usec,
                                                self->config.forget_usec,
                                                self->config.free_failures);
    }

    if (net) {
        ne = partition_get(&self->nets, net, now_usec,
                           self->config.forget_usec);
        net_tracked = ne || !partition_saturated(&self->nets, now_usec,
                                                 self->config.forget_usec,
                                                 ncfg.free_failures);
    }

    /* failed before (or cannot be told): refused names the full user
     * table does not hold */
    bool peer_failed = true;
    if (has_ip && ip_tracked) {
        peer_failed = (NULL != ie);
    } else if (has_ip && net && net_tracked) {
        peer_failed = (NULL != ne);
    }

    bool has_user = (user && user[0]);
    bool user_counted = false;

    if (!blocked && has_user) {
        ThrottleEntry *ue = partition_get(&self->users, user, now_usec,
                                          self->config.forget_usec);
        user_counted = ue || !partition_saturated(&self->users, now_usec,
                                                  self->config.forget_usec,
                                                  self->config.free_failures);
        if (ue && (now_usec < ue->not_before_usec))
            blocked = true;

        /* A name the full table cannot take (all of it in backoff) is not
         * throttled on its own: it is refused from a peer which failed
         * before (or one which cannot be told), and let through from a
         * peer without failures. Whoever filled the table failed from each
         * address of it. Each new address gets one guess at such a name
         * (one check in work at a time, see ov_auth_throttle_begin_at, and
         * with its first failure it is a peer which failed before). The
         * bucket of the network does not stop a new address which gives a
         * name, see below: what limits these guesses is the number of
         * addresses, not the free failures of the network. */
        if (!ue && peer_failed &&
            partition_saturated(&self->users, now_usec,
                                self->config.forget_usec,
                                self->config.free_failures))
            blocked = true;
    }

    if (!blocked && ie && (now_usec < ie->not_before_usec))
        blocked = true;

    /* A network in backoff blocks what has no name (a shared secret) and
     * peers which failed before (or cannot be told): not a peer of it
     * without failures logging in with a name, whose guesses the user
     * partition limits. Else one host locked its whole /24 (/48) out,
     * CGNAT and cloud neighbours too. An entry without failures is one of
     * a check in work (ov_auth_throttle_begin): no failure of the peer.
     * Such a peer is not refused here, but it has one check in work at a
     * time only while its network is in backoff (ip_pending_allowed): with
     * the first failure it is a peer which failed before, so a new address
     * of the network gets one guess, not as many as it begins at once. */
    if (!blocked && ne && (now_usec < ne->not_before_usec) &&
        (!(has_user || peer_only) || !has_ip || !ip_tracked ||
         (ie && (ie->failures > 0))))
        blocked = true;

    /* Counted nowhere (IP and network tables full of entries in backoff):
     * refused if the failure would not be counted for the name either. */
    if (!blocked && has_ip && !ip_tracked && !(net && net_tracked) &&
        (!has_user || !user_counted))
        blocked = true;

    return blocked;
}

/*----------------------------------------------------------------------------*/

bool ov_auth_throttle_is_blocked_at(ov_auth_throttle *self, int socket,
                                    const char *peer_ip, const char *user,
                                    uint64_t now_usec) {

    if (!self)
        return false;

    if (0 != pthread_mutex_lock(&self->lock))
        return true;

    bool blocked = is_blocked_at_locked(self, socket, peer_ip, user, false, now_usec);

    pthread_mutex_unlock(&self->lock);
    return blocked;
}

/*----------------------------------------------------------------------------*/

bool ov_auth_throttle_is_blocked(ov_auth_throttle *self, int socket,
                                 const char *peer_ip, const char *user) {

    return ov_auth_throttle_is_blocked_at(self, socket, peer_ip, user,
                                          ov_auth_throttle_now_usec());
}

/*----------------------------------------------------------------------------*/

bool ov_auth_throttle_is_peer_blocked_at(ov_auth_throttle *self, int socket,
                                         const char *peer_ip,
                                         uint64_t now_usec) {

    if (!self)
        return false;

    if (0 != pthread_mutex_lock(&self->lock))
        return true;

    bool blocked =
        is_blocked_at_locked(self, socket, peer_ip, NULL, true, now_usec);

    pthread_mutex_unlock(&self->lock);
    return blocked;
}

/*----------------------------------------------------------------------------*/

bool ov_auth_throttle_is_peer_blocked(ov_auth_throttle *self, int socket,
                                      const char *peer_ip) {

    return ov_auth_throttle_is_peer_blocked_at(self, socket, peer_ip,
                                               ov_auth_throttle_now_usec());
}

/*----------------------------------------------------------------------------*/

bool ov_auth_throttle_peer_failed_at(ov_auth_throttle *self, int socket,
                                     const char *peer_ip, uint64_t now_usec) {

    if (!self)
        return false;

    char net_buf[NET_KEY_MAX];
    const char *net = net_key(peer_ip, net_buf);
    char ip_buf[IP_KEY_MAX];
    peer_ip = ip_key(peer_ip, ip_buf);

    if (0 != pthread_mutex_lock(&self->lock))
        return true;

    bool failed = true;

    ThrottleEntry *se = sockets_get(self, socket, now_usec);

    if ((se && (se->failures > 0)) ||
        ((socket >= 0) && !se && sockets_saturated(self, now_usec))) {
        failed = true;
    } else if (peer_ip && peer_ip[0]) {

        /* as is_blocked_at_locked tells a peer which failed before: by its
         * IP, or, if the full IP table holds none for it, by its network */
        ThrottleEntry *ie = partition_get(&self->ips, peer_ip, now_usec,
                                          self->config.forget_usec);

        if (ie || !partition_saturated(&self->ips, now_usec,
                                       self->config.forget_usec,
                                       self->config.free_failures)) {
            failed = ie && (ie->failures > 0);
        } else if (net) {
            ov_auth_throttle_config ncfg = net_config(&self->config);
            ThrottleEntry *ne = partition_get(&self->nets, net, now_usec,
                                              self->config.forget_usec);
            if (ne || !partition_saturated(&self->nets, now_usec,
                                           self->config.forget_usec,
                                           ncfg.free_failures))
                failed = ne && (ne->failures > 0);
        }
    }

    pthread_mutex_unlock(&self->lock);
    return failed;
}

/*----------------------------------------------------------------------------*/

const char *ov_auth_throttle_network(const char *ip,
                                     char out[OV_AUTH_THROTTLE_NETWORK_MAX]) {

    if (!out)
        return NULL;

    char buf[NET_KEY_MAX];
    const char *net = net_key(ip, buf);
    if (!net || (strlen(net) >= OV_AUTH_THROTTLE_NETWORK_MAX))
        return NULL;

    memcpy(out, net, strlen(net) + 1);
    return out;
}

/*----------------------------------------------------------------------------*/

/* Checks a key may have in work at once: as many as failures are free
 * still, one at least */
static uint32_t pending_allowed(const ThrottleEntry *e, uint32_t free_failures,
                                uint32_t factor) {

    uint32_t allowed = 1;
    if (e->failures < free_failures)
        allowed = free_failures - e->failures;

    if ((factor > 0) && (allowed > UINT32_MAX / factor))
        return UINT32_MAX;

    return allowed * factor;
}

/*----------------------------------------------------------------------------*/

/* Checks an IP may have in work at once: config.ip_pending_max without
 * failures (several users behind one address), less in proportion to the
 * free failures left (as many as for one free failure when none is left;
 * with the default PENDING_IP_FACTOR times those of a name) - but one only
 *
 *  - while the network of the IP is in backoff: is_blocked_at_locked lets
 *    a peer of such a network through as long as it did not fail, and a
 *    check in work is no failure yet. Without this a new address began 20
 *    checks (5 free failures) before the first of them was counted;
 *  - for a name the full user table cannot take (ue_missing): nothing
 *    counts the checks of that name, and the peer is let through for it
 *    only as long as it did not fail.
 *
 * Nobody is locked out by this: the second check of the address is not
 * begun (and not counted as a failure) until the first one is ended. */
static uint32_t ip_pending_allowed(const ThrottleEntry *ie,
                                   const ThrottleEntry *ne, bool ue_missing,
                                   uint32_t free_failures, uint32_t max,
                                   uint64_t now_usec) {

    if (ue_missing)
        return 1;

    if (ne && (now_usec < ne->not_before_usec))
        return 1;

    if (0 == free_failures)
        return 1;

    // as pending_allowed: the free failures left, one at least
    uint32_t left = (ie->failures < free_failures)
                        ? free_failures - ie->failures
                        : 1;

    uint64_t allowed = (uint64_t)max * left / free_failures;

    return (allowed < 1) ? 1 : (uint32_t)allowed;
}

/*----------------------------------------------------------------------------*/

/* The reserved check of a name: failures of a name are counted whoever the
 * peer is, so anybody keeps a name in backoff. A peer without any failure
 * (its connection, its IP and its network) gets a check nevertheless, one
 * for the name within max_delay_usec, over all peers together.
 *
 * A peer whose network failed gets one of its own, which is another one
 * within max_delay_usec: one host has a lot of addresses of its network, and
 * would take each reserved check with one of them. Without any the whole
 * network was locked out by one host of it, and all consoles of a room are
 * within one. A peer
 * which cannot be told (no IP, or a full table which holds no entry for
 * it) gets none, and one with a check in work neither: that one is no
 * failure yet.
 *
 * Only for a name which reached the backoff: its entry is neither evicted
 * nor removed until it is forgotten, so the time of the next reserved check
 * is not lost. It is taken when the check begins, whatever the result. */
static bool name_reserve(ov_auth_throttle *self, int socket,
                         const char *ip, const char *net, const char *user,
                         uint64_t now_usec) {

    uint64_t forget_usec = self->config.forget_usec;
    uint32_t free_failures = self->config.free_failures;

    ThrottleEntry *ue =
        partition_get(&self->users, user, now_usec, forget_usec);

    if (!ue || (ue->failures < free_failures))
        return false;

    if (!ip || !ip[0] || !net)
        return false;

    ThrottleEntry *se = sockets_get(self, socket, now_usec);

    if ((se && (se->failures > 0)) ||
        ((socket >= 0) && !se && sockets_saturated(self, now_usec)))
        return false;

    ThrottleEntry *ie = partition_get(&self->ips, ip, now_usec, forget_usec);

    if (ie ? ((ie->failures > 0) || (0 != entry_pending(ie, now_usec)))
           : partition_saturated(&self->ips, now_usec, forget_usec,
                                 free_failures))
        return false;

    ThrottleEntry *ne = partition_get(&self->nets, net, now_usec, forget_usec);

    const bool net_failed =
        ne ? (ne->failures > 0)
           : partition_saturated(&self->nets, now_usec, forget_usec,
                                 net_config(&self->config).free_failures);

    uint64_t *next_usec =
        net_failed ? &ue->reserve_net_next_usec : &ue->reserve_next_usec;

    if (now_usec < *next_usec)
        return false;

    uint64_t interval = self->config.max_delay_usec;
    *next_usec =
        (interval > UINT64_MAX - now_usec) ? UINT64_MAX : (now_usec + interval);
    return true;
}

/*----------------------------------------------------------------------------*/

static ov_auth_throttle_answer request_at(ov_auth_throttle *self, int socket,
                                          const char *peer_ip, const char *user,
                                          uint64_t now_usec) {

    if (!self)
        return OV_AUTH_THROTTLE_BEGUN;

    if (0 != pthread_mutex_lock(&self->lock))
        return OV_AUTH_THROTTLE_BLOCKED;

    bool ok = true;
    bool reserved = false;
    bool blocked =
        is_blocked_at_locked(self, socket, peer_ip, user, false, now_usec);

    char user_buf[USER_KEY_MAX];
    user = user_key(user, user_buf);
    char net_buf[NET_KEY_MAX];
    const char *net = net_key(peer_ip, net_buf);
    char ip_buf[IP_KEY_MAX];
    peer_ip = ip_key(peer_ip, ip_buf);

    if (blocked) {

        // (a peer without failures is blocked by the name only)
        reserved = name_reserve(self, socket, peer_ip, net, user, now_usec);

        if (!reserved) {
            pthread_mutex_unlock(&self->lock);
            return OV_AUTH_THROTTLE_BLOCKED;
        }
    }

    uint32_t free_failures = self->config.free_failures;

    /* (no entry: the table is full of entries in backoff, the check is
     * not counted as pending - see ov_auth_throttle_is_blocked) */
    ThrottleEntry *ue =
        (user && user[0])
            ? partition_get_or_create(&self->users, user, now_usec,
                                      self->config.forget_usec, free_failures)
            : NULL;
    ThrottleEntry *ie =
        (peer_ip && peer_ip[0])
            ? partition_get_or_create(&self->ips, peer_ip, now_usec,
                                      self->config.forget_usec, free_failures)
            : NULL;

    // the checks of others may hold the ones of the name too
    if (ue && !reserved &&
        (entry_pending(ue, now_usec) >= pending_allowed(ue, free_failures, 1)))
        ok = name_reserve(self, socket, peer_ip, net, user, now_usec);

    ThrottleEntry *ne = net ? partition_get(&self->nets, net, now_usec,
                                            self->config.forget_usec)
                            : NULL;

    if (ie && (entry_pending(ie, now_usec) >=
               ip_pending_allowed(ie, ne, (user && user[0] && !ue),
                                  free_failures, self->config.ip_pending_max,
                                  now_usec)))
        ok = false;

    if (ok && ue) {
        ue->pending++;
        ue->pending_since_usec = now_usec;
    }

    if (ok && ie) {
        ie->pending++;
        ie->pending_since_usec = now_usec;
    }

    // (created for nothing)
    if (ue && (0 == ue->pending) && (0 == ue->failures))
        partition_remove(&self->users, ue);
    if (ie && (0 == ie->pending) && (0 == ie->failures))
        partition_remove(&self->ips, ie);

    pthread_mutex_unlock(&self->lock);
    return ok ? OV_AUTH_THROTTLE_BEGUN : OV_AUTH_THROTTLE_BUSY;
}

/*----------------------------------------------------------------------------*/

ov_auth_throttle_answer ov_auth_throttle_request(ov_auth_throttle *self,
                                                 int socket,
                                                 const char *peer_ip,
                                                 const char *user) {

    return request_at(self, socket, peer_ip, user, ov_auth_throttle_now_usec());
}

/*----------------------------------------------------------------------------*/

bool ov_auth_throttle_begin_at(ov_auth_throttle *self, int socket,
                               const char *peer_ip, const char *user,
                               uint64_t now_usec) {

    return OV_AUTH_THROTTLE_BEGUN ==
           request_at(self, socket, peer_ip, user, now_usec);
}

/*----------------------------------------------------------------------------*/

bool ov_auth_throttle_begin(ov_auth_throttle *self, int socket,
                            const char *peer_ip, const char *user) {

    return ov_auth_throttle_begin_at(self, socket, peer_ip, user,
                                     ov_auth_throttle_now_usec());
}

/*----------------------------------------------------------------------------*/

static void partition_end(ThrottlePartition *p, const char *key) {

    if (!key || !key[0])
        return;

    ThrottleEntry *e = ov_dict_get(p->map, key);
    if (!e)
        return;

    if (0 != e->pending)
        e->pending--;

    if ((0 == e->pending) && (0 == e->failures))
        partition_remove(p, e);
}

/*----------------------------------------------------------------------------*/

void ov_auth_throttle_end(ov_auth_throttle *self, const char *peer_ip,
                          const char *user) {

    if (!self)
        return;

    char user_buf[USER_KEY_MAX];
    user = user_key(user, user_buf);
    char ip_buf[IP_KEY_MAX];
    peer_ip = ip_key(peer_ip, ip_buf);

    if (0 != pthread_mutex_lock(&self->lock))
        return;

    partition_end(&self->users, user);
    partition_end(&self->ips, peer_ip);

    pthread_mutex_unlock(&self->lock);
}

/*----------------------------------------------------------------------------*/

static void partition_record_failure(ThrottlePartition *p, const char *key,
                                     const ov_auth_throttle_config *cfg,
                                     uint64_t now_usec) {

    if (!p || !key || !key[0])
        return;

    ThrottleEntry *e =
        partition_get_or_create(p, key, now_usec, cfg->forget_usec,
                                cfg->free_failures);
    if (!e)
        return;

    if (e->failures < UINT32_MAX)
        e->failures++;
    e->last_seen_usec = now_usec;
    uint64_t delay = ov_auth_throttle_delay_usec(cfg, e->failures);
    e->not_before_usec =
        (delay > UINT64_MAX - now_usec) ? UINT64_MAX : (now_usec + delay);

    lru_unlink(p, e);
    lru_append(p, e);
}

/*----------------------------------------------------------------------------*/

void ov_auth_throttle_record_failure_at(ov_auth_throttle *self, int socket,
                                        const char *peer_ip, const char *user,
                                        uint64_t now_usec) {

    if (!self)
        return;

    char user_buf[USER_KEY_MAX];
    user = user_key(user, user_buf);
    char net_buf[NET_KEY_MAX];
    const char *net = net_key(peer_ip, net_buf);
    char ip_buf[IP_KEY_MAX];
    peer_ip = ip_key(peer_ip, ip_buf);

    if (0 != pthread_mutex_lock(&self->lock))
        return;

    if (socket >= 0) {
        ThrottleEntry *se = sockets_get(self, socket, now_usec);
        if (!se) {
            if (sockets_count(self) >= self->sockets_max)
                sockets_cleanup_full(self, now_usec);
            if (sockets_count(self) >= self->sockets_max)
                (void)sockets_evict_one(self);

            if (sockets_count(self) < self->sockets_max) {
                se = calloc(1, sizeof(ThrottleEntry));
                if (se) {
                    se->socket = socket;
                    if (!ov_dict_set(self->sockets, (void *)(intptr_t)socket,
                                     se, NULL)) {
                        free(se);
                        se = NULL;
                    } else {
                        sockets_append(self, se);
                    }
                }
            }
        }
        if (se) {
            if (se->failures < UINT32_MAX)
                se->failures++;
            se->last_seen_usec = now_usec;
            if (0 == self->config.connection_failures_max) {
                uint64_t delay =
                    ov_auth_throttle_delay_usec(&self->config, se->failures);
                se->not_before_usec = (delay > UINT64_MAX - now_usec)
                                          ? UINT64_MAX
                                          : (now_usec + delay);
            }
            sockets_unlink(self, se);
            sockets_append(self, se);
        }
    }

    if (user && user[0])
        partition_record_failure(&self->users, user, &self->config, now_usec);

    if (peer_ip && peer_ip[0])
        partition_record_failure(&self->ips, peer_ip, &self->config, now_usec);

    if (net) {
        ov_auth_throttle_config ncfg = net_config(&self->config);
        partition_record_failure(&self->nets, net, &ncfg, now_usec);
    }

    pthread_mutex_unlock(&self->lock);
}

/*----------------------------------------------------------------------------*/

void ov_auth_throttle_record_failure(ov_auth_throttle *self, int socket,
                                     const char *peer_ip, const char *user) {

    ov_auth_throttle_record_failure_at(self, socket, peer_ip, user,
                                       ov_auth_throttle_now_usec());
}

/*----------------------------------------------------------------------------*/

void ov_auth_throttle_record_success_at(ov_auth_throttle *self, int socket,
                                        const char *peer_ip, const char *user,
                                        bool reset_user, uint64_t now_usec) {

    UNUSED(now_usec);

    if (!self)
        return;

    char user_buf[USER_KEY_MAX];
    user = user_key(user, user_buf);

    if (0 != pthread_mutex_lock(&self->lock))
        return;

    if (!reset_user) {
        pthread_mutex_unlock(&self->lock);
        return;
    }

    if (socket >= 0) {
        ThrottleEntry *se =
            ov_dict_get(self->sockets, (void *)(intptr_t)socket);
        if (se)
            sockets_remove(self, se);
    }

    if (user && user[0]) {
        ThrottleEntry *ue = ov_dict_get(self->users.map, user);

        /* With a reserved check the user logged in while others guess the
         * name: reset, each login gave them the free failures back. It may
         * end (with a second factor) long after the backoff it began in,
         * so it is told by the entry, not by the time. */
        if (ue && ((0 != ue->reserve_next_usec) ||
                   (0 != ue->reserve_net_next_usec))) {
            // kept until forgotten
        } else if (ue && (0 == ue->pending)) {
            partition_remove(&self->users, ue);
        } else if (ue) {
            // other checks of the name are in work still
            ue->failures = 0;
            ue->not_before_usec = 0;
        }
    }

    /* Do not clear the shared peer_ip partition on a single user's login
     * success: an attacker with one valid low-privilege credential could
     * otherwise spray victim accounts from the same IP and wipe the IP
     * failure counter between guesses. IP counters decay via forget_usec. */
    UNUSED(peer_ip);

    pthread_mutex_unlock(&self->lock);
}

/*----------------------------------------------------------------------------*/

void ov_auth_throttle_record_success(ov_auth_throttle *self, int socket,
                                     const char *peer_ip, const char *user,
                                     bool reset_user) {

    ov_auth_throttle_record_success_at(self, socket, peer_ip, user, reset_user,
                                       ov_auth_throttle_now_usec());
}

/*----------------------------------------------------------------------------*/

void ov_auth_throttle_connection_closed(ov_auth_throttle *self, int socket) {

    if (!self || (socket < 0))
        return;

    if (0 != pthread_mutex_lock(&self->lock))
        return;

    ThrottleEntry *se = ov_dict_get(self->sockets, (void *)(intptr_t)socket);
    if (se)
        sockets_remove(self, se);

    pthread_mutex_unlock(&self->lock);
}

/*----------------------------------------------------------------------------*/

void ov_auth_throttle_cleanup_at(ov_auth_throttle *self, uint64_t now_usec) {

    if (!self)
        return;

    if (0 != pthread_mutex_lock(&self->lock))
        return;

    partition_cleanup(&self->users, now_usec, self->config.forget_usec);
    partition_cleanup(&self->ips, now_usec, self->config.forget_usec);
    partition_cleanup(&self->nets, now_usec, self->config.forget_usec);
    sockets_cleanup(self, now_usec);

    pthread_mutex_unlock(&self->lock);
}

/*----------------------------------------------------------------------------*/

void ov_auth_throttle_cleanup(ov_auth_throttle *self) {

    ov_auth_throttle_cleanup_at(self, ov_auth_throttle_now_usec());
}

/*----------------------------------------------------------------------------*/

size_t ov_auth_throttle_user_count(ov_auth_throttle *self) {

    if (!self)
        return 0;

    if (0 != pthread_mutex_lock(&self->lock))
        return 0;

    size_t n = partition_count(&self->users);
    pthread_mutex_unlock(&self->lock);
    return n;
}

/*----------------------------------------------------------------------------*/

bool ov_auth_throttle_has_user(ov_auth_throttle *self, const char *user) {

    if (!self || !user || !user[0])
        return false;

    if (0 != pthread_mutex_lock(&self->lock))
        return false;

    char user_buf[USER_KEY_MAX];
    user = user_key(user, user_buf);
    bool found = user && (NULL != ov_dict_get(self->users.map, user));
    pthread_mutex_unlock(&self->lock);
    return found;
}

/*----------------------------------------------------------------------------*/

uint64_t ov_auth_throttle_user_last_seen(ov_auth_throttle *self,
                                         const char *user) {

    if (!self || !user || !user[0])
        return 0;

    if (0 != pthread_mutex_lock(&self->lock))
        return 0;

    char user_buf[USER_KEY_MAX];
    user = user_key(user, user_buf);
    ThrottleEntry *e = user ? ov_dict_get(self->users.map, user) : NULL;
    uint64_t ts = e ? e->last_seen_usec : 0;
    pthread_mutex_unlock(&self->lock);
    return ts;
}

/*----------------------------------------------------------------------------*/

bool ov_auth_peer_ip(int socket, char out[OV_HOST_NAME_MAX]) {

    if ((socket < 0) || !out)
        return false;

    ov_socket_data remote = {0};
    if (!ov_socket_get_data(socket, NULL, &remote) || (0 == remote.host[0]))
        return false;

    ov_string_copy(out, remote.host, OV_HOST_NAME_MAX);
    return true;
}

/*----------------------------------------------------------------------------*/

static void wipe_param_key(ov_value *param, const char *key) {

    const char *str = ov_value_get_string(ov_value_object_get(param, key));
    if (str)
        OPENSSL_cleanse((void *)str, strlen(str));
    ov_value_object_del(param, key);
}

/*----------------------------------------------------------------------------*/

ov_value *ov_auth_sanitize_request(const ov_value *msg) {

    if (!msg)
        return NULL;

    ov_value *copy = NULL;
    if (!ov_value_copy((void **)&copy, msg))
        return NULL;

    ov_value *param = ov_value_object_get(copy, OV_KEY_PARAMETER);
    if (ov_value_is_object(param)) {
        wipe_param_key(param, OV_KEY_PASSWORD);
        wipe_param_key(param, OV_AUTH_KEY_CURRENT_PASSWORD);
        wipe_param_key(param, "session");
    }

    return copy;
}

/*----------------------------------------------------------------------------*/

void ov_auth_cleanse_request_secrets(ov_value *msg) {

    if (!msg)
        return;

    ov_value *param = ov_value_object_get(msg, OV_KEY_PARAMETER);
    if (!ov_value_is_object(param))
        return;

    wipe_param_key(param, OV_KEY_PASSWORD);
    wipe_param_key(param, OV_AUTH_KEY_CURRENT_PASSWORD);
    wipe_param_key(param, "session");
}
