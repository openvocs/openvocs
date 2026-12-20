/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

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

        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

        ------------------------------------------------------------------------
*/
#include "../include/ov_rtcp.h"
#include <ov_base/ov_registered_cache.h>
#include <ov_base/ov_string.h>
#include <arpa/inet.h>
#include <stdatomic.h>

/*----------------------------------------------------------------------------*/

char const *ov_rtcp_type_to_string(ov_rtcp_type type) {

    switch (type) {

    case OV_RTCP_INVALID:

        return "INVALID";

    case OV_RTCP_RECEIVER_REPORT:

        return "RECEIVER REPORT";

    case OV_RTCP_SENDER_REPORT:

        return "SENDER REPORT";

    case OV_RTCP_SOURCE_DESC:

        return "SOURCE DESC";

    case OV_RTCP_BYE:

        return "BYE";

    default:
        OV_ASSERT(0 && "MUST NEVER HAPPEN");
        return "INVALID";
    };
}

/*----------------------------------------------------------------------------*/

#define HEADER_LEN_OCTETS 4
#define CNAME_TYPE 0x01

#define MAGIC_BYTES 0xa387127a
/* of a message within the cache: no ov_rtcp_message, only the cache frees it */
#define CACHED_MAGIC_BYTES 0xa387127b

struct ov_rtcp_message_struct {

    uint32_t magic_bytes;

    size_t len_octets;
    ov_rtcp_type type;
};

/*----------------------------------------------------------------------------*/

#define MAX_NUM_CHUNKS 31

typedef struct {

    ov_rtcp_message general;

    // number of chunks in use
    size_t num_chunks;

    struct {

        uint32_t ssrc;
        // Text is max 255 in RTCP, but it is not null-terminated, hence we need
        // one additional byte for the 0
        char cname[255 + 1];

    } chunks[MAX_NUM_CHUNKS];

} sdes_message;

static _Atomic(ov_registered_cache *) g_sdes_cache = 0;

/*----------------------------------------------------------------------------*/

static bool init_message(ov_rtcp_message *self, ov_rtcp_type type,
                         size_t payload_len_octets) {

    if (0 == self) {
        return false;
    } else {
        self->magic_bytes = MAGIC_BYTES;
        self->type = type;
        self->len_octets = HEADER_LEN_OCTETS + payload_len_octets;
        return true;
    }
}

/*----------------------------------------------------------------------------*/

static sdes_message *new_sdes_message(size_t len_octets) {

    sdes_message *msg = ov_registered_cache_get(
        atomic_load_explicit(&g_sdes_cache, memory_order_acquire));

    if (0 == msg) {

        msg = calloc(1, sizeof(sdes_message));

    } else {

        memset(msg, 0, sizeof(*msg));
    }

    /* Each message is initialized, one from the cache as well: the memset
     * clears its magic bytes of the cache and its former content. */
    if (0 != msg) {
        init_message(&msg->general, OV_RTCP_SOURCE_DESC, len_octets);
    }

    return msg;
}
/*----------------------------------------------------------------------------*/

static ov_rtcp_message *as_rtcp_message(void *ptr) {

    ov_rtcp_message *msg = ptr;

    if ((0 == ptr) || (!(MAGIC_BYTES == msg->magic_bytes))) {

        return 0;

    } else {

        return msg;
    }
}

/*----------------------------------------------------------------------------*/

ov_rtcp_message *ov_rtcp_message_free(ov_rtcp_message *self) {

    if (0 == self) {
        return 0;
    }

    if (0 == as_rtcp_message(self)) {

        return self;
    }

    /* Within the cache a message has other magic bytes: a second free of
     * the same pointer is refused by the check above while it is in the
     * cache, so a message is never twice in it. Once it is handed out
     * again, or freed for good, a second free is undefined. */
    if (OV_RTCP_SOURCE_DESC == self->type) {
        self->magic_bytes = CACHED_MAGIC_BYTES;
        if (0 == ov_registered_cache_put(
                     atomic_load_explicit(&g_sdes_cache, memory_order_acquire),
                     self)) {
            return 0;
        }
    }

    self->magic_bytes = 0;

    // Every message is a single allocation, whatever its type: SDES
    // messages embed the generic message as first member, all others
    // (sender/receiver reports, BYE, unsupported types decoded as
    // OV_RTCP_INVALID) are plain ov_rtcp_message objects.
    return ov_free(self);
}

