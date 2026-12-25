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
        @file           ov_value.h
        @author         Markus Töpfer

        @date           2026-12-09

        @ingroup        ov_value

        @brief          High-performance generic value data structure derived
                        from ov_json_value, with built-in JSON (RFC 8259) and
                        YAML 1.2 (Core Schema) encoders and decoders.

                        Optimizations over ov_json_value:
                        - Compact 32-byte tagged union (no per-instance vtables,
                          2 nodes per 64-byte L1 cache line).
                        - Small String Optimization (SSO): strings <= 23 bytes
                          are stored inline with zero extra heap allocation.
                        - Exact 64-bit integer (int64_t) alongside IEEE-754
                          double, plus binary byte buffers.
                        - Contiguous O(1) dynamic arrays (vs O(n) linked list).
                        - Hybrid compact objects: flat cache-local array for
                          small objects (<= 8 keys), automatic upgrade to
                          open-addressing hash index for large objects while
                          preserving insertion order.
                        - Iterative free/copy/equality (no stack overflow).
                        - Integrated RFC 6901 JSON Pointer path lookup and
                          ov_data_function interoperability with ov_dict/ov_list.

                        Thread safety:
                        The library has no global state which callers can
                        see (a hash seed and a C locale object are set up
                        once, with pthread_once). The decoders and encoders
                        are re-entrant: different threads may parse and
                        encode different documents at the same time.
                        A value tree is NOT synchronised and has no reference
                        counts: one tree may be read by several threads as
                        long as nobody changes or frees it, anything else
                        needs a lock of the caller. Pointers returned by the
                        getters are borrowed, they are invalid as soon as the
                        tree is changed or freed.

                        Integers which do not fit:
                        The notations differ, on purpose, see the decoders.
                        JSON takes an integer beyond int64_t as a double
                        (OV_VALUE_DOUBLE, precision is lost without an
                        error), CBOR refuses it. Whoever needs to know
                        checks ov_value_is_int() on what was decoded.

        ------------------------------------------------------------------------
*/
#ifndef ov_value_h
#define ov_value_h

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include <ov_base/ov_data_function.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*----------------------------------------------------------------------------*/

#define OV_VALUE_DEFAULT_MAX_DEPTH 128 /**< Default maximum nesting depth. */
#define OV_VALUE_DEFAULT_MAX_NODES 100000 /**< Default maximum node count per document. */
#define OV_VALUE_DEFAULT_MAX_ALIAS_EXPANSIONS 100 /**< Default maximum YAML alias expansions. */
#define OV_VALUE_DEFAULT_MAX_STRING_LENGTH (16u * 1024u * 1024u) /**< Default maximum string/bytes length (16 MiB). */
#define OV_VALUE_DEFAULT_MAX_INPUT_SIZE (64u * 1024u * 1024u) /**< Default maximum input buffer size (64 MiB). */

/** Hard upper bound for limits.max_depth to prevent stack overflow. */
#define OV_VALUE_MAX_DEPTH_LIMIT 256

/*----------------------------------------------------------------------------*/

/** Runtime type tag of an ov_value node. */
typedef enum ov_value_type {

    OV_VALUE_INVALID = 0, /**< Uninitialized or invalid value. */
    OV_VALUE_NULL,        /**< Null singleton value. */
    OV_VALUE_BOOL,        /**< Boolean true/false value. */
    OV_VALUE_INT,         /**< Signed 64-bit integer value. */
    OV_VALUE_DOUBLE,      /**< IEEE-754 double-precision floating-point value. */
    OV_VALUE_STRING,      /**< UTF-8 string value (SSO for <= 23 bytes). */
    OV_VALUE_BYTES,       /**< Binary byte buffer value. */
    OV_VALUE_ARRAY,       /**< Ordered dynamic array value. */
    OV_VALUE_OBJECT       /**< Insertion-ordered key-value mapping. */

} ov_value_type;

/*----------------------------------------------------------------------------*/

