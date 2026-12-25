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
        @file           ov_format_udp.h

        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

        UDP (RFC 768).

        Above an ipv4 or ipv6 format (or an ethernet_ip / linux_sll_ip
        dispatcher) only packets with IP protocol / next header 17 are taken.

        Checksums are not checked when reading (with checksum offload, the
        capture of a datagram sent has none), see ov_format_udp_checksum_valid.

        The format is read only: writing fails.

        ------------------------------------------------------------------------
*/
#ifndef OV_FORMAT_UDP_H
#define OV_FORMAT_UDP_H
/*----------------------------------------------------------------------------*/

#include "ov_format.h"
#include "ov_format_registry.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/** Format type identifier string for the UDP format. */
extern char const *OV_FORMAT_UDP_TYPE_STRING;

/*----------------------------------------------------------------------------*/

/*****************************************************************************
                                   Data types
 ****************************************************************************/

/** Parsed UDP datagram header fields (RFC 768). */
typedef struct {

    uint16_t source_port;      /**< Source UDP port in host byte order. */
    uint16_t destination_port; /**< Destination UDP port in host byte order. */

    uint16_t length_octets; /**< Total UDP header + payload length in octets. */
    uint16_t checksum;      /**< UDP checksum field from the datagram header. */

} ov_format_udp_header;
/* The layout is frozen: no member is added to it. */

/*****************************************************************************
                    INSTALL function for the format registry
 ****************************************************************************/

/** Register the UDP format handler in the given registry (or global if NULL). */
bool ov_format_udp_install(ov_format_registry *registry);

/*----------------------------------------------------------------------------*/

/**
 * Header of the datagram read last.
 * @return false if f is no udp format, or the last read of f failed /
 * nothing was read yet
 */
bool ov_format_udp_get_header(ov_format const *f, ov_format_udp_header *ext);

/*----------------------------------------------------------------------------*/

/**
 * Checks the checksum of the datagram read last, with the pseudo header of
 * the IPv4 / IPv6 packet it came in.
 * The octets are the ones when the datagram was read: its buffer is not used
 * here (it may be freed, changed, or replaced by ov_format_buffered_update by
 * now).
 * Over IPv4 a checksum of 0 means "none" and is valid, over IPv6 it is not.
 * @return true if it is right, false if not, no datagram was read or the
 * layer below is no IP
 */
bool ov_format_udp_checksum_valid(ov_format const *f);

/*----------------------------------------------------------------------------*/
#ifdef __cplusplus
}
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
