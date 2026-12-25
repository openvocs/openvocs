/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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
#include "ov_format_wav.c"
#include "../include/ov_format_crypt.h"
#include <limits.h>
#include <stdlib.h>
#include <unistd.h>

#include <ov_arch/ov_byteorder.h>
#include <ov_test/ov_test.h>

/*----------------------------------------------------------------------------*/

char const *TEST_WAV_FILE = "resources/wav/test.wav";

/*----------------------------------------------------------------------------*/

static ov_buffer *get_wav(ov_buffer const *payload,
                          ov_format_wav_options *options, uint32_t data_rate,
                          size_t num_chunks_before_fmt,
                          size_t num_chunks_after_fmt) {

    OV_ASSERT(0 != payload);
    UNUSED(options);
    UNUSED(num_chunks_before_fmt);
    UNUSED(num_chunks_after_fmt);

    if (0 == data_rate) {

        /* If not given explicitly, set correct value */
        data_rate = options->samplerate_hz * options->blockAlignmentBytes;
    }

    size_t out_length = MASTER_RIFF_CHUNK_LENGTH + DATA_RIFF_HEADER_LENGTH +
                        FMT_CHUNK_LENGTH + payload->length;

    testrun_log("get_wav: length master: %zu   fmt: %zu   data:%zu   "
                "payload length: %zu,    out length: %zu",
                MASTER_RIFF_CHUNK_LENGTH, FMT_CHUNK_LENGTH,
                DATA_RIFF_HEADER_LENGTH, payload->length, out_length);

    OV_ASSERT(FMT_CHUNK_LENGTH == 8 + 16);

    ov_buffer *out = ov_buffer_create(out_length);
    size_t out_length_remaining = out_length;

    OV_ASSERT(0 != out);

    uint8_t *ptr = out->start;

    memcpy(ptr, "RIFF", 4);
    ptr += 4;
    out_length_remaining -= 4;

    ov_file_write_32(&ptr, &out_length_remaining, OV_H16TOLE(out_length - 8));

    memcpy(ptr, "WAVEfmt ", 8);
    ptr += 8;
    out_length_remaining -= 8;

    ov_file_write_32(&ptr, &out_length_remaining,
                     OV_H32TOLE(FMT_CHUNK_LENGTH - 8));

    ov_file_write_16(&ptr, &out_length_remaining, OV_H16TOLE(options->format));

    ov_file_write_16(&ptr, &out_length_remaining,
                     OV_H16TOLE(options->channels));

    ov_file_write_32(&ptr, &out_length_remaining,
                     OV_H32TOLE(options->samplerate_hz));

    ov_file_write_32(&ptr, &out_length_remaining, OV_H32TOLE(data_rate));

    ov_file_write_16(&ptr, &out_length_remaining,
                     OV_H16TOLE(options->blockAlignmentBytes));

    ov_file_write_16(&ptr, &out_length_remaining,
                     OV_H16TOLE(options->bitsPerSample));

    memcpy(ptr, "data", 4);

    ptr += 4;
    out_length_remaining -= 4;

    ov_file_write_32(&ptr, &out_length_remaining, OV_H32TOLE(payload->length));

    memcpy(ptr, payload->start, payload->length);

    OV_ASSERT((ptr - out->start) + payload->length == out_length);

    out->length = out_length;

    return out;
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_wav_install(void) {

    ov_buffer ref_payload = {
        .start = (uint8_t *)"abcde",
        .length = 6,
    };

    ov_format_wav_options options = {
        .format = OV_FORMAT_WAV_PCM,
        .channels = 1,
        .samplerate_hz = 44100,
        .blockAlignmentBytes = 1,
        .bitsPerSample = 8,
    };

    ov_buffer *frame = get_wav(&ref_payload, &options, 0, 0, 0);

    testrun(0 != frame);
    testrun(0 != frame->start);
    testrun(0 != frame->length);

    ov_format *fmt =
        ov_format_from_memory(frame->start, frame->length, OV_READ);
    testrun(0 != fmt);

    ov_format *wav_fmt = ov_format_as(fmt, "wav", 0, 0);
    testrun(0 == wav_fmt);

    ov_format_wav_install(0);

    wav_fmt = ov_format_as(fmt, "wav", 0, 0);
    testrun(0 != wav_fmt);

    fmt = 0;

    wav_fmt = ov_format_close(wav_fmt);
    testrun(0 == wav_fmt);

    frame = ov_buffer_free(frame);
    testrun(0 == frame);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_impl_next_chunk(void) {

    ov_buffer ref_payload = {
        .start = (uint8_t *)"abcde",
        .length = 6,
    };

    ov_format_wav_options options = {
        .format = OV_FORMAT_WAV_PCM,
        .channels = 1,
        .samplerate_hz = 44100,
        .blockAlignmentBytes = 2,
        .bitsPerSample = 16,

    };

    ov_buffer *frame = get_wav(&ref_payload, &options, 0, 0, 0);

    ov_format *mem_fmt =
        ov_format_from_memory(frame->start, frame->length, OV_READ);

    testrun(0 != mem_fmt);

    testrun(0 == ov_format_as(mem_fmt, "wav", 0, 0));

    testrun(ov_format_wav_install(0));

    ov_format *wav_fmt = ov_format_as(mem_fmt, "wav", 0, 0);
    testrun(0 != wav_fmt);

    mem_fmt = 0;

    /*************************************************************************
                                Test simple WAV
     ************************************************************************/

    ov_buffer buf = ov_format_payload_read_chunk_nocopy(wav_fmt, frame->length);

    testrun(buf.length == ref_payload.length);
    testrun(0 == memcmp(buf.start, ref_payload.start, buf.length));

    wav_fmt = ov_format_close(wav_fmt);

    testrun(0 == wav_fmt);

    frame = ov_buffer_free(frame);
    testrun(0 == frame);

    /*************************************************************************
                          Test with consecutive reads
     ************************************************************************/

    frame = get_wav(&ref_payload, &options, 0, 0, 0);

    mem_fmt = ov_format_from_memory(frame->start, frame->length, OV_READ);

    testrun(0 != mem_fmt);

    wav_fmt = ov_format_as(mem_fmt, "wav", 0, 0);
    testrun(0 != wav_fmt);

    mem_fmt = 0;

    uint8_t *ref_payload_ptr = ref_payload.start;

    size_t nread = 0;

    while (ov_format_has_more_data(wav_fmt)) {

        buf = ov_format_payload_read_chunk_nocopy(wav_fmt, 2);

        testrun(0 != buf.start);
        testrun(0 != buf.length);

        testrun(0 == memcmp(ref_payload_ptr, buf.start, buf.length));
        ref_payload_ptr += buf.length;
        nread += buf.length;
    }

    testrun(nread == ref_payload.length);

    wav_fmt = ov_format_close(wav_fmt);

    testrun(0 == wav_fmt);

    frame = ov_buffer_free(frame);
    testrun(0 == frame);

    /*************************************************************************
                              Inconsistent options
     ************************************************************************/

    frame = get_wav(&ref_payload, &options, 1020, 0, 0);

    mem_fmt = ov_format_from_memory(frame->start, frame->length, OV_READ);

    testrun(0 != mem_fmt);

    testrun(0 == ov_format_as(mem_fmt, "wav", 0, 0));

    mem_fmt = ov_format_close(mem_fmt);
    testrun(0 == mem_fmt);

    frame = ov_buffer_free(frame);
    testrun(0 == frame);

    options.blockAlignmentBytes = 1;

    frame = get_wav(&ref_payload, &options, 0, 0, 0);

    mem_fmt = ov_format_from_memory(frame->start, frame->length, OV_READ);

    testrun(0 != mem_fmt);

    testrun(0 == ov_format_as(mem_fmt, "wav", 0, 0));

    mem_fmt = ov_format_close(mem_fmt);
    testrun(0 == mem_fmt);

    frame = ov_buffer_free(frame);
    testrun(0 == frame);

    /*************************************************************************
                          Test with real-life wav file
     ************************************************************************/

    char *wav_file = ov_test_get_resource_path(TEST_WAV_FILE);
    testrun(0 != wav_file);

    testrun_log("Trying to read %s", wav_file);

    ov_format *bare = ov_format_open(wav_file, OV_READ);
    testrun(0 != bare);

    wav_fmt = ov_format_as(bare, "wav", 0, 0);
    testrun(0 != wav_fmt);

    testrun(ov_format_wav_get_header(wav_fmt, &options));

    size_t read_bytes = 0;

    while (ov_format_has_more_data(wav_fmt)) {

        ov_buffer buf = ov_format_payload_read_chunk_nocopy(wav_fmt, 512);
        read_bytes += buf.length;
    }

    testrun_log("From %s got %zu bytes payload", wav_file, read_bytes);

    free(wav_file);
    wav_file = 0;

    testrun(768000 == read_bytes);

    wav_fmt = ov_format_close(wav_fmt);
    testrun(0 == wav_fmt);
    bare = 0;

    testrun_log("Bits per sample: %u  Block alignment: %u  Channels: %u"
                "Format: %u   Samplerate (Hz): %u",
                options.bitsPerSample, options.blockAlignmentBytes,
                options.channels, options.format, options.samplerate_hz);

    /*************************************************************************
                                    Cleanup
     ************************************************************************/

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_impl_write_chunk(void) {
    ov_format *mem_fmt = ov_format_from_memory(0, 1, OV_WRITE);
    testrun(0 != mem_fmt);

    ov_format_wav_install(0);

    /* Check with default options */

    ov_format *wav = ov_format_as(mem_fmt, "wav", 0, 0);
    testrun(0 != wav);

    mem_fmt = 0;

    wav = ov_format_close(wav);
    testrun(0 == wav);

    /* Check with custom options */
    mem_fmt = ov_format_from_memory(0, 1, OV_WRITE);
    testrun(0 != mem_fmt);

    ov_format_wav_install(0);

    // 12 bits per sample are not written: a reader refuses them
    ov_format_wav_options opts = {
        .format = OV_FORMAT_WAV_PCM,
        .channels = 1,
        .samplerate_hz = 44100,
        .blockAlignmentBytes = 2,
        .bitsPerSample = 12,

    };

    testrun(0 == ov_format_as(mem_fmt, "wav", &opts, 0));

    opts.bitsPerSample = 16;

    wav = ov_format_as(mem_fmt, "wav", &opts, 0);
    testrun(0 != wav);

    mem_fmt = 0;

    testrun(0 > ov_format_payload_write_chunk(wav, 0));

    ov_buffer chunk = {
        .start = (uint8_t *)"abcde",
        .length = 6,
    };

    ssize_t bytes_written = ov_format_payload_write_chunk(wav, &chunk);
    testrun(0 <= bytes_written);
    testrun(chunk.length == (size_t)bytes_written);

    /* Wave now contains 'abcde\0' */

    chunk.start = (uint8_t *)"   ";
    chunk.length = 4;

    bytes_written = ov_format_payload_write_chunk(wav, &chunk);
    testrun(0 <= bytes_written);
    testrun(chunk.length == (size_t)bytes_written);

    /* Wave now contains 'abcdef\0   \0' */

    chunk.start = (uint8_t *)"fghi";
    chunk.length = 4;

    bytes_written = ov_format_payload_overwrite(wav, 5, &chunk);
    testrun(0 <= bytes_written);
    testrun(chunk.length == (size_t)bytes_written);

    /* We overwrote
     * 'abcdef\0   \0'
     *        ^   ^
     *        -----
     *        f ghi
     * yielding
     *
     * 'abcdefghi\0'
     */

    ov_buffer ref_payload = {
        .start = (uint8_t *)"abcdefghi",
        .length = 10,

    };

    /* Closing the wav now would free its memory, and we still want that ! */

    ov_buffer result_mem = ov_format_get_memory(wav);
    testrun(0 != result_mem.start);
    testrun(0 != result_mem.length);

    mem_fmt =
        ov_format_from_memory(result_mem.start, result_mem.length, OV_READ);
    testrun(0 != mem_fmt);

    ov_format *check_wav = ov_format_as(mem_fmt, "wav", 0, 0);
    testrun(0 != check_wav);

    ov_format_wav_options real_opts = {0};

    testrun(ov_format_wav_get_header(check_wav, &real_opts));

    testrun(opts.format == real_opts.format);
    testrun(opts.channels == real_opts.channels);
    testrun(opts.samplerate_hz == real_opts.samplerate_hz);
    testrun(opts.blockAlignmentBytes == real_opts.blockAlignmentBytes);
    testrun(opts.bitsPerSample == real_opts.bitsPerSample);

    ov_buffer payload = ov_format_payload_read_chunk_nocopy(check_wav, 150);

    testrun(payload.length == ref_payload.length);
    testrun(0 == memcmp(payload.start, ref_payload.start, ref_payload.length));

    check_wav = ov_format_close(check_wav);
    testrun(0 == check_wav);

    wav = ov_format_close(wav);
    testrun(0 == wav);

    testrun(0 == ov_format_registry_clear(0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_wav_get_header(void) {

    ov_format_wav_options options = {0};

    testrun(!ov_format_wav_get_header(0, &options));

    ov_buffer ref_payload = {
        .start = (uint8_t *)"abcde",
        .length = 6,
    };

    ov_format_wav_options ref_options = {
        .format = OV_FORMAT_WAV_PCM,
        .channels = 1,
        .samplerate_hz = 44100,
        .blockAlignmentBytes = 2,
        .bitsPerSample = 16,

    };

    ov_buffer *frame = get_wav(&ref_payload, &ref_options, 0, 0, 0);

    ov_format *mem_fmt =
        ov_format_from_memory(frame->start, frame->length, OV_READ);

    testrun(0 != mem_fmt);

    testrun(ov_format_wav_install(0));

    ov_format *wav_fmt = ov_format_as(mem_fmt, "wav", 0, 0);
    testrun(0 != wav_fmt);

    mem_fmt = 0;

    testrun(ov_format_wav_get_header(wav_fmt, &options));

    wav_fmt = ov_format_close(wav_fmt);
    testrun(0 == wav_fmt);

    testrun(ref_options.bitsPerSample == options.bitsPerSample);
    testrun(ref_options.blockAlignmentBytes == options.blockAlignmentBytes);
    testrun(ref_options.channels == options.channels);
    testrun(ref_options.format == options.format);
    testrun(ref_options.samplerate_hz == options.samplerate_hz);

    frame = ov_buffer_free(frame);
    testrun(0 == frame);

    /*************************************************************************
                          Test with real-life wav file
     ************************************************************************/

    char *wav_file = ov_test_get_resource_path(TEST_WAV_FILE);
    testrun(0 != wav_file);

    testrun_log("Trying to read %s", wav_file);

    ov_format *bare = ov_format_open(wav_file, OV_READ);
    testrun(0 != bare);

    free(wav_file);
    wav_file = 0;

    wav_fmt = ov_format_as(bare, "wav", 0, 0);
    testrun(0 != wav_fmt);

    testrun(ov_format_wav_get_header(wav_fmt, &options));

    wav_fmt = ov_format_close(wav_fmt);
    testrun(0 == wav_fmt);
    bare = 0;

    testrun_log("Bits per sample: %u  Block alignment: %u  Channels: %u"
                "Format: %u   Samplerate (Hz): %u",
                options.bitsPerSample, options.blockAlignmentBytes,
                options.channels, options.format, options.samplerate_hz);

    testrun(16 == options.bitsPerSample);
    testrun(2 == options.blockAlignmentBytes);
    testrun(1 == options.channels);
    testrun(1 == options.format);
    testrun(48000 == options.samplerate_hz);

    /*************************************************************************
                                    CLEANUP
     ************************************************************************/

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_format *wav_of(uint8_t *file, size_t length) {

    ov_format *mem = ov_format_from_memory(file, length, OV_READ);
    ov_format *wav = ov_format_as(mem, "wav", 0, 0);

    // what could not be wrapped still is ours
    if (0 == wav) {
        mem = ov_format_close(mem);
    }

    return wav;
}

/*----------------------------------------------------------------------------*/

static int check_chunks_around_data(void) {

    testrun(ov_format_wav_install(0));

    /* A chunk behind the data chunk. With nothing left of the data chunk,
     * 0 octets must not be requested from the lower layer - "all there is":
     * the chunk is no audio. */

    uint8_t trailing[] = {'R', 'I', 'F', 'F', 48,   0,    0,   0,   'W', 'A',
                          'V', 'E', 'f', 'm', 't',  ' ',  16,  0,   0,   0,
                          1,   0,   1,   0,   0x80, 0x3e, 0,   0,   0,   0x7d,
                          0,   0,   2,   0,   16,   0,    'd', 'a', 't', 'a',
                          4,   0,   0,   0,   1,    2,    3,   4,   'L', 'I',
                          'S', 'T', 4,   0,   0,    0,    'I', 'N', 'F', 'O'};

    ov_format *wav = wav_of(trailing, sizeof(trailing));
    testrun(0 != wav);

    ov_buffer audio = ov_format_payload_read_chunk_nocopy(wav, 4);
    testrun(4 == audio.length);
    testrun(1 == audio.start[0]);

    audio = ov_format_payload_read_chunk_nocopy(wav, 4);
    testrun(0 == audio.start);
    testrun(0 == audio.length);

    wav = ov_format_close(wav);

    // "all there is" is all of the data chunk
    wav = wav_of(trailing, sizeof(trailing));
    testrun(0 != wav);

    audio = ov_format_payload_read_chunk_nocopy(wav, 0);
    testrun(4 == audio.length);

    audio = ov_format_payload_read_chunk_nocopy(wav, 0);
    testrun(0 == audio.start);

    // the magic bytes are checked: not any format is a wave format
    ov_format_wav_options options = {0};
    testrun(ov_format_wav_get_header(wav, &options));
    testrun(16000 == options.samplerate_hz);

    wav = ov_format_close(wav);

    /* A fmt chunk of 18 octets (extension of 0 octets), a chunk of odd
     * length with its pad octet, a chunk without content - all of them
     * before the data chunk. All three are read: the pad octet does not
     * shift what is behind, the empty chunk does not read all there is. */

    uint8_t chunks[] = {
        'R', 'I',  'F', 'F', 76,  0,   0,   0, 'W', 'A', 'V',  'E',  'f', 'm',
        't', ' ',  18,  0,   0,   0,   1,   0, 1,   0,   0x80, 0x3e, 0,   0,
        0,   0x7d, 0,   0,   2,   0,   16,  0, 0,   0,   'o',  'd',  'd', ' ',
        3,   0,    0,   0,   'x', 'y', 'z', 0, 'n', 'o', 'n',  'e',  0,   0,
        0,   0,    'd', 'a', 't', 'a', 4,   0, 0,   0,   9,    8,    7,   6};

    wav = wav_of(chunks, sizeof(chunks));
    testrun(0 != wav);

    audio = ov_format_payload_read_chunk_nocopy(wav, 0);
    testrun(4 == audio.length);
    testrun(9 == audio.start[0]);
    testrun(6 == audio.start[3]);

    wav = ov_format_close(wav);

    // the file ends within a chunk which is skipped
    wav = wav_of(chunks, 48);
    testrun(0 == wav);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_fmt_numbers(void) {

    testrun(ov_format_wav_install(0));

    /* Found by fuzz_wav: channels * bits per sample is not calculated as
     * int. 0xffff * 0xffff overflows an int, it would be negative and a
     * block alignment of 0 "large enough". */

    uint8_t file[] = {'R',  'I',  'F', 'F', 40, 0, 0, 0, 'W', 'A', 'V',  'E',
                      'f',  'm',  't', ' ', 16, 0, 0, 0, 1,   0,   0xff, 0xff,
                      0x80, 0x3e, 0,   0,   0,  0, 0, 0, 0,   0,   0xff, 0xff,
                      'd',  'a',  't', 'a', 4,  0, 0, 0, 1,   2,   3,    4};

    testrun(0 == wav_of(file, sizeof(file)));

    // the same with numbers which fit: 2 channels of 16 bit at 16 kHz
    file[22] = 2;
    file[23] = 0;
    file[29] = 0xfa; // 64000 octets per second
    file[32] = 4;
    file[34] = 16;
    file[35] = 0;

    ov_format *wav = wav_of(file, sizeof(file));
    testrun(0 != wav);

    ov_format_wav_options options = {0};
    testrun(ov_format_wav_get_header(wav, &options));
    testrun(2 == options.channels);
    testrun(16000 == options.samplerate_hz);

    wav = ov_format_close(wav);

    // a block which cannot hold a sample of each channel
    file[32] = 3;
    file[28] = 0x80; // 48000 octets per second
    file[29] = 0xbb;

    testrun(0 == wav_of(file, sizeof(file)));

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct {

    uint32_t riff_size; // 0: the size of what is written
    uint16_t format;
    uint16_t channels;
    uint32_t samplerate_hz;
    uint32_t data_rate;
    uint16_t block;
    uint16_t bits;

    // behind the 16 octets of the fmt chunk
    uint8_t const *extension;
    size_t extension_length;

    uint32_t data_size;
    uint8_t const *data;
    size_t data_length;

} wav_description;

static void put_16(uint8_t **out, uint16_t value) {
    (*out)[0] = value & 0xff;
    (*out)[1] = value >> 8;
    *out += 2;
}

static void put_32(uint8_t **out, uint32_t value) {
    put_16(out, value & 0xffff);
    put_16(out, value >> 16);
}

/* A WAV file into out, returns its length */
static size_t wav_file(uint8_t *out, wav_description d) {

    uint8_t *ptr = out;

    memcpy(ptr, "RIFF", 4);
    ptr += 4;

    size_t length = 4 + 8 + 16 + d.extension_length + 8 + d.data_length;
    put_32(&ptr, (0 == d.riff_size) ? (uint32_t)length : d.riff_size);

    memcpy(ptr, "WAVEfmt ", 8);
    ptr += 8;

    put_32(&ptr, 16 + d.extension_length);
    put_16(&ptr, d.format);
    put_16(&ptr, d.channels);
    put_32(&ptr, d.samplerate_hz);
    put_32(&ptr, d.data_rate);
    put_16(&ptr, d.block);
    put_16(&ptr, d.bits);

    if (0 < d.extension_length) {
        memcpy(ptr, d.extension, d.extension_length);
        ptr += d.extension_length;
    }

    memcpy(ptr, "data", 4);
    ptr += 4;
    put_32(&ptr, d.data_size);

    if (0 < d.data_length) {
        memcpy(ptr, d.data, d.data_length);
        ptr += d.data_length;
    }

    return ptr - out;
}

/*----------------------------------------------------------------------------*/

static bool wav_accepted(wav_description d) {

    uint8_t file[256] = {0};
    size_t length = wav_file(file, d);

    ov_format *wav = wav_of(file, length);
    bool accepted = (0 != wav);
    wav = ov_format_close(wav);

    return accepted;
}

/*----------------------------------------------------------------------------*/

static int check_only_pcm_read(void) {

    testrun(ov_format_wav_install(0));

    uint8_t audio[] = {1, 2, 3, 4};

    wav_description pcm = {
        .format = 1,
        .channels = 1,
        .samplerate_hz = 16000,
        .data_rate = 32000,
        .block = 2,
        .bits = 16,
        .data_size = 4,
        .data = audio,
        .data_length = 4,
    };

    testrun(wav_accepted(pcm));

    /* Fitting numbers are not enough: only PCM can be handled */

    // no channels, a block of 0 octets: data rate 0 * 16000 fits
    wav_description d = pcm;
    d.channels = 0;
    d.block = 0;
    d.data_rate = 0;
    testrun(!wav_accepted(d));

    // all of the fmt chunk 0
    d = pcm;
    d.format = 0;
    d.channels = 0;
    d.samplerate_hz = 0;
    d.data_rate = 0;
    d.block = 0;
    d.bits = 0;
    testrun(!wav_accepted(d));

    // sample rate 0
    d = pcm;
    d.samplerate_hz = 0;
    d.data_rate = 0;
    testrun(!wav_accepted(d));

    // 4 bits per sample, 2 channels in a block of 1 octet
    d = pcm;
    d.channels = 2;
    d.bits = 4;
    d.block = 1;
    d.data_rate = 16000;
    testrun(!wav_accepted(d));

    // a block larger than the samples of the channels
    d = pcm;
    d.block = 4;
    d.data_rate = 64000;
    testrun(!wav_accepted(d));

    // float
    d = pcm;
    d.format = 3;
    d.bits = 32;
    d.block = 4;
    d.data_rate = 64000;
    testrun(!wav_accepted(d));

    // A-law, mu-law
    d = pcm;
    d.format = OV_FORMAT_WAV_G711_ALAW;
    d.bits = 8;
    d.block = 1;
    d.data_rate = 16000;
    testrun(!wav_accepted(d));

    d.format = OV_FORMAT_WAV_G711_MULAW;
    testrun(!wav_accepted(d));

    // the same as PCM is fine
    d.format = OV_FORMAT_WAV_PCM;
    testrun(wav_accepted(d));

    // 24 and 32 bits
    d = pcm;
    d.bits = 24;
    d.block = 3;
    d.data_rate = 48000;
    d.data_size = 3;
    testrun(wav_accepted(d));

    d = pcm;
    d.bits = 32;
    d.block = 4;
    d.data_rate = 64000;
    testrun(wav_accepted(d));

    /* WAVE_FORMAT_EXTENSIBLE: its sub-format decides */

    uint8_t extension[24] = {22, 0, 16, 0, 4, 0, 0, 0, 0x01, 0x00, 0x00, 0x00,
                             0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xaa,
                             0x00, 0x38, 0x9b, 0x71};

    d = pcm;
    d.format = 0xfffe;
    d.extension = extension;
    d.extension_length = sizeof(extension);
    testrun(wav_accepted(d));

    uint8_t file[256] = {0};
    size_t length = wav_file(file, d);

    ov_format *wav = wav_of(file, length);
    testrun(0 != wav);

    ov_format_wav_options options = {0};
    testrun(ov_format_wav_get_header(wav, &options));
    testrun(OV_FORMAT_WAV_PCM == options.format);
    testrun(1 == options.channels);
    testrun(16 == options.bitsPerSample);

    ov_buffer read = ov_format_payload_read_chunk_nocopy(wav, 0);
    testrun(4 == read.length);
    testrun(0 == memcmp(read.start, audio, 4));

    wav = ov_format_close(wav);

    // sub-format float
    extension[8] = 0x03;
    testrun(!wav_accepted(d));
    extension[8] = 0x01;

    // without its extension
    d.extension_length = 2;
    testrun(!wav_accepted(d));

    // a cbSize too small for the sub-format
    d.extension_length = sizeof(extension);
    extension[0] = 0;
    testrun(!wav_accepted(d));

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_riff_size_and_frames(void) {

    testrun(ov_format_wav_install(0));

    uint8_t audio[] = {1, 2, 3, 4, 5, 6, 7, 8};

    wav_description pcm = {
        .format = 1,
        .channels = 1,
        .samplerate_hz = 16000,
        .data_rate = 32000,
        .block = 2,
        .bits = 16,
        .data_size = 4,
        .data = audio,
        .data_length = 4,
    };

    testrun(wav_accepted(pcm));

    /* A RIFF size below 4: refused, 4 subtracted in 32 bits would be some
     * 4 billion */

    wav_description d = pcm;
    d.riff_size = 2;
    testrun(!wav_accepted(d));

    // a RIFF size which does not cover the data
    d.riff_size = 4 + 8 + 16 + 8 + 3;
    testrun(!wav_accepted(d));

    // as large as the data
    d.riff_size = 4 + 8 + 16 + 8 + 4;
    testrun(wav_accepted(d));

    // larger than the file: the file was cut
    d.riff_size = 0x7fffffff;
    testrun(wav_accepted(d));

    // sizes which are not known: the audio ends with the file
    d.riff_size = UINT32_MAX;
    d.data_size = UINT32_MAX;
    uint8_t piped[256] = {0};
    ov_format *pipe_wav = wav_of(piped, wav_file(piped, d));
    testrun(0 != pipe_wav);
    ov_buffer all = ov_format_payload_read_chunk_nocopy(pipe_wav, 0);
    testrun(4 == all.length);
    testrun(0 == ov_format_payload_read_chunk_nocopy(pipe_wav, 0).start);
    pipe_wav = ov_format_close(pipe_wav);

    /* A data chunk which is no multiple of the block size: only whole
     * frames */

    d = pcm;
    d.data_size = 5;
    d.data_length = 5;

    uint8_t file[256] = {0};
    size_t length = wav_file(file, d);

    ov_format *wav = wav_of(file, length);
    testrun(0 != wav);

    ov_buffer read = ov_format_payload_read_chunk_nocopy(wav, 0);
    testrun(4 == read.length);

    read = ov_format_payload_read_chunk_nocopy(wav, 0);
    testrun(0 == read.start);

    wav = ov_format_close(wav);

    // the same in small reads
    wav = wav_of(file, length);
    testrun(0 != wav);

    size_t total = 0;

    for (size_t i = 0; i < 10; ++i) {

        read = ov_format_payload_read_chunk_nocopy(wav, 3);
        total += read.length;
    }

    testrun(4 == total);
    wav = ov_format_close(wav);

    /* A file which ends within the data chunk: the partial frame at its
     * end is dropped */

    d = pcm;
    d.data_size = 8;
    d.data_length = 7;
    d.riff_size = 4 + 8 + 16 + 8 + 8;
    length = wav_file(file, d);

    wav = wav_of(file, length);
    testrun(0 != wav);

    read = ov_format_payload_read_chunk_nocopy(wav, 0);
    testrun(6 == read.length);
    testrun(!ov_format_wav_has_more_data(wav));

    read = ov_format_payload_read_chunk_nocopy(wav, 0);
    testrun(0 == read.start);

    wav = ov_format_close(wav);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_has_more_data(void) {

    testrun(ov_format_wav_install(0));

    /* A LIST chunk behind the data chunk: ov_format_has_more_data() asks
     * the lower layer, which still has it. ov_wav_to_pcm must not loop on
     * that, nor assert the read is not empty. */

    uint8_t trailing[] = {'R', 'I', 'F', 'F', 48,   0,    0,   0,   'W', 'A',
                          'V', 'E', 'f', 'm', 't',  ' ',  16,  0,   0,   0,
                          1,   0,   1,   0,   0x80, 0x3e, 0,   0,   0,   0x7d,
                          0,   0,   2,   0,   16,   0,    'd', 'a', 't', 'a',
                          4,   0,   0,   0,   1,    2,    3,   4,   'L', 'I',
                          'S', 'T', 4,   0,   0,    0,    'I', 'N', 'F', 'O'};

    ov_format *wav = wav_of(trailing, sizeof(trailing));
    testrun(0 != wav);

    testrun(!ov_format_wav_has_more_data(0));
    testrun(ov_format_wav_has_more_data(wav));

    ov_buffer audio = ov_format_payload_read_chunk_nocopy(wav, 2);
    testrun(2 == audio.length);
    testrun(ov_format_wav_has_more_data(wav));

    audio = ov_format_payload_read_chunk_nocopy(wav, 0);
    testrun(2 == audio.length);

    testrun(!ov_format_wav_has_more_data(wav));

    /* The generic call as well, on the wave format and on a format stacked
     * on it: it asked the lower layer, which still has the LIST chunk */

    testrun(!ov_format_has_more_data(wav));
    testrun(ov_format_has_more_data(ov_format_get(wav, "mem")));

    ov_format_handler pass_through = {0};
    ov_format *top = ov_format_wrap(wav, "top", &pass_through, 0);
    testrun(0 != top);

    testrun(!ov_format_has_more_data(top));
    testrun(!ov_format_wav_has_more_data(top));

    wav = 0;
    top = ov_format_close(top);

    /* And true while there is audio */

    wav = wav_of(trailing, sizeof(trailing));
    testrun(0 != wav);
    testrun(ov_format_has_more_data(wav));
    testrun(2 == ov_format_payload_read_chunk_nocopy(wav, 2).length);
    testrun(ov_format_has_more_data(wav));

    wav = ov_format_close(wav);

    // not a wave format
    ov_format *mem = ov_format_from_memory(trailing, sizeof(trailing), OV_READ);
    testrun(!ov_format_wav_has_more_data(mem));
    mem = ov_format_close(mem);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static uint32_t size_at(uint8_t const *file, size_t offset) {

    return (uint32_t)file[offset] | ((uint32_t)file[offset + 1] << 8) |
           ((uint32_t)file[offset + 2] << 16) |
           ((uint32_t)file[offset + 3] << 24);
}

/*----------------------------------------------------------------------------*/

static int check_sizes_while_writing(void) {

    testrun(ov_format_wav_install(0));

    /* The sizes are right before the format is closed: a recorder which
     * crashed must not leave a file which claims 1.48 GB of audio. */

    uint8_t file[128] = {0};

    ov_format_wav_options options = {
        .format = OV_FORMAT_WAV_PCM,
        .channels = 1,
        .samplerate_hz = 8000,
        .bitsPerSample = 8,
        .blockAlignmentBytes = 0, // calculated
    };

    ov_format *mem = ov_format_from_memory(file, sizeof(file), OV_WRITE);
    ov_format *wav = ov_format_as(mem, "wav", &options, 0);
    testrun(0 != wav);

    // nothing written yet: a valid file without audio
    testrun(36 == size_at(file, 4));
    testrun(0 == size_at(file, 40));

    ov_buffer chunk = {.start = (uint8_t *)"abcd", .length = 4};
    testrun(4 == ov_format_payload_write_chunk(wav, &chunk));

    testrun(36 + 4 == size_at(file, 4));
    testrun(4 == size_at(file, 40));

    chunk.length = 3;
    testrun(3 == ov_format_payload_write_chunk(wav, &chunk));

    // odd: the pad octet follows when the format is readied
    testrun(36 + 7 == size_at(file, 4));
    testrun(7 == size_at(file, 40));

    // the file as it is now, as if the recorder crashed
    ov_format *check = wav_of(file, 44 + 7);
    testrun(0 != check);

    ov_buffer read = ov_format_payload_read_chunk_nocopy(check, 0);
    testrun(7 == read.length);
    testrun(0 == memcmp(read.start, "abcdabc", 7));
    check = ov_format_close(check);

    /* The options the format writes are stored, not 0. */

    ov_format_wav_options written = {0};
    testrun(ov_format_wav_get_header(wav, &written));
    testrun(OV_FORMAT_WAV_PCM == written.format);
    testrun(1 == written.channels);
    testrun(8000 == written.samplerate_hz);
    testrun(1 == written.blockAlignmentBytes);
    testrun(8 == written.bitsPerSample);

    /* Readied: the pad octet is written, the RIFF size counts it */

    ov_buffer memory = ov_format_get_memory(wav);
    testrun(file == memory.start);
    testrun(0 == file[44 + 7]);
    testrun(36 + 8 == size_at(file, 4));
    testrun(7 == size_at(file, 40));

    // readied twice: one pad octet
    memory = ov_format_get_memory(wav);
    testrun(36 + 8 == size_at(file, 4));

    // audio behind: it continues in the pad octet
    chunk.start = (uint8_t *)"xyz";
    chunk.length = 3;
    testrun(3 == ov_format_payload_write_chunk(wav, &chunk));
    testrun(36 + 10 == size_at(file, 4));
    testrun(10 == size_at(file, 40));
    testrun(0 == memcmp(file + 44, "abcdabcxyz", 10));

    wav = ov_format_close(wav);

    testrun(36 + 10 == size_at(file, 4));
    testrun(10 == size_at(file, 40));

    /* Audio continued in the pad octet, the rest not written (the memory
     * is full): the octet written is told, not -1 */

    uint8_t tight[44 + 4] = {0};

    mem = ov_format_from_memory(tight, sizeof(tight), OV_WRITE);
    wav = ov_format_as(mem, "wav", &options, 0);
    testrun(0 != wav);

    chunk.start = (uint8_t *)"abc";
    chunk.length = 3;
    testrun(3 == ov_format_payload_write_chunk(wav, &chunk));
    memory = ov_format_get_memory(wav);
    testrun(tight == memory.start);
    testrun(36 + 4 == size_at(tight, 4));

    chunk.start = (uint8_t *)"xyz";
    testrun(1 == ov_format_payload_write_chunk(wav, &chunk));
    testrun(4 == size_at(tight, 40));
    testrun(0 == memcmp(tight + 44, "abcx", 4));

    // nothing at all written: an error
    testrun(-1 == ov_format_payload_write_chunk(wav, &chunk));
    testrun(4 == size_at(tight, 40));

    wav = ov_format_close(wav);

    /* The sizes are 32 bits: more audio is refused, not written with sizes
     * of what is left of the number. The file stays valid. */

    memset(file, 0, sizeof(file));

    mem = ov_format_from_memory(file, sizeof(file), OV_WRITE);
    wav = ov_format_as(mem, "wav", &options, 0);
    testrun(0 != wav);

    chunk.length = 2;
    testrun(2 == ov_format_payload_write_chunk(wav, &chunk));

    wave_data *wdata = as_wave_data(ov_format_get_custom_data(wav));
    testrun(0 != wdata);

    // as if some 4 GiB were written
    wdata->payload.bytes_written = MAX_PAYLOAD_OCTETS - 1;

    testrun(-1 == ov_format_payload_write_chunk(wav, &chunk));

    // the headers are untouched
    testrun(36 + 2 == size_at(file, 4));
    testrun(2 == size_at(file, 40));

    wdata->payload.bytes_written = 2;
    wav = ov_format_close(wav);

    /* Beyond what ov_format_open reads: not on a file, nothing to warn
     * about (the octets of the WAV are not the ones of a file) */

    memset(file, 0, sizeof(file));

    mem = ov_format_from_memory(file, sizeof(file), OV_WRITE);
    wav = ov_format_as(mem, "wav", &options, 0);
    testrun(0 != wav);

    wdata = as_wave_data(ov_format_get_custom_data(wav));
    testrun(0 != wdata);
    testrun(!wdata->payload.on_file);

    wdata->payload.bytes_written =
        OV_FORMAT_FILE_READ_MAX_OCTETS - wdata->payload.offset + 2;
    testrun(2 == ov_format_payload_write_chunk(wav, &chunk));
    testrun(!wdata->payload.reader_limit_warned);

    wdata->payload.bytes_written = 8;
    wav = ov_format_close(wav);

    /* On a file: warned once, written still */

    char root[PATH_MAX] = {0};
    snprintf(root, sizeof(root), "/tmp/ov_format_wav_test_XXXXXX");
    testrun(0 != mkdtemp(root));
    char path[PATH_MAX + 20] = {0};
    snprintf(path, sizeof(path), "%s/limit.wav", root);

    ov_format *on_file = ov_format_open(path, OV_WRITE);
    testrun(0 != on_file);
    wav = ov_format_as(on_file, "wav", &options, 0);
    testrun(0 != wav);

    wdata = as_wave_data(ov_format_get_custom_data(wav));
    testrun(0 != wdata);
    testrun(wdata->payload.on_file);

    testrun(2 == ov_format_payload_write_chunk(wav, &chunk));
    testrun(!wdata->payload.reader_limit_warned);

    // as if almost 512 MiB were written
    wdata->payload.bytes_written =
        OV_FORMAT_FILE_READ_MAX_OCTETS - wdata->payload.offset - 2;
    testrun(2 == ov_format_payload_write_chunk(wav, &chunk));
    testrun(!wdata->payload.reader_limit_warned);

    testrun(2 == ov_format_payload_write_chunk(wav, &chunk));
    testrun(wdata->payload.reader_limit_warned);
    testrun(2 == ov_format_payload_write_chunk(wav, &chunk));
    testrun(wdata->payload.reader_limit_warned);

    wdata->payload.bytes_written = 8;
    wav = ov_format_close(wav);
    testrun(0 == unlink(path));
    testrun(0 == rmdir(root));

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A lower layer which cannot overwrite the sizes: refused at once (each
 * write was reported as failed, with the audio written, and the headers
 * said size 0) */
static int check_lower_layer_without_overwrite(void) {

    testrun(ov_format_wav_install(0));

    char root[PATH_MAX] = {0};
    snprintf(root, sizeof(root), "/tmp/ov_format_wav_test_XXXXXX");
    testrun(0 != mkdtemp(root));
    char path[PATH_MAX + 20] = {0};
    snprintf(path, sizeof(path), "%s/crypt.wav", root);

    ov_format *file = ov_format_open(path, OV_WRITE);
    testrun(0 != file);
    ov_format *enc = ov_format_crypt_writer(file, "some key");
    testrun(0 != enc);

    testrun(0 == ov_format_as(enc, "wav", 0, 0));

    enc = ov_format_close(enc);
    testrun(0 == enc);

    /* Refused before anything was written: no WAV header in the encrypted
     * file */
    ov_format_crypt_reader *reader =
        ov_format_crypt_reader_open_strict(path, "some key", true, false);
    testrun(0 != reader);
    testrun(ov_format_crypt_reader_is_complete(reader));
    testrun(0 == ov_format_crypt_reader_size(reader));
    reader = ov_format_crypt_reader_free(reader);

    testrun(0 == unlink(path));
    testrun(0 == rmdir(root));

    // on memory and on a file it is there
    uint8_t memory[100] = {0};
    ov_format *mem = ov_format_from_memory(memory, sizeof(memory), OV_WRITE);
    ov_format *wav = ov_format_as(mem, "wav", 0, 0);
    testrun(0 != wav);
    wav = ov_format_close(wav);

    ov_format_registry_clear(0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_only_pcm_written(void) {

    testrun(ov_format_wav_install(0));

    ov_format_wav_options valid = {
        .format = OV_FORMAT_WAV_PCM,
        .channels = 2,
        .samplerate_hz = 48000,
        .blockAlignmentBytes = 4,
        .bitsPerSample = 16,
    };

    ov_format_wav_options options[] = {
        valid, valid, valid, valid, valid, valid, valid, valid,
    };

    // a block size which does not fit: our reader refused what was written
    options[1].blockAlignmentBytes = 3;
    // float, A-law: their fmt chunk lacks what these formats need
    options[2].format = 3;
    options[3].format = OV_FORMAT_WAV_G711_ALAW;
    // no channels
    options[4].channels = 0;
    // sample rate * block size wrapped in 32 bits
    options[5].samplerate_hz = 0x80000000;
    // 12 bits
    options[6].bitsPerSample = 12;
    options[6].blockAlignmentBytes = 3;
    // sample rate 0
    options[7].samplerate_hz = 0;

    for (size_t i = 0; i < sizeof(options) / sizeof(options[0]); ++i) {

        uint8_t file[64] = {0};

        ov_format *mem = ov_format_from_memory(file, sizeof(file), OV_WRITE);
        ov_format *wav = ov_format_as(mem, "wav", &options[i], 0);

        testrun((0 == i) == (0 != wav));

        if (0 == wav) {

            // nothing written
            testrun(0 == file[0]);
            mem = ov_format_close(mem);

        } else {

            wav = ov_format_close(wav);

            // what is written is read
            ov_format *check = wav_of(file, 44);
            testrun(0 != check);
            check = ov_format_close(check);
        }
    }

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool wrote_zeroes(ov_format *lower, size_t octets) {

    uint8_t zeroes[64] = {0};
    ov_buffer buf = {.start = zeroes, .length = octets};

    return (octets <= sizeof(zeroes)) &&
           ((ssize_t)octets == ov_format_payload_write_chunk(lower, &buf));
}

/*----------------------------------------------------------------------------*/

/* The handlers are called as ov_format does: with the format below the WAV
 * and the data of the WAV */
static int check_handler_guards(void) {

    uint32_t not_ours = 0x12345678;

    testrun(0 == as_wave_data(0));
    testrun(0 == as_wave_data(&not_ours));
    testrun(0 == impl_free_data(0));
    testrun(&not_ours == impl_free_data(&not_ours));
    testrun(0x12345678 == not_ours);

    const size_t header = PAYLOAD_SIZE_OFFSET + 4;

    wave_data wd = {
        .magic_bytes = WAV_MAGIC_BYTES,
        .payload.offset = header,
    };

    testrun(&wd == as_wave_data(&wd));

    /* Below the WAV: memory which grows, the header already in it */
    ov_format *lower = ov_format_from_memory(0, 1, OV_WRITE);
    testrun(0 != lower);
    testrun(wrote_zeroes(lower, header));
    testrun(header == ov_format_get_memory(lower).length);

    ov_buffer abc = {.start = (uint8_t *)"abc", .length = 3};
    ov_buffer no_start = {.start = 0, .length = 3};
    ov_buffer empty = {.start = (uint8_t *)"abc", .length = 0};

    testrun(-1 == impl_write_chunk(0, &abc, &wd));
    testrun(-1 == impl_write_chunk(lower, 0, &wd));
    testrun(-1 == impl_write_chunk(lower, &no_start, &wd));
    testrun(-1 == impl_write_chunk(lower, &abc, 0));
    testrun(-1 == impl_write_chunk(lower, &abc, &not_ours));

    // What would not fit the 32 bit sizes is refused before it is written
    wd.payload.bytes_written = MAX_PAYLOAD_OCTETS - 2;
    testrun(-1 == impl_write_chunk(lower, &abc, &wd));
    testrun(MAX_PAYLOAD_OCTETS - 2 == wd.payload.bytes_written);
    wd.payload.bytes_written = 0;

    testrun(0 == impl_write_chunk(lower, &empty, &wd));

    testrun(0 == wd.payload.bytes_written);
    testrun(header == ov_format_get_memory(lower).length);

    // Written, and the sizes of the headers follow at once
    testrun(3 == impl_write_chunk(lower, &abc, &wd));
    testrun(3 == wd.payload.bytes_written);
    testrun(!wd.payload.pad_written);

    ov_buffer mem = ov_format_get_memory(lower);
    testrun(header + 3 == mem.length);
    testrun(0 == memcmp("abc", mem.start + header, 3));
    testrun(3 == size_at(mem.start, PAYLOAD_SIZE_OFFSET));
    testrun(RIFF_SIZE_WITHOUT_PAYLOAD + 3 ==
            size_at(mem.start, MASTER_RIFF_SIZE_OFFSET));

    // Readied: audio of odd size is padded, once - the pad counts for the
    // RIFF only
    testrun(!impl_ready_format(0, &wd));
    testrun(!impl_ready_format(lower, 0));
    testrun(!impl_ready_format(lower, &not_ours));
    testrun(header + 3 == ov_format_get_memory(lower).length);

    testrun(impl_ready_format(lower, &wd));
    testrun(wd.payload.pad_written);
    testrun(impl_ready_format(lower, &wd));

    mem = ov_format_get_memory(lower);
    testrun(header + 4 == mem.length);
    testrun(0 == mem.start[header + 3]);
    testrun(3 == wd.payload.bytes_written);
    testrun(3 == size_at(mem.start, PAYLOAD_SIZE_OFFSET));
    testrun(RIFF_SIZE_WITHOUT_PAYLOAD + 4 ==
            size_at(mem.start, MASTER_RIFF_SIZE_OFFSET));

    // The audio goes on in the pad octet
    ov_buffer de = {.start = (uint8_t *)"de", .length = 2};
    testrun(2 == impl_write_chunk(lower, &de, &wd));
    testrun(5 == wd.payload.bytes_written);
    testrun(!wd.payload.pad_written);

    mem = ov_format_get_memory(lower);
    testrun(header + 5 == mem.length);
    testrun(0 == memcmp("abcde", mem.start + header, 5));
    testrun(5 == size_at(mem.start, PAYLOAD_SIZE_OFFSET));
    testrun(RIFF_SIZE_WITHOUT_PAYLOAD + 5 ==
            size_at(mem.start, MASTER_RIFF_SIZE_OFFSET));

    // ... a single octet fills just the pad
    testrun(impl_ready_format(lower, &wd));
    testrun(wd.payload.pad_written);
    testrun(header + 6 == ov_format_get_memory(lower).length);

    ov_buffer f = {.start = (uint8_t *)"f", .length = 1};
    testrun(1 == impl_write_chunk(lower, &f, &wd));
    testrun(6 == wd.payload.bytes_written);
    testrun(!wd.payload.pad_written);

    mem = ov_format_get_memory(lower);
    testrun(header + 6 == mem.length);
    testrun(0 == memcmp("abcdef", mem.start + header, 6));
    testrun(6 == size_at(mem.start, PAYLOAD_SIZE_OFFSET));
    testrun(RIFF_SIZE_WITHOUT_PAYLOAD + 6 ==
            size_at(mem.start, MASTER_RIFF_SIZE_OFFSET));

    // Even size: nothing to pad
    testrun(impl_ready_format(lower, &wd));
    testrun(!wd.payload.pad_written);
    testrun(header + 6 == ov_format_get_memory(lower).length);

    // Only audio which was written is overwritten
    ov_buffer xy = {.start = (uint8_t *)"XY", .length = 2};

    testrun(-1 == impl_overwrite(lower, 0, &xy, 0));
    testrun(-1 == impl_overwrite(lower, 0, &xy, &not_ours));
    testrun(-1 == impl_overwrite(lower, 0, 0, &wd));
    testrun(-1 == impl_overwrite(lower, 7, &xy, &wd));
    testrun(-1 == impl_overwrite(lower, 5, &xy, &wd));
    testrun(-1 == impl_overwrite(lower, SIZE_MAX, &xy, &wd));

    mem = ov_format_get_memory(lower);
    testrun(0 == memcmp("abcdef", mem.start + header, 6));

    testrun(2 == impl_overwrite(lower, 2, &xy, &wd));
    testrun(2 == impl_overwrite(lower, 4, &xy, &wd));

    mem = ov_format_get_memory(lower);
    testrun(header + 6 == mem.length);
    testrun(0 == memcmp("abXYXY", mem.start + header, 6));
    testrun(6 == wd.payload.bytes_written);

    // Nothing to read from what is written
    testrun(!impl_has_more_data(0, &wd));
    testrun(!impl_has_more_data(lower, &wd));

    lower = ov_format_close(lower);

    /* Below the WAV there is no room: for the audio ... */

    uint8_t small[PAYLOAD_SIZE_OFFSET + 4 + 1] = {0};

    lower = ov_format_from_memory(small, header, OV_WRITE);
    testrun(0 != lower);
    testrun(wrote_zeroes(lower, header));

    wd.payload.bytes_written = 0;
    wd.payload.pad_written = false;

    testrun(-1 == impl_write_chunk(lower, &abc, &wd));
    testrun(0 == wd.payload.bytes_written);
    testrun(0 == size_at(small, PAYLOAD_SIZE_OFFSET));

    lower = ov_format_close(lower);

    /* ... or for the pad octet */

    memset(small, 0, sizeof(small));
    lower = ov_format_from_memory(small, sizeof(small), OV_WRITE);
    testrun(0 != lower);
    testrun(wrote_zeroes(lower, header));

    testrun(1 == impl_write_chunk(lower, &f, &wd));
    testrun(1 == wd.payload.bytes_written);
    testrun('f' == small[header]);
    testrun(1 == size_at(small, PAYLOAD_SIZE_OFFSET));

    testrun(!impl_ready_format(lower, &wd));
    testrun(!wd.payload.pad_written);
    testrun(RIFF_SIZE_WITHOUT_PAYLOAD + 1 ==
            size_at(small, MASTER_RIFF_SIZE_OFFSET));

    lower = ov_format_close(lower);

    /* No header below: the audio is written, its sizes cannot be */

    lower = ov_format_from_memory(0, 1, OV_WRITE);
    testrun(0 != lower);

    wd.payload.bytes_written = 0;
    wd.payload.offset = 0;

    testrun(-1 == impl_write_chunk(lower, &abc, &wd));
    testrun(!overwrite_size(lower, PAYLOAD_SIZE_OFFSET, 3));
    testrun(!update_sizes(lower, &wd));

    lower = ov_format_close(lower);

    /* Reading */

    uint8_t audio[8] = {1, 2, 3, 4, 5, 6, 7, 8};

    lower = ov_format_from_memory(audio, sizeof(audio), OV_READ);
    testrun(0 != lower);

    wave_data rd = {
        .magic_bytes = WAV_MAGIC_BYTES,
        .parameters.blockAlignmentBytes = 2,
        .payload.length_bytes = 6,
    };

    testrun(0 == impl_next_chunk(lower, 4, 0).start);
    testrun(0 == impl_next_chunk(lower, 4, &not_ours).start);
    testrun(0 == rd.payload.bytes_read);

    // Nothing to ready if read
    testrun(impl_ready_format(lower, &rd));

    testrun(!impl_has_more_data(lower, 0));
    testrun(!impl_has_more_data(lower, &not_ours));
    testrun(impl_has_more_data(lower, &rd));

    ov_buffer chunk = impl_next_chunk(lower, 4, &rd);
    testrun(0 != chunk.start);
    testrun(4 == chunk.length);
    testrun(0 == memcmp(audio, chunk.start, 4));
    testrun(4 == rd.payload.bytes_read);
    testrun(impl_has_more_data(lower, &rd));

    // No more than the data chunk holds - whatever follows below
    chunk = impl_next_chunk(lower, 4, &rd);
    testrun(0 != chunk.start);
    testrun(2 == chunk.length);
    testrun(5 == chunk.start[0]);
    testrun(6 == chunk.start[1]);
    testrun(6 == rd.payload.bytes_read);

    testrun(ov_format_has_more_data(lower));
    testrun(!impl_has_more_data(lower, &rd));

    chunk = impl_next_chunk(lower, 4, &rd);
    testrun(0 == chunk.start);
    testrun(6 == rd.payload.bytes_read);

    // 0 octets asked for is all that is left of the data chunk
    lower = ov_format_close(lower);
    lower = ov_format_from_memory(audio, sizeof(audio), OV_READ);
    testrun(0 != lower);

    rd.payload.bytes_read = 0;
    chunk = impl_next_chunk(lower, 0, &rd);
    testrun(0 != chunk.start);
    testrun(6 == chunk.length);
    testrun(6 == rd.payload.bytes_read);

    lower = ov_format_close(lower);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_close_checked(void) {

    testrun(ov_format_wav_install(0));

    /* A WAV which cannot be finalised: the pad octet behind audio of odd
     * size does not fit into the memory any more. ov_format_close() said
     * nothing. Sizes of the memory around the limit: header + audio is one
     * octet short, + 1 is exactly enough. */

    ov_format_wav_options options = {
        .format = OV_FORMAT_WAV_PCM,
        .channels = 1,
        .samplerate_hz = 8000,
        .bitsPerSample = 8,
    };

    uint8_t file[44 + 8] = {0};
    ov_buffer chunk = {.start = (uint8_t *)"abcdefg", .length = 7};

    for (size_t size = 44 + 7; size <= 44 + 8; ++size) {

        memset(file, 0, sizeof(file));

        ov_format *mem = ov_format_from_memory(file, size, OV_WRITE);
        ov_format *wav = ov_format_as(mem, "wav", &options, 0);
        testrun(0 != wav);
        testrun(7 == ov_format_payload_write_chunk(wav, &chunk));

        bool ok = (44 + 7 == size);
        testrun(0 == ov_format_close_checked(wav, &ok));
        testrun(ok == (44 + 8 == size));
    }

    // even size: nothing to pad, the sizes are in the header already
    chunk.length = 6;

    ov_format *mem = ov_format_from_memory(file, 44 + 6, OV_WRITE);
    ov_format *wav = ov_format_as(mem, "wav", &options, 0);
    testrun(0 != wav);
    testrun(6 == ov_format_payload_write_chunk(wav, &chunk));

    bool ok = false;
    testrun(0 == ov_format_close_checked(wav, &ok));
    testrun(ok);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_excessive_unknown_chunks(void) {

    testrun(ov_format_wav_install(0));

    /* Build a crafted WAV with 1025 zero-length "JUNK" chunks before "data" */
    const size_t num_junk = 1025;
    const size_t total_size = 12 + 24 + num_junk * 8 + 8 + 4;
    uint8_t *buf = calloc(1, total_size);
    testrun(0 != buf);

    memcpy(buf, "RIFF", 4);
    uint32_t riff_len = (uint32_t)(total_size - 8);
    buf[4] = (uint8_t)(riff_len & 0xff);
    buf[5] = (uint8_t)((riff_len >> 8) & 0xff);
    buf[6] = (uint8_t)((riff_len >> 16) & 0xff);
    buf[7] = (uint8_t)((riff_len >> 24) & 0xff);
    memcpy(buf + 8, "WAVE", 4);

    /* Minimal valid 16-byte PCM fmt chunk */
    uint8_t fmt[24] = {'f',  'm',  't',  ' ',  16,   0,    0,    0,
                       1,    0,    1,    0,    0x40, 0x1f, 0,    0,
                       0x80, 0x3e, 0,    0,    2,    0,    16,   0};
    memcpy(buf + 12, fmt, sizeof(fmt));

    size_t pos = 12 + sizeof(fmt);
    for (size_t i = 0; i < num_junk; ++i) {
        memcpy(buf + pos, "JUNK", 4);
        pos += 8;
    }

    memcpy(buf + pos, "data", 4);
    buf[pos + 4] = 4;

    ov_format *mem = ov_format_from_memory(buf, total_size, OV_READ);
    testrun(0 != mem);

    ov_format *wav = ov_format_as(mem, "wav", 0, 0);
    testrun(0 == wav);
    mem = ov_format_close(mem);

    free(buf);
    ov_format_registry_clear(0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A lower layer in memory whose overwrite can be made to fail */
typedef struct {

    uint8_t octets[128];
    size_t length;
    bool overwrite_fails;

} Sink;

static ssize_t sink_write(ov_format *f, ov_buffer const *chunk, void *data) {

    (void)f;
    Sink *sink = data;

    if (chunk->length > sizeof(sink->octets) - sink->length)
        return -1;

    memcpy(sink->octets + sink->length, chunk->start, chunk->length);
    sink->length += chunk->length;
    return (ssize_t)chunk->length;
}

static ssize_t sink_overwrite(ov_format *f, size_t offset,
                              ov_buffer const *chunk, void *data) {

    (void)f;
    Sink *sink = data;

    if (sink->overwrite_fails || (offset > sink->length) ||
        (chunk->length > sink->length - offset))
        return -1;

    memcpy(sink->octets + offset, chunk->start, chunk->length);
    return (ssize_t)chunk->length;
}

static bool sink_ready(ov_format *f, void *data) {

    (void)f;
    (void)data;
    return true;
}

static void *sink_create(ov_format *f, void *options) {

    (void)f;
    return options;
}

static void *sink_free(void *data) {

    (void)data;
    return 0;
}

/* The audio was written, its sizes were not: the write failed, and written
 * again the audio was there twice. */
static int check_sizes_not_updated(void) {

    testrun(ov_format_wav_install(0));

    Sink sink = {0};
    ov_format_handler handler = {.write_chunk = sink_write,
                                 .overwrite = sink_overwrite,
                                 .ready_format = sink_ready,
                                 .create_data = sink_create,
                                 .free_data = sink_free};

    uint8_t unused[128] = {0};
    ov_format *mem = ov_format_from_memory(unused, sizeof(unused), OV_WRITE);
    ov_format *lower = ov_format_wrap(mem, "sink", &handler, &sink);
    testrun(0 != lower);
    ov_format *wav = ov_format_as(lower, "wav", 0, 0);
    testrun(0 != wav);

    ov_buffer chunk = {.start = (uint8_t *)"abcd", .length = 4};
    testrun(4 == ov_format_payload_write_chunk(wav, &chunk));
    const size_t before = sink.length;

    sink.overwrite_fails = true;
    chunk.start = (uint8_t *)"efgh";
    testrun(-1 == ov_format_payload_write_chunk(wav, &chunk));
    testrun(before + 4 == sink.length);

    // tried again, also once the lower layer works again: refused
    testrun(-1 == ov_format_payload_write_chunk(wav, &chunk));
    sink.overwrite_fails = false;
    testrun(-1 == ov_format_payload_write_chunk(wav, &chunk));
    testrun(before + 4 == sink.length);

    // the close tells it, the sizes are the ones of what was written
    bool ok = true;
    testrun(0 == ov_format_close_checked(wav, &ok));
    testrun(!ok);
    testrun(8 == sink.octets[PAYLOAD_SIZE_OFFSET]);
    testrun(0 == memcmp(sink.octets + before - 4, "abcdefgh", 8));

    ov_format_registry_clear(0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_format_wav", check_sizes_not_updated, check_chunks_around_data, check_close_checked, check_fmt_numbers,
            check_only_pcm_read, check_riff_size_and_frames,
            check_has_more_data, check_sizes_while_writing,
            check_only_pcm_written, test_ov_format_wav_install,
            test_impl_next_chunk, test_impl_write_chunk,
            test_ov_format_wav_get_header, check_handler_guards,
            check_excessive_unknown_chunks,
            check_lower_layer_without_overwrite);
