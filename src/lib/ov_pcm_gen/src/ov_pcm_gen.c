/***

  Copyright   2018, 2020    German Aerospace Center DLR e.V.,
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

 ***/
/**


  \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
  \date               2018-08-30

 **/
/*----------------------------------------------------------------------------*/
#include "../include/ov_pcm_gen.h"

#include <errno.h>
#include <fcntl.h>
#include <ov_arch/ov_arch_compile.h>
#include <ov_arch/ov_arch_math.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#include <ov_base/ov_config_keys.h>
#include <ov_value/ov_value.h>
#include <ov_base/ov_random.h>
#include <ov_base/ov_utils.h>

#include <ov_codec/ov_codec_factory.h>
#include <ov_amr_wb/ov_amr_wb_frame.h>
#include <ov_codec/ov_codec_amr_wb.h>
#include <ov_codec/ov_codec_g711.h>
#include <ov_codec/ov_codec_mp3.h>
#include <ov_codec/ov_codec_opus.h>
#include <ov_mp3/ov_mp3_frame.h>
#include <ov_codec/ov_codec_pcm16_signed.h>
#include <ov_pcm16s/ov_pcm_resampler.h>

/******************************************************************************
 *                               DATA STRUCTURE
 ******************************************************************************/

typedef struct internal_sinusoids internal_sinusoids;
typedef struct internal_white_noise internal_white_noise;
typedef struct internal_buffer internal_buffer;

typedef struct {

    ov_pcm_gen public;

    ov_pcm_gen_config config;

    /* Samples per frame, derived from config */
    size_t num_samples;

    union {
        internal_sinusoids *sinusoids;
        internal_white_noise *white_noise;
        internal_buffer *buffer;
        void *specific; /* Convenience */
    };

} internal_pcm_gen;

/*----------------------------------------------------------------------------*/

/* isfinite() is a macro which chooses by the size of its argument (float,
 * double, long double) wherever it is used: one place for doubles instead
 * of branches which are never taken at each of them. */
static bool is_finite(double value) {

    return isfinite(value);
}

/*----------------------------------------------------------------------------*/

static ov_buffer *create_frame_buffer(internal_pcm_gen const *pcm_gen) {

    const size_t length = pcm_gen->num_samples * sizeof(int16_t);

    ov_buffer *buffer = ov_buffer_create(length);

    if ((0 == buffer) || (0 == buffer->start) || (length > buffer->capacity)) {
        ov_log_error("Could not allocate frame of %zu bytes", length);
        return ov_buffer_free(buffer);
    }

    buffer->length = length;

    return buffer;
}

/*----------------------------------------------------------------------------*/

/* Keeps a phase within [0, 2 pi) - whatever its sign */
static double wrap_phase(double phase) {

    phase = fmod(phase, 2.0 * M_PI);

    if (0 > phase) {
        phase += 2.0 * M_PI;
    }

    return phase;
}

/******************************************************************************
 *                                 SINUSOIDS
 ******************************************************************************/

struct internal_sinusoids {

    ov_pcm_gen_sinusoids parameters;

    struct sinusoid_gen_state {
        double phase;
        double wobble_phase;
    } state;

    /* The phase step of frequency_hertz, reduced modulo 2 pi once: the
     * phase is wrapped with each sample, and fmod of a huge step (a huge
     * frequency at a low rate) is slow - some microseconds for each sample,
     * seconds for a long frame */
    double base_step;
    /* The phase step of frequency_disp_hertz (of the wobble), not reduced:
     * it is scaled by the sine of the wobble phase for each sample */
    double disp_step;
    /* The step of the wobble phase, reduced modulo 2 pi once as well (a
     * tiny period gives a huge one) */
    double wobble_step;

    bool wobble;
};

/*----------------------------------------------------------------------------*/

