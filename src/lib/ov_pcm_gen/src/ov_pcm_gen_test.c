/***

Copyright   2018,2020   German Aerospace Center DLR e.V.,
                        German Space Operations Center (GSOC)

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

***/ /**

     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2018-08-31

 **/
/*----------------------------------------------------------------------------*/
#include <stdint.h>
#include <stdlib.h>

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <ov_arch/ov_arch_math.h>
#include <ov_arch/ov_byteorder.h>

#include <ov_base/ov_string.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_utils.h>
#include <ov_test/ov_test.h>

#include "ov_pcm_gen.c"
#include <ov_base/ov_random.h>
#include <ov_codec/ov_codec_g711.h>
#include <ov_codec/ov_codec_opus.h>
#include <ov_codec/ov_codec_raw.h>

#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/*----------------------------------------------------------------------------*/

/* The content stays with the caller */
static bool decode_file(internal_buffer *internal, uint8_t const *content,
                        size_t size, ov_value const *codec_config,
                        double sample_rate_hertz, bool resample) {

    return decode_file_freeing(internal, content, size, codec_config,
                               sample_rate_hertz, resample, 0);
}

/*----------------------------------------------------------------------------*/

void init_io_pair(int *spair, FILE **file) {
    OV_ASSERT(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, spair));
    *file = fdopen(spair[0], "w");
    OV_ASSERT(0 != *file);
}

/*----------------------------------------------------------------------------*/

void close_io_pair(int *spair, FILE **file) {
    if (0 != *file) {
        fclose(*file);
        *file = 0;
    }
    close(spair[0]);
    close(spair[1]);
}

/*----------------------------------------------------------------------------*/

bool could_read_from_socket(int fd) {

    char buf = 0;
    return 0 < read(fd, &buf, 1);
}

/*----------------------------------------------------------------------------*/

