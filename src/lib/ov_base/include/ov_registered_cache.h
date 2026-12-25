/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_registered_cache.h
        @author         Michael Beer


        ALWAYS RECALL:

        NON-PERFORMANT CACHING DOES NOT MAKE SENSE!


        This is a cache implementation with all caches being registered
        centrally. While the registry is centralized, all cache instances
        of ov_registered_cache MUST be static global within the implementation
        using this type of cache. (see below)

        This allows for reporting on cache usage and:
        It allows to manage cache sizes locally.

        Use when implementing a data structure that should be cached
        `ov_cached_datastructure`:

        static ov_registered_cache *g_cache;

        void ov_data_structure_enable_caching(size_t capacity) {

            ov_registered_cache_config cfg = {
                .item_free = data_structure_free,
                .capacity = capacity,
            };

            ov_registered_cache *cache =
                ov_registered_cache_extend("my_struct", cfg);

            // NULL: not extended, the one which is there is still good
            if (0 != cache) g_cache = cache;

        }

        ov_data_structure *ov_data_structure_create() {

            ov_data_structure *ds = ov_registered_cache_get(g_cache);

            if(0 == ds) {

                ds = calloc(1, sizeof(ov_data_structure));

            }

            return ds;

        }

        ov_data_structure_free(ov_data_structure *self) {

            if(0 == self) goto finish;

            self = ov_registered_cache_put(g_cache, self);

            if(0 != self) {

                free(self);
                self = 0;

            }

        finish:

            return self;

        }

        If `ov_data_structure` contains other data structures internally,
        it should extend their cache accordingly:

        typedef struct {

            // Implemented via `ov_linked_list`
            ov_list *elements;

        } ov_data_structure;

        ov_data_structure_enable_caching(size_t capacity) {

            ov_registered_cache_config cfg = {
                .item_free = data_structure_free,
                .capacity = capacity,
            };

            ov_registered_cache *cache =
                ov_registered_cache_extend("my_struct", cfg);

            // NULL: not extended, the one which is there is still good
            if (0 != cache) g_cache = cache;

            // Adapt linked list cache accordingly:
            // Each ov_data_structure requires one linked list,
            // thus the cache for linked_list should be extended by
            // the amount of ov_data_structures to cache
            ov_linked_list_enable_caching(capacity);

        }

        // Remainder of functions stays the same

        This way, the cache for ov_linked_list is kept at a appropriate size.

        The caches are freed when `ov_registered_cache_free_all()` is called.

        This should be done once *AND ONLY ONCE* immediately before terminating
        the process - e.g. before leaving the main method.

        The registered cache must not have functionality to disable created
        caches.
        We must be able to cache the pointer to the cache
        (e.g. ov_buffer needs to be able to retain its static g_cache pointer).

        Otherwise we cannot cache the cache pointer and always have to retrieve
        the pointer when trying to get / put on the cache like

        // Inflicts heavy performance hit due to hashtable lookup &
        // necessity to lock the cache registry
        my_cache = ov_registered_cache_get_cache("my_struct");
        ov_registered_cache_put(my_cache, my_struct);
        ...
        // compressing into a single call does NOT solve the root problem,
        // still a hashtable lookup & and lock is required is needed
        ov_registered_cache_put("my_struct", my_struct);

        wich causes a hashtable look up.
        Moreover, in order to be thread-safe, for conducting the hashtable
        lookup, the hashtable has to be looked every single time an object is
        put/retrieved .

        This contradicts the very idea to gain performance by caching
        if the caching itself becomes so costly.

        ------------------------------------------------------------------------
*/
#ifndef ov_registered_cache_h
#define ov_registered_cache_h

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>

#include "ov_time.h"
#include "ov_utils.h"

#include "ov_hashtable.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Opaque handle for a centrally registered object cache. */
typedef struct ov_registered_cache_struct ov_registered_cache;

/** Configuration parameters for a registered cache. */
typedef struct {

    uint64_t timeout_usec;      /**< Lock timeout of free in microseconds (0 = 1 second). */
    void *(*item_free)(void *); /**< Destructor callback for cached items on teardown. */
    size_t capacity;            /**< Maximum number of cached items. */

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
} ov_registered_cache_config;

/*----------------------------------------------------------------------------*/

