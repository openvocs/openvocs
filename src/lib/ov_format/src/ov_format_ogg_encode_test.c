/***
        ------------------------------------------------------------------------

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
*//**
        @file           ov_format_ogg_encode_test.c

        Unit tests for the OGG encoder (ov_format_ogg_encode.c): the page
        header as it is serialized, the lacing of packets into segments,
        packets across pages, the state of a stream, and what happens if the
        lower layer cannot be written to.

        What the format does as a whole (granule positions, page duration,
        streams) is tested in ov_format_ogg_test.c.

        ------------------------------------------------------------------------
*/
#include "ov_format_ogg_encode.c"

#include <ov_test/ov_test.h>

/*****************************************************************************
                                    Helpers
 ****************************************************************************/

/* A page as it was written, decoded by the test itself */
typedef struct {

    uint8_t const *start;
    size_t octets;

    uint8_t flags;
    int64_t granule;
    uint32_t serial;
    uint32_t sequence;
    uint32_t crc;

    uint8_t num_segments;
    uint8_t const *table;

    uint8_t const *content;
    size_t content_octets;

} page_view;

#define FLAG_CONTINUED 0x01
#define FLAG_BOS 0x02
#define FLAG_EOS 0x04

/*----------------------------------------------------------------------------*/

static uint32_t le32(uint8_t const *in) {

    return (uint32_t)in[0] | ((uint32_t)in[1] << 8) | ((uint32_t)in[2] << 16) |
           ((uint32_t)in[3] << 24);
}

/*----------------------------------------------------------------------------*/

static uint64_t le64(uint8_t const *in) {

    return (uint64_t)le32(in) | ((uint64_t)le32(in + 4) << 32);
}

/*----------------------------------------------------------------------------*/

/* @return false if there is no page of version 0 which is complete */
static bool page_parse(uint8_t const *data, size_t available, page_view *page) {

    if ((0 == data) || (27 > available) || (0 != memcmp("OggS", data, 4)) ||
        (0 != data[4])) {
        return false;
    }

    *page = (page_view){
        .start = data,
        .flags = data[5],
        .granule = (int64_t)le64(data + 6),
        .serial = le32(data + 14),
        .sequence = le32(data + 18),
        .crc = le32(data + 22),
        .num_segments = data[26],
        .table = data + 27,
    };

    if ((size_t)27 + page->num_segments > available) {
        return false;
    }

    for (size_t i = 0; i < page->num_segments; ++i) {
        page->content_octets += page->table[i];
    }

    page->content = data + 27 + page->num_segments;
    page->octets = (size_t)27 + page->num_segments + page->content_octets;

    return page->octets <= available;
}

/*----------------------------------------------------------------------------*/

/* The checksum of the page, calculated with its field set to 0 */
static bool page_crc_fits(page_view const *page) {

    uint8_t *copy = malloc(page->octets);

    if (0 == copy) {
        return false;
    }

    memcpy(copy, page->start, page->octets);
    memset(copy + 22, 0, 4);

    uint32_t crc = ov_crc32_ogg(0, copy, page->octets);

    free(copy);

    return crc == page->crc;
}

/*----------------------------------------------------------------------------*/

#define MAX_PAGES 512

typedef struct {
    size_t num;
    page_view page[MAX_PAGES];
} page_list;

/* All pages in `data`. num is 0 unless `data` is pages from its first to its
 * last octet, each one with a checksum which fits. */
static page_list *pages_of(ov_buffer data) {

    page_list *list = calloc(1, sizeof(page_list));

    size_t pos = 0;

    while ((0 != list) && (pos < data.length)) {

        if ((MAX_PAGES == list->num) ||
            (!page_parse(data.start + pos, data.length - pos,
                         list->page + list->num)) ||
            (!page_crc_fits(list->page + list->num))) {

            list->num = 0;
            return list;
        }

        pos += list->page[list->num].octets;
        ++list->num;
    }

    return list;
}

/*----------------------------------------------------------------------------*/

static bool table_is(page_view const *page, size_t num,
                     uint8_t const *expected) {

    return (num == page->num_segments) &&
           (0 == memcmp(expected, page->table, num));
}

/*----------------------------------------------------------------------------*/

static uint8_t *pattern(size_t octets, uint8_t seed) {

    uint8_t *data = malloc(octets + 1);

    for (size_t i = 0; (0 != data) && (i < octets); ++i) {
        data[i] = (uint8_t)((i * 13 + (i >> 8) + seed) & 0xff);
    }

    return data;
}

/*----------------------------------------------------------------------------*/

static ov_format *writing_memory(void) {

    return ov_format_from_memory(0, 64, OV_WRITE);
}

/*----------------------------------------------------------------------------*/

/* An OGG format which writes to memory, with pages which are finished when
 * they are full only (no sample rate) */
static ov_format *ogg_to_memory(ov_format **mem, uint32_t serial) {

    ov_format_ogg_options options = {.stream_serial = serial};

    *mem = writing_memory();

    return ov_format_as(*mem, "ogg", &options, 0);
}

/*----------------------------------------------------------------------------*/

static ssize_t write_octets(ov_format *ogg, uint8_t const *octets,
                            size_t length) {

    ov_buffer chunk = {.start = (uint8_t *)octets, .length = length};
    return ov_format_payload_write_chunk(ogg, &chunk);
}

/*----------------------------------------------------------------------------*/

/* Whether the next packet read is these octets */
static bool packet_read_is(ov_format *ogg, uint8_t const *expected,
                           size_t length) {

    ov_buffer packet = ov_format_payload_read_chunk_nocopy(ogg, 0);

    return (0 != packet.start) && (length == packet.length) &&
           (0 == memcmp(expected, packet.start, length));
}

/*----------------------------------------------------------------------------*/

static bool no_packet_left(ov_format *ogg) {

    ov_buffer packet = ov_format_payload_read_chunk_nocopy(ogg, 0);
    return (0 == packet.start) && (0 == packet.length);
}

/*----------------------------------------------------------------------------*/

static ov_format *ogg_reading(ov_buffer written) {

    return ov_format_as(
        ov_format_from_memory(written.start, written.length, OV_READ), "ogg", 0,
        0);
}

/*****************************************************************************
                                     Tests
 ****************************************************************************/

