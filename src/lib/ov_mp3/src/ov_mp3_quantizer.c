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

     \file               ov_mp3_quantizer.c
     \date               2026-12-16

     \ingroup            ov_mp3

 **/

#include "ov_mp3_quantizer.h"

#include <math.h>
#include <pthread.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

/* Gain of 1 */
#define GAIN_ONE 210

/* Rounding: less than 0.5, as small values are more likely than large ones */
#define ROUNDING 0.35f

/* Levels are steps of 0.5 dB, the threshold itself is at this one */
#define LEVEL_THRESHOLD 80
#define LEVEL_STEPS_PER_DB 2

/* Bands which are audible get that much noise at most, by their energy: a band
 * which comes and goes is worse than noise ... */
#define MAX_NOISE 0.5f

/* ... unless there is no other way: noise is so many dB too loud elsewhere */
#define MAX_NOISE_UNTIL_DB 15

/* Scale factors of the lower bands have up to 4 bits, the others up to 3 */
#define MAX_FACTOR_LOWER 15
#define MAX_FACTOR_UPPER 7

/* A scale factor is so many steps of the gain: the large ones reach more, but
 * miss the gains by more as well */
#define SMALL_STEP 2
#define LARGE_STEP 4

/* Large steps are used if they need that part of the bits at most */
#define LARGE_STEP_BITS 0.5f

/* Energy of all weak bands together, of the one of their granule */
#define WEAK_BANDS 1e-3f

/* Long bands from here on are the upper ones, short ones from 6 * 3 on */
#define UPPER_LONG 11
#define UPPER_SHORT 18

/* Books with different codes. The ones with linbits are 2, for escapes. */
#define NUM_LANES 15
#define LANE_ESCAPE 13

static const uint8_t LANE_BOOKS[NUM_LANES] = {1,  2,  3,  5,  6,  7,  8, 9,
                                              10, 11, 12, 13, 15, 16, 24};

/*----------------------------------------------------------------------------*/

static pthread_once_t g_once = PTHREAD_ONCE_INIT;

/* Bits of a pair (with its signs, without linbits) for each lane, and one more
 * to count the escapes */
static uint16_t g_pair_bits[16][16][16];

/* 2 ^ (-3 / 16 (gain - 210)) and 2 ^ ((gain - 210) / 4) */
static float g_compressed_steps[OV_MP3_NUM_GAINS];
static float g_steps[OV_MP3_NUM_GAINS];

/*----------------------------------------------------------------------------*/

static void init_tables(void) {

    for (size_t x = 0; x < 16; ++x) {
        for (size_t y = 0; y < 16; ++y) {

            for (size_t lane = 0; lane < NUM_LANES; ++lane) {

                ov_mp3_book const *book = OV_MP3_BOOKS + LANE_BOOKS[lane];

                /* (others are never chosen for this pair) */
                if ((x < book->size) && (y < book->size)) {
                    g_pair_bits[x][y][lane] =
                        (uint16_t)(book->codes[x * book->size + y].bits +
                                   ((0 < x) ? 1 : 0) + ((0 < y) ? 1 : 0));
                }
            }

            g_pair_bits[x][y][NUM_LANES] =
                (uint16_t)(((OV_MP3_ESCAPE == x) ? 1 : 0) +
                           ((OV_MP3_ESCAPE == y) ? 1 : 0));
        }
    }

    for (int i = 0; i < OV_MP3_NUM_GAINS; ++i) {
        g_compressed_steps[i] = exp2f(-3.0f / 16 * (float)(i - GAIN_ONE));
        g_steps[i] = exp2f((float)(i - GAIN_ONE) / 4);
    }
}

/*----------------------------------------------------------------------------*/

void ov_mp3_quantizer_init(void) { pthread_once(&g_once, init_tables); }

/******************************************************************************
 *                                HUFFMAN CODES
 ******************************************************************************/

/* Sums of g_pair_bits of all pairs before the one by index. They are less than
 * 2 ^ 16, as 288 pairs of 21 bits are. */
typedef uint16_t pair_sums[OV_MP3_GRANULE / 2 + 1][16];

/*----------------------------------------------------------------------------*/

