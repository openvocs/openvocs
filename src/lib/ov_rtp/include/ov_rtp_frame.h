/***

    Copyright   2016    German Aerospace Center DLR e.V.,
                        German Space Operations Center (GSOC)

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

***/ /**

     \file               ov_rtp_frame.h
     @author         Michael Beer
     \date               2017-08-08

     \ingroup            ov_rtp

     \brief              Definition of RTP of RFC 3550

     You can safely cast an ov_rtp_frame to ov_rtp_frame_expansion pointers.

 **/

#ifndef ov_rtp_frame_h
#define ov_rtp_frame_h

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include <ov_base/ov_utils.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*---------------------------------------------------------------------------*/

/**
 * Denotes 'MSID does not matter
 */
#define OV_RTP_MSID_ANY 0

/** Minimum length of an RTP header in bytes (12 bytes per RFC 3550). */
extern const size_t RTP_HEADER_MIN_LENGTH;

/** Maximum number of CSRC identifiers allowed in an RTP header (4-bit count). */
#define RTP_MAX_NUMBER_OF_CSRC_IDS ((uint64_t)((1 << 4) - 1))
/** Minimum RTP padding length in octets (one octet for the padding count). */
#define RTP_PADDING_MIN_LENGTH 1
/** Default RTP payload type value. */
#define OV_RTP_PAYLOAD_TYPE_DEFAULT 0

/**
 * RTP protocol version values.
 */
enum ov_rtp_version_enum {
    RTP_VERSION_2 = 2,      /**< RTP version 2 (RFC 3550). */
    RTP_VERSION_1 = 1,      /**< Legacy RTP version 1. */
    RTP_VERSION_INVALID = 0 /**< Invalid or unset RTP version. */
};

/** RTP protocol version type. */
typedef enum ov_rtp_version_enum ov_rtp_version;
typedef struct ov_rtp_frame_expansion_struct ov_rtp_frame_expansion;
typedef struct ov_rtp_frame_struct ov_rtp_frame;
/** 7-bit RTP payload type identifier. */
typedef uint8_t ov_rtp_payload_type;

/******************************************************************************
 *    RTP FRAME STRUCT
 ******************************************************************************/

/**
 * Represents an RTP frame in memory.
 *
 * This is a mere shell for its data - the pointers contained herein are not
 * managed in any way: No method will attempt to perform a deep copy of this
 * frame!
 *
 * This struct is intended as a simple shell wrapping references to the actual
 * data to easily transfer frame data to functions, e.g.:
 *
 * ov_rtp_frame_encode( (ov_rtp_frame_expansion) {
 *                       .version         = RTP_VERSION_2,
 *                       .payload.data    = payload,
 *                       .payload.length  = 143,
 *                       .ssrc            = ssrc,
 *                       .timestamp       = timestamp,
 *                       .sequence_number = seq,
 * });
 *
 *
 * The layout is frozen: no member is added within version 4.
 */
struct ov_rtp_frame_expansion_struct {

    ov_rtp_version version; /**< RTP protocol version. */

    /**
     * It might seem as if padding/extension bits were redundand
     * since there is the padding length etc as well.
     * But: There might be ONE SINGLE padding byte which is then
     * determined to contain exactly 0x01.
     * This case is tricky and might be reflected by including
     * the length encoding last byte into the padding data array
     * (Which is nasty - if you want to pad with 2 zeroes, you dont
     * want to hand in an array containing {0, 0, 3}, and,
     * we would have to handle the case of {0, 0, 2} etc.).
     * When padding, you either want to
     * (1) increase the frame size to a certain size -> you dont care about
     *     the padding data.
     * (2) You want to store additional data in the padding area ->
     *     You dont want to fiddle with the last, length encoding byte
     *
     * Padding is tricky in any ways, we deal with it this way:
     * 1. If you want certain data being appended to the payload as padding,
     *    hand it over in padding.data / padding.length and set the
     *    padding bit. The actual padding will be 1 more byte (the
     *    length encoding byte).
     * 2. If you want pad EXACTLY one single byte, this byte will be the
     *    length encoding byte. No need to hand over additional padding
     * data.
     *    Just set the padding bit and set the padding length to zero.
     *
     * Again, padding is tricky. Sorry!
     */
    bool padding_bit;
    /**
     * For reasons similar to the ones stated for the padding bit,
     * this bit is necessary as well...
     * (hint: The extension might consist of the header only,
     *  and the 0 is a valid value for 'type'...)
     */
    bool extension_bit;

    bool marker_bit; /**< RTP marker bit (M). */

    uint8_t payload_type; /**< RTP payload type (PT). */

    uint16_t sequence_number; /**< RTP packet sequence number. */

    uint32_t timestamp; /**< RTP sampling timestamp. */
    uint32_t ssrc;      /**< Synchronization source (SSRC) identifier. */

