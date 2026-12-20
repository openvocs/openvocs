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

     \file               ov_mp3_quantizer.h
     \date               2026-12-16

     \ingroup            ov_mp3

     \brief              Spectrum of a granule to values, and their Huffman
 codes

 **/

#ifndef ov_mp3_quantizer_h
#define ov_mp3_quantizer_h

#include "ov_mp3_internal.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

/*----------------------------------------------------------------------------*/

#define OV_MP3_NUM_GAINS 256

/* More does not fit into the side information */
#define OV_MP3_MAX_PART_BITS 4095

/* Distance of noise to what is masked, the last one: there is nothing but
 * silence. The less the more bits are needed. */
#define OV_MP3_NUM_LEVELS 256

/* Input: all of it for one channel, in the order it is coded */
typedef struct {

    ov_mp3_bands const *bands;
    ov_mp3_block block;

    float lines[OV_MP3_GRANULE];
    float energy[OV_MP3_MAX_BANDS];
    float threshold[OV_MP3_MAX_BANDS];

    /* |lines| ^ (3 / 4) */
    float compressed[OV_MP3_GRANULE];

    /* By band: at gain_min all values are small enough to be coded, at gain_max
     * all of them are 0 */
    uint8_t gain_min[OV_MP3_MAX_BANDS];
    uint8_t gain_max[OV_MP3_MAX_BANDS];

    /* The weakest bands: all of them together have little of the energy, their
     * noise may be more than wanted if the gain of all of the others would have
     * to be lowered for them */
    bool weak[OV_MP3_MAX_BANDS];

    /* Energy of the noise, -1 if not calculated yet */
    float noise[OV_MP3_MAX_BANDS][OV_MP3_NUM_GAINS];

} ov_mp3_granule;

/* Output: what is written */
typedef struct {

    int16_t values[OV_MP3_GRANULE];

    uint8_t scalefactors[OV_MP3_MAX_BANDS];
    uint8_t scalefactor_bits[4];
    uint16_t scalefac_compress;
    bool large_steps;
    bool preflag;

    uint8_t global_gain;

    /* Lines: pairs end, quads end */
    size_t big_values;
    size_t count1;

    /* Lines: where the second and the third region start */
    size_t region_start[2];

    /* Bands of the first regions */
    uint8_t region_bands[2];

    uint8_t table_select[3];
    uint8_t count1_table;

    /* Scale factors and values, might be more than OV_MP3_MAX_PART_BITS */
    size_t bits;

    /* Energy of the noise */
    float noise;

} ov_mp3_quantized;

/*----------------------------------------------------------------------------*/

/* To be called once before anything else, after ov_mp3_transform_init */
void ov_mp3_quantizer_init(void);

/* Bands, block, lines, energy and threshold are set already */
void ov_mp3_granule_prepare(ov_mp3_granule *self);

/* @param level  less than OV_MP3_NUM_LEVELS
 * @param weak   whether weak bands may get more noise than the level allows,
 *               if their gain is out of reach of the scale factors: this may
 *               save many bits, or cost much of the signal to noise ratio */
void ov_mp3_quantize(ov_mp3_granule *self, uint8_t version, size_t level,
                     bool weak, ov_mp3_quantized *out);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_mp3_quantizer_h */
