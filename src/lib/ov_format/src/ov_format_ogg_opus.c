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

        @author         Michael J. Beer, DLR/GSOC

        ------------------------------------------------------------------------
*/

#include "../include/ov_format_ogg_opus.h"
#include "../include/ov_format_ogg.h"
#include "ov_format_ogg_internal.h"
#include <ctype.h>
#include <math.h>
#include <ov_arch/ov_byteorder.h>
#include <ov_base/ov_random.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_utils.h>

/*----------------------------------------------------------------------------*/

char const *OV_FORMAT_OGG_OPUS_TYPE_STRING = "ogg/opus";
const uint16_t OV_OGG_OPUS_PRESKIP_SAMPLES = 3840;

/*----------------------------------------------------------------------------*/

static size_t encode32(uint32_t u32, uint8_t *out) {

    OV_ASSERT((0 != out) && (0 != out));

    u32 = OV_H32TOLE(u32);
    memcpy(out, &u32, sizeof(u32));

    return sizeof(u32);
}

/*----------------------------------------------------------------------------*/

static uint32_t decode32(uint8_t const **in) {

    if (ov_ptr_valid(in, "Cannot decode integer - no input") &&
        ov_ptr_valid(*in, "Cannot decode integer - no input")) {

        uint32_t val = 0;
        memcpy(&val, *in, 4);
        *in += 4;
        return OV_LE32TOH(val);

    } else {
        return 0;
    }
}

/*----------------------------------------------------------------------------*/

static size_t encode16(uint16_t u16, uint8_t *out) {

    OV_ASSERT((0 != out) && (0 != out));

    u16 = OV_H16TOLE(u16);
    memcpy(out, &u16, sizeof(u16));

    return sizeof(u16);
}

/*----------------------------------------------------------------------------*/

static uint16_t decode16(uint8_t const **in) {

    if (ov_ptr_valid(in, "Cannot decode integer - no input") &&
        ov_ptr_valid(*in, "Cannot decode integer - no input")) {

        uint16_t val = 0;
        memcpy(&val, *in, 2);
        *in += 2;
        return OV_LE16TOH(val);

    } else {
        return 0;
    }
}

/*****************************************************************************
                                    Strings
 ****************************************************************************/

static size_t encode_string(char const *str, uint8_t *write_ptr,
                            size_t write_capacity_octets) {

    size_t str_len = ov_string_len(str);

    if (ov_cond_valid((write_capacity_octets >= 4) &&
                          (str_len <= write_capacity_octets - 4) &&
                          (str_len <= UINT32_MAX),
                      "Cannot write Comment Header - string too long") &&
        ov_ptr_valid(write_ptr,
                     "cannot write Comment Header - no memory (0 pointer)") &&
        ov_cond_valid(4 == encode32((uint32_t)str_len, write_ptr),
                      "Cannot write Comment Header - could not write string "
                      "length")) {

        memcpy(write_ptr + 4, str, str_len);

        return 4 + str_len;

    } else {

        return 0;
    }
}

/*****************************************************************************
                            Q7.8 Fixed point format
 ****************************************************************************/

/* Gain in dB as a signed number with 8 fractional bits (RFC 7845, 5.1).
 * This wrote 0 for each gain, and announced on stderr that it does. */
static uint16_t to_q7_8(float f) {

    if (f != f) {
        ov_log_error("OGG OPUS gain is NaN");
        return 0;
    }

    double scaled = round((double)f * 256.0);

    if (scaled > INT16_MAX) {
        scaled = INT16_MAX;
    } else if (scaled < INT16_MIN) {
        scaled = INT16_MIN;
    }

    return (uint16_t)(int16_t)scaled;
}

/*----------------------------------------------------------------------------*/

static float from_q_7_8(uint16_t q7_8_val) {

    return (float)(int16_t)q7_8_val / 256.0f;
}

/*****************************************************************************
                                   ID Header
 ****************************************************************************/

typedef struct {

    ov_format_ogg_opus_options options;
    uint8_t num_channels;

} IdHeader;

static const size_t ID_HEADER_SIZE = 19;
static const char *ID_OGG_OPUS = "OpusHead";

