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
        @file           ov_format_linux_sll.h

        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

        Format for the libpcap Linux SLL pseudo link layer protocol
        see https://www.tcpdump.org/linktypes/LINKTYPE_LINUX_SLL.html
        and its version 2
        see https://www.tcpdump.org/linktypes/LINKTYPE_LINUX_SLL2.html

        The format is read only: writing fails.

        ------------------------------------------------------------------------
*/
#ifndef OV_FORMAT_LINUX_SLL_H
#define OV_FORMAT_LINUX_SLL_H
/*----------------------------------------------------------------------------*/

#include "ov_format.h"
#include "ov_format_registry.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/** Format type identifier string for the Linux SLL format. */
extern char const *OV_FORMAT_LINUX_SLL_TYPE_STRING;

/*****************************************************************************
                                   Data types
 ****************************************************************************/

/**
 * Can be given as argument to `ov_format_as("linux_sll", ...)` and
 * `ov_format_as("linux_sll_ip", ...)`.
 * version 2 is LINKTYPE_LINUX_SLL2 (a header of 20 octets), 1 or 0 (default)
 * LINKTYPE_LINUX_SLL (16 octets).
 */
typedef struct {

    uint8_t version; /**< SLL header version (0 or 1 for SLL, 2 for SLL2). */

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
} ov_format_option_linux_sll;

/*----------------------------------------------------------------------------*/

/** Parsed Linux SLL / SLL2 cooked-capture link-layer header. */
typedef struct {

    uint16_t packet_type; /**< Packet direction/type (host, broadcast, multicast, etc.). */
    uint16_t arphrd_type; /**< Linux ARPHRD hardware address type. */

    uint16_t link_layer_address_length; /**< Valid length of `link_layer_address`. */
    uint8_t link_layer_address[8];      /**< Up to 8 octets of link-layer address. */

    /** The ethertype of the payload, e.g. 0x0800 for IPv4. */
    uint16_t protocol_type;

    /** Network interface index (only present in version 2, 0 otherwise). */
    uint32_t interface_index;

} ov_format_linux_sll_header;
/* The layout is frozen: no member is added to it. */

/*****************************************************************************
                    INSTALL function for the format registry
 ****************************************************************************/

/** Register the Linux SLL format handler in the given registry (or global if NULL). */
bool ov_format_linux_sll_install(ov_format_registry *registry);

/*----------------------------------------------------------------------------*/

/**
 * Header of the frame read last.
 * @return false if f is no linux_sll format, or the last read of f failed /
 * nothing was read yet
 */
bool ov_format_linux_sll_get_header(ov_format const *f,
                                    ov_format_linux_sll_header *header);

/*----------------------------------------------------------------------------*/
#ifdef __cplusplus
}
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
