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

     \file               ov_mp3_encoder.c
     \date               2026-12-16

     \ingroup            ov_mp3

 **/

#include "../include/ov_mp3_encoder.h"
#include "ov_mp3_model.h"
#include "ov_mp3_quantizer.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

/* MPEG 2.5 is no standard, decoders need not know more */
#define MAX_BITRATE_VERSION_25 64

#define SQRT_1_2 0.70710678118654752440f

/* libmpg123 (1.34) drops a frame if it reads beyond its end, which it does by
 * up to so many bits for each granule and channel but for the last one. This
 * makes a difference only if the last one needs hardly any bits. */
#define READ_AHEAD_BITS 64

/* An attack is looked for within these parts of a granule */
#define PARTS OV_MP3_WINDOWS
#define SLOTS_OF_PART (OV_MP3_SLOTS / PARTS)

/* ... which is that much louder than what was before */
#define ATTACK_RATIO 10.0f

/* ... and is no noise of -70 dB */
#define ATTACK_MIN_ENERGY 1e-6f

/* A part that much quieter than the one before is an attack as well: the end
 * of a signal. In a long block its noise would be spread into the silence
 * after it. Not the end of a syllable: short blocks need many more bits, which
 * low bit rates do not have. */
#define RELEASE_RATIO 1000.0f

/*----------------------------------------------------------------------------*/

typedef struct {

    float pcm[OV_MP3_GRANULE];

    ov_mp3_analysis analysis;

    /* Granule which waits for the next one */
    float subbands[OV_MP3_SUBBANDS][OV_MP3_SLOTS];

    /* Mean energy of the parts of the granules */
    float energy;

    /* Energy of the last part */
    float last;

} channel_state;

struct ov_mp3_encoder_struct {

    ov_mp3_encoder_config config;

    size_t rate;
    uint8_t version;
    uint8_t bitrate_index;

    /* Of a frame */
    size_t granules;

    /* Octets without padding, what is missing to the exact length in units of
     * 1 / sample rate, and the sum of that so far */
    size_t frame_octets;
    uint32_t remainder;
    uint32_t missing;

    /* Lines from here on are not encoded */
    size_t cutoff;

    ov_mp3_model long_model;
    ov_mp3_model short_model;

    channel_state channels[OV_MP3_MAX_CHANNELS];

    /* Samples within pcm of the channels */
    size_t samples;

    /* Is there a granule which waits, and needs it short blocks */
    bool waiting;
    bool is_short;

    /* Is there an attack at the end of the granule which waits */
    bool late_attack;
    ov_mp3_block last_block;

    /* Granules of the next frame, and how many there are yet */
    size_t num_ready;
    ov_mp3_granule ready[OV_MP3_MAX_GRANULES][OV_MP3_MAX_CHANNELS];

    ov_mp3_quantized trial[OV_MP3_MAX_GRANULES][OV_MP3_MAX_CHANNELS];
    ov_mp3_quantized best[OV_MP3_MAX_GRANULES][OV_MP3_MAX_CHANNELS];
    ov_mp3_quantized other[OV_MP3_MAX_GRANULES][OV_MP3_MAX_CHANNELS];
};

/******************************************************************************
 *                                   BLOCKS
 ******************************************************************************/

/* @param attacks  set for parts of the granule with an attack */
static void find_attacks(channel_state *channel,
                         const float subbands[OV_MP3_SUBBANDS][OV_MP3_SLOTS],
                         bool attacks[PARTS]) {

    for (size_t part = 0; part < PARTS; ++part) {

        float energy = 0;

        /* Not the lowest band: these are no sharp attacks */
        for (size_t band = 1; band < OV_MP3_SUBBANDS; ++band) {
            for (size_t i = 0; i < SLOTS_OF_PART; ++i) {
                const float value = subbands[band][part * SLOTS_OF_PART + i];
                energy += value * value;
            }
        }

        if ((ATTACK_MIN_ENERGY < energy) &&
            (ATTACK_RATIO * channel->energy < energy)) {
            attacks[part] = true;
        }

        if ((ATTACK_MIN_ENERGY < channel->last) &&
            (RELEASE_RATIO * energy < channel->last)) {
            attacks[part] = true;
        }

        channel->energy = 0.6f * channel->energy + 0.4f * energy;
        channel->last = energy;
    }
}