/** Error code reported by ov_value parsers and file helpers. */
typedef enum ov_value_error_code {

    OV_VALUE_OK = 0,               /**< No error. */
    OV_VALUE_ERR_INVALID_ARG,      /**< Invalid function argument. */
    OV_VALUE_ERR_MEMORY,           /**< Memory allocation failure. */
    OV_VALUE_ERR_UTF8,             /**< Invalid UTF-8 byte sequence. */
    OV_VALUE_ERR_SYNTAX,           /**< Grammar or syntax violation. */
    OV_VALUE_ERR_INDENTATION,      /**< Invalid YAML block/flow indentation. */
    OV_VALUE_ERR_UNEXPECTED_EOF,   /**< Premature end of input. */
    OV_VALUE_ERR_INVALID_ESCAPE,   /**< Malformed escape sequence. */
    OV_VALUE_ERR_DUPLICATE_KEY,    /**< Duplicate object/mapping key. */
    OV_VALUE_ERR_UNKNOWN_ANCHOR,   /**< Reference to undefined YAML anchor. */
    OV_VALUE_ERR_UNSUPPORTED_TAG,  /**< Unsupported YAML or CBOR tag. */
    OV_VALUE_ERR_LIMIT_EXCEEDED,   /**< Configured resource limit exceeded. */
    OV_VALUE_ERR_IO                /**< File I/O failure. */

} ov_value_error_code;

/*----------------------------------------------------------------------------*/

/** Detailed diagnostic populated on parse error. */
typedef struct ov_value_error {

    ov_value_error_code code; /**< Machine-readable error code. */
    size_t offset;            /**< Byte offset in input where error occurred. */
    size_t line;              /**< 1-based line number of error. */
    size_t column;            /**< 1-based column number of error. */
    char message[256];        /**< Human-readable error message. */

} ov_value_error;
/* The layout is frozen: no member is added to it. */

/*----------------------------------------------------------------------------*/

/** Parser resource limits and decoding options.
 *
 *  A config of zeros is NOT the default: it has the default limits, but every
 *  option is false, e.g. duplicate keys are accepted. Begin with
 *  ov_value_config_default(). */
typedef struct ov_value_config {

    /** Resource bounds (0 selects OV_VALUE_DEFAULT_*). */
    struct {

        size_t max_depth;            /**< Maximum container nesting depth. */
        size_t max_nodes;            /**< Maximum total nodes per parse. */
        size_t max_alias_expansions; /**< Maximum YAML alias expansions. */
        size_t max_string_length;    /**< Maximum scalar string/bytes length. */
        size_t max_input_size;       /**< Maximum input buffer size in bytes. */

    } limits; /**< Resource bounds (0 selects OV_VALUE_DEFAULT_*). */

    struct {

        bool reject_duplicate_keys; /**< Reject duplicate mapping keys (default: true). */
        bool enable_merge_key;      /**< Enable YAML '<<' merge keys (default: true). */
        bool allow_int_map_keys;    /**< Allow CBOR integer map keys formatted as decimal strings (default: false). */

    } options; /**< Format-specific behavioral flags. */

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
} ov_value_config;

/*----------------------------------------------------------------------------*/

/** Opaque generic value node handle. */
typedef struct ov_value ov_value;

/*----------------------------------------------------------------------------*/

/** Return default ov_value parser configuration. */
ov_value_config ov_value_config_default(void);

/*
 *      ------------------------------------------------------------------------
 *
 *      CONSTRUCTORS & LIFECYCLE
 *
 *      ------------------------------------------------------------------------
 */

/** Allocate a null value. */
ov_value *ov_value_null(void);
/** Allocate a boolean value. */
ov_value *ov_value_bool(bool value);
/** Allocate a boolean true value. */
ov_value *ov_value_true(void);
/** Allocate a boolean false value. */
ov_value *ov_value_false(void);
/** Allocate a 64-bit signed integer value. */
ov_value *ov_value_int(int64_t value);
/** Allocate an IEEE-754 double value.
 *
 *  NOTE NaN and +/-infinity are kept, but ov_value_json_encode* and
 *  ov_value_yaml_encode* write them as null (without an error): such a
 *  value does not round-trip through JSON or YAML. */
