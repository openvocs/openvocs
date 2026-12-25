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
        @file           ov_format_pcap.h

        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

        The PCAP file format as used by libpcap, tcpdump(1) and wireshark

        See https://wiki.wireshark.org/Development/LibpcapFileFormat

        Version 2.0 to 2.4, timestamps in microseconds or nanoseconds.
        Records with more octets stored than snaplen (if not 0) or than the
        packet had are refused (as libpcap and Wireshark do).

        The format is read only: writing fails, and so does creating it on
        a format opened for writing.

        or, for the PCAPng:
        See http://xml2rfc.tools.ietf.org/cgi-bin/xml2rfc.cgi?url=https://raw.githubusercontent.com/pcapng/pcapng/master/draft-gharris-opsawg-pcap.xml&modeAsFormat=html/ascii&type=ascii#rfc.section.3

        ------------------------------------------------------------------------
*/
#ifndef OV_FILE_PCAP_H
#define OV_FILE_PCAP_H

#include "ov_format.h"
#include "ov_format_registry.h"

#include <stdbool.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/** Format type identifier string for the PCAP format. */
extern char const *OV_FORMAT_PCAP_TYPE_STRING;

/*****************************************************************************
                             Data link layer types
 ****************************************************************************/

/*
 * See https://www.tcpdump.org/linktypes.html
 */

/** PCAP link-layer header type for IEEE 802.3 Ethernet frames. */
#define OV_FORMAT_PCAP_LINKTYPE_ETHERNET 1
/** PCAP link-layer header type for Linux "cooked" capture (SLL v1). */
#define OV_FORMAT_PCAP_LINKTYPE_LINUX_SLL 113
/** PCAP link-layer header type for Linux "cooked" capture v2 (SLL2). */
#define OV_FORMAT_PCAP_LINKTYPE_LINUX_SLL2 276

/*****************************************************************************
                                   Data types
 ****************************************************************************/

/** Parsed global header of a PCAP capture file. */
typedef struct {

    bool bytes_swapped; /**< True if capture file byte order differs from host. */

    /** True if packet timestamp fractions are in nanoseconds (magic 0xa1b23c4d)
     * rather than microseconds. */
    bool nanoseconds;

    uint16_t version_major; /**< PCAP format major version number. */
    uint16_t version_minor; /**< PCAP format minor version number. */

    int32_t thiszone;        /**< GMT to local correction in seconds. */
    uint32_t sigfigs;        /**< Timestamp accuracy (significant figures). */
    uint32_t snaplen;        /**< Maximum captured packet length in octets. */
    uint32_t data_link_type; /**< Link-layer type ('network'), one of OV_FORMAT_PCAP_LINKTYPE_*. */

} ov_format_pcap_global_header;
/* The layout is frozen: no member is added to it. */

/** Parsed per-packet record header in a PCAP capture file. */
typedef struct {

    uint32_t timestamp_secs; /**< Capture timestamp whole seconds since epoch. */

    /** Fraction of the second in microseconds, whatever the resolution of the
     * file is (timestamp_nsecs / 1000). */
    uint32_t timestamp_usecs;

    /** Fraction of the second in nanoseconds (1000 * timestamp_usecs for
     * microsecond-resolution files). */
    uint32_t timestamp_nsecs;

    uint32_t length_stored_bytes; /**< Number of octets actually saved in file. */
    uint32_t length_origin_bytes; /**< Original length of the packet on the wire. */

} ov_format_pcap_packet_header;
/* The layout is frozen: no member is added to it. */

/*****************************************************************************
                    INSTALL function for the format registry
 ****************************************************************************/

/** Register the PCAP format handler in the given registry (or global if NULL). */
bool ov_format_pcap_install(ov_format_registry *registry);

/*****************************************************************************
                            PCAP SPECIFIC functions
 ****************************************************************************/

/** Retrieve the parsed global PCAP header for format `f` into `hdr`. */
bool ov_format_pcap_get_global_header(ov_format const *f,
                                      ov_format_pcap_global_header *hdr);

/*----------------------------------------------------------------------------*/

/**
 * Header of the packet read last.
 * @return false if f is no pcap format, or the last read of f failed /
 * nothing was read yet
 */
bool ov_format_pcap_get_current_packet_header(
    ov_format const *f, ov_format_pcap_packet_header *hdr);

/*----------------------------------------------------------------------------*/

/**
 * Why the last read of f gave no packet: true if the file ended where a
 * record ends (nothing left to read, no error), false if a record was
 * refused or cut off - or if the last read gave a packet, nothing was read
 * yet or f is no pcap format.
 * A record which is refused is skipped, the next read is the record behind
 * it: `while (packet || !ov_format_pcap_end_reached(f))` reads all there is.
 */
bool ov_format_pcap_end_reached(ov_format const *f);

/*----------------------------------------------------------------------------*/

/** Print a human-readable summary of `hdr` to stream `f`. */
int ov_format_pcap_print_global_header(FILE *f,
                                       ov_format_pcap_global_header *hdr);

/*----------------------------------------------------------------------------*/

/**
 * Creates the format which reads the IP packets of the frames of the link
 * layer the pcap header names: "ethernet_ip" for ethernet, "linux_sll_ip"
 * for linux SLL and SLL2 (see ov_format_ethernet.h). It reads IPv4 and IPv6,
 * and ov_format_get() finds the link layer format and the IP format of the
 * current packet within.
 * @return 0 if the link layer is not supported
 */
ov_format *ov_format_pcap_create_network_layer_format(ov_format *pcap);

/*----------------------------------------------------------------------------*/
#ifdef __cplusplus
}
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
