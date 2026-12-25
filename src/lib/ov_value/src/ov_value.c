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
        @file           ov_value.c
        @author         Markus Töpfer

        @date           2026-12-09

        @ingroup        ov_value

        @brief          Core implementation of the compact 32-byte ov_value
                        data structure (SSO strings, contiguous arrays,
                        hybrid open-addressing objects, iterative free/copy,
                        RFC 6901 JSON Pointer).

        ------------------------------------------------------------------------
*/
#include "ov_value_internal.h"

#include <errno.h>
#include <locale.h>
#include <ov_base/ov_random.h>
#include <ov_base/ov_utils.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <xlocale.h>
#elif defined(__linux__) && !defined(_GNU_SOURCE)
/* declared by stdlib.h with _GNU_SOURCE only, which the build does not set */
extern double strtod_l(const char *str, char **end, locale_t locale);
#endif

/*
 *      ------------------------------------------------------------------------
 *
 *      CONFIG & HASH
 *
 *      ------------------------------------------------------------------------
 */

ov_value_config ov_value_config_default(void) {

    ov_value_config cfg = {
        .limits =
            {
                .max_depth = OV_VALUE_DEFAULT_MAX_DEPTH,
                .max_nodes = OV_VALUE_DEFAULT_MAX_NODES,
                .max_alias_expansions = OV_VALUE_DEFAULT_MAX_ALIAS_EXPANSIONS,
                .max_string_length = OV_VALUE_DEFAULT_MAX_STRING_LENGTH,
                .max_input_size = OV_VALUE_DEFAULT_MAX_INPUT_SIZE,
            },
        .options =
            {
                .reject_duplicate_keys = true,
                .enable_merge_key = true,
                .allow_int_map_keys = false,
            },
    };
    return cfg;
}

#define OV_VALUE_MAX_NODES_LIMIT 10000000u
#define OV_VALUE_MAX_STRING_LENGTH_LIMIT (64u * 1024u * 1024u)
#define OV_VALUE_MAX_INPUT_SIZE_LIMIT (256u * 1024u * 1024u)

ov_value_config ov_value_normalize_config(ov_value_config cfg) {

    if (0 == cfg.limits.max_depth)
        cfg.limits.max_depth = OV_VALUE_DEFAULT_MAX_DEPTH;
    if (cfg.limits.max_depth > OV_VALUE_MAX_DEPTH_LIMIT)
        cfg.limits.max_depth = OV_VALUE_MAX_DEPTH_LIMIT;
    if (0 == cfg.limits.max_nodes)
        cfg.limits.max_nodes = OV_VALUE_DEFAULT_MAX_NODES;
    if (cfg.limits.max_nodes > OV_VALUE_MAX_NODES_LIMIT)
        cfg.limits.max_nodes = OV_VALUE_MAX_NODES_LIMIT;
    if (0 == cfg.limits.max_alias_expansions)
        cfg.limits.max_alias_expansions = OV_VALUE_DEFAULT_MAX_ALIAS_EXPANSIONS;
    if (0 == cfg.limits.max_string_length)
        cfg.limits.max_string_length = OV_VALUE_DEFAULT_MAX_STRING_LENGTH;
    if (cfg.limits.max_string_length > OV_VALUE_MAX_STRING_LENGTH_LIMIT)
        cfg.limits.max_string_length = OV_VALUE_MAX_STRING_LENGTH_LIMIT;
    if (0 == cfg.limits.max_input_size)
        cfg.limits.max_input_size = OV_VALUE_DEFAULT_MAX_INPUT_SIZE;
    if (cfg.limits.max_input_size > OV_VALUE_MAX_INPUT_SIZE_LIMIT)
        cfg.limits.max_input_size = OV_VALUE_MAX_INPUT_SIZE_LIMIT;
    return cfg;
}

/*----------------------------------------------------------------------------*/

/* Object keys come from untrusted input (JSON, YAML, CBOR, TOML documents).
 * An unkeyed hash lets an attacker precompute keys that all land in the same
 * slot, turning every insert and lookup into a linear scan. Keys are hashed
 * with SipHash-1-3 under a random per-process key instead. */

static pthread_once_t g_hash_seed_once = PTHREAD_ONCE_INIT;
static uint64_t g_hash_k0 = 0x736f6d6570736575ULL;
static uint64_t g_hash_k1 = 0x646f72616e646f6dULL;

#define HASH_K0_DEFAULT 0x736f6d6570736575ULL
#define HASH_K1_DEFAULT 0x646f72616e646f6dULL

