/***
        ------------------------------------------------------------------------

        Copyright 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_codec_interop.c

        Tool of the interoperability tests of ov_mp3 and ov_amr_wb (see
        codec_interop.py): it runs the codecs of openvocs on files, creates
        the signals and compares what was decoded. The other MP3
        implementations are programs (lame, mpg123), the other AMR-WB ones
        are libraries, linked if OV_INTEROP_AMR_REF is defined
        (vo-amrwbenc, opencore-amrwb).

            ov_codec_interop signal <kind> <rate> <channels> <wav>... <out>
            ov_codec_interop mp3-encode <rate> <channels> <kbps> <in> <out>
            ov_codec_interop mp3-decode <in> <out>
            ov_codec_interop amr-encode ov|ref <mode>|all <dtx> <in> <out>
            ov_codec_interop amr-decode ov|ref <in> <out>
            ov_codec_interop amr-ref
            ov_codec_interop compare <reference> <test> <channels>
                                     <lag>|auto <rate>
            ov_codec_interop levels <reference> <test> <rate>

        PCM is signed 16 bit, of the byte order of the machine, interleaved,
        without header. compare reads a file whose name ends with .f32 as
        32 bit floating point instead (what mpg123 writes without rounding).
        AMR-WB is in the storage format of RFC 4867 5. With `all` the mode
        changes every 5 frames.

        Exit 1 if something fails, 2 for wrong arguments, 3 if the other
        AMR-WB implementations were not linked.

        ------------------------------------------------------------------------
*/
#include <ov_amr_wb/ov_amr_wb_decoder.h>
#include <ov_amr_wb/ov_amr_wb_encoder.h>
#include <ov_mp3/ov_mp3_decoder.h>
#include <ov_mp3/ov_mp3_encoder.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef OV_INTEROP_AMR_REF
#include <opencore-amrwb/dec_if.h>
#include <vo-amrwbenc/enc_if.h>
#endif

#define PI 3.14159265358979323846

static const char AMR_WB_MAGIC[] = "#!AMR-WB\n";
#define AMR_WB_MAGIC_OCTETS (sizeof(AMR_WB_MAGIC) - 1)

/*----------------------------------------------------------------------------*/

static void *read_file(const char *path, size_t *size) {

    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "cannot read %s\n", path);
        return NULL;
    }

    uint8_t *data = NULL;
    size_t len = 0, cap = 0;
    uint8_t chunk[65536];
    size_t n = 0;

    while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) {
        if (len + n > cap) {
            cap = 2 * (len + n);
            uint8_t *grown = realloc(data, cap);
            if (!grown) {
                free(data);
                fclose(f);
                return NULL;
            }
            data = grown;
        }
        memcpy(data + len, chunk, n);
        len += n;
    }

    fclose(f);

    if (!data)
        data = calloc(1, 1);
    *size = len;
    return data;
}

/*----------------------------------------------------------------------------*/

static bool write_file(const char *path, const void *data, size_t size) {

    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "cannot write %s\n", path);
        return false;
    }

    const bool ok = (size == fwrite(data, 1, size, f));
    return (0 == fclose(f)) && ok;
}

/*----------------------------------------------------------------------------*/

