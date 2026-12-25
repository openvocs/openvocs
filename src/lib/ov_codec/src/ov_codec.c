/***

Copyright   2017        German Aerospace Center DLR e.V.,
                        German Space Operations Center (GSOC)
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

    This file is part of the openvocs project. http://openvocs.org

***/ /**

     \file               ov_codec.c
     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2017-12-06

     \ingroup            empty

     \brief              empty

 **/

#include <ov_base/ov_utils.h>

#include "../include/ov_codec.h"
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_constants.h>
#include <ov_value/ov_value.h>

#include <ov_arch/ov_arch_math.h>

#include <ov_pcm16s/ov_pcm_resampler.h>

#include "../include/ov_codec_amr_wb.h"
#include "../include/ov_codec_g711.h"
#include "../include/ov_codec_mp3.h"
#include "../include/ov_codec_opus.h"
#include "ov_codec_internal.h"

/*****************************************************************************
                                   Resampling
 ****************************************************************************/

#define OV_CODEC_MAX_RESAMPLE_CHANNELS 2

struct resampling {
    uint8_t channels;

    /* Asked before the input is resampled. 0 for codecs not known here:
     * they are asked by their encode only, after the resampler took the
     * samples. */
    bool (*encode_size_ok)(ov_codec const *codec, size_t length,
                           size_t max_out_length);

    /* The decode of the codec refuses a payload which does not fit its
     * output, before its state changes (the codecs known here). Others
     * might write as much as fits: they get all of the output. */
    bool decode_refuses_beyond;

    ov_pcm_16_resampler *resampler_encode[OV_CODEC_MAX_RESAMPLE_CHANNELS];
    ov_pcm_16_resampler *resampler_decode[OV_CODEC_MAX_RESAMPLE_CHANNELS];
    int16_t *data;
    size_t data_capacity_samples;

    /* Callers hand over bytes - if those are not aligned for 16 bit samples,
     * they are copied to here before they are resampled */
    int16_t *aligned_input;
    size_t aligned_input_capacity_samples;

    /* Per-channel deinterleave scratch for multi-channel (stereo) resampling */
    int16_t *ch_in;
    size_t ch_in_capacity_samples;
    int16_t *ch_out;
    size_t ch_out_capacity_samples;
};

/* Nobody should ever resample more than that at once - guards the buffer
 * against absurd requests */
#define MAX_RESAMPLED_SAMPLES ((size_t)OV_MAX_SAMPLERATE_HZ * 60)

/*----------------------------------------------------------------------------*/

static struct resampling *resampling_free(struct resampling *resampling) {

    if (0 == resampling) {
        return 0;
    }

    for (size_t c = 0; c < OV_CODEC_MAX_RESAMPLE_CHANNELS; ++c) {
        resampling->resampler_decode[c] =
            ov_pcm_16_resampler_free(resampling->resampler_decode[c]);
        resampling->resampler_encode[c] =
            ov_pcm_16_resampler_free(resampling->resampler_encode[c]);
    }

    free(resampling->data);
    resampling->data = 0;

    free(resampling->aligned_input);
    resampling->aligned_input = 0;

    free(resampling->ch_in);
    resampling->ch_in = 0;

    free(resampling->ch_out);
    resampling->ch_out = 0;

    free(resampling);

    return 0;
}

/*----------------------------------------------------------------------------*/

/**
 * The internal samplerate is fixed to OV_DEFAULT_SAMPLERATE
 * @param sample_rate_hz rate to decode from / encode to
 * @param channels channel count (1 = mono, 2 = stereo)
 * @return 0 in case of error
 */
