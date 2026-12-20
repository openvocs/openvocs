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

#include "../include/ov_pcm16_mod.h"
#include "ov_pcm_internal.h"
#include <math.h>
#include <ov_base/ov_utils.h>

/*----------------------------------------------------------------------------*/

static int32_t clip_to_32_bit(int64_t val) {

    if (INT32_MAX < val) {
        val = INT32_MAX;
    }

    if (INT32_MIN > val) {
        val = INT32_MIN;
    }

    return (int32_t)val;
}

/*****************************************************************************
                                    Analysis
 ****************************************************************************/

typedef struct {

    double power;
    size_t zero_crossings;
    double max_amplitude;

    /* Sign of the last sample which was not 0 */
    int sign;

} analysis;

/*----------------------------------------------------------------------------*/

/**
 * A zero crossing is a change of the sign. Samples which are exactly 0 have
 * no sign and are skipped: 1, 0, -1 is one crossing, silence has none.
 */
static void analyse_sample(analysis *a, double val) {

    int sign = (0 < val) - (0 > val);

    if (0 != sign) {

        if ((0 != a->sign) && (sign != a->sign)) {
            ++a->zero_crossings;
        }

        a->sign = sign;
    }

    a->power += val * val;

    double amplitude = fabs(val);

    if (amplitude > a->max_amplitude) {
        a->max_amplitude = amplitude;
    }
}

/*----------------------------------------------------------------------------*/

static void analysis_to_params(analysis const *a, size_t number_of_samples,
                               ov_vad_parameters *params,
                               int16_t *max_amplitude) {

    if (0 != params) {

        *params = (ov_vad_parameters){0};

        if (0 != number_of_samples) {

            params->powerlevel_density_per_sample =
                a->power / (double)number_of_samples;

            params->zero_crossings_per_sample =
                (double)a->zero_crossings / (double)number_of_samples;
        }
    }

    if (0 != max_amplitude) {

        /* The amplitude of INT16_MIN does not fit */
        *max_amplitude = (a->max_amplitude > (double)INT16_MAX)
                             ? INT16_MAX
                             : (int16_t)a->max_amplitude;
    }
}

/*****************************************************************************
                                    Scaling
 ****************************************************************************/

