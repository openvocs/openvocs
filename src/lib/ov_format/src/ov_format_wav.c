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


        WAV format, see

        https://web.archive.org/web/20080113195252/http://www.borg.com/~jglatt/tech/wave.htm

        or:

        http://www-mmsp.ece.mcgill.ca/Documents/AudioFormats/WAVE/Docs/riffmci.pdf p56 - p65

        In short:

        * all is little - endian
        * RIFF file: Main RIFF header followed by RIFF chunks
        * RIFF chunk: 4 chars type identifier + 4 bytes data length + data
          example:  data - chunk : |data|0005|12345|
                                     ^    ^     ^
                                     |    |     |
                 chunk type id: "data"    |     payload: 5 bytes
                           payload length (4 octets, little endian)

        * Main RIFF header

            |---|---|---|---||---         4 Bytes         ---||---|---|---|---||
              R   I   F   F || Length of remainder in octets || W   A   V   E ||

        * Mandatory riff chunks: "fmt ", "data"
        * Other riff chunks are possible, should be ignored if unknown
        * Order of riff chunks arbitrary, with exception:
        * "fmt " must precede "data" chunk
        * "data" chunk: See example above
        * "fmt " chunk:

        Only PCM is read and written: format 1, or 0xFFFE (extensible) with
        the PCM sub-format. Each sample takes 8, 16, 24 or 32 bits.

        Reading

        * The RIFF size must cover the data chunk, a RIFF size beyond the end
          of the file is tolerated (the file was cut).
        * Only whole frames (blocks) are handed out: a data chunk whose size
          is not a multiple of the block size loses its last, partial frame.
        * Chunks behind the data chunk (LIST/INFO e.g.) are not audio. Use
          ov_format_wav_has_more_data() to find out whether audio is left.

        Writing

        * The sizes in the headers are updated after each chunk written, a
          file is a valid WAV file at any time, whether it was closed or not.
        * More audio than a 32 bit size can state (about 4 GiB) is refused.
        * ov_format_open reads files of OV_FORMAT_FILE_READ_MAX_OCTETS
          (512 MiB) at most: a warning is logged once when the file written
          grows beyond that, it cannot be read again by ov_format_open.
        * If the sizes cannot be updated for audio which was written, the
          write returns -1 and the format has failed for good: each further
          write is refused (written again, the same audio was there twice),
          and to ready (close) it fails. This sets the sizes once more
          nevertheless, the audio written may be readable then.
        * A data chunk of odd size gets its pad octet when the format is
          readied (closed), the RIFF size counts it.

        ------------------------------------------------------------------------
*/

#include "../include/ov_format_wav.h"
#include "ov_format_internal.h"
#include <ov_arch/ov_byteorder.h>
#include <ov_base/ov_constants.h>
#include <ov_base/ov_file.h>
#include <ov_base/ov_utils.h>

/*----------------------------------------------------------------------------*/

char const *OV_FORMAT_WAV_TYPE_STRING = "wav";

/*----------------------------------------------------------------------------*/

static ov_format_wav_options default_options = {

    .bitsPerSample = 16,
    .blockAlignmentBytes = 2,
    .channels = 1,
    .format = OV_FORMAT_WAV_PCM,
    .samplerate_hz = OV_DEFAULT_SAMPLERATE,

};

/*----------------------------------------------------------------------------*/

typedef struct {

    uint32_t magic_bytes;

    ov_format_wav_options parameters;

    struct {

        size_t length_bytes;

        union {
            size_t bytes_read;
            size_t bytes_written;
        };

        // Start of payload in lower layer
        size_t offset;

        // Writing: the pad octet behind a data chunk of odd size is written
        bool pad_written;

        // Writing: beyond what ov_format_open reads, warned about once
        bool reader_limit_warned;

        /* Writing: the lower layer is a file, its octets are the ones of
         * the WAV layer (other layers, e.g. crypt, are not read by
         * ov_format_open as is) */
        bool on_file;

        /* Writing: audio was written, but the sizes could not be updated.
         * No write is accepted any more, see sizes_failed() */
        bool failed;

    } payload;

} wave_data;

/*----------------------------------------------------------------------------*/

#define WAVE_FORMAT_EXTENSIBLE 0xFFFE

/* The sub-format of WAVE_FORMAT_EXTENSIBLE for PCM:
 * 00000001-0000-0010-8000-00aa00389b71 */
static const uint8_t KSDATAFORMAT_SUBTYPE_PCM[16] = {
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
    0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71};

/*----------------------------------------------------------------------------*/