/*----------------------------------------------------------------------------*/

/* Between long and short blocks there has to be one of start or stop */
static ov_mp3_block next_block(ov_mp3_block last, bool is_short,
                               bool next_is_short) {

    const bool after_short = (OV_MP3_BLOCK_SHORT == last);

    if (is_short || (after_short && next_is_short)) {
        return OV_MP3_BLOCK_SHORT;
    }

    if (next_is_short) {
        return OV_MP3_BLOCK_START;
    }

    return after_short ? OV_MP3_BLOCK_STOP : OV_MP3_BLOCK_LONG;
}

/*----------------------------------------------------------------------------*/

/* The granule which waits to a spectrum, in the order it is coded */
static void transform(ov_mp3_encoder *self, ov_mp3_block block) {

    ov_mp3_model const *model =
        (OV_MP3_BLOCK_SHORT == block) ? &self->short_model : &self->long_model;

    for (size_t c = 0; c < self->config.channels; ++c) {

        float spectrum[OV_MP3_GRANULE];
        channel_state *channel = self->channels + c;
        ov_mp3_granule *granule = &self->ready[self->num_ready][c];

        ov_mp3_analysis_spectrum(&channel->analysis, channel->subbands, block,
                                 spectrum);

        memset(spectrum + self->cutoff, 0,
               (OV_MP3_GRANULE - self->cutoff) * sizeof(float));

        granule->block = block;
        granule->bands = &model->bands;

        for (size_t band = 0; band < model->bands.num; ++band) {

            const size_t start = model->bands.start[band];
            const size_t width = model->bands.start[band + 1] - start;

            for (size_t i = 0; i < width; ++i) {
                granule->lines[start + i] =
                    spectrum[ov_mp3_bands_line(&model->bands, band, i)];
            }
        }

        ov_mp3_model_thresholds(model, granule->lines, granule->energy,
                                granule->threshold);
    }
}

/******************************************************************************
 *                                   STEREO
 ******************************************************************************/

/* Middle and side instead of left and right, if that needs less bits.
 * @return whether it does: the granules have been changed then */
static bool choose_mid_side(ov_mp3_encoder *self) {

    if (2 != self->config.channels) {
        return false;
    }

    float demand[2] = {0};
    float energy[OV_MP3_MAX_GRANULES][2][OV_MP3_MAX_BANDS] = {0};

    for (size_t g = 0; g < self->granules; ++g) {

        ov_mp3_granule *left = &self->ready[g][0];
        ov_mp3_granule *right = &self->ready[g][1];
        ov_mp3_bands const *bands = left->bands;

        float threshold[OV_MP3_MAX_BANDS] = {0};

        for (size_t band = 0; band < bands->num; ++band) {

            for (size_t i = bands->start[band]; i < bands->start[band + 1];
                 ++i) {
                const float mid = (left->lines[i] + right->lines[i]) * SQRT_1_2;
                const float side =
                    (left->lines[i] - right->lines[i]) * SQRT_1_2;
                energy[g][0][band] += mid * mid;
                energy[g][1][band] += side * side;
            }

            /* Noise of both is heard in both channels */
            threshold[band] =
                fminf(left->threshold[band], right->threshold[band]);
        }

        demand[0] +=
            ov_mp3_model_demand(bands, left->energy, left->threshold) +
            ov_mp3_model_demand(bands, right->energy, right->threshold);
        demand[1] += ov_mp3_model_demand(bands, energy[g][0], threshold) +
                     ov_mp3_model_demand(bands, energy[g][1], threshold);
    }

    if (demand[1] >= demand[0]) {
        return false;
    }

    for (size_t g = 0; g < self->granules; ++g) {

        ov_mp3_granule *mid = &self->ready[g][0];
        ov_mp3_granule *side = &self->ready[g][1];

        for (size_t i = 0; i < OV_MP3_GRANULE; ++i) {
            const float left = mid->lines[i];
            const float right = side->lines[i];
            mid->lines[i] = (left + right) * SQRT_1_2;
            side->lines[i] = (left - right) * SQRT_1_2;
        }

        for (size_t band = 0; band < mid->bands->num; ++band) {
            const float threshold =
                fminf(mid->threshold[band], side->threshold[band]);
            mid->threshold[band] = threshold;
            side->threshold[band] = threshold;
            mid->energy[band] = energy[g][0][band];
            side->energy[band] = energy[g][1][band];
        }
    }

    return true;
}

