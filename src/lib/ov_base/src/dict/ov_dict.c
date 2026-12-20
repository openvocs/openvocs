/***
        ------------------------------------------------------------------------

        Copyright (c) 2018 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_dict.c
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2018-08-15

        @ingroup        ov_basics

        @brief          Implementation of a standard KEY/VALUE store.

        The dict consists of a hash table with SLOTS entries.
        Each slot contains a linked list with key,value pairs.
        The linked list ALWAYS starts off with a dummy pair (0, 0).
        This pair must be ignored when doing anything with the dict.


        ------------------------------------------------------------------------
*/
#include "../../include/ov_dict.h"
#include "../../include/ov_random.h"
#include "../../include/ov_utils.h"
#include "../function_sets/ov_hash_seed.h"
#include <pthread.h>
#include <string.h>

/*
 *      ------------------------------------------------------------------------
 *
 *                        INTERNAL DATA STRUCTURES
 *
 *      ------------------------------------------------------------------------
 */

static const uint16_t IMPL_DEFAULT_DICT_TYPE = 0xaffe;
static const uint64_t IMPL_DEFAULT_SLOTS = 100;

typedef struct dict_pair dict_pair;

struct dict_pair {

    void *key;
    void *value;
    uint64_t hash;
    dict_pair *next;
    /* A pair removed while the dict is iterated stays linked, so the
     * iterator never reads freed memory. It is absent for all lookups and
     * unlinked and freed when the last iteration ends. */
    bool removed;
    /* Set on the pairs a clear found, so a pair set by a destructor while
     * the clear runs is told apart from them (impl_dict_clear). */
    bool cleared;
};

/*---------------------------------------------------------------------------*/

typedef struct {

    ov_dict public;
    dict_pair **buckets;
    size_t capacity;
    size_t count;
    uint32_t iterating;
    /* Number of pairs marked removed but still linked (see dict_pair). */
    size_t removed;

} DefaultDict;

#define AS_DEFAULT_DICT(x)                                                     \
    (((ov_dict_cast(x) != 0) &&                                                \
      (IMPL_DEFAULT_DICT_TYPE == ((ov_dict *)x)->type))                        \
         ? (DefaultDict *)(x)                                                  \
         : 0)

/*
 *      ------------------------------------------------------------------------
 *
 *                        PER-PROCESS KEYED HASHING
 *
 *      ------------------------------------------------------------------------
 */

static pthread_once_t g_dict_seed_once = PTHREAD_ONCE_INIT;
static uint64_t g_dict_k0 = 0;
static uint64_t g_dict_k1 = 0;

static void init_dict_seed(void) {

    uint64_t keys[2] = {0};

    if (!ov_hash_seed(keys, 2, ov_random_bytes_with_zeros))
        ov_log_warning("No random bytes for the hash key of dicts - "
                       "using a key made up from time and addresses");

    g_dict_k0 = keys[0];
    g_dict_k1 = keys[1];
}

