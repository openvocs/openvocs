/***

Copyright   2018        German Aerospace Center DLR e.V.,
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

     \file               ov_codec_opus.c
     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2018-01-08

     \ingroup            empty

     \brief              empty

 **/

#include "../include/ov_codec_opus.h"
#include "ov_codec_internal.h"
#include <ov_value/ov_value.h>
#include <ov_base/ov_utils.h>

#include <opus.h>
/*---------------------------------------------------------------------------*/

/* Ensures same memory content on all archictectures */
static const uint8_t MAGIC_NUMBER_CHARS[] = {'o', 'p', 's', 0};

/* The chars are not necessarily aligned like an uint32_t - copy them */
static uint32_t magic_number(void) {
    uint32_t magic = 0;
    memcpy(&magic, MAGIC_NUMBER_CHARS, sizeof(magic));
    return magic;
}

#define MAGIC_NUMBER magic_number()

/******************************************************************************
 * PCM16 Signed CODEC struct
 ******************************************************************************/

typedef struct {

    ov_codec codec;

    uint64_t last_seq_number;
    bool seq_number_seen;

    uint32_t sample_rate_hertz;
    uint8_t channels;

    /* Length of the frame decoded last - a lost frame is assumed to have
     * had the same length */
    int last_frame_samples;

    /* Encoder adds redundancy to its frames which allows the receiver to
     * restore a lost frame from the one following it */
    bool inband_fec;
    int packet_loss_percent;

    OpusDecoder *decoder;
    OpusEncoder *encoder;

    /* Room for the longest frame opus knows (120ms). Takes
     * - PCM which is decoded only to keep the decoder in step
     * - PCM of callers whose buffers are not aligned for 16 bit samples */
    opus_int16 *scratch;
    size_t scratch_samples;

} ov_codec_opus;

/* If more frames than that are missing, the decoder is not walked through
 * the gap any more - concealment has faded to silence by then anyhow */
#define MAX_CONCEALED_FRAMES 5

/* The most libopus writes for one encoded packet (opus_encode caps its
 * max_data_bytes at 6 * 1276) */
#define OPUS_MAX_ENCODED_OCTETS ((size_t)(6 * 1276))

#define MAX_FRAME_LENGTH_MS 120

#define DEFAULT_PACKET_LOSS_PERCENT 10

/******************************************************************************
 * PRIVATE FUNCTIONS - PROTOTYPES
 ******************************************************************************/

static ov_codec *impl_codec_create(uint32_t ssid,
                                   const ov_value *parameters);

static ov_codec *impl_free(ov_codec *self);

static int32_t impl_encode(ov_codec *self, const uint8_t *input, size_t length,
                           uint8_t *output, size_t max_out_length);

static int32_t impl_decode(ov_codec *self, uint64_t seq_number,
                           const uint8_t *input, size_t length, uint8_t *output,
                           size_t max_out_length);

static ov_value *impl_get_parameters(const ov_codec *self);
static uint32_t impl_get_samplerate_hertz(const ov_codec *self);
static uint8_t impl_get_channels(const ov_codec *self);

/******************************************************************************
 * PUBLIC FUNCTIONS
 ******************************************************************************/

const char *ov_codec_opus_id(void) { return "opus"; }

/*---------------------------------------------------------------------------*/

ov_codec_generator ov_codec_opus_install(ov_codec_factory *factory) {

    // (0: the default factory)
    return ov_codec_factory_install_codec(factory, ov_codec_opus_id(),
                                          impl_codec_create);
}

/******************************************************************************
 * PRIVATE FUNCTIONS
 ******************************************************************************/

static bool is_aligned_for_samples(void const *ptr) {
    return 0 == ((uintptr_t)ptr % _Alignof(opus_int16));
}

/*----------------------------------------------------------------------------*/

