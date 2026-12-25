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

#include "../include/ov_format_ipv4.h"

#include <arpa/inet.h>
#include <ov_arch/ov_byteorder.h>
#include <ov_base/ov_utils.h>

/*----------------------------------------------------------------------------*/

char const *OV_FORMAT_IPV4_TYPE_STRING = "ipv4";

/* Not the magic bytes of another format: ethernet, linux_sll, ipv4 and rtp
 * shared 0xA1BCDE, and the getter of one took the data of another for its
 * own */
static const uint32_t IPV4_MAGIC_BYTES = 0x1F4A4A40;

/*----------------------------------------------------------------------------*/

static const size_t INT_HEADER_MIN_LENGTH = 20;

/*----------------------------------------------------------------------------*/

typedef struct {

    uint32_t magic_bytes;
    ov_format_ipv4_header header;

    /* Whether the checksum of the header was right when it was read */
    bool checksum_valid;

    /* The last read gave a packet - all above belongs to it */
    bool valid;

} ipv4_data;

/*----------------------------------------------------------------------------*/

static ipv4_data *as_ipv4_data(void *data) {

    if (0 == data)
        return 0;

    if (IPV4_MAGIC_BYTES != ov_magic_u32(data))
        return 0;

    return (ipv4_data *)data;
}

/*----------------------------------------------------------------------------*/
/* Read without a cast: the octets of a frame are not aligned */
static uint16_t rd16(uint8_t const *ptr) {

    uint16_t value = 0;
    memcpy(&value, ptr, sizeof(value));
    return ntohs(value);
}

/*----------------------------------------------------------------------------*/

