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
    @file           ov_os.c
    @author         Michael J. Beer

    Unified POSIX process spawning, environment sanitization, and SIGCHLD
    zombie reaping shared across Linux and macOS.

    ------------------------------------------------------------------------
*/
#include "../include/ov_os.h"

#include <ov_arch/ov_arch.h>
#include <ov_arch/ov_arch_compile.h>
#include <ov_base/ov_error_codes.h>
#include <ov_log/ov_log.h>

#if (OV_ARCH == OV_LINUX) || (OV_ARCH == OV_MACOS)

#if OV_ARCH == OV_LINUX
#include <ov_os_linux/ov_os_linux.h>
#elif OV_ARCH == OV_MACOS
#include <ov_os_macOS/ov_os_macos.h>
#endif

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

/*----------------------------------------------------------------------------*/
/* Platform hook dispatch                                                     */
/*----------------------------------------------------------------------------*/

static bool platform_pipe_cloexec(int fds[2]) {
#if OV_ARCH == OV_LINUX
    return ov_os_linux_pipe_cloexec(fds);
#elif OV_ARCH == OV_MACOS
    return ov_os_macos_pipe_cloexec(fds);
#endif
}

/* Around the fork of the parent, see ov_os_macos_fork_lock */
static void platform_fork_lock(void) {
#if OV_ARCH == OV_MACOS
    ov_os_macos_fork_lock();
#endif
}

static void platform_fork_unlock(void) {
#if OV_ARCH == OV_MACOS
    ov_os_macos_fork_unlock();
#endif
}

static void platform_child_close_fds(int first, int keep, long max_fd) {
#if OV_ARCH == OV_LINUX
    ov_os_linux_child_close_fds(first, keep, max_fd);
#elif OV_ARCH == OV_MACOS
    ov_os_macos_child_close_fds(first, keep, max_fd);
#endif
}

static bool platform_child_end_with_parent(pid_t parent) {
#if OV_ARCH == OV_LINUX
    return ov_os_linux_child_end_with_parent(parent);
#elif OV_ARCH == OV_MACOS
    return ov_os_macos_child_end_with_parent(parent);
#endif
}

/*****************************************************************************
                                   REAPING
 ****************************************************************************/

/* A process which ended is kept by the kernel until its parent asks for its
 * state. The processes started here are remembered and reaped with SIGCHLD
 * and with each further spawn. Only these: the state of a process started by
 * somebody else is left to whoever started it. */

#define MAX_CHILDREN 1024

/* Each slot encodes a live child PID in the low 32 bits together with two
 * lock-free coordination bits:
 *   CHILD_CLAIMED: a thread/signal currently owns this slot for waitpid()
 *   CHILD_RECHECK: another thread/SIGCHLD observed the slot claimed, so the
 *                  owner must re-run waitpid() before releasing the slot.
 * Because PID + CLAIMED + RECHECK live in a single atomic word, a SIGCHLD
 * delivered on any thread in a multithreaded process can never be missed. */
#define CHILD_PID_MASK 0xFFFFFFFFULL
#define CHILD_CLAIMED (1ULL << 62)
#define CHILD_RECHECK (1ULL << 61)

static _Atomic uint64_t g_children[MAX_CHILDREN];

static pthread_once_t g_reaper_once = PTHREAD_ONCE_INIT;

/*----------------------------------------------------------------------------*/

/* Reaps pid if it ended, and releases slot i which the caller claimed.
 * Used within the signal handler: nothing but waitpid and atomics */
static void reap_and_release(size_t i, pid_t pid) {

    uint64_t claimed = ((uint64_t)(uint32_t)pid) | CHILD_CLAIMED;

    for (;;) {

        pid_t r = waitpid(pid, 0, WNOHANG);

        /* Ended, or not ours any more */
        if ((r == pid) || ((-1 == r) && (ECHILD == errno))) {
            atomic_store(&g_children[i], 0);
            return;
        }

        /* Release slot only if no concurrent SIGCHLD set CHILD_RECHECK. */
        uint64_t expected = claimed;
        if (atomic_compare_exchange_strong(&g_children[i], &expected,
                                           (uint64_t)(uint32_t)pid)) {
            return;
        }

        /* CHILD_RECHECK was set while we held the slot: clear it and
         * re-run waitpid() once more before releasing. */
        atomic_store(&g_children[i], claimed);
    }
}

