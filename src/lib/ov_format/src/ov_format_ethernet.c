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

#include "../include/ov_format_ethernet.h"
#include "../include/ov_format_ipv4.h"
#include "../include/ov_format_ipv6.h"
#include "../include/ov_format_linux_sll.h"

#include <arpa/inet.h>
#include <ov_arch/ov_byteorder.h>
#include <ov_base/ov_crc32.h>
#include <ov_base/ov_utils.h>

/*----------------------------------------------------------------------------*/

char const *OV_FORMAT_ETHERNET_TYPE_STRING = "ethernet";

/* Each format has its own magic bytes: ethernet, linux_sll, ipv4 and rtp
 * shared 0xA1BCDE, and a getter of one took the (smaller) data of another
 * for its own and read behind it. */
static const uint32_t ETHERNET_MAGIC_BYTES = 0xE7E4E7E1;

/*----------------------------------------------------------------------------*/

static const size_t INT_HEADER_MIN_LENGTH = 14;

static const size_t CRC32_OCTETS = 4;

/*----------------------------------------------------------------------------*/

typedef struct {

    uint32_t magic_bytes;
    ov_format_ethernet_header header;
    uint32_t crc32_checksum;

    /* Required for crc32 check */
    ov_buffer raw_frame;

    struct {
        bool crc_present : 1;
        /* The last read gave a frame - all above belongs to it */
        bool valid : 1;
    };

} ethernet_data;

/*----------------------------------------------------------------------------*/

static ethernet_data *as_ethernet_data(void *data) {

    if (0 == data)
        return 0;

    if (ETHERNET_MAGIC_BYTES != ov_magic_u32(data))
        return 0;

    return (ethernet_data *)data;
}

/*----------------------------------------------------------------------------*/
/* Read without a cast: the octets of a frame are not aligned */
static uint16_t rd16(uint8_t const *ptr) {

    uint16_t value = 0;
    memcpy(&value, ptr, sizeof(value));
    return ntohs(value);
}

/*----------------------------------------------------------------------------*/