/******************************************************************************
 *                                 BIT STREAM
 ******************************************************************************/

typedef struct {

    /* Has been set to 0 */
    uint8_t *data;

    /* In bits */
    size_t position;

} bit_writer;

/*----------------------------------------------------------------------------*/

static void write_bits(bit_writer *writer, size_t value, size_t num) {

    while (0 < num) {

        const size_t free_bits = 8 - writer->position % 8;
        const size_t part = (num < free_bits) ? num : free_bits;
        const size_t bits = (value >> (num - part)) & ((1u << part) - 1);

        writer->data[writer->position / 8] |=
            (uint8_t)(bits << (free_bits - part));

        writer->position += part;
        num -= part;
    }
}

/*----------------------------------------------------------------------------*/

static void write_side_info(bit_writer *writer, uint8_t version,
                            ov_mp3_block block, ov_mp3_quantized const *part) {

    const bool mpeg1 = (OV_MP3_VERSION_1 == version);

    write_bits(writer, part->bits, 12);
    write_bits(writer, part->big_values / 2, 9);
    write_bits(writer, part->global_gain, 8);
    write_bits(writer, part->scalefac_compress, mpeg1 ? 4 : 9);

    if (OV_MP3_BLOCK_LONG == block) {

        write_bits(writer, 0, 1);

        for (size_t i = 0; i < 3; ++i) {
            write_bits(writer, part->table_select[i], 5);
        }

        write_bits(writer, part->region_bands[0] - 1u, 4);
        write_bits(writer, part->region_bands[1] - 1u, 3);

    } else {

        /* ... not mixed, 2 regions, no gains of the windows */
        write_bits(writer, 1, 1);
        write_bits(writer, block, 2);
        write_bits(writer, 0, 1);
        write_bits(writer, part->table_select[0], 5);
        write_bits(writer, part->table_select[1], 5);
        write_bits(writer, 0, 9);
    }

    if (mpeg1) {
        write_bits(writer, part->preflag ? 1 : 0, 1);
    }

    write_bits(writer, part->large_steps ? 1 : 0, 1);
    write_bits(writer, part->count1_table, 1);
}

/*----------------------------------------------------------------------------*/

static void write_scalefactors(bit_writer *writer, ov_mp3_bands const *bands,
                               ov_mp3_quantized const *part) {

    static const uint8_t ends[2][4] = {{6, 11, 16, 21}, {9, 18, 27, 36}};

    const bool is_short = (0 == bands->num_long);
    size_t band = 0;

    for (size_t i = 0; i < 4; ++i) {
        for (; band < ends[is_short ? 1 : 0][i]; ++band) {
            write_bits(writer, part->scalefactors[band],
                       part->scalefactor_bits[i]);
        }
    }
}

/*----------------------------------------------------------------------------*/

static void write_sign(bit_writer *writer, int16_t value, float line) {

    if (0 != value) {
        write_bits(writer, signbit(line) ? 1 : 0, 1);
    }
}

