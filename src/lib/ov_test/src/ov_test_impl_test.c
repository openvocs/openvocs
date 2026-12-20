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
*/
#include "ov_test_impl.c"

#include <fcntl.h>
#include <limits.h>
#include <sys/wait.h>

/*----------------------------------------------------------------------------*/

/* The tests below run tests which fail on purpose: Their output is not the
 * one of this test */

static int g_saved_out = -1;
static int g_saved_err = -1;

static void silence(void) {

    fflush(0);
    g_saved_out = dup(STDOUT_FILENO);
    g_saved_err = dup(STDERR_FILENO);

    int null = open("/dev/null", O_WRONLY);
    dup2(null, STDOUT_FILENO);
    dup2(null, STDERR_FILENO);
    close(null);
}

static void unsilence(void) {

    fflush(0);
    dup2(g_saved_out, STDOUT_FILENO);
    dup2(g_saved_err, STDERR_FILENO);
    close(g_saved_out);
    close(g_saved_err);
}

/*----------------------------------------------------------------------------*/

static int test_directory_of_binary(void) {

    // Without a slash, dirname gives a static "." - which must not be freed
    ov_test_set_test_directory("binary.run");
    char *path = ov_test_get_resource_path(0);
    testrun(0 != path);
    testrun(0 == strcmp(".", path));
    free(path);

    path = ov_test_get_resource_path("resources/x.json");
    testrun(0 == strcmp("./resources/x.json", path));
    free(path);

    // Set again: The former one is freed
    ov_test_set_test_directory("/build/test/lib/binary.run");
    path = ov_test_get_resource_path(0);
    testrun(0 == strcmp("/build/test/lib", path));
    free(path);

    ov_test_set_test_directory("/binary.run");
    path = ov_test_get_resource_path("a");
    testrun(0 == strcmp("//a", path));
    free(path);

    // Long paths up to PATH_MAX
    char rel[300] = {0};
    memset(rel, 'a', sizeof(rel) - 1);
    path = ov_test_get_resource_path(rel);
    testrun(0 != path);
    testrun(301 == strlen(path));
    free(path);

    char *too_long = calloc(1, PATH_MAX + 1);
    memset(too_long, 'b', PATH_MAX);
    testrun(0 == ov_test_get_resource_path(too_long));
    free(too_long);

    // Without a directory
    ov_test_clear_test_directory();
    ov_test_clear_test_directory();
    testrun(0 == ov_test_get_resource_path(0));
    testrun(0 == ov_test_get_resource_path("a"));

    ov_test_set_test_directory(0);
    testrun(0 == ov_test_get_resource_path(0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static unsigned seed_with(char const *value) {

    if (0 != value) {
        setenv("OV_TEST_SEED", value, 1);
    } else {
        unsetenv("OV_TEST_SEED");
    }

    return ov_test_random_seed();
}

/*----------------------------------------------------------------------------*/

static int test_random_seed(void) {

    /* OV_TEST_RUN seeded random(3) with the time without telling it. The
     * seed is printed, and the one of a failed run can be given again. */

    char *before = 0;
    char const *env = getenv("OV_TEST_SEED");
    if (0 != env) {
        before = strdup(env);
    }

    // what is printed is read from a pipe
    int fds[2] = {-1, -1};
    testrun(0 == pipe(fds));

    fflush(stderr);
    int saved_err = dup(STDERR_FILENO);
    dup2(fds[1], STDERR_FILENO);
    close(fds[1]);

    unsigned given = seed_with("12345");
    unsigned zero = seed_with("0");

    // no number: the time
    unsigned now = (unsigned)time(0);
    unsigned no_number = seed_with("12x");
    unsigned empty = seed_with("");
    unsigned too_big = seed_with("99999999999999999999999");
    unsigned none = seed_with(0);

    /* strtoul skips white space and takes a sign: " 7" and "+7" were the
     * seed 7, "-0" the seed 0. A seed starts with a digit. */
    unsigned space = seed_with(" 7");
    unsigned tab = seed_with("\t7");
    unsigned plus = seed_with("+7");
    unsigned minus = seed_with("-7");
    unsigned minus_zero = seed_with("-0");
    unsigned zeros = seed_with("007");
    unsigned biggest = seed_with("4294967295");

    fflush(stderr);
    dup2(saved_err, STDERR_FILENO);
    close(saved_err);

    char buffer[1000] = {0};
    ssize_t bytes = read(fds[0], buffer, sizeof(buffer) - 1);
    close(fds[0]);

    seed_with(before);
    free(before);

    testrun(12345 == given);
    testrun(0 == zero);
    testrun(now <= no_number);
    testrun(no_number <= empty);
    testrun(empty <= too_big);
    testrun(too_big <= none);
    testrun(none - now < 60);

    testrun(now <= space);
    testrun(now <= tab);
    testrun(now <= plus);
    testrun(now <= minus);
    testrun(minus - now < 60);
    testrun(now <= minus_zero);
    testrun(7 == zeros);
    testrun(UINT_MAX == biggest);

    testrun(0 < bytes);
    testrun(0 != strstr(buffer, "12345"));

    char number[32] = {0};
    snprintf(number, sizeof(number), " %u ", none);
    testrun(0 != strstr(buffer, number));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t g_runs = 0;
static size_t g_exit_hook_calls = 0;

static int test_passes(void) {
    ++g_runs;
    return 1;
}

static int test_returns_zero(void) {
    ++g_runs;
    return 0;
}

static int test_fails(void) {
    ++g_runs;
    return -1;
}

static void exit_hook(void) { ++g_exit_hook_calls; }

/*----------------------------------------------------------------------------*/

/* Runs tests which fail on purpose - with the output silenced */
static int run_tests_checks(void) {

    ov_test_set_exit_hook(exit_hook);

    g_runs = 0;
    g_exit_hook_calls = 0;

    testrun(EXIT_SUCCESS ==
            ov_test_run_tests("x", "./x",
                              (int (*[])(void)){test_passes, test_passes, 0}));
    testrun(2 == g_runs);
    testrun(1 == g_exit_hook_calls);

    // 0 counts as failure, the tests after a failure run as well
    g_runs = 0;
    testrun(EXIT_FAILURE ==
            ov_test_run_tests("x", "./x",
                              (int (*[])(void)){test_passes, test_returns_zero,
                                                test_passes, 0}));
    testrun(3 == g_runs);

    // The exit hook is called for failures as well
    testrun(2 == g_exit_hook_calls);

    // A failure first: still a failure, whatever follows
    g_runs = 0;
    testrun(EXIT_FAILURE ==
            ov_test_run_tests("x", "./x",
                              (int (*[])(void)){test_fails, test_passes, 0}));
    testrun(2 == g_runs);
    testrun(3 == g_exit_hook_calls);

    g_runs = 0;
    testrun(EXIT_FAILURE ==
            ov_test_run_tests("x", "./x",
                              (int (*[])(void)){test_fails, test_returns_zero,
                                                test_passes, test_fails, 0}));
    testrun(4 == g_runs);
    testrun(4 == g_exit_hook_calls);

    testrun(EXIT_SUCCESS ==
            ov_test_run_tests("x", "./x", (int (*[])(void)){0}));
    testrun(EXIT_SUCCESS == ov_test_run_tests("x", "./x", 0));

    ov_test_set_exit_hook(0);

    // The directory is set by the run - and cleared after it
    testrun(0 == ov_test_get_resource_path(0));

    return 1;
}

static int test_run_tests(void) {

    silence();
    int result = run_tests_checks();
    unsilence();

    ov_test_set_exit_hook(0);
    testrun(0 < result);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int checks_in_if_else(bool first, bool second) {

    // Without braces: The else belongs to the outer if
    if (first)
        testrun(second);
    else
        return 2;

    return 1;
}

static int cluster(int (*test)(void), int *counter) {

    testrun_init();

    // Without braces: Only run if there is a test
    if (0 != test)
        testrun_test(test);

    *counter = testrun_counter;
    return testrun_counter;
}

static int testrun_macros_checks(void) {

    testrun(1 == checks_in_if_else(true, true));
    testrun(-1 == checks_in_if_else(true, false));
    testrun(2 == checks_in_if_else(false, false));

    int counter = -1;

    testrun(0 == cluster(0, &counter));
    testrun(0 == counter);

    testrun(1 == cluster(test_passes, &counter));
    testrun(1 == counter);

    testrun(0 == testrun_failed);

    // A test returning 0 failed, as with OV_TEST_RUN
    testrun(0 == cluster(test_returns_zero, &counter));
    testrun(0 == counter);
    testrun(1 == testrun_failed);

    testrun(0 == cluster(test_fails, &counter));
    testrun(2 == testrun_failed);

    // the next ones are run
    testrun(1 == cluster(test_passes, &counter));
    testrun(2 == testrun_failed);

    return 1;
}

static int test_testrun_macros(void) {

    silence();
    int result = testrun_macros_checks();
    unsilence();

    testrun(0 < result);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/**
 * Runs `action` in a child with the signal handling of the tests.
 * @return the wait status of the child
 */
static int in_child(void (*action)(void)) {

    fflush(0);

    pid_t pid = fork();

    if (0 == pid) {
        ov_test_exit_on_signal();
        action();
        _exit(42);
    }

    int status = 0;
    waitpid(pid, &status, 0);
    return status;
}

static void raise_harmless(void) {

    // Default: Ignored or job control - none of them ends the test
    raise(SIGWINCH);
    raise(SIGURG);
    raise(SIGCHLD);
    raise(SIGCONT);
}

static void write_to_closed_pipe(void) {

    int fds[2] = {-1, -1};

    if (0 != pipe(fds)) {
        _exit(1);
    }

    close(fds[0]);

    errno = 0;

    // No SIGPIPE - EPIPE instead
    if ((-1 != write(fds[1], "x", 1)) || (EPIPE != errno)) {
        _exit(2);
    }
}

static void raise_term(void) { raise(SIGTERM); }

static void raise_abort(void) { abort(); }

static int test_signals(void) {

    int status = in_child(raise_harmless);
    testrun(WIFEXITED(status) && (42 == WEXITSTATUS(status)));

    status = in_child(write_to_closed_pipe);
    testrun(WIFEXITED(status) && (42 == WEXITSTATUS(status)));

    // Terminating signals fail the test
    status = in_child(raise_term);
    testrun(WIFEXITED(status) && (EXIT_FAILURE == WEXITSTATUS(status)));

    status = in_child(raise_abort);
    testrun(WIFEXITED(status) && (EXIT_FAILURE == WEXITSTATUS(status)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_test_impl", test_directory_of_binary, test_random_seed,
            test_run_tests, test_testrun_macros, test_signals);
