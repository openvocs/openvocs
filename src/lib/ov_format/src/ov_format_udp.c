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

        @author         Michael J. Beer, DLR/GSOC

        ------------------------------------------------------------------------
*/

#include "../include/ov_format_udp.h"
#include "../include/ov_format_ethernet.h"
#include "../include/ov_format_ipv4.h"
#include "../include/ov_format_ipv6.h"

#include <arpa/inet.h>
#include <ov_arch/ov_byteorder.h>
#include <ov_base/ov_utils.h>

/*----------------------------------------------------------------------------*/

char const *OV_FORMAT_UDP_TYPE_STRING = "udp";

static const uint32_t UDP_MAGIC_BYTES = 0xB2ABCF;

/*----------------------------------------------------------------------------*/

static const size_t INT_HEADER_LENGTH = sizeof(uint16_t) * 4;

static const uint8_t IP_PROTOCOL_UDP = 17;

/*----------------------------------------------------------------------------*/

typedef struct {

    uint32_t magic_bytes;
    ov_format_udp_header header;

    /* For the checksum: whether it was right when the datagram was read,
     * the IP version (0 if the layer below is no IP) and the addresses of
     * the pseudo header */
    bool checksum_valid;
    unsigned ip_version;
    uint8_t src_ip[16];
    uint8_t dst_ip[16];

    /* The last read gave a datagram - all above belongs to it */
    bool valid;

    /* The IPv4 packet below has a total length of 0 (a capture of TSO /
     * GRO): all its frame is its payload, padding of the frame included */
    bool ip_length_unknown;

} udp_data;

/*----------------------------------------------------------------------------*/

static udp_data *as_udp_data(void *data) {

    if (0 == data)
        return 0;

    if (UDP_MAGIC_BYTES != ov_magic_u32(data))
        return 0;

    return (udp_data *)data;
}

/*----------------------------------------------------------------------------*/
/* Read without a cast: the octets of a frame are not aligned */
static uint16_t rd16(uint8_t const *ptr) {

    uint16_t value = 0;
    memcpy(&value, ptr, sizeof(value));
    return ntohs(value);
}

/*----------------------------------------------------------------------------*/

/* may_be_padded: the layer below does not know the end of the datagram,
 * what is there behind the length of the UDP header is padding */
