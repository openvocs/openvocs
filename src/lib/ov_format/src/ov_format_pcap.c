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

#include "../include/ov_format_pcap.h"
#include "../include/ov_format_ethernet.h"
#include "../include/ov_format_linux_sll.h"

#include <ov_base/ov_utils.h>

#include <inttypes.h>
#include <stdbool.h>
#include <stdlib.h>

#include <errno.h>
#include <ov_base/ov_file.h>
#include <ov_log/ov_log.h>

/*****************************************************************************
                                   PCAP DEFs
 ****************************************************************************/

char const *OV_FORMAT_PCAP_TYPE_STRING = "pcap";

/*----------------------------------------------------------------------------*/

static const uint32_t pcap_magic_bytes = 0xa1b2c3d4;

static const size_t pcap_global_header_length = 4 + 2 + 2 + 4 + 4 + 4 + 4;

/*----------------------------------------------------------------------------*/

typedef struct {

    uint32_t magic_bytes;
    ov_format_pcap_global_header global_header;
    ov_format_pcap_packet_header current_packet_header;

    /* The last read gave a packet - current_packet_header belongs to it */
    bool valid;

    /* The last read gave none because the file ended where a record ends */
    bool end_reached;

} pcap_data;

static const size_t pcap_packet_header_length = 4 + 4 + 4 + 4;

/*****************************************************************************
                                   FUNCTIONS
 ****************************************************************************/

static pcap_data *as_pcap_data(void *data) {

    if (0 == data)
        return 0;

    if (pcap_magic_bytes != ov_magic_u32(data))
        return 0;

    return (pcap_data *)data;
}

/*----------------------------------------------------------------------------*/

enum bytes_swapped {

    PCAP_INVALID,
    PCAP_SWAPPED,
    PCAP_PROPER,

};

static enum bytes_swapped detect_bytes_swapped(uint8_t **rd_ptr, size_t *length,
                                               bool *nanoseconds) {

    OV_ASSERT(0 != rd_ptr);
    OV_ASSERT(0 != *rd_ptr);
    OV_ASSERT(0 != length);

    if (*length < 4) {

        goto error;
    }

    uint32_t magic = 0;
    memcpy(&magic, *rd_ptr, sizeof(magic));

    *length -= 4;
    *rd_ptr += 4;

    /* 0xa1b23c4d: the fraction of a second of the timestamps is in
     * nanoseconds, not microseconds. */

    *nanoseconds = false;

    switch (magic) {

    case 0xa1b2c3d4:

        return PCAP_PROPER;

    case 0xa1b23c4d:

        *nanoseconds = true;
        return PCAP_PROPER;

    case 0xd4c3b2a1:

        return PCAP_SWAPPED;

    case 0x4d3cb2a1:

        *nanoseconds = true;
        return PCAP_SWAPPED;

    default:

        /* Entirely wrong magic_bytes -> Not a pcap file */
        return PCAP_INVALID;
    };

error:

    return PCAP_INVALID;
}

/*----------------------------------------------------------------------------*/