static uint8_t *write_id_header_to(IdHeader header, uint8_t ogg_opus_version,
                                   uint8_t *write_ptr,
                                   size_t write_capacity_octets) {

    if (ov_cond_valid(write_capacity_octets >= ID_HEADER_SIZE,
                      "Cannot write ID header - insufficient memory "
                      "available")) {

        memcpy(write_ptr, ID_OGG_OPUS, strlen(ID_OGG_OPUS));
        write_ptr += 8;

        *write_ptr = ogg_opus_version;
        ++write_ptr;
        *write_ptr = header.num_channels;
        ++write_ptr;

        write_ptr += encode16(header.options.preskip_samples, write_ptr);
        write_ptr += encode32(header.options.samplerate_hz, write_ptr);
        write_ptr +=
            encode16(to_q7_8(header.options.output_gain_db), write_ptr);

        // We only use channel mapping family 0:
        // - 1 stream mono, None streams stereo
        // Channel count & coupled channel counts not encoded explicitly
        *write_ptr = 0;
        ++write_ptr;

        return write_ptr;

    } else {

        return 0;
    }
}

/*----------------------------------------------------------------------------*/

/**
 * Reads the ID header from the start of `read_ptr`. Octets behind the 19
 * octets of the header are ignored (RFC 7845, 5.1).
 *
 * The version: the major version (upper 4 bits) must be 0, any minor version
 * is read (RFC 7845, 5.1), not version 1 only.
 *
 * Only 1 channel of channel mapping family 0 is read: 2 channels (stereo)
 * and other families are refused, there is nobody who decodes them.
 */
static size_t read_id_header_from(uint8_t const *read_ptr,
                                  size_t available_octets, IdHeader *header) {

    if (ov_cond_valid(ID_HEADER_SIZE <= available_octets,
                      "Cannot read ID header - header incomplete") &&
        ov_ptr_valid(read_ptr,
                     "Cannot read ID Header - no input (0 pointer)") &&
        ov_ptr_valid(header,
                     "Cannot read ID Header - no id header object to store "
                     "data") &&
        ov_cond_valid(0 == memcmp(read_ptr, ID_OGG_OPUS, strlen(ID_OGG_OPUS)),
                      "Cannot read ID Header - Invalid magic bytes") &&
        ov_cond_valid((0 != read_ptr[8]) && (0 == (read_ptr[8] & 0xf0)),
                      "Cannot read ID Header - unsupported format version") &&
        ov_cond_valid(1 == read_ptr[9],
                      "Cannot read ID Header - unsupported number of channels "
                      "- only single channel supported") &&
        ov_cond_valid(0 == read_ptr[18],
                      "Cannot read ID Header - unsupported channel mapping")) {

        read_ptr += 10;

        header->options.preskip_samples = decode16(&read_ptr);
        header->options.samplerate_hz = decode32(&read_ptr);
        header->options.output_gain_db = from_q_7_8(decode16(&read_ptr));
        header->num_channels = 1;

        return ID_HEADER_SIZE;

    } else {

        return 0;
    }
}

/*****************************************************************************
                                    COMMENTS
 ****************************************************************************/

typedef struct {

    char *vendor;

    size_t num_comments;
    char **comments;

    size_t comments_capacity;

    // The comment block is built like
    // |--- String Len (octets ---|KEY_____=VALUE____
    // |--- String Len ---|KEY____=VALUE___
    // ...
    //
    // The strings will be stored into 'comments' array as a whole, ie.
    // without separating key from value.
    //
    // When searching for a particular key, we need to compare the keys,
    // and the matiching key will be compared until its end anyways,
    // thence after comparison, we will have the position of '=',
    // and need only skip 2 chars to get to the start of the value.
    // Since it terminates in a 0, this pointer is all we have to return.
    //
    // The overhead is 5 octets per comment.
    // No use copying the key-values over into other structures.
    //
    // Of course, access would be faster if we would store the keys into a
    // hashtable.
    // If this turns out to be necessary, we can do that afterwards as well.

} CommentHeader;

static void comment_header_clear(CommentHeader *header) {

    if (0 != header) {

        header->vendor = ov_free(header->vendor);

        for (size_t i = 0; i < header->num_comments; ++i) {
            header->comments[i] = ov_free(header->comments[i]);
        }

        header->comments = ov_free(header->comments);
        memset(header, 0, sizeof(CommentHeader));
    }
}

/*----------------------------------------------------------------------------*/

static const size_t MIN_COMMENT_HEADER_SIZE = 8;
static char const *COMMENT_HEADER_ID = "OpusTags";
static const size_t COMMENT_HEADER_ID_LEN = 8;

/**
 * Writes comment header start, i.e. magic bytes and vendor info.
 * vendor must be ASCII-encoded!
 */