static bool get_udp_header_unsafe(ov_format_udp_header *out, uint8_t **rd_ptr,
                                  size_t *length, bool may_be_padded) {

    OV_ASSERT(0 != out);
    OV_ASSERT(0 != rd_ptr);
    OV_ASSERT(0 != *rd_ptr);
    OV_ASSERT(0 != length);
    OV_ASSERT(0 != length);

    ov_format_udp_header hdr = {0};

    if (*length < INT_HEADER_LENGTH) {

        ov_log_error("UDP header too small");
        goto error;
    }

    uint8_t *ptr = *rd_ptr;
    OV_ASSERT(0 != ptr);

    size_t read_octets = 0;

    hdr.source_port = rd16(ptr);
    ptr += 2;

    hdr.destination_port = rd16(ptr);
    ptr += 2;

    hdr.length_octets = rd16(ptr);
    ptr += 2;

    hdr.checksum = rd16(ptr);
    ptr += 2;

    if (may_be_padded && (INT_HEADER_LENGTH <= hdr.length_octets) &&
        (hdr.length_octets < *length)) {
        *length = hdr.length_octets;
    }

    if (hdr.length_octets != *length) {

        ov_log_error("Length given in UDP header (%" PRIu16 " octets) "
                     "and received from lower layer (%zu octets) do not match",
                     hdr.length_octets, *length);

        goto error;
    }

    read_octets = INT_HEADER_LENGTH;

    /*************************************************************************
                             Update out parameters
     ************************************************************************/

    *rd_ptr += read_octets;
    *length -= read_octets;

    memcpy(out, &hdr, sizeof(hdr));

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

static ov_format const *get_ip_layer(ov_format const *lower) {

    if (0 == lower) {
        return 0;
    }

    if ((0 == strcmp(OV_FORMAT_IPV4_TYPE_STRING, lower->type)) ||
        (0 == strcmp(OV_FORMAT_IPV6_TYPE_STRING, lower->type))) {
        return lower;
    }

    // 0 if lower is no dispatcher
    return ov_format_ethernet_dispatcher_get_network_layer(lower);
}

/*----------------------------------------------------------------------------*/

/* The protocol which the IP layer below names decides, not a length in
 * octets 4-5 which matches by chance: a packet of another protocol is no
 * UDP. Below something else than IP there is nothing to check. */
static bool check_ip_protocol(udp_data *rdata, ov_format const *lower) {

    OV_ASSERT(0 != rdata);

    ov_format const *ip = get_ip_layer(lower);

    rdata->ip_version = 0;
    rdata->ip_length_unknown = false;

    if (0 == ip) {
        return true;
    }

    if (0 == strcmp(OV_FORMAT_IPV4_TYPE_STRING, ip->type)) {

        ov_format_ipv4_header hdr = {0};

        if (!ov_format_ipv4_get_header(ip, &hdr)) {
            return false;
        }

        if (IP_PROTOCOL_UDP != hdr.protocol) {

            ov_log_error("Not UDP: IPv4 protocol is %" PRIu8, hdr.protocol);
            return false;
        }

        rdata->ip_version = 4;
        rdata->ip_length_unknown = (0 == hdr.total_length_octets);
        memcpy(rdata->src_ip, hdr.src_ip, 4);
        memcpy(rdata->dst_ip, hdr.dst_ip, 4);

        return true;
    }

    ov_format_ipv6_header hdr = {0};

    if (!ov_format_ipv6_get_header(ip, &hdr)) {
        return false;
    }

    if (IP_PROTOCOL_UDP != hdr.next_header) {

        ov_log_error("Not UDP: IPv6 next header is %" PRIu8, hdr.next_header);
        return false;
    }

    rdata->ip_version = 6;
    memcpy(rdata->src_ip, hdr.src_ip, 16);
    memcpy(rdata->dst_ip, hdr.dst_ip, 16);

    return true;
}

/*----------------------------------------------------------------------------*/

static uint32_t sum16(uint32_t sum, uint8_t const *data, size_t length) {

    for (size_t i = 0; i + 1 < length; i += 2) {
        sum += rd16(data + i);
    }

    // an odd octet at the end is padded with 0
    if (0 != (length % 2)) {
        sum += (uint32_t)data[length - 1] << 8;
    }

    return sum;
}

/*----------------------------------------------------------------------------*/

/* The header, the IP version and the addresses are set, all octets of the
 * datagram are there */
static bool datagram_checksum_is_valid(udp_data const *rdata,
                                       uint8_t const *datagram) {

    const size_t length = rdata->header.length_octets;
    uint32_t sum = 0;

    switch (rdata->ip_version) {

    case 4:

        // RFC 768: a checksum of 0 is "none"
        if (0 == rdata->header.checksum) {
            return true;
        }

        // pseudo header: addresses, 0, protocol, UDP length
        sum = sum16(sum, rdata->src_ip, 4);
        sum = sum16(sum, rdata->dst_ip, 4);
        break;

    case 6:

        // RFC 8200 8.1: the checksum is not optional
        if (0 == rdata->header.checksum) {
            return false;
        }

        // pseudo header: addresses, length (32 bits), 0, next header
        sum = sum16(sum, rdata->src_ip, 16);
        sum = sum16(sum, rdata->dst_ip, 16);
        break;

    default:

        return false;
    }

    sum += IP_PROTOCOL_UDP;
    sum += (uint32_t)length;
    sum = sum16(sum, datagram, length);

    while (sum > 0xffff) {
        sum = (sum & 0xffff) + (sum >> 16);
    }

    return 0xffff == sum;
}

/*****************************************************************************
                                   Interface
 ****************************************************************************/

static ov_buffer impl_next_chunk(ov_format *f, size_t requested_bytes,
                                 void *data) {

    UNUSED(requested_bytes);

    ov_buffer payload = {0};

    udp_data *rdata = as_udp_data(data);

    if (0 == rdata) {

        ov_log_error("Expected format udp, but got something different");
        goto error;
    }

    /* Nothing of the datagram before stays: its header must not be handed
     * out after a datagram which could not be read */

    rdata->header = (ov_format_udp_header){0};
    rdata->checksum_valid = false;
    rdata->ip_version = 0;
    rdata->valid = false;

    ov_buffer buf = ov_format_payload_read_chunk_nocopy(f, 0);

    if (0 == buf.start) {

        goto error;
    }

    if (!check_ip_protocol(rdata, f)) {
        goto error;
    }

    uint8_t const *raw_datagram = buf.start;

    if (!get_udp_header_unsafe(&rdata->header, &buf.start, &buf.length,
                               rdata->ip_length_unknown)) {

        goto error;
    }

    if (rdata->header.length_octets != INT_HEADER_LENGTH + buf.length) {

        ov_log_error("UDP paket corrupt - header length(%zu) + payload length "
                     "(%zu) do not match packet length (%" PRIu16,
                     INT_HEADER_LENGTH, buf.length,
                     rdata->header.length_octets);

        rdata->header = (ov_format_udp_header){0};
        goto error;
    }

    rdata->checksum_valid = datagram_checksum_is_valid(rdata, raw_datagram);
    rdata->valid = true;

    payload = buf;

error:

    return payload;
}

/*----------------------------------------------------------------------------*/

static ssize_t impl_write_chunk(ov_format *f, ov_buffer const *chunk,
                                void *data) {

    UNUSED(f);
    UNUSED(chunk);
    UNUSED(data);

    ov_log_error("udp format is read only - cannot write");

    return -1;
}

/*----------------------------------------------------------------------------*/

static void *impl_create_data(ov_format *f, void *options) {

    UNUSED(f);
    UNUSED(options);

    udp_data *rdata = calloc(1, sizeof(udp_data));

    if (0 == rdata)
        return 0;

    rdata->magic_bytes = UDP_MAGIC_BYTES;

    return rdata;
}

/*----------------------------------------------------------------------------*/

static void *impl_free_data(void *data) {

    if (0 == as_udp_data(data)) {

        ov_log_error("Internal error: Expected to be called with format "
                     "udp");
        goto error;
    }

    free(data);
    data = 0;

error:

    return data;
}

/*****************************************************************************
                                     PUBLIC
 ****************************************************************************/

bool ov_format_udp_install(ov_format_registry *registry) {

    ov_format_handler handler = {
        .next_chunk = impl_next_chunk,
        .write_chunk = impl_write_chunk,
        .create_data = impl_create_data,
        .free_data = impl_free_data,
    };

    return ov_format_registry_register_type(OV_FORMAT_UDP_TYPE_STRING, handler,
                                            registry);
}

/*----------------------------------------------------------------------------*/

bool ov_format_udp_get_header(ov_format const *f, ov_format_udp_header *hdr) {

    if (0 == hdr) {

        ov_log_error("No receiving header given");
        goto error;
    }

    udp_data *rdata = as_udp_data(ov_format_get_custom_data(f));

    if (0 == rdata) {

        ov_log_error("Expected UDP format");
        goto error;
    }

    if (!rdata->valid) {
        goto error;
    }

    memcpy(hdr, &rdata->header, sizeof(ov_format_udp_header));

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_format_udp_checksum_valid(ov_format const *f) {

    udp_data *rdata = as_udp_data(ov_format_get_custom_data(f));

    if (0 == rdata) {

        ov_log_error("Expected UDP format");
        return false;
    }

    if (!rdata->valid) {
        return false;
    }

    if (0 == rdata->ip_version) {

        ov_log_error("UDP checksum requires an IP layer below");
        return false;
    }

    // (of the octets as they were read: the buffer may be gone by now)
    return rdata->checksum_valid;
}

/*----------------------------------------------------------------------------*/