static int16_t to_int16(double value) {

    if (value > 32767.0)
        return 32767;
    if (value < -32768.0)
        return -32768;
    return (int16_t)lrint(value);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      Signals
 *
 *      ------------------------------------------------------------------------
 */

/* The samples of a WAV file with 16 bit and 1 channel, as the ones of
 * test/audio_samples. The files are little endian. */
static double *read_wav(const char *path, size_t *samples, uint32_t *rate) {

    size_t size = 0;
    uint8_t *data = read_file(path, &size);
    double *out = NULL;

    if (!data || (size < 12) || (0 != memcmp(data, "RIFF", 4)) ||
        (0 != memcmp(data + 8, "WAVE", 4))) {
        goto done;
    }

    size_t pos = 12;
    bool pcm16_mono = false;

    while (pos + 8 <= size) {

        const size_t len =
            (size_t)data[pos + 4] | ((size_t)data[pos + 5] << 8) |
            ((size_t)data[pos + 6] << 16) | ((size_t)data[pos + 7] << 24);
        const uint8_t *chunk = data + pos + 8;

        if (len > size - pos - 8)
            break;

        if ((0 == memcmp(data + pos, "fmt ", 4)) && (len >= 16)) {

            pcm16_mono = (1 == chunk[0]) && (0 == chunk[1]) &&
                         (1 == chunk[2]) && (16 == chunk[14]);
            *rate = (uint32_t)chunk[4] | ((uint32_t)chunk[5] << 8) |
                    ((uint32_t)chunk[6] << 16) | ((uint32_t)chunk[7] << 24);

        } else if ((0 == memcmp(data + pos, "data", 4)) && pcm16_mono) {

            *samples = len / 2;
            out = calloc(*samples + 1, sizeof(double));
            for (size_t i = 0; out && (i < *samples); ++i) {
                out[i] =
                    (int16_t)(uint16_t)(chunk[2 * i] | (chunk[2 * i + 1] << 8));
            }
            break;
        }

        pos += 8 + len + (len & 1);
    }

done:
    if (!out)
        fprintf(stderr, "%s: no WAV with 16 bit and 1 channel\n", path);
    free(data);
    return out;
}

/*----------------------------------------------------------------------------*/

/* A sinc within a Kaiser window, which ends at `half` */
static double kernel(double x, double cutoff, double half) {

    static const double beta = 9.0;

    if (fabs(x) >= half)
        return 0;

    /* I0 without its scale, which is the same for all x: resample divides
     * by the sum of the weights. The series is exact enough after 25 terms. */
    const double arg = beta * sqrt(1.0 - (x / half) * (x / half));
    double bessel = 1.0;
    double term = 1.0;

    for (int k = 1; k < 25; ++k) {
        term *= (arg / (2.0 * k)) * (arg / (2.0 * k));
        bessel += term;
    }

    const double t = PI * cutoff * x;
    const double sinc = (fabs(t) < 1e-9) ? 1.0 : sin(t) / t;

    return sinc * bessel;
}

/* Another sample rate: band limited to 0.45 of the lower one of the rates */
static double *resample(const double *in, size_t in_samples, uint32_t in_rate,
                        uint32_t out_rate, size_t *out_samples) {

    const double ratio = (double)in_rate / (double)out_rate;
    const double cutoff = (ratio > 1.0) ? 0.9 / ratio : 0.9;
    const double half = 16.0 / cutoff;

    *out_samples = (size_t)((double)in_samples / ratio);
    double *out = calloc(*out_samples + 1, sizeof(double));
    if (!out)
        return NULL;

    for (size_t n = 0; n < *out_samples; ++n) {

        const double centre = (double)n * ratio;
        long from = (long)ceil(centre - half);
        long to = (long)floor(centre + half);
        if (from < 0)
            from = 0;
        if (to >= (long)in_samples)
            to = (long)in_samples - 1;

        double sum = 0;
        double weights = 0;
        for (long i = from; i <= to; ++i) {
            const double weight = kernel((double)i - centre, cutoff, half);
            sum += in[i] * weight;
            weights += weight;
        }
        out[n] = (0 != weights) ? sum / weights : 0;
    }

    return out;
}

/*----------------------------------------------------------------------------*/

/* The numbers of a linear congruential generator: the same noise everywhere */
static double noise(uint32_t *state) {

    *state = *state * 1664525u + 1013904223u;
    return ((double)(*state >> 8) / 8388608.0) - 1.0;
}

/*----------------------------------------------------------------------------*/

/*
 * 4 s of a signal, which starts and ends with 0.1 s of silence:
 *
 * speech  the WAV files, one for each channel, at the sample rate asked for
 * tones   400 Hz, 1 kHz and 0.31 of the sample rate (0.11 in the 2nd channel)
 * sweep   50 Hz to 0.45 of the sample rate, the other way round in the 2nd
 *         channel
 * noise   white noise at -20 dB, independent in the channels
 * pauses  speech and silence of 1 s each, with noise at -60 dB (for DTX)
 */
static int cmd_signal(int argc, char **argv) {

    if (argc < 5)
        return 2;

    const char *kind = argv[0];
    const uint32_t rate = (uint32_t)atoi(argv[1]);
    const size_t channels = (size_t)atoi(argv[2]);
    const char *out_path = argv[argc - 1];
    const bool speech = (0 == strcmp(kind, "speech"));
    const bool pauses = (0 == strcmp(kind, "pauses"));

    if ((rate < 8000) || (channels < 1) || (channels > 2))
        return 2;

    const size_t samples = 4 * (size_t)rate;
    const size_t silent = rate / 10;
    int16_t *pcm = calloc(samples * channels, sizeof(int16_t));
    if (!pcm)
        return 1;

    for (size_t c = 0; c < channels; ++c) {

        double *source = NULL;
        size_t source_samples = 0;

        if (speech || pauses) {

            if ((size_t)argc < 4 + channels)
                return 2;

            uint32_t wav_rate = 0;
            size_t wav_samples = 0;
            double *wav = read_wav(argv[3 + c], &wav_samples, &wav_rate);
            if (!wav)
                return 1;
            source =
                resample(wav, wav_samples, wav_rate, rate, &source_samples);
            free(wav);
            if (!source)
                return 1;
        }

        uint32_t state = 12345u + 77777u * (uint32_t)c;
        double phase = 0;

        for (size_t n = silent; n + silent < samples; ++n) {

            const double t = (double)(n - silent) / (double)rate;
            const double length = (double)(samples - 2 * silent) / rate;
            double value = 0;

            if (speech) {

                /* (the files start with a pause) */
                const size_t i = n - silent + rate / 2;
                value = (i < source_samples) ? source[i] : 0;

            } else if (pauses) {

                const size_t i = n - silent + rate / 2;
                const bool talk = (0 == ((n / rate) & 1));
                value = 32.0 * noise(&state);
                if (talk && (i < source_samples))
                    value += source[i];

            } else if (0 == strcmp(kind, "tones")) {

                const double high = (0 == c) ? 0.31 : 0.11;
                value = 6000.0 *
                        (sin(2 * PI * 400.0 * t) + sin(2 * PI * 1000.0 * t) +
                         sin(2 * PI * high * rate * t));

            } else if (0 == strcmp(kind, "sweep")) {

                const double part = (0 == c) ? t / length : 1.0 - t / length;
                const double hertz = 50.0 + part * (0.45 * rate - 50.0);
                phase += 2 * PI * hertz / rate;
                value = 10000.0 * sin(phase);

            } else if (0 == strcmp(kind, "noise")) {

                value = 3276.8 * sqrt(3.0) * noise(&state);

            } else {
                return 2;
            }

            pcm[n * channels + c] = to_int16(value);
        }

        free(source);
    }

    const bool ok =
        write_file(out_path, pcm, samples * channels * sizeof(int16_t));
    free(pcm);
    return ok ? 0 : 1;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      MP3
 *
 *      ------------------------------------------------------------------------
 */

static int cmd_mp3_encode(int argc, char **argv) {

    if (5 != argc)
        return 2;

    ov_mp3_encoder_config config = {
        .sample_rate_hertz = (uint32_t)atoi(argv[0]),
        .channels = (uint8_t)atoi(argv[1]),
        .bitrate_kbps = (uint16_t)atoi(argv[2]),
    };

    ov_mp3_encoder *encoder = ov_mp3_encoder_create(config);
    if (!encoder) {
        fprintf(stderr, "no encoder for this configuration\n");
        return 1;
    }

    size_t size = 0;
    int16_t *pcm = read_file(argv[3], &size);
    FILE *out = fopen(argv[4], "wb");
    if (!pcm || !out)
        return 1;

    const size_t frame = ov_mp3_frame_samples(config.sample_rate_hertz);
    const size_t samples = size / sizeof(int16_t) / config.channels;
    int16_t silence[OV_MP3_MAX_FRAME_SAMPLES * OV_MP3_MAX_CHANNELS] = {0};
    uint8_t octets[4 * OV_MP3_MAX_FRAME_OCTETS];
    size_t frames = 0;
    int result = 0;

    /* The signal in pieces of a frame, then 2 frames of silence: they
     * complete the frames with the end of the signal */
    for (size_t pos = 0; pos < samples + 2 * frame; pos += frame) {

        size_t count = frame;
        int16_t const *input = silence;

        if (pos < samples) {
            input = pcm + pos * config.channels;
            if (count > samples - pos)
                count = samples - pos;
        }

        size_t written = 0;
        if (!ov_mp3_encoder_encode(encoder, input, count, octets,
                                   sizeof(octets), &written)) {
            fprintf(stderr, "encoder failed at sample %zu\n", pos);
            result = 1;
            break;
        }

        for (size_t at = 0; at < written;) {
            ov_mp3_frame header = {0};
            if (!ov_mp3_frame_parse(octets + at, written - at, &header)) {
                fprintf(stderr, "encoder wrote no frame at sample %zu\n", pos);
                result = 1;
                break;
            }
            at += header.octets;
            ++frames;
        }

        if (written != fwrite(octets, 1, written, out))
            result = 1;
    }

    printf("frames %zu\n", frames);

    fclose(out);
    free(pcm);
    ov_mp3_encoder_free(encoder);
    return result;
}

/*----------------------------------------------------------------------------*/

static int cmd_mp3_decode(int argc, char **argv) {

    if (2 != argc)
        return 2;

    size_t size = 0;
    uint8_t *data = read_file(argv[0], &size);
    FILE *out = fopen(argv[1], "wb");
    ov_mp3_decoder *decoder = ov_mp3_decoder_create();
    if (!data || !out || !decoder)
        return 1;

    int16_t pcm[OV_MP3_MAX_FRAME_SAMPLES * OV_MP3_MAX_CHANNELS];
    ov_mp3_frame first = {0};
    size_t frames = 0;
    size_t skipped = 0;
    size_t refused = 0;
    size_t pos = 0;

    while (pos + OV_MP3_HEADER_OCTETS <= size) {

        ov_mp3_frame frame = {0};

        if (!ov_mp3_frame_parse(data + pos, size - pos, &frame)) {
            ++skipped;
            ++pos;
            continue;
        }

        if (0 == frames)
            first = frame;

        const size_t samples = ov_mp3_decoder_decode(
            decoder, data + pos, size - pos, pcm, sizeof(pcm) / sizeof(pcm[0]));

        if (samples != frame.samples) {
            ++refused;
            ++pos;
            continue;
        }

        fwrite(pcm, sizeof(int16_t), samples * frame.channels, out);
        pos += frame.octets;
        ++frames;
    }

    /* (octets after the last frame are no frame as well) */
    skipped += size - pos;

    printf("frames %zu rate %u channels %u skipped %zu refused %zu\n", frames,
           (unsigned)first.sample_rate_hertz, (unsigned)first.channels, skipped,
           refused);

    fclose(out);
    free(data);
    ov_mp3_decoder_free(decoder);
    return ((0 < frames) && (0 == skipped) && (0 == refused)) ? 0 : 1;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      AMR-WB
 *
 *      ------------------------------------------------------------------------
 */

static int cmd_amr_ref(void) {

#ifdef OV_INTEROP_AMR_REF
    return 0;
#else
    return 3;
#endif
}

/*----------------------------------------------------------------------------*/

static int cmd_amr_encode(int argc, char **argv) {

    if (5 != argc)
        return 2;

    const bool ref = (0 == strcmp(argv[0], "ref"));
    const bool all = (0 == strcmp(argv[1], "all"));
    const int fixed = all ? 0 : atoi(argv[1]);
    const bool dtx = (0 != atoi(argv[2]));

    if ((fixed < 0) || (fixed >= OV_AMR_WB_NUM_MODES))
        return 2;

#ifndef OV_INTEROP_AMR_REF
    if (ref)
        return 3;
#endif

    size_t size = 0;
    int16_t *pcm = read_file(argv[3], &size);
    FILE *out = fopen(argv[4], "wb");
    if (!pcm || !out)
        return 1;

    ov_amr_wb_encoder *encoder = ref ? NULL : ov_amr_wb_encoder_create();
    void *other = NULL;
#ifdef OV_INTEROP_AMR_REF
    other = ref ? E_IF_init() : NULL;
#endif
    if (!encoder && !other)
        return 1;

    const size_t frames = size / sizeof(int16_t) / OV_AMR_WB_FRAME_SAMPLES;
    size_t types[16] = {0};
    int result = 0;

    fwrite(AMR_WB_MAGIC, 1, AMR_WB_MAGIC_OCTETS, out);

    for (size_t i = 0; i < frames; ++i) {

        /* (room for more than a frame: nothing is written behind it) */
        uint8_t frame[4 * OV_AMR_WB_MAX_FRAME_OCTETS] = {0};
        int16_t const *input = pcm + i * OV_AMR_WB_FRAME_SAMPLES;
        const int mode = all ? (int)((i / 5) % OV_AMR_WB_NUM_MODES) : fixed;
        size_t octets = 0;

        if (ref) {
#ifdef OV_INTEROP_AMR_REF
            const int n = E_IF_encode(other, mode, input, frame, dtx ? 1 : 0);
            octets = (n > 0) ? (size_t)n : 0;
#endif
        } else {
            octets =
                ov_amr_wb_encoder_encode(encoder, (uint8_t)mode, dtx, input,
                                         frame, OV_AMR_WB_MAX_FRAME_OCTETS);
        }

        const uint8_t type = (frame[0] >> 3) & 0x0f;

        if ((0 == octets) || (octets != ov_amr_wb_frame_octets(type))) {
            fprintf(stderr, "frame %zu: %zu octets of type %u\n", i, octets,
                    (unsigned)type);
            result = 1;
            break;
        }

        if ((type != mode) && (type != OV_AMR_WB_TYPE_SID) &&
            (type != OV_AMR_WB_TYPE_NO_DATA)) {
            fprintf(stderr, "frame %zu: type %u instead of mode %d\n", i,
                    (unsigned)type, mode);
            result = 1;
            break;
        }

        ++types[(type < OV_AMR_WB_NUM_MODES) ? 0 : type];
        fwrite(frame, 1, octets, out);
    }

    printf("frames %zu speech %zu sid %zu no_data %zu\n", frames, types[0],
           types[OV_AMR_WB_TYPE_SID], types[OV_AMR_WB_TYPE_NO_DATA]);

#ifdef OV_INTEROP_AMR_REF
    if (other)
        E_IF_exit(other);
#endif
    ov_amr_wb_encoder_free(encoder);
    fclose(out);
    free(pcm);
    return result;
}

/*----------------------------------------------------------------------------*/

static int cmd_amr_decode(int argc, char **argv) {

    if (3 != argc)
        return 2;

    const bool ref = (0 == strcmp(argv[0], "ref"));

#ifndef OV_INTEROP_AMR_REF
    if (ref)
        return 3;
#endif

    size_t size = 0;
    uint8_t *data = read_file(argv[1], &size);
    FILE *out = fopen(argv[2], "wb");
    if (!data || !out)
        return 1;

    if ((size < AMR_WB_MAGIC_OCTETS) ||
        (0 != memcmp(data, AMR_WB_MAGIC, AMR_WB_MAGIC_OCTETS))) {
        fprintf(stderr, "%s: no AMR-WB file\n", argv[1]);
        return 1;
    }

    ov_amr_wb_decoder *decoder = ref ? NULL : ov_amr_wb_decoder_create();
    void *other = NULL;
#ifdef OV_INTEROP_AMR_REF
    other = ref ? D_IF_init() : NULL;
#endif
    if (!decoder && !other)
        return 1;

    size_t frames = 0;
    size_t pos = AMR_WB_MAGIC_OCTETS;
    int result = 0;

    while (pos < size) {

        const uint8_t type = (data[pos] >> 3) & 0x0f;
        const size_t octets = ov_amr_wb_frame_octets(type);
        int16_t pcm[OV_AMR_WB_FRAME_SAMPLES] = {0};

        if ((0 == octets) || (octets > size - pos)) {
            fprintf(stderr, "frame %zu: type %u is not complete\n", frames,
                    (unsigned)type);
            result = 1;
            break;
        }

        if (ref) {
#ifdef OV_INTEROP_AMR_REF
            D_IF_decode(other, data + pos, pcm, _good_frame);
#endif
        } else if (!ov_amr_wb_decoder_decode(decoder, data + pos, octets,
                                             pcm)) {
            fprintf(stderr, "frame %zu: refused\n", frames);
            result = 1;
            break;
        }

        fwrite(pcm, sizeof(int16_t), OV_AMR_WB_FRAME_SAMPLES, out);
        pos += octets;
        ++frames;
    }

    printf("frames %zu\n", frames);

#ifdef OV_INTEROP_AMR_REF
    if (other)
        D_IF_exit(other);
#endif
    ov_amr_wb_decoder_free(decoder);
    fclose(out);
    free(data);
    return result;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      Comparison
 *
 *      ------------------------------------------------------------------------
 */

/* Samples of 16 bit, or of 32 bit floating point (-1 to 1) scaled to them */
static double *read_pcm(const char *path, size_t *values) {

    const size_t path_len = strlen(path);
    const bool is_float =
        (path_len > 4) && (0 == strcmp(path + path_len - 4, ".f32"));

    size_t size = 0;
    void *data = read_file(path, &size);
    if (!data)
        return NULL;

    *values = size / (is_float ? sizeof(float) : sizeof(int16_t));
    double *out = calloc(*values + 1, sizeof(double));

    for (size_t i = 0; out && (i < *values); ++i) {
        if (is_float) {
            float value = 0;
            memcpy(&value, (uint8_t *)data + i * sizeof(float), sizeof(float));
            out[i] = 32768.0 * (double)value;
        } else {
            int16_t value = 0;
            memcpy(&value, (uint8_t *)data + i * sizeof(int16_t),
                   sizeof(int16_t));
            out[i] = value;
        }
    }

    free(data);
    return out;
}

/*----------------------------------------------------------------------------*/

/* By how many samples test is late: where the correlation of the first
 * channels is highest for the first 2 s, from 256 samples early to 3000
 * samples late (codecs delay). Not for periodic signals. */
static long find_lag(const double *ref, size_t ref_samples, const double *test,
                     size_t test_samples, size_t channels, uint32_t rate) {

    const size_t window =
        (ref_samples < 2 * (size_t)rate) ? ref_samples : 2 * (size_t)rate;
    long best = 0;
    double best_sum = -1;

    for (long lag = -256; lag <= 3000; ++lag) {

        double sum = 0;

        for (size_t n = 0; n < window; ++n) {
            const long m = (long)n + lag;
            if ((m < 0) || (m >= (long)test_samples))
                continue;
            sum += ref[n * channels] * test[(size_t)m * channels];
        }

        if (sum > best_sum) {
            best_sum = sum;
            best = lag;
        }
    }

    return best;
}

/*----------------------------------------------------------------------------*/

/*
 * Prints for all samples both of the files have, test moved by lag:
 *
 * lag      samples test is late
 * samples  compared, for each channel
 * snr      energy of reference by energy of (test - reference), in dB
 * segsnr   mean of the SNR of the pieces of 20 ms, each within -10 to 100 dB,
 *          without the pieces whose reference is below -60 dB (pauses)
 * rms      of (test - reference), in steps of 16 bit
 * max      highest |test - reference|, in steps of 16 bit
 * gain     of test against reference (least squares)
 * gsnr     the SNR if test had the gain which fits best: for an encoder
 *          which changes the level (lame does)
 */
static int cmd_compare(int argc, char **argv) {

    if (5 != argc)
        return 2;

    const size_t channels = (size_t)atoi(argv[2]);
    const uint32_t rate = (uint32_t)atoi(argv[4]);

    if ((channels < 1) || (channels > 2) || (rate < 8000))
        return 2;

    size_t ref_values = 0;
    size_t test_values = 0;
    double *ref = read_pcm(argv[0], &ref_values);
    double *test = read_pcm(argv[1], &test_values);
    if (!ref || !test)
        return 1;

    const size_t ref_samples = ref_values / channels;
    const size_t test_samples = test_values / channels;

    const long lag =
        (0 == strcmp(argv[3], "auto"))
            ? find_lag(ref, ref_samples, test, test_samples, channels, rate)
            : atol(argv[3]);

    const size_t segment = rate / 50;
    double signal = 0, error = 0, peak = 0, cross = 0, power = 0;
    double seg_signal = 0, seg_error = 0, seg_sum = 0;
    size_t seg_values = 0, segments = 0, samples = 0;

    for (size_t n = 0; n < ref_samples; ++n) {

        const long m = (long)n + lag;
        if ((m < 0) || (m >= (long)test_samples))
            continue;

        for (size_t c = 0; c < channels; ++c) {
            const double r = ref[n * channels + c];
            const double t = test[(size_t)m * channels + c];
            const double d = t - r;
            cross += r * t;
            power += t * t;
            signal += r * r;
            error += d * d;
            seg_signal += r * r;
            seg_error += d * d;
            if (fabs(d) > peak)
                peak = fabs(d);
        }

        ++samples;
        seg_values += channels;

        if (seg_values == segment * channels) {

            /* -60 dB of a full scale sine */
            if (seg_signal / (double)seg_values > 0.5 * 32.768 * 32.768) {
                double snr = 100.0;
                if (seg_error > 0)
                    snr = 10.0 * log10(seg_signal / seg_error);
                if (snr > 100.0)
                    snr = 100.0;
                if (snr < -10.0)
                    snr = -10.0;
                seg_sum += snr;
                ++segments;
            }
            seg_signal = 0;
            seg_error = 0;
            seg_values = 0;
        }
    }

    if ((0 == samples) || (0 == segments) || (signal <= 0)) {
        fprintf(stderr, "nothing to compare\n");
        return 1;
    }

    const double snr = (error > 0) ? 10.0 * log10(signal / error) : 200.0;

    /* what is left of reference if test, with the best gain, is taken off */
    const double rest = (power > 0) ? signal - cross * cross / power : signal;
    const double gsnr =
        (rest > signal * 1e-20) ? 10.0 * log10(signal / rest) : 200.0;

    printf("lag %ld samples %zu snr %.2f segsnr %.2f rms %.3f max %.1f "
           "gain %.4f gsnr %.2f\n",
           lag, samples, snr, seg_sum / (double)segments,
           sqrt(error / (double)(samples * channels)), peak, cross / signal,
           gsnr);

    free(ref);
    free(test);
    return 0;
}

/*----------------------------------------------------------------------------*/

/*
 * For signals which are alike without being the same (comfort noise): the
 * level of each piece of 20 ms of 1 channel. Prints
 *
 * frames  compared
 * mean    of |level of test - level of reference|, in dB
 * max     the highest one
 * above   pieces with more than 6 dB
 *
 * Levels below -80 dB count as -80 dB.
 */
static int cmd_levels(int argc, char **argv) {

    if (3 != argc)
        return 2;

    const uint32_t rate = (uint32_t)atoi(argv[2]);
    if (rate < 8000)
        return 2;

    size_t ref_samples = 0;
    size_t test_samples = 0;
    double *ref = read_pcm(argv[0], &ref_samples);
    double *test = read_pcm(argv[1], &test_samples);
    if (!ref || !test)
        return 1;

    const size_t segment = rate / 50;
    const size_t samples =
        (ref_samples < test_samples) ? ref_samples : test_samples;
    double sum = 0, peak = 0;
    size_t frames = 0, above = 0;

    for (size_t at = 0; at + segment <= samples; at += segment) {

        double level[2] = {0};

        for (size_t i = 0; i < segment; ++i) {
            level[0] += ref[at + i] * ref[at + i];
            level[1] += test[at + i] * test[at + i];
        }

        for (size_t k = 0; k < 2; ++k) {
            level[k] = level[k] / (double)segment / (32768.0 * 32768.0);
            level[k] = (level[k] > 1e-8) ? 10.0 * log10(level[k]) : -80.0;
        }

        const double diff = fabs(level[1] - level[0]);
        sum += diff;
        if (diff > peak)
            peak = diff;
        if (diff > 6.0)
            ++above;
        ++frames;
    }

    if (0 == frames) {
        fprintf(stderr, "nothing to compare\n");
        return 1;
    }

    printf("frames %zu mean %.2f max %.2f above %zu\n", frames,
           sum / (double)frames, peak, above);

    free(ref);
    free(test);
    return 0;
}

/*----------------------------------------------------------------------------*/

int main(int argc, char **argv) {

    int result = 2;

    if (argc >= 2) {

        const char *command = argv[1];

        if (0 == strcmp(command, "signal")) {
            result = cmd_signal(argc - 2, argv + 2);
        } else if (0 == strcmp(command, "mp3-encode")) {
            result = cmd_mp3_encode(argc - 2, argv + 2);
        } else if (0 == strcmp(command, "mp3-decode")) {
            result = cmd_mp3_decode(argc - 2, argv + 2);
        } else if (0 == strcmp(command, "amr-encode")) {
            result = cmd_amr_encode(argc - 2, argv + 2);
        } else if (0 == strcmp(command, "amr-decode")) {
            result = cmd_amr_decode(argc - 2, argv + 2);
        } else if (0 == strcmp(command, "amr-ref")) {
            result = cmd_amr_ref();
        } else if (0 == strcmp(command, "compare")) {
            result = cmd_compare(argc - 2, argv + 2);
        } else if (0 == strcmp(command, "levels")) {
            result = cmd_levels(argc - 2, argv + 2);
        }
    }

    if (2 == result) {
        fprintf(stderr,
                "usage: %s signal|mp3-encode|mp3-decode|amr-encode|amr-decode|"
                "amr-ref|compare|levels ..., see ov_codec_interop.c\n",
                argv[0]);
    }

    return result;
}
