/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_id.h

    An openvocs ID is a string of at least one char.
    Any non-empty string that is AT MOST 36 chars long (excluding terminal 0)
    is a valid ID.

    "1" is as valid as "TRAGxvar1231231231244ta3"

    "" is NOT a valid ID.

        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

        ------------------------------------------------------------------------
*/
#ifndef OV_ID_H
#define OV_ID_H

#include <stdbool.h>
#include <unistd.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Sentinel representing an empty/invalid ov_id. */
#define OV_ID_INVALID ((ov_id){0})

/**
 * An OV ID is 36 chars plus 1 byte for the terminal zero -
 * the last byte MUST always be 0
 */
typedef char ov_id[36 + 1];

/** Return true if id is a valid non-empty openvocs ID (1..36 chars). */
bool ov_id_valid(char const *id);

/** Clear an ov_id buffer to all zeros. */
bool ov_id_clear(ov_id id);

/** Copy a valid ID string str into id. */
bool ov_id_set(ov_id id, char const *str);

/** Return a heap-allocated duplicate of id, or NULL if invalid. */
char *ov_id_dup(char const *id);

/**
 * Fill ID with random string.
 * Effectively, creates a UUID string
 */
bool ov_id_fill_with_uuid(ov_id target);

/** Return true if id1 and id2 are equal valid IDs. */
bool ov_id_match(char const *restrict id1, char const *restrict id2);

/*----------------------------------------------------------------------------*/

/** Clear all entries in an array of ov_id values. */
bool ov_id_array_reset(ov_id ids[], size_t capacity);

/** Add id to an empty slot in the ov_id array if not already present. */
bool ov_id_array_add(ov_id ids[], size_t capacity, char const *id);

/** Remove id from the ov_id array. */
bool ov_id_array_del(ov_id ids[], size_t capacity, char const *id);

/** Return the index of id in uuids, or -1 if not found. */
ssize_t ov_id_array_get_index(ov_id const *uuids, size_t capacity,
                              char const *id);

/**
 * Returns the index of the first used ID entry in array AFTER `index`
 * To start from the beginning, use `-1` as `index`.
 * call `ov_uuid_array_next(uuids, c, -1);`
 */
ssize_t ov_id_array_next(ov_id const *uuids, size_t capacity,
                         ssize_t last_index);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
