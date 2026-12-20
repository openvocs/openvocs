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

     \file               ov_amr_wb_pulses.c
     \date               2026-12-16

     \ingroup            ov_amr_wb

 **/

#include "ov_amr_wb_internal.h"

#include <string.h>

/*----------------------------------------------------------------------------*/

const uint8_t OV_AMR_WB_PULSES[OV_AMR_WB_NUM_MODES][4] = {
    {1, 1, 0, 0}, {1, 1, 1, 1}, {2, 2, 2, 2}, {3, 3, 2, 2}, {3, 3, 3, 3},
    {4, 4, 4, 4}, {5, 5, 4, 4}, {6, 6, 6, 6}, {6, 6, 6, 6}};

#define NUM_TRACKS 4

/* Bits for the pulses of a track. From 4 ones on they are sent in 2 parts: the
 * first parts of all tracks, then the second ones. */
static const uint8_t TRACK_BITS[] = {0, 5, 9, 13, 16, 20, 22};
static const uint8_t SECOND_BITS[] = {0, 0, 0, 0, 14, 10, 11};

/*
 * The pulses of a track have no order, that saves bits. All of this works with
 * a position within the track (bits: how many of its bits are to be coded, the
 * others are known) and a sign.
 *
 * half is the uppermost one of these bits: in which half of the positions a
 * pulse is.
 */
#define POSITION_BITS 4
#define SIGN (1 << POSITION_BITS)

/******************************************************************************
 *                                   WRITE
 ******************************************************************************/

static uint32_t pack_1(uint8_t pulse, unsigned bits) {

    const uint32_t mask = (1u << bits) - 1;
    return (pulse & mask) | ((pulse & SIGN) ? 1u << bits : 0);
}

/*----------------------------------------------------------------------------*/

/* One sign only: the order tells whether the other one is the same */
static uint32_t pack_2(uint8_t p, uint8_t q, unsigned bits) {

    const uint32_t mask = (1u << bits) - 1;
    const bool same_sign = 0 == ((p ^ q) & SIGN);
    const bool ascending = (p & mask) <= (q & mask);

    const uint8_t first = (same_sign == ascending) ? p : q;
    const uint8_t second = (same_sign == ascending) ? q : p;

    return ((first & mask) << bits) | (second & mask) |
           ((first & SIGN) ? 1u << (2 * bits) : 0);
}

/*----------------------------------------------------------------------------*/

/* 2 of 3 pulses are always within the same half, these are put first */
static uint32_t pack_pair_first(uint8_t *p, unsigned bits) {

    const uint8_t half = (uint8_t)(1u << (bits - 1));

    if (0 != ((p[0] ^ p[1]) & half)) {

        const size_t other = (0 == ((p[0] ^ p[2]) & half)) ? 1 : 0;
        const uint8_t pulse = p[other];
        p[other] = p[2];
        p[2] = pulse;
    }

    return pack_2(p[0], p[1], bits - 1) |
           ((p[0] & half) ? 1u << (2 * bits - 1) : 0);
}

/*----------------------------------------------------------------------------*/

static uint32_t pack_3(uint8_t const *pulses, unsigned bits) {

    uint8_t p[3] = {pulses[0], pulses[1], pulses[2]};
    const uint32_t pair = pack_pair_first(p, bits);

    return pair | (pack_1(p[2], bits) << (2 * bits));
}

/*----------------------------------------------------------------------------*/

static uint32_t pack_4_simple(uint8_t const *pulses, unsigned bits) {

    uint8_t p[4] = {pulses[0], pulses[1], pulses[2], pulses[3]};
    const uint32_t pair = pack_pair_first(p, bits);

    return pair | (pack_2(p[2], p[3], bits) << (2 * bits));
}

/*----------------------------------------------------------------------------*/

/* Pulses of the lower half first. @return their number */
static size_t split(uint8_t const *pulses, size_t num, unsigned bits,
                    uint8_t *lower, uint8_t *upper) {

    size_t num_lower = 0;

    for (size_t i = 0; i < num; ++i) {

        if (0 == (pulses[i] & (1u << (bits - 1)))) {
            lower[num_lower++] = pulses[i];
        } else {
            upper[i - num_lower] = pulses[i];
        }
    }

    return num_lower;
}