/**
 * Checks PCM parameters as they are read and written: anything else was
 * accepted, e.g. 0 channels with a block of 0 octets, 4 bits per sample,
 * float or A-law, though only PCM can be handled.
 */
static bool pcm_parameters_valid(ov_format_wav_options const *p,
                                 uint64_t data_rate) {

    OV_ASSERT(0 != p);

    if (OV_FORMAT_WAV_PCM != p->format) {

        ov_log_error("WAV format 0x%04" PRIx16 " not supported: only PCM",
                     p->format);
        return false;
    }

    if (0 == p->channels) {
        ov_log_error("WAV without channels");
        return false;
    }

    if (0 == p->samplerate_hz) {
        ov_log_error("WAV with a sample rate of 0");
        return false;
    }

    switch (p->bitsPerSample) {

    case 8:
    case 16:
    case 24:
    case 32:
        break;

    default:
        ov_log_error("WAV with %" PRIu16
                     " bits per sample not supported: only 8, 16, 24, 32",
                     p->bitsPerSample);
        return false;
    }

    // Numbers of the file: as int their product overflows
    uint64_t block = ((uint64_t)p->channels * p->bitsPerSample) / 8;

    if (block != p->blockAlignmentBytes) {

        ov_log_error("WAV block of %" PRIu16 " octets does not fit %" PRIu16
                     " channels of %" PRIu16 " bits",
                     p->blockAlignmentBytes, p->channels, p->bitsPerSample);
        return false;
    }

    if (data_rate != block * p->samplerate_hz) {

        ov_log_error("WAV data rate %" PRIu64 " does not fit block size and "
                     "sample rate",
                     data_rate);
        return false;
    }

    if (UINT32_MAX < data_rate) {

        ov_log_error("WAV data rate %" PRIu64 " exceeds 32 bits", data_rate);
        return false;
    }

    return true;
}

#define WAV_MAGIC_BYTES 0x010203aa

/*----------------------------------------------------------------------------*/

static wave_data *as_wave_data(void *data) {

    if (0 == data)
        return 0;

    if (WAV_MAGIC_BYTES != ov_magic_u32(data))
        return 0;

    return (wave_data *)data;
}

/*****************************************************************************
                                      RIFF
 ****************************************************************************/

struct riff_chunk {

    /* ID + trailing 0 */
    char id[4 + 1];
    uint32_t length;
    uint8_t *data;
};