/*----------------------------------------------------------------------------*/

size_t ov_rtcp_message_len_octets(ov_rtcp_message const *self) {

    if (0 != as_rtcp_message((void *)self)) {

        return self->len_octets;

    } else {

        return 0;
    }
}

/*****************************************************************************
                                     Decode
 ****************************************************************************/

struct data {

    uint8_t const *ptr;
    size_t length;
};

static struct data to_data(uint8_t const **in, size_t *lenoctets) {

    if ((0 == in) || (0 == *in) || (0 == lenoctets)) {
        return (struct data){0};
    } else {

        return (struct data){
            .ptr = *in,
            .length = *lenoctets,
        };
    }
}

/*----------------------------------------------------------------------------*/

static ov_rtcp_type to_type(uint8_t n) {

    switch (n) {

    case 200:
        return OV_RTCP_SENDER_REPORT;

    case 201:
        return OV_RTCP_RECEIVER_REPORT;

    case 202:
        return OV_RTCP_SOURCE_DESC;

    case 203:
        return OV_RTCP_BYE;

    default:
        return OV_RTCP_INVALID;
    };
}

/*----------------------------------------------------------------------------*/

struct rtcp_header {

    ov_rtcp_type type;
    // Length of the REMAINDER OF THE RTCP frame (without header!)
    size_t length;

    struct {
        bool pad : 1;
        unsigned count : 5; // Interpretation depends on type
    };

    /* A header was decoded. Not to be told by the length: a message
     * without content (as a BYE without sources) has a length of 0. */
    bool valid;
};

/*----------------------------------------------------------------------------*/

static struct rtcp_header decode_header(struct data *data) {

    struct rtcp_header header = {0};
    header.type = OV_RTCP_INVALID;

    /* What is wrong with a datagram is decided by who sends it: not
     * written into the log of errors for each of them */

    if ((0 == data) || (4 > data->length)) {

        return header;

    } else if (0x80 != (data->ptr[0] & 0xc0)) {

        return header;

    } else {

        header.pad = (data->ptr[0] & 0x20);

        header.count = data->ptr[0] & 0x1f;
        header.type = to_type(data->ptr[1]);
        // the packet starts wherever it does: no aligned access
        header.length = (((size_t)data->ptr[2] << 8) | data->ptr[3]) * 4;
        header.valid = true;

        data->ptr += 4;
        data->length -= 4;

        return header;
    }
}

/*----------------------------------------------------------------------------*/

static bool copy_text(char *target, size_t target_capacity_octets,
                      uint8_t const *src, size_t octets_to_copy) {

    if ((0 == target) || (!(target_capacity_octets >= octets_to_copy + 1))) {
        return false;
    } else {

        memcpy(target, src, octets_to_copy);
        target[octets_to_copy] = 0;
        return true;
    }
}

/*----------------------------------------------------------------------------*/

static size_t pad_octets_to_align(size_t num_unaligned_octets) {

    return (4 - num_unaligned_octets % 4) % 4;
}

/*----------------------------------------------------------------------------*/

static bool get_item(uint8_t const **in, size_t *in_octets, uint8_t item_type,
                     char *target_buffer,
                     size_t target_buffer_capacity_octets) {

    /* Parses the items of one SDES chunk (RFC 3550 6.5), starting right
     * after the SSRC. *in_octets MUST be the number of octets left within
     * this RTCP packet. On success *in and *in_octets are advanced past the
     * terminating null octet(s) to the next 32 bit boundary, i.e. to the
     * start of the next chunk. */

    if ((0 == in) || (0 == *in) || (0 == in_octets)) {
        return false;
    }

    uint8_t const *data = *in;
    size_t remaining = *in_octets;

    // Octets consumed since the chunk start (SSRC included), required to
    // find the next 32 bit boundary
    size_t consumed_octets = 4;
    bool found = false;

    while (true) {

        if (!(remaining >= 1)) {

            return false;

        } else if (0 == data[0]) {

            // End of item list: one null octet, then null octets up to the
            // next 32 bit boundary
            size_t skip = 1 + pad_octets_to_align(consumed_octets + 1);

            if (!(remaining >= skip)) {
                return false;
            }

            *in = data + skip;
            *in_octets = remaining - skip;

            /* A chunk without the item looked for is a valid one (the
             * target stays empty). It failed the entire message. */
            UNUSED(found);
            return true;

        } else if (!(remaining >= 2)) {

            return false;

        } else {

            size_t len_item_octets = data[1];

            if (!(len_item_octets <= remaining - 2)) {

                return false;

            } else if (data[0] == item_type) {

                found = copy_text(target_buffer, target_buffer_capacity_octets,
                                  data + 2, len_item_octets);
            }

            data += 2 + len_item_octets;
            remaining -= 2 + len_item_octets;
            consumed_octets += 2 + len_item_octets;
        }
    }
}

