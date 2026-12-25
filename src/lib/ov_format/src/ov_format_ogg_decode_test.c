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
        @file           ov_format_ogg_decode_test.c

        Unit tests for the OGG decoder (ov_format_ogg_decode.c): its helpers
        one by one, and streams of pages which are built by the test itself
        octet by octet - pages which are damaged, cut off, out of sequence,
        too large, and lower layers which return less or more than they were
        asked for.

        Streams which are written by the encoder and damaged page by page
        (pages lost, the rest of a packet first, garbage between pages) are
        tested in ov_format_ogg_test.c.

        ------------------------------------------------------------------------
*/
#include "ov_format_ogg_decode.c"

#include <ov_test/ov_test.h>
#include <sys/stat.h>
#include <unistd.h>

/*****************************************************************************
                          Streams built octet by octet
 ****************************************************************************/

#define FLAG_CONTINUED 0x01
#define FLAG_BOS 0x02
#define FLAG_EOS 0x04

#define FULL_PAGE_CONTENT ((size_t)255 * 255)

typedef struct {
    uint8_t *data;
    size_t length;
    size_t capacity;
} stream;

/*----------------------------------------------------------------------------*/

static void stream_add(stream *s, void const *octets, size_t length) {

    if (s->length + length > s->capacity) {

        s->capacity = 2 * (s->length + length) + 64;
        s->data = realloc(s->data, s->capacity);
        TEST_ASSERT(0 != s->data);
    }

    if (0 < length) {
        memcpy(s->data + s->length, octets, length);
    }

    s->length += length;
}

/*----------------------------------------------------------------------------*/

static void stream_free(stream *s) {

    free(s->data);
    *s = (stream){0};
}

/*----------------------------------------------------------------------------*/

static void put_32(uint8_t *out, uint32_t value) {

    for (size_t i = 0; i < 4; ++i) {
        out[i] = (uint8_t)(value >> (8 * i));
    }
}

/*----------------------------------------------------------------------------*/

static void put_64(uint8_t *out, uint64_t value) {

    for (size_t i = 0; i < 8; ++i) {
        out[i] = (uint8_t)(value >> (8 * i));
    }
}

/*----------------------------------------------------------------------------*/

/* Writes the checksum of the page at `page` into it */
static void page_set_crc(uint8_t *page, size_t octets) {

    memset(page + 22, 0, 4);
    put_32(page + 22, ov_crc32_ogg(0, page, octets));
}

/*----------------------------------------------------------------------------*/

/**
 * A page as it is in a file, with a checksum which fits.
 * @param content as many octets as the segment table lists
 * @return the offset of the page in the stream
 */
static size_t stream_add_page(stream *s, uint8_t version, uint8_t flags,
                              int64_t granule, uint32_t serial,
                              uint32_t sequence, size_t num_segments,
                              uint8_t const *table, uint8_t const *content) {

    TEST_ASSERT(255 >= num_segments);

    uint8_t header[27 + 255] = {'O', 'g', 'g', 'S', version, flags};

    put_64(header + 6, (uint64_t)granule);
    put_32(header + 14, serial);
    put_32(header + 18, sequence);
    header[26] = (uint8_t)num_segments;

    size_t content_octets = 0;

    for (size_t i = 0; i < num_segments; ++i) {
        header[27 + i] = table[i];
        content_octets += table[i];
    }

    size_t offset = s->length;

    stream_add(s, header, 27 + num_segments);
    stream_add(s, content, content_octets);

    page_set_crc(s->data + offset, s->length - offset);

    return offset;
}

/*----------------------------------------------------------------------------*/

/**
 * A page with packets which are complete, each one a string of less than
 * 255 octets. `packets` ends with 0.
 */
static size_t stream_add_packets(stream *s, uint8_t flags, uint32_t serial,
                                 uint32_t sequence, char const **packets) {

    uint8_t table[255] = {0};
    uint8_t content[4096] = {0};

    size_t num = 0;
    size_t octets = 0;

    for (; 0 != packets[num]; ++num) {

        size_t length = strlen(packets[num]);

        TEST_ASSERT(255 > length);
        TEST_ASSERT(255 > num);
        TEST_ASSERT(sizeof(content) >= octets + length);

        table[num] = (uint8_t)length;
        memcpy(content + octets, packets[num], length);
        octets += length;
    }

    return stream_add_page(s, 0, flags, -1, serial, sequence, num, table,
                           content);
}

/*----------------------------------------------------------------------------*/

static uint8_t *pattern(size_t octets, uint8_t seed) {

    uint8_t *data = malloc(octets + 1);
    TEST_ASSERT(0 != data);

    for (size_t i = 0; i < octets; ++i) {
        // letters only: no capture pattern by chance
        data[i] = (uint8_t)('a' + ((i * 7 + (i >> 8) + seed) % 13));
    }

    return data;
}

/*****************************************************************************
                                  Reading them
 ****************************************************************************/

static ov_format *ogg_on(ov_format *lower, ov_format_ogg_options *options) {

    ov_format *ogg = ov_format_as(lower, "ogg", options, 0);

    if (0 == ogg) {
        ov_format_close(lower);
    }

    return ogg;
}

/*----------------------------------------------------------------------------*/

static ov_format *ogg_reading(uint8_t *data, size_t octets,
                              ov_format_ogg_options *options) {

    return ogg_on(ov_format_from_memory(data, octets, OV_READ), options);
}

/*----------------------------------------------------------------------------*/

static bool packet_octets_are(ov_format *ogg, uint8_t const *expected,
                              size_t length) {

    ov_buffer packet = ov_format_payload_read_chunk_nocopy(ogg, 0);

    return (0 != packet.start) && (length == packet.length) &&
           (0 == memcmp(expected, packet.start, length));
}

/*----------------------------------------------------------------------------*/

static bool packet_is(ov_format *ogg, char const *expected) {

    return packet_octets_are(ogg, (uint8_t const *)expected, strlen(expected));
}

/*----------------------------------------------------------------------------*/

static bool no_packet(ov_format *ogg) {

    ov_buffer packet = ov_format_payload_read_chunk_nocopy(ogg, 0);
    return (0 == packet.start) && (0 == packet.length);
}

/*----------------------------------------------------------------------------*/

/* Whether the packets read from the stream are these, and no more.
 * `expected` ends with 0. */
static bool stream_reads(uint8_t *data, size_t octets,
                         ov_format_ogg_options *options,
                         char const **expected) {

    ov_format *ogg = ogg_reading(data, octets, options);

    if (0 == ogg) {
        return false;
    }

    bool ok = true;

    for (size_t i = 0; ok && (0 != expected[i]); ++i) {
        ok = packet_is(ogg, expected[i]);
    }

    ok = ok && no_packet(ogg) && no_packet(ogg);

    ov_format_close(ogg);

    return ok;
}

/*****************************************************************************
                    Lower layers which read as they like
 ****************************************************************************/

static size_t dribble_step = 0;

/* 1 to 7 octets, whatever was requested */
static ov_buffer dribble_next_chunk(ov_format *f, size_t requested,
                                    void *data) {

    UNUSED(data);

    size_t octets = 1 + (dribble_step++ % 7);

    if ((0 != requested) && (requested < octets)) {
        octets = requested;
    }

    return ov_format_payload_read_chunk_nocopy(f, octets);
}

/*----------------------------------------------------------------------------*/

/* All there is, whatever was requested */
static ov_buffer greedy_next_chunk(ov_format *f, size_t requested, void *data) {

    UNUSED(data);
    UNUSED(requested);

    return ov_format_payload_read_chunk_nocopy(f, 0);
}

/*----------------------------------------------------------------------------*/

static ov_format *wrapped_memory(uint8_t *data, size_t octets,
                                 ov_buffer (*next_chunk)(ov_format *, size_t,
                                                         void *)) {

    ov_format_handler handler = {.next_chunk = next_chunk};

    ov_format *mem = ov_format_from_memory(data, octets, OV_READ);
    ov_format *wrapped = ov_format_wrap(mem, "wrapped", &handler, 0);

    if (0 == wrapped) {
        ov_format_close(mem);
    }

    return wrapped;
}

/*****************************************************************************
                           Tests of the helpers
 ****************************************************************************/

