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
        @file           ov_format_ethernet.h

        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

        Ethernet II frames (with VLAN tags), and a dispatcher to the IP
        version within.

        The format is read only: writing fails.

        ------------------------------------------------------------------------
*/
#ifndef OV_FORMAT_ETHERNET_H
#define OV_FORMAT_ETHERNET_H
/*----------------------------------------------------------------------------*/

#include "ov_format.h"
#include "ov_format_registry.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*----------------------------------------------------------------------------*/

/** Length of an Ethernet MAC address in octets. */
#define OV_FORMAT_ETHERNET_MAC_LEN_OCTETS 6

/** Format type identifier string for the Ethernet format. */
extern char const *OV_FORMAT_ETHERNET_TYPE_STRING;

/*----------------------------------------------------------------------------*/

/**
 * Can be given as argument to `ov_format_as("ethernet", ...)`
 * CRC might not be part of the ethernet frame, as seen in PCAP files.
 * By default, CRC is assumed to be there.
 */
typedef struct {

    bool crc_present : 1; /**< True if frames include a trailing 4-byte FCS. */

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
} ov_format_option_ethernet;

/*****************************************************************************
                                   Data types
 ****************************************************************************/

/** Parsed Ethernet II / IEEE 802.3 frame header fields. */
typedef struct {

    uint8_t src_mac[OV_FORMAT_ETHERNET_MAC_LEN_OCTETS]; /**< Source MAC address. */
    uint8_t dst_mac[OV_FORMAT_ETHERNET_MAC_LEN_OCTETS]; /**< Destination MAC address. */

    uint16_t type;   /**< EtherType value when `type_set` is true. */
    uint16_t length; /**< Payload length when `type_set` is false. */

    struct {

        bool type_set : 1; /**< True if `type` is set; false if `length` is set. */
    };

} ov_format_ethernet_header;
/* The layout is frozen: no member is added to it. */

/*****************************************************************************
                    INSTALL function for the format registry
 ****************************************************************************/

/** Register the Ethernet format handler in the given registry (or global if NULL). */
bool ov_format_ethernet_install(ov_format_registry *registry);

/*----------------------------------------------------------------------------*/

/**
 * Header of the frame read last.
 * @return false if f is no ethernet format, or the last read of f failed /
 * nothing was read yet
 */
bool ov_format_ethernet_get_header(ov_format const *f,
                                   ov_format_ethernet_header *ext);

/*----------------------------------------------------------------------------*/

/**
 * The FCS of the frame read last, as a number (on the wire it is sent least
 * significant octet first).
 * Compare it with ov_format_ethernet_calculate_crc32().
 * @return 0 if there is none (crc_present false) or in case of error
 */
uint32_t ov_format_ethernet_get_crc32(ov_format const *f);

/*----------------------------------------------------------------------------*/

/**
 * CRC-32 of the frame read last: over all of the frame but its FCS. Without
 * an FCS (crc_present false) over all of the frame.
 * @return 0 in case of error
 */
uint32_t ov_format_ethernet_calculate_crc32(ov_format const *f);

/*****************************************************************************
                                 OTHER HELPERS
 ****************************************************************************/

/**
 * Prints the MAC as "01:23:45:67:89:ab".
 * Without out_string into a buffer of the calling thread, which the next call
 * in this thread overwrites.
 * @return out_string, or 0 in case of error (out_len 0 included)
 */
char *ov_format_ethernet_mac_to_string(uint8_t *mac, char *out_string,
                                       size_t out_len);

/*****************************************************************************
                     Dispatcher for encapsulated protocols
 ****************************************************************************/

/** Format type identifier string for the Ethernet-to-IP dispatcher format. */
extern char const *OV_FORMAT_ETHERNET_DISPATCHER_TYPE_STRING;

/**
 * ov_format_as(f, "ethernet_ip", ...) creates a new format that dispatches to
 * the protocols encapsulated in ethernet. f is the format below ethernet (e.g.
 * "pcap"), the ethernet format is created by the dispatcher itself.
 *
 * Will act as if it was the encapsulated protocol, e.g. ipv4 or ipv6 .
 *
 * ov_format_payload_read_chunk(ethernet_dispatcher, 0)
 * returns as if it was called on the appropriate encapsulated protocol format.
 *
 * ov_format_get(dispatcher, "ethernet") gives the ethernet format within,
 * ov_format_get(dispatcher, "ipv4") the ipv4 format if the current frame was
 * IPv4 (ipv6 alike).
 *
 * The same for a linux SLL (cooked capture) frame: ov_format_as(f,
 * "linux_sll_ip", ov_format_option_linux_sll *) dispatches by the protocol
 * type of the SLL header, ov_format_get(dispatcher, "linux_sll") gives the
 * linux_sll format within.
 *
 * Installs both "ethernet_ip" and "linux_sll_ip".
 *
 * BEWARE: To use OV_FORMAT_ETHERNET_DISPATCHER_TYPE_STRING format,
 *         "ethernet", "ipv4" and "ipv6" formats are required to be installed
 *         as well, for OV_FORMAT_LINUX_SLL_DISPATCHER_TYPE_STRING "linux_sll",
 *         "ipv4" and "ipv6"!
 */
bool ov_format_ethernet_dispatcher_install(ov_format_registry *registry);

/*----------------------------------------------------------------------------*/

/** Format type identifier string for the Linux SLL-to-IP dispatcher format. */
extern char const *OV_FORMAT_LINUX_SLL_DISPATCHER_TYPE_STRING;

/*----------------------------------------------------------------------------*/

/**
 * The format which read the IP packet of the current frame: the ipv4 or ipv6
 * format within the dispatcher f.
 * @return 0 if f is no dispatcher, or the current frame was no IP packet
 */
ov_format const *
ov_format_ethernet_dispatcher_get_network_layer(ov_format const *f);

/*----------------------------------------------------------------------------*/

#ifdef __cplusplus
}
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
