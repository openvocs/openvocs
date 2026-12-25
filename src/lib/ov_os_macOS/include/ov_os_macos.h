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
    @file           ov_os_macos.h
    @author         Markus Töpfer

    macOS-specific process-spawning hooks used by ov_os_spawn().

        ------------------------------------------------------------------------
*/
#ifndef ov_os_macos_h
#define ov_os_macos_h

#include <stdbool.h>
#include <sys/types.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*
 *      ------------------------------------------------------------------------
 *
 *      MACOS SPAWN HOOKS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a pipe with FD_CLOEXEC set on both ends. Holds the fork lock
 *  between pipe and FD_CLOEXEC: a fork which holds the lock as well (see
 *  ov_os_macos_fork_lock) does not pass the pipe to its child. */
bool ov_os_macos_pipe_cloexec(int fds[2]);

/** The fork lock: held by the parent around the forks of ov_os_spawn and
 *  ov_host_run, unlocked by the parent after it. A child after the fork
 *  must not use it, nor ov_os_macos_pipe_cloexec (it may be held by the
 *  thread which forked).
 *
 *  It covers these forks against pipes of ov_os_macos_pipe_cloexec only.
 *  Not covered: any other fork (of other code, or a library), and any
 *  other descriptor which gets FD_CLOEXEC by a call of its own after it
 *  was made (sockets, pipe() with fcntl): such a fork in between passes
 *  it to the child. The children of ov_os_spawn and ov_host_run close
 *  the descriptors they do not use anyway (ov_os_macos_child_close_fds). */
void ov_os_macos_fork_lock(void);

/** Release the fork lock of ov_os_macos_fork_lock. */
void ov_os_macos_fork_unlock(void);

/** Close all open file descriptors >= first (except keep if >= 0). */
void ov_os_macos_child_close_fds(int first, int keep, long max_fd);

/** Arrange for the calling child process to terminate if parent exits. */
bool ov_os_macos_child_end_with_parent(pid_t parent);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_os_macos_h */