static int set_up(void) {

    testrun(ov_format_ogg_install(0));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_ogg_i_in_create(void) {

    // without options: the first stream, whatever its serial number
    OggIn *in = ov_format_ogg_i_in_create(0);
    testrun(0 != in);

    testrun(OGG_IN_MAGIC_BYTES == in->magic_bytes);
    testrun(in == as_ogg_in(in));
    testrun(0 == as_ogg_out(in));

    testrun(!in->primary_stream.has_been_set);
    testrun(!in->primary_stream.start_found);
    testrun(!in->primary_stream.sequence_known);
    testrun(0 == in->chunk);
    testrun(0 == in->pending.data);
    testrun(0 == pending_octets(in));
    testrun(0 == in->page.bitstream.len_octets);

    testrun(0 == ov_format_ogg_i_in_free(in));

    // options without a serial number: the first stream as well
    ov_format_ogg_options options = {
        .chunk_length_ms = 20,
        .samplerate_hz = 48000,
        .page_duration_ms = 100,
    };

    in = ov_format_ogg_i_in_create(&options);
    testrun(0 != in);
    testrun(!in->primary_stream.has_been_set);
    testrun(0 == ov_format_ogg_i_in_free(in));

    // a serial number selects its stream
    options.stream_serial = 0xcafe;

    in = ov_format_ogg_i_in_create(&options);
    testrun(0 != in);
    testrun(in->primary_stream.has_been_set);
    testrun(0xcafe == in->primary_stream.serial_number);
    testrun(!in->primary_stream.start_found);
    testrun(0 == ov_format_ogg_i_in_free(in));

    // serial number 0 is selected with the flag
    options.stream_serial = 0;
    options.select_stream = true;

    in = ov_format_ogg_i_in_create(&options);
    testrun(0 != in);
    testrun(in->primary_stream.has_been_set);
    testrun(0 == in->primary_stream.serial_number);
    testrun(0 == ov_format_ogg_i_in_free(in));

    options.stream_serial = UINT32_MAX;

    in = ov_format_ogg_i_in_create(&options);
    testrun(0 != in);
    testrun(in->primary_stream.has_been_set);
    testrun(UINT32_MAX == in->primary_stream.serial_number);

    // freed with a chunk and pending octets of its own
    in->chunk = ov_buffer_create(16);
    testrun(pending_append(in, (uint8_t const *)"pending", 7));
    testrun(0 == ov_format_ogg_i_in_free(in));

    testrun(0 == ov_format_ogg_i_in_free(0));

    // what is none
    uint32_t out_magic = OGG_OUT_MAGIC_BYTES;
    testrun(0 == as_ogg_in(0));
    testrun(0 == as_ogg_in(&out_magic));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool pending_is(OggIn const *in, char const *expected) {

    size_t octets = pending_octets(in);

    return (strlen(expected) == octets) &&
           ((0 == octets) ||
            (0 ==
             memcmp(expected, in->pending.data + in->pending.start, octets)));
}

/*----------------------------------------------------------------------------*/

static int test_pending(void) {

    OggIn *in = ov_format_ogg_i_in_create(0);
    testrun(0 != in);

    uint8_t const *abc = (uint8_t const *)"abc";

    // nothing appended to nothing
    testrun(pending_append(in, abc, 0));
    testrun(pending_prepend(in, abc, 0));
    testrun(pending_is(in, ""));
    testrun(0 == in->pending.data);

    testrun(pending_append(in, abc, 3));
    testrun(pending_is(in, "abc"));

    testrun(pending_append(in, abc, 0));
    testrun(pending_prepend(in, abc, 0));
    testrun(pending_is(in, "abc"));

    // dropped from the front
    pending_drop(in, 0);
    testrun(pending_is(in, "abc"));

    pending_drop(in, 1);
    testrun(pending_is(in, "bc"));
    testrun(1 == in->pending.start);

    // appended behind what is left: more than there is room for
    testrun(pending_append(in, (uint8_t const *)"de", 2));
    testrun(pending_is(in, "bcde"));
    testrun(0 == in->pending.start);
    testrun(4 <= in->pending.capacity);

    // ... and with room, once what was dropped is moved out of the way
    pending_drop(in, 2);
    testrun(pending_is(in, "de"));

    size_t capacity = in->pending.capacity;

    testrun(pending_append(in, (uint8_t const *)"f", 1));
    testrun(pending_is(in, "def"));
    testrun(0 == in->pending.start);
    testrun(capacity == in->pending.capacity);

    // in front of what is pending
    testrun(pending_prepend(in, (uint8_t const *)"XY", 2));
    testrun(pending_is(in, "XYdef"));

    pending_drop(in, 3);
    testrun(pending_is(in, "ef"));

    testrun(pending_prepend(in, (uint8_t const *)"123", 3));
    testrun(pending_is(in, "123ef"));
    testrun(0 == in->pending.start);

    // all dropped: empty, to be used again
    pending_drop(in, 5);
    testrun(pending_is(in, ""));
    testrun(0 == in->pending.start);
    testrun(0 == in->pending.end);

    testrun(pending_prepend(in, (uint8_t const *)"Q", 1));
    testrun(pending_is(in, "Q"));

    testrun(pending_append(in, (uint8_t const *)"RS", 2));
    testrun(pending_is(in, "QRS"));

    // more than a few octets
    uint8_t *large = pattern(100000, 1);

    testrun(pending_append(in, large, 100000));
    testrun(100003 == pending_octets(in));
    testrun(0 == memcmp("QRS", in->pending.data + in->pending.start, 3));
    testrun(0 ==
            memcmp(large, in->pending.data + in->pending.start + 3, 100000));

    pending_drop(in, 3);
    testrun(100000 == pending_octets(in));
    testrun(0 == memcmp(large, in->pending.data + in->pending.start, 100000));

    free(large);

    testrun(0 == ov_format_ogg_i_in_free(in));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_decode_base_header(void) {

    Page *page = calloc(1, sizeof(Page));
    testrun(0 != page);

    uint8_t const header[27] = {
        'O',  'g',  'g',  'S',  // capture pattern
        0x00,                   // version
        0x05,                   // flags
        0x08, 0x07, 0x06, 0x05, // granule position
        0x04, 0x03, 0x02, 0x01, //
        0xd4, 0xc3, 0xb2, 0xa1, // serial number
        0x44, 0x33, 0x22, 0x11, // sequence number
        0x78, 0x56, 0x34, 0x12, // checksum
        0x03,                   // number of segments
    };

    memcpy(page->bitstream.data, header, sizeof(header));

    testrun(!decode_base_header(0));

    // one octet missing
    page->bitstream.len_octets = 26;
    testrun(!decode_base_header(page));

    page->bitstream.len_octets = 0;
    testrun(!decode_base_header(page));

    // the header as it is, with segments behind it or not
    page->bitstream.len_octets = 27;
    testrun(decode_base_header(page));

    testrun(page->header.flags.continuation);
    testrun(!page->header.flags.begin_of_stream);
    testrun(page->header.flags.end_of_stream);
    testrun(0x0102030405060708 == page->header.sample_position);
    testrun(0xa1b2c3d4 == page->header.stream_serial_number);
    testrun(0x11223344 == page->header.sequence_number);
    testrun(0x12345678 == page->header.crc32);
    testrun(3 == page->header.num_segments);

    // the octets are read only
    testrun(0 == memcmp(header, page->bitstream.data, sizeof(header)));

    // each flag on its own, and none
    for (uint8_t flags = 0; flags < 8; ++flags) {

        page->bitstream.data[5] = flags;
        testrun(decode_base_header(page));

        testrun((0 != (flags & FLAG_CONTINUED)) ==
                page->header.flags.continuation);
        testrun((0 != (flags & FLAG_BOS)) ==
                page->header.flags.begin_of_stream);
        testrun((0 != (flags & FLAG_EOS)) == page->header.flags.end_of_stream);
    }

    // flags which there are none of
    for (uint8_t bit = 3; bit < 8; ++bit) {

        page->bitstream.data[5] = (uint8_t)(1u << bit);
        testrun(!decode_base_header(page));

        page->bitstream.data[5] = (uint8_t)(0x07 | (1u << bit));
        testrun(!decode_base_header(page));
    }

    page->bitstream.data[5] = 0;
    testrun(decode_base_header(page));

    // a version which is not 0
    page->bitstream.data[4] = 1;
    testrun(!decode_base_header(page));
    page->bitstream.data[4] = 0xff;
    testrun(!decode_base_header(page));
    page->bitstream.data[4] = 0;

    // each octet of the capture pattern
    for (size_t i = 0; i < 4; ++i) {

        page->bitstream.data[i] ^= 0x20;
        testrun(!decode_base_header(page));
        page->bitstream.data[i] ^= 0x20;
    }

    testrun(decode_base_header(page));

    // no position, the largest values
    memset(page->bitstream.data + 6, 0xff, 21);
    testrun(decode_base_header(page));

    testrun(-1 == page->header.sample_position);
    testrun(UINT32_MAX == page->header.stream_serial_number);
    testrun(UINT32_MAX == page->header.sequence_number);
    testrun(UINT32_MAX == page->header.crc32);
    testrun(255 == page->header.num_segments);

    memset(page->bitstream.data + 6, 0, 21);
    testrun(decode_base_header(page));

    testrun(0 == page->header.sample_position);
    testrun(0 == page->header.stream_serial_number);
    testrun(0 == page->header.sequence_number);
    testrun(0 == page->header.num_segments);

    free(page);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_decode_segment_table(void) {

    Page *page = calloc(1, sizeof(Page));
    testrun(0 != page);

    testrun(!decode_segment_table(0));

    // no header
    page->bitstream.len_octets = 0;
    testrun(!decode_segment_table(page));

    page->bitstream.len_octets = 26;
    testrun(!decode_segment_table(page));

    // no segments
    page->bitstream.data[26] = 0;
    page->bitstream.len_octets = 27;
    memset(page->header.segment_table, 0xee, 255);

    testrun(decode_segment_table(page));
    testrun(0xee == page->header.segment_table[0]);

    // three of them: all of the table is required
    page->bitstream.data[26] = 3;
    memcpy(page->bitstream.data + 27, "\xff\x0a\x00\x77", 4);

    page->bitstream.len_octets = 27;
    testrun(!decode_segment_table(page));

    page->bitstream.len_octets = 29;
    testrun(!decode_segment_table(page));
    testrun(0xee == page->header.segment_table[0]);

    page->bitstream.len_octets = 30;
    testrun(decode_segment_table(page));

    testrun(255 == page->header.segment_table[0]);
    testrun(10 == page->header.segment_table[1]);
    testrun(0 == page->header.segment_table[2]);

    // not an octet more than the table has
    testrun(0xee == page->header.segment_table[3]);

    // all segments a page has
    page->bitstream.data[26] = 255;

    for (size_t i = 0; i < 255; ++i) {
        page->bitstream.data[27 + i] = (uint8_t)(i + 1);
    }

    page->bitstream.len_octets = 27 + 254;
    testrun(!decode_segment_table(page));

    page->bitstream.len_octets = 27 + 255;
    testrun(decode_segment_table(page));

    testrun(1 == page->header.segment_table[0]);
    testrun(255 == page->header.segment_table[254]);

    // the octets of all segments
    testrun(-1 == calculate_total_segment_octets_in_page(0));

    page->header.num_segments = 0;
    testrun(0 == calculate_total_segment_octets_in_page(page));

    page->header.num_segments = 1;
    testrun(1 == calculate_total_segment_octets_in_page(page));

    page->header.num_segments = 4;
    testrun(1 + 2 + 3 + 4 == calculate_total_segment_octets_in_page(page));

    page->header.num_segments = 255;
    testrun(255 * 256 / 2 == calculate_total_segment_octets_in_page(page));

    // the largest page there is
    memset(page->header.segment_table, 255, 255);
    testrun((ssize_t)FULL_PAGE_CONTENT ==
            calculate_total_segment_octets_in_page(page));

    // segments which are not used are not counted
    page->header.num_segments = 2;
    testrun(510 == calculate_total_segment_octets_in_page(page));

    free(page);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_check_check_sum(void) {

    stream s = {0};

    char const *packets[] = {"some", "packets", 0};
    stream_add_packets(&s, FLAG_BOS, 1, 0, packets);

    testrun(27 + 2 + 11 == s.length);

    Page *page = calloc(1, sizeof(Page));
    testrun(0 != page);

    testrun(!check_check_sum(0));

    memcpy(page->bitstream.data, s.data, s.length);
    page->bitstream.len_octets = s.length;

    testrun(decode_base_header(page));
    testrun(check_check_sum(page));

    // the checksum is still in the octets of the page
    testrun(0 == memcmp(s.data, page->bitstream.data, s.length));

    /* Each bit which is wrong is found, and the octets stay as they are.
     * (The checksum itself is the one of the header which was decoded, not
     * of the octets: bits of its field are checked with whole streams
     * below.) */
    for (size_t i = 0; i < s.length; ++i) {

        if ((22 <= i) && (26 > i)) {
            continue;
        }

        for (uint8_t bit = 0; bit < 8; ++bit) {

            page->bitstream.data[i] ^= (uint8_t)(1u << bit);

            testrun(!check_check_sum(page));
            testrun((uint8_t)(1u << bit) ==
                    (uint8_t)(page->bitstream.data[i] ^ s.data[i]));

            page->bitstream.data[i] ^= (uint8_t)(1u << bit);
        }
    }

    testrun(check_check_sum(page));

    // an octet missing, an octet too many
    page->bitstream.len_octets = s.length - 1;
    testrun(!check_check_sum(page));

    page->bitstream.len_octets = s.length + 1;
    testrun(!check_check_sum(page));

    page->bitstream.len_octets = s.length;
    testrun(check_check_sum(page));

    // another checksum in the header which was decoded
    page->header.crc32 += 1;
    testrun(!check_check_sum(page));
    page->header.crc32 -= 1;

    // less than a checksum
    page->bitstream.len_octets = 25;
    testrun(!check_check_sum(page));

    page->bitstream.len_octets = 0;
    testrun(!check_check_sum(page));

    testrun(0 == memcmp(s.data, page->bitstream.data, s.length));

    // reset_bitstream
    testrun(!reset_bitstream(0));

    page->bitstream.len_octets = s.length;
    testrun(reset_bitstream(page));
    testrun(0 == page->bitstream.len_octets);

    free(page);
    stream_free(&s);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool bitstream_is(OggIn const *in, char const *expected) {

    return (strlen(expected) == in->page.bitstream.len_octets) &&
           (0 == memcmp(expected, in->page.bitstream.data, strlen(expected)));
}

/*----------------------------------------------------------------------------*/

static int test_get_octets(void) {

    char digits[] = "0123456789";

    OggIn *in = ov_format_ogg_i_in_create(0);
    testrun(0 != in);

    ov_format *mem = ov_format_from_memory((uint8_t *)digits, 10, OV_READ);
    testrun(0 != mem);

    // none requested: none read
    testrun(get_octets(mem, in, 0));
    testrun(bitstream_is(in, ""));
    testrun(ov_format_has_more_data(mem));

    testrun(get_octets(mem, in, 4));
    testrun(bitstream_is(in, "0123"));

    // what is pending is read first, the lower layer behind it
    testrun(pending_append(in, (uint8_t const *)"AB", 2));

    testrun(get_octets(mem, in, 1));
    testrun(bitstream_is(in, "0123A"));
    testrun(1 == pending_octets(in));

    testrun(get_octets(mem, in, 3));
    testrun(bitstream_is(in, "0123AB45"));
    testrun(0 == pending_octets(in));

    // more than there is: not there, but what there is was read
    testrun(!get_octets(mem, in, 5));
    testrun(bitstream_is(in, "0123AB456789"));

    // the end
    testrun(!get_octets(mem, in, 1));
    testrun(get_octets(mem, in, 0));
    testrun(bitstream_is(in, "0123AB456789"));

    // from what is pending only
    testrun(pending_append(in, (uint8_t const *)"xyz", 3));
    testrun(get_octets(mem, in, 3));
    testrun(bitstream_is(in, "0123AB456789xyz"));

    // no lower layer
    testrun(!get_octets(0, in, 1));
    testrun(get_octets(0, in, 0));

    mem = ov_format_close(mem);

    /* A page has 65535 octets at most: up to there is fine, one more is
     * refused and nothing is read for it */

    mem = ov_format_from_memory((uint8_t *)digits, 10, OV_READ);

    in->page.bitstream.len_octets = MAX_LEN_PAGE_OCTETS - 2;

    testrun(!get_octets(mem, in, 3));
    testrun(MAX_LEN_PAGE_OCTETS - 2 == in->page.bitstream.len_octets);
    testrun(!get_octets(mem, in, SIZE_MAX - MAX_LEN_PAGE_OCTETS));

    ov_buffer next = ov_format_payload_read_chunk_nocopy(mem, 1);
    testrun((uint8_t *)digits == next.start);

    testrun(get_octets(mem, in, 2));
    testrun(MAX_LEN_PAGE_OCTETS == in->page.bitstream.len_octets);
    testrun('1' == in->page.bitstream.data[MAX_LEN_PAGE_OCTETS - 2]);
    testrun('2' == in->page.bitstream.data[MAX_LEN_PAGE_OCTETS - 1]);

    testrun(!get_octets(mem, in, 1));
    testrun(get_octets(mem, in, 0));

    mem = ov_format_close(mem);

    // a lower layer which returns more than requested: the rest is pending
    reset_bitstream(&in->page);

    ov_format *greedy =
        wrapped_memory((uint8_t *)digits, 10, greedy_next_chunk);
    testrun(0 != greedy);

    testrun(get_octets(greedy, in, 3));
    testrun(bitstream_is(in, "012"));
    testrun(pending_is(in, "3456789"));

    testrun(get_octets(greedy, in, 7));
    testrun(bitstream_is(in, "0123456789"));
    testrun(0 == pending_octets(in));

    testrun(!get_octets(greedy, in, 1));

    greedy = ov_format_close(greedy);

    // a lower layer which returns less than requested: read until it is there
    reset_bitstream(&in->page);
    dribble_step = 0;

    ov_format *dribble =
        wrapped_memory((uint8_t *)digits, 10, dribble_next_chunk);
    testrun(0 != dribble);

    testrun(get_octets(dribble, in, 9));
    testrun(bitstream_is(in, "012345678"));
    testrun(0 == pending_octets(in));

    testrun(!get_octets(dribble, in, 2));
    testrun(bitstream_is(in, "0123456789"));

    dribble = ov_format_close(dribble);

    testrun(0 == ov_format_ogg_i_in_free(in));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_seek_capture_pattern(void) {

    OggIn *in = ov_format_ogg_i_in_create(0);
    testrun(0 != in);

    size_t skipped = 0;

    // nothing pending, nothing to read
    testrun(!seek_capture_pattern(0, in, &skipped));
    testrun(0 == skipped);

    // in what is pending
    testrun(pending_append(in, (uint8_t const *)"xxOggSyy", 8));
    testrun(seek_capture_pattern(0, in, &skipped));
    testrun(2 == skipped);
    testrun(pending_is(in, "OggSyy"));

    // first of what is pending: nothing is skipped
    testrun(seek_capture_pattern(0, in, &skipped));
    testrun(2 == skipped);
    testrun(pending_is(in, "OggSyy"));

    // the first one of two
    pending_drop(in, 1);
    testrun(pending_append(in, (uint8_t const *)"OggSOggS", 8));
    testrun(pending_is(in, "ggSyyOggSOggS"));

    testrun(seek_capture_pattern(0, in, &skipped));
    testrun(7 == skipped);
    testrun(pending_is(in, "OggSOggS"));

    // none, and nothing to read: all is skipped
    pending_drop(in, pending_octets(in));
    testrun(pending_append(in, (uint8_t const *)"OggOgSggSOgg", 12));

    skipped = 0;
    testrun(!seek_capture_pattern(0, in, &skipped));
    testrun(12 == skipped);
    testrun(0 == pending_octets(in));

    // in what is read from the lower layer
    char later[] = "0123456789OggS!";
    ov_format *mem = ov_format_from_memory((uint8_t *)later, 15, OV_READ);

    skipped = 0;
    testrun(seek_capture_pattern(mem, in, &skipped));
    testrun(10 == skipped);
    testrun(pending_is(in, "OggS!"));

    mem = ov_format_close(mem);
    pending_drop(in, pending_octets(in));

    /* Its start pending, its end still to be read - with each lower layer
     * and each way to cut it */

    char const *starts[] = {"..O", "..Og", "..Ogg", 0};
    char const *ends[] = {"ggS!", "gS!", "S!", 0};

    for (size_t i = 0; 0 != starts[i]; ++i) {

        char end[8] = {0};
        strcpy(end, ends[i]);

        mem = ov_format_from_memory((uint8_t *)end, strlen(end), OV_READ);

        testrun(
            pending_append(in, (uint8_t const *)starts[i], strlen(starts[i])));

        skipped = 0;
        testrun(seek_capture_pattern(mem, in, &skipped));
        testrun(2 == skipped);
        testrun(pending_is(in, "OggS!"));

        mem = ov_format_close(mem);
        pending_drop(in, pending_octets(in));
    }

    // octet by octet
    dribble_step = 0;
    ov_format *dribble =
        wrapped_memory((uint8_t *)later, 15, dribble_next_chunk);

    skipped = 0;
    testrun(seek_capture_pattern(dribble, in, &skipped));
    testrun(10 == skipped);
    testrun(4 <= pending_octets(in));
    testrun(0 == memcmp("OggS", in->pending.data + in->pending.start, 4));

    dribble = ov_format_close(dribble);
    pending_drop(in, pending_octets(in));

    // no pattern in all of the lower layer
    char none[] = "OggOgSggSOgg";
    mem = ov_format_from_memory((uint8_t *)none, 12, OV_READ);

    skipped = 5;
    testrun(!seek_capture_pattern(mem, in, &skipped));
    testrun(17 == skipped);
    testrun(0 == pending_octets(in));
    testrun(!ov_format_has_more_data(mem));

    mem = ov_format_close(mem);

    // searched far enough already: no octet more is read or dropped
    mem = ov_format_from_memory((uint8_t *)later, 15, OV_READ);
    testrun(pending_append(in, (uint8_t const *)"xxOggS", 6));

    skipped = MAX_RESYNC_OCTETS + 1;
    testrun(!seek_capture_pattern(mem, in, &skipped));
    testrun(MAX_RESYNC_OCTETS + 1 == skipped);
    testrun(pending_is(in, "xxOggS"));
    testrun((uint8_t *)later ==
            ov_format_payload_read_chunk_nocopy(mem, 1).start);

    mem = ov_format_close(mem);

    testrun(0 == ov_format_ogg_i_in_free(in));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_read_page_and_next_page(void) {

    stream s = {0};

    char const *first[] = {"one", "two", 0};
    char const *second[] = {"three", 0};

    size_t first_octets = 0;

    stream_add_packets(&s, FLAG_BOS, 0x11, 0, first);
    first_octets = s.length;
    stream_add_packets(&s, FLAG_EOS, 0x22, 5, second);

    OggIn *in = ov_format_ogg_i_in_create(0);
    testrun(0 != in);

    testrun(!next_page(0, 0));

    ov_format *mem = ov_format_from_memory(s.data, s.length, OV_READ);
    testrun(0 != mem);

    testrun(!next_page(mem, 0));
    testrun(!update_page(mem, 0));
    testrun(!next_page_for_primary_stream(mem, 0));
    testrun(!set_primary_stream_serial(0, 1));
    testrun(0 == read_chunk(mem, 0));

    // nothing was read for them
    testrun(s.data == ov_format_payload_read_chunk_nocopy(mem, 1).start);
    mem = ov_format_close(mem);

    mem = ov_format_from_memory(s.data, s.length, OV_READ);

    testrun(PAGE_OK == read_page(mem, in));

    testrun(first_octets == in->page.bitstream.len_octets);
    testrun(0 == memcmp(s.data, in->page.bitstream.data, first_octets));
    testrun(0x11 == in->page.header.stream_serial_number);
    testrun(0 == in->page.header.sequence_number);
    testrun(2 == in->page.header.num_segments);
    testrun(3 == in->page.header.segment_table[0]);
    testrun(3 == in->page.header.segment_table[1]);
    testrun(in->page.header.flags.begin_of_stream);

    // the next page, with all which is set for a page which is new
    in->current_segment = 17;
    in->current_segment_offset = 4711;
    in->page_is_new = false;

    testrun(next_page(mem, in));

    testrun(0x22 == in->page.header.stream_serial_number);
    testrun(5 == in->page.header.sequence_number);
    testrun(in->page.header.flags.end_of_stream);
    testrun(1 == in->page.header.num_segments);
    testrun(0 == in->current_segment);
    testrun(27 + 1 == in->current_segment_offset);
    testrun(in->page_is_new);

    // the end: no octet read
    testrun(PAGE_END == read_page(mem, in));
    testrun(0 == in->page.bitstream.len_octets);
    testrun(!next_page(mem, in));

    mem = ov_format_close(mem);

    testrun(PAGE_END == read_page(0, in));

    // a page whose checksum does not fit, and the page behind it
    s.data[first_octets - 1] ^= 0x01;

    mem = ov_format_from_memory(s.data, s.length, OV_READ);

    testrun(PAGE_REFUSED == read_page(mem, in));
    testrun(first_octets == in->page.bitstream.len_octets);

    testrun(PAGE_OK == read_page(mem, in));
    testrun(0x22 == in->page.header.stream_serial_number);

    mem = ov_format_close(mem);

    // ... which next_page() finds, through the page which is refused
    mem = ov_format_from_memory(s.data, s.length, OV_READ);

    testrun(next_page(mem, in));
    testrun(0x22 == in->page.header.stream_serial_number);
    testrun(0 == pending_octets(in));
    testrun(!next_page(mem, in));

    mem = ov_format_close(mem);

    // a page which is cut off: refused, with what there is of it
    mem = ov_format_from_memory(s.data, 20, OV_READ);
    testrun(PAGE_REFUSED == read_page(mem, in));
    testrun(20 == in->page.bitstream.len_octets);
    mem = ov_format_close(mem);

    mem = ov_format_from_memory(s.data, first_octets - 1, OV_READ);
    testrun(PAGE_REFUSED == read_page(mem, in));
    testrun(first_octets - 1 == in->page.bitstream.len_octets);
    mem = ov_format_close(mem);

    testrun(0 == ov_format_ogg_i_in_free(in));
    stream_free(&s);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_skip_continued_segments(void) {

    OggIn *in = ov_format_ogg_i_in_create(0);
    testrun(0 != in);

    PageHeader *header = &in->page.header;

    // no segments
    in->current_segment_offset = 27;
    skip_continued_segments(in);
    testrun(0 == in->current_segment);
    testrun(27 == in->current_segment_offset);

    // up to and including the first segment which is not full
    header->num_segments = 4;
    memcpy(header->segment_table, (uint8_t[]){255, 255, 10, 5}, 4);
    in->current_segment_offset = 27 + 4;

    skip_continued_segments(in);
    testrun(3 == in->current_segment);
    testrun(27 + 4 + 520 == in->current_segment_offset);

    // the first segment ends the packet
    memcpy(header->segment_table, (uint8_t[]){0, 255, 10, 5}, 4);
    in->current_segment = 0;
    in->current_segment_offset = 27 + 4;

    skip_continued_segments(in);
    testrun(1 == in->current_segment);
    testrun(27 + 4 == in->current_segment_offset);

    // no segment ends it: all of the page
    memcpy(header->segment_table, (uint8_t[]){255, 255, 255, 255}, 4);
    in->current_segment = 0;
    in->current_segment_offset = 27 + 4;

    skip_continued_segments(in);
    testrun(4 == in->current_segment);
    testrun(27 + 4 + 1020 == in->current_segment_offset);

    // nothing left to skip
    skip_continued_segments(in);
    testrun(4 == in->current_segment);
    testrun(27 + 4 + 1020 == in->current_segment_offset);

    testrun(0 == ov_format_ogg_i_in_free(in));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_check_new_page(void) {

    OggIn *in = ov_format_ogg_i_in_create(0);
    testrun(0 != in);

    PageHeader *header = &in->page.header;

    header->num_segments = 2;
    memcpy(header->segment_table, (uint8_t[]){7, 3}, 2);

#define NEW_PAGE(seq, cont)                                                    \
    do {                                                                       \
        header->sequence_number = (seq);                                       \
        header->flags.continuation = (cont);                                   \
        in->page_is_new = true;                                                \
        in->current_segment = 0;                                               \
        in->current_segment_offset = 29;                                       \
    } while (0)

    // the first page read: any sequence number is fine
    NEW_PAGE(5, false);

    testrun(0 == check_new_page(in, 0));

    testrun(!in->page_is_new);
    testrun(in->primary_stream.sequence_known);
    testrun(6 == in->primary_stream.next_sequence_number);
    testrun(0 == in->current_segment);

    // the next page continues the packet which is gathered: kept
    ov_buffer *chunk = ov_buffer_create(8);
    testrun(0 != chunk);

    NEW_PAGE(6, true);

    testrun(chunk == check_new_page(in, chunk));
    testrun(7 == in->primary_stream.next_sequence_number);
    testrun(0 == in->current_segment);
    testrun(29 == in->current_segment_offset);

    // it does not continue it: dropped, the page is read from its start
    NEW_PAGE(7, false);

    testrun(0 == check_new_page(in, chunk));
    testrun(8 == in->primary_stream.next_sequence_number);
    testrun(0 == in->current_segment);

    /* Pages lost: the page continues a packet, but not the one which is
     * gathered. Dropped, and so is the rest of the other one. */
    chunk = ov_buffer_create(8);
    testrun(0 != chunk);

    NEW_PAGE(10, true);

    testrun(0 == check_new_page(in, chunk));
    testrun(11 == in->primary_stream.next_sequence_number);
    testrun(1 == in->current_segment);
    testrun(29 + 7 == in->current_segment_offset);

    // a page before the one expected is out of sequence as well
    chunk = ov_buffer_create(8);
    testrun(0 != chunk);

    NEW_PAGE(10, true);

    testrun(0 == check_new_page(in, chunk));
    testrun(11 == in->primary_stream.next_sequence_number);
    testrun(1 == in->current_segment);

    // the rest of a packet without its start: skipped
    NEW_PAGE(11, true);

    testrun(0 == check_new_page(in, 0));
    testrun(1 == in->current_segment);
    testrun(29 + 7 == in->current_segment_offset);

    // pages lost between packets: nothing to drop
    NEW_PAGE(20, false);

    testrun(0 == check_new_page(in, 0));
    testrun(21 == in->primary_stream.next_sequence_number);
    testrun(0 == in->current_segment);

    // the sequence number wraps
    NEW_PAGE(UINT32_MAX, false);
    testrun(0 == check_new_page(in, 0));
    testrun(0 == in->primary_stream.next_sequence_number);

    chunk = ov_buffer_create(8);
    testrun(0 != chunk);

    NEW_PAGE(0, true);

    testrun(chunk == check_new_page(in, chunk));
    testrun(1 == in->primary_stream.next_sequence_number);

    // a sequence which is not known (another stream selected): any number
    in->primary_stream.sequence_known = false;

    NEW_PAGE(4711, true);

    testrun(chunk == check_new_page(in, chunk));
    testrun(in->primary_stream.sequence_known);
    testrun(4712 == in->primary_stream.next_sequence_number);

#undef NEW_PAGE

    chunk = ov_buffer_free(chunk);

    testrun(0 == ov_format_ogg_i_in_free(in));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_gather_chunk(void) {

    OggIn *in = ov_format_ogg_i_in_create(0);
    testrun(0 != in);

    uint8_t *content = pattern(260, 5);

    // packets of 3, 255 + 2 and 0 octets
    in->page.header.num_segments = 4;
    memcpy(in->page.header.segment_table, (uint8_t[]){3, 255, 2, 0}, 4);

    memcpy(in->page.bitstream.data + 31, content, 260);
    in->page.bitstream.len_octets = 31 + 260;
    in->current_segment = 0;
    in->current_segment_offset = 31;

    gather_chunk_result result = gather_chunk(in);

    testrun(0 != result.chunk);
    testrun(result.chunk_ended);
    testrun(3 == result.chunk->length);
    testrun(0 == memcmp(content, result.chunk->start, 3));

    // 0 behind the content
    testrun(3 < result.chunk->capacity);
    testrun(0 == result.chunk->start[3]);

    testrun(1 == in->current_segment);
    testrun(34 == in->current_segment_offset);

    result.chunk = ov_buffer_free(result.chunk);

    // segments up to the one which is not full
    result = gather_chunk(in);

    testrun(0 != result.chunk);
    testrun(result.chunk_ended);
    testrun(257 == result.chunk->length);
    testrun(0 == memcmp(content + 3, result.chunk->start, 257));
    testrun(0 == result.chunk->start[257]);
    testrun(3 == in->current_segment);
    testrun(31 + 260 == in->current_segment_offset);

    result.chunk = ov_buffer_free(result.chunk);

    // a packet without content is a chunk, not "nothing"
    result = gather_chunk(in);

    testrun(0 != result.chunk);
    testrun(result.chunk_ended);
    testrun(0 == result.chunk->length);
    testrun(4 == in->current_segment);
    testrun(31 + 260 == in->current_segment_offset);

    result.chunk = ov_buffer_free(result.chunk);

    // no segment left: nothing gathered, nothing ended
    result = gather_chunk(in);

    testrun(0 != result.chunk);
    testrun(!result.chunk_ended);
    testrun(0 == result.chunk->length);
    testrun(4 == in->current_segment);

    result.chunk = ov_buffer_free(result.chunk);

    // a packet which does not end on the page
    in->page.header.num_segments = 2;
    memcpy(in->page.header.segment_table, (uint8_t[]){5, 255}, 2);
    in->page.bitstream.len_octets = 29 + 260;
    in->current_segment = 1;
    in->current_segment_offset = 29 + 5;

    result = gather_chunk(in);

    testrun(0 != result.chunk);
    testrun(!result.chunk_ended);
    testrun(255 == result.chunk->length);
    testrun(2 == in->current_segment);

    result.chunk = ov_buffer_free(result.chunk);

    /* A segment table which lists more than the page has: no chunk, and
     * not an octet behind the page is read */

    in->current_segment = 0;
    in->current_segment_offset = 29;
    in->page.bitstream.len_octets = 29 + 4;

    result = gather_chunk(in);

    testrun(0 == result.chunk);
    testrun(0 == in->current_segment);
    testrun(29 == in->current_segment_offset);

    // exactly what the page has
    in->page.bitstream.len_octets = 29 + 5;

    result = gather_chunk(in);

    testrun(0 != result.chunk);
    testrun(result.chunk_ended);
    testrun(5 == result.chunk->length);

    result.chunk = ov_buffer_free(result.chunk);

    free(content);

    testrun(0 == ov_format_ogg_i_in_free(in));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_ogg_i_impl_next_chunk(void) {

    stream s = {0};

    char const *packets[] = {"one", "two", "three", 0};
    stream_add_packets(&s, FLAG_BOS | FLAG_EOS, 1, 0, packets);

    ov_format *mem = ov_format_from_memory(s.data, s.length, OV_READ);
    testrun(0 != mem);

    // data which is not of a stream which is read
    uint32_t out_magic = OGG_OUT_MAGIC_BYTES;
    uint32_t none = 0;

    ov_buffer chunk = ov_format_ogg_i_impl_next_chunk(mem, 0, 0);
    testrun(0 == chunk.start);
    testrun(0 == chunk.length);

    chunk = ov_format_ogg_i_impl_next_chunk(mem, 0, &out_magic);
    testrun(0 == chunk.start);

    chunk = ov_format_ogg_i_impl_next_chunk(mem, 0, &none);
    testrun(0 == chunk.start);

    // nothing was read from the lower layer for them
    testrun(s.data == ov_format_payload_read_chunk_nocopy(mem, 1).start);
    mem = ov_format_close(mem);

    mem = ov_format_from_memory(s.data, s.length, OV_READ);

    OggIn *in = ov_format_ogg_i_in_create(0);
    testrun(0 != in);

    // no lower layer: no chunk
    chunk = ov_format_ogg_i_impl_next_chunk(0, 0, in);
    testrun(0 == chunk.start);
    testrun(0 == chunk.length);
    testrun(0 == in->chunk);

    /* The chunk is memory of the format: kept until the next one is read,
     * with a 0 behind it. The octets requested do not matter, a packet is
     * read as a whole. */

    chunk = ov_format_ogg_i_impl_next_chunk(mem, 1, in);

    testrun(0 != chunk.start);
    testrun(3 == chunk.length);
    testrun(0 == chunk.capacity);
    testrun(0 == memcmp("one", chunk.start, 4));

    testrun(0 != in->chunk);
    testrun(in->chunk->start == chunk.start);

    // the first stream found is the one which is read
    testrun(in->primary_stream.has_been_set);
    testrun(in->primary_stream.start_found);
    testrun(1 == in->primary_stream.serial_number);

    chunk = ov_format_ogg_i_impl_next_chunk(mem, SIZE_MAX, in);
    testrun(3 == chunk.length);
    testrun(0 == memcmp("two", chunk.start, 4));
    testrun(in->chunk->start == chunk.start);

    chunk = ov_format_ogg_i_impl_next_chunk(mem, 0, in);
    testrun(5 == chunk.length);
    testrun(0 == memcmp("three", chunk.start, 6));

    // the end of the stream: no chunk is kept
    chunk = ov_format_ogg_i_impl_next_chunk(mem, 0, in);
    testrun(0 == chunk.start);
    testrun(0 == chunk.length);
    testrun(0 == in->chunk);
    testrun(!in->primary_stream.start_found);

    chunk = ov_format_ogg_i_impl_next_chunk(mem, 0, in);
    testrun(0 == chunk.start);

    testrun(0 == ov_format_ogg_i_in_free(in));
    mem = ov_format_close(mem);

    stream_free(&s);

    return testrun_log_success();
}

/*****************************************************************************
                               Tests of streams
 ****************************************************************************/

static int test_packets_and_pages(void) {

    stream s = {0};

    /* Packets without content are skipped: between others, a page of
     * nothing else, and a page without segments */

    char const *with_empty[] = {"", "one", "", "", "two", "", 0};
    char const *only_empty[] = {"", "", 0};
    char const *no_packets[] = {0};
    char const *last[] = {"three", "", 0};

    stream_add_packets(&s, FLAG_BOS, 7, 0, with_empty);
    stream_add_packets(&s, 0, 7, 1, only_empty);
    stream_add_packets(&s, 0, 7, 2, no_packets);
    stream_add_packets(&s, FLAG_EOS, 7, 3, last);

    testrun(stream_reads(s.data, s.length, 0,
                         (char const *[]){"one", "two", "three", 0}));

    // selected by its serial number
    ov_format_ogg_options serial_7 = {.stream_serial = 7};
    ov_format_ogg_options serial_8 = {.stream_serial = 8};

    testrun(stream_reads(s.data, s.length, &serial_7,
                         (char const *[]){"one", "two", "three", 0}));

    // a stream which is not there
    testrun(stream_reads(s.data, s.length, &serial_8, (char const *[]){0}));

    stream_free(&s);

    /* The stream ends with its last page: pages behind it are not read,
     * whatever their serial number */

    char const *before[] = {"before", 0};
    char const *behind[] = {"behind", 0};

    stream_add_packets(&s, FLAG_BOS | FLAG_EOS, 7, 0, before);
    stream_add_packets(&s, FLAG_BOS | FLAG_EOS, 8, 0, behind);

    ov_format *ogg = ogg_reading(s.data, s.length, 0);
    testrun(0 != ogg);
    testrun(!ov_format_ogg_end_reached(0));
    testrun(packet_is(ogg, "before"));
    testrun(no_packet(ogg));
    testrun(ov_format_ogg_end_reached(ogg));

    // the stream behind it, when it is selected
    testrun(ov_format_ogg_select_stream(ogg, 8));
    testrun(!ov_format_ogg_end_reached(ogg));
    testrun(packet_is(ogg, "behind"));
    testrun(no_packet(ogg));
    testrun(ov_format_ogg_end_reached(ogg));

    ogg = ov_format_close(ogg);
    stream_free(&s);

    /* A packet on the largest page there is, continued on the next one */

    uint8_t *large = pattern(FULL_PAGE_CONTENT + 10, 3);

    uint8_t full_table[255] = {0};
    memset(full_table, 255, sizeof(full_table));

    stream_add_page(&s, 0, FLAG_BOS, -1, 1, 0, 255, full_table, large);
    testrun(27 + 255 + FULL_PAGE_CONTENT == s.length);

    stream_add_page(&s, 0, FLAG_CONTINUED | FLAG_EOS, 0, 1, 1, 2,
                    (uint8_t[]){10, 4}, (uint8_t const *)"aaaaaaaaaanext");

    // the end of the large packet is the content which was written for it
    memcpy(large + FULL_PAGE_CONTENT, "aaaaaaaaaa", 10);

    ogg = ogg_reading(s.data, s.length, 0);
    testrun(0 != ogg);

    testrun(packet_octets_are(ogg, large, FULL_PAGE_CONTENT + 10));

    // the content of the page read last: all of its segments
    ov_buffer page = ov_format_ogg_read_page(ogg);
    testrun(14 == page.length);
    testrun(0 == memcmp("aaaaaaaaaanext", page.start, 14));

    testrun(packet_is(ogg, "next"));
    testrun(no_packet(ogg));

    ogg = ov_format_close(ogg);
    stream_free(&s);

    /* A packet of exactly one page: the segment which ends it is on the
     * next page, and nothing else */

    stream_add_page(&s, 0, FLAG_BOS, -1, 1, 0, 255, full_table, large);
    stream_add_page(&s, 0, FLAG_CONTINUED | FLAG_EOS, 0, 1, 1, 1,
                    (uint8_t[]){0}, (uint8_t const *)"");

    ogg = ogg_reading(s.data, s.length, 0);
    testrun(0 != ogg);
    testrun(packet_octets_are(ogg, large, FULL_PAGE_CONTENT));
    testrun(no_packet(ogg));
    ogg = ov_format_close(ogg);

    /* ... and without that page: the stream ends within the packet, which
     * is no packet then */

    ogg = ogg_reading(s.data, 27 + 255 + FULL_PAGE_CONTENT, 0);
    testrun(0 != ogg);
    testrun(no_packet(ogg));
    testrun(!ov_format_ogg_end_reached(ogg));
    ogg = ov_format_close(ogg);

    stream_free(&s);
    free(large);

    // octets which are no page, before the last one
    char const *one[] = {"one", 0};
    char const *two[] = {"two", 0};
    stream_add_packets(&s, FLAG_BOS, 7, 0, one);
    const size_t middle = s.length;
    stream_add_packets(&s, 0, 7, 1, one);
    stream_add_packets(&s, FLAG_EOS, 7, 2, two);
    s.data[middle] ^= 0xff;

    ogg = ogg_reading(s.data, s.length, 0);
    testrun(0 != ogg);
    testrun(packet_is(ogg, "one"));
    testrun(packet_is(ogg, "two"));
    testrun(no_packet(ogg));
    testrun(!ov_format_ogg_end_reached(ogg));
    ogg = ov_format_close(ogg);
    stream_free(&s);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_sequence_numbers(void) {

    stream s = {0};

    char const *a[] = {"a0", "a1", 0};
    char const *b[] = {"b0", "b1", 0};
    char const *c[] = {"c0", "c1", 0};

    /* Pages lost between packets which are complete: nothing to drop, all
     * packets of the pages which are there are read */

    stream_add_packets(&s, FLAG_BOS, 3, 0, a);
    stream_add_packets(&s, 0, 3, 2, b);
    stream_add_packets(&s, FLAG_EOS, 3, 1000, c);

    testrun(
        stream_reads(s.data, s.length, 0,
                     (char const *[]){"a0", "a1", "b0", "b1", "c0", "c1", 0}));
    stream_free(&s);

    // a stream which does not start with page 0
    stream_add_packets(&s, 0, 3, 4711, a);
    stream_add_packets(&s, FLAG_EOS, 3, 4712, b);

    testrun(stream_reads(s.data, s.length, 0,
                         (char const *[]){"a0", "a1", "b0", "b1", 0}));
    stream_free(&s);

    /* A packet open at the end of a page, continued on the page with the
     * next number: joined - also where the numbers wrap */

    uint8_t *content = pattern(255 + 7, 9);

    uint32_t const first_numbers[] = {0, 41, UINT32_MAX};

    for (size_t i = 0; i < 3; ++i) {

        uint32_t number = first_numbers[i];

        stream_add_page(&s, 0, FLAG_BOS, -1, 3, number, 3,
                        (uint8_t[]){2, 2, 255}, content);
        memcpy(s.data + s.length - 255 - 4, "a0a1", 4);
        page_set_crc(s.data, s.length);

        size_t second =
            stream_add_page(&s, 0, FLAG_CONTINUED | FLAG_EOS, 0, 3, number + 1,
                            2, (uint8_t[]){5, 2}, content + 255);
        memcpy(s.data + s.length - 2, "b0", 2);
        page_set_crc(s.data + second, s.length - second);

        ov_format *ogg = ogg_reading(s.data, s.length, 0);
        testrun(0 != ogg);

        testrun(packet_is(ogg, "a0"));
        testrun(packet_is(ogg, "a1"));

        // the packet across the pages: 255 octets and 5 more
        ov_buffer packet = ov_format_payload_read_chunk_nocopy(ogg, 0);
        testrun(260 == packet.length);
        testrun(0 == memcmp(content + 4, packet.start, 255));
        testrun(0 == memcmp(content + 255, packet.start + 255, 5));

        testrun(packet_is(ogg, "b0"));
        testrun(no_packet(ogg));

        ogg = ov_format_close(ogg);

        /* The same pages, but the second one is not the next one: the
         * packet which is open is dropped, with its rest */

        put_32(s.data + second + 18, number + 2);
        page_set_crc(s.data + second, s.length - second);

        testrun(stream_reads(s.data, s.length, 0,
                             (char const *[]){"a0", "a1", "b0", 0}));

        // the number before: out of sequence as well
        put_32(s.data + second + 18, number);
        page_set_crc(s.data + second, s.length - second);

        testrun(stream_reads(s.data, s.length, 0,
                             (char const *[]){"a0", "a1", "b0", 0}));

        /* The next number, but it does not continue a packet: the packet
         * which is open is dropped, the page is read from its start */

        put_32(s.data + second + 18, number + 1);
        s.data[second + 5] = FLAG_EOS;
        page_set_crc(s.data + second, s.length - second);

        ogg = ogg_reading(s.data, s.length, 0);
        testrun(0 != ogg);

        testrun(packet_is(ogg, "a0"));
        testrun(packet_is(ogg, "a1"));
        testrun(packet_octets_are(ogg, s.data + second + 29, 5));
        testrun(packet_is(ogg, "b0"));
        testrun(no_packet(ogg));

        ogg = ov_format_close(ogg);

        stream_free(&s);
    }

    /* A page which claims to continue a packet although none is open: its
     * first packet is the rest of something which is not there */

    stream_add_packets(&s, FLAG_BOS, 3, 0, a);
    stream_add_packets(&s, FLAG_CONTINUED, 3, 1, b);
    stream_add_packets(&s, FLAG_EOS, 3, 2, c);

    testrun(stream_reads(s.data, s.length, 0,
                         (char const *[]){"a0", "a1", "b1", "c0", "c1", 0}));

    stream_free(&s);
    free(content);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_pages_refused(void) {

    stream s = {0};

    char const *a[] = {"a0", "a1", 0};
    char const *b[] = {"b0", "b1", 0};
    char const *c[] = {"c0", "c1", 0};

    char const *all[] = {"a0", "a1", "b0", "b1", "c0", "c1", 0};
    char const *without_a[] = {"b0", "b1", "c0", "c1", 0};
    char const *without_b[] = {"a0", "a1", "c0", "c1", 0};
    char const *without_c[] = {"a0", "a1", "b0", "b1", 0};

    size_t offset[4] = {0};

    offset[0] = stream_add_packets(&s, FLAG_BOS, 3, 0, a);
    offset[1] = stream_add_packets(&s, 0, 3, 1, b);
    offset[2] = stream_add_packets(&s, FLAG_EOS, 3, 2, c);
    offset[3] = s.length;

    testrun(stream_reads(s.data, s.length, 0, all));

    /* Each octet of each page, damaged in one bit and in all of them: the
     * page is refused, whatever the octet is (the capture pattern, the
     * number of segments, the checksum itself ...), and the pages around it
     * are read */

    char const **expected[] = {without_a, without_b, without_c};

    for (size_t page = 0; page < 3; ++page) {

        for (size_t i = offset[page]; i < offset[page + 1]; ++i) {

            uint8_t const masks[] = {0x01, 0x80, 0xff};

            for (size_t m = 0; m < sizeof(masks); ++m) {

                s.data[i] ^= masks[m];

                if (!stream_reads(s.data, s.length, 0, expected[page])) {

                    testrun_log_error("page %zu, octet %zu, mask %x", page,
                                      i - offset[page], masks[m]);
                    testrun(false);
                }

                s.data[i] ^= masks[m];
            }
        }
    }

    testrun(stream_reads(s.data, s.length, 0, all));

    /* Pages with a checksum which fits, but which are no pages of this
     * format: a version which is not 0, flags which there are none of */

    stream_free(&s);

    stream_add_packets(&s, FLAG_BOS, 3, 0, a);
    stream_add_page(&s, 1, 0, -1, 3, 1, 2, (uint8_t[]){2, 2},
                    (uint8_t const *)"b0b1");
    stream_add_packets(&s, FLAG_EOS, 3, 2, c);

    testrun(stream_reads(s.data, s.length, 0, without_b));
    stream_free(&s);

    stream_add_packets(&s, FLAG_BOS, 3, 0, a);
    stream_add_page(&s, 0, 0x08, -1, 3, 1, 2, (uint8_t[]){2, 2},
                    (uint8_t const *)"b0b1");
    stream_add_packets(&s, FLAG_EOS, 3, 2, c);

    testrun(stream_reads(s.data, s.length, 0, without_b));
    stream_free(&s);

    // nothing but such a page
    stream_add_page(&s, 1, FLAG_BOS | FLAG_EOS, -1, 3, 0, 2, (uint8_t[]){2, 2},
                    (uint8_t const *)"b0b1");

    testrun(stream_reads(s.data, s.length, 0, (char const *[]){0}));
    stream_free(&s);

    /* A segment table which lists more than the file has: the page is cut
     * off, whatever its header says */

    uint8_t *content = pattern(800, 8);

    stream_add_packets(&s, FLAG_BOS, 3, 0, a);
    stream_add_page(&s, 0, FLAG_EOS, -1, 3, 1, 4,
                    (uint8_t[]){200, 200, 200, 200}, content);

    testrun(
        stream_reads(s.data, s.length - 1, 0, (char const *[]){"a0", "a1", 0}));
    testrun(stream_reads(s.data, s.length - 799, 0,
                         (char const *[]){"a0", "a1", 0}));

    // asked again nothing of the page which is missing is read
    ov_format *cut = ogg_reading(s.data, s.length - 1, 0);
    testrun(0 != cut);
    testrun(packet_is(cut, "a0"));
    testrun(packet_is(cut, "a1"));
    for (size_t i = 0; i < 5; ++i) {
        testrun(no_packet(cut));
    }
    cut = ov_format_close(cut);

    // with all it lists it is a page
    ov_format *ogg = ogg_reading(s.data, s.length, 0);
    testrun(0 != ogg);
    testrun(packet_is(ogg, "a0"));
    testrun(packet_is(ogg, "a1"));
    testrun(packet_octets_are(ogg, content, 200));
    testrun(packet_octets_are(ogg, content + 200, 200));
    testrun(packet_octets_are(ogg, content + 400, 200));
    testrun(packet_octets_are(ogg, content + 600, 200));
    testrun(no_packet(ogg));
    ogg = ov_format_close(ogg);

    stream_free(&s);
    free(content);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_truncated_streams(void) {

    stream s = {0};

    char const *packets[][3] = {
        {"a0", "a1", 0},
        {"b0", "b1", 0},
        {"c0", "c1", 0},
        {"d0", "d1", 0},
    };

    size_t end[4] = {0};

    for (size_t i = 0; i < 4; ++i) {

        uint8_t flags = (0 == i) ? FLAG_BOS : ((3 == i) ? FLAG_EOS : 0);

        stream_add_packets(&s, flags, 3, (uint32_t)i, packets[i]);
        end[i] = s.length;
    }

    /* Cut off behind each of its octets: the packets of the pages which
     * are complete are read, and nothing of the page which is not */

    for (size_t octets = 1; octets <= s.length; ++octets) {

        char const *expected[9] = {0};
        size_t num = 0;

        for (size_t i = 0; (i < 4) && (end[i] <= octets); ++i) {
            expected[num++] = packets[i][0];
            expected[num++] = packets[i][1];
        }

        // memory of exactly the length: a read behind its end is found
        uint8_t *cut = malloc(octets);
        testrun(0 != cut);
        memcpy(cut, s.data, octets);

        bool ok = stream_reads(cut, octets, 0, expected);

        free(cut);

        if (!ok) {
            testrun_log_error("cut off behind %zu octets", octets);
            testrun(false);
        }
    }

    stream_free(&s);

    /* Cut off within a packet which is continued on a page which is not
     * there any more: the packets before are read, the one which is open
     * is none */

    uint8_t *content = pattern(255 + 2, 2);
    memcpy(content, "a0", 2);

    stream_add_page(&s, 0, FLAG_BOS, -1, 3, 0, 2, (uint8_t[]){2, 255}, content);

    size_t first_octets = s.length;

    stream_add_page(&s, 0, FLAG_CONTINUED | FLAG_EOS, 0, 3, 1, 2,
                    (uint8_t[]){5, 2},
                    (uint8_t const *)"....."
                                     "b0");

    for (size_t octets = first_octets; octets < s.length; ++octets) {

        testrun(stream_reads(s.data, octets, 0, (char const *[]){"a0", 0}));
    }

    ov_format *ogg = ogg_reading(s.data, s.length, 0);
    testrun(0 != ogg);
    testrun(packet_is(ogg, "a0"));

    ov_buffer packet = ov_format_payload_read_chunk_nocopy(ogg, 0);
    testrun(260 == packet.length);
    testrun(0 == memcmp(content + 2, packet.start, 255));
    testrun(0 == memcmp(".....", packet.start + 255, 5));

    testrun(packet_is(ogg, "b0"));
    testrun(no_packet(ogg));
    ogg = ov_format_close(ogg);

    stream_free(&s);
    free(content);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_resync_limits(void) {

    char const *packets[] = {"found", 0};

    stream page = {0};
    stream_add_packets(&page, FLAG_BOS | FLAG_EOS, 3, 0, packets);

    /* Garbage in front of a page, of lengths around what is read at once
     * when the next page is searched for: the capture pattern is found
     * wherever it is cut */

    uint8_t *garbage = pattern(300000, 4);

    size_t const lengths[] = {
        1,    2,    3,    4,    23,   24,   25,   26,   27,   28,   4090,
        4091, 4092, 4093, 4094, 4095, 4096, 4097, 4118, 4119, 4120, 4121,
        4122, 4123, 4124, 8192, 8215, 8216, 8217, 8218, 8219, 8220, 200000};

    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); ++i) {

        stream s = {0};

        stream_add(&s, garbage, lengths[i]);
        stream_add(&s, page.data, page.length);

        if (!stream_reads(s.data, s.length, 0, packets)) {
            testrun_log_error("%zu octets of garbage", lengths[i]);
            testrun(false);
        }

        // garbage which ends with the start of a capture pattern
        memcpy(s.data + lengths[i] - 1, "O", 1);
        testrun(stream_reads(s.data, s.length, 0, packets));

        if (3 <= lengths[i]) {
            memcpy(s.data + lengths[i] - 3, "Ogg", 3);
            testrun(stream_reads(s.data, s.length, 0, packets));
        }

        stream_free(&s);
    }

    /* The next page is searched for within some pages of maximum size, not
     * up to the end of whatever is read: more garbage than that, and the
     * read finds nothing */

    stream s = {0};

    stream_add(&s, garbage, 300000);
    stream_add(&s, page.data, page.length);

    testrun(MAX_RESYNC_OCTETS + 2 * 4096 < 300000);

    ov_format *ogg = ogg_reading(s.data, s.length, 0);
    testrun(0 != ogg);
    testrun(no_packet(ogg));
    ogg = ov_format_close(ogg);

    stream_free(&s);
    free(garbage);

    /* Capture patterns without a page behind them: as many of them as
     * attempts are made are skipped, one more and the read finds nothing */

    char const no_page[8] = {'O', 'g', 'g', 'S', 1, '.', '.', '.'};

    for (size_t i = 0; i < MAX_RESYNC_ATTEMPTS; ++i) {
        stream_add(&s, no_page, sizeof(no_page));
    }

    size_t attempts_octets = s.length;

    stream_add(&s, page.data, page.length);

    testrun(stream_reads(s.data, s.length, 0, packets));

    stream_free(&s);

    for (size_t i = 0; i < MAX_RESYNC_ATTEMPTS + 1; ++i) {
        stream_add(&s, no_page, sizeof(no_page));
    }

    testrun(attempts_octets + sizeof(no_page) == s.length);

    stream_add(&s, page.data, page.length);

    ogg = ogg_reading(s.data, s.length, 0);
    testrun(0 != ogg);
    testrun(no_packet(ogg));
    ogg = ov_format_close(ogg);

    stream_free(&s);
    stream_free(&page);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_lower_layers(void) {

    /* A stream with a packet across pages, a page of another stream and
     * garbage in it, read from lower layers which return what was
     * requested, less than that (1 to 7 octets) and more than that (all
     * there is): the packets are the same */

    stream s = {0};

    uint8_t *content = pattern(5 + 510 + 255 + 20 + 4, 6);
    memcpy(content, "first", 5);
    memcpy(content + 5 + 510 + 255 + 20, "next", 4);

    char const *other[] = {"other", "stream", 0};
    char const *last[] = {"last", 0};

    stream_add_page(&s, 0, FLAG_BOS, -1, 3, 0, 3, (uint8_t[]){5, 255, 255},
                    content);
    stream_add_packets(&s, FLAG_BOS | FLAG_EOS, 4, 0, other);
    stream_add_page(&s, 0, FLAG_CONTINUED, 0, 3, 1, 3, (uint8_t[]){255, 20, 4},
                    content + 5 + 510);
    stream_add(&s, "garbage, OggS and more garbage", 30);
    stream_add_packets(&s, FLAG_EOS, 3, 2, last);

    ov_buffer (*const lower[])(ov_format *, size_t, void *) = {
        0,
        dribble_next_chunk,
        greedy_next_chunk,
    };

    for (size_t i = 0; i < 3; ++i) {

        dribble_step = 0;

        ov_format *ogg =
            (0 == lower[i])
                ? ogg_reading(s.data, s.length, 0)
                : ogg_on(wrapped_memory(s.data, s.length, lower[i]), 0);

        testrun(0 != ogg);

        testrun(packet_is(ogg, "first"));
        testrun(packet_octets_are(ogg, content + 5, 510 + 255 + 20));
        testrun(packet_is(ogg, "next"));
        testrun(packet_is(ogg, "last"));
        testrun(no_packet(ogg));

        // the other stream, from the start of the lower layer
        ogg = ov_format_close(ogg);

        ov_format_ogg_options select = {.stream_serial = 4};

        dribble_step = 3;

        ogg = (0 == lower[i])
                  ? ogg_reading(s.data, s.length, &select)
                  : ogg_on(wrapped_memory(s.data, s.length, lower[i]), &select);

        testrun(0 != ogg);

        testrun(packet_is(ogg, "other"));
        testrun(packet_is(ogg, "stream"));
        testrun(no_packet(ogg));

        ogg = ov_format_close(ogg);
    }

    stream_free(&s);
    free(content);

    return testrun_log_success();
}

/*****************************************************************************
                               Oversized packets
 ****************************************************************************/

/* A lower layer which is the pages of one packet: `full_pages` of them
 * full, one with `tail_octets`, and a page with the packet "end" behind
 * them. The pages are not kept: the stream is as long as it likes. */
typedef struct {

    uint8_t page[27 + 255 + 255 * 255];
    size_t page_octets;
    size_t offset;

    uint32_t sequence;
    uint32_t full_pages;
    size_t tail_octets;

} generator;

/*----------------------------------------------------------------------------*/

static bool generator_next_page(generator *g) {

    uint8_t flags = 0;
    size_t num_segments = 0;
    size_t content_octets = 0;

    uint8_t *table = g->page + 27;

    if (g->sequence < g->full_pages) {

        flags = (0 == g->sequence) ? FLAG_BOS : FLAG_CONTINUED;
        num_segments = 255;
        content_octets = FULL_PAGE_CONTENT;

        memset(table, 255, 255);
        memset(table + 255, 'x', content_octets);

    } else if (g->sequence == g->full_pages) {

        flags = FLAG_CONTINUED;
        num_segments = g->tail_octets / 255 + 1;
        content_octets = g->tail_octets;

        TEST_ASSERT(255 >= num_segments);

        memset(table, 255, num_segments - 1);
        table[num_segments - 1] = (uint8_t)(g->tail_octets % 255);
        memset(table + num_segments, 'y', content_octets);

    } else if (g->sequence == g->full_pages + 1) {

        flags = FLAG_EOS;
        num_segments = 1;
        content_octets = 3;

        table[0] = 3;
        memcpy(table + 1, "end", 3);

    } else {

        return false;
    }

    memcpy(g->page, "OggS", 4);
    g->page[4] = 0;
    g->page[5] = flags;
    put_64(g->page + 6, 0);
    put_32(g->page + 14, 0x0b16);
    put_32(g->page + 18, g->sequence);
    g->page[26] = (uint8_t)num_segments;

    g->page_octets = 27 + num_segments + content_octets;
    g->offset = 0;
    g->sequence += 1;

    page_set_crc(g->page, g->page_octets);

    return true;
}

/*----------------------------------------------------------------------------*/

static ov_buffer generator_next_chunk(ov_format *f, size_t requested,
                                      void *data) {

    UNUSED(f);

    generator *g = data;

    if ((g->offset == g->page_octets) && (!generator_next_page(g))) {
        return (ov_buffer){0};
    }

    size_t octets = g->page_octets - g->offset;

    if ((0 != requested) && (requested < octets)) {
        octets = requested;
    }

    ov_buffer chunk = {.start = g->page + g->offset, .length = octets};

    g->offset += octets;

    return chunk;
}

/*----------------------------------------------------------------------------*/

static void *generator_create_data(ov_format *f, void *options) {

    UNUSED(f);
    return options;
}

/*----------------------------------------------------------------------------*/

// the generator is of the test, which frees it
static void *generator_free_data(void *data) {

    UNUSED(data);
    return 0;
}

/*----------------------------------------------------------------------------*/

static ov_format *ogg_on_generator(generator *g, uint8_t *dummy) {

    ov_format_handler handler = {
        .next_chunk = generator_next_chunk,
        .create_data = generator_create_data,
        .free_data = generator_free_data,
    };

    ov_format *mem = ov_format_from_memory(dummy, 1, OV_READ);
    ov_format *lower = ov_format_wrap(mem, "generator", &handler, g);

    if (0 == lower) {
        ov_format_close(mem);
        return 0;
    }

    return ogg_on(lower, 0);
}

/*----------------------------------------------------------------------------*/

static int test_oversized_packets(void) {

    /* A packet is gathered in memory, 64 MB of it at most. */

    uint32_t const full_pages = MAX_LEN_CHUNK_OCTETS / FULL_PAGE_CONTENT;
    size_t const tail_octets = MAX_LEN_CHUNK_OCTETS % FULL_PAGE_CONTENT;

    testrun(1 < full_pages);
    testrun(0 < tail_octets);

    uint8_t dummy = 0;

    generator *g = calloc(1, sizeof(generator));
    testrun(0 != g);

    // a packet across some pages, to see that the generator is fine
    g->full_pages = 3;
    g->tail_octets = 1000;

    ov_format *ogg = ogg_on_generator(g, &dummy);
    testrun(0 != ogg);

    ov_buffer packet = ov_format_payload_read_chunk_nocopy(ogg, 0);
    testrun(3 * FULL_PAGE_CONTENT + 1000 == packet.length);
    testrun('x' == packet.start[0]);
    testrun('x' == packet.start[3 * FULL_PAGE_CONTENT - 1]);
    testrun('y' == packet.start[3 * FULL_PAGE_CONTENT]);
    testrun('y' == packet.start[packet.length - 1]);

    testrun(packet_is(ogg, "end"));
    testrun(no_packet(ogg));

    ogg = ov_format_close(ogg);

    // exactly the largest packet there is
    *g = (generator){
        .full_pages = full_pages,
        .tail_octets = tail_octets,
    };

    ogg = ogg_on_generator(g, &dummy);
    testrun(0 != ogg);

    packet = ov_format_payload_read_chunk_nocopy(ogg, 0);

    testrun(0 != packet.start);
    testrun(MAX_LEN_CHUNK_OCTETS == packet.length);
    testrun('x' == packet.start[0]);
    testrun('x' == packet.start[(size_t)full_pages * FULL_PAGE_CONTENT - 1]);
    testrun('y' == packet.start[(size_t)full_pages * FULL_PAGE_CONTENT]);
    testrun('y' == packet.start[MAX_LEN_CHUNK_OCTETS - 1]);

    testrun(packet_is(ogg, "end"));
    testrun(no_packet(ogg));

    ogg = ov_format_close(ogg);

    /* One octet more: refused, no packet. Its memory is released - the
     * packet behind it is read with the next read. */

    *g = (generator){
        .full_pages = full_pages,
        .tail_octets = tail_octets + 1,
    };

    ogg = ogg_on_generator(g, &dummy);
    testrun(0 != ogg);

    testrun(no_packet(ogg));

    OggIn *in = as_ogg_in(ov_format_get_custom_data(ogg));
    testrun(0 != in);
    testrun(0 == in->chunk);

    testrun(packet_is(ogg, "end"));
    testrun(no_packet(ogg));

    ogg = ov_format_close(ogg);

    free(g);

    return testrun_log_success();
}

/*****************************************************************************
                                     Files
 ****************************************************************************/

static char test_dir[64] = {0};
static char test_file[96] = {0};

static void remove_test_dir(void) {

    if (0 != test_file[0]) {
        unlink(test_file);
        test_file[0] = 0;
    }

    if (0 != test_dir[0]) {
        rmdir(test_dir);
        test_dir[0] = 0;
    }
}

/*----------------------------------------------------------------------------*/

static int test_files(void) {

    /* Written to a file by the encoder, read from the file - as a whole,
     * and cut off */

    char template[] = "/tmp/ov_format_ogg_decode_test.XXXXXX";

    testrun(0 != mkdtemp(template));
    testrun(strlen(template) < sizeof(test_dir));
    strcpy(test_dir, template);

    int len = snprintf(test_file, sizeof(test_file), "%s/stream.ogg", test_dir);
    testrun((0 < len) && ((size_t)len < sizeof(test_file)));

    ov_test_set_exit_hook(remove_test_dir);

    enum { NUM_PACKETS = 40 };

    uint8_t *content[NUM_PACKETS] = {0};
    size_t length[NUM_PACKETS] = {0};

    ov_format_ogg_options options = {
        .chunk_length_ms = 20,
        .samplerate_hz = 48000,
        .stream_serial = 0x0f11e,
        // a page for each packet
        .page_duration_ms = 20,
    };

    ov_format *ogg =
        ov_format_as(ov_format_open(test_file, OV_WRITE), "ogg", &options, 0);
    testrun(0 != ogg);

    for (size_t i = 0; i < NUM_PACKETS; ++i) {

        // some of them larger than a page
        length[i] = (7 == i % 10) ? (70000 + i) : (1 + i * 37);
        content[i] = pattern(length[i], (uint8_t)i);

        ov_buffer packet = {.start = content[i], .length = length[i]};

        testrun((ssize_t)length[i] ==
                ov_format_payload_write_chunk(ogg, &packet));
    }

    ogg = ov_format_close(ogg);
    testrun(0 == ogg);

    struct stat statbuf = {0};
    testrun(0 == stat(test_file, &statbuf));
    testrun(0 < statbuf.st_size);

    // read as it was written, with and without the options
    ov_format_ogg_options *read_options[] = {0, &options};

    for (size_t o = 0; o < 2; ++o) {

        ogg = ogg_on(ov_format_open(test_file, OV_READ), read_options[o]);
        testrun(0 != ogg);

        for (size_t i = 0; i < NUM_PACKETS; ++i) {
            testrun(packet_octets_are(ogg, content[i], length[i]));
        }

        testrun(no_packet(ogg));
        ogg = ov_format_close(ogg);
    }

    /* Cut off within the page of the last packet (behind it there is the
     * last page of the stream, of 27 octets): all packets before it are
     * read, it is not */

    testrun(1000 < length[NUM_PACKETS - 1]);
    testrun(0 == truncate(test_file, statbuf.st_size - 1000));

    ogg = ogg_on(ov_format_open(test_file, OV_READ), 0);
    testrun(0 != ogg);

    for (size_t i = 0; i < NUM_PACKETS - 1; ++i) {
        testrun(packet_octets_are(ogg, content[i], length[i]));
    }

    testrun(no_packet(ogg));
    ogg = ov_format_close(ogg);

    // cut off within its first page
    testrun(0 == truncate(test_file, 20));

    ogg = ogg_on(ov_format_open(test_file, OV_READ), 0);
    testrun(0 != ogg);
    testrun(no_packet(ogg));
    ogg = ov_format_close(ogg);

    // nothing left of it
    testrun(0 == truncate(test_file, 0));

    ogg = ogg_on(ov_format_open(test_file, OV_READ), 0);
    testrun(0 != ogg);
    testrun(no_packet(ogg));
    ogg = ov_format_close(ogg);

    for (size_t i = 0; i < NUM_PACKETS; ++i) {
        free(content[i]);
    }

    // all which was created is removed
    testrun(0 == unlink(test_file));
    test_file[0] = 0;

    testrun(0 == rmdir(test_dir));
    testrun(-1 == stat(test_dir, &statbuf));
    test_dir[0] = 0;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Headers of pages of maximum size each 40 octets, 250 of them and a page:
 * each header let up to 64 kB be read again, without an end */
static void stream_add_bait(stream *s, size_t blocks, uint32_t *sequence) {

    uint8_t bait[40] = {'O', 'g', 'g', 'S'};
    memset(bait + 26, 0xff, sizeof(bait) - 26);
    char const *packet[] = {"x", 0};

    for (size_t i = 0; i < blocks; ++i) {
        for (size_t k = 0; k < 250; ++k) {
            stream_add(s, bait, sizeof(bait));
        }
        stream_add_packets(s, 0, 3, (*sequence)++, packet);
    }
}

static size_t packets_of(ov_format *ogg) {

    size_t packets = 0;
    while (0 != ov_format_payload_read_chunk_nocopy(ogg, 0).start) {
        ++packets;
    }
    return packets;
}

static OggIn *decoder_of(ov_format *ogg) {

    return as_ogg_in(ov_format_get_custom_data(ogg));
}

static int test_resync_budget(void) {

    char const *packets[] = {"found", 0};
    enum { BLOCKS = 100, PAGES = 400 };

    stream s = {0};
    uint32_t sequence = 0;
    uint8_t *content = pattern(FULL_PAGE_CONTENT, 5);
    uint8_t table[255] = {0};
    memset(table, 255, sizeof(table));

    stream_add_packets(&s, FLAG_BOS, 3, sequence++, packets);
    stream_add_bait(&s, BLOCKS, &sequence);
    for (size_t i = 0; i < 2; ++i) {
        stream_add(&s, content, FULL_PAGE_CONTENT);
    }

    ov_format *ogg = ogg_reading(s.data, s.length, 0);
    testrun(0 != ogg);
    const size_t found = packets_of(ogg);
    OggIn *decoder = decoder_of(ogg);
    testrun(0 != decoder);

    testrun(1 < found);
    testrun(found < BLOCKS);
    testrun(decoder->resync.exhausted);
    testrun(decoder->octets_refused);

    const uint64_t limit =
        RESYNC_OCTETS_FREE + RESYNC_OCTETS_PER_READ * s.length;
    testrun(decoder->resync.octets_read <= s.length);
    testrun(decoder->resync.octets_reread <= limit + MAX_LEN_PAGE_OCTETS);

    // it stays at its end, and costs nothing more
    const uint64_t reread = decoder->resync.octets_reread;
    for (size_t i = 0; i < 5; ++i) {
        testrun(no_packet(ogg));
    }
    testrun(reread == decoder->resync.octets_reread);
    testrun(!ov_format_ogg_end_reached(ogg));
    testrun(!ov_format_has_more_data(ogg));
    ogg = ov_format_close(ogg);

    // the loop "while there is more data" ends, with the same packets
    ogg = ogg_reading(s.data, s.length, 0);
    testrun(0 != ogg);
    size_t packets_read = 0;
    for (size_t reads = 0; ov_format_has_more_data(ogg); ++reads) {
        testrun(reads < s.length);
        if (0 != ov_format_payload_read_chunk_nocopy(ogg, 0).start) {
            ++packets_read;
        }
    }
    testrun(found == packets_read);
    ogg = ov_format_close(ogg);
    stream_free(&s);

    /* Damaged, but no attack: large pages, each second one with a wrong
     * octet. All of the others are read, far below the limit. */

    char const *good[] = {"good", 0};
    sequence = 0;
    stream_add_packets(&s, FLAG_BOS, 3, sequence++, packets);

    table[254] = 254; // the packet ends with the page

    for (size_t i = 0; i < PAGES; ++i) {
        size_t at = stream_add_page(&s, 0, 0, -1, 3, sequence++, 255, table,
                                    content);
        s.data[at + 30000] ^= 1;
        stream_add_packets(&s, (PAGES - 1 == i) ? FLAG_EOS : 0, 3, sequence++,
                           good);
    }

    ogg = ogg_reading(s.data, s.length, 0);
    testrun(0 != ogg);
    testrun(PAGES + 1 == packets_of(ogg));
    decoder = decoder_of(ogg);
    testrun(!decoder->resync.exhausted);
    testrun(decoder->resync.octets_read == s.length);
    testrun(decoder->resync.octets_reread <= s.length);
    testrun(!ov_format_ogg_end_reached(ogg)); // (some were refused)
    ogg = ov_format_close(ogg);

    stream_free(&s);
    free(content);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* One line of the log for a search, not for each page refused on the way */
static int test_resync_log(void) {

    char const *packets[] = {"found", 0};
    char path[] = "/tmp/ov_format_ogg_log_XXXXXX";
    int fd = mkstemp(path);
    testrun(0 <= fd);

    stream s = {0};
    uint32_t sequence = 0;
    stream_add_packets(&s, FLAG_BOS, 3, sequence++, packets);
    stream_add_bait(&s, 1, &sequence);
    uint8_t *content = pattern(FULL_PAGE_CONTENT, 5);
    for (size_t i = 0; i < 2; ++i) {
        stream_add(&s, content, FULL_PAGE_CONTENT);
    }
    free(content);

    ov_log_output output = {.filehandle = fd, .format = OV_LOG_TEXT};
    int before = ov_log_set_output(0, 0, OV_LOG_WARNING, output);

    ov_format *ogg = ogg_reading(s.data, s.length, 0);
    ov_buffer first = {0};
    ov_buffer second = {0};
    if (0 != ogg) {
        first = ov_format_payload_read_chunk_nocopy(ogg, 0);
        first.start = (0 != first.start) ? (uint8_t *)"" : 0;
        second = ov_format_payload_read_chunk_nocopy(ogg, 0);
        second.start = (0 != second.start) ? (uint8_t *)"" : 0;
    }

    output.filehandle = (0 <= before) ? before : 1;
    ov_log_set_output(0, 0, OV_LOG_DEBUG, output);
    ov_format_close(ogg);
    stream_free(&s);

    FILE *file = fdopen(fd, "r");
    testrun(0 != file);
    rewind(file);
    size_t lines = 0;
    for (int c = fgetc(file); EOF != c; c = fgetc(file)) {
        lines += ('\n' == c);
    }
    fclose(file);
    testrun(0 == unlink(path));

    testrun(0 != first.start);
    testrun(0 != second.start);
    testrun(1 == lines, "%zu lines", lines);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int tear_down(void) {

    ov_format_registry_clear(0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_format_ogg_decode", set_up, test_ov_format_ogg_i_in_create,
            test_pending, test_decode_base_header, test_decode_segment_table,
            test_check_check_sum, test_get_octets, test_seek_capture_pattern,
            test_read_page_and_next_page, test_skip_continued_segments,
            test_check_new_page, test_gather_chunk,
            test_ov_format_ogg_i_impl_next_chunk, test_packets_and_pages,
            test_sequence_numbers, test_pages_refused, test_truncated_streams,
            test_resync_limits, test_lower_layers, test_oversized_packets,
            test_files, test_resync_budget, test_resync_log, tear_down);

/*----------------------------------------------------------------------------*/
