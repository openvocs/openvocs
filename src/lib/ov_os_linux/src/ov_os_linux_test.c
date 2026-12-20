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
        @file           ov_os_linux_test.c

        @date           2026-12-10

        Unit tests of ov_os_linux.c

        The hooks for a child process (closing file descriptors, ending with
        the parent) are called within processes forked for that purpose:
        they tell by their exit code which check failed, 0 if none did.

        ------------------------------------------------------------------------
*/

#if defined __linux__

// first: defines _GNU_SOURCE
#include "ov_os_linux.c"
#include <ov_test/testrun.h>

#include <errno.h>
#include <poll.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>

/*----------------------------------------------------------------------------*/

/* File descriptors far beyond what the test process has in use */
#define FD_BASE 100
#define FD_FAR (FD_BASE + 20)

/* Leave the (forked) process with `code` if `cond` does not hold */
#define CHILD_CHECK(code, cond)                                                \
    do {                                                                       \
        if (!(cond)) {                                                         \
            _exit(code);                                                       \
        }                                                                      \
    } while (0)

/*----------------------------------------------------------------------------*/

static bool is_open(int fd) { return -1 != fcntl(fd, F_GETFD); }

/*----------------------------------------------------------------------------*/

static bool is_cloexec(int fd) {

    int flags = fcntl(fd, F_GETFD);

    return (-1 != flags) && (0 != (FD_CLOEXEC & flags));
}

/*----------------------------------------------------------------------------*/

/**
 * @return exit code of the process `pid`, -1 if it did not exit by itself
 */
static int exit_code_of(pid_t pid) {

    int status = 0;
    pid_t got = -1;

    while ((-1 == (got = waitpid(pid, &status, 0))) && (EINTR == errno)) {
    }

    if ((got != pid) || (!WIFEXITED(status))) {
        return -1;
    }

    return WEXITSTATUS(status);
}

/*----------------------------------------------------------------------------*/

/**
 * Whether the kernel we run on (not only the headers we were compiled with)
 * provides close_range(2): then ov_os_linux_child_close_fds closes
 * everything from `first` on if there is nothing to keep, otherwise it
 * stops at `max_fd`.
 */
static bool close_range_works(void) {

#ifdef SYS_close_range
    // closes nothing: there is no such file descriptor
    return 0 == syscall(SYS_close_range, ~0U, ~0U, 0U);
#else
    return false;
#endif
}

/*----------------------------------------------------------------------------*/

/**
 * Opens the file descriptors FD_BASE - 1, FD_BASE, FD_BASE + 1, FD_BASE + 2
 * and FD_FAR.
 */
