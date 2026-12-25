/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

        Licensed under the Apache License, Version 2.0 (the "License");
        you may not use this file except in compliance with the License.
        You may obtain a copy of the License at

                sip://www.apache.org/licenses/LICENSE-2.0

        Unless required by applicable law or agreed to in writing, software
        distributed under the License is distributed on an "AS IS" BASIS,
        WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
        See the License for the specific language governing permissions and
        limitations under the License.

        This file is part of the openvocs project. sips://openvocs.org

        ------------------------------------------------------------------------
*//**
        @file           ov_sip_pointer.h
        @author         Töpfer, Markus

        @date           2026-06-30


        ------------------------------------------------------------------------
*/
#ifndef ov_sip_pointer_h
#define ov_sip_pointer_h

#include <inttypes.h>
#include <stdlib.h>

#include <ov_base/ov_buffer.h>
#include <ov_base/ov_config_keys.h>
#include <ov_value/ov_value.h>
#include <ov_base/ov_memory_pointer.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#define OV_SIP_CONTENT_LENGTH "Content-Length" /**< SIP Content-Length header name. */
#define OV_SIP_CONTENT_LENGTH_COMPACT "l"      /**< Compact SIP Content-Length header name. */
#define OV_SIP_CONTENT_TYPE "Content-Type"     /**< SIP Content-Type header name. */
#define OV_SIP_DATE "Date"                     /**< SIP Date header name. */

/*----------------------------------------------------------------------------*/

/** Result state returned by SIP message parsing functions. */
typedef enum {

    OV_SIP_PARSER_ABSENT = -3,  /**< Not present, e.g. when searching a key. */
    OV_SIP_PARSER_OOB = -2,     /**< Out of bounds, e.g. for an array. */
    OV_SIP_PARSER_ERROR = -1,   /**< Processing error or grammar mismatch. */
    OV_SIP_PARSER_PROGRESS = 0, /**< Still matching, need more input data. */
    OV_SIP_PARSER_SUCCESS = 1   /**< Content matched completely. */

} ov_sip_parser_state;

/*----------------------------------------------------------------------------*/

