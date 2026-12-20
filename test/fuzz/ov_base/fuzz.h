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
        @file           fuzz.h

        Shared by the fuzz targets of ov_base.

        ------------------------------------------------------------------------
*/
#ifndef ov_base_fuzz_h
#define ov_base_fuzz_h

#include <fcntl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ov_log/ov_log.h>

/**
 * A property of the code under test which does not hold: abort, the fuzzer
 * keeps the input.
 */
#define FUZZ_CHECK(condition)                                                  \
    do {                                                                       \
        if (!(condition)) {                                                    \
            fprintf(stderr, "%s:%i: FUZZ_CHECK failed: %s\n", __FILE__,        \
                    __LINE__, #condition);                                     \
            abort();                                                           \
        }                                                                      \
    } while (0)

/**
 * Parsers log each input they refuse: without this the fuzzers spend their
 * time on writing logs.
 */
static inline void fuzz_setup(void) {

    static bool done = false;

    if (!done) {

        /* ov_log_mute keeps the errors, which is what a parser logs for
         * each input it refuses: all goes to /dev/null. */

        int null = open("/dev/null", O_WRONLY);

        if (-1 < null)
            ov_log_set_output(0, 0, OV_LOG_EMERG,
                              (ov_log_output){.filehandle = null});

        ov_log_mute();
        done = true;
    }
}

/**
 * A copy of the input in a buffer of exactly its size: a read behind the
 * input is a read behind the allocation, and reported.
 * (A buffer of size 0 would be the same pointer for each empty input.)
 */
static inline uint8_t *fuzz_copy(const uint8_t *data, size_t size) {

    uint8_t *copy = malloc(size ? size : 1);
    FUZZ_CHECK(0 != copy);

    if (size)
        memcpy(copy, data, size);

    return copy;
}

/** The same with a terminating 0 behind the input. */
static inline char *fuzz_copy_string(const uint8_t *data, size_t size) {

    char *copy = malloc(size + 1);
    FUZZ_CHECK(0 != copy);

    if (size)
        memcpy(copy, data, size);

    copy[size] = 0;
    return copy;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#endif /* ov_base_fuzz_h */