/*----------------------------------------------------------------------------*/

static uint32_t pack_4(uint8_t const *pulses, unsigned bits) {

    uint8_t lower[4] = {0};
    uint8_t upper[4] = {0};

    const unsigned rest = bits - 1;
    const size_t num_lower = split(pulses, 4, bits, lower, upper);

    uint32_t index = 0;

    switch (num_lower) {
    case 0:
        index = (1u << (4 * bits - 3)) | pack_4_simple(upper, rest);
        break;
    case 1:
        index =
            (pack_1(lower[0], rest) << (3 * rest + 1)) | pack_3(upper, rest);
        break;
    case 2:
        index = (pack_2(lower[0], lower[1], rest) << (2 * rest + 1)) |
                pack_2(upper[0], upper[1], rest);
        break;
    case 3:
        index = (pack_3(lower, rest) << bits) | pack_1(upper[0], rest);
        break;
    default:
        index = pack_4_simple(lower, rest);
        break;
    }

    return index | ((uint32_t)(num_lower & 3) << (4 * bits - 2));
}

/*----------------------------------------------------------------------------*/

/* 3 of 5 pulses are always within the same half */
static uint32_t pack_5(uint8_t const *pulses, unsigned bits) {

    uint8_t lower[5] = {0};
    uint8_t upper[5] = {0};

    const size_t num_lower = split(pulses, 5, bits, lower, upper);
    const bool is_upper = num_lower < 3;

    uint8_t const *most = is_upper ? upper : lower;
    uint8_t const *least = is_upper ? lower : upper;
    const size_t num_least = is_upper ? num_lower : 5 - num_lower;

    uint8_t others[2] = {most[3], most[4]};

    for (size_t i = 0; i < num_least; ++i) {
        others[1 - i] = least[i];
    }

    return (is_upper ? 1u << (5 * bits - 1) : 0) |
           (pack_3(most, bits - 1) << (2 * bits + 1)) |
           pack_2(others[0], others[1], bits);
}

/*----------------------------------------------------------------------------*/

static uint32_t pack_6(uint8_t const *pulses, unsigned bits) {

    uint8_t lower[6] = {0};
    uint8_t upper[6] = {0};

    const unsigned rest = bits - 1;
    const size_t num_lower = split(pulses, 6, bits, lower, upper);
    const bool is_upper = num_lower < 3;

    uint8_t const *most = is_upper ? upper : lower;
    uint8_t const *least = is_upper ? lower : upper;
    const size_t num_least = is_upper ? num_lower : 6 - num_lower;

    uint32_t index = is_upper ? 1u << (6 * bits - 5) : 0;

    switch (num_least) {
    case 0:
        index |= (pack_5(most, rest) << bits) | pack_1(most[5], rest);
        break;
    case 1:
        index |= (pack_5(most, rest) << bits) | pack_1(least[0], rest);
        break;
    case 2:
        index |= (pack_4(most, rest) << (2 * rest + 1)) |
                 pack_2(least[0], least[1], rest);
        break;
    default:
        index = (pack_3(lower, rest) << (3 * rest + 1)) | pack_3(upper, rest);
        break;
    }

    return index | ((uint32_t)num_least << (6 * bits - 4));
}

/*----------------------------------------------------------------------------*/

static uint32_t pack(uint8_t const *pulses, size_t num) {

    switch (num) {
    case 1:
        return pack_1(pulses[0], POSITION_BITS);
    case 2:
        return pack_2(pulses[0], pulses[1], POSITION_BITS);
    case 3:
        return pack_3(pulses, POSITION_BITS);
    case 4:
        return pack_4(pulses, POSITION_BITS);
    case 5:
        return pack_5(pulses, POSITION_BITS);
    default:
        return pack_6(pulses, POSITION_BITS);
    }
}

/******************************************************************************
 *                                    READ
 ******************************************************************************/

/* All of them: known are the upper bits of the positions */

