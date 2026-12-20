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
*/
/**

     \file               ov_mp3_internal.h
     \date               2026-12-16

     \ingroup            ov_mp3

     \brief              What encoder and decoder share

 **/

#ifndef ov_mp3_internal_h
#define ov_mp3_internal_h

#include "../include/ov_mp3_frame.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

/*----------------------------------------------------------------------------*/

#define OV_MP3_PI 3.14159265358979323846

#define OV_MP3_SUBBANDS 32

/* Values of a subband within a granule */
#define OV_MP3_SLOTS 18

/* Samples and frequency lines of a granule, for each channel */
#define OV_MP3_GRANULE (OV_MP3_SUBBANDS * OV_MP3_SLOTS)

#define OV_MP3_MAX_GRANULES 2

/******************************************************************************
 *                                   FRAMES
 ******************************************************************************/

/* Version of MPEG within the header */
#define OV_MP3_VERSION_25 0
#define OV_MP3_VERSION_2 2
#define OV_MP3_VERSION_1 3

/* Channel mode within the header */
#define OV_MP3_MODE_JOINT 1
#define OV_MP3_MODE_MONO 3

/* Mode extension within the header, for joint stereo */
#define OV_MP3_EXTENSION_INTENSITY 1
#define OV_MP3_EXTENSION_MID_SIDE 2

#define OV_MP3_NUM_RATES 9

typedef struct {

    uint32_t hertz;
    uint8_t version;

    /* Index of the rate within the header */
    uint8_t index;

} ov_mp3_rate;

extern const ov_mp3_rate OV_MP3_RATES[OV_MP3_NUM_RATES];

/* @return index within OV_MP3_RATES, OV_MP3_NUM_RATES if there is none */
size_t ov_mp3_rate_find(uint32_t hertz);

/* @return index of the bit rate within the header, 0 if there is none */
uint8_t ov_mp3_bitrate_index(uint8_t version, uint16_t kbps);

/* Octets of the side information, between header and main data */
size_t ov_mp3_side_info_octets(uint8_t version, uint8_t channels);

/******************************************************************************
 *                                   TABLES
 ******************************************************************************/

typedef struct {

    uint8_t bits;
    uint16_t code;

} ov_mp3_code;

typedef struct {

    /* For the values x, y: codes[x * size + y]. 0 if there is no such book */
    ov_mp3_code const *codes;

    /* Values are less than that. If there are linbits, the last one is an
     * escape: so many bits follow, to be added. */
    uint8_t size;
    uint8_t linbits;

} ov_mp3_book;

#define OV_MP3_NUM_BOOKS 32

/* Book 0 has no codes as well: all of the values are 0 */
extern const ov_mp3_book OV_MP3_BOOKS[OV_MP3_NUM_BOOKS];

/* For 4 values of 0 or 1 each, the first one is the highest bit of the index */
#define OV_MP3_QUADS 16

extern const ov_mp3_code *const OV_MP3_QUAD_BOOKS[2];

#define OV_MP3_ESCAPE 15

/* The longest linbits are 13 */
#define OV_MP3_MAX_VALUE (OV_MP3_ESCAPE + 8191)

/*----------------------------------------------------------------------------*/

#define OV_MP3_LONG_BANDS_NUM 22
#define OV_MP3_SHORT_BANDS_NUM 13

/* Width of the scale factor bands. The last one has no scale factor. */
extern const uint8_t OV_MP3_LONG_BANDS[OV_MP3_NUM_RATES][OV_MP3_LONG_BANDS_NUM];
extern const uint8_t OV_MP3_SHORT_BANDS[OV_MP3_NUM_RATES]
                                       [OV_MP3_SHORT_BANDS_NUM];

/* Added to the scale factors if `preflag` is set */
extern const uint8_t OV_MP3_PREEMPHASIS[OV_MP3_LONG_BANDS_NUM];

/* MPEG 1: bits of the scale factors of the lower and the upper bands */
extern const uint8_t OV_MP3_SCALEFACTOR_BITS[16][2];

