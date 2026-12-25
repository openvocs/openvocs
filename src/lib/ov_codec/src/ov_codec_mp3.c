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

     \file               ov_codec_mp3.c
     \date               2026-12-14

     \ingroup            ov_codec

 **/

#include "../include/ov_codec_mp3.h"
#include "ov_codec_internal.h"
#include <ov_base/ov_utils.h>
#include <ov_mp3/ov_mp3_decoder.h>
#include <ov_mp3/ov_mp3_encoder.h>
#include <ov_value/ov_value.h>

#include <math.h>

/*---------------------------------------------------------------------------*/

/* Ensures same memory content on all archictectures */
static const uint8_t MAGIC_NUMBER_CHARS[] = {'m', 'p', '3', 0};

/* The chars are not necessarily aligned like an uint32_t - copy them */
static uint32_t magic_number(void) {
    uint32_t magic = 0;
    memcpy(&magic, MAGIC_NUMBER_CHARS, sizeof(magic));
    return magic;
}

#define MAGIC_NUMBER magic_number()

/* Frames within one payload */
#define MAX_FRAMES 12

/* PCM for one call of encode: the encoder might have kept nearly a frame */
#define MAX_ENCODE_FRAMES (MAX_FRAMES - 1)

#define MAX_BITRATE_KBPS 320

/*---------------------------------------------------------------------------*/

typedef struct {

    ov_codec codec;

    ov_mp3_encoder_config config;

    ov_mp3_encoder *encoder;
    ov_mp3_decoder *decoder;

    uint64_t last_seq_number;
    bool seq_number_seen;

    /* Frames of the payload decoded last - a lost one is assumed to have had
     * the same number */
    size_t last_num_frames;

    /* Input and output of the caller are neither necessarily aligned for
     * samples, nor separate from each other. Allocated on demand. */
    int16_t *pcm;
    size_t pcm_capacity;

} ov_codec_mp3;

/******************************************************************************
 *                                   FRAMES
 ******************************************************************************/

static size_t frame_samples(ov_codec_mp3 const *mp3) {
    return ov_mp3_frame_samples(mp3->config.sample_rate_hertz);
}

/*----------------------------------------------------------------------------*/

/* @return octets of the frame at data, 0 if there is no complete one which
 * fits to the codec */
static size_t parse_frame(ov_codec_mp3 const *mp3, uint8_t const *data,
                          size_t length) {

    ov_mp3_frame frame = {0};

    if ((!ov_mp3_frame_parse(data, length, &frame)) ||
        (mp3->config.sample_rate_hertz != frame.sample_rate_hertz) ||
        (mp3->config.channels != frame.channels)) {
        return 0;
    }

    return frame.octets;
}

/*----------------------------------------------------------------------------*/

/* @return 0 unless the payload consists of complete frames */
static size_t count_frames(ov_codec_mp3 const *mp3, uint8_t const *payload,
                           size_t length) {

    size_t num_frames = 0;

    while (0 < length) {

        const size_t octets = parse_frame(mp3, payload, length);

        if ((0 == octets) || (MAX_FRAMES <= num_frames)) {
            return 0;
        }

        payload += octets;
        length -= octets;
        ++num_frames;
    }

    return num_frames;
}

/******************************************************************************
 *                                   CODEC
 ******************************************************************************/

static ov_codec_mp3 *as_mp3(ov_codec const *self) {

    if ((0 == self) || (MAGIC_NUMBER != self->type)) {
        return 0;
    }

    return (ov_codec_mp3 *)self;
}

/*----------------------------------------------------------------------------*/

const char *ov_codec_mp3_id(void) { return "mp3"; }

static const char *impl_type_id(const ov_codec *codec) {
    UNUSED(codec);
    return ov_codec_mp3_id();
}

/*---------------------------------------------------------------------------*/

static uint32_t impl_get_samplerate_hertz(const ov_codec *self) {
    ov_codec_mp3 const *mp3 = as_mp3(self);
    return (0 == mp3) ? 0 : mp3->config.sample_rate_hertz;
}

/*---------------------------------------------------------------------------*/

static uint8_t impl_get_channels(const ov_codec *self) {
    ov_codec_mp3 const *mp3 = as_mp3(self);
    return (0 == mp3) ? 0 : mp3->config.channels;
}

/*---------------------------------------------------------------------------*/

static bool ensure_encoder(ov_codec_mp3 *mp3) {

    if (0 != mp3->encoder) {
        return true;
    }

    mp3->encoder = ov_mp3_encoder_create(mp3->config);
    return 0 != mp3->encoder;
}

/*----------------------------------------------------------------------------*/