static internal_sinusoids *
create_internal_sinusoids(ov_pcm_gen_sinusoids const *params,
                          double sample_rate_hertz) {

    if ((!is_finite(params->frequency_hertz)) ||
        (!is_finite(params->wobble.period_secs)) ||
        (!is_finite(params->wobble.frequency_disp_hertz))) {
        ov_log_error("Invalid sinusoid parameters");
        return 0;
    }

    /* The step of the wobble (disp_step) is not reduced modulo 2 pi, it is
     * scaled for each sample: each sample wrapped a step of up to 1e297
     * (fmod is slow on that). Frequencies of more than a bound of rates are
     * refused, they are aliases of lower ones anyway. */
    const double max_hertz =
        OV_PCM_GEN_FREQUENCY_MAX_RATES * fabs(sample_rate_hertz);

    if ((!is_finite(max_hertz)) ||
        (fabs(params->frequency_hertz) > max_hertz) ||
        (fabs(params->wobble.frequency_disp_hertz) > max_hertz)) {
        ov_log_error("Sinusoid frequency beyond %g times the sample rate",
                     OV_PCM_GEN_FREQUENCY_MAX_RATES);
        return 0;
    }

    const double phase_per_hertz = 2.0 * M_PI / sample_rate_hertz;
    const double max_freq =
        fabs(params->frequency_hertz) + fabs(params->wobble.frequency_disp_hertz);

    if ((!is_finite(phase_per_hertz)) || (!is_finite(max_freq)) ||
        (!is_finite(phase_per_hertz * max_freq))) {
        ov_log_error("Sinusoid phase step overflows double");
        return 0;
    }

    bool wobble = (0 != params->wobble.period_secs) &&
                  (0 != params->wobble.frequency_disp_hertz);

    double wobble_step = 0;

    if (wobble) {
        wobble_step =
            2.0 * M_PI / (sample_rate_hertz * params->wobble.period_secs);
        if (!is_finite(wobble_step)) {
            ov_log_error("Sinusoid wobble period overflows double");
            return 0;
        }
    }

    internal_sinusoids *internal = calloc(1, sizeof(internal_sinusoids));

    if (0 == internal) {
        return 0;
    }

    internal->parameters = *params;
    internal->wobble = wobble;
    internal->base_step = wrap_phase(phase_per_hertz * params->frequency_hertz);
    internal->disp_step = phase_per_hertz * params->wobble.frequency_disp_hertz;
    internal->wobble_step = wrap_phase(wobble_step);

    return internal;
}

/*----------------------------------------------------------------------------*/

/* The step of the phase to the next sample (modulo 2 pi, not wrapped) */
static double next_phase_step(internal_pcm_gen *self) {

    internal_sinusoids *sinusoids = self->sinusoids;

    if (!sinusoids->wobble) {
        return sinusoids->base_step;
    }

    /* The frequency swings around frequency_hertz by up to
     * frequency_disp_hertz, once every period_secs */

    sinusoids->state.wobble_phase =
        wrap_phase(sinusoids->state.wobble_phase + sinusoids->wobble_step);

    return sinusoids->base_step +
           sinusoids->disp_step * sin(sinusoids->state.wobble_phase);
}

/*----------------------------------------------------------------------------*/

static ov_buffer *impl_generate_sinusoids(ov_pcm_gen *self) {

    if (0 == self) {
        ov_log_error("Called without ov_pcm_gen (0 pointer)");
        return 0;
    }

    internal_pcm_gen *pcm_gen = (internal_pcm_gen *)self;
    internal_sinusoids *internal = pcm_gen->sinusoids;

    ov_buffer *buffer = create_frame_buffer(pcm_gen);

    if (0 == buffer) {
        return 0;
    }

    int16_t *output = (int16_t *)buffer->start;

    double phase = internal->state.phase;

    for (size_t i = 0; i < pcm_gen->num_samples; i++) {

        /* Wrapped modulo 2 pi - whatever the step is */
        phase = wrap_phase(phase + next_phase_step(pcm_gen));
        output[i] = (int16_t)lround(sin(phase) * INT16_MAX);
    }

    internal->state.phase = phase;

    return buffer;
}

/*****************************************************************************
                                  WHITE NOISE
 ****************************************************************************/

struct internal_white_noise {
    uint16_t max_amplitude;
    /* State of a xorshift64* generator. Noise needs no CSPRNG, and one
     * CSPRNG call per sample stalled the caller for about 30 ms per second
     * of noise. */
    uint64_t state;
};

/*----------------------------------------------------------------------------*/

static uint32_t noise_next(internal_white_noise *wnoise) {

    uint64_t x = wnoise->state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    wnoise->state = x;

    /* The upper bits of xorshift64* are the good ones */
    return (uint32_t)((x * UINT64_C(0x2545F4914F6CDD1D)) >> 32);
}

/*----------------------------------------------------------------------------*/

static internal_white_noise *
create_internal_white_noise(ov_pcm_gen_white_noise const *params) {

    if (INT16_MAX < params->max_amplitude) {
        ov_log_error("Amplitude out of range");
        return 0;
    }

    internal_white_noise *wnoise = calloc(1, sizeof(internal_white_noise));

    if (0 == wnoise) {
        return 0;
    }

    wnoise->max_amplitude = params->max_amplitude;

    /* xorshift must not start at 0 - it would stay there */
    for (size_t attempt = 0; (0 == wnoise->state) && (attempt < 16);
         ++attempt) {
        wnoise->state = ov_random_uint64();
    }
    if (0 == wnoise->state) {
        wnoise->state = UINT64_C(0x9E3779B97F4A7C15);
    }

    return wnoise;
}

/*----------------------------------------------------------------------------*/

