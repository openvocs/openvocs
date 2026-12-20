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
#include "ov_format_codec.c"

#include <ov_codec/ov_codec_pcm16_signed.h>

#include <ov_test/ov_test.h>

/*----------------------------------------------------------------------------*/

static int test_ov_format_codec_install(void) {

    testrun(ov_format_codec_install(0));

    ov_format_registry *registry = ov_format_registry_create();

    testrun(ov_format_codec_install(registry));

    ov_format_registry_clear(0);

    ov_format_registry_clear(registry);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_impl_next_chunk(void) {

    ov_format_codec_install(0);

    ov_buffer test_in = {

        .start = (uint8_t *)"abcdef",
        .length = 6,

    };

    ov_codec_factory *cf = ov_codec_factory_create_standard();

    ov_codec *pcm16s =
        ov_codec_factory_get_codec(cf, ov_codec_pcm16_signed_id(), 1, 0);
    testrun(0 != pcm16s);

    ov_format *mem_fmt =
        ov_format_from_memory(test_in.start, test_in.length, OV_READ);
    testrun(0 != mem_fmt);

    testrun(0 == ov_format_as(mem_fmt, OV_FORMAT_CODEC_TYPE_STRING, 0, 0));

    ov_format *codec_fmt =
        ov_format_as(mem_fmt, OV_FORMAT_CODEC_TYPE_STRING, pcm16s, 0);

    testrun(0 != codec_fmt);
    mem_fmt = 0;
    pcm16s = 0;

    ov_buffer read_buf =
        ov_format_payload_read_chunk_nocopy(codec_fmt, test_in.length);

    testrun(0 != read_buf.start);
    testrun(test_in.length == read_buf.length);

    testrun(0 == memcmp(read_buf.start, "badcfe", test_in.length));

    codec_fmt = ov_format_close(codec_fmt);
    testrun(0 == codec_fmt);

    cf = ov_codec_factory_free(cf);
    testrun(0 == cf);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_impl_write_chunk(void) {

    ov_format_codec_install(0);

    ov_buffer test_in = {

        .start = (uint8_t *)"abcdef",
        .length = 6,

    };

    ov_codec_factory *cf = ov_codec_factory_create_standard();

    ov_codec *pcm16s =
        ov_codec_factory_get_codec(cf, ov_codec_pcm16_signed_id(), 1, 0);
    testrun(0 != pcm16s);

    ov_format *mem_fmt = ov_format_from_memory(0, 1, OV_WRITE);
    testrun(0 != mem_fmt);

    ov_format *codec_fmt =
        ov_format_as(mem_fmt, OV_FORMAT_CODEC_TYPE_STRING, pcm16s, 0);

    testrun(0 != codec_fmt);
    mem_fmt = 0;
    pcm16s = 0;

    ssize_t bytes_written = ov_format_payload_write_chunk(codec_fmt, &test_in);

    testrun(0 < bytes_written);
    testrun(test_in.length == (size_t)bytes_written);

    ov_buffer mem_buf = ov_format_get_memory(codec_fmt);

    testrun(0 != mem_buf.start);
    testrun(test_in.length == mem_buf.length);

    testrun(0 == memcmp(mem_buf.start, "badcfe", test_in.length));

    codec_fmt = ov_format_close(codec_fmt);
    testrun(0 == codec_fmt);

    cf = ov_codec_factory_free(cf);
    testrun(0 == cf);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A codec which decodes each packet to 120 ms at 48 kHz, mono, like Opus
 * may, and encodes to half of the input */

#define FAKE_FRAME_OCTETS (5760 * 2)

static size_t fake_codecs_freed = 0;

static ov_codec *fake_free(ov_codec *codec) {
    ++fake_codecs_freed;
    free(codec);
    return 0;
}

static int32_t fake_encode(ov_codec *codec, const uint8_t *input, size_t length,
                           uint8_t *output, size_t max_out_length) {

    UNUSED(codec);

    if (max_out_length < length / 2) {
        return -1;
    }

    memcpy(output, input, length / 2);
    return (int32_t)(length / 2);
}

static int32_t fake_decode(ov_codec *codec, uint64_t seq_number,
                           const uint8_t *input, size_t length,
                           uint8_t *output, size_t max_out_length) {

    UNUSED(codec);
    UNUSED(seq_number);
    UNUSED(input);
    UNUSED(length);

    if (max_out_length < FAKE_FRAME_OCTETS) {
        return -1;
    }

    memset(output, 0x55, FAKE_FRAME_OCTETS);
    return FAKE_FRAME_OCTETS;
}

static ov_codec *fake_codec(void) {

    ov_codec *codec = calloc(1, sizeof(ov_codec));

    codec->free = fake_free;
    codec->encode = fake_encode;
    codec->decode = fake_decode;

    return codec;
}

/*----------------------------------------------------------------------------*/

static int check_frame_sizes(void) {

    ov_format_codec_install(0);

    /* A packet of 10 octets which decodes to 120 ms: there is room for
     * it, not just for 20 times 10 octets, the packet is not lost */

    uint8_t packets[30] = {0};

    ov_format *mem = ov_format_from_memory(packets, sizeof(packets), OV_READ);
    ov_format *codec_fmt =
        ov_format_as(mem, OV_FORMAT_CODEC_TYPE_STRING, fake_codec(), 0);
    testrun(0 != codec_fmt);

    ov_buffer decoded = ov_format_payload_read_chunk_nocopy(codec_fmt, 10);
    testrun(FAKE_FRAME_OCTETS == decoded.length);
    testrun(0x55 == decoded.start[FAKE_FRAME_OCTETS - 1]);

    /* A request far larger than what there is: the output is sized for the
     * frame, not for the request, and the frame is read */

    decoded = ov_format_payload_read_chunk_nocopy(codec_fmt, SIZE_MAX);
    testrun(FAKE_FRAME_OCTETS == decoded.length);

    decoded = ov_format_payload_read_chunk_nocopy(codec_fmt, SIZE_MAX);
    testrun(0 == decoded.start);

    codec_fmt = ov_format_close(codec_fmt);
    testrun(1 == fake_codecs_freed);

    /* A codec which compresses: the octets of the input written are
     * returned, not the encoded octets */

    mem = ov_format_from_memory(0, 1, OV_WRITE);
    codec_fmt = ov_format_as(mem, OV_FORMAT_CODEC_TYPE_STRING, fake_codec(), 0);
    testrun(0 != codec_fmt);

    ov_buffer chunk = {.start = (uint8_t *)"abcdefgh", .length = 8};
    testrun(8 == ov_format_payload_write_chunk(codec_fmt, &chunk));

    ov_buffer written = ov_format_get_memory(codec_fmt);
    testrun(4 == written.length);
    testrun(0 == memcmp("abcd", written.start, 4));

    codec_fmt = ov_format_close(codec_fmt);
    testrun(2 == fake_codecs_freed);

    /* Encoded octets which do not fit into the lower layer */

    uint8_t small[2] = {0};
    mem = ov_format_from_memory(small, sizeof(small), OV_WRITE);
    codec_fmt = ov_format_as(mem, OV_FORMAT_CODEC_TYPE_STRING, fake_codec(), 0);
    testrun(0 != codec_fmt);

    testrun(-1 == ov_format_payload_write_chunk(codec_fmt, &chunk));

    codec_fmt = ov_format_close(codec_fmt);
    testrun(3 == fake_codecs_freed);

    /* No format, no codec taken: it remains the caller's */

    ov_codec *codec = fake_codec();
    testrun(0 == ov_format_as(0, OV_FORMAT_CODEC_TYPE_STRING, codec, 0));
    testrun(3 == fake_codecs_freed);
    codec = ov_codec_free(codec);
    testrun(4 == fake_codecs_freed);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static uint32_t fake_16khz(ov_codec const *codec) {
    UNUSED(codec);
    return 16000;
}

static int check_resampling(void) {

    ov_format_codec_install(0);

    /* A codec at 16 kHz: the format resamples, it does not call
     * codec->decode / codec->encode, which skip the resampling - the PCM
     * handed out and written is at OV_DEFAULT_SAMPLERATE */

    ov_codec *codec = fake_codec();
    codec->get_samplerate_hertz = fake_16khz;
    testrun(ov_codec_enable_resampling(codec));
    testrun(0 != codec->resampling);

    uint8_t packets[10] = {0};

    ov_format *mem = ov_format_from_memory(packets, sizeof(packets), OV_READ);
    ov_format *codec_fmt =
        ov_format_as(mem, OV_FORMAT_CODEC_TYPE_STRING, codec, 0);
    testrun(0 != codec_fmt);

    /* 5760 samples at 16 kHz are 17280 at 48 kHz - give or take what the
     * resampler keeps for the next call */
    ov_buffer decoded = ov_format_payload_read_chunk_nocopy(codec_fmt, 10);
    testrun(0 != decoded.start);
    testrun(3 * FAKE_FRAME_OCTETS - 64 <= decoded.length);
    testrun(3 * FAKE_FRAME_OCTETS + 64 >= decoded.length);

    codec_fmt = ov_format_close(codec_fmt);

    /* 20 ms at 48 kHz, 1920 octets, are 640 octets at 16 kHz - halved by
     * the fake codec */

    codec = fake_codec();
    codec->get_samplerate_hertz = fake_16khz;
    testrun(ov_codec_enable_resampling(codec));

    mem = ov_format_from_memory(0, 1, OV_WRITE);
    codec_fmt = ov_format_as(mem, OV_FORMAT_CODEC_TYPE_STRING, codec, 0);
    testrun(0 != codec_fmt);

    uint8_t pcm[1920] = {0};
    ov_buffer chunk = {.start = pcm, .length = sizeof(pcm)};
    testrun(1920 == ov_format_payload_write_chunk(codec_fmt, &chunk));

    ov_buffer written = ov_format_get_memory(codec_fmt);
    testrun(300 <= written.length);
    testrun(330 >= written.length);

    codec_fmt = ov_format_close(codec_fmt);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static uint32_t fake_96khz(ov_codec const *codec) {
    UNUSED(codec);
    return 96000;
}

static uint32_t fake_0hz(ov_codec const *codec) {
    UNUSED(codec);
    return 0;
}

/* What the fake codec is to return, and what it was called with */
static int32_t fake_result = 0;
static uint64_t fake_last_seq = 0;
static size_t fake_calls = 0;

static int32_t fake_encode_result(ov_codec *codec, const uint8_t *input,
                                  size_t length, uint8_t *output,
                                  size_t max_out_length) {

    UNUSED(codec);
    UNUSED(input);
    UNUSED(length);

    ++fake_calls;

    if ((0 < fake_result) && ((size_t)fake_result <= max_out_length)) {
        memset(output, 0x77, (size_t)fake_result);
    }

    return fake_result;
}

static int32_t fake_decode_result(ov_codec *codec, uint64_t seq_number,
                                  const uint8_t *input, size_t length,
                                  uint8_t *output, size_t max_out_length) {

    UNUSED(codec);
    UNUSED(input);
    UNUSED(length);

    ++fake_calls;
    fake_last_seq = seq_number;

    if ((0 < fake_result) && ((size_t)fake_result <= max_out_length)) {
        memset(output, 0x33, (size_t)fake_result);
    }

    return fake_result;
}

/*----------------------------------------------------------------------------*/

static int check_helpers(void) {

    /* resampling_factor: 1 unless the codec is resampled to more octets */

    testrun(1 == resampling_factor(0, true));
    testrun(1 == resampling_factor(0, false));

    ov_codec *codec = fake_codec();
    codec->get_samplerate_hertz = fake_16khz;

    testrun(1 == resampling_factor(codec, true));
    testrun(1 == resampling_factor(codec, false));

    testrun(ov_codec_enable_resampling(codec));

    // 16 kHz -> 48 kHz: 3 times the octets, the other way round fewer
    testrun(3 == resampling_factor(codec, true));
    testrun(1 == resampling_factor(codec, false));

    // 96 kHz: half when decoded, twice when encoded
    codec->get_samplerate_hertz = fake_96khz;
    testrun(1 == resampling_factor(codec, true));
    testrun(2 == resampling_factor(codec, false));

    // A codec which tells no rate is not scaled
    codec->get_samplerate_hertz = fake_0hz;
    testrun(1 == resampling_factor(codec, true));
    testrun(1 == resampling_factor(codec, false));

    const size_t freed_before = fake_codecs_freed;
    codec = ov_codec_free(codec);
    testrun(freed_before + 1 == fake_codecs_freed);

    /* as_codec_data / impl_free_data: only our data */

    uint32_t not_ours = 0x12345678;

    testrun(0 == as_codec_data(0));
    testrun(0 == as_codec_data(&not_ours));
    testrun(0 == impl_free_data(0));
    testrun(&not_ours == impl_free_data(&not_ours));
    testrun(0x12345678 == not_ours);

    testrun(0 == impl_create_data(0, 0));

    codec = fake_codec();
    codec_data *cdata = impl_create_data(0, codec);
    testrun(0 != cdata);
    testrun(cdata == as_codec_data(cdata));
    testrun(codec == cdata->codec);
    testrun(0 == cdata->out_buffer);
    testrun(0 == cdata->sequence_number);

    // The codec and the buffer are freed with the data
    cdata->out_buffer = ov_buffer_create(16);
    testrun(0 == impl_free_data(cdata));
    testrun(freed_before + 2 == fake_codecs_freed);

    /* adjust_buffer_size_to */

    ov_buffer *buffer = adjust_buffer_size_to(0, 100);
    testrun(0 != buffer);
    testrun(100 <= buffer->capacity);

    buffer->start[0] = 0xab;

    // Large enough: kept as it is
    testrun(buffer == adjust_buffer_size_to(buffer, 10));
    testrun(buffer == adjust_buffer_size_to(buffer, buffer->capacity));
    testrun(0xab == buffer->start[0]);

    // Too small: replaced
    const size_t larger = buffer->capacity + 1000;
    buffer = adjust_buffer_size_to(buffer, larger);
    testrun(0 != buffer);
    testrun(larger <= buffer->capacity);

    buffer = ov_buffer_free(buffer);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_next_chunk_guards(void) {

    ov_format_codec_install(0);

    uint8_t packets[40] = {0};

    /* The handler is called as the format does: with the format below
     * the codec and the data of the codec */

    ov_format *lower =
        ov_format_from_memory(packets, sizeof(packets), OV_READ);
    testrun(0 != lower);

    ov_codec *codec = fake_codec();
    codec->decode = fake_decode_result;

    codec_data *cdata = impl_create_data(0, codec);
    testrun(0 != cdata);

    uint32_t not_ours = 0x12345678;

    fake_calls = 0;
    fake_result = 8;

    testrun(0 == impl_next_chunk(0, 10, cdata).start);
    testrun(0 == impl_next_chunk(lower, 10, 0).start);
    testrun(0 == impl_next_chunk(lower, 10, &not_ours).start);

    cdata->codec = 0;
    testrun(0 == impl_next_chunk(lower, 10, cdata).start);
    cdata->codec = codec;

    // Nothing was read, nothing decoded
    testrun(0 == fake_calls);
    testrun(0 == cdata->sequence_number);
    testrun(0 == cdata->out_buffer);

    // Packets are numbered as they are decoded
    ov_buffer decoded = impl_next_chunk(lower, 10, cdata);
    testrun(0 != decoded.start);
    testrun(8 == decoded.length);
    testrun(0x33 == decoded.start[7]);
    testrun(1 == fake_calls);
    testrun(0 == fake_last_seq);
    testrun(1 == cdata->sequence_number);
    testrun(0 != cdata->out_buffer);
    testrun(decoded.start == cdata->out_buffer->start);
    testrun(8 == cdata->out_buffer->length);
    testrun(MAX_DECODED_FRAME_OCTETS <= cdata->out_buffer->capacity);

    decoded = impl_next_chunk(lower, 10, cdata);
    testrun(8 == decoded.length);
    testrun(1 == fake_last_seq);
    testrun(2 == cdata->sequence_number);

    // A packet which cannot be decoded is not counted
    fake_result = -1;
    decoded = impl_next_chunk(lower, 10, cdata);
    testrun(0 == decoded.start);
    testrun(0 == decoded.length);
    testrun(3 == fake_calls);
    testrun(2 == fake_last_seq);
    testrun(2 == cdata->sequence_number);

    // A packet which decodes to nothing (DTX e.g.) is
    fake_result = 0;
    decoded = impl_next_chunk(lower, 10, cdata);
    testrun(0 != decoded.start);
    testrun(0 == decoded.length);
    testrun(3 == cdata->sequence_number);

    // Nothing left to read: the codec is not asked
    fake_result = 8;
    decoded = impl_next_chunk(lower, 10, cdata);
    testrun(0 == decoded.start);
    testrun(4 == fake_calls);
    testrun(3 == cdata->sequence_number);

    testrun(0 == impl_free_data(cdata));

    lower = ov_format_close(lower);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_write_chunk_guards(void) {

    ov_format_codec_install(0);

    /* The format below the codec */
    ov_format *lower = ov_format_from_memory(0, 1, OV_WRITE);
    testrun(0 != lower);

    ov_codec *codec = fake_codec();
    codec->encode = fake_encode_result;

    codec_data *cdata = impl_create_data(0, codec);
    testrun(0 != cdata);

    uint32_t not_ours = 0x12345678;

    ov_buffer chunk = {.start = (uint8_t *)"abcdefgh", .length = 8};
    ov_buffer no_start = {.start = 0, .length = 8};
    ov_buffer empty = {.start = (uint8_t *)"abcdefgh", .length = 0};

    fake_calls = 0;
    fake_result = 3;

    testrun(-1 == impl_write_chunk(0, &chunk, cdata));
    testrun(-1 == impl_write_chunk(lower, 0, cdata));
    testrun(-1 == impl_write_chunk(lower, &chunk, 0));
    testrun(-1 == impl_write_chunk(lower, &chunk, &not_ours));
    testrun(-1 == impl_write_chunk(lower, &no_start, cdata));

    cdata->codec = 0;
    testrun(-1 == impl_write_chunk(lower, &chunk, cdata));
    cdata->codec = codec;

    // Nothing to write is fine - the codec is not bothered
    testrun(0 == impl_write_chunk(lower, &empty, cdata));

    testrun(0 == fake_calls);
    testrun(0 == ov_format_get_memory(lower).length);

    // The codec fails: nothing is written
    fake_result = -1;
    testrun(-1 == impl_write_chunk(lower, &chunk, cdata));
    testrun(1 == fake_calls);
    testrun(0 == ov_format_get_memory(lower).length);

    // The codec keeps the input: all of it is taken, nothing is written yet
    fake_result = 0;
    testrun(8 == impl_write_chunk(lower, &chunk, cdata));
    testrun(2 == fake_calls);
    testrun(0 == ov_format_get_memory(lower).length);

    // 3 encoded octets are written - for the caller it is its 8 octets
    fake_result = 3;
    testrun(8 == impl_write_chunk(lower, &chunk, cdata));
    testrun(3 == fake_calls);

    ov_buffer written = ov_format_get_memory(lower);
    testrun(3 == written.length);
    testrun(0x77 == written.start[0]);
    testrun(0x77 == written.start[2]);

    testrun(0 == impl_free_data(cdata));

    lower = ov_format_close(lower);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_format_codec", test_ov_format_codec_install,
            test_impl_next_chunk, test_impl_write_chunk, check_frame_sizes,
            check_resampling, check_helpers, check_next_chunk_guards,
            check_write_chunk_guards);
