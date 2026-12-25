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

     \file               ov_mp3_decoder.c
     \date               2026-12-16

     \ingroup            ov_mp3

 **/

#include "../include/ov_mp3_decoder.h"
#include "ov_mp3_internal.h"

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

/* Main data of a frame may start within the ones before */
#define MAX_RESERVOIR 511

/* A tree has one node less than it has codes, all of them have 1378 codes */
#define MAX_NODES 1400

#define NUM_TREES (OV_MP3_NUM_BOOKS + 2)

#define SQRT_1_2 0.70710678118654752440f

#define NO_POSITION 0xff

/*----------------------------------------------------------------------------*/

static pthread_once_t g_once = PTHREAD_ONCE_INIT;

/* The codes as binary trees: the next node by the next bit. Negative: -1 -
 * index of the code. 0: there is no such code, the root is nobody's child. */
static int16_t g_nodes[MAX_NODES][2];
static int16_t g_trees[NUM_TREES];

/* All trees fit MAX_NODES and their codes are prefix free: else no decoder
 * is created */
static bool g_trees_ok = false;

/* Nodes taken by the trees */
static int16_t g_nodes_used = 0;

/*----------------------------------------------------------------------------*/

typedef struct {

    uint8_t const *data;

    /* In bits */
    size_t position;
    size_t end;

} bit_reader;

typedef struct {

    uint16_t part2_3_length;
    uint16_t big_values;
    uint8_t global_gain;
    uint16_t scalefac_compress;

    bool window_switching;
    ov_mp3_block block;
    bool mixed;

    uint8_t table_select[3];
    uint8_t subblock_gain[OV_MP3_WINDOWS];

    /* Bands of the first regions */
    uint8_t region_bands[2];

    bool preflag;
    uint8_t scalefac_scale;
    uint8_t count1_table;

} granule_info;

typedef struct {

    /* MPEG 1 only: the second granule uses scale factors of the first one */
    uint8_t scfsi[OV_MP3_MAX_CHANNELS];

    size_t main_data_begin;
    granule_info granules[OV_MP3_MAX_GRANULES][OV_MP3_MAX_CHANNELS];

} side_info;

/* Properties of a frame all the functions need */
typedef struct {

    size_t rate;
    uint8_t version;
    uint8_t channels;
    size_t granules;

    bool mid_side;
    bool intensity;

} frame_format;

typedef struct {

    uint8_t scalefactors[OV_MP3_MAX_BANDS];

    /* From this value on it is no position of intensity stereo, by band */
    uint8_t illegal[OV_MP3_MAX_BANDS];

    float spectrum[OV_MP3_GRANULE];
    ov_mp3_synthesis synthesis;

} channel_state;

struct ov_mp3_decoder_struct {

    frame_format format;

    channel_state channels[OV_MP3_MAX_CHANNELS];

    uint8_t main_data[MAX_RESERVOIR + OV_MP3_MAX_FRAME_OCTETS];
    size_t main_data_octets;
};

/******************************************************************************
 *                                 BIT STREAM
 ******************************************************************************/

/* (0 behind the end) */
static uint32_t read_bits(bit_reader *reader, size_t num) {

    uint32_t value = 0;

    for (size_t i = 0; i < num; ++i) {

        value <<= 1;

        if (reader->position < reader->end) {
            value |= (reader->data[reader->position / 8] >>
                      (7 - reader->position % 8)) &
                     1u;
        }

        ++reader->position;
    }

    return value;
}

/*----------------------------------------------------------------------------*/

/* @return the root of the tree, -1 if it does not fit MAX_NODES (nodes
 * of it may be set then) or a code is the prefix of another one */
static int16_t add_tree(ov_mp3_code const *codes, size_t num, int16_t *used) {

    if ((*used < 0) || (*used >= MAX_NODES) || (num > INT16_MAX)) return -1;

    const int16_t root = (*used)++;

    for (size_t i = 0; i < num; ++i) {

        if (0 == codes[i].bits) return -1;

        int16_t node = root;

        for (size_t bit = codes[i].bits; bit-- > 1;) {

            int16_t *next = &g_nodes[node][(codes[i].code >> bit) & 1];

            if (0 == *next) {

                if (*used >= MAX_NODES) return -1;
                *next = (*used)++;
            }

            // a code is a prefix of this one
            if (0 > *next) return -1;

            node = *next;
        }

        int16_t *leaf = &g_nodes[node][codes[i].code & 1];

        // the same code twice, or this one a prefix of another one
        if (0 != *leaf) return -1;

        *leaf = (int16_t)(-1 - (int16_t)i);
    }

    return root;
}

