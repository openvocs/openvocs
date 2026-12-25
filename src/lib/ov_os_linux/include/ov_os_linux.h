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
    @file           ov_os_linux.h
    @author         Michael Beer

    Linux-specific process-spawning hooks used by ov_os_spawn().

        ------------------------------------------------------------------------
*/
#ifndef ov_os_linux_h
#define ov_os_linux_h

#include <stdbool.h>
#include <sys/types.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*
 *      ------------------------------------------------------------------------
 *
 *      LINUX SPAWN HOOKS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a pipe with FD_CLOEXEC set atomically on both ends (pipe2). */
bool ov_os_linux_pipe_cloexec(int fds[2]);

/** Close all open file descriptors >= first (except keep if >= 0). */
void ov_os_linux_child_close_fds(int first, int keep, long max_fd);

/** Arrange for the calling child process to terminate if parent exits. */
bool ov_os_linux_child_end_with_parent(pid_t parent);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_os_linux_h */