static void unpack_1(uint32_t index, unsigned bits, uint8_t known,
                     uint8_t *pulses) {

    const uint32_t mask = (1u << bits) - 1;
    pulses[0] = (uint8_t)(((index & mask) + known) |
                          (((index >> bits) & 1) ? SIGN : 0));
}

/*----------------------------------------------------------------------------*/

static void unpack_2(uint32_t index, unsigned bits, uint8_t known,
                     uint8_t *pulses) {

    const uint32_t mask = (1u << bits) - 1;
    const uint32_t first = (index >> bits) & mask;
    const uint32_t second = index & mask;
    const bool negative = 0 != ((index >> (2 * bits)) & 1);
    const bool same_sign = first <= second;

    pulses[0] = (uint8_t)((first + known) | (negative ? SIGN : 0));
    pulses[1] =
        (uint8_t)((second + known) | ((negative == same_sign) ? SIGN : 0));
}

/*----------------------------------------------------------------------------*/

static uint8_t half_of(uint32_t index, unsigned bit, unsigned bits,
                       uint8_t known) {
    return (uint8_t)(known + (((index >> bit) & 1) << (bits - 1)));
}

/*----------------------------------------------------------------------------*/

static void unpack_3(uint32_t index, unsigned bits, uint8_t known,
                     uint8_t *pulses) {

    unpack_2(index, bits - 1, half_of(index, 2 * bits - 1, bits, known),
             pulses);
    unpack_1(index >> (2 * bits), bits, known, pulses + 2);
}

/*----------------------------------------------------------------------------*/

static void unpack_4_simple(uint32_t index, unsigned bits, uint8_t known,
                            uint8_t *pulses) {

    unpack_2(index, bits - 1, half_of(index, 2 * bits - 1, bits, known),
             pulses);
    unpack_2(index >> (2 * bits), bits, known, pulses + 2);
}

/*----------------------------------------------------------------------------*/

static void unpack_4(uint32_t index, unsigned bits, uint8_t known,
                     uint8_t *pulses) {

    const unsigned rest = bits - 1;
    const uint8_t upper = (uint8_t)(known + (1u << rest));

    switch ((index >> (4 * bits - 2)) & 3) {
    case 0:
        unpack_4_simple(index, rest, half_of(index, 4 * bits - 3, bits, known),
                        pulses);
        break;
    case 1:
        unpack_1(index >> (3 * rest + 1), rest, known, pulses);
        unpack_3(index, rest, upper, pulses + 1);
        break;
    case 2:
        unpack_2(index >> (2 * rest + 1), rest, known, pulses);
        unpack_2(index, rest, upper, pulses + 2);
        break;
    default:
        unpack_3(index >> bits, rest, known, pulses);
        unpack_1(index, rest, upper, pulses + 3);
        break;
    }
}

/*----------------------------------------------------------------------------*/

static void unpack_5(uint32_t index, unsigned bits, uint8_t known,
                     uint8_t *pulses) {

    unpack_3(index >> (2 * bits + 1), bits - 1,
             half_of(index, 5 * bits - 1, bits, known), pulses);
    unpack_2(index, bits, known, pulses + 3);
}

/*----------------------------------------------------------------------------*/

static void unpack_6(uint32_t index, unsigned bits, uint8_t known,
                     uint8_t *pulses) {

    const unsigned rest = bits - 1;
    const uint8_t upper = (uint8_t)(known + (1u << rest));

    /* Where the most and the least of the pulses are */
    const uint8_t most = half_of(index, 6 * bits - 5, bits, known);
    const uint8_t least = (most == known) ? upper : known;

    switch ((index >> (6 * bits - 4)) & 3) {
    case 0:
        unpack_5(index >> bits, rest, most, pulses);
        unpack_1(index, rest, most, pulses + 5);
        break;
    case 1:
        unpack_5(index >> bits, rest, most, pulses);
        unpack_1(index, rest, least, pulses + 5);
        break;
    case 2:
        unpack_4(index >> (2 * rest + 1), rest, most, pulses);
        unpack_2(index, rest, least, pulses + 4);
        break;
    default:
        unpack_3(index >> (3 * rest + 1), rest, known, pulses);
        unpack_3(index, rest, upper, pulses + 3);
        break;
    }
}