static bool ensure_pcm(ov_codec_mp3 *mp3, size_t values) {

    if (values <= mp3->pcm_capacity) {
        return true;
    }

    if (values > MAX_FRAMES * OV_MP3_MAX_FRAME_SAMPLES * OV_MP3_MAX_CHANNELS) {
        return false;
    }

    int16_t *grown = realloc(mp3->pcm, values * sizeof(int16_t));

    if (0 == grown) {
        return false;
    }

    mp3->pcm = grown;
    mp3->pcm_capacity = values;
    return true;
}

/*----------------------------------------------------------------------------*/

static ov_codec *impl_free(ov_codec *self) {

    if (0 == self) {
        return 0;
    }

    ov_codec_mp3 *mp3 = as_mp3(self);

    if (0 == mp3) {
        return self;
    }

    mp3->encoder = ov_mp3_encoder_free(mp3->encoder);
    mp3->decoder = ov_mp3_decoder_free(mp3->decoder);
    free(mp3->pcm);
    mp3->pcm = 0;
    mp3->pcm_capacity = 0;

    self->type = 0;
    free(mp3);

    return 0;
}

/*---------------------------------------------------------------------------*/

bool ov_codec_mp3_is_builtin(ov_codec const *codec) {

    return (0 != codec) && (MAGIC_NUMBER == codec->type);
}

/*---------------------------------------------------------------------------*/

bool ov_codec_mp3_encode_size_ok(ov_codec const *codec, size_t length,
                                 size_t max_out_length) {

    ov_codec_mp3 const *mp3 = as_mp3(codec);

    if ((0 == mp3) || (0 == mp3->config.channels) || (0 == length) ||
        (0 != (length % (sizeof(int16_t) * mp3->config.channels)))) {
        return false;
    }

    const size_t samples = length / (sizeof(int16_t) * mp3->config.channels);
    const size_t per_frame = frame_samples(mp3);

    if ((0 == per_frame) || (samples > MAX_ENCODE_FRAMES * per_frame)) {
        return false;
    }

    /* The encoder keeps less than it needs for a frame, so there are never
     * more frames than those begun with this input */
    const size_t max_frames = (samples + per_frame - 1) / per_frame;

    return max_out_length >=
           max_frames * (ov_mp3_frame_octets(mp3->config.sample_rate_hertz,
                                             mp3->config.bitrate_kbps) +
                         1);
}

/*---------------------------------------------------------------------------*/

static int32_t impl_encode(ov_codec *self, const uint8_t *input, size_t length,
                           uint8_t *output, size_t max_out_length) {

    ov_codec_mp3 *mp3 = as_mp3(self);

    /* Checked first: the state of the encoder does not change with an
     * error */
    if ((0 == input) || (0 == output) ||
        (!ov_codec_mp3_encode_size_ok(self, length, max_out_length))) {
        return -1;
    }

    const size_t samples = length / (sizeof(int16_t) * mp3->config.channels);

    if ((!ensure_encoder(mp3)) ||
        (!ensure_pcm(mp3, samples * mp3->config.channels))) {
        return -1;
    }

    memcpy(mp3->pcm, input, length);

    size_t octets = 0;

    if (!ov_mp3_encoder_encode(mp3->encoder, mp3->pcm, samples, output,
                               max_out_length, &octets)) {
        return -1;
    }

    return (int32_t)octets;
}

/*---------------------------------------------------------------------------*/

/* The frames of input, or as many concealed ones, to mp3->pcm. It has room for
 * all of them. */
