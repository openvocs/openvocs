/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_callback.h
        @author         Markus Töpfer

        @date           2023-03-29



        Thread contract: a registry is NOT thread safe. Each function of
        it is to be called by the thread which runs config.loop, and the
        registry calls back (ov_callback_registry_set_timeout_callback) on
        that thread only, from the timer of its timeout check. Whoever hands
        a key to another thread hands the result back to the thread of the
        loop before it unregisters the callback.

        ------------------------------------------------------------------------
*/
#ifndef ov_callback_h
#define ov_callback_h

#include <ov_net/ov_event_loop.h>

#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#define OV_CALLBACK_TIMEOUT_DEFAULT_USEC 1000000 /**< Default callback check interval in microseconds. */
#define OV_CALLBACK_TIMEOUT_UNLIMITED UINT64_MAX /**< Sentinel timeout indicating a callback never expires. */
#define OV_CALLBACK_DEFAULT_CACHE_SIZE 25 /**< Default callback registry cache size. */

/*----------------------------------------------------------------------------*/

/** Descriptor for a registered callback entry.
 * The layout is frozen: no member is added. */
typedef struct ov_callback {

    void *userdata; /**< Opaque user pointer passed to the callback. */
    void *function; /**< Callback function pointer. */
    int socket;     /**< Associated socket file descriptor. */

} ov_callback;

/*----------------------------------------------------------------------------*/

/** Opaque callback registry handle. */
typedef struct ov_callback_registry ov_callback_registry;

/*----------------------------------------------------------------------------*/

/** Configuration for creating an ov_callback_registry instance. */
typedef struct ov_callback_registry_config {

    ov_event_loop *loop;   /**< Event loop used for periodic timeout checks. */
    uint64_t timeout_usec; /**< Interval in microseconds between timeout checks. */
    size_t cache_size;     /**< Initial cache size for stored callback entries. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_callback_registry_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 * Called for a callback which timed out, see
 * ov_callback_registry_set_timeout_callback.
 *
 * @param userdata userdata set with the function
 * @param key key the callback was registered with, valid during the call
 * @param callback the callback, which is removed from the registry already
 */
typedef void (*ov_callback_timeout_function)(void *userdata, const char *key,
                                             ov_callback callback);

/** Create a new callback registry with the given configuration. */
ov_callback_registry *
ov_callback_registry_create(ov_callback_registry_config config);
/** Free a callback registry and return NULL. */
ov_callback_registry *ov_callback_registry_free(ov_callback_registry *self);
/** Cast a generic pointer to ov_callback_registry if valid, otherwise NULL. */
ov_callback_registry *ov_callback_registry_cast(const void *data);

/*----------------------------------------------------------------------------*/

/**
 * Registers a callback under key, an existing one is replaced.
 *
 * @param self callback registry instance
 * @param key key under which the callback is registered
 * @param callback callback descriptor to register
 * @param timeout in usecs, MUST NOT be 0. With OV_CALLBACK_TIMEOUT_UNLIMITED
 * the callback stays until it is unregistered or the registry is freed.
 *
 * A callback which timed out is removed WITHOUT being called, at the next
 * check of the registry (every config.timeout_usec). Whoever waits for it
 * is told only if a timeout notification is set
 * (ov_callback_registry_set_timeout_callback).
 */
bool ov_callback_registry_register(ov_callback_registry *self, const char *key,
                                   const ov_callback callback,
                                   uint64_t timeout);

/*----------------------------------------------------------------------------*/

/**
 * Set a function the registry calls for each callback which timed out,
 * after it removed the callback: without one (the default) such a callback
 * is dropped and nobody is told, whoever registered it waits for good.
 *
 * The function is called by the thread of config.loop, from the check for
 * timeouts (every config.timeout_usec, so up to one interval after the
 * timeout). It may register (the same key too) and unregister callbacks,
 * and it may free the registry: no further notification is called then.
 *
 * @param self callback registry instance
 * @param userdata passed to function
 * @param function NULL for none
 * @returns false if self is no registry
 */
bool ov_callback_registry_set_timeout_callback(
    ov_callback_registry *self, void *userdata,
    ov_callback_timeout_function function);

/*----------------------------------------------------------------------------*/

/** Unregister and return the callback stored under key, or a zeroed struct if absent. */
ov_callback ov_callback_registry_unregister(ov_callback_registry *self,
                                            const char *key);

/*----------------------------------------------------------------------------*/

/** Look up and return the callback stored under key without removing it. */
ov_callback ov_callback_registry_get(ov_callback_registry *self,
                                     const char *key);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_callback_h */
