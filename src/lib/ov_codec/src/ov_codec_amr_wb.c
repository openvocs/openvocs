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

     \file               ov_codec_amr_wb.c
     \date               2026-12-13

     \ingroup            ov_codec

 **/

#include "../include/ov_codec_amr_wb.h"
#include "ov_codec_internal.h"
#include <ov_amr_wb/ov_amr_wb_decoder.h>
#include <ov_amr_wb/ov_amr_wb_encoder.h>
#include <ov_base/ov_utils.h>
#include <ov_value/ov_value.h>

#include <math.h>

/*---------------------------------------------------------------------------*/

/* Ensures same memory content on all archictectures */
static const uint8_t MAGIC_NUMBER_CHARS[] = {'a', 'm', 'r', 'w'};

/* The chars are not necessarily aligned like an uint32_t - copy them */
static uint32_t magic_number(void) {
    uint32_t magic = 0;
    memcpy(&magic, MAGIC_NUMBER_CHARS, sizeof(magic));
    return magic;
}

#define MAGIC_NUMBER magic_number()

#define SAMPLE_RATE_HERTZ OV_AMR_WB_SAMPLE_RATE_HERTZ

/* 20 ms */
#define FRAME_SAMPLES OV_AMR_WB_FRAME_SAMPLES
#define FRAME_PCM_OCTETS (FRAME_SAMPLES * sizeof(int16_t))

/* Frames within one payload: 240 ms, more than anybody sends at once */
#define MAX_FRAMES 12

/* If more frames than that are missing, the decoder is not walked through
 * the gap any more - concealment has faded to silence by then anyhow */
#define MAX_CONCEALED_FRAMES 5

#define MAX_MODE 8
#define DEFAULT_MODE 8

/* Types of frames. 0 to 8 are the modes, 9 is comfort noise (SID), 10 to 13 are for future use */
#define TYPE_SPEECH_LOST OV_AMR_WB_TYPE_LOST
#define TYPE_NO_DATA OV_AMR_WB_TYPE_NO_DATA

#define NUM_TYPES 16
#define TYPE_INVALID -1

/* Bits of a frame by its type, RFC 4867 3.6 (Table 1b of 3GPP TS 26.201) */
static const int FRAME_BITS[NUM_TYPES] = {
    132,          177,          253,          285,
    317,          365,          397,          461,
    477,          40,           TYPE_INVALID, TYPE_INVALID,
    TYPE_INVALID, TYPE_INVALID, 0,            0};

/* A frame as encoder and decoder handle it, the storage format of RFC 4867
 * 5.3: an octet with type and quality, followed by its bits */
#define MAX_FRAME_OCTETS OV_AMR_WB_MAX_FRAME_OCTETS

typedef struct {
    uint8_t octets[MAX_FRAME_OCTETS];
} amr_frame;

/* The longest payload: octet-aligned, one octet for the mode request and one
 * for each frame */
#define MAX_PAYLOAD_OCTETS (1 + MAX_FRAMES * MAX_FRAME_OCTETS)

/* No request for another mode */
#define CMR_NONE 15

/*---------------------------------------------------------------------------*/

typedef struct {

    ov_codec codec;

    int mode;
    bool octet_align;
    bool dtx;

    ov_amr_wb_encoder *encoder;
    ov_amr_wb_decoder *decoder;

    /* Samples which are no complete frame yet */
    int16_t pending[FRAME_SAMPLES];
    size_t num_pending;

    uint64_t last_seq_number;
    bool seq_number_seen;

    /* Frames of the payload decoded last - a lost one is assumed to have had
     * the same number */
    size_t last_num_frames;

} ov_codec_amr_wb;

/******************************************************************************
 *                                  PAYLOAD
 ******************************************************************************/

/* Reads, or writes, bit by bit: the parts of the bandwidth-efficient format
 * do not start at an octet */
typedef struct {

    uint8_t *data;
    size_t pos;

    /* Each part starts with an octet */
    bool aligned;

} bit_writer;

