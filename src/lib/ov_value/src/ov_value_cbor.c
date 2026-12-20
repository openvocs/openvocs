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
        @file           ov_value_cbor.c
        @author         Markus Töpfer

        @date           2026-12-09

        @ingroup        ov_value

        @brief          High-performance RFC 8949 CBOR encoder and decoder for
                        ov_value (Major Types 0..7, float16/32/64, definite &
                        indefinite lengths, shortest-form canonical encoding,
                        zero-malloc buffer encoding, DoS resource limits).

        ------------------------------------------------------------------------
*/
#include "ov_value_internal.h"

#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define CBOR_ENCODE_MAX_DEPTH OV_VALUE_MAX_DEPTH_LIMIT

#define CBOR_MT_UINT 0u
#define CBOR_MT_NEGINT 1u
#define CBOR_MT_BYTES 2u
#define CBOR_MT_TEXT 3u
#define CBOR_MT_ARRAY 4u
#define CBOR_MT_MAP 5u
#define CBOR_MT_TAG 6u
#define CBOR_MT_SIMPLE 7u

#define CBOR_AI_UINT8 24u
#define CBOR_AI_UINT16 25u
#define CBOR_AI_UINT32 26u
#define CBOR_AI_UINT64 27u
#define CBOR_AI_INDEF 31u

#define CBOR_SIMPLE_FALSE 20u
#define CBOR_SIMPLE_TRUE 21u
#define CBOR_SIMPLE_NULL 22u
#define CBOR_SIMPLE_UNDEF 23u

#define CBOR_BREAK 0xFFu

/*
 *      ------------------------------------------------------------------------
 *
 *      DECODER STATE & HELPERS
 *
 *      ------------------------------------------------------------------------
 */

typedef struct CborDecoder {

    const uint8_t *buf;
    size_t len;
    size_t pos;

    ov_value_config cfg;
    ov_value_error *err;
    bool failed;

    size_t depth;
    size_t node_count;

} CborDecoder;

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 4)))
#endif
static void cbor_error(CborDecoder *d, ov_value_error_code code,
                       const char *fmt, ...) {

    if (!d || d->failed)
        return;

    d->failed = true;
    if (!d->err)
        return;

    d->err->code = code;
    d->err->offset = d->pos;
    d->err->line = 1;
    d->err->column = d->pos + 1;

    va_list ap;
    va_start(ap, fmt);
    vsnprintf(d->err->message, sizeof(d->err->message), fmt, ap);
    va_end(ap);
}

/*----------------------------------------------------------------------------*/

static inline bool count_node(CborDecoder *d) {

    if (d->node_count >= d->cfg.limits.max_nodes) {
        cbor_error(d, OV_VALUE_ERR_LIMIT_EXCEEDED,
                   "Maximum CBOR node count (%zu) exceeded",
                   d->cfg.limits.max_nodes);
        return false;
    }
    d->node_count++;
    return true;
}

static inline bool enter_depth(CborDecoder *d) {

    if (d->depth >= d->cfg.limits.max_depth) {
        cbor_error(d, OV_VALUE_ERR_LIMIT_EXCEEDED,
                   "Maximum CBOR nesting depth (%zu) exceeded",
                   d->cfg.limits.max_depth);
        return false;
    }
    d->depth++;
    return true;
}

static inline void leave_depth(CborDecoder *d) {
    if (d->depth > 0)
        d->depth--;
}

/*----------------------------------------------------------------------------*/

static bool read_u8(CborDecoder *d, uint8_t *out) {
    if (d->pos + 1 > d->len) {
        cbor_error(d, OV_VALUE_ERR_UNEXPECTED_EOF, "Truncated CBOR input");
        return false;
    }
    *out = d->buf[d->pos++];
    return true;
}

