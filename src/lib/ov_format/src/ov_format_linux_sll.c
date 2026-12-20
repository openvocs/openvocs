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

#include "../include/ov_format_linux_sll.h"

#include <arpa/inet.h>
#include <ov_arch/ov_byteorder.h>
#include <ov_base/ov_utils.h>

/*----------------------------------------------------------------------------*/

char const *OV_FORMAT_LINUX_SLL_TYPE_STRING = "linux_sll";

/* Not the magic bytes of another format: ethernet, linux_sll, ipv4 and rtp
 * shared 0xA1BCDE, and the getter of one took the data of another for its
 * own */
static const uint32_t LINUX_SLL_MAGIC_BYTES = 0x5115A11E;

/*----------------------------------------------------------------------------*/

/* 2 + 2 + 2 + 8 + 2 octets are read: a frame shorter than that is refused,
 * its header is never read behind the frame, and the length of the payload
 * cannot wrap around. */
static const size_t INT_HEADER_MIN_LENGTH = 16;

/* LINKTYPE_LINUX_SLL2: 2 + 2 + 4 + 2 + 1 + 1 + 8 */
static const size_t INT_HEADER_V2_LENGTH = 20;

/*----------------------------------------------------------------------------*/

typedef struct {

    uint32_t magic_bytes;
    ov_format_linux_sll_header header;

    uint8_t version;

    /* The last read gave a frame - header belongs to it */
    bool valid;

} linux_sll_data;

/*----------------------------------------------------------------------------*/

static linux_sll_data *as_linux_sll_data(void *data) {

    if (0 == data)
        return 0;

    if (LINUX_SLL_MAGIC_BYTES != ov_magic_u32(data))
        return 0;

    return (linux_sll_data *)data;
}

/*----------------------------------------------------------------------------*/
/* Read without a cast: the octets of a frame are not aligned */
static uint16_t rd16(uint8_t const *ptr) {

    uint16_t value = 0;
    memcpy(&value, ptr, sizeof(value));
    return ntohs(value);
}

/*----------------------------------------------------------------------------*/