void drain_socket(int fd) {
    char buf[512] = {0};
    while (0 < read(fd, &buf, sizeof(buf))) {
    };
}
/*----------------------------------------------------------------------------*/
int test_ov_pcm_gen_create(void) {

    ov_pcm_gen_sinusoids sinusoids = {
        .frequency_hertz = 3000,
        .wobble.period_secs = 10,
        .wobble.frequency_disp_hertz = 1500,
    };

    ov_pcm_gen_config config = {
        .sample_rate_hertz = 16000,
        .frame_length_usecs = 20 * 1000,
    };

    ov_pcm_gen *pcm = 0;
    testrun(0 == ov_pcm_gen_create(-1, config, 0));
    testrun(0 == ov_pcm_gen_create(OV_SINUSOIDS, config, 0));
    pcm = ov_pcm_gen_create(OV_SINUSOIDS, config, &sinusoids);
    testrun(0 != pcm);

    testrun(0 != pcm->generate_frame);
    testrun(0 != pcm->free);

    testrun(0 == pcm->free(pcm));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_pcm_gen_free(void) {

    testrun(0 == ov_pcm_gen_free(0));

    ov_pcm_gen_sinusoids sinusoids = {
        .frequency_hertz = 3000,
        .wobble.period_secs = 10,
        .wobble.frequency_disp_hertz = 1500,
    };

    ov_pcm_gen_config config = {
        .sample_rate_hertz = 16000,
        .frame_length_usecs = 20 * 1000,
    };

    ov_pcm_gen *pcm = 0;
    testrun(0 == ov_pcm_gen_create(-1, config, 0));
    testrun(0 == ov_pcm_gen_create(OV_SINUSOIDS, config, 0));
    pcm = ov_pcm_gen_create(OV_SINUSOIDS, config, &sinusoids);
    testrun(0 != pcm);

    pcm = ov_pcm_gen_free(pcm);

    testrun(0 == pcm);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_pcm_gen_generate_frame(void) {

    testrun(0 == ov_pcm_gen_generate_frame(0));

    /* Yields a frame length of 320 samples , 640 bytes */
    ov_pcm_gen_config config = {
        .sample_rate_hertz = 16000,
        .frame_length_usecs = 20 * 1000,
    };

    ov_pcm_gen_white_noise wnoise = {
        .max_amplitude = ((uint16_t)INT16_MAX) + 1,
    };

    ov_pcm_gen *pcm = 0;
    pcm = ov_pcm_gen_create(OV_WHITE_NOISE, config, &wnoise);
    testrun(0 == pcm);

    // Valid amplitude
    wnoise.max_amplitude = 3172;

    pcm = ov_pcm_gen_create(OV_WHITE_NOISE, config, &wnoise);
    testrun(0 != pcm);

    ov_buffer *buffer = ov_pcm_gen_generate_frame(pcm);

    testrun(0 != buffer);

    buffer = ov_buffer_free(buffer);
    pcm = ov_pcm_gen_free(pcm);

    testrun(0 == buffer);
    testrun(0 == pcm);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_generate_sinusoids(void) {

    ov_pcm_gen_sinusoids sinusoids = {
        .frequency_hertz = 3000,
        .wobble.period_secs = 10,
        .wobble.frequency_disp_hertz = 1500,
    };

    /* Yields a frame length of 320 samples , 640 bytes */
    ov_pcm_gen_config config = {
        .sample_rate_hertz = 16000,
        .frame_length_usecs = 20 * 1000,
    };

    ov_pcm_gen *pcm = 0;
    pcm = ov_pcm_gen_create(OV_SINUSOIDS, config, &sinusoids);
    testrun(0 != pcm);

    ov_buffer *buffer = buffer = pcm->generate_frame(pcm);

    testrun(0 != buffer);
    testrun(640 == buffer->length);

    double sample_double = 0;
    double average = 0;

    int16_t *b16 = (int16_t *)buffer->start;

    /* Check that the buffer has actually been allocated */
    for (size_t i = 0; i < buffer->length / 2; ++i) {

        sample_double = b16[i];
        average += sample_double;
    }

    fprintf(stderr, "Average of signal is %f\n", average / buffer->length);

    buffer = ov_buffer_free(buffer);

    testrun(0 == pcm->free(pcm));

    /*--------------------------------------------------------------------*/
    /* Try different config, produce several chunks */

    /* Yields a frame length of 896 samples , 1792 bytes */
    config = (ov_pcm_gen_config){
        .sample_rate_hertz = 44800,
        .frame_length_usecs = 20 * 1000,
    };

    pcm = ov_pcm_gen_create(OV_SINUSOIDS, config, &sinusoids);
    testrun(0 != pcm);

    /*--------------------------------------------------------------------*/

    for (size_t run = 0; 16 > run; ++run) {

        buffer = pcm->generate_frame(pcm);
        testrun(0 != buffer);

        testrun(1792 == buffer->length);

        double sample_double = 0;
        double average = 0;

        int16_t *b16 = (int16_t *)buffer->start;

        /* Check that the buffer has actually been allocated */
        for (size_t i = 0; i < buffer->length / 2; ++i) {

            sample_double = b16[i];
            average += sample_double;
        }

        fprintf(stderr, "Average of signal is %f\n", average / buffer->length);

        buffer = ov_buffer_free(buffer);
    }

    testrun(0 == buffer);

    testrun(0 == pcm->free(pcm));

    /*--------------------------------------------------------------------*/
    /* Try without wobbling */

    /* Yields a frame length of 2240 samples , 4480 bytes */
    config = (ov_pcm_gen_config){
        .sample_rate_hertz = 44800,
        .frame_length_usecs = 50 * 1000,
    };

    /* Turn off wobbling */
    /* Check caching */

    sinusoids.wobble.period_secs = 0;

    pcm = ov_pcm_gen_create(OV_SINUSOIDS, config, &sinusoids);
    testrun(0 != pcm);

    /*--------------------------------------------------------------------*/

    for (size_t run = 0; 16 > run; ++run) {
        buffer = pcm->generate_frame(pcm);
        testrun(0 != buffer);

        testrun(4480 == buffer->length);

        double sample_double = 0;
        double average = 0;

        int16_t *b16 = (int16_t *)buffer->start;

        /* Check that the buffer has actually been allocated */
        for (size_t i = 0; i < buffer->length / 2; ++i) {

            sample_double = b16[i];
            average += sample_double;
        }

        fprintf(stderr, "Average of signal is %f\n", average / buffer->length);

        testrun(0 == ov_buffer_free(buffer));
    }

    pcm = pcm->free(pcm);
    testrun(0 == pcm);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_generate_white_noise(void) {

    // 1st test: Invalid amplitude value (too high)

    ov_pcm_gen_white_noise wnoise = {
        .max_amplitude = ((uint16_t)INT16_MAX) + 1,
    };

    /* Yields a frame length of 320 samples , 640 bytes */
    ov_pcm_gen_config config = {
        .sample_rate_hertz = 16000,
        .frame_length_usecs = 20 * 1000,
    };

    ov_pcm_gen *pcm = 0;
    pcm = ov_pcm_gen_create(OV_WHITE_NOISE, config, &wnoise);
    testrun(0 == pcm);

    // Valid amplitude
    wnoise.max_amplitude = 3172;

    pcm = ov_pcm_gen_create(OV_WHITE_NOISE, config, &wnoise);
    testrun(0 != pcm);

    ov_buffer *buffer = buffer = pcm->generate_frame(pcm);

    testrun(0 != buffer);
    testrun(640 == buffer->length);

    int16_t *samples = (int16_t *)buffer->start;

    bool all_zeros = true;

    for (size_t i = 0; i < buffer->length / sizeof(int16_t); ++i) {

        printf("%" PRIi16 " (max %" PRIu16 ") \n", samples[i],
               wnoise.max_amplitude);

        testrun(wnoise.max_amplitude >= samples[i]);

        if (0 != samples[i]) {
            all_zeros = false;
        }
    }

    testrun(!all_zeros);

    buffer = ov_buffer_free(buffer);
    testrun(0 == buffer);

    pcm = pcm->free(pcm);
    testrun(0 == pcm);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_generate_from_file(void) {

    /* Yields a frame length of 320 samples , 640 bytes */
    ov_pcm_gen_config config = {
        .sample_rate_hertz = 16000,
        .frame_length_usecs = 20 * 1000,
    };

    ov_pcm_gen *pcm = 0;
    testrun(0 == ov_pcm_gen_create(OV_FROM_FILE, config, 0));

    /* Check with non-exisisting file */
    char *file_path = 0;

    ov_utils_init_random_generator();

    testrun(ov_random_string((char **)&file_path, 41, 0));

    struct stat fstate = {0};

    if (0 == stat(file_path, &fstate)) {
        free(file_path);
        file_path = 0;
    }

    ov_pcm_gen_from_file from_file_config = {
        .file_name = file_path,
        .codec_config = 0,
    };

    /* Now, file_path is rather surely not existing */
    testrun(0 == ov_pcm_gen_create(OV_FROM_FILE, config, &from_file_config));

    free(file_path);
    file_path = 0;

    /*--------------------------------------------------------------------*/
    // Now create temp file and check that its content will be produced
    // by ov_pcm_gen
    /*--------------------------------------------------------------------*/

    const size_t FILE_LENGTH_SAMPLES = 292143;
    int8_t *file_content = 0;
    const size_t FILE_LENGTH_BYTES = FILE_LENGTH_SAMPLES * 2;

    testrun(ov_random_string((char **)&file_content, FILE_LENGTH_BYTES, 0));

    /* Write to temp file */

    file_path = calloc(1, sizeof(char) * PATH_MAX);
    const char file_path_pattern[PATH_MAX] = "/tmp/ov_pcm_genXXXXXX";

    memcpy(file_path, file_path_pattern, PATH_MAX);

    int fd = mkstemp(file_path);
    testrun(-1 < fd);

    int retval = write(fd, file_content, FILE_LENGTH_BYTES);
    testrun(retval > -1);
    testrun((unsigned)retval == FILE_LENGTH_BYTES);
    close(fd);

    /* As we write using the "PCM 16s BIG ENDIAN" codec,
     * let's transform our test data to big endian */

    testrun(ov_byteorder_to_big_endian_16_bit((int16_t *)file_content,
                                              FILE_LENGTH_SAMPLES));

    from_file_config.file_name = file_path;
    pcm = ov_pcm_gen_create(OV_FROM_FILE, config, &from_file_config);

    testrun(pcm);

    /* Produce enough frames that a wrap-around should occur */
    const size_t FRAMES_TO_DELIVER = FILE_LENGTH_BYTES / 640 + 21;

    ov_buffer *buffer = 0;

    size_t current_in_file_content = 0;

    for (size_t run = 0; FRAMES_TO_DELIVER > run; ++run) {

        buffer = pcm->generate_frame(pcm);
        testrun(0 != buffer);

        testrun(640 == buffer->length);

        int8_t *pcm_i8 = (int8_t *)buffer->start;
        for (size_t i = 0; buffer->length > i; ++i) {

            testrun(file_content[current_in_file_content] == pcm_i8[i]);

            ++current_in_file_content;

            if (FILE_LENGTH_BYTES <= current_in_file_content) {

                current_in_file_content = 0;
            }
        }

        buffer = ov_buffer_free(buffer);
        testrun(0 == buffer);
    }

    testrun(0 == pcm->free(pcm));

    free(file_content);
    file_content = 0;

    buffer = ov_buffer_free(buffer);

    unlink(file_path);

    free(file_path);
    file_path = 0;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_pcm_gen_config_print(void) {

    int spair[] = {-1, -1};
    FILE *test_out = 0;

    ov_pcm_gen_config config = {0};

    testrun(!ov_pcm_gen_config_print(0, 0, 0));
    testrun(!ov_pcm_gen_config_print(0, &config, 0));
    testrun(!ov_pcm_gen_config_print(0, &config, 14));
    testrun(!ov_pcm_gen_config_print(0, &config, (size_t)INT_MAX + 1));

    init_io_pair(spair, &test_out);

    testrun(!ov_pcm_gen_config_print(test_out, 0, 0));
    testrun(ov_pcm_gen_config_print(test_out, &config, 0));
    fclose(test_out);
    test_out = 0;

    testrun(could_read_from_socket(spair[1]));
    close_io_pair(spair, &test_out);

    init_io_pair(spair, &test_out);

    testrun(ov_pcm_gen_config_print(test_out, &config, 14));
    fclose(test_out);
    test_out = 0;

    testrun(could_read_from_socket(spair[1]));
    close_io_pair(spair, &test_out);

    init_io_pair(spair, &test_out);

    testrun(!ov_pcm_gen_config_print(test_out, &config, (size_t)INT_MAX + 1));

    close_io_pair(spair, &test_out);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

static size_t frame_samples(double rate, uint64_t usecs) {

    ov_pcm_gen_config config = {
        .sample_rate_hertz = rate,
        .frame_length_usecs = usecs,
    };

    ov_pcm_gen_white_noise wnoise = {.max_amplitude = 10};

    ov_pcm_gen *pcm = ov_pcm_gen_create(OV_WHITE_NOISE, config, &wnoise);

    if (0 == pcm) {
        return 0;
    }

    ov_buffer *buffer = ov_pcm_gen_generate_frame(pcm);
    pcm = ov_pcm_gen_free(pcm);

    if (0 == buffer) {
        return 0;
    }

    size_t samples = buffer->length / sizeof(int16_t);
    buffer = ov_buffer_free(buffer);

    return samples;
}

/*----------------------------------------------------------------------------*/

static int test_invalid_config(void) {

    ov_pcm_gen_config config = {
        .sample_rate_hertz = 8000,
        .frame_length_usecs = 20000,
    };

    ov_pcm_gen_white_noise wnoise = {.max_amplitude = 10};

    // Unknown types are refused - no abort
    testrun(0 == ov_pcm_gen_create(OV_PCM_GEN_TYPE_LAST, config, &wnoise));
    testrun(0 == ov_pcm_gen_create(17, config, &wnoise));
    testrun(0 == ov_pcm_gen_create(-2, config, &wnoise));

    double invalid_rates[] = {0, -1, -48000, NAN, INFINITY, -INFINITY};

    for (size_t i = 0; i < sizeof(invalid_rates) / sizeof(invalid_rates[0]);
         ++i) {
        config.sample_rate_hertz = invalid_rates[i];
        testrun(0 == ov_pcm_gen_create(OV_WHITE_NOISE, config, &wnoise));
    }

    config.sample_rate_hertz = 8000;

    // A frame needs at least one sample, and is limited
    config.frame_length_usecs = 0;
    testrun(0 == ov_pcm_gen_create(OV_WHITE_NOISE, config, &wnoise));

    config.frame_length_usecs = 50; // 0.4 samples
    testrun(0 == ov_pcm_gen_create(OV_WHITE_NOISE, config, &wnoise));

    config.frame_length_usecs = UINT64_MAX;
    testrun(0 == ov_pcm_gen_create(OV_WHITE_NOISE, config, &wnoise));

    config.frame_length_usecs = 1000ull * 1000 * 1000;
    testrun(0 == ov_pcm_gen_create(OV_WHITE_NOISE, config, &wnoise));

    ov_pcm_gen_sinusoids sinusoids = {.frequency_hertz = NAN};
    config.frame_length_usecs = 20000;
    testrun(0 == ov_pcm_gen_create(OV_SINUSOIDS, config, &sinusoids));

    sinusoids = (ov_pcm_gen_sinusoids){.frequency_hertz = 100,
                                       .wobble.period_secs = INFINITY,
                                       .wobble.frequency_disp_hertz = 3};
    testrun(0 == ov_pcm_gen_create(OV_SINUSOIDS, config, &sinusoids));

    // Subnormal wobble period that would overflow 2*pi/(rate*period) to Inf
    sinusoids = (ov_pcm_gen_sinusoids){.frequency_hertz = 100,
                                       .wobble.period_secs = 1e-320,
                                       .wobble.frequency_disp_hertz = 3};
    testrun(0 == ov_pcm_gen_create(OV_SINUSOIDS, config, &sinusoids));

    // Extreme frequency / tiny sample rate that overflows phase step
    config.sample_rate_hertz = 1e-305;
    config.frame_length_usecs = UINT64_MAX;
    sinusoids = (ov_pcm_gen_sinusoids){.frequency_hertz = 1e305};
    testrun(0 == ov_pcm_gen_create(OV_SINUSOIDS, config, &sinusoids));

    // NULL vtable pointers on a zeroed ov_pcm_gen must not crash
    ov_pcm_gen empty_gen = {0};
    testrun(0 == ov_pcm_gen_generate_frame(&empty_gen));
    testrun(0 == ov_pcm_gen_free(&empty_gen));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_frame_length(void) {

    // Not truncated to whole milliseconds
    testrun(120 == frame_samples(48000, 2500));
    testrun(24 == frame_samples(48000, 500));
    testrun(1 == frame_samples(8000, 125));
    testrun(441 == frame_samples(22050, 20000));
    // 220.5 is rounded
    testrun(221 == frame_samples(11025, 20000));
    testrun(160 == frame_samples(8000, 20000));
    testrun(960 == frame_samples(48000, 20000));
    testrun(1920000 == frame_samples(192000, 10000000));
    testrun(0 == frame_samples(192000, 10000006));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/**
 * Generates `frames` frames of a sine and returns the largest deviation from
 * the ideal one.
 */
static double sine_deviation(double rate, double frequency, size_t frames) {

    ov_pcm_gen_config config = {
        .sample_rate_hertz = rate,
        .frame_length_usecs = 20000,
    };

    ov_pcm_gen_sinusoids sinusoids = {.frequency_hertz = frequency};

    ov_pcm_gen *pcm = ov_pcm_gen_create(OV_SINUSOIDS, config, &sinusoids);

    if (0 == pcm) {
        return INFINITY;
    }

    double max_deviation = 0;
    size_t n = 0;

    for (size_t f = 0; f < frames; ++f) {

        ov_buffer *buffer = ov_pcm_gen_generate_frame(pcm);

        if (0 == buffer) {
            ov_pcm_gen_free(pcm);
            return INFINITY;
        }

        int16_t const *samples = (int16_t const *)buffer->start;

        for (size_t i = 0; i < buffer->length / sizeof(int16_t); ++i, ++n) {

            /* Phase of the n-th sample: (n + 1) steps */
            double phase = fmod(2.0 * M_PI * frequency * (double)(n + 1),
                                2.0 * M_PI * rate) /
                           rate;
            double ideal = sin(phase) * INT16_MAX;

            max_deviation = OV_MAX(max_deviation, fabs(ideal - samples[i]));
        }

        buffer = ov_buffer_free(buffer);
    }

    ov_pcm_gen_free(pcm);

    return max_deviation;
}

/*----------------------------------------------------------------------------*/

static int test_sinusoid_accuracy(void) {

    /* The phase step is reduced modulo 2 pi once (fmod of a huge step for
     * each sample took seconds for a long frame): a frequency of many
     * times the rate sounds as the one it aliases to */
    ov_pcm_gen_sinusoids huge = {.frequency_hertz =
                                     OV_PCM_GEN_FREQUENCY_MAX_RATES * 8000};
    internal_sinusoids *reduced = create_internal_sinusoids(&huge, 8000);
    testrun(0 != reduced);
    testrun((0 <= reduced->base_step) && (2.0 * M_PI > reduced->base_step));
    free(reduced);

    /* Beyond OV_PCM_GEN_FREQUENCY_MAX_RATES times the rate: refused, the
     * frequency as well as the displacement of the wobble (whose step is
     * not reduced: each sample wrapped a step of up to 1e297) */
    huge = (ov_pcm_gen_sinusoids){.frequency_hertz = 1e300};
    testrun(0 == create_internal_sinusoids(&huge, 8000));
    huge = (ov_pcm_gen_sinusoids){.frequency_hertz =
                                      -2 * OV_PCM_GEN_FREQUENCY_MAX_RATES *
                                      8000};
    testrun(0 == create_internal_sinusoids(&huge, 8000));
    huge = (ov_pcm_gen_sinusoids){.frequency_hertz = 440,
                                  .wobble.period_secs = 1,
                                  .wobble.frequency_disp_hertz = 1e300};
    testrun(0 == create_internal_sinusoids(&huge, 8000));
    huge.wobble.frequency_disp_hertz = -1e300;
    testrun(0 == create_internal_sinusoids(&huge, 8000));
    huge.wobble.frequency_disp_hertz = OV_PCM_GEN_FREQUENCY_MAX_RATES * 8000;
    reduced = create_internal_sinusoids(&huge, 8000);
    testrun(0 != reduced);
    free(reduced);

    // a frame of 240 s at 8 kHz with the largest displacement: no fmod of
    // a huge step for each sample
    ov_pcm_gen_config long_frame = {
        .sample_rate_hertz = 8000,
        .frame_length_usecs = 240000000,
    };
    ov_pcm_gen *slow = ov_pcm_gen_create(OV_SINUSOIDS, long_frame, &huge);
    testrun(0 != slow);
    clock_t const START = clock();
    ov_buffer *frame = ov_pcm_gen_generate_frame(slow);
    testrun(0 != frame);
    testrun(2 * 8000 * 240 == frame->length);
    testrun(5 * CLOCKS_PER_SEC > clock() - START);
    frame = ov_buffer_free(frame);
    slow = ov_pcm_gen_free(slow);

    // the step of the wobble as well (a tiny period is a huge step)
    huge = (ov_pcm_gen_sinusoids){.frequency_hertz = 440,
                                  .wobble.period_secs = 1e-290,
                                  .wobble.frequency_disp_hertz = 10};
    reduced = create_internal_sinusoids(&huge, 8000);
    testrun(0 != reduced);
    testrun(reduced->wobble);
    testrun((0 <= reduced->wobble_step) &&
            (2.0 * M_PI > reduced->wobble_step));
    free(reduced);

    testrun(1.5 > sine_deviation(8000, 1000 + 8000 * 1000, 100));
    testrun(1.5 > sine_deviation(8000, -1000 - 8000 * 1000, 100));

    // Up to the Nyquist frequency, across frame borders and many periods
    testrun(1.5 > sine_deviation(8000, 1000, 100));
    testrun(1.5 > sine_deviation(8000, 1999, 100));
    testrun(1.5 > sine_deviation(8000, 2000, 100));
    testrun(1.5 > sine_deviation(8000, 3000, 100));
    testrun(1.5 > sine_deviation(8000, 3999, 100));
    testrun(1.5 > sine_deviation(48000, 440, 500));
    testrun(1.5 > sine_deviation(48000, 17000, 100));
    testrun(1.5 > sine_deviation(16000, -1000, 100));

    // Wobbling: The phases stay within [0, 2 pi), whatever the signs
    ov_pcm_gen_config config = {
        .sample_rate_hertz = 8000,
        .frame_length_usecs = 20000,
    };

    ov_pcm_gen_sinusoids sinusoids = {
        .frequency_hertz = -300,
        .wobble.period_secs = -0.01,
        .wobble.frequency_disp_hertz = 100,
    };

    ov_pcm_gen *pcm = ov_pcm_gen_create(OV_SINUSOIDS, config, &sinusoids);
    testrun(0 != pcm);

    internal_sinusoids *internal = ((internal_pcm_gen *)pcm)->sinusoids;
    testrun(internal->wobble);

    for (size_t f = 0; f < 50; ++f) {
        ov_buffer *buffer = ov_pcm_gen_generate_frame(pcm);
        testrun(0 != buffer);
        testrun(320 == buffer->length);
        buffer = ov_buffer_free(buffer);
        testrun((0 <= internal->state.phase) &&
                (2.0 * M_PI > internal->state.phase));
        testrun((0 <= internal->state.wobble_phase) &&
                (2.0 * M_PI > internal->state.wobble_phase));
    }

    pcm = ov_pcm_gen_free(pcm);

    // The wobble completes a period after period_secs - exactly 2 pi
    sinusoids = (ov_pcm_gen_sinusoids){
        .frequency_hertz = 300,
        .wobble.period_secs = 0.02,
        .wobble.frequency_disp_hertz = 100,
    };

    pcm = ov_pcm_gen_create(OV_SINUSOIDS, config, &sinusoids);
    testrun(0 != pcm);
    internal = ((internal_pcm_gen *)pcm)->sinusoids;

    for (size_t f = 0; f < 100; ++f) {
        ov_buffer *buffer = ov_pcm_gen_generate_frame(pcm);
        testrun(0 != buffer);
        buffer = ov_buffer_free(buffer);
        // 160 samples per period
        testrun((1e-6 > internal->state.wobble_phase) ||
                (1e-6 > 2.0 * M_PI - internal->state.wobble_phase));
    }

    pcm = ov_pcm_gen_free(pcm);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_white_noise_range(void) {

    ov_pcm_gen_config config = {
        .sample_rate_hertz = 48000,
        .frame_length_usecs = 1000000,
    };

    uint16_t amplitudes[] = {0, 1, 100, INT16_MAX};

    for (size_t a = 0; a < sizeof(amplitudes) / sizeof(amplitudes[0]); ++a) {

        ov_pcm_gen_white_noise wnoise = {.max_amplitude = amplitudes[a]};

        ov_pcm_gen *pcm = ov_pcm_gen_create(OV_WHITE_NOISE, config, &wnoise);
        testrun(0 != pcm);

        ov_buffer *buffer = ov_pcm_gen_generate_frame(pcm);
        testrun(0 != buffer);
        testrun(96000 == buffer->length);

        int16_t const *samples = (int16_t const *)buffer->start;
        int lowest = 0;
        int highest = 0;

        for (size_t i = 0; i < 48000; ++i) {
            lowest = OV_MIN(lowest, (int)samples[i]);
            highest = OV_MAX(highest, (int)samples[i]);
        }

        testrun(-(int)amplitudes[a] <= lowest);
        testrun((int)amplitudes[a] >= highest);

        // 0 is silence. Small amplitudes reach both limits - large ones at
        // least half of them
        if (100 >= amplitudes[a]) {
            testrun(-(int)amplitudes[a] == lowest);
            testrun((int)amplitudes[a] == highest);
        } else {
            testrun(-(int)amplitudes[a] / 2 > lowest);
            testrun((int)amplitudes[a] / 2 < highest);
        }

        buffer = ov_buffer_free(buffer);
        pcm = ov_pcm_gen_free(pcm);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_white_noise_fast(void) {

    // Comfort noise of the mixer is one second, created on the event loop.
    // A CSPRNG call per sample took about 30 ms for it.
    ov_pcm_gen_config config = {
        .sample_rate_hertz = 48000,
        .frame_length_usecs = 1000000,
    };

    ov_pcm_gen_white_noise wnoise = {.max_amplitude = 100};
    ov_pcm_gen *pcm = ov_pcm_gen_create(OV_WHITE_NOISE, config, &wnoise);
    testrun(0 != pcm);

    uint64_t start = ov_time_get_current_time_usecs();

    for (size_t i = 0; i < 10; ++i) {
        ov_buffer *buffer = ov_pcm_gen_generate_frame(pcm);
        testrun(0 != buffer);
        buffer = ov_buffer_free(buffer);
    }

    uint64_t usecs = ov_time_get_current_time_usecs() - start;
    testrun(50000 > usecs);

    // Two generators do not repeat each other
    ov_pcm_gen *pcm2 = ov_pcm_gen_create(OV_WHITE_NOISE, config, &wnoise);
    ov_buffer *b1 = ov_pcm_gen_generate_frame(pcm);
    ov_buffer *b2 = ov_pcm_gen_generate_frame(pcm2);
    testrun(0 != memcmp(b1->start, b2->start, b1->length));

    b1 = ov_buffer_free(b1);
    b2 = ov_buffer_free(b2);
    pcm2 = ov_pcm_gen_free(pcm2);
    pcm = ov_pcm_gen_free(pcm);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static char *write_temp_file(uint8_t const *content, size_t length) {

    char *path = strdup("/tmp/ov_pcm_gen_testXXXXXX");
    int fd = mkstemp(path);

    if (0 > fd) {
        free(path);
        return 0;
    }

    if ((0 < length) && ((ssize_t)length != write(fd, content, length))) {
        close(fd);
        unlink(path);
        free(path);
        return 0;
    }

    close(fd);
    return path;
}

/*----------------------------------------------------------------------------*/

static void remove_temp_file(char *path) {

    if (0 != path) {
        unlink(path);
        free(path);
    }
}

/*----------------------------------------------------------------------------*/

static int test_from_file_invalid(void) {

    ov_pcm_gen_config config = {
        .sample_rate_hertz = 1000,
        .frame_length_usecs = 8000,
    };

    ov_pcm_gen_from_file from_file = {0};

    // No file name
    testrun(0 == ov_pcm_gen_create(OV_FROM_FILE, config, &from_file));

    // Not a regular file
    from_file.file_name = "/tmp";
    testrun(0 == ov_pcm_gen_create(OV_FROM_FILE, config, &from_file));

    // Empty
    char *path = write_temp_file(0, 0);
    testrun(0 != path);
    from_file.file_name = path;
    testrun(0 == ov_pcm_gen_create(OV_FROM_FILE, config, &from_file));
    remove_temp_file(path);

    // Raw PCM16 with a stray byte: The codec refuses it
    uint8_t const odd[] = {1, 2, 3, 4, 5, 6, 7};
    path = write_temp_file(odd, sizeof(odd));
    testrun(0 != path);
    from_file.file_name = path;
    testrun(0 == ov_pcm_gen_create(OV_FROM_FILE, config, &from_file));
    remove_temp_file(path);

    // Unreadable - no abort, nothing leaks
    path = write_temp_file(odd, 6);
    testrun(0 != path);
    from_file.file_name = path;
    testrun(0 == chmod(path, 0));

    if (0 != geteuid()) {
        testrun(0 == ov_pcm_gen_create(OV_FROM_FILE, config, &from_file));
    }

    remove_temp_file(path);

    // A codec which is unknown
    path = write_temp_file(odd, 6);
    from_file.file_name = path;
    from_file.codec_config =
        ov_value_json_parse("{\"codec\":\"no such codec\"}", 25, ov_value_config_default(), NULL);
    testrun(0 != from_file.codec_config);
    testrun(0 == ov_pcm_gen_create(OV_FROM_FILE, config, &from_file));
    from_file.codec_config = ov_value_free(from_file.codec_config);
    remove_temp_file(path);

    // Symlinks must be refused (O_NOFOLLOW)
    path = write_temp_file(odd, 6);
    testrun(0 != path);
    char link_path[PATH_MAX] = {0};
    snprintf(link_path, sizeof(link_path), "%s.lnk", path);
    testrun(0 == symlink(path, link_path));
    from_file.file_name = link_path;
    from_file.codec_config = 0;
    testrun(0 == ov_pcm_gen_create(OV_FROM_FILE, config, &from_file));
    unlink(link_path);
    remove_temp_file(path);

    // Exact indentation check on ov_pcm_gen_config_print
    {
        char buf[256] = {0};
        FILE *f = tmpfile();
        testrun(0 != f);
        testrun(ov_pcm_gen_config_print(f, &config, 4));
        rewind(f);
        size_t n = fread(buf, 1, sizeof(buf) - 1, f);
        fclose(f);
        testrun(n > 4);
        testrun(0 == memcmp(buf, "    Sample rate", 15));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_from_file_replay(void) {

    // 3 samples, big endian, replayed in a loop across frames
    uint8_t const content[] = {1, 2, 3, 4, 5, 6};

    char *path = write_temp_file(content, sizeof(content));
    testrun(0 != path);

    ov_pcm_gen_config config = {
        .sample_rate_hertz = 1000,
        .frame_length_usecs = 4000,
    };

    ov_pcm_gen_from_file from_file = {.file_name = path};

    ov_pcm_gen *pcm = ov_pcm_gen_create(OV_FROM_FILE, config, &from_file);
    testrun(0 != pcm);

    int16_t const expected[] = {0x0102, 0x0304, 0x0506};

    for (size_t f = 0, n = 0; f < 5; ++f) {

        ov_buffer *buffer = ov_pcm_gen_generate_frame(pcm);
        testrun(0 != buffer);
        testrun(8 == buffer->length);

        int16_t const *samples = (int16_t const *)buffer->start;

        for (size_t i = 0; i < 4; ++i, ++n) {
            testrun(expected[n % 3] == samples[i]);
        }

        buffer = ov_buffer_free(buffer);
    }

    pcm = ov_pcm_gen_free(pcm);
    remove_temp_file(path);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_from_file_codec(void) {

    // G.711 yields 2 bytes per byte: The whole file is decoded
    uint8_t content[800];

    for (size_t i = 0; i < sizeof(content); ++i) {
        content[i] = (uint8_t)(i * 7);
    }

    char *path = write_temp_file(content, sizeof(content));
    testrun(0 != path);

    char json[64] = {0};
    snprintf(json, sizeof(json), "{\"codec\":\"%s\"}", ov_codec_g711_id());

    ov_pcm_gen_from_file from_file = {
        .file_name = path,
        .codec_config = ov_value_json_parse(json, strlen(json), ov_value_config_default(), NULL),
    };

    testrun(0 != from_file.codec_config);

    // What the codec yields for the file
    ov_codec_factory *factory = ov_codec_factory_create_standard();
    ov_codec *codec = ov_codec_factory_get_codec_from_value(
        factory, from_file.codec_config, 0);
    testrun(0 != codec);
    testrun(8000 == ov_codec_get_samplerate_hertz(codec));

    int16_t decoded[800] = {0};
    testrun(1600 == codec->decode(codec, 0, content, sizeof(content),
                                  (uint8_t *)decoded, sizeof(decoded)));
    codec = ov_codec_free(codec);
    factory = ov_codec_factory_free(factory);

    // At the rate of the codec: Exactly the decoded PCM
    ov_pcm_gen_config config = {
        .sample_rate_hertz = 8000,
        .frame_length_usecs = 50000,
    };

    ov_pcm_gen *pcm = ov_pcm_gen_create(OV_FROM_FILE, config, &from_file);
    testrun(0 != pcm);
    testrun(800 == ((internal_pcm_gen *)pcm)->buffer->num_samples);

    for (size_t f = 0, n = 0; f < 4; ++f) {

        ov_buffer *buffer = ov_pcm_gen_generate_frame(pcm);
        testrun(0 != buffer);
        testrun(800 == buffer->length);

        int16_t const *samples = (int16_t const *)buffer->start;

        for (size_t i = 0; i < 400; ++i, ++n) {
            testrun(decoded[n % 800] == samples[i]);
        }

        buffer = ov_buffer_free(buffer);
    }

    pcm = ov_pcm_gen_free(pcm);

    // At another rate: Resampled
    config.sample_rate_hertz = 48000;
    pcm = ov_pcm_gen_create(OV_FROM_FILE, config, &from_file);
    testrun(0 != pcm);
    testrun(4800 == ((internal_pcm_gen *)pcm)->buffer->num_samples);
    pcm = ov_pcm_gen_free(pcm);

    from_file.codec_config = ov_value_free(from_file.codec_config);
    remove_temp_file(path);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_sinusoid_parameters(void) {

    ov_pcm_gen_sinusoids params = {.frequency_hertz = 440};

    // No wobble unless both period and displacement are set
    internal_sinusoids *internal = create_internal_sinusoids(&params, 8000);
    testrun(0 != internal);
    testrun(!internal->wobble);
    testrun(440 == internal->parameters.frequency_hertz);
    free(internal);

    params.wobble.period_secs = 2;
    internal = create_internal_sinusoids(&params, 8000);
    testrun(0 != internal);
    testrun(!internal->wobble);
    free(internal);

    params.wobble.period_secs = 0;
    params.wobble.frequency_disp_hertz = 20;
    internal = create_internal_sinusoids(&params, 8000);
    testrun(0 != internal);
    testrun(!internal->wobble);
    free(internal);

    params.wobble.period_secs = 2;
    internal = create_internal_sinusoids(&params, 8000);
    testrun(0 != internal);
    testrun(internal->wobble);
    testrun(2 == internal->parameters.wobble.period_secs);
    testrun(20 == internal->parameters.wobble.frequency_disp_hertz);
    free(internal);

    // Whatever is no finite number is refused
    double no_numbers[] = {NAN, INFINITY, -INFINITY};

    for (size_t i = 0; i < sizeof(no_numbers) / sizeof(no_numbers[0]); ++i) {

        params = (ov_pcm_gen_sinusoids){.frequency_hertz = no_numbers[i]};
        testrun(0 == create_internal_sinusoids(&params, 8000));

        params = (ov_pcm_gen_sinusoids){.frequency_hertz = 440,
                                        .wobble.period_secs = no_numbers[i],
                                        .wobble.frequency_disp_hertz = 1};
        testrun(0 == create_internal_sinusoids(&params, 8000));

        params = (ov_pcm_gen_sinusoids){.frequency_hertz = 440,
                                        .wobble.period_secs = 1,
                                        .wobble.frequency_disp_hertz =
                                            no_numbers[i]};
        testrun(0 == create_internal_sinusoids(&params, 8000));

        ov_pcm_gen_config config = {.sample_rate_hertz = 8000,
                                    .frame_length_usecs = 20000};
        testrun(0 == ov_pcm_gen_create(OV_SINUSOIDS, config, &params));
    }

    // The phase step per sample must be a finite number:
    // A sample rate of 0 ...
    params = (ov_pcm_gen_sinusoids){.frequency_hertz = 440};
    testrun(0 == create_internal_sinusoids(&params, 0));

    // ... frequency plus displacement beyond the range of double ...
    params = (ov_pcm_gen_sinusoids){.frequency_hertz = 1.5e308,
                                    .wobble.period_secs = 1,
                                    .wobble.frequency_disp_hertz = -1.5e308};
    testrun(0 == create_internal_sinusoids(&params, 8000));

    // ... or their product with the phase per hertz
    params = (ov_pcm_gen_sinusoids){.frequency_hertz = 1e308};
    testrun(0 == create_internal_sinusoids(&params, 1e-3));

    // Negative frequencies are fine
    params = (ov_pcm_gen_sinusoids){.frequency_hertz = -440};
    internal = create_internal_sinusoids(&params, 8000);
    testrun(0 != internal);
    free(internal);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_impl_without_self(void) {

    testrun(0 == impl_generate_sinusoids(0));
    testrun(0 == impl_generate_white_noise(0));
    testrun(0 == impl_generate_buffer(0));
    testrun(0 == impl_free(0));
    testrun(0 == internal_buffer_free(0));

    testrun(0.0 == wrap_phase(0.0));
    testrun(fabs(wrap_phase(-M_PI / 2.0) - 1.5 * M_PI) < 1e-12);
    testrun(fabs(wrap_phase(5.0 * M_PI) - M_PI) < 1e-12);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_config_print_fails(void) {

    ov_pcm_gen_config config = {.sample_rate_hertz = 8000,
                                .frame_length_usecs = 20000};

    // Indentation which does not fit an int
    FILE *out = tmpfile();
    testrun(0 != out);
    testrun(!ov_pcm_gen_config_print(out, &config, (size_t)INT_MAX + 1));
    testrun(0 == ftell(out));

    // Without config, that is what is printed
    testrun(!ov_pcm_gen_config_print(out, 0, 0));
    testrun(14 == ftell(out));
    rewind(out);

    char buf[64] = {0};
    testrun(14 == fread(buf, 1, sizeof(buf) - 1, out));
    testrun(0 == strcmp("(NULL POINTER)", buf));
    fclose(out);

    testrun(!ov_pcm_gen_config_print(0, &config, 0));

    // A stream which cannot be written to
    out = fopen("/dev/null", "r");
    testrun(0 != out);
    testrun(!ov_pcm_gen_config_print(out, &config, 2));
    fclose(out);

    // And what is printed if all is fine
    out = tmpfile();
    testrun(0 != out);
    testrun(ov_pcm_gen_config_print(out, &config, 0));
    rewind(out);
    memset(buf, 0, sizeof(buf));
    testrun(0 < fread(buf, 1, sizeof(buf) - 1, out));
    testrun(0 == strcmp("Sample rate (Hz): 8000.000000    Frame length(usec): "
                        "20000\n",
                        buf));
    fclose(out);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_from_file_limits(void) {

    // Larger than what is replayed: Refused without reading it.
    // The file is sparse - it does not occupy what its size tells
    char *path = write_temp_file((uint8_t const *)"ab", 2);
    testrun(0 != path);
    testrun(0 == truncate(path, (off_t)MAX_REPLAY_FILE_BYTES + 1));

    size_t size = 17;
    testrun(0 == read_file(path, MAX_REPLAY_FILE_BYTES, &size));
    testrun(17 == size);

    ov_pcm_gen_config config = {.sample_rate_hertz = 1000,
                                .frame_length_usecs = 8000};
    ov_pcm_gen_from_file from_file = {.file_name = path};
    testrun(0 == ov_pcm_gen_create(OV_FROM_FILE, config, &from_file));

    // Whatever is read fits into the buffer it is decoded to: a file
    // larger than this buffer (128 MiB) is refused without reading it
    testrun(decode_capacity(MAX_REPLAY_FILE_BYTES) >= MAX_REPLAY_FILE_BYTES);
    testrun(decode_capacity(1) >= 1);

    testrun(0 == truncate(path, (off_t)128 * 1024 * 1024 + 1));
    testrun(0 == read_file(path, MAX_REPLAY_FILE_BYTES, &size));
    testrun(17 == size);

    // Back to 2 bytes: read entirely
    testrun(0 == truncate(path, 2));
    uint8_t *content = read_file(path, MAX_REPLAY_FILE_BYTES, &size);
    testrun(0 != content);
    testrun(2 == size);
    testrun(0 == memcmp(content, "ab", 2));
    free(content);
    remove_temp_file(path);

    // No such file
    testrun(0 == read_file("/tmp/ov_pcm_gen_test_there_is_no_such_file",
                           MAX_REPLAY_FILE_BYTES, &size));
    testrun(2 == size);

    // No path, or nowhere to tell the size (dereferenced before)
    path = write_temp_file((uint8_t const *)"abc", 3);
    testrun(0 != path);
    testrun(0 == read_file(0, MAX_REPLAY_FILE_BYTES, &size));
    testrun(0 == read_file(path, MAX_REPLAY_FILE_BYTES, 0));
    testrun(2 == size);

    // the limit: one byte less, the limit, one byte more
    content = read_file(path, 4, &size);
    testrun(0 != content);
    testrun(3 == size);
    free(content);
    size = 17;
    content = read_file(path, 3, &size);
    testrun(0 != content);
    testrun(3 == size);
    free(content);
    size = 17;
    testrun(0 == read_file(path, 2, &size));
    testrun(17 == size);
    remove_temp_file(path);
    path = 0;

    // decode_file() checks the size on its own
    char json[64] = {0};
    snprintf(json, sizeof(json), "{\"codec\":\"%s\"}", ov_codec_g711_id());
    ov_value *g711 =
        ov_value_json_parse(json, strlen(json), ov_value_config_default(), NULL);
    testrun(0 != g711);

    /* G.711 yields twice what it gets: a file of more than half of the
     * buffer (64 MiB) cannot be decoded into it. It was read as a whole
     * nevertheless, and refused afterwards. */

    testrun(MAX_REPLAY_FILE_BYTES == max_file_bytes(0));
    testrun(MAX_DECODED_BYTES / 2 == max_file_bytes(g711));
    testrun(decode_capacity(max_file_bytes(g711)) >= 2 * max_file_bytes(g711));

    snprintf(json, sizeof(json), "{\"codec\":\"%s\"}",
             ov_codec_pcm16_signed_id());
    ov_value *pcm16 = ov_value_json_parse(json, strlen(json),
                                          ov_value_config_default(), NULL);
    testrun(0 != pcm16);
    testrun(MAX_REPLAY_FILE_BYTES == max_file_bytes(pcm16));
    pcm16 = ov_value_free(pcm16);

    ov_value *no_codec = ov_value_object();
    testrun(MAX_REPLAY_FILE_BYTES == max_file_bytes(no_codec));
    no_codec = ov_value_free(no_codec);

    // a sparse file again: refused by its size, not read
    path = write_temp_file((uint8_t const *)"ab", 2);
    testrun(0 != path);
    testrun(0 == truncate(path, (off_t)max_file_bytes(g711) + 1));

    size = 17;
    testrun(0 == read_file(path, max_file_bytes(g711), &size));
    testrun(17 == size);

    from_file = (ov_pcm_gen_from_file){.file_name = path, .codec_config = g711};
    testrun(0 == ov_pcm_gen_create(OV_FROM_FILE, config, &from_file));

    remove_temp_file(path);

    uint8_t const data[] = {1, 2, 3, 4, 5, 6, 7, 8};
    internal_buffer internal = {0};

    testrun(!decode_file(&internal, data, max_file_bytes(g711) + 1, g711, 8000,
                         true));
    testrun(0 == internal.samples);

    testrun(!decode_file(&internal, data, 0, g711, 8000, true));
    testrun(0 == internal.samples);
    testrun(!decode_file(&internal, data, MAX_REPLAY_FILE_BYTES + 1, g711, 8000,
                         true));
    testrun(0 == internal.samples);
    testrun(0 == internal.num_samples);

    // Without codec config: Nothing decoded
    testrun(!decode_file(&internal, data, sizeof(data), 0, 8000, true));
    testrun(0 == internal.samples);

    // Rates between which cannot be resampled
    testrun(!decode_file(&internal, data, sizeof(data), g711, 1, true));
    testrun(0 == internal.samples);
    testrun(0 == internal.num_samples);

    // Unless resampling is not asked for: As the codec yields it
    testrun(decode_file(&internal, data, sizeof(data), g711, 1, false));
    testrun(0 != internal.samples);
    testrun(8 == internal.num_samples);
    free(internal.samples);
    internal = (internal_buffer){0};

    /* Opus files are refused: a file of one packet (20 ms of silence) was
     * decoded, more packets were not - there is no container to split
     * them */
    snprintf(json, sizeof(json), "{\"codec\":\"%s\",\"sample_rate_hz\":48000}",
             ov_codec_opus_id());
    ov_value *opus =
        ov_value_json_parse(json, strlen(json), ov_value_config_default(), NULL);
    testrun(0 != opus);

    ov_codec_factory *factory = ov_codec_factory_create_standard();
    ov_codec *encoder = ov_codec_factory_get_codec_from_value(factory, opus, 1);
    testrun(0 != encoder);

    int16_t const silence[960] = {0};
    uint8_t frame[400] = {0};
    int32_t bytes = ov_codec_encode(encoder, (uint8_t const *)silence,
                                    sizeof(silence), frame, sizeof(frame));
    testrun((0 < bytes) && (4 * (size_t)bytes < sizeof(silence)));

    testrun(!decode_file(&internal, frame, (size_t)bytes, opus, 48000, true));
    testrun(0 == internal.samples);

    // Two channels: refused, they are no mono samples
    testrun(ov_codec_parameters_set_channels(opus, 2));
    testrun(!decode_file(&internal, frame, (size_t)bytes, opus, 48000, true));
    testrun(0 == internal.samples);

    encoder = ov_codec_free(encoder);
    factory = ov_codec_factory_free(factory);
    opus = ov_value_free(opus);

    // ... with codecs which do not know their channels as well
    testrun(ov_codec_parameters_set_channels(g711, 2));
    testrun(!decode_file(&internal, data, sizeof(data), g711, 8000, true));
    testrun(0 == internal.samples);
    testrun(ov_codec_parameters_set_channels(g711, 1));

    // Resampled 8 kHz -> 16 kHz: twice the samples
    testrun(decode_file(&internal, data, sizeof(data), g711, 16000, true));
    testrun(0 != internal.samples);
    testrun(16 == internal.num_samples);
    free(internal.samples);

    internal = (internal_buffer){0};

    /* Resampled to more than the limit of what is decoded: the limit held
     * for the decoded samples only, 40000 samples of 8 kHz became 80
     * million samples of 16 MHz (160 MB). Refused ahead of the allocation. */

    uint8_t *long_data = calloc(1, 40000);
    testrun(0 != long_data);

    testrun(!decode_file(&internal, long_data, 40000, g711, 16000000, true));
    testrun(0 == internal.samples);
    testrun(0 == internal.num_samples);

    // ... while what fits is resampled as before
    testrun(decode_file(&internal, long_data, 40000, g711, 16000, true));
    testrun(0 != internal.samples);
    testrun(80000 == internal.num_samples);
    free(internal.samples);
    internal = (internal_buffer){0};

    /* The content of the file is freed once it is decoded, ahead of the
     * resampling: not three buffers at once */

    uint8_t *owned = long_data;
    testrun(!decode_file_freeing(&internal, long_data, 0, g711, 16000, true,
                                 &owned));
    testrun(long_data == owned); // not decoded: still the caller's

    testrun(decode_file_freeing(&internal, long_data, 40000, g711, 16000, true,
                                &owned));
    testrun(0 == owned);
    testrun(80000 == internal.num_samples);
    free(internal.samples);
    internal = (internal_buffer){0};

    // Without a codec nothing is decoded: the caller frees it
    owned = calloc(1, 7);
    testrun(0 != owned);
    testrun(!decode_file_freeing(&internal, owned, 7,
                                 0 /* no codec */, 16000, true, &owned));
    testrun(0 != owned); // no codec: never decoded
    free(owned);
    owned = 0;

    g711 = ov_value_free(g711);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_resampled_samples_valid(void) {

    const size_t max_samples = MAX_DECODED_BYTES / sizeof(int16_t);

    testrun(!resampled_samples_valid(-1));
    testrun(!resampled_samples_valid(0));
    testrun(resampled_samples_valid(1));
    testrun(resampled_samples_valid((ssize_t)max_samples - 1));
    testrun(resampled_samples_valid((ssize_t)max_samples));
    testrun(!resampled_samples_valid((ssize_t)max_samples + 1));
    testrun(!resampled_samples_valid((ssize_t)MAX_DECODED_BYTES));
    testrun(!resampled_samples_valid(SSIZE_MAX));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_from_file_no_regular_file(void) {

    ov_pcm_gen_config config = {.sample_rate_hertz = 1000,
                                .frame_length_usecs = 8000};

    // A directory (no link to one) can be opened, but is not replayed
    char dir[] = "/tmp/ov_pcm_gen_test_dirXXXXXX";
    testrun(0 != mkdtemp(dir));

    char real[PATH_MAX] = {0};
    testrun(0 != realpath(dir, real));

    size_t size = 17;
    testrun(0 == read_file(real, MAX_REPLAY_FILE_BYTES, &size));
    testrun(17 == size);

    ov_pcm_gen_from_file from_file = {.file_name = real};
    testrun(0 == ov_pcm_gen_create(OV_FROM_FILE, config, &from_file));

    // ... neither is a device, whatever could be read from it
    testrun(0 == read_file("/dev/zero", MAX_REPLAY_FILE_BYTES, &size));
    testrun(17 == size);

    from_file.file_name = "/dev/zero";
    testrun(0 == ov_pcm_gen_create(OV_FROM_FILE, config, &from_file));

    /* ... nor a FIFO without a writer. Opening it for reading blocked the
     * caller until someone opened it for writing. */
    char fifo[PATH_MAX + 16] = {0};
    snprintf(fifo, sizeof(fifo), "%s/fifo", real);
    testrun(0 == mkfifo(fifo, 0600));

    testrun(0 == read_file(fifo, MAX_REPLAY_FILE_BYTES, &size));
    testrun(17 == size);

    from_file.file_name = fifo;
    testrun(0 == ov_pcm_gen_create(OV_FROM_FILE, config, &from_file));
    testrun(0 == unlink(fifo));

    // A file within the directory is fine
    char path[PATH_MAX + 16] = {0};
    snprintf(path, sizeof(path), "%s/pcm", real);

    FILE *f = fopen(path, "w");
    testrun(0 != f);
    testrun(4 == fwrite("\x01\x02\x03\x04", 1, 4, f));
    testrun(0 == fclose(f));

    from_file.file_name = path;
    ov_pcm_gen *pcm = ov_pcm_gen_create(OV_FROM_FILE, config, &from_file);
    testrun(0 != pcm);
    testrun(2 == ((internal_pcm_gen *)pcm)->buffer->num_samples);
    testrun(0x0102 == ((internal_pcm_gen *)pcm)->buffer->samples[0]);
    testrun(0x0304 == ((internal_pcm_gen *)pcm)->buffer->samples[1]);
    pcm = ov_pcm_gen_free(pcm);

    testrun(0 == unlink(path));
    testrun(0 == rmdir(real));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_from_file_decoding(void) {

    internal_buffer internal = {0};

    /* 1. The raw codec hands on the bytes as they are: an odd number of
     *    them is no PCM16 */
    char json[64] = {0};
    snprintf(json, sizeof(json), "{\"codec\":\"%s\"}", ov_codec_raw_id());
    ov_value *raw =
        ov_value_json_parse(json, strlen(json), ov_value_config_default(), NULL);
    testrun(0 != raw);

    int16_t const pcm[] = {100, -200, 300, -400};

    testrun(!decode_file(&internal, (uint8_t const *)pcm, 7, raw, 48000,
                         false));
    testrun(0 == internal.samples);
    testrun(0 == internal.num_samples);

    // An even number: taken as it is
    testrun(decode_file(&internal, (uint8_t const *)pcm, sizeof(pcm), raw,
                        48000, false));
    testrun(0 != internal.samples);
    testrun(4 == internal.num_samples);
    testrun(0 == memcmp(pcm, internal.samples, sizeof(pcm)));
    free(internal.samples);
    internal = (internal_buffer){0};

    // ... through the generator as well
    uint8_t const odd[] = {1, 2, 3, 4, 5};
    char *path = write_temp_file(odd, sizeof(odd));
    testrun(0 != path);

    ov_pcm_gen_config config = {.sample_rate_hertz = 48000,
                                .frame_length_usecs = 1000};
    ov_pcm_gen_from_file from_file = {.file_name = path, .codec_config = raw};
    testrun(0 == ov_pcm_gen_create(OV_FROM_FILE, config, &from_file));
    remove_temp_file(path);

    raw = ov_value_free(raw);

    /* 2. So few samples that nothing is left of them at the lower rate */
    snprintf(json, sizeof(json), "{\"codec\":\"%s\"}", ov_codec_g711_id());
    ov_value *g711 =
        ov_value_json_parse(json, strlen(json), ov_value_config_default(), NULL);
    testrun(0 != g711);

    uint8_t const data[] = {0x55, 0x2a, 0x7f, 0x11};

    // 1 sample at 8 kHz are 0.375 samples at 3 kHz
    testrun(!decode_file(&internal, data, 1, g711, 3000, true));
    testrun(0 == internal.samples);
    testrun(0 == internal.num_samples);

    // 4 samples are 1.5: 2
    testrun(decode_file(&internal, data, 4, g711, 3000, true));
    testrun(0 != internal.samples);
    testrun(2 == internal.num_samples);
    free(internal.samples);
    internal = (internal_buffer){0};

    // ... and not resampled they are kept
    testrun(decode_file(&internal, data, 1, g711, 3000, false));
    testrun(0 != internal.samples);
    testrun(1 == internal.num_samples);
    free(internal.samples);
    internal = (internal_buffer){0};

    g711 = ov_value_free(g711);

    /* 3. A file beyond a quarter of what is decoded at most (128 MiB): it
     *    is decoded entirely nevertheless, PCM16 yields as much as it
     *    gets */
    snprintf(json, sizeof(json), "{\"codec\":\"%s\"}",
             ov_codec_pcm16_signed_id());
    ov_value *pcm16 =
        ov_value_json_parse(json, strlen(json), ov_value_config_default(), NULL);
    testrun(0 != pcm16);

    const size_t size = 32 * 1024 * 1024 + 4;
    uint8_t *content = calloc(1, size);
    testrun(0 != content);

    content[0] = 0x01;
    content[1] = 0x02;
    content[size - 2] = 0x0a;
    content[size - 1] = 0x0b;

    testrun(decode_file(&internal, content, size, pcm16, 48000, false));
    testrun(0 != internal.samples);
    testrun(size / 2 == internal.num_samples);
    testrun(0x0102 == internal.samples[0]);
    testrun(0 == internal.samples[1]);
    testrun(0 == internal.samples[size / 2 - 2]);
    testrun(0x0a0b == internal.samples[size / 2 - 1]);

    free(internal.samples);
    free(content);
    pcm16 = ov_value_free(pcm16);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define SHRINKING_FILE_BYTES ((off_t)(8 * 1024 * 1024))

static atomic_bool g_shrink_stop;

/* Empties the file and gives it its size again, over and over */
static void *shrink_file(void *arg) {

    int fd = *(int *)arg;

    while (!atomic_load(&g_shrink_stop)) {

        if (0 != ftruncate(fd, 0))
            break;

        if (0 != ftruncate(fd, SHRINKING_FILE_BYTES))
            break;
    }

    return 0;
}

static int test_from_file_shrinking(void) {

    /* A file which loses its content while it is read: either all of it is
     * read, or nothing is returned - never a part of it. */

    char *path = write_temp_file((uint8_t const *)"ab", 2);
    testrun(0 != path);

    int fd = open(path, O_RDWR);
    testrun(-1 < fd);
    testrun(0 == ftruncate(fd, 0));
    testrun(0 == ftruncate(fd, SHRINKING_FILE_BYTES));

    atomic_store(&g_shrink_stop, false);

    pthread_t thread;
    testrun(0 == pthread_create(&thread, 0, shrink_file, &fd));

    bool consistent = true;
    size_t refused = 0;

    for (size_t i = 0; (i < 400) && (0 == refused); ++i) {

        size_t size = 17;
        uint8_t *content = read_file(path, MAX_REPLAY_FILE_BYTES, &size);

        if (0 == content) {

            // found empty (size untouched), or shrunk while it was read
            if ((17 != size) && ((size_t)SHRINKING_FILE_BYTES != size))
                consistent = false;

            if (17 != size)
                ++refused;

            continue;
        }

        if (((size_t)SHRINKING_FILE_BYTES != size) || (0 != content[0]) ||
            (0 != content[size - 1]))
            consistent = false;

        free(content);
    }

    atomic_store(&g_shrink_stop, true);
    testrun(0 == pthread_join(thread, 0));

    testrun(consistent);

    // Left alone it is read entirely
    testrun(0 == ftruncate(fd, SHRINKING_FILE_BYTES));

    size_t size = 0;
    uint8_t *content = read_file(path, MAX_REPLAY_FILE_BYTES, &size);
    testrun(0 != content);
    testrun((size_t)SHRINKING_FILE_BYTES == size);
    testrun(0 == content[0]);
    testrun(0 == content[size - 1]);
    free(content);

    close(fd);
    remove_temp_file(path);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_value *codec_json(char const *json) {

    return ov_value_json_parse(json, strlen(json), ov_value_config_default(),
                               NULL);
}

/*----------------------------------------------------------------------------*/

static void triangle(int16_t *pcm, size_t samples, size_t offset) {

    for (size_t i = 0; i < samples; ++i) {
        int32_t phase = (int32_t)((offset + i) % 40);
        int32_t value = (phase < 20) ? (phase - 10) : (30 - phase);
        pcm[i] = (int16_t)(value * 1000);
    }
}

/*----------------------------------------------------------------------------*/

static size_t generated_samples(char const *path, ov_value const *codec_config,
                                double rate) {

    ov_pcm_gen_config config = {.sample_rate_hertz = rate,
                                .frame_length_usecs = 20000};
    ov_pcm_gen_from_file from_file = {.file_name = (char *)path,
                                      .codec_config =
                                          (ov_value *)codec_config};

    ov_pcm_gen *pcm = ov_pcm_gen_create(OV_FROM_FILE, config, &from_file);
    if (0 == pcm) return 0;

    size_t samples = ((internal_pcm_gen *)pcm)->buffer->num_samples;
    pcm = ov_pcm_gen_free(pcm);
    return samples;
}

/*----------------------------------------------------------------------------*/

static int test_from_file_frames(void) {

    /* A compressed file was handed to the codec as one payload of RTP: an
     * MP3 file of more than 12 frames, AMR-WB in its storage format were
     * not decoded. They are decoded frame by frame. */

    ov_codec_factory *factory = ov_codec_factory_create_standard();
    testrun(0 != factory);

    int16_t pcm[1152] = {0};
    size_t offset = 0;

    /* 1. MP3: 30 frames at 16 kHz, behind an ID3v2 tag, an ID3v1 tag at
     *    the end */
    ov_value *mp3_config = codec_json("{\"codec\":\"mp3\","
                                      "\"sample_rate_hz\":16000,"
                                      "\"bitrate_kbps\":32}");
    testrun(0 != mp3_config);

    ov_codec *encoder =
        ov_codec_factory_get_codec_from_value(factory, mp3_config, 0);
    testrun(0 != encoder);

    const size_t file_capacity = 64 * 1024;
    uint8_t *file = calloc(1, file_capacity);
    testrun(0 != file);

    uint8_t const id3v2[] = {'I', 'D', '3', 3,   0,   0,   0,  0,
                             0,   5,   'x', 'x', 'x', 'x', 'x'};
    memcpy(file, id3v2, sizeof(id3v2));
    size_t length = sizeof(id3v2);
    size_t frames = 0;

    for (size_t i = 0; (i < 100) && (frames < 30); ++i) {

        // 576 samples are a frame at 16 kHz
        triangle(pcm, 576, offset);
        offset += 576;

        int32_t octets = encoder->encode(encoder, (uint8_t *)pcm,
                                         576 * sizeof(int16_t), file + length,
                                         file_capacity - length);
        testrun(0 <= octets);

        if (0 < octets) {
            length += (size_t)octets;
            ++frames;
        }
    }

    testrun(30 == frames);
    encoder = ov_codec_free(encoder);

    memcpy(file + length, "TAG", 3);
    length += 128;

    char *path = write_temp_file(file, length);
    testrun(0 != path);

    testrun(30 * 576 == generated_samples(path, mp3_config, 16000));

    // The rate of the file wins
    ov_value *mp3_48k = codec_json("{\"codec\":\"mp3\"}");
    testrun(0 != mp3_48k);
    testrun(30 * 576 == generated_samples(path, mp3_48k, 16000));
    testrun(3 * 30 * 576 <= generated_samples(path, mp3_48k, 48000) + 3);
    mp3_48k = ov_value_free(mp3_48k);

    remove_temp_file(path);

    /* A frame header of another sample rate behind the frames (a false sync
     * within a tag, another file appended) is skipped, not the whole file */
    const size_t frames_end = length - 128;
    uint8_t const other_rate[] = {0xff, 0xfb, 0x90, 0xc0}; // 44.1 kHz
    ov_mp3_frame header = {0};
    testrun(frames_end + 1024 <= file_capacity);
    memset(file + frames_end, 0, 1024);
    memcpy(file + frames_end, other_rate, sizeof(other_rate));
    testrun(ov_mp3_frame_parse(file + frames_end, 1024, &header));
    testrun(44100 == header.sample_rate_hertz);
    testrun(header.octets < 1024 - 128);
    memcpy(file + frames_end + header.octets, "TAG", 3);

    path = write_temp_file(file, frames_end + header.octets + 128);
    testrun(0 != path);
    testrun(30 * 576 == generated_samples(path, mp3_config, 16000));
    remove_temp_file(path);

    // Nothing but a tag
    path = write_temp_file(id3v2, sizeof(id3v2));
    testrun(0 != path);
    testrun(0 == generated_samples(path, mp3_config, 16000));
    remove_temp_file(path);

    mp3_config = ov_value_free(mp3_config);

    /* 2. AMR-WB: 25 frames of the storage format */
    ov_value *amr_config = codec_json("{\"codec\":\"amr_wb\","
                                      "\"octet_align\":true}");
    testrun(0 != amr_config);

    encoder = ov_codec_factory_get_codec_from_value(factory, amr_config, 0);
    testrun(0 != encoder);

    memcpy(file, "#!AMR-WB\n", 9);
    length = 9;

    for (frames = 0; frames < 25; ++frames) {

        triangle(pcm, 320, offset);
        offset += 320;

        uint8_t payload[100] = {0};
        int32_t octets = encoder->encode(encoder, (uint8_t *)pcm,
                                         320 * sizeof(int16_t), payload,
                                         sizeof(payload));

        // the mode request, the entry of the frame, the frame
        testrun(2 < octets);
        testrun(0 == (payload[1] & 0x80));

        file[length++] = payload[1] & 0x7c;
        memcpy(file + length, payload + 2, (size_t)octets - 2);
        length += (size_t)octets - 2;
    }

    encoder = ov_codec_free(encoder);

    path = write_temp_file(file, length);
    testrun(0 != path);

    // without octet_align in the configuration as well
    ov_value *amr_default = codec_json("{\"codec\":\"amr_wb\"}");
    testrun(0 != amr_default);
    testrun(25 * 320 == generated_samples(path, amr_config, 16000));
    testrun(25 * 320 == generated_samples(path, amr_default, 16000));

    /* More PCM than the limit: told as such, not as a damaged frame */
    g_max_decoded_bytes = 10 * 320 * sizeof(int16_t);
    testrun(0 == generated_samples(path, amr_config, 16000));
    remove_temp_file(path);

    ov_codec *decoder =
        ov_codec_factory_get_codec_from_value(factory, amr_config, 0);
    testrun(0 != decoder);
    decoded_pcm decoded = {0};
    testrun(!decode_amr_wb(decoder, file, length, &decoded));
    testrun(decoded.exceeded);
    testrun(10 * 320 * sizeof(int16_t) == decoded.octets);
    free(decoded.data);
    decoder = ov_codec_free(decoder);

    // a damaged frame is no limit
    g_max_decoded_bytes = MAX_DECODED_BYTES;
    decoder = ov_codec_factory_get_codec_from_value(factory, amr_config, 0);
    testrun(0 != decoder);
    decoded = (decoded_pcm){0};
    testrun(!decode_amr_wb(decoder, file, length - 1, &decoded));
    testrun(!decoded.exceeded);
    free(decoded.data);
    decoder = ov_codec_free(decoder);

    // truncated
    path = write_temp_file(file, length - 1);
    testrun(0 != path);
    testrun(0 == generated_samples(path, amr_config, 16000));
    remove_temp_file(path);

    // not in the storage format
    path = write_temp_file(file + 9, length - 9);
    testrun(0 != path);
    testrun(0 == generated_samples(path, amr_config, 16000));
    remove_temp_file(path);

    amr_default = ov_value_free(amr_default);
    amr_config = ov_value_free(amr_config);

    /* 3. Opus is refused */
    ov_value *opus_config = codec_json("{\"codec\":\"opus\"}");
    testrun(0 != opus_config);
    path = write_temp_file(file, length);
    testrun(0 != path);
    testrun(0 == generated_samples(path, opus_config, 48000));
    remove_temp_file(path);
    opus_config = ov_value_free(opus_config);

    free(file);
    factory = ov_codec_factory_free(factory);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_from_file_resample_long(void) {

    /* The stateless resampler refused more than about 25 s of output: a
     * longer file, which had to be resampled, was refused */

    ov_value *g711 = codec_json("{\"codec\":\"G.711\"}");
    testrun(0 != g711);

    internal_buffer internal = {0};

    // 30 s of 8 kHz to 44.1 kHz
    const size_t length = 30 * 8000;
    uint8_t *content = calloc(1, length);
    testrun(0 != content);

    for (size_t i = 0; i < length; ++i) {
        content[i] = (uint8_t)(0x10 + (i % 64));
    }

    testrun(decode_file(&internal, content, length, g711, 44100, true));
    testrun(30 * 44100 == internal.num_samples);
    free(internal.samples);
    internal = (internal_buffer){0};

    // ... through the generator as well
    char *path = write_temp_file(content, length);
    testrun(0 != path);
    testrun(30 * 44100 == generated_samples(path, g711, 44100));
    testrun(30 * 48000 == generated_samples(path, g711, 48000));
    remove_temp_file(path);

    free(content);

    /* The samples are those of the stateless resampler: the chunks are one
     * signal, without delay. 8 kHz to 48 kHz delays by whole samples. */

    uint8_t short_content[2000] = {0};
    for (size_t i = 0; i < sizeof(short_content); ++i) {
        short_content[i] = (uint8_t)((i * 37) % 256);
    }

    internal_buffer decoded = {0};
    testrun(decode_file(&decoded, short_content, sizeof(short_content), g711,
                        48000, false));
    testrun(sizeof(short_content) == decoded.num_samples);

    ov_pcm_16_resampler *resampler = ov_pcm_16_resampler_create(8000, 48000);
    testrun(0 != resampler);

    int16_t *expected = calloc(6 * sizeof(short_content), sizeof(int16_t));
    testrun(0 != expected);
    testrun(6 * sizeof(short_content) ==
            (size_t)ov_pcm_16_resample_uncached(
                resampler, decoded.samples, decoded.num_samples, expected,
                6 * sizeof(short_content)));

    testrun(decode_file(&internal, short_content, sizeof(short_content), g711,
                        48000, true));
    testrun(6 * sizeof(short_content) == internal.num_samples);
    testrun(0 == memcmp(expected, internal.samples,
                        internal.num_samples * sizeof(int16_t)));

    free(internal.samples);
    free(decoded.samples);
    free(expected);
    resampler = ov_pcm_16_resampler_free(resampler);
    g711 = ov_value_free(g711);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t g_stub_min_capacity = 0;

/* Decodes 2 octets with at least g_stub_min_capacity octets of space, fails
 * otherwise. SIZE_MAX: a damaged frame, it never decodes. */
static int32_t stub_decode(ov_codec *codec, uint64_t seq, uint8_t const *in,
                           size_t length, uint8_t *out, size_t capacity) {

    UNUSED(codec);
    UNUSED(seq);
    UNUSED(in);
    UNUSED(length);

    if ((SIZE_MAX == g_stub_min_capacity) || (capacity < g_stub_min_capacity))
        return -1;

    out[0] = 0;
    out[1] = 0;
    return 2;
}

static int test_decode_payload_limit_or_damage(void) {

    ov_codec stub = {.decode = stub_decode};
    uint8_t const payload[4] = {0};

    g_max_decoded_bytes = 64;

    // a frame which needs more space than is left: the limit
    g_stub_min_capacity = 128;
    decoded_pcm pcm = {0};
    testrun(!decode_payload(&stub, 0, payload, sizeof(payload), &pcm));
    testrun(pcm.exceeded);
    free(pcm.data);

    // a frame which does not decode at all, near the limit: damaged
    g_stub_min_capacity = SIZE_MAX;
    pcm = (decoded_pcm){0};
    testrun(!decode_payload(&stub, 0, payload, sizeof(payload), &pcm));
    testrun(!pcm.exceeded);
    free(pcm.data);

    // within the limit nothing changes
    g_stub_min_capacity = 0;
    pcm = (decoded_pcm){0};
    testrun(decode_payload(&stub, 0, payload, sizeof(payload), &pcm));
    testrun(2 == pcm.octets);
    testrun(!pcm.exceeded);
    free(pcm.data);

    g_max_decoded_bytes = MAX_DECODED_BYTES;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_codec_config_for_file(void) {

    uint8_t const content[4] = {0};

    ov_value *config = ov_value_object();
    ov_value *changed =
        codec_config_for_file(FILE_AMR_WB, config, content, sizeof(content));
    testrun(0 != changed);
    testrun(ov_value_is_true(
        ov_value_object_get(changed, OV_CODEC_AMR_WB_KEY_OCTET_ALIGN)));
    testrun(0 == ov_value_free(changed));
    testrun(0 == ov_value_free(config));

    // no object: nothing to change, and nothing is lost (LeakSanitizer)
    config = ov_value_string("amr-wb");
    testrun(0 != config);
    testrun(0 == codec_config_for_file(FILE_AMR_WB, config, content,
                                       sizeof(content)));
    testrun(0 == ov_value_free(config));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_pcm_gen", test_ov_pcm_gen_create, test_ov_pcm_gen_free,
            test_ov_pcm_gen_generate_frame, test_impl_generate_sinusoids,
            test_impl_generate_white_noise, test_impl_generate_from_file,
            test_ov_pcm_gen_config_print, test_invalid_config,
            test_frame_length, test_sinusoid_accuracy, test_white_noise_range,
            test_white_noise_fast,
            test_from_file_invalid, test_from_file_replay,
            test_from_file_codec, test_sinusoid_parameters,
            test_impl_without_self, test_config_print_fails,
            test_from_file_limits, test_resampled_samples_valid,
            test_from_file_no_regular_file,
            test_from_file_decoding, test_from_file_shrinking,
            test_from_file_frames, test_from_file_resample_long,
            test_decode_payload_limit_or_damage, test_codec_config_for_file);

/*----------------------------------------------------------------------------*/