static bool get_global_header_unsafe(ov_format_pcap_global_header *out,
                                     uint8_t **rd_ptr, size_t *length) {

    OV_ASSERT(0 != out);
    OV_ASSERT(0 != rd_ptr);
    OV_ASSERT(0 != *rd_ptr);
    OV_ASSERT(0 != length);

    if (pcap_global_header_length > *length) {

        ov_log_error("File too small for a proper PCAP file");
        goto error;
    }

    ov_format_pcap_global_header hdr = {
        .bytes_swapped = false,
    };

    enum bytes_swapped bytes_swapped =
        detect_bytes_swapped(rd_ptr, length, &hdr.nanoseconds);

    if (PCAP_INVALID == bytes_swapped) {

        ov_log_error("No proper magic bytes");
        goto error;
    }

    ov_file_byteorder byteorder = OV_FILE_RAW;

    if (PCAP_SWAPPED == bytes_swapped) {

        hdr.bytes_swapped = true;
        byteorder = OV_FILE_SWAP_BYTES;
    }

    bool ok = ov_file_get_16(&hdr.version_major, rd_ptr, length, byteorder);

    ok = ok && ov_file_get_16(&hdr.version_minor, rd_ptr, length, byteorder);

    ok = ok &&
         ov_file_get_32((uint32_t *)&hdr.thiszone, rd_ptr, length, byteorder);

    ok = ok && ov_file_get_32(&hdr.sigfigs, rd_ptr, length, byteorder);

    ok = ok && ov_file_get_32(&hdr.snaplen, rd_ptr, length, byteorder);

    ok = ok && ov_file_get_32(&hdr.data_link_type, rd_ptr, length, byteorder);

    if (!ok) {

        ov_log_error("Error while reading PCAP global header");
        goto error;
    }

    /* As libpcap: version 2 only (1 is from before 1993), the minor version
     * 4 at most. Anything else is of a format other than read here. */

    if ((2 != hdr.version_major) || (4 < hdr.version_minor)) {

        ov_log_error("Unsupported PCAP version %" PRIu16 ".%" PRIu16
                     " - only 2.0 to 2.4",
                     hdr.version_major, hdr.version_minor);
        goto error;
    }

    memcpy(out, &hdr, sizeof(hdr));

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

/**
 * @param timestamp_valid false if the fraction of a second is out of range.
 * The header is decoded all the same (true is returned): whoever reads
 * needs the length of the record to skip it.
 */
static bool get_packet_header_unsafe(ov_format_pcap_packet_header *out,
                                     uint8_t **rd_ptr, size_t *length,
                                     const bool bytes_swapped,
                                     const bool nanoseconds,
                                     bool *timestamp_valid) {

    OV_ASSERT(0 != out);
    OV_ASSERT(0 != rd_ptr);
    OV_ASSERT(0 != *rd_ptr);
    OV_ASSERT(0 != length);
    OV_ASSERT(0 != timestamp_valid);

    *timestamp_valid = true;

    ov_file_byteorder byteorder = OV_FILE_RAW;

    if (bytes_swapped) {

        byteorder = OV_FILE_SWAP_BYTES;
    }

    if (pcap_packet_header_length > *length) {

        ov_log_error("Too few bytes for proper PCAP packet header");
        goto error;
    }

    ov_format_pcap_packet_header hdr = {0};

    uint32_t fraction = 0;

    bool ok = ov_file_get_32(&hdr.timestamp_secs, rd_ptr, length, byteorder);

    ok = ok && ov_file_get_32(&fraction, rd_ptr, length, byteorder);
    ok = ok &&
         ov_file_get_32(&hdr.length_stored_bytes, rd_ptr, length, byteorder);
    ok = ok &&
         ov_file_get_32(&hdr.length_origin_bytes, rd_ptr, length, byteorder);

    if (!ok) {

        ov_log_error("Could not decode PCAP packet header");
        goto error;
    }

    if (nanoseconds) {

        if (fraction >= 1000000000U) {
            ov_log_error("PCAP packet nanosecond fraction out of range: %" PRIu32,
                         fraction);
            *timestamp_valid = false;
            fraction = 0;
        }

        hdr.timestamp_nsecs = fraction;
        hdr.timestamp_usecs = fraction / 1000;

    } else {

        if (fraction >= 1000000U) {
            ov_log_error("PCAP packet microsecond fraction out of range: %" PRIu32,
                         fraction);
            *timestamp_valid = false;
            fraction = 0;
        }

        hdr.timestamp_usecs = fraction;
        hdr.timestamp_nsecs = fraction * 1000;
    }

    memcpy(out, &hdr, sizeof(ov_format_pcap_packet_header));

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

static ov_buffer impl_next_chunk(ov_format *f, size_t req_bytes, void *data) {

    UNUSED(req_bytes);

    ov_buffer payload = {0};

    pcap_data *pcap_data = as_pcap_data(data);

    if (0 == pcap_data) {

        ov_log_error("Internal error: function was called expecting PCAP "
                     "format");
        goto error;
    }

    /* Nothing of the packet before stays: its header must not be handed
     * out after a packet which could not be read */

    pcap_data->current_packet_header = (ov_format_pcap_packet_header){0};
    pcap_data->valid = false;
    pcap_data->end_reached = false;

    ov_format_pcap_packet_header hdr = {0};
    bool timestamp_valid = true;

    /* A packet without content is skipped: a chunk without content is "no
     * more data" for whoever reads, and to read 0 octets is to read all that
     * is left - the remainder of the file would be the packet. */

    do {

        /* Nothing left where a record starts is the end of the file, no
         * error: whoever reads can tell it from a record which is cut
         * off. */

        if (!ov_format_has_more_data(f)) {
            pcap_data->end_reached = true;
            goto error;
        }

        ov_buffer buf =
            ov_format_payload_read_chunk_nocopy(f, pcap_packet_header_length);

        if (0 == buf.start) {
            ov_log_error("Could not read next packet header");
            goto error;
        }

        if (!get_packet_header_unsafe(&hdr, &buf.start, &buf.length,
                                      pcap_data->global_header.bytes_swapped,
                                      pcap_data->global_header.nanoseconds,
                                      &timestamp_valid)) {
            goto error;
        }

        // refused, and no content to skip
        if ((!timestamp_valid) && (0 == hdr.length_stored_bytes)) {
            goto error;
        }

    } while (0 == hdr.length_stored_bytes);

    ov_buffer buf =
        ov_format_payload_read_chunk_nocopy(f, hdr.length_stored_bytes);

    // less than stored: the file ends within the packet
    if ((0 == buf.start) || (buf.length != hdr.length_stored_bytes)) {

        ov_log_error("Could not read packet payload, expected %" PRIu32
                     " bytes of payload",
                     hdr.length_stored_bytes);
        goto error;
    }

    /* A record whose timestamp is refused is skipped like the corrupt ones
     * below, after its content is read: else the content is taken for the
     * header of the next record, and all behind it is read out of step. */

    if (!timestamp_valid) {
        goto error;
    }

    /* As libpcap and Wireshark: more stored than captured at most (snaplen,
     * 0 is "no limit" in some writers) or than there was is a corrupt
     * record. The packet is skipped - it was read above - the next read is
     * the packet behind. */

    uint32_t snaplen = pcap_data->global_header.snaplen;

    if ((0 != snaplen) && (hdr.length_stored_bytes > snaplen)) {

        ov_log_error("PCAP record of %" PRIu32
                     " octets larger than snaplen %" PRIu32,
                     hdr.length_stored_bytes, snaplen);
        goto error;
    }

    if (hdr.length_stored_bytes > hdr.length_origin_bytes) {

        ov_log_error("PCAP record corrupt: %" PRIu32
                     " octets stored of a packet of %" PRIu32,
                     hdr.length_stored_bytes, hdr.length_origin_bytes);
        goto error;
    }

    pcap_data->current_packet_header = hdr;
    pcap_data->valid = true;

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

    ov_log_error("pcap format is read only - cannot write");

    return -1;
}

/*----------------------------------------------------------------------------*/

static void *impl_data_create(ov_format *f, void *options) {

    UNUSED(options);

    pcap_data *data = 0;

    /* Read only: there is no header to read in a file to be written */

    if (OV_READ != ov_format_get_mode(f)) {

        ov_log_error("pcap format is read only - cannot create it for "
                     "writing");
        goto error;
    }

    ov_buffer header =
        ov_format_payload_read_chunk_nocopy(f, pcap_global_header_length);

    if (0 == header.start) {

        ov_log_error("Could not read PCAP header");
        goto error;
    }

    ov_format_pcap_global_header global_header = {0};

    if (!get_global_header_unsafe(&global_header, &header.start,
                                  &header.length)) {

        ov_log_error("Could not decode global PCAP header");
        goto error;
    }

    data = calloc(1, sizeof(pcap_data));

    if (0 == data)
        return 0;

    data->magic_bytes = pcap_magic_bytes;
    data->global_header = global_header;

    return data;

error:

    return 0;
}

/*----------------------------------------------------------------------------*/

static void *impl_data_free(void *data) {

    pcap_data *pcap = as_pcap_data(data);

    if (0 == pcap)
        return data;

    free(pcap);
    pcap = 0;

    return pcap;
}

/*****************************************************************************
                                     PUBLIC
 ****************************************************************************/

bool ov_format_pcap_install(ov_format_registry *registry) {

    ov_format_handler handler = {

        .next_chunk = impl_next_chunk,
        .write_chunk = impl_write_chunk,
        .create_data = impl_data_create,
        .free_data = impl_data_free,

    };

    return ov_format_registry_register_type(OV_FORMAT_PCAP_TYPE_STRING, handler,
                                            registry);
}

/*----------------------------------------------------------------------------*/

bool ov_format_pcap_get_global_header(ov_format const *f,
                                      ov_format_pcap_global_header *hdr) {

    if (0 == hdr)
        goto error;

    pcap_data *pcap = as_pcap_data(ov_format_get_custom_data(f));

    if (0 == pcap) {

        ov_log_error("Could not get pcap custom data - not a pcap format?");
        goto error;
    }

    memcpy(hdr, &pcap->global_header, sizeof(*hdr));

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_format_pcap_get_current_packet_header(
    ov_format const *f, ov_format_pcap_packet_header *hdr) {

    pcap_data *data = as_pcap_data(ov_format_get_custom_data(f));

    if (0 == data) {

        ov_log_error("Internal error: Expected to be called on a  PCAP file");
        goto error;
    }

    if (0 == hdr) {

        ov_log_error("Null pointer");
        goto error;
    }

    if (!data->valid) {
        goto error;
    }

    memcpy(hdr, &data->current_packet_header,
           sizeof(ov_format_pcap_packet_header));

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_format_pcap_end_reached(ov_format const *f) {

    if ((0 == f) || (0 == f->type) ||
        (0 != strcmp(OV_FORMAT_PCAP_TYPE_STRING, f->type))) {
        return false;
    }

    pcap_data *data = as_pcap_data(ov_format_get_custom_data(f));

    return (0 != data) && data->end_reached;
}

/*----------------------------------------------------------------------------*/

int ov_format_pcap_print_global_header(FILE *out,
                                       ov_format_pcap_global_header *hdr) {

    if (0 == out)
        return -EINVAL;

    if (0 == hdr)
        return -EINVAL;

    return fprintf(out,
                   "bytes swapped: %s\n"
                   "timestamps: %s\n"
                   "version: %" PRIu16 ".%" PRIu16 "\n"
                   "thiszone %" PRIi32 "\n"
                   "sigfigs %" PRIu32 "\n"
                   "snaplen %" PRIu32 "\n"
                   "network %" PRIu32 "\n",
                   hdr->bytes_swapped ? "yes" : "no",
                   hdr->nanoseconds ? "nanoseconds" : "microseconds",
                   hdr->version_major, hdr->version_minor, hdr->thiszone,
                   hdr->sigfigs, hdr->snaplen, hdr->data_link_type);
}

/*----------------------------------------------------------------------------*/

ov_format *ov_format_pcap_create_network_layer_format(ov_format *pcap_fmt) {

    ov_format *network_layer = 0;

    ov_format_pcap_global_header hdr = {0};

    if (!ov_format_pcap_get_global_header(pcap_fmt, &hdr)) {

        ov_log_error("Could not get global PCAP header");
        goto error;
    }

    /* PCAPs don't save the CRC32 footer */
    ov_format_option_ethernet fo_ethernet = {
        .crc_present = false,
    };

    /* For linux SLL, the network layer is dispatched by the protocol type
     * of each frame, as for ethernet: IPv4 or IPv6, whatever the SLL header
     * says, with options of its own. */

    ov_format_option_linux_sll fo_sll = {
        .version = 1,
    };

    switch (hdr.data_link_type) {

    case OV_FORMAT_PCAP_LINKTYPE_ETHERNET:

        network_layer =
            ov_format_as(pcap_fmt, OV_FORMAT_ETHERNET_DISPATCHER_TYPE_STRING,
                         &fo_ethernet, 0);

        break;

    case OV_FORMAT_PCAP_LINKTYPE_LINUX_SLL2:

        fo_sll.version = 2;

        OV_FALLTHROUGH;

    case OV_FORMAT_PCAP_LINKTYPE_LINUX_SLL:

        network_layer = ov_format_as(
            pcap_fmt, OV_FORMAT_LINUX_SLL_DISPATCHER_TYPE_STRING, &fo_sll, 0);

        break;

    default:

        ov_log_error("Unsupported link layer format: %" PRIu32,
                     hdr.data_link_type);
    }

error:

    return network_layer;
}