static bool get_linux_sll_header_unsafe(ov_format_linux_sll_header *out,
                                        uint8_t **rd_ptr, size_t *length) {

    OV_ASSERT(0 != out);
    OV_ASSERT(0 != rd_ptr);
    OV_ASSERT(0 != *rd_ptr);
    OV_ASSERT(0 != length);
    OV_ASSERT(0 != length);

    ov_format_linux_sll_header hdr = {0};

    if (*length < INT_HEADER_MIN_LENGTH) {

        ov_log_error("LINUX_SLL header too small");
        goto error;
    }

    uint8_t *ptr = *rd_ptr;
    OV_ASSERT(0 != ptr);

    size_t read_octets = 0;

    hdr.packet_type = rd16(ptr);
    ptr += 2;

    hdr.arphrd_type = rd16(ptr);
    ptr += 2;

    hdr.link_layer_address_length = rd16(ptr);
    if (hdr.link_layer_address_length > sizeof(hdr.link_layer_address)) {
        hdr.link_layer_address_length = sizeof(hdr.link_layer_address);
    }
    ptr += 2;

    memcpy(&hdr.link_layer_address, ptr, 8);
    ptr += 8;

    hdr.protocol_type = rd16(ptr);
    ptr += 2;

    read_octets = (size_t)(ptr - *rd_ptr);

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

static bool get_linux_sll2_header_unsafe(ov_format_linux_sll_header *out,
                                         uint8_t **rd_ptr, size_t *length) {

    OV_ASSERT(0 != out);
    OV_ASSERT(0 != rd_ptr);
    OV_ASSERT(0 != *rd_ptr);
    OV_ASSERT(0 != length);

    ov_format_linux_sll_header hdr = {0};

    if (*length < INT_HEADER_V2_LENGTH) {

        ov_log_error("LINUX_SLL2 header too small");
        return false;
    }

    uint8_t *ptr = *rd_ptr;

    hdr.protocol_type = rd16(ptr);
    ptr += 2;

    // reserved
    ptr += 2;

    uint32_t index = 0;
    memcpy(&index, ptr, sizeof(index));
    hdr.interface_index = ntohl(index);
    ptr += 4;

    hdr.arphrd_type = rd16(ptr);
    ptr += 2;

    hdr.packet_type = *ptr;
    ptr += 1;

    hdr.link_layer_address_length = *ptr;
    if (hdr.link_layer_address_length > sizeof(hdr.link_layer_address)) {
        hdr.link_layer_address_length = sizeof(hdr.link_layer_address);
    }
    ptr += 1;

    memcpy(&hdr.link_layer_address, ptr, 8);
    ptr += 8;

    OV_ASSERT(ptr == *rd_ptr + INT_HEADER_V2_LENGTH);

    *rd_ptr = ptr;
    *length -= INT_HEADER_V2_LENGTH;

    memcpy(out, &hdr, sizeof(hdr));

    return true;
}

/*****************************************************************************
                                   Interface
 ****************************************************************************/

static ov_buffer impl_next_chunk(ov_format *f, size_t requested_bytes,
                                 void *data) {

    UNUSED(requested_bytes);

    ov_buffer payload = {0};

    linux_sll_data *rdata = as_linux_sll_data(data);

    if (0 == rdata) {

        ov_log_error("Expected format linux_sll, but got something different");
        goto error;
    }

    /* Nothing of the frame before stays: its header must not be handed out
     * after a frame which could not be read */

    rdata->header = (ov_format_linux_sll_header){0};
    rdata->valid = false;

    ov_buffer buf = ov_format_payload_read_chunk_nocopy(f, 0);

    if (0 == buf.start) {

        goto error;
    }

    bool ok = false;

    if (2 == rdata->version) {
        ok = get_linux_sll2_header_unsafe(&rdata->header, &buf.start,
                                          &buf.length);
    } else {
        ok = get_linux_sll_header_unsafe(&rdata->header, &buf.start,
                                         &buf.length);
    }

    if (!ok) {

        rdata->header = (ov_format_linux_sll_header){0};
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

    ov_log_error("linux_sll format is read only - cannot write");

    return -1;
}

/*----------------------------------------------------------------------------*/

static void *impl_create_data(ov_format *f, void *options) {

    UNUSED(f);

    uint8_t version = 1;

    if (0 != options) {

        ov_format_option_linux_sll const *sll_options = options;

        if (0 != sll_options->version) {
            version = sll_options->version;
        }
    }

    if ((1 != version) && (2 != version)) {

        ov_log_error("Unknown linux SLL version %" PRIu8 " - only 1 and 2",
                     version);
        return 0;
    }

    linux_sll_data *rdata = calloc(1, sizeof(linux_sll_data));

    if (0 == rdata)
        return 0;

    rdata->magic_bytes = LINUX_SLL_MAGIC_BYTES;
    rdata->version = version;

    return rdata;
}

/*----------------------------------------------------------------------------*/

static void *impl_free_data(void *data) {

    if (0 == as_linux_sll_data(data)) {

        ov_log_error("Internal error: Expected to be called with format "
                     "linux_sll");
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

bool ov_format_linux_sll_install(ov_format_registry *registry) {

    ov_format_handler handler = {
        .next_chunk = impl_next_chunk,
        .write_chunk = impl_write_chunk,
        .create_data = impl_create_data,
        .free_data = impl_free_data,
    };

    return ov_format_registry_register_type(OV_FORMAT_LINUX_SLL_TYPE_STRING,
                                            handler, registry);
}

/*----------------------------------------------------------------------------*/

bool ov_format_linux_sll_get_header(ov_format const *f,
                                    ov_format_linux_sll_header *hdr) {

    if (0 == hdr) {

        ov_log_error("No receiving header given");
        goto error;
    }

    linux_sll_data *rdata = as_linux_sll_data(ov_format_get_custom_data(f));

    if (0 == rdata) {

        ov_log_error("Expected LINUX_SLL format");
        goto error;
    }

    if (!rdata->valid) {
        goto error;
    }

    memcpy(hdr, &rdata->header, sizeof(ov_format_linux_sll_header));

    return true;

error:

    return false;
}