bool ov_pcm_16_scale_to_32_bare(size_t number_of_samples, int16_t const *in,
                                int32_t *out, double scale_factor) {

    if (!isfinite(scale_factor)) {
        return false;
    }

    if (0 == number_of_samples)
        return true;

    if ((0 == in) || (0 == out)) {
        return false;
    }

    for (size_t i = 0; i < number_of_samples; ++i) {
        out[i] = double_to_32_bit((double)in[i] * scale_factor);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_pcm_16_fade_to_32(size_t number_of_samples, int16_t const *in,
                          int32_t *out, double scale_factor_start,
                          double scale_factor_end) {

    if (!isfinite(scale_factor_start) || !isfinite(scale_factor_end)) {
        return false;
    }

    if (0 == number_of_samples) {

        return true;

    } else if ((0 == in) || (0 == out)) {

        return false;

    } else {

        double scale_factor_step =
            (scale_factor_end / (double)number_of_samples) -
            (scale_factor_start / (double)number_of_samples);

        for (size_t i = 0; i < number_of_samples; ++i) {

            /* No accumulation of rounding errors */
            double scale_factor =
                scale_factor_start + (double)i * scale_factor_step;

            out[i] = double_to_32_bit((double)in[i] * scale_factor);
        }

        return true;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_pcm_16_get_audio_params(size_t number_of_samples, int16_t const *in,
                                ov_vad_parameters *params,
                                int16_t *max_amplitude) {

    analysis a = {0};

    if (0 == number_of_samples) {
        analysis_to_params(&a, 0, params, max_amplitude);
        return true;
    }

    /* Either of the results is enough of a reason to look at the samples,
     * as in ov_pcm_16_scale_to_32 */
    if ((0 == in) || ((0 == params) && (0 == max_amplitude))) {
        return false;
    }

    for (size_t i = 0; i < number_of_samples; ++i) {
        analyse_sample(&a, (double)in[i]);
    }

    analysis_to_params(&a, number_of_samples, params, max_amplitude);

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_pcm_16_scale_to_32(size_t number_of_samples, int16_t const *in,
                           int32_t *out, double scale_factor,
                           ov_vad_parameters *vad_params,
                           int16_t *max_amplitude) {

    if (!isfinite(scale_factor)) {
        return false;
    }

    analysis a = {0};

    if (0 == number_of_samples) {
        analysis_to_params(&a, 0, vad_params, max_amplitude);
        return true;
    }

    if ((0 == in) || (0 == out)) {
        return false;
    }

    bool need_analysis = (0 != vad_params) || (0 != max_amplitude);

    for (size_t i = 0; i < number_of_samples; ++i) {

        if (need_analysis)
            analyse_sample(&a, (double)in[i]);
        out[i] = double_to_32_bit((double)in[i] * scale_factor);
    }

    analysis_to_params(&a, number_of_samples, vad_params, max_amplitude);

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_pcm_32_scale(size_t number_of_samples, int32_t *pcm32,
                     double scale_factor) {

    if (!isfinite(scale_factor)) {
        return false;
    }

    if (0 == number_of_samples)
        return true;

    if (0 == pcm32) {
        return false;
    }

    for (size_t i = 0; i < number_of_samples; ++i) {
        pcm32[i] = double_to_32_bit((double)pcm32[i] * scale_factor);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_pcm_32_normalize_to(size_t number_of_samples, int32_t *pcm32,
                            uint32_t max_amplitude) {

    if (0 == number_of_samples)
        return true;

    if (0 == pcm32) {
        return false;
    }

    double max_val = 0;

    for (size_t i = 0; i < number_of_samples; ++i) {

        double amplitude = fabs((double)pcm32[i]);

        if (max_val < amplitude) {
            max_val = amplitude;
        }
    }

    if (0 == max_val) {
        /* Silence cannot be scaled to anything but silence */
        return true;
    }

    return ov_pcm_32_scale(number_of_samples, pcm32,
                           (double)max_amplitude / max_val);
}

/*----------------------------------------------------------------------------*/

bool ov_pcm_32_clip_to_16(size_t number_of_samples, int32_t const *in,
                          int16_t *out) {

    if (0 == number_of_samples) {
        return true;
    }

    if ((0 == in) || (0 == out)) {
        return false;
    }

    for (size_t i = 0; i < number_of_samples; ++i) {

        out[i] = clip_to_16_bit(in[i]);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_pcm_32_compress_to_16(size_t number_of_samples, int32_t const *in,
                              int16_t *out) {

    if (0 == number_of_samples) {
        return true;
    }

    if ((0 == in) || (0 == out)) {
        return false;
    }

    /* The soft limiter of ov_pcm_internal.h */
    for (size_t i = 0; i < number_of_samples; ++i) {
        out[i] = soft_limit_to_16_bit((double)in[i]);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_pcm_32_subtract(size_t number_of_samples, int32_t *in1,
                        int32_t const *in2) {

    if (0 == number_of_samples)
        return true;

    if ((0 == in1) || (0 == in2)) {
        return false;
    }

    for (size_t i = 0; i < number_of_samples; ++i) {

        int64_t result = in1[i];
        result -= in2[i];

        in1[i] = clip_to_32_bit(result);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_pcm_32_add(size_t number_of_samples, int32_t *in1, int32_t const *in2) {

    if (0 == number_of_samples)
        return true;

    if ((0 == in1) || (0 == in2)) {
        return false;
    }

    for (size_t s = 0; s < number_of_samples; ++s) {

        int64_t val = in1[s];
        val += in2[s];
        in1[s] = clip_to_32_bit(val);
    }

    return true;
}

/*****************************************************************************
                                      VAD
 ****************************************************************************/

bool ov_pcm_16_get_vad_parameters(size_t number_of_samples, int16_t const *in,
                                  ov_vad_parameters *params) {

    return ov_pcm_16_get_audio_params(number_of_samples, in, params, 0);
}

/*----------------------------------------------------------------------------*/

bool ov_pcm_32_get_vad_parameters(size_t number_of_samples, int32_t const *in,
                                  ov_vad_parameters *params) {

    analysis a = {0};

    if (0 == number_of_samples) {
        analysis_to_params(&a, 0, params, 0);
        return true;
    }

    if ((0 == in) || (0 == params)) {
        return false;
    }

    for (size_t i = 0; i < number_of_samples; ++i) {
        analyse_sample(&a, (double)in[i]);
    }

    analysis_to_params(&a, number_of_samples, params, 0);

    return true;
}

/*----------------------------------------------------------------------------*/

double ov_pcm_power_from_dbfs(double dbfs) {

    /* A power: 10 dB are a factor of 10. 0 dBFS is a square wave at full
     * scale. */
    return FULL_SCALE * FULL_SCALE * pow(10.0, dbfs / 10.0);
}

/*----------------------------------------------------------------------------*/

bool ov_pcm_vad_detected(uint64_t samplerate_hz, ov_vad_parameters params,
                         ov_vad_config limits) {

    double zero_crossings_hz = params.zero_crossings_per_sample;
    zero_crossings_hz *= (double)samplerate_hz;

    /* Written in a way that anything which is no number yields 'no voice' */

    if (!(zero_crossings_hz <= limits.zero_crossings_rate_threshold_hertz)) {
        return false;
    }

    double powerlevel_density_limit =
        ov_pcm_power_from_dbfs(limits.powerlevel_density_threshold_db);

    if (!(params.powerlevel_density_per_sample > powerlevel_density_limit)) {
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/