/** Limits and sizing configuration for an ov_sip_message buffer and parser. */
typedef struct ov_sip_message_config {

    /** Header parsing limits. */
    struct {

        size_t capacity;              /**< Maximum number of headers supported. */
        size_t max_bytes_method_name; /**< Maximum byte length of a method name. */
        size_t max_bytes_line;        /**< Maximum byte length of a header line. */

    } header; /**< Header parsing limits. */

    /** Message buffer sizing limits. */
    struct {

        size_t default_size; /**< Initial buffer allocation size in bytes. */

        /**
         *  Max bytes of a whole message (startline, header and body).
         *  A message which is not complete within max_size bytes, or
         *  which announces a body beyond it, is an OV_SIP_PARSER_ERROR
         *  instead of an endless OV_SIP_PARSER_PROGRESS.
         *  0 == default (1 MB).
         */
        size_t max_size;

    } buffer; /**< Message buffer sizing limits. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_sip_message_config;

/*----------------------------------------------------------------------------*/

/** SIP protocol version (major.minor). The layout of this type and of the
 * three below (ov_sip_status, ov_sip_request, ov_sip_header) is frozen. */
typedef struct {

    uint8_t major; /**< Major SIP version number. */
    uint8_t minor; /**< Minor SIP version number. */

} ov_sip_version;

/*----------------------------------------------------------------------------*/

/** SIP response status line fields. */
typedef struct {

    uint32_t code; /**< Numeric SIP response status code. */

    ov_memory_pointer phrase; /**< Reason phrase pointer into message buffer. */

} ov_sip_status;

/*----------------------------------------------------------------------------*/

/** SIP request start-line fields. */
typedef struct {

    ov_memory_pointer method; /**< SIP method token pointer into message buffer. */
    ov_memory_pointer uri;    /**< Request-URI pointer into message buffer. */

} ov_sip_request;

/*----------------------------------------------------------------------------*/

/** Name/value pointer pair for a single SIP header field. */
typedef struct {

    ov_memory_pointer name;  /**< Header field name pointer into message buffer. */
    ov_memory_pointer value; /**< Header field value pointer into message buffer. */

} ov_sip_header;

/*----------------------------------------------------------------------------*/

/** Parsed or constructed SIP message backed by a contiguous byte buffer.
 * Allocated by the library only (never on a stack nor copied elsewhere): reserved is
 * where later versions have their members, header stays where it is. */
typedef struct {

    uint16_t magic_byte;          /**< Magic byte identifying an ov_sip_message instance. */
    ov_sip_message_config config; /**< Active header and buffer configuration. */

    ov_buffer *buffer; /**< Backing byte buffer holding the serialized SIP message. */

    ov_sip_version version; /**< SIP version parsed from or written to the start line. */
    /** Request start-line fields (set if message is a request; otherwise status is set). */
    ov_sip_request request;
    /** Status start-line fields (set if message is a response; otherwise request is set). */
    ov_sip_status status;

    ov_memory_pointer body; /**< Message body slice within buffer. */

    /** Entries of header which were allocated, at least config.header.capacity
     * (a message of the cache may have more): config.header.capacity is the
     * limit of the parser, not this. */
    size_t header_allocated;

    /** For later versions, 0. */
    uint64_t reserved[8];

    /** Array of header field pointers in order of reception. */
    ov_sip_header header[];

} ov_sip_message;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Allocate a new SIP message with the given configuration. */
ov_sip_message *ov_sip_message_create(ov_sip_message_config config);
/** Clear parsed fields and reset the backing buffer of a SIP message. */
bool ov_sip_message_clear(ov_sip_message *message);
/** Free a SIP message (returning it to cache if caching is enabled). */
void *ov_sip_message_free(void *message);
/** Free a SIP message immediately without returning it to the cache. */
void *ov_sip_message_free_uncached(void *message);
/** Safely cast an opaque pointer to ov_sip_message. */
ov_sip_message *ov_sip_message_cast(void *message);

/*----------------------------------------------------------------------------*/

/** Enable internal pooling/caching of ov_sip_message objects up to capacity. */
void ov_sip_enable_caching(size_t capacity);
/**
    Set default parameter, if config parameter is 0
*/
ov_sip_message_config
ov_sip_message_config_init(ov_sip_message_config config);

/*
 *      ------------------------------------------------------------------------
 *
 *      DE / ENCODING
 *
 *      ------------------------------------------------------------------------
 */

/*----------------------------------------------------------------------------*/

/**
    This function will parse the state out of its own buffer.

    @param message  sip message with msg->buffer to parse
    @param next     pointer to next byte within own buffer

    @note This function will only parse the length specific characteristics,
    independent of message type (request/state) or any type related specifics.
    The purpose of this parsing is the check for length compliance and length
    estimation, as long as the buffer content is in line with the sip grammar.
*/
ov_sip_parser_state ov_sip_parse_message(ov_sip_message *message, 
        uint8_t **next);

/**
    Parse a message out of some foreign buffer, the message is a copy.

    On OV_SIP_PARSER_SUCCESS *out is the message and *next points behind
    the message within start (always > start).
    In any other case *out is NULL and *next is start.

    The body length is taken from Content-Length (or its compact form l),
    which MUST be digits only. A message of more than the max message size
    (see ov_sip_message_config.buffer.max_size) is an error.
*/
ov_sip_parser_state ov_sip_parse_message_buffer(
        const uint8_t *start,
        size_t len,
        uint8_t **next,
        ov_sip_message **out);

/**
    Same as ov_sip_parse_message_buffer, with a config instead of the
    default config.
*/
ov_sip_parser_state ov_sip_parse_message_buffer_config(
        const uint8_t *start,
        size_t len,
        ov_sip_message_config config,
        uint8_t **next,
        ov_sip_message **out);

/**
    Pop a message out of the buffer at *input.

    OV_SIP_PARSER_SUCCESS   the returned message owns the buffer of *input,
                            *input is a new buffer with the bytes behind
                            the message, or NULL if there are none.

    OV_SIP_PARSER_PROGRESS  returns NULL, *input is unchanged
    OV_SIP_PARSER_ERROR     returns NULL, *input is unchanged and still
                            owned by the caller
*/
ov_sip_message *ov_sip_message_pop(ov_buffer **input,
                                     const ov_sip_message_config *config,
                                     ov_sip_parser_state *state);

/*----------------------------------------------------------------------------*/

/**
    Get some header line, out of some header array.

    @param array    some array of ov_http_header pointers
    @param size     size of the array
    @param index    start of search
    @param name     (mandatory) field name to search

    @returns first occurance of the name after index within the array
    will forward index to the the returned header if found
*/
const ov_sip_header *ov_sip_header_get_next(const ov_sip_header *array,
                                              size_t size, size_t *index,
                                              const char *name);

/** Find a unique header matching name in array; returns NULL if absent or duplicated. */
const ov_sip_header *ov_sip_header_get_unique(const ov_sip_header *array,
                                                size_t size, const char *name);

/** Find the first header matching name in array. */
const ov_sip_header *ov_sip_header_get(const ov_sip_header *array,
                                         size_t size, const char *name);

/** Ensure the message buffer has at least capacity free bytes available for
 * appending. If the buffer moves, what was parsed (request, phrase, body,
 * headers) is reset: the message is to be parsed again. */
bool ov_sip_message_ensure_open_capacity(ov_sip_message *msg,
                                          size_t capacity);

/** Move trailing bytes starting at next from source into a newly allocated message at *dest. */
bool ov_sip_message_shift_trailing_bytes(ov_sip_message *source,
                                          uint8_t *next,
                                          ov_sip_message **dest);

/** Create a SIP request message with the given config, version, method, and request URI. */
ov_sip_message *ov_sip_create_request(ov_sip_message_config config,
                                               ov_sip_version version,
                                               const char *method,
                                               const char *uri);

/** Create a SIP response message with the given config, version, status code, and reason phrase. */
ov_sip_message *ov_sip_create_status(ov_sip_message_config config,
                                              ov_sip_version version,
                                              uint16_t code,
                                              const char *phrase);

/** Append a header line "key: val\r\n" to the message buffer. */
bool ov_sip_message_add_header(ov_sip_message *msg, const char *key,
                                       const char *val);

/** Append a header line with a memory-pointer value to the message buffer. */
bool ov_sip_message_add_ptr_header(ov_sip_message *msg, const char *key,
                                       const ov_memory_pointer *val);

/** Append a copy of an existing ov_sip_header to the message buffer. */
bool ov_sip_message_add_header_copy(ov_sip_message *msg, const ov_sip_header *header);

/** Terminate the SIP header section by appending the blank CRLF separator line. */
bool ov_sip_message_close_header(ov_sip_message *msg);

/** Append a binary body and update Content-Length on the message. */
bool ov_sip_message_add_body(ov_sip_message *msg, ov_memory_pointer body);
/** Append a NUL-terminated string body and update Content-Length on the message. */
bool ov_sip_message_add_body_string(ov_sip_message *msg, const char *body);

/** Return true if msg is a SIP request with the given method name (exact,
    methods are case-sensitive, RFC 3261 7.1). */
bool ov_sip_is_request(const ov_sip_message *msg, const char *method);

/** Append a Content-Type header with MIME type and optional charset parameter. */
bool ov_sip_message_add_content_type(ov_sip_message *msg, const char *mime,
                                      const char *charset);

/*----------------------------------------------------------------------------*/

/** Create a SIP 2.0 REGISTER request for uri. */
ov_sip_message *ov_sip_message_register(const char *uri);
/** Create a SIP 2.0 OPTIONS request for uri. */
ov_sip_message *ov_sip_message_options(const char *uri);
/** Create a SIP 2.0 BYE request for uri. */
ov_sip_message *ov_sip_message_bye(const char *uri);
/** Create a SIP 2.0 INVITE request for uri. */
ov_sip_message *ov_sip_message_invite(const char *uri);
/** Create a SIP 2.0 ACK request for uri. */
ov_sip_message *ov_sip_message_ack(const char *uri);
/** Create a SIP 2.0 CANCEL request for uri. */
ov_sip_message *ov_sip_message_cancel(const char *uri);

/** Create a SIP 2.0 response message with status code and reason phrase. */
ov_sip_message *ov_sip_message_response(uint64_t code, const char *phrase);

/** Deep-copy a SIP message (start line, headers, and body). */
ov_sip_message *ov_sip_message_copy(const ov_sip_message *in);

/** Copy the start line and headers of a SIP message without its body. */
ov_sip_message *ov_sip_message_copy_header(const ov_sip_message *in);

/** Construct a SIP ACK request corresponding to message in with the given Via header value. */
ov_sip_message *ov_sip_message_ack_from_msg(
    const ov_sip_message *in,
    const char *via);



#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_sip_pointer_h */
