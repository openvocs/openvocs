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
        @file           ov_registered_cache.c
        @author         Michael Beer
        @author         Markus Toepfer

        ------------------------------------------------------------------------
*/

#include "../../include/ov_registered_cache.h"
#include "../../include/ov_utils.h"
/*----------------------------------------------------------------------------*/

#ifdef __STDC_NO_ATOMICS__
#define OV_DISABLE_CACHING
#endif

#include "../../include/ov_config_keys.h"

/******************************************************************************
 *                              CACHING ENABLED
 ******************************************************************************/

#ifndef OV_DISABLE_CACHING

#include "../../include/ov_constants.h"
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../../include/ov_hashtable.h"
#include "../../include/ov_thread_lock.h"

#include "../../include/ov_buffer.h"
#include "../../include/ov_linked_list.h"
#include "../../include/ov_string.h"
#include "../../include/ov_teardown.h"

/*----------------------------------------------------------------------------*/

struct ov_registered_cache_struct {

    size_t capacity;
    size_t next_free;
    void **elements;
    atomic_flag in_use;

    _Atomic(bool (*)(void *)) element_checker;

    void *(*item_free)(void *);
    uint64_t timeout_usec;

    struct {

        size_t elements_put;
        size_t elements_got;

        size_t get_called;
        size_t put_called;

    } stats;
};

static ov_hashtable *g_registry = 0;
static ov_thread_lock g_lock;

/* Created once, by whichever thread comes first: two threads enabling caches
 * at once created two registries and initialised the lock twice. The
 * registry stays until the process ends (see cache_empty). */
static pthread_once_t g_registry_once = PTHREAD_ONCE_INIT;

static void registry_create(void) {

    if (!ov_thread_lock_init(&g_lock, 1000 * 1000))
        return;

    g_registry = ov_hashtable_create_c_string(20);

    if (!g_registry)
        ov_thread_lock_clear(&g_lock);
}

/* the registry, created if not yet there - 0 if that failed */
static ov_hashtable *registry(void) {

    pthread_once(&g_registry_once, registry_create);
    return g_registry;
}

/*----------------------------------------------------------------------------*/

/* How long the registry waits for the flag of a cache where its caller set
 * no time. A variable for the tests only. */
static uint64_t g_flag_wait_usec = 1000 * 1000;

/* Takes the flag of a cache, for at most timeout_usec (0: tries once).
 *
 * The flag is held for a few instructions by get and put, so it is free
 * after one turn of the holder: the waiter gives the cpu away instead of
 * burning its time slice, which on one core kept the holder from running
 * at all. */
