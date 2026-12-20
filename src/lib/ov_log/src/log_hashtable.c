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
        @file           log_hashtable.c
        @author         Michael Beer

        @date           2019-02-20

        @brief          Zero-dependency FNV-1a chained string hashtable used
                        internally by ov_log (Layer 1, below ov_base).

        ------------------------------------------------------------------------
*/
#include "log_hashtable.h"
#include "log_assert.h"
#include <string.h>

/*---------------------------------------------------------------------------*/

#define TYPE_ID                                                                \
    (((uint32_t)'h') | ((uint32_t)'A' << 8) | ((uint32_t)'s' << 16) |          \
     ((uint32_t)1 << 24))

typedef struct {

    void (*key_free)(void *key);
    void *(*key_copy)(const void *key);
    int (*key_cmp)(const void *key, const void *value);
    uint64_t (*hash)(const void *);

} log_hashtable_funcs;

/******************************************************************************
 *
 *  INTERNAL HASHTABLE STRUCTURE
 *
 ******************************************************************************/

struct table_entry {

    void *key;
    void *value;

    struct table_entry *next;
};

/*---------------------------------------------------------------------------*/

struct log_hashtable_struct {

    /* Magic number at offset 0 for strict-aliasing-safe runtime validation */
    uint32_t type;

    log_hashtable_funcs funcs;

    size_t number_of_buckets;
    struct table_entry *entries;
};

/******************************************************************************
 *
 *  INTERNAL FUNCTIONS
 *
 ******************************************************************************/

static bool is_valid_table(const log_hashtable *table) {

    if (0 == table)
        return false;

    uint32_t magic = 0;
    memcpy(&magic, table, sizeof(magic));
    return (TYPE_ID == magic);
}

/*---------------------------------------------------------------------------*/

static struct table_entry *get_entry_for(const log_hashtable *table,
                                         const void *key);

static bool hashtable_clear(log_hashtable *table);

/*---------------------------------------------------------------------------*/

static int string_compare(void const *s1, void const *s2) {

    if (s1 == s2)
        return 0;

    if (0 == s1)
        return -1;
    if (0 == s2)
        return 1;

    return strcmp(s1, s2);
}

/*----------------------------------------------------------------------------*/

static void *string_copy(void const *s) {

    if (0 == s)
        return 0;

    return strdup(s);
}

/*----------------------------------------------------------------------------*/

static uint64_t hash_c_string(const void *c_string) {

    if (0 == c_string)
        return 0;

    /* 64-bit FNV-1a */
    uint64_t hash = 0xcbf29ce484222325ULL;

    for (const unsigned char *s = c_string; 0 != *s; ++s) {

        hash ^= *s;
        hash *= 0x100000001b3ULL;
    }

    return hash;
}

/******************************************************************************
 *
 *  PUBLIC FUNCTIONS
 *
 ******************************************************************************/

log_hashtable *log_hashtable_create(size_t num_buckets) {

    if (0 == num_buckets) {
        goto error;
    }

    log_hashtable *table = calloc(1, sizeof(log_hashtable));

    if (0 == table) {
        goto error;
    }

    table->type = TYPE_ID;
    table->number_of_buckets = num_buckets;
    table->entries = calloc(num_buckets, sizeof(struct table_entry));

    if (0 == table->entries) {
        table->type = 0;
        free(table);
        goto error;
    }

    table->funcs = (log_hashtable_funcs){.key_free = free,
                                         .key_copy = string_copy,
                                         .key_cmp = string_compare,
                                         .hash = hash_c_string};

    return table;

error:

    return 0;
}

/*---------------------------------------------------------------------------*/

void *log_hashtable_get(const log_hashtable *table, const void *key) {

    struct table_entry *entry = get_entry_for(table, key);

    if (0 == entry)
        goto error;
    if (0 == entry->next)
        goto error;

    return entry->next->value;

error:

    return 0;
}

/*---------------------------------------------------------------------------*/

