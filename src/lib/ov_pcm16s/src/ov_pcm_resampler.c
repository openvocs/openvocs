/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)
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
*//**

        @author         Michael J. Beer, DLR/GSOC

        ------------------------------------------------------------------------
*/

#include "../include/ov_pcm_resampler.h"

#include <limits.h>
#include <math.h>
#include <ov_arch/ov_arch_math.h>
#include <ov_base/ov_utils.h>
#include <string.h>

/*****************************************************************************

    Band limited interpolation with a windowed sinc kernel, see
    https://ccrma.stanford.edu/~jos/resample/

    The kernel is a low pass whose cutoff lies below the lower one of the two
    Nyquist frequencies. Thus downsampling does not alias and upsampling does
    not leave images.

    The streaming variant keeps the tail of the input it has seen. A frame
    continues the frame before it and there are no discontinuities at the
    frame borders. The price is a constant delay of `half_width` input samples.

 ****************************************************************************/

/* Number of zero crossings of the sinc on each side of the kernel centre */
#define ZERO_CROSSINGS 24.0

/* Cutoff relative to the lower Nyquist frequency - leaves room for the
 * transition band of the filter */
#define CUTOFF_FACTOR 0.9

/* Kernels beyond this size are refused: The ratio of the rates is absurd */
#define MAX_HALF_WIDTH ((size_t)1 << 16)

/* The largest ratio of the rates, in both directions: The one which yields
 * a kernel of MAX_HALF_WIDTH when downsampling (about 2457) */
#define MAX_RATIO ((double)MAX_HALF_WIDTH * CUTOFF_FACTOR / ZERO_CROSSINGS)

/* Cap total kernel taps per uncached call to prevent CPU DoS on extreme ratios */
#define MAX_UNCACHED_TAPS ((uint64_t)1 << 26)

/* Coefficient tables beyond this number of entries are not built, the
 * coefficients are calculated when required instead */
#define MAX_TABLE_ENTRIES ((size_t)1 << 20)

/* If there is no table with a row for each phase which might occur, a table
 * with this number of phases is built and the rows next to the actual phase
 * are interpolated linearly */
#define INTERPOLATED_PHASES ((size_t)512)

/*----------------------------------------------------------------------------*/

struct ov_pcm_16_resampler {

    double samplerate_in_hz;
    double samplerate_out_hz;

    /* Input samples per output sample */
    double step;

    /* Cutoff of the kernel as fraction of the input sample rate * 2 */
    double cutoff;

    /* Taps on each side of the kernel centre, in input samples */
    size_t half_width;

    /* If both rates are integers, the position of an output sample is
     * exact: out_index * decimation / interpolation */
    bool exact;
    uint64_t interpolation;
    uint64_t decimation;

    /* Rows of (2 * half_width) coefficients. Either
     * - `interpolation` rows, one for each phase which might occur
     *   (table_is_exact), or
     * - INTERPOLATED_PHASES + 1 rows for equidistant phases from 0 to 1
     * Might be 0 - then the coefficients are calculated when required */
    double *table;
    bool table_is_exact;

    /* Used if there is no table */
    double *scratch;

    /* The last 2 * half_width input samples seen */
    int16_t *history;

    /* Number of input samples consumed / output samples produced so far.
     * If `exact`, whole periods (`decimation` input samples, which yield
     * `interpolation` output samples) are dropped from both, see
     * drop_whole_periods() */
    uint64_t in_count;
    uint64_t out_count;
};

/*----------------------------------------------------------------------------*/

static double kernel(double x, double cutoff, double half_width) {

    if (fabs(x) >= half_width) {
        return 0;
    }

    double u = x / half_width;

    /* Blackman window */
    double window = 0.42 + 0.5 * cos(M_PI * u) + 0.08 * cos(2.0 * M_PI * u);

    double arg = M_PI * cutoff * x;
    double sinc = (0 == arg) ? 1.0 : sin(arg) / arg;

    return cutoff * sinc * window;
}

/*----------------------------------------------------------------------------*/

/**
 * Coefficients for an output sample which lies `frac` (0 <= frac < 1) behind
 * an input sample. coefficients[k] belongs to the input sample which lies
 * (frac + half_width - 1 - k) input samples before the centre of the kernel.
 * The coefficients are scaled to sum up to 1.
 */