static bool cache_acquire(ov_registered_cache *cache, uint64_t timeout_usec) {

    if (0 == cache)
        return false;

    if (!atomic_flag_test_and_set(&cache->in_use))
        return true;

    if (0 == timeout_usec)
        return false;

    const uint64_t start = ov_time_get_current_time_usecs();

    while (atomic_flag_test_and_set(&cache->in_use)) {

        const uint64_t current = ov_time_get_current_time_usecs();

        // a clock set back does not end the wait, and wraps nothing
        if ((current >= start) && (current - start > timeout_usec))
            return false;

        sched_yield();
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static ov_registered_cache *cache_create(size_t capacity) {

    ov_registered_cache *cache = 0;

    cache = calloc(1, sizeof(ov_registered_cache));
    if (0 == cache)
        return 0;

    cache->elements = calloc(capacity, sizeof(void *));
    if (0 == cache->elements) {
        free(cache);
        return 0;
    }

    cache->capacity = capacity;
    cache->next_free = 0;

    atomic_flag_clear(&cache->in_use);

    // Let's ensure that ov_teardown() also frees all caches
    ov_teardown_register(ov_registered_cache_free_all, "Caches");

    return cache;
}

/*----------------------------------------------------------------------------*/

static ov_registered_cache *cache_extend(ov_registered_cache *cache,
                                         size_t capacity) {

    if (0 == capacity) {

        capacity = OV_DEFAULT_CACHE_SIZE;
    }

    if (0 == cache) {

        return cache_create(capacity);
    }

    /* The elements are moved by realloc: nobody may get or put meanwhile,
     * so the cache is extended with its flag held. */

    if (!cache_acquire(cache, g_flag_wait_usec))
        return 0;

    ov_registered_cache *result = 0;

    if (capacity <= SIZE_MAX / sizeof(void *) - cache->capacity) {

        capacity += cache->capacity;

        void **elements =
            realloc(cache->elements, sizeof(void *) * capacity);

        if (0 != elements) {

            cache->elements = elements;
            cache->capacity = capacity;
            result = cache;
        }
    }

    atomic_flag_clear(&cache->in_use);

    return result;
}

/*----------------------------------------------------------------------------*/

ov_registered_cache *
ov_registered_cache_extend(char const *cache_name,
                           ov_registered_cache_config cfg) {

    bool registry_locked = false;

    if (0 == cache_name) {

        ov_log_error("No cache name given");
        goto error;
    }

    ov_log_debug("Enabling caching for %s with %zu buckets", cache_name,
                 cfg.capacity);

    if (0 == registry()) {

        ov_log_error("Could not create cache registry");
        goto error;
    }

    if (!ov_thread_lock_lock(&g_lock)) {

        ov_log_error("Could not lock cache registry");
        goto error;
    }

    registry_locked = true;

    ov_registered_cache *existing = ov_hashtable_get(g_registry, cache_name);
    ov_registered_cache *cache = existing;

    if ((0 != cache) && (cfg.item_free != cache->item_free)) {

        ov_log_error("Wont manipulate entry for cache %s = item_free differs",
                     cache_name);
        goto error;
    }

    cache = cache_extend(cache, cfg.capacity);

    if (0 == cache) {

        ov_log_error("Could not extend cache %s", cache_name);
        goto error;
    }

    // (the same for one which is there already, whose threads read it)
    if (0 == existing)
        cache->item_free = cfg.item_free;
    cache->timeout_usec = cfg.timeout_usec; // read under the lock held

    ov_hashtable_set(g_registry, cache_name, cache);
    if (ov_hashtable_get(g_registry, cache_name) != cache) {
        if (0 == existing) {
            free(cache->elements);
            free(cache);
        }
        ov_log_error("Could not register cache %s", cache_name);
        goto error;
    }

    ov_thread_lock_unlock(&g_lock);

    return cache;

error:

    if (registry_locked) {

        ov_thread_lock_unlock(&g_lock);
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

/* Frees the content of a cache, not the cache itself.
 *
 * The modules keep the pointer to their cache (in a static variable, got
 * from ov_registered_cache_extend), and nobody can reset those. A cache
 * freed here would be used again by the next create of its module - e.g.
 * in each test program calling ov_registered_cache_free_all and going on,
 * and after ov_teardown. So the (small) cache stays valid and
 * registered until the process ends, emptied and with capacity 0: get
 * returns nothing, put takes nothing, extend enables it again. */
static bool cache_empty(ov_registered_cache *restrict self) {

    if (0 == self)
        return false;

    /* Tried once: free_all waits for a busy cache without the lock of the
     * registry, see there. */
    if (!cache_acquire(self, 0))
        return false;

    /* in_use stays set while the items are freed: an item_free which
     * tries to put its item back (e.g. the free of the module) fails to
     * do so and frees the item. */

    size_t no_elements_freed = 0;

    if ((0 != self->elements) && (self->item_free != 0)) {

        for (size_t i = 0; i < self->next_free; i++) {

            if (0 != self->elements[i]) {
                ++no_elements_freed;
            }

            self->item_free(self->elements[i]);
            self->elements[i] = 0;
        }
    }

    size_t put_called = __atomic_load_n(&self->stats.put_called, __ATOMIC_RELAXED);
    size_t get_called = __atomic_load_n(&self->stats.get_called, __ATOMIC_RELAXED);
    ov_log_debug(
        "Cache Calls: Put: %zu (Put elements: %zu)   Get: %zu(Got elements: "
        "%zu)   Next free at exit: %zu  Freed: %zu",
        put_called, self->stats.elements_put,
        get_called, self->stats.elements_got, self->next_free,
        no_elements_freed);

    if (0 != self->elements) {

        free(self->elements);
        self->elements = 0;
    }

    self->capacity = 0;
    self->next_free = 0;

    atomic_flag_clear(&self->in_use);

    return true;
}

/*----------------------------------------------------------------------------*/

/* A cache which was in use when free_all came by, waited for afterwards */
typedef struct {

    ov_registered_cache *cache;
    char *name;
    uint64_t timeout_usec;

} busy_cache;

typedef struct {

    busy_cache *items;
    size_t count;
    size_t capacity;

} busy_caches;

/*----------------------------------------------------------------------------*/

/* Under the lock of the registry */
static bool free_hashtable_entry(void const *key, void const *value,
                                 void *arg) {

    busy_caches *busy = arg;
    ov_registered_cache *cache = (ov_registered_cache *)value;

    ov_log_debug("Freeing cache %s", ov_string_sanitize(key));

    if ((0 == cache) || cache_empty(cache))
        return true;

    if ((0 != busy) && (busy->count == busy->capacity) &&
        (busy->capacity < SIZE_MAX / 2 / sizeof(busy_cache))) {

        size_t capacity = (0 == busy->capacity) ? 4 : 2 * busy->capacity;
        busy_cache *items = realloc(busy->items, capacity * sizeof(busy_cache));

        if (0 != items) {
            busy->items = items;
            busy->capacity = capacity;
        }
    }

    if ((0 == busy) || (busy->count == busy->capacity)) {
        ov_log_error("Could not free cache %s", ov_string_sanitize(key));
        return true;
    }

    /* Copied here: extend changes the timeout under the lock of the
     * registry, which the wait does not hold. timeout_usec 0: the bound
     * of the registry, waiting without end never returned. */
    busy->items[busy->count++] = (busy_cache){
        .cache = cache,
        .name = (0 != key) ? strdup(key) : 0,
        .timeout_usec = (0 != cache->timeout_usec) ? cache->timeout_usec
                                                   : g_flag_wait_usec,
    };

    return true;
}

/*----------------------------------------------------------------------------*/

/* Waits for the cache to be free without the lock of the registry, then
 * empties it under that lock. The cache itself stays valid (cache_empty),
 * it is used here without the lock: only its flag. */
static bool cache_empty_once_free(busy_cache const *busy) {

    const uint64_t start = ov_time_get_current_time_usecs();

    for (;;) {

        const uint64_t current = ov_time_get_current_time_usecs();

        // a clock set back does not end the wait, and wraps nothing
        const uint64_t waited = (current >= start) ? current - start : 0;

        if (waited > busy->timeout_usec)
            return false;

#ifdef OV_REGISTERED_CACHE_TEST_WAITING
        OV_REGISTERED_CACHE_TEST_WAITING(busy->cache);
#endif

        if (!cache_acquire(busy->cache, busy->timeout_usec - waited))
            return false;

        // free now, taken under the lock of the registry, if still free
        atomic_flag_clear(&busy->cache->in_use);

        if (!ov_thread_lock_lock(&g_lock))
            return false;

        bool emptied = cache_empty(busy->cache);

        ov_thread_lock_unlock(&g_lock);

        if (emptied)
            return true;
    }
}

/*----------------------------------------------------------------------------*/

void ov_registered_cache_free_all(void) {

    if (0 == registry())
        return;

    if (!ov_thread_lock_lock(&g_lock)) {

        ov_log_warning("Could not lock cache registry");
        return;
    }

    busy_caches busy = {0};

    size_t caches_freed =
        ov_hashtable_for_each(g_registry, free_hashtable_entry, &busy);

    /* The registry and its caches stay, see cache_empty. */

    ov_thread_lock_unlock(&g_lock);

    /* The caches in use are waited for without the lock of the registry:
     * with it, N busy caches stopped every extend of other threads for N
     * times the timeout. */
    for (size_t i = 0; i < busy.count; ++i) {

        if (!cache_empty_once_free(&busy.items[i]))
            ov_log_error("Could not free cache %s",
                         ov_string_sanitize(busy.items[i].name));

        free(busy.items[i].name);
    }

    free(busy.items);

    ov_log_debug("Freed %zu caches", caches_freed);
}

/*---------------------------------------------------------------------------*/

static bool element_type_correct(ov_registered_cache *restrict self,
                                 void *object) {

    if (0 == self) {
        return false;
    }
    bool (*checker)(void *) = atomic_load(&self->element_checker);
    if (0 == checker) {
        return true;
    }
    return checker(object);
}

/*---------------------------------------------------------------------------*/

static void *locked_cache_get(ov_registered_cache *restrict self) {

    if ((0 == self) || (0 == self->elements) || (0 == self->next_free)) {

        return 0;

    } else {

        --self->next_free;
        void *object = self->elements[self->next_free];

        ++self->stats.elements_got;

        OV_ASSERT(element_type_correct(self, object));

        return object;
    }
}

/*----------------------------------------------------------------------------*/

void *ov_registered_cache_get(ov_registered_cache *restrict self) {

    if (0 == self) {

        return 0;

    } else {

        // counted by all threads, also by those which find the cache in use
        __atomic_fetch_add(&self->stats.get_called, 1, __ATOMIC_RELAXED);

        void *object = 0;

        if (!atomic_flag_test_and_set(&self->in_use)) {

            object = locked_cache_get(self);
            atomic_flag_clear(&self->in_use);
        }

        return object;
    }
}

/*----------------------------------------------------------------------------*/

static void *locked_cache_put(ov_registered_cache *restrict self,
                              void *object) {

    if (0 == object) {

        return 0;

    } else if ((0 == self->elements) || (self->capacity == self->next_free)) {

        return object;

    } else {

        /* An object which is in the cache already MUST NOT get in twice:
         * two gets would hand out the same object. It is taken (again),
         * the caller must not free it. */
        for (size_t i = 0; i < self->next_free; i++) {

            if (object == self->elements[i])
                return 0;
        }

        self->elements[self->next_free] = object;
        ++self->next_free;

        ++self->stats.elements_put;

        return 0;
    }
}

/*----------------------------------------------------------------------------*/

void *ov_registered_cache_put(ov_registered_cache *restrict self,
                              void *object) {

    if (0 == self) {

        return object;

    } else {

        __atomic_fetch_add(&self->stats.put_called, 1, __ATOMIC_RELAXED);

        if (!atomic_flag_test_and_set(&self->in_use)) {

            if (element_type_correct(self, object)) {
                object = locked_cache_put(self, object);
            } else {
                ov_log_error("Refusing wrong-type object in registered cache");
            }
            atomic_flag_clear(&self->in_use);
        }

        return object;
    }
}

/*----------------------------------------------------------------------------*/

void ov_registered_cache_set_element_checker(ov_registered_cache *self,
                                             bool (*element_checker)(void *)) {

    if (0 == self) {

        return;
    }

    atomic_store(&self->element_checker, element_checker);
}

/******************************************************************************
 *                                   VISITOR
 ******************************************************************************/

struct cache_visit_arg {
    ov_registered_cache_visitor visitor;
    void *userdata;
    bool ok;
};

static bool visit_cache_entry(void const *key, void const *value,
                              void *void_arg) {

    struct cache_visit_arg *arg = void_arg;

    if ((0 == arg) || (0 == arg->visitor))
        return false;

    if (0 == value)
        return true;

    ov_registered_cache *cache = (ov_registered_cache *)value;

    /* Waited for without an end, with the lock of the registry held: a
     * cache which stays in use blocked every extend and free_all. It is
     * left out and the visit reported as failed, the other caches are
     * still visited. */

    if (!cache_acquire(cache, g_flag_wait_usec)) {
        arg->ok = false;
        return true;
    }

    size_t capacity = cache->capacity;
    size_t next_free = cache->next_free;
    atomic_flag_clear(&cache->in_use);

    if (!arg->visitor((char const *)key, capacity, next_free,
                      arg->userdata)) {
        arg->ok = false;
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_registered_cache_for_each(ov_registered_cache_visitor visitor,
                                  void *userdata) {

    if (0 == visitor)
        return false;

    if (0 == registry())
        return true;

    if (!ov_thread_lock_lock(&g_lock)) {
        ov_log_error("Could not lock cache registry");
        return false;
    }

    struct cache_visit_arg arg = {
        .visitor = visitor,
        .userdata = userdata,
        .ok = true,
    };

    ov_hashtable_for_each(g_registry, visit_cache_entry, &arg);

    ov_thread_lock_unlock(&g_lock);

    return arg.ok;
}

/*----------------------------------------------------------------------------*/

#define MAX_CACHE_CONFIGURERS 32

struct cache_configurer_entry {
    char *name; // a copy, kept until the process ends
    void (*enable)(size_t);
};

static pthread_mutex_t g_configurers_lock = PTHREAD_MUTEX_INITIALIZER;
static struct cache_configurer_entry g_configurers[MAX_CACHE_CONFIGURERS];
static size_t g_num_configurers = 0;

bool ov_registered_cache_register_configurer(char const *cache_name,
                                             void (*enable_caching)(size_t)) {

    if ((0 == cache_name) || (0 == enable_caching))
        return false;

    pthread_mutex_lock(&g_configurers_lock);

    for (size_t i = 0; i < g_num_configurers; i++) {
        if (0 == strcmp(g_configurers[i].name, cache_name)) {
            g_configurers[i].enable = enable_caching;
            pthread_mutex_unlock(&g_configurers_lock);
            return true;
        }
    }

    if (g_num_configurers >= MAX_CACHE_CONFIGURERS) {
        pthread_mutex_unlock(&g_configurers_lock);
        return false;
    }

    char *name = strdup(cache_name);

    if (0 == name) {
        pthread_mutex_unlock(&g_configurers_lock);
        return false;
    }

    g_configurers[g_num_configurers].name = name;
    g_configurers[g_num_configurers].enable = enable_caching;
    g_num_configurers++;
    pthread_mutex_unlock(&g_configurers_lock);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool enable_caching_for(ov_registered_cache_sizes *cfg,
                               void (*enable_caching)(size_t),
                               char const *cache_name) {

    if (0 == enable_caching)
        goto error;
    if (0 == cache_name)
        goto error;

    size_t size = ov_registered_cache_size_for(cfg, cache_name);

    if (0 == size) {
        return true;
    }

    enable_caching(size);

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_registered_cache_sizes_configure(ov_registered_cache_sizes *cfg) {

    bool ok = enable_caching_for(cfg, ov_buffer_enable_caching, OV_KEY_BUFFERS);

    ok = ok &
         enable_caching_for(cfg, ov_linked_list_enable_caching, OV_KEY_LISTS);

    struct cache_configurer_entry snapshot[MAX_CACHE_CONFIGURERS] = {0};
    pthread_mutex_lock(&g_configurers_lock);
    size_t count = g_num_configurers;
    if (count > MAX_CACHE_CONFIGURERS) {
        count = MAX_CACHE_CONFIGURERS;
    }
    memcpy(snapshot, g_configurers, count * sizeof(snapshot[0]));
    pthread_mutex_unlock(&g_configurers_lock);

    for (size_t i = 0; i < count; i++) {
        ok = ok & enable_caching_for(cfg, snapshot[i].enable, snapshot[i].name);
    }

    return ok;
}

/******************************************************************************
 *                              CACHING DISABLED
 ******************************************************************************/

#else /* OV_DISABLE_CACHING */

struct ov_registered_cache_struct {
    bool dummy : 1;
};

void *ov_registered_cache_get(ov_registered_cache *restrict self) {

    UNUSED(self);
    return 0;
}

/*----------------------------------------------------------------------------*/

void *ov_registered_cache_put(ov_registered_cache *restrict self,
                              void *object) {

    UNUSED(self);
    return object;
}

/*----------------------------------------------------------------------------*/

void ov_registered_cache_set_element_checker(ov_registered_cache *self,
                                             bool (*element_checker)(void *)) {

    UNUSED(self);
    UNUSED(element_checker);
}
/*----------------------------------------------------------------------------*/

ov_registered_cache *
ov_registered_cache_extend(char const *cache_name,
                           ov_registered_cache_config cfg) {

    UNUSED(cache_name);
    UNUSED(cfg);
    return 0;
}

/*----------------------------------------------------------------------------*/

void ov_registered_cache_free_all(void) { return; }

/*----------------------------------------------------------------------------*/

bool ov_registered_cache_for_each(ov_registered_cache_visitor visitor,
                                  void *userdata) {
    UNUSED(visitor);
    UNUSED(userdata);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_registered_cache_register_configurer(char const *cache_name,
                                             void (*enable_caching)(size_t)) {
    UNUSED(cache_name);
    UNUSED(enable_caching);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_registered_cache_sizes_configure(ov_registered_cache_sizes *sizes) {
    UNUSED(sizes);
    return true;
}

/*----------------------------------------------------------------------------*/
#endif

/*****************************************************************************
                                 CONFIGURATION
 ****************************************************************************/

struct ov_registered_cache_sizes {

    bool enabled : 1; // Caching enabled ?
    ov_hashtable *sizes;
};

/*----------------------------------------------------------------------------*/

ov_registered_cache_sizes *ov_registered_cache_sizes_create(bool enabled) {

    ov_registered_cache_sizes *cfg =
        calloc(1, sizeof(ov_registered_cache_sizes));
    if (!cfg)
        return 0;

    cfg->enabled = enabled;
    if (enabled) {
        cfg->sizes = ov_hashtable_create_c_string(25);
        if (!cfg->sizes) {
            free(cfg);
            return 0;
        }
    }

    return cfg;
}

/*----------------------------------------------------------------------------*/

bool ov_registered_cache_sizes_set(ov_registered_cache_sizes *self,
                                   char const *cache_name, size_t size) {

    if ((0 == self) || (0 == cache_name) || (!self->enabled) ||
        (0 == self->sizes))
        return false;

    void *old = 0;
    if (!ov_hashtable_set_checked(self->sizes, cache_name, (void *)size, &old))
        return false;

    if (0 != old) {
        ov_log_warning("Overwriting old value for %s", cache_name);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

ov_registered_cache_sizes *
ov_registered_cache_sizes_free(ov_registered_cache_sizes *self) {

    if (0 == self)
        goto error;

    self->sizes = ov_hashtable_free(self->sizes);
    OV_ASSERT(0 == self->sizes);

    free(self);
    self = 0;

error:

    return self;
}

/*----------------------------------------------------------------------------*/

size_t ov_registered_cache_size_for(ov_registered_cache_sizes *cfg,
                                    char const *cache_name) {

    size_t size = 0;

    if (0 == cfg) {
        goto error;
    }

    if (0 == cache_name) {
        goto error;
    }

    if (!cfg->enabled) {
        return 0;
    }

    size = OV_DEFAULT_CACHE_SIZE;

    if (ov_hashtable_contains(cfg->sizes, cache_name)) {
        size = (size_t)ov_hashtable_get(cfg->sizes, cache_name);
    }

error:

    return size;
}
