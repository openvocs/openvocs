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
        @file           ov_value_io_json_buffer.h
        @author         Markus Töpfer

        @date           2026-12-09

        Streaming JSON IO buffer producing ov_value instances per socket.

        ------------------------------------------------------------------------
*/
#ifndef ov_value_io_json_buffer_h
#define ov_value_io_json_buffer_h

#include "ov_value.h"
#include <inttypes.h>
#include <ov_base/ov_memory_pointer.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*----------------------------------------------------------------------------*/

/** Opaque per-socket streaming JSON IO buffer producing ov_value instances. */
typedef struct ov_value_io_json_buffer ov_value_io_json_buffer;

/*----------------------------------------------------------------------------*/

/** Default per-connection incomplete JSON buffer limit (64 MiB). */
#define OV_VALUE_IO_JSON_BUFFER_DEFAULT_MAX_BYTES (64 * 1024 * 1024)

/** Configuration for ov_value_io_json_buffer_create(). */
typedef struct ov_value_io_json_buffer_config {

    bool debug;        /**< Enable verbose debug logging on parse failures. */
    bool objects_only; /**< Accept only top-level JSON objects (`{...}`). */

    /**
     * Maximum bytes buffered for an incomplete value per connection.
     * Exceeding this limit triggers failure and drops the buffer.
     * 0 uses OV_VALUE_IO_JSON_BUFFER_DEFAULT_MAX_BYTES.
     */
    size_t max_bytes;

    /** Delivery callbacks invoked on parsed values or framing/parse errors. */
    struct {

        void *userdata; /**< Opaque pointer passed to callbacks. */
        /** Invoked with each complete parsed ov_value (transfers ownership). */
        void (*success)(void *userdata, int socket, ov_value *value);
        /** Invoked when a socket stream hits invalid JSON or exceeds max_bytes. */
        void (*failure)(void *userdata, int socket);

    } callback; /**< Delivery callbacks. */

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
} ov_value_io_json_buffer_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a per-socket streaming JSON IO buffer. */
ov_value_io_json_buffer *ov_value_io_json_buffer_create(ov_value_io_json_buffer_config config);
/** Free a streaming JSON IO buffer and all buffered per-socket state. */
ov_value_io_json_buffer *ov_value_io_json_buffer_free(ov_value_io_json_buffer *self);
/** Cast an untyped pointer to ov_value_io_json_buffer if magic bytes match. */
ov_value_io_json_buffer *ov_value_io_json_buffer_cast(const void *self);

/*----------------------------------------------------------------------------*/

/**
    Push incoming bytes for a socket into the streaming JSON buffer.

    Complete JSON values are parsed into ov_value and delivered via
    config.callback.success. Invalid JSON or exceeding max_bytes clears the
    socket buffer, invokes config.callback.failure (if set), and returns false.
*/
bool ov_value_io_json_buffer_push(ov_value_io_json_buffer *self, int socket,
                             const ov_memory_pointer content);

/*----------------------------------------------------------------------------*/

/**
    Drop all buffered content for a socket (e.g. on socket close).
*/
bool ov_value_io_json_buffer_drop(ov_value_io_json_buffer *self, int socket);

/*----------------------------------------------------------------------------*/

/** Result of framing a JSON value from a byte slice. */
typedef enum ov_value_json_frame_status {
    OV_VALUE_JSON_FRAME_INCOMPLETE = 0, /**< More bytes needed to finish value. */
    OV_VALUE_JSON_FRAME_COMPLETE = 1,   /**< Complete JSON value framed. */
    OV_VALUE_JSON_FRAME_INVALID = -1    /**< Malformed JSON framing encountered. */
} ov_value_json_frame_status;

/**
    Frame a single JSON value at the start of `data` (after leading whitespace
    has been skipped). On COMPLETE, writes the byte length of the first value
    into `*out_end`.

    Scans data from its start on each call. For a value which arrives in
    pieces use ov_value_json_frame_resume, rescanning the whole value for
    each piece costs quadratic time.

    Nesting deeper than OV_VALUE_DEFAULT_MAX_DEPTH (128) is INVALID, even
    if a parser config allows more (up to OV_VALUE_MAX_DEPTH_LIMIT). This
    matches ov_value_json_stream, which parses with the default depth.
*/
ov_value_json_frame_status ov_value_json_frame(const uint8_t *data, size_t len,
                                               bool objects_only,
                                               size_t *out_end);

/*----------------------------------------------------------------------------*/