static void coefficients_for(ov_pcm_16_resampler const *self, double frac,
                             double *coefficients) {

    const size_t taps = 2 * self->half_width;
    const double hw = (double)self->half_width;

    double sum = 0;

    for (size_t k = 0; k < taps; ++k) {
        coefficients[k] = kernel(frac + hw - 1.0 - (double)k, self->cutoff, hw);
        sum += coefficients[k];
    }

    if (0 != sum) {
        for (size_t k = 0; k < taps; ++k) {
            coefficients[k] /= sum;
        }
    }
}

/*----------------------------------------------------------------------------*/

static int16_t to_int16(double value) {

    if (!isfinite(value)) {
        if (isnan(value)) {
            return 0;
        }
        return (value > 0.0) ? INT16_MAX : INT16_MIN;
    }

    value = round(value);

    if (value > INT16_MAX) {
        return INT16_MAX;
    } else if (value < INT16_MIN) {
        return INT16_MIN;
    } else {
        return (int16_t)value;
    }
}

/*----------------------------------------------------------------------------*/

static uint64_t gcd(uint64_t a, uint64_t b) {

    while (0 != b) {
        uint64_t t = a % b;
        a = b;
        b = t;
    }

    return a;
}

/*----------------------------------------------------------------------------*/

static bool is_integral_rate(double rate) {
    return (rate == floor(rate)) && (rate <= (double)UINT32_MAX);
}

/*----------------------------------------------------------------------------*/

ov_pcm_16_resampler *ov_pcm_16_resampler_create(double samplerate_in_hz,
                                                double samplerate_out_hz) {

    ov_pcm_16_resampler *resampler = 0;

    if ((!isfinite(samplerate_in_hz)) || (!isfinite(samplerate_out_hz)) ||
        (0 >= samplerate_in_hz) || (0 >= samplerate_out_hz)) {
        ov_log_error("Cannot create resampler: Invalid sample rates");
        goto error;
    }

    /* Upsampling needs no larger kernel, but each input sample yields
     * `ratio` output samples - and a tiny step breaks the arithmetic of the
     * positions */
    if ((samplerate_out_hz / samplerate_in_hz > MAX_RATIO) ||
        (samplerate_in_hz / samplerate_out_hz > MAX_RATIO)) {
        ov_log_error("Cannot create resampler: Ratio of sample rates too "
                     "large");
        goto error;
    }

    double cutoff = CUTOFF_FACTOR;

    if (samplerate_out_hz < samplerate_in_hz) {
        cutoff *= samplerate_out_hz / samplerate_in_hz;
    }

    double half_width_d = ceil(ZERO_CROSSINGS / cutoff);

    if ((!isfinite(half_width_d)) || (half_width_d > (double)MAX_HALF_WIDTH)) {
        ov_log_error("Cannot create resampler: Ratio of sample rates too "
                     "large");
        goto error;
    }

    resampler = calloc(1, sizeof(ov_pcm_16_resampler));

    if (0 == resampler) {
        goto error;
    }

    resampler->samplerate_in_hz = samplerate_in_hz;
    resampler->samplerate_out_hz = samplerate_out_hz;
    resampler->step = samplerate_in_hz / samplerate_out_hz;
    resampler->cutoff = cutoff;
    resampler->half_width = (size_t)half_width_d;

    if (samplerate_in_hz == samplerate_out_hz) {
        /* Nothing to filter - samples are just copied */
        return resampler;
    }

    const size_t taps = 2 * resampler->half_width;

    resampler->history = calloc(taps, sizeof(int16_t));

    if (0 == resampler->history) {
        goto error;
    }

    size_t rows = 0;

    if (is_integral_rate(samplerate_in_hz) &&
        is_integral_rate(samplerate_out_hz)) {

        uint64_t in = (uint64_t)samplerate_in_hz;
        uint64_t out = (uint64_t)samplerate_out_hz;
        uint64_t divisor = gcd(in, out);

        resampler->exact = true;
        resampler->interpolation = out / divisor;
        resampler->decimation = in / divisor;

        if (resampler->interpolation <= MAX_TABLE_ENTRIES / taps) {
            rows = (size_t)resampler->interpolation;
            resampler->table_is_exact = true;
        }
    }

    if ((0 == rows) && (INTERPOLATED_PHASES + 1 <= MAX_TABLE_ENTRIES / taps)) {
        rows = INTERPOLATED_PHASES + 1;
    }

    if (0 != rows) {

        resampler->table = calloc(rows * taps, sizeof(double));

        if (0 == resampler->table) {
            goto error;
        }

        const double phases = resampler->table_is_exact
                                  ? (double)rows
                                  : (double)INTERPOLATED_PHASES;

        for (size_t row = 0; row < rows; ++row) {
            coefficients_for(resampler, (double)row / phases,
                             resampler->table + row * taps);
        }

    } else {

        resampler->scratch = calloc(taps, sizeof(double));

        if (0 == resampler->scratch) {
            goto error;
        }
    }

    return resampler;

error:

    return ov_pcm_16_resampler_free(resampler);
}