/*----------------------------------------------------------------------------*/

static void init_trees(void) {

    int16_t used = 0;
    bool ok = true;

    for (size_t i = 0; i < OV_MP3_NUM_BOOKS; ++i) {

        ov_mp3_book const *book = OV_MP3_BOOKS + i;

        if (0 == book->codes) {
            continue;
        }

        /* (several books have the same codes, but other linbits) */
        g_trees[i] =
            (book->codes == book[-1].codes)
                ? g_trees[i - 1]
                : add_tree(book->codes, (size_t)book->size * book->size, &used);

        if (0 > g_trees[i]) ok = false;
    }

    for (size_t i = 0; i < 2; ++i) {

        g_trees[OV_MP3_NUM_BOOKS + i] =
            add_tree(OV_MP3_QUAD_BOOKS[i], OV_MP3_QUADS, &used);

        if (0 > g_trees[OV_MP3_NUM_BOOKS + i]) ok = false;
    }

    g_nodes_used = used;
    g_trees_ok = ok;
}

/*----------------------------------------------------------------------------*/

/* *code: index of the code read.
 * @return false if the bits are no code of the tree (a tree which is not
 * complete): the data are damaged. The books of MP3 are complete, the check
 * keeps a tree which is not from being read as code 0. */
static bool read_code(bit_reader *reader, size_t tree, size_t *code) {

    int16_t node = g_trees[tree];

    do {
        node = g_nodes[node][read_bits(reader, 1)];
    } while (0 < node);

    if (0 == node) {
        return false;
    }

    *code = (size_t)(-1 - node);
    return true;
}

/******************************************************************************
 *                              SIDE INFORMATION
 ******************************************************************************/

static bool read_granule_info(bit_reader *reader, uint8_t version,
                              granule_info *info) {

    const bool mpeg1 = (OV_MP3_VERSION_1 == version);

    info->part2_3_length = (uint16_t)read_bits(reader, 12);
    info->big_values = (uint16_t)read_bits(reader, 9);
    info->global_gain = (uint8_t)read_bits(reader, 8);
    info->scalefac_compress = (uint16_t)read_bits(reader, mpeg1 ? 4 : 9);
    info->window_switching = (0 != read_bits(reader, 1));

    if (info->window_switching) {

        info->block = (ov_mp3_block)read_bits(reader, 2);
        info->mixed = (0 != read_bits(reader, 1));

        for (size_t i = 0; i < 2; ++i) {
            info->table_select[i] = (uint8_t)read_bits(reader, 5);
        }

        for (size_t i = 0; i < OV_MP3_WINDOWS; ++i) {
            info->subblock_gain[i] = (uint8_t)read_bits(reader, 3);
        }

    } else {

        for (size_t i = 0; i < 3; ++i) {
            info->table_select[i] = (uint8_t)read_bits(reader, 5);
        }

        info->region_bands[0] = (uint8_t)(read_bits(reader, 4) + 1);
        info->region_bands[1] = (uint8_t)(read_bits(reader, 3) + 1);
    }

    info->preflag = mpeg1 && (0 != read_bits(reader, 1));
    info->scalefac_scale = (uint8_t)read_bits(reader, 1);
    info->count1_table = (uint8_t)read_bits(reader, 1);

    return (2 * info->big_values <= OV_MP3_GRANULE) &&
           ((!info->window_switching) || (OV_MP3_BLOCK_LONG != info->block));
}

/*----------------------------------------------------------------------------*/

static bool read_side_info(bit_reader *reader, frame_format const *format,
                           side_info *info) {

    const bool mpeg1 = (OV_MP3_VERSION_1 == format->version);
    const bool mono = (1 == format->channels);

    memset(info, 0, sizeof(*info));

    info->main_data_begin = read_bits(reader, mpeg1 ? 9 : 8);

    if (mpeg1) {

        /* (private bits) */
        read_bits(reader, mono ? 5 : 3);

        for (size_t c = 0; c < format->channels; ++c) {
            info->scfsi[c] = (uint8_t)read_bits(reader, 4);
        }

    } else {
        read_bits(reader, mono ? 1 : 2);
    }

    bool ok = true;

    for (size_t g = 0; g < format->granules; ++g) {
        for (size_t c = 0; c < format->channels; ++c) {
            ok = read_granule_info(reader, format->version,
                                   &info->granules[g][c]) &&
                 ok;
        }
    }

    return ok;
}

