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
        @file           ov_dict.h
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2018-08-15

        @ingroup        ov_base

        @brief          Definition of a standard interface for KEY/VALUE
                        based implementations used for openvocs.


        ------------------------------------------------------------------------
*/
#ifndef ov_dict_h
#define ov_dict_h

#include "ov_data_function.h"
#include "ov_hash_functions.h"
#include "ov_list.h"
#include "ov_match_functions.h"

#include <inttypes.h>
#include <ov_log/ov_log.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Magic byte identifying an ov_dict instance. */
#define OV_DICT_MAGIC_BYTE 0xaabb

typedef struct ov_dict ov_dict;
typedef struct ov_dict_config ov_dict_config;

/** Configuration for creating an ov_dict instance. */
struct ov_dict_config {

    /** Number of hash buckets to use. */
    uint64_t slots;

    /** Key configuration. */
    struct {

        /** Key content lifecycle functions. */
        ov_data_function data_function;

        /** Hash function for keys. */
        uint64_t (*hash)(const void *key);
        /** Equality match function for keys. */
        bool (*match)(const void *key, const void *value);

        /** Optional key input validation callback. */
        bool (*validate_input)(const void *data);
    } key; /**< Key configuration. */

    /** Value configuration. */
    struct {

        /** Value content lifecycle functions. */
        ov_data_function data_function;
        /** Optional value input validation callback. */
        bool (*validate_input)(const void *data);
    } value; /**< Value configuration. */

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
};

/*---------------------------------------------------------------------------*/

/**
 * Generic key/value dictionary interface.
 *
 * Contracts of the default implementation (ov_dict_create):
 *
 * - Threads: a dict has no lock. All calls on one dict MUST come from one
 *   thread at a time, the caller serialises; calls on different dicts are
 *   independent.
 *
 * - Iteration (for_each): the order is the order of the hash buckets, not
 *   the order of insertion, and changes when the dict grows. The callback
 *   MAY get, set, del, remove and clear on the same dict and MAY start a
 *   nested for_each. Pairs deleted in the callback are not visited any
 *   more; keys set in the callback may or may not be visited. The dict
 *   does not grow while it is iterated. free is refused (returns the dict)
 *   while for_each runs.
 *
 * - Destructors (the free functions of key and value) are called after the
 *   pair was taken out of the dict: they MAY use the dict, they do not find
 *   the pair they are called for. A destructor which sets keys during
 *   clear leaves these keys in the dict (they are counted), also a key
 *   the clear found and had not dropped yet; free clears
 *   until the dict is empty, so such a destructor MUST stop setting keys
 *   at some point.
 *
 * - The pointers to keys and values handed out (get, get_keys, the
 *   callback of for_each) are valid until the pair is deleted or its value
 *   replaced.
 */
struct ov_dict {

    uint16_t magic_byte; /**< Magic byte identifying ov_dict (OV_DICT_MAGIC_BYTE). */
    uint16_t type;       /**< Implementation-specific dictionary type identifier. */

    ov_dict_config config; /**< Active dictionary configuration. */

    /** Check if any item is set within the dict. */
    bool (*is_empty)(const ov_dict *self);

    /** Function pointer to own create implementation. */
    ov_dict *(*create)(ov_dict_config config);

    /**
     * Clear MUST delete all key/value pairs,
     * using the configured configuration.
     */
    bool (*clear)(ov_dict *self);

    /**
     * Free MUST delete all key/value pairs,
     * and free the dict pointer.
     * @returns NULL on success, self on error!
     */
    ov_dict *(*free)(ov_dict *self);

    /**
     * Check at all keys if the value pointer is contained.
     * If value is 0, all keys are returned.
     * Return a list with pointers to all keys.
     */
    ov_list *(*get_keys)(const ov_dict *self, const void *value);

    /**
     * Get MUST return the pointer to value used
     * at key.
     */
    void *(*get)(const ov_dict *self, const void *key);

    /**
     * Set MUST set the value of key within the dict.
     * If replaced is NULL, ANY existing value MUST be
     * freed using the value configuration, if replaced is
     * NOT NULL, any old value MUST be returned over replaced.
     *
     * On a replace, the key stored before is freed with the key
     * configuration unless it is the key given; this happens last, after
     * the old value was freed (or returned over replaced), and the pair
     * holds key and value by then.
     */
    bool (*set)(ov_dict *self, void *key, void *value, void **replaced);

    /**
     * Del MUST remove the key/value pair and free the pointers
     * using the dict configuration.
     */
    bool (*del)(ov_dict *self, const void *key);

    /**
     * Remove MUST remove the key/value pair and return the value,
     * without deleting it automatically.
     */
    void *(*remove)(ov_dict *self, const void *key);

    /**
     * For_each MUST apply function at each key value pair.
     */
    bool (*for_each)(ov_dict *self, void *data,
                     bool (*function)(const void *key, void *value,
                                      void *data));

    void (*reserved[4])(void); /**< For later versions, MUST be 0. */
};

/*
 *      ------------------------------------------------------------------------
 *
 *                        DEFAULT STRUCTURE CREATION
 *
 *      ------------------------------------------------------------------------
 */

/**
        Create a dict with a config. The config MUST be valid,
        which means it need to include a hash as well as a match
        function for keys, and a given slotsize > 0
        MOST used config will be @see ov_dict_string_key_config
*/
ov_dict *ov_dict_create(ov_dict_config config);

