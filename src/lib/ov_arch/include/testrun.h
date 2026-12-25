/***
        ------------------------------------------------------------------------

        Copyright (c) 2018 German Aerospace Center DLR e.V. (GSOC)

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

        ------------------------------------------------------------------------
*//**

        @file           testrun.h
        @author         Markus Toepfer
        @author         Michael Beer
        @date           2017-11-24

        @brief          Simple serial test execution framework.

        NOTE            This framework uses an alternative to assert based
                        testing, which is compatible with parallel
                        test execution of @see testrun2.h. So this header is
                        replacable with testrun2.h for parallel test setup,
                        without replacing any written testcase.

                        (Assert.h is not included, to force to write testrun2.h
                        compatible tests by default)

        ------------------------------------------------------------------------
*/

#ifndef testrun_h
#define testrun_h

#include <dirent.h>
#include <errno.h>  /* C89/C90 */
#include <stdio.h>  /* C89/C90 */
#include <stdlib.h> /* C89/C90 */
#include <string.h> /* C89/C90 */
#include <time.h>   /* C89/C90 */
#include <unistd.h> /* C89/C90 */

#include <stdbool.h>
#include "ov_arch_compile.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/**
        String error initialization of no error.
*/
#define testrun_errno()                                                        \
    (errno == 0 ? "NONE" : ov_arch_strerror(errno, (char[128]){0}, 128))

/*----------------------------------------------------------------------------*/

