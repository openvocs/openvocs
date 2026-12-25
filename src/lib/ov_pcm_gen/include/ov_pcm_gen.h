/***

Copyright   2018, 2020        German Aerospace Center DLR e.V.,
                              German Space Operations Center (GSOC)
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

    This file is part of the openvocs project. http://openvocs.org

***/ /**

     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2018-01-19


    Generator for PCM16S data.
    It generates chunks of PCM data.
    The chunk length is determined by the parameters presented in
    `ov_pcm_gen_config`:

    It's all about an `ov_pcm_gen` struct.
    This contains the function `ov_buffer *generate_frame(self)`:
    * Allocates a new buffer of sufficient length for one PCM chunk
    * Writes a chunk into the buffer
    * returns the buffer, its length (in bytes) is the length of the chunk.
      The caller frees it (ov_buffer_free).

    Currently supported are
    * Artificial sinus waves
    * White noise
    * Replays of files

  */
/*---------------------------------------------------------------------------*/

#ifndef OV_PCM_GEN_H
#define OV_PCM_GEN_H

/*---------------------------------------------------------------------------*/
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <unistd.h>

#include <ov_base/ov_buffer.h>
#include <ov_value/ov_value.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/******************************************************************************
 *
 *  TYPEDEFS
 *
 ******************************************************************************/

/**
 * Common configuration parameters for a PCM generator.
 */
typedef struct {

    /** Output sample rate in Hertz (must be finite and > 0). */
    double sample_rate_hertz;

    /**
     * Frame duration in microseconds, not 0.
     *
     * Each frame contains the same number of samples,
     * round(frame_length_usecs * sample_rate_hertz / 1e6), mono PCM16 in
     * host byte order: the buffer of a frame is twice that number of bytes
     * long. ov_pcm_gen_create refuses a config which yields less than 1 or
     * more than 1,920,000 samples (10 s at 192 kHz).
     *
     * The frame is not cut to the time of the frame: 20000 usecs at
     * 44100 Hz are 882 samples each, at 22050 Hz 441. Some rate and
     * length whose product is no whole number of samples gives frames of
     * the rounded number, and so a little more or less time than asked
     * for, frame after frame. A replayed file wraps around within a frame.
     */
    uint64_t frame_length_usecs;

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
} ov_pcm_gen_config;

/*----------------------------------------------------------------------------*/

/**
 * Abstract PCM16S frame generator interface.
 */
typedef struct ov_pcm_gen {

    /**
     * Produces a new PCM chunk of length defined by ov_pcm_gen_config.
     */
    ov_buffer *(*generate_frame)(struct ov_pcm_gen *self);

    /**
     * Frees the generator instance and all associated resources.
     */
    void *(*free)(void *self);

} ov_pcm_gen;
/* Allocated by the library only: members are appended in later versions. */

/*----------------------------------------------------------------------------*/

/**
 * Supported PCM generator implementation types.
 */
typedef enum {
    OV_SINUSOIDS = -1,    ///< Sinusoid generator; specific arg is ov_pcm_gen_sinusoids
    OV_WHITE_NOISE,       ///< White-noise generator; specific arg is ov_pcm_gen_white_noise
    OV_FROM_FILE,         ///< File replay generator; specific arg is ov_pcm_gen_from_file
    OV_PCM_GEN_TYPE_LAST, ///< Sentinel marking the end of valid generator types
} ov_pcm_gen_type;

/*----------------------------------------------------------------------------*/

/**
 * Largest |frequency_hertz| and |wobble.frequency_disp_hertz| of a sinusoid
 * generator, in multiples of its sample rate: larger ones are refused by
 * ov_pcm_gen_create (any frequency beyond half the rate is an alias of one
 * below it, a huge one only made each sample slow).
 */
#define OV_PCM_GEN_FREQUENCY_MAX_RATES 1e6

/**
 * Parameters for the sinusoid PCM generator (OV_SINUSOIDS).
 *
 * |frequency_hertz| and |wobble.frequency_disp_hertz| are at most
 * OV_PCM_GEN_FREQUENCY_MAX_RATES times the sample rate each.
 */
typedef struct {

    /** Base tone frequency in Hertz. */
    double frequency_hertz;

    /** Optional frequency modulation ("wobble") configuration. */
    struct {

        /** Modulation period in seconds; 0 disables wobbling. */
        double period_secs;
        /** Maximum frequency excursion around frequency_hertz in Hertz. */
        double frequency_disp_hertz;
    } wobble; /**< Optional frequency modulation ("wobble") configuration. */

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
} ov_pcm_gen_sinusoids;

