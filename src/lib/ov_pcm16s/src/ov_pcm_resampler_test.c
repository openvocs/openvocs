/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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

#include "ov_pcm_resampler.c"
#include <ov_test/ov_test.h>

/*----------------------------------------------------------------------------*/

static int ov_pcm_16_resampler_create_test(void) {

    testrun(0 == ov_pcm_16_resampler_create(0, 0));
    testrun(0 == ov_pcm_16_resampler_create(NAN, 8000));
    testrun(0 == ov_pcm_16_resampler_create(8000, INFINITY));
    testrun(0 == ov_pcm_16_resampler_create(-8000, 8000));

    // The ratio is limited in both directions
    testrun(0 == ov_pcm_16_resampler_create(48000, 1));
    testrun(0 == ov_pcm_16_resampler_create(1, 48000));
    testrun(0 == ov_pcm_16_resampler_create(1, 1e9));
    testrun(0 == ov_pcm_16_resampler_create(1e-300, 1));
    testrun(0 == ov_pcm_16_resampler_create(5e-324, 1));
    testrun(0 == ov_pcm_16_resampler_create(1, 1e300));

    double limits[][2] = {{2400, 1}, {1, 2400}};

    for (size_t i = 0; i < 2; ++i) {
        ov_pcm_16_resampler *r =
            ov_pcm_16_resampler_create(limits[i][0], limits[i][1]);
        testrun(0 != r);
        testrun(r->half_width <= MAX_HALF_WIDTH);
        r = ov_pcm_16_resampler_free(r);
    }

    // Equal rates: Nothing to filter
    ov_pcm_16_resampler *r = ov_pcm_16_resampler_create(8000, 8000);
    testrun(0 != r);
    testrun(0 == r->history);
    testrun(0 == r->table);
    r = ov_pcm_16_resampler_free(r);

    // Integral rates: A row for each phase
    r = ov_pcm_16_resampler_create(44100, 48000);
    testrun(0 != r);
    testrun(r->exact);
    testrun(160 == r->interpolation);
    testrun(147 == r->decimation);
    testrun(r->table_is_exact);
    r = ov_pcm_16_resampler_free(r);

    // Too many phases: Rows are interpolated
    r = ov_pcm_16_resampler_create(48001, 48000);
    testrun(0 != r);
    testrun(r->exact);
    testrun(!r->table_is_exact);
    testrun(0 != r->table);
    r = ov_pcm_16_resampler_free(r);

    // No exact positions
    r = ov_pcm_16_resampler_create(48000.5, 8000);
    testrun(0 != r);
    testrun(!r->exact);
    testrun(0 != r->table);
    r = ov_pcm_16_resampler_free(r);

    // A kernel too large for a table: Coefficients are calculated
    r = ov_pcm_16_resampler_create(48000, 23);
    testrun(0 != r);
    testrun(0 == r->table);
    testrun(0 != r->scratch);
    r = ov_pcm_16_resampler_free(r);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int ov_pcm_16_resampler_free_test(void) {

    testrun(0 == ov_pcm_16_resampler_free(0));

    double rates[][2] = {{8000, 8000},
                         {44100, 48000},
                         {48001, 48000},
                         {48000.5, 8000},
                         {48000, 23}};

    for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); ++i) {
        ov_pcm_16_resampler *r =
            ov_pcm_16_resampler_create(rates[i][0], rates[i][1]);
        testrun(0 != r);
        testrun(0 == ov_pcm_16_resampler_free(r));
    }

    return testrun_log_success();
}

/*****************************************************************************
                                   RESAMPLING
 ****************************************************************************/

/*----------------------------------------------------------------------------*/
// Signal generator

double g_sig_default_periods[] = {100, 82, 19, 6};

double *g_sig_periods_s = g_sig_default_periods;
size_t g_sig_num_periods = 4;

int16_t g_sig_max_amplitude = 1000;

static int16_t sig(size_t i) {

    double ma = g_sig_max_amplitude;
    ma /= g_sig_num_periods;

    double result = 0;

    double t = i;
    double t_2_pi = 2.0 * 3.1415 * t;

    for (size_t i_p = 0; i_p < g_sig_num_periods; ++i_p) {

        result += ma * sin(t_2_pi / g_sig_periods_s[i_p]);
    }

    return (int16_t)result;
}

