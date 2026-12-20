/***
        ------------------------------------------------------------------------

        Copyright (c) 2021 German Aerospace Center DLR e.V. (GSOC)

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

#include <ov_base/ov_utils.h>
#include <ov_codec/ov_codec.h>

#include "../include/ov_format_codec.h"
#include "assert.h"

static const uint32_t MAGIC_BYTES = 0x1A21BC01;

/* The largest frame a codec decodes to, not a multiple of the input: a
 * packet below 96 octets may decode to 120 ms, and must fit (it is read
 * already, it would be lost). */
#define MAX_DECODED_FRAME_OCTETS ((size_t)OV_CODEC_MAX_DECODED_OCTETS)

/* Of the codecs without frames, the others stay below the limit above */
#define MAX_DECODED_PER_INPUT_OCTET 2

/* The result of decode() is an int32_t */
#define MAX_INPUT_OCTETS ((size_t)(INT32_MAX / MAX_DECODED_PER_INPUT_OCTET))

/* What the resampler may keep from one call and hand out with the next */
#define RESAMPLER_SLACK_OCTETS 256

/*----------------------------------------------------------------------------*/

/* How many times more octets resampling makes of `from_hz` at `to_hz` -
 * 1 if the codec is not resampled. ov_codec_encode / ov_codec_decode resample
 * between OV_DEFAULT_SAMPLERATE and the rate of the codec; the buffers have
 * to hold the resampled samples. */
static size_t resampling_factor(ov_codec const *codec, bool decode) {

    if ((0 == codec) || (0 == codec->resampling)) {
        return 1;
    }

    uint32_t codec_hz = ov_codec_get_samplerate_hertz(codec);

    if (0 == codec_hz) {
        return 1;
    }

    uint32_t from_hz = decode ? codec_hz : OV_DEFAULT_SAMPLERATE;
    uint32_t to_hz = decode ? OV_DEFAULT_SAMPLERATE : codec_hz;

    size_t factor = (size_t)(((uint64_t)to_hz + (uint64_t)from_hz - 1ULL) /
                             (uint64_t)from_hz);
    return (0 == factor) ? 1 : factor;
}

/*----------------------------------------------------------------------------*/

typedef struct {

    uint32_t magic_bytes;
    ov_codec *codec;

    ov_buffer *out_buffer;

    // emulated sequence numbers
    uint64_t sequence_number;

} codec_data;

/*----------------------------------------------------------------------------*/

static codec_data *as_codec_data(void *data) {

    if (0 == data)
        return 0;

    if (MAGIC_BYTES != ov_magic_u32(data))
        return 0;

    return (codec_data *)data;
}

/*----------------------------------------------------------------------------*/

static void *impl_create_data(ov_format *f, void *options) {

    UNUSED(f);

    if (0 == options) {

        ov_log_error("No codec given");
        goto error;
    }

    ov_codec *codec = options;
    codec_data *cdata = calloc(1, sizeof(codec_data));

    if (0 == cdata) {
        goto error;
    }
    OV_ASSERT(0 != cdata);

    cdata->magic_bytes = MAGIC_BYTES;
    cdata->codec = codec;

    return cdata;

error:

    return 0;
}

/*----------------------------------------------------------------------------*/

static void *impl_free_data(void *data) {

    codec_data *cdata = as_codec_data(data);

    if (0 == cdata) {

        ov_log_error("Not a %s format", OV_FORMAT_CODEC_TYPE_STRING);
        goto error;
    }

    cdata->codec = ov_codec_free(cdata->codec);

    if (0 != cdata->codec) {

        ov_log_error("Could not free codec");
    }

    cdata->out_buffer = ov_buffer_free(cdata->out_buffer);

    if (0 != cdata->out_buffer) {

        ov_log_error("Could not free output out_buffer");
    }

    cdata = ov_free(cdata);

    data = 0;

error:

    return data;
}

/*----------------------------------------------------------------------------*/

static ov_buffer *adjust_buffer_size_to(ov_buffer *buffer, size_t size) {

    if ((0 != buffer) && (size > buffer->capacity)) {

        buffer = ov_buffer_free(buffer);
    }

    if (0 == buffer) {

        buffer = ov_buffer_create(size);
    }

    return buffer;
}

/*----------------------------------------------------------------------------*/