ov_value *ov_value_double(double value);
/** Allocate a numeric value from a double. */
ov_value *ov_value_number(double value);
/** Allocate a string value from a NUL-terminated UTF-8 string. */
ov_value *ov_value_string(const char *str);
/** Allocate a string value of explicit byte length. */
ov_value *ov_value_string_len(const char *str, size_t len);
/** Allocate a binary byte-buffer value. */
ov_value *ov_value_bytes(const uint8_t *data, size_t len);
/** Allocate an empty array value. */
ov_value *ov_value_array(void);
/** Allocate an empty array value with preallocated capacity. */
ov_value *ov_value_array_with_capacity(size_t capacity);
/** Allocate an empty object value. */
ov_value *ov_value_object(void);
/** Allocate an empty object value with preallocated capacity. */
ov_value *ov_value_object_with_capacity(size_t capacity);

/**
 *  Iteratively free a value and all owned children.
 *  A value in an array or object is refused (its parent frees it): detach
 *  it first (ov_value_array_remove, ov_value_object_remove ...); DEBUG
 *  builds abort on it.
 *
 *  NOTE The strings, bytes and keys are NOT wiped: they stay in the memory
 *  which is freed until it is used again, as with ov_value_clear. (The JSON
 *  functions wipe the buffers of their own only.) Who holds a secret in a
 *  value overwrites it before.
 *  @returns NULL, or self if self is in an array or object (not freed).
 */
void *ov_value_free(void *self);

/**
 *  Clear contents of a value (empties containers/strings, resets numbers to 0).
 */
bool ov_value_clear(void *self);

/**
 *  Deep-copy a value iteratively. Matches ov_data_function signature.
 *  A value at *dest is freed and replaced; one in an array or object is
 *  refused (NULL returned, *dest unchanged; DEBUG builds abort, as
 *  ov_value_free does for it), see ov_value_free.
 */
void *ov_value_copy(void **dest, const void *src);

/**
 *  Convenience deep-copy returning a new ov_value*.
 */
ov_value *ov_value_clone(const ov_value *src);

/**
 *  Deep structural equality comparison.
 */
bool ov_value_equals(const ov_value *a, const ov_value *b);

/**
 *  Dump value as JSON to stream. Matches ov_data_function signature.
 */
bool ov_value_dump(FILE *stream, const void *src);

/**
 *  Standard openvocs ov_data_function bundle for use with ov_dict / ov_list.
 */
ov_data_function ov_value_data_functions(void);

/*
 *      ------------------------------------------------------------------------
 *
 *      TYPE CHECKS & SCALAR ACCESSORS
 *
 *      ------------------------------------------------------------------------
 */

/** Cast an untyped pointer to ov_value if magic bytes match. */
ov_value *ov_value_cast(const void *data);
/** Return the runtime type tag of self. */
ov_value_type ov_value_get_type(const ov_value *self);

/** Return true if self is OV_VALUE_NULL. */
bool ov_value_is_null(const ov_value *self);
/** Return true if self is OV_VALUE_BOOL. */
bool ov_value_is_bool(const ov_value *self);
/** Return true if self is boolean true. */
bool ov_value_is_true(const ov_value *self);
/** Return true if self is boolean false. */
bool ov_value_is_false(const ov_value *self);
/** Return true if self is OV_VALUE_INT. */
bool ov_value_is_int(const ov_value *self);
/** Return true if self is OV_VALUE_DOUBLE. */
bool ov_value_is_double(const ov_value *self);
/** Return true if self is OV_VALUE_INT or OV_VALUE_DOUBLE. */
bool ov_value_is_number(const ov_value *self);
/** Return true if self is OV_VALUE_STRING. */
bool ov_value_is_string(const ov_value *self);
/** Return true if self is OV_VALUE_BYTES. */
bool ov_value_is_bytes(const ov_value *self);
/** Return true if self is OV_VALUE_ARRAY. */
bool ov_value_is_array(const ov_value *self);
/** Return true if self is OV_VALUE_OBJECT. */
bool ov_value_is_object(const ov_value *self);