static bool configure_fec(ov_codec_opus *opus,
                          const ov_value *parameters) {

    if (!ov_value_is_true(
            ov_value_pointer_get(parameters, "/" OV_CODEC_OPUS_KEY_INBAND_FEC))) {
        return true;
    }

    double loss = DEFAULT_PACKET_LOSS_PERCENT;

    ov_value const *loss_json =
        ov_value_pointer_get(parameters, "/" OV_CODEC_OPUS_KEY_PACKET_LOSS_PERCENT);

    if (ov_value_is_number(loss_json)) {
        loss = ov_value_get_number(loss_json);
    }

    if (!((0 <= loss) && (100 >= loss))) {
        return false;
    }

    opus->inband_fec = true;
    opus->packet_loss_percent = (int)loss;

    return true;
}

/*----------------------------------------------------------------------------*/

/* The encoder (about 30 KB) is created with the first frame to encode: most
 * codecs only decode (mixer, VAD). It gets the parameters of the codec. */
static bool ensure_encoder(ov_codec_opus *opus) {

    if (0 != opus->encoder) {
        return true;
    }

    int error = 0;

    opus->encoder = opus_encoder_create((opus_int32)opus->sample_rate_hertz,
                                        (int)opus->channels,
                                        OPUS_APPLICATION_VOIP, &error);

    if ((OPUS_OK != error) || (0 == opus->encoder)) {
        opus->encoder = 0;
        return false;
    }

    if (opus->inband_fec &&
        ((OPUS_OK != opus_encoder_ctl(opus->encoder, OPUS_SET_INBAND_FEC(1))) ||
         (OPUS_OK !=
          opus_encoder_ctl(opus->encoder, OPUS_SET_PACKET_LOSS_PERC(
                                              opus->packet_loss_percent))))) {
        opus_encoder_destroy(opus->encoder);
        opus->encoder = 0;
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static const char *impl_type_id(const ov_codec *codec) {
    UNUSED(codec);
    return ov_codec_opus_id();
}

static ov_codec *impl_codec_create(uint32_t ssid,
                                   const ov_value *parameters) {

    UNUSED(ssid);
    int error = 0;

    ov_codec_opus *opus = calloc(1, sizeof(ov_codec_opus));

    if (0 == opus) {
        return 0;
    }

    ov_codec *codec = (ov_codec *)opus;

    codec->type = MAGIC_NUMBER;

    codec->type_id = impl_type_id;

    opus->sample_rate_hertz =
        ov_codec_parameters_get_sample_rate_hertz(parameters);

    /* Validate Opus-supported sample rates BEFORE allocating scratch buffer
     * (prevents ~515 MB OOM DoS on attacker-controlled sample_rate_hz). */
    switch (opus->sample_rate_hertz) {
    case 8000:
    case 12000:
    case 16000:
    case 24000:
    case 48000:
        break;
    default:
        goto error;
    }

    opus->channels = ov_codec_parameters_get_channels(parameters);
    if ((1 != opus->channels) && (2 != opus->channels)) {
        goto error;
    }

    /* 20ms per channel, until we have seen a frame */
    opus->last_frame_samples = (int)(opus->sample_rate_hertz / 50);

    opus->scratch_samples =
        ((size_t)opus->sample_rate_hertz * MAX_FRAME_LENGTH_MS) / 1000;

    if (0 == opus->scratch_samples) {
        opus->scratch_samples = 1;
    }

    opus->scratch = calloc(opus->scratch_samples * (size_t)opus->channels,
                           sizeof(opus_int16));

    if (0 == opus->scratch) {
        goto error;
    }

    opus->decoder = opus_decoder_create((opus_int32)opus->sample_rate_hertz,
                                        (int)opus->channels, &error);

    if ((OPUS_OK != error) || (0 == opus->decoder)) {
        goto error;
    }

    if (!configure_fec(opus, parameters)) {
        goto error;
    }

    codec->free = impl_free;
    codec->encode = impl_encode;
    codec->decode = impl_decode;
    codec->get_parameters = impl_get_parameters;
    codec->get_samplerate_hertz = impl_get_samplerate_hertz;
    codec->get_channels = impl_get_channels;

    return codec;

error:

    if (opus->decoder)
        opus_decoder_destroy(opus->decoder);
    if (opus->encoder)
        opus_encoder_destroy(opus->encoder);
    free(opus->scratch);
    free(opus);

    return 0;
}

/*---------------------------------------------------------------------------*/

static ov_codec *impl_free(ov_codec *self) {

    if (0 == self)
        return 0;

    if (MAGIC_NUMBER != self->type) {
        goto error;
    }

    ov_codec_opus *codec = (ov_codec_opus *)self;

    if (codec->encoder) {

        opus_encoder_destroy(codec->encoder);
        codec->encoder = 0;
    }

    if (codec->decoder) {

        opus_decoder_destroy(codec->decoder);
        codec->decoder = 0;
    }

    free(codec->scratch);
    codec->scratch = 0;

    self->type = 0;
    free(self);
    self = 0;

    return 0;

error:

    return self;
}

/*---------------------------------------------------------------------------*/

bool ov_codec_opus_is_builtin(ov_codec const *codec) {

    return (0 != codec) && (MAGIC_NUMBER == codec->type);
}

/*---------------------------------------------------------------------------*/

bool ov_codec_opus_encode_size_ok(ov_codec const *codec, size_t length,
                                  size_t max_out_length) {

    if ((0 == codec) || (MAGIC_NUMBER != codec->type)) return false;

    ov_codec_opus const *opus = (ov_codec_opus const *)codec;

    if ((0 == opus->channels) || (0 == opus->sample_rate_hertz) ||
        (0 == max_out_length))
        return false;

    const size_t bytes_per_frame = sizeof(opus_int16) * (size_t)opus->channels;

    if ((0 == length) || (0 != (length % bytes_per_frame)) ||
        ((length / bytes_per_frame) > (size_t)INT_MAX))
        return false;

    /* libopus takes frames of 2.5, 5, 10, 20, 40, 60, 80, 100 or 120 ms
     * only: counted in 2.5 ms */
    const uint64_t quarter_ms =
        (uint64_t)(length / bytes_per_frame) * 400;

    if (0 != quarter_ms % opus->sample_rate_hertz) return false;

    switch (quarter_ms / opus->sample_rate_hertz) {
        case 1:
        case 2:
        case 4:
        case 8:
        case 16:
        case 24:
        case 32:
        case 40:
        case 48:
            return true;
        default:
            return false;
    }
}

/*---------------------------------------------------------------------------*/

static int32_t impl_encode(ov_codec *self, const uint8_t *input, size_t length,
                           uint8_t *output, size_t max_out_length) {

    if (0 == self)
        goto error;
    if (0 == input)
        goto error;
    if (0 == output)
        goto error;

    if (MAGIC_NUMBER != self->type) {
        goto error;
    }

    ov_codec_opus *opus_codec = (ov_codec_opus *)self;

    if ((0 == opus_codec->channels) || !ensure_encoder(opus_codec)) {
        goto error;
    }

    const size_t bytes_per_frame =
        sizeof(opus_int16) * (size_t)opus_codec->channels;

    if ((0 == length) || (0 != (length % bytes_per_frame)) ||
        ((length / bytes_per_frame) > (size_t)INT_MAX)) {
        goto error;
    }

    unsigned num_samples = (unsigned)(length / bytes_per_frame);

    /* libopus never writes more than 6 frames of 1276 octets
     * (opus_encode caps max_data_bytes there): only that much of the output
     * is used, and only that much is checked for overlap below - a larger
     * capacity given by the caller is no overlap */
    if (max_out_length > OPUS_MAX_ENCODED_OCTETS) {
        max_out_length = OPUS_MAX_ENCODED_OCTETS;
    }

    /* libopus does not allow its input and output to overlap */
    if (ov_codec_ranges_overlap(input, length, output, max_out_length)) {
        goto error;
    }

    opus_int16 const *pcm = (opus_int16 const *)input;

    if (!is_aligned_for_samples(input)) {

        /* Longer frames are no valid opus frames anyhow */
        if (num_samples > opus_codec->scratch_samples) {
            goto error;
        }

        memcpy(opus_codec->scratch, input, length);
        pcm = opus_codec->scratch;
    }

    int encoded_bytes = opus_encode(opus_codec->encoder, pcm, (int)num_samples,
                                    output, (opus_int32)max_out_length);

    if (0 > encoded_bytes) {
        goto error;
    }

    return encoded_bytes;

error:

    return -1;
}

/*---------------------------------------------------------------------------*/

static uint64_t lost_frames(ov_codec_opus const *codec, uint64_t seq_number) {
    return ov_codec_lost_packets(codec->seq_number_seen, codec->last_seq_number,
                                 seq_number);
}

/*----------------------------------------------------------------------------*/

/**
 * Lost frames leave the decoder in a state which does not fit the next
 * frame - audible as a click. Hence the decoder is walked through the gap:
 * It conceals the lost frames, and restores the last one of them from the
 * redundancy within `input`, if the sender provided some (in-band FEC).
 * We must not return more than the frame we were asked for, thus the PCM
 * of the gap is dropped. Callers who want it call decode without input for
 * each frame they miss.
 */
static void walk_through_gap(ov_codec_opus *codec, uint64_t lost,
                             const uint8_t *input, size_t length) {

    const int frame_samples = codec->last_frame_samples;

    if ((0 == lost) || (MAX_CONCEALED_FRAMES < lost) || (0 >= frame_samples) ||
        ((size_t)frame_samples > codec->scratch_samples)) {
        return;
    }

    /* Failures are not fatal in here: At worst, the decoder is not in step
     * and the next frame starts with a click */

    for (uint64_t i = 1; i < lost; ++i) {

        if (0 > opus_decode(codec->decoder, 0, 0, codec->scratch, frame_samples,
                            0)) {
            return;
        }
    }

    /* Falls back to concealment if `input` does not contain redundancy */
    int result = opus_decode(codec->decoder, input, (opus_int32)length,
                             codec->scratch, frame_samples, 1);
    UNUSED(result);
}

/*----------------------------------------------------------------------------*/

int32_t ov_codec_opus_decode_lost(ov_codec *self, uint64_t seq_number,
                                  const uint8_t *next, size_t length,
                                  uint8_t *output, size_t max_out_length) {

    if ((0 == self) || (MAGIC_NUMBER != self->type) ||
        (0 != self->resampling) || (0 == next) || (0 == length) ||
        (length > (size_t)INT32_MAX) || (0 == output))
        return -1;

    ov_codec_opus *codec = (ov_codec_opus *)self;

    if ((0 == codec->decoder) || (0 == codec->channels) ||
        (0 >= codec->last_frame_samples) ||
        ((size_t)codec->last_frame_samples > codec->scratch_samples))
        return -1;

    const size_t bytes = sizeof(opus_int16) * codec->channels *
                         (size_t)codec->last_frame_samples;

    if (max_out_length < bytes)
        return -1;

    int samples = opus_decode(codec->decoder, next, (opus_int32)length,
                              codec->scratch, codec->last_frame_samples, 1);

    if (samples != codec->last_frame_samples)
        return -1;

    memcpy(output, codec->scratch, bytes);

    if (ov_codec_is_newer(codec->seq_number_seen, codec->last_seq_number,
                          seq_number))
        codec->last_seq_number = seq_number;

    codec->seq_number_seen = true;

    return (int32_t)bytes;
}

/*----------------------------------------------------------------------------*/

static int32_t impl_decode(ov_codec *self, uint64_t seq_number,
                           const uint8_t *input, size_t length, uint8_t *output,
                           size_t max_out_length) {

    if (0 == self)
        goto error;
    if (0 == output)
        goto error;

    if (MAGIC_NUMBER != self->type) {
        goto error;
    }

    /* No input at all: The frame got lost, we are asked to conceal it.
     * Input without length or the other way round is an error. */
    const bool conceal = (0 == input) && (0 == length);

    if ((!conceal) &&
        ((0 == input) || (0 == length) || (length > (size_t)INT32_MAX)))
        goto error;

    ov_codec_opus *codec = (ov_codec_opus *)self;

    if ((0 == codec->decoder) || (0 == codec->channels)) {
        goto error;
    }

    const size_t bytes_per_frame =
        sizeof(opus_int16) * (size_t)codec->channels;

    if ((max_out_length < bytes_per_frame) ||
        ((max_out_length / bytes_per_frame) > (size_t)INT_MAX)) {
        goto error;
    }

    int max_num_samples = (int)(max_out_length / bytes_per_frame);

    /* libopus does not allow its input and output to overlap */
    if ((!conceal) && ov_codec_ranges_overlap(input, length, output, max_out_length)) {
        goto error;
    }

    opus_int16 *pcm = (opus_int16 *)output;

    if (!is_aligned_for_samples(output)) {

        /* No frame is longer than our scratch buffer */
        pcm = codec->scratch;

        if ((size_t)max_num_samples > codec->scratch_samples) {
            max_num_samples = (int)codec->scratch_samples;
        }
    }

    int samples_decoded = 0;

    if (conceal) {

        if (codec->last_frame_samples > max_num_samples) {
            goto error;
        }

        samples_decoded = opus_decode(codec->decoder, 0, 0, pcm,
                                      codec->last_frame_samples, 0);

    } else {

        /* Refused before the gap moves the decoder on: a call which fails
         * changes nothing */
        int frame_samples =
            opus_decoder_get_nb_samples(codec->decoder, input,
                                        (opus_int32)length);

        if ((0 > frame_samples) || (frame_samples > max_num_samples)) {
            goto error;
        }

        walk_through_gap(codec, lost_frames(codec, seq_number), input, length);

        samples_decoded = opus_decode(codec->decoder, input, (opus_int32)length,
                                      pcm, max_num_samples, 0);
    }

    if (0 > samples_decoded) {
        goto error;
    }

    if ((uint8_t *)pcm != output) {
        memcpy(output, pcm, bytes_per_frame * (size_t)samples_decoded);
    }

    if ((!conceal) && (0 < samples_decoded)) {
        codec->last_frame_samples = samples_decoded;
    }

    if (ov_codec_is_newer(codec->seq_number_seen, codec->last_seq_number,
                          seq_number)) {
        codec->last_seq_number = seq_number;
    }
    codec->seq_number_seen = true;

    if ((size_t)samples_decoded > ((size_t)INT32_MAX / bytes_per_frame)) {
        goto error;
    }

    return (int32_t)(bytes_per_frame * (size_t)samples_decoded);

error:

    return -1;
}

/*---------------------------------------------------------------------------*/

static ov_value *impl_get_parameters(const ov_codec *self) {

    if (0 == self)
        goto error;
    if (MAGIC_NUMBER != self->type) {
        goto error;
    }

    ov_codec_opus *opus = (ov_codec_opus *)self;

    ov_value *json = ov_value_object();

    if (!ov_codec_parameters_set_sample_rate_hertz(json,
                                                   opus->sample_rate_hertz)) {
        json = ov_value_free(json);
    }

    if ((0 != json) && (1 != opus->channels)) {
        if (!ov_codec_parameters_set_channels(json, opus->channels)) {
            json = ov_value_free(json);
        }
    }

    if ((0 != json) && opus->inband_fec) {

        ov_value *fec = ov_value_true();
        ov_value *loss = ov_value_number(opus->packet_loss_percent);

        if ((0 != fec) &&
            ov_value_object_set(json, OV_CODEC_OPUS_KEY_INBAND_FEC, fec)) {
            fec = 0;
        }

        if ((0 != loss) &&
            ov_value_object_set(json, OV_CODEC_OPUS_KEY_PACKET_LOSS_PERCENT,
                               loss)) {
            loss = 0;
        }

        if ((0 != fec) || (0 != loss)) {

            fec = ov_value_free(fec);
            loss = ov_value_free(loss);
            json = ov_value_free(json);
        }
    }

    return json;

error:

    return 0;
}

/*---------------------------------------------------------------------------*/

static uint32_t impl_get_samplerate_hertz(const ov_codec *self) {

    if ((0 == self) || (MAGIC_NUMBER != self->type)) {
        return 0;
    }

    const ov_codec_opus *opus = (ov_codec_opus const *)self;

    return opus->sample_rate_hertz;
}

/*---------------------------------------------------------------------------*/

static uint8_t impl_get_channels(const ov_codec *self) {

    if ((0 == self) || (MAGIC_NUMBER != self->type)) {
        return 0;
    }

    const ov_codec_opus *opus = (ov_codec_opus const *)self;

    return opus->channels;
}

/*----------------------------------------------------------------------------*/