/*----------------------------------------------------------------------------*/

static void write_values(bit_writer *writer, float const *lines,
                         ov_mp3_quantized const *part) {

    int16_t const *values = part->values;

    for (size_t i = 0; i < part->big_values; i += 2) {

        const size_t region = (i < part->region_start[0])   ? 0
                              : (i < part->region_start[1]) ? 1
                                                            : 2;
        ov_mp3_book const *book = OV_MP3_BOOKS + part->table_select[region];

        if (0 == book->codes) {
            continue;
        }

        size_t index = 0;

        for (size_t k = i; k < i + 2; ++k) {
            const size_t value = (size_t)values[k];
            index = index * book->size +
                    ((value < book->size) ? value : book->size - 1u);
        }

        write_bits(writer, book->codes[index].code, book->codes[index].bits);

        for (size_t k = i; k < i + 2; ++k) {

            if ((0 < book->linbits) && (OV_MP3_ESCAPE <= values[k])) {
                write_bits(writer, (size_t)(values[k] - OV_MP3_ESCAPE),
                           book->linbits);
            }

            write_sign(writer, values[k], lines[k]);
        }
    }

    for (size_t i = part->big_values; i < part->count1; i += 4) {

        size_t index = 0;

        for (size_t k = i; k < i + 4; ++k) {
            index = 2 * index + (size_t)values[k];
        }

        ov_mp3_code const *code = OV_MP3_QUAD_BOOKS[part->count1_table] + index;
        write_bits(writer, code->code, code->bits);

        for (size_t k = i; k < i + 4; ++k) {
            write_sign(writer, values[k], lines[k]);
        }
    }
}

/*----------------------------------------------------------------------------*/

/* The least level at which granule g, all of its channels, needs no more than
 * `share` bits (the last level, silence, always does) */
static size_t fair_level(ov_mp3_encoder *self, size_t g, size_t share,
                         bool weak) {

    size_t low = 0;
    size_t high = OV_MP3_NUM_LEVELS - 1;

    while (low < high) {

        const size_t level = (low + high) / 2;

        size_t bits = 0;
        bool fits = true;

        for (size_t c = 0; fits && (c < self->config.channels); ++c) {

            ov_mp3_quantized *part = &self->trial[g][c];
            ov_mp3_quantize(&self->ready[g][c], self->version, level, weak,
                            part);

            bits += part->bits;
            fits = (part->bits <= OV_MP3_MAX_PART_BITS) && (bits <= share);
        }

        if (fits) {
            high = level;
        } else {
            low = level + 1;
        }
    }

    return low;
}

/*----------------------------------------------------------------------------*/

/* The bits of a granule do not always go down with the level, but jump where
 * the gain of all bands is lowered for one: at the common level, there might
 * be bits left. Each granule and channel gets a lower level of its own then,
 * as long as there are. */
static void fill_frame(ov_mp3_encoder *self, size_t available, size_t level,
                       size_t const most[OV_MP3_MAX_GRANULES], bool weak) {

    const size_t channels = self->config.channels;
    size_t total = 0;

    for (size_t g = 0; g < self->granules; ++g) {
        for (size_t c = 0; c < channels; ++c) {
            total += self->best[g][c].bits;
        }
    }

    for (size_t g = 0; g < self->granules; ++g) {
        for (size_t c = 0; c < channels; ++c) {

            ov_mp3_quantized *best = &self->best[g][c];

            /* (with room for the read ahead of any part) */
            if (total + READ_AHEAD_BITS >= available) {
                return;
            }

            const size_t room =
                available - READ_AHEAD_BITS - total + best->bits;
            ov_mp3_quantized *part = &self->trial[g][c];

            size_t low = 0;
            size_t high = (level < most[g]) ? level : most[g];

            while (low < high) {

                const size_t middle = (low + high) / 2;
                ov_mp3_quantize(&self->ready[g][c], self->version, middle, weak,
                                part);

                if ((part->bits <= room) &&
                    (part->bits <= OV_MP3_MAX_PART_BITS)) {
                    high = middle;
                } else {
                    low = middle + 1;
                }
            }

            ov_mp3_quantize(&self->ready[g][c], self->version, low, weak, part);

            if ((part->bits <= room) && (part->bits <= OV_MP3_MAX_PART_BITS) &&
                (part->noise < best->noise)) {
                total = total - best->bits + part->bits;
                *best = *part;
            }
        }
    }
}