/*----------------------------------------------------------------------------*/

/* Used within the signal handler: nothing but waitpid and atomics */
static void reap_children(void) {

    int saved_errno = errno;

    for (size_t i = 0; i < MAX_CHILDREN; i++) {

        uint64_t val = atomic_load(&g_children[i]);

        for (;;) {

            if (0 == val)
                break;

            if (0 != (val & CHILD_CLAIMED)) {
                /* Another thread/signal holds this slot. Request a follow-up
                 * waitpid() via CAS so the signal cannot be lost if the child
                 * exited while the owner was between waitpid()==0 and release. */
                if (0 != (val & CHILD_RECHECK))
                    break;
                if (atomic_compare_exchange_strong(&g_children[i], &val,
                                                   val | CHILD_RECHECK))
                    break;
                /* Slot changed (e.g. released or cleared); re-examine val. */
                continue;
            }

            pid_t pid = (pid_t)(val & CHILD_PID_MASK);
            if (0 >= pid)
                break;

            /* Claim slot exclusively before waitpid so concurrent signal/thread
             * callers never race to reap a recycled PID. */
            uint64_t claimed = ((uint64_t)(uint32_t)pid) | CHILD_CLAIMED;
            if (!atomic_compare_exchange_strong(&g_children[i], &val, claimed))
                continue;

            reap_and_release(i, pid);
            break;
        }
    }

    errno = saved_errno;
}

/*----------------------------------------------------------------------------*/

static void on_sigchld(int sig) {

    (void)sig;
    reap_children();
}

/* Safe wrapper for non-signal-handler callers: blocks SIGCHLD on the calling
 * thread around reap_children() to avoid unnecessary same-thread re-entry;
 * cross-thread SIGCHLD races are handled lock-freely via CHILD_RECHECK. */
static void reap_children_safe(void) {

    sigset_t mask, prev;
    sigemptyset(&mask);
    sigaddset(&mask, SIGCHLD);
    if (0 == pthread_sigmask(SIG_BLOCK, &mask, &prev)) {
        reap_children();
        pthread_sigmask(SIG_SETMASK, &prev, NULL);
    } else {
        reap_children();
    }
}

/*----------------------------------------------------------------------------*/

static void reaper_init(void) {

    struct sigaction current = {0};

    if (0 != sigaction(SIGCHLD, 0, &current))
        return;

    /* Somebody else handles SIGCHLD (or ignores it, in which case there
     * are no zombies at all): left alone. The children are reaped with the
     * next spawn then. */
    if ((current.sa_flags & SA_SIGINFO) || (SIG_DFL != current.sa_handler))
        return;

    struct sigaction action = {0};
    action.sa_handler = on_sigchld;
    action.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    sigemptyset(&action.sa_mask);

    sigaction(SIGCHLD, &action, 0);
}

/*----------------------------------------------------------------------------*/

static void remember_child(pid_t pid) {

    if (0 >= pid)
        return;

    for (size_t i = 0; i < MAX_CHILDREN; i++) {

        uint64_t expected = 0;

        if (atomic_compare_exchange_strong(&g_children[i], &expected,
                                           (uint64_t)(uint32_t)pid)) {

            /* It may have ended before it was remembered */
            reap_children_safe();
            return;
        }
    }

    ov_log_error("ov_os_spawn: more than %i processes running, "
                 "process %i is not reaped when it ends.",
                 MAX_CHILDREN, (int)pid);
}

/*----------------------------------------------------------------------------*/