static size_t capped(int16_t value) {
    return (OV_MP3_ESCAPE < value) ? OV_MP3_ESCAPE : (size_t)value;
}

/*----------------------------------------------------------------------------*/

/* The smallest one of books [first, last] for a value */
static uint8_t escape_book(uint8_t first, uint8_t last, int16_t max) {

    while ((first < last) &&
           (max >= OV_MP3_ESCAPE + (1 << OV_MP3_BOOKS[first].linbits))) {
        ++first;
    }

    return first;
}

/*----------------------------------------------------------------------------*/

/* Find the best book for the lines from .. to.
 * @param max  of all the values there */
static size_t choose_book(pair_sums sums, size_t from, size_t to, int16_t max,
                          uint8_t *book) {

    *book = 0;

    if ((from >= to) || (0 == max)) {
        return 0;
    }

    uint16_t const *start = sums[from / 2];
    uint16_t const *end = sums[to / 2];

    size_t best = SIZE_MAX;

    for (size_t lane = 0; lane < NUM_LANES; ++lane) {

        uint8_t candidate = LANE_BOOKS[lane];
        size_t bits = (size_t)(end[lane] - start[lane]);

        if (LANE_ESCAPE <= lane) {

            candidate = (LANE_ESCAPE == lane) ? escape_book(16, 23, max)
                                              : escape_book(24, 31, max);

            bits += (size_t)(end[NUM_LANES] - start[NUM_LANES]) *
                    OV_MP3_BOOKS[candidate].linbits;

        } else if (max >= OV_MP3_BOOKS[candidate].size) {
            continue;
        }

        if (bits < best) {
            best = bits;
            *book = candidate;
        }
    }

    return best;
}

/*----------------------------------------------------------------------------*/

/* Split the pairs into regions, each one with a book of its own */
static size_t choose_regions(ov_mp3_granule const *granule,
                             ov_mp3_quantized *out, pair_sums sums) {

    ov_mp3_bands const *bands = granule->bands;
    const size_t end = out->big_values;

    if (OV_MP3_BLOCK_LONG != granule->block) {

        /* 2 regions, which are fixed */
        size_t split = bands->start[(0 == bands->num_long) ? 9 : 8];
        split = (split < end) ? split : end;

        int16_t max[2] = {0};

        for (size_t i = 0; i < end; ++i) {
            int16_t *region = max + ((i < split) ? 0 : 1);
            *region = (out->values[i] > *region) ? out->values[i] : *region;
        }

        out->region_start[0] = split;
        out->region_start[1] = end;
        out->table_select[2] = 0;

        return choose_book(sums, 0, split, max[0], out->table_select) +
               choose_book(sums, split, end, max[1], out->table_select + 1);
    }

    int16_t max[OV_MP3_LONG_BANDS_NUM] = {0};
    size_t start[OV_MP3_LONG_BANDS_NUM + 1] = {0};
    size_t used = 0;

    for (; (used < bands->num) && (start[used] < end); ++used) {

        start[used + 1] =
            (bands->start[used + 1] < end) ? bands->start[used + 1] : end;

        for (size_t i = start[used]; i < start[used + 1]; ++i) {
            max[used] =
                (out->values[i] > max[used]) ? out->values[i] : max[used];
        }
    }

    /* The first region has up to 16 bands, the second one up to 8. The second
     * one ends with band `split`: best of both for each of them. */
    size_t first_bits[17] = {0};
    uint8_t first_book[17] = {0};
    int16_t first_max = 0;

    for (size_t i = 1; (i <= 16) && (i <= used); ++i) {
        first_max = (max[i - 1] > first_max) ? max[i - 1] : first_max;
        first_bits[i] =
            choose_book(sums, 0, start[i], first_max, first_book + i);
    }

    if (used < 2) {
        out->region_bands[0] = 1;
        out->region_bands[1] = 1;
        out->region_start[0] = end;
        out->region_start[1] = end;
        out->table_select[0] = first_book[used];
        out->table_select[1] = 0;
        out->table_select[2] = 0;
        return first_bits[used];
    }

    size_t best = SIZE_MAX;
    int16_t last_max = 0;

    for (size_t split = used; split >= 2; --split) {

        uint8_t last_book = 0;
        const size_t last_bits =
            choose_book(sums, start[split], end, last_max, &last_book);
        last_max = (max[split - 1] > last_max) ? max[split - 1] : last_max;

        int16_t second_max = 0;

        for (size_t first = split - 1; (first > 0) && (first + 8 >= split);
             --first) {

            second_max = (max[first] > second_max) ? max[first] : second_max;

            if (16 < first) {
                continue;
            }

            uint8_t second_book = 0;
            const size_t bits = first_bits[first] + last_bits +
                                choose_book(sums, start[first], start[split],
                                            second_max, &second_book);

            if (bits < best) {

                best = bits;
                out->region_bands[0] = (uint8_t)first;
                out->region_bands[1] = (uint8_t)(split - first);
                out->region_start[0] = start[first];
                out->region_start[1] = start[split];
                out->table_select[0] = first_book[first];
                out->table_select[1] = second_book;
                out->table_select[2] = last_book;
            }
        }
    }

    return best;
}

