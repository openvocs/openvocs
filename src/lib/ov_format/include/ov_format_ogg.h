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
        @file           ov_format_ogg.h

        @author Michael J. Beer, DLR/GSOC

        Wrapping OGG as an ov_format.

        This OGG implementation does not support stream interleaving when
        writing:
        If you write, only one stream will be written.
        You can stop the current stream and start a new one by
        `ov_format_ogg_new_stream`

        ov_format_get_memory() of an OGG format (or of one stacked on it,
        ogg/opus e.g.) is not a peek: it writes the page which is gathered
        and ends the stream, to return a complete stream. Writes and
        `ov_format_ogg_new_page` are refused afterwards; under plain OGG
        `ov_format_ogg_new_stream` starts another stream, an ogg/opus format
        cannot be written to again. If the end of the stream cannot be
        written, the format fails for good (no memory, no writes).
        ov_format_get_memory() of the memory format BELOW the OGG format
        changes nothing: it returns the pages written so far.

        Each chunk written is one packet. Reading returns the packets of one
        stream (see ov_format_ogg_options), pages of other streams in between
        are skipped.

        Reading is robust against damaged files:

        * A page which is refused (checksum, garbage between pages, a page
          cut off) is skipped: the next page is searched for, the capture
          pattern "OggS" with a page behind it whose checksum fits, up to
          some 256 kB behind. The search is logged. All searches of a stream
          together have a limit as well (16 MiB read again, and 8 octets for
          each one read), far beyond what damage costs: a stream which
          reaches it ends for good, also after
          ov_format_ogg_select_stream(), and ov_format_has_more_data() is
          false then.
        * Packets which are incomplete are dropped (and logged): a packet
          open at the end of a page if the next page of the stream does not
          continue it (continuation flag) or is not the next one (sequence
          number, pages lost), and the rest of a packet at the start of the
          first page read of a stream.

        ------------------------------------------------------------------------
*/
#ifndef OV_FORMAT_OGG_H
#define OV_FORMAT_OGG_H
/*----------------------------------------------------------------------------*/

#include "ov_format.h"
#include "ov_format_registry.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*----------------------------------------------------------------------------*/

/** Format type identifier string for the Ogg container format. */
extern char const *OV_FORMAT_OGG_TYPE_STRING;

/** Default maximum audio duration in milliseconds before an Ogg page is flushed. */
#define OV_FORMAT_OGG_DEFAULT_PAGE_DURATION_MS 1000

/*----------------------------------------------------------------------------*/

/**
 * Reading:
 *
 * Without options (0), the first stream found is read, whatever its serial
 * number. With options, the stream with `stream_serial` is read if
 * `select_stream` is set or `stream_serial` is not 0 (serial 0 is selected
 * with `select_stream`), otherwise the first stream. The stream is selected
 * on any of its pages, not only its BOS page. The other members are not
 * used.
 *
 * Writing:
 *
 * Without options (0): a random serial number, 20 ms chunks of 48 kHz.
 * Options are used as they are, `stream_serial` 0 is a serial number.
 *
 * The granule position of a page is the sum of the samples of all packets
 * which end on it or before, -1 for a page on which no packet ends
 * (RFC 3533). Each chunk written with ov_format_payload_write_chunk() counts
 * chunk_length_ms * samplerate_hz / 1000 samples, use
 * ov_format_ogg_write_packet() for packets of other lengths.
 *
 * A page is finished when it is full (255 segments), or holds
 * `page_duration_ms` of audio (0: OV_FORMAT_OGG_DEFAULT_PAGE_DURATION_MS),
 * whatever comes first. A crash loses no more than that, and a stream which
 * is read while it is written is not later than that. Without a sample rate,
 * only full pages are finished.
 */
typedef struct {

    uint64_t chunk_length_ms; /**< Nominal audio chunk duration in milliseconds. */
    uint64_t samplerate_hz;   /**< Audio sample rate in Hz for granule calculation. */

    uint32_t stream_serial; /**< Logical Ogg bitstream serial number. */

    /** Reading: select the stream `stream_serial`, even if it is 0. */
    bool select_stream;

    /** Writing: maximum audio duration a page holds in ms (0 for default). */
    uint64_t page_duration_ms;

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
} ov_format_ogg_options;

/*****************************************************************************
                    INSTALL function for the format registry
 ****************************************************************************/

/** Register the Ogg format handler in the given registry (or global if NULL). */
bool ov_format_ogg_install(ov_format_registry *registry);

/*----------------------------------------------------------------------------*/

/**
 * Force new Ogg page in same stream.
 * The sample position of the page to be finished can be overwritten by
 * setting `sample_position_old_page` to something greater than -1, the
 * positions of the pages behind count on from it. -1 keeps the position.
 *
 * A position before the one of the page written before is refused: the
 * positions must not go backwards. A page on which no packet ends gets -1
 * whatever the position given.
 */
bool ov_format_ogg_new_page(ov_format *f, int64_t sample_position_old_page);

/**
 * Write one packet which holds `samples` of audio (at the sample rate of the
 * stream, 48 kHz for Opus). Like ov_format_payload_write_chunk() for a
 * packet whose length is not that of the options.
 *
 * @param self the OGG format
 * @param packet packet payload buffer to write
 * @param samples number of audio samples in the packet
 * @return the octets written, -1 on error
 */
ssize_t ov_format_ogg_write_packet(ov_format *self, ov_buffer const *packet,
                                   uint64_t samples);

/**
 * Start a new stream to write to.
 * This implies that the last stream is terminated.
 */
bool ov_format_ogg_new_stream(ov_format *self, uint32_t stream_serial);

/**
 * Select the stream to extract with `next_chunk`.
 * The stream is found on any of its pages, its BOS page is not required.
 * What is left of a packet of a page before is dropped.
 * The selected stream ends with its EOS page.
 */
bool ov_format_ogg_select_stream(ov_format *self, uint32_t stream_serial);

/**
 * Why there is no chunk any more: true if the stream ended with its last page
 * (the one with the EOS flag), and nothing of the file was refused up to
 * there. false if the file was cut off, or if octets which are no valid page
 * were skipped - or the end is not reached yet.
 * @param self a format which reads OGG, or one on top of it (ogg/opus)
 */
bool ov_format_ogg_end_reached(ov_format const *self);

/**
 * The content (all segments) of the page which was read last by a format
 * which reads OGG.
 * @return a pointer into the format, valid until the next chunk is read.
 * No content (start 0) if no page was read yet or on error.
 */
ov_buffer ov_format_ogg_read_page(ov_format *self);

/*----------------------------------------------------------------------------*/
#ifdef __cplusplus
}
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