/** Return boolean value of self (false if not boolean). */
bool ov_value_get_bool(const ov_value *self);
/** Return 64-bit integer value (doubles truncate/saturate; NaN yields 0). */
int64_t ov_value_get_int(const ov_value *self);
/** Return double value of self (0.0 if not numeric). */
double ov_value_get_double(const ov_value *self);
/** Return numeric value of INT or DOUBLE as double. */
double ov_value_get_number(const ov_value *self);
/**
    Extract a non-negative integer bounded by `max` into `*out`.
    Rejects non-numbers, NaN/Inf, negative values, values >= 2^64, doubles
    with a fractional part, and values exceeding `max` without undefined
    float-to-uint64 conversion.
*/
bool ov_value_get_uint64(const ov_value *self, uint64_t max, uint64_t *out);
/** Return NUL-terminated string pointer (NULL if not string). */
const char *ov_value_get_string(const ov_value *self);
/** Return byte length of a string value (0 if not string). */
size_t ov_value_get_string_len(const ov_value *self);
/** Return byte buffer pointer and optional length (NULL if not bytes). */
const uint8_t *ov_value_get_bytes(const ov_value *self, size_t *out_len);

/** Replace self with boolean value. */
bool ov_value_set_bool(ov_value *self, bool value);
/** Replace self with 64-bit integer value. */
bool ov_value_set_int(ov_value *self, int64_t value);
/** Replace self with double value. */
bool ov_value_set_double(ov_value *self, double value);
/** Replace self with a copy of NUL-terminated str. */
bool ov_value_set_string(ov_value *self, const char *str);
/** Replace self with a copy of str[0..len) (aliasing self is safe). */
bool ov_value_set_string_len(ov_value *self, const char *str, size_t len);
/** Replace self with a copy of binary data[0..len). */
bool ov_value_set_bytes(ov_value *self, const uint8_t *data, size_t len);

/*
 *      ------------------------------------------------------------------------
 *
 *      ARRAY API (0-BASED, O(1) RANDOM ACCESS)
 *
 *      ------------------------------------------------------------------------
 */

/*
 * A value has ONE parent at most, and values form a tree. A value knows
 * whether it has a parent (not which one): the functions which transfer
 * ownership (array push / set / insert, object set) refuse (false, the
 * value stays with its parent) a value which is in an array or object
 * already - but for a descendant of the value it replaces. Detach it first
 * (ov_value_array_pop, ov_value_array_remove, ov_value_object_remove) or
 * put in a copy (ov_value_copy).
 *
 * A container is never put into one of its own descendants: a value without
 * parent is refused (false) if the array or object it is to be put into is
 * within it. (For this the value is searched, if the target has a parent and
 * the value has children.) So no value contains itself: freeing and walking
 * a value always come to an end.
 */

/** Return number of elements in arr. */
size_t ov_value_array_count(const ov_value *arr);
/** Return true if arr has no elements. */
bool ov_value_array_is_empty(const ov_value *arr);
/** Reserve storage for at least capacity elements. */
bool ov_value_array_reserve(ov_value *arr, size_t capacity);
/** Append item to arr (transfers ownership on success). */
bool ov_value_array_push(ov_value *arr, ov_value *item);
/** Detach and return the last element of arr (caller owns result). */
ov_value *ov_value_array_pop(ov_value *arr);
/** Return borrowed pointer to element at 0-based index. */
ov_value *ov_value_array_get(const ov_value *arr, size_t index);
/** Replace element at index with item (transfers ownership on success). */
bool ov_value_array_set(ov_value *arr, size_t index, ov_value *item);
/** Insert item at index, shifting subsequent elements right. */
bool ov_value_array_insert(ov_value *arr, size_t index, ov_value *item);
/** Detach and return element at index (caller owns result). */
ov_value *ov_value_array_remove(ov_value *arr, size_t index);
/** Remove and free element at index. */
bool ov_value_array_del(ov_value *arr, size_t index);

