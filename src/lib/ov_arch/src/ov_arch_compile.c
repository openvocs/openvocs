/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)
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

        @author         Michael J. Beer, DLR/GSOC

        ------------------------------------------------------------------------
*/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE // pthread_getattr_np
#endif

#include "../include/ov_arch_compile.h"
#include <limits.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_FRAME_LENGTH 120
#define MAX_BACKTRACE_FRAMES 4096

/*****************************************************************************
                                    GNU LIBC
 ****************************************************************************/

#if (defined(__GLIBC__) && defined(__GNUC__) && (__GNUC__ >= 4)) ||             \
    defined(__APPLE__)

#include <execinfo.h>

static char *frame_to_string(char *target, const size_t max_bytes,
                             void const *address, char const *symbol) {

    if ((0 == target) || (0 == max_bytes)) {
        return NULL;
    }

    if (0 == symbol) {
        symbol = "UNKNOWN";
    }

    // a frame which does not fit is cut on purpose
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-truncation"
#endif
    snprintf(target, max_bytes, "%s (%p)", symbol, address);
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
    // just to be sure...
    target[max_bytes - 1] = 0;

    return target;
}

/*----------------------------------------------------------------------------*/

static char *backtrace_to_string(void *const *addresses, char *const *symbols,
                                 size_t num) {

    if ((0 == addresses) && (0 < num)) {
        return 0;
    }

    if (num > (SIZE_MAX - 1) / MAX_FRAME_LENGTH) {
        return 0;
    }

    /* One frame per line, each line at most MAX_FRAME_LENGTH incl. '\n' */
    const size_t max_len_bytes = num * MAX_FRAME_LENGTH + 1;

    char *bt = calloc(1, max_len_bytes);

    if (0 == bt) {
        return 0;
    }

    char frame[MAX_FRAME_LENGTH] = {0};
    size_t used = 0;

    for (size_t i = 0; i < num; ++i) {

        char const *symbol = (0 == symbols) ? 0 : symbols[i];

        int written = snprintf(
            bt + used, max_len_bytes - used, "\n%s",
            frame_to_string(frame, MAX_FRAME_LENGTH - 1, addresses[i], symbol));

        if (0 > written) {
            break;
        }

        used += (size_t)written;

        if (used >= max_len_bytes) {
            /* truncated - cannot happen given buffer size, but be safe */
            bt[max_len_bytes - 1] = 0;
            break;
        }
    }

    return bt;
}

/*----------------------------------------------------------------------------*/

#if defined(__linux__) && defined(__aarch64__)

/* backtrace() ended the process with SIGILL on processors which check signed
 * return addresses (PAC): the unwinder of gcc took the wrong state of the
 * signature of a frame. OV_ASSERT, which is to log and to go on, stopped a
 * service this way. The calling convention has a chain of the frames there:
 * the record of the caller and the return address.
 *
 * The register is no such record in code without frame pointers, or if the stack
 * is damaged: only what is within the stack of the thread is read. */

/* End of the stack of this thread, 0 if the address is not within it (as of a
 * signal handler with a stack of its own) */
static uintptr_t stack_end(uintptr_t address) {

    pthread_attr_t attr;
    void *start = NULL;
    size_t bytes = 0;

    if (0 != pthread_getattr_np(pthread_self(), &attr))
        return 0;

    const bool ok = (0 == pthread_attr_getstack(&attr, &start, &bytes));
    pthread_attr_destroy(&attr);

    if (!ok || (address < (uintptr_t)start) ||
        (address - (uintptr_t)start >= bytes))
        return 0;

    return (uintptr_t)start + bytes;
}

/*----------------------------------------------------------------------------*/

static __attribute__((noinline)) int get_backtrace(void **addresses,
                                                   int max_frames) {

    const uintptr_t *record = __builtin_frame_address(0);
    const uintptr_t end = stack_end((uintptr_t)record);
    int count = 0;

    while ((count < max_frames) && record &&
           (0 == ((uintptr_t)record % (2 * sizeof(uintptr_t))))) {

        // without the signature (xpaclri, no operation where there is none)
        register uintptr_t address __asm__("x30") = record[1];
        __asm__("hint #7" : "+r"(address));

        if (0 == address) {
            break;
        }

        addresses[count++] = (void *)address;

        // the callers are above, within the same stack
        const uintptr_t next = record[0];

        if ((next <= (uintptr_t)record) || (next >= end) ||
            (end - next < 2 * sizeof(uintptr_t))) {
            break;
        }

        record = (const uintptr_t *)next;
    }

    return count;
}

#else

#define get_backtrace backtrace

#endif

/*----------------------------------------------------------------------------*/

char *ov_arch_compile_backtrace(size_t max_frames) {

    if (0 == max_frames) {
        return strdup("");
    }

    if (max_frames > MAX_BACKTRACE_FRAMES) {
        max_frames = MAX_BACKTRACE_FRAMES;
    }

    void **addresses = calloc(max_frames, sizeof(void *));

    if (0 == addresses) {
        return 0;
    }

    int actual_no_frames = get_backtrace(addresses, (int)max_frames);

    if (0 >= actual_no_frames) {
        free(addresses);
        return strdup("");
    }

    /* May return 0 - backtrace_to_string falls back to "UNKNOWN" */
    char **symbols = backtrace_symbols(addresses, actual_no_frames);

    char *backtrace =
        backtrace_to_string(addresses, symbols, (size_t)actual_no_frames);

    free(symbols);
    free(addresses);

    return backtrace;
}

/*****************************************************************************
                                EVERY ELSE LIBC
 ****************************************************************************/

#else

char *ov_arch_compile_backtrace(size_t max_frames) {

    (void)max_frames;

    return strdup("=== Backtrace not supported ===");
}

#endif
