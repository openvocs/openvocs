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
        @file           ov_websocket_pointer.h
        @author         Markus Töpfer

        @date           2020-12-26

        This implementation will created semantial pointers to some plugged in
        buffer, without changing the source buffer. The source buffer is 100%
        independent of the semantical websocket pointer overhead, but the
        websocket pointer is dependent on the source buffer.

        When using this function it MUST be ensured the source buffer is valid,
        as long as the ov_websocket_frame is used.

        Therefore ov_websocket_frame_create will create a buffer on init
        and the content buffer is managed within ov_websocket_frame.

        The buffer MAY be unplugged at ANY time using frame->buffer = NULL.
        Whenever the buffer is unplugged, it MUST be freed using ov_buffer_free
        at some point, to avoid memleaks.

        Intended usage of ov_websocket_frame :

            char *next = NULL;
            ov_websocket_parser_state state = OV_WEBSOCKET_PARSER_ERROR;

            ov_websocket_frame *frame = ov_websocket_frame_create(config);

                ...

            ssize_t in = recv(socket,
                    frame->buffer->start,frame->buffer->length,0);

                ...

            state = ov_websocket_parse_frame(msg, &next);

            if (state == OV_HTTP_PARSER_SUCCESS){

                if (next == frame->buffer->start + frame->buffer->length)){

                    // exactely ONE frame received

                    process_frame(frame);

                } else {

                    // some trailing bytes contained in frame->buffer

                    ov_websocket_frame *next_frame = NULL;
                    ov_websocket_shift_trailing_bytes(frame, next, &next_frame);

                    // frame will now contain exactely ONE websocket frame
                    // next_frame will contain any "overread" data e.g. the
                    // next frame received from network IO buffer

                    process_frame(frame);

                }
            }

        NOTE    process_frame will receive some allocated pointer based
                memory area and MAY transfer the pointer to threads for
                further processing.

        NOTE    allocations MAY be minimized with ov_websocket_enable_caching
                to cache ov_websocket_frame structures AND contained buffers.

                ov_websocket_frame_free is a threadsafe implementation to
                release some structures and return them into the cache


        ------------------------------------------------------------------------
*/
#ifndef ov_websocket_pointer_h
#define ov_websocket_pointer_h

#include "ov_http_pointer.h"
#include <stdbool.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#define OV_WEBSOCKET_MAGIC_BYTE 0xF0DF
#define OV_WEBSOCKET_SECURE_KEY_SIZE 24

/*
 *      ------------------------------------------------------------------------
 *
 *      SEMANTICS
 *
 *      ------------------------------------------------------------------------
 */

#define OV_WEBSOCKET_VERSION "13"

#define OV_WEBSOCKET_KEY "websocket"
#define OV_WEBSOCKET_KEY_UPGRADE "upgrade"
#define OV_WEBSOCKET_KEY_SECURE "Sec-WebSocket-Key"
#define OV_WEBSOCKET_KEY_SECURE_VERSION "Sec-WebSocket-Version"
#define OV_WEBSOCKET_KEY_SECURE_ACCEPT "Sec-WebSocket-Accept"

#define OV_WEBSOCKET_KEY_SECURE_PROTOCOL "Sec-WebSocket-Protocol"
#define OV_WEBSOCKET_KEY_SECURE_EXTENSION "Sec-WebSocket-Extensions"

/*
 *      ------------------------------------------------------------------------
 *
 *      STRUCTS
 *
 *      ------------------------------------------------------------------------
 */

typedef enum {

    OV_WEBSOCKET_PARSER_ABSENT = -3,  // not present e.g. when searching a key
    OV_WEBSOCKET_PARSER_OOB = -2,     // Out of Bound e.g. for array
    OV_WEBSOCKET_PARSER_ERROR = -1,   // processing error or mismatch
    OV_WEBSOCKET_PARSER_PROGRESS = 0, // still matching, need more input data
    OV_WEBSOCKET_PARSER_SUCCESS = 1   // content match

} ov_websocket_parser_state;

/*----------------------------------------------------------------------------*/

typedef enum {

    OV_WEBSOCKET_FRAGMENTATION_ERROR = -1,   // input error
    OV_WEBSOCKET_FRAGMENTATION_NONE = 0,     // not fragmented
    OV_WEBSOCKET_FRAGMENTATION_START = 1,    // start frame
    OV_WEBSOCKET_FRAGMENTATION_CONTINUE = 2, // continue frame
    OV_WEBSOCKET_FRAGMENTATION_LAST = 3      // last frame

} ov_websocket_fragmentation_state;

/*----------------------------------------------------------------------------*/