typedef struct {

    uint8_t const *data;
    size_t num_bits;
    size_t pos;
    bool aligned;

} bit_reader;

/*----------------------------------------------------------------------------*/

static size_t align(size_t bits) { return ((bits + 7) / 8) * 8; }

/*----------------------------------------------------------------------------*/

static bool get_bit(uint8_t const *data, size_t pos) {
    return 0 != (data[pos / 8] & (0x80 >> (pos % 8)));
}

/*----------------------------------------------------------------------------*/

/* Appends the first num_bits of data. The memory written to is zeroed. */
static void write_bits(bit_writer *writer, uint8_t const *data,
                       size_t num_bits) {

    for (size_t i = 0; i < num_bits; ++i) {

        if (get_bit(data, i)) {
            writer->data[writer->pos / 8] |=
                (uint8_t)(0x80 >> (writer->pos % 8));
        }

        ++writer->pos;
    }

    if (writer->aligned) {
        writer->pos = align(writer->pos);
    }
}

/*----------------------------------------------------------------------------*/

/* The next num_bits go to data, which is zeroed.
 * @return false if there are not that many */
static bool read_bits(bit_reader *reader, uint8_t *data, size_t num_bits) {

    if (num_bits > reader->num_bits - reader->pos) {
        return false;
    }

    for (size_t i = 0; i < num_bits; ++i) {

        if (get_bit(reader->data, reader->pos)) {
            data[i / 8] |= (uint8_t)(0x80 >> (i % 8));
        }

        ++reader->pos;
    }

    /* (the payload ends with an octet: never behind its end) */
    if (reader->aligned) {
        reader->pos = align(reader->pos);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* First octet of a frame: 0 | type (4 bits) | quality | 0 0 */
static uint8_t frame_header(int type) { return (uint8_t)((type << 3) | 0x04); }

static int frame_type(amr_frame const *frame) {
    return (frame->octets[0] >> 3) & 0x0f;
}

/*----------------------------------------------------------------------------*/

static size_t payload_octets(size_t num_frames, int type, bool aligned) {

    const size_t bits = (size_t)FRAME_BITS[type];

    if (aligned) {
        return 1 + num_frames * (1 + align(bits) / 8);
    }

    return align(4 + num_frames * (6 + bits)) / 8;
}

/*----------------------------------------------------------------------------*/

/* RFC 4867 4.3 and 4.4: the mode request, the types of all frames, the frames.
 * @param payload  zeroed, MAX_PAYLOAD_OCTETS
 * @return octets of the payload */
static size_t pack(amr_frame const *frames, size_t num_frames, bool aligned,
                   uint8_t *payload) {

    bit_writer writer = {.data = payload, .aligned = aligned};

    const uint8_t cmr = CMR_NONE << 4;
    write_bits(&writer, &cmr, 4);

    for (size_t i = 0; i < num_frames; ++i) {

        /* another one follows | type | quality */
        const uint8_t more = (i + 1 < num_frames) ? 0x80 : 0;
        const uint8_t entry = more | (uint8_t)(frames[i].octets[0] & 0x7c);
        write_bits(&writer, &entry, 6);
    }

    for (size_t i = 0; i < num_frames; ++i) {
        write_bits(&writer, frames[i].octets + 1,
                   (size_t)FRAME_BITS[frame_type(&frames[i])]);
    }

    return align(writer.pos) / 8;
}

/*----------------------------------------------------------------------------*/

/* @param frames  zeroed, MAX_FRAMES
 * @return number of frames, 0 if the payload is not valid: nothing of it is
 * decoded then */
static size_t unpack(uint8_t const *payload, size_t length, bool aligned,
                     amr_frame *frames) {

    if ((0 == length) || (MAX_PAYLOAD_OCTETS < length)) {
        return 0;
    }

    bit_reader reader = {
        .data = payload, .num_bits = length * 8, .aligned = aligned};

    uint8_t cmr = 0;

    if (!read_bits(&reader, &cmr, 4)) {
        return 0;
    }

    size_t num_frames = 0;
    bool more = true;

    while (more) {

        uint8_t entry = 0;

        if ((MAX_FRAMES <= num_frames) || (!read_bits(&reader, &entry, 6))) {
            return 0;
        }

        more = (0 != (entry & 0x80));
        frames[num_frames].octets[0] = entry & 0x7c;

        if (TYPE_INVALID == FRAME_BITS[frame_type(&frames[num_frames])]) {
            return 0;
        }

        ++num_frames;
    }

    for (size_t i = 0; i < num_frames; ++i) {

        const size_t bits = (size_t)FRAME_BITS[frame_type(&frames[i])];

        if (!read_bits(&reader, frames[i].octets + 1, bits)) {
            return 0;
        }

        /* Damaged (quality 0): speech frames become SPEECH_LOST, whereas
         * damaged SID frames (SID_BAD) and NO_DATA (FT=15, RFC 4867) are
         * preserved for the decoder DTX */
        const uint8_t ft = frame_type(&frames[i]);
        if ((0 == (frames[i].octets[0] & 0x04)) &&
            (OV_AMR_WB_TYPE_SID != ft) && (OV_AMR_WB_TYPE_NO_DATA != ft)) {
            frames[i].octets[0] = frame_header(TYPE_SPEECH_LOST);
        }
    }

    /* More octets than its types tell: a payload of the other format */
    return (align(reader.pos) == reader.num_bits) ? num_frames : 0;
}

/******************************************************************************
 *                                   CODEC
 ******************************************************************************/

static ov_codec_amr_wb *as_amr_wb(ov_codec const *self) {

    if ((0 == self) || (MAGIC_NUMBER != self->type)) {
        return 0;
    }

    return (ov_codec_amr_wb *)self;
}

/*----------------------------------------------------------------------------*/

const char *ov_codec_amr_wb_id(void) { return "amr_wb"; }

static const char *impl_type_id(const ov_codec *codec) {
    UNUSED(codec);
    return ov_codec_amr_wb_id();
}

/*---------------------------------------------------------------------------*/

static uint32_t impl_get_samplerate_hertz(const ov_codec *self) {
    UNUSED(self);
    return SAMPLE_RATE_HERTZ;
}

/*---------------------------------------------------------------------------*/

static ov_codec *impl_free(ov_codec *self) {

    if (0 == self) {
        return 0;
    }

    ov_codec_amr_wb *amr = as_amr_wb(self);

    if (0 == amr) {
        return self;
    }

    amr->encoder = ov_amr_wb_encoder_free(amr->encoder);
    amr->decoder = ov_amr_wb_decoder_free(amr->decoder);

    self->type = 0;
    free(amr);

    return 0;
}

/*---------------------------------------------------------------------------*/

static bool ensure_encoder(ov_codec_amr_wb *amr) {

    if (0 != amr->encoder) {
        return true;
    }

    amr->encoder = ov_amr_wb_encoder_create();
    return 0 != amr->encoder;
}

/*---------------------------------------------------------------------------*/

bool ov_codec_amr_wb_is_builtin(ov_codec const *codec) {

    return (0 != codec) && (MAGIC_NUMBER == codec->type);
}

/*---------------------------------------------------------------------------*/

bool ov_codec_amr_wb_encode_size_ok(ov_codec const *codec, size_t length,
                                    size_t max_out_length) {

    ov_codec_amr_wb const *amr = as_amr_wb(codec);

    if ((0 == amr) || (0 == length) || (0 != (length % sizeof(int16_t)))) {
        return false;
    }

    const size_t samples = length / sizeof(int16_t);

    if (samples > MAX_FRAMES * FRAME_SAMPLES) {
        return false;
    }

    const size_t num_frames = (amr->num_pending + samples) / FRAME_SAMPLES;

    // No frame is longer than the ones of the mode
    return (MAX_FRAMES >= num_frames) &&
           ((0 == num_frames) ||
            (max_out_length >=
             payload_octets(num_frames, amr->mode, amr->octet_align)));
}

/*---------------------------------------------------------------------------*/

static int32_t impl_encode(ov_codec *self, const uint8_t *input, size_t length,
                           uint8_t *output, size_t max_out_length) {

    ov_codec_amr_wb *amr = as_amr_wb(self);

    /* Checked first: the state of the encoder does not change with an
     * error */
    if ((0 == input) || (0 == output) ||
        (!ov_codec_amr_wb_encode_size_ok(self, length, max_out_length))) {
        return -1;
    }

    size_t samples = length / sizeof(int16_t);
    const size_t num_frames = (amr->num_pending + samples) / FRAME_SAMPLES;

    if ((0 < num_frames) && (!ensure_encoder(amr))) {
        return -1;
    }

    amr_frame frames[MAX_FRAMES] = {0};
    bool to_send = false;

    for (size_t i = 0; i < num_frames; ++i) {

        const size_t missing = FRAME_SAMPLES - amr->num_pending;

        memcpy(amr->pending + amr->num_pending, input,
               missing * sizeof(int16_t));

        input += missing * sizeof(int16_t);
        samples -= missing;
        amr->num_pending = 0;

        if (0 == ov_amr_wb_encoder_encode(amr->encoder, (uint8_t)amr->mode,
                                          amr->dtx, amr->pending,
                                          frames[i].octets, MAX_FRAME_OCTETS)) {
            return -1;
        }

        to_send = to_send || (TYPE_NO_DATA != frame_type(&frames[i]));
    }

    if (0 < samples) {
        memcpy(amr->pending + amr->num_pending, input,
               samples * sizeof(int16_t));
        amr->num_pending += samples;
    }

    if (!to_send) {
        return 0;
    }

    /* Written at last: input and output may overlap */
    uint8_t payload[MAX_PAYLOAD_OCTETS] = {0};
    const size_t octets = pack(frames, num_frames, amr->octet_align, payload);

    if (octets > max_out_length) {
        return -1;
    }

    memcpy(output, payload, octets);
    return (int32_t)octets;
}

/*---------------------------------------------------------------------------*/

static void decode_lost(ov_codec_amr_wb *amr, int16_t *pcm) {

    const amr_frame lost = {.octets[0] = frame_header(TYPE_SPEECH_LOST)};
    ov_amr_wb_decoder_decode(amr->decoder, lost.octets, MAX_FRAME_OCTETS, pcm);
}

/*----------------------------------------------------------------------------*/

static int32_t impl_decode(ov_codec *self, uint64_t seq_number,
                           const uint8_t *input, size_t length, uint8_t *output,
                           size_t max_out_length) {

    ov_codec_amr_wb *amr = as_amr_wb(self);

    if ((0 == amr) || (0 == amr->decoder) || (0 == output) ||
        ((0 == input) != (0 == length))) {
        return -1;
    }

    /* Copied before anything is written: input and output may overlap */
    amr_frame frames[MAX_FRAMES] = {0};
    size_t num_frames = amr->last_num_frames;

    /* No input at all: The payload got lost, we are asked to conceal it */
    const bool conceal = (0 == input);

    if (!conceal) {
        num_frames = unpack(input, length, amr->octet_align, frames);
    }

    if ((0 == num_frames) || (max_out_length < num_frames * FRAME_PCM_OCTETS)) {
        return -1;
    }

    int16_t pcm[FRAME_SAMPLES] = {0};

    if (!conceal) {

        /* The decoder is walked through a gap, else the next frame starts with
         * a click. The PCM is dropped, we were asked for this payload only. */

        uint64_t lost = ov_codec_lost_packets(
            amr->seq_number_seen, amr->last_seq_number, seq_number);

        if (lost <= MAX_CONCEALED_FRAMES / amr->last_num_frames) {

            for (lost *= amr->last_num_frames; 0 < lost; --lost) {
                decode_lost(amr, pcm);
            }
        }
    }

    for (size_t i = 0; i < num_frames; ++i) {

        if (conceal) {
            decode_lost(amr, pcm);
        } else {
            ov_amr_wb_decoder_decode(amr->decoder, frames[i].octets,
                                     MAX_FRAME_OCTETS, pcm);
        }

        /* (the output is not necessarily aligned for samples) */
        memcpy(output + i * FRAME_PCM_OCTETS, pcm, FRAME_PCM_OCTETS);
    }

    amr->last_num_frames = num_frames;

    if (ov_codec_is_newer(amr->seq_number_seen, amr->last_seq_number,
                          seq_number)) {
        amr->last_seq_number = seq_number;
    }

    amr->seq_number_seen = true;

    return (int32_t)(num_frames * FRAME_PCM_OCTETS);
}

/*---------------------------------------------------------------------------*/

static bool set_parameter(ov_value *json, char const *key, ov_value *value) {

    if ((0 != value) && ov_value_object_set(json, key, value)) {
        return true;
    }

    ov_value_free(value);
    return false;
}

/*----------------------------------------------------------------------------*/

static ov_value *impl_get_parameters(const ov_codec *self) {

    ov_codec_amr_wb const *amr = as_amr_wb(self);

    if (0 == amr) {
        return 0;
    }

    ov_value *json = ov_value_object();

    if (!set_parameter(json, OV_CODEC_AMR_WB_KEY_MODE,
                       ov_value_number(amr->mode)) ||
        (amr->octet_align && !set_parameter(json,
                                            OV_CODEC_AMR_WB_KEY_OCTET_ALIGN,
                                            ov_value_true())) ||
        (amr->dtx &&
         !set_parameter(json, OV_CODEC_AMR_WB_KEY_DTX, ov_value_true()))) {
        json = ov_value_free(json);
    }

    return json;
}

/*---------------------------------------------------------------------------*/

/* @return TYPE_INVALID if the parameter is none of the modes */
static int mode_from_parameters(const ov_value *parameters) {

    ov_value const *value =
        ov_value_pointer_get(parameters, "/" OV_CODEC_AMR_WB_KEY_MODE);

    if (0 == value) {
        return DEFAULT_MODE;
    }

    const double mode = ov_value_get_number(value);

    if ((!ov_value_is_number(value)) ||
        (!((0 <= mode) && (MAX_MODE >= mode))) || (trunc(mode) != mode)) {
        return TYPE_INVALID;
    }

    return (int)mode;
}

/*----------------------------------------------------------------------------*/

static ov_codec *impl_codec_create(uint32_t ssid, const ov_value *parameters) {

    UNUSED(ssid);

    const int mode = mode_from_parameters(parameters);

    if (TYPE_INVALID == mode) {
        return 0;
    }

    ov_codec_amr_wb *amr = calloc(1, sizeof(ov_codec_amr_wb));

    if (0 == amr) {
        return 0;
    }

    amr->codec = (ov_codec){

        .type = MAGIC_NUMBER,
        .type_id = impl_type_id,
        .free = impl_free,
        .encode = impl_encode,
        .decode = impl_decode,
        .get_parameters = impl_get_parameters,
        .get_samplerate_hertz = impl_get_samplerate_hertz,
    };

    amr->mode = mode;
    amr->octet_align = ov_value_is_true(
        ov_value_pointer_get(parameters, "/" OV_CODEC_AMR_WB_KEY_OCTET_ALIGN));
    amr->dtx = ov_value_is_true(
        ov_value_pointer_get(parameters, "/" OV_CODEC_AMR_WB_KEY_DTX));
    amr->last_num_frames = 1;

    amr->decoder = ov_amr_wb_decoder_create();

    if (0 == amr->decoder) {
        return impl_free(&amr->codec);
    }

    return &amr->codec;
}

/*---------------------------------------------------------------------------*/

ov_codec_generator ov_codec_amr_wb_install(ov_codec_factory *factory) {

    // (0: the default factory)
    return ov_codec_factory_install_codec(factory, ov_codec_amr_wb_id(),
                                          impl_codec_create);
}

/*---------------------------------------------------------------------------*/