static ov_buffer impl_next_chunk(ov_format *f, size_t requested_bytes,
                                 void *data) {

    /*
     * Non-optimal implementation: Better would be to
     * buffer result and return only the amount of bytes actually requested
     */

    if (0 == f) {

        ov_log_error("No format to write to");
        goto error;
    }

    codec_data *cdata = as_codec_data(data);

    if (0 == cdata) {

        ov_log_error("Not a %s format", OV_FORMAT_CODEC_TYPE_STRING);
        goto error;
    }

    ov_codec *codec = cdata->codec;

    if (0 == codec) {

        ov_log_error("No codec given");
        goto error;
    }

    size_t factor = resampling_factor(codec, true);
    size_t max_input_octets = MAX_INPUT_OCTETS / factor;

    // no more is requested than can be decoded
    if (requested_bytes > max_input_octets) {
        requested_bytes = max_input_octets;
    }

    ov_buffer in = ov_format_payload_read_chunk_nocopy(f, requested_bytes);

    if (0 == in.start) {

        ov_log_error("Could not read from format");
        goto error;
    }

    if (in.length > max_input_octets) {
        ov_log_error("Chunk too large to decode");
        goto error;
    }

    /* Room for the largest frame, whatever the size of the input: the
     * output is sized for what the codec makes of it, not for the input (20
     * times the requested octets, the input, or both). And, independent of
     * the request, the allocation is no larger than the input requires.
     * A resampled codec decodes at its own rate first, which is then
     * resampled to OV_DEFAULT_SAMPLERATE in the same buffer. */

    size_t out_octets = in.length * MAX_DECODED_PER_INPUT_OCTET;

    if (out_octets < MAX_DECODED_FRAME_OCTETS) {
        out_octets = MAX_DECODED_FRAME_OCTETS;
    }

    if (1 < factor) {
        if ((out_octets > (SIZE_MAX - RESAMPLER_SLACK_OCTETS) / factor))
            goto error;
        out_octets = out_octets * factor + RESAMPLER_SLACK_OCTETS;
    }

    if (out_octets > (size_t)INT32_MAX) {
        ov_log_error("Decoded output size exceeds INT32_MAX");
        goto error;
    }

    cdata->out_buffer = adjust_buffer_size_to(cdata->out_buffer, out_octets);

    if ((0 == cdata->out_buffer) || (0 == cdata->out_buffer->start)) {
        ov_log_error("Could not allocate buffer to decode to");
        goto error;
    }

    /* Through ov_codec_decode, not codec->decode: the latter skipped the
     * resampling, and a codec at another rate than OV_DEFAULT_SAMPLERATE
     * handed out samples at its own rate */
    int32_t bytes_out =
        ov_codec_decode(codec, cdata->sequence_number, in.start, in.length,
                        cdata->out_buffer->start, cdata->out_buffer->capacity);

    if (0 > bytes_out) {

        ov_log_error("Could not decode");
        goto error;
    }

    ++cdata->sequence_number;
    cdata->out_buffer->length = (size_t)bytes_out;

    return (ov_buffer){
        .start = cdata->out_buffer->start,
        .length = cdata->out_buffer->length,
    };

error:

    return (ov_buffer){0};
}

/*----------------------------------------------------------------------------*/

static ssize_t impl_write_chunk(ov_format *f, ov_buffer const *chunk,
                                void *data) {

    ssize_t retval = -1;
    ov_buffer *out = 0;

    if (0 == f) {

        ov_log_error("No format to write to");
        goto error;
    }

    if (0 == chunk) {

        ov_log_error("No chunk to write given");
        goto error;
    }

    codec_data *cdata = as_codec_data(data);

    if (0 == cdata) {

        ov_log_error("Not a %s format", OV_FORMAT_CODEC_TYPE_STRING);
        goto error;
    }

    ov_codec *codec = cdata->codec;

    if (0 == codec) {

        ov_log_error("No codec given");
        goto error;
    }

    if (0 == chunk->start) {
        ov_log_error("No chunk to write given");
        goto error;
    }

    if (0 == chunk->length) {
        return 0;
    }

    /* A resampled codec encodes what the input became at its own rate */
    size_t factor = resampling_factor(codec, false);

    if (chunk->length > (SIZE_MAX - RESAMPLER_SLACK_OCTETS) / factor) {
        ov_log_error("Chunk too large to encode");
        goto error;
    }

    out = ov_buffer_create(chunk->length * factor + RESAMPLER_SLACK_OCTETS);

    if ((0 == out) || (0 == out->start)) {
        ov_log_error("Could not allocate buffer to encode to");
        goto error;
    }

    /* Through ov_codec_encode, not codec->encode, which skips the
     * resampling: PCM at OV_DEFAULT_SAMPLERATE would be taken as if it had
     * the rate of the codec */
    ssize_t bytes_written = ov_codec_encode(codec, chunk->start, chunk->length,
                                            out->start, out->capacity);

    if (0 > bytes_written) {

        ov_log_error("Could not encode");
        goto error;
    }

    if (0 == bytes_written) {
        // The resampler kept the input, too short for a sample of the codec
        retval = (ssize_t)chunk->length;
        goto error;
    }

    out->length = (size_t)bytes_written;

    /* The octets of the input are what was written for the caller, not
     * the encoded octets: a caller compares them to the length of what it
     * wrote - else an error for each codec which compresses. Encoded
     * octets which do not all go to the lower layer cannot be told in octets
     * of the input: an error as well. */

    ssize_t written = ov_format_payload_write_chunk(f, out);

    if ((0 > written) || ((size_t)written != out->length)) {

        ov_log_error("Could not write encoded chunk: %zd of %zu octets "
                     "written",
                     written, out->length);
        goto error;
    }

    retval = (ssize_t)chunk->length;

error:

    if (0 != out) {

        out = ov_buffer_free(out);
    }

    OV_ASSERT(0 == out);

    return retval;
}

/*----------------------------------------------------------------------------*/

bool ov_format_codec_install(ov_format_registry *registry) {

    ov_format_handler codec_handler = {

        .next_chunk = impl_next_chunk,
        .write_chunk = impl_write_chunk,
        .create_data = impl_create_data,
        .free_data = impl_free_data,

    };

    return ov_format_registry_register_type(OV_FORMAT_CODEC_TYPE_STRING,
                                            codec_handler, registry);
}

/*----------------------------------------------------------------------------*/