bool ov_os_terminate(int pid, int sig) {

    if (0 >= pid)
        return false;

    /* Not reaped while the slot is claimed: the PID is either the running
     * child or its zombie, never a process which got the PID afterwards. */
    sigset_t mask, prev;
    sigemptyset(&mask);
    sigaddset(&mask, SIGCHLD);
    bool blocked = (0 == pthread_sigmask(SIG_BLOCK, &mask, &prev));

    bool sent = false;
    bool found = false;

    for (size_t i = 0; (!found) && (i < MAX_CHILDREN); i++) {

        uint64_t val = atomic_load(&g_children[i]);

        while ((uint64_t)(uint32_t)pid == (val & CHILD_PID_MASK)) {

            if (0 != (val & CHILD_CLAIMED)) {
                /* Held by the reaper of another thread for a moment */
                sched_yield();
                val = atomic_load(&g_children[i]);
                continue;
            }

            uint64_t claimed = ((uint64_t)(uint32_t)pid) | CHILD_CLAIMED;
            if (!atomic_compare_exchange_strong(&g_children[i], &val, claimed))
                continue;

            found = true;
            sent = (0 == kill((pid_t)pid, sig));
            reap_and_release(i, (pid_t)pid);
            break;
        }
    }

    if (blocked)
        pthread_sigmask(SIG_SETMASK, &prev, NULL);

    return sent;
}

/*****************************************************************************
                              ARGUMENTS, ENVIRONMENT
 ****************************************************************************/

static bool executable(char const *path) {

    struct stat sb = {0};

    /* A directory is "executable" as well */
    if ((0 != stat(path, &sb)) || !S_ISREG(sb.st_mode))
        return false;

    return 0 == access(path, X_OK);
}

/*----------------------------------------------------------------------------*/

static char **argv_create(char const *binary, char const *const *arguments) {

    size_t count = 0;

    while (0 != arguments[count])
        count++;

    char **argv = calloc(count + 2, sizeof(char *));

    if (0 == argv)
        return 0;

    char const *name = strrchr(binary, '/');
    name = (0 == name) ? binary : name + 1;

    argv[0] = (char *)name;

    for (size_t i = 0; i < count; i++)
        argv[i + 1] = (char *)arguments[i];

    return argv;
}

/*----------------------------------------------------------------------------*/

/* The variables a process of openvocs needs to run. Whatever else is within
 * the environment of this process (LD_PRELOAD, passwords, tokens, ...) is
 * not handed on. */
