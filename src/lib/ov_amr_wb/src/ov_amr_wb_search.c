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

     \file               ov_amr_wb_search.c
     \date               2026-12-16

     \ingroup            ov_amr_wb

 **/

#include "ov_amr_wb_search.h"

#include <float.h>
#include <math.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

#define LENGTH OV_AMR_WB_SUBFRAME

#define EPSILON 1e-3f

/*----------------------------------------------------------------------------*/

void ov_amr_wb_convolve(float const *x, float const *h, float *y) {

    for (size_t n = 0; n < LENGTH; ++n) {

        float sum = 0;

        for (size_t i = 0; i <= n; ++i) {
            sum += x[i] * h[n - i];
        }

        y[n] = sum;
    }
}

/******************************************************************************
 *                                    LAG
 ******************************************************************************/

/* Lags at both ends to interpolate between them */
#define MARGIN 4

/* @param correlation  of the lag before the one to look at */
static float interpolate(float const *correlation, int quarters) {

    if (quarters < 0) {
        quarters += 4;
        --correlation;
    }

    float sum = 0;

    for (int i = 0; i < 2 * MARGIN; ++i) {
        sum += OV_AMR_WB_FIR_LAG[3 - quarters][i] * correlation[i - MARGIN + 1];
    }

    return sum;
}

/*----------------------------------------------------------------------------*/

int ov_amr_wb_search_lag(float const *exc, float const *target, float const *h,
                         uint8_t mode, bool absolute, int least,
                         int *fraction) {

    const bool low_rate = mode < 2;

    float correlations[OV_AMR_WB_LAG_WINDOW + 2 * MARGIN];
    float filtered[LENGTH];

    const int first = least - MARGIN;
    const int count = (int)(sizeof(correlations) / sizeof(correlations[0]));

    ov_amr_wb_convolve(exc - first, h, filtered);

    for (int i = 0; i < count; ++i) {

        if (i > 0) {

            /* One lag more: one sample more at the start */
            const float sample = exc[-(first + i)];

            for (size_t n = LENGTH - 1; n > 0; --n) {
                filtered[n] = filtered[n - 1] + sample * h[n];
            }

            filtered[0] = sample * h[0];
        }

        correlations[i] = ov_amr_wb_dot(target, filtered, LENGTH) /
                          sqrtf(ov_amr_wb_energy(filtered, LENGTH) + EPSILON);
    }

    int best = MARGIN;

    for (int i = MARGIN + 1; i < count - MARGIN; ++i) {
        if (correlations[i] >= correlations[best]) {
            best = i;
        }
    }

    const int lag = first + best;

    *fraction = 0;

    if (absolute &&
        (lag >= (low_rate ? OV_AMR_WB_LAG_HALF_8 : OV_AMR_WB_LAG_HALF_9))) {
        return lag;
    }

    const int step =
        (low_rate || (absolute && (lag >= OV_AMR_WB_LAG_QUARTER_9))) ? 2 : 1;

    int quarters = (MARGIN == best) ? 0 : step - 4;
    float most = -FLT_MAX;

    for (int q = quarters; q <= 3; q += step) {

        const float correlation = interpolate(correlations + best, q);

        if (correlation > most) {
            most = correlation;
            quarters = q;
        }
    }

    *fraction = (quarters < 0) ? quarters + 4 : quarters;

    return (quarters < 0) ? lag - 1 : lag;
}

/******************************************************************************
 *                                    CODE
 ******************************************************************************/

#define NUM_TRACKS 4
#define TRACK_LENGTH (LENGTH / NUM_TRACKS)

/* Positions of a track worth to be tried */
#define NUM_CANDIDATES 8

typedef struct {

    float const *h;

    /* The sign of a pulse depends on its position only. All the others are for
     * pulses which have their sign already. */
    float sign[LENGTH];

    /* Target and filtered pulse: the correlation */
    float match[LENGTH];

    /* Of two filtered pulses. Available for the same one and for an odd
     * distance: others are not looked at together. */
    float both[LENGTH][LENGTH];

    /* Within its track: 0 is the most promising one */
    uint8_t rank[LENGTH];

} code_search;

