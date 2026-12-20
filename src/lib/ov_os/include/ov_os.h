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
    @file           ov_os.h
    @author         Markus Töpfer

    @date           2020-05-22


    ------------------------------------------------------------------------
    */
#ifndef ov_os_h
#define ov_os_h

#include <stdbool.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 * Start a binary as new process.
 *
 * @param working_dir the directory the process runs in
 * @param procname path of the binary. The first argument of the process
 * (argv[0]) is its file name.
 * @param cmdline the arguments of the process, terminated by 0. May be
 * empty ({0}).
 * @param detach if true, the process runs in daemon mode: with a session
 * of its own, without stdin, stdout and stderr (/dev/null), and it goes on
 * when this process ends. Otherwise it keeps stdin, stdout and stderr of
 * this process and is terminated (SIGKILL) if this process dies.
 *
 * procname is an absolute path: the new process is in working_dir already once
 * the binary is searched.
 *
 * The new process
 *
 * - gets none of the open files and sockets of this process,
 * - gets the default handling of all signals, none of them blocked,
 * - gets a reduced environment: PATH, HOME, USER, LOGNAME, SHELL, LANG,
 *   LC_*, TZ, TMPDIR, XDG_RUNTIME_DIR, the variables systemd sets for a
 *   service, OPENVOCS_* and OV_*. Anything else is not handed on, in
 *   particular none of the variables of the dynamic linker (LD_*, DYLD_*,
 *   so no LD_LIBRARY_PATH): a binary to spawn finds its libraries by its
 *   rpath or the system's library path.
 *
 * The function returns once the binary is running: a working dir which
 * cannot be entered or a binary which cannot be executed is an error.
 *
 * A process which ends is reaped (no zombie is left). For this a handler
 * for SIGCHLD is installed with the first call, unless the process has one
 * already; then the processes which ended are reaped with the next call.
 * Do not wait for the PID returned yourself.
 *
 * On Linux, "terminated if this process dies" is bound to the thread which calls
 * this function (PR_SET_PDEATHSIG): call it from a thread which lives as
 * long as the process, e.g. the one which runs the event loop. It is not in
 * effect for a binary with set-user-ID or file capabilities.
 *
 * @return PID on success, negative value in case of error
 *
 * Error values include
 *
 * - OV_ERROR_BAD_ARG : Arguments are invalid - 0 pointers, or a binary
 *   which is no absolute path
 * - OV_ERROR_CODE_NOT_FOUND_ERROR : Binary or working dir not found, or
 *   not to be executed
 * - OV_ERROR_CODE_UNKNOWN : Any other error (including: not implemented
 *   for this system)
 */
int ov_os_spawn(char const *working_dir, char const *procname,
                char const *const *cmdline, bool detach);

/*----------------------------------------------------------------------------*/

/**
 * Send a signal to a process started with ov_os_spawn (detach false).
 *
 * The signal is sent only while the process is known as a child which was
 * not reaped yet. A plain kill(pid) may hit another process: the child may
 * have ended and been reaped in between, and its PID be given to a new one.
 *
 * @param pid PID returned by ov_os_spawn
 * @param sig signal to send, e.g. SIGTERM
 *
 * @return true if the signal was sent. false if pid is no running (or ended
 * but not yet reaped) child started by ov_os_spawn, if it was started
 * detached, or if kill failed.
 */
bool ov_os_terminate(int pid, int sig);

#endif /* ov_os_h */
