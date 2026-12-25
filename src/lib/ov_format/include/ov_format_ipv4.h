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
        @file           ov_format_ipv4.h

        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

        IPv4 (RFC 791). Fragments are refused.

        A total length of 0 (as in captures of packets segmented (TSO) or
        merged (LRO/GRO) by the network card) is taken as "all that is
        there": the header keeps total_length_octets 0, the payload is all of
        what the layer below gave.

        Checksums are not checked when reading (with checksum offload, the
        capture of a packet sent has none), see ov_format_ipv4_checksum_valid.

        The format is read only: writing fails.

        ------------------------------------------------------------------------
*/
#ifndef OV_FORMAT_IPV4_H
#define OV_FORMAT_IPV4_H
/*----------------------------------------------------------------------------*/

#include "ov_format.h"
#include "ov_format_registry.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/** Format type identifier string for the IPv4 format. */
extern char const *OV_FORMAT_IPV4_TYPE_STRING;

/*****************************************************************************
                                   Data types
 ****************************************************************************/

/** Parsed IPv4 packet header fields. */
typedef struct {

    uint8_t src_ip[4]; /**< Source IPv4 address octets. */
    uint8_t dst_ip[4]; /**< Destination IPv4 address octets. */

    size_t header_length_octets;  /**< IPv4 header length in octets. */
    uint16_t total_length_octets; /**< Total IPv4 packet length in octets. */
    uint8_t protocol;             /**< Encapsulated protocol number (e.g. 17 for UDP). */
    uint8_t time_to_live;         /**< Packet Time-To-Live (TTL) value. */

    uint16_t header_checksum; /**< Header checksum field from the packet. */

} ov_format_ipv4_header;
/* The layout is frozen: no member is added to it. */

/*****************************************************************************
                    INSTALL function for the format registry
 ****************************************************************************/

/** Register the IPv4 format handler in the given registry (or global if NULL). */
bool ov_format_ipv4_install(ov_format_registry *registry);

/*----------------------------------------------------------------------------*/

/**
 * Header of the packet read last.
 * @return false if f is no ipv4 format, or the last read of f failed /
 * nothing was read yet
 */
bool ov_format_ipv4_get_header(ov_format const *f, ov_format_ipv4_header *ext);

/*----------------------------------------------------------------------------*/

/**
 * Checks the header checksum of the packet read last: the octets as they were
 * when the packet was read, its buffer is not used here (it may be freed,
 * changed, or replaced by ov_format_buffered_update by now).
 * @return true if it is right, false if not or no packet was read
 */
bool ov_format_ipv4_checksum_valid(ov_format const *f);

/*----------------------------------------------------------------------------*/

/**
 * Prints the address as "1.2.3.4".
 * Without out_buf into a buffer of the calling thread, which the next call
 * in this thread overwrites.
 * @return out_buf, or 0 in case of error (out_buf_len 0 included)
 */
char *ov_format_ipv4_ip_to_string(uint8_t *ip, char *out_buf,
                                  size_t out_buf_len);

/*----------------------------------------------------------------------------*/
#ifdef __cplusplus
}
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
