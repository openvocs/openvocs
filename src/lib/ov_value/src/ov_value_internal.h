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
        @file           ov_value_internal.h
        @author         Markus Töpfer

        @date           2026-12-09

        @ingroup        ov_value

        @brief          Compact 32-byte internal representation and helpers for
                        ov_value.

        ------------------------------------------------------------------------
*/
#ifndef ov_value_internal_h
#define ov_value_internal_h

#include "../include/ov_value.h"

#include <ov_base/ov_base64.h>
#include <ov_base/ov_buffer.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_file.h>
#include <ov_base/ov_list.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_utf8.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

#define OV_VALUE_MAGIC_BYTE 0x5641 /* 'VA' */

#define OV_VALUE_FLAG_SSO 0x01u
/* The value is an item of an array or the value of an object entry: it
 * has its parent, and is refused by a second one (it was freed twice) */
#define OV_VALUE_FLAG_CHILD 0x02u

/* Maximum inline string length (23 chars + NUL terminator = 24 bytes) */
#define OV_VALUE_SSO_MAX 23u

/* Objects with <= 8 keys use a flat cache-local array; > 8 upgrade to hash */
#define OV_VALUE_OBJ_HASH_THRESHOLD 8u

#define OV_VALUE_HASH_EMPTY UINT32_MAX

typedef struct OvValueEntry {

    uint64_t hash;
    char *key;
    uint32_t key_len;
    uint32_t _pad;
    ov_value *val;

} OvValueEntry;

struct ov_value {

    uint16_t magic_byte;
    uint8_t type;
    uint8_t flags;
    uint32_t size;

    union {

        bool boolean;
        int64_t i64;
        double f64;

        /* Inline NUL-terminated string when flags & OV_VALUE_FLAG_SSO */
        char sso[24];

        /* Heap-allocated string or binary byte buffer */
        struct {
            uint8_t *data;
            uint32_t cap;
        } heap;

        /* Contiguous dynamic array */
        struct {
            ov_value **items;
            uint32_t cap;
        } arr;

        /* Insertion-ordered hybrid map */
        struct {
            OvValueEntry *entries;
            uint32_t *index; /* hash slot -> entry index, or EMPTY */
            uint32_t cap;
            uint32_t index_mask; /* index_cap - 1 (0 when index == NULL) */
        } obj;

    } as;
};

_Static_assert(sizeof(struct ov_value) == 32,
               "ov_value must fit in 32 bytes (half L1 cache line)");

/* Internal helpers */
ov_value_config ov_value_normalize_config(ov_value_config cfg);
uint64_t ov_value_hash(const char *data, size_t len);

/* A string or key as it is written by an encoder: no reader takes bytes which
 * are no UTF-8, neither the ones of here. Each is replaced by U+FFFD, as the
 * JSON encoder does it.
 * @param copy  to be freed by the caller, NULL if text is written as it is
 * @returns false without memory */
bool ov_value_text_to_write(const char *text, size_t len, char **copy,
                            size_t *copy_len);

/* Whether the keys of an object still differ when they are written, see above:
 * no reader takes two of the same */
bool ov_value_keys_differ(const ov_value *object);

/* As ov_value_object_set_len, but an entry of the key is kept: false is
 * returned and *exists set. For decoders which refuse duplicate keys: the key
 * is hashed and looked for once instead of twice. */
bool ov_value_object_add_len(ov_value *obj, const char *key, size_t key_len,
                             ov_value *value, bool *exists);

/* Line and column (from 1) of a byte of the input, for errors */
void ov_value_position(const uint8_t *buf, size_t offset, size_t *line,
                       size_t *col);

/* Locale independent number conversion ("C" locale), errno as strtod */
double ov_value_strtod(const char *str, char **end);
int ov_value_format_double(char *buf, size_t size, double value);
/* Bytes of string, byte string and key data in v; stops counting once the
 * total exceeds limit (the result is then > limit) */
size_t ov_value_data_size(const ov_value *v, size_t limit);
ov_value *ov_value_clone_counted(const ov_value *src, size_t *node_count,
                                 size_t max_nodes, size_t max_depth,
                                 bool *limit_hit);

/* YAML Core Schema scalar helpers shared between YAML parser & encoder */
bool ov_value_yaml_is_null(const char *s, size_t len);
bool ov_value_yaml_is_bool(const char *s, size_t len, bool *out_val);
/* yes, no, on, off, y, n in any case: booleans in YAML 1.1, strings in 1.2 */
bool ov_value_yaml_is_yaml11_bool(const char *s, size_t len);
bool ov_value_yaml_parse_int(const char *s, size_t len, int64_t *out_val);
bool ov_value_yaml_parse_double(const char *s, size_t len, double *out_val);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_value_internal_h */