/*----------------------------------------------------------------------------*/

/* @return bits of the values */
static size_t choose_codes(ov_mp3_granule const *granule,
                           ov_mp3_quantized *out) {

    int16_t const *values = out->values;
    size_t count1 = OV_MP3_GRANULE;

    while ((0 < count1) && (0 == values[count1 - 1]) &&
           (0 == values[count1 - 2])) {
        count1 -= 2;
    }

    size_t big_values = count1;
    size_t quads[2] = {0};

    while ((4 <= big_values) && (2 > values[big_values - 1]) &&
           (2 > values[big_values - 2]) && (2 > values[big_values - 3]) &&
           (2 > values[big_values - 4])) {

        big_values -= 4;

        const size_t index =
            (size_t)(8 * values[big_values] + 4 * values[big_values + 1] +
                     2 * values[big_values + 2] + values[big_values + 3]);
        const size_t signs =
            (size_t)(values[big_values] + values[big_values + 1] +
                     values[big_values + 2] + values[big_values + 3]);

        quads[0] += OV_MP3_QUAD_BOOKS[0][index].bits + signs;
        quads[1] += OV_MP3_QUAD_BOOKS[1][index].bits + signs;
    }

    out->big_values = big_values;
    out->count1 = count1;
    out->count1_table = (quads[1] < quads[0]) ? 1 : 0;

    pair_sums sums;
    memset(sums[0], 0, sizeof(sums[0]));

    for (size_t i = 0; i < big_values / 2; ++i) {

        uint16_t const *bits =
            g_pair_bits[capped(values[2 * i])][capped(values[2 * i + 1])];

        for (size_t lane = 0; lane < 16; ++lane) {
            sums[i + 1][lane] = (uint16_t)(sums[i][lane] + bits[lane]);
        }
    }

    return choose_regions(granule, out, sums) + quads[out->count1_table];
}

/******************************************************************************
 *                                SCALE FACTORS
 ******************************************************************************/

static uint8_t bits_for(uint8_t value) {

    uint8_t bits = 0;

    while (value >= (1u << bits)) {
        ++bits;
    }

    return bits;
}

/*----------------------------------------------------------------------------*/

static uint8_t max_bits(uint8_t const *factors, size_t from, size_t to) {

    uint8_t max = 0;

    for (size_t i = from; i < to; ++i) {
        max = (factors[i] > max) ? factors[i] : max;
    }

    return bits_for(max);
}

/*----------------------------------------------------------------------------*/

