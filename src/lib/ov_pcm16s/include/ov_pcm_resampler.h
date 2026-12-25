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

        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

        ------------------------------------------------------------------------
*/
#ifndef OV_PCM_RESAMPLER_H
#define OV_PCM_RESAMPLER_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/**
 * Opaque band-limited streaming and stateless PCM16 resampler.
 */
typedef struct ov_pcm_16_resampler ov_pcm_16_resampler;

/**
 * Creates a resampler for ONE stream of PCM.
 *
 * The resampler is a band limited interpolator (windowed sinc). Its low pass
 * lies below the lower one of both Nyquist frequencies, thus downsampling does
 * not alias.
 *
 * If both rates are equal, the resampler just copies.
 *
 * @return the resampler or 0 if the rates are invalid or their ratio is too
 * large: In both directions, at most about 2457 (e.g. 8 kHz <-> 19.6 MHz).
 */
ov_pcm_16_resampler *ov_pcm_16_resampler_create(double sample_rate_in_hertz,
                                                double sample_rate_out_hertz);

/**
 * Frees a resampler created by ov_pcm_16_resampler_create().
 *
 * @param self Resampler instance to free (NULL is safe and returns NULL).
 * @return Always NULL.
 */
ov_pcm_16_resampler *ov_pcm_16_resampler_free(ov_pcm_16_resampler *self);

/**
 * Resamples the next chunk of a PCM stream.
 *
 * The resampler remembers the end of the input of the call before: Subsequent
 * chunks are resampled as one continuous signal. Do not feed several streams
 * into the same resampler.
 * The output is delayed by a few milliseconds (the half length of the filter),
 * see ov_pcm_16_resampler_delay_samples().
 *
 * @param self Resampler instance.
 * @param in buffer containing PCM to be resampled.
 * @param number_of_samples Number of 16bit samples in in
 * @param out buffer to write resampled PCM to. Must be sufficiently large.
 * @param out_samples_capacity size of out buffer in 16bit samples.
 *
 * @return Number of samples written, or - if the buffer is too small - the
 * number of samples required: If larger than out_samples_capacity, or if
 * `out` or out_samples_capacity is 0, nothing was done. The call just tells the
 * size required and might be repeated. Negative in case of error - e.g. if
 * `in` is 0, if there is no resampler (`self` 0) for a chunk of at least one
 * sample, or if the chunk is so large that its positions would not fit 64
 * bit.
 * 0 if number_of_samples is 0 - or if the chunk was too short to yield a
 * sample. The input is kept for the next call then.
 */
ssize_t ov_pcm_16_resample(ov_pcm_16_resampler *self, int16_t const *in,
                           size_t number_of_samples, int16_t *out,
                           size_t out_samples_capacity);

/**
 * The delay of ov_pcm_16_resample(): Its output sample n lies where the
 * output sample n of ov_pcm_16_resample_uncached() for the same input,
 * preceded by this number of samples of silence, lies.
 *
 * @return the delay in input samples, 0 if both rates are equal (the
 * samples are just copied) or if `self` is 0.
 */
size_t ov_pcm_16_resampler_delay_samples(ov_pcm_16_resampler const *self);

/*----------------------------------------------------------------------------*/

/**
 * Resamples a complete signal at once: Does not keep anything between calls,
 * does not delay, treats everything outside of `in` as silence.
 * If the out buffer is too small, as many samples as fit are written.
 *
 * @return the number of samples of the complete result - even if fewer fit
 * into `out`: Compare it with `out_samples_capacity` to find out whether the
 * result was cut. Negative in case of error.
 * @see ov_pcm_16_resample
 */
ssize_t ov_pcm_16_resample_uncached(ov_pcm_16_resampler const *self,
                                    int16_t const *in,
                                    const size_t num_in_samples, int16_t *out,
                                    const size_t out_samples_capacity);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
