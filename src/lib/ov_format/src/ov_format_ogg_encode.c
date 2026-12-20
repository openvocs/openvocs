/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)
        Copyright (c) 2026 Spacecomms GmbH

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
*/
#include "ov_format_ogg_internal.h"

bool ov_format_ogg_i_page_clear(Page *page, bool continuation,
        OggParameters const *params) {

    if (!ov_ptr_valid(params,
                "Cannot create new Ogg page: No OGG parameters")) {

        return 0;

    } else {

        memset(page, 0, sizeof(Page));

        page->header.flags.begin_of_stream = params->stream_start;
        page->header.flags.continuation = continuation;
        page->header.stream_serial_number = params->stream_serial_number;
        page->header.sequence_number = params->sequence_number;
        page->header.sample_position = -1;

        return page;
    }
}

/*----------------------------------------------------------------------------*/

OggOut *ov_format_ogg_i_out_create(ov_format *lower_format,
                              ov_format_ogg_options *options) {

    if (!ov_ptr_valid(options, "Invalid OGG options: 0 pointer")) {
        return 0;
    }

    OggOut *ogg = calloc(1, sizeof(OggOut));

    if (0 == ogg) {
        return 0;
    }

    ogg->magic_bytes = OGG_OUT_MAGIC_BYTES;
    ogg->lower_format = lower_format;
    ogg->chunker = ov_chunker_create();

    if (0 == ogg->chunker) {
        return ov_free(ogg);
    }

    if ((0 != options->samplerate_hz) &&
        (options->chunk_length_ms > UINT64_MAX / options->samplerate_hz)) {
        ogg->chunker = ov_chunker_free(ogg->chunker);
        return ov_free(ogg);
    }

    ogg->parameters.samples_per_chunk =
        options->chunk_length_ms * options->samplerate_hz;
    ogg->parameters.samples_per_chunk /= 1000;

    /* A page is finished after page_duration_ms, not only when its 255
     * segments are full: that is some 5 s of audio of 20 ms packets, which
     * a crash loses and which a stream gets late. */

    uint64_t page_duration_ms = (0 == options->page_duration_ms)
                                    ? OV_FORMAT_OGG_DEFAULT_PAGE_DURATION_MS
                                    : options->page_duration_ms;

    if ((0 != options->samplerate_hz) &&
        (page_duration_ms > UINT64_MAX / options->samplerate_hz)) {
        ogg->chunker = ov_chunker_free(ogg->chunker);
        return ov_free(ogg);
    }

    ogg->parameters.samples_per_page =
        (page_duration_ms * options->samplerate_hz) / 1000;

    ogg->parameters.stream_serial_number = options->stream_serial;
    ogg->parameters.stream_start = true;
    ogg->parameters.granule_position = 0;
    ogg->parameters.last_granule_position = -1;

    ov_format_ogg_i_page_clear(&ogg->page, false, &ogg->parameters);

    return ogg;
}

/*----------------------------------------------------------------------------*/

static ssize_t serialize_page(ov_format *fout, Page const *page);

/**
 * The granule position of a page: the audio of all packets which end on it
 * or before, counted over all pages: positions never go backwards. A page on
 * which no packet ends has -1 (RFC 3533).
 */
static void page_set_granule_position(Page *page,
                                      OggParameters const *params) {

    page->header.sample_position =
        page->packet_ended ? params->granule_position : -1;
}

/*----------------------------------------------------------------------------*/

