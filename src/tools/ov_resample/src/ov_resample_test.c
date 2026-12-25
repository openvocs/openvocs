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
*//**
        @file           ov_resample_test.c

        @brief          Unit tests of the argument parsing and the file
                        handling of ov_resample

        ------------------------------------------------------------------------
*/

#define main ov_resample_main
#include "ov_resample.c"
#undef main

#include <ov_test/ov_test.h>
#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

static FILE *tmp_file_with(size_t num_octets) {

    FILE *f = tmpfile();

    for (size_t i = 0; i < num_octets; ++i) {
        fputc((int)(i % 251), f);
    }

    rewind(f);
    return f;
}

/*----------------------------------------------------------------------------*/

static long file_size(FILE *f) {

    fflush(f);
    struct stat s = {0};
    fstat(fileno(f), &s);
    return (long)s.st_size;
}

/*----------------------------------------------------------------------------*/

static void free_args(struct args *args) {

    free(args->periods);
    free(args->buf);
    free(args->out_buf);

    if (args->in_file)
        fclose(args->in_file);

    if (args->out_file)
        fclose(args->out_file);

    ov_codec_free(args->in_file_codec);
    ov_codec_free(args->out_file_codec);

    *args = (struct args){0};
}

/*----------------------------------------------------------------------------*/

static int test_string_to_double(void) {

    double val = 0;

    testrun(string_to_double("8000", &val));
    testrun(8000 == val);
    testrun(string_to_double("-1.5", &val));
    testrun(-1.5 == val);

    // "" was 0
    testrun(!string_to_double("", &val));
    testrun(!string_to_double("abc", &val));
    testrun(!string_to_double("12x", &val));
    testrun(!string_to_double("inf", &val));
    testrun(!string_to_double("nan", &val));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_parse_periods(void) {

    double *periods = 0;
    size_t num = 0;

    char const *argv[] = {"ov_resample", "8000", "16000", "-p", "-n", 0};

    // Without periods, the "-n" behind was skipped
    testrun(3 == parse_periods(5, argv, 4, &periods, &num));
    testrun(4 == num);
    testrun(100 == periods[0]);
    testrun(6 == periods[3]);
    testrun(0 == periods[4]);
    free(periods);
    periods = 0;

    testrun(3 == parse_periods(4, argv, 4, &periods, &num));
    testrun(4 == num);
    free(periods);
    periods = 0;

    char const *argv2[] = {"ov_resample", "8000", "16000", "-p",
                           "3",           "5.5",  "-n",    0};

    testrun(5 == parse_periods(7, argv2, 4, &periods, &num));
    testrun(2 == num);
    testrun(3 == periods[0]);
    testrun(5.5 == periods[1]);
    testrun(0 == periods[2]);
    free(periods);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_chunk_from_file(void) {

    int16_t samples[200] = {0};

    struct args args = {0};
    args.buf_length_bytes = sizeof(samples);
    args.buf = calloc(1, args.buf_length_bytes);
    args.in_file_path = "test";

    // 1.5 chunks and half a sample
    args.in_file = tmp_file_with(sizeof(samples) * 3 / 2 + 1);

    testrun(200 == chunk_from_file(&args, samples, 200));

    // The last chunk was taken for a full one
    testrun(100 == chunk_from_file(&args, samples, 200));
    testrun(0 == chunk_from_file(&args, samples, 200));

    free_args(&args);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_write_samples_to_bin_file(void) {

    int16_t samples[1200] = {0};

    struct args args = {0};

    testrun(write_samples_to_bin_file(&args, samples, 1200));

    // The output was encoded into the input buffer of 200 samples
    args.buf_length_bytes = 400;
    args.buf = calloc(1, args.buf_length_bytes);
    args.out_file = tmpfile();

    testrun(write_samples_to_bin_file(&args, samples, 1200));
    testrun(write_samples_to_bin_file(&args, samples, 10));
    testrun(1210 * 2 == file_size(args.out_file));

    free_args(&args);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_resample(resample_method method, double in_hz, double out_hz,
                          size_t num_in_samples, long min_out_octets,
                          long max_out_octets) {

    struct args args = {.method = method};
    args.in_file = tmp_file_with(num_in_samples * 2);
    args.in_file_path = "test";
    args.out_file = tmpfile();

    testrun(resample(in_hz, out_hz, &args));

    long size = file_size(args.out_file);
    testrun(min_out_octets <= size);
    testrun(max_out_octets >= size);

    // was not handed back, and leaked
    testrun(0 != args.buf);

    free_args(&args);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_resample(void) {

    // Upsampling wrote nothing at all
    testrun(check_resample(PRECALC, 8000, 48000, 1001, 11000, 12012));
    testrun(check_resample(NO_PRECALC, 8000, 48000, 1001, 12000, 12012));

    // by 50: more than the output buffer of 5000 samples per chunk
    testrun(check_resample(PRECALC, 8000, 400000, 1001, 90000, 100100));
    testrun(check_resample(NO_PRECALC, 8000, 400000, 1001, 100000, 100100));

    testrun(check_resample(PRECALC, 48000, 8000, 1001, 300, 334));
    testrun(check_resample(NO_PRECALC, 48000, 8000, 1001, 300, 334));

    testrun(check_resample(PRECALC, 8000, 8000, 1001, 2002, 2002));

    // empty input
    testrun(check_resample(PRECALC, 8000, 16000, 0, 0, 0));

    // invalid rates
    struct args args = {.method = PRECALC};
    args.in_file = tmp_file_with(100);
    args.in_file_path = "test";
    testrun(!resample(0, 8000, &args));
    free_args(&args);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_same_file(void) {

    FILE *f = tmpfile();
    testrun(f);
    testrun(!same_file(f, "/"));
    testrun(!same_file(f, "/this/does/not/exist"));
    fclose(f);

    f = fopen("/dev/null", "r");
    testrun(f);
    testrun(same_file(f, "/dev/null"));
    fclose(f);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_resample", test_string_to_double, test_parse_periods,
            test_chunk_from_file, test_write_samples_to_bin_file, test_resample,
            test_same_file);
