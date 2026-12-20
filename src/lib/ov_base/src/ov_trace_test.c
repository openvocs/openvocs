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
        @file           ov_trace_test.c

        @date           2026-12-10

        Unit tests of ov_trace.c and the macros of ov_trace.h

        The order of the tests matters: tracing cannot be switched off again
        by means of the interface, hence everything which requires tracing
        to be inactive comes first.

        ------------------------------------------------------------------------
*/

#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "ov_trace.c"
#include <ov_test/ov_test.h>

/* ov_test.h forbids `assert`, the macros of ov_trace.h are built upon it:
 * give them the real one back, as ov_trace.h itself does. */
#undef assert
#include <assert.h>

/*----------------------------------------------------------------------------*/

static FILE *g_capture = 0;
static int g_saved_stderr = -1;

/**
 * Whatever is written to stderr from now on ends up in a temporary file
 */
static bool capture_stderr(void) {

    g_capture = tmpfile();

    if (0 == g_capture) {
        return false;
    }

    fflush(stderr);
    g_saved_stderr = dup(STDERR_FILENO);

    if ((0 > g_saved_stderr) ||
        (0 > dup2(fileno(g_capture), STDERR_FILENO))) {

        if (-1 < g_saved_stderr) {
            close(g_saved_stderr);
            g_saved_stderr = -1;
        }

        fclose(g_capture);
        g_capture = 0;
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/**
 * Restores stderr.
 * @return true if stderr was captured and what was written fit into `target`
 */
static bool release_stderr(char *target, size_t capacity) {

    if ((0 == g_capture) || (0 == target) || (0 == capacity)) {
        return false;
    }

    fflush(stderr);

    bool restored = (-1 < dup2(g_saved_stderr, STDERR_FILENO));
    close(g_saved_stderr);
    g_saved_stderr = -1;

    rewind(g_capture);
    size_t got = fread(target, 1, capacity - 1, g_capture);
    target[got] = 0;

    bool complete = (0 != feof(g_capture)) && (0 == ferror(g_capture));

    fclose(g_capture);
    g_capture = 0;

    return restored && complete;
}

/*----------------------------------------------------------------------------*/

static int traced_function(int *line_in, int *line_out) {

    // clang-format off
    *line_in = __LINE__; OV_TRACE_IN;
    // clang-format on

    int result = 42;

    // clang-format off
    *line_out = __LINE__; OV_TRACE_OUT;
    // clang-format on

    (void)trace_time__;

    return result;
}

/*----------------------------------------------------------------------------*/

static int test_inactive(void) {

    char out[1024] = {0};

    // Tracing is off unless switched on

    testrun(!ov_trace_active);

    testrun(OV_TRACE_LIMIT_SECS > 0);

    int line_in = 0;
    int line_out = 0;

    testrun(capture_stderr());

    int result = traced_function(&line_in, &line_out);

    // Not even something which took far too long is reported
    OV_TRACE_TIMEOUT(0, 10 * OV_TRACE_LIMIT_SECS, "inactive");

    testrun(release_stderr(out, sizeof(out)));

    // the traced code itself is not affected
    testrun(42 == result);
    testrun(0 < line_in);
    testrun(line_in < line_out);

    testrun(0 == out[0]);
    testrun(!ov_trace_active);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_trace_activate(void) {

    testrun(!ov_trace_active);

    ov_trace_activate();
    testrun(ov_trace_active);

    // Activating twice changes nothing

    ov_trace_activate();
    testrun(ov_trace_active);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_OV_TRACE_IN_OUT(void) {

    char out[1024] = {0};
    char expected[1024] = {0};

    testrun(ov_trace_active);

    int line_in = 0;
    int line_out = 0;

    testrun(capture_stderr());
    int result = traced_function(&line_in, &line_out);
    testrun(release_stderr(out, sizeof(out)));

    testrun(42 == result);

    // One line when the function is entered: its name and the line

    snprintf(expected, sizeof(expected), "TRACE IN traced_function: %i\n",
             line_in);

    testrun(out == strstr(out, expected));

    // One line when the function is left: name, line and the seconds it took

    char const *out_line = out + strlen(expected);

    snprintf(expected, sizeof(expected),
             "TRACE OUT traced_function: %i    secs passed: ", line_out);

    testrun(out_line == strstr(out_line, expected));

    int secs = -1;
    char terminator = 0;
    testrun(2 == sscanf(out_line + strlen(expected), "%i%c", &secs,
                        &terminator));

    testrun(0 <= secs);
    testrun('\n' == terminator);

    // Nothing else - in particular the function did not take too long
    testrun(OV_TRACE_LIMIT_SECS >= secs);
    testrun(0 == strstr(out, "took too long"));

    size_t newlines = 0;
    for (char const *c = out; 0 != *c; ++c) {
        if ('\n' == *c) {
            ++newlines;
        }
    }

    testrun(2 == newlines);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_OV_TRACE_TIMEOUT(void) {

    char out[1024] = {0};

    testrun(ov_trace_active);

    // Took no time at all

    testrun(capture_stderr());
    OV_TRACE_TIMEOUT(100, 100, "entity");
    testrun(release_stderr(out, sizeof(out)));

    testrun(0 == strcmp("TRACE: entity took 0 secs\n", out));

    // Took some time

    int start = 1000;
    int now = 1017;

    testrun(capture_stderr());
    OV_TRACE_TIMEOUT(start, now, "something else");
    testrun(release_stderr(out, sizeof(out)));

    testrun(0 == strcmp("TRACE: something else took 17 secs\n", out));

    // Exactly the limit is still fine
    // (one second more aborts the process, which we do not try)

    now = start + OV_TRACE_LIMIT_SECS;

    testrun(capture_stderr());
    OV_TRACE_TIMEOUT(start, now, "slow");
    testrun(release_stderr(out, sizeof(out)));

    char expected[1024] = {0};
    snprintf(expected, sizeof(expected), "TRACE: slow took %i secs\n",
             OV_TRACE_LIMIT_SECS);

    testrun(0 == strcmp(expected, out));
    testrun(0 == strstr(out, "TOOK TOO LONG"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_trace", test_inactive, test_ov_trace_activate,
            test_OV_TRACE_IN_OUT, test_OV_TRACE_TIMEOUT);

/*----------------------------------------------------------------------------*/
