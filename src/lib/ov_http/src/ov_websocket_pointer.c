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
        @file           ov_websocket_pointer.c
        @author         Markus Töpfer

        @date           2020-12-26


        ------------------------------------------------------------------------
*/
#include "../include/ov_websocket_pointer.h"

#include <math.h>
#include <ov_base/ov_utils.h>
#include <stdatomic.h>
#include <strings.h>

#include <ov_base/ov_base64.h>
#include <ov_base/ov_random.h>
#include <ov_base/ov_registered_cache.h>
#include <ov_base/ov_string.h>

#include <ov_base/ov_id.h>

#include <ov_encryption/ov_hash.h>

#define OV_WEBSOCKET_FRAME_DEFAULT_BUFFER_SIZE 1024
#define OV_WEBSOCKET_FRAME_DEFAULT_MAX_PAYLOAD_BYTES (16U * 1024U * 1024U)

// (constants: strlen is no constant expression of C at file scope)
static const size_t ws_key_len = sizeof(OV_WEBSOCKET_KEY) - 1;
static const size_t ws_key_upgrade_len = sizeof(OV_WEBSOCKET_KEY_UPGRADE) - 1;

static const char *GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
static const size_t GUID_LEN = 36;

static _Atomic(ov_registered_cache *) g_cache = NULL;

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      #SECURE KEY
 *
 *      ------------------------------------------------------------------------
 */