/*----------------------------------------------------------------------------*/

/* All granules and channels get the same distance between their noise and what
 * is masked: the least one there are enough bits for. But no granule gets a
 * larger one than its share of the frame would give it: bits a granule does not
 * need (silence) go to the other one, bits it needs are not taken by it. A
 * granule of short blocks of a tone needs several times the bits of one of
 * long blocks for the same distance - with the same distance for both, the
 * granule after an attack got a few hundred bits, and its noise was 30 dB
 * above the one of the frames around it. (The channels of a granule share
 * their bits as before: middle and side need very different ones.)
 *
 * @return energy of the noise of all granules and channels */
static float search_frame(ov_mp3_encoder *self, size_t available, bool weak) {

    const size_t channels = self->config.channels;

    /* With its share each granule fits (see fits below) */
    const size_t reserved = READ_AHEAD_BITS * (self->granules * channels - 1);
    const size_t share =
        (available > reserved) ? (available - reserved) / self->granules : 0;

    size_t most[OV_MP3_MAX_GRANULES] = {0};

    for (size_t g = 0; g < self->granules; ++g) {
        most[g] = (1 == self->granules) ? OV_MP3_NUM_LEVELS - 1
                                        : fair_level(self, g, share, weak);
    }

    size_t low = 0;
    size_t high = OV_MP3_NUM_LEVELS;

    while (low < high) {

        /* (silence always fits: it has no bits) */
        const size_t level = (low + high) / 2;

        size_t bits = 0;
        bool fits = true;

        for (size_t g = 0; fits && (g < self->granules); ++g) {
            for (size_t c = 0; fits && (c < channels); ++c) {

                ov_mp3_quantized *part = &self->trial[g][c];
                ov_mp3_quantize(&self->ready[g][c], self->version,
                                (level < most[g]) ? level : most[g], weak,
                                part);

                const bool last =
                    (g + 1 == self->granules) && (c + 1 == channels);

                bits += part->bits;
                fits = (part->bits <= OV_MP3_MAX_PART_BITS) &&
                       ((0 == bits) ||
                        (bits + (last ? 0 : READ_AHEAD_BITS) <= available));
            }
        }

        if (fits) {
            memcpy(self->best, self->trial, sizeof(self->best));
            high = level;
        } else {
            low = level + 1;
        }
    }

    /* (the last level always fits) */
    fill_frame(self, available,
               (high < OV_MP3_NUM_LEVELS) ? high : OV_MP3_NUM_LEVELS - 1, most,
               weak);

    float noise = 0;

    for (size_t g = 0; g < self->granules; ++g) {
        for (size_t c = 0; c < channels; ++c) {
            noise += self->best[g][c].noise;
        }
    }

    return noise;
}

/*----------------------------------------------------------------------------*/

/* Weak bands with more noise than wanted (see ov_mp3_quantize) save bits for
 * all of the others where they are next to tones, but where a signal starts or
 * stops within a granule their noise is spread over all of it, into the
 * silence: of both, the one with less noise */
static void quantize_frame(ov_mp3_encoder *self, size_t available) {

    const float noise = search_frame(self, available, false);
    memcpy(self->other, self->best, sizeof(self->other));

    if (noise <= search_frame(self, available, true)) {
        memcpy(self->best, self->other, sizeof(self->best));
    }
}