static bool get_ethernet_header_unsafe(ov_format_ethernet_header *out,
                                       uint8_t **rd_ptr, size_t *length) {

    OV_ASSERT(0 != out);
    OV_ASSERT(0 != rd_ptr);
    OV_ASSERT(0 != *rd_ptr);
    OV_ASSERT(0 != length);
    OV_ASSERT(0 != length);

    ov_format_ethernet_header hdr = {0};

    if (*length < INT_HEADER_MIN_LENGTH) {

        ov_log_error("ETHERNET header too small");
        goto error;
    }

    uint8_t *ptr = *rd_ptr;
    OV_ASSERT(0 != ptr);

    size_t read_octets = 0;

    memcpy(hdr.dst_mac, ptr, OV_FORMAT_ETHERNET_MAC_LEN_OCTETS);

    ptr += OV_FORMAT_ETHERNET_MAC_LEN_OCTETS;
    read_octets += OV_FORMAT_ETHERNET_MAC_LEN_OCTETS;

    memcpy(hdr.src_mac, ptr, OV_FORMAT_ETHERNET_MAC_LEN_OCTETS);

    ptr += OV_FORMAT_ETHERNET_MAC_LEN_OCTETS;
    read_octets += OV_FORMAT_ETHERNET_MAC_LEN_OCTETS;

    hdr.type_set = true;
    hdr.type = rd16(ptr);
    ptr += 2;
    read_octets += 2;

    /* VLAN tags (802.1Q, 802.1ad): 2 octets of tag control, then the type
     * of what is within. Skipped, so a tagged frame is of the type
     * within. */

    while ((0x8100 == hdr.type) || (0x88a8 == hdr.type)) {

        if (*length < read_octets + 4) {
            ov_log_error("ETHERNET frame too small for its VLAN tag");
            goto error;
        }

        ptr += 2;
        hdr.type = rd16(ptr);
        ptr += 2;
        read_octets += 4;
    }

    if (1536 > hdr.type) {

        hdr.type_set = false;
        hdr.length = hdr.type;
    }

    /*************************************************************************
                             Update out parameters
     ************************************************************************/

    *rd_ptr = ptr;
    *length -= read_octets;

    memcpy(out, &hdr, sizeof(hdr));

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

static bool get_crc32_checksum_unsafe(uint32_t *crc32_out, uint8_t **rd_ptr,
                                      size_t *length) {

    OV_ASSERT(0 != crc32_out);
    OV_ASSERT(0 != rd_ptr);
    OV_ASSERT(0 != length);

    uint8_t *ptr = *rd_ptr;

    OV_ASSERT(0 != ptr);

    if (*length < CRC32_OCTETS) {

        ov_log_error("Not enought data for CRC32, require at least 4 octets");
        goto error;
    }

    /* The FCS is sent least significant octet first (IEEE 802.3, as
     * Wireshark reads it), not in network byte order: else the CRC
     * calculated never matches the one of a real frame. */

    uint8_t const *crc = ptr + *length - CRC32_OCTETS;

    *crc32_out = (uint32_t)crc[0] | ((uint32_t)crc[1] << 8) |
                 ((uint32_t)crc[2] << 16) | ((uint32_t)crc[3] << 24);

    *length -= CRC32_OCTETS;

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

    ethernet_data *rdata = as_ethernet_data(data);

    if (0 == rdata) {

        ov_log_error("Expected format ethernet, but got something different");
        goto error;
    }

    /* Nothing of the frame before stays: its header must not be handed
     * out after a frame which could not be read */

    rdata->raw_frame = (ov_buffer){0};
    rdata->header = (ov_format_ethernet_header){0};
    rdata->crc32_checksum = 0;
    rdata->valid = false;

    ov_buffer buf = ov_format_payload_read_chunk_nocopy(f, 0);

    if (0 == buf.start) {

        goto error;
    }

    ov_format_ethernet_header header = {0};
    uint32_t crc32 = 0;

    ov_buffer frame = buf;

    if (!get_ethernet_header_unsafe(&header, &buf.start, &buf.length)) {

        goto error;
    }

    if (rdata->crc_present &&
        !get_crc32_checksum_unsafe(&crc32, &buf.start, &buf.length)) {

        goto error;
    }

    rdata->raw_frame = frame;
    rdata->header = header;
    rdata->crc32_checksum = crc32;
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

    ov_log_error("ethernet format is read only - cannot write");

    return -1;
}

/*----------------------------------------------------------------------------*/

static void *impl_create_data(ov_format *f, void *options) {

    UNUSED(f);

    ethernet_data *rdata = calloc(1, sizeof(ethernet_data));

    if (0 == rdata)
        return 0;

    rdata->magic_bytes = ETHERNET_MAGIC_BYTES;
    rdata->crc_present = true;

    if (0 != options) {

        ov_format_option_ethernet *foe = options;
        rdata->crc_present = foe->crc_present;
    }

    return rdata;
}

/*----------------------------------------------------------------------------*/

static void *impl_free_data(void *data) {

    if (0 == as_ethernet_data(data)) {

        ov_log_error("Internal error: Expected to be called with format "
                     "ethernet");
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

bool ov_format_ethernet_install(ov_format_registry *registry) {

    ov_format_handler handler = {
        .next_chunk = impl_next_chunk,
        .write_chunk = impl_write_chunk,
        .create_data = impl_create_data,
        .free_data = impl_free_data,
    };

    return ov_format_registry_register_type(OV_FORMAT_ETHERNET_TYPE_STRING,
                                            handler, registry);
}

/*----------------------------------------------------------------------------*/

bool ov_format_ethernet_get_header(ov_format const *f,
                                   ov_format_ethernet_header *hdr) {

    if (0 == hdr) {

        ov_log_error("No receiving header given");
        goto error;
    }

    ethernet_data *rdata = as_ethernet_data(ov_format_get_custom_data(f));

    if (0 == rdata) {

        ov_log_error("Expected ETHERNET format");
        goto error;
    }

    if (!rdata->valid) {
        goto error;
    }

    memcpy(hdr, &rdata->header, sizeof(ov_format_ethernet_header));

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

uint32_t ov_format_ethernet_get_crc32(ov_format const *f) {

    ethernet_data *edata = as_ethernet_data(ov_format_get_custom_data(f));

    if (0 == edata) {

        ov_log_error("Expected to be called with ETHERNET format");
        goto error;
    }

    return edata->crc32_checksum;

error:

    return 0;
}

/*----------------------------------------------------------------------------*/

uint32_t ov_format_ethernet_calculate_crc32(ov_format const *fmt) {

    ethernet_data *edata = as_ethernet_data(ov_format_get_custom_data(fmt));

    if (0 == edata) {

        ov_log_error("Internal error: Expected to be called with ethernet "
                     "format");
        goto error;
    }

    if ((!edata->valid) || (0 == edata->raw_frame.start)) {

        ov_log_error("No valid frame data read yet");
        goto error;
    }

    /* Over all of the frame but its FCS. Without an FCS (as in a pcap
     * file) all of the frame is covered, the last 4 octets of the payload
     * included. */

    size_t length = edata->raw_frame.length;

    if (edata->crc_present) {

        OV_ASSERT(CRC32_OCTETS <= length);
        length -= CRC32_OCTETS;
    }

    uint32_t crc32 = ov_crc32_zlib(0, edata->raw_frame.start, length);

    return crc32;

error:

    return 0;
}

/*----------------------------------------------------------------------------*/

char *ov_format_ethernet_mac_to_string(uint8_t *mac, char *out_string,
                                       size_t out_len) {

    /* One per thread: two threads shared one buffer */
    static _Thread_local char
        static_str[3 * OV_FORMAT_ETHERNET_MAC_LEN_OCTETS] = {0};

    if (0 == mac) {
        goto error;
    }

    // out_string[out_len - 1] is written below
    if ((0 != out_string) && (0 == out_len)) {
        goto error;
    }

    if (0 == out_string) {

        out_string = static_str;
        out_len = sizeof(static_str);
    }

    /* 2 digits each: 1:23 and 12:3 must not both be "1:23" */

    size_t octets_written =
        (size_t)(snprintf(out_string, out_len, "%02x:%02x:%02x:%02x:%02x:%02x",
                 mac[0] & 0xff, mac[1] & 0xff, mac[2] & 0xff, mac[3] & 0xff,
                 mac[4] & 0xff, mac[5] & 0xff));

    out_string[out_len - 1] = 0;

    OV_ASSERT(3 * OV_FORMAT_ETHERNET_MAC_LEN_OCTETS == octets_written + 1);

    return out_string;

error:

    return 0;
}

/*****************************************************************************
                              Ethernet dispatcher
 ****************************************************************************/

char const *OV_FORMAT_ETHERNET_DISPATCHER_TYPE_STRING = "ethernet_ip";

char const *OV_FORMAT_LINUX_SLL_DISPATCHER_TYPE_STRING = "linux_sll_ip";

static const uint32_t DISPATCHER_MAGIC_BYTES = 0xA112DE;

typedef enum {

    INVALID = -0x0001,
    IPV4 = 0x800,
    IPV6 = 0x86dd

} ethertype;

typedef struct {

    uint32_t magic_bytes;

    ov_format *ipv4;
    ov_format *ipv6;
    ov_format *buffered;

    /* The link layer below: an ethernet or a linux SLL format */
    ov_format *link;
    char const *link_type;

    /* Format that read the last packet */
    ethertype current_ethertype;

} dispatcher_data;

/*----------------------------------------------------------------------------*/

static dispatcher_data *as_dispatcher_data(void *data) {

    if (0 == data)
        return 0;

    if (DISPATCHER_MAGIC_BYTES != ov_magic_u32(data))
        return 0;

    return (dispatcher_data *)data;
}

/*----------------------------------------------------------------------------*/

/* frees without the magic-bytes check, used by create and free (the analyzer
 * cannot follow the magic bytes through ov_magic_u32 and would report the
 * partly created data as leaked) */
static void dispatcher_data_destroy(dispatcher_data *ddata) {

    if (0 == ddata)
        return;

    if (0 != ddata->link) {

        ddata->link = ov_format_close_non_recursive(ddata->link);
    }

    if (0 != ddata->ipv4) {

        ddata->ipv4 = ov_format_close_non_recursive(ddata->ipv4);
    }

    if (0 != ddata->ipv6) {

        ddata->ipv6 = ov_format_close_non_recursive(ddata->ipv6);
    }

    if (0 != ddata->buffered) {

        ddata->buffered = ov_format_close_non_recursive(ddata->buffered);
    }

    OV_ASSERT(0 == ddata->link);
    OV_ASSERT(0 == ddata->buffered);
    OV_ASSERT(0 == ddata->ipv4);
    OV_ASSERT(0 == ddata->ipv6);

    free(ddata);
}

/*----------------------------------------------------------------------------*/

static void *impl_dispatcher_free_data(void *data) {

    dispatcher_data *ddata = as_dispatcher_data(data);

    if (0 == ddata) {
        return data;
    }

    dispatcher_data_destroy(ddata);
    return 0;
}

/*----------------------------------------------------------------------------*/

static const uint8_t DUMMY_DATA = 0;
static const size_t DUMMY_DATA_LENGTH = 1;

static void *create_dispatcher_data(ov_format *f, char const *link_type,
                                    void *link_options) {

    dispatcher_data *data = 0;

    if (0 == f) {

        goto error;
    }

    data = calloc(1, sizeof(dispatcher_data));

    if (0 == data) {
        goto error;
    }

    data->magic_bytes = DISPATCHER_MAGIC_BYTES;
    data->link_type = link_type;

    /* Initialize with dummy data - will never be read */
    data->buffered =
        ov_format_buffered((uint8_t *)&DUMMY_DATA, DUMMY_DATA_LENGTH);

    if (0 == data->buffered) {

        ov_log_error("Could not create buffered format");
        goto error;
    }

    data->link = ov_format_as(f, link_type, link_options, 0);
    data->ipv4 = ov_format_as(data->buffered, "ipv4", 0, 0);
    data->ipv6 = ov_format_as(data->buffered, "ipv6", 0, 0);

    if ((0 == data->link) || (0 == data->ipv4) || (0 == data->ipv6)) {

        goto error;
    }

    data->current_ethertype = INVALID;

    return data;

error:

    dispatcher_data_destroy(data);

    return 0;
}

/*----------------------------------------------------------------------------*/

static void *impl_dispatcher_create_data(ov_format *f, void *etheroptions) {

    return create_dispatcher_data(f, OV_FORMAT_ETHERNET_TYPE_STRING,
                                  etheroptions);
}

/*----------------------------------------------------------------------------*/

static void *impl_sll_dispatcher_create_data(ov_format *f, void *sll_options) {

    return create_dispatcher_data(f, OV_FORMAT_LINUX_SLL_TYPE_STRING,
                                  sll_options);
}

/*----------------------------------------------------------------------------*/

static bool get_link_protocol_type(dispatcher_data const *ddata,
                                   uint16_t *type) {

    OV_ASSERT(0 != ddata);
    OV_ASSERT(0 != type);

    if (0 == strcmp(OV_FORMAT_LINUX_SLL_TYPE_STRING, ddata->link_type)) {

        ov_format_linux_sll_header hdr = {0};

        if (!ov_format_linux_sll_get_header(ddata->link, &hdr)) {
            return false;
        }

        *type = hdr.protocol_type;
        return true;
    }

    ov_format_ethernet_header hdr = {0};

    if (!ov_format_ethernet_get_header(ddata->link, &hdr)) {
        return false;
    }

    if (!hdr.type_set) {

        ov_log_error("ETHERNET frame without ethertype (802.3 length %" PRIu16
                     ") not supported",
                     hdr.length);
        return false;
    }

    *type = hdr.type;
    return true;
}

/*----------------------------------------------------------------------------*/

static ov_buffer
impl_dispatcher_next_chunk(ov_format *f, size_t requested_bytes, void *data) {

    ov_buffer buffer = {0};

    if (0 == f) {

        ov_log_error("Called with 0 pointer");
        goto error;
    }

    dispatcher_data *ddata = as_dispatcher_data(data);

    if (0 == ddata) {

        ov_log_error("Expected to be called with ethernet ip dispatcher "
                     "format");
        goto error;
    }

    OV_ASSERT(0 != ddata->buffered);
    OV_ASSERT(0 != ddata->link);
    OV_ASSERT(0 != ddata->ipv4);
    OV_ASSERT(0 != ddata->ipv6);

    /* Which format read the frame before is not what read this one: when
     * this one could not be read, the IP format of the frame before was
     * found, and handed out the header of that frame */

    ddata->current_ethertype = INVALID;

    ov_buffer new_data = ov_format_payload_read_chunk_nocopy(ddata->link, 0);

    if (0 == new_data.start) {

        ov_log_error("No data received from %s", ddata->link_type);
        goto error;
    }

    if (!ov_format_buffered_update(ddata->buffered, new_data.start,
                                   new_data.length)) {

        goto error;
    }

    uint16_t type = 0;

    if (!get_link_protocol_type(ddata, &type)) {
        goto error;
    }

    switch (type) {

    case IPV4:

        buffer =
            ov_format_payload_read_chunk_nocopy(ddata->ipv4, requested_bytes);
        ddata->current_ethertype = (0 != buffer.start) ? IPV4 : INVALID;

        break;

    case IPV6:

        buffer =
            ov_format_payload_read_chunk_nocopy(ddata->ipv6, requested_bytes);
        ddata->current_ethertype = (0 != buffer.start) ? IPV6 : INVALID;

        break;

    default:

        ov_log_error("Unsupported ethertype %" PRIu16, type);
        goto error;
    };

error:

    return buffer;
}

/*---------------------------------------------------------------------------*/

static ov_format *impl_dispatcher_responsible_for(ov_format const *f,
                                                  char const *type) {

    if (0 == type)
        goto error;

    dispatcher_data *data = as_dispatcher_data(ov_format_get_custom_data(f));

    if (0 == data)
        goto error;

    /* The link layer within: ov_format_get(f, "ethernet") finds it, so the
     * ethernet header and CRC can be reached */

    if (0 == strcmp(type, data->link_type))
        return data->link;

    /* We are responsible for both ipv4 and ipv6 */

    switch (data->current_ethertype) {

    case IPV4:

        if (0 == strcmp(type, OV_FORMAT_IPV4_TYPE_STRING))
            return data->ipv4;
        break;

    case IPV6:

        if (0 == strcmp(type, OV_FORMAT_IPV6_TYPE_STRING))
            return data->ipv6;
        break;

    default:

        break;
    }

error:

    return 0;
}

/*----------------------------------------------------------------------------*/

ov_format const *
ov_format_ethernet_dispatcher_get_network_layer(ov_format const *f) {

    dispatcher_data *data = as_dispatcher_data(ov_format_get_custom_data(f));

    if (0 == data)
        return 0;

    switch (data->current_ethertype) {

    case IPV4:
        return data->ipv4;

    case IPV6:
        return data->ipv6;

    default:
        return 0;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_format_ethernet_dispatcher_install(ov_format_registry *registry) {

    ov_format_handler handler = {

        .next_chunk = impl_dispatcher_next_chunk,
        .write_chunk = impl_write_chunk,
        .create_data = impl_dispatcher_create_data,
        .free_data = impl_dispatcher_free_data,
        .responsible_for = impl_dispatcher_responsible_for,

    };

    ov_format_handler sll_handler = handler;
    sll_handler.create_data = impl_sll_dispatcher_create_data;

    return ov_format_registry_register_type(
               OV_FORMAT_ETHERNET_DISPATCHER_TYPE_STRING, handler, registry) &&
           ov_format_registry_register_type(
               OV_FORMAT_LINUX_SLL_DISPATCHER_TYPE_STRING, sll_handler,
               registry);
}