/* @return bits of the scale factors */
static size_t code_scalefactors(uint8_t version, ov_mp3_bands const *bands,
                                ov_mp3_quantized *out) {

    const bool is_short = (0 == bands->num_long);
    const size_t upper = is_short ? UPPER_SHORT : UPPER_LONG;
    const size_t end = is_short ? 2 * UPPER_SHORT : OV_MP3_LONG_BANDS_NUM - 1;

    if (OV_MP3_VERSION_1 != version) {

        /* The partitions: 6, 5, 5 and 5 long bands, or 9 short ones each */
        const size_t limits[] = {0, is_short ? 9 : 6, upper, is_short ? 27 : 16,
                                 end};
        size_t bits = 0;

        for (size_t i = 0; i < 4; ++i) {
            out->scalefactor_bits[i] =
                max_bits(out->scalefactors, limits[i], limits[i + 1]);
            bits += out->scalefactor_bits[i] * (limits[i + 1] - limits[i]);
        }

        out->scalefac_compress = (uint16_t)(((5 * out->scalefactor_bits[0] +
                                              out->scalefactor_bits[1])
                                             << 4) +
                                            (out->scalefactor_bits[2] << 2) +
                                            out->scalefactor_bits[3]);
        return bits;
    }

    const uint8_t lower_bits = max_bits(out->scalefactors, 0, upper);
    const uint8_t upper_bits = max_bits(out->scalefactors, upper, end);

    size_t best = SIZE_MAX;

    for (uint8_t i = 0; i < 16; ++i) {

        uint8_t const *bits = OV_MP3_SCALEFACTOR_BITS[i];
        const size_t sum = bits[0] * upper + bits[1] * (end - upper);

        if ((bits[0] >= lower_bits) && (bits[1] >= upper_bits) &&
            (sum < best)) {
            best = sum;
            out->scalefac_compress = i;
            out->scalefactor_bits[0] = bits[0];
            out->scalefactor_bits[1] = bits[0];
            out->scalefactor_bits[2] = bits[1];
            out->scalefactor_bits[3] = bits[1];
        }
    }

    return best;
}

/*----------------------------------------------------------------------------*/

static int max_factor(bool is_short, size_t band) {
    return (band < (size_t)(is_short ? UPPER_SHORT : UPPER_LONG))
               ? MAX_FACTOR_LOWER
               : MAX_FACTOR_UPPER;
}

/*----------------------------------------------------------------------------*/

/* Find global gain and scale factors: no band gets a higher gain than wanted if
 * there is a way. The last one has no scale factor.
 *
 * @param step   SMALL_STEP or LARGE_STEP
 * @param reach  whether the global gain is lowered for a weak band which
 *               wants a lower gain than its largest scale factor reaches. If
 *               not, it gets the lowest one it reaches.
 * @param gains  wanted ones, 0 for bands without any value. Gets the gains.  */
static void choose_factors(ov_mp3_granule const *granule, uint8_t version,
                           int step, bool reach, int gains[OV_MP3_MAX_BANDS],
                           ov_mp3_quantized *out) {

    ov_mp3_bands const *bands = granule->bands;
    const bool is_short = (0 == bands->num_long);
    const size_t end = bands->num - (is_short ? OV_MP3_WINDOWS : 1);

    int max = 0;
    int max_last = 0;

    for (size_t i = 0; i < bands->num; ++i) {
        int *which = (i < end) ? &max : &max_last;
        *which = (gains[i] > *which) ? gains[i] : *which;
    }

    max = (0 == max) ? max_last : max;

    for (size_t i = 0; i < end; ++i) {
        const int limit = gains[i] + step * max_factor(is_short, i);
        if ((0 < gains[i]) && (limit < max) && (reach || !granule->weak[i])) {
            max = limit;
        }
    }

    /* No band must get values which are too large to be coded: this is more
     * important than the noise of the others */
    for (size_t i = 0; i < bands->num; ++i) {
        if ((0 < gains[i]) && (max < granule->gain_min[i])) {
            max = granule->gain_min[i];
        }
    }

    bool preflag = (!is_short) && (OV_MP3_VERSION_1 == version);
    bool any = false;

    memset(out->scalefactors, 0, sizeof(out->scalefactors));

    for (size_t i = 0; i < end; ++i) {

        if ((0 == gains[i]) || (max <= gains[i])) {
            preflag = preflag && ((0 == gains[i]) || (UPPER_LONG > i));
            continue;
        }

        int limit = max_factor(is_short, i);
        const int safe_limit = (max - granule->gain_min[i]) / step;
        if (safe_limit < limit) {
            limit = safe_limit;
        }
        const int factor = (max - gains[i] + step - 1) / step;

        out->scalefactors[i] = (uint8_t)((factor < limit) ? factor : limit);

        if ((!is_short) && (UPPER_LONG <= i)) {
            any = true;
            preflag =
                preflag && (out->scalefactors[i] >= OV_MP3_PREEMPHASIS[i]);
        }
    }

    out->preflag = preflag && any;
    out->global_gain = (uint8_t)max;
    out->large_steps = (LARGE_STEP == step);

    for (size_t i = 0; i < bands->num; ++i) {

        if (0 == gains[i]) {
            continue;
        }

        gains[i] = max - step * out->scalefactors[i];
        if (gains[i] < 1) {
            gains[i] = 1;
        }

        if (out->preflag && (UPPER_LONG <= i) && (i < end)) {
            out->scalefactors[i] =
                (uint8_t)(out->scalefactors[i] - OV_MP3_PREEMPHASIS[i]);
        }
    }
}

