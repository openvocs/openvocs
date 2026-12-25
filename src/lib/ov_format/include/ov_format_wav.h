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
        @file           ov_format_wav.h

        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

        ------------------------------------------------------------------------
*/
#ifndef OV_FORMAT_WAV_H
#define OV_FORMAT_WAV_H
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

/** Format type identifier string for the WAV audio format. */
extern char const *OV_FORMAT_WAV_TYPE_STRING;

/*****************************************************************************
                                  WAV options
 ****************************************************************************/

/** WAV audio format tag for uncompressed linear PCM. */
#define OV_FORMAT_WAV_PCM 0x0001

/** WAV audio format tag for G.711 A-law (neither read nor written; only PCM is supported). */
#define OV_FORMAT_WAV_G711_ALAW 0x0006
/** WAV audio format tag for G.711 mu-law (neither read nor written; only PCM is supported). */
#define OV_FORMAT_WAV_G711_MULAW 0x0007

/**
 * The format of the audio.
 *
 * Only PCM is read and written:
 *
 * - format OV_FORMAT_WAV_PCM. A file of format 0xFFFE (extensible) with
 *   the PCM sub-format is read as OV_FORMAT_WAV_PCM.
 * - channels >= 1, samplerate_hz > 0
 * - bitsPerSample 8, 16, 24 or 32
 * - blockAlignmentBytes == channels * bitsPerSample / 8. When writing, 0
 *   calculates it.
 * - the data rate (blockAlignmentBytes * samplerate_hz) fits 32 bits
 *
 * Anything else is refused (and logged) when the format is created.
 * Options 0 when writing: PCM, 1 channel, 16 bit, OV_DEFAULT_SAMPLERATE.
 *
 * Writing: the sizes in the headers are updated (overwritten) with each
 * chunk written. A lower layer which cannot overwrite (ov_format_crypt,
 * ogg, ...) is refused when the format is created: the headers are written
 * to it then, which the caller discards. The warning about a file larger
 * than OV_FORMAT_FILE_READ_MAX_OCTETS is logged only if the lower layer is
 * a file (ov_format_open), whose size the WAV octets are.
 */
typedef struct {

    /** Audio format tag (only OV_FORMAT_WAV_PCM is supported). */
    uint16_t format;

    uint16_t channels;      /**< Number of audio channels (>= 1). */
    uint32_t samplerate_hz; /**< Sample rate in Hz (> 0). */

    uint16_t blockAlignmentBytes; /**< Bytes per sample frame (0 to auto-compute on write). */
    uint16_t bitsPerSample;       /**< Bits per sample (8, 16, 24, or 32). */

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
} ov_format_wav_options;

/*****************************************************************************
                    INSTALL function for the format registry
 ****************************************************************************/

/** Register the WAV format handler in the given registry (or global if NULL). */
bool ov_format_wav_install(ov_format_registry *registry);

/******************************************************************************
                                    Reading
*******************************************************************************/

/**
 * The parameters of the audio, of a format which is read or written.
 */
bool ov_format_wav_get_header(ov_format *fmt, ov_format_wav_options *options);

/**
 * Whether audio is left to be read from the wave format in the stack of
 * `fmt` (`fmt` itself, or a format on top of it, e.g. a codec format).
 *
 * ov_format_has_more_data() on the wave format or a format stacked on it
 * gives the same answer: the wave format tells it when the data chunk is
 * read, it asked the lower layer only before, which still has the chunks
 * behind the data chunk (LIST/INFO e.g.). This one asks the wave format
 * directly, wherever it is in the stack of `fmt`.
 *
 * Only whole frames are audio: a data chunk whose size is no multiple of
 * the block size, or which the file cuts, loses its partial last frame.
 */
bool ov_format_wav_has_more_data(ov_format const *fmt);

/*----------------------------------------------------------------------------*/
#ifdef __cplusplus
}
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
