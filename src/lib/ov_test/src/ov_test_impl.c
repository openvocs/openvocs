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

#include "../include/ov_test.h"

#include <libgen.h>
#include <limits.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static char *test_directory = 0;

static void (*s_exit_hook)(void) = 0;

/*----------------------------------------------------------------------------*/

void ov_test_set_test_directory(char const *binary_path) {

    ov_test_clear_test_directory();

    if (0 == binary_path) {
        return;
    }

    /* dirname might return a static string ("." if there is no slash) or
     * a pointer into its argument - the result is copied */
    char *copy = strdup(binary_path);

    if (0 != copy) {
        test_directory = strdup(dirname(copy));
        free(copy);
    }
}

/*----------------------------------------------------------------------------*/

void ov_test_clear_test_directory(void) {

    free(test_directory);
    test_directory = 0;
}

/*----------------------------------------------------------------------------*/

void ov_test_set_exit_hook(void (*hook)(void)) { s_exit_hook = hook; }

/*----------------------------------------------------------------------------*/

void (*ov_test_get_exit_hook(void))(void) { return s_exit_hook; }

/*----------------------------------------------------------------------------*/

char *ov_test_get_resource_path(char const *rel_resource_path) {

    if (0 == test_directory) {
        return 0;
    }

    if (0 == rel_resource_path) {
        return strdup(test_directory);
    }

    char path[PATH_MAX] = {0};

    int printed = snprintf(path, sizeof(path), "%s/%s", test_directory,
                           rel_resource_path);

    if ((0 > printed) || (sizeof(path) <= (size_t)printed)) {
        return 0;
    }

    return strdup(path);
}

/*----------------------------------------------------------------------------*/

unsigned ov_test_random_seed(void) {

    /* The seed was the time and not told to anybody: a test which failed
     * with some random numbers only could not be run with them again. */

    unsigned seed = (unsigned)time(0);

    char const *given = getenv("OV_TEST_SEED");

    /* It starts with a digit: strtoul skips white space and takes a sign,
     * " 7" was the seed 7 and "-0" the seed 0. */
    if ((0 != given) && ('0' <= given[0]) && ('9' >= given[0])) {

        char *end = 0;
        errno = 0;
        unsigned long number = strtoul(given, &end, 10);

        // a number and nothing else, or it is not used
        if ((0 == errno) && (end != given) && (0 == *end) &&
            (number <= UINT_MAX)) {
            seed = (unsigned)number;
        }
    }

    fprintf(stderr, "Random seed: %u (set OV_TEST_SEED to repeat)\n", seed);

    return seed;
}

/*----------------------------------------------------------------------------*/

int ov_test_run_tests(char const *test_name, char const *binary_path,
                      int (**tests)(void)) {

    ov_test_exit_on_signal();
    ov_test_set_test_directory(binary_path);

    size_t tests_run = 0;
    size_t tests_failed = 0;
    size_t tests_skipped = 0;

    clock_t start_t = clock();

    testrun_log("............................................");
    testrun_log("RUNNING\t%s (%s)", binary_path, test_name);
    testrun_installation_before();

    /* All of them, a failure does not hide the ones after it */
    for (; (0 != tests) && (0 != *tests); ++tests) {

        tests_run++;

        const int result = (*tests)();

        if (0 >= result) {
            ++tests_failed;
            fprintf(stderr, "TEST %zu FAILED\n", tests_run);
        } else if (TESTRUN_SKIPPED == result) {
            ++tests_skipped;
        }
    }

    clock_t end_t = clock();

    fprintf(stderr,
            "ALL TESTS RUN - %zu/%zu succeeded, %zu failed, %zu skipped\n",
            tests_run - tests_failed - tests_skipped, tests_run, tests_failed,
            tests_skipped);

    // all left out by mistake: no success, as with testrun_run
    if (0 == tests_run) {
        testrun_log_failure("NO TEST RUN");
    }

    testrun_log_clock(start_t, end_t);

    void (*exit_hook)(void) = ov_test_get_exit_hook();

    if (0 != exit_hook) {
        exit_hook();
    }

    ov_test_clear_test_directory();
    testrun_installation_after();

    return ((0 == tests_failed) && (0 < tests_run)) ? EXIT_SUCCESS
                                                    : EXIT_FAILURE;
}

/*----------------------------------------------------------------------------*/

/* Signals which terminate a process by default - and are not faults, which
 * the sanitizers report */
static int const TERMINATING_SIGNALS[] = {SIGHUP,  SIGINT,  SIGQUIT, SIGTERM,
                                          SIGALRM, SIGUSR1, SIGUSR2, SIGABRT};

/*----------------------------------------------------------------------------*/

static void write_number(int fd, int number) {

    char digits[16] = {0};
    size_t pos = sizeof(digits);
    bool negative = (number < 0);
    unsigned int mag =
        negative ? (0u - (unsigned int)number) : (unsigned int)number;

    do {
        digits[--pos] = (char)('0' + (mag % 10u));
        mag /= 10u;
    } while ((0u < mag) && (0 < pos));

    if (negative && (0 < pos)) {
        digits[--pos] = '-';
    }

    ssize_t ignored = write(fd, digits + pos, sizeof(digits) - pos);
    (void)ignored;
}

/*----------------------------------------------------------------------------*/

static void exit_sighandler(int sig) {

    /* Async signal safe only: write(2) and _exit(2) */

    static char const prefix[] = "Signal ";
    static char const suffix[] = " received\n";

    ssize_t ignored = write(STDERR_FILENO, prefix, sizeof(prefix) - 1);
    write_number(STDERR_FILENO, sig);
    ignored = write(STDERR_FILENO, suffix, sizeof(suffix) - 1);
    (void)ignored;

    _exit(EXIT_FAILURE);
}

/*----------------------------------------------------------------------------*/

static void set_signal_handling(void (*handler)(int)) {

    struct sigaction action = {.sa_handler = handler};
    sigemptyset(&action.sa_mask);

    for (size_t i = 0;
         i < sizeof(TERMINATING_SIGNALS) / sizeof(TERMINATING_SIGNALS[0]);
         ++i) {
        if ((SIGABRT == TERMINATING_SIGNALS[i]) && (SIG_IGN == handler)) {
            continue;
        }
        sigaction(TERMINATING_SIGNALS[i], &action, 0);
    }

    struct sigaction ignore = {.sa_handler = SIG_IGN};
    sigemptyset(&ignore.sa_mask);
    sigaction(SIGPIPE, &ignore, 0);
}

/*----------------------------------------------------------------------------*/

void ov_test_exit_on_signal(void) { set_signal_handling(exit_sighandler); }

/*----------------------------------------------------------------------------*/

void ov_test_ignore_signals(void) { set_signal_handling(SIG_IGN); }

/*----------------------------------------------------------------------------*/