/** Iterate array elements in index order; stops early if callback returns false. */
bool ov_value_array_for_each(
    const ov_value *arr, void *userdata,
    bool (*callback)(size_t index, ov_value *item, void *userdata));

/*
 *      ------------------------------------------------------------------------
 *
 *      OBJECT API (INSERTION-ORDERED, O(1) LOOKUP)
 *
 *      ------------------------------------------------------------------------
 */

/** Return number of entries in obj. */
size_t ov_value_object_count(const ov_value *obj);
/** Return true if obj has no entries. */
bool ov_value_object_is_empty(const ov_value *obj);
/** Reserve storage for at least capacity entries. */
bool ov_value_object_reserve(ov_value *obj, size_t capacity);
/** Insert or replace key with value (transfers ownership on success). */
bool ov_value_object_set(ov_value *obj, const char *key, ov_value *value);
/** Insert or replace key[0..key_len) with value. */
bool ov_value_object_set_len(ov_value *obj, const char *key, size_t key_len,
                             ov_value *value);
/** Return borrowed pointer to value stored under key, or NULL. */
ov_value *ov_value_object_get(const ov_value *obj, const char *key);
/** Return borrowed pointer to value stored under key[0..key_len), or NULL. */
ov_value *ov_value_object_get_len(const ov_value *obj, const char *key,
                                  size_t key_len);
/** Return true if key is present in obj. */
bool ov_value_object_has(const ov_value *obj, const char *key);
/** Detach and return value stored under key (caller owns result). */
ov_value *ov_value_object_remove(ov_value *obj, const char *key);
/** Remove and free entry stored under key. */
bool ov_value_object_del(ov_value *obj, const char *key);

/** Iterate object entries in insertion order; stops early if callback returns false. */
bool ov_value_object_for_each(
    const ov_value *obj, void *userdata,
    bool (*callback)(const char *key, ov_value *value, void *userdata));

/*
 *      ------------------------------------------------------------------------
 *
 *      PATH / JSON POINTER NAVIGATION (RFC 6901)
 *
 *      ------------------------------------------------------------------------
 */

/**
 *  Navigate nested objects/arrays using an RFC 6901 JSON Pointer
 *  (e.g. "/server/peers/0/host", "" returns root, "~1" -> '/', "~0" -> '~').
 */
ov_value *ov_value_pointer_get(const ov_value *root, const char *pointer);

/*
 *      ------------------------------------------------------------------------
 *
 *      JSON ENCODER & DECODER (RFC 8259)
 *
 *      ------------------------------------------------------------------------
 */

/**
 *  Parse an RFC 8259 JSON document from buffer[0..size).
 *
 *  Numbers: a number without fraction and exponent within int64_t is an
 *  OV_VALUE_INT. One beyond int64_t (9223372036854775808 e.g.) is NOT
 *  refused: it becomes the nearest OV_VALUE_DOUBLE, as a JavaScript reader
 *  takes it, and is no longer exact. This differs from CBOR, which refuses
 *  such integers (see ov_value_cbor_decode). Numbers beyond the range of a
 *  double are OV_VALUE_ERR_SYNTAX.
 *  Strings: an escaped U+0000 is refused (OV_VALUE_ERR_INVALID_ESCAPE), as
 *  in YAML, TOML and CBOR.
 */
ov_value *ov_value_json_parse(const char *buffer, size_t size,
                              ov_value_config config, ov_value_error *err);

/** Decode a NUL-terminated JSON string with default configuration. */
ov_value *ov_value_json_decode(const char *string);

/** Read and parse a JSON file using ov_file_read(). */
ov_value *ov_value_json_read_file(const char *path, ov_value_config config,
                                  ov_value_error *err);

