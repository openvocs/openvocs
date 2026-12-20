/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
#include <math.h>
#include <ov_base/ov_file.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_utils.h>
#include <ov_codec/ov_codec_factory.h>
#include <ov_codec/ov_codec_pcm16_signed.h>
#include <ov_format/ov_format.h>
#include <ov_format/ov_format_ogg.h>
#include <ov_format/ov_format_ogg_opus.h>
#include <ov_format/ov_format_registry.h>
#include <ov_pcm16s/ov_pcm_resampler.h>
#include <stdarg.h>
#include <stdint.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

_Noreturn static void usage(char const *cmd, int exit_code) {

    FILE *out = (EXIT_SUCCESS == exit_code) ? stdout : stderr;

    fprintf(out,
            "\n"
            "    USAGE:\n"
            "        %s [-O] OGG_FILE_NAME\n\n"
            "    Tries to open OGG file, verify it and\n"
            "    copy payload to another OGG: OGG_FILE_NAME.out\n"
            "    (overwritten if it exists)\n\n"
            "    Options\n\n"
            "      -O   Read as OGG Opus instead of plain OGG\n"
            "      -h   Print this help\n\n\n",
            cmd);

    exit(exit_code);
}

/*----------------------------------------------------------------------------*/

static bool process_ogg(ov_format *ogg, ov_format *out) {

    ov_buffer *chunk = ov_format_payload_read_chunk(ogg, 100);
    size_t total = 0;
    size_t c = 0;

    while (0 != chunk) {

        total += chunk->length;
        fprintf(stdout, "Chunk %zu: Read %zu bytes\n", c++, chunk->length);

        // What could not be written was lost, and still success
        ssize_t written = ov_format_payload_write_chunk(out, chunk);

        if ((0 > written) || ((size_t)written != chunk->length)) {
            fprintf(stderr, "Could not write chunk %zu\n", c - 1);
            chunk = ov_buffer_free(chunk);
            return false;
        }

        chunk = ov_buffer_free(chunk);
        chunk = ov_format_payload_read_chunk(ogg, 100);
    };

    fprintf(stdout, "Read %zu bytes\n", total);

    // A page which could not be read ended the copy as if it were the end
    if (ov_format_has_more_data(ogg)) {
        fprintf(stderr, "Could not read all of the input\n");
        return false;
    }

    // ... as did a file which was cut off, or damaged somewhere
    if (!ov_format_ogg_end_reached(ogg)) {
        fprintf(stderr, "The input has no end, or pages which are damaged\n");
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static ov_format *create_format(char const *fpath, bool opus,
                                ov_format_mode mode) {

    ov_format *format = 0;

    if (0 != fpath) {

        /* What could not be wrapped is still ours: the file (and its
         * descriptor) and the ogg layer were lost if a wrap failed. */

        ov_format *file = ov_format_open(fpath, mode);

        format = ov_format_as(file, OV_FORMAT_OGG_TYPE_STRING, 0, 0);

        if (0 == format) {
            file = ov_format_close(file);
            fprintf(stderr, "Could not access %s as OGG\n",
                    ov_string_sanitize(fpath));
            return 0;
        }

        if (opus) {

            fprintf(stdout, "Accessing %s as OGG OPUS\n",
                    ov_string_sanitize(fpath));

            ov_format *ogg = format;

            format = ov_format_as(ogg, OV_FORMAT_OGG_OPUS_TYPE_STRING, 0, 0);

            if (0 == format) {
                ogg = ov_format_close(ogg);
                fprintf(stderr, "Could not access %s as OGG OPUS\n",
                        ov_string_sanitize(fpath));
                return 0;
            }

        } else {

            fprintf(stdout, "Accessing %s as plain OGG\n",
                    ov_string_sanitize(fpath));
        }
    }

    return format;
}

/*----------------------------------------------------------------------------*/

typedef struct {

    char const *infile;

    struct {

        bool opus : 1;
    };

} configuration;

static configuration parse_arguments(int argc, char const **argv) {

    int c = 0;

    configuration args = {0};

    while ((c = getopt(argc, (char **)argv, "hO")) != -1) {

        switch (c) {

        case 'O':
            args.opus = true;
            break;

        case 'h':
            usage(argv[0], EXIT_SUCCESS);

        default:
            // unknown options were ignored
            usage(argv[0], EXIT_FAILURE);
        };
    };

    // Further arguments were ignored
    if (optind + 1 != argc) {
        usage(argv[0], EXIT_FAILURE);
    }

    args.infile = argv[optind];

    return args;
}

/*----------------------------------------------------------------------------*/

int main(int argc, char const **argv) {

    ov_format_ogg_install(0);
    ov_format_ogg_opus_install(0);

    configuration args = parse_arguments(argc, argv);

    if (0 == args.infile) {

        usage(argv[0], EXIT_FAILURE);

    } else {

        char outfile[PATH_MAX + 1] = {0};

        // A truncated name was another file to overwrite
        if (sizeof(outfile) <=
            (size_t)snprintf(outfile, sizeof(outfile), "%s.out", args.infile)) {
            fprintf(stderr, "File name too long\n");
            return EXIT_FAILURE;
        }

        /* The output was created (an existing one truncated) before the
         * input was found to be no OGG */
        ov_format *in = create_format(args.infile, args.opus, OV_READ);
        ov_format *out =
            (0 == in) ? 0 : create_format(outfile, args.opus, OV_WRITE);

        int result = EXIT_FAILURE;

        if ((0 != in) && (0 != out) && process_ogg(in, out)) {
            result = EXIT_SUCCESS;
        }

        /* (the last page is written by the close: a failure there is a
         * failure of the conversion) */
        bool closed = true;
        out = ov_format_close_checked(out, &closed);
        in = ov_format_close(in);

        if (!closed) {
            fprintf(stderr, "Could not finish %s\n", outfile);
            result = EXIT_FAILURE;
        }

        return result;
    }
}