/*----------------------------------------------------------------------------*/

ov_pcm_16_resampler *ov_pcm_16_resampler_free(ov_pcm_16_resampler *self) {

    if (0 == self) {
        return 0;
    }

    free(self->table);
    free(self->scratch);
    free(self->history);
    free(self);

    return 0;
}

/*----------------------------------------------------------------------------*/

/**
 * Position of output sample `out_index` in the input stream:
 * `*index` + `*frac` input samples, 0 <= *frac < 1 .
 * `*phase` is the row of the coefficient table if there is one.
 */
static void position_of(ov_pcm_16_resampler const *self, uint64_t out_index,
                        uint64_t *index, double *frac, size_t *phase) {

    if (self->exact) {

        uint64_t pos = out_index * self->decimation;
        uint64_t remainder = pos % self->interpolation;

        *index = pos / self->interpolation;
        *phase = (size_t)remainder;
        *frac = (double)remainder / (double)self->interpolation;

    } else {

        double pos = (double)out_index * self->step;
        double whole = floor(pos);

        *index = (uint64_t)whole;
        *phase = 0;
        *frac = pos - whole;
    }
}

/*----------------------------------------------------------------------------*/

/**
 * Number of output samples which become due if `num_in_samples` more input
 * samples arrive: All those whose position lies before the end of the input.
 * @return false if the positions would not fit 64 bit
 */