/******************************************************************************
 *                                SCALE FACTORS
 ******************************************************************************/

static void read_scalefactors_mpeg1(bit_reader *reader, channel_state *channel,
                                    granule_info const *info,
                                    ov_mp3_bands const *bands, uint8_t scfsi) {

    uint8_t const *bits = OV_MP3_SCALEFACTOR_BITS[info->scalefac_compress];
    uint8_t *factors = channel->scalefactors;

    memset(channel->illegal, 7, sizeof(channel->illegal));

    if (OV_MP3_BLOCK_SHORT == info->block) {

        /* The last 6 short bands with a scale factor are the upper ones */
        const size_t end = bands->num - OV_MP3_WINDOWS;
        const size_t upper = end - 6 * OV_MP3_WINDOWS;

        for (size_t i = 0; i < end; ++i) {
            factors[i] = (uint8_t)read_bits(reader, bits[(i < upper) ? 0 : 1]);
        }

        memset(factors + end, 0, OV_MP3_WINDOWS);
        return;
    }

    /* The bands are in 4 groups, each of them might be shared */
    static const uint8_t groups[] = {0, 6, 11, 16, 21};

    for (size_t group = 0; group < 4; ++group) {

        if (0 != (scfsi & (8 >> group))) {
            continue;
        }

        for (size_t i = groups[group]; i < groups[group + 1]; ++i) {
            factors[i] = (uint8_t)read_bits(reader, bits[(i < 11) ? 0 : 1]);
        }
    }

    factors[OV_MP3_LONG_BANDS_NUM - 1] = 0;
}

/*----------------------------------------------------------------------------*/

/* MPEG 2, ISO 13818-3 2.4.3.2: the bands are in 4 partitions, each of them has
 * a number of bits of its own. */
static void read_scalefactors_mpeg2(bit_reader *reader, channel_state *channel,
                                    granule_info *info,
                                    ov_mp3_bands const *bands, bool intensity) {

    /* By table, and long, short or mixed */
    static const uint8_t partitions[6][3][4] = {
        {{6, 5, 5, 5}, {9, 9, 9, 9}, {6, 9, 9, 9}},
        {{6, 5, 7, 3}, {9, 9, 12, 6}, {6, 9, 12, 6}},
        {{11, 10, 0, 0}, {18, 18, 0, 0}, {15, 18, 0, 0}},
        {{7, 7, 7, 0}, {12, 12, 12, 0}, {6, 15, 12, 0}},
        {{6, 6, 6, 3}, {12, 9, 9, 6}, {6, 12, 9, 6}},
        {{8, 8, 5, 0}, {15, 12, 9, 0}, {6, 18, 9, 0}}};

    size_t value = info->scalefac_compress;
    size_t table = 0;
    size_t bits[4] = {0};

    if (intensity) {

        value /= 2;

        if (value < 180) {
            table = 3;
            bits[0] = value / 36;
            bits[1] = value % 36 / 6;
            bits[2] = value % 6;
        } else if (value < 244) {
            value -= 180;
            table = 4;
            bits[0] = value / 16;
            bits[1] = value / 4 % 4;
            bits[2] = value % 4;
        } else {
            value -= 244;
            table = 5;
            bits[0] = value / 3;
            bits[1] = value % 3;
        }

    } else if (value < 400) {
        bits[0] = value / 16 / 5;
        bits[1] = value / 16 % 5;
        bits[2] = value / 4 % 4;
        bits[3] = value % 4;
    } else if (value < 500) {
        value -= 400;
        table = 1;
        bits[0] = value / 4 / 5;
        bits[1] = value / 4 % 5;
        bits[2] = value % 4;
    } else {
        value -= 500;
        table = 2;
        bits[0] = value / 3;
        bits[1] = value % 3;
        info->preflag = true;
    }

    const size_t kind =
        (OV_MP3_BLOCK_SHORT != info->block) ? 0 : (info->mixed ? 2 : 1);

    size_t band = 0;

    memset(channel->scalefactors, 0, sizeof(channel->scalefactors));
    memset(channel->illegal, NO_POSITION, sizeof(channel->illegal));

    for (size_t i = 0; i < 4; ++i) {

        const size_t end = band + partitions[table][kind][i];

        for (; (band < end) && (band < bands->num); ++band) {
            channel->scalefactors[band] = (uint8_t)read_bits(reader, bits[i]);
            /* (without bits it is 0, hence there is no position at all) */
            channel->illegal[band] = (uint8_t)((1u << bits[i]) - 1);
        }
    }
}