/**
 * Create / extend a registered cache.
 * Registered caches are freed by `ov_registered_cache_free_all`
 *
 * @return the cache: the one of cache_name if there is one already, with its
 * capacity extended. NULL if it was not created or not extended (no name, no
 * memory, another item_free, or the cache is in use for too long): a cache
 * which was returned before is still valid then, do not replace it by NULL.
 */
ov_registered_cache *ov_registered_cache_extend(char const *cache_name,
                                                ov_registered_cache_config cfg);

/*----------------------------------------------------------------------------*/

/**
 * Free all centrally registered caches and their cached items.
 *
 * The caches themselves stay registered and valid, emptied and with
 * capacity 0 (their modules keep pointers to them).
 *
 * A cache which is in use (get / put of another thread) is waited for, at
 * most its timeout_usec (0: 1 second). A cache still in use after that is
 * not emptied: its items stay in it, an error is logged, and they are
 * leaked unless a later call finds the cache free. With N busy caches this
 * call may take N times the timeout (N seconds by default); the lock of the
 * registry is not held while it waits, ov_registered_cache_extend of other
 * threads goes on meanwhile. Call it when no other thread uses the caches
 * any more (teardown).
 */
void ov_registered_cache_free_all(void);

/*----------------------------------------------------------------------------*/

/**
        Get an object out of the cache.
*/
void *ov_registered_cache_get(ov_registered_cache *restrict self);

/*----------------------------------------------------------------------------*/

/**
        Put an object out to the cache.

        @returns object in case of error
        @returns NULL in case of success
*/
void *ov_registered_cache_put(ov_registered_cache *restrict self, void *object);

/*----------------------------------------------------------------------------*/

/**
 * Set a method to check added pointers for valid type.
 * Required since we must use void pointers and cannot use the compiler to check
 * for us
 */
void ov_registered_cache_set_element_checker(ov_registered_cache *cache,
                                             bool (*element_checker)(void *));

/*----------------------------------------------------------------------------*/

/** Visitor callback invoked for each registered cache by ov_registered_cache_for_each(). */
typedef bool (*ov_registered_cache_visitor)(char const *cache_name,
                                            size_t capacity, size_t in_use,
                                            void *userdata);

/**
 * Visit all registered caches under the registry lock.
 *
 * The visitor is called with that lock held: it MUST NOT call
 * ov_registered_cache_extend, ov_registered_cache_free_all or this function.
 * A cache which stays in use by another thread for more than a second is
 * left out.
 *
 * @returns false if the visitor returned false (which ends the visit), if a
 * cache was left out or the registry could not be locked.
 */
bool ov_registered_cache_for_each(ov_registered_cache_visitor visitor,
                                  void *userdata);

/*****************************************************************************
                                 CONFIGURATION
 ****************************************************************************/

/** Opaque container mapping registered cache names to configured sizes. */
typedef struct ov_registered_cache_sizes ov_registered_cache_sizes;

/*----------------------------------------------------------------------------*/

/** Create an ov_registered_cache_sizes object; caching is enabled if enabled is true. */
ov_registered_cache_sizes *ov_registered_cache_sizes_create(bool enabled);

/** Set the configured capacity for cache_name in self. */
bool ov_registered_cache_sizes_set(ov_registered_cache_sizes *self,
                                   char const *cache_name, size_t size);

/** Free an ov_registered_cache_sizes object and return NULL. */
ov_registered_cache_sizes *
ov_registered_cache_sizes_free(ov_registered_cache_sizes *self);

/*----------------------------------------------------------------------------*/

/**
 * Get configured cache size for cache `cache_name` out of `sizes`.
 * Returns default cache size if appropriate or 0 if disabled
 */
size_t ov_registered_cache_size_for(ov_registered_cache_sizes *sizes,
                                    char const *cache_name);

/*----------------------------------------------------------------------------*/

/**
 * Register a cache enable callback for `ov_registered_cache_sizes_configure`.
 * `cache_name` is copied. Registered again, the callback is replaced.
 */
bool ov_registered_cache_register_configurer(char const *cache_name,
                                             void (*enable_caching)(size_t));

/** Apply configured cache sizes to all registered cache configurers. */
bool ov_registered_cache_sizes_configure(ov_registered_cache_sizes *sizes);

/*----------------------------------------------------------------------------*/


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_registered_cache_h */
