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
#include "ov_os_macos.c"
#include <ov_test/ov_test.h>

#include <pthread.h>
#include <stdatomic.h>

#if defined(__APPLE__)

static int test_ov_os_macos_pipe_cloexec(void) {

    testrun(!ov_os_macos_pipe_cloexec(NULL));

    int fds[2] = {-1, -1};
    testrun(ov_os_macos_pipe_cloexec(fds));
    testrun(fds[0] >= 0);
    testrun(fds[1] >= 0);

    int f0 = fcntl(fds[0], F_GETFD);
    int f1 = fcntl(fds[1], F_GETFD);
    testrun((f0 & FD_CLOEXEC) != 0);
    testrun((f1 & FD_CLOEXEC) != 0);

    close(fds[0]);
    close(fds[1]);
    return testrun_log_success();
}

static int test_ov_os_macos_child_close_fds(void) {

    int fds[2] = {-1, -1};
    testrun(ov_os_macos_pipe_cloexec(fds));

    pid_t pid = fork();
    testrun(pid >= 0);
    if (0 == pid) {
        ov_os_macos_child_close_fds(fds[0], fds[1], 0);
        int ok = (fcntl(fds[0], F_GETFD) == -1 && errno == EBADF &&
                  fcntl(fds[1], F_GETFD) != -1);
        _exit(ok ? 0 : 1);
    }

    int status = 0;
    testrun(waitpid(pid, &status, 0) == pid);
    testrun(WIFEXITED(status) && WEXITSTATUS(status) == 0);

    close(fds[0]);
    close(fds[1]);
    return testrun_log_success();
}

