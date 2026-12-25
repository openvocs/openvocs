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

OggIn *ov_format_ogg_i_in_create(ov_format_ogg_options *options) {

    OggIn *ogg_in = calloc(1, sizeof(OggIn));

    if (0 == ogg_in) {
        return 0;
    }

    ogg_in->magic_bytes = OGG_IN_MAGIC_BYTES;

    /* Without options the first stream is read, whatever its serial. The
     * defaults of writing are not used for reading: no file of anybody
     * else has the serial number of the default. */

    if ((0 != options) &&
        (options->select_stream || (0 != options->stream_serial))) {

        ogg_in->primary_stream.has_been_set = true;
        ogg_in->primary_stream.serial_number = options->stream_serial;
    }

    return ogg_in;
}

/*----------------------------------------------------------------------------*/

OggIn *ov_format_ogg_i_in_free(OggIn *self) {

    if (0 != self) {
        self->chunk = ov_buffer_free(self->chunk);
        self->pending.data = ov_free(self->pending.data);
    }

    return ov_free(self);
}

/*----------------------------------------------------------------------------*/

static size_t pending_octets(OggIn const *self) {

    return self->pending.end - self->pending.start;
}

/*----------------------------------------------------------------------------*/

static bool pending_append(OggIn *self, uint8_t const *octets, size_t length) {

    if (0 == length) {
        return true;
    }

    size_t have = pending_octets(self);
    if (length > SIZE_MAX - have) {
        return false;
    }

    if (have + length > self->pending.capacity) {

        size_t capacity = have + length;
        uint8_t *data = malloc(capacity);

        if (0 == data) {
            return false;
        }

        if (0 < have) {
            memcpy(data, self->pending.data + self->pending.start, have);
        }

        ov_free(self->pending.data);
        self->pending.data = data;
        self->pending.capacity = capacity;

    } else if (0 < self->pending.start) {

        memmove(self->pending.data, self->pending.data + self->pending.start,
                have);
    }

    self->pending.start = 0;
    self->pending.end = have;

    memcpy(self->pending.data + self->pending.end, octets, length);
    self->pending.end += length;

    return true;
}

/*----------------------------------------------------------------------------*/

/* Puts octets in front of what is pending: they were read before it */
static bool pending_prepend(OggIn *self, uint8_t const *octets,
                            size_t length) {

    if (0 == length) {
        return true;
    }

    size_t have = pending_octets(self);
    if (length > SIZE_MAX - have) {
        return false;
    }

    // mostly it is where it was: what is pending is not copied then
    if ((0 < have) && (length <= self->pending.start)) {

        self->pending.start -= length;
        memcpy(self->pending.data + self->pending.start, octets, length);
        return true;
    }

    uint8_t *data = malloc(have + length);

    if (0 == data) {
        return false;
    }

    memcpy(data, octets, length);

    if (0 < have) {
        memcpy(data + length, self->pending.data + self->pending.start, have);
    }

    ov_free(self->pending.data);

    self->pending.data = data;
    self->pending.capacity = have + length;
    self->pending.start = 0;
    self->pending.end = have + length;

    return true;
}

/*----------------------------------------------------------------------------*/

static void pending_drop(OggIn *self, size_t octets) {

    OV_ASSERT(octets <= pending_octets(self));
    self->pending.start += octets;

    if (self->pending.start == self->pending.end) {
        self->pending.start = 0;
        self->pending.end = 0;
    }
}

/*----------------------------------------------------------------------------*/

/**
 * Appends num_octets to the bitstream of the page: what is pending first,
 * then from the lower layer.
 * @return false if there are not as many octets
 */