/*----------------------------------------------------------------------------*/

/**
 * Parameters for the file-replay PCM generator (OV_FROM_FILE).
 *
 * The file is read and decoded once, when the generator is created. Its PCM
 * is replayed in a loop.
 *
 * If `codec_config` is 0, the file is raw PCM16, big endian, at the sample
 * rate of the generator.
 * Otherwise, the codec of `codec_config` decodes the file, and the PCM is
 * resampled from the rate of the codec to the one of the generator:
 *
 * - raw, pcm16_signed and G.711: the file is decoded as a whole. raw and
 *   pcm16_signed do not look at `sample_rate_hz` (a warning is logged), their
 *   file has to be at 48000 Hz. For another rate use no codec_config and a
 *   generator at the rate of the file.
 * - mp3: an MP3 file, decoded frame by frame. ID3v2 tags at its start and
 *   whatever is no frame (e.g. an ID3v1 tag) are skipped. The sample rate
 *   and channels of its first frame are used, frames of another sample rate
 *   or channels are skipped as well.
 * - amr_wb: an AMR-WB file in the storage format of RFC 4867 5.3 (starts
 *   with "#!AMR-WB\n"), decoded frame by frame
 * - opus: refused. Opus packets need a container (like Ogg) to be split,
 *   which is not read.
 *
 * Empty files, symbolic links, files the codec cannot decode (e.g. raw PCM16
 * with an odd number of bytes), and files or codecs with more than one
 * channel are refused.
 *
 * The decoded PCM is limited to 128 MiB, and so is the resampled PCM (it
 * is resampled in chunks, whatever its length). A file larger than 128 MiB (raw
 * PCM16 included), or than 64 MiB for G.711, which decodes to twice its
 * size, is refused without being read. MP3 and AMR-WB files yield more than
 * their size: they are read and decoded frame by frame, and refused once
 * their PCM would exceed the limit.
 */
typedef struct {

    /** Path to the regular file to decode and replay. */
    char *file_name;
    /** Optional codec configuration value; NULL selects raw big-endian PCM16. */
    ov_value *codec_config;

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
} ov_pcm_gen_from_file;

/*----------------------------------------------------------------------------*/

/**
 * Parameters for the white-noise PCM generator (OV_WHITE_NOISE).
 *
 * Samples are uniformly distributed within [-max_amplitude, max_amplitude].
 * max_amplitude must not exceed INT16_MAX. 0 yields silence.
 */
typedef struct {

    /** Maximum peak sample amplitude (0..INT16_MAX). */
    uint16_t max_amplitude;

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
} ov_pcm_gen_white_noise;

/******************************************************************************
 *
 *  FUNCTIONS
 *
 ******************************************************************************/

/**
 * Creates a new PCM Generator object.
 * @param type     Generator type (sinusoids, white noise, or file replay)
 * @param config   Common PCM generator configuration
 * @param specific Depending on type, a pointer to ov_pcm_gen_sinusoids,
 * ov_pcm_gen_white_noise or ov_pcm_gen_from_file
 * @return 0 if the type, the config or `specific` is invalid
 */
ov_pcm_gen *ov_pcm_gen_create(ov_pcm_gen_type type, ov_pcm_gen_config config,
                              void *restrict specific);

/*----------------------------------------------------------------------------*/

/**
 * Frees a PCM generator created by ov_pcm_gen_create().
 *
 * @param generator Generator instance to free (NULL is safe).
 * @return Always NULL.
 */
ov_pcm_gen *ov_pcm_gen_free(ov_pcm_gen *generator);

/*----------------------------------------------------------------------------*/

/**
 * Generates the next PCM16S audio frame.
 *
 * @param generator Generator instance.
 * @return Newly allocated ov_buffer containing one PCM16S frame, or NULL on
 * error.
 */
ov_buffer *ov_pcm_gen_generate_frame(ov_pcm_gen *generator);

/*----------------------------------------------------------------------------*/

/**
 * Formats and writes a human-readable summary of a generator configuration.
 *
 * @param out               Output stream (must not be NULL).
 * @param config            Configuration to print (must not be NULL).
 * @param indentation_level Number of leading spaces (must be <= INT_MAX).
 * @return true on success, false on invalid arguments or write failure.
 */
bool ov_pcm_gen_config_print(FILE *out, ov_pcm_gen_config const *config,
                             size_t indentation_level);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_pcm_gen.h */
