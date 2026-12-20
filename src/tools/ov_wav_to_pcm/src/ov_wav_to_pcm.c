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
#include <inttypes.h>
#include <ov_base/ov_utils.h>

#include <ov_arch/ov_byteorder.h>
#include <ov_base/ov_config_keys.h>
#include <ov_codec/ov_codec_factory.h>
#include <ov_format/ov_format.h>
#include <ov_format/ov_format_codec.h>
#include <ov_format/ov_format_wav.h>

/*----------------------------------------------------------------------------*/

/* The pcm options we assume
 * PCM 16Bit Little Endian, MONO, 48k
 */
static ov_format_wav_options wav_options = {

    .format = OV_FORMAT_WAV_PCM,

    .channels = 1,
    .samplerate_hz = 48000,

    .blockAlignmentBytes = 2,
    .bitsPerSample = 16,
};

/*----------------------------------------------------------------------------*/

#define PANIC(...)                                                             \
    do {                                                                       \
        fprintf(stderr, __VA_ARGS__);                                          \
        fprintf(stderr, "\n");                                                 \
        exit(EXIT_FAILURE);                                                    \
    } while (0)

/*----------------------------------------------------------------------------*/

static ov_format *as_wav(ov_format *fmt) {

    ov_format *wav = ov_format_as(fmt, "wav", &wav_options, 0);

    if (0 == wav)
        return 0;

    /* The codec decodes 16 bit samples: anything else was decoded as if it
     * were 16 bit, noise. */

    ov_format_wav_options header = {0};

    if ((!ov_format_wav_get_header(wav, &header)) ||
        (OV_FORMAT_WAV_PCM != header.format) || (16 != header.bitsPerSample)) {

        PANIC("Only WAV of 16 bit PCM supported (got format %" PRIu16
              ", %" PRIu16 " bits per sample)",
              header.format, header.bitsPerSample);
    }

    char const *pcm_le_str =
        "{\"" OV_KEY_ENDIANNESS "\":\"" OV_KEY_LITTLE_ENDIAN "\"}";

    ov_value *pcm_le =
        ov_value_json_parse(pcm_le_str, strlen(pcm_le_str), ov_value_config_default(), NULL);

    /* Failures were only asserted: without assertions, a NULL format was
     * used further on */

    if (0 == pcm_le) {
        PANIC("Could not create codec parameters");
    }

    ov_codec *pcm_codec =
        ov_codec_factory_get_codec(0, "pcm16_signed", 1, pcm_le);

    pcm_le = ov_value_free(pcm_le);

    if (0 == pcm_codec) {
        PANIC("Could not create PCM16 codec");
    }

    ov_format *codec_format = ov_format_as(wav, "codec", pcm_codec, 0);

    if (0 == codec_format) {
        pcm_codec = ov_codec_free(pcm_codec);
        PANIC("Could not decode WAV as PCM16");
    }

    return codec_format;
}

/*----------------------------------------------------------------------------*/

static ov_format *as_pcm(ov_format *fmt) {

    ov_codec *pcm_codec = ov_codec_factory_get_codec(0, "pcm16_signed", 1, 0);

    if (0 == pcm_codec) {
        PANIC("Could not create PCM16 codec");
    }

    ov_format *codec_format = ov_format_as(fmt, "codec", pcm_codec, 0);

    if (0 == codec_format) {
        pcm_codec = ov_codec_free(pcm_codec);
        PANIC("Could not wrap PCM16 codec");
    }

    return codec_format;
}

/*----------------------------------------------------------------------------*/

static bool starts_with_riff(char const *path) {

    char octets[4] = {0};

    FILE *file = fopen(path, "rb");

    if (0 == file) {
        return false;
    }

    bool riff = (sizeof(octets) == fread(octets, 1, sizeof(octets), file)) &&
                (0 == memcmp(octets, "RIFF", sizeof(octets)));

    fclose(file);

    return riff;
}

/*----------------------------------------------------------------------------*/

