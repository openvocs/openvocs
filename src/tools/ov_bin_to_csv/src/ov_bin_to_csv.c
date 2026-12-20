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

#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

static void usage(FILE *out, char const *cmd) {

    fprintf(out,
            "Usage:\n\n"
            "    %s BIN_FILE\n"
            "        Prints the 16 bit signed big endian PCM samples of\n"
            "        BIN_FILE as lines of SAMPLE_NUMBER SAMPLE_VALUE\n\n"
            "    %s c CSV_FILE\n"
            "        Converts the floating point values (-1.0 to 1.0) of\n"
            "        CSV_FILE to 16 bit signed big endian PCM, written to\n"
            "        CSV_FILE.out\n",
            cmd, cmd);
}

/*----------------------------------------------------------------------------*/

static int16_t from_be(int16_t s) {

    uint16_t us = (uint16_t)s;

    uint16_t ur = (0x00ff & us) << 8;
    ur += (0xff00 & us) >> 8;

    return (int16_t)ur;
}

/*----------------------------------------------------------------------------*/

static int16_t swap_bytes(int16_t s) {

    uint16_t us = (uint16_t)s;

    uint16_t ur = (0x00ff & us) << 8;
    ur += (0xff00 & us) >> 8;

    return (int16_t)ur;
}

/*----------------------------------------------------------------------------*/

static FILE *open_for(char const *path, char const *mode) {

    FILE *f = fopen(path, mode);

    if (0 == f) {
        fprintf(stderr, "Could not open %s\n", path);
        exit(EXIT_FAILURE);
    }

    return f;
}

/*----------------------------------------------------------------------------*/

/* Values beyond -1.0 .. 1.0 (or NaN) were converted to int16_t out of range:
 * undefined, garbage in practice */
static int16_t to_sample(double dvalue) {

    if (isnan(dvalue))
        return 0;

    double scaled = dvalue * INT16_MAX;

    if (scaled >= INT16_MAX)
        return INT16_MAX;

    if (scaled <= INT16_MIN)
        return INT16_MIN;

    return (int16_t)scaled;
}

/*----------------------------------------------------------------------------*/

_Noreturn static int convert_csv_to_bin(int argc, char **argv) {

    /* Was 3 < argc: Without a file name, argv[2] was NULL, and a file name
     * was refused */
    if (3 != argc) {
        fprintf(stderr, "Require input file name as argument\n");
        usage(stderr, argv[0]);
        exit(EXIT_FAILURE);
    }

    char const *fname = argv[2];
    char outname[PATH_MAX] = {0};

    // A truncated name was another file to overwrite
    if (sizeof(outname) <=
        (size_t)snprintf(outname, sizeof(outname), "%s.out", fname)) {
        fprintf(stderr, "File name too long: %s\n", fname);
        exit(EXIT_FAILURE);
    }

    printf("Readin from %s, writing to %s\n", fname, outname);

    FILE *in = open_for(fname, "r");
    FILE *out = open_for(outname, "w");

    size_t converted = 0;
    bool garbage = false;

    /* strtod, not fscanf("%lf"): reports what is no number or out of range */
    char token[64] = {0};

    while (1 == fscanf(in, "%63s", token)) {

        char *end = NULL;
        errno = 0;
        double dvalue = strtod(token, &end);

        if ((end == token) || (0 != *end) || (ERANGE == errno)) {
            garbage = true;
            break;
        }

        ++converted;

        int16_t ivalue = to_sample(dvalue);
        ivalue = swap_bytes(ivalue);

        // what could not be written was lost, still success
        if (1 != fwrite(&ivalue, sizeof(ivalue), 1, out)) {
            fprintf(stderr, "Could not write to %s\n", outname);
            exit(EXIT_FAILURE);
        }
    }

    // Garbage in the input ended the conversion as if it were the end
    bool input_ok = !garbage && feof(in) && !ferror(in);

    fclose(in);
    in = 0;

    if (0 != fclose(out)) {
        fprintf(stderr, "Could not write to %s\n", outname);
        exit(EXIT_FAILURE);
    }

    out = 0;

    if (!input_ok) {
        fprintf(stderr,
                "Stopped at value %zu: %s contains something else than "
                "numbers\n",
                converted + 1, fname);
        exit(EXIT_FAILURE);
    }

    printf("Done - converted %zu values\n", converted);

    exit(EXIT_SUCCESS);
}

/*----------------------------------------------------------------------------*/

int main(int argc, char **argv) {

    if (2 > argc) {
        fprintf(stderr, "Require input file name as argument\n");
        usage(stderr, argv[0]);
        return EXIT_FAILURE;
    }

    if ((0 == strcmp(argv[1], "-h")) || (0 == strcmp(argv[1], "--help"))) {
        usage(stdout, argv[0]);
        return EXIT_SUCCESS;
    }

    if (0 == strcmp(argv[1], "c")) {
        convert_csv_to_bin(argc, argv);
    }

    // Further arguments were ignored
    if (2 != argc) {
        usage(stderr, argv[0]);
        return EXIT_FAILURE;
    }

    char const *fname = argv[1];

    int fd = open(fname, O_RDONLY);

    if (0 > fd) {
        fprintf(stderr, "Could not open %s\n", fname);
        return EXIT_FAILURE;
    }

    struct stat file_stat = {0};

    /* The size is the one of the file mapped, and only a regular file has
     * one (a directory was "Could not map file") */
    if ((0 != fstat(fd, &file_stat)) || (!S_ISREG(file_stat.st_mode))) {
        fprintf(stderr, "Could not access file %s\n", fname);
        close(fd);
        exit(EXIT_FAILURE);
    }

    size_t fsize = file_stat.st_size;

    size_t remainder = fsize % sizeof(int16_t);

    if (0 != remainder) {
        fprintf(stderr, "File size %zu no multiple of %zu\n", fsize,
                sizeof(int16_t));
        fsize -= remainder;
        fprintf(stderr, "Adjusting file size to %zu\n", fsize);
    }

    // mmap of 0 octets fails: an empty file was an error
    if (0 == fsize) {
        close(fd);
        return EXIT_SUCCESS;
    }

    int16_t *bin_data = mmap(0, fsize, PROT_READ, MAP_PRIVATE, fd, 0);

    close(fd);
    fd = -1;

    if (MAP_FAILED == bin_data) {
        fprintf(stderr, "Could not map file\n");
        return EXIT_FAILURE;
    }

    for (size_t sample = 0; sample < fsize / 2; ++sample) {
        int16_t s = bin_data[sample];
        s = from_be(s);
        fprintf(stdout, "%zu %" PRIi16 "\n", sample, s);
    }

    if (0 != munmap(bin_data, fsize)) {
        fprintf(stderr, "Could not unmap file\n");
    }

    // e.g. a full disk: the output was incomplete, but success
    if (0 != fflush(stdout)) {
        fprintf(stderr, "Could not write output\n");
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