/*----------------------------------------------------------------------------*/

static void fill_with_signal(int16_t *in, size_t num_samples) {

    for (size_t i = 0; i < num_samples; ++i) {
        in[i] = sig(i);
    }
}

/*----------------------------------------------------------------------------*/

static int ov_pcm_16_resample_test(void) {

    int16_t IN[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};

    size_t out_length_samples = 5 * sizeof(IN) / sizeof(int16_t);

    int16_t *out = calloc(out_length_samples, sizeof(int16_t));

    ov_pcm_16_resampler *resampler = ov_pcm_16_resampler_create(16, 12);

    testrun(0 != resampler);

    testrun(0 > ov_pcm_16_resample(resampler, 0, 0, 0, 0));

    testrun(0 == ov_pcm_16_resample(resampler, IN, 0, 0, 0));

    testrun(0 == ov_pcm_16_resample(0, IN, 0, out, 6));

    testrun(3 == ov_pcm_16_resample(resampler, IN, 4, 0, 0));
    testrun(3 == ov_pcm_16_resample(resampler, IN, 4, out, 0));
    testrun(3 == ov_pcm_16_resample(resampler, IN, 4, 0, 5));

    testrun(3 == ov_pcm_16_resample(resampler, IN, 4, out, out_length_samples));

    free(out);
    out = 0;

    resampler = ov_pcm_16_resampler_free(resampler);
    testrun(0 == resampler);

    //

    double samplerate_in_hz = 1237;
    double samplerate_out_hz = 1239;

    const size_t num_samples = 200;

    int16_t sig_in[num_samples];

    double our_periods[] = {100, 82, 19, 6};
    g_sig_periods_s = our_periods;
    g_sig_num_periods = 4;

    fill_with_signal(sig_in, num_samples);

    resampler = ov_pcm_16_resampler_create(samplerate_in_hz, samplerate_out_hz);
    testrun(0 != resampler);

    out = calloc(1, sizeof(int16_t) * num_samples);
    out_length_samples = num_samples;

    ssize_t out_samples = ov_pcm_16_resample_uncached(
        resampler, sig_in, num_samples, out, out_length_samples);

    // 200 * 1239 / 1237 = 200.3
    testrun(200 == out_samples);

    // The complete result is told even if it was cut
    testrun(200 == ov_pcm_16_resample_uncached(resampler, sig_in, num_samples,
                                               out, 10));
    testrun(200 ==
            ov_pcm_16_resample_uncached(resampler, sig_in, num_samples, 0, 0));

    /*------------------------------------------------------------------------*/

    free(out);
    out = 0;

    resampler = ov_pcm_16_resampler_free(resampler);
    testrun(0 == resampler);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static double rms_of(int16_t const *samples, size_t num_samples) {

    double sum = 0;

    for (size_t i = 0; i < num_samples; ++i) {
        sum += (double)samples[i] * (double)samples[i];
    }

    return sqrt(sum / (double)num_samples);
}

/*----------------------------------------------------------------------------*/

/**
 * Streams 0.5s of a sine in frames of 20ms through a resampler.
 * `out` receives the resampled signal, the number of samples is returned.
 */
static ssize_t stream_sine(double rate_in_hz, double rate_out_hz,
                           double tone_hz, int16_t *out, size_t out_capacity) {

    ov_pcm_16_resampler *resampler =
        ov_pcm_16_resampler_create(rate_in_hz, rate_out_hz);

    if (0 == resampler) {
        return -1;
    }

    const size_t frame_len = (size_t)(rate_in_hz / 50.0);
    int16_t frame[960] = {0};

    TEST_ASSERT(frame_len <= sizeof(frame) / sizeof(frame[0]));

    size_t written = 0;
    size_t in_index = 0;

    for (size_t f = 0; f < 25; ++f) {

        for (size_t i = 0; i < frame_len; ++i, ++in_index) {
            frame[i] = (int16_t)(10000.0 * sin(2.0 * M_PI * tone_hz *
                                               (double)in_index / rate_in_hz));
        }

        ssize_t result = ov_pcm_16_resample(
            resampler, frame, frame_len, out + written, out_capacity - written);

        if ((0 > result) || ((size_t)result > out_capacity - written)) {
            ov_pcm_16_resampler_free(resampler);
            return -1;
        }

        written += (size_t)result;
    }

    ov_pcm_16_resampler_free(resampler);

    return (ssize_t)written;
}

/*----------------------------------------------------------------------------*/

static int ov_pcm_16_resample_quality_test(void) {

    const double sine_rms = 10000.0 / sqrt(2.0);

    static int16_t out[30000];
    const size_t capacity = sizeof(out) / sizeof(out[0]);

    // Invalid rates
    testrun(0 == ov_pcm_16_resampler_create(48000, 0));
    testrun(0 == ov_pcm_16_resampler_create(0, 48000));
    testrun(0 == ov_pcm_16_resampler_create(-1, 48000));

    // Downsampling: A tone within the band passes at its level ...
    ssize_t n = stream_sine(48000, 8000, 1000, out, capacity);
    testrun(4000 == n);
    testrun(fabs(rms_of(out + 2000, 2000) - sine_rms) < 0.02 * sine_rms);

    // ... tones beyond the new Nyquist frequency must not alias into it
    n = stream_sine(48000, 8000, 5000, out, capacity);
    testrun(4000 == n);
    testrun(rms_of(out + 2000, 2000) < 0.01 * sine_rms);

    n = stream_sine(48000, 8000, 7000, out, capacity);
    testrun(4000 == n);
    testrun(rms_of(out + 2000, 2000) < 0.01 * sine_rms);

    // Upsampling keeps the level ...
    n = stream_sine(8000, 48000, 1000, out, capacity);
    testrun(24000 == n);
    testrun(fabs(rms_of(out + 12000, 12000) - sine_rms) < 0.02 * sine_rms);

    // ... and there are no discontinuities at the borders of the frames:
    // A 1kHz sine with an amplitude of 10000 at 48k never changes by more than
    // 2 * pi * 1000 / 48000 * 10000 = 1309 from sample to sample
    for (size_t i = 12001; i < 24000; ++i) {
        testrun(abs(out[i] - out[i - 1]) < 1400);
    }

    // Rates without a common simple ratio
    n = stream_sine(44100, 48000, 1000, out, capacity);
    testrun(24000 == n);
    testrun(fabs(rms_of(out + 12000, 12000) - sine_rms) < 0.02 * sine_rms);

    // A frame far longer than anything seen before
    ov_pcm_16_resampler *resampler = ov_pcm_16_resampler_create(48000, 8000);
    testrun(0 != resampler);

    static int16_t in[30000];

    for (size_t i = 0; i < sizeof(in) / sizeof(in[0]); ++i) {
        in[i] = (i & 1) ? INT16_MAX : INT16_MIN;
    }

    testrun(5000 == ov_pcm_16_resample(resampler, in, 30000, out, capacity));

    // Too small output: Tells the size required, does nothing
    testrun(160 == ov_pcm_16_resample(resampler, in, 960, out, 10));
    testrun(160 == ov_pcm_16_resample(resampler, in, 960, out, capacity));

    resampler = ov_pcm_16_resampler_free(resampler);
    testrun(0 == resampler);

    // Rates which are no integers
    n = stream_sine(48000.5, 8000, 1000, out, capacity);
    testrun(4000 == n);
    testrun(fabs(rms_of(out + 2000, 2000) - sine_rms) < 0.02 * sine_rms);

    n = stream_sine(48000.5, 8000, 5000, out, capacity);
    testrun(4000 == n);
    testrun(rms_of(out + 2000, 2000) < 0.01 * sine_rms);

    // Equal rates: Samples are just copied
    resampler = ov_pcm_16_resampler_create(48000, 48000);
    testrun(0 != resampler);

    memset(out, 0, sizeof(out));

    // Too small: Tells the size, does nothing
    testrun(960 == ov_pcm_16_resample(resampler, in, 960, out, 10));
    testrun(0 == out[0]);

    testrun(960 == ov_pcm_16_resample(resampler, in, 960, out, capacity));
    testrun(0 == memcmp(in, out, 960 * sizeof(int16_t)));

    memset(out, 0, sizeof(out));

    testrun(960 ==
            ov_pcm_16_resample_uncached(resampler, in, 960, out, capacity));
    testrun(0 == memcmp(in, out, 960 * sizeof(int16_t)));

    resampler = ov_pcm_16_resampler_free(resampler);
    testrun(0 == resampler);

    // The stateless variant has unity gain as well
    resampler = ov_pcm_16_resampler_create(44100, 48000);
    testrun(0 != resampler);

    for (size_t i = 0; i < 4410; ++i) {
        in[i] = 10000;
    }

    testrun(4800 ==
            ov_pcm_16_resample_uncached(resampler, in, 4410, out, capacity));

    for (size_t i = 1000; i < 3800; ++i) {
        testrun(abs(out[i] - 10000) <= 1);
    }

    resampler = ov_pcm_16_resampler_free(resampler);
    testrun(0 == resampler);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

#define CHUNKS_SAMPLES 20000

static int16_t g_noise[CHUNKS_SAMPLES];

static void fill_with_noise(void) {

    uint32_t state = 12345;

    for (size_t i = 0; i < CHUNKS_SAMPLES; ++i) {
        state = state * 1664525u + 1013904223u;
        g_noise[i] = (int16_t)(8000.0 * sin((double)i * 0.0123) +
                               5000.0 * sin((double)i * 0.71) +
                               (double)(state >> 22) - 512.0);
    }
}

/**
 * Streams g_noise through a resampler, in chunks of the lengths given in turn.
 * @return number of samples written to `out`
 */
static ssize_t stream_in_chunks(double rate_in_hz, double rate_out_hz,
                                size_t const *chunks, size_t num_chunks,
                                int16_t *out, size_t out_capacity) {

    ov_pcm_16_resampler *r =
        ov_pcm_16_resampler_create(rate_in_hz, rate_out_hz);

    if (0 == r) {
        return -1;
    }

    size_t pos = 0;
    size_t written = 0;

    for (size_t c = 0; pos < CHUNKS_SAMPLES; ++c) {

        size_t len = OV_MIN(chunks[c % num_chunks], CHUNKS_SAMPLES - pos);

        ssize_t required = ov_pcm_16_resample(r, g_noise + pos, len, 0, 0);

        // At least one: With a capacity of 0, nothing would be done
        size_t capacity = OV_MAX((size_t)OV_MAX(required, 0), (size_t)1);

        ssize_t result = 0;

        if ((0 > required) || (written + capacity > out_capacity) ||
            (required !=
             (result = ov_pcm_16_resample(r, g_noise + pos, len, out + written,
                                          capacity)))) {
            ov_pcm_16_resampler_free(r);
            return -1;
        }

        written += (size_t)result;
        pos += len;
    }

    ov_pcm_16_resampler_free(r);
    return (ssize_t)written;
}

/*----------------------------------------------------------------------------*/

static double g_chunk_rates[][2] = {
    {48000, 8000},   {8000, 48000},    {44100, 48000}, {48000, 44100},
    {48000.5, 8000}, {8000, 11025.25}, {48001, 48000}, {100, 7},
    {7, 100},        {48000, 23}};

static int ov_pcm_16_resample_chunks_test(void) {

    // The output does not depend on how the input is cut into chunks

    fill_with_noise();

    size_t const frames[] = {960};
    size_t const mixed[] = {1, 7, 333, 2, 1000, 3};
    size_t const single[] = {1};

    static int16_t out_frames[CHUNKS_SAMPLES * 15];
    static int16_t out_mixed[CHUNKS_SAMPLES * 15];
    static int16_t out_single[CHUNKS_SAMPLES * 15];
    const size_t capacity = CHUNKS_SAMPLES * 15;

    for (size_t k = 0; k < sizeof(g_chunk_rates) / sizeof(g_chunk_rates[0]);
         ++k) {

        double in_hz = g_chunk_rates[k][0];
        double out_hz = g_chunk_rates[k][1];

        ssize_t n =
            stream_in_chunks(in_hz, out_hz, frames, 1, out_frames, capacity);
        testrun(0 < n);
        testrun(fabs((double)n - CHUNKS_SAMPLES * out_hz / in_hz) <= 1.0);

        testrun(n ==
                stream_in_chunks(in_hz, out_hz, mixed, 6, out_mixed, capacity));
        testrun(0 ==
                memcmp(out_frames, out_mixed, (size_t)n * sizeof(int16_t)));

        if (CHUNKS_SAMPLES * out_hz / in_hz > 1000) {
            testrun(n == stream_in_chunks(in_hz, out_hz, single, 1, out_single,
                                          capacity));
            testrun(0 == memcmp(out_frames, out_single,
                                (size_t)n * sizeof(int16_t)));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int ov_pcm_16_resample_stream_like_uncached_test(void) {

    /* The stream is delayed by half_width input samples: It equals the
     * stateless result of the input preceded by as many samples of silence */

    fill_with_noise();

    static int16_t padded[CHUNKS_SAMPLES + 200];
    static int16_t out_uncached[CHUNKS_SAMPLES * 7];
    static int16_t out_stream[CHUNKS_SAMPLES * 7];
    const size_t capacity = CHUNKS_SAMPLES * 7;

    size_t const frames[] = {960};

    double rates[][2] = {{48000, 8000}, {8000, 48000}, {44100, 48000}};

    for (size_t k = 0; k < 3; ++k) {

        ov_pcm_16_resampler *r =
            ov_pcm_16_resampler_create(rates[k][0], rates[k][1]);
        testrun(0 != r);
        testrun(r->half_width <= 200);
        testrun(r->half_width == ov_pcm_16_resampler_delay_samples(r));

        memset(padded, 0, sizeof(padded));
        memcpy(padded + ov_pcm_16_resampler_delay_samples(r), g_noise,
               sizeof(g_noise));

        ssize_t n_uncached = ov_pcm_16_resample_uncached(
            r, padded, CHUNKS_SAMPLES + r->half_width, out_uncached, capacity);
        r = ov_pcm_16_resampler_free(r);

        ssize_t n_stream = stream_in_chunks(rates[k][0], rates[k][1], frames, 1,
                                            out_stream, capacity);
        testrun(0 < n_stream);
        testrun(n_uncached > n_stream);

        // Beyond the end of the input, the stateless variant sees silence
        size_t compare = (size_t)n_stream - 300;

        testrun(0 ==
                memcmp(out_uncached, out_stream, compare * sizeof(int16_t)));
    }

    // Copied samples are not delayed
    ov_pcm_16_resampler *same = ov_pcm_16_resampler_create(8000, 8000);
    testrun(0 != same);
    testrun(0 == ov_pcm_16_resampler_delay_samples(same));
    same = ov_pcm_16_resampler_free(same);
    testrun(0 == ov_pcm_16_resampler_delay_samples(0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int ov_pcm_16_resample_long_stream_test(void) {

    /* Rates which yield positions with products beyond 64 bit after a few
     * billion samples. Whole periods are dropped from the counters - a stream
     * at any point in time continues as at its start */

    fill_with_noise();

    double in_hz = 4294967295.0;
    double out_hz = 4294967294.0;

    ov_pcm_16_resampler *fresh = ov_pcm_16_resampler_create(in_hz, out_hz);
    ov_pcm_16_resampler *old = ov_pcm_16_resampler_create(in_hz, out_hz);
    testrun(0 != fresh);
    testrun(0 != old);
    testrun(old->exact);

    // As if it had run for 2 periods: 8.6e9 samples
    old->in_count = 2 * old->decimation;
    old->out_count = 2 * old->interpolation;

    static int16_t out_fresh[2000];
    static int16_t out_old[2000];

    for (size_t f = 0; f < 5; ++f) {

        ssize_t n =
            ov_pcm_16_resample(fresh, g_noise + f * 960, 960, out_fresh, 2000);
        testrun(959 <= n);
        testrun(n ==
                ov_pcm_16_resample(old, g_noise + f * 960, 960, out_old, 2000));
        testrun(0 == memcmp(out_fresh, out_old, (size_t)n * sizeof(int16_t)));

        // Counters stay below a period
        testrun(old->in_count < old->decimation);
        testrun(old->out_count < old->interpolation);
    }

    // A chunk whose positions do not fit 64 bit is refused
    testrun(0 > ov_pcm_16_resample(fresh, g_noise, SIZE_MAX, 0, 0));
    testrun(0 > ov_pcm_16_resample(fresh, g_noise, ((size_t)1) << 33, 0, 0));

    fresh = ov_pcm_16_resampler_free(fresh);
    old = ov_pcm_16_resampler_free(old);

    // Neither for rates without exact positions
    fresh = ov_pcm_16_resampler_create(48000.5, 8000);
    testrun(0 > ov_pcm_16_resample(fresh, g_noise, SIZE_MAX, 0, 0));
    fresh = ov_pcm_16_resampler_free(fresh);

    // Equal-rate stateless variant must reject > SSIZE_MAX even when output
    // capacity is small
    fresh = ov_pcm_16_resampler_create(48000, 48000);
    testrun(0 != fresh);
    testrun(0 > ov_pcm_16_resample_uncached(fresh, g_noise, SIZE_MAX, out_fresh,
                                            10));
    fresh = ov_pcm_16_resampler_free(fresh);

    // Non-finite double inputs to to_int16 must saturate cleanly without UB
    testrun(0 == to_int16(NAN));
    testrun(INT16_MAX == to_int16(INFINITY));
    testrun(INT16_MIN == to_int16(-INFINITY));
    testrun(INT16_MAX == to_int16(1e9));
    testrun(INT16_MIN == to_int16(-1e9));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int ov_pcm_16_resample_limits_test(void) {

    int16_t in[8] = {1, -2, 3, -4, 5, -6, 7, -8};
    int16_t out[16] = {0};

    // Same rates: Samples are copied
    ov_pcm_16_resampler *same = ov_pcm_16_resampler_create(8000, 8000);
    testrun(0 != same);
    testrun(0 == same->history);
    testrun(0 == same->table);

    // Nothing to resample at all
    testrun(0 == ov_pcm_16_resample(same, in, 0, out, 16));
    testrun(0 == ov_pcm_16_resample(0, in, 0, out, 16));
    testrun(-1 == ov_pcm_16_resample(same, 0, 8, out, 16));
    testrun(-1 == ov_pcm_16_resample(0, in, 8, out, 16));

    testrun(8 == ov_pcm_16_resample(same, in, 8, out, 16));
    testrun(0 == memcmp(in, out, sizeof(in)));

    // Too small / no output: Only the number required is told
    memset(out, 0, sizeof(out));
    testrun(8 == ov_pcm_16_resample(same, in, 8, out, 7));
    testrun(0 == out[0]);
    testrun(8 == ov_pcm_16_resample(same, in, 8, 0, 0));

    // More samples than a ssize_t tells
    testrun(-1 == ov_pcm_16_resample(same, in, (size_t)SSIZE_MAX + 1, 0, 0));
    testrun(-1 == copy_samples(in, (size_t)SSIZE_MAX + 1, 0, 0));
    testrun(-1 == ov_pcm_16_resample_uncached(same, in, (size_t)SSIZE_MAX + 1,
                                              0, 0));

    // Uncached: copies what fits, tells what would be required
    testrun(-1 == ov_pcm_16_resample_uncached(0, in, 8, out, 16));
    testrun(-1 == ov_pcm_16_resample_uncached(same, 0, 8, out, 16));
    testrun(0 == ov_pcm_16_resample_uncached(same, in, 0, out, 16));

    memset(out, 0, sizeof(out));
    testrun(8 == ov_pcm_16_resample_uncached(same, in, 8, out, 16));
    testrun(0 == memcmp(in, out, sizeof(in)));

    memset(out, 0, sizeof(out));
    testrun(8 == ov_pcm_16_resample_uncached(same, in, 8, out, 3));
    testrun(0 == memcmp(in, out, 3 * sizeof(int16_t)));
    testrun(0 == out[3]);

    memset(out, 0, sizeof(out));
    testrun(8 == ov_pcm_16_resample_uncached(same, in, 8, out, 0));
    testrun(0 == out[0]);
    testrun(8 == ov_pcm_16_resample_uncached(same, in, 8, 0, 16));
    testrun(8 == ov_pcm_16_resample_uncached(same, in, 8, 0, 0));

    same = ov_pcm_16_resampler_free(same);

    // Different rates
    ov_pcm_16_resampler *up = ov_pcm_16_resampler_create(8000, 16000);
    testrun(0 != up);

    // Output without capacity: Only the number of samples
    memset(out, 0, sizeof(out));
    testrun(16 == ov_pcm_16_resample_uncached(up, in, 8, out, 0));
    testrun(0 == out[0]);
    testrun(16 == ov_pcm_16_resample_uncached(up, in, 8, 0, 16));

    // Too small: What fits is generated, what is required is told
    testrun(16 == ov_pcm_16_resample_uncached(up, in, 8, out, 4));
    testrun(0 == out[4]);

    int16_t full[16] = {0};
    testrun(16 == ov_pcm_16_resample_uncached(up, in, 8, full, 16));
    testrun(0 == memcmp(full, out, 4 * sizeof(int16_t)));
    testrun(0 != full[0]);
    testrun(0 != full[15]);

    // Beyond what double counts exactly or beyond MAX_UNCACHED_TAPS
    testrun(-1 == ov_pcm_16_resample_uncached(up, in, (1ULL << 50) + 1, 0, 0));
    testrun(-1 == ov_pcm_16_resample_uncached(up, in, 1ULL << 50, 0, 0));
    testrun(-1 == ov_pcm_16_resample_uncached(up, in, 1ULL << 49, 0, 0));

    // Overlapping in/out buffers rejected when rates differ
    int16_t overlap[32] = {100, 200, 300, 400, 500, 600, 700, 800};
    testrun(-1 == ov_pcm_16_resample_uncached(up, overlap, 8, overlap, 16));
    testrun(-1 == ov_pcm_16_resample_uncached(up, overlap + 4, 8, overlap, 16));
    testrun(-1 == ov_pcm_16_resample(up, overlap, 8, overlap, 16));
    testrun(-1 == ov_pcm_16_resample(up, overlap + 4, 8, overlap, 16));

    // Streaming: number of due samples does not fit a ssize_t / 64 bit
    size_t due = 17;
    up->in_count = (uint64_t)SSIZE_MAX;
    testrun(!due_out_samples(up, 8, &due));
    testrun(-1 == ov_pcm_16_resample(up, in, 8, out, 16));

    up->in_count = UINT64_MAX - 4;
    testrun(!due_out_samples(up, 8, &due));

    up->in_count = (uint64_t)SSIZE_MAX / 2 + 100;
    up->out_count = 0;
    testrun(!due_out_samples(up, 8, &due));
    testrun(0 == due);

    // In step again: 8 samples in, 16 out
    up->in_count = 0;
    up->out_count = 0;
    testrun(due_out_samples(up, 8, &due));
    testrun(16 == due);

    // Nothing due if the output is ahead already
    up->out_count = 32;
    testrun(due_out_samples(up, 8, &due));
    testrun(0 == due);

    up = ov_pcm_16_resampler_free(up);

    // Rates which are no integers: positions are calculated in double
    ov_pcm_16_resampler *frac = ov_pcm_16_resampler_create(8000.5, 16001);
    testrun(0 != frac);
    testrun(!frac->exact);

    testrun(due_out_samples(frac, 8, &due));
    testrun(16 == due);

    frac->in_count = 1ULL << 60;
    testrun(!due_out_samples(frac, 8, &due));

    frac = ov_pcm_16_resampler_free(frac);

    // Ratio limits
    testrun(0 == ov_pcm_16_resampler_create(8000, 0));
    testrun(0 == ov_pcm_16_resampler_create(0, 8000));
    testrun(0 == ov_pcm_16_resampler_create(-8000, 8000));
    testrun(0 == ov_pcm_16_resampler_create(8000, -INFINITY));
    testrun(0 == ov_pcm_16_resampler_create(INFINITY, 8000));
    testrun(0 == ov_pcm_16_resampler_create(1, 2458));
    testrun(0 == ov_pcm_16_resampler_create(2458, 1));

    // Uncached work cap: extreme ratio * large output capacity is rejected
    // both during size probe (out == NULL) and actual resampling
    ov_pcm_16_resampler *steep = ov_pcm_16_resampler_create(2400, 1);
    testrun(0 != steep);
    testrun(-1 == ov_pcm_16_resample_uncached(steep, in, 2400ULL * 2000, 0, 0));
    testrun(-1 == ov_pcm_16_resample_uncached(steep, in, 2400ULL * 2000, out,
                                              2000));
    steep = ov_pcm_16_resampler_free(steep);

    return testrun_log_success();
}

OV_TEST_RUN("ov_pcm_resampler", ov_pcm_16_resampler_create_test,
            ov_pcm_16_resampler_free_test, ov_pcm_16_resample_test,
            ov_pcm_16_resample_quality_test, ov_pcm_16_resample_chunks_test,
            ov_pcm_16_resample_stream_like_uncached_test,
            ov_pcm_16_resample_long_stream_test,
            ov_pcm_16_resample_limits_test);