static int set_up(void) {

    testrun(ov_format_ogg_install(0));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_ogg_i_page_clear(void) {

    Page *page = malloc(sizeof(Page));
    testrun(0 != page);
    memset(page, 0xff, sizeof(Page));

    OggParameters params = {
        .stream_start = true,
        .stream_serial_number = 0x01020304,
        .sequence_number = 7,
        .granule_position = 4711,
    };

    // without parameters the page is left as it is
    testrun(!ov_format_ogg_i_page_clear(page, false, 0));
    testrun(0xff == page->header.num_segments);
    testrun(0xff == page->bitstream.data[0]);

    testrun(ov_format_ogg_i_page_clear(page, true, &params));

    testrun(page->header.flags.continuation);
    testrun(page->header.flags.begin_of_stream);
    testrun(!page->header.flags.end_of_stream);
    testrun(0x01020304 == page->header.stream_serial_number);
    testrun(7 == page->header.sequence_number);

    // no packet ends on a page without content
    testrun(-1 == page->header.sample_position);
    testrun(!page->packet_ended);
    testrun(0 == page->samples);

    testrun(0 == page->header.crc32);
    testrun(0 == page->header.num_segments);
    testrun(0 == page->header.segment_table[0]);
    testrun(0 == page->header.segment_table[254]);
    testrun(0 == page->bitstream.len_octets);
    testrun(0 == page->bitstream.data[0]);
    testrun(0 == page->bitstream.data[MAX_LEN_PAGE_OCTETS - 1]);

    // behind the first page of a stream, not continuing a packet
    params.stream_start = false;
    params.sequence_number = 8;

    page->header.num_segments = 3;
    page->bitstream.len_octets = 100;
    page->packet_ended = true;
    page->samples = 960;
    page->header.flags.end_of_stream = true;

    testrun(ov_format_ogg_i_page_clear(page, false, &params));

    testrun(!page->header.flags.continuation);
    testrun(!page->header.flags.begin_of_stream);
    testrun(!page->header.flags.end_of_stream);
    testrun(8 == page->header.sequence_number);
    testrun(0 == page->header.num_segments);
    testrun(0 == page->bitstream.len_octets);
    testrun(!page->packet_ended);
    testrun(0 == page->samples);
    testrun(-1 == page->header.sample_position);

    // the parameters are read only
    testrun(8 == params.sequence_number);
    testrun(4711 == params.granule_position);

    free(page);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_ogg_i_out_create(void) {

    ov_format *mem = writing_memory();
    testrun(0 != mem);

    testrun(0 == ov_format_ogg_i_out_create(0, 0));
    testrun(0 == ov_format_ogg_i_out_create(mem, 0));

    ov_format_ogg_options options = {
        .chunk_length_ms = 20,
        .samplerate_hz = 48000,
        .stream_serial = 0xdeadbeef,
    };

    OggOut *out = ov_format_ogg_i_out_create(mem, &options);
    testrun(0 != out);

    testrun(OGG_OUT_MAGIC_BYTES == out->magic_bytes);
    testrun(out == as_ogg_out(out));
    testrun(0 == as_ogg_in(out));
    testrun(mem == out->lower_format);
    testrun(0 != out->chunker);

    testrun(960 == out->parameters.samples_per_chunk);
    testrun(48000 == out->parameters.samples_per_page);
    testrun(0xdeadbeef == out->parameters.stream_serial_number);
    testrun(0 == out->parameters.sequence_number);
    testrun(out->parameters.stream_start);
    testrun(0 == out->parameters.granule_position);
    testrun(-1 == out->parameters.last_granule_position);

    // the first page of the stream, without content
    testrun(out->page.header.flags.begin_of_stream);
    testrun(!out->page.header.flags.continuation);
    testrun(!out->page.header.flags.end_of_stream);
    testrun(0xdeadbeef == out->page.header.stream_serial_number);
    testrun(0 == out->page.header.sequence_number);
    testrun(-1 == out->page.header.sample_position);
    testrun(0 == out->page.header.num_segments);
    testrun(0 == out->page.bitstream.len_octets);

    testrun(!stream_started(out));

    // nothing was written to the stream: nothing is written when it is freed
    testrun(0 == ov_format_ogg_i_out_free(out));
    testrun(0 == ov_format_get_memory(mem).length);

    // a page duration of its own
    options.page_duration_ms = 250;
    out = ov_format_ogg_i_out_create(mem, &options);
    testrun(0 != out);
    testrun(12000 == out->parameters.samples_per_page);
    testrun(960 == out->parameters.samples_per_chunk);
    testrun(0 == ov_format_ogg_i_out_free(out));

    // samples are counted in whole numbers: 7 ms of 44.1 kHz are 308.7
    options = (ov_format_ogg_options){
        .chunk_length_ms = 7,
        .samplerate_hz = 44100,
        .page_duration_ms = 1,
    };

    out = ov_format_ogg_i_out_create(mem, &options);
    testrun(0 != out);
    testrun(308 == out->parameters.samples_per_chunk);
    testrun(44 == out->parameters.samples_per_page);
    testrun(0 == out->parameters.stream_serial_number);
    testrun(0 == ov_format_ogg_i_out_free(out));

    // without a sample rate: no samples, pages are not finished by duration
    options = (ov_format_ogg_options){.chunk_length_ms = 20};

    out = ov_format_ogg_i_out_create(mem, &options);
    testrun(0 != out);
    testrun(0 == out->parameters.samples_per_chunk);
    testrun(0 == out->parameters.samples_per_page);
    testrun(0 == ov_format_ogg_i_out_free(out));

    // the lower layer is not required to create it
    out = ov_format_ogg_i_out_create(0, &options);
    testrun(0 != out);
    testrun(0 == out->lower_format);
    testrun(0 == ov_format_ogg_i_out_free(out));

    testrun(0 == ov_format_ogg_i_out_free(0));

    testrun(0 == ov_format_get_memory(mem).length);
    mem = ov_format_close(mem);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_encode_helpers(void) {

    struct header_type_flags flags = {0};
    testrun(0x00 == encode_flags(flags));

    flags.continuation = true;
    testrun(0x01 == encode_flags(flags));

    flags.begin_of_stream = true;
    testrun(0x03 == encode_flags(flags));

    flags.end_of_stream = true;
    testrun(0x07 == encode_flags(flags));

    flags.continuation = false;
    testrun(0x06 == encode_flags(flags));

    flags.begin_of_stream = false;
    testrun(0x04 == encode_flags(flags));

    flags = (struct header_type_flags){.begin_of_stream = true};
    testrun(0x02 == encode_flags(flags));

    flags = (struct header_type_flags){
        .continuation = true,
        .end_of_stream = true,
    };
    testrun(0x05 == encode_flags(flags));

    // little endian, whatever the host is, and the pointer is moved on
    uint8_t out[16] = {0};
    memset(out, 0xee, sizeof(out));

    uint8_t *ptr = out + 1;

    testrun(4 == encode_32(0x01020304, &ptr));
    testrun(out + 5 == ptr);
    testrun(0 == memcmp("\xee\x04\x03\x02\x01\xee", out, 6));

    testrun(4 == encode_32(0xfffefdfc, &ptr));
    testrun(out + 9 == ptr);
    testrun(0 == memcmp("\xee\x04\x03\x02\x01\xfc\xfd\xfe\xff\xee", out, 10));

    testrun(le32(out + 1) == 0x01020304);

    memset(out, 0xee, sizeof(out));
    ptr = out + 2;

    testrun(8 == encode_64(0x0102030405060708, &ptr));
    testrun(out + 10 == ptr);
    testrun(0 ==
            memcmp("\xee\xee\x08\x07\x06\x05\x04\x03\x02\x01\xee", out, 11));

    ptr = out;
    testrun(8 == encode_64(0, &ptr));
    testrun(0 ==
            memcmp("\x00\x00\x00\x00\x00\x00\x00\x00\x02\x01\xee", out, 11));

    ptr = out;
    testrun(8 == encode_64(UINT64_MAX, &ptr));
    testrun(0 ==
            memcmp("\xff\xff\xff\xff\xff\xff\xff\xff\x02\x01\xee", out, 11));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_serialize_page_header(void) {

    PageHeader header = {
        .flags = {.begin_of_stream = true},
        .crc32 = 0x99999999,
        .sample_position = 0x0102030405060708,
        .stream_serial_number = 0xa1b2c3d4,
        .sequence_number = 0x11223344,
        .num_segments = 3,
        .segment_table = {255, 10, 0, 77},
    };

    uint8_t const expected[30] = {
        'O',  'g',  'g',  'S',  // capture pattern
        0x00,                   // version
        0x02,                   // flags
        0x08, 0x07, 0x06, 0x05, // granule position
        0x04, 0x03, 0x02, 0x01, //
        0xd4, 0xc3, 0xb2, 0xa1, // serial number
        0x44, 0x33, 0x22, 0x11, // sequence number
        0x00, 0x00, 0x00, 0x00, // checksum: left 0
        0x03,                   // number of segments
        0xff, 0x0a, 0x00,       // segment table
    };

    uint8_t out[64] = {0};
    memset(out, 0xee, sizeof(out));

    testrun(30 == serialize_page_header(header, out, sizeof(out)));
    testrun(0 == memcmp(expected, out, sizeof(expected)));

    // not an octet more than the segments which are used
    testrun(0xee == out[30]);
    testrun(0xee == out[63]);

    // a target which is exactly as long as required, and one octet less
    memset(out, 0xee, sizeof(out));
    testrun(30 == serialize_page_header(header, out, 30));
    testrun(0 == memcmp(expected, out, sizeof(expected)));
    testrun(0xee == out[30]);

    memset(out, 0xee, sizeof(out));
    testrun(-1 == serialize_page_header(header, out, 29));
    testrun(-1 == serialize_page_header(header, out, 27));
    testrun(-1 == serialize_page_header(header, out, 0));
    testrun(0xee == out[0]);
    testrun(0xee == out[29]);

    testrun(-1 == serialize_page_header(header, 0, 30));
    testrun(-1 == serialize_page_header(header, 0, 0));

    // no segments
    header.num_segments = 0;

    testrun(-1 == serialize_page_header(header, out, 26));
    testrun(0xee == out[0]);

    testrun(27 == serialize_page_header(header, out, 27));
    testrun(0 == memcmp(expected, out, 26));
    testrun(0 == out[26]);
    testrun(0xee == out[27]);

    // a page on which no packet ends, all flags
    header.sample_position = -1;
    header.flags = (struct header_type_flags){
        .continuation = true,
        .begin_of_stream = true,
        .end_of_stream = true,
    };
    header.stream_serial_number = 0;
    header.sequence_number = UINT32_MAX;

    testrun(27 == serialize_page_header(header, out, sizeof(out)));
    testrun(0x07 == out[5]);
    testrun(0 == memcmp("\xff\xff\xff\xff\xff\xff\xff\xff", out + 6, 8));
    testrun(0 == memcmp("\x00\x00\x00\x00", out + 14, 4));
    testrun(0 == memcmp("\xff\xff\xff\xff", out + 18, 4));
    testrun(0 == memcmp("\x00\x00\x00\x00", out + 22, 4));

    // the largest position
    header.sample_position = INT64_MAX;
    testrun(27 == serialize_page_header(header, out, sizeof(out)));
    testrun(0 == memcmp("\xff\xff\xff\xff\xff\xff\xff\x7f", out + 6, 8));

    // all segments a page has
    header.num_segments = 255;

    for (size_t i = 0; i < 255; ++i) {
        header.segment_table[i] = (uint8_t)(255 - i);
    }

    uint8_t large[27 + 255 + 1] = {0};
    memset(large, 0xee, sizeof(large));

    testrun(-1 == serialize_page_header(header, large, 27 + 254));
    testrun(0xee == large[0]);

    testrun(27 + 255 == serialize_page_header(header, large, 27 + 255));
    testrun(255 == large[26]);
    testrun(255 == large[27]);
    testrun(254 == large[28]);
    testrun(1 == large[27 + 254]);
    testrun(0xee == large[27 + 255]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_write_to_format(void) {

    ov_format *mem = writing_memory();
    testrun(0 != mem);

    uint8_t const data[] = "0123456789";

    testrun(!write_to_format(mem, 0, 5));
    testrun(!write_to_format(mem, 0, 0));
    testrun(!write_to_format(0, 0, 0));
    testrun(!write_to_format(0, data, 5));

    // nothing to write: fine, whatever it is not written to
    testrun(write_to_format(mem, data, 0));
    testrun(write_to_format(0, data, 0));
    testrun(0 == ov_format_get_memory(mem).length);

    testrun(write_to_format(mem, data, 4));
    testrun(write_to_format(mem, data + 4, 6));

    ov_buffer written = ov_format_get_memory(mem);
    testrun(10 == written.length);
    testrun(0 == memcmp(data, written.start, 10));

    mem = ov_format_close(mem);

    // written in part is not written
    uint8_t small[8] = {0};

    mem = ov_format_from_memory(small, sizeof(small), OV_WRITE);
    testrun(0 != mem);

    testrun(write_to_format(mem, data, 5));
    testrun(!write_to_format(mem, data, 4));
    testrun(8 == ov_format_get_memory(mem).length);

    // full
    testrun(!write_to_format(mem, data, 1));
    testrun(write_to_format(mem, data, 0));

    mem = ov_format_close(mem);

    // exactly what fits
    mem = ov_format_from_memory(small, sizeof(small), OV_WRITE);
    testrun(write_to_format(mem, data, 8));
    testrun(0 == memcmp(data, small, 8));
    mem = ov_format_close(mem);

    // a format which reads
    mem = ov_format_from_memory(small, sizeof(small), OV_READ);
    testrun(!write_to_format(mem, data, 1));
    testrun(0 == memcmp(data, small, 8));
    mem = ov_format_close(mem);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_serialize_page(void) {

    Page *page = calloc(1, sizeof(Page));
    testrun(0 != page);

    OggParameters params = {
        .stream_start = true,
        .stream_serial_number = 0x0a0b0c0d,
        .sequence_number = 3,
    };

    testrun(ov_format_ogg_i_page_clear(page, false, &params));

    page->header.num_segments = 2;
    page->header.segment_table[0] = 3;
    page->header.segment_table[1] = 2;
    memcpy(page->bitstream.data, "abcde", 5);
    page->bitstream.len_octets = 5;
    page->header.sample_position = 77;

    // whatever is in the page, its checksum is calculated when it is written
    page->header.crc32 = 0x12345678;

    ov_format *mem = writing_memory();
    testrun(0 != mem);

    testrun(-1 == serialize_page(mem, 0));
    testrun(-1 == serialize_page(0, 0));
    testrun(0 == ov_format_get_memory(mem).length);

    testrun(27 + 2 + 5 == serialize_page(mem, page));

    ov_buffer written = ov_format_get_memory(mem);
    testrun(34 == written.length);

    page_view view = {0};
    testrun(page_parse(written.start, written.length, &view));

    testrun(34 == view.octets);
    testrun(FLAG_BOS == view.flags);
    testrun(77 == view.granule);
    testrun(0x0a0b0c0d == view.serial);
    testrun(3 == view.sequence);
    testrun(table_is(&view, 2, (uint8_t[]){3, 2}));
    testrun(5 == view.content_octets);
    testrun(0 == memcmp("abcde", view.content, 5));

    // the checksum over the page with its field 0
    testrun(0x12345678 != view.crc);
    testrun(page_crc_fits(&view));

    // ... which is another one for a page which differs in one bit
    page->bitstream.data[4] ^= 0x01;
    testrun(34 == serialize_page(mem, page));
    page->bitstream.data[4] ^= 0x01;

    written = ov_format_get_memory(mem);
    testrun(68 == written.length);

    page_view other = {0};
    testrun(page_parse(written.start + 34, 34, &other));
    testrun(page_crc_fits(&other));
    testrun(other.crc != view.crc);

    // the same page again: the same octets
    testrun(34 == serialize_page(mem, page));
    written = ov_format_get_memory(mem);
    testrun(102 == written.length);
    testrun(0 == memcmp(written.start, written.start + 68, 34));

    // the page is not changed by writing it
    testrun(2 == page->header.num_segments);
    testrun(5 == page->bitstream.len_octets);
    testrun(0x12345678 == page->header.crc32);

    mem = ov_format_close(mem);

    // nowhere to write to
    testrun(-1 == serialize_page(0, page));

    /* A lower layer with room for exactly the page, one octet less, for
     * the header only, for less than the header */

    uint8_t small[34] = {0};

    mem = ov_format_from_memory(small, 34, OV_WRITE);
    testrun(34 == serialize_page(mem, page));
    testrun(page_parse(small, 34, &view));
    testrun(page_crc_fits(&view));
    testrun(-1 == serialize_page(mem, page));
    mem = ov_format_close(mem);

    mem = ov_format_from_memory(small, 33, OV_WRITE);
    testrun(-1 == serialize_page(mem, page));
    mem = ov_format_close(mem);

    mem = ov_format_from_memory(small, 29, OV_WRITE);
    testrun(-1 == serialize_page(mem, page));
    mem = ov_format_close(mem);

    mem = ov_format_from_memory(small, 10, OV_WRITE);
    testrun(-1 == serialize_page(mem, page));
    mem = ov_format_close(mem);

    // a page without content is its header
    testrun(ov_format_ogg_i_page_clear(page, true, &params));

    mem = writing_memory();
    testrun(27 == serialize_page(mem, page));

    written = ov_format_get_memory(mem);
    testrun(27 == written.length);
    testrun(page_parse(written.start, written.length, &view));
    testrun((FLAG_BOS | FLAG_CONTINUED) == view.flags);
    testrun(-1 == view.granule);
    testrun(0 == view.num_segments);
    testrun(page_crc_fits(&view));

    mem = ov_format_close(mem);

    free(page);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_ogg_i_flush_page(void) {

    ov_format *mem = writing_memory();
    testrun(0 != mem);

    ov_format_ogg_options options = {
        .chunk_length_ms = 20,
        .samplerate_hz = 48000,
        .stream_serial = 5,
    };

    OggOut *out = ov_format_ogg_i_out_create(mem, &options);
    testrun(0 != out);

    Page *page = &out->page;
    OggParameters *params = &out->parameters;

    ov_buffer abc = {.start = (uint8_t *)"abc", .length = 3};

    testrun(add_segment(mem, page, &abc, false, params));
    testrun(stream_started(out));

    // a page a packet ends on: the position of the stream
    page->packet_ended = true;
    params->granule_position = 1234;

    testrun(ov_format_ogg_i_flush_page(mem, page, true, params));

    testrun(1 == params->sequence_number);
    testrun(!params->stream_start);
    testrun(1234 == params->last_granule_position);
    testrun(1234 == params->granule_position);

    // the next page: empty, continues a packet as it was told
    testrun(page->header.flags.continuation);
    testrun(!page->header.flags.begin_of_stream);
    testrun(1 == page->header.sequence_number);
    testrun(5 == page->header.stream_serial_number);
    testrun(0 == page->header.num_segments);
    testrun(0 == page->bitstream.len_octets);
    testrun(!page->packet_ended);

    // the stream is started although its page is empty again
    testrun(stream_started(out));

    // a page no packet ends on: -1, and the position written last stays
    params->granule_position = 2000;

    testrun(ov_format_ogg_i_flush_page(mem, page, false, params));

    testrun(2 == params->sequence_number);
    testrun(1234 == params->last_granule_position);
    testrun(!page->header.flags.continuation);
    testrun(2 == page->header.sequence_number);

    // a page which cannot be written is lost, its sequence number is used
    testrun(add_segment(mem, page, &abc, false, params));
    page->packet_ended = true;

    testrun(!ov_format_ogg_i_flush_page(0, page, true, params));

    testrun(3 == params->sequence_number);
    testrun(1234 == params->last_granule_position);
    testrun(0 == page->header.num_segments);
    testrun(0 == page->bitstream.len_octets);
    testrun(3 == page->header.sequence_number);
    testrun(page->header.flags.continuation);

    // the last page is written when the stream is freed
    testrun(0 == ov_format_ogg_i_out_free(out));

    page_list *pages = pages_of(ov_format_get_memory(mem));
    testrun(0 != pages);
    testrun(3 == pages->num);

    testrun(FLAG_BOS == pages->page[0].flags);
    testrun(1234 == pages->page[0].granule);
    testrun(5 == pages->page[0].serial);
    testrun(0 == pages->page[0].sequence);
    testrun(table_is(pages->page + 0, 1, (uint8_t[]){3}));
    testrun(0 == memcmp("abc", pages->page[0].content, 3));

    testrun(FLAG_CONTINUED == pages->page[1].flags);
    testrun(-1 == pages->page[1].granule);
    testrun(1 == pages->page[1].sequence);
    testrun(0 == pages->page[1].num_segments);

    testrun((FLAG_CONTINUED | FLAG_EOS) == pages->page[2].flags);
    testrun(-1 == pages->page[2].granule);
    testrun(3 == pages->page[2].sequence);
    testrun(5 == pages->page[2].serial);
    testrun(0 == pages->page[2].num_segments);

    free(pages);
    mem = ov_format_close(mem);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_rotate_page_and_add_segment(void) {

    ov_format *mem = writing_memory();
    testrun(0 != mem);

    ov_format_ogg_options options = {.stream_serial = 9};

    OggOut *out = ov_format_ogg_i_out_create(mem, &options);
    testrun(0 != out);

    Page *page = &out->page;
    OggParameters *params = &out->parameters;

    testrun(!rotate_page(mem, 0, false, params));
    testrun(!rotate_page(mem, page, false, 0));
    testrun(!rotate_page(mem, 0, false, 0));

    // a page which is not full stays
    testrun(rotate_page(mem, page, false, params));
    testrun(rotate_page(0, page, false, params));
    testrun(0 == params->sequence_number);
    testrun(0 == ov_format_get_memory(mem).length);

    // a segment has 255 octets at most
    uint8_t *octets = pattern(256, 1);
    testrun(0 != octets);

    ov_buffer too_long = {.start = octets, .length = 256};
    ov_buffer longest = {.start = octets, .length = 255};

    testrun(!add_segment(mem, page, &too_long, false, params));
    testrun(!add_segment(mem, page, &longest, false, 0));
    testrun(0 == page->header.num_segments);
    testrun(0 == page->bitstream.len_octets);
    testrun(!stream_started(out));

    // all segments a page has, of one octet each
    for (size_t i = 0; i < 255; ++i) {

        ov_buffer one = {.start = octets + i, .length = 1};
        testrun(add_segment(mem, page, &one, 0 != i, params));
        testrun(i + 1 == page->header.num_segments);
        testrun(i + 1 == page->bitstream.len_octets);
    }

    // full, but not written yet
    testrun(0 == ov_format_get_memory(mem).length);
    testrun(0 == params->sequence_number);

    // the segment which does not fit: the page is written, a new one started
    ov_buffer one = {.start = octets + 255, .length = 1};
    testrun(add_segment(mem, page, &one, true, params));

    testrun(1 == params->sequence_number);
    testrun(!params->stream_start);
    testrun(1 == page->header.num_segments);
    testrun(1 == page->header.segment_table[0]);
    testrun(1 == page->bitstream.len_octets);
    testrun(octets[255] == page->bitstream.data[0]);
    testrun(page->header.flags.continuation);
    testrun(!page->header.flags.begin_of_stream);

    ov_buffer written = ov_format_get_memory(mem);
    testrun(27 + 255 + 255 == written.length);

    page_view view = {0};
    testrun(page_parse(written.start, written.length, &view));
    testrun(page_crc_fits(&view));
    testrun(FLAG_BOS == view.flags);
    testrun(-1 == view.granule);
    testrun(255 == view.num_segments);
    testrun(255 == view.content_octets);
    testrun(0 == memcmp(octets, view.content, 255));

    for (size_t i = 0; i < 255; ++i) {
        testrun(1 == view.table[i]);
    }

    // no segment: one without content, which ends a packet
    testrun(add_segment(mem, page, 0, true, params));
    testrun(2 == page->header.num_segments);
    testrun(0 == page->header.segment_table[1]);
    testrun(1 == page->bitstream.len_octets);

    // a segment of the maximum length
    testrun(add_segment(mem, page, &longest, false, params));
    testrun(3 == page->header.num_segments);
    testrun(255 == page->header.segment_table[2]);
    testrun(256 == page->bitstream.len_octets);
    testrun(0 == memcmp(octets, page->bitstream.data + 1, 255));

    testrun(27 + 255 + 255 == ov_format_get_memory(mem).length);

    /* A full page which cannot be written: an error, but there is a new
     * page, and the segment is on it */

    while (255 > page->header.num_segments) {
        testrun(add_segment(0, page, &one, false, params));
    }

    testrun(1 == params->sequence_number);

    testrun(!add_segment(0, page, &longest, false, params));

    testrun(2 == params->sequence_number);
    testrun(1 == page->header.num_segments);
    testrun(255 == page->header.segment_table[0]);
    testrun(255 == page->bitstream.len_octets);
    testrun(!page->header.flags.continuation);

    // the page which is left is written when the stream is freed
    testrun(0 == ov_format_ogg_i_out_free(out));

    written = ov_format_get_memory(mem);
    testrun(27 + 255 + 255 + 27 + 1 + 255 == written.length);

    testrun(page_parse(written.start + 27 + 255 + 255, 27 + 1 + 255, &view));
    testrun(page_crc_fits(&view));
    testrun(FLAG_EOS == view.flags);
    testrun(2 == view.sequence);
    testrun(9 == view.serial);
    testrun(table_is(&view, 1, (uint8_t[]){255}));
    testrun(0 == memcmp(octets, view.content, 255));

    free(octets);
    mem = ov_format_close(mem);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_ogg_i_write_packet(void) {

    ov_format *mem = writing_memory();
    testrun(0 != mem);

    ov_format_ogg_options options = {
        .chunk_length_ms = 20,
        .samplerate_hz = 48000,
        .stream_serial = 1,
    };

    OggOut *out = ov_format_ogg_i_out_create(mem, &options);
    testrun(0 != out);

    ov_buffer packet = {.start = (uint8_t *)"packet", .length = 6};
    ov_buffer empty = {.start = (uint8_t *)"", .length = 0};

    testrun(-1 == ov_format_ogg_i_write_packet(mem, 0, &packet, 1));
    testrun(-1 == ov_format_ogg_i_write_packet(mem, out, 0, 1));
    testrun(-1 == ov_format_ogg_i_write_packet(mem, 0, 0, 1));
    testrun(!stream_started(out));
    testrun(0 == out->parameters.granule_position);

    // the octets of the packet are returned, its samples are counted
    testrun(6 == ov_format_ogg_i_write_packet(mem, out, &packet, 100));

    testrun(stream_started(out));
    testrun(100 == out->parameters.granule_position);
    testrun(100 == out->page.samples);
    testrun(out->page.packet_ended);
    testrun(1 == out->page.header.num_segments);
    testrun(6 == out->page.header.segment_table[0]);
    testrun(0 == memcmp("packet", out->page.bitstream.data, 6));

    // a packet without samples
    testrun(6 == ov_format_ogg_i_write_packet(mem, out, &packet, 0));
    testrun(100 == out->parameters.granule_position);
    testrun(2 == out->page.header.num_segments);

    // a packet without content: a segment without content, 0 octets
    testrun(0 == ov_format_ogg_i_write_packet(mem, out, &empty, 20));
    testrun(120 == out->parameters.granule_position);
    testrun(3 == out->page.header.num_segments);
    testrun(0 == out->page.header.segment_table[2]);
    testrun(12 == out->page.bitstream.len_octets);

    // not written yet: neither full nor 1 s of audio
    testrun(0 == ov_format_get_memory(mem).length);

    /* The position has 63 bits. The largest one is fine, one sample more
     * is refused and nothing of the packet is written. */

    out->parameters.granule_position = INT64_MAX - 5;

    testrun(-1 == ov_format_ogg_i_write_packet(mem, out, &packet, 6));
    testrun(-1 == ov_format_ogg_i_write_packet(mem, out, &packet, UINT64_MAX));
    testrun(-1 == ov_format_ogg_i_write_packet(mem, out, &packet,
                                               (uint64_t)INT64_MAX + 1));
    testrun(INT64_MAX - 5 == out->parameters.granule_position);
    testrun(3 == out->page.header.num_segments);

    testrun(6 == ov_format_ogg_i_write_packet(mem, out, &packet, 5));
    testrun(INT64_MAX == out->parameters.granule_position);
    testrun(4 == out->page.header.num_segments);

    testrun(-1 == ov_format_ogg_i_write_packet(mem, out, &packet, 1));
    testrun(4 == out->page.header.num_segments);

    testrun(6 == ov_format_ogg_i_write_packet(mem, out, &packet, 0));
    testrun(INT64_MAX == out->parameters.granule_position);
    testrun(5 == out->page.header.num_segments);

    // the page holds 125 samples only: still not written
    testrun(125 == out->page.samples);
    testrun(0 == out->parameters.sequence_number);
    testrun(-1 == out->parameters.last_granule_position);
    testrun(0 == ov_format_get_memory(mem).length);

    testrun(0 == ov_format_ogg_i_out_free(out));

    page_list *pages = pages_of(ov_format_get_memory(mem));
    testrun(0 != pages);
    testrun(1 == pages->num);

    testrun((FLAG_BOS | FLAG_EOS) == pages->page[0].flags);
    testrun(INT64_MAX == pages->page[0].granule);
    testrun(table_is(pages->page + 0, 5, (uint8_t[]){6, 6, 0, 6, 6}));
    testrun(0 ==
            memcmp("packetpacketpacketpacket", pages->page[0].content, 24));

    free(pages);
    mem = ov_format_close(mem);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_ogg_i_impl_write_chunk(void) {

    ov_format *mem = writing_memory();
    testrun(0 != mem);

    ov_format_ogg_options options = {
        .chunk_length_ms = 10,
        .samplerate_hz = 16000,
        .stream_serial = 1,
    };

    OggOut *out = ov_format_ogg_i_out_create(mem, &options);
    testrun(0 != out);
    testrun(160 == out->parameters.samples_per_chunk);

    ov_buffer chunk = {.start = (uint8_t *)"chunk", .length = 5};

    // data which is not of a stream which is written
    uint32_t reading = OGG_IN_MAGIC_BYTES;
    uint32_t none = 0;

    testrun(-1 == ov_format_ogg_i_impl_write_chunk(mem, &chunk, 0));
    testrun(-1 == ov_format_ogg_i_impl_write_chunk(mem, &chunk, &reading));
    testrun(-1 == ov_format_ogg_i_impl_write_chunk(mem, &chunk, &none));
    testrun(-1 == ov_format_ogg_i_impl_write_chunk(mem, 0, out));
    testrun(!stream_started(out));

    // each chunk counts the samples of the options
    testrun(5 == ov_format_ogg_i_impl_write_chunk(mem, &chunk, out));
    testrun(160 == out->parameters.granule_position);

    testrun(5 == ov_format_ogg_i_impl_write_chunk(mem, &chunk, out));
    testrun(320 == out->parameters.granule_position);
    testrun(2 == out->page.header.num_segments);

    testrun(0 == ov_format_ogg_i_out_free(out));

    page_list *pages = pages_of(ov_format_get_memory(mem));
    testrun(0 != pages);
    testrun(1 == pages->num);
    testrun((FLAG_BOS | FLAG_EOS) == pages->page[0].flags);
    testrun(320 == pages->page[0].granule);
    testrun(table_is(pages->page + 0, 2, (uint8_t[]){5, 5}));

    free(pages);
    mem = ov_format_close(mem);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_ogg_i_finish_stream(void) {

    testrun(!ov_format_ogg_i_finish_stream(0));

    ov_format *mem = writing_memory();
    testrun(0 != mem);

    ov_format_ogg_options options = {
        .chunk_length_ms = 20,
        .samplerate_hz = 48000,
        .stream_serial = 21,
    };

    OggOut *out = ov_format_ogg_i_out_create(mem, &options);
    testrun(0 != out);

    ov_buffer packet = {.start = (uint8_t *)"packet", .length = 6};

    testrun(6 == ov_format_ogg_i_write_packet(mem, out, &packet, 960));
    testrun(
        ov_format_ogg_i_flush_page(mem, &out->page, false, &out->parameters));
    testrun(6 == ov_format_ogg_i_write_packet(mem, out, &packet, 960));

    testrun(ov_format_ogg_i_finish_stream(out));

    // ready for the next stream: its first page, counted from 0
    testrun(out->parameters.stream_start);
    testrun(0 == out->parameters.sequence_number);
    testrun(0 == out->parameters.granule_position);
    testrun(-1 == out->parameters.last_granule_position);
    testrun(21 == out->parameters.stream_serial_number);
    testrun(960 == out->parameters.samples_per_chunk);

    testrun(out->page.header.flags.begin_of_stream);
    testrun(!out->page.header.flags.end_of_stream);
    testrun(0 == out->page.header.sequence_number);
    testrun(0 == out->page.header.num_segments);
    testrun(!stream_started(out));

    // the next stream
    out->parameters.stream_serial_number = 22;
    testrun(ov_format_ogg_i_page_clear(&out->page, false, &out->parameters));

    testrun(6 == ov_format_ogg_i_write_packet(mem, out, &packet, 480));
    testrun(ov_format_ogg_i_finish_stream(out));

    // a stream without content: finished with a page which is first and last
    testrun(ov_format_ogg_i_finish_stream(out));

    // nothing left to write
    testrun(0 == ov_format_ogg_i_out_free(out));

    page_list *pages = pages_of(ov_format_get_memory(mem));
    testrun(0 != pages);
    testrun(4 == pages->num);

    testrun(FLAG_BOS == pages->page[0].flags);
    testrun(21 == pages->page[0].serial);
    testrun(0 == pages->page[0].sequence);
    testrun(960 == pages->page[0].granule);

    testrun(FLAG_EOS == pages->page[1].flags);
    testrun(21 == pages->page[1].serial);
    testrun(1 == pages->page[1].sequence);
    testrun(1920 == pages->page[1].granule);

    testrun((FLAG_BOS | FLAG_EOS) == pages->page[2].flags);
    testrun(22 == pages->page[2].serial);
    testrun(0 == pages->page[2].sequence);
    testrun(480 == pages->page[2].granule);
    testrun(table_is(pages->page + 2, 1, (uint8_t[]){6}));

    testrun((FLAG_BOS | FLAG_EOS) == pages->page[3].flags);
    testrun(22 == pages->page[3].serial);
    testrun(0 == pages->page[3].sequence);
    testrun(-1 == pages->page[3].granule);
    testrun(0 == pages->page[3].num_segments);

    free(pages);
    mem = ov_format_close(mem);

    /* The last page cannot be written: an error, but the stream is reset
     * and freed */

    uint8_t small[20] = {0};
    mem = ov_format_from_memory(small, sizeof(small), OV_WRITE);
    testrun(0 != mem);

    out = ov_format_ogg_i_out_create(mem, &options);
    testrun(0 != out);

    testrun(6 == ov_format_ogg_i_write_packet(mem, out, &packet, 960));
    testrun(!ov_format_ogg_i_finish_stream(out));

    testrun(out->parameters.stream_start);
    testrun(0 == out->parameters.granule_position);
    testrun(0 == out->page.header.num_segments);
    testrun(!stream_started(out));

    testrun(6 == ov_format_ogg_i_write_packet(mem, out, &packet, 960));
    testrun(0 == ov_format_ogg_i_out_free(out));

    mem = ov_format_close(mem);

    // no lower layer at all
    out = ov_format_ogg_i_out_create(0, &options);
    testrun(0 != out);
    testrun(6 == ov_format_ogg_i_write_packet(0, out, &packet, 960));
    testrun(!ov_format_ogg_i_finish_stream(out));
    testrun(0 == ov_format_ogg_i_out_free(out));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_lacing(void) {

    /* A packet is segments of 255 octets and a last one which is shorter,
     * without content for a packet of n * 255 octets */

    size_t const lengths[] = {0, 1, 254, 255, 256, 509, 510, 511, 765};

    uint8_t const expected_table[] = {
        0,             // 0
        1,             // 1
        254,           // 254
        255, 0,        // 255
        255, 1,        // 256
        255, 254,      // 509
        255, 255, 0,   // 510
        255, 255, 1,   // 511
        255, 255, 255, // 765
        0,
    };

    size_t const num = sizeof(lengths) / sizeof(lengths[0]);

    uint8_t *octets = pattern(4096, 3);
    testrun(0 != octets);

    ov_format *mem = 0;
    ov_format *ogg = ogg_to_memory(&mem, 0x0102);
    testrun(0 != ogg);

    size_t total = 0;

    for (size_t i = 0; i < num; ++i) {

        // the octets written are those of the packet, not of its segments
        testrun((ssize_t)lengths[i] ==
                write_octets(ogg, octets + total, lengths[i]));

        total += lengths[i];
    }

    testrun(total <= 4096);

    // one page, written when the format is closed
    testrun(0 == ov_format_get_memory(mem).length);

    ogg = ov_format_close_non_recursive(ogg);
    testrun(0 == ogg);

    ov_buffer written = ov_format_get_memory(mem);

    page_list *pages = pages_of(written);
    testrun(0 != pages);
    testrun(1 == pages->num);

    page_view const *page = pages->page;

    testrun((FLAG_BOS | FLAG_EOS) == page->flags);
    testrun(0x0102 == page->serial);
    testrun(0 == page->sequence);
    testrun(table_is(page, sizeof(expected_table), expected_table));

    // the content is the packets, one behind the other
    testrun(total == page->content_octets);
    testrun(0 == memcmp(octets, page->content, total));

    // without a sample rate the position does not move
    testrun(0 == page->granule);

    free(pages);

    /* Read back: each packet as it was written. The one without content
     * is "no more data" for whoever reads and skipped. */

    ogg = ogg_reading(written);
    testrun(0 != ogg);

    size_t offset = 0;

    for (size_t i = 0; i < num; ++i) {

        if (0 != lengths[i]) {
            testrun(packet_read_is(ogg, octets + offset, lengths[i]));
        }

        offset += lengths[i];
    }

    testrun(no_packet_left(ogg));

    ogg = ov_format_close(ogg);
    mem = ov_format_close(mem);

    free(octets);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A packet of `length` octets and a packet "next" behind it.
 * @return 1 if the pages are as expected and both are read back */
static int check_packet_across_pages(size_t length, size_t expected_pages) {

    uint8_t *octets = pattern(length, 7);
    testrun(0 != octets);

    ov_format *mem = 0;
    ov_format *ogg = ogg_to_memory(&mem, 77);
    testrun(0 != ogg);

    ov_buffer packet = {.start = octets, .length = length};
    ov_buffer next = {.start = (uint8_t *)"next", .length = 4};

    testrun((ssize_t)length == ov_format_ogg_write_packet(ogg, &packet, 1000));
    testrun(4 == ov_format_ogg_write_packet(ogg, &next, 10));

    ogg = ov_format_close_non_recursive(ogg);

    ov_buffer written = ov_format_get_memory(mem);

    page_list *pages = pages_of(written);
    testrun(0 != pages);
    testrun(expected_pages == pages->num);

    size_t segments = length / 255 + 1;
    size_t content = 0;

    for (size_t i = 0; i < pages->num; ++i) {

        page_view const *page = pages->page + i;

        bool first = (0 == i);
        bool last = (i + 1 == pages->num);

        testrun(77 == page->serial);
        testrun(i == page->sequence);

        // the segments of the packet which are on this page
        size_t on_page = (segments > 255) ? 255 : segments;

        // "next" is on the last page, behind what is left of the packet
        testrun(on_page + (last ? 1 : 0) == page->num_segments);

        for (size_t s = 0; s < on_page; ++s) {

            bool last_segment = last && (s + 1 == on_page);
            testrun((last_segment ? length % 255 : 255) == page->table[s]);
        }

        size_t packet_octets = page->content_octets - (last ? 4 : 0);

        testrun(0 == memcmp(octets + content, page->content, packet_octets));

        content += packet_octets;
        segments -= on_page;

        /* All but the first page start within the packet. The page the
         * packet ends on has the position behind it, the pages before have
         * none. */

        uint8_t flags =
            (first ? FLAG_BOS : FLAG_CONTINUED) | (last ? FLAG_EOS : 0);

        testrun(flags == page->flags);
        testrun((last ? 1010 : -1) == page->granule);

        if (last) {
            testrun(4 == page->table[page->num_segments - 1]);
            testrun(0 == memcmp("next", page->content + packet_octets, 4));
        }
    }

    testrun(0 == segments);
    testrun(length == content);

    free(pages);

    ogg = ogg_reading(written);
    testrun(0 != ogg);

    testrun(packet_read_is(ogg, octets, length));
    testrun(packet_read_is(ogg, (uint8_t const *)"next", 4));
    testrun(no_packet_left(ogg));

    ogg = ov_format_close(ogg);
    mem = ov_format_close(mem);

    free(octets);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_packets_across_pages(void) {

    size_t const page = 255 * 255;

    // packets which do not need a page of their own
    testrun(0 < check_packet_across_pages(1, 1));
    testrun(0 < check_packet_across_pages(255, 1));
    testrun(0 < check_packet_across_pages(page - 256, 1));

    // 255 full segments: the segment which ends the packet is behind
    testrun(0 < check_packet_across_pages(page, 2));
    testrun(0 < check_packet_across_pages(page + 1, 2));
    testrun(0 < check_packet_across_pages(page + 254, 2));
    testrun(0 < check_packet_across_pages(page + 255, 2));

    // the second page full with the packet and "next", and one page more
    testrun(0 < check_packet_across_pages(2 * page - 256, 2));
    testrun(0 < check_packet_across_pages(2 * page, 3));
    testrun(0 < check_packet_across_pages(2 * page + 1, 3));

    /* A packet which fills its page with its last segment, and a packet
     * behind it */

    uint8_t *octets = pattern(page - 1, 11);
    testrun(0 != octets);

    ov_format *mem = 0;
    ov_format *ogg = ogg_to_memory(&mem, 78);
    testrun(0 != ogg);

    ov_buffer packet = {.start = octets, .length = page - 1};
    ov_buffer next = {.start = (uint8_t *)"next", .length = 4};

    testrun((ssize_t)(page - 1) == ov_format_ogg_write_packet(ogg, &packet, 5));

    // the page is full, but written with the next segment only
    testrun(0 == ov_format_get_memory(mem).length);

    testrun(4 == ov_format_ogg_write_packet(ogg, &next, 7));
    testrun(27 + 255 + page - 1 == ov_format_get_memory(mem).length);

    ogg = ov_format_close_non_recursive(ogg);

    ov_buffer written = ov_format_get_memory(mem);

    page_list *pages = pages_of(written);
    testrun(0 != pages);
    testrun(2 == pages->num);

    testrun(FLAG_BOS == pages->page[0].flags);
    testrun(255 == pages->page[0].num_segments);
    testrun(255 == pages->page[0].table[253]);
    testrun(254 == pages->page[0].table[254]);
    testrun(5 == pages->page[0].granule);
    testrun(0 == memcmp(octets, pages->page[0].content, page - 1));

    // a page which starts with a packet does not continue one
    testrun(FLAG_EOS == pages->page[1].flags);
    testrun(1 == pages->page[1].sequence);
    testrun(12 == pages->page[1].granule);
    testrun(table_is(pages->page + 1, 1, (uint8_t[]){4}));

    free(pages);

    ogg = ogg_reading(written);
    testrun(0 != ogg);
    testrun(packet_read_is(ogg, octets, page - 1));
    testrun(packet_read_is(ogg, (uint8_t const *)"next", 4));
    testrun(no_packet_left(ogg));
    ogg = ov_format_close(ogg);

    mem = ov_format_close(mem);
    free(octets);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_lower_layer_full(void) {

    /* A page for each packet (20 ms of audio each), of 27 + 1 + 10 octets:
     * the memory has room for two of them and 24 octets */

    uint8_t small[100] = {0};

    ov_format_ogg_options options = {
        .chunk_length_ms = 20,
        .samplerate_hz = 48000,
        .stream_serial = 4,
        .page_duration_ms = 20,
    };

    ov_format *mem = ov_format_from_memory(small, sizeof(small), OV_WRITE);
    ov_format *ogg = ov_format_as(mem, "ogg", &options, 0);
    testrun(0 != ogg);

    OggOut *out = as_ogg_out(ov_format_get_custom_data(ogg));
    testrun(0 != out);

    uint8_t const *packet = (uint8_t const *)"0123456789";

    testrun(10 == write_octets(ogg, packet, 10));
    testrun(38 == ov_format_get_memory(mem).length);

    testrun(10 == write_octets(ogg, packet, 10));
    testrun(76 == ov_format_get_memory(mem).length);

    // the page is written in part: an error, not "10 octets written"
    testrun(-1 == write_octets(ogg, packet, 10));
    testrun(100 == ov_format_get_memory(mem).length);

    // nothing of the next one is written
    testrun(-1 == write_octets(ogg, packet, 10));
    testrun(-1 == ov_format_ogg_write_packet(
                      ogg,
                      &(ov_buffer){.start = (uint8_t *)packet, .length = 10},
                      960));
    testrun(!ov_format_ogg_new_page(ogg, -1));
    testrun(100 == ov_format_get_memory(mem).length);

    /* The failure stays: the writes behind it do not try another page
     * (each of them would use a sequence number) */
    testrun(out->failed);
    testrun(3 == out->parameters.sequence_number);
    testrun(0 == out->page.header.num_segments);

    // the last page cannot be written either: closed all the same
    ogg = ov_format_close_non_recursive(ogg);
    testrun(0 == ogg);

    // what was written before is two pages as they should be
    page_view view = {0};

    testrun(page_parse(small, 100, &view));
    testrun(page_crc_fits(&view));
    testrun(FLAG_BOS == view.flags);
    testrun(960 == view.granule);
    testrun(0 == view.sequence);
    testrun(38 == view.octets);

    testrun(page_parse(small + 38, 62, &view));
    testrun(page_crc_fits(&view));
    testrun(0 == view.flags);
    testrun(1920 == view.granule);
    testrun(1 == view.sequence);
    testrun(table_is(&view, 1, (uint8_t[]){10}));

    // ... and are read back, the page cut off behind them is not
    ov_buffer written = ov_format_get_memory(mem);
    testrun(small == written.start);
    testrun(100 == written.length);

    ogg = ogg_reading(written);
    testrun(0 != ogg);
    testrun(packet_read_is(ogg, packet, 10));
    testrun(packet_read_is(ogg, packet, 10));
    testrun(no_packet_left(ogg));
    ogg = ov_format_close(ogg);

    mem = ov_format_close(mem);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_round_trip(void) {

    /* Packets of many lengths, some without content and some larger than a
     * page, in pages of 100 ms: each page is checked, and all is read
     * back */

    enum { NUM_PACKETS = 300 };

    size_t length[NUM_PACKETS] = {0};
    uint8_t *content[NUM_PACKETS] = {0};

    uint32_t state = 0x2545f491;
    size_t num_empty = 0;

    for (size_t i = 0; i < NUM_PACKETS; ++i) {

        state = state * 1664525 + 1013904223;

        switch ((state >> 24) % 16) {

        case 0:
            length[i] = 0;
            break;

        case 1:
            length[i] = 255 * (1 + ((state >> 8) % 3));
            break;

        case 2:
            length[i] = 60000 + ((state >> 8) % 80000);
            break;

        default:
            length[i] = 1 + ((state >> 8) % 700);
            break;
        }

        if (0 == length[i]) {
            ++num_empty;
        }

        content[i] = pattern(length[i], (uint8_t)i);
        testrun(0 != content[i]);
    }

    testrun(0 < num_empty);
    testrun(NUM_PACKETS > num_empty);

    ov_format_ogg_options options = {
        .chunk_length_ms = 20,
        .samplerate_hz = 48000,
        .stream_serial = 0xfedcba98,
        .page_duration_ms = 100,
    };

    ov_format *mem = writing_memory();
    ov_format *ogg = ov_format_as(mem, "ogg", &options, 0);
    testrun(0 != ogg);

    for (size_t i = 0; i < NUM_PACKETS; ++i) {

        testrun((ssize_t)length[i] == write_octets(ogg, content[i], length[i]));
    }

    ogg = ov_format_close_non_recursive(ogg);
    testrun(0 == ogg);

    ov_buffer written = ov_format_get_memory(mem);

    // pages from the first to the last octet, each with a checksum which fits
    page_list *pages = pages_of(written);
    testrun(0 != pages);
    testrun(NUM_PACKETS / 5 <= pages->num);

    int64_t granule = 0;
    size_t packets_ended = 0;

    for (size_t i = 0; i < pages->num; ++i) {

        page_view const *page = pages->page + i;

        testrun(0xfedcba98 == page->serial);
        testrun(i == page->sequence);

        testrun((0 == i) == (0 != (FLAG_BOS & page->flags)));
        testrun((i + 1 == pages->num) == (0 != (FLAG_EOS & page->flags)));

        size_t ended_on_page = 0;

        for (size_t s = 0; s < page->num_segments; ++s) {
            ended_on_page += (255 > page->table[s]) ? 1 : 0;
        }

        // a page continues a packet if the page before ended within one
        if (0 < i) {

            page_view const *before = page - 1;

            bool open = (0 < before->num_segments) &&
                        (255 == before->table[before->num_segments - 1]);

            testrun(open == (0 != (FLAG_CONTINUED & page->flags)));
        }

        // 960 samples for each packet which ends on the page or before
        packets_ended += ended_on_page;

        if (0 == ended_on_page) {
            testrun(-1 == page->granule);
        } else {
            testrun((int64_t)(960 * packets_ended) == page->granule);
            testrun(granule < page->granule);
            granule = page->granule;
        }

        // 100 ms are 5 packets: no page has more of them
        testrun(5 >= ended_on_page);
    }

    testrun(NUM_PACKETS == packets_ended);
    testrun(960 * NUM_PACKETS == granule);

    free(pages);

    ogg = ogg_reading(written);
    testrun(0 != ogg);

    for (size_t i = 0; i < NUM_PACKETS; ++i) {

        if (0 != length[i]) {
            testrun(packet_read_is(ogg, content[i], length[i]));
        }
    }

    testrun(no_packet_left(ogg));

    ogg = ov_format_close(ogg);
    mem = ov_format_close(mem);

    for (size_t i = 0; i < NUM_PACKETS; ++i) {
        free(content[i]);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int tear_down(void) {

    ov_format_registry_clear(0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_format_ogg_encode", set_up, test_ov_format_ogg_i_page_clear,
            test_ov_format_ogg_i_out_create, test_encode_helpers,
            test_serialize_page_header, test_write_to_format,
            test_serialize_page, test_ov_format_ogg_i_flush_page,
            test_rotate_page_and_add_segment, test_ov_format_ogg_i_write_packet,
            test_ov_format_ogg_i_impl_write_chunk,
            test_ov_format_ogg_i_finish_stream, test_lacing,
            test_packets_across_pages, test_lower_layer_full, test_round_trip,
            tear_down);

/*----------------------------------------------------------------------------*/