static bool open_test_fds(void) {

    int source = open("/dev/null", O_RDWR);

    if (0 > source) {
        return false;
    }

    const int targets[] = {FD_BASE - 1, FD_BASE, FD_BASE + 1, FD_BASE + 2,
                           FD_FAR};

    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); ++i) {

        if (targets[i] != dup2(source, targets[i])) {
            return false;
        }
    }

    if (source < FD_BASE - 1) {
        close(source);
    }

    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_os_linux_pipe_cloexec(void) {

    testrun(!ov_os_linux_pipe_cloexec(0));

    int fds[2] = {-1, -1};

    testrun(ov_os_linux_pipe_cloexec(fds));

    testrun(0 <= fds[0]);
    testrun(0 <= fds[1]);
    testrun(fds[0] != fds[1]);

    // Both ends are closed on exec

    testrun(is_cloexec(fds[0]));
    testrun(is_cloexec(fds[1]));

    // ... and nothing else was changed: the pipe blocks

    testrun(0 == (O_NONBLOCK & fcntl(fds[0], F_GETFL)));
    testrun(0 == (O_NONBLOCK & fcntl(fds[1], F_GETFL)));

    // A working pipe: [1] is written to, [0] is read from

    char buf[5] = {0};

    testrun(4 == write(fds[1], "ping", 4));
    testrun(4 == read(fds[0], buf, 4));
    testrun(0 == strcmp("ping", buf));

    testrun(-1 == write(fds[0], "x", 1));
    testrun(-1 == read(fds[1], buf, 1));

    // A second pipe is another pipe

    int other[2] = {-1, -1};

    testrun(ov_os_linux_pipe_cloexec(other));

    testrun(0 <= other[0]);
    testrun(0 <= other[1]);
    testrun(other[0] != other[1]);
    testrun((other[0] != fds[0]) && (other[0] != fds[1]));
    testrun((other[1] != fds[0]) && (other[1] != fds[1]));
    testrun(is_cloexec(other[0]));
    testrun(is_cloexec(other[1]));

    testrun(1 == write(other[1], "o", 1));
    testrun(1 == write(fds[1], "f", 1));

    testrun(1 == read(fds[0], buf, 1));
    testrun('f' == buf[0]);
    testrun(1 == read(other[0], buf, 1));
    testrun('o' == buf[0]);

    // End of file as soon as the write end is closed

    testrun(0 == close(fds[1]));
    testrun(0 == read(fds[0], buf, 1));
    testrun(0 == close(fds[0]));

    testrun(0 == close(other[0]));
    testrun(0 == close(other[1]));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_os_linux_pipe_cloexec_failure(void) {

    /* No file descriptor may be opened any more: the pipe cannot be
     * created. Between lowering and restoring the limit nothing must
     * return - hence no testrun in between. */

    struct rlimit old_limit = {0};
    testrun(0 == getrlimit(RLIMIT_NOFILE, &old_limit));

    struct rlimit no_more_fds = old_limit;
    no_more_fds.rlim_cur = 0;

    int fds[2] = {17, 18};

    int limited = setrlimit(RLIMIT_NOFILE, &no_more_fds);

    bool ok = ov_os_linux_pipe_cloexec(fds);

    int restored = setrlimit(RLIMIT_NOFILE, &old_limit);

    testrun(0 == limited);
    testrun(0 == restored);

    testrun(!ok);

    // Nothing which could be mistaken for a file descriptor
    testrun(-1 == fds[0]);
    testrun(-1 == fds[1]);

    // With the limit restored it works again

    testrun(ov_os_linux_pipe_cloexec(fds));
    testrun(0 <= fds[0]);
    testrun(0 <= fds[1]);

    testrun(0 == close(fds[0]));
    testrun(0 == close(fds[1]));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_os_linux_child_close_fds_nothing_to_keep(void) {

    /* Nothing to keep (keep < 0): everything from `first` on is closed.
     * Without close_range(2) that ends at `max_fd`. */

    pid_t pid = fork();
    testrun(0 <= pid);

    if (0 == pid) {

        bool all_closed = close_range_works();

        CHILD_CHECK(1, open_test_fds());

        ov_os_linux_child_close_fds(FD_BASE, -1, FD_BASE + 3);

        CHILD_CHECK(2, !is_open(FD_BASE));
        CHILD_CHECK(3, !is_open(FD_BASE + 1));
        CHILD_CHECK(4, !is_open(FD_BASE + 2));

        CHILD_CHECK(5, all_closed == !is_open(FD_FAR));

        // Whatever is below `first` is none of its business

        CHILD_CHECK(6, is_open(FD_BASE - 1));
        CHILD_CHECK(7, is_open(STDOUT_FILENO));
        CHILD_CHECK(8, is_open(STDERR_FILENO));

        // Once more: closing what is closed already does no harm

        ov_os_linux_child_close_fds(FD_BASE, -1, FD_BASE + 3);

        CHILD_CHECK(10, !is_open(FD_BASE));
        CHILD_CHECK(11, is_open(FD_BASE - 1));

        _exit(0);
    }

    testrun(0 == exit_code_of(pid));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_os_linux_child_close_fds_keep_below_first(void) {

    /* What is to be kept is below `first`: it is out of reach anyway,
     * the remainder is closed as if there was nothing to keep. */

    pid_t pid = fork();
    testrun(0 <= pid);

    if (0 == pid) {

        bool all_closed = close_range_works();

        CHILD_CHECK(1, open_test_fds());

        ov_os_linux_child_close_fds(FD_BASE, FD_BASE - 1, FD_BASE + 3);

        CHILD_CHECK(2, is_open(FD_BASE - 1));

        CHILD_CHECK(3, !is_open(FD_BASE));
        CHILD_CHECK(4, !is_open(FD_BASE + 1));
        CHILD_CHECK(5, !is_open(FD_BASE + 2));

        CHILD_CHECK(6, all_closed == !is_open(FD_FAR));

        CHILD_CHECK(7, is_open(STDOUT_FILENO));
        CHILD_CHECK(8, is_open(STDERR_FILENO));

        _exit(0);
    }

    testrun(0 == exit_code_of(pid));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_os_linux_child_close_fds_keep(void) {

    /* One of the file descriptors is to be kept: the others are closed one
     * by one, up to max_fd (exclusive). */

    pid_t pid = fork();
    testrun(0 <= pid);

    if (0 == pid) {

        CHILD_CHECK(1, open_test_fds());

        ov_os_linux_child_close_fds(FD_BASE, FD_BASE + 1, FD_BASE + 3);

        CHILD_CHECK(2, !is_open(FD_BASE));
        CHILD_CHECK(3, is_open(FD_BASE + 1));
        CHILD_CHECK(4, !is_open(FD_BASE + 2));

        // max_fd and beyond: closed as well where the system closes a
        // range at once (close_range), left alone where they are closed
        // one by one - see the test without keep above

        // neither is anything below first
        CHILD_CHECK(6, is_open(FD_BASE - 1));
        CHILD_CHECK(7, is_open(STDOUT_FILENO));
        CHILD_CHECK(8, is_open(STDERR_FILENO));

        // The one which was kept is still usable
        CHILD_CHECK(9, 1 == write(FD_BASE + 1, "x", 1));

        _exit(0);
    }

    testrun(0 == exit_code_of(pid));

    // The first one is the one to keep

    pid = fork();
    testrun(0 <= pid);

    if (0 == pid) {

        CHILD_CHECK(1, open_test_fds());

        ov_os_linux_child_close_fds(FD_BASE, FD_BASE, FD_BASE + 3);

        CHILD_CHECK(2, is_open(FD_BASE));
        CHILD_CHECK(3, !is_open(FD_BASE + 1));
        CHILD_CHECK(4, !is_open(FD_BASE + 2));
        CHILD_CHECK(6, is_open(FD_BASE - 1));

        _exit(0);
    }

    testrun(0 == exit_code_of(pid));

    // The one to keep is beyond max_fd: all up to max_fd are closed

    pid = fork();
    testrun(0 <= pid);

    if (0 == pid) {

        CHILD_CHECK(1, open_test_fds());

        ov_os_linux_child_close_fds(FD_BASE, FD_FAR, FD_BASE + 3);

        CHILD_CHECK(2, !is_open(FD_BASE));
        CHILD_CHECK(3, !is_open(FD_BASE + 1));
        CHILD_CHECK(4, !is_open(FD_BASE + 2));
        CHILD_CHECK(6, is_open(FD_BASE - 1));

        _exit(0);
    }

    testrun(0 == exit_code_of(pid));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_os_linux_child_close_fds_limits(void) {

    pid_t pid = fork();
    testrun(0 <= pid);

    if (0 == pid) {

        CHILD_CHECK(1, open_test_fds());

        /* max_fd limits the loop which closes one by one only. Where the
         * system closes a range at once (close_range), everything from
         * first on is closed, as the header promises - nothing to check
         * about the limit there. */
        if (close_range_works())
            _exit(0);

        // max_fd is exclusive: an empty range closes nothing

        ov_os_linux_child_close_fds(FD_BASE, FD_BASE, FD_BASE);

        CHILD_CHECK(2, is_open(FD_BASE));
        CHILD_CHECK(3, is_open(FD_BASE + 1));
        CHILD_CHECK(4, is_open(FD_BASE + 2));

        // max_fd below first: nothing either

        ov_os_linux_child_close_fds(FD_BASE + 1, FD_BASE + 1, FD_BASE);

        CHILD_CHECK(5, is_open(FD_BASE));
        CHILD_CHECK(6, is_open(FD_BASE + 1));
        CHILD_CHECK(7, is_open(FD_BASE + 2));

        // Exactly one: [FD_BASE + 2, FD_BASE + 3), FD_FAR is only named
        // to be kept as it is out of the range

        ov_os_linux_child_close_fds(FD_BASE + 2, FD_FAR, FD_BASE + 3);

        CHILD_CHECK(8, is_open(FD_BASE));
        CHILD_CHECK(9, is_open(FD_BASE + 1));
        CHILD_CHECK(10, !is_open(FD_BASE + 2));
        CHILD_CHECK(11, is_open(FD_FAR));

        // Holes within the range (FD_BASE + 2 is closed, those in front of
        // FD_FAR never were open) are no obstacle

        ov_os_linux_child_close_fds(FD_BASE + 1, FD_FAR, FD_FAR + 5);

        CHILD_CHECK(12, is_open(FD_BASE));
        CHILD_CHECK(13, !is_open(FD_BASE + 1));
        CHILD_CHECK(14, !is_open(FD_BASE + 2));
        CHILD_CHECK(15, is_open(FD_FAR));
        CHILD_CHECK(16, is_open(FD_BASE - 1));

        _exit(0);
    }

    testrun(0 == exit_code_of(pid));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_os_linux_child_end_with_parent(void) {

    pid_t parent = getpid();

    int sig_before = -1;
    testrun(0 == prctl(PR_GET_PDEATHSIG, &sig_before));

    pid_t pid = fork();
    testrun(0 <= pid);

    if (0 == pid) {

        int sig = -1;

        // A forked process starts without
        CHILD_CHECK(1, 0 == prctl(PR_GET_PDEATHSIG, &sig));
        CHILD_CHECK(2, 0 == sig);

        // Our parent is alive: it waits for us

        CHILD_CHECK(3, ov_os_linux_child_end_with_parent(parent));

        CHILD_CHECK(4, 0 == prctl(PR_GET_PDEATHSIG, &sig));
        CHILD_CHECK(5, SIGKILL == sig);

        // Again: same result
        CHILD_CHECK(6, ov_os_linux_child_end_with_parent(parent));

        // Somebody else is our parent: the one we were started by is gone
        // already, nobody would tell us

        CHILD_CHECK(7, !ov_os_linux_child_end_with_parent(getpid()));

        // ... the signal is requested nevertheless
        sig = -1;
        CHILD_CHECK(8, 0 == prctl(PR_GET_PDEATHSIG, &sig));
        CHILD_CHECK(9, SIGKILL == sig);

        _exit(0);
    }

    testrun(0 == exit_code_of(pid));

    // Our own process was not affected

    int sig_after = -1;
    testrun(0 == prctl(PR_GET_PDEATHSIG, &sig_after));
    testrun(sig_before == sig_after);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_child_ends_with_parent(void) {

    /* test process -> child -> grandchild
     *
     * The grandchild asks to end with its parent (the child) and waits
     * forever. Then the child exits.
     *
     * `alive`: its write end is held by the grandchild only. Reading yields
     *          end of file as soon as the grandchild is gone.
     * `ready`: the grandchild tells the child that it is prepared. */

    int alive[2] = {-1, -1};
    int ready[2] = {-1, -1};

    testrun(0 == pipe(alive));
    testrun(0 == pipe(ready));

    pid_t child = fork();
    testrun(0 <= child);

    if (0 == child) {

        close(alive[0]);

        pid_t me = getpid();
        pid_t grandchild = fork();

        CHILD_CHECK(1, 0 <= grandchild);

        if (0 == grandchild) {

            close(ready[0]);

            // If the test fails, we do not stay forever
            alarm(120);

            char ok = ov_os_linux_child_end_with_parent(me) ? 'y' : 'n';

            CHILD_CHECK(1, 1 == write(ready[1], &ok, 1));
            close(ready[1]);

            for (;;) {
                pause();
            }
        }

        close(alive[1]);
        close(ready[1]);

        char ok = 0;
        ssize_t got = -1;

        while ((-1 == (got = read(ready[0], &ok, 1))) && (EINTR == errno)) {
        }

        CHILD_CHECK(2, 1 == got);
        CHILD_CHECK(3, 'y' == ok);

        // The grandchild is alive and would stay
        CHILD_CHECK(4, 0 == waitpid(grandchild, 0, WNOHANG));

        _exit(0);
    }

    close(alive[1]);
    close(ready[0]);
    close(ready[1]);

    int child_exit_code = exit_code_of(child);

    // The child is gone - so is the grandchild, or will be at once.
    // The timeout only limits the test if it fails.

    struct pollfd pfd = {.fd = alive[0], .events = POLLIN};
    int polled = -1;

    while ((-1 == (polled = poll(&pfd, 1, 60 * 1000))) && (EINTR == errno)) {
    }

    char c = 0;
    ssize_t got = (1 == polled) ? read(alive[0], &c, 1) : -1;

    close(alive[0]);

    testrun(0 == child_exit_code);
    testrun(1 == polled);
    testrun(0 == got);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_os_linux_pipe_cloexec);
    testrun_test(test_ov_os_linux_pipe_cloexec_failure);
    testrun_test(test_ov_os_linux_child_close_fds_nothing_to_keep);
    testrun_test(test_ov_os_linux_child_close_fds_keep_below_first);
    testrun_test(test_ov_os_linux_child_close_fds_keep);
    testrun_test(test_ov_os_linux_child_close_fds_limits);
    testrun_test(test_ov_os_linux_child_end_with_parent);
    testrun_test(test_child_ends_with_parent);

    return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

testrun_run(all_tests);

#else

#include <ov_test/ov_test.h>

OV_TEST_RUN("ov_os_linux", NULL);

#endif /* linux */
