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
        @file           ov_format_ogg_opus.h

        @author Michael J. Beer, DLR/GSOC

        OGG Opus (RFC 7845) on top of an OGG format.

        Reading: the first stream of the OGG format is read, whatever its
        serial number. Its first packet must be the ID header ("OpusHead"),
        its second the comment header ("OpusTags"), each read from exactly
        that packet. Only 1 channel (channel mapping family 0) is read: stereo
        and other families are refused (logged), there is nobody who decodes
        them. Major version 0 is read (versions 1 to 15). The pre-skip is not
        applied to the audio: see ov_format_ogg_opus_get_header().

        Writing: each stream gets a random serial number. The headers are
        written with the first audio packet, or when the format is closed:
        a file without audio has both of them. The granule positions count
        the samples (48 kHz) of each packet, from its TOC octet.

        ------------------------------------------------------------------------
*/
#ifndef OV_FORMAT_OGG_OPUS_H
#define OV_FORMAT_OGG_OPUS_H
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

/** Format type identifier string for the Ogg Opus format. */
extern char const *OV_FORMAT_OGG_OPUS_TYPE_STRING;

/** Default number of 48 kHz pre-skip samples written into the OpusHead header. */
extern const uint16_t OV_OGG_OPUS_PRESKIP_SAMPLES;

/*----------------------------------------------------------------------------*/

/** Options and ID header parameters for an Ogg Opus stream. */
typedef struct {

    uint16_t preskip_samples; /**< Number of 48 kHz samples to discard at start. */
    float output_gain_db;     /**< Output gain in dB stored in the OpusHead header. */
    uint32_t samplerate_hz;   /**< Original input sample rate in Hz (informational). */

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
} ov_format_ogg_opus_options;

/*****************************************************************************
                    INSTALL function for the format registry
 ****************************************************************************/

/** Register the Ogg Opus format handler in the given registry (or global if NULL). */
bool ov_format_ogg_opus_install(ov_format_registry *registry);

/**
 * Wrap lower_layer into an OGG format and that one into an OGG Opus format.
 * Both formats are installed in the global registry if they are not yet.
 *
 * @param lower_layer underlying format to wrap (e.g. file or memory format)
 * @param opts 0 for the defaults. Only used for writing.
 * @return the OGG Opus format, to be closed with ov_format_close(). 0 on
 * error: lower_layer still is of the caller then, nothing was written to it
 * (what was read of it when reading is gone).
 */
ov_format *ov_format_ogg_opus_create(ov_format *lower_layer,
                                     ov_format_ogg_opus_options *opts);

/*****************************************************************************
                                OPUS Meta-Infos
 ****************************************************************************/

/**
 * The ID header: of the file which is read, or what is written.
 * The pre-skip (preskip_samples, at 48 kHz) is not applied to the audio
 * read: whoever decodes drops that many samples at the start.
 */
bool ov_format_ogg_opus_get_header(ov_format *self,
                                   ov_format_ogg_opus_options *options);

/*----------------------------------------------------------------------------*/

/**
 * The value of the comment `key`. Keys are case-insensitive (Vorbis
 * comments): "title" finds "TITLE=...".
 */
char const *ov_format_ogg_opus_comment(ov_format *self, char const *key);

/*----------------------------------------------------------------------------*/

/**
 * This function will only succeed as long as no actual payload has been written
 * to the format.
 * This is due to the fact that the comment section must go first into the ogg
 * data and inserting data in the middle of a large file is expensive.
 *
 * Keys must not be empty, and consist of ASCII 0x20 to 0x7D except '='.
 *
 * There may be 4096 comments, and all of them with the vendor string may take
 * 1 MiB: one more is refused, no file with it could be opened again.
 */
bool ov_format_ogg_opus_comment_set(ov_format *self, char const *key,
                                    char const *value);

/*----------------------------------------------------------------------------*/
#ifdef __cplusplus
}
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