bool log_hashtable_put(log_hashtable *table, const void *key, void *value,
                       void **old_value) {

    if (old_value)
        *old_value = 0;

    struct table_entry *entry = get_entry_for(table, key);

    if (0 == entry)
        return false;

    void *prev = 0;

    if (0 == entry->next) {

        struct table_entry *new_entry = calloc(1, sizeof(struct table_entry));

        if (0 == new_entry)
            return false;

        new_entry->key = table->funcs.key_copy(key);

        /* An entry without a key cannot be matched again */
        if (0 == new_entry->key) {
            free(new_entry);
            return false;
        }

        entry->next = new_entry;
        entry = new_entry;

    } else {

        entry = entry->next;
    }

    prev = entry->value;
    entry->value = value;

    if (old_value)
        *old_value = prev;

    return true;
}

/*---------------------------------------------------------------------------*/

void *log_hashtable_set(log_hashtable *table, const void *key, void *value) {

    void *old_value = 0;

    if (!log_hashtable_put(table, key, value, &old_value))
        return 0;

    return old_value;
}

/*---------------------------------------------------------------------------*/

void *log_hashtable_remove(log_hashtable *table, const void *key) {

    struct table_entry *prev = get_entry_for(table, key);

    if ((0 == prev) || (0 == prev->next))
        return 0;

    struct table_entry *target = prev->next;
    void *value = target->value;

    prev->next = target->next;
    table->funcs.key_free(target->key);
    free(target);

    return value;
}

/*---------------------------------------------------------------------------*/

log_hashtable *log_hashtable_free(log_hashtable *table) {

    if (!is_valid_table(table))
        goto error;

    if (!hashtable_clear(table))
        goto error;

    free(table->entries);
    table->entries = 0;
    table->number_of_buckets = 0;
    table->type = 0;
    free(table);

    return 0;

error:

    return table;
}

/******************************************************************************
 *                             INTERNAL FUNCTIONS
 ******************************************************************************/

static struct table_entry *get_entry_for(const log_hashtable *table,
                                         const void *key) {

    if (!is_valid_table(table))
        goto error;

    if ((0 == table->funcs.hash) || (0 == table->funcs.key_cmp))
        goto error;

    if ((0 == table->entries) || (0 == table->number_of_buckets))
        goto error;
    if (0 == key)
        goto error;

    size_t hash = table->funcs.hash(key) % table->number_of_buckets;

    int (*compare)(const void *, const void *) = table->funcs.key_cmp;

    struct table_entry *entry = &table->entries[hash];
    struct table_entry *c = entry;

    while (entry->next != 0) {

        c = entry;

        entry = entry->next;

        if (0 == compare(entry->key, key))
            return c;
    };

    return entry;

error:

    return 0;
}

/*---------------------------------------------------------------------------*/

static bool hashtable_clear(log_hashtable *table) {

    if (!is_valid_table(table))
        goto error;

    if (0 == table->funcs.key_free)
        goto error;

    struct table_entry *entry = 0;

    for (size_t i = 0; (0 != table->entries) && (i < table->number_of_buckets);
         ++i) {

        entry = &table->entries[i];

        if (0 == entry->next)
            continue;

        entry = entry->next;

        while (0 != entry) {

            struct table_entry *current = entry;
            entry = entry->next;

            table->funcs.key_free(current->key);
            free(current);
        }

        table->entries[i].next = 0;
    }

    return true;

error:

    return false;
}

/*---------------------------------------------------------------------------*/

size_t log_hashtable_for_each(const log_hashtable *table,
                              bool (*process_func)(void const *key,
                                                   void const *value,
                                                   void *arg),
                              void *arg) {

    if (!is_valid_table(table))
        goto error;

    if (0 == table->entries)
        goto error;
    if (0 == table->number_of_buckets)
        goto error;
    if (0 == process_func)
        goto error;

    size_t count = 0;

    struct table_entry *entry = 0;

    for (size_t i = 0; i < table->number_of_buckets; ++i) {

        entry = &table->entries[i];

        if (0 == entry->next)
            continue;

        entry = entry->next;

        while (0 != entry) {

            ++count;

            if (!process_func(entry->key, entry->value, arg))
                goto finish;

            entry = entry->next;
        }
    }

finish:

    return count;

error:

    return 0;
}