static struct resampling *resampling_create(uint32_t sample_rate_hz,
                                            uint8_t channels) {

    if ((0 == sample_rate_hz) || (0 == channels) ||
        (channels > OV_CODEC_MAX_RESAMPLE_CHANNELS)) {
        return 0;
    }

    struct resampling *res = calloc(1, sizeof(struct resampling));

    if (0 == res) {
        return 0;
    }

    res->channels = channels;
    res->data_capacity_samples =
        (size_t)OV_MAX_FRAME_LENGTH_SAMPLES * (size_t)channels;
    res->data = calloc(res->data_capacity_samples, sizeof(int16_t));

    if (0 == res->data) {
        return resampling_free(res);
    }

    for (uint8_t c = 0; c < channels; ++c) {
        res->resampler_decode[c] = ov_pcm_16_resampler_create(
            (double)sample_rate_hz, (double)OV_DEFAULT_SAMPLERATE);
        res->resampler_encode[c] = ov_pcm_16_resampler_create(
            (double)OV_DEFAULT_SAMPLERATE, (double)sample_rate_hz);

        if ((0 == res->resampler_decode[c]) ||
            (0 == res->resampler_encode[c])) {
            return resampling_free(res);
        }
    }

    return res;
}

/*----------------------------------------------------------------------------*/

typedef enum {

    RESAMPLE_DECODE,
    RESAMPLE_ENCODE

} resample_dir;

/*----------------------------------------------------------------------------*/

static bool ensure_capacity(int16_t **buffer, size_t *capacity_samples,
                            size_t samples) {

    if ((0 != *buffer) && (samples <= *capacity_samples)) {
        return true;
    }

    if (samples > MAX_RESAMPLED_SAMPLES) {
        return false;
    }

    int16_t *data = realloc(*buffer, samples * sizeof(int16_t));

    if (0 == data) {
        return false;
    }

    *buffer = data;
    *capacity_samples = samples;

    return true;
}

/*----------------------------------------------------------------------------*/

/**
 * @return `input` as samples - copied to an aligned buffer if required.
 * 0 in case of error.
 */
static int16_t const *as_samples(struct resampling *resampling,
                                 uint8_t const *input, size_t num_samples) {

    if (0 == ((uintptr_t)input % _Alignof(int16_t))) {
        return (int16_t const *)input;
    }

    if (!ensure_capacity(&resampling->aligned_input,
                         &resampling->aligned_input_capacity_samples,
                         num_samples)) {
        return 0;
    }

    memcpy(resampling->aligned_input, input, num_samples * sizeof(int16_t));

    return resampling->aligned_input;
}

/*----------------------------------------------------------------------------*/

/**
 * Resamples `input` into the buffer of `resampling`.
 * `*resampled` points to that buffer afterwards.
 * `*resampled_length_bytes` might become 0 if the input was too short to
 * yield a sample (the resampler keeps it for the next call).
 */
