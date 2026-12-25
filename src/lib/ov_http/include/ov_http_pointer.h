/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_http_pointer.h
        @author         Markus Töpfer

        @date           2020-12-10

        This implementation will created semantial pointers to some plugged in
        buffer, without changing the source buffer. The source buffer is 100%
        independent of the semantical HTTP pointer overhead, but the HTTP
        pointer is dependent on the source buffer.

        When using this function it MUST be ensured the source buffer is valid,
        as long as the ov_http_pointer is used.

        Therefore ov_http_message_create will create a buffer on init
        and the content buffer is managed within ov_http_message.

        The buffer MAY be unplugged at ANY time using msg->buffer = NULL.
        Whenever the buffer is unplugged, it MUST be freed using ov_buffer_free
        at some point, to avoid memleaks.

        Intended usage of ov_http_message :

            char *next = NULL;
            ov_http_parser_state state = OV_HTTP_PARSER_ERROR;

            ov_http_message *msg = ov_http_message_create(config);

                ...

            ssize_t in = recv(socket,msg->buffer->start,msg->buffer->length,0);

                ...

            state = ov_http_pointer_parse_message(msg, &next);

            if (state == OV_HTTP_PARSER_SUCCESS){

                if (next == msg->buffer->start + msg->buffer->length)){

                    // exactely ONE http message received

                    process_http_in(msg);

                } else {

                    // some trailing bytes contained in msg->buffer

                    ov_http_message *next_msg = NULL;
                    ov_http_message_shift_trailing_bytes(msg, next, &next_msg);

                    // msg will now contain exactely ONE http message
                    // next_msg will contain any "overread" data e.g. the
                    // next http message received from network IO buffer

                    process_http_in(msg);

                }
            }

        NOTE    process_http_in will receive some allocated pointer based
                memory area and MAY transfer the pointer to threads for
                further processing.

        NOTE    allocations MAY be minimized with ov_http_message_enable_caching
                to cache ov_http_message structures AND contained buffers.

                ov_http_message_free is a threadsafe implementation to release
                some structures and return them into the cache

        ------------------------------------------------------------------------
*/
#ifndef ov_http_pointer_h
#define ov_http_pointer_h

#include <inttypes.h>
#include <stdlib.h>

#include <ov_base/ov_buffer.h>
#include <ov_base/ov_config_keys.h>
#include <ov_value/ov_value.h>
#include <ov_base/ov_memory_pointer.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#define OV_HTTP_MESSAGE_MAGIC_BYTE 0xF0D0

/** Default max bytes of a HTTP body (see ov_http_message_config.body) */
#define OV_HTTP_DEFAULT_MAX_BODY_BYTES (1024 * 1024)

/** Default max bytes of the head of a HTTP message: start line and header (see
 *  ov_http_message_config.header) */
#define OV_HTTP_DEFAULT_MAX_HEAD_BYTES (64 * 1024)

/** Max bytes of the URI of a request line, parsed or created, the same on
 *  each platform (it was PATH_MAX before, 1024 on macOS). A longer one is
 *  refused (OV_HTTP_LIMIT_URI, status 414). */
#define OV_HTTP_MAX_URI_BYTES 8192

/*
 *      METHODS
 */

#define OV_HTTP_METHOD_GET "GET"
#define OV_HTTP_METHOD_HEAD "HEAD"
#define OV_HTTP_METHOD_POST "POST"
#define OV_HTTP_METHOD_PUT "PUT"
#define OV_HTTP_METHOD_DELETE "DELETE"
#define OV_HTTP_METHOD_CONNECT "CONNECT"
#define OV_HTTP_METHOD_OPTIONS "OPTIONS"
#define OV_HTTP_METHOD_TRACE "TRACE"

/*
 *      STATUS
 */

#define OV_HTTP_CONTINUE "Continue"
#define OV_HTTP_SWITCH_PROTOCOLS "Switching Protocols"

#define OV_HTTP_OK "OK"
#define OV_HTTP_CREATED "Created"
#define OV_HTTP_ACCEPTED "Accepted"
#define OV_HTTP_NON_AUTH_INFO "Non-Authoritative Information"
#define OV_HTTP_NO_CONTENT "No Content"
#define OV_HTTP_RESET_CONTENT "Reset Content"
#define OV_HTTP_PARTIAL_CONTENT "Partial Content"