    uint8_t csrc_count; /**< Number of contributing source (CSRC) identifiers. */
    uint32_t *csrc_ids; /**< Array of CSRC identifiers (csrc_count entries). */

    /** RTP payload data view. */
    struct rtp_payload_t {
        size_t length; /**< Payload length in bytes. */
        uint8_t *data; /**< Pointer to payload bytes. */
    } payload; /**< Payload section of the RTP frame. */

    /** RTP padding data view. */
    struct rtp_padding_t {
        size_t length; /**< Padding data length in bytes (excluding trailing count octet). */
        uint8_t *data; /**< Pointer to padding bytes. */
    } padding; /**< Optional padding section of the RTP frame. */

    /** RTP header extension view. */
    struct rtp_extension_t {
        uint16_t type;          /**< Profile-specific extension header type identifier. */
        size_t length;          /**< Extension data length in bytes. */
        size_t allocated_bytes; /**< Max capacity of data (0 = non-owning/read-only, non-zero = owned buffer to free). */
        uint8_t *data;          /**< Pointer to header extension data bytes. */
    } extension; /**< Optional RTP header extension section. */
};

/*---------------------------------------------------------------------------*/

/**
 * Represents a parsed RTP frame.
 * This is basically an RTP frame, but with its byte representation
 * cached.
 * The actual frame struct is the field parsed. It keeps onpy pointers to
 * the bytes array.
 * DONT FREE ANYTHING IN PARSED!
 *
 *    0                   1                   2                   3
 *    0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
 *    Byte 1         | Byte 2        | Byte 3        | Byte 4
 *   +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
 *   |V=2|P|X|  CC   |M|     PT      |       sequence number         |
 *   +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
 *   |                           timestamp                           |
 *   +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
 *   |           synchronization source (SSRC) identifier            |
 *   +=+=+=+=+=+=+=+=+=+=+=+=+=+=+=+=+=+=+=+=+=+=+=+=+=+=+=+=+=+=+=+=+
 *   |            contributing source (CSRC) identifiers             |
 *   |                             ....                              |
 *   +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
 *
 *   You can safely cast a pointer to ov_rtp_frame to a pointer to
 *   ov_rtp_frame_extension, i.e. you can safely pass a pointer to
 *   an ov_rtp_frame to a function expecting a ov_rtp_frame_extension.
 *
 * The layout is frozen: no member is added within version 4.
 */
struct ov_rtp_frame_struct {

    ov_rtp_frame_expansion expanded; /**< Parsed RTP header and payload view pointing into bytes.data. */

    /**
     * Contains the byte encoding of the RTP data ready to be sent over the
     * net e.g.
     */
    struct {

        size_t allocated_bytes; /**< Allocated capacity of the data buffer in bytes. */
        size_t length;          /**< Number of valid encoded RTP bytes in data. */
        uint8_t *data;          /**< Encoded wire-format RTP packet bytes. */

    } bytes; /**< Wire-format byte buffer backing the RTP frame. */

    ov_rtp_frame *(*copy)(ov_rtp_frame const *self); /**< Function pointer to deep-copy this frame. */
    ov_rtp_frame *(*free)(ov_rtp_frame *self);       /**< Function pointer to free this frame. */
};

/******************************************************************************
 *                                  CACHING
 ******************************************************************************/

/**
 * Enable internal object caching for RTP frames up to the given capacity.
 */
void ov_rtp_frame_enable_caching(size_t capacity);

/******************************************************************************
 *
 *
 *  Constructors
 *
 ******************************************************************************/

/**
 * This function has no intrinsic logic,
 * i.e. padding bit will be encoded independently of presence of padding data.
 * This has been an explicit design decision - dont fiddle with this function to
 * include logic that does not belong in here!
 */
ov_rtp_frame *ov_rtp_frame_encode(const ov_rtp_frame_expansion *input_frame);

/**
 * Creates a frame by parsing the bytes in raw.
 * The bytes are copied: the caller keeps `bytes`, and may free or reuse it.
 *
 * @return the frame, to be freed with ov_rtp_frame_free. NULL if the bytes are
 *         no valid RTP frame, or without memory.
 */
ov_rtp_frame *ov_rtp_frame_decode(const uint8_t *bytes, const size_t length);

/*----------------------------------------------------------------------------*/

/**
 * Free an RTP frame and return NULL.
 */
ov_rtp_frame *ov_rtp_frame_free(ov_rtp_frame *frame);

/******************************************************************************
 *
 *  Additional functions
 *
 ******************************************************************************/

/**
 * Write a human-readable dump of an expanded RTP frame to stream.
 */
bool ov_rtp_frame_dump(const ov_rtp_frame_expansion *frame, FILE *stream);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_rtp_frame_h */