static bool resample(struct resampling *resampling, resample_dir direction,
                     uint8_t const *input, size_t length_bytes,
                     size_t max_out_length_bytes, uint8_t **resampled,
                     size_t *resampled_length_bytes) {

    if ((0 == resampling) || (0 == input) || (0 == resampled) ||
        (0 == resampled_length_bytes)) {
        return false;
    }

    ov_pcm_16_resampler **resamplers = (RESAMPLE_DECODE == direction)
                                           ? resampling->resampler_decode
                                           : resampling->resampler_encode;
    const uint8_t channels = resampling->channels;

    if ((0 == channels) || (channels > OV_CODEC_MAX_RESAMPLE_CHANNELS) ||
        (0 == resamplers[0]) || (0 == resampling->data)) {
        return false;
    }

    *resampled = (uint8_t *)resampling->data;
    *resampled_length_bytes = 0;

    const size_t frame_bytes = sizeof(int16_t) * (size_t)channels;
    if (0 != (length_bytes % frame_bytes)) {
        return false;
    }

    const size_t num_input_samples = length_bytes / sizeof(int16_t);

    if (0 == num_input_samples) {
        return true;
    }

    int16_t const *samples = as_samples(resampling, input, num_input_samples);

    if (0 == samples) {
        return false;
    }

    if (1 == channels) {
        /* Ask for the size required first - nothing is done by that */
        ssize_t required =
            ov_pcm_16_resample(resamplers[0], samples, num_input_samples, 0, 0);

        if (0 > required) {
            return false;
        }

        if (((size_t)required > (max_out_length_bytes / sizeof(int16_t))) ||
            ((size_t)required > (INT32_MAX / sizeof(int16_t)))) {
            return false;
        }

        /* At least 1: With a capacity of 0, the resampler would do nothing */
        if (!ensure_capacity(&resampling->data,
                             &resampling->data_capacity_samples,
                             OV_MAX((size_t)required, (size_t)1))) {
            return false;
        }

        ssize_t out_samples = ov_pcm_16_resample(
            resamplers[0], samples, num_input_samples, resampling->data,
            resampling->data_capacity_samples);

        if ((0 > out_samples) ||
            ((size_t)out_samples > resampling->data_capacity_samples)) {
            return false;
        }

        *resampled = (uint8_t *)resampling->data;
        *resampled_length_bytes = sizeof(int16_t) * (size_t)out_samples;
        return true;
    }

    /* Multi-channel interleaved PCM: validate all per-channel resamplers
     * upfront before mutating any channel state. */
    for (uint8_t c = 0; c < channels; ++c) {
        if (0 == resamplers[c]) {
            return false;
        }
    }

    const size_t frames_in = num_input_samples / (size_t)channels;

    if (!ensure_capacity(&resampling->ch_in,
                         &resampling->ch_in_capacity_samples, frames_in)) {
        return false;
    }

    for (size_t f = 0; f < frames_in; ++f) {
        resampling->ch_in[f] = samples[f * (size_t)channels];
    }

    ssize_t required = ov_pcm_16_resample(resamplers[0], resampling->ch_in,
                                          frames_in, 0, 0);
    if (0 > required) {
        return false;
    }

    if (((size_t)required > (max_out_length_bytes / frame_bytes)) ||
        ((size_t)required > (INT32_MAX / frame_bytes))) {
        return false;
    }

    size_t needed_per_ch = OV_MAX((size_t)required, (size_t)1);
    if ((needed_per_ch > (MAX_RESAMPLED_SAMPLES / (size_t)channels)) ||
        !ensure_capacity(&resampling->ch_out,
                         &resampling->ch_out_capacity_samples, needed_per_ch) ||
        !ensure_capacity(&resampling->data, &resampling->data_capacity_samples,
                         needed_per_ch * (size_t)channels)) {
        return false;
    }

    ssize_t frames_out = -1;

    for (uint8_t c = 0; c < channels; ++c) {
        if (c > 0) {
            for (size_t f = 0; f < frames_in; ++f) {
                resampling->ch_in[f] = samples[f * (size_t)channels + c];
            }
        }
        ssize_t got = ov_pcm_16_resample(resamplers[c], resampling->ch_in,
                                         frames_in, resampling->ch_out,
                                         resampling->ch_out_capacity_samples);
        if ((0 > got) ||
            ((size_t)got > resampling->ch_out_capacity_samples)) {
            return false;
        }
        if (0 == c) {
            frames_out = got;
        } else if (got != frames_out) {
            return false;
        }
        for (size_t f = 0; f < (size_t)got; ++f) {
            resampling->data[f * (size_t)channels + c] = resampling->ch_out[f];
        }
    }

    *resampled = (uint8_t *)resampling->data;
    *resampled_length_bytes =
        sizeof(int16_t) * (size_t)frames_out * (size_t)channels;

    return true;
}

/**
 * How many samples of each channel the resampler makes of `frames` samples
 * of each channel. Changes nothing.
 * @return negative in case of error
 */
static ssize_t resampled_frames(struct resampling *resampling,
                                resample_dir direction, size_t frames) {

    ov_pcm_16_resampler *resampler = (RESAMPLE_DECODE == direction)
                                         ? resampling->resampler_decode[0]
                                         : resampling->resampler_encode[0];

    if ((0 == resampler) || (0 == resampling->data)) {
        return -1;
    }

    /* Without an output buffer, the resampler tells the size only. It does
     * not read the input for that. */
    return ov_pcm_16_resample(resampler, resampling->data, frames, 0, 0);
}

/*----------------------------------------------------------------------------*/

/**
 * The most octets of PCM at the rate of the codec whose resampled result
 * fits into `max_out_length` octets. The codec is given no more room to
 * decode into: it refuses a payload which decodes to more before its state
 * changes, instead of the resampling failing after it changed.
 */
