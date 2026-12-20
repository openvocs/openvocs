/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)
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

        This file is part of the openvocs project. http://openvocs.org

        ------------------------------------------------------------------------
*//**
        @file           log_hashtable.h
        @author         Michael Beer

        @date           2018-01-23

        @brief          Minimal, zero-dependency internal string hashtable for
                        ov_log (Layer 1, below ov_base, to avoid circular
                        dependencies with ov_base logging).

        ------------------------------------------------------------------------
*/
#ifndef log_hashtable_h
#define log_hashtable_h

#include <inttypes.h>
#include <stdbool.h>
#include <stdlib.h>

/*----------------------------------------------------------------------------*/

#define UNUSED(x)                                                              \
    do {                                                                       \
        (void)(x);                                                             \
    } while (0)

/*----------------------------------------------------------------------------*/

#define OV_LOG_INTERNAL __attribute__((visibility("hidden")))

struct log_hashtable_struct;
typedef struct log_hashtable_struct log_hashtable;

OV_LOG_INTERNAL log_hashtable *log_hashtable_create(size_t num_buckets);

/*---------------------------------------------------------------------------*/

OV_LOG_INTERNAL void *log_hashtable_get(const log_hashtable *table,
                                        const void *key);

/*---------------------------------------------------------------------------*/

OV_LOG_INTERNAL bool log_hashtable_put(log_hashtable *table, const void *key,
                                       void *value, void **old_value);

/*---------------------------------------------------------------------------*/

OV_LOG_INTERNAL void *log_hashtable_set(log_hashtable *table, const void *key,
                                        void *value);

/*---------------------------------------------------------------------------*/

OV_LOG_INTERNAL void *log_hashtable_remove(log_hashtable *table,
                                           const void *key);

/*----------------------------------------------------------------------------*/

OV_LOG_INTERNAL size_t log_hashtable_for_each(
    const log_hashtable *table,
    bool (*process_func)(void const *key, void const *value, void *arg),
    void *arg);

/*----------------------------------------------------------------------------*/

OV_LOG_INTERNAL log_hashtable *log_hashtable_free(log_hashtable *table);

/*---------------------------------------------------------------------------*/

#endif /* log_hashtable_h */
