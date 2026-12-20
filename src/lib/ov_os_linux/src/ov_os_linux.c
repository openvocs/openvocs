/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_os_linux.c
        @author         Michael J. Beer

        Linux-specific process-spawning hooks consumed by ov_os_spawn().

        ------------------------------------------------------------------------
*/
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "../include/ov_os_linux.h"

#include <fcntl.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

bool ov_os_linux_pipe_cloexec(int fds[2]) {

    if (!fds)
        return false;

    if (0 != pipe2(fds, O_CLOEXEC)) {
        fds[0] = -1;
        fds[1] = -1;
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

void ov_os_linux_child_close_fds(int first, int keep, long max_fd) {

    if (first < 0)
        first = 0;

#ifdef SYS_close_range
    if (keep < first) {
        if (0 == syscall(SYS_close_range, (unsigned)first, ~0U, 0U))
            return;
    } else {
        bool ok = true;
        if (keep > first) {
            if (0 != syscall(SYS_close_range, (unsigned)first,
                             (unsigned)(keep - 1), 0U))
                ok = false;
        }
        if (ok && ((unsigned)keep < ~0U)) {
            if (0 != syscall(SYS_close_range, (unsigned)keep + 1U, ~0U, 0U))
                ok = false;
        }
        if (ok)
            return;
    }
#endif

    long limit = (max_fd > 0) ? max_fd : 65536;
    if (limit > 1048576)
        limit = 1048576;

    for (long fd = first; fd < limit; fd++) {
        if (fd == keep)
            continue;
        close((int)fd);
    }
}

/*----------------------------------------------------------------------------*/

bool ov_os_linux_child_end_with_parent(pid_t parent) {

    if (-1 == prctl(PR_SET_PDEATHSIG, SIGKILL))
        return false;

    return getppid() == parent;
}

/******************************************************************************/
