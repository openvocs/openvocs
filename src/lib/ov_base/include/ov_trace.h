/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_trace.h
        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)

        ------------------------------------------------------------------------
*/
#ifndef OV_TRACE_H
#define OV_TRACE_H

/*----------------------------------------------------------------------------*/

#include <stdbool.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Compile-time flag enabling function execution tracing macros. */
#define OV_TRACE_ACTIVE true

#ifdef OV_TRACE_ACTIVE

/** Maximum allowed duration in seconds before trace macros trigger an assertion. */
#define OV_TRACE_LIMIT_SECS 90

/** Runtime toggle enabling or disabling trace output. */
extern bool ov_trace_active;

#undef assert
#include <assert.h>

/** Record function entry time and log entry if tracing is active. */
#define OV_TRACE_IN                                                            \
    int trace_time__ = time(0);                                                \
    if (ov_trace_active) {                                                     \
        fprintf(stderr, "TRACE IN %s: %i\n", __FUNCTION__, __LINE__);          \
    }

/** Log function exit elapsed time and assert it did not exceed OV_TRACE_LIMIT_SECS. */
#define OV_TRACE_OUT                                                           \
    if (ov_trace_active) {                                                     \
        trace_time__ = time(0) - trace_time__;                                 \
        fprintf(stderr, "TRACE OUT %s: %i    secs passed: %i\n", __FUNCTION__, \
                __LINE__, trace_time__);                                       \
        if (trace_time__ > OV_TRACE_LIMIT_SECS) {                              \
            fprintf(stderr,                                                    \
                    "TRACE OUT: Function %s took too long: %i seconds\n",      \
                    __FUNCTION__, trace_time__);                               \
            assert(false);                                                     \
        }                                                                      \
    }

/** Log elapsed seconds between start and now for entity and assert within OV_TRACE_LIMIT_SECS. */
#define OV_TRACE_TIMEOUT(start, now, entity)                                   \
    if (ov_trace_active) {                                                     \
        fprintf(stderr, "TRACE: %s took %i secs\n", entity, now - start);      \
        if ((now - start) > OV_TRACE_LIMIT_SECS) {                             \
            fprintf(stderr, "\n");                                             \
            fprintf(stderr, "TRACE: ---- %s TOOK TOO LONG: %i seconds ----\n", \
                    entity, now - start);                                      \
            fprintf(stderr, "\n");                                             \
            assert(false);                                                     \
        }                                                                      \
    }

#endif // OV_TRACE_ACTIVE

/*----------------------------------------------------------------------------*/

/** Enable runtime function tracing. */
void ov_trace_activate(void);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