static size_t write_start_comment_header_to(char const *vendor,
                                            uint8_t *write_ptr,
                                            size_t write_capacity_octets) {

    size_t vendor_len = ov_string_len(vendor);

    if (ov_ptr_valid(vendor, "Cannot write Comment Header - no vendor name") &&
        ov_ptr_valid(write_ptr, "Cannot write Comment Header - no memory") &&
        ov_cond_valid(COMMENT_HEADER_ID_LEN + 4 + vendor_len <=
                          write_capacity_octets,
                      "")) {

        memcpy(write_ptr, COMMENT_HEADER_ID, COMMENT_HEADER_ID_LEN);
        size_t encoded =
            encode_string(vendor, write_ptr + 8, write_capacity_octets - 8);
        if (0 == encoded) {
            return 0;
        }
        return 8 + encoded;

    } else {

        return 0;
    }
}

/*----------------------------------------------------------------------------*/

static uint8_t *write_comments_to(uint8_t *write_ptr,
                                  size_t write_capacity_octets,
                                  char const *const *const comments,
                                  size_t num_comments) {

    if (ov_ptr_valid(write_ptr, "Cannot write Comment Header - no memory") &&
        ov_cond_valid(4 <= write_capacity_octets, "")) {

        size_t written_octets = encode32((uint32_t)num_comments, write_ptr);

        write_ptr += written_octets;
        write_capacity_octets -= written_octets;

        for (size_t n = 0; n < num_comments; ++n) {

            size_t written =
                encode_string(comments[n], write_ptr, write_capacity_octets);

            if (4 > written) {

                return 0;

            } else {

                write_ptr += written;
                write_capacity_octets -= written;
            }
        }

        return write_ptr;

    } else {

        return 0;
    }
}

/*----------------------------------------------------------------------------*/

static size_t comments_length(const CommentHeader header) {

    size_t len = 0;

    for (size_t i = 0; i < header.num_comments; ++i) {
        len += 4 + ov_string_len(header.comments[i]);
    }

    return len;
}

/*----------------------------------------------------------------------------*/

static size_t comment_header_calc_required_octets(const CommentHeader header) {

    return MIN_COMMENT_HEADER_SIZE + 4 + ov_string_len(header.vendor) + 4 +
           comments_length(header);
}

/*----------------------------------------------------------------------------*/