static bool decode_payload(ov_codec_mp3 *mp3, uint8_t const *input,
                           size_t length, size_t num_frames) {

    const size_t per_frame = frame_samples(mp3);
    const size_t frame_values = per_frame * mp3->config.channels;

    /* (there is nothing to conceal before the first frame: it is silent) */
    memset(mp3->pcm, 0, num_frames * frame_values * sizeof(int16_t));

    for (size_t i = 0; i < num_frames; ++i) {

        int16_t *pcm = mp3->pcm + i * frame_values;

        if (0 == input) {
            ov_mp3_decoder_conceal(mp3->decoder, pcm, frame_values);
            continue;
        }

        if (per_frame != ov_mp3_decoder_decode(mp3->decoder, input, length, pcm,
                                               frame_values)) {
            return false;
        }

        const size_t octets = parse_frame(mp3, input, length);

        if ((0 == octets) || (octets > length)) {
            return false;
        }

        input += octets;
        length -= octets;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static int32_t impl_decode(ov_codec *self, uint64_t seq_number,
                           const uint8_t *input, size_t length, uint8_t *output,
                           size_t max_out_length) {

    ov_codec_mp3 *mp3 = as_mp3(self);

    if ((0 == mp3) || (0 == output) || ((0 == input) != (0 == length))) {
        return -1;
    }

    /* No input at all: The payload got lost, we are asked to conceal it */
    const bool conceal = (0 == input);

    const size_t num_frames =
        conceal ? mp3->last_num_frames : count_frames(mp3, input, length);

    const size_t octets = num_frames * frame_samples(mp3) *
                          mp3->config.channels * sizeof(int16_t);

    if ((0 == num_frames) || (max_out_length < octets)) {
        return -1;
    }

    if (!ensure_pcm(mp3, num_frames * frame_samples(mp3) *
                             mp3->config.channels)) {
        return -1;
    }

    const bool gap =
        (!conceal) &&
        (0 < ov_codec_lost_packets(mp3->seq_number_seen, mp3->last_seq_number,
                                   seq_number));

    if (gap) {

        /* Each frame overlaps with the one before: with silence instead of one
         * it does not belong to. The PCM is dropped, we were asked for this
         * payload only. */
        decode_payload(mp3, 0, 0, 1);
    }

    if (!decode_payload(mp3, input, length, num_frames)) {
        return -1;
    }

    memcpy(output, mp3->pcm, octets);

    mp3->last_num_frames = num_frames;

    if (ov_codec_is_newer(mp3->seq_number_seen, mp3->last_seq_number,
                          seq_number)) {
        mp3->last_seq_number = seq_number;
    }

    mp3->seq_number_seen = true;

    return (int32_t)octets;
}

/*---------------------------------------------------------------------------*/

static ov_value *impl_get_parameters(const ov_codec *self) {

    ov_codec_mp3 const *mp3 = as_mp3(self);

    if (0 == mp3) {
        return 0;
    }

    ov_value *json = ov_value_object();
    ov_value *bitrate = ov_value_number(mp3->config.bitrate_kbps);

    if ((0 == bitrate) ||
        (!ov_value_object_set(json, OV_CODEC_MP3_KEY_BITRATE_KBPS, bitrate))) {
        ov_value_free(bitrate);
        return ov_value_free(json);
    }

    if ((!ov_codec_parameters_set_sample_rate_hertz(
            json, mp3->config.sample_rate_hertz)) ||
        (!ov_codec_parameters_set_channels(json, mp3->config.channels))) {
        json = ov_value_free(json);
    }

    return json;
}

/*---------------------------------------------------------------------------*/

/* @return 0 if the parameter is no bit rate at all */
static uint16_t bitrate_from_parameters(const ov_value *parameters,
                                        uint32_t sample_rate_hertz,
                                        uint8_t channels) {

    ov_value const *value =
        ov_value_pointer_get(parameters, "/" OV_CODEC_MP3_KEY_BITRATE_KBPS);

    if (0 == value) {
        return (uint16_t)(channels * ((32000 <= sample_rate_hertz) ? 64 : 32));
    }

    if (!ov_value_is_number(value)) {
        return 0;
    }

    const double kbps = ov_value_get_number(value);

    if ((!(1 <= kbps)) || (MAX_BITRATE_KBPS < kbps) || (kbps > floor(kbps))) {
        return 0;
    }

    return (uint16_t)kbps;
}

/*----------------------------------------------------------------------------*/

static ov_codec *impl_codec_create(uint32_t ssid, const ov_value *parameters) {

    UNUSED(ssid);

    const uint32_t hertz =
        ov_codec_parameters_get_sample_rate_hertz(parameters);
    const uint8_t channels = ov_codec_parameters_get_channels(parameters);

    const ov_mp3_encoder_config config = {
        .sample_rate_hertz = hertz,
        .channels = channels,
        .bitrate_kbps = bitrate_from_parameters(parameters, hertz, channels),
    };

    if (!ov_mp3_encoder_config_valid(config)) {
        return 0;
    }

    ov_codec_mp3 *mp3 = calloc(1, sizeof(ov_codec_mp3));

    if (0 == mp3) {
        return 0;
    }

    mp3->codec = (ov_codec){

        .type = MAGIC_NUMBER,
        .type_id = impl_type_id,
        .free = impl_free,
        .encode = impl_encode,
        .decode = impl_decode,
        .get_parameters = impl_get_parameters,
        .get_samplerate_hertz = impl_get_samplerate_hertz,
        .get_channels = impl_get_channels,
    };

    mp3->config = config;
    mp3->last_num_frames = 1;
    mp3->decoder = ov_mp3_decoder_create();

    return (0 != mp3->decoder) ? &mp3->codec : impl_free(&mp3->codec);
}

/*---------------------------------------------------------------------------*/

ov_codec_generator ov_codec_mp3_install(ov_codec_factory *factory) {

    // (0: the default factory)
    return ov_codec_factory_install_codec(factory, ov_codec_mp3_id(),
                                          impl_codec_create);
}

/*---------------------------------------------------------------------------*/