#define OV_MP3_WINDOWS 3
#define OV_MP3_MAX_BANDS (OV_MP3_SHORT_BANDS_NUM * OV_MP3_WINDOWS)

/* The bands of one granule in the order they are coded */
typedef struct {

    size_t num;

    /* The first ones are of long blocks, behind them there are 3 of short
     * blocks each: one for each window */
    size_t num_long;

    /* Lines in front of each band, and all of them */
    uint16_t start[OV_MP3_MAX_BANDS + 1];

} ov_mp3_bands;

void ov_mp3_bands_get(ov_mp3_bands *bands, size_t rate, bool is_short,
                      bool mixed);

/* Whether each long band, and the 3 short bands a short block starts with,
 * end at an even line for all sample rates. The decoder reads the values in
 * pairs up to these lines and counts on it. */
bool ov_mp3_bands_even(void);

/* Where the line of a band is within the spectrum: the lines of the 3 windows
 * alternate there, as the transform wants to have them */
static inline size_t ov_mp3_bands_line(ov_mp3_bands const *bands, size_t band,
                                       size_t line) {

    if (band < bands->num_long) {
        return bands->start[band] + line;
    }

    const size_t window = (band - bands->num_long) % OV_MP3_WINDOWS;
    return bands->start[band - window] + OV_MP3_WINDOWS * line + window;
}

/*----------------------------------------------------------------------------*/

/* First half of the prototype of the filter bank: a low pass of 512 values,
 * which is symmetric. In units of 1 / 65536. */
#define OV_MP3_PROTOTYPE_HALF 256

extern const int32_t OV_MP3_PROTOTYPE[OV_MP3_PROTOTYPE_HALF + 1];

/******************************************************************************
 *                                  TRANSFORM
 ******************************************************************************/

typedef enum {

    OV_MP3_BLOCK_LONG = 0,
    OV_MP3_BLOCK_START = 1,
    OV_MP3_BLOCK_SHORT = 2,
    OV_MP3_BLOCK_STOP = 3,

} ov_mp3_block;

/* Samples the filter bank looks back */
#define OV_MP3_ANALYSIS_HISTORY 480

typedef struct {

    /* Input of the subbands, the newest one is first */
    float pcm[OV_MP3_ANALYSIS_HISTORY + OV_MP3_GRANULE];

    /* Subband samples of the granule before */
    float previous[OV_MP3_SUBBANDS][OV_MP3_SLOTS];

} ov_mp3_analysis;

typedef struct {

    float overlap[OV_MP3_SUBBANDS][OV_MP3_SLOTS];

    /* Ring of 16 vectors */
    float vectors[16][2 * OV_MP3_SUBBANDS];
    size_t newest;

} ov_mp3_synthesis;

/* To be called once before anything else of the transform, by any thread */
void ov_mp3_transform_init(void);

/* A granule of samples (full scale is 1) to subband samples */
void ov_mp3_analysis_subbands(ov_mp3_analysis *self, float const *pcm,
                              float subbands[OV_MP3_SUBBANDS][OV_MP3_SLOTS]);

/* Subband samples to the spectrum. They are kept for the next granule. */
void ov_mp3_analysis_spectrum(
    ov_mp3_analysis *self, const float subbands[OV_MP3_SUBBANDS][OV_MP3_SLOTS],
    ov_mp3_block block, float *spectrum);

/* A spectrum to a granule of samples. The spectrum is changed.
 * @param mixed  the lowest 2 subbands are a long block, whatever block is
 * @param step   distance of the samples within pcm */
void ov_mp3_synthesis_pcm(ov_mp3_synthesis *self, float *spectrum,
                          ov_mp3_block block, bool mixed, int16_t *pcm,
                          size_t step);

/*----------------------------------------------------------------------------*/

/* i ^ (4 / 3) for 0 .. OV_MP3_MAX_VALUE, valid after ov_mp3_transform_init */
float const *ov_mp3_power_4_3(void);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_mp3_internal_h */