/* Pulses chosen so far */
typedef struct {

    uint8_t positions[OV_AMR_WB_MAX_PULSES];
    float filtered[LENGTH];

    float match;
    float energy;

} code_choice;

/*----------------------------------------------------------------------------*/

static void init_search(code_search *self, uint8_t mode, float const *target,
                        float const *residual, float const *h) {

    /* How much the target (not the residual) is to say about the signs: the
     * less pulses, the more */
    static const float WEIGHTS[OV_AMR_WB_NUM_MODES] = {
        2, 2, 1, 1, 1, 0.8f, 0.75f, 0.5f, 0.5f};

    self->h = h;

    for (size_t i = 0; i < LENGTH; ++i) {
        self->match[i] = ov_amr_wb_dot(target + i, h, LENGTH - i);
    }

    const float by_residual =
        1 / sqrtf(ov_amr_wb_energy(residual, LENGTH) + EPSILON);
    const float by_target =
        WEIGHTS[mode] / sqrtf(ov_amr_wb_energy(self->match, LENGTH) + EPSILON);

    float promise[LENGTH];

    for (size_t i = 0; i < LENGTH; ++i) {

        promise[i] = by_residual * residual[i] + by_target * self->match[i];

        self->sign[i] = (promise[i] < 0) ? -1 : 1;
        self->match[i] *= self->sign[i];
        promise[i] = fabsf(promise[i]);
    }

    for (size_t i = 0; i < LENGTH; ++i) {

        self->rank[i] = 0;

        for (size_t j = i % NUM_TRACKS; j < LENGTH; j += NUM_TRACKS) {

            const bool better = (j < i) ? (promise[j] >= promise[i])
                                        : (promise[j] > promise[i]);
            self->rank[i] += better ? 1 : 0;
        }
    }

    for (size_t distance = 0; distance < LENGTH; ++distance) {

        if ((0 != distance) && (0 == distance % 2)) {
            continue;
        }

        float sum = 0;

        for (size_t k = 0; k < LENGTH - distance; ++k) {

            const size_t q = LENGTH - 1 - k;
            const size_t p = q - distance;

            sum += h[k] * h[k + distance];
            self->both[p][q] = sum * self->sign[p] * self->sign[q];
            self->both[q][p] = self->both[p][q];
        }
    }
}

/*----------------------------------------------------------------------------*/

static void add_filtered(code_search const *self, size_t position,
                         float *filtered) {

    for (size_t n = position; n < LENGTH; ++n) {
        filtered[n] += self->sign[position] * self->h[n - position];
    }
}

/*----------------------------------------------------------------------------*/

/* What a pulse of the track adds to the energy */
static void get_energies(code_search const *self, code_choice const *choice,
                         size_t track, float *energies) {

    for (size_t i = 0; i < TRACK_LENGTH; ++i) {

        const size_t p = track + i * NUM_TRACKS;

        energies[i] = self->both[p][p] + 2 * self->sign[p] *
                                             ov_amr_wb_dot(choice->filtered + p,
                                                           self->h, LENGTH - p);
    }
}

/*----------------------------------------------------------------------------*/

/* match^2 / energy shall be as great as possible: avoids the division */
static bool is_better(float match, float energy, float best_match,
                      float best_energy) {

    return match * fabsf(match) * best_energy >
           best_match * fabsf(best_match) * energy;
}

/*----------------------------------------------------------------------------*/