static bool due_out_samples(ov_pcm_16_resampler const *self,
                            size_t num_in_samples, size_t *due) {

    if ((uint64_t)num_in_samples > UINT64_MAX - self->in_count) {
        return false;
    }

    const uint64_t end = self->in_count + num_in_samples;

    uint64_t next = 0;

    if (self->exact) {

        /* position_of() multiplies indices up to `next` with `decimation`,
         * which is at most end * interpolation + decimation */
        if (end > (UINT64_MAX - self->decimation) / self->interpolation) {
            return false;
        }

        /* out_index * decimation / interpolation < end */
        next = (end * self->interpolation + self->decimation - 1) /
               self->decimation;

    } else {

        const double next_d = ceil((double)end / self->step);

        /* Far below the limit of 64 bit, and where double is still exact
         * enough for the loops below */
        if (!(next_d < 0x1p52)) {
            return false;
        }

        next = (uint64_t)next_d;

        uint64_t index = 0;
        double frac = 0;
        size_t phase = 0;

        /* Rounding must not disagree with position_of() */

        for (position_of(self, next, &index, &frac, &phase); index < end;
             position_of(self, next, &index, &frac, &phase)) {
            ++next;
        }

        while (next > self->out_count) {

            position_of(self, next - 1, &index, &frac, &phase);

            if (index < end) {
                break;
            }

            --next;
        }
    }

    *due = 0;

    if (next > self->out_count) {

        if (next - self->out_count > (uint64_t)SSIZE_MAX) {
            return false;
        }

        *due = (size_t)(next - self->out_count);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/**
 * The positions are periodic if `exact`: Output sample out_index +
 * interpolation lies exactly `decimation` input samples behind output sample
 * out_index. Dropping whole periods from both counters changes no position
 * relative to the input - and keeps their products with the rates far from
 * overflowing, however long the stream runs.
 */
static void drop_whole_periods(ov_pcm_16_resampler *self) {

    if (!self->exact) {
        return;
    }

    uint64_t periods = self->out_count / self->interpolation;
    periods = OV_MIN(periods, self->in_count / self->decimation);

    self->out_count -= periods * self->interpolation;
    self->in_count -= periods * self->decimation;
}

/*----------------------------------------------------------------------------*/

static void remember_input(ov_pcm_16_resampler *self, int16_t const *in,
                           size_t num_in_samples) {

    const size_t taps = 2 * self->half_width;

    if (num_in_samples >= taps) {

        memcpy(self->history, in + (num_in_samples - taps),
               taps * sizeof(int16_t));

    } else {

        memmove(self->history, self->history + num_in_samples,
                (taps - num_in_samples) * sizeof(int16_t));

        memcpy(self->history + (taps - num_in_samples), in,
               num_in_samples * sizeof(int16_t));
    }

    self->in_count += num_in_samples;
}

/*----------------------------------------------------------------------------*/

/**
 * Applies one row of coefficients to the input samples up to the one at
 * `newest` (index into `in`). The older ones are taken from the history
 * if `in` does not reach back far enough.
 */
static double filter(ov_pcm_16_resampler const *self,
                     double const *coefficients, int16_t const *in,
                     size_t newest) {

    const size_t taps = 2 * self->half_width;

    double sum = 0;
    size_t k = 0;

    if (newest + 1 < taps) {

        const size_t from_history = taps - (newest + 1);

        for (; k < from_history; ++k) {
            sum += coefficients[k] * self->history[newest + 1 + k];
        }
    }

    /* k is the first tap which is found in `in` */
    int16_t const *from_input = in + (newest + 1 + k - taps);
    double const *remaining = coefficients + k;

    for (size_t i = 0; i < taps - k; ++i) {
        sum += remaining[i] * from_input[i];
    }

    return sum;
}

/*----------------------------------------------------------------------------*/

static ssize_t copy_samples(int16_t const *in, size_t num_in_samples,
                            int16_t *out, size_t out_samples_capacity) {

    if (num_in_samples > (size_t)SSIZE_MAX) {
        return -1;
    }

    if ((0 != out) && (num_in_samples <= out_samples_capacity)) {
        memmove(out, in, num_in_samples * sizeof(int16_t));
    }

    return (ssize_t)num_in_samples;
}

/*----------------------------------------------------------------------------*/

static bool buffers_overlap(int16_t const *in, size_t num_in,
                            int16_t const *out, size_t num_out) {

    if ((0 == in) || (0 == out) || (0 == num_in) || (0 == num_out)) {
        return false;
    }

    if ((num_in > SIZE_MAX / sizeof(int16_t)) ||
        (num_out > SIZE_MAX / sizeof(int16_t))) {
        return true;
    }

    const uintptr_t in_start = (uintptr_t)in;
    const uintptr_t out_start = (uintptr_t)out;
    const size_t in_bytes = num_in * sizeof(int16_t);
    const size_t out_bytes = num_out * sizeof(int16_t);

    if (in_start == out_start) {
        return true;
    }
    if (in_start < out_start) {
        return (out_start - in_start) < in_bytes;
    }
    return (in_start - out_start) < out_bytes;
}

/*----------------------------------------------------------------------------*/

ssize_t ov_pcm_16_resample(ov_pcm_16_resampler *self, int16_t const *in,
                           size_t num_in_samples, int16_t *out,
                           size_t out_samples_capacity) {

    if (0 == in) {
        return -1;
    }

    if (0 == num_in_samples) {
        return 0;
    }

    if (0 == self) {
        return -1;
    }

    if (self->samplerate_in_hz == self->samplerate_out_hz) {
        return copy_samples(in, num_in_samples, out, out_samples_capacity);
    }

    drop_whole_periods(self);

    size_t num_out_samples = 0;

    if (!due_out_samples(self, num_in_samples, &num_out_samples)) {
        return -1;
    }

    const size_t taps = 2 * self->half_width;

    if ((0 == self->table) && (0 < taps) &&
        (num_out_samples > MAX_UNCACHED_TAPS / (uint64_t)taps)) {
        return -1;
    }

    if ((0 == out) || (0 == out_samples_capacity) ||
        (num_out_samples > out_samples_capacity)) {
        /* Nothing done - the caller might retry with a larger buffer */
        return (ssize_t)num_out_samples;
    }

    if (buffers_overlap(in, num_in_samples, out, num_out_samples)) {
        return -1;
    }

    for (size_t m = 0; m < num_out_samples; ++m) {

        uint64_t index = 0;
        double frac = 0;
        size_t phase = 0;

        position_of(self, self->out_count + m, &index, &frac, &phase);

        /* The newest sample the kernel covers is the one at `index`, which
         * lies within `in`. */
        const size_t newest = (size_t)(index - self->in_count);

        double sum = 0;

        if (self->table_is_exact) {

            sum = filter(self, self->table + phase * taps, in, newest);

        } else if (0 != self->table) {

            /* 0 <= frac < 1, hence row + 1 is still within the table */
            const double pos = frac * (double)INTERPOLATED_PHASES;
            const size_t row = (size_t)pos;
            const double weight = pos - (double)row;

            double const *coefficients = self->table + row * taps;

            sum = (1.0 - weight) * filter(self, coefficients, in, newest) +
                  weight * filter(self, coefficients + taps, in, newest);

        } else {

            coefficients_for(self, frac, self->scratch);
            sum = filter(self, self->scratch, in, newest);
        }

        out[m] = to_int16(sum);
    }

    self->out_count += num_out_samples;
    remember_input(self, in, num_in_samples);
    drop_whole_periods(self);

    return (ssize_t)num_out_samples;
}

size_t ov_pcm_16_resampler_delay_samples(ov_pcm_16_resampler const *self) {

    if ((0 == self) || (self->samplerate_in_hz == self->samplerate_out_hz)) {
        return 0;
    }

    return self->half_width;
}

/*****************************************************************************
                   Stateless variant for a complete signal
 ****************************************************************************/

ssize_t ov_pcm_16_resample_uncached(ov_pcm_16_resampler const *self,
                                    int16_t const *in,
                                    const size_t num_in_samples, int16_t *out,
                                    const size_t out_samples_capacity) {

    if (0 == self) {
        goto error;
    }

    if (0 == in) {
        goto error;
    }

    if (0 == num_in_samples) {
        return 0;
    }

    if (self->samplerate_in_hz == self->samplerate_out_hz) {

        if (num_in_samples > (size_t)SSIZE_MAX) {
            goto error;
        }

        size_t to_copy = num_in_samples;

        if ((0 != out) && (0 != out_samples_capacity) &&
            (to_copy > out_samples_capacity)) {
            to_copy = out_samples_capacity;
        }

        if (0 > copy_samples(in, to_copy, out, out_samples_capacity)) {
            goto error;
        }

        return (ssize_t)num_in_samples;
    }

    /* Keep indices within IEEE-754 double exact integer precision (2^53) */
    if (num_in_samples > (1ULL << 50)) {
        goto error;
    }

    const double num_out_samples_d = round((double)num_in_samples / self->step);

    if ((!isfinite(num_out_samples_d)) || (0 > num_out_samples_d) ||
        (num_out_samples_d > (double)(1ULL << 50))) {
        goto error;
    }

    const size_t num_out_samples = (size_t)num_out_samples_d;
    const uint64_t taps_per_sample = 2 * (uint64_t)self->half_width + 1;

    if ((0 == out) || (0 == out_samples_capacity)) {
        if (num_out_samples > MAX_UNCACHED_TAPS / taps_per_sample) {
            goto error;
        }
        return (ssize_t)num_out_samples;
    }

    const size_t num_out_samples_to_generate =
        OV_MIN(num_out_samples, out_samples_capacity);

    if (num_out_samples_to_generate > MAX_UNCACHED_TAPS / taps_per_sample) {
        goto error;
    }

    if (buffers_overlap(in, num_in_samples, out, num_out_samples_to_generate)) {
        goto error;
    }

    const double hw = (double)self->half_width;

    /* Samples outside of `in` are taken as silence, there is no delay */

    for (size_t m = 0; m < num_out_samples_to_generate; ++m) {

        const double centre = (double)m * self->step;

        double sum = 0;
        double weight = 0;

        /* The weights of the whole kernel are scaled to 1, whether its
         * samples lie within the signal or not: Unity gain, and silence
         * beyond the edges. */

        const int64_t first = (int64_t)ceil(centre - hw);
        const int64_t last = (int64_t)floor(centre + hw);

        for (int64_t i = first; i <= last; ++i) {

            const double n = (double)i;
            const double c = kernel(centre - n, self->cutoff, hw);

            weight += c;

            if ((0 <= i) && ((size_t)i < num_in_samples)) {
                sum += c * in[(size_t)i];
            }
        }

        if (0 != weight) {
            sum /= weight;
        }

        out[m] = to_int16(sum);
    }

    return (ssize_t)num_out_samples;

error:

    return -1;
}
