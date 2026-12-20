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

#include "../include/ov_format_ipv6.h"

#include <arpa/inet.h>
#include <ov_arch/ov_byteorder.h>
#include <ov_base/ov_utils.h>

/*----------------------------------------------------------------------------*/

char const *OV_FORMAT_IPV6_TYPE_STRING = "ipv6";

static const uint32_t IPV6_MAGIC_BYTES = 0xB2BCDE;

/*----------------------------------------------------------------------------*/

static const size_t INT_HEADER_MIN_LENGTH = 40;

/*----------------------------------------------------------------------------*/

typedef struct {

    uint32_t magic_bytes;
    ov_format_ipv6_header header;

    /* The last read gave a packet - header belongs to it */
    bool valid;

} ipv6_data;

/*----------------------------------------------------------------------------*/

static ipv6_data *as_ipv6_data(void *data) {

    if (0 == data)
        return 0;

    if (IPV6_MAGIC_BYTES != ov_magic_u32(data))
        return 0;

    return (ipv6_data *)data;
}

/*----------------------------------------------------------------------------*/

/* Read without a cast: the octets of a frame are not aligned */
static uint16_t rd16(uint8_t const *ptr) {

    uint16_t value = 0;
    memcpy(&value, ptr, sizeof(value));
    return ntohs(value);
}

/*----------------------------------------------------------------------------*/

/* Extension headers which are skipped: all of them start with the type of
 * the next header and their own length in units of 8 octets, the first 8
 * octets not counted (RFC 8200) */
static bool is_skipped_extension_header(uint8_t type) {

    switch (type) {

    case 0:  // Hop-by-hop options
    case 43: // Routing
    case 60: // Destination options
        return true;

    default:
        return false;
    };
}

/*----------------------------------------------------------------------------*/

static bool skip_extension_headers(uint8_t **rd_ptr, size_t *length,
                                   uint8_t next_header_type,
                                   uint8_t *payload_type_out) {

    OV_ASSERT(0 != rd_ptr);
    OV_ASSERT(0 != length);
    OV_ASSERT(0 != payload_type_out);

    /* Extension headers are skipped to find the protocol of the payload:
     * a packet with one is not refused. */

    while (is_skipped_extension_header(next_header_type)) {

        if (2 > *length)
            goto error;

        size_t octets = 8 + 8 * (size_t)(*rd_ptr)[1];

        if (octets > *length)
            goto error;

        next_header_type = (*rd_ptr)[0];

        *rd_ptr += octets;
        *length -= octets;
    }

    // Fragment header: reassembly is not done
    if (44 == next_header_type) {
        ov_log_error("IPv6 fragments are not supported");
        return false;
    }

    *payload_type_out = next_header_type;

    return true;

error:

    ov_log_error("IPv6 packet corrupt - extension header exceeds packet");
    return false;
}

/*----------------------------------------------------------------------------*/

static bool get_ipv6_header_unsafe(ov_format_ipv6_header *out, uint8_t **rd_ptr,
                                   size_t *length) {

    OV_ASSERT(0 != out);
    OV_ASSERT(0 != rd_ptr);
    OV_ASSERT(0 != *rd_ptr);
    OV_ASSERT(0 != length);
    OV_ASSERT(0 != length);

    ov_format_ipv6_header hdr = {0};

    if (*length < INT_HEADER_MIN_LENGTH) {

        ov_log_error("IPV6 header too small");
        goto error;
    }

    uint8_t *ptr = *rd_ptr;
    OV_ASSERT(0 != ptr);

    size_t read_octets = 0;

    uint8_t byte = *ptr;
    ptr += 1;

    /* Right shift portable because we deal with unsigned type here */
    if ((byte >> 4) != 6) {

        ov_log_error("Wrong version in IPv6 header. Expected 6, got %" PRIu8,
                     byte >> 4);
        goto error;
    }

    hdr.traffic_class = byte & 0x0f;
    hdr.traffic_class <<= 4;

    byte = *ptr;
    ptr += 1;

    hdr.traffic_class += (byte & 0xf0) >> 4;

    hdr.flow_label = (byte & 0x0f);
    hdr.flow_label <<= 16;

    hdr.flow_label += rd16(ptr);
    ptr += 2;

    hdr.payload_length = rd16(ptr);
    ptr += 2;

    uint8_t next_header = *ptr;

    ptr += 1;

    hdr.hop_limit = *ptr;
    ptr += 1;

    memcpy(hdr.src_ip, ptr, 16);

    ptr += 16;

    memcpy(hdr.dst_ip, ptr, 16);

    ptr += 16;

    OV_ASSERT(*rd_ptr + 40 == ptr);

    /* Just skip any options etc. */

    read_octets = 40;

    /*************************************************************************
                             Update out parameters
     ************************************************************************/

    *length -= read_octets;
    *rd_ptr = ptr;

    if (*length < hdr.payload_length) {

        ov_log_error("IPv6 packet corrupt - payload length of header (%" PRIu32
                     ") exceeds actual payload length (%zu)",
                     (uint32_t)hdr.payload_length, *length);
        goto error;
    }

    /* More than the packet is the padding of the frame below */
    *length = hdr.payload_length;

    if (!skip_extension_headers(rd_ptr, length, next_header,
                                &hdr.next_header)) {

        goto error;
    }

    /* Like next_header: of the payload behind the extension headers. The
     * field of the packet counts them, which no caller could tell. */
    hdr.payload_length = (uint32_t)*length;

    memcpy(out, &hdr, sizeof(hdr));

    return true;

error:

    return false;
}

