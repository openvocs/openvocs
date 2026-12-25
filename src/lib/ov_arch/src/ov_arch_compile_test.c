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
        @file           ov_arch_compile_test.c

        @date           2026-12-10

        Unit tests of ov_arch_compile.c

        ------------------------------------------------------------------------
*/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE // of ov_arch_compile.c, before the first header
#endif

#include "../include/testrun.h"
#include "ov_arch_compile.c"

/*----------------------------------------------------------------------------*/

static size_t count_char(char const *str, char c) {

    size_t count = 0;

    for (; (0 != str) && (0 != *str); ++str) {
        if (c == *str) {
            ++count;
        }
    }

    return count;
}

/*----------------------------------------------------------------------------*/

OV_ARCH_COMPILE_DEPRECATED("only there to check that the macros expand")
static int annotated(int x);

/* OV_ARCH_COMPILE_WARNING and a call of a function declared with
 * OV_ARCH_COMPILE_ATTRIBUTE_WARNING are warnings (errors with -Werror) by
 * design: the declaration alone must compile without one. */
OV_ARCH_COMPILE_ATTRIBUTE_WARNING("only there to check the declaration")
int never_called(void);

#ifndef OV_ARCH_COMPILE_WARNING
#error "OV_ARCH_COMPILE_WARNING missing"
#endif

static int annotated(int x) { return x + 1; }

/*----------------------------------------------------------------------------*/