static inline uint64_t mix64(uint64_t x) {

    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

static bool dict_calculate_hash(const ov_dict *self, const void *key,
                                uint64_t *hash) {

    if (!self || !hash)
        return false;

    if (!ov_dict_config_is_valid(&self->config))
        return false;

    pthread_once(&g_dict_seed_once, init_dict_seed);

    /* Upgrade the default 8-bit Pearson C-string hash to full 64-bit keyed
     * SipHash-2-4 so dynamic rehashing scales beyond 256 buckets and resists
     * hash-flooding DoS without altering dict->config.key.hash. */
    if (self->config.key.hash == ov_hash_pearson_c_string) {
        if (!key) {
            *hash = 0;
        } else {
            const char *s = (const char *)key;
            *hash = ov_hash_siphash24((const uint8_t *)s, strlen(s), g_dict_k0,
                                      g_dict_k1);
        }
        return true;
    }

    uint64_t raw = self->config.key.hash(key);
    *hash = mix64(raw ^ g_dict_k0) ^ g_dict_k1;
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *                        PROTOTYPE DEFINITION
 *
 *      ------------------------------------------------------------------------
 */

static bool impl_dict_is_empty(const ov_dict *self);
static bool impl_dict_clear(ov_dict *self);
static ov_dict *impl_dict_free(ov_dict *self);

static ov_list *impl_dict_get_keys(const ov_dict *self, const void *val);
static void *impl_dict_get(const ov_dict *self, const void *key);
static bool impl_dict_set(ov_dict *self, void *key, void *value,
                          void **replaced);
static bool impl_dict_del(ov_dict *self, const void *key);
static void *impl_dict_remove(ov_dict *self, const void *key);

static bool impl_dict_for_each(ov_dict *self, void *data,
                               bool (*function)(const void *key, void *value,
                                                void *data));

/*---------------------------------------------------------------------------*/

static bool dict_rehash(DefaultDict *d, size_t new_capacity) {

    if (!d || (new_capacity <= d->capacity))
        return false;

    if (new_capacity > (SIZE_MAX / sizeof(dict_pair *)))
        return false;

    dict_pair **new_buckets = calloc(new_capacity, sizeof(dict_pair *));
    if (!new_buckets)
        return false;

    for (size_t i = 0; i < d->capacity; i++) {

        dict_pair *pair = d->buckets[i];
        while (pair) {
            dict_pair *next = pair->next;
            size_t slot = (size_t)(pair->hash % new_capacity);
            pair->next = new_buckets[slot];
            new_buckets[slot] = pair;
            pair = next;
        }
    }

    free(d->buckets);
    d->buckets = new_buckets;
    d->capacity = new_capacity;
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *                        DEFAULT IMPLEMENTATION
 *
 *      ------------------------------------------------------------------------
 */

ov_dict *ov_dict_cast(const void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) != OV_DICT_MAGIC_BYTE)
        return NULL;

    return (ov_dict *)data;
}

/*---------------------------------------------------------------------------*/

ov_dict *ov_dict_set_magic_bytes(ov_dict *dict) {

    if (!dict)
        return NULL;

    dict->magic_byte = OV_DICT_MAGIC_BYTE;
    return dict;
}

/*---------------------------------------------------------------------------*/

bool ov_dict_config_is_valid(const ov_dict_config *config) {

    if (!config || (config->slots < 1) || !config->key.hash ||
        !config->key.match)
        return false;

    return true;
}

/*---------------------------------------------------------------------------*/

bool ov_dict_is_valid(const ov_dict *dict) {

    if (!ov_dict_cast(dict))
        return false;

    if (!ov_dict_config_is_valid(&dict->config))
        return false;

    if (!dict->is_empty || !dict->create || !dict->clear || !dict->free ||
        !dict->get || !dict->set || !dict->del || !dict->remove ||
        !dict->for_each)
        return false;

    return true;
}

/*---------------------------------------------------------------------------*/

ov_dict *ov_dict_create(ov_dict_config config) {

    ov_dict *dict = NULL;

    if (!ov_dict_config_is_valid(&config))
        goto error;

    DefaultDict *default_dict = calloc(1, sizeof(DefaultDict));
    if (!default_dict)
        goto error;

    dict = (ov_dict *)default_dict;

    if (!ov_dict_set_magic_bytes(dict))
        goto error;

    // set default data
    dict->type = IMPL_DEFAULT_DICT_TYPE;
    dict->config = config;

    // set default functions
    dict->is_empty = impl_dict_is_empty;
    dict->create = ov_dict_create;
    dict->clear = impl_dict_clear;
    dict->free = impl_dict_free;
    dict->get_keys = impl_dict_get_keys;
    dict->get = impl_dict_get;
    dict->set = impl_dict_set;
    dict->del = impl_dict_del;
    dict->remove = impl_dict_remove;
    dict->for_each = impl_dict_for_each;

    DefaultDict *d = AS_DEFAULT_DICT(dict);
    if (!d)
        goto error;

    if (dict->config.slots > (SIZE_MAX / sizeof(dict_pair *)))
        goto error;

    // set custom data
    d->capacity = (size_t)dict->config.slots;
    d->count = 0;
    d->iterating = 0;
    d->buckets = calloc(d->capacity, sizeof(dict_pair *));
    if (!d->buckets)
        goto error;

    return dict;
error:
    /* impl_dict_free refuses a dict without slots: free it here, the
     * caller must not get a dict which fails on its first use. */
    if (dict)
        free(dict);
    return NULL;
}

/*---------------------------------------------------------------------------*/

bool ov_dict_is_set(const ov_dict *self, const void *key) {

    DefaultDict *d = AS_DEFAULT_DICT(self);
    if (!d || !d->buckets || (0 == d->capacity))
        goto error;

    uint64_t hash = 0;
    if (!dict_calculate_hash(self, key, &hash))
        goto error;

    dict_pair *pair = d->buckets[(size_t)(hash % d->capacity)];

    while (pair) {

        if (!pair->removed && (pair->hash == hash) &&
            self->config.key.match(key, pair->key))
            return true;

        pair = pair->next;
    }
error:
    return false;
}

/*---------------------------------------------------------------------------*/

static bool count_keys(const void *key, void *value, void *data) {

    // key 0 is a key like any other (e.g. of an intptr dict)
    UNUSED(key);

    if (!data)
        goto error;

    intptr_t *ptr = (intptr_t *)data;
    if (*ptr < 0)
        goto error;

    *ptr = *ptr + 1;
    return true;

error:
    if (value) { /* unused */
    };
    return false;
}

/*---------------------------------------------------------------------------*/

int64_t ov_dict_count(const ov_dict *self) {

    if (!self)
        goto error;

    DefaultDict *d = AS_DEFAULT_DICT(self);
    if (d) {
        if (!d->buckets)
            goto error;
        return (int64_t)d->count;
    }

    intptr_t counter = 0;

    if (!self->for_each((ov_dict *)self, &counter, count_keys))
        goto error;

    return counter;

error:
    return -1;
}

/*---------------------------------------------------------------------------*/

static bool impl_dict_is_empty(const ov_dict *self) {

    DefaultDict *d = AS_DEFAULT_DICT(self);
    if (!d || !d->buckets)
        return false;

    return (0 == d->count);
}

/*---------------------------------------------------------------------------*/

/* Drops the key of a pair (and its value if free_value is set). While the
 * dict is iterated, the pair itself stays linked and is only marked
 * removed: the iterator (or the callback) may still hold a pointer to it
 * or to its successor. Otherwise it is freed, the caller has unlinked it. */
static void dict_pair_drop(DefaultDict *d, dict_pair *pair, bool free_value) {

    ov_dict *self = &d->public;

    /* Detach key/value and update dict state BEFORE invoking user destructors
     * so re-entrant dict operations from a free() callback cannot double-free
     * or underflow d->count. */
    void *old_key = pair->key;
    void *old_val = pair->value;

    pair->key = NULL;
    pair->value = NULL;

    if (d->iterating > 0) {
        pair->removed = true;
        d->removed++;
    } else {
        free(pair);
    }

    d->count--;

    if (self->config.key.data_function.free)
        self->config.key.data_function.free(old_key);

    if (free_value && self->config.value.data_function.free)
        self->config.value.data_function.free(old_val);
}

/*---------------------------------------------------------------------------*/

/* Unlinks and frees all pairs removed during an iteration. Only called
 * once no iteration is running any more. */
static void dict_purge_removed(DefaultDict *d) {

    if ((0 != d->iterating) || (0 == d->removed))
        return;

    for (size_t i = 0; i < d->capacity; i++) {

        dict_pair **pp = &d->buckets[i];

        while (*pp) {

            dict_pair *pair = *pp;

            if (pair->removed) {
                *pp = pair->next;
                free(pair);
            } else {
                pp = &pair->next;
            }
        }
    }

    d->removed = 0;
}

/*---------------------------------------------------------------------------*/

static bool impl_dict_clear(ov_dict *self) {

    if (!self)
        goto error;

    DefaultDict *d = AS_DEFAULT_DICT(self);
    if (!d || !d->buckets)
        goto error;

    /* The destructors may set keys. Setting the count to 0 after they ran
     * would leave a pair set in a bucket already walked, counted 0, and
     * its delete would wrap the count. A set may also resize the buckets
     * under the walk.
     *
     * So the clear runs as an iteration: dropped pairs stay linked (marked
     * removed) and the buckets keep their size. Only the pairs found
     * before are dropped, pairs set meanwhile stay and are counted. */

    d->iterating++;

    for (size_t i = 0; i < d->capacity; i++) {
        for (dict_pair *pair = d->buckets[i]; pair; pair = pair->next)
            pair->cleared = !pair->removed;
    }

    for (size_t i = 0; i < d->capacity; i++) {

        dict_pair *pair = d->buckets[i];

        while (pair) {

            dict_pair *next = pair->next;

            // a destructor may have dropped it already (del, clear)
            if (pair->cleared && !pair->removed)
                dict_pair_drop(d, pair, true);

            pair = next;
        }
    }

    d->iterating--;
    dict_purge_removed(d);

    if ((0 == d->iterating) && (0 == d->count) &&
        (d->capacity > self->config.slots) &&
        (d->capacity > 64) &&
        (self->config.slots <= (SIZE_MAX / sizeof(dict_pair *)))) {
        dict_pair **shrunk =
            calloc((size_t)self->config.slots, sizeof(dict_pair *));
        if (shrunk) {
            free(d->buckets);
            d->buckets = shrunk;
            d->capacity = (size_t)self->config.slots;
        }
    }

    return true;
error:
    return false;
}

/*---------------------------------------------------------------------------*/

static ov_dict *impl_dict_free(ov_dict *self) {

    if (!self)
        goto error;

    DefaultDict *d = AS_DEFAULT_DICT(self);
    if (!d)
        return self;

    /* Freeing the dict from within for_each would pull the buckets away
     * under the running iteration, so it is refused. */
    if (d->iterating > 0)
        return self;

    /* A clear keeps the pairs which destructors set while it ran: they
     * are cleared as well, nothing is left in the buckets freed. */
    do {

        if (!self->clear(self))
            return self;

    } while (0 < d->count);

    free(d->buckets);
    free(self);
    return NULL;
error:
    return self;
}

/*---------------------------------------------------------------------------*/

struct data_container {

    const void *value;
    ov_list *list;
};

/*---------------------------------------------------------------------------*/

static bool check_value_at_key(const void *key, void *value, void *data) {

    if (!value)
        return true;

    if (!data)
        return false;

    struct data_container *container = data;
    if (!ov_list_cast(container->list))
        return false;

    if (value == container->value)
        if (!container->list->push(container->list, (void *)key))
            return false;

    return true;
}

/*----------------------------------------------------------------------------*/

static bool key_collector(const void *key, void *value, void *data) {

    // all keys: also key 0 and keys with value 0
    UNUSED(value);

    if (!data)
        return false;

    struct data_container *container = data;
    if (!ov_list_cast(container->list))
        return false;

    if (!container->list->push(container->list, (void *)key))
        return false;

    return true;
}

/*---------------------------------------------------------------------------*/

static ov_list *impl_dict_get_keys(const ov_dict *self, const void *val) {

    ov_list *keys = NULL;

    if (!self)
        goto error;

    keys = ov_list_create((ov_list_config){0});

    struct data_container container = {
        .value = val,
        .list = keys,

    };

    bool (*collector)(const void *key, void *value, void *data) =
        check_value_at_key;

    if (0 == val) {

        collector = key_collector;
    }

    if (!self->for_each((ov_dict *)self, &container, collector))
        goto error;

    return keys;
error:
    if (keys)
        ov_list_free(keys);
    return NULL;
}

/*---------------------------------------------------------------------------*/

static void *impl_dict_get(const ov_dict *self, const void *key) {

    DefaultDict *d = AS_DEFAULT_DICT(self);
    if (!d || !d->buckets || (0 == d->capacity))
        goto error;

    uint64_t hash = 0;
    if (!dict_calculate_hash(self, key, &hash))
        goto error;

    dict_pair *pair = d->buckets[(size_t)(hash % d->capacity)];

    while (pair) {

        if (!pair->removed && (pair->hash == hash) &&
            self->config.key.match(key, pair->key))
            return pair->value;

        pair = pair->next;
    }
error:
    return NULL;
}

/*---------------------------------------------------------------------------*/

static bool dict_pair_replace_value(ov_dict *self, dict_pair *pair, void *value,
                                    void **replaced) {

    if (!self || !pair)
        return false;

    /* Setting the stored value again replaces nothing. Freeing or
     * returning it as replaced would leave the dict with a dangling
     * value. */
    if (pair->value == value) {

        if (replaced)
            *replaced = NULL;

        return true;
    }

    void *old_val = pair->value;
    pair->value = value;

    if (replaced) {

        *replaced = old_val;

    } else {

        if (self->config.value.data_function.free)
            self->config.value.data_function.free(old_val);
    }

    return true;
}

/*---------------------------------------------------------------------------*/

static bool impl_dict_set(ov_dict *self, void *key, void *value,
                          void **replaced) {

    DefaultDict *d = AS_DEFAULT_DICT(self);
    if (!d || !d->buckets || (0 == d->capacity))
        goto error;

    if (self->config.key.validate_input)
        if (!self->config.key.validate_input(key))
            return false;

    if (self->config.value.validate_input)
        if (!self->config.value.validate_input(value))
            return false;

    uint64_t hash = 0;
    if (!dict_calculate_hash(self, key, &hash))
        goto error;

    size_t slot = (size_t)(hash % d->capacity);
    dict_pair *pair = d->buckets[slot];

    while (pair) {

        if (!pair->removed && (pair->hash == hash) &&
            self->config.key.match(key, pair->key)) {

            /* Replace the stored key, unless it is the very same pointer
             * (e.g. taken from ov_dict_get_keys): freeing it would leave
             * the dict with a dangling key. */
            void *old_key = (pair->key != key) ? pair->key : NULL;
            pair->key = key;

            /* Set while a clear runs (by a destructor): the pair stays,
             * as a pair set new would. */
            pair->cleared = false;

            bool done = dict_pair_replace_value(self, pair, value, replaced);

            /* The old key is freed last: its destructor may use the dict
             * (get, set, remove), the pair is complete by then and not
             * touched any more here. */
            if (old_key && self->config.key.data_function.free)
                self->config.key.data_function.free(old_key);

            return done;
        }

        pair = pair->next;
    }

    // Grow bucket table dynamically at load factor >= 1.0 (when not iterating)
    if ((0 == d->iterating) && (d->count >= d->capacity)) {
        size_t new_cap = (d->capacity < 8) ? 8 : 0;
        if ((0 == new_cap) &&
            (d->capacity <= (SIZE_MAX / 2 / sizeof(dict_pair *))))
            new_cap = d->capacity * 2;
        if (new_cap > d->capacity) {
            dict_rehash(d, new_cap);
            slot = (size_t)(hash % d->capacity);
        }
    }

    dict_pair *node = calloc(1, sizeof(dict_pair));
    if (!node)
        goto error;

    node->key = key;
    node->value = value;
    node->hash = hash;
    node->next = d->buckets[slot];
    d->buckets[slot] = node;
    d->count++;

    // a new key replaces nothing
    if (replaced)
        *replaced = NULL;

    return true;

error:
    return false;
}

/*---------------------------------------------------------------------------*/

static bool impl_dict_del(ov_dict *self, const void *key) {

    if (!self)
        goto error;

    void *value = impl_dict_remove(self, key);
    if (value)
        if (self->config.value.data_function.free)
            self->config.value.data_function.free(value);

    return true;

error:
    return false;
}

/*---------------------------------------------------------------------------*/

static void *impl_dict_remove(ov_dict *self, const void *key) {

    DefaultDict *d = AS_DEFAULT_DICT(self);
    if (!d || !d->buckets || (0 == d->capacity))
        goto error;

    uint64_t hash = 0;
    if (!dict_calculate_hash(self, key, &hash))
        goto error;

    void *value = NULL;
    size_t slot = (size_t)(hash % d->capacity);
    dict_pair **pp = &d->buckets[slot];

    while (*pp) {

        dict_pair *drop = *pp;
        if (!drop->removed && (drop->hash == hash) && self->config.key.match(key, drop->key)) {

            value = drop->value;

            if (0 == d->iterating)
                *pp = drop->next;

            dict_pair_drop(d, drop, false);
            break;
        }

        pp = &drop->next;
    }

    return value;
error:
    return NULL;
}

/*---------------------------------------------------------------------------*/

static bool impl_dict_for_each(ov_dict *self, void *data,
                               bool (*function)(const void *key, void *value,
                                                void *data)) {

    if (!self || !function)
        goto error;

    DefaultDict *d = AS_DEFAULT_DICT(self);
    if (!d || !d->buckets)
        goto error;

    d->iterating++;

    // walk all buckets
    for (size_t i = 0; i < d->capacity; i++) {

        dict_pair *pair = d->buckets[i];

        while (pair) {

            /* The callback MAY delete any key or clear the dict. Pairs
             * removed during the iteration stay linked (marked removed)
             * until the iteration ends, so pair->next is valid after the
             * callback. Keys set during the iteration may or may not be
             * visited, the bucket table is not resized while iterating. */
            if (!pair->removed &&
                !function(pair->key, pair->value, data)) {
                d->iterating--;
                dict_purge_removed(d);
                goto error;
            }

            pair = pair->next;
        }
    }

    d->iterating--;
    dict_purge_removed(d);
    return true;

error:
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *                        DEFAULT CONFIGURATIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_dict_config ov_dict_string_key_config(size_t slots) {

    if (slots == 0)
        slots = IMPL_DEFAULT_SLOTS;

    return (ov_dict_config){

        .slots = slots,
        .key.data_function = ov_data_string_data_functions(),
        .key.hash = ov_hash_pearson_c_string,
        .key.match = ov_match_c_string_strict,

    };
}

/*----------------------------------------------------------------------------*/

static bool intptr_dump(FILE *stream, const void *pointer) {

    if (!stream)
        return false;

    fprintf(stream, "%" PRIiPTR, (intptr_t)pointer);
    return true;
}

/*----------------------------------------------------------------------------*/

ov_dict_config ov_dict_intptr_key_config(size_t slots) {

    if (slots == 0)
        slots = IMPL_DEFAULT_SLOTS;

    return (ov_dict_config){

        .slots = slots,
        .key.data_function.copy = NULL,
        .key.data_function.dump = intptr_dump,
        .key.hash = ov_hash_intptr,
        .key.match = ov_match_intptr,

    };
}

/*---------------------------------------------------------------------------*/

ov_dict_config ov_dict_uint64_key_config(size_t slots) {

    if (slots == 0)
        slots = IMPL_DEFAULT_SLOTS;

    return (ov_dict_config){

        .slots = slots,
        .key.data_function = ov_data_uint64_data_functions(),
        .key.hash = ov_hash_uint64,
        .key.match = ov_match_uint64,

    };
}

/*
 *      ------------------------------------------------------------------------
 *
 *                        DATA FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

bool ov_dict_clear(void *data) {

    ov_dict *dict = ov_dict_cast(data);
    if (!dict)
        return false;

    return dict->clear(dict);
}

/*---------------------------------------------------------------------------*/

void *ov_dict_free(void *data) {

    ov_dict *dict = ov_dict_cast(data);
    if (!dict)
        return dict;

    return dict->free(dict);
}

/*---------------------------------------------------------------------------*/

static bool copy_dict_content(const void *key, void *value, void *data) {

    /* Initialize before the first goto error: the error path frees k and v,
     * they must not be read uninitialized when jumping over the code. */
    void *k = NULL;
    void *v = NULL;

    ov_dict *dict = ov_dict_cast(data);
    if (!dict)
        goto error;

    // skip empty
    if (!key)
        return true;

    // copying requires copy functions
    if (!dict->config.key.data_function.copy)
        goto error;

    if (!dict->config.value.data_function.copy)
        goto error;

    if (!dict->config.key.data_function.copy(&k, key))
        goto error;

    if (value)
        if (!dict->config.value.data_function.copy(&v, value))
            goto error;

    if (!dict->set(dict, k, v, NULL))
        goto error;

    return true;

error:
    // ensure memory cleanup if possible
    if (dict) {

        if (k)
            if (dict->config.key.data_function.free)
                dict->config.key.data_function.free(k);

        if (v)
            if (dict->config.value.data_function.free)
                dict->config.value.data_function.free(v);
    }

    return false;
}

/*---------------------------------------------------------------------------*/

void *ov_dict_copy(void **destination, const void *data) {

    bool created = false;
    ov_dict *copy = NULL;
    ov_dict *dict = ov_dict_cast(data);
    if (!dict || !destination)
        goto error;

    if (!ov_dict_is_valid(dict))
        goto error;

    if (!dict->config.key.data_function.copy)
        goto error;

    if (!dict->config.value.data_function.copy)
        goto error;

    if (!*destination) {

        *destination = dict->create(dict->config);
        if (!*destination)
            goto error;
        created = true;
    }

    copy = ov_dict_cast(*destination);
    if (!copy)
        goto error;

    /* Not into itself: the clear below would empty the source, nothing
     * would be copied and the empty dict returned as the copy. */
    if (copy == dict)
        return NULL;

    if (!copy->clear(copy))
        goto error;

    // set key and data config
    copy->config.key = dict->config.key;
    copy->config.value = dict->config.value;

    // @NOTE slots MAY differ on purpose (if *dest was preset with size)

    if (!dict->for_each(dict, copy, copy_dict_content))
        goto error;

    return copy;

error:
    if (created) {
        ov_dict_free(*destination);
        *destination = NULL;
    } else if (copy) {
        // no part of the source is left as its copy
        copy->clear(copy);
    }

    return NULL;
}

/*---------------------------------------------------------------------------*/

struct dump_data {

    FILE *stream;
    ov_dict *dict;
};

/*---------------------------------------------------------------------------*/

static bool dump_dict_content(const void *key, void *value, void *data) {

    // skip empty
    if (!key)
        return true;

    if (!data)
        goto error;

    struct dump_data *d = data;

    if (!d->stream || !d->dict)
        goto error;

    if (!d->dict->config.key.data_function.dump)
        goto error;

    if (0 > fprintf(d->stream, "\nkey:\t"))
        goto error;

    if (!d->dict->config.key.data_function.dump(d->stream, key))
        goto error;

    if (0 > fprintf(d->stream, "val:\t"))
        goto error;

    if (!value) {

        if (0 > fprintf(d->stream, "(null)\n"))
            goto error;

    } else if (d->dict->config.value.data_function.dump) {

        if (!d->dict->config.value.data_function.dump(d->stream, value))
            goto error;

        if (0 > fprintf(d->stream, "\n"))
            goto error;

    } else if (0 > fprintf(d->stream, "%p\n", value)) {

        goto error;
    }

    return true;

error:
    return false;
}

/*---------------------------------------------------------------------------*/

bool ov_dict_dump(FILE *stream, const void *data) {

    if (!stream || !data)
        return false;

    ov_dict *dict = ov_dict_cast(data);
    if (!dict)
        return false;

    if (!ov_dict_is_valid(dict))
        return false;

    size_t count = (size_t)ov_dict_count(dict);

    if (0 > fprintf(stream, "\nDICT %p with %zu entries\n", dict, count))
        goto error;

    struct dump_data d = {.stream = stream, .dict = dict};

    if (dict->config.key.data_function.dump)
        return dict->for_each(dict, &d, dump_dict_content);

    return true;
error:
    return false;
}

/*---------------------------------------------------------------------------*/

ov_data_function ov_dict_data_functions(void) {

    ov_data_function func = {

        .clear = ov_dict_clear,
        .free = ov_dict_free,
        .copy = ov_dict_copy,
        .dump = ov_dict_dump};

    return func;
}

/*
 *      ------------------------------------------------------------------------
 *
 *                        FUNCTIONS TO INTERNAL POINTERS
 *
 *
 *      ... following functions check if the dict has the respective function
 * and execute the linked function.
 *      ------------------------------------------------------------------------
 */

bool ov_dict_is_empty(const ov_dict *dict) {

    if (!dict || !dict->is_empty)
        return false;

    return dict->is_empty(dict);
}

/*---------------------------------------------------------------------------*/

ov_list *ov_dict_get_keys(const ov_dict *dict, const void *value) {

    if (!dict || !dict->get_keys)
        return NULL;

    return dict->get_keys(dict, value);
}

/*---------------------------------------------------------------------------*/

void *ov_dict_get(const ov_dict *dict, const void *key) {

    if (!dict || !dict->get)
        return NULL;

    return dict->get(dict, key);
}

/*---------------------------------------------------------------------------*/

bool ov_dict_set(ov_dict *dict, void *key, void *value, void **replaced) {

    if (!dict || !dict->set)
        return false;

    return dict->set(dict, key, value, replaced);
}

/*---------------------------------------------------------------------------*/

bool ov_dict_del(ov_dict *dict, const void *key) {

    if (!dict || !dict->del)
        return false;

    return dict->del(dict, key);
}

/*---------------------------------------------------------------------------*/

void *ov_dict_remove(ov_dict *dict, const void *key) {

    if (!dict || !dict->remove)
        return NULL;

    return dict->remove(dict, key);
}

/*---------------------------------------------------------------------------*/

bool ov_dict_for_each(ov_dict *dict, void *data,
                      bool (*function)(const void *key, void *value,
                                       void *data)) {

    if (!dict || !dict->for_each || !function)
        return false;

    return dict->for_each(dict, data, function);
}

/*---------------------------------------------------------------------------*/

static ov_list *dict_load_factor(const ov_dict *dict) {

    DefaultDict *d = AS_DEFAULT_DICT(dict);
    if (!d || !d->buckets)
        goto error;

    ov_list *list = ov_list_create((ov_list_config){0});
    if (!list)
        goto error;

    // walk all buckets
    for (size_t i = 0; i < d->capacity; i++) {

        dict_pair *pair = d->buckets[i];
        intptr_t counter = 0;

        while (pair) {
            if (!pair->removed)
                counter++;
            pair = pair->next;
        }

        ov_list_push(list, (void *)counter);
    }

    return list;
error:
    return NULL;
}

/*---------------------------------------------------------------------------*/

bool ov_dict_dump_load_factor(FILE *stream, const ov_dict *dict) {

    if (!stream || !dict)
        goto error;

    ov_list *list = dict_load_factor(dict);
    if (!list)
        goto error;

    uint64_t counter = ov_list_count(list);
    fprintf(stream, "DICT with %" PRIu64 " items LOAD ---> \n", counter);

    uint64_t items_count = 0;
    for (uint64_t i = 0; i < counter; i++) {

        intptr_t items = (intptr_t)ov_list_get(list, i + 1);
        items_count += (uint64_t)items;
        if (0 == items)
            continue;

        fprintf(stream, "%" PRIu64 " %" PRIiPTR "\n", i, items);
    }
    list = ov_list_free(list);

    fprintf(stream,
            "\n----------------------\n"
            "items %" PRIu64 " average per slot %" PRIu64 "\n",
            items_count, counter ? (items_count / counter) : 0);

    return true;
error:
    return false;
}