static bool riff_chunk_header_read(uint8_t **in, size_t *length_octets,
                                   struct riff_chunk *chunk) {

    OV_ASSERT(0 != in);
    OV_ASSERT(0 != length_octets);
    OV_ASSERT(0 != chunk);

    OV_ASSERT(0 != *in);

    uint8_t *pos = *in;

    size_t len = *length_octets;

    if (4 > len) {

        ov_log_error("Too few data to form a riff chunk");
        goto error;
    }

    memcpy(chunk->id, pos, 4);
    pos += 4;
    len -= 4;

    chunk->id[4] = 0;

    bool ok = ov_file_get_32(&chunk->length, &pos, &len, OV_FILE_LITTLE_ENDIAN);

    if (!ok) {
        ov_log_error("Could not read RIFF chunk length");
        goto error;
    }

    // A chunk may be without content: that is no reason to abort

    chunk->data = pos;

    *length_octets = len;
    *in = pos;

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

static bool riff_chunk_header_read_from_format(ov_format *f,
                                               struct riff_chunk *chunk) {

    OV_ASSERT(0 != f);
    OV_ASSERT(0 != chunk);

    ov_buffer in = ov_format_payload_read_chunk_nocopy(f, 8);

    if ((0 == in.start) || (8 > in.length)) {

        ov_log_error("Could not read sufficient data for RIFF header");
        goto error;
    }

    return riff_chunk_header_read(&in.start, &in.length, chunk);

error:

    return false;
}

/*----------------------------------------------------------------------------*/

static ssize_t read_riff_wav(ov_format *f) {

    ov_buffer in = ov_format_payload_read_chunk_nocopy(f, 12);

    if ((0 == in.start) || (12 > in.length)) {

        ov_log_error("could not get sufficient data for RIFF-WAV header");
        goto error;
    }

    struct riff_chunk riff_wav = {0};

    if (!riff_chunk_header_read(&in.start, &in.length, &riff_wav)) {

        goto error;
    }

    if (0 != strcmp(riff_wav.id, "RIFF")) {

        ov_log_error("RIFF-WAV chunk has wrong type");
        goto error;
    }

    // Next should come the 'WAVE' format denominator
    if ((4 > in.length) || (0 != memcmp(in.start, "WAVE", 4))) {

        ov_log_error("WAVE denominator not found");
        goto error;
    }

    /* The size counts all behind the size field, the "WAVE" denominator
     * included. A size below 4 is refused: 4 subtracted as uint32 would
     * wrap to some 4 billion. */

    if (4 > riff_wav.length) {

        ov_log_error("RIFF size %" PRIu32 " too small for a WAVE file",
                     riff_wav.length);
        goto error;
    }

    return riff_wav.length;

error:

    return -1;
}

/*****************************************************************************
                                   CALLBACKS
 ****************************************************************************/

/**
 * Skip octets of a chunk, and the pad octet behind a chunk of odd length.
 * To read 0 octets from the lower layer is to read all there is: nothing is
 * read for nothing to skip.
 */
static bool skip_chunk_remainder(ov_format *f, size_t octets,
                                 size_t chunk_length) {

    uint64_t to_skip = (uint64_t)octets + (uint64_t)(chunk_length & 0x01);

    while (to_skip > 0) {
        size_t step = (to_skip > (uint64_t)SIZE_MAX) ? SIZE_MAX : (size_t)to_skip;
        ov_buffer skipped = ov_format_payload_read_chunk_nocopy(f, step);
        if ((0 == skipped.start) || (0 == skipped.length) ||
            ((uint64_t)skipped.length > to_skip)) {
            return false;
        }
        to_skip -= (uint64_t)skipped.length;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool set_wdata_from_fmt_chunk(ov_format *f,
                                     size_t fmt_chunk_length_bytes,
                                     wave_data *wdata) {

    OV_ASSERT(0 != f);
    OV_ASSERT(0 != wdata);

    /* 16 octets are read, 40 for WAVE_FORMAT_EXTENSIBLE, whose sub-format
     * tells whether it is PCM. What follows is skipped. */

    if (16 > fmt_chunk_length_bytes) {

        ov_log_error("Malformed fmt chunk: %zu octets", fmt_chunk_length_bytes);
        return false;
    }

    const size_t fmt_octets_read =
        (40 < fmt_chunk_length_bytes) ? 40 : fmt_chunk_length_bytes;

    uint8_t fmt_octets[40] = {0};

    ov_buffer fmt_chunk =
        ov_format_payload_read_chunk_nocopy(f, fmt_octets_read);

    if ((0 == fmt_chunk.start) || (fmt_octets_read != fmt_chunk.length)) {

        return false;
    }

    // The next read from the lower layer may reuse what fmt_chunk points to
    memcpy(fmt_octets, fmt_chunk.start, fmt_octets_read);

    if (!skip_chunk_remainder(f, fmt_chunk_length_bytes - fmt_octets_read,
                              fmt_chunk_length_bytes)) {

        return false;
    }

    uint8_t *ptr = fmt_octets;
    size_t len = fmt_octets_read;

    bool ok = ov_file_get_16(&wdata->parameters.format, &ptr, &len,
                             OV_FILE_LITTLE_ENDIAN);

    ok = ok && ov_file_get_16(&wdata->parameters.channels, &ptr, &len,
                              OV_FILE_LITTLE_ENDIAN);

    ok = ok && ov_file_get_32(&wdata->parameters.samplerate_hz, &ptr, &len,
                              OV_FILE_LITTLE_ENDIAN);

    uint32_t data_rate = 0;

    ok = ok && ov_file_get_32(&data_rate, &ptr, &len, OV_FILE_LITTLE_ENDIAN);

    ok = ok && ov_file_get_16(&wdata->parameters.blockAlignmentBytes, &ptr,
                              &len, OV_FILE_LITTLE_ENDIAN);

    ok = ok && ov_file_get_16(&wdata->parameters.bitsPerSample, &ptr, &len,
                              OV_FILE_LITTLE_ENDIAN);

    if (!ok) {

        ov_log_error("Malformed fmt chunk: too short");
        goto error;
    }

    if (WAVE_FORMAT_EXTENSIBLE == wdata->parameters.format) {

        /* cbSize (2), valid bits (2), channel mask (4), sub-format (16) */

        uint16_t extension_size = 0;

        if ((40 > fmt_octets_read) ||
            (!ov_file_get_16(&extension_size, &ptr, &len,
                             OV_FILE_LITTLE_ENDIAN)) ||
            (22 > extension_size)) {

            ov_log_error("Malformed fmt chunk: WAVE_FORMAT_EXTENSIBLE without "
                         "its extension");
            goto error;
        }

        if (0 != memcmp(fmt_octets + 24, KSDATAFORMAT_SUBTYPE_PCM,
                        sizeof(KSDATAFORMAT_SUBTYPE_PCM))) {

            ov_log_error("WAVE_FORMAT_EXTENSIBLE with a sub-format other than "
                         "PCM not supported");
            goto error;
        }

        // It is PCM, which is what whoever reads needs to know
        wdata->parameters.format = OV_FORMAT_WAV_PCM;
    }

    if (!pcm_parameters_valid(&wdata->parameters, data_rate)) {

        ov_log_error("Malformed or unsupported fmt chunk");
        goto error;
    }

    return ok;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

static bool read_wave(ov_format *f, wave_data *wdata) {

    OV_ASSERT(0 != f);
    OV_ASSERT(0 != wdata);

    ssize_t riff_size = read_riff_wav(f);

    if (0 > riff_size) {

        goto error;
    }

    /* Position within the file: behind "RIFF", its size and "WAVE". The
     * RIFF size covers all behind the size field. */

    uint64_t position = 12;
    const uint64_t riff_end = 8 + (uint64_t)riff_size;

    struct riff_chunk chunk = {0};

    bool fmt_chunk_read = false;

    /* Cap skipped/preceding chunks before "data" to prevent CPU-heavy loops
     * on crafted WAV files with thousands of tiny dummy chunks. */
    static const size_t MAX_CHUNKS_BEFORE_DATA = 1024;
    size_t chunks_before_data = 0;

    while (true) {

        if (!riff_chunk_header_read_from_format(f, &chunk)) {

            goto error;
        }

        position += 8;

        if (0 == strcmp("fmt ", chunk.id)) {

            if (++chunks_before_data > MAX_CHUNKS_BEFORE_DATA) {
                ov_log_error("Too many chunks before 'data' chunk");
                goto error;
            }

            fmt_chunk_read = set_wdata_from_fmt_chunk(f, chunk.length, wdata);

            if (!fmt_chunk_read) {

                ov_log_error("Could not read 'fmt ' chunk");
                goto error;
            }

            position += (uint64_t)chunk.length + (chunk.length & 0x01);

            continue;
        }

        if (0 == strcmp("data", chunk.id)) {

            if (!fmt_chunk_read) {

                ov_log_error("Encountered 'data' chunk before 'fmt ' "
                             "chunk");
                goto error;
            }

            /* A RIFF size smaller than what it contains is an error. One
             * larger than the file is tolerated: the file was cut, there
             * is less audio than the data chunk states. */

            /* Written to a pipe, where nobody goes back to set the sizes
             * (ffmpeg, sox): the audio ends with the file */

            const bool unknown = (UINT32_MAX == chunk.length);

            if (!unknown && (position + chunk.length > riff_end)) {

                ov_log_error("RIFF size %zd smaller than the data chunk "
                             "(ends at %" PRIu64 ")",
                             riff_size, position + chunk.length);
                goto error;
            }

            /* Only whole frames: the frame which is cut off at the end
             * would shift all channels of whoever reads, and a sample which
             * is cut off is noise. */

            size_t block = wdata->parameters.blockAlignmentBytes;
            OV_ASSERT(0 < block);

            wdata->payload.length_bytes = chunk.length - (chunk.length % block);
            wdata->payload.bytes_read = 0;

            if (!unknown && (wdata->payload.length_bytes != chunk.length)) {

                ov_log_warning("WAV data chunk of %" PRIu32
                               " octets is no multiple of %zu octet frames - "
                               "last %zu octets dropped",
                               chunk.length, block, chunk.length % block);
            }

            break;
        }

        if (++chunks_before_data > MAX_CHUNKS_BEFORE_DATA) {
            ov_log_error("Too many unknown chunks before 'data' chunk");
            goto error;
        }

        position += (uint64_t)chunk.length + (chunk.length & 0x01);

        /* Default: Ignore ignore chunk */

        ov_log_info("Ignoring chunk %s with %" PRIu32 " bytes", chunk.id,
                    chunk.length);

        /* A chunk without content does not read all that is left, and the
         * pad octet behind a chunk of odd length is skipped, it is not the
         * start of the next chunk. */

        if (!skip_chunk_remainder(f, chunk.length, chunk.length)) {
            ov_log_error("File ends within chunk %s", chunk.id);
            goto error;
        }
    }

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

static ov_buffer impl_next_chunk(ov_format *f, size_t requested_bytes,
                                 void *data) {

    ov_buffer payload = {0};

    wave_data *wdata = as_wave_data(data);

    if (0 == wdata) {

        ov_log_error("Expected to be called with wave format");
        goto error;
    }

    size_t bytes_to_read = requested_bytes;

    size_t bytes_available =
        wdata->payload.length_bytes - wdata->payload.bytes_read;

    /* Nothing is left of the data chunk: to read 0 octets from the lower
     * layer is to read all there is, the chunks behind the data chunk were
     * audio. "All there is" is all of the data chunk. */

    if (0 == bytes_available) {
        goto error;
    }

    if ((0 == bytes_to_read) || (bytes_available < bytes_to_read)) {

        bytes_to_read = bytes_available;
    }

    ov_buffer buf = ov_format_payload_read_chunk_nocopy(f, bytes_to_read);

    if ((0 != buf.start) && (buf.length > bytes_to_read)) {
        buf.length = bytes_to_read;
    }

    if ((0 == buf.start) ||
        ((buf.length < bytes_to_read) && (!ov_format_has_more_data(f)))) {

        /* The file ends before the data chunk does: there is no more audio
         * than that, and of it only whole frames. */

        size_t block = wdata->parameters.blockAlignmentBytes;
        size_t available = wdata->payload.bytes_read + buf.length;
        size_t whole = available - (available % block);

        buf.length = (whole > wdata->payload.bytes_read)
                         ? whole - wdata->payload.bytes_read
                         : 0;

        wdata->payload.length_bytes = wdata->payload.bytes_read + buf.length;

        if (0 == buf.length) {
            goto error;
        }
    }

    wdata->payload.bytes_read += buf.length;

    return buf;

error:

    return payload;
}

/*----------------------------------------------------------------------------*/

static void *create_data_reading(ov_format *f) {

    wave_data *wdata = calloc(1, sizeof(wave_data));

    if (0 == wdata) {
        return 0;
    }

    OV_ASSERT(0 != wdata);

    wdata->magic_bytes = WAV_MAGIC_BYTES;

    if (!read_wave(f, wdata)) {

        goto error;
    }

    return wdata;

error:

    if (0 != wdata) {

        free(wdata);
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

#define MASTER_RIFF_CHUNK_LENGTH ((size_t)12)
#define DATA_RIFF_HEADER_LENGTH ((size_t)8)
#define FMT_CHUNK_LENGTH ((size_t)(4 + 2 + 2 + 4 + 4 + 2 + 2 + 4))

#define MASTER_RIFF_SIZE_OFFSET ((size_t)4)
#define PAYLOAD_SIZE_OFFSET                                                    \
    ((size_t)MASTER_RIFF_CHUNK_LENGTH + FMT_CHUNK_LENGTH + 4)

/* The RIFF size counts "WAVE", the fmt chunk and the header of the data
 * chunk besides the audio */
#define RIFF_SIZE_WITHOUT_PAYLOAD                                              \
    ((size_t)4 + FMT_CHUNK_LENGTH + DATA_RIFF_HEADER_LENGTH)

/* The most audio a WAV file can take: the RIFF size is a 32 bit number,
 * and there must be room for the pad octet behind audio of odd size */
#define MAX_PAYLOAD_OCTETS ((size_t)UINT32_MAX - RIFF_SIZE_WITHOUT_PAYLOAD - 1)

static void write_le32(uint8_t *out, uint32_t value) {

    value = OV_H32TOLE(value);
    memcpy(out, &value, sizeof(value));
}

/*----------------------------------------------------------------------------*/

static bool write_wav_headers(ov_format *f, ov_format_wav_options *opts,
                              size_t *bytes_written_ptr) {

    OV_ASSERT(0 != f);
    OV_ASSERT(0 != opts);
    OV_ASSERT(0 != bytes_written_ptr);

    // checked before: fits into 32 bits
    uint32_t data_rate = opts->samplerate_hz * opts->blockAlignmentBytes;

    uint8_t out[MASTER_RIFF_CHUNK_LENGTH + FMT_CHUNK_LENGTH +
                DATA_RIFF_HEADER_LENGTH] = {0};

    const size_t out_length = sizeof(out);

    OV_ASSERT(FMT_CHUNK_LENGTH == 8 + 16);

    size_t out_length_remaining = out_length;

    uint8_t *ptr = out;

    /* The sizes are those of a file without audio, not placeholders: a
     * file left by a recorder which crashed must not claim some 1.48 GB of
     * audio. */

    memcpy(ptr, "RIFF____WAVEfmt ", 16);
    write_le32(ptr + 4, RIFF_SIZE_WITHOUT_PAYLOAD);
    ptr += 16;
    out_length_remaining -= 16;

    ov_file_write_32(&ptr, &out_length_remaining,
                     OV_H32TOLE(FMT_CHUNK_LENGTH - 8));

    ov_file_write_16(&ptr, &out_length_remaining, OV_H16TOLE(opts->format));

    ov_file_write_16(&ptr, &out_length_remaining, OV_H16TOLE(opts->channels));

    ov_file_write_32(&ptr, &out_length_remaining,
                     OV_H32TOLE(opts->samplerate_hz));

    ov_file_write_32(&ptr, &out_length_remaining, OV_H32TOLE(data_rate));

    ov_file_write_16(&ptr, &out_length_remaining,
                     OV_H16TOLE(opts->blockAlignmentBytes));

    ov_file_write_16(&ptr, &out_length_remaining,
                     OV_H16TOLE(opts->bitsPerSample));

    // updated with each chunk written
    memcpy(ptr, "data", 4);
    write_le32(ptr + 4, 0);

    ptr += 8;
    out_length_remaining -= 8;

    OV_ASSERT(0 == out_length_remaining);

    ov_buffer headers = {
        .start = out,
        .length = out_length,
    };

    const ssize_t bytes_written = ov_format_payload_write_chunk(f, &headers);

    if (0 > bytes_written) {

        return false;
    }

    *bytes_written_ptr = (size_t)bytes_written;

    return headers.length == (size_t)bytes_written;
}

/*----------------------------------------------------------------------------*/

static bool overwrite_size(ov_format *f, size_t offset, uint32_t size);

static void *create_data_writing(ov_format *f, ov_format_wav_options *opts) {

    wave_data *wdata = calloc(1, sizeof(wave_data));

    if (0 == wdata) {
        return 0;
    }

    if (0 == f) {
        ov_log_error("No lower layer");
        goto error;
    }

    OV_ASSERT(0 != wdata);

    wdata->magic_bytes = WAV_MAGIC_BYTES;

    if (0 == opts) {

        opts = &default_options;
    }

    /* Only PCM, with the numbers a reader accepts: no block size which
     * does not fit (our reader refuses it), no data rate which wraps in 32
     * bits, no float or A-law with a fmt chunk which lacks what these
     * formats require. A block size of 0 is calculated. */

    wdata->parameters = *opts;

    if (0 == wdata->parameters.blockAlignmentBytes) {

        uint64_t block = ((uint64_t)opts->channels * opts->bitsPerSample) / 8;
        wdata->parameters.blockAlignmentBytes =
            (UINT16_MAX < block) ? 0 : (uint16_t)block;
    }

    if (!pcm_parameters_valid(
            &wdata->parameters,
            (uint64_t)wdata->parameters.blockAlignmentBytes *
                wdata->parameters.samplerate_hz)) {

        ov_log_error("Cannot write WAV with these options");
        goto error;
    }

    /* The sizes in the headers are overwritten with each chunk written: a
     * lower layer which cannot overwrite (crypt e.g.) made a WAV of size 0
     * with each write reported as failed although written. A lower layer
     * without overwrite is refused before anything is written to it (the
     * headers written before were left in it). */
    internal const *lower = ov_format_i_internal(f);

    if ((0 == lower) || (0 == lower->overwrite)) {

        ov_log_error("Cannot write WAV on a lower layer which cannot "
                     "overwrite (%s)",
                     f->type ? f->type : "?");
        goto error;
    }

    if (!write_wav_headers(f, &wdata->parameters, &wdata->payload.offset)) {

        goto error;
    }

    /* One which has overwrite, but fails it: probed with the size written
     * just now (0), refused. */
    if (!overwrite_size(f, PAYLOAD_SIZE_OFFSET, 0)) {

        ov_log_error("Cannot write WAV on a lower layer which cannot "
                     "overwrite (%s)",
                     f->type ? f->type : "?");
        goto error;
    }

    wdata->payload.on_file = (FILE_TYPE == f->type);

    return wdata;

error:

    if (0 != wdata) {

        free(wdata);
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

static void *impl_create_data(ov_format *f, void *options) {

    if (OV_READ == f->mode) {

        return create_data_reading(f);
    }

    if (OV_WRITE == f->mode) {

        return create_data_writing(f, options);
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

static bool overwrite_size(ov_format *f, size_t offset, uint32_t size) {

    uint8_t octets[4] = {0};
    write_le32(octets, size);

    ov_buffer buf = {

        .start = octets,
        .length = sizeof(octets),

    };

    ssize_t written = ov_format_payload_overwrite(f, offset, &buf);

    return (0 <= written) && (buf.length == (size_t)written);
}

/*----------------------------------------------------------------------------*/

/**
 * Sets the sizes in the headers to what was written, not only when the
 * format is closed: a file of a recorder which crashed holds the sizes of
 * what it wrote.
 */
static bool update_sizes(ov_format *f, wave_data *wdata) {

    OV_ASSERT(0 != f);
    OV_ASSERT(0 != wdata);

    /* Writes beyond the maximum are refused before */
    OV_ASSERT(MAX_PAYLOAD_OCTETS >= wdata->payload.bytes_written);

    uint32_t payload_size = (uint32_t)wdata->payload.bytes_written;
    uint32_t pad = wdata->payload.pad_written ? 1 : 0;

    if ((!overwrite_size(f, PAYLOAD_SIZE_OFFSET, payload_size)) ||
        (!overwrite_size(f, MASTER_RIFF_SIZE_OFFSET,
                         RIFF_SIZE_WITHOUT_PAYLOAD + payload_size + pad))) {

        ov_log_error("Could not update the sizes in the WAV headers");
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool ready_data_write_nocheck(ov_format *f, wave_data *wdata) {

    OV_ASSERT(0 != f);
    OV_ASSERT(0 != wdata);

    /* A chunk of odd size is followed by a pad octet, which the RIFF size
     * counts, the size of the data chunk does not. */

    if ((0 != (wdata->payload.bytes_written & 0x01)) &&
        (!wdata->payload.pad_written)) {

        uint8_t pad = 0;

        ov_buffer buf = {
            .start = &pad,
            .length = 1,
        };

        if (1 != ov_format_payload_write_chunk(f, &buf)) {

            ov_log_error("Could not write the pad octet of the WAV data");
            return false;
        }

        wdata->payload.pad_written = true;
    }

    return update_sizes(f, wdata);
}

/*----------------------------------------------------------------------------*/

/* The audio is written, its sizes are not. Whoever got an error writes the
 * same audio again, it would be there twice: the failure is for good. */
static ssize_t sizes_failed(wave_data *wdata) {

    wdata->payload.failed = true;
    return -1;
}

/*----------------------------------------------------------------------------*/

/* A file larger than ov_format_open reads: told once - if the WAV is
 * written to a file directly, whose size are the octets of the WAV layer */
static void warn_reader_limit(wave_data *wdata) {

    const uint64_t file_octets = (uint64_t)wdata->payload.offset +
                                 (uint64_t)wdata->payload.bytes_written;

    if (!wdata->payload.on_file || wdata->payload.reader_limit_warned ||
        (OV_FORMAT_FILE_READ_MAX_OCTETS >= file_octets))
        return;

    wdata->payload.reader_limit_warned = true;

    ov_log_warning("WAV file written beyond %llu octets: ov_format_open "
                   "does not read it again",
                   (unsigned long long)OV_FORMAT_FILE_READ_MAX_OCTETS);
}

/*----------------------------------------------------------------------------*/

static ssize_t impl_write_chunk(ov_format *f, ov_buffer const *chunk,
                                void *data) {

    if (0 == f) {

        ov_log_error("No format to write to");
        goto error;
    }

    if ((0 == chunk) || (0 == chunk->start)) {

        ov_log_error("No chunk to write out");
        goto error;
    }

    wave_data *wdata = as_wave_data(data);

    if (0 == wdata) {
        ov_log_error("Expected wave format");
        goto error;
    }

    /* Refused before it is written: the file stays a valid WAV file, the
     * sizes never are what is left of them in 32 bits. */

    if (chunk->length > MAX_PAYLOAD_OCTETS - wdata->payload.bytes_written) {

        ov_log_error("WAV file full: %zu octets of audio, %zu more would "
                     "exceed the 32 bit sizes of WAV",
                     wdata->payload.bytes_written, chunk->length);
        goto error;
    }

    if (wdata->payload.failed) {

        ov_log_error("WAV not written: the sizes in its headers could not be "
                     "updated before");
        goto error;
    }

    if (0 == chunk->length) {
        return 0;
    }

    ov_buffer remainder = *chunk;
    ssize_t bytes_written = 0;

    if (wdata->payload.pad_written) {

        /* The format was readied (ov_format_get_memory e.g.) with audio of
         * odd size, whose pad octet is written: the audio continues in
         * it. */

        ov_buffer first = {.start = chunk->start, .length = 1};

        if (1 != ov_format_payload_overwrite(f,
                                             wdata->payload.offset +
                                                 wdata->payload.bytes_written,
                                             &first)) {
            goto error;
        }

        wdata->payload.pad_written = false;
        wdata->payload.bytes_written += 1;
        bytes_written = 1;

        remainder.start += 1;
        remainder.length -= 1;
    }

    if (0 < remainder.length) {

        ssize_t written = ov_format_payload_write_chunk(f, &remainder);

        if (0 > written) {

            const bool updated = update_sizes(f, wdata);

            /* The pad octet was written with audio and is counted in the
             * sizes: told as written, as a short write */
            if (0 < bytes_written)
                return updated ? bytes_written : sizes_failed(wdata);

            goto error;
        }

        wdata->payload.bytes_written += (size_t)written;
        bytes_written += written;
    }

    if (!update_sizes(f, wdata)) {
        return sizes_failed(wdata);
    }

    warn_reader_limit(wdata);

    return bytes_written;

error:

    return -1;
}

/*----------------------------------------------------------------------------*/

static ssize_t impl_overwrite(ov_format *f, size_t offset,
                              ov_buffer const *chunk, void *data) {

    wave_data *wdata = as_wave_data(data);

    if (0 == wdata) {

        ov_log_error("Require wave data");
        goto error;
    }

    if ((0 == chunk) || (offset > wdata->payload.bytes_written) ||
        (chunk->length > wdata->payload.bytes_written - offset) ||
        (wdata->payload.offset > SIZE_MAX - offset)) {

        ov_log_error("WAV overwrite offset/length out of payload bounds");
        goto error;
    }

    return ov_format_payload_overwrite(f, offset + wdata->payload.offset,
                                       chunk);

error:

    return -1;
}

/*----------------------------------------------------------------------------*/

static bool impl_ready_format(ov_format *f, void *data) {

    wave_data *wdata = as_wave_data(data);

    if ((0 == f) || (0 == wdata)) {

        goto error;
    }

    OV_ASSERT(0 != f);
    OV_ASSERT(0 != wdata);

    ov_format_mode mode = f->mode;

    if (OV_READ == mode) {

        return true;
    }

    if (OV_WRITE == mode) {

        return ready_data_write_nocheck(f, wdata) && !wdata->payload.failed;
    }

error:

    return false;
}

/*----------------------------------------------------------------------------*/

static bool impl_has_more_data(ov_format const *f, void *data) {

    /* Not only the lower layer is asked, which still has the chunks behind
     * the data chunk (LIST/INFO e.g.): behind the audio there is no more
     * data, for the WAV and each format stacked on it. */

    wave_data *wdata = as_wave_data(data);

    if ((0 == f) || (0 == wdata) || (OV_READ != f->mode)) {
        return false;
    }

    return (wdata->payload.bytes_read < wdata->payload.length_bytes) &&
           ov_format_has_more_data(f);
}

/*----------------------------------------------------------------------------*/

static void *impl_free_data(void *data) {

    wave_data *wdata = as_wave_data(data);

    if (0 == wdata)
        return data;

    free(wdata);

    return 0;
}

/*****************************************************************************
                                     PUBLIC
 ****************************************************************************/

bool ov_format_wav_install(ov_format_registry *registry) {

    ov_format_handler handler = {
        .next_chunk = impl_next_chunk,
        .write_chunk = impl_write_chunk,
        .overwrite = impl_overwrite,
        .ready_format = impl_ready_format,
        .create_data = impl_create_data,
        .free_data = impl_free_data,
        .has_more_data = impl_has_more_data,
    };

    return ov_format_registry_register_type(OV_FORMAT_WAV_TYPE_STRING, handler,
                                            registry);
}

/*----------------------------------------------------------------------------*/

bool ov_format_wav_get_header(ov_format *fmt, ov_format_wav_options *options) {

    if (0 == options) {

        ov_log_error("Require destination options, got 0 pointer");
        goto error;
    }

    wave_data *wdata = as_wave_data(ov_format_get_custom_data(fmt));

    if (0 == wdata) {

        ov_log_error("Expected to be called with wave format");
        goto error;
    }

    *options = wdata->parameters;

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_format_wav_has_more_data(ov_format const *fmt) {

    /* The wave format somewhere in the stack. The same as
     * ov_format_has_more_data(wav), which knows of the end of the audio
     * through the handler. */

    ov_format const *wav = ov_format_get(fmt, OV_FORMAT_WAV_TYPE_STRING);
    wave_data *wdata = as_wave_data(ov_format_get_custom_data(wav));

    if (0 == wdata) {

        ov_log_error("Expected to be called with wave format");
        return false;
    }

    return ov_format_has_more_data(wav);
}

/*----------------------------------------------------------------------------*/
