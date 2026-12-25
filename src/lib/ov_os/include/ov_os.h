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

#include <ov_net/ov_event_loop.h>
#include <stdbool.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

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

/*----------------------------------------------------------------------------*/

/**
 * Keep other processes of the same user out of this one: on Linux it is not
 * dumpable any more (PR_SET_DUMPABLE 0). Its memory, its descriptors and
 * whatever it can see through /proc/PID/root are not open to them: the
 * services of openvocs share one user, which their sandboxes alone do not
 * separate (InaccessiblePaths). No core dumps either.
 *
 * Nothing with a sanitizer, whose check of leaks at the exit needs it.
 *
 * @return true if done, or nothing is to be done here
 */
bool ov_os_protect_process(void);

/*----------------------------------------------------------------------------*/

/**
 * Send a systemd service notification datagram (e.g. "READY=1", "WATCHDOG=1",
 * "STOPPING=1", "STATUS=...") to the socket named by NOTIFY_SOCKET.
 *
 * Uses a non-blocking AF_UNIX SOCK_DGRAM send with no external libsystemd
 * dependency. If NOTIFY_SOCKET is unset or empty, this is a no-op returning
 * true.
 *
 * @param state  NUL-terminated notification payload (must be non-NULL and
 *               non-empty)
 * @return true if sent or if NOTIFY_SOCKET is unset; false on invalid argument
 *         or send failure
 */
bool ov_os_systemd_notify(const char *state);

/*----------------------------------------------------------------------------*/

/**
 * Return the systemd watchdog interval in microseconds from WATCHDOG_USEC,
 * verifying WATCHDOG_PID matches getpid() when WATCHDOG_PID is set (per
 * sd_watchdog_enabled(3)).
 *
 * @return watchdog interval in microseconds, or 0 if watchdog is disabled or
 *         not targeted at this process
 */
uint64_t ov_os_systemd_watchdog_usec(void);

/*----------------------------------------------------------------------------*/

/**
 * Signal service readiness ("READY=1") to systemd and, if WATCHDOG_USEC is
 * active and @p loop is non-NULL, arm a repeating heartbeat timer on @p loop
 * that sends "WATCHDOG=1" at half the watchdog interval.
 *
 * There is one heartbeat per process: a call replaces the one of an earlier
 * call. The timer of that call is never unset, whichever loop it is on (a
 * loop at the same address may be a new one, the timer id one of the
 * application): it is forgotten, fires once more at most (within one
 * interval) without sending a heartbeat or being armed again, or goes with
 * its loop when that is freed. A loop given here needs one timer more for
 * an interval after each call.
 *
 * Safe to call outside systemd (no-op returning true).
 *
 * @param loop  main event loop used to drive watchdog heartbeats (may be NULL)
 * @return true if READY=1 notification succeeded (or NOTIFY_SOCKET is unset)
 */
bool ov_os_systemd_ready(ov_event_loop *loop);

/*----------------------------------------------------------------------------*/

/**
 * End the heartbeat of ov_os_systemd_ready() (with @p loop, or any for
 * NULL) and signal shutdown ("STOPPING=1") to systemd. Its timer is not
 * unset (see ov_os_systemd_ready()): it fires once more at most, without a
 * heartbeat, or goes with its loop.
 *
 * Safe to call outside systemd (no-op returning true).
 *
 * @param loop  main event loop previously passed to ov_os_systemd_ready()
 *              (may be NULL)
 * @return true if STOPPING=1 notification succeeded (or NOTIFY_SOCKET is unset)
 */
bool ov_os_systemd_stopping(ov_event_loop *loop);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_os_h */
