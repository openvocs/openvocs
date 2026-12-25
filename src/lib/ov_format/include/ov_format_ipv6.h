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
        @file           ov_format_ipv6.h

        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

        Bare minimum implementation of IPv6: hop-by-hop, routing and
        destination options extension headers are skipped, fragments are
        refused.

        The format is read only: writing fails.

        ------------------------------------------------------------------------
*/
#ifndef OV_FORMAT_IPV6_H
#define OV_FORMAT_IPV6_H
/*----------------------------------------------------------------------------*/

#include "ov_format.h"
#include "ov_format_registry.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#include <stdbool.h>
#include <stdlib.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Format type identifier string for the IPv6 format. */
extern char const *OV_FORMAT_IPV6_TYPE_STRING;

/*****************************************************************************
                                   Data types
 ****************************************************************************/

/** Parsed IPv6 packet header fields. */
typedef struct {

    uint8_t traffic_class; /**< Traffic Class (DSCP and ECN) field. */

    struct {

        uint32_t flow_label : 20;     /**< 20-bit IPv6 flow label. */
        uint32_t payload_length : 20; /**< Payload length in octets: of the
                                           payload after extensions (the
                                           field of the packet counts them
                                           too). */
    };

    uint8_t next_header; /**< Protocol identifier of the payload after extensions. */

    uint8_t hop_limit; /**< Remaining hop limit value. */

    uint8_t src_ip[16]; /**< Source IPv6 address octets. */
    uint8_t dst_ip[16]; /**< Destination IPv6 address octets. */

} ov_format_ipv6_header;
/* The layout is frozen: no member is added to it. */

/*****************************************************************************
                    INSTALL function for the format registry
 ****************************************************************************/

/** Register the IPv6 format handler in the given registry (or global if NULL). */
bool ov_format_ipv6_install(ov_format_registry *registry);
/*----------------------------------------------------------------------------*/

/**
 * Header of the packet read last. next_header is the type of the payload,
 * behind the extension headers which were skipped.
 * @return false if f is no ipv6 format, or the last read of f failed /
 * nothing was read yet
 */
bool ov_format_ipv6_get_header(ov_format const *f, ov_format_ipv6_header *ext);

/*----------------------------------------------------------------------------*/

/**
 * Prints the address as 8 groups of 4 hex digits, not shortened.
 * Without out_buf into a buffer of the calling thread, which the next call
 * in this thread overwrites.
 * @return out_buf, or 0 in case of error (out_buf_len 0 included)
 */
char *ov_format_ipv6_ip_to_string(uint8_t *ip, char *out_buf,
                                  size_t out_buf_len);

/*----------------------------------------------------------------------------*/

#ifdef __cplusplus
}
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