/******************************************************************************
 *                                 QUANTIZATION
 ******************************************************************************/

static uint8_t to_gain(float gain) {
    return (uint8_t)fminf(OV_MP3_NUM_GAINS - 1, fmaxf(1, gain));
}

/*----------------------------------------------------------------------------*/

/* A band is weak if it and all bands which are not stronger have less than
 * WEAK_BANDS of the energy */
static void find_weak_bands(ov_mp3_granule *self) {

    const size_t num = self->bands->num;
    float total = 0;

    for (size_t band = 0; band < num; ++band) {
        total += self->energy[band];
    }

    for (size_t band = 0; band < num; ++band) {

        float weaker = 0;

        for (size_t other = 0; other < num; ++other) {
            if (self->energy[other] <= self->energy[band]) {
                weaker += self->energy[other];
            }
        }

        self->weak[band] = weaker < WEAK_BANDS * total;
    }
}

/*----------------------------------------------------------------------------*/

void ov_mp3_granule_prepare(ov_mp3_granule *self) {

    for (size_t i = 0; i < OV_MP3_GRANULE; ++i) {
        const float root = sqrtf(fabsf(self->lines[i]));
        self->compressed[i] = root * sqrtf(root);
    }

    for (size_t band = 0; band < self->bands->num; ++band) {

        float max = 1e-20f;

        for (size_t i = self->bands->start[band];
             i < self->bands->start[band + 1]; ++i) {
            max = fmaxf(max, self->compressed[i]);
        }

        /* (one more: it must be true with the rounding of float as well) */
        self->gain_min[band] = to_gain(
            ceilf(GAIN_ONE + 16.0f / 3 * log2f(max / OV_MP3_MAX_VALUE)) + 1);
        self->gain_max[band] = to_gain(
            ceilf(GAIN_ONE + 16.0f / 3 * log2f(max / (1 - ROUNDING))) + 1);

        for (size_t i = 0; i < OV_MP3_NUM_GAINS; ++i) {
            self->noise[band][i] = -1;
        }
    }

    find_weak_bands(self);
}

/*----------------------------------------------------------------------------*/

static inline size_t quantize_value(float scaled) {

    if (isnan(scaled) || (scaled <= 0.0f)) {
        return 0;
    }

    if (!isfinite(scaled) || (scaled >= (float)OV_MP3_MAX_VALUE)) {
        return OV_MP3_MAX_VALUE;
    }

    return (size_t)scaled;
}

/*----------------------------------------------------------------------------*/

static float band_noise(ov_mp3_granule *self, size_t band, size_t gain) {

    float *cached = &self->noise[band][gain];

    if (0 <= *cached) {
        return *cached;
    }

    float const *power = ov_mp3_power_4_3();
    float noise = 0;

    for (size_t i = self->bands->start[band]; i < self->bands->start[band + 1];
         ++i) {

        const size_t value = quantize_value(
            self->compressed[i] * g_compressed_steps[gain] + ROUNDING);
        const float difference =
            fabsf(self->lines[i]) - power[value] * g_steps[gain];
        noise += difference * difference;
    }

    *cached = noise;
    return noise;
}

/*----------------------------------------------------------------------------*/

/* @return the highest gain with no more than that noise, 0 if the band needs no
 * values at all */