static ov_buffer *impl_generate_white_noise(ov_pcm_gen *self) {

    if (0 == self) {
        ov_log_error("Called without ov_pcm_gen (0 pointer)");
        return 0;
    }

    internal_pcm_gen *pcm_gen = (internal_pcm_gen *)self;

    const int32_t max_amplitude = pcm_gen->white_noise->max_amplitude;

    ov_buffer *buffer = create_frame_buffer(pcm_gen);

    if (0 == buffer) {
        return 0;
    }

    int16_t *output = (int16_t *)buffer->start;

    if (0 == max_amplitude) {
        memset(output, 0, buffer->length);
        return buffer;
    }

    /* 2 * max_amplitude + 1 values: -max_amplitude ... max_amplitude */
    const uint64_t range = 2 * (uint64_t)max_amplitude + 1;

    for (size_t i = 0; i < pcm_gen->num_samples; ++i) {
        uint64_t r = noise_next(pcm_gen->white_noise);
        int32_t rval = (int32_t)((r * range) >> 32);
        output[i] = (int16_t)(rval - max_amplitude);
    }

    return buffer;
}

/******************************************************************************
 *                              FROM_FILE GENERATOR
 ******************************************************************************/

struct internal_buffer {

    /* Decoded PCM16 in host byte order */
    int16_t *samples;
    size_t num_samples;
    size_t current_pos;
};

/*----------------------------------------------------------------------------*/