/** Cast a generic pointer to ov_dict if its magic byte matches. */
ov_dict *ov_dict_cast(const void *data);
/** Initialize the magic_byte field of a dictionary instance. */
ov_dict *ov_dict_set_magic_bytes(ov_dict *dict);

/*
 *      ------------------------------------------------------------------------
 *
 *                        GENERAL TESTING
 *
 *      ------------------------------------------------------------------------
 */

/**
        Checks config and if all function pointers are set.
*/
bool ov_dict_is_valid(const ov_dict *dict);
/** Check whether a dictionary configuration is valid. */
bool ov_dict_config_is_valid(const ov_dict_config *config);
/** Check whether key is present in dict. */
bool ov_dict_is_set(const ov_dict *dict, const void *key);
/** Return the number of entries in dict, or negative on error. */
int64_t ov_dict_count(const ov_dict *dict);

/*---------------------------------------------------------------------------*/

/**
    Dump the load at the slots to file,
    NOTE will only work with standard dict yet.
*/
bool ov_dict_dump_load_factor(FILE *stream, const ov_dict *dict);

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

/** Return true if dict contains no entries. */
bool ov_dict_is_empty(const ov_dict *dict);
/** Return a list of keys matching value (or all keys if value is NULL). */
ov_list *ov_dict_get_keys(const ov_dict *dict, const void *value);
/** Look up and return the value associated with key, or NULL. */
void *ov_dict_get(const ov_dict *dict, const void *key);
/**
 * Insert or replace the value for key in dict.
 *
 * On a replace the value destructor runs first (unless replaced is given),
 * then the destructor of the key stored before (unless that is key itself).
 * Both run when the dict holds key and value already: they MAY use it.
 */
bool ov_dict_set(ov_dict *dict, void *key, void *value, void **replaced);
/** Remove and free the key/value pair for key from dict. */
bool ov_dict_del(ov_dict *dict, const void *key);
/** Remove key from dict and return its value without freeing it. */
void *ov_dict_remove(ov_dict *dict, const void *key);
/** Invoke function for each key/value pair in dict. */
bool ov_dict_for_each(ov_dict *dict, void *data,
                      bool (*function)(const void *key, void *value,
                                       void *data));

/*
 *      ------------------------------------------------------------------------
 *
 *                        DEFAULT CONFIGURATIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
        Creates a config, which expects allocated strings as
        keys for a dictionary.

        {
                .slots                          = slots,

                .key.data_function.free         = ov_data_string_free,
                .key.data_function.clear        = ov_data_string_clear,
                .key.data_function.copy         = ov_data_string_copy,
                .key.data_function.dump         = ov_data_string_dump,

                .key.hash                       = ov_hash_pearson_c_string,
                .key.match                      = ov_match_c_string_strict,

                .value.data_function.free       = NULL,
                .value.data_function.clear      = NULL,
                .value.data_function.copy       = NULL,
                .value.data_function.dump       = NULL,

        }
*/
ov_dict_config ov_dict_string_key_config(size_t slots);

/*----------------------------------------------------------------------------*/

/**
        Creates a config, which expects intptr_t
        keys for a dictionary.

        {
                .slots                          = slots,

                .key.data_function.free         = NULL,
                .key.data_function.clear        = NULL,
                .key.data_function.copy         = NULL,
                .key.data_function.dump         = ov_data_intptr_dump,

                .key.hash                       = ov_hash_intptr,
                .key.match                      = ov_match_intptr,

                .value.data_function.free       = NULL,
                .value.data_function.clear      = NULL,
                .value.data_function.copy       = NULL,
                .value.data_function.dump       = NULL,

        }
*/
ov_dict_config ov_dict_intptr_key_config(size_t slots);

/*----------------------------------------------------------------------------*/

/**
        Creates a config, which expects uint64_t pointer
        keys for a dictionary.

        {
                .slots                          = slots,

                .key.data_function.free         = ov_data_uint64_free,
                .key.data_function.clear        = ov_data_uint64_clear,
                .key.data_function.copy         = ov_data_uint64_copy,
                .key.data_function.dump         = ov_data_uint64_dump,

                .key.hash                       = ov_hash_uint64,
                .key.match                      = ov_match_uint64,

                .value.data_function.free       = NULL,
                .value.data_function.clear      = NULL,
                .value.data_function.copy       = NULL,
                .value.data_function.dump       = NULL,

        }
*/
ov_dict_config ov_dict_uint64_key_config(size_t slots);

/*
 *      ------------------------------------------------------------------------
 *
 *                        DATA FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Return the standard ov_data_function callbacks for ov_dict. */
ov_data_function ov_dict_data_functions(void);
/** Clear all entries from a dictionary. */
bool ov_dict_clear(void *data);
/** Free a dictionary and all its entries. */
void *ov_dict_free(void *data);
/**
 * Copy a dictionary into destination (*destination NULL: a new dict).
 * The pairs of a given destination are deleted first. A dict is not copied
 * into itself (returns NULL, the dict unchanged). If the copy fails the
 * destination is empty, a dict created for it freed and *destination NULL.
 * Needs the copy functions of keys and values.
 */
void *ov_dict_copy(void **destination, const void *data);
/** Dump a dictionary's contents to stream. */
bool ov_dict_dump(FILE *stream, const void *data);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_dict_h */