static uint8_t *write_comment_header_to(const CommentHeader header,
                                        uint8_t *write_ptr,
                                        size_t write_capacity_octets) {

    size_t written = write_start_comment_header_to(header.vendor, write_ptr,
                                                   write_capacity_octets);

    if (0 < written) {

        return write_comments_to(
            write_ptr + written, write_capacity_octets - written,
            (char const *const *)header.comments, header.num_comments);
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

/* A key of a Vorbis comment: ASCII 0x20 to 0x7D, without '=' */
static bool comment_key_valid(char const *key) {

    if ((0 == key) || (0 == *key)) {
        return false;
    }

    for (; 0 != *key; ++key) {

        if ((0x20 > *key) || (0x7d < *key) || ('=' == *key)) {
            return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* The most a reader takes, behind the ID of the comment header */
#define MAX_COMMENT_PACKET_OCTETS (1024U * 1024U)

/* Whether a reader (comment_header_from_packet) accepts the comment header
 * with one more comment. It was written, and the file could not be opened. */
static bool comment_fits(const CommentHeader header, char const *key,
                         char const *value) {

    // the reader counts what is behind the ID of the header
    const size_t used =
        comment_header_calc_required_octets(header) - COMMENT_HEADER_ID_LEN;

    if (used > MAX_COMMENT_PACKET_OCTETS) {
        return false;
    }

    // length, key, '=', value. No sum of them, which may wrap around.
    size_t left = MAX_COMMENT_PACKET_OCTETS - used;
    const size_t key_octets = strlen(key);
    const size_t value_octets = strlen(value);

    if ((4 + 1 > left) || (key_octets > left - 4 - 1)) {
        return false;
    }

    left -= 4 + 1 + key_octets;

    return value_octets <= left;
}

/*----------------------------------------------------------------------------*/

static char *make_comment_string(char const *key, char const *value) {

    /* A '=' in the key was written, and the comment was another key and
     * value for whoever read it */

    if (ov_ptr_valid(key, "Cannot add comment - no key") &&
        ov_ptr_valid(value, "Cannot create comment - no value") &&
        ov_cond_valid(comment_key_valid(key),
                      "Cannot add comment - key empty or not printable "
                      "ASCII without '='")) {

        size_t keylen = strlen(key);
        size_t vallen = strlen(value);

        //                       KEY      =  VALUE   \0
        size_t required_octets = keylen + 1 + vallen + 1;
        char *comment = malloc(required_octets);

        if (0 == comment) {
            return 0;
        }

        char *orig = comment;

        memcpy(comment, key, keylen);
        comment += keylen;
        *comment = '=';
        ++comment;

        memcpy(comment, value, vallen);

        comment += vallen;
        *comment = 0;

        return orig;

    } else {

        return 0;
    }
}

/*----------------------------------------------------------------------------*/

#define MAX_VORBIS_COMMENTS 4096

static bool expand_comment_array_if_required(CommentHeader *header) {

    if (!ov_ptr_valid(header, "Cannot add comment - no comment header")) {
        return false;
    }

    if (header->comments_capacity > header->num_comments) {
        return true;
    }

    if (header->comments_capacity >= MAX_VORBIS_COMMENTS) {
        return false;
    }

    size_t capacity =
        (0 == header->comments_capacity) ? 16 : (header->comments_capacity * 2);
    if (capacity > MAX_VORBIS_COMMENTS) {
        capacity = MAX_VORBIS_COMMENTS;
    }

    char **comments = calloc(capacity, sizeof(char *));

    if (0 == comments) {
        return false;
    }

    if (0 != header->comments) {
        memcpy(comments, header->comments,
               header->num_comments * sizeof(char *));
    }

    ov_free(header->comments);

    header->comments = comments;
    header->comments_capacity = capacity;

    return true;
}

/*----------------------------------------------------------------------------*/

static bool comment_add(CommentHeader *header, char const *key,
                        char const *value) {

    char *comment = make_comment_string(key, value);

    if (ov_ptr_valid(header, "Cannot add comment - no header") &&
        (0 != comment) && expand_comment_array_if_required(header)) {

        header->comments[header->num_comments++] = comment;
        return true;

    } else {

        comment = ov_free(comment);
        return false;
    }
}

/*----------------------------------------------------------------------------*/

static char const *match_comment(char const *comment, char const *key) {

    if (ov_ptr_valid(comment, "Cannot get comment: No comment") &&
        ov_ptr_valid(key, "Cannot get comment - no key")) {

        /* Keys are case-insensitive ASCII (Vorbis comments): "title" is
         * "TITLE". */

        for (; 0 != *key; ++key, ++comment) {
            if ((0 == *comment) ||
                (tolower((unsigned char)*key) !=
                 tolower((unsigned char)*comment))) {
                return 0;
            }
        }

        // We matched the entire string and comment now points to
        //
        // KEY___=VALUE0
        //       ^

        if (ov_cond_valid('=' == *comment, "Cannot get comment: Not found")) {

            return comment + 1;

        } else {

            return 0;
        }

    } else {
        return 0;
    }
}

/*----------------------------------------------------------------------------*/

static char const *comment_get(CommentHeader const *header, char const *key) {

    char const *value = 0;

    if (ov_ptr_valid(header, "Cannot get comment: No comment header")) {

        for (size_t i = 0; (i < header->num_comments) && (0 == value); ++i) {
            value = match_comment(header->comments[i], key);
        }
    }

    return value;
}

/*****************************************************************************
                                 Actual Format
 ****************************************************************************/

static ov_format_ogg_opus_options default_options = {

    .output_gain_db = 0.0,
    .preskip_samples = 3840, /* Recommendation, see rfc7845, section 5.1 */
    .samplerate_hz = 48000,
};

typedef struct {

    uint32_t magic_bytes;

    struct {

        bool id_serialized : 1;
        bool comments_serialized : 1;

        bool id_deserialized : 1;

        /* A header could not be written, for good: see headers_writable() */
        bool headers_failed : 1;
    };

    IdHeader id;
    CommentHeader comments;

    /* The stream of the OGG format below the headers were written to
     * (OggOut.streams) */
    uint32_t headers_stream;

    ov_format *ogg_format;

} OggOpus;

#define MAGIC_BYTES 0xacacacac

/*----------------------------------------------------------------------------*/

static OggOpus const *as_ogg_opus(void const *vptr) {

    if (ov_ptr_valid(vptr, "No Ogg Opus object (0 pointer)") &&
        ov_cond_valid(MAGIC_BYTES == ov_magic_u32(vptr),
                      "No Ogg Opus object (Magic bytes mismatch)")) {

        return (OggOpus const *)vptr;

    } else {

        return 0;
    }
}

/*----------------------------------------------------------------------------*/

static OggOpus *as_ogg_opus_mut(void *vptr) {

    return (OggOpus *)as_ogg_opus(vptr);
}

/*----------------------------------------------------------------------------*/

static IdHeader get_id_header(OggOpus *self) {

    if (ov_ptr_valid(self, "Cannot get ID header: Invalid Ogg Opus object")) {
        return self->id;
    } else {
        return (IdHeader){0};
    }
}

/*----------------------------------------------------------------------------*/

/* A header which could not be written is not written again: its packet
 * was handed to the OGG layer already, which drops a page it could not
 * flush. Written again, the header would come behind half a page, on a
 * page which is not the first one of the stream any more - nothing a reader
 * accepts. The stream is lost, each later write fails. */
static bool headers_writable(OggOpus const *self) {

    return ov_cond_valid(!self->headers_failed,
                         "Cannot write Ogg Opus: its headers could not be "
                         "written");
}

/*----------------------------------------------------------------------------*/

static bool serialize_id_header(ov_format *f, OggOpus *self) {

    if (!ov_ptr_valid(self, "Cannot write ID header: No OggOpus object")) {
        return false;
    }

    if (self->id_serialized) {
        return true;
    }

    uint8_t header[24] = {0};

    uint8_t *ptr =
        write_id_header_to(get_id_header(self), 1, header, sizeof(header));

    if (!ov_ptr_valid(ptr, "Could not write Ogg Opus ID header")) {
        return false;
    }

    ov_buffer buffer = {
        .start = header,
        .length = (size_t)(ptr - header),
    };

    /* The header pages have position 0 (RFC 7845, 3): no audio. A failure
     * marks the headers failed. */
    if ((0 > ov_format_ogg_write_packet(f, &buffer, 0)) ||
        (!ov_format_ogg_new_page(f, -1))) { // Force new Page

        ov_log_error("Could not write Ogg Opus ID header");
        self->headers_failed = true;
        return false;
    }

    self->id_serialized = true;

    return true;
}

/*----------------------------------------------------------------------------*/

static bool serialize_comment_header(ov_format *f, OggOpus *self) {

    if (!ov_ptr_valid(self, "Cannot serialize comment header - Invalid Ogg "
                            "Opus object")) {
        return false;
    }

    if (self->comments_serialized) {
        return true;
    }

    size_t required_octets =
        comment_header_calc_required_octets(self->comments);

    ov_buffer *buf = ov_buffer_create(required_octets);

    if ((0 == buf) || (0 == buf->start)) {
        buf = ov_buffer_free(buf);
        return false;
    }

    uint8_t *ptr =
        write_comment_header_to(self->comments, buf->start, buf->capacity);

    // no length from a 0 pointer
    if (!ov_ptr_valid(ptr, "Could not write Ogg Opus comment header")) {
        buf = ov_buffer_free(buf);
        return false;
    }

    buf->length = (size_t)(ptr - buf->start);

    bool ok = (0 <= ov_format_ogg_write_packet(f, buf, 0)) &&
              ov_format_ogg_new_page(f, -1); // Force new Page

    buf = ov_buffer_free(buf);

    if (ok) {
        self->comments_serialized = true;
    } else {
        self->headers_failed = true;
    }

    return ok;
}

/*----------------------------------------------------------------------------*/

/**
 * The next packet of the OGG stream, which must be there.
 * Each header is read from a packet of its own, not as a stream of octets
 * across packets: a length of a comment larger than the comment header must
 * not take the audio packets behind it as text, and octets behind the 19 of
 * an ID header are not the start of the comment header.
 */
static ov_buffer next_packet(ov_format *f, char const *what) {

    ov_buffer packet = ov_format_payload_read_chunk_nocopy(f, 0);

    if (0 == packet.start) {
        ov_log_error("Ogg Opus: no %s", what);
    }

    return packet;
}

/*----------------------------------------------------------------------------*/

static bool deserialize_id_header(ov_format *f, OggOpus *self) {

    if (!ov_ptr_valid(self,
                      "Cannot deserialize id header - invalid Ogg Opus object")) {
        return false;
    }

    ov_buffer packet = next_packet(f, "ID header");

    bool ok = (0 != packet.start) &&
              (ID_HEADER_SIZE ==
               read_id_header_from(packet.start, packet.length, &self->id));

    self->id_deserialized = ok;

    return ok;
}

/*----------------------------------------------------------------------------*/

static bool u32_from_packet(uint8_t const **ptr, size_t *length,
                            uint32_t *value) {

    if (4 > *length) {
        return false;
    }

    *value = decode32(ptr);
    *length -= 4;

    return true;
}

/*----------------------------------------------------------------------------*/

/* A string of the comment header: its length, then its octets, all within
 * the packet */
static char *string_from_packet(uint8_t const **ptr, size_t *length) {

    uint32_t octets = 0;

    if (!u32_from_packet(ptr, length, &octets)) {

        ov_log_error("Ogg Opus comment header cut off");
        return 0;

    } else if (octets > *length) {

        ov_log_error("Ogg Opus comment of %" PRIu32
                     " octets exceeds the comment header (%zu octets left)",
                     octets, *length);
        return 0;

    } else {

        char *str = calloc(1, (size_t)octets + 1);

        if (0 != str) {

            memcpy(str, *ptr, octets);
            *ptr += octets;
            *length -= octets;
        }

        return str;
    }
}

/*----------------------------------------------------------------------------*/

static bool comment_header_from_packet(uint8_t const *ptr, size_t length,
                                       CommentHeader *header) {

    if (!ov_cond_valid((COMMENT_HEADER_ID_LEN <= length) &&
                           (0 == memcmp(ptr, COMMENT_HEADER_ID,
                                        COMMENT_HEADER_ID_LEN)),
                       "Cannot deserialize comment header ID not found") ||
        !ov_ptr_valid(header, "Cannot deserialize comment header - no target "
                              "CommentHeader object")) {
        return false;
    }

    ptr += COMMENT_HEADER_ID_LEN;
    length -= COMMENT_HEADER_ID_LEN;

    // Cap comment header size upfront before allocating vendor string
    if (length > MAX_COMMENT_PACKET_OCTETS) {
        ov_log_error("Ogg Opus comment header too large (%zu octets)", length);
        return false;
    }

    char *vendor = string_from_packet(&ptr, &length);

    if (!vendor) {
        ov_log_error("Cannot deserialize comment header - no vendor");
        return false;
    }

    comment_header_clear(header);
    header->vendor = vendor;

    uint32_t num_comments = 0;

    if (!u32_from_packet(&ptr, &length, &num_comments)) {
        ov_log_error("Ogg Opus comment header without number of comments");
        return false;
    }

    // Each comment takes 4 octets at least
    if ((num_comments > MAX_VORBIS_COMMENTS) || (num_comments > length / 4)) {

        ov_log_error("Ogg Opus comment header: %" PRIu32
                     " comments do not fit %zu octets (max %u)",
                     num_comments, length, MAX_VORBIS_COMMENTS);
        return false;
    }

    /* The array grows with the comments which are there, not with the
     * number the file states (8 octets for each of up to 2^32 comments). */

    for (uint32_t i = 0; i < num_comments; ++i) {

        char *comment = string_from_packet(&ptr, &length);

        if ((0 == comment) || (!expand_comment_array_if_required(header))) {

            comment = ov_free(comment);
            return false;
        }

        header->comments[header->num_comments++] = comment;
    }

    // What follows the comments may be binary data (RFC 7845, 5.2): ignored

    return true;
}

/*----------------------------------------------------------------------------*/

static bool deserialize_comment_header(ov_format *f, OggOpus *self) {

    if (!ov_ptr_valid(self,
                      "Cannot deserialize comment header - invalid Ogg Opus "
                      "object")) {

        return false;

    } else if (!ov_cond_valid(self->id_deserialized,
                              "Cannot deserialize comment header - ID header "
                              "not deserialized yet")) {

        return false;

    } else {

        ov_buffer packet = next_packet(f, "comment header");

        return (0 != packet.start) &&
               comment_header_from_packet(packet.start, packet.length,
                                          &self->comments);
    }
}

/*----------------------------------------------------------------------------*/

static bool deserialize_headers(ov_format *f, OggOpus *self) {

    if (ov_ptr_valid(self,
                     "Cannot deserialize headers - Invalid Ogg Opus object")) {

        return deserialize_id_header(f, self) &&
               deserialize_comment_header(f, self);

    } else {

        return false;
    }
}

/*----------------------------------------------------------------------------*/

static bool serialize_headers(ov_format *f, OggOpus *self) {

    if (ov_ptr_valid(self,
                     "Cannot serialze headers - Invalid Ogg Opus object")) {

        /* Each stream of a chain starts with the headers (RFC 7845, 3): a
         * new stream of the OGG format below (ov_format_ogg_new_stream())
         * got audio packets only, nobody could decode it. */

        OggOut const *out = as_ogg_out(ov_format_get_custom_data(f));

        if ((0 != out) && self->id_serialized &&
            (out->streams != self->headers_stream)) {
            self->id_serialized = false;
            self->comments_serialized = false;
        }

        if ((0 != out) && !self->id_serialized) {
            self->headers_stream = out->streams;
        }

        return self->comments_serialized ||
               (headers_writable(self) && serialize_id_header(f, self) &&
                serialize_comment_header(f, self));

    } else {

        return false;
    }
}

/*----------------------------------------------------------------------------*/

/**
 * The audio of an Opus packet in samples of 48 kHz, from its TOC octet
 * (RFC 6716, 3.1), not 20 ms for each packet.
 */
static uint64_t opus_packet_samples(ov_buffer const *packet) {

    // frame sizes of the configurations in samples of 48 kHz
    static const uint16_t SILK[] = {480, 960, 1920, 2880};
    static const uint16_t HYBRID[] = {480, 960};
    static const uint16_t CELT[] = {120, 240, 480, 960};

    if ((0 == packet) || (0 == packet->start) || (0 == packet->length)) {

        // a packet without content: a frame lost, no audio (RFC 7845, 3)
        return 0;
    }

    uint8_t toc = packet->start[0];
    uint8_t config = toc >> 3;

    uint64_t frame_samples = (12 > config)   ? SILK[config & 0x03]
                             : (16 > config) ? HYBRID[config & 0x01]
                                             : CELT[config & 0x03];

    uint64_t frames = 0;

    switch (toc & 0x03) {

    case 0:
        frames = 1;
        break;

    case 1:
    case 2:
        frames = 2;
        break;

    default:

        if (2 > packet->length) {
            ov_log_error("Opus packet without frame count");
            return 0;
        }

        frames = packet->start[1] & 0x3f;
    }

    uint64_t samples = frames * frame_samples;

    // RFC 6716, 3.2.5: not more than 120 ms in a packet
    if (5760 < samples) {

        ov_log_error("Opus packet of %" PRIu64 " samples (more than 120 ms)",
                     samples);
        return 0;
    }

    return samples;
}

/*----------------------------------------------------------------------------*/

static void *impl_free_data(void *data);

static void *impl_create_data(ov_format *f, void *options) {

    ov_format_ogg_opus_options *opus_opts =
        OV_OR_DEFAULT(options, &default_options);

    OggOpus *opus = calloc(1, sizeof(OggOpus));

    if (0 == opus) {
        return 0;
    }

    opus->magic_bytes = MAGIC_BYTES;
    opus->id.options = *opus_opts;
    opus->id.num_channels = 1;
    opus->comments.vendor = strdup("Ivaldi");

    bool ok = (0 != opus->comments.vendor);

    /* Nothing is written here: the headers are written with the first
     * audio packet, or when the format is readied (closed). Whoever cannot
     * create the format gets nothing written into a lower layer which is
     * still theirs. */

    if (ok && (OV_READ == ov_format_get_mode(f))) {

        ok = deserialize_headers(f, opus);
    }

    if (!ok) {
        comment_header_clear(&opus->comments);
        free(opus);
        return 0;
    }

    return opus;
}

/*----------------------------------------------------------------------------*/

static void *impl_free_data(void *data) {

    OggOpus *opus = as_ogg_opus_mut(data);

    if (0 != opus) {

        comment_header_clear(&opus->comments);
        return ov_free(opus);

    } else {

        return 0;
    }
}

/*----------------------------------------------------------------------------*/

static ov_buffer impl_next_chunk(ov_format *f, size_t requested_bytes,
                                 void *data) {

    UNUSED(data);
    return ov_format_payload_read_chunk_nocopy(f, requested_bytes);
}

/*----------------------------------------------------------------------------*/

static ssize_t impl_write_chunk(ov_format *f, ov_buffer const *chunk,
                                void *data) {

    if (!ov_ptr_valid(chunk, "Cannot write Ogg Opus: no chunk")) {
        return -1;
    }

    /* The position of the pages counts the samples of the packets, which
     * are as long as their TOC octet says */

    if (serialize_headers(f, as_ogg_opus_mut(data))) {
        return ov_format_ogg_write_packet(f, chunk, opus_packet_samples(chunk));
    } else {
        return -1;
    }
}

/*----------------------------------------------------------------------------*/

static bool impl_ready_format(ov_format *f, void *data) {

    OggOpus *opus = as_ogg_opus_mut(data);

    if (0 == opus) {
        return false;
    }

    /* Both headers are written here too, not with the first audio packet
     * only: a file closed without audio has both, and our own reader takes
     * it. */

    if (OV_WRITE == ov_format_get_mode(f)) {
        return serialize_headers(f, opus);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_format_ogg_opus_install(ov_format_registry *registry) {

    ov_format_handler handler = {
        .next_chunk = impl_next_chunk,
        .write_chunk = impl_write_chunk,
        .overwrite = 0,
        .ready_format = impl_ready_format,
        .create_data = impl_create_data,
        .free_data = impl_free_data,
    };

    return ov_format_registry_register_type(OV_FORMAT_OGG_OPUS_TYPE_STRING,
                                            handler, registry);
}

/*----------------------------------------------------------------------------*/

ov_format *ov_format_ogg_opus_create(ov_format *lower_layer,
                                     ov_format_ogg_opus_options *opts) {

    ov_format_ogg_install(0);
    ov_format_ogg_opus_install(0);

    /* The position of a page is counted in samples of 48 kHz, whatever the
     * sample rate of the input is (RFC 7845, 4), not in samples of the
     * input: else the duration is wrong for anything but 48 kHz.
     *
     * Each stream written gets a random serial number: two recordings
     * chained into one file need serials of their own (RFC 3533 requires
     * them unique). Reading does not require a serial, so files of anybody
     * else can be read: the first stream is read. */

    ov_format_ogg_options oggopts = {
        .stream_serial = ov_random_uint32(),
        .chunk_length_ms = 20,
        .samplerate_hz = 48000,
    };

    bool writing = (0 != lower_layer) && (OV_WRITE == lower_layer->mode);

    ov_format *ogg = ov_format_as(lower_layer, OV_FORMAT_OGG_TYPE_STRING,
                                  writing ? &oggopts : 0, 0);

    if (0 == ogg) {
        return 0;
    }

    ov_format *opus =
        ov_format_as(ogg, OV_FORMAT_OGG_OPUS_TYPE_STRING, opts, 0);

    if (0 == opus) {

        // the lower layer still is of whoever called
        ogg = ov_format_close_non_recursive(ogg);
    }

    return opus;
}

/*----------------------------------------------------------------------------*/

bool ov_format_ogg_opus_get_header(ov_format *self,
                                   ov_format_ogg_opus_options *options) {

    OggOpus *opus = as_ogg_opus_mut(ov_format_get_custom_data(self));

    if (ov_ptr_valid(opus, "Cannot get header: Not an Ogg Opus format") &&
        ov_ptr_valid(options, "Cannot get header: No options")) {

        *options = opus->id.options;
        return true;

    } else {

        return false;
    }
}

/*----------------------------------------------------------------------------*/

char const *ov_format_ogg_opus_comment(ov_format *self, char const *key) {

    OggOpus *opus = as_ogg_opus_mut(ov_format_get_custom_data(self));

    if (ov_ptr_valid(opus, "Cannot add comment: Not an Ogg Opus format")) {

        return comment_get(&opus->comments, key);

    } else {

        return 0;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_format_ogg_opus_comment_set(ov_format *self, char const *key,
                                    char const *value) {

    OggOpus *opus = as_ogg_opus_mut(ov_format_get_custom_data(self));

    if (ov_ptr_valid(opus, "Cannot add comment: Not an Ogg Opus format") &&
        ov_cond_valid(OV_WRITE == ov_format_get_mode(self),
                      "Cannot add comment: format is not written") &&
        ov_cond_valid(!opus->comments_serialized,
                      "Cannot add comment: Writing audio payload already "
                      "started") &&
        ov_ptr_valid(key, "Cannot add comment - no key") &&
        ov_ptr_valid(value, "Cannot add comment - no value") &&
        ov_cond_valid(comment_fits(opus->comments, key, value),
                      "Cannot add comment: the comment header would be larger "
                      "than what is read again")) {

        return comment_add(&opus->comments, key, value);

    } else {

        return false;
    }
}

/*----------------------------------------------------------------------------*/