bool ov_websocket_generate_secure_websocket_key(uint8_t *buffer, size_t size) {

    if (!buffer || !size)
        goto error;

    if (size < OV_WEBSOCKET_SECURE_KEY_SIZE)
        goto error;

    uint8_t raw[16] = {0};
    if (!ov_random_bytes_with_zeros(raw, sizeof(raw)))
        goto error;

    if (!ov_base64_encode(raw, sizeof(raw), &buffer, &size))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_websocket_generate_secure_accept_key(const uint8_t *key, size_t len,
                                             uint8_t **result, size_t *size) {

    if (!key || (len != OV_WEBSOCKET_SECURE_KEY_SIZE) || !result || !size)
        return false;

    size_t accept_len = len + GUID_LEN;
    uint8_t acceptkey[OV_WEBSOCKET_SECURE_KEY_SIZE + GUID_LEN + 1];
    memset(acceptkey, 0, sizeof(acceptkey));

    memcpy(acceptkey, key, len);

    // STEP 2 - concatenate the GUID (length-safe, no NUL truncation)
    memcpy(acceptkey + len, GUID, GUID_LEN);

    // STEP 3 - SHA1 hash the result
    size_t buf_size = OV_SHA1_SIZE;
    uint8_t buf[buf_size];
    uint8_t *hash = buf;

    if (!ov_hash_string(OV_HASH_SHA1, acceptkey, accept_len, &hash, &buf_size))
        return false;

    // STEP 4 - BASE64 encode the result
    if (!ov_base64_encode(hash, SHA_DIGEST_LENGTH, result, size))
        return false;

    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #REQUEST
 *
 *      ------------------------------------------------------------------------
 */

/* One of the header lines of name (a list may be sent as several lines,
 * RFC 9110 5.3) lists item, case-insensitive. */
static bool header_lists_item(const ov_http_message *msg, const char *name,
                              const char *item, size_t item_len) {

    size_t idx = 0;
    const ov_http_header *header = NULL;

    while (NULL != (header = ov_http_header_get_next(
                        msg->header, msg->config.header.capacity, &idx,
                        name))) {

        if (header->value.start &&
            ov_http_pointer_find_item_in_comma_list(
                header->value.start, header->value.length,
                (uint8_t *)item, item_len, true))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool is_upgrade_request(const ov_http_message *msg) {

    if (!msg)
        goto error;

    /* Upgrade request MUST contain websocket: a comma separated list of
     * protocols (RFC 9110 7.8), its tokens case-insensitive. Upgrade and
     * Connection are lists: each of them may be sent as several lines.
     *
     *      This is an example firefix request:
     *
     *      Connection:keep-alive, Upgrade
     *      Upgrade:websocket
     */

    if (!header_lists_item(msg, OV_HTTP_KEY_UPGRADE, OV_WEBSOCKET_KEY,
                           ws_key_len))
        goto error;

    if (!header_lists_item(msg, OV_HTTP_KEY_CONNECTION,
                           OV_WEBSOCKET_KEY_UPGRADE, ws_key_upgrade_len))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool has_websocket_upgrade_intent(const ov_http_message *msg) {

    if (!msg)
        return false;

    size_t idx = 0;
    const ov_http_header *upgrade = NULL;

    while (NULL != (upgrade = ov_http_header_get_next(
                        msg->header, msg->config.header.capacity, &idx,
                        OV_HTTP_KEY_UPGRADE))) {
        if (upgrade->value.start &&
            ov_http_pointer_find_item_in_comma_list(
                upgrade->value.start, upgrade->value.length,
                (uint8_t *)OV_WEBSOCKET_KEY, ws_key_len, true))
            return true;
    }

    if (ov_http_header_get(msg->header, msg->config.header.capacity,
                           OV_WEBSOCKET_KEY_SECURE) ||
        ov_http_header_get(msg->header, msg->config.header.capacity,
                           OV_WEBSOCKET_KEY_SECURE_VERSION))
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_websocket_process_handshake_request(const ov_http_message *msg,
                                            ov_http_message **out,
                                            bool *is_handshake) {

    size_t accept_key_size = 31; // required + terminating /0
    uint8_t buffer[accept_key_size];
    memset(buffer, 0, accept_key_size);
    uint8_t *accept_key = buffer;

    if (!out)
        return false;

    *out = NULL;
    if (is_handshake)
        *is_handshake = false;

    if (!msg || !ov_http_is_request(msg, OV_HTTP_METHOD_GET))
        goto error;

    /* Detect WebSocket upgrade intent early so malformed upgrade requests
     * fail with 400 Bad Request instead of falling through to static GET. */
    if (has_websocket_upgrade_intent(msg)) {
        if (is_handshake)
            *is_handshake = true;
    }

    if (!is_upgrade_request(msg))
        goto error;

    /* RFC 6455 §4.1: GET upgrade requests MUST NOT carry a message body. */
    if (ov_http_header_get(msg->header, msg->config.header.capacity,
                           OV_HTTP_KEY_CONTENT_LENGTH) ||
        ov_http_header_get(msg->header, msg->config.header.capacity,
                           OV_HTTP_KEY_TRANSFER_ENCODING))
        goto error;

    const ov_http_header *host = ov_http_header_get_unique(
        msg->header, msg->config.header.capacity, OV_HTTP_KEY_HOST);

    const ov_http_header *sec_key = ov_http_header_get_unique(
        msg->header, msg->config.header.capacity, OV_WEBSOCKET_KEY_SECURE);

    const ov_http_header *sec_ver =
        ov_http_header_get_unique(msg->header, msg->config.header.capacity,
                                  OV_WEBSOCKET_KEY_SECURE_VERSION);

    if (!host || !sec_key || !sec_ver)
        goto error;

    if (is_handshake)
        *is_handshake = true;

    if ((msg->version.major != 1) || (msg->version.minor != 1))
        goto error;

    /*  NOTE
     *  Origin is not checked, as we do not limit based on origin.
     *  PATH is not checked, as we do not differentiate between paths
     */

    /* The version MUST be the whole value: the length of the value was
     * used for the compare, so "1" and an empty value were version 13. */

    if ((sec_ver->value.length != strlen(OV_WEBSOCKET_VERSION)) ||
        (0 != memcmp(OV_WEBSOCKET_VERSION, sec_ver->value.start,
                     sec_ver->value.length))) {

        *out = ov_http_create_status_string(msg->config, msg->version, 426,
                                            OV_HTTP_UPGRADE_REQUIRED);

        if (*out) {
            ov_http_message_add_header_string(
                *out, OV_WEBSOCKET_KEY_SECURE_VERSION, OV_WEBSOCKET_VERSION);
            ov_http_message_set_content_length(*out, 0);
            ov_http_message_add_header_string(*out, OV_HTTP_KEY_CONNECTION,
                                              "close");
            ov_http_message_close_header(*out);
        }

        goto error;
    }

    if (ov_http_header_get(msg->header, msg->config.header.capacity,
                           OV_WEBSOCKET_KEY_SECURE_EXTENSION))
        ov_log_debug("Websocket request with extension set - "
                     " unsupported (ignoring extensions!)");

    if (ov_http_header_get(msg->header, msg->config.header.capacity,
                           OV_WEBSOCKET_KEY_SECURE_PROTOCOL))
        ov_log_debug("Websocket request with subprotocols set - "
                     " unsupported (ignoring subprotocols!)");

    /*  sec_key
     *
     *  MUST be a base64 encoded 16 byte value
     *  (24 bytes) */

    uint8_t decoded_key[24] = {0};
    uint8_t *decoded_ptr = decoded_key;
    size_t decoded_len = sizeof(decoded_key);

    if ((sec_key->value.length != 24) ||
        !ov_base64_decode(sec_key->value.start, sec_key->value.length,
                          &decoded_ptr, &decoded_len) ||
        (16 != decoded_len))
        goto error;

    if (!ov_websocket_generate_secure_accept_key(sec_key->value.start,
                                                 sec_key->value.length,
                                                 &accept_key, &accept_key_size))
        goto error;

    /* Create response */

    *out = ov_http_create_status_string(msg->config, msg->version, 101,
                                        OV_HTTP_SWITCH_PROTOCOLS);

    // no success without a complete response
    if (!*out)
        goto error;

    if (!ov_http_message_add_header_string(*out, OV_HTTP_KEY_UPGRADE,
                                           OV_WEBSOCKET_KEY) ||
        !ov_http_message_add_header_string(*out, OV_HTTP_KEY_CONNECTION,
                                           OV_HTTP_KEY_UPGRADE) ||
        !ov_http_message_add_header_string(*out, OV_WEBSOCKET_KEY_SECURE_ACCEPT,
                                           (char *)accept_key) ||
        !ov_http_message_close_header(*out)) {

        *out = ov_http_message_free(*out);
        goto error;
    }

    return true;
error:
    /* Keep *is_handshake as determined above: callers use it to distinguish
     * a malformed WebSocket upgrade from a normal HTTP GET request. */
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #CACHING
 *
 *      ------------------------------------------------------------------------
 */

void ov_websocket_enable_caching(size_t capacity) {

    ov_registered_cache_config cfg = {

        .capacity = capacity,
        .item_free = ov_websocket_frame_free_uncached,

    };

    // (NULL: the one which is there stays)
    ov_registered_cache *cache =
        ov_registered_cache_extend("websocket_frame", cfg);
    if (cache)
        atomic_store_explicit(&g_cache, cache, memory_order_release);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #CREATE
 *
 *      ------------------------------------------------------------------------
 */

static ov_websocket_frame_config config_init(ov_websocket_frame_config config) {

    if (0 == config.buffer.default_size)
        config.buffer.default_size = OV_WEBSOCKET_FRAME_DEFAULT_BUFFER_SIZE;
    if (0 == config.buffer.max_payload_bytes)
        config.buffer.max_payload_bytes =
            OV_WEBSOCKET_FRAME_DEFAULT_MAX_PAYLOAD_BYTES;
    return config;
}

/*----------------------------------------------------------------------------*/

static ov_websocket_frame *frame_create(ov_registered_cache *cache,
                                        ov_websocket_frame_config config) {

    ov_websocket_frame *frame = ov_registered_cache_get(cache);

    if (!frame) {

        frame = calloc(1, sizeof(ov_websocket_frame));
        if (!frame)
            goto error;

        frame->magic_byte = OV_WEBSOCKET_MAGIC_BYTE;
    }

    OV_ASSERT(ov_websocket_frame_cast(frame));
    frame->config = config;

    if (frame->buffer) {

        ov_buffer_clear(frame->buffer);

        if (frame->buffer->capacity < frame->config.buffer.default_size)
            if (!ov_buffer_extend(frame->buffer,
                                  frame->config.buffer.default_size -
                                      frame->buffer->capacity))
                goto error;

    } else {

        frame->buffer = ov_buffer_create(config.buffer.default_size);
        if (!frame->buffer)
            goto error;
    }

    return frame;
error:
    if (frame) {
        frame->buffer = ov_buffer_free_uncached(frame->buffer);
        frame = ov_data_pointer_free(frame);
    }
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_websocket_frame *
ov_websocket_frame_create(ov_websocket_frame_config config) {

    config = config_init(config);

    ov_websocket_frame *frame = frame_create(
        atomic_load_explicit(&g_cache, memory_order_acquire), config);

    if (!frame)
        return NULL;

    OV_ASSERT(ov_websocket_frame_cast(frame));
    OV_ASSERT(frame->buffer);
    return frame;
}

/*----------------------------------------------------------------------------*/

bool ov_websocket_frame_clear(ov_websocket_frame *data) {

    ov_websocket_frame *frame = ov_websocket_frame_cast(data);
    if (!frame)
        goto error;

    frame->opcode = 0;
    frame->state = OV_WEBSOCKET_FRAGMENTATION_NONE;
    frame->mask = NULL;
    frame->content = (ov_memory_pointer){0};

    if (frame->buffer) {

        if ((0 != frame->config.buffer.max_bytes_recache) &&
            (frame->buffer->capacity >
             frame->config.buffer.max_bytes_recache)) {
            frame->buffer = ov_buffer_free_uncached(frame->buffer);
        } else {
            ov_buffer_clear(frame->buffer);
        }
    }

    if (!frame->buffer)
        frame->buffer = ov_buffer_create(frame->config.buffer.default_size);

    // a frame without buffer is not cleared, but unusable
    if (!frame->buffer)
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* Free a pointer known to be a frame, without the magic byte check of the
 * public functions: used for the frames made in this file, whose release
 * clang-analyzer otherwise cannot follow (the magic byte is read by memcpy). */
static ov_websocket_frame *frame_free_uncached(ov_websocket_frame *frame) {

    if (!frame)
        return NULL;

    frame->opcode = 0;
    frame->state = OV_WEBSOCKET_FRAGMENTATION_NONE;
    frame->mask = NULL;
    frame->content = (ov_memory_pointer){0};

    frame->buffer = ov_buffer_free_uncached(frame->buffer);
    return ov_data_pointer_free(frame);
}

/*----------------------------------------------------------------------------*/

static ov_websocket_frame *frame_free(ov_websocket_frame *frame) {

    if (!frame)
        return NULL;

    frame->opcode = 0;
    frame->state = OV_WEBSOCKET_FRAGMENTATION_NONE;
    frame->mask = NULL;
    frame->content = (ov_memory_pointer){0};

    if (frame->buffer && (0 != frame->config.buffer.max_bytes_recache) &&
        (frame->buffer->capacity > frame->config.buffer.max_bytes_recache)) {
        frame->buffer = ov_buffer_free_uncached(frame->buffer);
    }

    frame->buffer = ov_buffer_free(frame->buffer);
    frame = ov_registered_cache_put(
        atomic_load_explicit(&g_cache, memory_order_acquire), frame);
    return frame_free_uncached(frame);
}

/*----------------------------------------------------------------------------*/

void *ov_websocket_frame_free(void *data) {

    ov_websocket_frame *frame = ov_websocket_frame_cast(data);
    if (!frame)
        return data;

    return frame_free(frame);
}

/*----------------------------------------------------------------------------*/

void *ov_websocket_frame_free_uncached(void *data) {

    ov_websocket_frame *frame = ov_websocket_frame_cast(data);
    if (!frame)
        return data;

    return frame_free_uncached(frame);
}

/*----------------------------------------------------------------------------*/

ov_websocket_frame *ov_websocket_frame_cast(void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) == OV_WEBSOCKET_MAGIC_BYTE)
        return (ov_websocket_frame *)data;

    return NULL;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      DE / ENCODING
 *
 *      ------------------------------------------------------------------------
 */

static ov_websocket_parser_state parse_payload_length(ov_websocket_frame *frame,
                                                      uint8_t **next) {

    /*
     *  This function will return SUCCESS if the length is set correct,
     *  and all bytes of the content are contained within the buffer.
     *
     *  If some bytes are missing, but the buffer is valid in terms of
     *  length parameter, the function will return PROGRESS.
     *
     *  If the length is wrong in terms of base framing of RFC 6455
     *  the function will return ERROR.
     *
     *  If some masking is used, this will shift the content start,
     *  so masking is part of length evaluation and included within this
     *  function.
     *
     *  ON SUCCESS:
     *
     *  frame->mask will point to mask within the frame buffer if used
     *  frame->content.start will point to content start within the frame buffer
     *  frame->content.length will contain the length of the content
     *
     *  If next is present it will point to the first byte
     *  after the frame content, which may be the next frame within the buffer
     *  e.g. due to io read of additional bytes.
     *
     */

    ov_websocket_parser_state state = OV_WEBSOCKET_PARSER_ERROR;

    if (!frame || !frame->buffer)
        goto error;

    if (frame->buffer->length < 2)
        return OV_WEBSOCKET_PARSER_PROGRESS;

    /*
     *  header is the length of the frame in front of the content:
     *  2 bytes, the extended payload length and the masking key.
     *
     *  Each byte is read once the buffer is known to contain it.
     */

    const uint8_t *start = frame->buffer->start;
    const size_t available = frame->buffer->length;

    size_t header = 2;
    uint64_t length = start[1] & 0x7F;

    if (length == 126) {

        if (available < 4)
            return OV_WEBSOCKET_PARSER_PROGRESS;

        header = 4;
        length = ((uint64_t)start[2] << 8) | (uint64_t)start[3];

        // the minimal number of bytes MUST be used for the length
        if (length < 126)
            goto error;

    } else if (length == 127) {

        if (available < 3)
            return OV_WEBSOCKET_PARSER_PROGRESS;

        // most significant bit must be 0
        if (start[2] & 0x80)
            goto error;

        if (available < 10)
            return OV_WEBSOCKET_PARSER_PROGRESS;

        header = 10;
        length = 0;

        /*
         *  Byte shift at copy level of the original buffer,
         *  independent of the host encoding (litte or big endian)
         */

        for (size_t i = 2; i < 10; i++) {
            length = (length << 8) | (uint64_t)start[i];
        }

        if (length < 0x10000)
            goto error;

        if (length > (uint64_t)INT64_MAX)
            goto error;
    }

    if ((0 != frame->config.buffer.max_payload_bytes) &&
        (length > frame->config.buffer.max_payload_bytes))
        goto error;

#if SIZE_MAX < UINT64_MAX
    /* 32 bit: a length beyond size_t was cut to its lower bits below (a
     * frame of 4 GiB + 10 was one of 10 bytes) */
    if (length > (uint64_t)SIZE_MAX)
        goto error;
#endif

    /* Masking used ? */

    if (start[1] & 0x80) {

        if (available < header + 4)
            return OV_WEBSOCKET_PARSER_PROGRESS;

        frame->mask = start + header;
        header += 4;
    }

    /*  A frame without content is valid with and without a mask, the
     *  masking key is contained, but masks nothing. A masked frame without
     *  content was an error. */

    frame->content.length = (size_t)length;
    frame->content.start = NULL;

    if (0 != length)
        frame->content.start = start + header;

    /*  All bytes of content received ? */

    if ((uint64_t)(available - header) < length)
        return OV_WEBSOCKET_PARSER_PROGRESS;

    if (next)
        *next = (uint8_t *)start + header + (size_t)length;

    state = OV_WEBSOCKET_PARSER_SUCCESS;

    return state;
error:
    return OV_WEBSOCKET_PARSER_ERROR;
}

/*----------------------------------------------------------------------------*/

/*
        Websocket frame

                 0                   1                   2                   3
         0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
        +-+-+-+-+-------+-+-------------+-------------------------------+
        |F|R|R|R| opcode|M| Payload len |    Extended payload length    |
        |I|S|S|S|  (4)  |A|     (7)     |             (16/64)           |
        |N|V|V|V|       |S|             |   (if payload len==126/127)   |
        | |1|2|3|       |K|             |                               |
        +-+-+-+-+-------+-+-------------+ - - - - - - - - - - - - - - - +
        |     Extended payload length continued, if payload len == 127  |
        + - - - - - - - - - - - - - - - +-------------------------------+
        |                               |Masking-key, if MASK set to 1  |
        +-------------------------------+-------------------------------+
        | Masking-key (continued)       |          Payload Data         |
        +-------------------------------- - - - - - - - - - - - - - - - +
        :                     Payload Data continued ...                :
        + - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - +
        |                     Payload Data continued ...                |
        +---------------------------------------------------------------+
*/

/*----------------------------------------------------------------------------*/

static ov_websocket_fragmentation_state
fragmentation_state(const uint8_t buffer) {

    bool fin = false;
    bool opcode = false;

    if (buffer & 0x80)
        fin = true;

    if (0 != (buffer & 0x0F))
        opcode = true;

    if (fin) {

        if (opcode)
            return OV_WEBSOCKET_FRAGMENTATION_NONE;

        return OV_WEBSOCKET_FRAGMENTATION_LAST;
    }

    if (opcode)
        return OV_WEBSOCKET_FRAGMENTATION_START;

    return OV_WEBSOCKET_FRAGMENTATION_CONTINUE;
}

/*----------------------------------------------------------------------------*/

ov_websocket_parser_state ov_websocket_parse_frame(ov_websocket_frame *frame,
                                                   uint8_t **next) {

    ov_websocket_parser_state state = OV_WEBSOCKET_PARSER_ERROR;

    if (!frame)
        goto error;

    if (!frame->buffer)
        goto error;

    if (!frame->buffer->start)
        goto error;

    if (frame->buffer->length == 0)
        goto error;

    /* Unset valued to be set */

    frame->mask = NULL;
    frame->content.start = NULL;
    frame->content.length = 0;

    /*  The first two bytes are checked as soon as they are received, some
     *  frame which is invalid is not waited for.
     *
     *  RSV1, RSV2 and RSV3 MUST be 0, as no extension is negotiated.
     *  (RFC 6455 5.2) */

    const uint8_t byte0 = frame->buffer->start[0];

    if (byte0 & 0x70)
        goto error;

    switch (0x0F & byte0) {

    case OV_WEBSOCKET_OPCODE_CONTINUATION:
    case OV_WEBSOCKET_OPCODE_TEXT:
    case OV_WEBSOCKET_OPCODE_BINARY:
    case OV_WEBSOCKET_OPCODE_CLOSE:
    case OV_WEBSOCKET_OPCODE_PING:
    case OV_WEBSOCKET_OPCODE_PONG:
        break;
    default:
        goto error;
    }

    if (byte0 & 0x08) {

        /*  Control frames MUST NOT be fragmented and MUST have a payload
         *  of 125 bytes or less. (RFC 6455 5.5) */

        if (!(byte0 & 0x80))
            goto error;

        if ((frame->buffer->length > 1) &&
            ((frame->buffer->start[1] & 0x7F) > 125))
            goto error;
    }

    state = parse_payload_length(frame, next);

    switch (state) {

    case OV_WEBSOCKET_PARSER_SUCCESS:
        break;

    case OV_WEBSOCKET_PARSER_PROGRESS:
        return state;

    default:
        goto error;
    }

    frame->opcode = 0x0F & byte0;
    frame->state = fragmentation_state(byte0);

    return OV_WEBSOCKET_PARSER_SUCCESS;

error:
    if (next && frame && frame->buffer)
        *next = frame->buffer->start;

    return OV_WEBSOCKET_PARSER_ERROR;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      DATA MASKING
 *
 *      ------------------------------------------------------------------------
 */

static bool generate_masking_key(uint8_t *buffer, size_t size) {

    if (!buffer || size < 4)
        return false;

    return ov_random_bytes_with_zeros(buffer, 4);
}

/*----------------------------------------------------------------------------*/

static bool mask_data(uint8_t *buffer, size_t size, const uint8_t *mask) {

    if (!buffer || size < 1 || !mask)
        goto error;

    uint8_t j = 0;

    for (size_t i = 0; i < size; i++) {
        j = i % 4;
        buffer[i] = buffer[i] ^ mask[j];
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_websocket_frame_unmask(ov_websocket_frame *frame) {

    if (!frame)
        goto error;

    // nothing to unmask without content (with and without a masking key)
    if (!frame->content.start || (0 == frame->content.length))
        goto done;

    if (frame->mask)
        return mask_data((uint8_t *)frame->content.start, frame->content.length,
                         frame->mask);
done:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_websocket_set_data(ov_websocket_frame *frame, const uint8_t *data,
                           size_t length, bool mask) {

    if (!frame)
        goto error;

    size_t required = 0;

    if (!data)
        length = 0;

    if (0 == length)
        data = NULL;

    /*  16 bit of length hold up to 0xffff bytes, including 0xffff: 64 bit
     *  were written for exactly 0xffff bytes, which is no valid frame, so
     *  the frame was refused by the parser below. */

    if (length < 126) {

        required = 2 + length;

    } else if (length <= 0xffff) {

        required = 4 + length;

    } else {

        if (length > (size_t)INT64_MAX - 14)
            goto error;

        required = 10 + length;
    }

    if (mask)
        required += 4;

    if (!frame->buffer) {

        frame->buffer = ov_buffer_create(required);
        if (!frame->buffer)
            goto error;

    } else if (frame->buffer->capacity < required) {

        /*  Byte 0 (FIN and opcode) is kept: ov_buffer_extend clears the
         *  buffer behind its length, which is 0 for a frame just created,
         *  so the opcode set was lost for content which did not fit. */

        uint8_t byte0 = 0;
        if (frame->buffer->start && (frame->buffer->capacity > 0))
            byte0 = frame->buffer->start[0];

        if (!ov_buffer_extend(frame->buffer,
                              required - frame->buffer->capacity))
            goto error;

        frame->buffer->start[0] = byte0;
    }

    if (!frame->buffer->start || (frame->buffer->capacity < required))
        goto error;

    // set buffer to empty do not change byte 0
    memset(frame->buffer->start + 1, 0, frame->buffer->capacity - 1);

    uint8_t *next = NULL;
    uint8_t *mask_start = NULL;

    uint8_t flag_mask = 0;
    if (mask)
        flag_mask = 0x80;

    // set length
    if (length < 126) {

        frame->buffer->start[1] = (uint8_t)(flag_mask | length);
        next = frame->buffer->start + 2;

    } else if (length <= 0xffff) {

        frame->buffer->start[1] = flag_mask | 126;
        frame->buffer->start[2] = (uint8_t)(length >> 8);
        frame->buffer->start[3] = (uint8_t)length;
        next = frame->buffer->start + 4;

    } else {

        uint64_t len64 = (uint64_t)length;
        frame->buffer->start[1] = flag_mask | 127;
        frame->buffer->start[2] = (uint8_t)(len64 >> 56);
        frame->buffer->start[3] = (uint8_t)(len64 >> 48);
        frame->buffer->start[4] = (uint8_t)(len64 >> 40);
        frame->buffer->start[5] = (uint8_t)(len64 >> 32);
        frame->buffer->start[6] = (uint8_t)(len64 >> 24);
        frame->buffer->start[7] = (uint8_t)(len64 >> 16);
        frame->buffer->start[8] = (uint8_t)(len64 >> 8);
        frame->buffer->start[9] = (uint8_t)len64;
        next = frame->buffer->start + 10;
    }

    if (mask) {

        if (!generate_masking_key(next, 4))
            goto error;

        mask_start = next;
        next += 4;
    }

    if (data && (0 != length)) {

        if (!memcpy(next, data, length))
            goto error;
    }

    // a frame without content has a masking key, but nothing to mask
    if (mask && (0 != length)) {

        if (!mask_data(next, length, mask_start))
            goto error;
    }

    /*  Reparse to frame and set correct buffer length */

    next = NULL;
    frame->buffer->length = frame->buffer->capacity;

    if (OV_WEBSOCKET_PARSER_SUCCESS != ov_websocket_parse_frame(frame, &next)) {
        frame->buffer->length = 0;
        goto error;
    }

    frame->buffer->length = (size_t)(next - frame->buffer->start);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_websocket_frame_shift_trailing_bytes(ov_websocket_frame *source,
                                             uint8_t *next,
                                             ov_websocket_frame **dest) {

    ov_websocket_frame *new = NULL;
    if (!source || !next || !dest)
        goto error;

    if (!source->buffer || !source->buffer->start)
        goto error;

    // next MUST point into the content of the buffer (or to its end)
    if (next < source->buffer->start)
        goto error;

    if ((size_t)(next - source->buffer->start) > source->buffer->length)
        goto error;

    new = ov_websocket_frame_create(source->config);
    if (!new)
        goto error;

    if (next == source->buffer->start + source->buffer->length)
        goto done;

    size_t len =
        source->buffer->length - ((size_t)(next - source->buffer->start));

    if (!ov_buffer_set(new->buffer, next, len))
        goto error;

    if (!memset(next, 0, len))
        goto error;

    source->buffer->length = ((size_t)(next - source->buffer->start));

done:
    *dest = new;
    return true;
error:
    new = frame_free(new);
    return false;
}
/*----------------------------------------------------------------------------*/

static size_t json_to_size_t(const ov_value *value) {

    if (!value || ov_value_is_null(value))
        return 0;

    const double d =
        ov_value_is_number(value) ? ov_value_get_number(value) : -1.0;

    if (!isfinite(d) || (d < 0.0) || (d >= (double)SIZE_MAX)) {
        ov_log_warning("websocket config: a limit is no valid number - the "
                       "default is used");
        return 0;
    }

    return (size_t)d;
}

/*----------------------------------------------------------------------------*/

ov_websocket_frame_config
ov_websocket_frame_config_from_value(const ov_value *value) {

    ov_websocket_frame_config out = {0};
    if (!value)
        goto error;

    ov_value *val = NULL;
    const ov_value *config = ov_value_object_get(value, OV_KEY_WEBSOCKET);
    if (!config)
        config = value;

    val = ov_value_object_get(config, OV_KEY_BUFFER);
    out.buffer.default_size =
        json_to_size_t(ov_value_object_get(val, OV_KEY_SIZE));
    out.buffer.max_bytes_recache =
        json_to_size_t(ov_value_object_get(val, OV_KEY_MAX_CACHE));
    out.buffer.max_payload_bytes =
        json_to_size_t(ov_value_object_get(val, "max_payload_bytes"));

    return out;
error:
    return (ov_websocket_frame_config){0};
}

/*----------------------------------------------------------------------------*/

ov_value *ov_websocket_frame_config_to_value(ov_websocket_frame_config config) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *item = NULL;

    out = ov_value_object();
    if (!out)
        goto error;

    val = ov_value_object();
    if (!ov_value_object_set(out, OV_KEY_BUFFER, val))
        goto error;

    item = val;
    val = NULL;

    val = ov_value_number((double)config.buffer.default_size);
    if (!ov_value_object_set(item, OV_KEY_SIZE, val))
        goto error;

    val = ov_value_number((double)config.buffer.max_bytes_recache);
    if (!ov_value_object_set(item, OV_KEY_MAX_CACHE, val))
        goto error;

    if (0 != config.buffer.max_payload_bytes) {
        val = ov_value_number((double)config.buffer.max_payload_bytes);
        if (!ov_value_object_set(item, "max_payload_bytes", val))
            goto error;
    }

    return out;
error:
    ov_value_free(val);
    ov_value_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_websocket_frame *
ov_websocket_frame_pop(ov_buffer **input,
                       const ov_websocket_frame_config *config,
                       ov_websocket_parser_state *state) {

    ov_websocket_frame *frame = NULL;
    ov_buffer *new_buffer = NULL;

    ov_websocket_parser_state s = OV_WEBSOCKET_PARSER_ERROR;

    if (!input || !config || !state)
        goto error;

    ov_buffer *buffer = ov_buffer_cast(*input);
    if (!buffer)
        goto error;

    if (0 == buffer->length) {
        *state = OV_WEBSOCKET_PARSER_PROGRESS;
        return NULL;
    }

    frame = calloc(1, sizeof(ov_websocket_frame));
    if (!frame)
        goto error;
    frame->magic_byte = OV_WEBSOCKET_MAGIC_BYTE;
    frame->config = config_init(*config);
    frame->buffer = buffer;

    uint8_t *next = NULL;

    s = ov_websocket_parse_frame(frame, &next);

    switch (s) {

    case OV_WEBSOCKET_PARSER_PROGRESS:
        frame->buffer = NULL;
        new_buffer = buffer;
        goto done;

    case OV_WEBSOCKET_PARSER_SUCCESS:
        break;

    default:
        goto error;
    }

    if (!next || (next < buffer->start) ||
        ((size_t)(next - buffer->start) > buffer->length))
        goto error;

    if (next == buffer->start + buffer->length)
        goto done;

    size_t len = buffer->length - (size_t)(next - buffer->start);
    new_buffer = ov_buffer_create(len);

    if (!new_buffer)
        goto error;

    if (!ov_buffer_set(new_buffer, next, len))
        goto error;

    memset(next, 0, len);

    frame->buffer->length = ((size_t)(next - frame->buffer->start));

done:
    *state = s;
    *input = new_buffer;
    return frame;

error:

    /*  On error *input is unchanged and still owned by the caller: the
     *  frame MUST NOT take the buffer with it. A failure behind a parsed
     *  frame freed the buffer *input still pointed to. */

    if (state)
        *state = OV_WEBSOCKET_PARSER_ERROR;

    if (frame)
        frame->buffer = NULL;

    new_buffer = ov_buffer_free(new_buffer);
    frame = frame_free(frame);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_websocket_frame *
ov_websocket_frame_pop_at(const ov_buffer *input, size_t *offset,
                          const ov_websocket_frame_config *config,
                          ov_websocket_parser_state *state) {

    ov_websocket_frame *frame = NULL;
    ov_buffer *own = NULL;

    if (state)
        *state = OV_WEBSOCKET_PARSER_ERROR;

    if (!input || !input->start || !offset || !config || !state ||
        (*offset > input->length))
        goto error;

    if (*offset == input->length) {
        *state = OV_WEBSOCKET_PARSER_PROGRESS;
        return NULL;
    }

    /* A view of the rest of the input (capacity 0: not owned) */

    ov_buffer view = {.magic_byte = OV_BUFFER_MAGIC_BYTE,
                      .start = input->start + *offset,
                      .length = input->length - *offset,
                      .capacity = 0};

    frame = calloc(1, sizeof(ov_websocket_frame));
    if (!frame)
        goto error;

    frame->magic_byte = OV_WEBSOCKET_MAGIC_BYTE;
    frame->config = config_init(*config);
    frame->buffer = &view;

    uint8_t *next = NULL;
    ov_websocket_parser_state s = ov_websocket_parse_frame(frame, &next);

    frame->buffer = NULL;

    if (OV_WEBSOCKET_PARSER_PROGRESS == s) {
        *state = s;
        return frame;
    }

    if ((OV_WEBSOCKET_PARSER_SUCCESS != s) || !next || (next <= view.start) ||
        ((size_t)(next - view.start) > view.length))
        goto error;

    size_t length = (size_t)(next - view.start);

    /* The frame within a buffer of its own, parsed again for the pointers
     * of the frame into it */

    own = ov_buffer_create(length);
    if (!own || !ov_buffer_set(own, view.start, length))
        goto error;

    frame->buffer = own;
    own = NULL;

    next = NULL;
    s = ov_websocket_parse_frame(frame, &next);

    if ((OV_WEBSOCKET_PARSER_SUCCESS != s) ||
        (next != frame->buffer->start + length))
        goto error;

    *offset += length;
    *state = OV_WEBSOCKET_PARSER_SUCCESS;
    return frame;

error:
    own = ov_buffer_free(own);
    frame = frame_free(frame);
    return NULL;
}