static int test_ov_os_macos_child_end_with_parent(void) {

    /* Invalid / mismatched parent PIDs must be rejected immediately */
    testrun(!ov_os_macos_child_end_with_parent(0));
    testrun(!ov_os_macos_child_end_with_parent(-1));
    testrun(!ov_os_macos_child_end_with_parent(getpid()));

    /* Verify that when a parent process exits, a child that called
     * ov_os_macos_child_end_with_parent(parent) is killed by the watcher. */
    int ready_pipe[2] = {-1, -1};
    int alive_pipe[2] = {-1, -1};
    testrun(ov_os_macos_pipe_cloexec(ready_pipe));
    testrun(ov_os_macos_pipe_cloexec(alive_pipe));

    pid_t middle = fork();
    testrun(middle >= 0);

    if (0 == middle) {
        close(alive_pipe[0]);

        pid_t middle_pid = getpid();
        pid_t grandchild = fork();
        if (grandchild < 0)
            _exit(2);

        if (0 == grandchild) {
            close(ready_pipe[0]);
            if (!ov_os_macos_child_end_with_parent(middle_pid))
                _exit(3);
            char ok = 1;
            if (1 != write(ready_pipe[1], &ok, 1))
                _exit(4);
            close(ready_pipe[1]);
            /* Hold alive_pipe[1] open until the watcher kills us */
            for (;;) {
                pause();
            }
        }

        close(ready_pipe[1]);
        close(alive_pipe[1]);
        /* Wait until grandchild has installed its watcher, then exit so the
         * watcher fires and terminates grandchild (closing alive_pipe[1]). */
        char ready = 0;
        ssize_t rr = -1;
        do {
            rr = read(ready_pipe[0], &ready, 1);
        } while ((-1 == rr) && (EINTR == errno));
        close(ready_pipe[0]);
        _exit((1 == rr && 1 == ready) ? 0 : 5);
    }

    close(ready_pipe[0]);
    close(ready_pipe[1]);
    close(alive_pipe[1]);

    int status = 0;
    testrun(waitpid(middle, &status, 0) == middle);
    testrun(WIFEXITED(status) && (0 == WEXITSTATUS(status)));

    /* Watcher must kill grandchild promptly, causing EOF on alive_pipe[0] */
    char eof_buf = 0;
    ssize_t r = -1;
    do {
        r = read(alive_pipe[0], &eof_buf, 1);
    } while ((-1 == r) && (EINTR == errno));
    close(alive_pipe[0]);
    testrun(0 == r);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Runs `check` within a process of its own, which ends with exit(): true if
 * it returned true. (exit() and not _exit(): a coverage build writes its
 * counters when the process ends.) */
static bool run_in_child(bool (*check)(int), int arg) {

    fflush(stdout);
    fflush(stderr);

    pid_t pid = fork();

    if (0 > pid)
        return false;

    if (0 == pid)
        exit(check(arg) ? 0 : 1);

    int status = 0;
    pid_t r = -1;

    do {
        r = waitpid(pid, &status, 0);
    } while ((-1 == r) && (EINTR == errno));

    return (r == pid) && WIFEXITED(status) && (0 == WEXITSTATUS(status));
}

/*----------------------------------------------------------------------------*/

static bool fd_is_open(int fd) { return -1 != fcntl(fd, F_GETFD); }

/* Opens files until `top` is one of them. All numbers up to `top` are in use
 * afterwards. */
static bool open_fds_up_to(int top) {

    struct rlimit limit = {0};

    if (0 != getrlimit(RLIMIT_NOFILE, &limit))
        return false;

    if (limit.rlim_cur < (rlim_t)top + 64) {

        limit.rlim_cur = (rlim_t)top + 64;
        if (0 != setrlimit(RLIMIT_NOFILE, &limit))
            return false;
    }

    int fd = -1;

    do {
        fd = open("/dev/null", O_RDONLY);
    } while ((0 <= fd) && (fd < top));

    if (fd != top)
        return false;

    for (int i = 0; i <= top; i++) {
        if (!fd_is_open(i))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

enum {
    CLOSE_ALL_ABOVE_STDERR,
    CLOSE_HIGH_UP_TO_LIMIT,
    CLOSE_HIGH_WITHOUT_LIMIT,
};

/* More files are open than the kernel lists with one call (256) */
static bool check_close_many_fds(int variant) {

    const int top = 340;
    const int keep = 305;

    if (!open_fds_up_to(top))
        return false;

    int first = 3;
    int end = top + 1; /* the first one which is not closed */

    switch (variant) {

    case CLOSE_ALL_ABOVE_STDERR:
        /* Closed with two rounds: 256 files are listed, the rest then */
        ov_os_macos_child_close_fds(first, keep, 0);
        break;

    case CLOSE_HIGH_UP_TO_LIMIT:
        /* None of the 256 files listed is to be closed, the ones to be
         * closed are not listed: closed one by one, up to max_fd */
        first = 300;
        end = 330;
        ov_os_macos_child_close_fds(first, keep, end);
        break;

    case CLOSE_HIGH_WITHOUT_LIMIT:
        first = 300;
        ov_os_macos_child_close_fds(first, keep, 0);
        break;

    default:
        return false;
    }

    for (int fd = 0; fd <= top; fd++) {

        bool expect_open = (fd < first) || (fd == keep) || (fd >= end);

        if (expect_open != fd_is_open(fd)) {
            fprintf(stderr, "fd %i is %s\n", fd,
                    expect_open ? "closed" : "open");
            return false;
        }
    }

    return true;
}

static int test_ov_os_macos_child_close_fds_many(void) {

    testrun(run_in_child(check_close_many_fds, CLOSE_ALL_ABOVE_STDERR));
    testrun(run_in_child(check_close_many_fds, CLOSE_HIGH_UP_TO_LIMIT));
    testrun(run_in_child(check_close_many_fds, CLOSE_HIGH_WITHOUT_LIMIT));

    /* (the helper tells a failure of the check) */
    testrun(!run_in_child(check_close_many_fds, -1));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A child which is watched, goes on and ends by itself */
static bool check_end_with_parent_ok(int unused) {

    (void)unused;

    const pid_t parent = getppid();
    int before[2] = {-1, -1};
    int after[2] = {-1, -1};

    if (!ov_os_macos_pipe_cloexec(before))
        return false;
    close(before[0]);
    close(before[1]);

    /* Not our parent */
    if (ov_os_macos_child_end_with_parent(parent + 1))
        return false;

    if (!ov_os_macos_child_end_with_parent(parent))
        return false;

    /* The process in between was reaped, no file is left open */
    if ((-1 != waitpid(-1, 0, WNOHANG)) || (ECHILD != errno))
        return false;

    if (!ov_os_macos_pipe_cloexec(after))
        return false;
    close(after[0]);
    close(after[1]);

    return (before[0] == after[0]) && (before[1] == after[1]) &&
           (getppid() == parent);
}

/* No file can be opened: there is no watcher, which is told */
static bool check_end_with_parent_without_files(int unused) {

    (void)unused;

    struct rlimit limit = {0};

    if (0 != getrlimit(RLIMIT_NOFILE, &limit))
        return false;

    const rlim_t soft = limit.rlim_cur;

    limit.rlim_cur = 0;
    if (0 != setrlimit(RLIMIT_NOFILE, &limit))
        return false;

    int fds[2] = {7, 7};
    errno = 0;
    bool pipe_ok = ov_os_macos_pipe_cloexec(fds);
    int pipe_errno = errno;

    bool watched = ov_os_macos_child_end_with_parent(getppid());

    limit.rlim_cur = soft;
    if (0 != setrlimit(RLIMIT_NOFILE, &limit))
        return false;

    /* (no process was started) */
    if ((-1 != waitpid(-1, 0, WNOHANG)) || (ECHILD != errno))
        return false;

    return !pipe_ok && (EMFILE == pipe_errno) && (-1 == fds[0]) &&
           (-1 == fds[1]) && !watched;
}

static int test_ov_os_macos_child_end_with_parent_child_goes_on(void) {

    testrun(run_in_child(check_end_with_parent_ok, 0));
    testrun(run_in_child(check_end_with_parent_without_files, 0));

    /* Nothing is left of the processes started */
    testrun(-1 == waitpid(-1, 0, WNOHANG));
    testrun(ECHILD == errno);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static atomic_int fork_lock_piped = 0;

static void *pipe_in_thread(void *arg) {

    int *fds = arg;
    if (ov_os_macos_pipe_cloexec(fds)) fork_lock_piped = 1;
    return NULL;
}

/* A child of a parent which holds the fork lock: does not wait for it */
static bool check_end_with_parent_while_locked(int arg) {

    (void)arg;
    alarm(5);
    return ov_os_macos_child_end_with_parent(getppid());
}

static int test_ov_os_macos_fork_lock(void) {

    // no pipe while a fork may take place
    int fds[2] = {-1, -1};
    pthread_t thread;

    ov_os_macos_fork_lock();
    testrun(0 == pthread_create(&thread, NULL, pipe_in_thread, fds));
    usleep(50 * 1000);
    testrun(0 == fork_lock_piped);
    ov_os_macos_fork_unlock();

    testrun(0 == pthread_join(thread, NULL));
    testrun(1 == fork_lock_piped);
    testrun(FD_CLOEXEC & fcntl(fds[0], F_GETFD));
    testrun(FD_CLOEXEC & fcntl(fds[1], F_GETFD));
    close(fds[0]);
    close(fds[1]);

    ov_os_macos_fork_lock();
    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    if (0 == pid) exit(check_end_with_parent_while_locked(0) ? 0 : 1);
    ov_os_macos_fork_unlock();

    testrun(0 < pid);
    int status = 0;
    testrun(pid == waitpid(pid, &status, 0));
    testrun(WIFEXITED(status) && (0 == WEXITSTATUS(status)));

    return testrun_log_success();
}

OV_TEST_RUN("ov_os_macos", test_ov_os_macos_pipe_cloexec,
            test_ov_os_macos_child_close_fds,
            test_ov_os_macos_child_close_fds_many,
            test_ov_os_macos_child_end_with_parent,
            test_ov_os_macos_child_end_with_parent_child_goes_on,
            test_ov_os_macos_fork_lock);

#else

static int test_ov_os_macos_noop(void) { return testrun_log_success(); }

OV_TEST_RUN("ov_os_macos", test_ov_os_macos_noop);

#endif /* __APPLE__ */