/**
        Log a failure. Failure: Inability to perform a function as expected.
*/
#define testrun_log_failure(msg, ...)                                          \
    fprintf(stderr, "\t[FAIL]\t%s line:%d errno:%s message: " msg "\n",        \
            __FUNCTION__, __LINE__, testrun_errno(), ##__VA_ARGS__)

/*----------------------------------------------------------------------------*/

/**
        Log an error. Error: Difference between expected and actual result.
*/
#define testrun_log_error(msg, ...)                                            \
    fprintf(stderr, "\t[ERROR]\t%s line:%d errno:%s message: " msg "\n",       \
            __FUNCTION__, __LINE__, testrun_errno(), ##__VA_ARGS__)

/*----------------------------------------------------------------------------*/

/** Log a passing test case to stdout and return the positive fprintf result. */
#define testrun_log_success(msg, ...)                                          \
    fprintf(stdout, "\t[OK] \t%s " msg "\n", __FUNCTION__, ##__VA_ARGS__)

/*----------------------------------------------------------------------------*/

/**
        What a test returns which was not run (see testrun_log_skipped). It is
        positive: whoever does not know it takes the test as passed. No
        message has such a length, it is not the result of
        testrun_log_success.
*/
#define TESTRUN_SKIPPED 0x534b4950 /* "SKIP" */

/**
        Log that a test cannot be run here (no root, no such device ...), to be
        returned by the test:

            return testrun_log_skipped("needs root");

        The test is no failure, but it is counted as skipped, not as passed
        without a word. If a part of the test was run, log it and return
        testrun_log_success instead.
*/
#define testrun_log_skipped(msg, ...)                                          \
    (fprintf(stdout, "\t[SKIP] \t%s " msg "\n", __FUNCTION__, ##__VA_ARGS__),  \
     TESTRUN_SKIPPED)

/*----------------------------------------------------------------------------*/

/** Log a formatted informational line to stdout. */
#define testrun_log(msg, ...) fprintf(stdout, "\t" msg "\n", ##__VA_ARGS__)

/*----------------------------------------------------------------------------*/

/** Log an informational message tagged with function name and line number. */
#define testrun_log_function_info(msg, ...)                                    \
    fprintf(stdout, "\t[INFO] \t%s line:%d message: " msg "\n", __FUNCTION__,  \
            __LINE__, ##__VA_ARGS__)

/*----------------------------------------------------------------------------*/

/** Log elapsed CPU time between two clock_t timestamps. */
#define testrun_log_clock(start, end)                                          \
    fprintf(stdout, "\tClock ticks function: ( %s ) | %f s | %.0f ms \n",      \
            __func__, ((double)((end) - (start))) / CLOCKS_PER_SEC,            \
            (((double)((end) - (start))) / CLOCKS_PER_SEC) * 1000)

/*----------------------------------------------------------------------------*/

/** Declare and zero-initialize local test cluster bookkeeping variables. */
#define testrun_init()                                                         \
    int result = 0;                                                            \
    int testrun_counter = 0;

/*----------------------------------------------------------------------------*/

/**
        Run a single atomar test. Return the surrounding block on error.
        This function will leave the context block running on error. The
        Mindset is a defused assert. LEAVE THE FUNCTION NOT THE PROGRAM.

        A single statement: Safe within if / else without braces.

        @param test     boolean decision input.
        @returns        the calling function on error with -1
*/
#define testrun_check(test, ...)                                               \
    do {                                                                       \
        if (!(test)) {                                                         \
            testrun_log_error(__VA_ARGS__);                                    \
            return -1;                                                         \
        }                                                                      \
    } while (0)

/*----------------------------------------------------------------------------*/

/**
        Alias to @see testrun_check.
*/
#define testrun(test, ...) testrun_check(test, __VA_ARGS__)

/*----------------------------------------------------------------------------*/

/*--------------- For EXAMPLE code check http://testrun.info -----------------*/
/**
        Run a single test (execute a function pointer. Runs a test function.
        On a positive return value of the function run, a testrun_counter
        is increased. A test which returns 0 or less failed, as with
        OV_TEST_RUN: the next ones are run nevertheless, testrun_run fails.

        A single statement: Safe within if / else without braces.

        @param test     function pointer of the test to run
*/
#define testrun_test(test)                                                     \
    do {                                                                       \
        result = test();                                                       \
        if (result <= 0)                                                       \
            testrun_failed++;                                                  \
        else                                                                   \
            testrun_counter++;                                                 \
        if (TESTRUN_SKIPPED == result)                                         \
            testrun_skipped++;                                                 \
    } while (0)

/** Tests which failed, see testrun_test */
static __attribute__((unused)) int testrun_failed = 0;

/** Tests which were skipped, part of testrun_counter */
static __attribute__((unused)) int testrun_skipped = 0;

/*----------------------------------------------------------------------------*/

/** The state directory of an installation, see testrun_installation */
static __attribute__((unused)) const char *testrun_installation_path =
    "/var/lib/openvocs";

/**
        A test never writes to the state directory of an installation, but
        sets paths of its own: run as root it overwrites the files there, and
        whatever sets no path uses it.

        Checked by testrun_run, RUN_TESTS and OV_TEST_RUN: no test is run if
        there are files a test may overwrite, and a run fails if it left some.

        @returns true if the directory holds something and may be written
*/
static __attribute__((unused)) bool testrun_installation(void) {

    const struct dirent *entry = NULL;

    DIR *dir = (0 == access(testrun_installation_path, W_OK))
                   ? opendir(testrun_installation_path)
                   : NULL;

    while (dir && (entry = readdir(dir)) &&
           ((0 == strcmp(".", entry->d_name)) ||
            (0 == strcmp("..", entry->d_name))))
        ;

    if (entry)
        fprintf(stderr, "\t[ERROR]\t%s holds %s\n", testrun_installation_path,
                entry->d_name);

    const bool used = (NULL != entry);
    if (dir) closedir(dir);

    errno = 0;
    return used;
}

/** Exit if a test may overwrite the files of an installation */
#define testrun_installation_before()                                          \
    do {                                                                       \
        if (testrun_installation()) {                                          \
            testrun_log_failure("NO TEST RUN: files of an installation may "   \
                                "be overwritten. Use another user, or a "      \
                                "mount namespace.");                           \
            exit(EXIT_FAILURE);                                                \
        }                                                                      \
    } while (0)

/** Exit if a test left files where the ones of an installation are */
#define testrun_installation_after()                                           \
    do {                                                                       \
        if (testrun_installation()) {                                          \
            testrun_log_failure("A TEST USED THE PATHS OF AN INSTALLATION");   \
            exit(EXIT_FAILURE);                                                \
        }                                                                      \
    } while (0)

/*----------------------------------------------------------------------------*/

/**
        Runs a function pointer, which SHALL contain the test function pointers
        to run. The function pointer is wrapped in a main procedure, which and
        allows indepentent testruns of the input testcluster over external
        execution.

        A clock will be started, as soon as the main is executed and the the
        time is stopped again, at the end of the execution. The difference
        will be printed and is the runtime of the whole input testcluster.

        A run fails if one of the tests in the testcluster failed.
        A testcluster which ran no test at all (returned 0) fails as well:
        a test file whose tests were all left out by mistake is no success.
        Tests which were skipped (testrun_log_skipped) are told apart in the
        summary, they are no failure: "2/3 tests, 1 skipped" are 2 which
        passed of 3, counted as RUN_TESTS and OV_TEST_RUN do.

        @param testcluster      function pointer to be executed.
*/
#define testrun_run(testcluster)                                               \
    int main(int argc, char *argv[]) {                                         \
        (void)argc;                                                            \
        clock_t start1_t, end1_t;                                              \
        start1_t = clock();                                                    \
        testrun_log("\ntestrun\t%s", argv[0]);                                 \
        testrun_installation_before();                                         \
        int result = testcluster();                                            \
        if (0 < testrun_failed) {                                              \
            testrun_log_failure("%i TESTS FAILED", testrun_failed);            \
            result = -1;                                                       \
        }                                                                      \
        if ((result > 0) && (0 < testrun_skipped))                             \
            testrun_log("ALL TESTS RUN SUCCESSFUL (%i/%i tests, %i skipped)",  \
                        result - testrun_skipped, result, testrun_skipped);    \
        else if (result > 0)                                                   \
            testrun_log("ALL TESTS RUN SUCCESSFUL (%i tests)", result);        \
        if (0 == result)                                                       \
            testrun_log_failure("NO TEST RUN");                                \
        end1_t = clock();                                                      \
        testrun_log_clock(start1_t, end1_t);                                   \
        testrun_log("");                                                       \
        testrun_installation_after();                                          \
        result > 0 ? exit(EXIT_SUCCESS) : exit(EXIT_FAILURE);                  \
    }

/**
 * Define main() that runs each listed test function in sequence, prints a
 * summary with elapsed CPU time, and exits with EXIT_FAILURE if any failed, or
 * if there was none. Skipped tests are counted in the summary.
 */
#define RUN_TESTS(test_name, ...)                                              \
    int main(int argc, char *argv[]) {                                         \
        (void)argc;                                                            \
        (void)(test_name);                                                     \
        size_t tests_run = 0;                                                  \
        size_t tests_failed = 0;                                               \
        size_t tests_skipped = 0;                                              \
        clock_t start_t, end_t;                                                \
        start_t = clock();                                                     \
        testrun_log("............................................");           \
        testrun_log("RUNNING\t%s", argv[0]);                                   \
        testrun_installation_before();                                         \
        int (**tests)(void) = (int (*[])(void)){__VA_ARGS__, 0};               \
        for (; 0 != *tests; ++tests) {                                         \
            const int test_result = (*tests)();                                \
            if (0 >= test_result) {                                            \
                ++tests_failed;                                                \
            } else if (TESTRUN_SKIPPED == test_result) {                       \
                ++tests_skipped;                                               \
            }                                                                  \
            tests_run++;                                                       \
        }                                                                      \
        end_t = clock();                                                       \
        testrun_log("ALL TESTS RUN - %zu/%zu succeeded, %zu skipped",          \
                    tests_run - tests_failed - tests_skipped, tests_run,       \
                    tests_skipped);                                            \
        if (0 == tests_run)                                                    \
            testrun_log_failure("NO TEST RUN");                                \
        testrun_log_clock(start_t, end_t);                                     \
        testrun_installation_after();                                          \
        exit(((0 != tests_failed) || (0 == tests_run)) ? EXIT_FAILURE          \
                                                       : EXIT_SUCCESS);        \
    }

/**     -----------------------------------------------------------------------

        Example:        testrun_base_example.c
        @author         Markus Toepfer
        @date           2017-11-24

        @brief          Example test file using testrun.h

        This example shows the test style for testing with testrun.h and is
        build around the testrun_test() macro, which increases a counter which
        MUST be initialized in a testcluster function.

        //---------------------------------------------------------------------

        @code
        #include "../tools/testrun.h"

        int example_function() {
                return 1;
        }

        //---------------------------------------------------------------------

        int test_function1() {

                // use of testrun_check() for evaluation
                testrun_check(1 == 1);
                testrun_check(1 == 1, "some additional information");

                // use of testrun() for evaluation
                testrun(1 == 1);
                testrun(1 == 1, "some additional information");

                // use of manual evaluation and logging
                if (1 != example_function()){
                        testrun_log_error("some additional information.");
                        return -1;
                }

                // will not be reached in case of error
                return testrun_log_success();
        }

        //---------------------------------------------------------------------

        int test_function2() {

                testrun_check(1 == 1);
                return testrun_log_success();
        }

        //---------------------------------------------------------------------

        int test_function3() {

                testrun_check(1 == 1);
                return testrun_log_success();
        }

        //---------------------------------------------------------------------

        int testcase_cluster() {

                testrun_init();

                testrun_test(test_function1);
                testrun_test(test_function2);
                testrun_test(test_function3);

                return testrun_counter;

        }

        testrun_run(testcase_cluster);
        @endcode

*/


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* testrun_h */
