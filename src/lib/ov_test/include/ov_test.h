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

        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

        Slight enhancements over testrun.h

        Fully compatible with testrun.h

        ------------------------------------------------------------------------
*/
#ifndef OV_TEST_H
#define OV_TEST_H
/*----------------------------------------------------------------------------*/

#include "testrun.h"

#include <ov_arch/ov_arch_compile.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/**
 * Path of `rel_resource_path` relative to the directory of the test binary
 * (or that directory itself if `rel_resource_path` is 0).
 * @return allocated string, 0 if the directory is unknown (the test was not
 * run by OV_TEST_RUN / OV_TEST_EXECUTE_TESTS) or the path is too long.
 */
char *ov_test_get_resource_path(char const *rel_resource_path);

/*----------------------------------------------------------------------------*/

/**
 * Set an exit hook to be called at the very end of the test process
 */
void ov_test_set_exit_hook(void (*hook)(void));

/*----------------------------------------------------------------------------*/

#define TEST_ASSERT(x) TEST_ASSERT_INTERNAL(x)

/*----------------------------------------------------------------------------*/

/**
 * Declare a test as (temporarily) disabled.
 *
 * A disabled test breaks a build with -Werror, as the build of openvocs:
 * that is on purpose, a disabled test is not to be committed. The body
 * written after the macro becomes the static function test_func##_disabled,
 * which nothing calls: -Wunused-function (in -Wall) reports it with gcc and
 * clang, whether the test is still listed in OV_TEST_RUN or not.
 *
 * test_func itself only logs, and is counted as skipped. It carries
 * OV_ARCH_COMPILE_ATTRIBUTE_WARNING in addition: clang (diagnose_if,
 * -Wuser-defined-warnings) reports each use of it, also its address in
 * OV_TEST_RUN (checked with Apple clang 21); gcc (warning attribute)
 * reports calls only, not the address. test_func is not static and has no
 * prototype: -Wmissing-prototypes reports it as well, where it is on.
 *
 * Use like
 *
 * ov_test_disabled(test_my_fancy_func) {
 *
 *     ...
 *
 *     return testrun_log_success();
 *
 * }
 */

#define ov_test_disabled(test_func)                                            \
    OV_ARCH_COMPILE_ATTRIBUTE_WARNING("Test " #test_func " disabled")          \
    int test_func(void) {                                                      \
        return testrun_log_skipped("disabled");                                \
    }                                                                          \
    static int test_func##_disabled(void)

/*----------------------------------------------------------------------------*/

/**
 * The seed OV_TEST_RUN gives to srandom(3): the time, or the number in the
 * environment variable OV_TEST_SEED if there is one. It is printed to
 * stderr, a test which fails with some random numbers only can be run with
 * the same ones again.
 */
unsigned ov_test_random_seed(void);

/**
 * Runs all the tests given in turn and exits: successfully if all of them
 * returned a positive value, with failure if one or more returned 0 or less,
 * or if there was no test at all. A test which returns
 * testrun_log_skipped("why") is no failure, the summary counts it as skipped.
 * A failed test does not stop the run, the number of failed tests is
 * printed to stderr. The exit hook is called in either case.
 */
#define OV_TEST_RUN(test_name, ...)                                            \
    int main(int argc, char *argv[]) {                                         \
        (void)argc;                                                            \
        srandom(ov_test_random_seed());                                        \
        exit(ov_test_run_tests(test_name, argv[0],                             \
                               (int (*[])(void)){__VA_ARGS__, 0}));            \
    }

/**
 * Alternative to OV_RUN_TESTS for global initialization / tear down.
 *
 * Use like
 *
 * int main(int argc, char ** argv) {
 *
 *     ov_test_set_exit_hook(ov_registered_cache_free_all);
 *
 *     OV_TEST_EXECUTE_TESTS("ov_rtp_frame",
 *                           test_ov_rtp_frame_enable_caching,
 *                           test_ov_rtp_frame_encode,
 *                           test_ov_rtp_frame_decode,
 *                           test_ov_rtp_frame_dump,
 *                           test_rtp_frame_create,
 *                           test_impl_rtp_frame_free,
 *                           test_impl_rtp_frame_copy);
 * }
 *
 * Requires `argc` and `argv` in scope. Exits as OV_TEST_RUN.
 */
#define OV_TEST_EXECUTE_TESTS(test_name, ...)                                  \
    do {                                                                       \
        (void)argc;                                                            \
        exit(ov_test_run_tests(test_name, argv[0],                             \
                               (int (*[])(void)){__VA_ARGS__, 0}));            \
    } while (0)

/*****************************************************************************
                            FOR INTERNAL USAGE ONLY
 ****************************************************************************/

/**
 * Runs all of the 0 terminated list of `tests`.
 * @return EXIT_SUCCESS if all passed or were skipped, else EXIT_FAILURE, also
 * without any test
 */
int ov_test_run_tests(char const *test_name, char const *binary_path,
                      int (**tests)(void));

void ov_test_set_test_directory(char const *binary_path);
void ov_test_clear_test_directory(void);
void (*ov_test_get_exit_hook(void))(void);

/**
 * Signals which terminate a process (SIGINT, SIGTERM, SIGHUP, SIGQUIT,
 * SIGALRM, SIGUSR1/2, SIGABRT) make the test exit with failure and a
 * message. SIGPIPE is ignored: Writes to closed sockets fail with EPIPE.
 * Job control, window changes and faults (left to the sanitizers) keep
 * their default handling.
 */
void ov_test_exit_on_signal(void);

/**
 * Ignores the signals ov_test_exit_on_signal handles.
 */
void ov_test_ignore_signals(void);

/*----------------------------------------------------------------------------*/

#undef assert
#define assert(x) _Static_assert(0, "Trying to use 'assert'")

#define TEST_ASSERT_TO_STR_HELPER_INTERNAL(x) #x
#define TEST_ASSERT_TO_STR_INTERNAL(x) TEST_ASSERT_TO_STR_HELPER_INTERNAL(x)

// Always active in tests, even in release (-O2) builds without -DDEBUG
#define TEST_ASSERT_INTERNAL(x)                                                \
    do {                                                                       \
        bool cond = (x);                                                       \
        if (!cond) {                                                           \
            fprintf(stderr, "assertion failed: %s:%i (%s): %s\n", __FILE__,    \
                    __LINE__, __FUNCTION__, TEST_ASSERT_TO_STR_INTERNAL(x));   \
            abort();                                                           \
        }                                                                      \
    } while (0)


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
