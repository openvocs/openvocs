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
        @file           ov_format_rtp.h

        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

        RTP (RFC 3550), version 2.

        RTCP multiplexed with RTP (RFC 5761: second octet 192 - 223) is
        refused.

        All getters give what belongs to the frame read last. Pointers point
        into that frame, and are valid until the next read.

        The format is read only: writing fails.

        ------------------------------------------------------------------------
*/
#ifndef OV_FORMAT_RTP_H
#define OV_FORMAT_RTP_H
/*----------------------------------------------------------------------------*/

#include "ov_format.h"
#include "ov_format_registry.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/** Format type identifier string for the RTP format. */
extern char const *OV_FORMAT_RTP_TYPE_STRING;

/*****************************************************************************
                                   Data types
 ****************************************************************************/

/** Parsed fixed RTP header fields (RFC 3550). */
typedef struct {

    struct {

        unsigned version : 2;      /**< RTP protocol version (2). */
        unsigned marker : 1;       /**< Marker bit. */
        unsigned payload_type : 7; /**< 7-bit RTP payload type identifier. */
    };

    uint16_t sequence_number; /**< 16-bit RTP packet sequence number. */
    uint32_t timestamp;       /**< 32-bit RTP media timestamp. */
    uint32_t ssrc;            /**< 32-bit synchronization source identifier. */

} ov_format_rtp_header;
/* The layout is frozen: no member is added to it. */

/*----------------------------------------------------------------------------*/

/** List of contributing source (CSRC) identifiers parsed from an RTP header. */
typedef struct {

    struct {

        unsigned num : 4; /**< Number of valid CSRC entries in `ids` (0..15). */
    };

    uint32_t ids[15]; /**< Array of contributing source (CSRC) identifiers. */

} ov_format_rtp_contributing_sources;
/* The layout is frozen: no member is added to it. */

/*----------------------------------------------------------------------------*/

/** Parsed RTP header extension (RFC 3550 Section 5.3.1). */
typedef struct {

    uint16_t id; /**< Profile-specific 16-bit extension header identifier. */

    /** Length of the payload as in the header, in units of 4 octets. */
    uint16_t length_4_octets;

    /** Length of the payload in octets (4 * length_4_octets). */
    size_t length_octets;

    /** Payload of the extension within the frame, at any alignment, in
     * network byte order as received. */
    uint8_t const *payload;

} ov_format_rtp_extension_header;
/* The layout is frozen: no member is added to it. */

/*****************************************************************************
                    INSTALL function for the format registry
 ****************************************************************************/

/** Register the RTP format handler in the given registry (or global if NULL). */
bool ov_format_rtp_install(ov_format_registry *registry);

/*----------------------------------------------------------------------------*/

/**
 * Header of the frame read last.
 * @return false if f is no rtp format, or the last read of f failed /
 * nothing was read yet.
 * A frame without payload (e.g. padding only) gives no payload when read, but
 * its header - this tells it from a frame which could not be read.
 */
bool ov_format_rtp_get_header(ov_format const *f, ov_format_rtp_header *ext);

/*----------------------------------------------------------------------------*/

/**
 * If none were set, csrcs-> num == 0
 * @return false if f is no rtp format, or the last read of f failed /
 * nothing was read yet
 */
bool ov_format_rtp_get_contributing_sources(
    ov_format const *f, ov_format_rtp_contributing_sources *csrcs);

/*----------------------------------------------------------------------------*/

/**
 * ext->payload points into the frame read last.
 * @return false if none is present in current rtp frame (or the last read
 * failed)
 */
bool ov_format_rtp_get_extension_header(ov_format const *f,
                                        ov_format_rtp_extension_header *ext);

/*----------------------------------------------------------------------------*/

/**
 * Padding of the frame read last.
 *
 * BEWARE: Due to RTP spec, the last octet of the padding contains the  number
 * of padding octets incl. the number octet...
 *
 * padding->start points into the frame read last, valid until the next read:
 * nothing to free.
 *
 * @return true if the frame has padding, false if not or in case of error
 * (padding is all 0 then)
 */
bool ov_format_rtp_get_padding(ov_format const *f, ov_buffer *padding);

/*----------------------------------------------------------------------------*/
#ifdef __cplusplus
}
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