/*----------------------------------------------------------------------------*/

static bool parse_chunk(uint8_t const **in, size_t *in_num_octets,
                        size_t chunk_index, sdes_message *msg) {

    if ((0 == in) || (0 == in_num_octets) || (0 == msg) ||
        (!(chunk_index < MAX_NUM_CHUNKS)) || (!(*in_num_octets >= 4))) {

        return false;

    } else {

        size_t num_octets = *in_num_octets;
        uint8_t const *data = *in;

        uint32_t ssrc = 0;
        memcpy(&ssrc, data, sizeof(ssrc));
        ssrc = ntohl(ssrc);
        data += 4;
        num_octets -= 4;

        if (!get_item(&data, &num_octets, 1, msg->chunks[chunk_index].cname,
                      sizeof(msg->chunks[chunk_index].cname))) {

            return false;

        } else {

            *in = data;
            *in_num_octets = num_octets;
            msg->chunks[chunk_index].ssrc = ssrc;
            msg->num_chunks = chunk_index + 1;
            return true;
        }
    }
}

/*----------------------------------------------------------------------------*/

static bool parse_chunks(uint8_t const *in, size_t in_num_octets,
                         size_t num_chunks, sdes_message *msg) {

    if ((0 == in) || (0 == msg)) {

        return false;

    } else {

        for (size_t i = 0; i < num_chunks; ++i) {

            if (!parse_chunk(&in, &in_num_octets, i, msg)) {
                return false;
            }
        }

        return true;
    }
}

/*----------------------------------------------------------------------------*/

static ov_rtcp_message *decode_sdes(struct rtcp_header header,
                                    struct data data) {

    if (0 == header.count) {

        // no chunk at all
        sdes_message *msg = new_sdes_message(header.length);
        return (0 == msg) ? 0 : &msg->general;

    } else {

        sdes_message *msg = new_sdes_message(header.length);

        if (0 == msg)
            return 0;

        // Only the octets of this RTCP packet, not the remainder of a
        // compound packet
        if (parse_chunks(data.ptr, header.length, header.count, msg)) {

            return &msg->general;

        } else {

            /* Freed here, not by ov_rtcp_message_free: it refuses (and
             * leaks) what it does not take for a message, which the
             * analyzer cannot rule out. This one was created above. */
            msg->general.magic_bytes = 0;
            free(msg);
            return 0;
        }
    }
}

/*----------------------------------------------------------------------------*/

static ov_rtcp_message *decode_generic_message(struct rtcp_header header,
                                               struct data data) {

    UNUSED(data);

    ov_rtcp_message *msg = calloc(1, sizeof(ov_rtcp_message));

    if (0 != msg) {
        init_message(msg, header.type, header.length);
    }

    return msg;
}

/*----------------------------------------------------------------------------*/

