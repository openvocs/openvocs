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

     \file               ov_amr_wb_encoder.c
     \date               2026-12-16

     \ingroup            ov_amr_wb

 **/

#include "../include/ov_amr_wb_encoder.h"
#include "ov_amr_wb_search.h"
#include "ov_amr_wb_vad.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

#define ORDER OV_AMR_WB_ORDER
#define FRAME OV_AMR_WB_FRAME
#define SUBFRAME OV_AMR_WB_SUBFRAME

/* Of preemphasis and weighting */
#define PREEMPHASIS 0.68f
#define WEIGHTING 0.92f

/*
 * The speech which is looked at, at 12.8 kHz:
 *
 * | before | frame to encode | after |
 *     64          256           64
 *
 * The resampler has a delay of some samples: the last ones are not exact yet,
 * the next frame calculates them once more.
 */
#define WINDOW 384
#define BEFORE 64
#define INEXACT 12
#define KEPT (WINDOW - FRAME)

/* Samples at 16 kHz the resampler needs on each side */
#define DOWNSAMPLE_HALF 15

/* The pitch of the whole frame is searched for at 6.4 kHz */
#define OPEN_LAG_MIN 18
#define OPEN_LAG_MAX 115
#define OPEN_FRAME (FRAME / 2)
#define OPEN_HISTORY 5
#define OPEN_LAG_INIT 40

/* Periodic signals: the next lag should be near the last ones */
#define PERIODIC 0.6f

/* Least value of the mean gain of the pitch */
#define PITCH_GAIN_MIN 0.6f

/*----------------------------------------------------------------------------*/

/* For a pause. Levels are the logarithm to base 2 of a power. */
typedef struct {

    /* Last frames of the pause */
    float isf[OV_AMR_WB_DTX_HISTORY][ORDER];
    float level[OV_AMR_WB_DTX_HISTORY];
    size_t newest;

    /* Frames of speech to be sent yet, and frames since the last pause */
    int hangover;
    int elapsed;

    /* Frames until the next SID */
    int until_update;
    bool was_speech;

    int16_t seed;

} pause_state;

/*----------------------------------------------------------------------------*/

struct ov_amr_wb_encoder_struct {

    float window[WINDOW];
    float lag_window[ORDER + 1];

    /* Input */
    float downsample[2 * DOWNSAMPLE_HALF];
    ov_amr_wb_biquad high_pass;
    float preemphasis;
    float speech[KEPT];

    ov_amr_wb_vad vad;
    unsigned pause;
    pause_state dtx;

    /* Spectrum. Quantized: as the decoder knows it */
    float a[ORDER + 1];
    float isp[ORDER];
    float isp_quantized[ORDER];
    float isf_quantized[ORDER];
    float isf_residual[ORDER];
    bool first_frame;

    /* Pitch of the whole frame */
    float weighted[OPEN_LAG_MAX];
    float weighted_last;
    float decimate[3];
    float periodic[OPEN_LAG_MAX];
    float periodic_memory[6];
    int open_lags[OPEN_HISTORY];
    int steady_lag;
    float steadiness;

    /* Stability: no high gains of the pitch if the filter has a sharp peak */
    float isf_distance;
    float pitch_gain;

    /* Excitation */
    float exc[OV_AMR_WB_PAST + FRAME + 1];
    float synthesis[ORDER];
    float weighting;
    float tilt;
    float gain_past[OV_AMR_WB_GAIN_PAST];

    /* High band, for 23.85 kbit/s */
    ov_amr_wb_output output;
    float high_band[30];
    float gain_threshold;
    float high_trust;
};

/******************************************************************************
 *                                   CREATE
 ******************************************************************************/

/* What a pause resets */
static void reset_speech(ov_amr_wb_encoder *self) {

    memset(self->exc, 0, sizeof(self->exc));
    memset(self->synthesis, 0, sizeof(self->synthesis));
    memset(self->isf_residual, 0, sizeof(self->isf_residual));

    self->weighting = 0;
    self->tilt = 0;
    self->first_frame = true;
    self->gain_threshold = 0;
    self->isf_distance = FLT_MAX;
    self->pitch_gain = PITCH_GAIN_MIN;
}

/*----------------------------------------------------------------------------*/

static void init_windows(ov_amr_wb_encoder *self) {

    /* The newer samples count more */
    static const size_t PEAK = 256;
    static const double LENGTH = 511;

    for (size_t i = 0; i < WINDOW; ++i) {

        const double x = 2 * OV_AMR_WB_PI / LENGTH;

        self->window[i] = (float)((i < PEAK) ? 0.54 - 0.46 * cos(x * (double)i)
                                             : cos(x * (double)(i - PEAK)));
    }

    /* Makes peaks 60 Hz wide at least */
    self->lag_window[0] = 1.0001f;

    for (size_t i = 1; i <= ORDER; ++i) {
        const double x = 2 * OV_AMR_WB_PI * 60 / 12800 * (double)i;
        self->lag_window[i] = (float)exp(-0.5 * x * x);
    }
}

/*----------------------------------------------------------------------------*/

ov_amr_wb_encoder *ov_amr_wb_encoder_create(void) {

    ov_amr_wb_encoder *self = calloc(1, sizeof(*self));

    if (0 == self) {
        return 0;
    }

    init_windows(self);
    reset_speech(self);

    ov_amr_wb_vad_init(&self->vad);
    ov_amr_wb_output_init(&self->output);

    self->a[0] = 1;
    self->high_trust = 1;

    ov_amr_wb_isf_to_isp(OV_AMR_WB_ISF_INIT, self->isp, ORDER);
    memcpy(self->isp_quantized, self->isp, sizeof(self->isp));
    memcpy(self->isf_quantized, OV_AMR_WB_ISF_INIT,
           sizeof(self->isf_quantized));

    self->steady_lag = OPEN_LAG_INIT;

    for (size_t i = 0; i < OPEN_HISTORY; ++i) {
        self->open_lags[i] = OPEN_LAG_INIT;
    }

    for (size_t i = 0; i < OV_AMR_WB_GAIN_PAST; ++i) {
        self->gain_past[i] = OV_AMR_WB_GAIN_PAST_INIT;
    }

    self->dtx.seed = OV_AMR_WB_SEED;
    self->dtx.hangover = OV_AMR_WB_DTX_HANGOVER;
    self->dtx.elapsed = INT16_MAX;
    self->dtx.was_speech = true;

    for (size_t i = 0; i < OV_AMR_WB_DTX_HISTORY; ++i) {
        memcpy(self->dtx.isf[i], OV_AMR_WB_ISF_INIT, sizeof(self->dtx.isf[i]));
    }

    return self;
}