static void page_written(Page const *page, OggParameters *params) {

    if (-1 < page->header.sample_position) {
        params->last_granule_position = page->header.sample_position;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_format_ogg_i_finish_stream(OggOut *self) {

    if (ov_ptr_valid(self, "Cannot finish stream - invalid oggout object")) {

        self->page.header.flags.end_of_stream = true;
        page_set_granule_position(&self->page, &self->parameters);

        /* -1 is the error of serialize_page, not "true" as a bool: a page
         * which could not be written is not written. */

        bool ok = (0 <= serialize_page(self->lower_format, &self->page));
        self->parameters.sequence_number = 0;
        self->parameters.stream_start = true;
        self->parameters.granule_position = 0;
        self->parameters.last_granule_position = -1;

        return ov_format_ogg_i_page_clear(&self->page, false, &self->parameters) && ok;

    } else {

        return false;
    }
}

/*----------------------------------------------------------------------------*/

static bool stream_started(OggOut const *self) {

    return (!self->parameters.stream_start) ||
           (0 < self->page.header.num_segments);
}

/*----------------------------------------------------------------------------*/

bool ov_format_ogg_i_ready(OggOut *self) {

    if (0 == self) {
        return false;
    }

    /* ov_format_ogg_i_finish_stream() resets the stream even if its last
     * page could not be written: asked again, a stream without its end was
     * a success. The failure stays. */

    if (self->failed) {
        return false;
    }

    // a stream nothing was written to, or which is ended already
    if (!stream_started(self)) {
        return true;
    }

    /* The stream is ended here. What was written afterwards started
     * another stream with the same serial behind the end (and without
     * headers under ogg/opus): refused from now on, see
     * ov_format_ogg_i_writable(). */

    if (ov_format_ogg_i_finish_stream(self)) {
        self->ended = true;
        return true;
    }

    self->failed = true;
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_format_ogg_i_writable(OggOut const *self) {

    return (0 != self) &&
           ov_cond_valid(!self->failed,
                         "Cannot write OGG: a page of the stream could not "
                         "be written") &&
           ov_cond_valid(!self->ended,
                         "Cannot write OGG: the stream was ended when the "
                         "format was readied (ov_format_get_memory), start "
                         "a new one with ov_format_ogg_new_stream()");
}

/*----------------------------------------------------------------------------*/

OggOut *ov_format_ogg_i_out_free(OggOut *self) {

    if (0 == self) {
        return 0;
    }

    /* A stream nothing was written to is not written: whoever created the
     * format and could not use it (ov_format_ogg_opus_create() e.g.) gets
     * no page into the lower layer, which is still theirs.
     *
     * Nor is the end of a stream which failed: it would come behind half a
     * page. */

    if ((!self->failed) && stream_started(self) &&
        (!ov_format_ogg_i_finish_stream(self))) {
        ov_log_error("Could not write the last page of the OGG stream");
    }

    // freed in any case, also if the last page could not be written
    self->chunker = ov_chunker_free(self->chunker);

    return ov_free(self);
}

/*----------------------------------------------------------------------------*/

static uint8_t encode_flags(struct header_type_flags flags) {

    return flags.continuation * 0x01 + flags.begin_of_stream * 0x02 +
        flags.end_of_stream * 0x04;
}

/*----------------------------------------------------------------------------*/

static size_t encode_64(uint64_t u64, uint8_t **out) {

    OV_ASSERT((0 != out) && (0 != *out));

    u64 = OV_H64TOLE(u64);
    memcpy(*out, &u64, sizeof(u64));

    *out += sizeof(u64);

    return sizeof(u64);
}

/*----------------------------------------------------------------------------*/

static size_t encode_32(uint32_t u32, uint8_t **out) {

    OV_ASSERT((0 != out) && (0 != *out));

    u32 = OV_H32TOLE(u32);
    memcpy(*out, &u32, sizeof(u32));

    *out += sizeof(u32);

    return sizeof(u32);
}

/*----------------------------------------------------------------------------*/

/**
 * Leaves the CRC at 0.
 * The CRC is calculated over the page header and the actual data
 * with CRC in header set to 0
 * Thus we first require the page header without CRC, calculate the CRC
 * and then insert the CRC to the page header.
 */
static ssize_t serialize_page_header(PageHeader const header,
        uint8_t *target_buffer,
        size_t target_buffer_len_octets) {

    size_t written_octets = 0;

    if ((!ov_ptr_valid(target_buffer,
                    "Cannot serialize OGG Page: No target buffer")) ||
            (!ov_cond_valid(target_buffer_len_octets >=
                            (size_t)27 + header.num_segments,
                            "Cannot serialize OGG Page: Target buffer too "
                            "small"))) {

        return -1;

    } else {

        char *tb = (char *)target_buffer;

        memcpy(tb, "OggS", 4);
        tb[4] = 0;
        tb[5] = (char)encode_flags(header.flags);

        tb += 6;
        written_octets = 6;

        written_octets += encode_64(OV_TWOS_COMPLEMENT(header.sample_position),
                (uint8_t **)&tb);

        written_octets +=
            encode_32(header.stream_serial_number, (uint8_t **)&tb);

        written_octets += encode_32(header.sequence_number, (uint8_t **)&tb);

        // Skip CRC
        memset(tb, 0, sizeof(uint32_t));
        tb[4] = (char)header.num_segments;
        tb += 5;
        written_octets += 5;

        OV_ASSERT(27 == written_octets);

        memcpy(tb, &header.segment_table,
                header.num_segments * sizeof(uint8_t));

        written_octets += header.num_segments;

        return (ssize_t)written_octets;
    }
}

/*----------------------------------------------------------------------------*/

static bool write_to_format(ov_format *fout, uint8_t const *data,
        size_t len_octets) {

    if (!ov_ptr_valid(data, "Cannot write to format - no data")) {
        return false;
    }

    // nothing to write, e.g. a page without content
    if (0 == len_octets) {
        return true;
    }

    // capacity 0: memory of somebody else
    ov_buffer buf = {
        .start = (uint8_t *)data,
        .length = len_octets,
    };

    ssize_t written_octets = ov_format_payload_write_chunk(fout, &buf);

    return (written_octets >= 0) && (len_octets == (size_t)written_octets);
}

/*----------------------------------------------------------------------------*/

static ssize_t serialize_page(ov_format *fout, Page const *page) {

    uint8_t out[27 + 255] = {0};
    size_t out_len_octets = sizeof(out);

    if ((!ov_ptr_valid(page, "Cannot serialize OGG page: No page given"))) {

        return -1;

    } else {

        ssize_t written_octets =
            serialize_page_header(page->header, out, out_len_octets);

        if (0 > written_octets) {

            return -1;

        } else {

            uint32_t crc32 = OV_H32TOLE(
                    ov_crc32_ogg(ov_crc32_ogg(0, out, (size_t)written_octets),
                        page->bitstream.data, page->bitstream.len_octets));

            memcpy(out + OFFSET_CRC32, &crc32, sizeof(crc32));

            if (write_to_format(fout, out, (size_t)written_octets) &&
                    write_to_format(fout, page->bitstream.data,
                        page->bitstream.len_octets)) {

                return (ssize_t)((size_t)written_octets +
                                 page->bitstream.len_octets);

            } else {

                ov_log_error("I/O error when writing ogg");
                return -1;
            }
        }
    }
}

/*----------------------------------------------------------------------------*/

/**
 * Writes the page and starts the next one.
 * @param continuation whether the next page continues a packet
 */
bool ov_format_ogg_i_flush_page(ov_format *fout, Page *page, bool continuation,
                       OggParameters *params) {

    page_set_granule_position(page, params);

    bool written = ov_cond_valid(0 <= serialize_page(fout, page),
                                 "Cannot serialize page");

    if (written) {
        page_written(page, params);
    }

    /* The page is cleared in any case: there is no room for another
     * segment in it. */

    params->stream_start = false;
    params->sequence_number++;

    return ov_cond_valid(ov_format_ogg_i_page_clear(page, continuation, params),
                         "Cannot reset page") &&
           written;
}

/*----------------------------------------------------------------------------*/

static bool rotate_page(ov_format *fout, Page *page, bool continuation,
        OggParameters *params) {

    if ((!ov_ptr_valid(page, "Cannot rotate page: Invalid page")) ||
            (!ov_ptr_valid(params, "Cannot rotate page: Invalid parameters"))) {

        return false;

    } else if (UINT8_MAX == page->header.num_segments) {

        return ov_format_ogg_i_flush_page(fout, page, continuation, params);

    } else {

        return true;
    }
}

/*----------------------------------------------------------------------------*/

/**
 * @param segment 0 for a segment without content, which ends a chunk whose
 * length is a multiple of 255
 */
static bool add_segment(ov_format *fout, Page *page, ov_buffer *segment,
        bool continuation, OggParameters *params) {

    // ov_buffer_len() is -1 for no buffer
    size_t seglen = (0 == segment) ? 0 : segment->length;

    if ((ov_ptr_valid(params, "Cannot serialize to OGG: No OGG parameters")) &&
            (ov_cond_valid(UINT8_MAX >= seglen,
                           "Cannot add Ogg segment that exceeds maximum "
                           "length"))) {

        bool ok = rotate_page(fout, page, continuation, params);

        if ((UINT8_MAX == page->header.num_segments) ||
            (page->bitstream.len_octets + seglen > MAX_LEN_PAGE_OCTETS)) {
            return false;
        }

        page->header.segment_table[page->header.num_segments++] = (uint8_t)seglen;

        if (0 != seglen) {
            memcpy(page->bitstream.data + page->bitstream.len_octets,
                   segment->start, seglen);
        }

        page->bitstream.len_octets += seglen;

        return ok;

    } else {

        return false;
    }
}

/*----------------------------------------------------------------------------*/

static ssize_t serialize_to_pages(ov_format *fout, ov_chunker *chunker,
                                  OggParameters *params, Page *page,
                                  uint64_t samples) {

    ov_buffer *segment = ov_chunker_next_chunk(chunker, 255);
    ssize_t serialized_octets = 0;
    bool continuation = false;
    bool ok = true;

    while (0 != segment) {

        ok = add_segment(fout, page, segment, continuation, params) && ok;
        serialized_octets += 255;
        segment = ov_buffer_free(segment);
        if (!ok) {
            /* Drain remaining bytes of this packet so they do not bleed into
             * the next packet after a failed write. */
            ov_buffer *rem = ov_chunker_remainder(chunker);
            ov_buffer_free(rem);
            return -1;
        }
        segment = ov_chunker_next_chunk(chunker, 255);
        continuation = true;
    };

    /* The last segment of a chunk has less than 255 octets. There is none
     * left for a chunk whose length is a multiple of 255: a segment without
     * content ends it then (RFC 3533). Without it the chunk is the start
     * of the next one for whoever reads it. */

    segment = ov_chunker_remainder(chunker);

    ok = add_segment(fout, page, segment, continuation, params) && ok;
    serialized_octets += (0 == segment) ? 0 : (ssize_t)segment->length;
    segment = ov_buffer_free(segment);

    if (!ok) {
        return -1;
    }

    // The page the packet ends on
    page->packet_ended = true;
    page->samples += samples;
    params->granule_position += (int64_t)samples;

    if ((0 < params->samples_per_page) &&
        (page->samples >= params->samples_per_page)) {

        ok = ov_format_ogg_i_flush_page(fout, page, false, params) && ok;
    }

    return ok ? serialized_octets : -1;
}

/*----------------------------------------------------------------------------*/

ssize_t ov_format_ogg_i_write_packet(ov_format *format, OggOut *out,
                            ov_buffer const *chunk, uint64_t samples) {

    if ((!ov_ptr_valid(out, "Cannot write chunk: Invalid Ogg format")) ||
            (!ov_ptr_valid(chunk, "Cannot write chunk: No chunk"))) {

        return -1;

    } else if (!ov_format_ogg_i_writable(out)) {

        return -1;

    } else if ((uint64_t)(INT64_MAX - out->parameters.granule_position) <
               samples) {

        ov_log_error("OGG granule position exceeds 63 bits");
        return -1;

    } else if ((0 != chunk->length) && (!ov_chunker_add(out->chunker, chunk))) {

        return -1;

    } else {

        ssize_t octets = serialize_to_pages(format, out->chunker,
                                            &out->parameters, &out->page,
                                            samples);

        /* A page which could not be written may be in the lower layer by
         * half, and its packets are lost: whatever comes behind it is a
         * stream nobody can read. The failure stays, as the one of the end
         * of the stream does, and the close reports it. */

        if (0 > octets) {
            out->failed = true;
        }

        return octets;
    }
}

/*----------------------------------------------------------------------------*/

ssize_t ov_format_ogg_i_impl_write_chunk(ov_format *format, ov_buffer const *chunk,
                                void *data) {

    OggOut *out = as_ogg_out(data);

    if (!ov_ptr_valid(out, "Cannot write chunk: Invalid Ogg format")) {
        return -1;
    }

    return ov_format_ogg_i_write_packet(format, out, chunk, out->parameters.samples_per_chunk);
}