static size_t decode_capacity(struct resampling *resampling,
                              uint32_t codec_rate_hz, size_t max_out_length) {

    const size_t frame_bytes = sizeof(int16_t) * (size_t)resampling->channels;

    if ((0 == frame_bytes) || (0 == codec_rate_hz)) {
        return 0;
    }

    const size_t max_frames_out = max_out_length / frame_bytes;

    /* The resampler holds some samples back (its delay) or gives out what
     * it held: start at the ratio, go down until it fits, and up while the
     * next one fits too */
    const double ratio = ((double)max_frames_out * (double)codec_rate_hz) /
                         (double)OV_DEFAULT_SAMPLERATE;

    /* No codec decodes more than that: if it fits, everything fits. (Compared
     * before the cast: a double beyond SIZE_MAX has no size_t.) */
    size_t frames = (size_t)OV_CODEC_MAX_DECODED_OCTETS / frame_bytes;
    if (ratio < (double)frames) frames = (size_t)ratio;

    while (0 < frames) {

        ssize_t out = resampled_frames(resampling, RESAMPLE_DECODE, frames);

        if ((0 <= out) && ((size_t)out <= max_frames_out)) {
            break;
        }

        --frames;
    }

    for (size_t i = 0;
         (i < 1024) && (frames < OV_CODEC_MAX_DECODED_OCTETS / frame_bytes);
         ++i) {

        ssize_t out = resampled_frames(resampling, RESAMPLE_DECODE, frames + 1);

        if ((0 > out) || ((size_t)out > max_frames_out)) {
            break;
        }

        ++frames;
    }

    return OV_MIN(frames * frame_bytes, max_out_length);
}

/*----------------------------------------------------------------------------*/

/*****************************************************************************
                                     CODEC
 ****************************************************************************/

static char const CODEC_NONE_STRING[] = "None";

/*----------------------------------------------------------------------------*/

ov_codec *ov_codec_free(ov_codec *codec) {

    if (0 == codec)
        return 0;

    OV_ASSERT(0 != codec->free);
    if (0 == codec->free)
        return codec;

    /* The free of the codec may refuse: the codec is still there then
     * and keeps its resampling, it would be used with PCM of the wrong
     * sample rate otherwise. The codec is gone after a free which did
     * not refuse, the pointer is taken before. */

    struct resampling *resampling = codec->resampling;

    codec = codec->free(codec);

    if (0 == codec)
        resampling_free(resampling);

    return codec;
}

/*----------------------------------------------------------------------------*/

char const *ov_codec_type_id(ov_codec const *codec) {

    if ((0 == codec) || (0 == codec->type_id)) {
        return CODEC_NONE_STRING;
    }

    return codec->type_id(codec);
}

/*----------------------------------------------------------------------------*/

int32_t ov_codec_encode(ov_codec *codec, const uint8_t *input, size_t length,
                        uint8_t *output, size_t max_out_length) {

    if (0 == codec) {
        return -1;
    }

    OV_ASSERT(0 != codec->encode);

    if (0 == codec->encode) {
        return -1;
    }

    if (0 != codec->resampling) {

        if ((0 == input) || (0 == output)) {
            return -1;
        }

        /* Refused before the resampler takes the samples: a call which
         * fails changes nothing */
        const size_t frame_bytes =
            sizeof(int16_t) * (size_t)codec->resampling->channels;

        if ((0 == frame_bytes) || (0 != length % frame_bytes)) {
            return -1;
        }

        ssize_t frames = resampled_frames(codec->resampling, RESAMPLE_ENCODE,
                                          length / frame_bytes);

        if ((0 > frames) || ((size_t)frames > SIZE_MAX / frame_bytes)) {
            return -1;
        }

        if ((0 < frames) && (0 != codec->resampling->encode_size_ok) &&
            (!codec->resampling->encode_size_ok(
                codec, (size_t)frames * frame_bytes, max_out_length))) {
            return -1;
        }

        uint8_t *resampled_input = 0;
        size_t resampled_input_len = 0;

        if (!resample(codec->resampling, RESAMPLE_ENCODE, input, length,
                      SIZE_MAX, &resampled_input, &resampled_input_len)) {
            return -1;
        }

        if ((0 == resampled_input_len) && (0 != length)) {
            // Input too short to yield a single sample at the rate of the
            // codec - the resampler keeps it, there is nothing to encode yet
            return 0;
        }

        input = resampled_input;
        length = resampled_input_len;
    }

    return codec->encode(codec, input, length, output, max_out_length);
}