int test_macros(void) {

    /* The macros must expand to something a declaration can carry. Calling
     * the deprecated function would be a warning, hence an error: we only
     * take its address. */

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    int (*func)(int) = annotated;
#pragma GCC diagnostic pop

    testrun(0 != func);
    testrun(3 == func(2));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#if (defined(__GLIBC__) && defined(__GNUC__) && (__GNUC__ >= 4)) ||             \
    defined(__APPLE__)

int test_frame_to_string(void) {

    char target[MAX_FRAME_LENGTH] = {0};
    char expected[MAX_FRAME_LENGTH] = {0};

    int marker = 0;
    void const *address = &marker;

    // invalid arguments

    testrun(0 == frame_to_string(0, sizeof(target), address, "sym"));
    testrun(0 == frame_to_string(target, 0, address, "sym"));
    testrun(0 == frame_to_string(0, 0, 0, 0));
    testrun(0 == target[0]);

    // symbol and address

    snprintf(expected, sizeof(expected), "sym (%p)", address);

    testrun(target == frame_to_string(target, sizeof(target), address, "sym"));
    testrun(0 == strcmp(expected, target));

    // no symbol

    snprintf(expected, sizeof(expected), "UNKNOWN (%p)", address);

    memset(target, 'x', sizeof(target));
    testrun(target == frame_to_string(target, sizeof(target), address, 0));
    testrun(0 == strcmp(expected, target));

    // neither symbol nor address

    snprintf(expected, sizeof(expected), "UNKNOWN (%p)", (void *)0);

    testrun(target == frame_to_string(target, sizeof(target), 0, 0));
    testrun(0 == strcmp(expected, target));

    // empty symbol

    snprintf(expected, sizeof(expected), " (%p)", address);

    testrun(target == frame_to_string(target, sizeof(target), address, ""));
    testrun(0 == strcmp(expected, target));

    // truncated: never more than max_bytes including the terminating 0

    memset(target, 'x', sizeof(target));
    testrun(target == frame_to_string(target, 5, address, "abcdefgh"));
    testrun(0 == strcmp("abcd", target));
    testrun('x' == target[5]);

    memset(target, 'x', sizeof(target));
    testrun(target == frame_to_string(target, 1, address, "abcdefgh"));
    testrun(0 == target[0]);
    testrun('x' == target[1]);

    // symbol longer than the target

    char long_symbol[3 * MAX_FRAME_LENGTH] = {0};
    memset(long_symbol, 's', sizeof(long_symbol) - 1);

    memset(target, 'x', sizeof(target));
    testrun(target ==
            frame_to_string(target, sizeof(target), address, long_symbol));
    testrun(sizeof(target) - 1 == strlen(target));
    testrun(0 == strncmp(long_symbol, target, sizeof(target) - 1));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_backtrace_to_string(void) {

    int markers[3] = {0};
    void *addresses[3] = {&markers[0], &markers[1], &markers[2]};
    char *symbols[3] = {"first", 0, "third"};

    char expected[4 * MAX_FRAME_LENGTH] = {0};

    // no frames: empty string

    char *bt = backtrace_to_string(addresses, symbols, 0);
    testrun(0 != bt);
    testrun(0 == bt[0]);
    free(bt);

    bt = backtrace_to_string(0, 0, 0);
    testrun(0 != bt);
    testrun(0 == bt[0]);
    free(bt);

    // one frame

    snprintf(expected, sizeof(expected), "\nfirst (%p)", addresses[0]);

    bt = backtrace_to_string(addresses, symbols, 1);
    testrun(0 != bt);
    testrun(0 == strcmp(expected, bt));
    free(bt);

    // several frames, one of them without symbol, in their order

    snprintf(expected, sizeof(expected),
             "\nfirst (%p)\nUNKNOWN (%p)\nthird (%p)", addresses[0],
             addresses[1], addresses[2]);

    bt = backtrace_to_string(addresses, symbols, 3);
    testrun(0 != bt);
    testrun(0 == strcmp(expected, bt));
    testrun(3 == count_char(bt, '\n'));
    free(bt);

    // no symbols at all (backtrace_symbols failed)

    snprintf(expected, sizeof(expected),
             "\nUNKNOWN (%p)\nUNKNOWN (%p)\nUNKNOWN (%p)", addresses[0],
             addresses[1], addresses[2]);

    bt = backtrace_to_string(addresses, 0, 3);
    testrun(0 != bt);
    testrun(0 == strcmp(expected, bt));
    free(bt);

    // symbols which are too long are cut, each frame keeps its line

    char long_symbol[3 * MAX_FRAME_LENGTH] = {0};
    memset(long_symbol, 's', sizeof(long_symbol) - 1);

    char *long_symbols[3] = {long_symbol, long_symbol, long_symbol};

    bt = backtrace_to_string(addresses, long_symbols, 3);
    testrun(0 != bt);
    testrun(3 == count_char(bt, '\n'));
    testrun(strlen(bt) <= 3 * MAX_FRAME_LENGTH);

    // '\n' + (MAX_FRAME_LENGTH - 2) characters per frame
    testrun(3 * (MAX_FRAME_LENGTH - 1) == strlen(bt));
    testrun(3 * (MAX_FRAME_LENGTH - 2) == count_char(bt, 's'));
    testrun('\n' == bt[0]);
    testrun('\n' == bt[MAX_FRAME_LENGTH - 1]);
    testrun('\n' == bt[2 * (MAX_FRAME_LENGTH - 1)]);
    free(bt);

    return testrun_log_success();
}

#endif

/*----------------------------------------------------------------------------*/

#if (defined(__GLIBC__) && defined(__GNUC__) && (__GNUC__ >= 4)) ||             \
    defined(__APPLE__)

int test_backtrace_to_string_refuses(void) {

    char *symbols[] = {"a"};

    // Frames to print, but no addresses
    testrun(0 == backtrace_to_string(0, symbols, 1));
    testrun(0 == backtrace_to_string(0, 0, 3));

    // More frames than a string could ever hold - refused before anything
    // is read or allocated
    void *addresses[] = {(void *)0x1};

    testrun(0 == backtrace_to_string(addresses, symbols, SIZE_MAX));
    testrun(0 == backtrace_to_string(addresses, symbols,
                                     (SIZE_MAX - 1) / MAX_FRAME_LENGTH + 1));

    // A frame without symbol is still printed with its address
    char *bt = backtrace_to_string(addresses, 0, 1);
    testrun(0 != bt);
    testrun('\n' == bt[0]);
    testrun(0 != strstr(bt, "0x1"));
    testrun(strlen(bt) < MAX_FRAME_LENGTH);
    free(bt);

    return testrun_log_success();
}

#endif

/*----------------------------------------------------------------------------*/

/* A backtrace with depth calls below the caller */
static __attribute__((noinline)) char *backtrace_below(int depth) {

    char *volatile bt = (0 < depth) ? backtrace_below(depth - 1)
                                    : ov_arch_compile_backtrace(100);
    return bt;
}

/*----------------------------------------------------------------------------*/

#if defined(__linux__) && defined(__aarch64__) && defined(__GLIBC__)

/* Called by code without a frame pointer: x29 is whatever it is used for */
static __attribute__((noinline)) char *backtrace_with_x29(uintptr_t value) {

    register uintptr_t result __asm__("x0") = 100;

    __asm__ volatile("mov x19, x29\n\t"
                     "mov x29, %[value]\n\t"
                     "bl ov_arch_compile_backtrace\n\t"
                     "mov x29, x19\n\t"
                     : "+r"(result)
                     : [value] "r"(value)
                     : "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9",
                       "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17",
                       "x18", "x19", "x30", "v0", "v1", "v2", "v3", "v4", "v5",
                       "v6", "v7", "v16", "v17", "v18", "v19", "v20", "v21",
                       "v22", "v23", "v24", "v25", "v26", "v27", "v28", "v29",
                       "v30", "v31", "cc", "memory");

    return (char *)result;
}

static int check_backtrace_no_frame_pointer(void) {

    uint64_t here = 0;
    const uintptr_t sp = (uintptr_t)&here & ~(uintptr_t)15;
    const uintptr_t values[] = {0, 7, 16, sp - 4096, sp + 32 * 1024 * 1024,
                                UINTPTR_MAX - 15};

    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        char *bt = backtrace_with_x29(values[i]);
        testrun(0 != bt);
        testrun('\n' == bt[0]);
        free(bt);
    }

    return testrun_log_success();
}

#else

static int check_backtrace_no_frame_pointer(void) {

    return testrun_log_success();
}

#endif

/*----------------------------------------------------------------------------*/

int test_ov_arch_compile_backtrace(void) {

#if (defined(__GLIBC__) && defined(__GNUC__) && (__GNUC__ >= 4)) ||             \
    defined(__APPLE__)

    // no frames requested

    char *bt = ov_arch_compile_backtrace(0);
    testrun(0 != bt);
    testrun(0 == bt[0]);
    free(bt);

    // exactly one frame: we are within a function

    bt = ov_arch_compile_backtrace(1);
    testrun(0 != bt);
    testrun('\n' == bt[0]);
    testrun(1 == count_char(bt, '\n'));
    testrun(1 < strlen(bt));
    testrun(strlen(bt) <= MAX_FRAME_LENGTH);
    testrun(0 != strchr(bt, '('));
    // each frame ends with its address - unless it is cut: the symbol of
    // glibc holds the path of the executable, which is a long one in a CI
    // (/builds/<group>/<project>/build/test/...), then the frame has the
    // most characters a frame can have ('\n' + MAX_FRAME_LENGTH - 2)
    if (MAX_FRAME_LENGTH - 1 > strlen(bt)) {
        testrun(')' == bt[strlen(bt) - 1]);
    } else {
        testrun(MAX_FRAME_LENGTH - 1 == strlen(bt));
    }
    free(bt);

    // never more frames than asked for

    bt = ov_arch_compile_backtrace(2);
    testrun(0 != bt);
    size_t frames_2 = count_char(bt, '\n');
    testrun((1 <= frames_2) && (2 >= frames_2));
    testrun(strlen(bt) <= 2 * MAX_FRAME_LENGTH);
    free(bt);

    // more frames allowed than there are

    const size_t many = 1000;

    bt = ov_arch_compile_backtrace(many);
    testrun(0 != bt);
    size_t frames_many = count_char(bt, '\n');
    testrun(frames_2 <= frames_many);
    testrun(many > frames_many);
    testrun('\n' == bt[0]);
    testrun('\n' != bt[strlen(bt) - 1]);
    testrun(strlen(bt) <= frames_many * MAX_FRAME_LENGTH);

    // no empty lines
    testrun(0 == strstr(bt, "\n\n"));

    // one address per frame: each frame ends with it, unless it is cut
    // (a long path of the executable or library, see above)
    for (char *line = bt; line; line = strchr(line + 1, '\n')) {
        char *end = strchr(line + 1, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        testrun(1 < len);
        testrun(MAX_FRAME_LENGTH - 1 >= len);
        testrun((')' == line[len - 1]) || (MAX_FRAME_LENGTH - 1 == len));
        testrun(0 != memchr(line, '(', len));
    }
    free(bt);

    // the callers are found: 20 more calls are 20 more frames
    char *less = backtrace_below(1);
    char *more = backtrace_below(21);
    testrun(less && more);
    testrun(3 <= count_char(less, '\n'));
    testrun(count_char(less, '\n') + 20 == count_char(more, '\n'));
    free(less);
    free(more);

    // The result is independent of earlier calls
    char *bt_1 = ov_arch_compile_backtrace(1);
    char *bt_2 = ov_arch_compile_backtrace(1);
    testrun(0 != bt_1);
    testrun(0 != bt_2);
    testrun(bt_1 != bt_2);
    testrun(1 == count_char(bt_1, '\n'));
    testrun(1 == count_char(bt_2, '\n'));
    free(bt_1);
    free(bt_2);

#else

    char *bt = ov_arch_compile_backtrace(0);
    testrun(0 != bt);
    testrun(0 == strcmp("=== Backtrace not supported ===", bt));
    free(bt);

    bt = ov_arch_compile_backtrace(10);
    testrun(0 != bt);
    testrun(0 == strcmp("=== Backtrace not supported ===", bt));
    free(bt);

#endif

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#if (defined(__GLIBC__) && defined(__GNUC__) && (__GNUC__ >= 4)) ||             \
    defined(__APPLE__)

RUN_TESTS("ov_arch_compile", test_macros, test_frame_to_string,
          test_backtrace_to_string, test_backtrace_to_string_refuses,
          test_ov_arch_compile_backtrace,
          check_backtrace_no_frame_pointer);

#else

RUN_TESTS("ov_arch_compile", test_macros, test_ov_arch_compile_backtrace,
          check_backtrace_no_frame_pointer);

#endif

/*----------------------------------------------------------------------------*/