/******************************************************************************
 *                                  SPECTRUM
 ******************************************************************************/

static int32_t read_sign(bit_reader *reader, int32_t value) {
    return ((0 != value) && (0 != read_bits(reader, 1))) ? -value : value;
}

/*----------------------------------------------------------------------------*/

static int32_t read_value(bit_reader *reader, size_t value, uint8_t linbits) {

    if ((0 < linbits) && (OV_MP3_ESCAPE == value)) {
        value += read_bits(reader, linbits);
    }

    return read_sign(reader, (int32_t)value);
}

/*----------------------------------------------------------------------------*/

/* @param end  of the data of this granule
 * @return false if the data are damaged */
static bool read_values(bit_reader *reader, granule_info const *info,
                        size_t rate, ov_mp3_bands const *bands, size_t end,
                        int32_t values[OV_MP3_GRANULE]) {

    const size_t big_values = 2 * (size_t)info->big_values;
    size_t region_end[3] = {0, big_values, big_values};

    if (!info->window_switching) {

        const size_t first = info->region_bands[0];
        const size_t second = first + info->region_bands[1];

        region_end[0] = bands->start[first];
        region_end[1] =
            bands->start[(second < bands->num) ? second : bands->num];

    } else if (OV_MP3_BLOCK_SHORT != info->block) {

        /* 8 long bands for start/stop blocks */
        region_end[0] = bands->start[8];

    } else if (info->mixed) {

        /* Lowest 2 subbands (long): 36 lines at all sample rates (including
         * 3 long bands of 12 at 8000 Hz) */
        region_end[0] = bands->start[bands->num_long];

    } else {

        /* 3 windows of the first 3 short bands */
        region_end[0] = (size_t)9 * OV_MP3_SHORT_BANDS[rate][0];
    }

    memset(values, 0, OV_MP3_GRANULE * sizeof(values[0]));

    size_t line = 0;

    /* The values are read in pairs: line and each limit are even
     * (big_values is, for the bands see ov_mp3_bands_even), so the second
     * value of a pair is below the limit as well, also behind a region
     * without values (book 0), which sets line to its limit. */
    for (size_t region = 0; region < 3; ++region) {

        const size_t limit =
            (region_end[region] < big_values) ? region_end[region] : big_values;

        if (line >= limit) {
            continue;
        }

        const size_t select = info->table_select[region];
        ov_mp3_book const *book = OV_MP3_BOOKS + select;

        if (0 == book->size) {
            return false;
        }

        if (0 == book->codes) {
            line = limit;
            continue;
        }

        for (; line < limit; line += 2) {

            size_t code = 0;
            if (!read_code(reader, select, &code)) {
                return false;
            }

            values[line] = read_value(reader, code / book->size, book->linbits);
            values[line + 1] =
                read_value(reader, code % book->size, book->linbits);

            if (reader->position > end) {
                return false;
            }
        }
    }

    while ((reader->position < end) && (line + 4 <= OV_MP3_GRANULE)) {

        size_t code = 0;
        if (!read_code(reader, OV_MP3_NUM_BOOKS + info->count1_table,
                       &code)) {
            return false;
        }

        for (size_t i = 0; i < 4; ++i) {
            values[line + i] = read_sign(reader, (code >> (3 - i)) & 1);
        }

        /* Some encoders fill up with bits which are no complete code */
        if (reader->position > end) {
            memset(values + line, 0, 4 * sizeof(values[0]));
        }

        line += 4;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* The values in the order they are coded to a spectrum in the same order */
static void dequantize(channel_state *channel, granule_info const *info,
                       ov_mp3_bands const *bands,
                       int32_t const values[OV_MP3_GRANULE]) {

    float const *power = ov_mp3_power_4_3();
    const float scale = (0 == info->scalefac_scale) ? 0.5f : 1.0f;

    for (size_t band = 0; band < bands->num; ++band) {

        float exponent = ((float)info->global_gain - 210) / 4;
        float factor = channel->scalefactors[band];

        if (band >= bands->num_long) {
            exponent -=
                2.0f *
                info->subblock_gain[(band - bands->num_long) % OV_MP3_WINDOWS];
        } else if (info->preflag) {
            factor += OV_MP3_PREEMPHASIS[band];
        }

        const float gain = exp2f(exponent - scale * factor);

        for (size_t i = bands->start[band]; i < bands->start[band + 1]; ++i) {
            const int32_t value = values[i];
            channel->spectrum[i] =
                (0 > value) ? -gain * power[-value] : gain * power[value];
        }
    }
}

/******************************************************************************
 *                                   STEREO
 ******************************************************************************/

/* @return gains of left and right for a position of intensity stereo */
static void intensity_gains(frame_format const *format,
                            granule_info const *right, uint8_t position,
                            float gains[2]) {

    if (OV_MP3_VERSION_1 == format->version) {

        /* tan(position * pi / 12) is the ratio of both: their sum is 1 */
        const double angle = OV_MP3_PI / 12 * position;
        gains[0] = (float)(sin(angle) / (sin(angle) + cos(angle)));
        gains[1] = 1 - gains[0];
        return;
    }

    const int half = (position + 1) / 2; // rounded up
    const float steps = (float)half *
                        ((0 == right->scalefac_compress % 2) ? 0.25f : 0.5f);
    const size_t lower = (0 == position % 2) ? 1 : 0;

    gains[lower] = exp2f(-steps);
    gains[1 - lower] = 1;
}

/*----------------------------------------------------------------------------*/

/* Find the bands above all what the right channel has: these have got positions
 * instead of scale factors.
 *
 * @param middle     position if there is none for the last band
 * @param positions  position for each band, NO_POSITION if there is none */
static void intensity_positions(channel_state const *right,
                                ov_mp3_bands const *bands, uint8_t middle,
                                uint8_t positions[OV_MP3_MAX_BANDS]) {

    /* Whether there is nothing from here on upwards. Short blocks: for each
     * window of its own. The long bands of a mixed one are below all of them */
    bool above[OV_MP3_WINDOWS] = {true, true, true};
    bool silent[OV_MP3_MAX_BANDS] = {false};

    for (size_t band = bands->num; band-- > 0;) {

        const bool is_short = (band >= bands->num_long);
        const size_t window =
            is_short ? (band - bands->num_long) % OV_MP3_WINDOWS : 0;

        if ((!is_short) && (band + 1 == bands->num_long)) {
            above[0] = above[0] && above[1] && above[2];
        }

        for (size_t i = bands->start[band];
             above[window] && (i < bands->start[band + 1]); ++i) {
            above[window] = (FP_ZERO == fpclassify(right->spectrum[i]));
        }

        silent[band] = above[window];

        const uint8_t position = right->scalefactors[band];

        positions[band] = (silent[band] && (position < right->illegal[band]))
                              ? position
                              : NO_POSITION;
    }

    /* The last band has no scale factor: it has the position of the one below
     */
    const size_t last = (bands->num > bands->num_long) ? OV_MP3_WINDOWS : 1;

    for (size_t band = bands->num - last; band < bands->num; ++band) {
        if (silent[band]) {
            positions[band] =
                silent[band - last] ? positions[band - last] : middle;
        }
    }
}

/*----------------------------------------------------------------------------*/

static void decode_stereo(ov_mp3_decoder *self, granule_info const *right,
                          ov_mp3_bands const *bands) {

    frame_format const *format = &self->format;
    float *left_lines = self->channels[0].spectrum;
    float *right_lines = self->channels[1].spectrum;

    uint8_t positions[OV_MP3_MAX_BANDS];
    memset(positions, NO_POSITION, sizeof(positions));

    if (format->intensity) {
        /* (the middle) */
        intensity_positions(self->channels + 1, bands,
                            (OV_MP3_VERSION_1 == format->version) ? 3 : 0,
                            positions);
    }

    for (size_t band = 0; band < bands->num; ++band) {

        const size_t start = bands->start[band];
        const size_t end = bands->start[band + 1];

        if (NO_POSITION != positions[band]) {

            float gains[2] = {0};
            intensity_gains(format, right, positions[band], gains);

            for (size_t i = start; i < end; ++i) {
                right_lines[i] = left_lines[i] * gains[1];
                left_lines[i] *= gains[0];
            }

        } else if (format->mid_side) {

            for (size_t i = start; i < end; ++i) {
                const float mid = left_lines[i] * SQRT_1_2;
                const float side = right_lines[i] * SQRT_1_2;
                left_lines[i] = mid + side;
                right_lines[i] = mid - side;
            }
        }
    }
}

/******************************************************************************
 *                                   FRAMES
 ******************************************************************************/

static void decode_granule(ov_mp3_decoder *self, bit_reader *reader,
                           side_info *side, size_t granule) {

    frame_format const *format = &self->format;
    ov_mp3_bands bands[OV_MP3_MAX_CHANNELS];

    for (size_t c = 0; c < format->channels; ++c) {

        channel_state *channel = self->channels + c;
        granule_info *info = &side->granules[granule][c];
        const size_t end = reader->position + info->part2_3_length;

        ov_mp3_bands_get(bands + c, format->rate,
                         OV_MP3_BLOCK_SHORT == info->block, info->mixed);

        if (OV_MP3_VERSION_1 == format->version) {
            read_scalefactors_mpeg1(reader, channel, info, bands + c,
                                    (0 == granule) ? 0 : side->scfsi[c]);
        } else {
            read_scalefactors_mpeg2(reader, channel, info, bands + c,
                                    format->intensity && (1 == c));
        }

        int32_t values[OV_MP3_GRANULE];

        if ((end > reader->end) || (reader->position > end) ||
            (!read_values(reader, info, format->rate, bands + c, end,
                          values))) {
            memset(values, 0, sizeof(values));
        }

        dequantize(channel, info, bands + c, values);

        reader->position = end;
    }

    /* (no encoder uses it for channels with different bands) */
    if ((2 == format->channels) && (format->mid_side || format->intensity) &&
        (bands[0].num == bands[1].num) &&
        (bands[0].num_long == bands[1].num_long)) {
        decode_stereo(self, &side->granules[granule][1], bands);
    }
}

/*----------------------------------------------------------------------------*/

static void synthesise_granule(ov_mp3_decoder *self, side_info const *side,
                               size_t granule, int16_t *pcm) {

    frame_format const *format = &self->format;

    for (size_t c = 0; c < format->channels; ++c) {

        channel_state *channel = self->channels + c;
        granule_info const *info = &side->granules[granule][c];

        float ordered[OV_MP3_GRANULE];
        float *spectrum = channel->spectrum;

        if (OV_MP3_BLOCK_SHORT == info->block) {

            ov_mp3_bands bands;
            ov_mp3_bands_get(&bands, format->rate, true, info->mixed);

            for (size_t band = 0; band < bands.num; ++band) {

                const size_t start = bands.start[band];
                const size_t width = bands.start[band + 1] - start;

                for (size_t i = 0; i < width; ++i) {
                    ordered[ov_mp3_bands_line(&bands, band, i)] =
                        channel->spectrum[start + i];
                }
            }

            spectrum = ordered;
        }

        ov_mp3_synthesis_pcm(
            &channel->synthesis, spectrum, info->block, info->mixed,
            pcm + granule * OV_MP3_GRANULE * format->channels + c,
            format->channels);
    }
}

/*----------------------------------------------------------------------------*/

static void clear_spectrum(ov_mp3_decoder *self) {

    for (size_t c = 0; c < OV_MP3_MAX_CHANNELS; ++c) {
        memset(self->channels[c].spectrum, 0,
               sizeof(self->channels[c].spectrum));
    }
}

/*----------------------------------------------------------------------------*/

/* Keep the end of the main data, these might belong to the next frame */
static void keep_reservoir(ov_mp3_decoder *self) {

    if (MAX_RESERVOIR < self->main_data_octets) {
        memmove(self->main_data,
                self->main_data + self->main_data_octets - MAX_RESERVOIR,
                MAX_RESERVOIR);
        self->main_data_octets = MAX_RESERVOIR;
    }
}

/*----------------------------------------------------------------------------*/

/* There is room for each frame */
static void decode_frame(ov_mp3_decoder *self, uint8_t const *data,
                         size_t octets, int16_t *pcm) {

    frame_format const *format = &self->format;

    /* (the CRC, if there is one) */
    const size_t header = OV_MP3_HEADER_OCTETS + ((0 == (data[1] & 1)) ? 2 : 0);
    const size_t main_data =
        header + ov_mp3_side_info_octets(format->version, format->channels);

    side_info side = {0};
    bool ok = false;
    size_t begin = self->main_data_octets;

    if (main_data <= octets) {

        bit_reader reader = {
            .data = data, .position = 8 * header, .end = 8 * main_data};

        ok = read_side_info(&reader, format, &side) &&
             (side.main_data_begin <= self->main_data_octets);

        begin -= ok ? side.main_data_begin : 0;

        memcpy(self->main_data + self->main_data_octets, data + main_data,
               octets - main_data);
        self->main_data_octets += octets - main_data;
    }

    if (!ok) {
        memset(&side, 0, sizeof(side));
    }

    bit_reader reader = {.data = self->main_data,
                         .position = 8 * begin,
                         .end = 8 * self->main_data_octets};

    for (size_t g = 0; g < format->granules; ++g) {

        if (ok) {
            decode_granule(self, &reader, &side, g);
        } else {
            clear_spectrum(self);
        }

        synthesise_granule(self, &side, g, pcm);
    }

    keep_reservoir(self);
}

/*----------------------------------------------------------------------------*/

ov_mp3_decoder *ov_mp3_decoder_create(void) {

    ov_mp3_transform_init();
    pthread_once(&g_once, init_trees);

    /* read_values counts on them */
    if (!g_trees_ok || !ov_mp3_bands_even()) {
        return 0;
    }

    return calloc(1, sizeof(ov_mp3_decoder));
}

/*----------------------------------------------------------------------------*/

ov_mp3_decoder *ov_mp3_decoder_free(ov_mp3_decoder *self) {
    free(self);
    return 0;
}

/*----------------------------------------------------------------------------*/

size_t ov_mp3_decoder_decode(ov_mp3_decoder *self, uint8_t const *data,
                             size_t length, int16_t *pcm, size_t capacity) {

    ov_mp3_frame frame = {0};

    if ((0 == self) || (0 == data) || (0 == pcm) ||
        (!ov_mp3_frame_parse(data, length, &frame)) ||
        (capacity < frame.samples * frame.channels)) {
        return 0;
    }

    const size_t rate = ov_mp3_rate_find(frame.sample_rate_hertz);
    const uint8_t extension = (data[3] >> 4) & 0x03;
    const bool joint = (OV_MP3_MODE_JOINT == (data[3] >> 6));

    if ((rate != self->format.rate) ||
        (frame.channels != self->format.channels)) {
        /* Another signal: nothing of the one before belongs to it */
        memset(self, 0, sizeof(*self));
    }

    self->format = (frame_format){
        .rate = rate,
        .version = OV_MP3_RATES[rate].version,
        .channels = frame.channels,
        .granules = frame.samples / OV_MP3_GRANULE,
        .mid_side = joint && (0 != (extension & OV_MP3_EXTENSION_MID_SIDE)),
        .intensity = joint && (0 != (extension & OV_MP3_EXTENSION_INTENSITY)),
    };

    decode_frame(self, data, frame.octets, pcm);
    return frame.samples;
}

/*----------------------------------------------------------------------------*/

size_t ov_mp3_decoder_conceal(ov_mp3_decoder *self, int16_t *pcm,
                              size_t capacity) {

    if ((0 == self) || (0 == pcm)) {
        return 0;
    }

    const size_t samples = self->format.granules * OV_MP3_GRANULE;

    if (capacity < samples * self->format.channels) {
        return 0;
    }

    /* The main data of the frame are missing for the next ones */
    self->main_data_octets = 0;

    const side_info side = {0};

    for (size_t g = 0; g < self->format.granules; ++g) {
        clear_spectrum(self);
        synthesise_granule(self, &side, g, pcm);
    }

    return samples;
}