/*****************************************************************************
                                   Interface
 ****************************************************************************/

static ov_buffer impl_next_chunk(ov_format *f, size_t requested_bytes,
                                 void *data) {

    UNUSED(requested_bytes);

    ov_buffer payload = {0};

    ipv6_data *rdata = as_ipv6_data(data);

    if (0 == rdata) {

        ov_log_error("Expected format ipv6, but got something different");
        goto error;
    }

    /* Nothing of the packet before stays: its header must not be handed
     * out after a packet which could not be read */

    rdata->header = (ov_format_ipv6_header){0};
    rdata->valid = false;

    ov_buffer buf = ov_format_payload_read_chunk_nocopy(f, 0);

    if (0 == buf.start) {

        goto error;
    }

    if (!get_ipv6_header_unsafe(&rdata->header, &buf.start, &buf.length)) {

        goto error;
    }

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

    ov_log_error("ipv6 format is read only - cannot write");
    return -1;
}

/*----------------------------------------------------------------------------*/

static void *impl_create_data(ov_format *f, void *options) {

    UNUSED(f);
    UNUSED(options);

    ipv6_data *rdata = calloc(1, sizeof(ipv6_data));

    if (0 == rdata)
        return 0;

    rdata->magic_bytes = IPV6_MAGIC_BYTES;

    return rdata;
}

/*----------------------------------------------------------------------------*/

static void *impl_free_data(void *data) {

    if (0 == as_ipv6_data(data)) {

        ov_log_error("Internal error: Expected to be called with format "
                     "ipv6");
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

bool ov_format_ipv6_install(ov_format_registry *registry) {

    ov_format_handler handler = {
        .next_chunk = impl_next_chunk,
        .write_chunk = impl_write_chunk,
        .create_data = impl_create_data,
        .free_data = impl_free_data,
    };

    return ov_format_registry_register_type(OV_FORMAT_IPV6_TYPE_STRING, handler,
                                            registry);
}

/*----------------------------------------------------------------------------*/

bool ov_format_ipv6_get_header(ov_format const *f, ov_format_ipv6_header *hdr) {

    if (0 == hdr) {

        ov_log_error("No receiving header given");
        goto error;
    }

    ipv6_data *rdata = as_ipv6_data(ov_format_get_custom_data(f));

    if (0 == rdata) {

        ov_log_error("Expected IPV6 format");
        goto error;
    }

    if (!rdata->valid) {
        goto error;
    }

    memcpy(hdr, &rdata->header, sizeof(ov_format_ipv6_header));

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

char *ov_format_ipv6_ip_to_string(uint8_t *ip, char *out_buf,
                                  size_t out_buf_len) {

    /* One per thread: two threads shared one buffer */
    static _Thread_local char ip_string[2 * 16 + 7 + 1] = {0};

    if (0 == ip)
        goto error;

    /* Nothing to write into, not even the terminating 0: the buffer was
     * handed back unterminated */
    if ((0 != out_buf) && (0 == out_buf_len))
        goto error;

    if (0 == out_buf) {

        out_buf = ip_string;
        out_buf_len = sizeof(ip_string);
    }

    if (sizeof(ip_string) > out_buf_len) {

        ov_log_warning("out buffer too small to keep entire ipv6 address - "
                       "could be cut off");
    }

    /* Groups of 4 hex digits, each octet as 2 of them: not as a decimal
     * number, where 1 and 23 as well as 12 and 3 are both "123". */

    snprintf(out_buf, out_buf_len,
             "%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:"
             "%02x%02x",
             ip[0], ip[1], ip[2], ip[3], ip[4], ip[5], ip[6], ip[7], ip[8],
             ip[9], ip[10], ip[11], ip[12], ip[13], ip[14], ip[15]);

    return out_buf;

error:

    return 0;
}

/*----------------------------------------------------------------------------*/