static bool get_ipv4_header_unsafe(ov_format_ipv4_header *out, uint8_t **rd_ptr,
                                   size_t *length) {

    OV_ASSERT(0 != out);
    OV_ASSERT(0 != rd_ptr);
    OV_ASSERT(0 != *rd_ptr);
    OV_ASSERT(0 != length);

    ov_format_ipv4_header hdr = {0};

    if (*length < INT_HEADER_MIN_LENGTH) {

        ov_log_error("IPV4 header too small");
        goto error;
    }

    uint8_t *ptr = *rd_ptr;

    uint8_t byte = *ptr;
    ptr += 1;

    if ((byte >> 4) != 4) {

        ov_log_error("Wrong version in IPv4 header. Expected 4, got %" PRIu8,
                     (uint8_t)(byte >> 4));
        goto error;
    }

    uint8_t ihl = byte & 0x0f;

    if (5 > ihl) {

        ov_log_error("IHL of IPv4 header too small, must be at least 5, but "
                     "found only to be %" PRIu8,
                     ihl);

        goto error;
    }

    // DSCP / ECN
    ptr += 1;

    hdr.header_length_octets = sizeof(uint32_t) * ihl;

    /* The header may be longer than what is there: the length of the
     * payload became some huge number then. */

    if (hdr.header_length_octets > *length) {

        ov_log_error("IPv4 header of %zu octets, but only %zu octets there",
                     hdr.header_length_octets, *length);
        goto error;
    }

    hdr.total_length_octets = rd16(ptr);
    ptr += 2;

    /* A total length of 0 is what a capture of a packet which the network
     * card is to segment (TSO) or has merged (LRO/GRO) shows: the packet is
     * all that is there then */

    if ((0 != hdr.total_length_octets) &&
        (hdr.header_length_octets > hdr.total_length_octets)) {

        ov_log_error("Total length of IP packet too small, must be at least "
                     "%zu bytes, but found only to be %" PRIu16,
                     hdr.header_length_octets, hdr.total_length_octets);

        goto error;
    }

    // Identification
    ptr += 2;

    /* Flags and fragment offset: a fragment is no packet, its payload is
     * not what the protocol field says. Reassembly is not done. */

    uint16_t fragment = rd16(ptr);
    ptr += 2;

    if (0 != (fragment & 0x3fff)) {

        ov_log_error("IPv4 fragments are not supported");
        goto error;
    }

    hdr.time_to_live = *ptr;
    ++ptr;

    hdr.protocol = *ptr;
    ++ptr;

    hdr.header_checksum = rd16(ptr);
    ptr += 2;

    memcpy(hdr.src_ip, ptr, 4);
    ptr += 4;
    memcpy(hdr.dst_ip, ptr, 4);
    ptr += 4;

    *rd_ptr += hdr.header_length_octets;
    *length -= hdr.header_length_octets;

    memcpy(out, &hdr, sizeof(hdr));

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

/* RFC 791 / RFC 1071: the one's complement sum over the header, its checksum
 * included, is 0xffff */
static bool header_checksum_is_valid(uint8_t const *header, size_t length) {

    uint32_t sum = 0;

    for (size_t i = 0; i + 1 < length; i += 2) {
        sum += rd16(header + i);
    }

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

    ipv4_data *rdata = as_ipv4_data(data);

    if (0 == rdata) {

        ov_log_error("Expected format ipv4, but got something different");
        goto error;
    }

    /* Nothing of the packet before stays: its header must not be handed
     * out after a packet which could not be read */

    rdata->header = (ov_format_ipv4_header){0};
    rdata->checksum_valid = false;
    rdata->valid = false;

    ov_buffer buf = ov_format_payload_read_chunk_nocopy(f, 0);

    if (0 == buf.start) {

        goto error;
    }

    uint8_t const *raw_header = buf.start;
    ov_format_ipv4_header header = {0};

    if (!get_ipv4_header_unsafe(&header, &buf.start, &buf.length)) {

        goto error;
    }

    size_t payload_octets = buf.length;

    if (0 != header.total_length_octets) {

        payload_octets =
            header.total_length_octets - header.header_length_octets;
    }

    if (buf.length < payload_octets) {

        ov_log_error("IPv4 packet corrupt - header length (%zu) + payload "
                     "length (%zu) are less than packet length (%" PRIu16 ")",
                     header.header_length_octets, buf.length,
                     header.total_length_octets);

        goto error;
    }

    /* More than the packet is the padding of the frame below (an ethernet
     * frame has 60 octets at least): cut off, the packet is not refused. */

    buf.length = payload_octets;

    rdata->header = header;
    rdata->checksum_valid =
        header_checksum_is_valid(raw_header, header.header_length_octets);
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

    ov_log_error("ipv4 format is read only - cannot write");
    return -1;
}

/*----------------------------------------------------------------------------*/

static void *impl_create_data(ov_format *f, void *options) {

    UNUSED(f);
    UNUSED(options);

    ipv4_data *rdata = calloc(1, sizeof(ipv4_data));

    if (0 == rdata)
        return 0;

    rdata->magic_bytes = IPV4_MAGIC_BYTES;

    return rdata;
}

/*----------------------------------------------------------------------------*/

static void *impl_free_data(void *data) {

    if (0 == as_ipv4_data(data)) {

        ov_log_error("Internal error: Expected to be called with format "
                     "ipv4");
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

bool ov_format_ipv4_install(ov_format_registry *registry) {

    ov_format_handler handler = {
        .next_chunk = impl_next_chunk,
        .write_chunk = impl_write_chunk,
        .create_data = impl_create_data,
        .free_data = impl_free_data,
    };

    return ov_format_registry_register_type(OV_FORMAT_IPV4_TYPE_STRING, handler,
                                            registry);
}

/*----------------------------------------------------------------------------*/

bool ov_format_ipv4_get_header(ov_format const *f, ov_format_ipv4_header *hdr) {

    if (0 == hdr) {

        ov_log_error("No receiving header given");
        goto error;
    }

    ipv4_data *rdata = as_ipv4_data(ov_format_get_custom_data(f));

    if (0 == rdata) {

        ov_log_error("Expected IPV4 format");
        goto error;
    }

    if (!rdata->valid) {
        goto error;
    }

    memcpy(hdr, &rdata->header, sizeof(ov_format_ipv4_header));

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_format_ipv4_checksum_valid(ov_format const *f) {

    ipv4_data *rdata = as_ipv4_data(ov_format_get_custom_data(f));

    if (0 == rdata) {

        ov_log_error("Expected IPV4 format");
        goto error;
    }

    // (of the octets as they were read: the buffer may be gone by now)
    return rdata->valid && rdata->checksum_valid;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

char *ov_format_ipv4_ip_to_string(uint8_t *ip, char *out_buf,
                                  size_t out_buf_len) {

    /* One per thread: two threads shared one buffer */
    static _Thread_local char ip_string[4 * 3 + 4] = {0};

    if (0 == ip)
        goto error;

    // nothing to write into, not even the terminating 0
    if ((0 != out_buf) && (0 == out_buf_len))
        goto error;

    if (0 == out_buf) {

        out_buf = ip_string;
        out_buf_len = sizeof(ip_string);
    }

    snprintf(out_buf, out_buf_len, "%" PRIu8 ".%" PRIu8 ".%" PRIu8 ".%" PRIu8,
             ip[0], ip[1], ip[2], ip[3]);

    return out_buf;

error:

    return 0;
}

/*----------------------------------------------------------------------------*/