/* The best 2 pulses of two tracks at once */
static void add_2_pulses(code_search const *self, code_choice *choice,
                         size_t count, size_t track_x, size_t track_y,
                         uint8_t num_candidates) {

    float energies_x[TRACK_LENGTH];
    float energies_y[TRACK_LENGTH];

    get_energies(self, choice, track_x, energies_x);
    get_energies(self, choice, track_y, energies_y);

    float match = -1;
    float energy = 0;
    size_t best_x = track_x;
    size_t best_y = track_y;

    for (size_t x = track_x; x < LENGTH; x += NUM_TRACKS) {

        if (self->rank[x] >= num_candidates) {
            continue;
        }

        const float match_x = choice->match + self->match[x];
        const float energy_x = choice->energy + energies_x[x / NUM_TRACKS];

        for (size_t y = track_y; y < LENGTH; y += NUM_TRACKS) {

            const float match_y = match_x + self->match[y];
            const float energy_y =
                energy_x + energies_y[y / NUM_TRACKS] + 2 * self->both[x][y];

            if ((0 == energy) || is_better(match_y, energy_y, match, energy)) {
                match = match_y;
                energy = energy_y;
                best_x = x;
                best_y = y;
            }
        }
    }

    choice->match = match;
    choice->energy = energy;
    choice->positions[count] = (uint8_t)best_x;
    choice->positions[count + 1] = (uint8_t)best_y;

    add_filtered(self, best_x, choice->filtered);
    add_filtered(self, best_y, choice->filtered);
}

/*----------------------------------------------------------------------------*/

/* Mode 0: 2 pulses, all combinations are tried */
static void search_2_tracks(code_search const *self, code_choice *choice) {

    float match = 0;
    float energy = 0;

    for (uint8_t x = 0; x < LENGTH; x += 2) {
        for (uint8_t y = 1; y < LENGTH; y += 2) {

            const float match_y = self->match[x] + self->match[y];
            const float energy_y =
                self->both[x][x] + self->both[y][y] + 2 * self->both[x][y];

            if ((0 == energy) || is_better(match_y, energy_y, match, energy)) {
                match = match_y;
                energy = energy_y;
                choice->positions[0] = x;
                choice->positions[1] = y;
            }
        }
    }

    add_filtered(self, choice->positions[0], choice->filtered);
    add_filtered(self, choice->positions[1], choice->filtered);
}

/*----------------------------------------------------------------------------*/

typedef struct {

    uint8_t num_pulses;

    /* All of them are searched for so many times, each time another track is
     * the first one */
    uint8_t rounds;

    /* Pulses which just take the most promising position of their track */
    uint8_t num_fixed;

    /* For each two of the others: candidates for the first one */
    uint8_t candidates[10];

} code_plan;

static const code_plan PLANS[OV_AMR_WB_NUM_MODES] = {
    {.num_pulses = 2},
    {4, 4, 0, {4, 8}},
    {8, 4, 2, {4, 8, 8}},
    {10, 4, 2, {4, 6, 8, 8}},
    {12, 4, 4, {4, 6, 8, 8}},
    {16, 3, 4, {4, 4, 6, 6, 8, 8}},
    {18, 3, 4, {2, 3, 4, 5, 6, 7, 8}},
    {24, 2, 4, {2, 2, 3, 4, 5, 6, 7, 8, 8, 8}},
    {24, 1, 4, {2, 2, 3, 4, 5, 6, 7, 8, 8, 8}}};

/*----------------------------------------------------------------------------*/

static size_t get_track(code_plan const *plan, size_t round, size_t pulse) {

    /* If the tracks have not the same number of pulses, the first 2 ones have
     * more */
    if ((2 == plan->num_pulses % 4) && (pulse + 2 >= plan->num_pulses)) {
        return (pulse + 2) - plan->num_pulses;
    }

    const size_t i = pulse + NUM_TRACKS * round;
    return (i + i / NUM_TRACKS) % NUM_TRACKS;
}

/*----------------------------------------------------------------------------*/