static bool read_u16_be(CborDecoder *d, uint16_t *out) {
    if (d->pos + 2 > d->len) {
        cbor_error(d, OV_VALUE_ERR_UNEXPECTED_EOF, "Truncated CBOR uint16");
        return false;
    }
    const uint8_t *p = d->buf + d->pos;
    *out = (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
    d->pos += 2;
    return true;
}

static bool read_u32_be(CborDecoder *d, uint32_t *out) {
    if (d->pos + 4 > d->len) {
        cbor_error(d, OV_VALUE_ERR_UNEXPECTED_EOF, "Truncated CBOR uint32");
        return false;
    }
    const uint8_t *p = d->buf + d->pos;
    *out = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
    d->pos += 4;
    return true;
}

static bool read_u64_be(CborDecoder *d, uint64_t *out) {
    if (d->pos + 8 > d->len) {
        cbor_error(d, OV_VALUE_ERR_UNEXPECTED_EOF, "Truncated CBOR uint64");
        return false;
    }
    const uint8_t *p = d->buf + d->pos;
    *out = ((uint64_t)p[0] << 56) | ((uint64_t)p[1] << 48) |
           ((uint64_t)p[2] << 40) | ((uint64_t)p[3] << 32) |
           ((uint64_t)p[4] << 24) | ((uint64_t)p[5] << 16) |
           ((uint64_t)p[6] << 8) | (uint64_t)p[7];
    d->pos += 8;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool read_argument(CborDecoder *d, uint8_t ai, uint64_t *out) {

    if (ai < 24u) {
        *out = ai;
        return true;
    }

    switch (ai) {
    case CBOR_AI_UINT8: {
        uint8_t v = 0;
        if (!read_u8(d, &v))
            return false;
        *out = v;
        return true;
    }
    case CBOR_AI_UINT16: {
        uint16_t v = 0;
        if (!read_u16_be(d, &v))
            return false;
        *out = v;
        return true;
    }
    case CBOR_AI_UINT32: {
        uint32_t v = 0;
        if (!read_u32_be(d, &v))
            return false;
        *out = v;
        return true;
    }
    case CBOR_AI_UINT64:
        return read_u64_be(d, out);
    default:
        cbor_error(d, OV_VALUE_ERR_SYNTAX,
                   "Reserved CBOR additional information (%u)", ai);
        return false;
    }
}

/*----------------------------------------------------------------------------*/

/* RFC 8949 Appendix D: IEEE 754 binary16 -> double */
static double decode_float16(uint16_t half) {

    int exp = (half >> 10) & 0x1F;
    int mant = half & 0x3FF;
    double val = 0.0;

    if (0 == exp) {
        val = ldexp((double)mant, -24);
    } else if (31 != exp) {
        val = ldexp((double)(mant + 1024), exp - 25);
    } else {
        val = (0 == mant) ? (double)INFINITY : (double)NAN;
    }

    return (half & 0x8000u) ? -val : val;
}

/*----------------------------------------------------------------------------*/

static ov_value *decode_item(CborDecoder *d);

/*----------------------------------------------------------------------------*/

/* Tags whose content means the same without them (RFC 8949 3.4, 3.4.5.1,
 * 3.4.6, 3.4.7): their content is kept, the tag dropped. Any other tag
 * changes the meaning of its content - a bignum (2, 3) is no byte string, a
 * decimal fraction (4) no array - and is refused. */
static bool tag_is_transparent(uint64_t tag) {

    switch (tag) {
    case 0:     /* date/time text */
    case 1:     /* epoch-based date/time number */
    case 21:    /* expected conversion to base64url */
    case 22:    /* expected conversion to base64 */
    case 23:    /* expected conversion to base16 */
    case 24:    /* encoded CBOR data item */
    case 32:    /* URI */
    case 33:    /* base64url text */
    case 34:    /* base64 text */
    case 35:    /* regular expression */
    case 36:    /* MIME message */
    case 55799: /* self-described CBOR */
        return true;
    default:
        return false;
    }
}

/*----------------------------------------------------------------------------*/

static bool tag_content_matches(uint64_t tag, const ov_value *content) {

    ov_value_type type = ov_value_get_type(content);

    switch (tag) {
    case 0:
    case 32:
    case 33:
    case 34:
    case 35:
    case 36:
        return OV_VALUE_STRING == type;
    case 1:
        return (OV_VALUE_INT == type) || (OV_VALUE_DOUBLE == type);
    case 24:
        return OV_VALUE_BYTES == type;
    default:
        return true;
    }
}

/* Decode definite or indefinite byte string (MT 2) or text string (MT 3) */
static bool decode_string_bytes(CborDecoder *d, uint8_t mt, uint8_t ai,
                                const uint8_t **out_ptr, size_t *out_len,
                                bool *out_owned) {

    *out_ptr = NULL;
    *out_len = 0;
    *out_owned = false;

    if (ai != CBOR_AI_INDEF) {
        uint64_t slen = 0;
        if (!read_argument(d, ai, &slen))
            return false;
        if (slen > d->cfg.limits.max_string_length) {
            cbor_error(d, OV_VALUE_ERR_LIMIT_EXCEEDED,
                       "CBOR string/bytes length (%" PRIu64 ") exceeds limit",
                       slen);
            return false;
        }
        if (slen > d->len - d->pos) {
            cbor_error(d, OV_VALUE_ERR_UNEXPECTED_EOF,
                       "Truncated CBOR string/bytes payload");
            return false;
        }
        *out_ptr = d->buf + d->pos;
        *out_len = (size_t)slen;
        d->pos += (size_t)slen;
        return true;
    }

    /* Indefinite-length byte/text string: sequence of definite chunks of same
     * major type terminated by 0xFF (RFC 8949 §3.2.3). */
    ov_buffer *acc = ov_buffer_create(64);
    if (!acc) {
        cbor_error(d, OV_VALUE_ERR_MEMORY, "Out of memory");
        return false;
    }

    while (true) {
        if (d->pos >= d->len) {
            ov_buffer_free(acc);
            cbor_error(d, OV_VALUE_ERR_UNEXPECTED_EOF,
                       "Unterminated indefinite-length CBOR string/bytes");
            return false;
        }
        uint8_t head = d->buf[d->pos++];
        if (CBOR_BREAK == head)
            break;

        uint8_t chunk_mt = head >> 5;
        uint8_t chunk_ai = head & 0x1Fu;
        if (chunk_mt != mt || chunk_ai == CBOR_AI_INDEF) {
            ov_buffer_free(acc);
            cbor_error(d, OV_VALUE_ERR_SYNTAX,
                       "Invalid chunk inside indefinite CBOR string/bytes");
            return false;
        }

        uint64_t clen = 0;
        if (!read_argument(d, chunk_ai, &clen)) {
            ov_buffer_free(acc);
            return false;
        }
        if (clen > d->len - d->pos) {
            ov_buffer_free(acc);
            cbor_error(d, OV_VALUE_ERR_UNEXPECTED_EOF,
                       "Truncated CBOR string/bytes chunk");
            return false;
        }
        if (clen > d->cfg.limits.max_string_length ||
            acc->length > d->cfg.limits.max_string_length - (size_t)clen) {
            ov_buffer_free(acc);
            cbor_error(d, OV_VALUE_ERR_LIMIT_EXCEEDED,
                       "Indefinite CBOR string/bytes exceeds max length");
            return false;
        }

        if (mt == CBOR_MT_TEXT && clen > 0 &&
            !ov_utf8_validate_sequence(d->buf + d->pos, clen)) {
            ov_buffer_free(acc);
            cbor_error(d, OV_VALUE_ERR_UTF8,
                       "Invalid UTF-8 in CBOR text chunk");
            return false;
        }

        if (clen > 0 &&
            !ov_buffer_push(acc, (void *)(d->buf + d->pos), (size_t)clen)) {
            ov_buffer_free(acc);
            cbor_error(d, OV_VALUE_ERR_MEMORY, "Out of memory");
            return false;
        }
        d->pos += (size_t)clen;
    }

    uint8_t *copy = NULL;
    if (acc->length > 0) {
        copy = malloc(acc->length);
        if (!copy) {
            ov_buffer_free(acc);
            cbor_error(d, OV_VALUE_ERR_MEMORY, "Out of memory");
            return false;
        }
        memcpy(copy, acc->start, acc->length);
    }
    *out_ptr = copy;
    *out_len = acc->length;
    *out_owned = (NULL != copy);
    ov_buffer_free(acc);
    return true;
}

/*----------------------------------------------------------------------------*/

static ov_value *decode_array(CborDecoder *d, uint8_t ai) {

    if (!enter_depth(d))
        return NULL;

    ov_value *arr = NULL;

    if (ai == CBOR_AI_INDEF) {
        arr = ov_value_array();
        if (!arr) {
            leave_depth(d);
            cbor_error(d, OV_VALUE_ERR_MEMORY, "Out of memory");
            return NULL;
        }

        while (true) {
            if (d->pos >= d->len) {
                cbor_error(d, OV_VALUE_ERR_UNEXPECTED_EOF,
                           "Unterminated indefinite CBOR array");
                goto fail;
            }
            if (CBOR_BREAK == d->buf[d->pos]) {
                d->pos++;
                break;
            }
            ov_value *item = decode_item(d);
            if (!item)
                goto fail;
            if (!ov_value_array_push(arr, item)) {
                ov_value_free(item);
                cbor_error(d, OV_VALUE_ERR_MEMORY, "Out of memory");
                goto fail;
            }
        }
    } else {
        uint64_t count = 0;
        if (!read_argument(d, ai, &count)) {
            leave_depth(d);
            return NULL;
        }

        /* Never trust untrusted length fields for preallocation */
        if (count > d->len - d->pos) {
            leave_depth(d);
            cbor_error(d, OV_VALUE_ERR_UNEXPECTED_EOF,
                       "CBOR array count exceeds remaining input bytes");
            return NULL;
        }
        if (count > d->cfg.limits.max_nodes - d->node_count) {
            leave_depth(d);
            cbor_error(d, OV_VALUE_ERR_LIMIT_EXCEEDED,
                       "CBOR array count exceeds max node limit");
            return NULL;
        }

        size_t reserve = (count > 256) ? 256 : (size_t)count;
        arr = ov_value_array_with_capacity(reserve);
        if (!arr) {
            leave_depth(d);
            cbor_error(d, OV_VALUE_ERR_MEMORY, "Out of memory");
            return NULL;
        }

        for (uint64_t i = 0; i < count; i++) {
            ov_value *item = decode_item(d);
            if (!item)
                goto fail;
            if (!ov_value_array_push(arr, item)) {
                ov_value_free(item);
                cbor_error(d, OV_VALUE_ERR_MEMORY, "Out of memory");
                goto fail;
            }
        }
    }

    leave_depth(d);
    return arr;

fail:
    leave_depth(d);
    return ov_value_free(arr);
}

/*----------------------------------------------------------------------------*/

static ov_value *decode_map(CborDecoder *d, uint8_t ai) {

    if (!enter_depth(d))
        return NULL;

    ov_value *obj = NULL;
    bool indef = (ai == CBOR_AI_INDEF);
    uint64_t count = 0;

    if (!indef) {
        if (!read_argument(d, ai, &count)) {
            leave_depth(d);
            return NULL;
        }
        /* Each map entry requires at least 2 bytes (key + value) */
        if (count > (d->len - d->pos) / 2u) {
            leave_depth(d);
            cbor_error(d, OV_VALUE_ERR_UNEXPECTED_EOF,
                       "CBOR map count exceeds remaining input bytes");
            return NULL;
        }
        if (count > d->cfg.limits.max_nodes - d->node_count) {
            leave_depth(d);
            cbor_error(d, OV_VALUE_ERR_LIMIT_EXCEEDED,
                       "CBOR map count exceeds max node limit");
            return NULL;
        }
    }

    size_t reserve = (!indef && count <= 256) ? (size_t)count : 0;
    obj = ov_value_object_with_capacity(reserve);
    if (!obj) {
        leave_depth(d);
        cbor_error(d, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }

    uint64_t seen = 0;
    while (indef || seen < count) {
        if (d->pos >= d->len) {
            cbor_error(d, OV_VALUE_ERR_UNEXPECTED_EOF,
                       "Unterminated CBOR map");
            goto fail;
        }
        if (indef && CBOR_BREAK == d->buf[d->pos]) {
            d->pos++;
            break;
        }

        /* Decode key: UTF-8 text string (MT 3), or integer (MT 0/1) when
         * allow_int_map_keys is enabled (e.g. RFC 8152 COSE / WebAuthn) */
        uint8_t khead = d->buf[d->pos++];
        uint8_t kmt = khead >> 5;
        uint8_t kai = khead & 0x1Fu;

        const uint8_t *kptr = NULL;
        size_t klen = 0;
        bool kowned = false;
        char int_kbuf[32] = {0};

        if (kmt == CBOR_MT_TEXT) {
            if (!decode_string_bytes(d, CBOR_MT_TEXT, kai, &kptr, &klen,
                                     &kowned))
                goto fail;

            if (klen > 0 && !ov_utf8_validate_sequence(kptr, klen)) {
                if (kowned)
                    free((void *)kptr);
                cbor_error(d, OV_VALUE_ERR_UTF8,
                           "Invalid UTF-8 in CBOR map key");
                goto fail;
            }
            if (klen > 0 && memchr(kptr, 0, klen)) {
                if (kowned)
                    free((void *)kptr);
                cbor_error(d, OV_VALUE_ERR_SYNTAX,
                           "Embedded NUL byte in CBOR map key");
                goto fail;
            }
        } else if (d->cfg.options.allow_int_map_keys &&
                   (kmt == CBOR_MT_UINT || kmt == CBOR_MT_NEGINT)) {
            uint64_t kval = 0;
            if (!read_argument(d, kai, &kval))
                goto fail;
            int n = 0;
            if (kmt == CBOR_MT_UINT) {
                n = snprintf(int_kbuf, sizeof(int_kbuf), "%" PRIu64, kval);
            } else {
                if (kval > (uint64_t)INT64_MAX) {
                    cbor_error(d, OV_VALUE_ERR_SYNTAX,
                               "CBOR negative integer map key below INT64_MIN");
                    goto fail;
                }
                int64_t neg = -1 - (int64_t)kval;
                n = snprintf(int_kbuf, sizeof(int_kbuf), "%" PRId64, neg);
            }
            if (n <= 0 || (size_t)n >= sizeof(int_kbuf)) {
                cbor_error(d, OV_VALUE_ERR_SYNTAX,
                           "Failed to format CBOR integer map key");
                goto fail;
            }
            kptr = (const uint8_t *)int_kbuf;
            klen = (size_t)n;
        } else {
            cbor_error(d, OV_VALUE_ERR_SYNTAX,
                       "CBOR map keys must be UTF-8 text strings (got major "
                       "type %u)",
                       kmt);
            goto fail;
        }

        ov_value *val = decode_item(d);
        if (!val) {
            if (kowned)
                free((void *)kptr);
            goto fail;
        }

        const char *kstr = kptr ? (const char *)kptr : "";

        if (d->cfg.options.reject_duplicate_keys &&
            ov_value_object_get_len(obj, kstr, klen)) {
            cbor_error(d, OV_VALUE_ERR_DUPLICATE_KEY,
                       "Duplicate CBOR map key '%.*s'", (int)klen, kstr);
            if (kowned)
                free((void *)kptr);
            ov_value_free(val);
            goto fail;
        }

        bool set_ok = ov_value_object_set_len(obj, kstr, klen, val);
        if (kowned)
            free((void *)kptr);
        if (!set_ok) {
            ov_value_free(val);
            cbor_error(d, OV_VALUE_ERR_MEMORY, "Out of memory");
            goto fail;
        }

        seen++;
    }

    leave_depth(d);
    return obj;

fail:
    leave_depth(d);
    return ov_value_free(obj);
}

/*----------------------------------------------------------------------------*/

static ov_value *decode_item(CborDecoder *d) {

    if (!count_node(d))
        return NULL;

    uint8_t head = 0;
    if (!read_u8(d, &head))
        return NULL;

    uint8_t mt = head >> 5;
    uint8_t ai = head & 0x1Fu;

    switch (mt) {

    case CBOR_MT_UINT: {
        uint64_t val = 0;
        if (!read_argument(d, ai, &val))
            return NULL;
        /* Above INT64_MAX it has no exact representation: refused, not
         * rounded to a double (as below INT64_MIN) */
        if (val <= (uint64_t)INT64_MAX)
            return ov_value_int((int64_t)val);
        cbor_error(d, OV_VALUE_ERR_SYNTAX,
                   "CBOR unsigned integer above INT64_MAX");
        return NULL;
    }

    case CBOR_MT_NEGINT: {
        uint64_t val = 0;
        if (!read_argument(d, ai, &val))
            return NULL;
        /* Value is -1 - val. Below INT64_MIN it has no exact
         * representation: refused (as ov_cbor does), not rounded to a
         * double */
        if (val <= (uint64_t)INT64_MAX)
            return ov_value_int(-1 - (int64_t)val);
        cbor_error(d, OV_VALUE_ERR_SYNTAX,
                   "CBOR negative integer below INT64_MIN");
        return NULL;
    }

    case CBOR_MT_BYTES: {
        const uint8_t *ptr = NULL;
        size_t len = 0;
        bool owned = false;
        if (!decode_string_bytes(d, CBOR_MT_BYTES, ai, &ptr, &len, &owned))
            return NULL;
        ov_value *v = ov_value_bytes(ptr, len);
        if (owned)
            free((void *)ptr);
        if (!v)
            cbor_error(d, OV_VALUE_ERR_MEMORY, "Out of memory");
        return v;
    }

    case CBOR_MT_TEXT: {
        const uint8_t *ptr = NULL;
        size_t len = 0;
        bool owned = false;
        if (!decode_string_bytes(d, CBOR_MT_TEXT, ai, &ptr, &len, &owned))
            return NULL;
        if (len > 0 && !ov_utf8_validate_sequence(ptr, len)) {
            if (owned)
                free((void *)ptr);
            cbor_error(d, OV_VALUE_ERR_UTF8, "Invalid UTF-8 in CBOR text");
            return NULL;
        }
        /* As in map keys and in JSON: whoever reads the string as a C
         * string would get the part before the NUL only. */
        if (len > 0 && memchr(ptr, 0, len)) {
            if (owned)
                free((void *)ptr);
            cbor_error(d, OV_VALUE_ERR_SYNTAX,
                       "Embedded NUL byte in CBOR text");
            return NULL;
        }
        ov_value *v = ov_value_string_len(ptr ? (const char *)ptr : "", len);
        if (owned)
            free((void *)ptr);
        if (!v)
            cbor_error(d, OV_VALUE_ERR_MEMORY, "Out of memory");
        return v;
    }

    case CBOR_MT_ARRAY:
        return decode_array(d, ai);

    case CBOR_MT_MAP:
        return decode_map(d, ai);

    case CBOR_MT_TAG: {
        uint64_t tag = 0;
        if (!read_argument(d, ai, &tag))
            return NULL;
        if (!tag_is_transparent(tag)) {
            cbor_error(d, OV_VALUE_ERR_UNSUPPORTED_TAG,
                       "CBOR tag %" PRIu64 " is not supported", tag);
            return NULL;
        }
        if (!enter_depth(d))
            return NULL;
        ov_value *inner = decode_item(d);
        leave_depth(d);
        if (inner && !tag_content_matches(tag, inner)) {
            cbor_error(d, OV_VALUE_ERR_SYNTAX,
                       "CBOR tag %" PRIu64 " around content of a wrong type",
                       tag);
            return ov_value_free(inner);
        }
        return inner;
    }

    case CBOR_MT_SIMPLE: {
        switch (ai) {
        case CBOR_SIMPLE_FALSE:
            return ov_value_false();
        case CBOR_SIMPLE_TRUE:
            return ov_value_true();
        case CBOR_SIMPLE_NULL:
            return ov_value_null();
        case CBOR_SIMPLE_UNDEF:
            /* "undefined" is not null, and ov_value has nothing for it:
             * refused, it became null. */
            cbor_error(d, OV_VALUE_ERR_SYNTAX,
                       "CBOR undefined is not supported");
            return NULL;
        case CBOR_AI_UINT8: {
            uint8_t simple = 0;
            if (!read_u8(d, &simple))
                return NULL;
            if (simple < 32u) {
                cbor_error(d, OV_VALUE_ERR_SYNTAX,
                           "Invalid 1-byte CBOR simple value (%u < 32)",
                           simple);
                return NULL;
            }
            /* A simple value is no number: refused, it became the
             * integer of its number. */
            cbor_error(d, OV_VALUE_ERR_SYNTAX,
                       "Unassigned CBOR simple value %u is not supported",
                       simple);
            return NULL;
        }
        case CBOR_AI_UINT16: {
            uint16_t h = 0;
            if (!read_u16_be(d, &h))
                return NULL;
            return ov_value_double(decode_float16(h));
        }
        case CBOR_AI_UINT32: {
            uint32_t bits = 0;
            if (!read_u32_be(d, &bits))
                return NULL;
            float f = 0.0f;
            memcpy(&f, &bits, sizeof(f));
            return ov_value_double((double)f);
        }
        case CBOR_AI_UINT64: {
            uint64_t bits = 0;
            if (!read_u64_be(d, &bits))
                return NULL;
            double dv = 0.0;
            memcpy(&dv, &bits, sizeof(dv));
            return ov_value_double(dv);
        }
        case CBOR_AI_INDEF:
            cbor_error(d, OV_VALUE_ERR_SYNTAX,
                       "Unexpected CBOR break code (0xFF)");
            return NULL;
        default:
            /* Unassigned simple values 0..19 are no numbers either */
            if (ai < 20u) {
                cbor_error(d, OV_VALUE_ERR_SYNTAX,
                           "Unassigned CBOR simple value %u is not supported",
                           ai);
                return NULL;
            }
            cbor_error(d, OV_VALUE_ERR_SYNTAX,
                       "Invalid CBOR simple/float additional info (%u)", ai);
            return NULL;
        }
    }

    default:
        cbor_error(d, OV_VALUE_ERR_SYNTAX, "Invalid CBOR major type");
        return NULL;
    }
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ENCODER (SHORTEST-FORM RFC 8949, ZERO-MALLOC OR DYNAMIC BUFFER)
 *
 *      ------------------------------------------------------------------------
 */

typedef struct CborOut {

    ov_buffer *dyn; /* non-NULL for dynamic allocation mode */

    uint8_t *fixed; /* non-NULL for fixed caller buffer mode */
    size_t cap;
    size_t len;

} CborOut;

static bool out_write(CborOut *o, const void *data, size_t n) {

    if (0 == n)
        return true;

    if (o->dyn)
        return ov_buffer_push(o->dyn, (void *)data, n);

    if (n > o->cap - o->len)
        return false;

    memcpy(o->fixed + o->len, data, n);
    o->len += n;
    return true;
}

static bool out_byte(CborOut *o, uint8_t b) { return out_write(o, &b, 1); }

static bool write_head(CborOut *o, uint8_t mt, uint64_t val) {

    uint8_t prefix = (uint8_t)(mt << 5);

    if (val < 24u) {
        return out_byte(o, (uint8_t)(prefix | (uint8_t)val));
    }
    if (val <= 0xFFu) {
        uint8_t b[2] = {(uint8_t)(prefix | CBOR_AI_UINT8), (uint8_t)val};
        return out_write(o, b, 2);
    }
    if (val <= 0xFFFFu) {
        uint8_t b[3] = {(uint8_t)(prefix | CBOR_AI_UINT16),
                        (uint8_t)(val >> 8), (uint8_t)val};
        return out_write(o, b, 3);
    }
    if (val <= 0xFFFFFFFFu) {
        uint8_t b[5] = {(uint8_t)(prefix | CBOR_AI_UINT32),
                        (uint8_t)(val >> 24), (uint8_t)(val >> 16),
                        (uint8_t)(val >> 8), (uint8_t)val};
        return out_write(o, b, 5);
    }
    uint8_t b[9] = {(uint8_t)(prefix | CBOR_AI_UINT64),
                    (uint8_t)(val >> 56), (uint8_t)(val >> 48),
                    (uint8_t)(val >> 40), (uint8_t)(val >> 32),
                    (uint8_t)(val >> 24), (uint8_t)(val >> 16),
                    (uint8_t)(val >> 8),  (uint8_t)val};
    return out_write(o, b, 9);
}

static bool write_text(CborOut *o, const char *text, size_t len) {

    char *copy = NULL;
    size_t size = 0;

    bool ok = ov_value_text_to_write(text, len, &copy, &size) &&
              write_head(o, CBOR_MT_TEXT, size) &&
              out_write(o, copy ? copy : text, size);

    free(copy);
    return ok;
}

static bool encode_cbor_node(const ov_value *v, CborOut *o, size_t depth) {

    if (!ov_value_cast(v) || depth > CBOR_ENCODE_MAX_DEPTH)
        return false;

    switch (v->type) {

    case OV_VALUE_NULL:
        return out_byte(o, (uint8_t)((CBOR_MT_SIMPLE << 5) | CBOR_SIMPLE_NULL));

    case OV_VALUE_BOOL:
        return out_byte(o, (uint8_t)((CBOR_MT_SIMPLE << 5) |
                                     (v->as.boolean ? CBOR_SIMPLE_TRUE
                                                    : CBOR_SIMPLE_FALSE)));

    case OV_VALUE_INT:
        if (v->as.i64 >= 0) {
            return write_head(o, CBOR_MT_UINT, (uint64_t)v->as.i64);
        } else {
            /* CBOR negative integer encodes (-1 - n) without UB on INT64_MIN */
            uint64_t n = (uint64_t)(-(v->as.i64 + 1));
            return write_head(o, CBOR_MT_NEGINT, n);
        }

    case OV_VALUE_DOUBLE: {
        uint64_t bits = 0;
        memcpy(&bits, &v->as.f64, sizeof(bits));
        uint8_t b[9] = {(uint8_t)((CBOR_MT_SIMPLE << 5) | CBOR_AI_UINT64),
                        (uint8_t)(bits >> 56), (uint8_t)(bits >> 48),
                        (uint8_t)(bits >> 40), (uint8_t)(bits >> 32),
                        (uint8_t)(bits >> 24), (uint8_t)(bits >> 16),
                        (uint8_t)(bits >> 8),  (uint8_t)bits};
        return out_write(o, b, 9);
    }

    case OV_VALUE_BYTES:
        return write_head(o, CBOR_MT_BYTES, v->size) &&
               out_write(o, v->as.heap.data, v->size);

    case OV_VALUE_STRING:
        return write_text(o, ov_value_get_string(v), v->size);

    case OV_VALUE_ARRAY:
        if (!write_head(o, CBOR_MT_ARRAY, v->size))
            return false;
        for (uint32_t i = 0; i < v->size; i++) {
            if (!encode_cbor_node(v->as.arr.items[i], o, depth + 1))
                return false;
        }
        return true;

    case OV_VALUE_OBJECT:
        if (!ov_value_keys_differ(v) || !write_head(o, CBOR_MT_MAP, v->size))
            return false;
        for (uint32_t i = 0; i < v->size; i++) {
            const OvValueEntry *e = &v->as.obj.entries[i];
            if (!write_text(o, e->key, e->key_len) ||
                !encode_cbor_node(e->val, o, depth + 1))
                return false;
        }
        return true;

    default:
        return false;
    }
}

/*
 *      ------------------------------------------------------------------------
 *
 *      PUBLIC CBOR API
 *
 *      ------------------------------------------------------------------------
 */

ov_value *ov_value_cbor_parse(const uint8_t *buffer, size_t size,
                              ov_value_config config, size_t *consumed,
                              ov_value_error *err) {

    if (consumed)
        *consumed = 0;
    if (err)
        memset(err, 0, sizeof(ov_value_error));

    if (!buffer || 0 == size) {
        if (err) {
            err->code = OV_VALUE_ERR_INVALID_ARG;
            err->line = 1;
            err->column = 1;
            snprintf(err->message, sizeof(err->message),
                     "Empty or NULL CBOR input buffer");
        }
        return NULL;
    }

    ov_value_config cfg = ov_value_normalize_config(config);
    if (size > cfg.limits.max_input_size) {
        if (err) {
            err->code = OV_VALUE_ERR_LIMIT_EXCEEDED;
            err->line = 1;
            err->column = 1;
            snprintf(err->message, sizeof(err->message),
                     "CBOR input size (%zu) exceeds limit (%zu)", size,
                     cfg.limits.max_input_size);
        }
        return NULL;
    }

    CborDecoder d = {
        .buf = buffer,
        .len = size,
        .pos = 0,
        .cfg = cfg,
        .err = err,
        .failed = false,
        .depth = 0,
        .node_count = 0,
    };

    ov_value *v = decode_item(&d);
    if (!v) {
        /* No value and no error: a scalar could not be allocated. Changes
         * nothing if an error is set. */
        cbor_error(&d, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }

    if (!consumed && d.pos < d.len) {
        cbor_error(&d, OV_VALUE_ERR_SYNTAX,
                   "Unexpected trailing bytes (%zu) after CBOR item",
                   d.len - d.pos);
        return ov_value_free(v);
    }

    if (consumed)
        *consumed = d.pos;

    return v;
}

ov_value *ov_value_cbor_decode(const uint8_t *buffer, size_t size) {
    return ov_value_cbor_parse(buffer, size, ov_value_config_default(), NULL,
                               NULL);
}

ov_value *ov_value_cbor_read_file(const char *path, ov_value_config config,
                                  ov_value_error *err) {

    if (err)
        memset(err, 0, sizeof(ov_value_error));

    if (!path || 0 == path[0]) {
        if (err) {
            err->code = OV_VALUE_ERR_INVALID_ARG;
            snprintf(err->message, sizeof(err->message), "Invalid file path");
        }
        return NULL;
    }

    ov_value_config cfg = ov_value_normalize_config(config);
    uint8_t *raw = NULL;
    size_t raw_size = 0;
    if (OV_FILE_SUCCESS !=
            ov_file_read_max(path, &raw, &raw_size, cfg.limits.max_input_size) ||
        !raw) {
        free(raw);
        if (err) {
            err->code = OV_VALUE_ERR_IO;
            snprintf(err->message, sizeof(err->message),
                     "Failed to read CBOR file '%s'", path);
        }
        return NULL;
    }

    ov_value *v = ov_value_cbor_parse(raw, raw_size, config, NULL, err);
    free(raw);
    return v;
}

bool ov_value_cbor_encode(const ov_value *value, uint8_t **out_buf,
                          size_t *out_len) {

    if (!ov_value_cast(value) || !out_buf || !out_len)
        return false;

    *out_buf = NULL;
    *out_len = 0;

    ov_buffer *buf = ov_buffer_create(128);
    if (!buf)
        return false;

    CborOut o = {.dyn = buf};
    if (!encode_cbor_node(value, &o, 0)) {
        ov_buffer_free(buf);
        return false;
    }

    uint8_t *res = malloc(buf->length > 0 ? buf->length : 1u);
    if (!res) {
        ov_buffer_free(buf);
        return false;
    }
    if (buf->length > 0)
        memcpy(res, buf->start, buf->length);

    *out_buf = res;
    *out_len = buf->length;
    ov_buffer_free(buf);
    return true;
}

bool ov_value_cbor_encode_to_buffer(const ov_value *value, uint8_t *buffer,
                                    size_t capacity, size_t *out_len) {

    if (!ov_value_cast(value) || !buffer || 0 == capacity || !out_len)
        return false;

    *out_len = 0;

    CborOut o = {.fixed = buffer, .cap = capacity, .len = 0};
    if (!encode_cbor_node(value, &o, 0))
        return false;

    *out_len = o.len;
    return true;
}

bool ov_value_cbor_write_file(const char *path, const ov_value *value) {

    if (!path || 0 == path[0] || !ov_value_cast(value))
        return false;

    uint8_t *raw = NULL;
    size_t raw_len = 0;
    if (!ov_value_cbor_encode(value, &raw, &raw_len))
        return false;

    ov_file_handle_state state = ov_file_write_atomic(path, raw, raw_len);
    free(raw);
    return OV_FILE_SUCCESS == state;
}