/*----------------------------------------------------------------------------*/

int32_t ov_codec_decode(ov_codec *codec, uint64_t seq_number,
                        const uint8_t *input, size_t length, uint8_t *output,
                        size_t max_out_length) {

    if (0 == codec) {
        return -1;
    }

    OV_ASSERT(0 != codec->decode);

    if (0 == codec->decode) {
        return -1;
    }

    /* With resampling, a codec known here gets as much room as fits
     * resampled: it refuses more before its state (decoder, last sequence
     * number) changes. A call which fails changes nothing. */
    size_t codec_out_length = max_out_length;

    if ((0 != codec->resampling) && (0 != output) &&
        codec->resampling->decode_refuses_beyond) {
        codec_out_length = decode_capacity(
            codec->resampling, ov_codec_get_samplerate_hertz(codec),
            max_out_length);
    }

    int32_t result = codec->decode(codec, seq_number, input, length, output,
                                   codec_out_length);

    if (0 > result) {
        return result;
    }

    if ((0 == codec->resampling) || (0 == result)) {
        return result;
    }

    if ((0 == output) || ((size_t)result > max_out_length)) {
        return -1;
    }

    uint8_t *resampled = 0;
    size_t resampled_len = 0;

    if (!resample(codec->resampling, RESAMPLE_DECODE, output, (size_t)result,
                  max_out_length, &resampled, &resampled_len)) {
        return -1;
    }

    if ((resampled_len > max_out_length) || (resampled_len > INT32_MAX)) {
        return -1;
    }

    memcpy(output, resampled, resampled_len);

    return (int32_t)resampled_len;
}

/*----------------------------------------------------------------------------*/

int8_t ov_codec_get_rtp_payload_type(ov_codec const *codec) {
    if (0 == codec) {
        return -1;
    } else if (0 == codec->rtp_payload_type) {
        return -1;
    } else {
        return codec->rtp_payload_type(codec);
    }
}

/*----------------------------------------------------------------------------*/

ov_value *ov_codec_get_parameters(const ov_codec *codec) {
    if ((0 == codec) || (0 == codec->get_parameters)) {
        return 0;
    }

    return codec->get_parameters(codec);
}

/*----------------------------------------------------------------------------*/

uint32_t ov_codec_get_samplerate_hertz(ov_codec const *codec) {
    if (0 == codec) {
        return 0;
    }

    if (0 == codec->get_samplerate_hertz) {
        return OV_DEFAULT_SAMPLERATE;
    }

    return codec->get_samplerate_hertz(codec);
}

/*----------------------------------------------------------------------------*/

uint8_t ov_codec_get_channels(ov_codec const *codec) {
    if (0 == codec) {
        return 0;
    }

    if (0 == codec->get_channels) {
        return 1;
    }

    return codec->get_channels(codec);
}

/******************************************************************************
 *                         STANDARD CODEC PARAMETERS
 ******************************************************************************/

ov_value *ov_codec_to_value(const ov_codec *codec) {
    ov_value *json = 0;
    ov_value *type_json = 0;

    if ((0 == codec) || (0 == codec->get_parameters) || (0 == codec->type_id))
        goto error;

    json = codec->get_parameters(codec);

    if (0 == json)
        goto error;

    const char *type = codec->type_id(codec);
    if (0 == type)
        goto error;

    type_json = ov_value_string(type);

    if ((0 == type_json) ||
        (!ov_value_object_set(json, OV_KEY_CODEC, type_json)))
        goto error;

    return json;

error:

    type_json = ov_value_free(type_json);
    json = ov_value_free(json);

    return 0;
}

/*---------------------------------------------------------------------------*/