/*----------------------------------------------------------------------------*/

/* @return octets of the frame */
static size_t write_frame(ov_mp3_encoder *self, uint8_t *output) {

    const size_t channels = self->config.channels;
    const bool mono = (1 == channels);
    const bool mpeg1 = (OV_MP3_VERSION_1 == self->version);

    size_t octets = self->frame_octets;
    bool padding = false;

    self->missing += self->remainder;

    if (self->missing >= self->config.sample_rate_hertz) {
        self->missing -= self->config.sample_rate_hertz;
        padding = true;
        ++octets;
    }

    const bool mid_side = choose_mid_side(self);

    for (size_t g = 0; g < self->granules; ++g) {
        for (size_t c = 0; c < channels; ++c) {
            ov_mp3_granule_prepare(&self->ready[g][c]);
        }
    }

    const size_t main_data =
        OV_MP3_HEADER_OCTETS +
        ov_mp3_side_info_octets(self->version, self->config.channels);

    quantize_frame(self, 8 * (octets - main_data));

    memset(output, 0, octets);

    output[0] = 0xff;
    output[1] = (uint8_t)(0xe0 | (self->version << 3) | 0x03);
    output[2] =
        (uint8_t)((self->bitrate_index << 4) |
                  (OV_MP3_RATES[self->rate].index << 2) | (padding ? 0x02 : 0));
    output[3] = (uint8_t)(((mono ? OV_MP3_MODE_MONO : OV_MP3_MODE_JOINT) << 6) |
                          ((mid_side ? OV_MP3_EXTENSION_MID_SIDE : 0) << 4));

    bit_writer side = {.data = output, .position = 8 * OV_MP3_HEADER_OCTETS};
    bit_writer main = {.data = output, .position = 8 * main_data};

    /* The main data start here, some private bits, and no scale factors are
     * shared */
    if (mpeg1) {
        write_bits(&side, 0, 9 + (mono ? 5 : 3) + 4 * channels);
    } else {
        write_bits(&side, 0, 8 + channels);
    }

    for (size_t g = 0; g < self->granules; ++g) {
        for (size_t c = 0; c < channels; ++c) {

            ov_mp3_granule const *granule = &self->ready[g][c];
            ov_mp3_quantized const *part = &self->best[g][c];

            write_side_info(&side, self->version, granule->block, part);
            write_scalefactors(&main, granule->bands, part);
            write_values(&main, granule->lines, part);
        }
    }

    return octets;
}

/******************************************************************************
 *                                   ENCODER
 ******************************************************************************/

/* A granule of pcm is complete.
 * @return octets of the frame if it got complete, else 0 */
static size_t encode_granule(ov_mp3_encoder *self, uint8_t *output) {

    const size_t channels = self->config.channels;

    float subbands[OV_MP3_MAX_CHANNELS][OV_MP3_SUBBANDS][OV_MP3_SLOTS];
    bool attacks[PARTS] = {false};

    for (size_t c = 0; c < channels; ++c) {

        channel_state *channel = self->channels + c;

        ov_mp3_analysis_subbands(&channel->analysis, channel->pcm, subbands[c]);

        /* (both have the same kind of blocks) */
        find_attacks(channel, subbands[c], attacks);
    }

    /* Short blocks start in the middle of the last third of the granule before:
     * an attack within the last part belongs to the next one */
    const bool is_short = attacks[0] || attacks[1] || self->late_attack;
    size_t octets = 0;

    if (self->waiting) {

        const ov_mp3_block block =
            next_block(self->last_block, self->is_short, is_short);

        transform(self, block);
        self->last_block = block;
        ++self->num_ready;
    }

    if (self->granules == self->num_ready) {
        octets = write_frame(self, output);
        self->num_ready = 0;
    }

    for (size_t c = 0; c < channels; ++c) {
        memcpy(self->channels[c].subbands, subbands[c], sizeof(subbands[c]));
    }

    self->waiting = true;
    self->is_short = is_short;
    self->late_attack = attacks[PARTS - 1];

    return octets;
}