#define OV_HTTP_MULTIPLE_CHOICES "Multiple Choices"
#define OV_HTTP_MOVED_PERMANENTLY "Moved Permanently"
#define OV_HTTP_FOUND "Found"
#define OV_HTTP_SEE_OTHER "See Other"
#define OV_HTTP_NOT_MODIFIED "Not Modified"
#define OV_HTTP_USE_PROXY "Use Proxy"
#define OV_HTTP_TEMPORARY_REDIRECT "Temporary Redirect"

#define OV_HTTP_BAD_REQUEST "Bad Request"
#define OV_HTTP_UNAUTHORIZED "Unauthorized"
#define OV_HTTP_PAYMENT_REDIRECT "Payment Required"
#define OV_HTTP_FORBIDDEN "Forbidden"
#define OV_HTTP_NOT_FOUND "Not Found"
#define OV_HTTP_NOT_ALLOWED "Method Not Allowed"
#define OV_HTTP_NOT_ACCEPTABLE "Not Acceptable"
#define OV_HTTP_PROXY_AUTH_REQUIRED "Proxy Authentication Required"
#define OV_HTTP_REQUEST_TIMEOUT "Request Timeout"
#define OV_HTTP_CONFLICT "Conflict"
#define OV_HTTP_GONE "Gone"
#define OV_HTTP_LENGTH_REQUIRED "Length Required"
#define OV_HTTP_PRECONDITION_FAILED "Precondition Failed"
#define OV_HTTP_PAYLOAD_TO_LARGE "Payload Too Large"
#define OV_HTTP_URI_TO_LONG "URI Too Long"
#define OV_HTTP_UNSUPPORTED_MEDIA "Unsupported Media Type"
#define OV_HTTP_RANGE_NOT_SATISFIABLE "Range Not Satisfiable"
#define OV_HTTP_EXPECTATION_FAILED "Expectation Failed"
#define OV_HTTP_UPGRADE_REQUIRED "Upgrade Required"

#define OV_HTTP_INTERNAL_SERVER_ERROR "Internal Server Error"
#define OV_HTTP_NOT_IMPLEMENTED "Not Implemented"
#define OV_HTTP_BAD_GATEWAY "Bad Gateway"
#define OV_HTTP_SERVICE_UNAVAILABLE "Service Unavailable"
#define OV_HTTP_GATEWAY_TIMEOUT "Gateway Timeout"
#define OV_HTTP_VERSION_NOT_SUPPORTED "HTTP Version Not Supported"

/*
 *      HEADER FIELDS
 */

#define OV_HTTP_KEY_TRANSFER_ENCODING "Transfer-Encoding"
#define OV_HTTP_KEY_CONTENT_LENGTH "Content-Length"
#define OV_HTTP_KEY_CONTENT_RANGE "Content-Range"
#define OV_HTTP_KEY_CONTENT_TYPE "Content-Type"
#define OV_HTTP_KEY_CONNECT "Connect"
#define OV_HTTP_KEY_CONNECTION "Connection"
#define OV_HTTP_KEY_UPGRADE "Upgrade"
#define OV_HTTP_KEY_DATE "Date"
#define OV_HTTP_KEY_SERVER "Server"
#define OV_HTTP_KEY_HOST "Host"

#define OV_HTTP_KEY_LOCATION "Location"

/*
 *      TRANSFER ENCODING
 */

#define OV_HTTP_CHUNKED "chunked"
#define OV_HTTP_COMPRESS "compress"
#define OV_HTTP_DEFLATE "deflate"
#define OV_HTTP_GZIP "gzip"

/*----------------------------------------------------------------------------*/

typedef enum {

    OV_HTTP_PARSER_ABSENT = -3,  // not present e.g. when searching a key
    OV_HTTP_PARSER_OOB = -2,     // Out of Bound e.g. for array
    OV_HTTP_PARSER_ERROR = -1,   // processing error or mismatch
    OV_HTTP_PARSER_PROGRESS = 0, // still matching, need more input data
    OV_HTTP_PARSER_SUCCESS = 1   // content match

} ov_http_parser_state;

/*----------------------------------------------------------------------------*/

/**
 * HTTP protocol version number (major.minor).
 *
 * The layout is frozen: no member is added within version 4.
 */
typedef struct {

    uint8_t major; /**< Major HTTP version number. */
    uint8_t minor; /**< Minor HTTP version number. */

} ov_http_version;

/*----------------------------------------------------------------------------*/

