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
        @file           ov_host.h
        @author         Markus Töpfer

        @date           2026-11-04


        ------------------------------------------------------------------------
*/
#ifndef ov_host_h
#define ov_host_h

#include <ov_value/ov_value.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/**
 * Return the local system hostname as a newly allocated string.
 *
 * @return Heap-allocated NUL-terminated hostname (caller must free), or NULL
 *         on error.
 */
char *ov_get_hostname(void);

/**
 * Enumerate active IPv4/IPv6 network interfaces and addresses on the host.
 *
 * @return Newly allocated ov_value object keyed by numeric IP address string
 *         (mapping each address to an object with "ifaddr", "host", "type",
 *         and optional "mac"; caller must free with ov_value_free()), or NULL
 *         on error.
 */
ov_value *ov_get_interfaces(void);

/**
 * Query systemd service statuses on the local host (Linux): the ov_*.service
 * units of /etc/systemd/system and /usr/lib/systemd/system, each once.
 *
 * A service is "unknown" if systemd did not tell its state, "inactive" if it
 * is not loaded.
 *
 * On Linux a template (ov_x@.service) is not listed itself: its instances
 * which systemd has loaded (ov_x@1.service, ...) are, with their state. Without
 * an answer of systemd no instance is listed. On other systems a template is
 * listed as any other unit.
 *
 * The call blocks until systemd answered each query (up to 25 seconds for one
 * without an answer): not to be used within an event loop.
 *
 * @return Newly allocated ov_value object describing host services (caller
 *         must free with ov_value_free()), or NULL on error or if neither
 *         directory exists. If systemd is not
 *         available, all services are "unknown".
 */
ov_value *ov_get_services(void);

/**
        Run a program without a shell (fork + execve against fixed system
        directories with a sanitized environment).

        Arguments are passed verbatim; no shell expansion, quoting or
        word splitting takes place, so untrusted values cannot inject
        commands.

        @param argv     NULL terminated argument vector, argv[0] is the program:
                        a name looked up in /usr/bin, /bin, /usr/sbin, /sbin
                        (never PATH), or an absolute path. A relative path
                        ("bin/x", "./x") is refused.
        @param input    (optional) data written to the child's stdin
        @returns true if the program exited with status 0

        Blocks the calling thread until the program ended. A program which
        did not end within 30 seconds is terminated with all it started (it
        runs in a process group of its own: SIGTERM, then SIGKILL), which
        is a failure. One which cannot be ended (no permission to signal
        it) is given up a few seconds later, and collected by a later call
        once it ended (at most 32 of them are remembered). The program is
        run with SIGPIPE unblocked and set to its default action, whatever
        the caller set.

        Precondition: the children of the process are collected by the
        caller of waitpid only. With SIGCHLD ignored (SIG_IGN, SA_NOCLDWAIT)
        or a wait for any child elsewhere (wait(), waitpid(-1, ...)) the
        result of the program is unknown: false is returned, and logged as
        unknown. A program which was given up on and collected elsewhere
        MAY have its pid used again by a new child before it is forgotten.
*/
bool ov_host_run(const char *const argv[], const char *input);

/**
        Same as ov_host_run, validating argv[0] with the same rules and
        prefixing "/usr/bin/sudo -n --" if the current process is not running
        as root: it fails if sudo needs a password.
*/
bool ov_host_run_as_root(const char *const argv[], const char *input);

/**
        Check if a string is a safe single file / unit / user name:
        1..255 chars of [A-Za-z0-9._+~-], not starting with '.' or '-'.
        Never contains '/' and can therefore not be used for path traversal.
*/
bool ov_host_is_safe_name(const char *name);

/**
        Check if a string is a safe host name or address, optionally with
        a ":port" suffix: [A-Za-z0-9.-] (and ':' '[' ']' for IPv6 literals),
        not starting with '-'.
*/
bool ov_host_is_safe_host(const char *host);

/**
        Check if a string is a safe path: [A-Za-z0-9._+~/-], no ".."
        component, not starting with '-'.
*/
bool ov_host_is_safe_path(const char *path);

/**
 * Restart the openvocs host services via systemd (Linux): the ov_*.service
 * units of /etc/systemd/system and /usr/lib/systemd/system (each once) and
 * the instances of their ov_*@.service templates (e.g.
 * ov_cc_mixer@1.service), the unit of the calling process last. systemctl try-restart is used: a unit which is not running is not
 * started.
 *
 * @return true if all restart commands succeeded, false otherwise.
 */
bool ov_host_restart_services(void);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_host_h */