/*----------------------------------------------------------------------------*/

/* With few bits it is better to have no high frequencies than to have noise */
static size_t cutoff_line(ov_mp3_encoder_config config) {

    const double kbps = (double)config.bitrate_kbps / config.channels;
    const double hertz = fmin(20000, 3500 + 140 * kbps);

    return (size_t)fmin(OV_MP3_GRANULE,
                        hertz * 2 * OV_MP3_GRANULE / config.sample_rate_hertz);
}

/*----------------------------------------------------------------------------*/

bool ov_mp3_encoder_config_valid(ov_mp3_encoder_config config) {

    return (0 < config.channels) && (OV_MP3_MAX_CHANNELS >= config.channels) &&
           (0 < ov_mp3_frame_octets(config.sample_rate_hertz,
                                    config.bitrate_kbps)) &&
           ((16000 <= config.sample_rate_hertz) ||
            (MAX_BITRATE_VERSION_25 >= config.bitrate_kbps));
}

/*----------------------------------------------------------------------------*/

ov_mp3_encoder *ov_mp3_encoder_create(ov_mp3_encoder_config config) {

    if (!ov_mp3_encoder_config_valid(config)) {
        return 0;
    }

    ov_mp3_transform_init();
    ov_mp3_quantizer_init();

    ov_mp3_encoder *self = calloc(1, sizeof(ov_mp3_encoder));

    if (0 == self) {
        return 0;
    }

    const uint32_t hertz = config.sample_rate_hertz;
    const size_t samples = ov_mp3_frame_samples(hertz);

    self->config = config;
    self->rate = ov_mp3_rate_find(hertz);
    self->version = OV_MP3_RATES[self->rate].version;
    self->bitrate_index =
        ov_mp3_bitrate_index(self->version, config.bitrate_kbps);
    self->granules = samples / OV_MP3_GRANULE;
    self->frame_octets = ov_mp3_frame_octets(hertz, config.bitrate_kbps);
    self->remainder = (uint32_t)(samples / 8 * config.bitrate_kbps * 1000 -
                                 self->frame_octets * hertz);
    self->cutoff = cutoff_line(config);

    ov_mp3_model_init(&self->long_model, self->rate, false);
    ov_mp3_model_init(&self->short_model, self->rate, true);

    return self;
}

/*----------------------------------------------------------------------------*/

ov_mp3_encoder *ov_mp3_encoder_free(ov_mp3_encoder *self) {
    free(self);
    return 0;
}

/*----------------------------------------------------------------------------*/

bool ov_mp3_encoder_encode(ov_mp3_encoder *self, int16_t const *pcm,
                           size_t samples, uint8_t *output, size_t capacity,
                           size_t *octets) {

    if ((0 == self) || (0 == pcm) || (0 == output) || (0 == octets)) {
        return false;
    }

    if (samples > SIZE_MAX - self->samples) {
        return false;
    }

    /* Nothing may change if there is an error: calculate what is to come */
    const size_t complete = (self->samples + samples) / OV_MP3_GRANULE;
    const size_t waiting = (self->waiting || (0 == complete)) ? 0 : 1;
    const size_t frames =
        (self->num_ready + complete - waiting) / self->granules;

    if (capacity / (self->frame_octets + 1) < frames) {
        return false;
    }

    const size_t channels = self->config.channels;
    size_t written = 0;

    for (size_t i = 0; i < samples; ++i) {

        for (size_t c = 0; c < channels; ++c) {
            self->channels[c].pcm[self->samples] =
                (float)pcm[i * channels + c] / 32768;
        }

        ++self->samples;

        if (OV_MP3_GRANULE == self->samples) {
            written += encode_granule(self, output + written);
            self->samples = 0;
        }
    }

    *octets = written;
    return true;
}