ov_rtcp_message *ov_rtcp_message_decode(uint8_t const **buf,
                                        size_t *lenoctets) {

    struct data data = to_data(buf, lenoctets);

    struct rtcp_header header = decode_header(&data);

    /* Only a header which could not be decoded ends here. A length of 0
     * did as well, without the header being skipped: a BYE without
     * sources ended a compound packet, whatever followed was lost. */
    if (!header.valid) {

        return 0;

    } else if (data.length < header.length) {

        return 0;

    } else {

        size_t wire_payload_len = header.length;
        ov_rtcp_message *msg = 0;

        /* RFC 3550 Section 6.1: if the padding (P) bit is set, the last
         * octet of the packet contains the count of padding octets (itself
         * included), which MUST be non-zero and fit within the payload. */
        if (header.pad) {

            if (0 == wire_payload_len) {
                goto advance;
            }

            uint8_t pad_octets = data.ptr[wire_payload_len - 1];
            if ((0 == pad_octets) || ((size_t)pad_octets > wire_payload_len)) {
                goto advance;
            }

            header.length = wire_payload_len - (size_t)pad_octets;
        }

        switch (header.type) {

        case OV_RTCP_SOURCE_DESC:

            msg = decode_sdes(header, data);
            break;

        case OV_RTCP_BYE:
        case OV_RTCP_INVALID:
        case OV_RTCP_RECEIVER_REPORT:
        case OV_RTCP_SENDER_REPORT:

            msg = decode_generic_message(header, data);
            break;

        default:
            OV_ASSERT(0 && "MUST NEVER HAPPEN");
            return 0;
        };

        if (0 != msg)
            msg->len_octets = wire_payload_len + 4;

    advance:
        // Skip over the framed RTCP packet so compound packet decoding
        // can continue to subsequent packets even if this one was malformed.
        {
            size_t consumed_octets =
                wire_payload_len + (size_t)(data.ptr - *buf);
            *buf += consumed_octets;
            *lenoctets -= consumed_octets;

            OV_ASSERT(*buf == data.ptr + wire_payload_len);
        }

        return msg;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_rtcp_message_decode_next(uint8_t const **buf, size_t *lenoctets,
                                 ov_rtcp_message **msg) {

    if (0 == msg) {
        return false;
    }

    *msg = 0;

    if ((0 == buf) || (0 == *buf) || (0 == lenoctets) || (0 == *lenoctets)) {
        return false;
    }

    size_t const before = *lenoctets;

    *msg = ov_rtcp_message_decode(buf, lenoctets);

    /* A packet which was skipped returns 0 as well, but its octets were
     * consumed: every packet consumed has at least the 4 octets of its
     * header, so the loop of the caller ends. */
    return (0 != *msg) || (*lenoctets < before);
}

/*****************************************************************************
                                     encode
 ****************************************************************************/

static size_t pad_octets_to_align(size_t num_unaligned_octets);

/**
 * Octets an SDES message is encoded to, header included: for each chunk
 * the SSRC, the CNAME item if there is one, and the end of the items up to
 * the next 32 bit boundary.
 */
static size_t sdes_encoded_len_octets(ov_rtcp_message const *self) {

    sdes_message const *msg = (sdes_message const *)self;
    size_t octets = HEADER_LEN_OCTETS;

    for (size_t i = 0; (i < msg->num_chunks) && (i < MAX_NUM_CHUNKS); ++i) {

        size_t chunk = 4;
        size_t cname_len = strnlen(msg->chunks[i].cname, 255);

        if (0 < cname_len)
            chunk += 2 + cname_len;

        chunk += 1;
        chunk += pad_octets_to_align(chunk);

        octets += chunk;
    }

    return octets;
}

/*----------------------------------------------------------------------------*/

static bool encode_header(ov_rtcp_message const *self, uint8_t **out,
                          size_t *out_len) {

    if ((0 == self) || (0 == out) || (0 == *out) || (0 == out_len) ||
        (!(4 <= *out_len)) ||
        (!(OV_RTCP_SOURCE_DESC == ov_rtcp_message_type(self)))) {

        return false;

    } else {

        uint8_t *write_ptr = *out;

        /* Count and length are the ones of what is written: all chunks,
         * each with its CNAME. They were 1 and the length of the packet
         * the message was decoded from, while one chunk was written. */

        size_t num_chunks = ((sdes_message const *)self)->num_chunks;

        write_ptr[0] = 0x80 | (uint8_t)(num_chunks & 0x1f);
        write_ptr[1] = 202;

        // Remember: Size is size without header, in 32 bit words
        size_t payload_words = (sdes_encoded_len_octets(self) - 4) / 4;

        write_ptr[2] = (uint8_t)(payload_words >> 8);
        write_ptr[3] = (uint8_t)(payload_words & 0xff);

        *out = write_ptr + 4;
        *out_len -= 4;

        return true;
    }
}

/*----------------------------------------------------------------------------*/

static bool encode_ssrc(uint32_t ssrc, uint8_t **out, size_t *out_len) {

    if ((0 == out) || (0 == *out) || (0 == out_len) || (!(4 <= *out_len))) {

        return false;

    } else {

        uint8_t *write_ptr = *out;

        ssrc = htonl(ssrc);
        uint8_t *ssrc_bp = (uint8_t *)&ssrc;

        write_ptr[0] = ssrc_bp[0];
        write_ptr[1] = ssrc_bp[1];
        write_ptr[2] = ssrc_bp[2];
        write_ptr[3] = ssrc_bp[3];

        *out = write_ptr + 4;
        *out_len -= 4;

        return true;
    }
}

/*----------------------------------------------------------------------------*/

static bool encode_cname_entry(char const *cname, uint8_t **out,
                               size_t *out_len) {

    size_t cname_len = ov_string_len(cname);

    if ((0 == cname) || (0 == out) || (0 == *out) || (0 == out_len) ||
        (!(cname_len < 256)) || (!(cname_len + 2 <= *out_len))) {

        return false;

    } else {

        uint8_t *write_ptr = *out;

        write_ptr[0] = CNAME_TYPE;
        write_ptr[1] = (uint8_t)cname_len;

        *out += 2;

        memcpy(*out, (uint8_t const *)cname, cname_len);

        *out += cname_len;
        *out_len -= cname_len + 2;

        return true;
    }
}

/*----------------------------------------------------------------------------*/

static bool align_to_32_bit_boundary(uint8_t **data, size_t *num_octets,
                                     size_t consumed_octets) {

    if ((0 != data) && (0 != *data) && (0 != num_octets)) {

        size_t num_octets_to_pad = pad_octets_to_align(consumed_octets);

        if (!(num_octets_to_pad <= *num_octets)) {
            return false;
        }

        memset(*data, 0, num_octets_to_pad);
        *data += num_octets_to_pad;
        *num_octets -= num_octets_to_pad;

        return true;

    } else {

        return false;
    }
}

/*----------------------------------------------------------------------------*/

static bool terminate_item_list(uint8_t **out, size_t *out_len) {

    if ((0 == out) || (0 == *out) || (0 == out_len) || (!(1 <= *out_len))) {
        return false;
    }

    **out = 0;
    *out += 1;
    *out_len -= 1;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool encode_sdes(ov_rtcp_message const *self, uint8_t **out,
                        size_t *out_len) {

    if ((0 == self) || (0 == out) || (0 == *out) || (0 == out_len)) {

        return false;

    } else {

        sdes_message const *msg = (sdes_message const *)self;

        for (size_t i = 0; (i < msg->num_chunks) && (i < MAX_NUM_CHUNKS);
             ++i) {

            uint8_t *start = *out;
            char const *cname = ov_rtcp_message_sdes_cname(self, i);

            if (!encode_ssrc(msg->chunks[i].ssrc, out, out_len))
                return false;

            // a chunk without CNAME has no item
            if ((0 != cname) && (!encode_cname_entry(cname, out, out_len)))
                return false;

            if ((!terminate_item_list(out, out_len)) ||
                (!align_to_32_bit_boundary(out, out_len, (size_t)(*out - start))))
                return false;
        }

        return true;
    }
}

/*----------------------------------------------------------------------------*/

static size_t calc_required_octets(ov_rtcp_message const *msgs[]) {

    if (0 == msgs)
        return 0;

    size_t octets = 0;

    for (size_t i = 0; 0 != msgs[i]; ++i) {

        /* Only SDES messages can be encoded: one of another type fails the
         * whole packet, before a buffer is allocated for it */
        if (OV_RTCP_SOURCE_DESC != ov_rtcp_message_type(msgs[i])) {
            octets = 0;
            break;
        }

        size_t msg_octets = sdes_encoded_len_octets(msgs[i]);

        if (4 > msg_octets) {
            octets = 0;
            break;

        } else if (msg_octets > (SIZE_MAX - octets)) {

            octets = 0;
            break;

        } else {

            octets += msg_octets;
        }
    }

    return octets;
}

/*----------------------------------------------------------------------------*/

static bool encode_message(ov_rtcp_message const *self, uint8_t **data,
                           size_t *len) {

    if (encode_header(self, data, len)) {

        switch (ov_rtcp_message_type(self)) {

        case OV_RTCP_SOURCE_DESC:

            return encode_sdes(self, data, len);

        default:

            return false;
        };

    } else {

        return false;
    }
}

/*----------------------------------------------------------------------------*/

ov_buffer *ov_rtcp_messages_encode(ov_rtcp_message const *msgs[]) {

    size_t required_octets = calc_required_octets(msgs);

    if (4 > required_octets) {

        return 0;

    } else {

        OV_ASSERT(4 <= required_octets);

        ov_buffer *buffer = ov_buffer_create(required_octets);
        if (0 == buffer)
            return 0;

        uint8_t *data = buffer->start;
        size_t len = required_octets;

        bool ok = true;

        for (size_t i = 0; ok && (0 != msgs[i]); ++i) {
            ok = encode_message(msgs[i], &data, &len);
        }

        if (ok) {

            buffer->length = (size_t)(data - buffer->start);

        } else {

            buffer = ov_buffer_free(buffer);
        }

        return buffer;
    }
}

/*----------------------------------------------------------------------------*/

ov_rtcp_type ov_rtcp_message_type(ov_rtcp_message const *self) {

    if (0 != as_rtcp_message((void *)self)) {

        return self->type;

    } else {

        return OV_RTCP_INVALID;
    }
}

/*----------------------------------------------------------------------------*/

static size_t calculate_sdes_msg_len(char const *cname) {

    // SSRC, CNAME item, null octet terminating the item list (RFC 3550 6.5)
    size_t payload_len = 4 + 2 + ov_string_len(cname) + 1;

    payload_len += pad_octets_to_align(payload_len);

    OV_ASSERT(0 == payload_len % 4);

    return payload_len;
}

/*----------------------------------------------------------------------------*/

ov_rtcp_message *ov_rtcp_message_sdes(char const *cname, uint32_t ssrc) {

    size_t cname_len = ov_string_len(cname);

    if (!(cname_len < 256)) {

        return 0;

    } else {

        sdes_message *msg = new_sdes_message(calculate_sdes_msg_len(cname));

        if (0 == msg)
            return 0;

        msg->num_chunks = 1;

        ov_string_copy(msg->chunks[0].cname, cname,
                       sizeof(msg->chunks[0].cname));
        msg->chunks[0].ssrc = ssrc;

        return &msg->general;
    }
}

/*----------------------------------------------------------------------------*/

uint32_t ov_rtcp_message_sdes_ssrc(ov_rtcp_message const *self,
                                   size_t chunk_index) {

    if ((!(OV_RTCP_SOURCE_DESC == ov_rtcp_message_type(self))) ||
        (!(chunk_index < ((sdes_message const *)self)->num_chunks))) {
        return 0;

    } else {

        return ((sdes_message *)self)->chunks[chunk_index].ssrc;
    }
}

/*----------------------------------------------------------------------------*/

static char const *canonize_cname(char const *cname) {

    if ((0 == cname) || (0 == cname[0])) {
        return 0;
    } else {
        return cname;
    }
}

/*----------------------------------------------------------------------------*/

char const *ov_rtcp_message_sdes_cname(ov_rtcp_message const *self,
                                       size_t chunk_index) {

    sdes_message const *sdes_msg = (sdes_message const *)self;

    if ((!(OV_RTCP_SOURCE_DESC == ov_rtcp_message_type(self))) ||
        (!(chunk_index < sdes_msg->num_chunks))) {
        return 0;

    } else {

        return canonize_cname(sdes_msg->chunks[chunk_index].cname);
    }
}

/*----------------------------------------------------------------------------*/

/* Frees a message of the cache (or one in use), anything else is refused */
static void *rtcp_free(void *vptr) {

    ov_rtcp_message *msg = vptr;
    if ((0 == msg) || ((MAGIC_BYTES != msg->magic_bytes) &&
                       (CACHED_MAGIC_BYTES != msg->magic_bytes)))
        return vptr;

    msg->magic_bytes = 0;
    return ov_free(msg);
}

/*----------------------------------------------------------------------------*/

void ov_rtcp_enable_caching(size_t capacity) {

    ov_registered_cache_config cfg = {

        .capacity = capacity,
        .item_free = rtcp_free,

    };

    // (NULL: the one which is there stays)
    ov_registered_cache *cache = ov_registered_cache_extend("rtcp_sdes", cfg);
    if (cache)
        atomic_store_explicit(&g_sdes_cache, cache, memory_order_release);

    OV_ASSERT(0 !=
              atomic_load_explicit(&g_sdes_cache, memory_order_acquire));
}

/*----------------------------------------------------------------------------*/