/*----------------------------------------------------------------------------*/

ov_amr_wb_encoder *ov_amr_wb_encoder_free(ov_amr_wb_encoder *self) {

    free(self);
    return 0;
}

/******************************************************************************
 *                                   INPUT
 ******************************************************************************/

/* From 16 to 12.8 kHz: the frame and the inexact samples after it, for which 0
 * is taken for what is not there yet */
static void downsample(ov_amr_wb_encoder *self, int16_t const *pcm,
                       float *out) {

    float x[2 * DOWNSAMPLE_HALF + OV_AMR_WB_FRAME_SAMPLES + DOWNSAMPLE_HALF] = {
        0};

    memcpy(x, self->downsample, sizeof(self->downsample));

    for (size_t i = 0; i < OV_AMR_WB_FRAME_SAMPLES; ++i) {
        x[2 * DOWNSAMPLE_HALF + i] = pcm[i];
    }

    for (size_t n = 0; n < FRAME + INEXACT; ++n) {

        /* 5/4: steps of a sample and a quarter */
        float const *start = x + 1 + n * 5 / 4;
        int16_t const *fir = OV_AMR_WB_FIR_DOWN[n * 5 % 4];

        float sum = 0;

        for (size_t i = 0; i < 2 * DOWNSAMPLE_HALF; ++i) {
            sum += fir[i] * start[i];
        }

        out[n] = sum / 16384;
    }

    memcpy(self->downsample, x + OV_AMR_WB_FRAME_SAMPLES,
           sizeof(self->downsample));
}

/*----------------------------------------------------------------------------*/

static void preprocess(ov_amr_wb_encoder *self, int16_t const *pcm,
                       float *out) {

    downsample(self, pcm, out);

    ov_amr_wb_high_pass_50(&self->high_pass, out, FRAME);

    ov_amr_wb_biquad inexact = self->high_pass;
    ov_amr_wb_high_pass_50(&inexact, out + FRAME, INEXACT);

    const float last = out[FRAME - 1];

    for (size_t i = FRAME + INEXACT - 1; i > 0; --i) {
        out[i] -= PREEMPHASIS * out[i - 1];
    }

    out[0] -= PREEMPHASIS * self->preemphasis;
    self->preemphasis = last;
}

/******************************************************************************
 *                                  SPECTRUM
 ******************************************************************************/

static void autocorrelate(ov_amr_wb_encoder const *self, float const *signal,
                          double *r) {

    float x[WINDOW];

    for (size_t i = 0; i < WINDOW; ++i) {
        x[i] = self->window[i] * signal[i];
    }

    for (size_t lag = 0; lag <= ORDER; ++lag) {

        double sum = 0;

        for (size_t i = lag; i < WINDOW; ++i) {
            sum += (double)x[i] * x[i - lag];
        }

        r[lag] = self->lag_window[lag] * sum;
    }

    /* Silence */
    r[0] += 1;
}

/*----------------------------------------------------------------------------*/