static internal_buffer *internal_buffer_free(internal_buffer *self) {

    if (0 != self) {
        free(self->samples);
        free(self);
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

/* The PCM of a file is decoded into a buffer of at most this size */
#define MAX_DECODED_BYTES ((size_t)128 * 1024 * 1024)

/* Maximum raw file size accepted for replay. No codec of ours which decodes
 * a whole file at once yields less than it gets: a file larger than the
 * buffer it is decoded into cannot be decoded. It was read nevertheless
 * (up to 512 MiB), and refused afterwards. */
#define MAX_REPLAY_FILE_BYTES MAX_DECODED_BYTES

/* The largest file the codec of `codec_config` (0: raw PCM16) decodes into
 * MAX_DECODED_BYTES. G.711 yields 2 bytes for each byte it gets: a file of
 * more than half of the buffer was read as a whole, and refused then.
 * Whatever else is assumed not to yield less than it gets. */
static size_t max_file_bytes(ov_value const *codec_config) {

    char const *codec =
        ov_value_get_string(ov_value_pointer_get(codec_config, "/" OV_KEY_CODEC));

    if ((0 != codec) && (0 == strcmp(codec, ov_codec_g711_id()))) {
        return MAX_REPLAY_FILE_BYTES / 2;
    }

    return MAX_REPLAY_FILE_BYTES;
}

/* Size of the buffer a file of `size` bytes is decoded into as a whole.
 * Those codecs (raw, pcm16_signed, G.711) yield at most twice their input.
 * MP3 and AMR-WB files are decoded frame by frame into a buffer which grows,
 * up to MAX_DECODED_BYTES. */
static size_t decode_capacity(size_t size) {

    if (size > (MAX_DECODED_BYTES / 2)) {
        return MAX_DECODED_BYTES;
    }

    return 2 * size;
}

/* The samples a resampler yields count against the same limit as the
 * decoded ones: at the highest ratio the resampler takes, a file became
 * about 2457 times of what was decoded, bounded by nothing but the
 * allocation failing. */
static bool resampled_samples_valid(ssize_t num_samples) {

    return (0 < num_samples) &&
           ((size_t)num_samples <= MAX_DECODED_BYTES / sizeof(int16_t));
}

/*----------------------------------------------------------------------------*/

/* *size is the size of the content returned, and left as it is if there
 * is none: it was the size of the file before the content was there, also
 * if it was never read. */
static uint8_t *read_file(char const *path, size_t max_size, size_t *size) {

    uint8_t *content = 0;
    size_t file_size = 0;

    if ((0 == path) || (0 == size)) {
        return 0;
    }

    /* O_NONBLOCK: opening a FIFO for reading waits for a writer - forever,
     * on the thread which creates the generator. Without the flag, open
     * waited there before the check below (no regular file) could refuse
     * the FIFO. */
    int open_flags = O_RDONLY | O_NONBLOCK | O_CLOEXEC;
#ifdef O_NOFOLLOW
    open_flags |= O_NOFOLLOW;
#endif
    int fd = open(path, open_flags);

    if (0 > fd) {
        char errbuf[128] = {0};
        ov_log_error("Could not open file %s: %s", path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        goto error;
    }

    struct stat fstate = {0};

    if ((0 != fstat(fd, &fstate)) || (!S_ISREG(fstate.st_mode))) {
        ov_log_error("Not a regular file: %s", path);
        goto error;
    }

    /* A regular file: reads as it did before */
    int fd_flags = fcntl(fd, F_GETFL);

    if ((0 > fd_flags) || (0 != fcntl(fd, F_SETFL, fd_flags & ~O_NONBLOCK))) {
        ov_log_error("Could not set file %s to blocking", path);
        goto error;
    }

    if ((0 >= fstate.st_size) ||
        ((uint64_t)fstate.st_size > max_size)) {
        ov_log_error("File empty or too large: %s", path);
        goto error;
    }

    file_size = (size_t)fstate.st_size;
    content = calloc(1, file_size);

    if (0 == content) {
        goto error;
    }

    for (size_t done = 0; done < file_size;) {

        ssize_t bytes = read(fd, content + done, file_size - done);

        if ((0 > bytes) && (EINTR == errno)) {
            continue;
        }

        if (0 >= bytes) {
            char errbuf[128] = {0};
            ov_log_error("Could not read entire file %s: %s", path,
                         (0 == bytes)
                             ? "truncated"
                             : ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
            goto error;
        }

        done += (size_t)bytes;
    }

    close(fd);

    *size = file_size;
    return content;

error:

    if (-1 < fd) {
        close(fd);
    }

    free(content);

    return 0;
}

/*----------------------------------------------------------------------------*/

/* How a file is split into what the codec decodes at once: the codecs
 * decode payloads of RTP, not files */
typedef enum {

    FILE_AS_A_WHOLE, // raw, pcm16_signed, G.711: no frames
    FILE_MP3,        // MP3 frames, maybe behind ID3v2 tags
    FILE_AMR_WB,     // storage format of RFC 4867 5.3
    FILE_OPUS        // packets need a container (Ogg): not supported

} file_format;

static file_format file_format_of(ov_value const *codec_config) {

    char const *codec = ov_value_get_string(
        ov_value_pointer_get(codec_config, "/" OV_KEY_CODEC));

    if (0 == codec) return FILE_AS_A_WHOLE;
    if (0 == strcmp(codec, ov_codec_mp3_id())) return FILE_MP3;
    if (0 == strcmp(codec, ov_codec_amr_wb_id())) return FILE_AMR_WB;
    if (0 == strcmp(codec, ov_codec_opus_id())) return FILE_OPUS;

    return FILE_AS_A_WHOLE;
}

/*----------------------------------------------------------------------------*/

#define AMR_WB_MAGIC "#!AMR-WB\n"
#define AMR_WB_MAGIC_OCTETS (sizeof(AMR_WB_MAGIC) - 1)

/* @return octets of the ID3v2 tags content starts with, 0 if none */
static size_t id3v2_octets(uint8_t const *content, size_t size) {

    size_t pos = 0;

    while ((10 <= size - pos) && (0 == memcmp(content + pos, "ID3", 3))) {

        uint8_t const *tag = content + pos;

        if ((0xff == tag[3]) || (0xff == tag[4]) || (0x80 & tag[6]) ||
            (0x80 & tag[7]) || (0x80 & tag[8]) || (0x80 & tag[9])) {
            break;
        }

        // the size is "sync safe": 7 bits of each octet, without the header
        size_t octets = 10 + (((size_t)tag[6] << 21) | ((size_t)tag[7] << 14) |
                              ((size_t)tag[8] << 7) | (size_t)tag[9]);

        // a footer
        if (0x10 & tag[5]) octets += 10;

        if (octets > size - pos) return size;

        pos += octets;
    }

    return pos;
}

/*----------------------------------------------------------------------------*/

/* The PCM of a file, decoded frame by frame */
typedef struct {

    uint8_t *data;
    size_t octets;
    size_t capacity;
    bool exceeded; // a frame did not fit within the limit

} decoded_pcm;

/* Most PCM of a file, a variable for the tests only */
static size_t g_max_decoded_bytes = MAX_DECODED_BYTES;

/* Whether a payload decodes with all the space a frame may need. The
 * decoding failed already: what the codec keeps of it is of no use. */
static bool frame_decodes(ov_codec *codec, uint64_t seq, uint8_t const *data,
                          size_t length) {

    uint8_t *scratch = malloc(OV_CODEC_MAX_DECODED_OCTETS);
    if (0 == scratch) return false;

    int32_t octets = codec->decode(codec, seq, data, length, scratch,
                                   OV_CODEC_MAX_DECODED_OCTETS);
    free(scratch);

    return (0 <= octets) && ((size_t)octets <= OV_CODEC_MAX_DECODED_OCTETS) &&
           (0 == (size_t)octets % sizeof(int16_t));
}

/* Decodes one payload behind what is decoded already */
static bool decode_payload(ov_codec *codec, uint64_t seq, uint8_t const *data,
                           size_t length, decoded_pcm *pcm) {

    size_t wanted = pcm->octets + OV_CODEC_MAX_DECODED_OCTETS;
    bool limited = (wanted > g_max_decoded_bytes);
    if (limited) wanted = g_max_decoded_bytes;

    if (wanted > pcm->capacity) {

        size_t capacity = (0 == pcm->capacity) ? wanted : 2 * pcm->capacity;
        if (capacity < wanted) capacity = wanted;
        if (capacity > g_max_decoded_bytes) capacity = g_max_decoded_bytes;

        uint8_t *grown = realloc(pcm->data, capacity);
        if (0 == grown) return false;

        pcm->data = grown;
        pcm->capacity = capacity;
    }

    int32_t octets = codec->decode(codec, seq, data, length,
                                   pcm->data + pcm->octets,
                                   pcm->capacity - pcm->octets);

    if ((0 > octets) || ((size_t)octets > pcm->capacity - pcm->octets) ||
        (0 != (size_t)octets % sizeof(int16_t))) {

        // with less space than a frame may need: the limit, if the frame
        // decodes with the space it may need, a damaged frame otherwise
        if (limited && frame_decodes(codec, seq, data, length)) {
            pcm->exceeded = true;
            ov_log_error("Decoded PCM of the file exceeds the limit of %zu "
                         "octets at frame %" PRIu64,
                         g_max_decoded_bytes, seq);
        }

        return false;
    }

    pcm->octets += (size_t)octets;
    return true;
}

/*----------------------------------------------------------------------------*/

/* MP3 frame by frame. What is no frame (e.g. an ID3v1 tag at the end) is
 * skipped, and so is a frame of another sample rate or channels than the
 * first one: the codec is set up for the first one and refuses others. Such
 * a frame is a false sync within a tag, or the start of another file which
 * was appended. */
static bool decode_mp3(ov_codec *codec, uint8_t const *content, size_t size,
                       decoded_pcm *pcm) {

    size_t pos = id3v2_octets(content, size);
    uint64_t seq = 0;

    ov_mp3_frame first = {0};

    while (pos < size) {

        ov_mp3_frame frame = {0};

        if (!ov_mp3_frame_parse(content + pos, size - pos, &frame)) {
            ++pos;
            continue;
        }

        if (0 == seq) {
            first = frame;
        }

        if ((frame.sample_rate_hertz != first.sample_rate_hertz) ||
            (frame.channels != first.channels)) {
            ++pos;
            continue;
        }

        if (!decode_payload(codec, seq++, content + pos, frame.octets, pcm)) {
            if (!pcm->exceeded)
                ov_log_error("Could not decode MP3 frame %" PRIu64
                             " at octet %zu",
                             seq - 1, pos);
            return false;
        }

        pos += frame.octets;
    }

    return 0 < seq;
}

/*----------------------------------------------------------------------------*/

/* AMR-WB frame by frame: each frame of the file becomes an octet aligned
 * payload (RFC 4867 4.4) of one frame */
static bool decode_amr_wb(ov_codec *codec, uint8_t const *content,
                          size_t size, decoded_pcm *pcm) {

    if ((size < AMR_WB_MAGIC_OCTETS) ||
        (0 != memcmp(content, AMR_WB_MAGIC, AMR_WB_MAGIC_OCTETS))) {
        ov_log_error("No AMR-WB file: it does not start with #!AMR-WB");
        return false;
    }

    size_t pos = AMR_WB_MAGIC_OCTETS;
    uint64_t seq = 0;

    while (pos < size) {

        const uint8_t header = content[pos];
        const size_t octets = ov_amr_wb_frame_octets((header >> 3) & 0x0f);

        if ((0 == octets) || (octets > size - pos)) {
            ov_log_error("AMR-WB file damaged at octet %zu", pos);
            return false;
        }

        uint8_t payload[2 + OV_AMR_WB_MAX_FRAME_OCTETS] = {0};

        payload[0] = 0xf0;            // no mode request
        payload[1] = header & 0x7c;   // the last frame | type | quality
        memcpy(payload + 2, content + pos + 1, octets - 1);

        if (!decode_payload(codec, seq++, payload, octets + 1, pcm)) {
            if (!pcm->exceeded)
                ov_log_error("Could not decode AMR-WB frame at octet %zu",
                             pos);
            return false;
        }

        pos += octets;
    }

    return 0 < seq;
}

/*----------------------------------------------------------------------------*/

/* The configuration of the codec for a file of `format`: what the file
 * tells wins. @returns a new value, 0 if there is none to change. */
static ov_value *codec_config_for_file(file_format format,
                                       ov_value const *codec_config,
                                       uint8_t const *content, size_t size) {

    ov_value *config = 0;

    if (FILE_MP3 == format) {

        size_t pos = id3v2_octets(content, size);
        ov_mp3_frame frame = {0};

        while ((pos < size) &&
               (!ov_mp3_frame_parse(content + pos, size - pos, &frame))) {
            ++pos;
        }

        if (pos >= size) return 0;

        if (!ov_value_copy((void **)&config, codec_config) ||
            !ov_codec_parameters_set_sample_rate_hertz(
                config, frame.sample_rate_hertz) ||
            !ov_codec_parameters_set_channels(config, frame.channels)) {
            return ov_value_free(config);
        }

    } else if (FILE_AMR_WB == format) {

        ov_value *align = ov_value_true();

        if (!ov_value_copy((void **)&config, codec_config) ||
            !ov_value_object_set(config, OV_CODEC_AMR_WB_KEY_OCTET_ALIGN,
                                 align)) {
            ov_value_free(align);
            return ov_value_free(config);
        }
    }

    return config;
}

/*----------------------------------------------------------------------------*/

/* Input samples resampled at once: whatever the length of the file, the
 * work of one call of the resampler stays small */
#define RESAMPLE_CHUNK_SAMPLES ((size_t)4096)

/**
 * Resamples a whole file in chunks with the streaming resampler: it keeps
 * the end of a chunk for the next one, the chunks are one signal. The
 * stateless resampler refuses signals of more than some seconds, for it
 * calculates each coefficient anew.
 *
 * As with ov_pcm_16_resample_uncached(), there are round(num_samples * to /
 * from) samples, without delay: the delay of the stream (to within half an
 * output sample) is dropped from its start, and silence behind the file
 * flushes its end.
 */
static bool resample_file(double from_hertz, double to_hertz,
                          int16_t const *in, size_t num_samples,
                          int16_t **out, size_t *num_out) {

    bool ok = false;

    static int16_t const silence[RESAMPLE_CHUNK_SAMPLES] = {0};

    int16_t *resampled = 0;
    int16_t *chunk_out = 0;
    size_t chunk_capacity = 0;

    ov_pcm_16_resampler *resampler =
        ov_pcm_16_resampler_create(from_hertz, to_hertz);

    if (0 == resampler) {
        ov_log_error("Cannot resample the file from %f Hz to %f Hz",
                     from_hertz, to_hertz);
        goto finish;
    }

    const double required_d = round((double)num_samples * to_hertz / from_hertz);
    const size_t max_samples = g_max_decoded_bytes / sizeof(int16_t);

    if ((!isfinite(required_d)) || (!(required_d <= (double)max_samples)) ||
        (!resampled_samples_valid((ssize_t)required_d))) {
        ov_log_error("Resampling the file yields nothing or too much: "
                     "%.0f samples",
                     required_d);
        goto finish;
    }

    const size_t required = (size_t)required_d;

    // the output samples the stream is delayed by
    const size_t skip = (size_t)round(
        (double)ov_pcm_16_resampler_delay_samples(resampler) * to_hertz /
        from_hertz);

    resampled = calloc(required, sizeof(int16_t));
    if (0 == resampled) goto finish;

    size_t produced = 0; // output samples of the stream, skipped ones too
    size_t pos = 0;      // input samples fed

    while (produced < skip + required) {

        // behind the file, silence flushes what the filter still holds
        int16_t const *chunk = silence;
        size_t length = RESAMPLE_CHUNK_SAMPLES;

        if (pos < num_samples) {
            chunk = in + pos;
            length = OV_MIN(RESAMPLE_CHUNK_SAMPLES, num_samples - pos);
        }

        ssize_t due = ov_pcm_16_resample(resampler, chunk, length, 0, 0);
        if (0 > due) goto resample_error;

        // with room for one sample at least: a chunk which yields none is
        // taken as well then, and kept for the next one
        size_t wanted = OV_MAX((size_t)due, (size_t)1);

        if (wanted > chunk_capacity) {
            int16_t *grown = realloc(chunk_out, wanted * sizeof(int16_t));
            if (0 == grown) goto finish;
            chunk_out = grown;
            chunk_capacity = wanted;
        }

        ssize_t got = ov_pcm_16_resample(resampler, chunk, length, chunk_out,
                                         chunk_capacity);

        if (due != got) goto resample_error;

        // whichever output samples lie within [skip, skip + required)
        for (size_t i = 0; i < (size_t)got; ++i) {
            size_t index = produced + i;
            if ((index >= skip) && (index - skip < required)) {
                resampled[index - skip] = chunk_out[i];
            }
        }

        produced += (size_t)got;
        pos += length;

        // a chunk of silence yields at least one sample at any ratio
        if ((silence == chunk) && (0 == got)) goto finish;
    }

    *out = resampled;
    *num_out = required;
    resampled = 0;
    ok = true;
    goto finish;

resample_error:

    ov_log_error("Could not resample the file from %f Hz to %f Hz", from_hertz,
                 to_hertz);

finish:

    free(resampled);
    free(chunk_out);
    resampler = ov_pcm_16_resampler_free(resampler);

    return ok;
}

/*----------------------------------------------------------------------------*/

/**
 * Decodes `size` bytes of `content` into `internal`, resampled from the rate
 * of the codec to `sample_rate_hertz`.
 *
 * owned_content: 0, or where `content` is kept by the caller. It is freed
 * (and set to 0) as soon as it is decoded, before the resampling: the file,
 * the decoded and the resampled samples were all held at once.
 */
static bool decode_file_freeing(internal_buffer *internal,
                                uint8_t const *content, size_t size,
                                ov_value const *codec_config,
                                double sample_rate_hertz, bool resample,
                                uint8_t **owned_content) {

    bool ok = false;

    ov_codec_factory *factory = 0;
    ov_codec *codec = 0;
    ov_value *file_config = 0;

    int16_t *decoded = 0;
    const file_format format = file_format_of(codec_config);

    if (FILE_OPUS == format) {
        ov_log_error("Opus files are not supported: Opus packets need a "
                     "container (like Ogg) to be split, which is not read");
        goto finish;
    }

    if ((0 == content) || (0 == size) ||
        (size > max_file_bytes(codec_config))) {
        ov_log_error("File size out of bounds for codec decoding: %zu", size);
        goto finish;
    }

    file_config = codec_config_for_file(format, codec_config, content, size);

    if ((FILE_AS_A_WHOLE != format) && (0 == file_config)) {
        ov_log_error("No frame found in the file");
        goto finish;
    }

    if (0 != file_config) codec_config = file_config;

    factory = ov_codec_factory_create_standard();
    codec = ov_codec_factory_get_codec_from_value(factory, codec_config, 0);

    if (0 == codec) {
        ov_log_error("Could not create codec for the file");
        goto finish;
    }

    /* The samples of both channels were replayed one after the other: noise at
     * half of the speed */
    // (only some codecs know their channels, the others do with the parameter)
    if ((1 < ov_codec_get_channels(codec)) ||
        (1 != ov_codec_parameters_get_channels(codec_config))) {
        ov_log_error("Files of one channel only are supported");
        goto finish;
    }

    /* The codec as it is - without the resampling to the default rate of
     * ov_codec_decode */
    int32_t decoded_bytes = -1;
    size_t capacity = 0;

    if (FILE_AS_A_WHOLE == format) {

        capacity = decode_capacity(size);
        decoded = calloc(1, capacity);

        if (0 == decoded) {
            goto finish;
        }

        decoded_bytes = codec->decode(codec, 0, content, size,
                                      (uint8_t *)decoded, capacity);

    } else {

        /* The codecs decode payloads of RTP of some frames: a file is
         * split into its frames */
        decoded_pcm pcm = {0};

        bool done = (FILE_MP3 == format)
                        ? decode_mp3(codec, content, size, &pcm)
                        : decode_amr_wb(codec, content, size, &pcm);

        decoded = (int16_t *)pcm.data;
        capacity = pcm.capacity;

        if (done && (pcm.octets <= INT32_MAX)) {
            decoded_bytes = (int32_t)pcm.octets;
        }
    }

    if ((0 != owned_content) && (content == *owned_content)) {
        free(*owned_content);
        *owned_content = 0;
        content = 0;
    }

    if ((0 >= decoded_bytes) || ((size_t)decoded_bytes > capacity) ||
        (0 != (size_t)decoded_bytes % sizeof(int16_t))) {
        ov_log_error("Could not decode the file: %" PRIi32, decoded_bytes);
        goto finish;
    }

    size_t num_samples = (size_t)decoded_bytes / sizeof(int16_t);

    const double codec_rate = (double)ov_codec_get_samplerate_hertz(codec);

    if (resample && (codec_rate != sample_rate_hertz)) {

        int16_t *resampled = 0;

        if (!resample_file(codec_rate, sample_rate_hertz, decoded,
                           num_samples, &resampled, &num_samples)) {
            goto finish;
        }

        free(decoded);
        decoded = resampled;
    }

    internal->samples = decoded;
    internal->num_samples = num_samples;
    decoded = 0;

    ok = true;

finish:

    free(decoded);
    codec = ov_codec_free(codec);
    factory = ov_codec_factory_free(factory);
    file_config = ov_value_free(file_config);

    return ok;
}

/*----------------------------------------------------------------------------*/

static internal_buffer *
create_internal_buffer(ov_pcm_gen_from_file const *config,
                       double sample_rate_hertz) {

    internal_buffer *internal = 0;
    uint8_t *content = 0;
    ov_value *default_config = 0;

    if (0 == config->file_name) {
        ov_log_error("No file name given");
        goto error;
    }

    size_t size = 0;
    content = read_file(config->file_name,
                        max_file_bytes(config->codec_config), &size);

    if (0 == content) {
        goto error;
    }

    internal = calloc(1, sizeof(internal_buffer));

    if (0 == internal) {
        goto error;
    }

    ov_value const *codec_config = config->codec_config;

    if (0 == codec_config) {

        /* Raw PCM16 big endian at the rate of the generator */

        char codec_config_str[256] = {0};
        snprintf(codec_config_str, sizeof(codec_config_str), "{\"%s\":\"%s\"}",
                 OV_KEY_CODEC, ov_codec_pcm16_signed_id());

        default_config = ov_value_json_parse(codec_config_str,
                                                   strlen(codec_config_str), ov_value_config_default(), NULL);
        codec_config = default_config;

        if (0 == codec_config) {
            goto error;
        }
    }

    if (!decode_file_freeing(internal, content, size, codec_config,
                             sample_rate_hertz, 0 != config->codec_config,
                             &content)) {
        goto error;
    }

    free(content);
    default_config = ov_value_free(default_config);

    return internal;

error:

    free(content);
    default_config = ov_value_free(default_config);

    return internal_buffer_free(internal);
}

/*----------------------------------------------------------------------------*/

static ov_buffer *impl_generate_buffer(ov_pcm_gen *self) {

    if (0 == self) {
        ov_log_error("No self (0 pointer)");
        return 0;
    }

    internal_pcm_gen *pcm_gen = (internal_pcm_gen *)self;
    internal_buffer *internal = pcm_gen->buffer;

    ov_buffer *buffer = create_frame_buffer(pcm_gen);

    if (0 == buffer) {
        return 0;
    }

    int16_t *output = (int16_t *)buffer->start;

    /* There is at least one sample, see create_internal_buffer */
    size_t pos = internal->current_pos;

    for (size_t i = 0; i < pcm_gen->num_samples; ++i) {

        if (internal->num_samples <= pos) {
            pos = 0;
        }

        output[i] = internal->samples[pos++];
    }

    internal->current_pos = pos;

    return buffer;
}

/******************************************************************************
 *                                 INTERFACE
 ******************************************************************************/

static void *impl_free(void *self) {

    if (0 == self)
        return 0;

    internal_pcm_gen *internal = self;

    if (impl_generate_buffer == internal->public.generate_frame) {
        internal->buffer = internal_buffer_free(internal->buffer);
    } else {
        /* sinusoids and white noise are a single allocation each */
        free(internal->specific);
    }

    free(internal);

    return 0;
}

/******************************************************************************
 *                              PUBLIC FUNCTIONS
 ******************************************************************************/

/* Frames beyond this are refused - 10 s at 192 kHz */
#define MAX_FRAME_SAMPLES ((size_t)1920000)

ov_pcm_gen *ov_pcm_gen_create(ov_pcm_gen_type type,
                              ov_pcm_gen_config parameters,
                              void *restrict specific) {

    internal_pcm_gen *internal = 0;
    void *internal_params = 0;
    ov_buffer *(*generate)(ov_pcm_gen *self) = 0;

    if (0 == specific) {
        ov_log_error("No specific given (0 pointer)");
        goto error;
    }

    if ((!is_finite(parameters.sample_rate_hertz)) ||
        (0 >= parameters.sample_rate_hertz) ||
        (0 == parameters.frame_length_usecs)) {
        ov_log_error("Invalid sample rate or frame length");
        goto error;
    }

    const double num_samples_d =
        round((double)parameters.frame_length_usecs *
              parameters.sample_rate_hertz / 1000000.0);

    if ((!is_finite(num_samples_d)) || (1 > num_samples_d) ||
        ((double)MAX_FRAME_SAMPLES < num_samples_d)) {
        ov_log_error("Frame of %f samples - must be between 1 and %zu",
                     num_samples_d, MAX_FRAME_SAMPLES);
        goto error;
    }

    switch (type) {

    case OV_SINUSOIDS:

        internal_params =
            create_internal_sinusoids(specific, parameters.sample_rate_hertz);
        generate = impl_generate_sinusoids;
        break;

    case OV_WHITE_NOISE:

        internal_params = create_internal_white_noise(specific);
        generate = impl_generate_white_noise;
        break;

    case OV_FROM_FILE:

        internal_params =
            create_internal_buffer(specific, parameters.sample_rate_hertz);
        generate = impl_generate_buffer;
        break;

    default:

        ov_log_error("Unknown type %i", (int)type);
        goto error;
    }

    if (0 == internal_params)
        goto error;

    internal = calloc(1, sizeof(internal_pcm_gen));

    if (0 == internal)
        goto error;

    *internal = (internal_pcm_gen){
        .public.generate_frame = generate,
        .public.free = impl_free,
        .config = parameters,
        .num_samples = (size_t)num_samples_d,
        .specific = internal_params,
    };

    return (ov_pcm_gen *)internal;

error:

    if (impl_generate_buffer == generate) {
        internal_buffer_free(internal_params);
    } else {
        free(internal_params);
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

ov_pcm_gen *ov_pcm_gen_free(ov_pcm_gen *generator) {

    if ((0 == generator) || (0 == generator->free)) {
        return 0;
    }

    return generator->free(generator);
}

/*----------------------------------------------------------------------------*/

ov_buffer *ov_pcm_gen_generate_frame(ov_pcm_gen *generator) {

    if ((0 == generator) || (0 == generator->generate_frame)) {
        return 0;
    }

    return generator->generate_frame(generator);
}

/*----------------------------------------------------------------------------*/

bool ov_pcm_gen_config_print(FILE *out, ov_pcm_gen_config const *config,
                             size_t indentation_level) {

    if (INT_MAX < indentation_level) {
        return false;
    }

    if (0 == out) {
        return false;
    }

    if (0 == config) {
        fprintf(out, "(NULL POINTER)");
        return false;
    }

    int indent = (int)indentation_level;

    if (0 > fprintf(out,
                    "%*sSample rate (Hz): %f    Frame length(usec): %" PRIu64
                    "\n",
                    indent, "", config->sample_rate_hertz,
                    config->frame_length_usecs)) {
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/