/**
 *  Encode value to compact JSON (caller must free result).
 *
 *  A double which is NaN or infinite has no JSON number: it is written as
 *  null, silently (read back as null, not as a double).
 *
 *  A string with a NUL byte (see ov_value_string_len) is written with the
 *  JSON escape of NUL, which ov_value_json_parse refuses on purpose (as
 *  YAML, TOML and CBOR do), as readers of ov_value_get_string would see
 *  a cut string.
 *  Such a value does not round-trip: use bytes for binary content.
 */
char *ov_value_json_encode(const ov_value *value);
/* (A double without fraction, as 5.0 or 1e15, is read back as OV_VALUE_INT: JSON
 * has one kind of number. ov_value_equals takes both for equal.) */
/** Encode value to pretty-printed JSON with indent_spaces indentation. */
char *ov_value_json_encode_pretty(const ov_value *value, size_t indent_spaces);
/**
 *  Encode and write value to a JSON file.
 *
 *  The file is replaced with ov_file_write_atomic: a reader sees the former
 *  content or the new one. A new file gets mode 0644 minus the umask, an
 *  existing one keeps mode, owner and group. Where that is not possible
 *  (directory not writable, more hard links, owner or mode not to be kept:
 *  see ov_file_write_atomic) it is written in place, not atomic: a reader
 *  or a crash may see the file empty or in part then.
 *
 *  NOTE The encoders and write functions of all formats write a value of any
 *  size, and nested up to 256 levels. What is beyond the limits of a
 *  ov_value_config (the default one: 128 levels, 100000 nodes) is refused
 *  when it is read again: read it with the limits it needs.
 */
bool ov_value_json_write_file(const char *path, const ov_value *value,
                              bool pretty);

/*
 *      ------------------------------------------------------------------------
 *
 *      YAML 1.2 ENCODER & DECODER (CORE SCHEMA)
 *
 *      ------------------------------------------------------------------------
 */

/** Parse a single YAML 1.2 document from buffer[0..size). */
ov_value *ov_value_yaml_parse(const char *buffer, size_t size,
                              ov_value_config config, ov_value_error *err);

/** Parse a multi-document YAML 1.2 stream into an OV_VALUE_ARRAY. */
ov_value *ov_value_yaml_parse_stream(const char *buffer, size_t size,
                                     ov_value_config config,
                                     ov_value_error *err);

/** Decode a NUL-terminated YAML 1.2 string with default configuration. */
/* (explicit keys, "? key", are no part of what is read: an error) */
ov_value *ov_value_yaml_decode(const char *string);

/** Read and parse a YAML 1.2 file using ov_file_read(). */
ov_value *ov_value_yaml_read_file(const char *path, ov_value_config config,
                                  ov_value_error *err);

/** Encode value to block-style YAML 1.2 (caller must free result).
 *
 * NOTE A double which is NaN or infinite is written as null, silently (not
 * as .nan / .inf), as with ov_value_json_encode; so are the other encoders
 * of YAML.
 *
 * NOTE A key of more than 1024 characters is written as any other one. YAML
 * 1.2 does not allow that: ov_value_yaml_parse reads it, others may not. */
char *ov_value_yaml_encode(const ov_value *value);
/** Encode value to block-style YAML 1.2 with custom indentation width. */
char *ov_value_yaml_encode_indent(const ov_value *value, size_t indent_spaces);
/** Encode value to compact flow-style YAML 1.2. */
char *ov_value_yaml_encode_flow(const ov_value *value);
/** Encode and write value to a YAML file, as ov_value_json_write_file. */
bool ov_value_yaml_write_file(const char *path, const ov_value *value);

/*
 *      ------------------------------------------------------------------------
 *
 *      CBOR ENCODER & DECODER (RFC 8949)
 *
 *      ------------------------------------------------------------------------
 */

