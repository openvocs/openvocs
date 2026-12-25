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
#ifndef ov_format_ogg_internal_h
#define ov_format_ogg_internal_h

#include "../include/ov_format_ogg.h"
#include <inttypes.h>
#include <ov_arch/ov_byteorder.h>
#include <ov_base/ov_buffer.h>
#include <ov_base/ov_chunker.h>
#include <ov_base/ov_crc32.h>
#include <ov_base/ov_random.h>
#include <ov_base/ov_utils.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

static size_t const OFFSET_CRC32 = 22;
static size_t const OFFSET_NUM_SEGMENTS = 26;
static size_t const OFFSET_SEGMENT_TABLE = 27;

typedef struct {

    struct header_type_flags {

        bool continuation : 1;
        bool begin_of_stream : 1;
        bool end_of_stream : 1;

    } flags;

    uint32_t crc32;
    int64_t sample_position;
    uint32_t stream_serial_number;
    uint32_t sequence_number;
    uint8_t num_segments;
    uint8_t segment_table[0xff];

} PageHeader;

#define MAX_LEN_PAGE_OCTETS (0xffff)

typedef struct {

    PageHeader header;
    bool packet_ended;
    uint64_t samples;

    struct {
        uint8_t data[MAX_LEN_PAGE_OCTETS];
        size_t len_octets;
    } bitstream;

} Page;

typedef struct {

    uint64_t samples_per_chunk;
    uint64_t samples_per_page;

    struct {
        bool stream_start : 1;
    };

    uint32_t stream_serial_number;
    uint32_t sequence_number;
    int64_t granule_position;
    int64_t last_granule_position;

} OggParameters;

typedef struct {

    uint32_t magic_bytes;
    ov_chunker *chunker;
    ov_format *lower_format;
    OggParameters parameters;

    /* ended: the stream was ended because the format was readied
     * (ov_format_get_memory()); nothing is written until a new stream is
     * asked for. failed: one of its pages could not be written, for good:
     * no write, no new page, no new stream, and the format is not ready. */
    bool ended;
    bool failed;

    /* Counts the streams begun with ov_format_ogg_new_stream(): a format
     * on top which writes headers to each stream (ogg/opus) sees a new
     * one by it, whatever its serial */
    uint32_t streams;

    Page page;

} OggOut;

typedef struct {

    uint32_t magic_bytes;

    struct {
        uint32_t serial_number;
        bool has_been_set;
        bool start_found;
        bool sequence_known;
        uint32_t next_sequence_number;
    } primary_stream;

    size_t current_segment;
    size_t current_segment_offset;
    bool page_is_new;

    // see ov_format_ogg_end_reached()
    bool end_reached;
    bool octets_refused;

    struct {
        uint8_t *data;
        size_t start;
        size_t end;
        size_t capacity;
    } pending;

    /* What the search for the next page may cost in all, see
     * resync_is_allowed() */
    struct {
        uint64_t octets_read;   // from the lower layer
        uint64_t octets_reread; // put back of pages which were refused
        bool exhausted;         // for good
    } resync;

    ov_buffer *chunk;
    Page page;

} OggIn;

static const uint32_t OGG_OUT_MAGIC_BYTES = 0xaf3f12ff;
static const uint32_t OGG_IN_MAGIC_BYTES = 0xaf3f12f0;

static inline OggOut *as_ogg_out(void *data) {

    if (ov_ptr_valid(data, "Invalid ogg object - 0 pointer") &&
        ov_cond_valid(OGG_OUT_MAGIC_BYTES == ov_magic_u32(data),
                      "Invalid oggout object - invalid magic bytes")) {
        return (OggOut *)data;
    }
    return 0;
}

static inline OggIn *as_ogg_in(void *data) {

    if (ov_ptr_valid(data, "Invalid OggIn object - 0 pointer") &&
        (ov_cond_valid(OGG_IN_MAGIC_BYTES == ov_magic_u32(data),
                       "Invalid OggIn object - magic bytes invalid"))) {
        return (OggIn *)data;
    }
    return 0;
}

static inline uint64_t decode_64(uint8_t const *in) {
    uint64_t u64 = 0;
    memcpy(&u64, in, sizeof(u64));
    return OV_LE64TOH(u64);
}

static inline uint32_t decode_32(uint8_t const *in) {
    uint32_t u32 = 0;
    memcpy(&u32, in, sizeof(u32));
    return OV_LE32TOH(u32);
}

/* Encoder helpers (ov_format_ogg_encode.c) */
bool ov_format_ogg_i_page_clear(Page *page, bool continuation,
                                OggParameters const *params);
OggOut *ov_format_ogg_i_out_create(ov_format *lower_format,
                                   ov_format_ogg_options *options);
OggOut *ov_format_ogg_i_out_free(OggOut *self);
bool ov_format_ogg_i_finish_stream(OggOut *self);
bool ov_format_ogg_i_ready(OggOut *self);
bool ov_format_ogg_i_writable(OggOut const *self);
bool ov_format_ogg_i_flush_page(ov_format *fout, Page *page, bool continuation,
                                OggParameters *params);
ssize_t ov_format_ogg_i_write_packet(ov_format *format, OggOut *out,
                                     ov_buffer const *chunk, uint64_t samples);
ssize_t ov_format_ogg_i_impl_write_chunk(ov_format *format,
                                         ov_buffer const *chunk, void *data);

/* Decoder helpers (ov_format_ogg_decode.c) */
OggIn *ov_format_ogg_i_in_create(ov_format_ogg_options *options);
OggIn *ov_format_ogg_i_in_free(OggIn *self);
ov_buffer ov_format_ogg_i_impl_next_chunk(ov_format *f, size_t requested_bytes,
                                          void *data);
bool ov_format_ogg_i_in_has_unread(OggIn const *self);

/** True if the stream ended as its searches for a page reached their limit */
bool ov_format_ogg_i_in_exhausted(OggIn const *self);

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_format_ogg_internal_h */
