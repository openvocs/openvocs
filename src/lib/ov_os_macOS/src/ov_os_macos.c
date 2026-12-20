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
        @file           ov_os_macos.c
        @author         Michael J. Beer

        macOS-specific process-spawning hooks consumed by ov_os_spawn().

        ------------------------------------------------------------------------
*/
#if defined(__APPLE__)

#include "../include/ov_os_macos.h"

#include <errno.h>
#include <fcntl.h>
#include <libproc.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/event.h>
#include <sys/wait.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

/* There is no pipe2: a fork between pipe and FD_CLOEXEC passed the pipe to
 * the child, and whoever waits for its end waited for that child too */
static pthread_mutex_t fork_lock = PTHREAD_MUTEX_INITIALIZER;

void ov_os_macos_fork_lock(void) { pthread_mutex_lock(&fork_lock); }

void ov_os_macos_fork_unlock(void) { pthread_mutex_unlock(&fork_lock); }

/*----------------------------------------------------------------------------*/

static bool pipe_cloexec(int fds[2]) {

    if (!fds)
        return false;

    if (0 != pipe(fds)) {
        fds[0] = -1;
        fds[1] = -1;
        return false;
    }

    if ((0 > fcntl(fds[0], F_SETFD, FD_CLOEXEC)) ||
        (0 > fcntl(fds[1], F_SETFD, FD_CLOEXEC))) {
        int saved_errno = errno;
        close(fds[0]);
        close(fds[1]);
        fds[0] = -1;
        fds[1] = -1;
        errno = saved_errno;
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_os_macos_pipe_cloexec(int fds[2]) {

    ov_os_macos_fork_lock();
    bool ok = pipe_cloexec(fds);
    int saved_errno = errno;
    ov_os_macos_fork_unlock();

    errno = saved_errno;
    return ok;
}

/*----------------------------------------------------------------------------*/

void ov_os_macos_child_close_fds(int first, int keep, long max_fd) {

    if (first < 0)
        first = 0;

    struct proc_fdinfo fds[256];
    bool need_fallback = false;

    while (true) {

        int bytes =
            proc_pidinfo(getpid(), PROC_PIDLISTFDS, 0, fds, sizeof(fds));

        if (0 >= bytes) {
            need_fallback = true;
            break;
        }

        size_t count = (size_t)bytes / sizeof(fds[0]);
        size_t closed = 0;

        for (size_t i = 0; i < count; i++) {

            if ((fds[i].proc_fd < first) || (fds[i].proc_fd == keep))
                continue;

            if (0 == close(fds[i].proc_fd))
                closed++;
        }

        if (count < sizeof(fds) / sizeof(fds[0]))
            return;

        /* All returned entries were < first or == keep, so additional open
         * FDs above the first 256 would not be reached by repeating. */
        if (0 == closed) {
            need_fallback = true;
            break;
        }
    }

    if (need_fallback) {
        long limit = (max_fd > 0) ? max_fd : 65536;
        if (limit > 1048576)
            limit = 1048576;
        for (long fd = first; fd < limit; fd++) {
            if (fd != keep)
                close((int)fd);
        }
    }
}

/*----------------------------------------------------------------------------*/

/* There is no PR_SET_PDEATHSIG on macOS: a process of its own waits until
 * either the parent or the child ends, and kills the child in the first case.
 * It is neither a child of the parent nor of the child, and tells through
 * ready_fd that it watches both. */
static _Noreturn void watcher_run(pid_t parent, pid_t child, int ready_fd) {

    /* Not terminated by Ctrl-C together with the parent */
    setsid();

    ov_os_macos_child_close_fds(0, ready_fd, 0);

    int kq = kqueue();

    if (0 > kq)
        _exit(1);

    struct kevent changes[2];
    EV_SET(&changes[0], parent, EVFILT_PROC, EV_ADD | EV_ONESHOT, NOTE_EXIT, 0,
           0);
    EV_SET(&changes[1], child, EVFILT_PROC, EV_ADD | EV_ONESHOT, NOTE_EXIT, 0,
           0);

    /* Fails if one of them is gone already */
    int reg_rc = 0;
    do {
        reg_rc = kevent(kq, changes, 2, 0, 0, 0);
    } while ((0 > reg_rc) && (EINTR == errno));

    if (0 != reg_rc)
        _exit(1);

    char ready = 1;
    ssize_t wr = -1;

    do {
        wr = write(ready_fd, &ready, 1);
    } while ((-1 == wr) && (EINTR == errno));

    if (1 != wr)
        _exit(1);

    close(ready_fd);

    struct kevent events[2];
    int count = 0;

    do {
        count = kevent(kq, 0, 0, events, 2, 0);
    } while ((0 > count) && (EINTR == errno));

    for (int i = 0; i < count; i++) {

        /* The child ended: its PID may be used by another process */
        if ((uintptr_t)child == events[i].ident)
            _exit(0);
    }

    if (0 < count)
        kill(child, SIGKILL);

    _exit(0);
}

/*----------------------------------------------------------------------------*/

bool ov_os_macos_child_end_with_parent(pid_t parent) {

    pid_t self = getpid();

    if ((0 >= parent) || (parent == self) || (getppid() != parent))
        return false;

    int fds[2] = {-1, -1};

    /* In a child after the fork: no other thread here, and the fork lock
     * may be held by the thread of the parent which forked */
    if (!pipe_cloexec(fds))
        return false;

    pid_t between = fork();

    if (0 == between) {

        /* The process in between ends, the watcher belongs to launchd */
        pid_t watcher = fork();

        if (0 == watcher)
            watcher_run(parent, self, fds[1]);

        _exit((0 < watcher) ? 0 : 1);
    }

    close(fds[1]);

    char ready = 0;
    ssize_t r = -1;

    if (0 < between) {

        do {
            r = read(fds[0], &ready, 1);
        } while ((-1 == r) && (EINTR == errno));

        pid_t w = 0;

        do {
            w = waitpid(between, 0, 0);
        } while ((-1 == w) && (EINTR == errno));
    }

    close(fds[0]);

    return (1 == r) && (getppid() == parent);
}

#endif /* __APPLE__ */