static void get_in_out_formats(int argc, char **argv, ov_format **in,
                               ov_format **out) {

    ov_format_wav_install(0);
    ov_format_codec_install(0);

    static const char usage_text[] =
        "Usage: %s INFILE OUTFILE\n\n"
        "If INFILE is wave, outputs PCM (parameters as in WAVE, esp. "
        "LITTLE ENDIAN)\n"
        "otherwise assumes INPUT to be PCM16S LITTLE ENDIAN, MONO, 48 kHz and "
        "outputs wave\n"
        "OUTFILE is overwritten\n";

    // -h was a failure
    if ((argc == 2) &&
        ((0 == strcmp(argv[1], "-h")) || (0 == strcmp(argv[1], "--help")))) {
        fprintf(stdout, usage_text, argv[0]);
        exit(EXIT_SUCCESS);
    }

    if (argc != 3) {
        fprintf(stderr, usage_text, argv[0]);
        PANIC("Expect 2 arguments: INFILE OUTFILE");
    }

    ov_format *in_fmt = ov_format_open(argv[1], OV_READ);

    if (0 == in_fmt) {

        PANIC("Could not read %s", argv[1]);
    }

    /* Try to open input file as wav and write PCM.
     * If we fail wrapping in_fmt into wav, read in_fmt as raw PCM
     * and output to wav.
     * A file which starts like a WAV file but is refused was converted as
     * if it were raw PCM, headers included. And to try to read raw PCM as
     * WAV consumed its first 12 octets. */

    bool is_riff = starts_with_riff(argv[1]);
    ov_format *wav = is_riff ? as_wav(in_fmt) : 0;

    if (is_riff && (0 == wav)) {

        PANIC("%s looks like a WAV file, but could not be read as one",
              argv[1]);
    }

    ov_format *out_fmt = ov_format_open(argv[2], OV_WRITE);

    if (0 == out_fmt) {

        PANIC("Could not write %s", argv[2]);
    }

    if (0 == wav) {

        out_fmt = as_wav(out_fmt);
        wav = 0;
        in_fmt = as_pcm(in_fmt);

        if (0 == out_fmt) {
            PANIC("Could not write WAV to %s", argv[2]);
        }

    } else {

        in_fmt = wav;
        wav = 0;
        out_fmt = as_pcm(out_fmt);
    }

    *in = in_fmt;
    *out = out_fmt;
}

int main(int argc, char **argv) {

    ov_format *in = 0;
    ov_format *out = 0;

    get_in_out_formats(argc, argv, &in, &out);

    if ((0 == in) || (0 == out)) {
        PANIC("Could not set up the formats");
    }

    /* A WAV file is read until its audio is read: the chunks behind the
     * data chunk (LIST/INFO e.g.) are no audio. ov_format_has_more_data()
     * was true for them, the read returned nothing, and the assertion
     * aborted - or this looped without end without assertions. The wave
     * format tells ov_format_has_more_data() where its audio ends. */

    int result = EXIT_SUCCESS;

    while (ov_format_has_more_data(in)) {

        ov_buffer chunk = ov_format_payload_read_chunk_nocopy(in, 1024);

        // There was more, but it could not be read: success, cut output
        if (0 == chunk.start) {
            fprintf(stderr, "Could not read all of %s\n", argv[1]);
            result = EXIT_FAILURE;
            break;
        }

        // The results were not looked at: what could not be written was lost
        ssize_t written = ov_format_payload_write_chunk(out, &chunk);

        if ((0 > written) || ((size_t)written != chunk.length)) {

            fprintf(stderr, "Could not write %s\n", argv[2]);
            result = EXIT_FAILURE;
            break;
        }
    };

    ov_format_close(in);

    /* (a failure to finish the output is a failure of the conversion) */
    bool closed = true;
    ov_format_close_checked(out, &closed);

    if (!closed) {
        fprintf(stderr, "Could not finish %s\n", argv[2]);
        result = EXIT_FAILURE;
    }

    ov_codec_factory_free(0);

    ov_format_registry_clear(0);

    exit(result);
}