/**
 *  Decode a CBOR item from a byte buffer into an ov_value.
 *  If consumed is non-NULL, trailing bytes are allowed and *consumed receives
 *  the exact number of bytes decoded. If consumed is NULL, trailing bytes
 *  cause a syntax error.
 *
 *  What ov_value cannot represent exactly is refused, never approximated:
 *
 *  - integers above INT64_MAX or below INT64_MIN: OV_VALUE_ERR_SYNTAX
 *  - map keys other than text (see allow_int_map_keys): OV_VALUE_ERR_SYNTAX
 *  - undefined, and simple values other than false, true and null:
 *    OV_VALUE_ERR_SYNTAX
 *  - text with an embedded NUL byte (as in map keys and in JSON):
 *    OV_VALUE_ERR_SYNTAX
 *  - tags: those which do not change the meaning of their content are
 *    dropped, their content kept and checked (0 date/time text, 1 epoch
 *    number, 21-23 encoding hints, 24 encoded CBOR bytes, 32-36 URI,
 *    base64(url), regular expression and MIME text, 55799 self-described
 *    CBOR; content of another type: OV_VALUE_ERR_SYNTAX). Any other tag -
 *    bignums (2, 3), decimal fractions (4), bigfloats (5), ... - is
 *    OV_VALUE_ERR_UNSUPPORTED_TAG.
 */
ov_value *ov_value_cbor_parse(const uint8_t *buffer, size_t size,
                              ov_value_config config, size_t *consumed,
                              ov_value_error *err);

/**
 *  Convenience wrapper decoding a complete CBOR buffer with default config.
 */
ov_value *ov_value_cbor_decode(const uint8_t *buffer, size_t size);

/**
 *  Read and decode a CBOR file using ov_file_read().
 */
ov_value *ov_value_cbor_read_file(const char *path, ov_value_config config,
                                  ov_value_error *err);

/**
 *  Encode an ov_value to a newly allocated RFC 8949 CBOR byte buffer.
 *  Caller must free(*out_buf).
 */
bool ov_value_cbor_encode(const ov_value *value, uint8_t **out_buf,
                          size_t *out_len);

/**
 *  Encode an ov_value directly into a caller-provided buffer (zero malloc).
 */
bool ov_value_cbor_encode_to_buffer(const ov_value *value, uint8_t *buffer,
                                    size_t capacity, size_t *out_len);

/**
 *  Encode and write an ov_value to a CBOR file, as ov_value_json_write_file.
 */
bool ov_value_cbor_write_file(const char *path, const ov_value *value);

/*
 *      ------------------------------------------------------------------------
 *
 *      TOML 1.0 ENCODER & DECODER
 *
 *      ------------------------------------------------------------------------
 */

/**
 *  Parse a TOML 1.0.0 document from a UTF-8 buffer into an OV_VALUE_OBJECT.
 *  An escaped U+0000 in a string or key is refused
 *  (OV_VALUE_ERR_INVALID_ESCAPE), as in JSON, YAML and CBOR.
 */
ov_value *ov_value_toml_parse(const char *buffer, size_t size,
                              ov_value_config config, ov_value_error *err);

/**
 *  Convenience wrapper for NUL-terminated TOML strings with default config.
 */
ov_value *ov_value_toml_decode(const char *string);

/**
 *  Read and parse a TOML file using ov_file_read().
 */
ov_value *ov_value_toml_read_file(const char *path, ov_value_config config,
                                  ov_value_error *err);

/**
 *  Encode an OV_VALUE_OBJECT tree to TOML 1.0.0 text.
 *  Returns NULL if root is not an object or contains OV_VALUE_NULL (TOML has
 *  no null type). Caller must free the returned string.
 */
char *ov_value_toml_encode(const ov_value *value);

/**
 *  Encode and write an OV_VALUE_OBJECT tree to a TOML file, as
 *  ov_value_json_write_file.
 */
bool ov_value_toml_write_file(const char *path, const ov_value *value);

#ifdef __cplusplus
}
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_value_h */