static bool get_octets(ov_format *format, OggIn *self, size_t num_octets) {

    Page *page = &self->page;

    if (!ov_cond_valid(num_octets + page->bitstream.len_octets <=
                           MAX_LEN_PAGE_OCTETS,
                       "Tried to read page larger than maximum")) {

        return false;
    }

    size_t from_pending = pending_octets(self);

    if (from_pending > num_octets) {
        from_pending = num_octets;
    }

    if (0 < from_pending) {

        memcpy(page->bitstream.data + page->bitstream.len_octets,
               self->pending.data + self->pending.start, from_pending);
        page->bitstream.len_octets += from_pending;
        pending_drop(self, from_pending);
        num_octets -= from_pending;
    }

    /* A page without segments, or with segments without content: to read 0
     * octets from the lower layer is to read all there is. A lower layer
     * may return less than requested, which is the end. */

    while (0 < num_octets) {

        ov_buffer buf = ov_format_payload_read_chunk_nocopy(format, num_octets);

        if ((0 == buf.start) || (0 == buf.length)) {
            return false;
        }

        self->resync.octets_read += buf.length;

        if (buf.length > num_octets) {
            if (!pending_append(self, buf.start + num_octets,
                                buf.length - num_octets)) {
                return false;
            }
            buf.length = num_octets;
        }

        memcpy(page->bitstream.data + page->bitstream.len_octets, buf.start,
               buf.length);
        page->bitstream.len_octets += buf.length;
        num_octets -= buf.length;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool decode_base_header(Page *page) {

    /* (nothing is logged: see read_next_page for a page which is refused) */
    if ((0 == page) || (page->bitstream.len_octets <= 26) ||
        (0 != memcmp("OggS", page->bitstream.data, 4)) ||
        (0 != page->bitstream.data[4])) { // version 0

        return false;

    } else {

        uint8_t flags = page->bitstream.data[5];
        if (0 != (flags & ~0x07U)) {
            return false;
        }
        page->header.flags.continuation = (0 != (flags & 0x01));
        page->header.flags.begin_of_stream = (0 != (flags & 0x02));
        page->header.flags.end_of_stream = (0 != (flags & 0x04));

        page->header.sample_position = (int64_t)decode_64(page->bitstream.data + 6);
        page->header.stream_serial_number =
            decode_32(page->bitstream.data + 14);
        page->header.sequence_number = decode_32(page->bitstream.data + 18);
        page->header.crc32 = decode_32(page->bitstream.data + 22);

        page->header.num_segments = page->bitstream.data[26];

        return true;
    }
}

/*----------------------------------------------------------------------------*/

static bool decode_segment_table(Page *page) {

    if ((!ov_ptr_valid(page, "Cannot decode segment table - no page")) ||
            (!ov_cond_valid(OFFSET_NUM_SEGMENTS < page->bitstream.len_octets,
                            "Cannot decode segment table - not enough data")) ||
            (!ov_cond_valid(OFFSET_SEGMENT_TABLE +
                            page->bitstream.data[OFFSET_NUM_SEGMENTS] <=
                            page->bitstream.len_octets,
                            "Cannot decode segment table - no data"))) {

        return false;

    } else {

        memcpy(&page->header.segment_table,
                page->bitstream.data + OFFSET_SEGMENT_TABLE,
                page->bitstream.data[OFFSET_NUM_SEGMENTS]);

        return true;
    }
}

/*----------------------------------------------------------------------------*/

static bool update_header(ov_format *format, OggIn *self) {

    return get_octets(format, self, 27) && decode_base_header(&self->page) &&
           get_octets(format, self,
                      self->page.header.num_segments * sizeof(uint8_t)) &&
           decode_segment_table(&self->page);
}

/*----------------------------------------------------------------------------*/

static ssize_t calculate_total_segment_octets_in_page(Page const *page) {

    if (!ov_ptr_valid(page, "Cannot read next page: Invalid page object")) {

        return -1;

    } else {

        size_t octets = 0;

        for (size_t i = 0; i < page->header.num_segments; ++i) {
            octets += page->header.segment_table[i];
        }

        return (ssize_t)octets;
    }
}

/*----------------------------------------------------------------------------*/

static bool update_segments(ov_format *format, OggIn *self) {

    ssize_t num_segment_octets =
        calculate_total_segment_octets_in_page(&self->page);

    return (0 <= num_segment_octets) &&
           get_octets(format, self, (size_t)num_segment_octets);
}

/*----------------------------------------------------------------------------*/

static bool check_check_sum(Page *page) {

    if ((!ov_ptr_valid(page, "Cannot verify checksum - invalid page")) ||
            !ov_cond_valid(OFFSET_CRC32 + 4 <= page->bitstream.len_octets,
                "Cannot verify checksum - not enough data")) {

        return false;

    } else {

        /* The checksum is calculated with its field 0. The field is set
         * back afterwards: the octets of a page which is refused are
         * searched for the next page. */

        uint8_t field[4] = {0};

        memcpy(field, page->bitstream.data + OFFSET_CRC32, 4);
        memset(page->bitstream.data + OFFSET_CRC32, 0, 4);

        uint32_t crc32 =
            ov_crc32_ogg(0, page->bitstream.data, page->bitstream.len_octets);

        memcpy(page->bitstream.data + OFFSET_CRC32, field, 4);

        return page->header.crc32 == crc32;
    }
}

/*----------------------------------------------------------------------------*/

static bool reset_bitstream(Page *page) {

    if (ov_ptr_valid(page, "Cannot reset bitstream: Invalid page")) {
        page->bitstream.len_octets = 0;
        return true;
    } else {
        return false;
    }
}

/*----------------------------------------------------------------------------*/

/* How far the next page is searched for behind a page which is refused:
 * a few pages of maximum size */
#define MAX_RESYNC_OCTETS ((size_t)4 * MAX_LEN_PAGE_OCTETS)
#define MAX_RESYNC_ATTEMPTS 256

/* What the searches of a stream may cost in all: a page which is refused is
 * read once more behind its first octet. A capture pattern each few octets,
 * with a header of a page of maximum size behind it, let each octet be read
 * some 1000 times, and the limits above are the ones of one search only: a
 * valid page now and then began the next one.
 *
 * A damaged page is put back about once, whatever its size is. This is
 * far beyond it: any single search up to its limits, and some pages refused
 * for each one read. */
#define RESYNC_OCTETS_FREE ((uint64_t)MAX_RESYNC_ATTEMPTS * MAX_LEN_PAGE_OCTETS)
#define RESYNC_OCTETS_PER_READ 8

/* @param octets of the page which is to be put back */
static bool resync_is_allowed(OggIn *self, size_t octets) {

    self->resync.octets_reread += octets;

    if (self->resync.octets_reread >
        RESYNC_OCTETS_FREE + RESYNC_OCTETS_PER_READ * self->resync.octets_read)
        self->resync.exhausted = true;

    return !self->resync.exhausted;
}

/*----------------------------------------------------------------------------*/

/**
 * Drops pending octets up to the next capture pattern "OggS", reading from
 * the lower layer as required.
 * @param skipped counts the octets dropped
 * @return true if a capture pattern is first of what is pending
 */
static bool seek_capture_pattern(ov_format *format, OggIn *self,
                                 size_t *skipped) {

    while (*skipped <= MAX_RESYNC_OCTETS) {

        // nothing is pending before the first octet was pushed back
        size_t length = pending_octets(self);
        uint8_t const *data =
            (0 == length) ? 0 : self->pending.data + self->pending.start;

        for (size_t i = 0; i + 4 <= length; ++i) {

            if (0 == memcmp(data + i, "OggS", 4)) {

                pending_drop(self, i);
                *skipped += i;
                return true;
            }
        }

        // the last 3 octets may be the start of a capture pattern
        size_t drop = (3 < length) ? length - 3 : 0;
        pending_drop(self, drop);
        *skipped += drop;

        ov_buffer buf = ov_format_payload_read_chunk_nocopy(format, 4096);

        if ((0 == buf.start) || (0 == buf.length)) {

            *skipped += pending_octets(self);
            pending_drop(self, pending_octets(self));
            return false;
        }

        self->resync.octets_read += buf.length;

        if (!pending_append(self, buf.start, buf.length)) {
            return false;
        }
    }

    return false;
}

/*----------------------------------------------------------------------------*/

typedef enum { PAGE_OK, PAGE_REFUSED, PAGE_END } page_result;

static page_result read_page(ov_format *format, OggIn *self) {

    reset_bitstream(&self->page);

    if (update_header(format, self) && update_segments(format, self) &&
        check_check_sum(&self->page)) {

        return PAGE_OK;

    } else if (0 == self->page.bitstream.len_octets) {

        return PAGE_END;

    } else {

        return PAGE_REFUSED;
    }
}

/*----------------------------------------------------------------------------*/

static bool read_next_page(ov_format *format, OggIn *self) {

    if (!ov_ptr_valid(self, "Cannot read page: Invalid OggIn object")) {
        return false;
    }

    /* A page which is refused (checksum, garbage between pages, a page
     * cut off) does not end the stream for good. The next page is searched
     * for: the capture pattern "OggS" with a page behind it whose checksum
     * fits, within MAX_RESYNC_OCTETS.
     *
     * One line is logged for a search, whatever its end is, not one for each
     * capture pattern on the way. */

    size_t skipped = 0;
    size_t attempts = 0;

    // (it was logged)
    if (self->resync.exhausted) {
        return false;
    }

    while (true) {

        page_result result = read_page(format, self);

        if (PAGE_END == result) {

            if (0 < skipped) {
                ov_log_error("OGG: no page found in the last %zu octets, "
                             "%zu refused (header, checksum or cut off)",
                             skipped, attempts);
            } else {
                ov_log_debug("End of stream reached");
            }

            return false;

        } else if (PAGE_OK == result) {

            if (0 < skipped) {
                ov_log_warning("OGG: skipped %zu octets to the next page, "
                               "%zu refused (header, checksum or cut off)",
                               skipped, attempts);
            }

            self->current_segment = 0;
            self->current_segment_offset =
                OFFSET_SEGMENT_TABLE + self->page.header.num_segments;
            self->page_is_new = true;

            return true;
        }

        self->octets_refused = true;

        if (++attempts > MAX_RESYNC_ATTEMPTS) {
            ov_log_error("OGG: exceeded %u resync attempts",
                         MAX_RESYNC_ATTEMPTS);
            return false;
        }

        if (!resync_is_allowed(self, self->page.bitstream.len_octets)) {
            ov_log_error("OGG: too much of the stream is damaged, it ends "
                         "after %" PRIu64 " octets read",
                         self->resync.octets_read);
            return false;
        }

        // What was read of the page refused might hold the next one
        if ((!pending_prepend(self, self->page.bitstream.data + 1,
                              self->page.bitstream.len_octets - 1))) {
            return false;
        }

        reset_bitstream(&self->page);
        skipped += 1;

        if (!seek_capture_pattern(format, self, &skipped)) {

            ov_log_error("OGG: no page found within %zu octets", skipped);
            return false;
        }
    }
}

/*----------------------------------------------------------------------------*/

static bool next_page(ov_format *format, OggIn *self) {

    if (read_next_page(format, self)) {
        return true;
    }

    /* The header is the one of the page which failed, if it was read so far:
     * reset it, so its segments are not read as if there were data behind
     * them, and its flags do not end the stream */

    if (0 != self) {
        self->page.header.num_segments = 0;
        self->page.header.flags.end_of_stream = false;
        self->current_segment = 0;
        self->current_segment_offset = OFFSET_SEGMENT_TABLE;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool set_primary_stream_serial(OggIn *self,
                                      uint32_t new_stream_serial_number) {

    if (!ov_ptr_valid(self, "Cannot read page: Invalid OggIn object")) {

        return false;

    } else {

        self->primary_stream.serial_number = new_stream_serial_number;
        self->primary_stream.has_been_set = true;

        return true;
    }
}

/*----------------------------------------------------------------------------*/

/* The first page of the selected stream. Its BOS page is not required: a
 * stream selected on its later pages (streams grouped, the BOS pages of all
 * of them first) is found too, not read up to the end of the file.
 * A packet continued from a page before is dropped. */
static bool next_page_for_primary_stream(ov_format *format, OggIn *self) {

    if ((!ov_ptr_valid(self, "Cannot read page: Invalid OggIn object"))) {

        return false;

    } else {

        bool ok = next_page(format, self);

        while (ok && (self->primary_stream.serial_number !=
                      self->page.header.stream_serial_number)) {

            ok = next_page(format, self);
        }

        return ok;
    }
}

/*----------------------------------------------------------------------------*/

/* Next page of the primary stream: pages of other streams in between are
 * skipped, they are not content of the primary stream. */
static bool next_page_of_primary_stream(ov_format *format, OggIn *self) {

    bool ok = next_page(format, self);

    while (ok && (self->primary_stream.serial_number !=
                  self->page.header.stream_serial_number)) {

        ok = next_page(format, self);
    }

    return ok;
}

/*----------------------------------------------------------------------------*/

static bool update_page(ov_format *format, OggIn *self) {

    if ((!ov_ptr_valid(self, "Cannot read page: Invalid OggIn object"))) {

        return false;

    } else if (!self->primary_stream.has_been_set) {

        self->primary_stream.sequence_known = false;
        self->primary_stream.start_found =
            next_page(format, self) &&
            set_primary_stream_serial(self,
                    self->page.header.stream_serial_number);

        return self->primary_stream.start_found;

    } else if (!self->primary_stream.start_found) {

        self->primary_stream.sequence_known = false;
        self->primary_stream.start_found =
            next_page_for_primary_stream(format, self);
        return self->primary_stream.start_found;

    } else if (self->page.header.num_segments > self->current_segment) {

        return true;

    } else if (self->page.header.flags.end_of_stream) {

        // the regular end, no error
        self->end_reached = true;
        self->primary_stream.start_found = false;
        ov_log_debug("End of stream reached");
        return false;

    } else {

        return next_page_of_primary_stream(format, self);
    }
}

/*----------------------------------------------------------------------------*/

/**
 * Skips the segments at the start of the page which continue a packet: up
 * to and including the first one shorter than 255 octets, all if there is
 * none.
 */
static void skip_continued_segments(OggIn *self) {

    bool packet_ended = false;

    while ((!packet_ended) &&
           (self->current_segment < self->page.header.num_segments)) {

        uint8_t segsize = self->page.header.segment_table[self->current_segment];

        self->current_segment += 1;
        self->current_segment_offset += segsize;

        packet_ended = (255 > segsize);
    }
}

/*----------------------------------------------------------------------------*/

/**
 * Checks a page which was read new against the stream: whether it continues
 * the packet which is gathered, and whether pages are lost.
 *
 * A packet open at the end of a page is joined only with a next page which
 * continues it (no page lost), and a tail at the start of the first page
 * read is not handed out as a whole packet.
 *
 * @param chunk the packet gathered so far, 0 for none
 * @return the packet to continue gathering, 0 if it was dropped
 */
static ov_buffer *check_new_page(OggIn *self, ov_buffer *chunk) {

    self->page_is_new = false;

    PageHeader const *header = &self->page.header;

    bool continued = header->flags.continuation;
    bool in_sequence =
        (!self->primary_stream.sequence_known) ||
        (self->primary_stream.next_sequence_number == header->sequence_number);

    if (!in_sequence) {

        ov_log_warning("OGG stream %" PRIu32 ": page %" PRIu32
                       " follows page %" PRIu32 " - pages lost",
                       header->stream_serial_number, header->sequence_number,
                       self->primary_stream.next_sequence_number - 1);
    }

    self->primary_stream.sequence_known = true;
    self->primary_stream.next_sequence_number = header->sequence_number + 1;

    if ((0 != chunk) && ((!continued) || (!in_sequence))) {

        ov_log_warning("OGG stream %" PRIu32
                       ": incomplete packet of %zu octets dropped",
                       header->stream_serial_number, chunk->length);

        chunk = ov_buffer_free(chunk);
    }

    if ((0 == chunk) && continued) {

        // The rest of a packet whose start is not there
        skip_continued_segments(self);
    }

    return chunk;
}

/*----------------------------------------------------------------------------*/

typedef struct {
    bool chunk_ended;
    ov_buffer *chunk;
} gather_chunk_result;

static gather_chunk_result gather_chunk(OggIn *self) {

    gather_chunk_result result = {0};

    size_t end_segment = self->current_segment;
    size_t total_size_octets = 0;

    for (; (end_segment < self->page.header.num_segments) &&
            (!result.chunk_ended);
            ++end_segment) {

        uint8_t segsize = self->page.header.segment_table[end_segment];
        total_size_octets += segsize;

        result.chunk_ended = (255 > segsize);
    }

    size_t offset_segment = self->current_segment_offset;

    if (offset_segment + total_size_octets > self->page.bitstream.len_octets) {

        ov_log_error("OGG corrupted: segment table lists more bytes than "
                " available in byte stream: %zu vs %zu",
                offset_segment + total_size_octets,
                self->page.bitstream.len_octets);

        return result;

    } else {

        // at least 1 octet: a chunk may be without content
        result.chunk = ov_buffer_create(total_size_octets + 1);

        if ((0 == result.chunk) || (0 == result.chunk->start)) {
            result.chunk = ov_buffer_free(result.chunk);
            return result;
        }

        memcpy(result.chunk->start, self->page.bitstream.data + offset_segment,
                total_size_octets);

        result.chunk->length = total_size_octets;
        result.chunk->start[total_size_octets] = 0;

        self->current_segment = end_segment;
        self->current_segment_offset += total_size_octets;

        return result;
    }
}

/*----------------------------------------------------------------------------*/

/* A chunk larger than this is refused: its segments are gathered in memory */
#define MAX_LEN_CHUNK_OCTETS ((size_t)64 * 1024 * 1024)

static ov_buffer *read_chunk(ov_format *format, OggIn *self) {

    if (!ov_ptr_valid(self, "Cannot read chunk: Invalid Ogg format")) {
        return 0;
    }

    /* A loop: this called itself for each page a chunk continues on, with
     * as many frames on the stack as the file has such pages. */

    ov_buffer *chunk = 0;
    bool chunk_ended = false;

    while (!chunk_ended) {

        if (!update_page(format, self)) {

            if (0 != chunk) {
                ov_log_error("OGG stream ends within a chunk");
            }

            return ov_buffer_free(chunk);
        }

        if (self->page_is_new) {

            chunk = check_new_page(self, chunk);

            if (self->page.header.num_segments <= self->current_segment) {
                // all of the page was the rest of a packet which was dropped
                continue;
            }
        }

        gather_chunk_result result = gather_chunk(self);

        if (0 == result.chunk) {
            return ov_buffer_free(chunk);
        }

        chunk_ended = result.chunk_ended;

        if (0 == chunk) {

            chunk = result.chunk;

        } else {

            if ((result.chunk->length > MAX_LEN_CHUNK_OCTETS) ||
                (chunk->length > MAX_LEN_CHUNK_OCTETS - result.chunk->length)) {

                ov_log_error("OGG chunk exceeds %zu octets",
                             MAX_LEN_CHUNK_OCTETS);
                result.chunk = ov_buffer_free(result.chunk);
                return ov_buffer_free(chunk);
            }

            size_t needed = chunk->length + result.chunk->length;

            if (chunk->capacity < needed) {
                size_t new_cap = (chunk->capacity > 0) ? chunk->capacity : 256;
                while (new_cap < needed) {
                    if (new_cap >= MAX_LEN_CHUNK_OCTETS / 2) {
                        new_cap = MAX_LEN_CHUNK_OCTETS;
                        break;
                    }
                    new_cap *= 2;
                }
                if (new_cap < needed) {
                    new_cap = needed;
                }
                if (!ov_buffer_extend(chunk, new_cap - chunk->capacity)) {
                    result.chunk = ov_buffer_free(result.chunk);
                    return ov_buffer_free(chunk);
                }
            }

            if (result.chunk->length > 0) {
                memcpy(chunk->start + chunk->length, result.chunk->start,
                       result.chunk->length);
                chunk->length += result.chunk->length;
            }
            result.chunk = ov_buffer_free(result.chunk);
        }

        if (MAX_LEN_CHUNK_OCTETS < chunk->length) {

            ov_log_error("OGG chunk exceeds %zu octets", MAX_LEN_CHUNK_OCTETS);
            return ov_buffer_free(chunk);
        }
    }

    return chunk;
}

/*----------------------------------------------------------------------------*/

bool ov_format_ogg_i_in_exhausted(OggIn const *self) {

    return (0 != self) && self->resync.exhausted;
}

/*----------------------------------------------------------------------------*/

bool ov_format_ogg_i_in_has_unread(OggIn const *self) {

    if (0 == self) {
        return false;
    }

    /* What was read from the lower layer and not handed out yet: octets
     * read ahead, and the segments left on the current page of the stream
     * which is read. */

    return (0 < pending_octets(self)) ||
           (self->primary_stream.start_found &&
            (self->current_segment < self->page.header.num_segments));
}

/*----------------------------------------------------------------------------*/

ov_buffer ov_format_ogg_i_impl_next_chunk(ov_format *f, size_t requested_bytes,
        void *data) {

    UNUSED(requested_bytes);

    ov_buffer result = {0};

    OggIn *oggin = as_ogg_in(data);

    if (0 == oggin) {
        return result;
    }

    /* The chunk is kept until the next one is read, and freed with the
     * format: the caller does not free it, so the format must.
     *
     * A chunk without content is skipped: it is "no more data" for whoever
     * reads. */

    do {

        oggin->chunk = ov_buffer_free(oggin->chunk);
        oggin->chunk = read_chunk(f, oggin);

    } while ((0 != oggin->chunk) && (0 == oggin->chunk->length));

    if (0 != oggin->chunk) {

        // capacity 0: memory of somebody else
        result.start = oggin->chunk->start;
        result.length = oggin->chunk->length;
    }

    return result;
}