typedef enum {

    OV_WEBSOCKET_OPCODE_CONTINUATION = 0x00,
    OV_WEBSOCKET_OPCODE_TEXT = 0x01,
    OV_WEBSOCKET_OPCODE_BINARY = 0x02,
    OV_WEBSOCKET_OPCODE_CLOSE = 0x08,
    OV_WEBSOCKET_OPCODE_PING = 0x09,
    OV_WEBSOCKET_OPCODE_PONG = 0x0A

} ov_websocket_opcode;

/*----------------------------------------------------------------------------*/

/**
 * Configuration parameters for allocating and parsing ov_websocket_frame objects.
 */
typedef struct ov_websocket_frame_config {

    struct {

        size_t default_size;      /**< Default backing buffer size in bytes. */
        size_t max_bytes_recache; /**< Maximum buffer size eligible for recaching. */
        size_t max_payload_bytes; /**< Maximum frame payload length in bytes (0 = default, 16 MiB). */

    } buffer; /**< Backing buffer sizing and payload limit settings. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_websocket_frame_config;

/*----------------------------------------------------------------------------*/

/**
 * Parsed WebSocket frame referencing semantic views into its backing buffer.
 *
 * Allocated by the library only: members are appended in later versions,
 * sizeof is no contract.
 */
typedef struct {

    uint16_t magic_byte;              /**< Magic identifier (OV_WEBSOCKET_MAGIC_BYTE). */
    ov_websocket_frame_config config; /**< Configuration used for this frame. */

    ov_websocket_opcode opcode;             /**< WebSocket frame opcode. */
    ov_websocket_fragmentation_state state; /**< Fragmentation state of the frame. */

    const uint8_t *mask; /**< Pointer to 4-byte masking key in buffer, or NULL if unmasked. */

    ov_memory_pointer content; /**< View of the frame payload bytes within buffer. */

    ov_buffer *buffer; /**< Backing raw byte buffer (may be unplugged by setting to NULL). */

} ov_websocket_frame;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_websocket_frame *ov_websocket_frame_create(ov_websocket_frame_config config);
bool ov_websocket_frame_clear(ov_websocket_frame *message);
void *ov_websocket_frame_free(void *message);
void *ov_websocket_frame_free_uncached(void *message);
ov_websocket_frame *ov_websocket_frame_cast(void *message);

/*----------------------------------------------------------------------------*/

void ov_websocket_enable_caching(size_t capacity);

/*----------------------------------------------------------------------------*/

/**
    Shift all additional bytes after the frame to a new frame
    to buffer additional incoming data.

    This function SHOULD be used in combination with
    @see ov_websocket_parse_frame after success of the parsing, to move
    any potential additional data to some new buffer and to clean the source
    frame from any additional bytes behind message end.

    @param source   source frame to be cleaned from additional bytes
    @param next     pointer to end of the frame within the source frame buffer
    @param dest     output pointer for new frame, containing the
                    additional bytes (if any)

    @note after *dest is set it SHOULD be checked using
    @see ov_websocket_parse_frame for compliance

    @note source->buffer will be set to 0 starting at next
    @note on success *dest will be set and MAY be an empty ov_websocket_frame
    if no traling bytes are contained in source
*/
bool ov_websocket_frame_shift_trailing_bytes(ov_websocket_frame *source,
                                             uint8_t *next,
                                             ov_websocket_frame **dest);

/*
 *      ------------------------------------------------------------------------
 *
 *      HANDSHAKE
 *
 *      ------------------------------------------------------------------------
 */

/**
    Process some handshake request.

    NOTE the host header is checked for presence, but ignored otherwise
    NOTE method uri (target) of the request is ignored in processing

    So this function is handling all websocket related data, without host or
    request target specific content, which SHOULD be checked out of websocket
    processing context.

    @param msg          original input message
    @param out          generated respone (MUST present and will be set on true)
    @param is_handshake will be set to true, when the request is a handshake,
                        so any error repsonse with is_handshake true is a
                        processing error of the handshake

    @returns false if the request is NOT a handshake request,
    or processing failed.
*/
bool ov_websocket_process_handshake_request(const ov_http_message *msg,
                                            ov_http_message **out,
                                            bool *is_handshake);

/*
 *      ------------------------------------------------------------------------
 *
 *      DATA
 *
 *      ------------------------------------------------------------------------
 */

/**
    Set content data in a websocket frame

    @param frame    frame to use
    @param data     data to be set
    @param size     sizeof data
    @param mask     if true apply masking

    @returns true if the data was set to the frame (frame will be reparsed)

    @note byte 0 of the frame buffer (FIN and opcode) is kept as set by the
    caller, and MUST be some valid first byte: the frame is reparsed, so
    e.g. some control frame with more than 125 bytes is refused.

    @note without data a frame without content is set, with the masking key
    if mask is true.
*/
bool ov_websocket_set_data(ov_websocket_frame *frame, const uint8_t *data,
                           size_t length, bool mask);

/*----------------------------------------------------------------------------*/

/**
    Unmask a frame if masking is set.

    @param frame    parsed frame input

    @returns true if mask is NOT set
    @returns true if unmasking was successful
    @returns true if mask is set without content (a masked frame without
             content is a valid frame, there is nothing to unmask)
    @returns false if unmasking failed

*/
bool ov_websocket_frame_unmask(ov_websocket_frame *parsed_frame);

/*
 *      ------------------------------------------------------------------------
 *
 *      DE / ENCODING
 *
 *      ------------------------------------------------------------------------
 */

/**
    Parse the frame at the start of the buffer of the frame.

    OV_WEBSOCKET_PARSER_SUCCESS     the whole frame is contained, next points
                                    behind it (never behind the content of
                                    the buffer)
    OV_WEBSOCKET_PARSER_PROGRESS    some bytes of the frame are missing
    OV_WEBSOCKET_PARSER_ERROR       no valid frame, next points to the start
                                    of the buffer

    Refused in terms of RFC 6455 are: RSV1, RSV2 or RSV3 set (no extension
    is negotiated), unknown opcodes, control frames (close, ping, pong) which
    are fragmented or have more than 125 bytes of payload, and a payload
    length which does not use the minimal number of bytes.

    A masked frame without content is valid: frame->mask is set and
    frame->content.start is NULL.

    @note if a frame is masked is NOT checked, as it depends on the role:
    a server MUST refuse frames with frame->mask == NULL, a client MUST
    refuse frames with frame->mask != NULL.
*/
ov_websocket_parser_state ov_websocket_parse_frame(ov_websocket_frame *self,
                                                   uint8_t **next);

/*
 *      ------------------------------------------------------------------------
 *
 *      SECURE KEY
 *
 *      ------------------------------------------------------------------------
 */

/**
    Generate a random base64 encoded secure key.

    @param buffer   buffer to fill
    @param size     size of buffer (min OV_WEBSOCKET_SECURE_KEY_SIZE)
*/
bool ov_websocket_generate_secure_websocket_key(uint8_t *buffer, size_t size);

/*----------------------------------------------------------------------------*/

/**
    Generate a secure accept key,
    based on some secure key input.

    @param key      secure key to use
    @param length   length of the key to use (MUST be 24)
    @param result   pointer for result buffer
    @param size     pointer for result buffer size

    NOTE *result will be some allocated string and MUST be freed by the caller
*/
bool ov_websocket_generate_secure_accept_key(const uint8_t *key, size_t length,
                                             uint8_t **result, size_t *size);

/*----------------------------------------------------------------------------*/

ov_websocket_frame_config
ov_websocket_frame_config_from_value(const ov_value *value);
ov_value *
ov_websocket_frame_config_to_value(ov_websocket_frame_config config);

/*----------------------------------------------------------------------------*/

/**
    Pop the first websocket frame out of some buffer filled by IO.

    OV_WEBSOCKET_PARSER_SUCCESS     the frame returned owns the buffer handed
                                    in, *buffer is some new buffer with the
                                    bytes behind the frame, or NULL if there
                                    are none.

    OV_WEBSOCKET_PARSER_PROGRESS    the frame is not complete, *buffer is
                                    unchanged. The frame returned (if any)
                                    has no buffer and MUST be freed.

    OV_WEBSOCKET_PARSER_ERROR       NULL is returned, *buffer is unchanged
                                    and still owned by the caller.
*/
ov_websocket_frame *
ov_websocket_frame_pop(ov_buffer **buffer,
                       const ov_websocket_frame_config *config,
                       ov_websocket_parser_state *state);

/**
    Parse the frame which starts at *offset of input, without a change of
    input: unlike ov_websocket_frame_pop, which copies all the bytes behind
    the frame into a new buffer for each frame (many small frames within a
    large input are quadratic), the bytes of the frame are copied, which
    are the frame's own.

    @param input    bytes received
    @param offset   start of the frame within input, moved behind the frame
                    on success
    @param config   of the frame
    @param state    of the parser

    @returns the frame with a buffer of its own on
    OV_WEBSOCKET_PARSER_SUCCESS, a frame without buffer (to be freed) or
    NULL on OV_WEBSOCKET_PARSER_PROGRESS (offset unchanged), NULL on
    OV_WEBSOCKET_PARSER_ERROR.
*/
ov_websocket_frame *
ov_websocket_frame_pop_at(const ov_buffer *input, size_t *offset,
                          const ov_websocket_frame_config *config,
                          ov_websocket_parser_state *state);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_websocket_pointer_h */