static int choose_gain(ov_mp3_granule *self, size_t band, float allowed) {

    if (self->energy[band] <= allowed) {
        return 0;
    }

    size_t low = self->gain_min[band];
    size_t high = self->gain_max[band];

    while (low + 1 < high) {

        const size_t middle = (low + high) / 2;

        if (band_noise(self, band, middle) <= allowed) {
            low = middle;
        } else {
            high = middle;
        }
    }

    return (int)low;
}

/*----------------------------------------------------------------------------*/

static float allowed_noise(ov_mp3_granule const *self, size_t band,
                           size_t level) {

    const float db = ((float)level - LEVEL_THRESHOLD) / LEVEL_STEPS_PER_DB;
    const float threshold = self->threshold[band];
    const float allowed = threshold * powf(10, db / 10);

    if (self->energy[band] <= threshold) {
        return allowed;
    }

    const float limit =
        fmaxf(MAX_NOISE * self->energy[band],
              allowed * powf(10, -(float)MAX_NOISE_UNTIL_DB / 10));

    return fminf(allowed, limit);
}

/*----------------------------------------------------------------------------*/

/* @param wanted  gain of each band, 0 for bands without any value */
static void quantize(ov_mp3_granule *self, uint8_t version, int step,
                     bool reach, int const wanted[OV_MP3_MAX_BANDS],
                     ov_mp3_quantized *out) {

    ov_mp3_bands const *bands = self->bands;

    int gains[OV_MP3_MAX_BANDS];
    memcpy(gains, wanted, sizeof(gains));

    choose_factors(self, version, step, reach, gains, out);

    float noise = 0;

    for (size_t band = 0; band < bands->num; ++band) {

        const size_t start = bands->start[band];
        const size_t end = bands->start[band + 1];

        if (0 == gains[band]) {
            memset(out->values + start, 0, (end - start) * sizeof(int16_t));
            noise += self->energy[band];
            continue;
        }

        int gain = gains[band];
        if (gain < 1) {
            gain = 1;
        } else if (gain >= OV_MP3_NUM_GAINS) {
            gain = OV_MP3_NUM_GAINS - 1;
        }

        noise += band_noise(self, band, (size_t)gain);

        const float scale = g_compressed_steps[gain];

        for (size_t i = start; i < end; ++i) {
            const int32_t value =
                (int32_t)quantize_value(self->compressed[i] * scale + ROUNDING);
            out->values[i] = (int16_t)value;
        }
    }

    const size_t factor_bits = code_scalefactors(version, bands, out);
    out->bits = factor_bits + choose_codes(self, out);
    out->noise = noise;
}

/*----------------------------------------------------------------------------*/

void ov_mp3_quantize(ov_mp3_granule *self, uint8_t version, size_t level,
                     bool weak, ov_mp3_quantized *out) {

    int gains[OV_MP3_MAX_BANDS] = {0};
    int max = 0;

    for (size_t band = 0;
         (level < OV_MP3_NUM_LEVELS - 1) && (band < self->bands->num); ++band) {
        gains[band] = choose_gain(self, band, allowed_noise(self, band, level));
        max = (gains[band] > max) ? gains[band] : max;
    }

    quantize(self, version, SMALL_STEP, true, gains, out);

    if (max <= out->global_gain) {
        return;
    }

    /* A band which needs a low gain is out of reach: all of the others got a
     * lower one than they need. This is no loss, as long as it is not too
     * expensive. */
    ov_mp3_quantized other;
    quantize(self, version, LARGE_STEP, true, gains, &other);

    if ((float)other.bits < LARGE_STEP_BITS * (float)out->bits) {
        *out = other;
    }

    if ((!weak) || (max <= out->global_gain)) {
        return;
    }

    /* Still out of reach. If it is a weak band, as the lines around a tone,
     * lowering the gain of all of the others for it may take several times the
     * bits, which the next level would take from all bands. Their noise is no
     * more than their energy, even with all of their values 0. */
    quantize(self, version, LARGE_STEP, false, gains, &other);

    if ((float)other.bits < LARGE_STEP_BITS * (float)out->bits) {
        *out = other;
    }
}