static uint64_t splitmix64(uint64_t *state) {

    uint64_t z = (*state += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

/* A key without the random source: the clocks, the process and where the
 * loader put us (stack, heap, code). Not secret from whoever can read our
 * memory map, but not the constant everybody can read in the source. */
static void fallback_hash_seed(uint64_t keys[2]) {

    static _Atomic uint64_t calls = 0;

    struct timespec realtime = {0};
    struct timespec monotonic = {0};
    clock_gettime(CLOCK_REALTIME, &realtime);
    clock_gettime(CLOCK_MONOTONIC, &monotonic);

    void *heap = malloc(1);

    uint64_t state = (uint64_t)realtime.tv_sec;
    state = splitmix64(&state) ^ (uint64_t)realtime.tv_nsec;
    state = splitmix64(&state) ^ (uint64_t)monotonic.tv_sec;
    state = splitmix64(&state) ^ (uint64_t)monotonic.tv_nsec;
    state = splitmix64(&state) ^ (uint64_t)getpid();
    state = splitmix64(&state) ^ (uint64_t)(uintptr_t)&state;
    state = splitmix64(&state) ^ (uint64_t)(uintptr_t)heap;
    state = splitmix64(&state) ^ (uint64_t)(uintptr_t)&g_hash_k0;
    state = splitmix64(&state) ^
            (atomic_fetch_add_explicit(&calls, 1, memory_order_relaxed) + 1);

    free(heap);

    keys[0] = splitmix64(&state);
    keys[1] = splitmix64(&state);
}

/* The random source is a parameter for the test to let it fail.
 * @return false if the key was made up without the random source */
static bool hash_seed_from(bool (*random_bytes)(uint8_t *, size_t)) {

    uint64_t keys[2] = {0};
    bool ok = false;

    /* The key silently stayed the constant of the source if the random
     * source failed: asked again, then made up from what differs between
     * processes. */

    for (int attempt = 0; (!ok) && (attempt < 3); ++attempt) {
        ok = random_bytes((uint8_t *)keys, sizeof(keys));
    }

    if (!ok) {
        fallback_hash_seed(keys);
    }

    if ((HASH_K0_DEFAULT == keys[0]) && (HASH_K1_DEFAULT == keys[1])) {
        keys[0] = ~keys[0];
    }

    g_hash_k0 = keys[0];
    g_hash_k1 = keys[1];

    return ok;
}

static void init_hash_seed(void) {

    /* Once per process: whoever runs it learns that the keys of objects
     * are less hard to guess than they should be */
    if (!hash_seed_from(ov_random_bytes_with_zeros))
        ov_log_warning("No random bytes for the hash key of value objects - "
                       "using a key made up from time and addresses");
}

static inline uint64_t rotl64(uint64_t x, int b) {
    return (x << b) | (x >> (64 - b));
}

#define SIPROUND                                                               \
    do {                                                                       \
        v0 += v1;                                                              \
        v1 = rotl64(v1, 13);                                                   \
        v1 ^= v0;                                                              \
        v0 = rotl64(v0, 32);                                                   \
        v2 += v3;                                                              \
        v3 = rotl64(v3, 16);                                                   \
        v3 ^= v2;                                                              \
        v0 += v3;                                                              \
        v3 = rotl64(v3, 21);                                                   \
        v3 ^= v0;                                                              \
        v2 += v1;                                                              \
        v1 = rotl64(v1, 17);                                                   \
        v1 ^= v2;                                                              \
        v2 = rotl64(v2, 32);                                                   \
    } while (0)

uint64_t ov_value_hash(const char *data, size_t len) {

    pthread_once(&g_hash_seed_once, init_hash_seed);

    const uint8_t *in = (const uint8_t *)data;
    uint64_t v0 = 0x736f6d6570736575ULL ^ g_hash_k0;
    uint64_t v1 = 0x646f72616e646f6dULL ^ g_hash_k1;
    uint64_t v2 = 0x6c7967656e657261ULL ^ g_hash_k0;
    uint64_t v3 = 0x7465646279746573ULL ^ g_hash_k1;

    uint64_t b = ((uint64_t)len) << 56;
    const uint8_t *end = in + (len & ~(size_t)7);

    for (; in != end; in += 8) {
        uint64_t m;
        memcpy(&m, in, 8);
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
        m = __builtin_bswap64(m);
#endif
        v3 ^= m;
        SIPROUND;
        v0 ^= m;
    }

    for (size_t i = 0; i < (len & 7); i++)
        b |= ((uint64_t)in[i]) << (8 * i);

    v3 ^= b;
    SIPROUND;
    v0 ^= b;

    v2 ^= 0xff;
    SIPROUND;
    SIPROUND;
    SIPROUND;

    return v0 ^ v1 ^ v2 ^ v3;
}

#undef SIPROUND

/*----------------------------------------------------------------------------*/

/* strtod and printf follow LC_NUMERIC: under a locale with a decimal comma
 * "2.75" would parse as 2 and 1.5 would print as "1,5". All codecs convert
 * numbers through these helpers, which use the C locale: strtod_l takes it,
 * for printf the calling thread is switched to it. */

static pthread_once_t g_c_locale_once = PTHREAD_ONCE_INIT;
static locale_t g_c_locale = (locale_t)0;

static void init_c_locale(void) {
    g_c_locale = newlocale(LC_NUMERIC_MASK, "C", (locale_t)0);
}

double ov_value_strtod(const char *str, char **end) {

    pthread_once(&g_c_locale_once, init_c_locale);

    errno = 0;

    /* (without memory for the locale there is none) */
    return g_c_locale ? strtod_l(str, end, g_c_locale) : strtod(str, end);
}

int ov_value_format_double(char *buf, size_t size, double value) {

    pthread_once(&g_c_locale_once, init_c_locale);

    locale_t old = (locale_t)0;
    if (g_c_locale)
        old = uselocale(g_c_locale);

    /* The shortest one which is read as the same value: 0.1 of a config was
     * written as 0.10000000000000001. Integers of 16 and 17 digits stay
     * integers, %.15g writes an exponent. */
    const double size_of = fabs(value);
    const int fewest = ((1e15 <= size_of) && (1e17 > size_of)) ? 17 : 15;

    int n = -1;
    for (int digits = fewest; digits <= 17; digits++) {

        n = snprintf(buf, size, "%.*g", digits, value);
        if ((0 > n) || ((size_t)n >= size) || !isfinite(value) ||
            (strtod(buf, NULL) == value))
            break;
    }

    if (g_c_locale)
        uselocale(old);

    return n;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      INTERNAL ALLOCATION & CONTAINER HELPERS
 *
 *      ------------------------------------------------------------------------
 */

static inline ov_value *value_alloc(ov_value_type type) {

    ov_value *v = calloc(1, sizeof(ov_value));
    if (!v)
        return NULL;
    v->magic_byte = OV_VALUE_MAGIC_BYTE;
    v->type = (uint8_t)type;
    return v;
}

/*----------------------------------------------------------------------------*/

static bool obj_rebuild_index(ov_value *obj, uint32_t min_buckets) {

    uint32_t cap = 16;
    while (cap < min_buckets && cap < (1u << 30))
        cap <<= 1;

    uint32_t *idx = malloc((size_t)cap * sizeof(uint32_t));
    if (!idx)
        return false;

    for (uint32_t i = 0; i < cap; i++)
        idx[i] = OV_VALUE_HASH_EMPTY;

    uint32_t mask = cap - 1u;
    for (uint32_t i = 0; i < obj->size; i++) {
        uint32_t slot = (uint32_t)(obj->as.obj.entries[i].hash & mask);
        while (idx[slot] != OV_VALUE_HASH_EMPTY)
            slot = (slot + 1u) & mask;
        idx[slot] = i;
    }

    free(obj->as.obj.index);
    obj->as.obj.index = idx;
    obj->as.obj.index_mask = mask;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Removes entry pos from the index (backward shift deletion for linear
 * probing, no tombstones) and renumbers the entries behind pos, which are
 * about to move down by one. */
static void obj_index_remove(ov_value *obj, uint32_t pos, uint64_t hash) {

    uint32_t *index = obj->as.obj.index;
    uint32_t mask = obj->as.obj.index_mask;
    const OvValueEntry *entries = obj->as.obj.entries;

    uint32_t hole = (uint32_t)(hash & mask);
    while (index[hole] != pos)
        hole = (hole + 1u) & mask;

    uint32_t j = hole;
    while (true) {
        j = (j + 1u) & mask;
        uint32_t e = index[j];
        if (OV_VALUE_HASH_EMPTY == e)
            break;
        /* The entry may stay if its home slot lies cyclically in (hole, j] */
        uint32_t home = (uint32_t)(entries[e].hash & mask);
        bool stays = (hole <= j) ? (hole < home && home <= j)
                                 : (hole < home || home <= j);
        if (stays)
            continue;
        index[hole] = e;
        hole = j;
    }
    index[hole] = OV_VALUE_HASH_EMPTY;

    /* Few entries behind pos (a key added late, the usual one to remove):
     * only their slots are renumbered, each one found from its home slot.
     * Many of them: one pass over all slots, which is sequential memory
     * and cheaper than a probe per entry then. Removing every key of a
     * large object from its end was O(n^2) with the pass for each key. */
    uint32_t behind = obj->size - 1u - pos;

    if ((uint64_t)behind * 8u <= (uint64_t)mask + 1u) {

        /* Ascending: the slot of entry i still holds i when it is looked
         * for, the ones renumbered before hold a smaller number */
        for (uint32_t i = pos + 1u; i < obj->size; i++) {
            uint32_t slot = (uint32_t)(entries[i].hash & mask);
            while (index[slot] != i)
                slot = (slot + 1u) & mask;
            index[slot] = i - 1u;
        }
        return;
    }

    for (uint32_t i = 0; i <= mask; i++) {
        if (OV_VALUE_HASH_EMPTY != index[i] && index[i] > pos)
            index[i]--;
    }
}

/*----------------------------------------------------------------------------*/

static int64_t obj_find_entry(const ov_value *obj, const char *key,
                              size_t key_len, uint64_t hash) {

    if (0 == obj->size)
        return -1;

    const OvValueEntry *entries = obj->as.obj.entries;

    /* Fast linear scan for small objects (fits in 1-2 cache lines) */
    if (!obj->as.obj.index) {
        for (uint32_t i = 0; i < obj->size; i++) {
            if (entries[i].hash == hash && entries[i].key_len == key_len &&
                (0 == key_len || 0 == memcmp(entries[i].key, key, key_len)))
                return (int64_t)i;
        }
        return -1;
    }

    /* O(1) open-addressing lookup for larger objects */
    uint32_t mask = obj->as.obj.index_mask;
    uint32_t slot = (uint32_t)(hash & mask);

    while (true) {
        uint32_t idx = obj->as.obj.index[slot];
        if (idx == OV_VALUE_HASH_EMPTY)
            return -1;

        const OvValueEntry *e = &entries[idx];
        if (e->hash == hash && e->key_len == key_len &&
            (0 == key_len || 0 == memcmp(e->key, key, key_len)))
            return (int64_t)idx;
        slot = (slot + 1u) & mask;
    }
}

/*----------------------------------------------------------------------------*/

static void free_single_shallow(ov_value *v) {

    if (!v)
        return;

    switch (v->type) {
    case OV_VALUE_STRING:
        if (!(v->flags & OV_VALUE_FLAG_SSO))
            free(v->as.heap.data);
        break;
    case OV_VALUE_BYTES:
        free(v->as.heap.data);
        break;
    case OV_VALUE_ARRAY:
        free(v->as.arr.items);
        break;
    case OV_VALUE_OBJECT:
        for (uint32_t i = 0; i < v->size; i++)
            free(v->as.obj.entries[i].key);
        free(v->as.obj.entries);
        free(v->as.obj.index);
        break;
    default:
        break;
    }

    v->magic_byte = 0;
    free(v);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      CONSTRUCTORS & LIFECYCLE
 *
 *      ------------------------------------------------------------------------
 */

ov_value *ov_value_cast(const void *data) {

    if (!data)
        return NULL;
    if (OV_VALUE_MAGIC_BYTE != ov_magic_u16(data))
        return NULL;
    return (ov_value *)data;
}

ov_value *ov_value_null(void) { return value_alloc(OV_VALUE_NULL); }

ov_value *ov_value_bool(bool value) {
    ov_value *v = value_alloc(OV_VALUE_BOOL);
    if (v)
        v->as.boolean = value;
    return v;
}

ov_value *ov_value_true(void) { return ov_value_bool(true); }

ov_value *ov_value_false(void) { return ov_value_bool(false); }

ov_value *ov_value_int(int64_t value) {
    ov_value *v = value_alloc(OV_VALUE_INT);
    if (v)
        v->as.i64 = value;
    return v;
}

ov_value *ov_value_double(double value) {
    ov_value *v = value_alloc(OV_VALUE_DOUBLE);
    if (v)
        v->as.f64 = value;
    return v;
}

ov_value *ov_value_number(double value) { return ov_value_double(value); }

bool ov_value_text_to_write(const char *text, size_t len, char **copy,
                            size_t *copy_len) {

    *copy = NULL;
    *copy_len = len;

    if (0 == len)
        return true;

    if (!text)
        return false;

    if (ov_utf8_validate_sequence((const uint8_t *)text, len))
        return true;

    if (len > SIZE_MAX / 3)
        return false;

    static const uint8_t unknown[] = {0xEF, 0xBF, 0xBD}; // U+FFFD

    // (each byte is three at most)
    char *out = malloc(3 * len);
    if (!out)
        return false;

    size_t used = 0;

    while (0 < len) {

        const uint8_t *end =
            ov_utf8_last_valid((const uint8_t *)text, len, false);
        const size_t valid = end ? (size_t)(end - (const uint8_t *)text) : 0;

        memcpy(out + used, text, valid);
        used += valid;
        text += valid;
        len -= valid;

        if (0 == len)
            break;

        memcpy(out + used, unknown, sizeof(unknown));
        used += sizeof(unknown);
        text++;
        len--;
    }

    *copy = out;
    *copy_len = used;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_value_keys_differ(const ov_value *object) {

    const uint32_t count = object->size;
    const OvValueEntry *entries = object->as.obj.entries;

    /* The keys as they are written, once there is one which is changed:
     * compared with each other, many such keys took a time quadratic to their
     * number. */
    ov_value *written = NULL;
    bool result = false;

    for (uint32_t i = 0; i < count; i++) {

        if (ov_utf8_validate_sequence((const uint8_t *)entries[i].key,
                                      entries[i].key_len))
            continue;

        written = ov_value_object();
        if (!written)
            return false;

        break;
    }

    if (!written)
        return true;

    for (uint32_t i = 0; i < count; i++) {

        char *key = NULL;
        size_t len = 0;
        bool exists = false;

        if (!ov_value_text_to_write(entries[i].key, entries[i].key_len, &key,
                                    &len))
            goto done;

        ov_value *val = ov_value_null();
        const bool added = ov_value_object_add_len(
            written, key ? key : entries[i].key, len, val, &exists);

        free(key);

        if (added)
            continue;

        ov_value_free(val);

        if (exists)
            ov_log_error("two keys of an object differ in bytes only which are "
                         "no UTF-8: not written");
        goto done;
    }

    result = true;

done:
    /* (the analyzer does not see that ov_value_free frees it: it has no
     * parent) */
    // NOLINTBEGIN(clang-analyzer-unix.Malloc)
    ov_value_free(written);
    return result;
    // NOLINTEND(clang-analyzer-unix.Malloc)
}

/*----------------------------------------------------------------------------*/

void ov_value_position(const uint8_t *buf, size_t offset, size_t *line,
                       size_t *col) {

    size_t l = 1;
    size_t c = 1;

    // a byte order mark is no column
    const bool bom =
        (3 <= offset) && (0 == memcmp(buf, "\xEF\xBB\xBF", 3));

    for (size_t i = bom ? 3 : 0; i < offset; i++) {
        if (buf[i] == '\n') {
            l++;
            c = 1;
        } else {
            c++;
        }
    }
    *line = l;
    *col = c;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_value_string_len(const char *str, size_t len) {

    if (!str && len > 0)
        return NULL;
    if (len > UINT32_MAX - 1u)
        return NULL;

    ov_value *v = value_alloc(OV_VALUE_STRING);
    if (!v)
        return NULL;

    if (!ov_value_set_string_len(v, str ? str : "", len)) {
        free(v);
        return NULL;
    }
    return v;
}

ov_value *ov_value_string(const char *str) {

    if (!str)
        return ov_value_string_len("", 0);
    return ov_value_string_len(str, strlen(str));
}

ov_value *ov_value_bytes(const uint8_t *data, size_t len) {

    if (!data && len > 0)
        return NULL;
    if (len > UINT32_MAX)
        return NULL;

    ov_value *v = value_alloc(OV_VALUE_BYTES);
    if (!v)
        return NULL;

    if (len > 0) {
        v->as.heap.data = malloc(len);
        if (!v->as.heap.data) {
            free(v);
            return NULL;
        }
        memcpy(v->as.heap.data, data, len);
        v->as.heap.cap = (uint32_t)len;
        v->size = (uint32_t)len;
    }
    return v;
}

ov_value *ov_value_array_with_capacity(size_t capacity) {

    if (capacity > UINT32_MAX)
        return NULL;

    ov_value *v = value_alloc(OV_VALUE_ARRAY);
    if (!v)
        return NULL;

    if (capacity > 0) {
        v->as.arr.items = malloc(capacity * sizeof(ov_value *));
        if (!v->as.arr.items) {
            free(v);
            return NULL;
        }
        v->as.arr.cap = (uint32_t)capacity;
    }
    return v;
}

ov_value *ov_value_array(void) { return ov_value_array_with_capacity(0); }

ov_value *ov_value_object_with_capacity(size_t capacity) {

    if (capacity > UINT32_MAX)
        return NULL;

    ov_value *v = value_alloc(OV_VALUE_OBJECT);
    if (!v)
        return NULL;

    if (capacity > 0 && !ov_value_object_reserve(v, capacity)) {
        // the entries may be reserved already, without an index
        free_single_shallow(v);
        return NULL;
    }
    return v;
}

ov_value *ov_value_object(void) { return ov_value_object_with_capacity(0); }

/*----------------------------------------------------------------------------*/

/* Frees a value and its descendants, whether it has a parent or not: for
 * the children of a value that goes and the slots it empties itself */
static void *free_tree(ov_value *root) {

    if (!ov_value_cast(root))
        return NULL;

    /* Fast path for leaf nodes: zero heap stack allocation */
    if (OV_VALUE_ARRAY != root->type && OV_VALUE_OBJECT != root->type) {
        free_single_shallow(root);
        return NULL;
    }

    /* Iterative worklist destruction (stack-overflow proof) */
    ov_value *small_stack[64];
    ov_value **stack = small_stack;
    size_t sp = 0;
    size_t cap = 64;

    stack[sp++] = root;

    while (sp > 0) {
        ov_value *cur = stack[--sp];
        if (!ov_value_cast(cur))
            continue;

        size_t need = 0;
        if (OV_VALUE_ARRAY == cur->type)
            need = cur->size;
        else if (OV_VALUE_OBJECT == cur->type)
            need = cur->size;

        if (need > 0 && ((sp > cap) || (need > cap - sp))) {
            size_t new_cap = cap;
            ov_value **ns = NULL;
            const size_t max_elems = SIZE_MAX / sizeof(ov_value *);

            if ((need <= SIZE_MAX - sp) && (sp + need <= max_elems)) {
                size_t required = sp + need;
                while (new_cap < required) {
                    if (new_cap > max_elems / 2) {
                        new_cap = required;
                        break;
                    }
                    new_cap *= 2;
                }

                if (stack == small_stack) {
                    ns = malloc(new_cap * sizeof(ov_value *));
                    if (ns)
                        memcpy(ns, small_stack, sp * sizeof(ov_value *));
                } else {
                    ns = realloc(stack, new_cap * sizeof(ov_value *));
                }
            }

            if (ns) {
                stack = ns;
                cap = new_cap;
            } else {
                /* OOM fallback: recursively free children */
                if (OV_VALUE_ARRAY == cur->type) {
                    for (uint32_t i = 0; i < cur->size; i++)
                        free_tree(cur->as.arr.items[i]);
                } else if (OV_VALUE_OBJECT == cur->type) {
                    for (uint32_t i = 0; i < cur->size; i++)
                        free_tree(cur->as.obj.entries[i].val);
                }
                free_single_shallow(cur);
                continue;
            }
        }

        if (OV_VALUE_ARRAY == cur->type) {
            for (uint32_t i = 0; i < cur->size; i++) {
                if (cur->as.arr.items[i])
                    stack[sp++] = cur->as.arr.items[i];
            }
        } else if (OV_VALUE_OBJECT == cur->type) {
            for (uint32_t i = 0; i < cur->size; i++) {
                if (cur->as.obj.entries[i].val)
                    stack[sp++] = cur->as.obj.entries[i].val;
            }
        }

        free_single_shallow(cur);
    }

    if (stack != small_stack)
        free(stack);

    return NULL;
}

/* A refused free (ov_value_free), or a refused copy into a contained
 * destination (ov_value_copy), is a bug of its caller, which a log line
 * hides: DEBUG builds abort, for the tests to fail on it. The test of the
 * refusal itself turns it off. */
#ifdef DEBUG
static bool g_child_free_aborts = true;
#else
static bool g_child_free_aborts = false;
#endif

void *ov_value_free(void *self) {

    ov_value *value = ov_value_cast(self);
    if (!value)
        return NULL;

    /* Its parent frees it again, and it is read through the parent until
     * then: refused, the value stays where it is */
    if (value->flags & OV_VALUE_FLAG_CHILD) {
        ov_log_error("Value is in an array or object - not freed, detach "
                     "it first");
        if (g_child_free_aborts)
            abort();
        return value;
    }

    return free_tree(value);
}

/*----------------------------------------------------------------------------*/

bool ov_value_clear(void *self) {

    ov_value *v = ov_value_cast(self);
    if (!v)
        return false;

    switch (v->type) {
    case OV_VALUE_NULL:
        return true;
    case OV_VALUE_BOOL:
        v->as.boolean = false;
        return true;
    case OV_VALUE_INT:
        v->as.i64 = 0;
        return true;
    case OV_VALUE_DOUBLE:
        v->as.f64 = 0.0;
        return true;
    case OV_VALUE_STRING:
        if (!(v->flags & OV_VALUE_FLAG_SSO)) {
            free(v->as.heap.data);
            v->as.heap.data = NULL;
            v->as.heap.cap = 0;
        }
        v->flags |= OV_VALUE_FLAG_SSO;
        v->as.sso[0] = '\0';
        v->size = 0;
        return true;
    case OV_VALUE_BYTES:
        free(v->as.heap.data);
        v->as.heap.data = NULL;
        v->as.heap.cap = 0;
        v->size = 0;
        return true;
    case OV_VALUE_ARRAY:
        for (uint32_t i = 0; i < v->size; i++)
            free_tree(v->as.arr.items[i]);
        v->size = 0;
        return true;
    case OV_VALUE_OBJECT:
        for (uint32_t i = 0; i < v->size; i++) {
            free(v->as.obj.entries[i].key);
            free_tree(v->as.obj.entries[i].val);
        }
        v->size = 0;
        if (v->as.obj.index) {
            uint32_t icap = v->as.obj.index_mask + 1u;
            for (uint32_t i = 0; i < icap; i++)
                v->as.obj.index[i] = OV_VALUE_HASH_EMPTY;
        }
        return true;
    default:
        return false;
    }
}

/*----------------------------------------------------------------------------*/

typedef struct CloneFrame {
    const ov_value *src;
    ov_value *dst;
    uint32_t idx;
    size_t depth;
} CloneFrame;

static ov_value *clone_leaf_or_shell(const ov_value *src) {

    switch (src->type) {
    case OV_VALUE_NULL:
        return ov_value_null();
    case OV_VALUE_BOOL:
        return ov_value_bool(src->as.boolean);
    case OV_VALUE_INT:
        return ov_value_int(src->as.i64);
    case OV_VALUE_DOUBLE:
        return ov_value_double(src->as.f64);
    case OV_VALUE_STRING:
        return ov_value_string_len(ov_value_get_string(src), src->size);
    case OV_VALUE_BYTES:
        return ov_value_bytes(src->as.heap.data, src->size);
    case OV_VALUE_ARRAY:
        return ov_value_array_with_capacity(src->size);
    case OV_VALUE_OBJECT:
        return ov_value_object_with_capacity(src->size);
    default:
        return NULL;
    }
}

size_t ov_value_data_size(const ov_value *v, size_t limit) {

    if (!ov_value_cast(v))
        return 0;

    const ov_value *small_stack[64];
    const ov_value **stack = small_stack;
    size_t sp = 0;
    size_t cap = 64;
    size_t total = 0;

    stack[sp++] = v;

    while (sp > 0 && total <= limit) {

        const ov_value *cur = stack[--sp];

        if (OV_VALUE_STRING == cur->type || OV_VALUE_BYTES == cur->type) {
            total += cur->size;
            continue;
        }

        if (OV_VALUE_ARRAY != cur->type && OV_VALUE_OBJECT != cur->type)
            continue;

        for (uint32_t i = 0; i < cur->size && total <= limit; i++) {

            const ov_value *child = (OV_VALUE_ARRAY == cur->type)
                                        ? cur->as.arr.items[i]
                                        : cur->as.obj.entries[i].val;
            if (OV_VALUE_OBJECT == cur->type)
                total += cur->as.obj.entries[i].key_len;
            if (!child)
                continue;

            if (sp == cap) {
                if (cap > SIZE_MAX / (2 * sizeof(ov_value *))) {
                    total = SIZE_MAX;
                    break;
                }
                const ov_value **ns = NULL;
                if (stack == small_stack) {
                    ns = malloc(2 * cap * sizeof(ov_value *));
                    if (ns)
                        memcpy(ns, small_stack, sp * sizeof(ov_value *));
                } else {
                    ns = realloc(stack, 2 * cap * sizeof(ov_value *));
                }
                if (!ns) {
                    /* Cannot measure: report as too large */
                    total = SIZE_MAX;
                    break;
                }
                stack = ns;
                cap *= 2;
            }
            stack[sp++] = child;
        }
    }

    if (stack != small_stack)
        free(stack);
    return total;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_value_clone_counted(const ov_value *src, size_t *node_count,
                                 size_t max_nodes, size_t max_depth,
                                 bool *limit_hit) {

    if (limit_hit)
        *limit_hit = false;

    if (!ov_value_cast(src))
        return NULL;

    if (node_count && max_nodes > 0) {
        if (*node_count >= max_nodes) {
            if (limit_hit)
                *limit_hit = true;
            return NULL;
        }
        (*node_count)++;
    }

    ov_value *root_dst = clone_leaf_or_shell(src);
    if (!root_dst)
        return NULL;

    if (OV_VALUE_ARRAY != src->type && OV_VALUE_OBJECT != src->type)
        return root_dst;

    CloneFrame small_stack[64];
    CloneFrame *stack = small_stack;
    size_t sp = 0;
    size_t cap = 64;

    stack[sp++] =
        (CloneFrame){.src = src, .dst = root_dst, .idx = 0, .depth = 1};

    while (sp > 0) {
        CloneFrame *top = &stack[sp - 1];

        if (top->idx >= top->src->size) {
            sp--;
            continue;
        }

        const ov_value *child_src = NULL;
        const char *entry_key = NULL;
        size_t entry_klen = 0;

        if (OV_VALUE_ARRAY == top->src->type) {
            child_src = top->src->as.arr.items[top->idx];
        } else {
            entry_key = top->src->as.obj.entries[top->idx].key;
            entry_klen = top->src->as.obj.entries[top->idx].key_len;
            child_src = top->src->as.obj.entries[top->idx].val;
        }
        top->idx++;

        if (node_count && max_nodes > 0) {
            if (*node_count >= max_nodes) {
                if (limit_hit)
                    *limit_hit = true;
                goto fail;
            }
            (*node_count)++;
        }

        ov_value *child_dst = clone_leaf_or_shell(child_src);
        if (!child_dst)
            goto fail;

        if (OV_VALUE_ARRAY == top->dst->type) {
            if (!ov_value_array_push(top->dst, child_dst)) {
                ov_value_free(child_dst);
                goto fail;
            }
        } else {
            if (!ov_value_object_set_len(top->dst, entry_key, entry_klen,
                                         child_dst)) {
                ov_value_free(child_dst);
                goto fail;
            }
        }

        if (OV_VALUE_ARRAY == child_src->type ||
            OV_VALUE_OBJECT == child_src->type) {
            size_t next_depth = top->depth + 1;
            if (max_depth > 0 && next_depth > max_depth) {
                if (limit_hit)
                    *limit_hit = true;
                goto fail;
            }

            if (child_src->size > 0) {
                if (sp == cap) {
                    if (cap > SIZE_MAX / (2 * sizeof(CloneFrame)))
                        goto fail;
                    size_t new_cap = cap * 2;
                    CloneFrame *ns = NULL;
                    if (stack == small_stack) {
                        ns = malloc(new_cap * sizeof(CloneFrame));
                        if (ns)
                            memcpy(ns, small_stack, sp * sizeof(CloneFrame));
                    } else {
                        ns = realloc(stack, new_cap * sizeof(CloneFrame));
                    }
                    if (!ns)
                        goto fail;
                    stack = ns;
                    cap = new_cap;
                }
                stack[sp++] = (CloneFrame){.src = child_src,
                                           .dst = child_dst,
                                           .idx = 0,
                                           .depth = next_depth};
            }
        }
    }

    if (stack != small_stack)
        free(stack);
    return root_dst;

fail:
    /* Neither root_dst nor a child_dst leaks: ov_value_free releases them
     * (child_dst within root_dst or by itself), which clang-analyzer cannot
     * follow, as it loses the magic byte read by memcpy in ov_value_cast. */
    // NOLINTBEGIN(clang-analyzer-unix.Malloc)
    if (stack != small_stack)
        free(stack);
    return ov_value_free(root_dst);
    // NOLINTEND(clang-analyzer-unix.Malloc)
}

ov_value *ov_value_clone(const ov_value *src) {
    return ov_value_clone_counted(src, NULL, 0, 0, NULL);
}

void *ov_value_copy(void **dest, const void *src) {

    if (!dest || !ov_value_cast(src))
        return NULL;

    /* The destination is released, which a value in a container must not
     * be (ov_value_free) */
    ov_value *old = ov_value_cast(*dest);
    if (old && (old->flags & OV_VALUE_FLAG_CHILD)) {
        ov_log_error("Destination is in an array or object - not replaced");
        /* The same bug of the caller as a refused free: DEBUG aborts */
        if (g_child_free_aborts)
            abort();
        return NULL;
    }

    ov_value *cloned = ov_value_clone((const ov_value *)src);
    if (!cloned)
        return NULL;

    if (*dest)
        ov_value_free(*dest);

    *dest = cloned;
    return cloned;
}

/*----------------------------------------------------------------------------*/

typedef struct EqPair {
    const ov_value *a;
    const ov_value *b;
} EqPair;

bool ov_value_equals(const ov_value *a, const ov_value *b) {

    if (a == b)
        return true;
    if (!ov_value_cast(a) || !ov_value_cast(b))
        return false;

    EqPair small_stack[64];
    EqPair *stack = small_stack;
    size_t sp = 0;
    size_t cap = 64;
    bool result = true;

    stack[sp++] = (EqPair){.a = a, .b = b};

    while (sp > 0) {
        EqPair cur = stack[--sp];
        const ov_value *va = cur.a;
        const ov_value *vb = cur.b;

        if (va == vb)
            continue;
        if (!va || !vb) {
            result = false;
            break;
        }

        if (ov_value_is_number(va) && ov_value_is_number(vb)) {
            if (va->type == OV_VALUE_INT && vb->type == OV_VALUE_INT) {
                if (va->as.i64 != vb->as.i64) {
                    result = false;
                    break;
                }
            } else if (va->type == OV_VALUE_INT || vb->type == OV_VALUE_INT) {
                int64_t iv =
                    (va->type == OV_VALUE_INT) ? va->as.i64 : vb->as.i64;
                double dv =
                    (va->type == OV_VALUE_INT) ? vb->as.f64 : va->as.f64;
                if (!isfinite(dv) || (dv < -9223372036854775808.0) ||
                    (dv >= 9223372036854775808.0) || (trunc(dv) != dv) ||
                    ((int64_t)dv != iv)) {
                    result = false;
                    break;
                }
            } else {
                double da = va->as.f64;
                double db = vb->as.f64;
                if (isnan(da) && isnan(db)) {
                    /* treat NaN == NaN for structural CBOR round-trip equality */
                } else if (da != db) {
                    result = false;
                    break;
                }
            }
            continue;
        }

        if (va->type != vb->type) {
            result = false;
            break;
        }

        switch (va->type) {
        case OV_VALUE_NULL:
            break;
        case OV_VALUE_BOOL:
            if (va->as.boolean != vb->as.boolean)
                result = false;
            break;
        case OV_VALUE_STRING:
            if (va->size != vb->size ||
                (va->size > 0 &&
                 0 != memcmp(ov_value_get_string(va), ov_value_get_string(vb),
                             va->size)))
                result = false;
            break;
        case OV_VALUE_BYTES:
            if (va->size != vb->size ||
                (va->size > 0 &&
                 0 != memcmp(va->as.heap.data, vb->as.heap.data, va->size)))
                result = false;
            break;
        case OV_VALUE_ARRAY:
            if (va->size != vb->size) {
                result = false;
                break;
            }
            if (va->size > SIZE_MAX - sp) {
                result = false;
                break;
            }
            if (sp + va->size > cap) {
                size_t need = sp + va->size;
                size_t new_cap = cap;
                while (new_cap < need) {
                    if (new_cap > SIZE_MAX / 2) {
                        new_cap = need;
                        break;
                    }
                    new_cap *= 2;
                }
                if (new_cap > SIZE_MAX / sizeof(EqPair)) {
                    result = false;
                    break;
                }
                EqPair *ns = (stack == small_stack)
                                 ? malloc(new_cap * sizeof(EqPair))
                                 : realloc(stack, new_cap * sizeof(EqPair));
                if (!ns) {
                    result = false;
                    break;
                }
                if (stack == small_stack)
                    memcpy(ns, small_stack, sp * sizeof(EqPair));
                stack = ns;
                cap = new_cap;
            }
            for (uint32_t i = 0; i < va->size; i++) {
                stack[sp++] = (EqPair){.a = va->as.arr.items[i],
                                       .b = vb->as.arr.items[i]};
            }
            break;
        case OV_VALUE_OBJECT:
            if (va->size != vb->size) {
                result = false;
                break;
            }
            if (va->size > SIZE_MAX - sp) {
                result = false;
                break;
            }
            if (sp + va->size > cap) {
                size_t need = sp + va->size;
                size_t new_cap = cap;
                while (new_cap < need) {
                    if (new_cap > SIZE_MAX / 2) {
                        new_cap = need;
                        break;
                    }
                    new_cap *= 2;
                }
                if (new_cap > SIZE_MAX / sizeof(EqPair)) {
                    result = false;
                    break;
                }
                EqPair *ns = (stack == small_stack)
                                 ? malloc(new_cap * sizeof(EqPair))
                                 : realloc(stack, new_cap * sizeof(EqPair));
                if (!ns) {
                    result = false;
                    break;
                }
                if (stack == small_stack)
                    memcpy(ns, small_stack, sp * sizeof(EqPair));
                stack = ns;
                cap = new_cap;
            }
            for (uint32_t i = 0; i < va->size; i++) {
                const OvValueEntry *ea = &va->as.obj.entries[i];
                int64_t bi = obj_find_entry(vb, ea->key, ea->key_len, ea->hash);
                if (bi < 0) {
                    result = false;
                    break;
                }
                stack[sp++] =
                    (EqPair){.a = ea->val, .b = vb->as.obj.entries[bi].val};
            }
            break;
        default:
            result = false;
            break;
        }

        if (!result)
            break;
    }

    if (stack != small_stack)
        free(stack);
    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_value_dump(FILE *stream, const void *src) {

    if (!stream || !ov_value_cast(src))
        return false;

    char *json = ov_value_json_encode_pretty((const ov_value *)src, 2);
    if (!json)
        return false;

    int r = fprintf(stream, "%s\n", json);
    free(json);
    return r >= 0;
}

ov_data_function ov_value_data_functions(void) {

    ov_data_function f = {
        .clear = ov_value_clear,
        .free = ov_value_free,
        .copy = ov_value_copy,
        .dump = ov_value_dump,
    };
    return f;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TYPE CHECKS & SCALAR ACCESSORS
 *
 *      ------------------------------------------------------------------------
 */

ov_value_type ov_value_get_type(const ov_value *self) {
    if (!ov_value_cast(self))
        return OV_VALUE_INVALID;
    return (ov_value_type)self->type;
}

bool ov_value_is_null(const ov_value *self) {
    return OV_VALUE_NULL == ov_value_get_type(self);
}

bool ov_value_is_bool(const ov_value *self) {
    return OV_VALUE_BOOL == ov_value_get_type(self);
}

bool ov_value_is_true(const ov_value *self) {
    return OV_VALUE_BOOL == ov_value_get_type(self) && self->as.boolean;
}

bool ov_value_is_false(const ov_value *self) {
    return OV_VALUE_BOOL == ov_value_get_type(self) && !self->as.boolean;
}

bool ov_value_is_int(const ov_value *self) {
    return OV_VALUE_INT == ov_value_get_type(self);
}

bool ov_value_is_double(const ov_value *self) {
    return OV_VALUE_DOUBLE == ov_value_get_type(self);
}

bool ov_value_is_number(const ov_value *self) {
    ov_value_type t = ov_value_get_type(self);
    return OV_VALUE_INT == t || OV_VALUE_DOUBLE == t;
}

bool ov_value_is_string(const ov_value *self) {
    return OV_VALUE_STRING == ov_value_get_type(self);
}

bool ov_value_is_bytes(const ov_value *self) {
    return OV_VALUE_BYTES == ov_value_get_type(self);
}

bool ov_value_is_array(const ov_value *self) {
    return OV_VALUE_ARRAY == ov_value_get_type(self);
}

bool ov_value_is_object(const ov_value *self) {
    return OV_VALUE_OBJECT == ov_value_get_type(self);
}

/*----------------------------------------------------------------------------*/

bool ov_value_get_bool(const ov_value *self) {
    return ov_value_is_bool(self) ? self->as.boolean : false;
}

int64_t ov_value_get_int(const ov_value *self) {
    if (!ov_value_cast(self))
        return 0;
    if (OV_VALUE_INT == self->type)
        return self->as.i64;
    if (OV_VALUE_DOUBLE == self->type && isfinite(self->as.f64)) {
        /* Saturate: converting a double outside the int64 range is UB.
         * 2^63 is exact as a double, INT64_MAX is not. */
        if (self->as.f64 >= 9223372036854775808.0)
            return INT64_MAX;
        if (self->as.f64 < -9223372036854775808.0)
            return INT64_MIN;
        return (int64_t)self->as.f64;
    }
    return 0;
}

double ov_value_get_double(const ov_value *self) {
    return ov_value_get_number(self);
}

double ov_value_get_number(const ov_value *self) {
    if (!ov_value_cast(self))
        return 0.0;
    if (OV_VALUE_DOUBLE == self->type)
        return self->as.f64;
    if (OV_VALUE_INT == self->type)
        return (double)self->as.i64;
    return 0.0;
}

bool ov_value_get_uint64(const ov_value *self, uint64_t max, uint64_t *out) {
    if (!ov_value_cast(self) || !out)
        return false;
    if (OV_VALUE_INT == self->type) {
        if (self->as.i64 < 0)
            return false;
        uint64_t v = (uint64_t)self->as.i64;
        if (v > max)
            return false;
        *out = v;
        return true;
    }
    if (OV_VALUE_DOUBLE == self->type) {
        double d = self->as.f64;
        if (!isfinite(d) || !(d >= 0.0) || !(d < 0x1p64))
            return false;
        /* 1000.9 is no integer, and it is above a max of 1000: it was
         * cut to 1000 and accepted. */
        if (d != trunc(d))
            return false;
        uint64_t v = (uint64_t)d;
        if (v > max)
            return false;
        *out = v;
        return true;
    }
    return false;
}

const char *ov_value_get_string(const ov_value *self) {
    if (!ov_value_is_string(self))
        return NULL;
    if (self->flags & OV_VALUE_FLAG_SSO)
        return self->as.sso;
    return self->as.heap.data ? (const char *)self->as.heap.data : "";
}

size_t ov_value_get_string_len(const ov_value *self) {
    if (!ov_value_is_string(self))
        return 0;
    return self->size;
}

const uint8_t *ov_value_get_bytes(const ov_value *self, size_t *out_len) {
    if (!ov_value_is_bytes(self)) {
        if (out_len)
            *out_len = 0;
        return NULL;
    }
    if (out_len)
        *out_len = self->size;
    return self->as.heap.data;
}

/*----------------------------------------------------------------------------*/

bool ov_value_set_bool(ov_value *self, bool value) {
    if (!ov_value_is_bool(self))
        return false;
    self->as.boolean = value;
    return true;
}

bool ov_value_set_int(ov_value *self, int64_t value) {
    if (!ov_value_is_int(self))
        return false;
    self->as.i64 = value;
    return true;
}

bool ov_value_set_double(ov_value *self, double value) {
    if (!ov_value_is_double(self))
        return false;
    self->as.f64 = value;
    return true;
}

bool ov_value_set_string_len(ov_value *self, const char *str, size_t len) {

    if (!ov_value_is_string(self))
        return false;
    if (!str && len > 0)
        return false;
    if (len > UINT32_MAX - 1u)
        return false;

    /* str may point into the current string of self (e.g. a substring of
     * ov_value_get_string(self)): copy it before the old storage is freed or
     * overwritten. The SSO buffer shares its memory with the heap pointer. */
    bool was_heap = !(self->flags & OV_VALUE_FLAG_SSO);
    uint8_t *old = was_heap ? self->as.heap.data : NULL;

    if (len <= OV_VALUE_SSO_MAX) {
        if (len > 0)
            memmove(self->as.sso, str, len);
        self->as.sso[len] = '\0';
        self->flags |= OV_VALUE_FLAG_SSO;
        self->size = (uint32_t)len;
        free(old);
        return true;
    }

    if (old && self->as.heap.cap > len) {
        memmove(old, str, len);
        old[len] = '\0';
        self->size = (uint32_t)len;
        return true;
    }

    uint8_t *buf = malloc(len + 1u);
    if (!buf)
        return false;
    memcpy(buf, str, len);
    buf[len] = '\0';

    self->as.heap.data = buf;
    self->as.heap.cap = (uint32_t)(len + 1u);
    self->flags &= (uint8_t)(~OV_VALUE_FLAG_SSO);
    self->size = (uint32_t)len;
    free(old);
    return true;
}

bool ov_value_set_string(ov_value *self, const char *str) {
    if (!str)
        return ov_value_set_string_len(self, "", 0);
    return ov_value_set_string_len(self, str, strlen(str));
}

bool ov_value_set_bytes(ov_value *self, const uint8_t *data, size_t len) {

    if (!ov_value_is_bytes(self))
        return false;
    if (!data && len > 0)
        return false;
    if (len > UINT32_MAX)
        return false;

    if (0 == len) {
        free(self->as.heap.data);
        self->as.heap.data = NULL;
        self->as.heap.cap = 0;
        self->size = 0;
        return true;
    }

    uint8_t *buf = malloc(len);
    if (!buf)
        return false;
    memcpy(buf, data, len);
    free(self->as.heap.data);
    self->as.heap.data = buf;
    self->as.heap.cap = (uint32_t)len;
    self->size = (uint32_t)len;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Finds target inside root, and if detach is set, clears the slot holding
 * it.
 * Returns 1 if target was found, 0 if it is not inside root, -1 on OOM. */
static int find_descendant(ov_value *root, const ov_value *target,
                           bool detach) {

    if (!root || (OV_VALUE_ARRAY != root->type && OV_VALUE_OBJECT != root->type))
        return 0;

    ov_value *small_stack[64];
    ov_value **stack = small_stack;
    size_t sp = 0;
    size_t cap = 64;
    int result = 0;

    stack[sp++] = root;

    while (sp > 0 && 0 == result) {

        ov_value *cur = stack[--sp];
        uint32_t n = cur->size;

        for (uint32_t i = 0; i < n; i++) {

            ov_value **slot = (OV_VALUE_ARRAY == cur->type)
                                  ? &cur->as.arr.items[i]
                                  : &cur->as.obj.entries[i].val;
            ov_value *child = *slot;
            if (!child)
                continue;

            if (child == target) {
                if (detach)
                    *slot = NULL;
                result = 1;
                break;
            }

            if (OV_VALUE_ARRAY != child->type &&
                OV_VALUE_OBJECT != child->type)
                continue;

            if (sp == cap) {
                if (cap > SIZE_MAX / (2 * sizeof(ov_value *))) {
                    result = -1;
                    break;
                }
                ov_value **ns = NULL;
                if (stack == small_stack) {
                    ns = malloc(2 * cap * sizeof(ov_value *));
                    if (ns)
                        memcpy(ns, small_stack, sp * sizeof(ov_value *));
                } else {
                    ns = realloc(stack, 2 * cap * sizeof(ov_value *));
                }
                if (!ns) {
                    result = -1;
                    break;
                }
                stack = ns;
                cap *= 2;
            }
            stack[sp++] = child;
        }
    }

    if (stack != small_stack)
        free(stack);
    return result;
}

/* Replacing a container with one of its own descendants ("hoisting" a
 * child) must not free that descendant together with the old container.
 * Clears the slot holding target inside root, so freeing root afterwards
 * leaves target alive.
 * Returns 1 if target was detached, 0 if it is not inside root, -1 on OOM. */
static int detach_descendant(ov_value *root, const ov_value *target) {
    return find_descendant(root, target, true);
}

/*----------------------------------------------------------------------------*/

/* A value without parent which goes into container: the root of the tree of
 * container makes a cycle, which is freed twice (or freed while it is
 * walked). Only a container with a parent has a root other than itself, and
 * only a container with children may be it: nothing is walked otherwise. */
static bool is_root_of(const ov_value *value, const ov_value *container) {

    if (!(container->flags & OV_VALUE_FLAG_CHILD) ||
        (value->flags & OV_VALUE_FLAG_CHILD) ||
        ((OV_VALUE_ARRAY != value->type) && (OV_VALUE_OBJECT != value->type)) ||
        (0 == value->size))
        return false;

    // (out of memory: refused as well, nothing is known)
    if (0 == find_descendant((ov_value *)value, container, false))
        return false;

    ov_log_error("Value contains the array or object it is to be put in - "
                 "refused, it is a cycle");
    return true;
}

/*----------------------------------------------------------------------------*/

/* A value goes into an array or object: refused if it is in one already.
 * The tree is no tree any more otherwise, and the value is freed twice. */
static bool is_orphan(const ov_value *value) {

    if (value->flags & OV_VALUE_FLAG_CHILD) {
        ov_log_error("Value is in an array or object already - detach it "
                     "or put in a copy");
        return false;
    }

    return true;
}

static ov_value *adopt(ov_value *value) {
    value->flags |= OV_VALUE_FLAG_CHILD;
    return value;
}

static ov_value *release(ov_value *value) {
    if (value)
        value->flags &= (uint8_t)(~OV_VALUE_FLAG_CHILD);
    return value;
}

static bool replace_slot(ov_value **slot, ov_value *value) {

    ov_value *old = *slot;
    if (old == value)
        return true;

    /* A descendant of the value it replaces is taken out of it first:
     * the one parent it has is about to go */
    int detached = detach_descendant(old, value);

    if ((detached < 0) || ((0 == detached) && !is_orphan(value)))
        return false;

    *slot = adopt(value);
    free_tree(old);
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ARRAY API
 *
 *      ------------------------------------------------------------------------
 */

size_t ov_value_array_count(const ov_value *arr) {
    return ov_value_is_array(arr) ? arr->size : 0;
}

bool ov_value_array_is_empty(const ov_value *arr) {
    return ov_value_is_array(arr) ? (0 == arr->size) : true;
}

bool ov_value_array_reserve(ov_value *arr, size_t capacity) {

    if (!ov_value_is_array(arr) || capacity > UINT32_MAX)
        return false;

    if (capacity <= arr->as.arr.cap)
        return true;

    ov_value **items = realloc(arr->as.arr.items, capacity * sizeof(ov_value *));
    if (!items)
        return false;

    arr->as.arr.items = items;
    arr->as.arr.cap = (uint32_t)capacity;
    return true;
}

bool ov_value_array_push(ov_value *arr, ov_value *item) {

    if (!ov_value_is_array(arr) || !ov_value_cast(item) || arr == item ||
        !is_orphan(item) || is_root_of(item, arr))
        return false;

    if (arr->size == arr->as.arr.cap) {
        size_t new_cap = (0 == arr->as.arr.cap) ? 4 : (size_t)arr->as.arr.cap * 2;
        if (!ov_value_array_reserve(arr, new_cap))
            return false;
    }

    arr->as.arr.items[arr->size++] = adopt(item);
    return true;
}

ov_value *ov_value_array_pop(ov_value *arr) {

    if (!ov_value_is_array(arr) || 0 == arr->size)
        return NULL;

    return release(arr->as.arr.items[--arr->size]);
}

ov_value *ov_value_array_get(const ov_value *arr, size_t index) {

    if (!ov_value_is_array(arr) || index >= arr->size)
        return NULL;

    return arr->as.arr.items[index];
}

bool ov_value_array_set(ov_value *arr, size_t index, ov_value *item) {

    if (!ov_value_is_array(arr) || !ov_value_cast(item) || arr == item ||
        index >= arr->size || is_root_of(item, arr))
        return false;

    return replace_slot(&arr->as.arr.items[index], item);
}

bool ov_value_array_insert(ov_value *arr, size_t index, ov_value *item) {

    if (!ov_value_is_array(arr) || !ov_value_cast(item) || arr == item ||
        index > arr->size || !is_orphan(item) || is_root_of(item, arr))
        return false;

    if (arr->size == arr->as.arr.cap) {
        size_t new_cap = (0 == arr->as.arr.cap) ? 4 : (size_t)arr->as.arr.cap * 2;
        if (!ov_value_array_reserve(arr, new_cap))
            return false;
    }

    if (index < arr->size) {
        memmove(&arr->as.arr.items[index + 1], &arr->as.arr.items[index],
                (arr->size - index) * sizeof(ov_value *));
    }
    arr->as.arr.items[index] = adopt(item);
    arr->size++;
    return true;
}

ov_value *ov_value_array_remove(ov_value *arr, size_t index) {

    if (!ov_value_is_array(arr) || index >= arr->size)
        return NULL;

    ov_value *item = arr->as.arr.items[index];
    arr->size--;
    if (index < arr->size) {
        memmove(&arr->as.arr.items[index], &arr->as.arr.items[index + 1],
                (arr->size - index) * sizeof(ov_value *));
    }
    return release(item);
}

bool ov_value_array_del(ov_value *arr, size_t index) {

    ov_value *item = ov_value_array_remove(arr, index);
    if (!item)
        return false;
    ov_value_free(item);
    return true;
}

bool ov_value_array_for_each(
    const ov_value *arr, void *userdata,
    bool (*callback)(size_t index, ov_value *item, void *userdata)) {

    if (!ov_value_is_array(arr) || !callback)
        return false;

    for (uint32_t i = 0; i < arr->size; i++) {
        if (!callback(i, arr->as.arr.items[i], userdata))
            return false;
    }
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      OBJECT API
 *
 *      ------------------------------------------------------------------------
 */

size_t ov_value_object_count(const ov_value *obj) {
    return ov_value_is_object(obj) ? obj->size : 0;
}

bool ov_value_object_is_empty(const ov_value *obj) {
    return ov_value_is_object(obj) ? (0 == obj->size) : true;
}

bool ov_value_object_reserve(ov_value *obj, size_t capacity) {

    if (!ov_value_is_object(obj) || capacity > (UINT32_MAX / 4u))
        return false;

    if (capacity > obj->as.obj.cap) {
        OvValueEntry *entries =
            realloc(obj->as.obj.entries, capacity * sizeof(OvValueEntry));
        if (!entries)
            return false;
        obj->as.obj.entries = entries;
        obj->as.obj.cap = (uint32_t)capacity;
    }

    if (capacity > OV_VALUE_OBJ_HASH_THRESHOLD &&
        (!obj->as.obj.index || (obj->as.obj.index_mask + 1u) < capacity * 2u)) {
        if (!obj_rebuild_index(obj, (uint32_t)(capacity * 2u)))
            return false;
    }

    return true;
}

/* Hashes and looks for the key once. With exists an entry of the key is not
 * replaced, but reported there. */
static bool object_put(ov_value *obj, const char *key, size_t key_len,
                       ov_value *value, bool *exists) {

    if (!ov_value_is_object(obj) || !key || !ov_value_cast(value) ||
        obj == value || key_len > UINT32_MAX - 1u || is_root_of(value, obj))
        return false;

    uint64_t hash = ov_value_hash(key, key_len);
    int64_t existing = obj_find_entry(obj, key, key_len, hash);

    if (existing >= 0) {
        if (exists) {
            *exists = true;
            return false;
        }
        return replace_slot(&obj->as.obj.entries[existing].val, value);
    }

    if (!is_orphan(value))
        return false;

    if (obj->size == obj->as.obj.cap) {
        size_t new_cap =
            (0 == obj->as.obj.cap) ? 4 : (size_t)obj->as.obj.cap * 2;
        if (!ov_value_object_reserve(obj, new_cap))
            return false;
    }

    /* Grow the index before anything is changed: once the entry is appended,
     * nothing may fail any more. Load factor stays <= 50%. */
    uint64_t need = ((uint64_t)obj->size + 1u) * 2u;
    bool use_index = (NULL != obj->as.obj.index) ||
                     (obj->size + 1u > OV_VALUE_OBJ_HASH_THRESHOLD);
    if (use_index) {
        if (need > (1u << 30))
            return false;
        if (!obj->as.obj.index || need > (uint64_t)obj->as.obj.index_mask + 1u) {
            if (!obj_rebuild_index(obj, (uint32_t)need))
                return false;
        }
    }

    char *kcopy = malloc(key_len + 1u);
    if (!kcopy)
        return false;
    if (key_len > 0)
        memcpy(kcopy, key, key_len);
    kcopy[key_len] = '\0';

    uint32_t idx = obj->size;
    obj->as.obj.entries[idx] = (OvValueEntry){
        .hash = hash,
        .key = kcopy,
        .key_len = (uint32_t)key_len,
        .val = adopt(value),
    };
    obj->size++;

    if (obj->as.obj.index) {
        uint32_t mask = obj->as.obj.index_mask;
        uint32_t slot = (uint32_t)(hash & mask);
        while (obj->as.obj.index[slot] != OV_VALUE_HASH_EMPTY)
            slot = (slot + 1u) & mask;
        obj->as.obj.index[slot] = idx;
    }

    return true;
}

bool ov_value_object_set_len(ov_value *obj, const char *key, size_t key_len,
                             ov_value *value) {

    return object_put(obj, key, key_len, value, NULL);
}

bool ov_value_object_add_len(ov_value *obj, const char *key, size_t key_len,
                             ov_value *value, bool *exists) {

    if (!exists)
        return false;

    *exists = false;
    return object_put(obj, key, key_len, value, exists);
}

bool ov_value_object_set(ov_value *obj, const char *key, ov_value *value) {
    if (!key)
        return false;
    return ov_value_object_set_len(obj, key, strlen(key), value);
}

ov_value *ov_value_object_get_len(const ov_value *obj, const char *key,
                                  size_t key_len) {

    if (!ov_value_is_object(obj) || !key)
        return NULL;

    uint64_t hash = ov_value_hash(key, key_len);
    int64_t idx = obj_find_entry(obj, key, key_len, hash);
    return (idx >= 0) ? obj->as.obj.entries[idx].val : NULL;
}

ov_value *ov_value_object_get(const ov_value *obj, const char *key) {
    if (!key)
        return NULL;
    return ov_value_object_get_len(obj, key, strlen(key));
}

bool ov_value_object_has(const ov_value *obj, const char *key) {
    return NULL != ov_value_object_get(obj, key);
}

ov_value *ov_value_object_remove(ov_value *obj, const char *key) {

    if (!ov_value_is_object(obj) || !key)
        return NULL;

    size_t klen = strlen(key);
    uint64_t hash = ov_value_hash(key, klen);
    int64_t pos = obj_find_entry(obj, key, klen, hash);
    if (pos < 0)
        return NULL;

    ov_value *val = obj->as.obj.entries[pos].val;

    /* Update the index in place, it must not fail and must not cost a
     * rebuild per removal. Uses the entries before they are shifted. */
    if (obj->as.obj.index) {
        if (obj->size - 1u <= OV_VALUE_OBJ_HASH_THRESHOLD) {
            free(obj->as.obj.index);
            obj->as.obj.index = NULL;
            obj->as.obj.index_mask = 0;
        } else {
            obj_index_remove(obj, (uint32_t)pos, hash);
        }
    }

    free(obj->as.obj.entries[pos].key);
    obj->size--;
    if ((uint32_t)pos < obj->size) {
        memmove(&obj->as.obj.entries[pos], &obj->as.obj.entries[pos + 1],
                (obj->size - (uint32_t)pos) * sizeof(OvValueEntry));
    }

    return release(val);
}

bool ov_value_object_del(ov_value *obj, const char *key) {

    ov_value *val = ov_value_object_remove(obj, key);
    if (!val)
        return false;
    ov_value_free(val);
    return true;
}

bool ov_value_object_for_each(
    const ov_value *obj, void *userdata,
    bool (*callback)(const char *key, ov_value *value, void *userdata)) {

    if (!ov_value_is_object(obj) || !callback)
        return false;

    for (uint32_t i = 0; i < obj->size; i++) {
        if (!callback(obj->as.obj.entries[i].key, obj->as.obj.entries[i].val,
                      userdata))
            return false;
    }
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      RFC 6901 JSON POINTER
 *
 *      ------------------------------------------------------------------------
 */

/* The segment of a pointer being decoded: on the stack, unless it is long */
typedef struct {
    char *start;
    size_t length;
    size_t cap;
    char stack[128];
} pointer_segment;

static bool segment_push(pointer_segment *seg, char c) {

    if (seg->length == seg->cap) {

        if (seg->cap > SIZE_MAX / 2)
            return false;

        size_t cap = 2 * seg->cap;
        char *grown = (seg->start == seg->stack) ? malloc(cap)
                                                 : realloc(seg->start, cap);
        if (!grown)
            return false;

        if (seg->start == seg->stack)
            memcpy(grown, seg->stack, seg->length);

        seg->start = grown;
        seg->cap = cap;
    }

    seg->start[seg->length++] = c;
    return true;
}

ov_value *ov_value_pointer_get(const ov_value *root, const char *pointer) {

    if (!ov_value_cast(root) || !pointer)
        return NULL;

    if ('\0' == pointer[0])
        return (ov_value *)root;

    if ('/' != pointer[0])
        return NULL;

    const ov_value *cur = root;
    const char *p = pointer + 1;

    /* No allocation per call: a segment of up to 128 bytes stays on the
     * stack (each call allocated a buffer, a lookup in a hot path) */
    pointer_segment seg;
    seg.start = seg.stack;
    seg.length = 0;
    seg.cap = sizeof(seg.stack);

    while (true) {
        seg.length = 0;
        while (*p && *p != '/') {
            if (*p == '~') {
                if (p[1] == '0') {
                    if (!segment_push(&seg, '~'))
                        goto fail;
                    p += 2;
                } else if (p[1] == '1') {
                    if (!segment_push(&seg, '/'))
                        goto fail;
                    p += 2;
                } else {
                    goto fail;
                }
            } else {
                if (!segment_push(&seg, *p))
                    goto fail;
                p++;
            }
        }

        if (OV_VALUE_OBJECT == cur->type) {
            cur = ov_value_object_get_len(cur, seg.start, seg.length);
            if (!cur)
                goto fail;
        } else if (OV_VALUE_ARRAY == cur->type) {
            if (0 == seg.length)
                goto fail;
            /* RFC 6901: no leading zeros except "0" */
            if (seg.length > 1 && seg.start[0] == '0')
                goto fail;
            size_t idx = 0;
            for (size_t i = 0; i < seg.length; i++) {
                uint8_t c = (uint8_t)seg.start[i];
                if (c < '0' || c > '9')
                    goto fail;
                if (idx > (SIZE_MAX - 9) / 10)
                    goto fail;
                idx = idx * 10 + (size_t)(c - '0');
            }
            cur = ov_value_array_get(cur, idx);
            if (!cur)
                goto fail;
        } else {
            goto fail;
        }

        if (*p == '\0')
            break;
        p++; /* skip '/' */
    }

    if (seg.start != seg.stack)
        free(seg.start);
    return (ov_value *)cur;

fail:
    if (seg.start != seg.stack)
        free(seg.start);
    return NULL;
}