uint32_t ov_codec_parameters_get_sample_rate_hertz(const ov_value *json) {
    if (0 == json)
        goto error;

    const ov_value *val =
        ov_value_pointer_get(json, "/" OV_KEY_SAMPLE_RATE_HERTZ);
    if (!ov_value_is_number(val))
        goto error;

    double sample_rate_hertz = ov_value_get_number(val);

    if ((!isfinite(sample_rate_hertz)) || (1 > sample_rate_hertz) ||
        (trunc(sample_rate_hertz) != sample_rate_hertz))
        goto error;

    if ((double)UINT32_MAX < sample_rate_hertz)
        goto error;

    return (uint32_t)sample_rate_hertz;

error:

    return OV_DEFAULT_SAMPLERATE;
}

/*---------------------------------------------------------------------------*/

bool ov_codec_parameters_set_sample_rate_hertz(ov_value *json,
                                               uint32_t sample_rate_hertz) {
    ov_value *number = 0;

    if (0 == json)
        goto error;

    number = ov_value_number(sample_rate_hertz);

    if (0 == number)
        goto error;

    /* ov_value_object_set atomically replaces any existing entry and leaves
     * json untouched on error. */
    if (!ov_value_object_set(json, OV_KEY_SAMPLE_RATE_HERTZ, number)) {
        goto error;
    }

    return true;

error:

    number = ov_value_free(number);

    return false;
}

/*---------------------------------------------------------------------------*/

uint8_t ov_codec_parameters_get_channels(const ov_value *json) {
    if (0 == json)
        return 1;

    const ov_value *val = ov_value_pointer_get(json, "/" OV_KEY_CHANNELS);
    if (0 == val)
        return 1;

    if (!ov_value_is_number(val))
        return 0;

    double ch = ov_value_get_number(val);
    if (!isfinite(ch) || (ch < 1.0) || (ch > (double)UINT8_MAX) ||
        (trunc(ch) != ch))
        return 0;

    return (uint8_t)ch;
}

/*---------------------------------------------------------------------------*/

bool ov_codec_parameters_set_channels(ov_value *json, uint8_t channels) {
    ov_value *number = 0;

    if ((0 == json) || (0 == channels))
        goto error;

    number = ov_value_number(channels);
    if (0 == number)
        goto error;

    if (!ov_value_object_set(json, OV_KEY_CHANNELS, number))
        goto error;

    return true;

error:
    number = ov_value_free(number);
    return false;
}

/*---------------------------------------------------------------------------*/

bool ov_codec_enable_resampling(ov_codec *codec) {
    if (0 == codec) {
        return false;
    }

    // Might be called again, e.g. if the rate of the codec changed
    codec->resampling = resampling_free(codec->resampling);

    uint32_t sample_rate = ov_codec_get_samplerate_hertz(codec);

    if (OV_DEFAULT_SAMPLERATE == sample_rate) {
        // No resampling required
        return true;
    }

    codec->resampling =
        resampling_create(sample_rate, ov_codec_get_channels(codec));

    if (0 == codec->resampling) {
        return false;
    }

    /* Select by the type magic, not by the id string: a plugin installed
     * under a built-in id (e.g. "opus" at another rate) is unknown here and
     * must neither be checked by the built-in size check nor get the
     * reduced decode capacity */
    if (ov_codec_g711_is_builtin(codec)) {
        codec->resampling->encode_size_ok = ov_codec_g711_encode_size_ok;
    } else if (ov_codec_opus_is_builtin(codec)) {
        codec->resampling->encode_size_ok = ov_codec_opus_encode_size_ok;
    } else if (ov_codec_amr_wb_is_builtin(codec)) {
        codec->resampling->encode_size_ok = ov_codec_amr_wb_encode_size_ok;
    } else if (ov_codec_mp3_is_builtin(codec)) {
        codec->resampling->encode_size_ok = ov_codec_mp3_encode_size_ok;
    }

    codec->resampling->decode_refuses_beyond =
        (0 != codec->resampling->encode_size_ok);

    return true;
}

/*----------------------------------------------------------------------------*/