/*----------------------------------------------------------------------------*/

static void unpack(uint32_t index, size_t num, uint8_t *pulses) {

    switch (num) {
    case 1:
        unpack_1(index, POSITION_BITS, 0, pulses);
        break;
    case 2:
        unpack_2(index, POSITION_BITS, 0, pulses);
        break;
    case 3:
        unpack_3(index, POSITION_BITS, 0, pulses);
        break;
    case 4:
        unpack_4(index, POSITION_BITS, 0, pulses);
        break;
    case 5:
        unpack_5(index, POSITION_BITS, 0, pulses);
        break;
    default:
        unpack_6(index, POSITION_BITS, 0, pulses);
        break;
    }
}

/******************************************************************************
 *                                 ALL TRACKS
 ******************************************************************************/

/* Mode 0: 2 tracks, 5 bits for the position and one for the sign */
#define TWO_TRACKS_BITS 5

/*----------------------------------------------------------------------------*/

void ov_amr_wb_pulses_write(ov_amr_wb_bits *bits, uint8_t mode,
                            uint8_t const *positions) {

    if (0 == mode) {

        for (size_t t = 0; t < 2; ++t) {
            ov_amr_wb_bits_write(bits,
                                 positions[t] & OV_AMR_WB_NEGATIVE ? 1 : 0, 1);
            ov_amr_wb_bits_write(bits, (positions[t] & 0x3f) / 2,
                                 TWO_TRACKS_BITS);
        }

        return;
    }

    uint32_t index[NUM_TRACKS] = {0};

    for (size_t t = 0; t < NUM_TRACKS; ++t) {

        const size_t num = OV_AMR_WB_PULSES[mode][t];
        uint8_t pulses[6] = {0};

        for (size_t i = 0; i < num; ++i) {

            const uint8_t position = *positions++;
            pulses[i] = (uint8_t)(((position & 0x3f) / NUM_TRACKS) |
                                  ((position & OV_AMR_WB_NEGATIVE) ? SIGN : 0));
        }

        index[t] = pack(pulses, num);
        ov_amr_wb_bits_write(bits, index[t] >> SECOND_BITS[num],
                             TRACK_BITS[num] - SECOND_BITS[num]);
    }

    for (size_t t = 0; t < NUM_TRACKS; ++t) {
        ov_amr_wb_bits_write(bits, index[t],
                             SECOND_BITS[OV_AMR_WB_PULSES[mode][t]]);
    }
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_pulses_read(ov_amr_wb_bits *bits, uint8_t mode, float *code) {

    memset(code, 0, OV_AMR_WB_SUBFRAME * sizeof(*code));

    if (0 == mode) {

        for (size_t t = 0; t < 2; ++t) {
            const bool negative = 0 != ov_amr_wb_bits_read(bits, 1);
            const uint32_t position =
                ov_amr_wb_bits_read(bits, TWO_TRACKS_BITS);
            code[2 * position + t] = negative ? -1 : 1;
        }

        return;
    }

    uint32_t index[NUM_TRACKS] = {0};

    for (size_t t = 0; t < NUM_TRACKS; ++t) {
        const size_t num = OV_AMR_WB_PULSES[mode][t];
        index[t] =
            ov_amr_wb_bits_read(bits, TRACK_BITS[num] - SECOND_BITS[num]);
    }

    for (size_t t = 0; t < NUM_TRACKS; ++t) {

        const size_t num = OV_AMR_WB_PULSES[mode][t];
        uint8_t pulses[6] = {0};

        index[t] = (index[t] << SECOND_BITS[num]) |
                   ov_amr_wb_bits_read(bits, SECOND_BITS[num]);
        unpack(index[t], num, pulses);

        for (size_t i = 0; i < num; ++i) {
            code[(pulses[i] & (SIGN - 1)) * NUM_TRACKS + t] +=
                (pulses[i] & SIGN) ? -1 : 1;
        }
    }
}