/**
    Scan state of a value which is not complete yet. Zero initialized
    ({0}) for a new value.
*/
typedef struct ov_value_json_framer {

    size_t pos;     /**< Bytes of the current value already scanned. */
    size_t depth;   /**< Current container nesting depth (`{` / `[`). */
    bool in_string; /**< True while scanning inside a quoted JSON string. */
    bool escape;    /**< True when the previous byte inside a string was `\`. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[2];

} ov_value_json_framer;
/* The layout is frozen within version 4; reserved[] is for later versions. */

/**
    As ov_value_json_frame, but continues where the last call with the same
    state stopped. data must start at the same value start each time, the
    bytes scanned already unchanged, with more bytes appended. Each byte is
    scanned once.

    The state is reset on COMPLETE and INVALID, ready for the next value.
*/
ov_value_json_frame_status
ov_value_json_frame_resume(ov_value_json_framer *state, const uint8_t *data,
                           size_t len, bool objects_only, size_t *out_end);

/*----------------------------------------------------------------------------*/

/**
    Opaque single-stream incremental JSON buffer.

    Buffers incoming bytes up to `max_bytes`, incrementally frames JSON values
    with O(1) amortized work per byte, parses complete values into `ov_value *`,
    and delivers them via callback. Re-entrant `ov_value_json_stream_free()`
    from inside a delivery callback is supported safely.
*/
typedef struct ov_value_json_stream ov_value_json_stream;

/**
    Top-level JSON value kinds accepted by `ov_value_json_stream`.
*/
typedef enum ov_value_json_stream_mode {

    OV_VALUE_JSON_STREAM_ANY = 0,       /**< Any valid JSON value */
    OV_VALUE_JSON_STREAM_OBJECTS = 1,   /**< JSON objects (`{...}`) only */
    OV_VALUE_JSON_STREAM_CONTAINERS = 2 /**< JSON objects (`{...}`) or arrays (`[...]`) */

} ov_value_json_stream_mode;

/**
    Result status of `ov_value_json_stream_push()`.
*/
typedef enum ov_value_json_stream_status {

    OV_VALUE_JSON_STREAM_OK = 0,        /**< Input accepted; complete values delivered */
    OV_VALUE_JSON_STREAM_STOPPED = 1,   /**< Delivery callback returned false or freed stream */
    OV_VALUE_JSON_STREAM_OVERFLOW = -1, /**< Buffered bytes exceeded max_bytes */
    OV_VALUE_JSON_STREAM_INVALID = -2,  /**< Invalid JSON framing or syntax */
    OV_VALUE_JSON_STREAM_ERROR = -3     /**< Invalid arguments or allocation failure */

} ov_value_json_stream_status;

/**
    Configuration for `ov_value_json_stream_create()`.
*/
typedef struct ov_value_json_stream_config {

    size_t max_bytes;               /**< Max buffered bytes (0 uses default 64 MiB), a value may have max_bytes/8 nodes (at least OV_VALUE_DEFAULT_MAX_NODES) */
    ov_value_json_stream_mode mode; /**< Allowed top-level JSON value kinds */
    bool wipe_on_clear;             /**< Scrub buffered bytes with explicit_bzero */

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
} ov_value_json_stream_config;

/**
    Callback invoked by `ov_value_json_stream_push()` for each complete JSON
    value. Ownership of `value` transfers to the callback.

    Return `true` to keep parsing buffered bytes, or `false` to stop
    immediately and reset the stream.
*/
typedef bool (*ov_value_json_stream_cb)(void *userdata, ov_value *value);

/**
    Create a single-stream incremental JSON buffer.
*/
ov_value_json_stream *
ov_value_json_stream_create(ov_value_json_stream_config config);

/**
    Free a single-stream incremental JSON buffer. Safe to call re-entrantly
    from inside an `ov_value_json_stream_cb` callback.
*/
ov_value_json_stream *ov_value_json_stream_free(ov_value_json_stream *self);

/**
    Reset buffered bytes and framer state (wiping buffered bytes when
    `wipe_on_clear` is enabled).
*/
void ov_value_json_stream_reset(ov_value_json_stream *self);

/**
    Return the number of currently buffered (unconsumed) bytes.
*/
size_t ov_value_json_stream_pending(const ov_value_json_stream *self);

/**
    Return the internal incremental framer state (read-only).
*/
const ov_value_json_framer *
ov_value_json_stream_framer(const ov_value_json_stream *self);

/**
    Push incoming bytes into the JSON stream and invoke `on_value` for each
    complete parsed JSON value.
*/
ov_value_json_stream_status
ov_value_json_stream_push(ov_value_json_stream *self, const uint8_t *data,
                          size_t len, ov_value_json_stream_cb on_value,
                          void *userdata);

#ifdef __cplusplus
}
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_value_io_json_buffer_h */