/* Levinson and Durbin. @return false if there is no stable filter */
static bool solve(double const *r, float *a) {

    double x[ORDER + 1] = {1};
    double error = r[0];

    for (size_t i = 1; i <= ORDER; ++i) {

        double sum = 0;

        for (size_t j = 0; j < i; ++j) {
            sum += x[j] * r[i - j];
        }

        const double k = -sum / error;

        if (fabs(k) > 0.9995) {
            return false;
        }

        double next[ORDER + 1];

        for (size_t j = 1; j < i; ++j) {
            next[j] = x[j] + k * x[i - j];
        }

        memcpy(x + 1, next + 1, (i - 1) * sizeof(*x));
        x[i] = k;
        error *= 1 - k * k;
    }

    for (size_t i = 0; i <= ORDER; ++i) {
        a[i] = (float)x[i];
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Value of the polynomial of the given degree at x, a cosine */
static double chebyshev(double x, double const *f, size_t degree) {

    double b1 = 0;
    double b2 = 0;

    for (size_t i = 0; i < degree; ++i) {
        const double b0 = 2 * x * b1 - b2 + f[i];
        b2 = b1;
        b1 = b0;
    }

    return x * b1 - b2 + f[degree] / 2;
}

/*----------------------------------------------------------------------------*/

/*
 * The ISPs are the roots of two polynomials on the unit circle, where these
 * take turns. isp does not change if not all are found.
 */
static void lpc_to_isp(float const *a, float *isp) {

    enum { HALF = ORDER / 2, GRID = 100, BISECTIONS = 8 };

    double f[2][HALF + 1];

    for (size_t i = 0; i < HALF; ++i) {
        f[0][i] = a[i] + a[ORDER - i];
        f[1][i] = a[i] - a[ORDER - i];
    }

    f[0][HALF] = 2 * a[HALF];

    for (size_t i = 2; i < HALF; ++i) {
        f[1][i] += f[1][i - 2];
    }

    float found[ORDER];
    size_t num = 0;

    double x = 1;
    double y = chebyshev(x, f[0], HALF);

    for (size_t g = 1; (g <= GRID) && (num < ORDER - 1); ++g) {

        const size_t which = num % 2;

        double next_x = cos(OV_AMR_WB_PI * (double)g / GRID);
        double next_y = chebyshev(next_x, f[which], HALF - which);

        if (y * next_y > 0) {
            x = next_x;
            y = next_y;
            continue;
        }

        double low_x = next_x;
        double low_y = next_y;

        for (size_t i = 0; i < BISECTIONS; ++i) {

            const double middle = (x + low_x) / 2;
            const double value = chebyshev(middle, f[which], HALF - which);

            if (value * low_y <= 0) {
                x = middle;
                y = value;
            } else {
                low_x = middle;
                low_y = value;
            }
        }

        const double slope = y - low_y;
        const double root =
            (0 == slope) ? low_x : low_x - low_y * (x - low_x) / slope;

        found[num++] = (float)root;

        /* The next one is of the other polynomial. It may be within the same
         * part of the grid. */
        x = root;
        y = chebyshev(x, f[num % 2], HALF - num % 2);
        --g;
    }

    if (num < ORDER - 1) {
        return;
    }

    memcpy(isp, found, (ORDER - 1) * sizeof(*isp));
    isp[ORDER - 1] = a[ORDER];
}

/*----------------------------------------------------------------------------*/

static void isp_to_isf(float const *isp, float *isf) {

    for (size_t i = 0; i < ORDER; ++i) {
        const float cosine = fminf(1, fmaxf(-1, isp[i]));
        isf[i] = acosf(cosine) * (float)(16384 / OV_AMR_WB_PI);
    }

    isf[ORDER - 1] /= 2;
}

/*----------------------------------------------------------------------------*/

/* Of the entry to these values */
static float get_distance(ov_amr_wb_codebook const *book, size_t entry,
                          float const *values) {

    int16_t const *x = book->values + entry * book->dimension;
    float sum = 0;

    for (size_t i = 0; i < book->dimension; ++i) {
        sum += (values[i] - x[i]) * (values[i] - x[i]);
    }

    return sum;
}

/*----------------------------------------------------------------------------*/

/* The best entries, the best one first */
static void search_book(ov_amr_wb_codebook const *book, float const *values,
                        size_t num, uint16_t *entries, float *distances) {

    for (size_t i = 0; i < num; ++i) {
        entries[i] = 0;
        distances[i] = FLT_MAX;
    }

    for (size_t e = 0; e < (size_t)1 << book->bits; ++e) {

        const float distance = get_distance(book, e, values);
        size_t i = num;

        for (; (i > 0) && (distance < distances[i - 1]); --i) {
            if (i < num) {
                entries[i] = entries[i - 1];
                distances[i] = distances[i - 1];
            }
        }

        if (i < num) {
            entries[i] = (uint16_t)e;
            distances[i] = distance;
        }
    }
}

/*----------------------------------------------------------------------------*/

/*
 * Two stages: an entry of the first stage might be better than the best one if
 * it is refined, some are tried.
 */
static void quantize_isf(uint8_t mode, float const *isf, float const *past,
                         uint16_t *indices) {

    enum { NUM_FIRST = 2, NUM_TRIES = 4 };

    size_t num = 0;
    ov_amr_wb_codebook const *books = ov_amr_wb_isf_books(mode, &num);

    float residual[ORDER];

    for (size_t i = 0; i < ORDER; ++i) {
        residual[i] = isf[i] - OV_AMR_WB_ISF_MEAN[i] - past[i] / 3;
    }

    for (size_t f = 0; f < NUM_FIRST; ++f) {

        ov_amr_wb_codebook const *first = books + f;

        uint16_t tries[NUM_TRIES];
        float distances[NUM_TRIES];
        float least = FLT_MAX;

        search_book(first, residual + first->first, NUM_TRIES, tries,
                    distances);

        for (size_t t = 0; t < NUM_TRIES; ++t) {

            int16_t const *entry = first->values + tries[t] * first->dimension;

            float rest[ORDER] = {0};
            uint16_t refined[OV_AMR_WB_MAX_BOOKS] = {0};
            float sum = 0;

            for (size_t i = 0; i < first->dimension; ++i) {
                rest[first->first + i] = residual[first->first + i] - entry[i];
            }

            for (size_t b = NUM_FIRST; b < num; ++b) {

                const bool refines =
                    (books[b].first >= first->first) &&
                    (books[b].first < first->first + first->dimension);

                if (refines) {
                    float distance = 0;
                    search_book(books + b, rest + books[b].first, 1,
                                refined + b, &distance);
                    sum += distance;
                }
            }

            if (sum >= least) {
                continue;
            }

            least = sum;
            indices[f] = tries[t];

            for (size_t b = NUM_FIRST; b < num; ++b) {
                if ((books[b].first >= first->first) &&
                    (books[b].first < first->first + first->dimension)) {
                    indices[b] = refined[b];
                }
            }
        }
    }
}

/******************************************************************************
 *                             PITCH OF THE FRAME
 ******************************************************************************/

/* Speech as the ear weights errors of it, at 6.4 kHz */
static void weight_speech(ov_amr_wb_encoder *self, float const *speech,
                          float (*a)[ORDER + 1], float *out) {

    static const float LOW_PASS[] = {0.13f, 0.23f, 0.28f, 0.23f, 0.13f};
    enum { MEMORY = 3 };

    float x[MEMORY + FRAME];

    memcpy(x, self->decimate, sizeof(self->decimate));

    for (size_t s = 0; s < OV_AMR_WB_SUBFRAMES; ++s) {

        float weighted[ORDER + 1];

        ov_amr_wb_weight(a[s], WEIGHTING, weighted, ORDER);
        ov_amr_wb_residual(weighted, speech + s * SUBFRAME,
                           x + MEMORY + s * SUBFRAME, SUBFRAME);
    }

    ov_amr_wb_deemphasis(x + MEMORY, FRAME, &self->weighted_last);

    for (size_t i = 0; i < OPEN_FRAME; ++i) {
        out[i] = ov_amr_wb_dot(LOW_PASS, x + 2 * i, 5);
    }

    memcpy(self->decimate, x + FRAME, sizeof(self->decimate));
}

/*----------------------------------------------------------------------------*/

/* High pass of third order */
static void filter_periodic(float *memory, float const *signal, float *out,
                            size_t count) {

    static const float B[] = {2.50976563f, -2.50976563f, 0.837890625f};
    static const float A[] = {2.64440918f, -2.35083008f, 0.69995117f};

    for (size_t i = 0; i < count; ++i) {

        const float y = ov_amr_wb_dot(B, memory, 3) - B[2] * signal[i] +
                        ov_amr_wb_dot(A, memory + 3, 3);

        memmove(memory + 1, memory, 2 * sizeof(*memory));
        memmove(memory + 4, memory + 3, 2 * sizeof(*memory));
        memory[0] = signal[i];
        memory[3] = (fabsf(y) < 1e-12f) ? 0 : y;

        out[i] = y;
    }
}

/*----------------------------------------------------------------------------*/

/* How similar is the signal to itself lag samples before? 0 to 1 */
static float get_periodicity(ov_amr_wb_encoder *self, float const *signal,
                             size_t count, size_t lag) {

    float x[OPEN_LAG_MAX + OPEN_FRAME];

    memcpy(x, self->periodic, sizeof(self->periodic));
    filter_periodic(self->periodic_memory, signal, x + OPEN_LAG_MAX, count);
    memcpy(self->periodic, x + count, sizeof(self->periodic));

    float const *now = x + OPEN_LAG_MAX;

    return ov_amr_wb_dot(now, now - lag, count) /
           sqrtf((ov_amr_wb_energy(now, count) + 1) *
                 (ov_amr_wb_energy(now - lag, count) + 1));
}

/*----------------------------------------------------------------------------*/

static int get_median(int const *values) {

    for (size_t i = 0; i < OPEN_HISTORY; ++i) {

        size_t less = 0;
        size_t equal = 0;

        for (size_t j = 0; j < OPEN_HISTORY; ++j) {
            less += (values[j] < values[i]) ? 1 : 0;
            equal += (values[j] == values[i]) ? 1 : 0;
        }

        if ((less <= OPEN_HISTORY / 2) && (less + equal > OPEN_HISTORY / 2)) {
            return values[i];
        }
    }

    return values[0];
}

/*----------------------------------------------------------------------------*/

/* @param signal  has OPEN_LAG_MAX samples before its start
 * @return lag at 12.8 kHz */
static int search_open_lag(ov_amr_wb_encoder *self, float const *signal,
                           size_t count) {

    /* Where the weights are for the least lag, and for the lag before */
    enum { SMALL = 83, CENTER = 98 };

    static const float STEADY = 0.8f;

    float most = -FLT_MAX;
    size_t best = OPEN_LAG_MIN;

    for (size_t lag = OPEN_LAG_MAX; lag >= OPEN_LAG_MIN; --lag) {

        float value = ov_amr_wb_dot(signal, signal - lag, count) *
                      OV_AMR_WB_LAG_WEIGHT[SMALL + lag];

        if (self->steadiness >= STEADY) {
            value *= OV_AMR_WB_LAG_WEIGHT[CENTER + (int)lag - self->steady_lag];
        }

        if (value >= most) {
            most = value;
            best = lag;
        }
    }

    const float periodicity = get_periodicity(self, signal, count, best);

    if (periodicity > PERIODIC) {

        memmove(self->open_lags + 1, self->open_lags,
                (OPEN_HISTORY - 1) * sizeof(*self->open_lags));
        self->open_lags[0] = (int)best;
        self->steady_lag = get_median(self->open_lags);
        self->steadiness = 1;

    } else {
        self->steadiness *= 0.9f;
    }

    ov_amr_wb_vad_tone(&self->vad, periodicity);

    return 2 * (int)best;
}

/*----------------------------------------------------------------------------*/

/* The least one of the lags to be tried around this one */
static int get_least_lag(int lag) {

    const int least = lag - OV_AMR_WB_LAG_WINDOW / 2;
    const int most = OV_AMR_WB_LAG_MAX - OV_AMR_WB_LAG_WINDOW + 1;

    return (least < OV_AMR_WB_LAG_MIN) ? OV_AMR_WB_LAG_MIN
                                       : ((least > most) ? most : least);
}

/******************************************************************************
 *                                 SUBFRAMES
 ******************************************************************************/

static void write_lag(ov_amr_wb_bits *bits, uint8_t mode, bool absolute,
                      int lag, int fraction, int least) {

    const bool low_rate = mode < 2;
    const int steps = low_rate ? 2 : 4;

    if (!absolute) {
        ov_amr_wb_bits_write(
            bits, (uint32_t)((lag - least) * steps + fraction * steps / 4),
            low_rate ? 5 : 6);
        return;
    }

    const int half = low_rate ? OV_AMR_WB_LAG_HALF_8 : OV_AMR_WB_LAG_HALF_9;
    const int quarter = low_rate ? OV_AMR_WB_LAG_MIN : OV_AMR_WB_LAG_QUARTER_9;
    const int num_quarters = 4 * (quarter - OV_AMR_WB_LAG_MIN);

    int index = 0;

    if (lag < quarter) {
        index = 4 * (lag - OV_AMR_WB_LAG_MIN) + fraction;
    } else if (lag < half) {
        index = num_quarters + 2 * (lag - quarter) + fraction / 2;
    } else {
        index = num_quarters + 2 * (half - quarter) + lag - half;
    }

    ov_amr_wb_bits_write(bits, (uint32_t)index, low_rate ? 8 : 9);
}

/*----------------------------------------------------------------------------*/

/* Gain of y which fits best to x */
static float get_gain(float const *x, float const *y, bool clip) {

    const float gain =
        ov_amr_wb_dot(x, y, SUBFRAME) / (ov_amr_wb_energy(y, SUBFRAME) + 1e-3f);

    return fmaxf(0, fminf(clip ? 0.95f : 1.2f, gain));
}

/*----------------------------------------------------------------------------*/

static void subtract(float const *x, float const *y, float gain, float *out) {

    for (size_t i = 0; i < SUBFRAME; ++i) {
        out[i] = x[i] - gain * y[i];
    }
}

/*----------------------------------------------------------------------------*/

/* What goes on from frame to subframe */
typedef struct {

    uint8_t mode;
    ov_amr_wb_bits *bits;

    /* Filter of the speech and as the decoder knows it */
    float const *a;
    float const *a_quantized;

    /* 64 samples and some before */
    float const *speech;
    float *exc;

    /* PCM of this subframe */
    int16_t const *pcm;

    float stability;

} subframe;

/*----------------------------------------------------------------------------*/

/*
 * Errors are weighted: where the speech is strong they are not heard.
 *
 * @param target  the weighted speech without what is left of the subframe
 * before
 * @param h       answer of all filters to a single pulse
 */
static void get_target(ov_amr_wb_encoder const *self, subframe const *sub,
                       float *target, float *h) {

    float weighted[ORDER + 1];
    float memory[ORDER] = {0};
    float error[ORDER + SUBFRAME];

    ov_amr_wb_weight(sub->a, WEIGHTING, weighted, ORDER);

    /* What the decoder is wrong by so far */
    for (size_t i = 0; i < ORDER; ++i) {
        error[i] = sub->speech[(ptrdiff_t)i - ORDER] - self->synthesis[i];
    }

    memcpy(memory, error, sizeof(memory));
    ov_amr_wb_synthesis(sub->a_quantized, ORDER, sub->exc, error + ORDER,
                        SUBFRAME, memory);
    ov_amr_wb_residual(weighted, error + ORDER, target, SUBFRAME);

    float last = self->weighting;
    ov_amr_wb_deemphasis(target, SUBFRAME, &last);

    float pulse[SUBFRAME] = {0};
    memcpy(pulse, weighted, sizeof(weighted));
    memset(memory, 0, sizeof(memory));

    ov_amr_wb_synthesis(sub->a_quantized, ORDER, pulse, h, SUBFRAME, memory);
    last = 0;
    ov_amr_wb_deemphasis(h, SUBFRAME, &last);
}

/*----------------------------------------------------------------------------*/

/* The excitation which gives target, the first half of it */
static void get_ideal_excitation(subframe const *sub, float const *target,
                                 float *out) {

    float weighted[ORDER + 1];
    float memory[ORDER] = {0};
    float x[ORDER + SUBFRAME / 2] = {0};

    ov_amr_wb_weight(sub->a, WEIGHTING, weighted, ORDER);

    x[ORDER] = target[0];

    for (size_t i = 1; i < SUBFRAME / 2; ++i) {
        x[ORDER + i] = target[i] - PREEMPHASIS * target[i - 1];
    }

    ov_amr_wb_synthesis(weighted, ORDER, x + ORDER, x + ORDER, SUBFRAME / 2,
                        memory);
    ov_amr_wb_residual(sub->a_quantized, x + ORDER, out, SUBFRAME / 2);
}

/*----------------------------------------------------------------------------*/

/* What the decoder has to take for the high band to be as strong as it was */
static void write_high_band(ov_amr_wb_encoder *self, subframe const *sub,
                            float const *pitch, float gain_pitch,
                            float const *code, float gain_code, float voicing) {

    float enhanced[SUBFRAME];
    float low[SUBFRAME];
    float high[OV_AMR_WB_SUBFRAME_16K];
    float original[OV_AMR_WB_SUBFRAME_16K];

    ov_amr_wb_excitation_enhance(pitch, gain_pitch, code, gain_code, voicing,
                                 sub->stability, &self->gain_threshold,
                                 enhanced);

    const float estimated = ov_amr_wb_output_synthesize(
        &self->output, sub->a_quantized, enhanced, self->pause > 0, low, high);

    ov_amr_wb_output_high_band(&self->output, sub->a_quantized, ORDER, 0.6f,
                               high);

    for (size_t i = 0; i < OV_AMR_WB_SUBFRAME_16K; ++i) {
        original[i] = sub->pcm[i];
    }

    ov_amr_wb_fir_31(OV_AMR_WB_FIR_6K_7K, 1.0f / 131072, original,
                     self->high_band);

    const float right =
        sqrtf(ov_amr_wb_energy(original, OV_AMR_WB_SUBFRAME_16K) /
              (ov_amr_wb_energy(high, OV_AMR_WB_SUBFRAME_16K) + 1e-3f));

    /* On the way to a pause there is the gain the decoder takes then */
    if (OV_AMR_WB_DTX_HANGOVER == self->dtx.hangover) {
        self->high_trust = 1;
    } else {
        self->high_trust *= (float)self->dtx.hangover / OV_AMR_WB_DTX_HANGOVER;
    }

    const float gain =
        self->high_trust * right + (1 - self->high_trust) * estimated;

    uint32_t best = 0;
    float least = FLT_MAX;

    for (uint32_t i = 0; i < OV_AMR_WB_ENTRIES(OV_AMR_WB_GAINS_HF); ++i) {

        const float distance = fabsf(gain - OV_AMR_WB_GAINS_HF[i] / 16384.0f);

        if (distance < least) {
            least = distance;
            best = i;
        }
    }

    ov_amr_wb_bits_write(sub->bits, best, OV_AMR_WB_GAINS_HF_BITS);
}

/*----------------------------------------------------------------------------*/

/* @return the lag */
static int encode_subframe(ov_amr_wb_encoder *self, subframe const *sub,
                           bool absolute, int least_lag) {

    const bool low_rate = sub->mode < 2;

    float target[SUBFRAME];
    float h[SUBFRAME];
    float ideal[SUBFRAME];

    /* To start with: what would be the excitation without any limits */
    ov_amr_wb_residual(sub->a_quantized, sub->speech, sub->exc, SUBFRAME);

    get_target(self, sub, target, h);
    get_ideal_excitation(sub, target, ideal);
    memcpy(ideal + SUBFRAME / 2, sub->exc + SUBFRAME / 2,
           SUBFRAME / 2 * sizeof(*ideal));

    /* Pitch */

    int fraction = 0;
    const int lag = ov_amr_wb_search_lag(sub->exc, target, h, sub->mode,
                                         absolute, least_lag, &fraction);

    write_lag(sub->bits, sub->mode, absolute, lag, fraction, least_lag);
    ov_amr_wb_pitch_predict(sub->exc, lag, fraction);

    const bool clip = (self->isf_distance < 154) && (self->pitch_gain > 0.9f);

    float pitch[SUBFRAME];
    float filtered_pitch[SUBFRAME];
    float rest[SUBFRAME];

    ov_amr_wb_pitch_smooth(sub->exc, pitch);
    ov_amr_wb_convolve(pitch, h, filtered_pitch);

    float gain_pitch = get_gain(target, filtered_pitch, clip);
    subtract(target, filtered_pitch, gain_pitch, rest);

    if (!low_rate) {

        float filtered[SUBFRAME];
        float other_rest[SUBFRAME];

        ov_amr_wb_convolve(sub->exc, h, filtered);

        const float gain = get_gain(target, filtered, clip);
        subtract(target, filtered, gain, other_rest);

        const bool as_it_is = ov_amr_wb_energy(other_rest, SUBFRAME) <=
                              ov_amr_wb_energy(rest, SUBFRAME);

        if (as_it_is) {
            gain_pitch = gain;
            memcpy(pitch, sub->exc, sizeof(pitch));
            memcpy(filtered_pitch, filtered, sizeof(filtered));
            memcpy(rest, other_rest, sizeof(rest));
        }

        ov_amr_wb_bits_write(sub->bits, as_it_is ? 1 : 0, 1);
    }

    memcpy(sub->exc, pitch, sizeof(pitch));

    /* Code */

    uint8_t positions[OV_AMR_WB_MAX_PULSES] = {0};
    float code[SUBFRAME];
    float filtered_code[SUBFRAME];

    const int code_lag = lag + ((fraction > 2) ? 1 : 0);

    subtract(ideal, pitch, gain_pitch, ideal);
    ov_amr_wb_code_shape(h, self->tilt, code_lag);
    ov_amr_wb_search_code(sub->mode, rest, ideal, h, positions, code,
                          filtered_code);
    ov_amr_wb_pulses_write(sub->bits, sub->mode, positions);
    ov_amr_wb_code_shape(code, self->tilt, code_lag);

    /* Gains */

    const float predicted =
        ov_amr_wb_gain_predict(self->gain_past) * ov_amr_wb_code_norm(code);

    const size_t index =
        ov_amr_wb_search_gains(sub->mode, target, filtered_pitch, filtered_code,
                               gain_pitch, predicted, clip);

    int16_t const *entry =
        low_rate ? OV_AMR_WB_GAINS_6[index] : OV_AMR_WB_GAINS_7[index];

    const float factor = entry[1] / 2048.0f;
    const float gain_code = factor * predicted;

    gain_pitch = entry[0] / 16384.0f;

    ov_amr_wb_bits_write(sub->bits, (uint32_t)index,
                         low_rate ? OV_AMR_WB_GAINS_6_BITS
                                  : OV_AMR_WB_GAINS_7_BITS);
    ov_amr_wb_gain_push(self->gain_past, 20 * log10f(factor));

    self->pitch_gain =
        fmaxf(PITCH_GAIN_MIN, 0.9f * self->pitch_gain + 0.1f * gain_pitch);

    /* Now the encoder has to know what the decoder does */

    const float voicing = ov_amr_wb_voicing(pitch, gain_pitch, code, gain_code);

    self->tilt = 0.25f * (1 + voicing);

    ov_amr_wb_excitation_add(sub->exc, gain_pitch, code, gain_code);

    float synthesis[SUBFRAME];
    ov_amr_wb_synthesis(sub->a_quantized, ORDER, sub->exc, synthesis, SUBFRAME,
                        self->synthesis);

    self->weighting = target[SUBFRAME - 1] -
                      gain_pitch * filtered_pitch[SUBFRAME - 1] -
                      gain_code * filtered_code[SUBFRAME - 1];

    if (OV_AMR_WB_NUM_MODES - 1 == sub->mode) {
        write_high_band(self, sub, pitch, gain_pitch, code, gain_code, voicing);
    }

    return lag;
}

/******************************************************************************
 *                                   PAUSES
 ******************************************************************************/

/* @return true if this frame shall be comfort noise */
static bool pause_next(pause_state *self, bool speech) {

    if (self->elapsed < INT16_MAX) {
        ++self->elapsed;
    }

    if (speech) {
        self->hangover = OV_AMR_WB_DTX_HANGOVER;
        return false;
    }

    if (0 == self->hangover) {
        self->elapsed = 0;
        return true;
    }

    --self->hangover;
    return self->elapsed + self->hangover < OV_AMR_WB_DTX_ELAPSED;
}

/*----------------------------------------------------------------------------*/

static void pause_learn(pause_state *self, uint8_t mode, float const *isf,
                        float const *exc) {

    /* The excitation is stronger than the one of the decoder would be */
    static const float TOO_MUCH[OV_AMR_WB_NUM_MODES] = {
        230 / 128.0f, 179 / 128.0f, 141 / 128.0f, 128 / 128.0f, 122 / 128.0f,
        115 / 128.0f, 115 / 128.0f, 115 / 128.0f, 115 / 128.0f};

    self->newest = (self->newest + 1) % OV_AMR_WB_DTX_HISTORY;

    const float energy = fmaxf(1, ov_amr_wb_energy(exc, FRAME)) / FRAME;

    self->level[self->newest] = log2f(energy) - TOO_MUCH[mode];
    memcpy(self->isf[self->newest], isf, sizeof(self->isf[0]));
}

/*----------------------------------------------------------------------------*/

/*
 * Mean of the last frames. Up to 2 ones which are quite different are replaced
 * by the one which is the most usual one.
 *
 * @return sum of all distances
 */
static float pause_mean_isf(pause_state const *self, float *isf) {

    enum { NUM = OV_AMR_WB_DTX_HISTORY };
    static const float TOO_FAR = 2.25f;

    float distances[NUM] = {0};
    float all = 0;

    for (size_t i = 0; i < NUM; ++i) {

        for (size_t j = 0; j < NUM; ++j) {
            for (size_t k = 0; k < ORDER; ++k) {
                const float d = self->isf[i][k] - self->isf[j][k];
                distances[i] += d * d;
            }
        }

        all += distances[i];
    }

    size_t usual = 0;

    for (size_t i = 1; i < NUM; ++i) {
        usual = (distances[i] < distances[usual]) ? i : usual;
    }

    size_t use[NUM];

    for (size_t i = 0; i < NUM; ++i) {

        size_t farther = 0;

        for (size_t j = 0; j < NUM; ++j) {
            farther += (distances[j] > distances[i]) ? 1 : 0;
        }

        const bool replace =
            (farther < 2) && (distances[i] > TOO_FAR * distances[usual]);
        use[i] = replace ? usual : i;
    }

    memset(isf, 0, ORDER * sizeof(*isf));

    for (size_t i = 0; i < NUM; ++i) {
        for (size_t k = 0; k < ORDER; ++k) {
            isf[k] += self->isf[use[i]][k] / NUM;
        }
    }

    return all;
}

/*----------------------------------------------------------------------------*/

/* Parameters of the comfort noise. @param isf gets what the decoder has */
static void pause_write(pause_state *self, ov_amr_wb_bits *bits, float *isf,
                        float *exc) {

    /* From here on the noise is not the same for a longer time */
    static const float DISTANCE_MAX = 33554432;
    static const float LEVEL_CHANGE_MAX = 180 / 128.0f;

    static const float LEVEL_STEPS = 5.25f;

    float residual[ORDER];
    const float distance = pause_mean_isf(self, residual);

    float level = 0;
    float change = 0;

    for (size_t i = 0; i < OV_AMR_WB_DTX_HISTORY; ++i) {
        level += self->level[i] / OV_AMR_WB_DTX_HISTORY;
    }

    for (size_t i = 0; i < OV_AMR_WB_DTX_HISTORY; ++i) {
        change += fabsf(self->level[i] - level);
    }

    size_t num = 0;
    uint16_t indices[OV_AMR_WB_MAX_BOOKS] = {0};
    ov_amr_wb_codebook const *books = ov_amr_wb_noise_books(&num);

    for (size_t i = 0; i < ORDER; ++i) {
        residual[i] -= OV_AMR_WB_ISF_NOISE_MEAN[i];
    }

    for (size_t b = 0; b < num; ++b) {
        float ignored = 0;
        search_book(books + b, residual + books[b].first, 1, indices + b,
                    &ignored);
        ov_amr_wb_bits_write(bits, indices[b], books[b].bits);
    }

    ov_amr_wb_noise_dequantize(indices, isf);

    /* (of the amplitude: half of the one of the power) */
    const float step =
        fminf(63, fmaxf(0, floorf(LEVEL_STEPS * (level / 2 + 1))));

    ov_amr_wb_bits_write(bits, (uint32_t)step, 6);
    ov_amr_wb_bits_write(
        bits,
        ((distance >= DISTANCE_MAX) || (change > LEVEL_CHANGE_MAX)) ? 1 : 0, 1);

    ov_amr_wb_noise_excitation(&self->seed, exp2f(step / LEVEL_STEPS - 1), exc);
}

/*----------------------------------------------------------------------------*/

/* Not each frame is sent */
static size_t pause_put_out(pause_state *self, uint8_t mode,
                            ov_amr_wb_bits *bits, uint8_t *frame) {

    /* The first SID tells that the pause starts, the decoder takes the noise of
     * the last frames then. The next one has parameters, then each 8th. */
    static const int FIRST_UPDATE = 3;
    static const int UPDATE = 8;

    static const uint8_t UPDATE_FLAG = 0x10;

    const bool first = self->was_speech;

    --self->until_update;
    self->was_speech = false;

    const bool update = (!first) && (self->until_update <= 0);

    if (first) {
        self->until_update = FIRST_UPDATE;
        memset(bits, 0, sizeof(*bits));
    } else if (update) {
        self->until_update = UPDATE;
    } else {
        frame[0] = (OV_AMR_WB_TYPE_NO_DATA << 3) | 0x04;
        return 1;
    }

    frame[0] = (OV_AMR_WB_TYPE_SID << 3) | 0x04;
    ov_amr_wb_bits_pack(bits, OV_AMR_WB_TYPE_SID, frame + 1);
    frame[5] |= (uint8_t)((update ? UPDATE_FLAG : 0) | mode);

    return ov_amr_wb_frame_octets(OV_AMR_WB_TYPE_SID);
}

/******************************************************************************
 *                                   FRAMES
 ******************************************************************************/

static void encode_pause(ov_amr_wb_encoder *self, uint8_t mode, float const *a,
                         float const *isf, float const *speech,
                         ov_amr_wb_bits *bits) {

    float noise_isf[ORDER];
    float isp[ORDER];
    float noise_a[ORDER + 1];
    float exc[FRAME];

    ov_amr_wb_residual(a, speech, exc, FRAME);
    pause_learn(&self->dtx, mode, isf, exc);
    pause_write(&self->dtx, bits, noise_isf, exc);

    ov_amr_wb_isf_to_isp(noise_isf, isp, ORDER);
    ov_amr_wb_isp_to_lpc(isp, noise_a, ORDER);

    for (size_t s = 0; s < OV_AMR_WB_SUBFRAMES; ++s) {

        float low[SUBFRAME];
        float high[OV_AMR_WB_SUBFRAME_16K];

        ov_amr_wb_output_synthesize(&self->output, noise_a, exc + s * SUBFRAME,
                                    true, low, high);
        ov_amr_wb_output_high_band(&self->output, noise_a, ORDER, 0.6f, high);
    }

    reset_speech(self);
    memcpy(self->isf_quantized, noise_isf, sizeof(self->isf_quantized));
}

/*----------------------------------------------------------------------------*/

static void encode_speech(ov_amr_wb_encoder *self, uint8_t mode,
                          int16_t const *pcm, float const *speech,
                          float (*a)[ORDER + 1], float const *isf,
                          int const *open_lags, ov_amr_wb_bits *bits) {

    size_t num = 0;
    uint16_t indices[OV_AMR_WB_MAX_BOOKS] = {0};
    ov_amr_wb_codebook const *books = ov_amr_wb_isf_books(mode, &num);

    quantize_isf(mode, isf, self->isf_residual, indices);

    for (size_t b = 0; b < num; ++b) {
        ov_amr_wb_bits_write(bits, indices[b], books[b].bits);
    }

    float isf_quantized[ORDER];
    float isp[ORDER];
    float a_quantized[OV_AMR_WB_SUBFRAMES][ORDER + 1];

    ov_amr_wb_isf_dequantize(mode, indices, self->isf_residual, isf_quantized);

    const float stability =
        ov_amr_wb_isf_stability(isf_quantized, self->isf_quantized);

    memcpy(self->isf_quantized, isf_quantized, sizeof(self->isf_quantized));
    ov_amr_wb_isf_to_isp(isf_quantized, isp, ORDER);

    if (self->first_frame) {
        self->first_frame = false;
        memcpy(self->isp_quantized, isp, sizeof(self->isp_quantized));
    }

    ov_amr_wb_isp_interpolate(self->isp_quantized, isp, a_quantized);
    memcpy(self->isp_quantized, isp, sizeof(self->isp_quantized));

    if (self->pause > 0) {

        float exc[FRAME];

        for (size_t s = 0; s < OV_AMR_WB_SUBFRAMES; ++s) {
            ov_amr_wb_residual(a_quantized[s], speech + s * SUBFRAME,
                               exc + s * SUBFRAME, SUBFRAME);
        }

        pause_learn(&self->dtx, mode, isf_quantized, exc);
    }

    int least_lag = OV_AMR_WB_LAG_MIN;

    for (size_t s = 0; s < OV_AMR_WB_SUBFRAMES; ++s) {

        const bool absolute = (0 == s) || ((2 == s) && (0 != mode));

        const subframe sub = {
            .mode = mode,
            .bits = bits,
            .a = a[s],
            .a_quantized = a_quantized[s],
            .speech = speech + s * SUBFRAME,
            .exc = self->exc + OV_AMR_WB_PAST + s * SUBFRAME,
            .pcm = pcm + s * OV_AMR_WB_SUBFRAME_16K,
            .stability = stability,
        };

        if (absolute) {
            least_lag = get_least_lag(open_lags[s / 2]);
        }

        const int lag = encode_subframe(self, &sub, absolute, least_lag);

        if (absolute) {
            least_lag = get_least_lag(lag);
        }
    }

    memmove(self->exc, self->exc + FRAME, OV_AMR_WB_PAST * sizeof(*self->exc));
}

/*----------------------------------------------------------------------------*/

/* Is there a sharp peak within the spectrum? */
static void update_isf_distance(ov_amr_wb_encoder *self, float const *isf) {

    static const float MAX = 307;

    float least = FLT_MAX;

    for (size_t i = 1; i < ORDER - 1; ++i) {
        least = fminf(least, isf[i] - isf[i - 1]);
    }

    self->isf_distance =
        fminf(MAX, 0.8f * fminf(MAX, self->isf_distance) + 0.2f * least);
}

/*----------------------------------------------------------------------------*/

size_t ov_amr_wb_encoder_encode(ov_amr_wb_encoder *self, uint8_t mode, bool dtx,
                                int16_t const pcm[OV_AMR_WB_FRAME_SAMPLES],
                                uint8_t *frame, size_t capacity) {

    if ((0 == self) || (0 == pcm) || (0 == frame) ||
        (mode >= OV_AMR_WB_NUM_MODES) ||
        (capacity < ov_amr_wb_frame_octets(mode))) {
        return 0;
    }

    ov_amr_wb_bits bits = {0};

    /* Input */

    float window[WINDOW];
    float const *speech = window + BEFORE;
    float *newest = window + WINDOW - FRAME - INEXACT;

    memcpy(window, self->speech, sizeof(self->speech));
    preprocess(self, pcm, newest);
    memcpy(self->speech, window + FRAME, sizeof(self->speech));

    const bool is_speech = ov_amr_wb_vad_detect(&self->vad, newest);
    self->pause = is_speech ? 0 : self->pause + 1;

    const bool noise = dtx && pause_next(&self->dtx, is_speech);

    /* Spectrum */

    double r[ORDER + 1];
    float isp[ORDER];
    float isf[ORDER];
    float a[OV_AMR_WB_SUBFRAMES][ORDER + 1];

    autocorrelate(self, window, r);
    solve(r, self->a);

    memcpy(isp, self->isp, sizeof(isp));
    lpc_to_isp(self->a, isp);
    ov_amr_wb_isp_interpolate(self->isp, isp, a);
    memcpy(self->isp, isp, sizeof(self->isp));

    isp_to_isf(isp, isf);
    update_isf_distance(self, isf);

    /* Pitch: for the short frames of mode 0 there is just one */

    float weighted[OPEN_LAG_MAX + OPEN_FRAME];
    float *now = weighted + OPEN_LAG_MAX;
    int open_lags[2];

    memcpy(weighted, self->weighted, sizeof(self->weighted));
    weight_speech(self, speech, a, now);
    memcpy(self->weighted, weighted + OPEN_FRAME, sizeof(self->weighted));

    if (0 == mode) {
        open_lags[0] = search_open_lag(self, now, OPEN_FRAME);
        open_lags[1] = open_lags[0];
    } else {
        open_lags[0] = search_open_lag(self, now, OPEN_FRAME / 2);
        open_lags[1] =
            search_open_lag(self, now + OPEN_FRAME / 2, OPEN_FRAME / 2);
    }

    if (noise) {
        encode_pause(self, mode, a[OV_AMR_WB_SUBFRAMES - 1], isf, speech,
                     &bits);
        return pause_put_out(&self->dtx, mode, &bits, frame);
    }

    ov_amr_wb_bits_write(&bits, is_speech ? 1 : 0, 1);
    encode_speech(self, mode, pcm, speech, a, isf, open_lags, &bits);

    self->dtx.was_speech = true;
    self->dtx.until_update = 8;

    frame[0] = (uint8_t)((mode << 3) | 0x04);
    ov_amr_wb_bits_pack(&bits, mode, frame + 1);

    return ov_amr_wb_frame_octets(mode);
}