/**
 * HTTP response status code and reason phrase.
 *
 * The layout is frozen: no member is added within version 4.
 */
typedef struct {

    uint32_t code; /**< Numeric HTTP status code (0 for requests). */

    ov_memory_pointer phrase; /**< Pointer view of the status reason phrase. */

} ov_http_status;

/*----------------------------------------------------------------------------*/

/**
 * HTTP request line method and target URI.
 *
 * The layout is frozen: no member is added within version 4.
 */
typedef struct {

    ov_memory_pointer method; /**< Pointer view of the HTTP request method. */
    ov_memory_pointer uri;    /**< Pointer view of the request target URI. */

} ov_http_request;

/*----------------------------------------------------------------------------*/

/**
 * Single HTTP header field name/value pair referencing the message buffer.
 *
 * The layout is frozen: no member is added within version 4.
 */
typedef struct {

    ov_memory_pointer name;  /**< Pointer view of the header field name. */
    ov_memory_pointer value; /**< Pointer view of the header field value. */

} ov_http_header;

/*----------------------------------------------------------------------------*/

/**
 * Configuration and limits for allocating and parsing ov_http_message objects.
 */
typedef struct ov_http_message_config {

    struct {

        size_t capacity;              /**< Maximum number of HTTP headers supported. */
        size_t max_bytes_method_name; /**< Maximum allowed byte length of a method name. */
        size_t max_bytes_line;        /**< Maximum allowed byte length of a header line. */

        /** Max bytes of start line and header together: it is parsed again
         *  with each line or chunk which arrives.
         *  0 == default (OV_HTTP_DEFAULT_MAX_HEAD_BYTES, but two lines of
         *  max_bytes_line at least) */
        size_t max_bytes;

    } header; /**< HTTP header parsing and capacity limits. */

    struct {

        size_t default_size;      /**< Default backing buffer size in bytes. */
        size_t max_bytes_recache; /**< Maximum buffer size eligible for recaching. */

    } buffer; /**< Backing buffer sizing and caching limits. */

    struct {

        size_t max; /**< Maximum number of transfer encodings allowed. */

    } transfer; /**< Transfer-Encoding header limits. */

    struct {

        /** Max bytes of a single chunk of a chunked body.
         *  0 == default (body.max_bytes) */
        size_t max_bytes;

    } chunk; /**< Chunked transfer-encoding size limits. */

    struct {

        /** Max bytes of a body as received: the Content-Length, or the
         *  whole chunked body (chunk size lines, chunk data, trailer part
         *  and final CRLF). A body announced or received beyond it is an
         *  OV_HTTP_PARSER_ERROR instead of an endless
         *  OV_HTTP_PARSER_PROGRESS.
         *  0 == default (OV_HTTP_DEFAULT_MAX_BODY_BYTES) */
        size_t max_bytes;

    } body; /**< HTTP message body size limits. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_http_message_config;

/*----------------------------------------------------------------------------*/

/** Limit a message is beyond, which is refused with OV_HTTP_PARSER_ERROR. */
typedef enum {

    OV_HTTP_LIMIT_NONE = 0, ///< refused for another reason, or not at all
    OV_HTTP_LIMIT_URI,      ///< URI of more than OV_HTTP_MAX_URI_BYTES (status 414)
    OV_HTTP_LIMIT_BODY      ///< body or chunk too large (status 413)

} ov_http_limit;

/** Parse progress of a message between calls of ov_http_message_pop_resume
 *  (a chunked body) or ov_http_message_pop_at (head and body too) for ONE
 *  buffer, which grows by appending only.
 *  Zero initialise it, do not touch its content. limit may be read. */
typedef struct {

    const ov_buffer *buffer; ///< buffer the progress belongs to
    size_t body_offset;      ///< offset of the body in the buffer, 0 == none
    size_t offset;           ///< offset in the body of the next item to parse
    size_t first_offset;     ///< offset in the body of the first chunk data
    size_t first_length;     ///< length of the first chunk data
    bool first_set;       ///< first_offset and first_length are set
    bool trailer;         ///< last chunk parsed, offset is within the trailer part
    size_t trailer_lines; ///< trailer header lines parsed so far

    /* ov_http_message_pop_at: an incomplete message is not parsed again
     * (from its start) with each byte which arrives */
    size_t scanned;    ///< bytes searched for a line end, 0 == none yet
    size_t line_start; ///< start of the line which is not complete yet
    size_t need;       ///< bytes to wait for (body, chunk), 0 == not known
    size_t head_lines; ///< complete lines of the head before line_start

    /** To be read: set by the last call, if it returned an error */
    ov_http_limit limit;

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_http_parser_progress;

/*----------------------------------------------------------------------------*/

/**
 * Parsed or constructed HTTP message with semantic pointer views into its buffer.
 *
 * Allocated by ov_http_message_create(), or a copy of one on the stack of the
 * libraries of openvocs. The layout is frozen, as header[] has to be
 * the last member: what is to be added takes the reserved room of config.
 */
typedef struct {

    uint16_t magic_byte;           /**< Magic identifier (OV_HTTP_MESSAGE_MAGIC_BYTE). */

    /** Entries of header[] allocated, which is more than
     *  config.header.capacity for a message of the cache made for a larger
     *  one. 0 == config.header.capacity. (In the padding behind magic_byte:
     *  the layout of the struct is the one it was without it.) */
    uint16_t header_allocated;

    ov_http_message_config config; /**< Configuration used for this message. */

    ov_buffer *buffer; /**< Backing raw byte buffer (may be unplugged by setting to NULL). */

    ov_memory_pointer body; /**< Pointer view of the message body within buffer. */

    /**
     * First chunk data view when chunked transfer encoding is used.
     *
     * A chunked body is ONE message: body covers the whole chunked body as
     * received (all chunk size lines, chunk data, the trailer part and the
     * final CRLF), chunk covers the data of the first chunk of it (length 0
     * if the body is the last chunk only).
     */
    ov_memory_pointer chunk;

    /*  Startline entires.
     *
     *      quick request/status check will be
     *      if (0 == msg.status.code) -> request
     */

    ov_http_version version; /**< Parsed HTTP version from the start line. */
    ov_http_request request; /**< Request line fields (valid when status.code == 0). */
    ov_http_status status;   /**< Status line fields (valid when status.code != 0). */

    /** Flexible array of header field pointers in order of reception (config.header.capacity entries). */
    ov_http_header header[];

} ov_http_message;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_http_message *ov_http_message_create(ov_http_message_config config);
bool ov_http_message_clear(ov_http_message *message);
void *ov_http_message_free(void *message);
void *ov_http_message_free_uncached(void *message);
ov_http_message *ov_http_message_cast(void *message);

/*----------------------------------------------------------------------------*/

void ov_http_message_enable_caching(size_t capacity);

/*----------------------------------------------------------------------------*/

/**
    Set default parameter, if config parameter is 0
*/
ov_http_message_config
ov_http_message_config_init(ov_http_message_config config);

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

    @param message  HTTP message with msg->buffer to parse
    @param next     pointer to next byte within own buffer

    @note This function expects HTTP1.1 message content with either some
    Content-Length present, or Transfer-Encoding with chunked as last applied
    encoding, to estimate the size of the HTTP message.

    @note This function will only parse the length specific characteristics,
    independent of message type (request/state) or any type related specifics.
    The purpose of this parsing is the check for length compliance and length
    estimation, as long as the buffer content is in line with the HTTP grammar.

    @note Content-Length MUST be digits only (optional whitespace around
    them) and MUST be unique, Content-Length together with Transfer-Encoding
    is an error.

    @note Transfer-Encoding MUST have chunked as its last encoding, once.
    A chunked message is complete (OV_HTTP_PARSER_SUCCESS) with the final
    CRLF behind the last chunk and the optional trailer part, and
    OV_HTTP_PARSER_PROGRESS up to it. All chunks are part of the message.
    A chunk above config.chunk.max_bytes is an error.

    @NOTE A body above config.body.max_bytes is an error: a Content-Length
    above it at once, a chunked body as soon as some chunk size line or the
    bytes received behind the header exceed it.

    @note On success next never points behind the content of the buffer.
*/
ov_http_parser_state ov_http_pointer_parse_message(ov_http_message *message,
                                                   uint8_t **next);

/*----------------------------------------------------------------------------*/

/**
    Is the body of a parsed response delimited by the close of the
    connection (RFC 9112 6.3)?

    A response without Content-Length and without Transfer-Encoding is
    parsed as complete with an empty body (msg->body.start NULL), as the
    parser cannot wait for a close. Its body are all the bytes behind the
    header up to the close of the connection, which the client reads on its
    own then: the bytes behind the message (e.g. *buffer of
    ov_http_message_pop) are the start of it.

    @param message  parsed message
    @returns true for a response other than 1xx, 204 and 304 without
    Content-Length and Transfer-Encoding. false for requests (their body
    is empty then) and NULL. The answer to a HEAD request has no body
    whatever it says: the client which sent HEAD ignores the result.
*/
bool ov_http_message_body_until_close(const ov_http_message *message);

/*----------------------------------------------------------------------------*/

/**
    This function will ensure the buffer of the msg has at least capacity open
    bytes.

    @param message  message to check
    @param capacity required open capacity to set

    NOTE if the buffer is moved to get the capacity, the pointers parsed
    into the message (request, status phrase, header, body, chunk) are
    reset: they pointed into the old buffer. This applies to all functions
    which add to a message (add_header, close_header, add_body, ...).
    Parse the message again to get them.
*/
bool ov_http_message_ensure_open_capacity(ov_http_message *message,
                                          size_t capacity);

/*----------------------------------------------------------------------------*/

/**
    Create some ov_http_message and set status line in msg->buffer

    @param config   (optional) config
    @param version  version (will be set as is)
    @param status   status to set
*/
ov_http_message *ov_http_create_status(ov_http_message_config config,
                                       ov_http_version version,
                                       ov_http_status status);

/*----------------------------------------------------------------------------*/

/**
    Create some ov_http_message and set status line in msg->buffer

    @param config   (optional) config
    @param version  version (will be set as is)
    @param code     code to set
    @param phrase   phrase to set
*/
ov_http_message *ov_http_create_status_string(ov_http_message_config config,
                                              ov_http_version version,
                                              uint16_t code,
                                              const char *phrase);

/*----------------------------------------------------------------------------*/

ov_http_message *ov_http_status_not_found(const ov_http_message *source);
ov_http_message *ov_http_status_forbidden(const ov_http_message *source);

/*----------------------------------------------------------------------------*/

/**
    Create some ov_http_message and set request line in msg->buffer

    @param config   (optional) config
    @param version  version (will be set as is)
    @param request  request to set

    @note returns NULL if request.method.length >
    msg->config.header.max_bytes_method_name
*/
ov_http_message *ov_http_create_request(ov_http_message_config config,
                                        ov_http_version version,
                                        ov_http_request request);

/*----------------------------------------------------------------------------*/

/**
    Create some ov_http_message and set request line in msg->buffer

    @param config   (optional) config
    @param version  version (will be set as is)
    @param method   method string
    @param uri      uri string

    @note returns NULL if strlen(method) >
    msg->config.header.max_bytes_method_name

    @note returns NULL if strlen(uri) > OV_HTTP_MAX_URI_BYTES
*/
ov_http_message *ov_http_create_request_string(ov_http_message_config config,
                                               ov_http_version version,
                                               const char *method,
                                               const char *uri);

/*----------------------------------------------------------------------------*/

/**
    Check if the msg is a request and for some method name.
*/
bool ov_http_is_request(const ov_http_message *msg, const char *method);

/*----------------------------------------------------------------------------*/

/**
    Add some header to the msg buffer

    @param msg      message instance
    @param header   header to add

    @note will write behind msg->buffer->length and reallocate in case of
    non sufficiant space

    @note MUST be used before ov_http_message_close_header

    @note msg MUST already contain a valid startline
*/
bool ov_http_message_add_header(ov_http_message *msg, ov_http_header header);

/*----------------------------------------------------------------------------*/

/**
    Add some header to the msg buffer

    @param msg      message instance
    @param key      header key
    @param val      header value

    @note will write behind msg->buffer->length and reallocate in case of
    non sufficiant space

    @note MUST be used before ov_http_message_close_header
*/
bool ov_http_message_add_header_string(ov_http_message *msg, const char *key,
                                       const char *val);

/*----------------------------------------------------------------------------*/

/**
    Add content types based on the file format description.

    @param msg      message instance
    @param mime     mime to be set
    @param charset  (optional) charset to be used
*/
bool ov_http_message_add_content_type(ov_http_message *msg, const char *mine,
                                      const char *charset);

/*----------------------------------------------------------------------------*/

bool ov_http_message_set_date(ov_http_message *msg);
bool ov_http_message_set_content_length(ov_http_message *msg, size_t length);
bool ov_http_message_set_content_range(ov_http_message *msg, size_t length,
                                       size_t start, size_t end);

/*----------------------------------------------------------------------------*/

/**
    Close the header of some message

    @param msg      message instance

    @note will write empty line at end of msg->buffer
    @note will not check if startline or headers are valid!
*/
bool ov_http_message_close_header(ov_http_message *msg);

/*----------------------------------------------------------------------------*/

/**
    Add some body to the msg buffer

    @param msg      message instance
    @param body     body to set

    @note will check for header end within buffer and return error if the
    last 4 byte are NOT "\r\n\r\n"
*/
bool ov_http_message_add_body(ov_http_message *msg, ov_memory_pointer body);

/*----------------------------------------------------------------------------*/

/**
    Add some body as string

    @param msg      message instance
    @param body     body to set

    @note will check for header end within buffer and return error if the
    last 4 byte are NOT "\r\n\r\n"
*/
bool ov_http_message_add_body_string(ov_http_message *msg, const char *body);

/*----------------------------------------------------------------------------*/

/**
    Shift all additional bytes after the message body to a new HTTP message
    to buffer additional incoming data.

    This function SHOULD be used in combination with
    @see ov_http_pointer_parse_message after success of the parsing, to move
    any potential additional data to some new buffer and to clean the source
    message from any additional bytes behind the HTTP message end.

    @param source   source message to be cleaned from additional bytes
    @param next     pointer to end of the http message
    @param dest     output pointer for new ov_http_message, containing the
                    additional bytes (if any)

    @note after *dest is set it SHOULD be checked using
    @see ov_http_pointer_parse_message for grammar compliance

    @note source->buffer will be set to 0 starting at next
    @note on success *dest will be set and MAY be an empty ov_http_message
    if no traling bytes are contained in source
*/
bool ov_http_message_shift_trailing_bytes(ov_http_message *source,
                                          uint8_t *next,
                                          ov_http_message **dest);

/*----------------------------------------------------------------------------*/

/**
    Parse the version out of some buffer.

    @param buffer   pointer to start of the buffer to match
    @param length   length of the buffer to match
    @param version  (mandatory) ov_http_version to be set

    @returns parsing state of the buffer

    on OV_HTTP_PARSER_SUCCESS version->major and version->minor will be set
*/
ov_http_parser_state ov_http_pointer_parse_version(const uint8_t *buffer,
                                                   size_t length,
                                                   ov_http_version *version);

/*----------------------------------------------------------------------------*/

/**
    Parse the status line out of some buffer.

    @param buffer   pointer to start of the buffer to match
    @param length   length of the buffer to match
    @param status   (mandatory) ov_http_status to be set
    @param version  (mandatory) ov_http_version to be set

    @returns parsing state of the buffer

    @note OV_HTTP_PARSER_SUCCESS will be set and phrase will point to the input
   buffer

    @note will parse with AND without lineend
*/
ov_http_parser_state ov_http_pointer_parse_status_line(const uint8_t *buffer,
                                                       size_t length,
                                                       ov_http_status *status,
                                                       ov_http_version *version,
                                                       uint8_t **next);

/*----------------------------------------------------------------------------*/

/**
    Parse the request line out of some buffer.

    @param buffer   pointer to start of the buffer to match
    @param length   length of the buffer to match
    @param request  (mandatory) ov_http_request to be set
    @param version  (mandatory) ov_http_version to be set
    @param max_req  (optional) max request length (0 == unlimited)

    @returns parsing state of the buffer
‚
    @note OV_HTTP_PARSER_SUCCESS will be set and uri and method
    will point to the input buffer

    @note will parse with AND without lineend
*/
ov_http_parser_state ov_http_pointer_parse_request_line(
    const uint8_t *buffer, size_t length, ov_http_request *request,
    ov_http_version *version, uint32_t max_req, uint8_t **next);

/*----------------------------------------------------------------------------*/

/**
    Parse the header line out of some buffer.

    @param buffer   pointer to start of the buffer to match
    @param length   length of the buffer to match
    @param line     (mandatory) ov_http_header to be set
    @param max      (optional) max line length (0 == unlimited)

    @returns parsing state of the buffer

    @note OV_HTTP_PARSER_SUCCESS name and value will point to the input buffer

    @note will parse success ONLY with lineend

    @note the byte behind the lineend MUST be contained in buffer too, as it
    tells if the line is folded (obs-fold), which is refused. A line which ends
    with the buffer is OV_HTTP_PARSER_PROGRESS. Nothing behind length is read.

    @note a value of whitespace only is an empty value (value.length == 0)
*/
ov_http_parser_state ov_http_pointer_parse_header_line(const uint8_t *buffer,
                                                       size_t length,
                                                       ov_http_header *line,
                                                       uint32_t max,
                                                       uint8_t **next);

/*----------------------------------------------------------------------------*/

/**
    Parse the header out of some buffer.

    @param buffer   pointer to start of the buffer to match
    @param length   length of the buffer to match
    @param array    array of ov_http_header lines
    @param size     size of array
    @param line     (mandatory) ov_http_header to be set
    @param max      (optional) max_header_line length (0 == unlimited)
    @param next     (optional) pointer to next byte after header end

    @returns parsing state of the buffer

    @note will parse success ONLY on \r\n\r\n
*/
ov_http_parser_state
ov_http_pointer_parse_header(const uint8_t *buffer, size_t length,
                             ov_http_header *array, size_t size,
                             uint32_t max_header_line_length, uint8_t **next);

/*----------------------------------------------------------------------------*/

/**
    Parse some item out of a comma list. The comma list MAY include whitespace
    between comma and content.

    This function is used in e.g. @see ov_http_pointer_find_item_in_comma_list
    to walk some comma separated content list and made external for other use
    cases.

    If some ,, is empty or whitepace only, the function will return false,
    otherwise *item and *item_len will be set whitespace clean front and back.

    @param start    start of a buffer
    @param length   length of the buffer
    @param item     pointer to item to be set (content first non whitespace)
    @param item_len length of parsed item of the comma list, without trailing
                    whitespace
    @param next     pointer to next content part of a comma list, will be set
                    to NULL if no more content is contained.

    @returns true if some item with some (non whitespace) content was parsed.
    if no comma is contained, next will become NULL
*/
bool ov_http_pointer_parse_comma_list_item(const uint8_t *start, size_t length,
                                           uint8_t **item, size_t *item_len,
                                           uint8_t **next);

/*----------------------------------------------------------------------------*/

/**
    Parse some comma separated list for "string" of "string_length"

    e.g. like the value of some http header "keep-alive, Upgrade" to search
    for the name "Upgrade"

    @param start        start of a buffer
    @param length       length of the buffer
    @param buffer       string to search (chars maybe > 127)
    @param len          length of the search buffer
    @param case_ignore  ignore the case of the input, the buffer will
                        be evaluated as char* instead of uint8_t*

    @returns pointer to first non http whitespace character of the input buffer,
    which contains the search buffer (will always return first match only)
    @return NULL if the buffer is not contained within a comma content list

    For the example "keep-alive, Upgrade" with the search term "Upgrade"
    the return pointer will point to "Upgrade" and not to the whitespace after
    the comma.

    Empty elements of the list ("keep-alive,, Upgrade") are skipped
    (RFC 9110 5.6.1).
*/
const uint8_t *ov_http_pointer_find_item_in_comma_list(const uint8_t *start,
                                                       size_t length,
                                                       const uint8_t *buffer,
                                                       size_t len,
                                                       bool case_ignore);

/*----------------------------------------------------------------------------*/

/**
    Get some header line, out of some header array.

    @param array    some array of ov_http_header pointers
    @param size     size of the array
    @param name     (mandatory) field name to search

    @returns first occurance of the name within the array
*/
const ov_http_header *ov_http_header_get(const ov_http_header *array,
                                         size_t size, const char *name);

/*----------------------------------------------------------------------------*/

/**
    Get some unique header line, out of some header array.
    This function checks if the header is contained, and if so,
    it MUST be contained once.

    @param array    some array of ov_http_header pointers
    @param size     size of the array
    @param name     (mandatory) field name to search

    @returns first occurance of the name within the array
*/
const ov_http_header *ov_http_header_get_unique(const ov_http_header *array,
                                                size_t size, const char *name);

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
const ov_http_header *ov_http_header_get_next(const ov_http_header *array,
                                              size_t size, size_t *index,
                                              const char *name);

/*----------------------------------------------------------------------------*/

/**
    Parse the actual transfer encodings set within the header out of some
    message.

    @param message  message to check
    @param array    array of memory pointers
    @param size     size of array

    @note This function will parse all occuranced of transfer definition in
    order out of the header, but will NOT check the content or double entries.
    it will only set data pointers to the array with boundaries of identified
    entry strings in comma list and multiheader Transfer-Encoding fields.

    @returns
    OV_HTTP_PARSER_ABSENT if no transfer encoding is used within the header
    OV_HTTP_PARSER_OOB if more tranfer encodings as size are found
    OV_HTTP_PARSER_ERROR on any other error
    OV_HTTP_PARSER_SUCCESS on success
*/
ov_http_parser_state
ov_http_pointer_parse_transfer_encodings(const ov_http_message *message,
                                         ov_memory_pointer *array, size_t size);

/*----------------------------------------------------------------------------*/

/**
    Create a config out of some JSON object.

    Will check for KEY OV_KEY_HTTP_MESSAGE or try to parse the input direct.

    Expected input:

    {
        "buffer":
        {
            "max cache":0,
            "size":0
        },
        "chunk":
        {
            "max":0
        },
        "body":
        {
            "max":0
        },
        "header":
        {
            "capacity":0,
            "lines":0,
            "method":0
        },
        "transfer":
        {
            "max":0
        }
    }
    @param value    JSON value to parse
*/
ov_http_message_config
ov_http_message_config_from_value(const ov_value *value);

/*----------------------------------------------------------------------------*/

/**
    Create the JSON config of form @see ov_http_message_config_from_value
*/
ov_value *ov_http_message_config_to_value(ov_http_message_config config);

/*----------------------------------------------------------------------------*/

/**
    Pop the first HTTP message out of some buffer filled by IO.

    @param buffer   pointer to the buffer with the data received
    @param config   config for the message
    @param state    (mandatory) state of the parsing

    OV_HTTP_PARSER_SUCCESS  the message returned owns the buffer handed in,
                            *buffer is some new buffer with the bytes behind
                            the message, or NULL if there are none.

    OV_HTTP_PARSER_PROGRESS the message is not complete, *buffer is unchanged.
                            The message returned (if any) has no buffer and
                            MUST be freed by the caller.

    OV_HTTP_PARSER_ERROR    NULL is returned, *buffer is unchanged and still
                            owned by the caller. *state is set on ANY error.

    A message of another HTTP version than 1.x, or a response with a status
    code out of 100 to 599, is an OV_HTTP_PARSER_ERROR (as with
    ov_http_message_pop_resume and ov_http_message_pop_at).
    ov_http_pointer_parse_message does not check them: it parses messages
    which were built as well.
*/
ov_http_message *ov_http_message_pop(ov_buffer **buffer,
                                     const ov_http_message_config *config,
                                     ov_http_parser_state *state);

/*----------------------------------------------------------------------------*/

/**
    ov_http_message_pop for a buffer which is popped again after more input
    was appended to it on OV_HTTP_PARSER_PROGRESS.

    ov_http_message_pop parses a chunked body from its start with each call,
    which is quadratic for a body of many chunks received in many reads.
    progress (of the caller, zero initialised, kept with the buffer)
    remembers the chunks parsed already, so only new bytes are parsed.

    progress is reset on success and error, and ignored if it belongs to
    some other buffer. The content of *buffer up to its former length MUST
    NOT be changed between calls (appending is fine). NULL progress is
    ov_http_message_pop.
*/
ov_http_message *
ov_http_message_pop_resume(ov_buffer **buffer,
                           const ov_http_message_config *config,
                           ov_http_parser_progress *progress,
                           ov_http_parser_state *state);

/**
    Parse the message which starts at *offset of input, without a change
    of input: unlike ov_http_message_pop_resume, which copies all the bytes
    behind the message into a new buffer for each message (many pipelined
    messages within a large input are quadratic), the bytes of the message
    are copied, which are the message's own.

    progress is used for a message at offset 0 only, as with
    ov_http_message_pop_resume for input (it is reset for one behind).

    @returns the message with a buffer of its own on OV_HTTP_PARSER_SUCCESS
    (*offset moved behind it), a message without buffer (to be freed) or
    NULL on OV_HTTP_PARSER_PROGRESS (*offset unchanged), NULL on
    OV_HTTP_PARSER_ERROR.
*/
ov_http_message *ov_http_message_pop_at(const ov_buffer *input, size_t *offset,
                                        const ov_http_message_config *config,
                                        ov_http_parser_progress *progress,
                                        ov_http_parser_state *state);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_http_pointer_h */