static bool environment_allowed(char const *entry) {

    static char const *const names[] = {
        "PATH",          "HOME",   "USER",           "LOGNAME",
        "SHELL",         "LANG",   "TZ",             "TMPDIR",
        "XDG_RUNTIME_DIR", "NOTIFY_SOCKET",
        "JOURNAL_STREAM", "INVOCATION_ID", 0};

    static char const *const prefixes[] = {"LC_", "OPENVOCS_", "OV_", 0};

    char const *end = strchr(entry, '=');

    if (0 == end)
        return false;

    size_t length = (size_t)(end - entry);

    /* Never forward dynamic-linker injection variables */
    if (((length >= 3) && (0 == strncmp("LD_", entry, 3))) ||
        ((length >= 5) && (0 == strncmp("DYLD_", entry, 5))))
        return false;

    for (size_t i = 0; 0 != names[i]; i++) {

        if ((strlen(names[i]) == length) &&
            (0 == strncmp(names[i], entry, length)))
            return true;
    }

    for (size_t i = 0; 0 != prefixes[i]; i++) {

        if (0 == strncmp(prefixes[i], entry, strlen(prefixes[i])))
            return true;
    }

    /* Explicit sanitizer options allowlist (used by CI/tests) */
    static char const *const san_names[] = {
        "ASAN_OPTIONS", "UBSAN_OPTIONS", "TSAN_OPTIONS",
        "LSAN_OPTIONS", "MSAN_OPTIONS",  0};

    for (size_t i = 0; 0 != san_names[i]; i++) {

        if ((strlen(san_names[i]) == length) &&
            (0 == strncmp(san_names[i], entry, length)))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static char **environment_create(void) {

    size_t count = 0;

    while ((0 != environ) && (0 != environ[count]))
        count++;

    char **env = calloc(count + 1, sizeof(char *));

    if (0 == env)
        return 0;

    size_t used = 0;

    for (size_t i = 0; i < count; i++) {

        if (environment_allowed(environ[i]))
            env[used++] = environ[i];
    }

    return env;
}

/*****************************************************************************
                                 CHILD PROCESS
 ****************************************************************************/

#define MSG_PID 1
#define MSG_ERROR 2

typedef struct {

    int type;
    int value;

} message;

/*----------------------------------------------------------------------------*/

static void child_report(int fd, int type, int value) {

    message msg = {.type = type, .value = value};

    ssize_t r = 0;

    do {
        r = write(fd, &msg, sizeof(msg));
    } while ((-1 == r) && (EINTR == errno));
}

/*----------------------------------------------------------------------------*/

/* The process after the fork. This is one thread out of a process of
 * several threads: any lock (of malloc, of stdio, of the log) may be held by
 * a thread which does not exist here. Nothing but async-signal-safe syscalls
 * up to execve, and _exit instead of exit. */
static _Noreturn void child_run(char const *workdir, char const *binary,
                                char **argv, char **env, bool detach_process,
                                pid_t parent, int report_fd, long max_fd) {

    struct sigaction dfl = {0};
    dfl.sa_handler = SIG_DFL;
    sigemptyset(&dfl.sa_mask);

    for (int sig = 1; sig < NSIG; sig++)
        sigaction(sig, &dfl, 0);

    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, 0);

    if (detach_process) {

        if (0 > setsid()) {
            child_report(report_fd, MSG_ERROR, errno);
            _exit(127);
        }

        pid_t pid = fork();

        if (0 > pid) {
            child_report(report_fd, MSG_ERROR, errno);
            _exit(127);
        }

        if (0 < pid) {
            child_report(report_fd, MSG_PID, pid);
            _exit(0);
        }

        int null = open("/dev/null", O_RDWR);

        if (0 > null) {
            child_report(report_fd, MSG_ERROR, errno);
            _exit(127);
        }

        if (report_fd <= STDERR_FILENO) {
            int moved = fcntl(report_fd, F_DUPFD_CLOEXEC, 3);
            if (0 > moved) {
                child_report(report_fd, MSG_ERROR, errno);
                _exit(127);
            }
            close(report_fd);
            report_fd = moved;
        }

        dup2(null, STDIN_FILENO);
        dup2(null, STDOUT_FILENO);
        dup2(null, STDERR_FILENO);

        if (null > STDERR_FILENO)
            close(null);

    } else {

        if (!platform_child_end_with_parent(parent)) {
            child_report(report_fd, MSG_ERROR, ESRCH);
            _exit(127);
        }

        if (report_fd <= STDERR_FILENO) {
            int moved = fcntl(report_fd, F_DUPFD_CLOEXEC, 3);
            if (0 > moved) {
                child_report(report_fd, MSG_ERROR, errno);
                _exit(127);
            }
            close(report_fd);
            report_fd = moved;
        }
    }

    if (3 != report_fd) {

        if (0 > dup2(report_fd, 3)) {
            child_report(report_fd, MSG_ERROR, errno);
            _exit(127);
        }

        report_fd = 3;
    }

    if (0 > fcntl(report_fd, F_SETFD, FD_CLOEXEC)) {
        child_report(report_fd, MSG_ERROR, errno);
        _exit(127);
    }

    platform_child_close_fds(4, -1, max_fd);

    if (0 != chdir(workdir)) {
        child_report(report_fd, MSG_ERROR, errno);
        _exit(127);
    }

    execve(binary, argv, env);

    child_report(report_fd, MSG_ERROR, errno);
    _exit(127);
}

/*****************************************************************************
                                     SPAWN
 ****************************************************************************/

static pid_t wait_for(pid_t pid) {

    pid_t r = 0;

    do {
        r = waitpid(pid, 0, 0);
    } while ((-1 == r) && (EINTR == errno));

    return r;
}

/*----------------------------------------------------------------------------*/

int ov_os_spawn(char const *workdir, char const *binary,
                char const *const *arguments, bool detach_process) {

    int result = -OV_ERROR_CODE_UNKNOWN;

    char **argv = 0;
    char **env = 0;
    int fds[2] = {-1, -1};

    if ((0 == workdir) || (0 == binary) || (0 == arguments)) {
        ov_log_error("ov_os_spawn: Invalid argument");
        return -OV_ERROR_BAD_ARG;
    }

    // checked here, but executed within workdir: another file, or none
    if ('/' != binary[0]) {
        ov_log_error("ov_os_spawn: %s is no absolute path", binary);
        return -OV_ERROR_BAD_ARG;
    }

    if (!executable(binary)) {
        ov_log_error("ov_os_spawn: %s not found or not executable", binary);
        return -OV_ERROR_CODE_NOT_FOUND_ERROR;
    }

    pthread_once(&g_reaper_once, reaper_init);
    reap_children_safe();

    argv = argv_create(binary, arguments);
    env = environment_create();

    if ((0 == argv) || (0 == env))
        goto done;

    struct rlimit limit = {0};
    long max_fd = 65536;

    if ((0 == getrlimit(RLIMIT_NOFILE, &limit)) &&
        (RLIM_INFINITY != limit.rlim_cur) && (limit.rlim_cur > 0)) {
        max_fd = (limit.rlim_cur > 1048576) ? 1048576 : (long)limit.rlim_cur;
    }

    if (!platform_pipe_cloexec(fds))
        goto done;

    pid_t parent = getpid();

    sigset_t all;
    sigset_t old;
    sigfillset(&all);
    pthread_sigmask(SIG_SETMASK, &all, &old);

    platform_fork_lock();
    pid_t child = fork();

    if (0 == child) {

        close(fds[0]);
        child_run(workdir, binary, argv, env, detach_process, parent, fds[1],
                  max_fd);
    }

    int fork_errno = errno;
    platform_fork_unlock();
    pthread_sigmask(SIG_SETMASK, &old, 0);

    if (0 > child) {
        char errbuf[128] = {0};
        ov_log_error("ov_os_spawn: fork failed: %s",
                     ov_arch_strerror(fork_errno, errbuf, sizeof(errbuf)));
        goto done;
    }

    close(fds[1]);
    fds[1] = -1;

    pid_t pid = detach_process ? -1 : child;
    int error = 0;
    bool failed = false;

    while (true) {

        message msg = {0};

        ssize_t r = read(fds[0], &msg, sizeof(msg));

        if ((-1 == r) && (EINTR == errno))
            continue;

        /* The end: closed by the exec, the program runs. (Or the child was
         * killed before it, which looks the same: whoever waits for the pid
         * gets to know it as for a program which ended at once.) */
        if (0 == r)
            break;

        if (sizeof(msg) != (size_t)r) {
            failed = true;
            break;
        }

        if (MSG_PID == msg.type) {
            pid = msg.value;
        } else {
            failed = true;
            error = msg.value;
        }
    }

    if (detach_process) {

        wait_for(child);

        if (0 >= pid)
            failed = true;
    }

    if (failed) {

        if (!detach_process)
            wait_for(child);

        char errbuf[128] = {0};
        ov_log_error("ov_os_spawn: could not start %s in %s: %s", binary,
                     workdir,
                     (0 != error)
                         ? ov_arch_strerror(error, errbuf, sizeof(errbuf))
                         : "unknown");

        if ((ENOENT == error) || (EACCES == error) || (ENOTDIR == error))
            result = -OV_ERROR_CODE_NOT_FOUND_ERROR;

        goto done;
    }

    if (!detach_process)
        remember_child(pid);

    result = pid;

done:

    if (-1 != fds[0])
        close(fds[0]);

    if (-1 != fds[1])
        close(fds[1]);

    free(argv);
    free(env);

    return result;
}

#else

int ov_os_spawn(char const *workdir, char const *binary,
                char const *const *arguments, bool detach) {

    (void)workdir;
    (void)binary;
    (void)arguments;
    (void)detach;

    return -OV_ERROR_CODE_UNKNOWN;
}

/*----------------------------------------------------------------------------*/

bool ov_os_terminate(int pid, int sig) {

    (void)pid;
    (void)sig;

    return false;
}

#endif