static void search_round(code_search const *self, code_plan const *plan,
                         size_t round, code_choice *choice) {

    memset(choice, 0, sizeof(*choice));

    for (size_t i = 0; i < plan->num_fixed; ++i) {

        size_t position = get_track(plan, round, i);

        while (0 != self->rank[position]) {
            position += NUM_TRACKS;
        }

        choice->positions[i] = (uint8_t)position;
        choice->match += self->match[position];
        add_filtered(self, position, choice->filtered);
    }

    choice->energy = ov_amr_wb_energy(choice->filtered, LENGTH);

    uint8_t const *candidates = plan->candidates;

    for (size_t i = plan->num_fixed; i < plan->num_pulses; i += 2) {
        add_2_pulses(self, choice, i, get_track(plan, round, i),
                     get_track(plan, round, i + 1), *candidates++);
    }
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_search_code(uint8_t mode, float const *target,
                           float const *residual, float const *h,
                           uint8_t *positions, float *code, float *filtered) {

    code_plan const *plan = PLANS + mode;

    code_search search;
    code_choice best = {0};

    init_search(&search, mode, target, residual, h);

    if (0 == mode) {

        search_2_tracks(&search, &best);

    } else {

        search_round(&search, plan, 0, &best);

        for (size_t round = 1; round < plan->rounds; ++round) {

            code_choice choice;
            search_round(&search, plan, round, &choice);

            if (is_better(choice.match, choice.energy, best.match,
                          best.energy)) {
                best = choice;
            }
        }
    }

    memset(code, 0, LENGTH * sizeof(*code));
    memcpy(filtered, best.filtered, sizeof(best.filtered));

    /* (mode 0: the pulses are in order) */
    const size_t num_tracks = (0 == mode) ? 1 : NUM_TRACKS;

    for (size_t track = 0; track < num_tracks; ++track) {
        for (size_t i = 0; i < plan->num_pulses; ++i) {

            const uint8_t position = best.positions[i];

            if ((0 != mode) && (track != position % NUM_TRACKS)) {
                continue;
            }

            code[position] += search.sign[position];
            *positions++ = (uint8_t)(position | ((search.sign[position] < 0)
                                                     ? OV_AMR_WB_NEGATIVE
                                                     : 0));
        }
    }
}

/******************************************************************************
 *                                   GAINS
 ******************************************************************************/

size_t ov_amr_wb_search_gains(uint8_t mode, float const *target,
                              float const *pitch, float const *code,
                              float gain_pitch, float predicted, bool clip) {

    /* These books are sorted by the gain of the pitch */
    enum { NUM_6 = 64, NUM_6_CLIPPED = 48, NUM_7 = 128, NUM_7_CLIPPED = 101 };

    _Static_assert(NUM_6 == OV_AMR_WB_ENTRIES(OV_AMR_WB_GAINS_6),
                   "all of the book of 6 bits");
    _Static_assert(NUM_7 == OV_AMR_WB_ENTRIES(OV_AMR_WB_GAINS_7),
                   "all of the book of 7 bits");

    int16_t const(*book)[2] = OV_AMR_WB_GAINS_6;
    size_t first = 0;
    size_t num = clip ? NUM_6_CLIPPED : NUM_6;

    if (mode > 1) {

        /* Half of the book, around the gain it should be */
        const size_t last = (clip ? NUM_7_CLIPPED : NUM_7) - NUM_7 / 2;

        book = OV_AMR_WB_GAINS_7;
        num = NUM_7 / 2;

        for (size_t i = num / 2; i < num / 2 + last; ++i) {
            first += (gain_pitch > book[i][0] / 16384.0f) ? 1 : 0;
        }
    }

    const float pitch_pitch = ov_amr_wb_energy(pitch, LENGTH);
    const float code_code = ov_amr_wb_energy(code, LENGTH);
    const float pitch_code = ov_amr_wb_dot(pitch, code, LENGTH);
    const float target_pitch = ov_amr_wb_dot(target, pitch, LENGTH);
    const float target_code = ov_amr_wb_dot(target, code, LENGTH);

    size_t best = first;
    float least = FLT_MAX;

    for (size_t i = first; i < first + num; ++i) {

        const float gp = book[i][0] / 16384.0f;
        const float gc = book[i][1] / 2048.0f * predicted;

        const float error =
            gp * (gp * pitch_pitch - 2 * target_pitch + 2 * gc * pitch_code) +
            gc * (gc * code_code - 2 * target_code);

        if (error < least) {
            least = error;
            best = i;
        }
    }

    return best;
}
