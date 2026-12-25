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
    @file           ov_os_test.c

    Tests of ov_os_spawn. The process which is started is this binary
    itself, called with --child: it writes down what it got from its
    parent.

    ------------------------------------------------------------------------
*/
#include <stdbool.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <unistd.h>

/* A process which ends with _exit() writes no coverage counters. Where a test
 * sets g_exit_writes_counters within a process it forked (never within the
 * test itself), the _exit() of ov_os.c becomes an exit(), so the paths of
 * child_run() which end the process show up in a coverage build. Whatever
 * else calls _exit() is not changed. */
static bool g_exit_writes_counters = false;

/* Set where a process forked here became nobody (from root) for a limit of
 * processes, see limit_processes(): it becomes root again at its exit() */
static bool g_exit_returns_to_root = false;

#define NOBODY_UID 65534

#if defined(__linux__) && !defined(_GNU_SOURCE)
/* declared by unistd.h with _GNU_SOURCE only, which the build does not set */
int setresuid(uid_t ruid, uid_t euid, uid_t suid);
#endif

#if defined(__linux__)
#include <sys/prctl.h>

/* Root again. A process which changed its user is not dumpable any more, a leak
 * check at the exit (LeakSanitizer) cannot look into it without CAP_SYS_PTRACE,
 * which a container does not have. */
static bool return_to_root(void) {

    return (0 == setresuid(0, 0, 0)) && (0 == prctl(PR_SET_DUMPABLE, 1, 0, 0, 0));
}
#endif

static _Noreturn void os_test_exit(int code) {

    if (g_exit_writes_counters) {

        /* (the counters are written to files) */
        struct rlimit files = {0};

        if ((0 == getrlimit(RLIMIT_NOFILE, &files)) && (files.rlim_cur < 64)) {
            files.rlim_cur = (files.rlim_max < 1024) ? files.rlim_max : 1024;
            setrlimit(RLIMIT_NOFILE, &files);
        }

        /* (a leak check at the exit, as of LeakSanitizer, starts a thread,
         * which a limit of processes does not allow) */
        struct rlimit nproc = {0};

        if ((0 == getrlimit(RLIMIT_NPROC, &nproc)) &&
            (nproc.rlim_cur < nproc.rlim_max)) {
            nproc.rlim_cur = nproc.rlim_max;
            setrlimit(RLIMIT_NPROC, &nproc);
        }

#if defined(__linux__)
        if (g_exit_returns_to_root)
            return_to_root();
#endif

        exit(code);
    }

    _exit(code);
}

#define _exit(code) os_test_exit(code)

#include "ov_os.c"
#include <ov_test/testrun.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <time.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <stdint.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <libproc.h>
#include <mach-o/dyld.h>
#include <sys/proc.h>
#define BIN_TRUE "/usr/bin/true"
#else
#define BIN_TRUE "/bin/true"
#endif

/*
 *      ------------------------------------------------------------------------
 *
 *      THE PROCESS STARTED                                            #CHILD
 *
 *      ------------------------------------------------------------------------
 */

static int child_main(int argc, char **argv) {

    /* The open file handles, before any is opened here */

    char fds[1024] = {0};

    for (int fd = 0; fd < 4096; fd++) {

        if (-1 == fcntl(fd, F_GETFD))
            continue;

        size_t used = strlen(fds);
        snprintf(fds + used, sizeof(fds) - used, "%i,", fd);
    }

    char tmp[PATH_MAX] = {0};
    snprintf(tmp, sizeof(tmp), "%s.tmp", argv[2]);

    FILE *f = fopen(tmp, "w");
    if (0 == f)
        return 2;

    char buffer[PATH_MAX] = {0};

    fprintf(f, "pid=%i\n", (int)getpid());
    fprintf(f, "ppid=%i\n", (int)getppid());
    fprintf(f, "sid=%i\n", (int)getsid(0));
    fprintf(f, "argc=%i\n", argc);

    for (int i = 0; i < argc; i++)
        fprintf(f, "argv%i=%s\n", i, argv[i]);

    fprintf(f, "cwd=%s\n", getcwd(buffer, sizeof(buffer)));
    fprintf(f, "fds=%s\n", fds);

    memset(buffer, 0, sizeof(buffer));
#if defined(__APPLE__)
    if (0 != fcntl(STDIN_FILENO, F_GETPATH, buffer))
        buffer[0] = 0;
#else
    if (0 > readlink("/proc/self/fd/0", buffer, sizeof(buffer) - 1))
        buffer[0] = 0;
#endif
    fprintf(f, "stdin=%s\n", buffer);

    struct sigaction sa = {0};
    sigaction(SIGPIPE, 0, &sa);
    fprintf(f, "sigpipe=%s\n", (SIG_IGN == sa.sa_handler) ? "ignored" : "default");

    sigset_t blocked;
    sigemptyset(&blocked);
    sigprocmask(SIG_SETMASK, 0, &blocked);
    fprintf(f, "sigusr1=%s\n",
            sigismember(&blocked, SIGUSR1) ? "blocked" : "open");

    fprintf(f, "secret=%s\n", getenv("SPAWN_TEST_SECRET") ? "yes" : "no");
    fprintf(f, "preload=%s\n", getenv("LD_PRELOAD") ? "yes" : "no");
    fprintf(f, "path=%s\n", getenv("PATH") ? "yes" : "no");
    fprintf(f, "openvocs=%s\n", getenv("OPENVOCS_SPAWN_TEST") ? "yes" : "no");

    fclose(f);

    if (0 != rename(tmp, argv[2]))
        return 4;

    // (ends if nobody ends it)
    for (int i = 0; i < 60; i++)
        sleep(1);

    return 0;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      HELPERS                                                        #HELPER
 *
 *      ------------------------------------------------------------------------
 */

static char g_self[PATH_MAX] = {0};
static char g_dir[PATH_MAX] = {0};

/*----------------------------------------------------------------------------*/

/* The report of the child, to be freed. 0 if there is none within 10s */
static char *report_read(char const *path) {

    for (int i = 0; i < 200; i++) {

        FILE *f = fopen(path, "r");

        if (0 != f) {

            char *content = calloc(1, 16384);
            size_t bytes = fread(content, 1, 16383, f);
            content[bytes] = 0;
            fclose(f);
            unlink(path);
            return content;
        }

        usleep(50000);
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

static bool report_has(char const *report, char const *line) {

    char search[PATH_MAX + 64] = {0};
    snprintf(search, sizeof(search), "%s\n", line);

    char const *found = strstr(report, search);

    return (0 != found) && ((found == report) || ('\n' == found[-1]));
}

/*----------------------------------------------------------------------------*/

static int report_number(char const *report, char const *key) {

    char search[64] = {0};
    snprintf(search, sizeof(search), "\n%s=", key);

    char const *found = strstr(report, search);

    if (0 == found) {

        // the first line
        if (0 != strncmp(report, search + 1, strlen(search) - 1))
            return -1;

        return atoi(report + strlen(search) - 1);
    }

    return atoi(found + strlen(search));
}

/*----------------------------------------------------------------------------*/

/* True as soon as there is no process pid any more, not even a zombie */
static bool process_gone(pid_t pid) {

    for (int i = 0; i < 200; i++) {

        if ((-1 == kill(pid, 0)) && (ESRCH == errno))
            return true;

        usleep(50000);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool is_zombie(pid_t pid) {

#if defined(__APPLE__)

    struct proc_bsdinfo info = {0};

    return ((int)sizeof(info) ==
            proc_pidinfo(pid, PROC_PIDTBSDINFO, 1, &info, sizeof(info))) &&
           (SZOMB == info.pbi_status);

#else

    char path[64] = {0};
    snprintf(path, sizeof(path), "/proc/%i/stat", (int)pid);

    FILE *f = fopen(path, "r");
    if (0 == f)
        return false;

    char line[1024] = {0};
    char *got = fgets(line, sizeof(line), f);
    fclose(f);

    if (0 == got)
        return false;

    // pid (name) state ...
    char *state = strrchr(line, ')');

    return (0 != state) && ('Z' == state[2]);

#endif
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int init(void) {

#if defined(__APPLE__)
    char self[PATH_MAX] = {0};
    uint32_t size = sizeof(self);
    testrun(0 == _NSGetExecutablePath(self, &size));
    testrun(0 != realpath(self, g_self));
#else
    ssize_t length = readlink("/proc/self/exe", g_self, sizeof(g_self) - 1);
    testrun(0 < length);
#endif

    char dir[] = "/tmp/ov_os_test_XXXXXX";
    testrun(0 != mkdtemp(dir));

    // (/tmp is a link on macOS)
    testrun(0 != realpath(dir, g_dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_arguments(void) {

    char const *args[] = {"x", 0};

    testrun(-OV_ERROR_BAD_ARG == ov_os_spawn(0, BIN_TRUE, args, false));
    testrun(-OV_ERROR_BAD_ARG == ov_os_spawn("/tmp", 0, args, false));
    testrun(-OV_ERROR_BAD_ARG == ov_os_spawn("/tmp", BIN_TRUE, 0, false));
    testrun(-OV_ERROR_BAD_ARG == ov_os_spawn("/tmp", "", args, false));
    testrun(-OV_ERROR_BAD_ARG == ov_os_spawn("/tmp", "bin/true", args, false));

    // no such binary
    testrun(-OV_ERROR_CODE_NOT_FOUND_ERROR ==
            ov_os_spawn("/tmp", "/bin/there_is_no_such_binary", args, false));

    // a directory is no binary (it is "executable")
    testrun(-OV_ERROR_CODE_NOT_FOUND_ERROR ==
            ov_os_spawn("/tmp", "/tmp", args, false));

    // a file which is not to be executed
    char path[PATH_MAX + 32] = {0};
    snprintf(path, sizeof(path), "%s/no_binary", g_dir);

    FILE *f = fopen(path, "w");
    testrun(0 != f);
    fprintf(f, "this is no program\n");
    fclose(f);

    testrun(0 == chmod(path, S_IRUSR | S_IWUSR));
    testrun(-OV_ERROR_CODE_NOT_FOUND_ERROR ==
            ov_os_spawn("/tmp", path, args, false));

    /* A file which is to be executed, but is no program: the execve
     * fails. This was a success with the PID of a process which was gone,
     * and left a zombie. */

    testrun(0 == chmod(path, S_IRWXU));

    testrun(-OV_ERROR_CODE_UNKNOWN == ov_os_spawn("/tmp", path, args, false));
    testrun(-OV_ERROR_CODE_UNKNOWN == ov_os_spawn("/tmp", path, args, true));

    // no child of ours is left
    testrun(-1 == waitpid(-1, 0, WNOHANG));
    testrun(ECHILD == errno);

    // the working dir does not exist
    testrun(-OV_ERROR_CODE_NOT_FOUND_ERROR ==
            ov_os_spawn("/tmp/there/is/no/such/dir", BIN_TRUE, args, false));
    testrun(-OV_ERROR_CODE_NOT_FOUND_ERROR ==
            ov_os_spawn("/tmp/there/is/no/such/dir", BIN_TRUE, args, true));

    testrun(-1 == waitpid(-1, 0, WNOHANG));
    testrun(ECHILD == errno);

    unlink(path);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* What a process must not get from us: files, sockets, signal state,
 * environment */
static int g_file = -1;
static int g_socket = -1;

static bool parent_state_set(void) {

    char path[PATH_MAX + 32] = {0};
    snprintf(path, sizeof(path), "%s/open_file", g_dir);

    // (both without close-on-exec)
    g_file = open(path, O_RDWR | O_CREAT, S_IRUSR | S_IWUSR);
    g_socket = socket(AF_INET, SOCK_STREAM, 0);

    signal(SIGPIPE, SIG_IGN);

    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGUSR1);
    sigprocmask(SIG_BLOCK, &set, 0);

    setenv("SPAWN_TEST_SECRET", "password", 1);
    setenv("OPENVOCS_SPAWN_TEST", "1", 1);

    return (0 < g_file) && (0 < g_socket);
}

/*----------------------------------------------------------------------------*/

static void parent_state_clear(void) {

    char path[PATH_MAX + 32] = {0};
    snprintf(path, sizeof(path), "%s/open_file", g_dir);
    unlink(path);

    close(g_file);
    close(g_socket);

    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGUSR1);
    sigprocmask(SIG_UNBLOCK, &set, 0);

    unsetenv("SPAWN_TEST_SECRET");
    unsetenv("OPENVOCS_SPAWN_TEST");
}

/*----------------------------------------------------------------------------*/

int test_spawn_attached(void) {

    char report_path[PATH_MAX + 32] = {0};
    snprintf(report_path, sizeof(report_path), "%s/report", g_dir);

    testrun(parent_state_set());

    char const *args[] = {"--child", report_path, "an argument", "", 0};

    int pid = ov_os_spawn(g_dir, g_self, args, false);
    testrun(0 < pid);

    char *report = report_read(report_path);
    testrun(0 != report);

    char line[2 * PATH_MAX] = {0};

    // it is our child
    testrun(pid == report_number(report, "pid"));
    testrun(getpid() == report_number(report, "ppid"));
    testrun(getsid(0) == report_number(report, "sid"));

    // the name of the binary and the arguments, all of them
    testrun(5 == report_number(report, "argc"));
    testrun(report_has(report, "argv0=ov_os_test.run"));
    testrun(report_has(report, "argv1=--child"));
    testrun(report_has(report, "argv3=an argument"));
    testrun(report_has(report, "argv4="));

    snprintf(line, sizeof(line), "cwd=%s", g_dir);
    testrun(report_has(report, line));

    // stdin, stdout and stderr, none of our files and sockets
    testrun(report_has(report, "fds=0,1,2,"));

    testrun(report_has(report, "sigpipe=default"));
    testrun(report_has(report, "sigusr1=open"));

    testrun(report_has(report, "secret=no"));
    testrun(report_has(report, "path=yes"));
    testrun(report_has(report, "openvocs=yes"));

    free(report);

    /* It ends, and nothing is left of it. Nobody asked for the state of
     * the processes, each one stayed as zombie. */

    testrun(0 == kill(pid, SIGTERM));
    testrun(process_gone(pid));

    // without arguments
    char const *none[] = {0};

    pid = ov_os_spawn(g_dir, BIN_TRUE, none, false);
    testrun(0 < pid);
    testrun(process_gone(pid));

    parent_state_clear();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_spawn_detached(void) {

    char report_path[PATH_MAX + 32] = {0};
    snprintf(report_path, sizeof(report_path), "%s/report", g_dir);

    testrun(parent_state_set());

    char const *args[] = {"--child", report_path, 0};

    int pid = ov_os_spawn(g_dir, g_self, args, true);
    testrun(0 < pid);

    char *report = report_read(report_path);
    testrun(0 != report);

    // the PID returned is the one of the process, which is not ours
    testrun(pid == report_number(report, "pid"));
    testrun(getpid() != report_number(report, "ppid"));
    testrun(getsid(0) != report_number(report, "sid"));
    testrun(pid != report_number(report, "sid"));

    testrun(3 == report_number(report, "argc"));
    testrun(report_has(report, "argv0=ov_os_test.run"));

    // no terminal, but stdin, stdout and stderr are there
    testrun(report_has(report, "fds=0,1,2,"));
    testrun(report_has(report, "stdin=/dev/null"));

    testrun(report_has(report, "sigpipe=default"));
    testrun(report_has(report, "sigusr1=open"));
    testrun(report_has(report, "secret=no"));

    free(report);

    // nothing of the start is left with us
    testrun(-1 == waitpid(-1, 0, WNOHANG));
    testrun(ECHILD == errno);

    testrun(0 == kill(pid, SIGTERM));
    testrun(process_gone(pid));

    parent_state_clear();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ends_with_parent(void) {

    char report_path[PATH_MAX + 32] = {0};
    snprintf(report_path, sizeof(report_path), "%s/report_parent", g_dir);

    char ready_path[PATH_MAX + 32] = {0};
    snprintf(ready_path, sizeof(ready_path), "%s/ready", g_dir);

    for (int detached = 0; detached < 2; detached++) {

        unlink(ready_path);

        /* A process which starts a process and ends */

        pid_t parent = fork();
        testrun(0 <= parent);

        if (0 == parent) {

            char const *args[] = {"--child", ready_path, 0};

            int pid = ov_os_spawn(g_dir, g_self, args, 0 != detached);

            // (wait for the report of the child, hand it on, end)
            for (int i = 0; (0 < pid) && (i < 200); i++) {

                if (0 == rename(ready_path, report_path))
                    break;

                usleep(50000);
            }

            _exit(0);
        }

        testrun(parent == waitpid(parent, 0, 0));

        char *report = report_read(report_path);
        testrun(0 != report);

        int pid = report_number(report, "pid");
        testrun(0 < pid);
        testrun(parent == report_number(report, "ppid") || (0 != detached));
        free(report);

        if (0 == detached) {

            // ends with its parent
            testrun(process_gone(pid));

        } else {

            // goes on
            usleep(300000);
            testrun(0 == kill(pid, 0));
            testrun(!is_zombie(pid));

            testrun(0 == kill(pid, SIGTERM));
            testrun(process_gone(pid));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_no_zombies(void) {

    /* Processes which are started again and again, as the mixers are */

    char const *none[] = {0};
    int pids[100] = {0};

    for (size_t i = 0; i < 100; i++) {

        pids[i] = ov_os_spawn("/", BIN_TRUE, none, 0 == (i % 2));
        testrun(0 < pids[i]);
    }

    for (size_t i = 0; i < 100; i++)
        testrun(process_gone(pids[i]));

    testrun(-1 == waitpid(-1, 0, WNOHANG));
    testrun(ECHILD == errno);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct spawner {
    int pids[10];
    uint64_t longest_usec;
    bool failed;
};

static void *spawn_thread(void *arg) {

    struct spawner *s = arg;
    char const *args[] = {"3", 0};

    for (size_t i = 0; i < 10; i++) {

        struct timespec start = {0};
        struct timespec end = {0};

        clock_gettime(CLOCK_MONOTONIC, &start);
        s->pids[i] = ov_os_spawn("/", "/bin/sleep", args, false);
        clock_gettime(CLOCK_MONOTONIC, &end);

        if (0 >= s->pids[i])
            s->failed = true;

        uint64_t usec = (uint64_t)(end.tv_sec - start.tv_sec) * 1000000 +
                        (end.tv_nsec - start.tv_nsec) / 1000;

        if (usec > s->longest_usec)
            s->longest_usec = usec;
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

int test_concurrent_spawns(void) {

    /* Spawns from several threads. The pipe to report through was made
     * close-on-exec after it was created: a process started by another
     * thread in between got its end to write to, and the spawn waited
     * until that process (sleep 3) ended. */

    struct spawner spawners[4] = {0};
    pthread_t threads[4];

    for (size_t i = 0; i < 4; i++)
        testrun(0 == pthread_create(&threads[i], 0, spawn_thread, &spawners[i]));

    for (size_t i = 0; i < 4; i++)
        testrun(0 == pthread_join(threads[i], 0));

    for (size_t i = 0; i < 4; i++) {

        testrun(!spawners[i].failed);

        // (a blocked spawn waits for 3 s)
        testrun(spawners[i].longest_usec < 2 * 1000 * 1000);

        for (size_t k = 0; k < 10; k++)
            kill(spawners[i].pids[k], SIGTERM);

        for (size_t k = 0; k < 10; k++)
            testrun(process_gone(spawners[i].pids[k]));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_argv_and_environment(void) {

    /* The name of the program is the last part of its path */
    char const *args[] = {"one", "", "three", 0};

    char **argv = argv_create("/usr/bin/true", args);
    testrun(0 != argv);
    testrun(0 == strcmp(argv[0], "true"));
    testrun(argv[1] == args[0]);
    testrun(argv[2] == args[1]);
    testrun(argv[3] == args[2]);
    testrun(0 == argv[4]);
    free(argv);

    /* ... or all of it, if there is no directory */
    char const *none[] = {0};

    argv = argv_create("true", none);
    testrun(0 != argv);
    testrun(0 == strcmp(argv[0], "true"));
    testrun(0 == argv[1]);
    free(argv);

    argv = argv_create("relative/", none);
    testrun(0 != argv);
    testrun(0 == strcmp(argv[0], ""));
    free(argv);

    /* What is handed on to a process */
    testrun(environment_allowed("PATH=/bin"));
    testrun(environment_allowed("HOME="));
    testrun(environment_allowed("TMPDIR=/tmp"));
    testrun(environment_allowed("LC_ALL=C"));
    testrun(environment_allowed("OPENVOCS_X=1"));
    testrun(environment_allowed("OV_X=1"));
    testrun(environment_allowed("ASAN_OPTIONS=x"));
    testrun(environment_allowed("MSAN_OPTIONS=x"));

    /* ... and what is not */
    testrun(!environment_allowed("PATH"));
    testrun(!environment_allowed(""));
    testrun(!environment_allowed("=x"));
    testrun(!environment_allowed("PATHS=/bin"));
    testrun(!environment_allowed("PAT=/bin"));
    testrun(!environment_allowed("NOTIFY_SOCKET=/run/x"));
    testrun(!environment_allowed("LD_PRELOAD=/tmp/evil.so"));
    testrun(!environment_allowed("LD_LIBRARY_PATH=/tmp/evil"));
    testrun(!environment_allowed("DYLD_INSERT_LIBRARIES=/tmp/evil.dylib"));
    testrun(!environment_allowed("DYLD_LIBRARY_PATH=/tmp/evil"));
    testrun(!environment_allowed("LD_LIBRARY_PATHS=/tmp"));
    testrun(!environment_allowed("ASAN_OPTIONS_X=x"));
    testrun(!environment_allowed("XASAN_OPTIONS=x"));
    testrun(!environment_allowed("PASSWORD=LC_ALL=C"));

    /* The environment handed on holds the entries allowed only, as they
     * are */
    testrun(0 == setenv("SPAWN_TEST_SECRET", "password", 1));
    testrun(0 == setenv("OPENVOCS_SPAWN_TEST", "1", 1));

    char **env = environment_create();
    testrun(0 != env);

    bool openvocs = false;

    for (size_t i = 0; 0 != env[i]; i++) {

        testrun(environment_allowed(env[i]));
        testrun(0 != strncmp(env[i], "SPAWN_TEST_SECRET=", 18));

        if (0 == strcmp(env[i], "OPENVOCS_SPAWN_TEST=1"))
            openvocs = true;
    }

    testrun(openvocs);
    free(env);

    unsetenv("SPAWN_TEST_SECRET");
    unsetenv("OPENVOCS_SPAWN_TEST");

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A process of ours which waits to be ended, 0 if there is none */
static pid_t waiting_child(void) {

    fflush(stdout);
    fflush(stderr);

    pid_t pid = fork();

    if (0 == pid) {

        for (;;)
            pause();
    }

    return (0 < pid) ? pid : 0;
}

/*----------------------------------------------------------------------------*/

/* Ended, and its state there for waitpid: checked without reaping it
 * (WNOWAIT). A zombie is no proof for the latter: the main thread of a
 * process with more threads shows as zombie as soon as it ended itself,
 * waitpid() reports it only when the last thread ended (a child of a
 * process under ThreadSanitizer has its background thread). */
static bool ended_waitable(pid_t pid) {

    siginfo_t info = {0};

    return (0 == waitid(P_PID, (id_t)pid, &info,
                        WEXITED | WNOHANG | WNOWAIT)) &&
           (pid == info.si_pid);
}

/* Ended, and not asked for by anybody yet */
static bool becomes_zombie(pid_t pid) {

    for (int i = 0; i < 2000; i++) {

        if (is_zombie(pid) && ended_waitable(pid))
            return true;

        usleep(1000);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static size_t children_remembered(void) {

    size_t count = 0;

    for (size_t i = 0; i < MAX_CHILDREN; i++) {
        if (0 != atomic_load(&g_children[i]))
            count++;
    }

    return count;
}

/*----------------------------------------------------------------------------*/

int test_reap_children(void) {

    /* (nothing is left of the tests before) */
    testrun(0 == children_remembered());

    /* SIGCHLD is held back: whatever is reaped, is reaped by the calls of
     * this test */
    sigset_t chld;
    sigset_t old;
    sigemptyset(&chld);
    sigaddset(&chld, SIGCHLD);
    testrun(0 == pthread_sigmask(SIG_BLOCK, &chld, &old));

    /* 1. A process which runs is kept, one which ended is reaped and
     *    forgotten */
    pid_t pid = waiting_child();
    testrun(0 < pid);

    atomic_store(&g_children[5], (uint64_t)(uint32_t)pid);

    reap_children();
    testrun((uint64_t)(uint32_t)pid == atomic_load(&g_children[5]));
    reap_children_safe();
    testrun((uint64_t)(uint32_t)pid == atomic_load(&g_children[5]));
    testrun(0 == kill(pid, 0));

    testrun(0 == kill(pid, SIGKILL));
    testrun(becomes_zombie(pid));

    errno = EPROTO;
    reap_children();
    testrun(EPROTO == errno);
    testrun(0 == atomic_load(&g_children[5]));

    // no zombie, no process
    testrun(-1 == kill(pid, 0));
    testrun(ESRCH == errno);
    testrun(-1 == waitpid(pid, 0, WNOHANG));
    testrun(ECHILD == errno);

    /* 2. A slot somebody else works on is left alone, but for the note to
     *    look again: the process is not reaped here */
    pid = waiting_child();
    testrun(0 < pid);
    testrun(0 == kill(pid, SIGKILL));
    testrun(becomes_zombie(pid));

    const uint64_t claimed = ((uint64_t)(uint32_t)pid) | CHILD_CLAIMED;
    atomic_store(&g_children[7], claimed);

    reap_children();
    testrun((claimed | CHILD_RECHECK) == atomic_load(&g_children[7]));
    testrun(is_zombie(pid));

    reap_children();
    testrun((claimed | CHILD_RECHECK) == atomic_load(&g_children[7]));
    testrun(is_zombie(pid));

    // released: reaped
    atomic_store(&g_children[7], (uint64_t)(uint32_t)pid);
    reap_children();
    testrun(0 == atomic_load(&g_children[7]));
    testrun(-1 == waitpid(pid, 0, WNOHANG));
    testrun(ECHILD == errno);

    /* 3. A process which is not ours (any more) is forgotten */
    atomic_store(&g_children[9], (uint64_t)(uint32_t)getppid());
    reap_children();
    testrun(0 == atomic_load(&g_children[9]));
    testrun(0 == kill(getppid(), 0));

    /* 4. Something which is no PID is not waited for (-1 were "any child")
     */
    pid = waiting_child();
    testrun(0 < pid);
    testrun(0 == kill(pid, SIGKILL));
    testrun(becomes_zombie(pid));

    atomic_store(&g_children[11], (uint64_t)(uint32_t)-1);
    reap_children();
    testrun((uint64_t)(uint32_t)-1 == atomic_load(&g_children[11]));
    testrun(is_zombie(pid));
    atomic_store(&g_children[11], 0);

    /* 5. Remembered after it ended: reaped at once. Nothing is remembered
     *    for an error. */
    remember_child(0);
    remember_child(-1);
    testrun(0 == children_remembered());

    remember_child(pid);
    testrun(0 == children_remembered());
    testrun(-1 == waitpid(pid, 0, WNOHANG));
    testrun(ECHILD == errno);

    /* 6. All slots are in use: a further process is not remembered, the
     *    ones remembered are kept */
    pid_t running = waiting_child();
    testrun(0 < running);

    for (size_t i = 0; i < MAX_CHILDREN; i++)
        atomic_store(&g_children[i], (uint64_t)(uint32_t)running);

    pid = waiting_child();
    testrun(0 < pid);

    remember_child(pid);

    for (size_t i = 0; i < MAX_CHILDREN; i++)
        testrun((uint64_t)(uint32_t)running == atomic_load(&g_children[i]));

    for (size_t i = 1; i < MAX_CHILDREN; i++)
        atomic_store(&g_children[i], 0);

    // a slot is free again: remembered, and reaped as soon as it ended
    remember_child(pid);
    testrun((uint64_t)(uint32_t)pid == atomic_load(&g_children[1]));
    testrun(2 == children_remembered());

    testrun(0 == kill(pid, SIGKILL));
    testrun(0 == kill(running, SIGKILL));
    testrun(becomes_zombie(pid));
    testrun(becomes_zombie(running));

    reap_children_safe();
    testrun(0 == children_remembered());

    testrun(-1 == waitpid(-1, 0, WNOHANG));
    testrun(ECHILD == errno);

    testrun(0 == pthread_sigmask(SIG_SETMASK, &old, 0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void foreign_sigchld(int sig) { (void)sig; }

static void foreign_sigchld_info(int sig, siginfo_t *info, void *context) {

    (void)sig;
    (void)info;
    (void)context;
}

int test_reaper_init(void) {

    struct sigaction saved = {0};
    testrun(0 == sigaction(SIGCHLD, 0, &saved));

    struct sigaction current = {0};

    /* Nobody handles SIGCHLD: we do */
    struct sigaction action = {0};
    action.sa_handler = SIG_DFL;
    sigemptyset(&action.sa_mask);
    testrun(0 == sigaction(SIGCHLD, &action, 0));

    reaper_init();
    testrun(0 == sigaction(SIGCHLD, 0, &current));
    testrun(on_sigchld == current.sa_handler);
    testrun(0 != (current.sa_flags & SA_RESTART));
    testrun(0 != (current.sa_flags & SA_NOCLDSTOP));
    testrun(0 == (current.sa_flags & SA_SIGINFO));

    /* The handler reaps what is remembered */
    pid_t pid = waiting_child();
    testrun(0 < pid);
    atomic_store(&g_children[3], (uint64_t)(uint32_t)pid);
    testrun(0 == kill(pid, SIGKILL));

    for (int i = 0; (i < 2000) && (0 != atomic_load(&g_children[3])); i++)
        usleep(1000);

    testrun(0 == atomic_load(&g_children[3]));
    testrun(-1 == waitpid(pid, 0, WNOHANG));
    testrun(ECHILD == errno);

    /* Somebody else handles SIGCHLD: left alone */
    action.sa_handler = foreign_sigchld;
    testrun(0 == sigaction(SIGCHLD, &action, 0));

    reaper_init();
    testrun(0 == sigaction(SIGCHLD, 0, &current));
    testrun(foreign_sigchld == current.sa_handler);

    action.sa_handler = 0;
    action.sa_sigaction = foreign_sigchld_info;
    action.sa_flags = SA_SIGINFO;
    testrun(0 == sigaction(SIGCHLD, &action, 0));

    reaper_init();
    testrun(0 == sigaction(SIGCHLD, 0, &current));
    testrun(foreign_sigchld_info == current.sa_sigaction);
    testrun(0 != (current.sa_flags & SA_SIGINFO));

    /* ... a process is reaped with the next spawn then */
    pid = waiting_child();
    testrun(0 < pid);
    atomic_store(&g_children[3], (uint64_t)(uint32_t)pid);
    testrun(0 == kill(pid, SIGKILL));
    testrun(becomes_zombie(pid));
    testrun((uint64_t)(uint32_t)pid == atomic_load(&g_children[3]));

    char const *none[] = {0};
    int spawned = ov_os_spawn("/", BIN_TRUE, none, true);
    testrun(0 < spawned);
    testrun(0 == atomic_load(&g_children[3]));
    testrun(-1 == waitpid(pid, 0, WNOHANG));
    testrun(ECHILD == errno);
    testrun(process_gone(spawned));

    /* SIGCHLD is ignored: left alone as well */
    action.sa_sigaction = 0;
    action.sa_handler = SIG_IGN;
    action.sa_flags = 0;
    testrun(0 == sigaction(SIGCHLD, &action, 0));

    reaper_init();
    testrun(0 == sigaction(SIGCHLD, 0, &current));
    testrun(SIG_IGN == current.sa_handler);

    testrun(0 == sigaction(SIGCHLD, &saved, 0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Runs within a process of its own, whose stdin and stdout are closed: the
 * pipe the process started reports through gets their numbers. Returns 0 if
 * the process was started as it has to be, the number of the check which
 * failed otherwise. */
static int spawn_without_stdio(bool detached, char const *report_path) {

    close(STDIN_FILENO);
    close(STDOUT_FILENO);

    char const *args[] = {"--child", report_path, 0};

    int pid = ov_os_spawn(g_dir, g_self, args, detached);

    if (0 >= pid)
        return 10;

    // (the pipe is closed again)
    if ((-1 != fcntl(STDIN_FILENO, F_GETFD)) ||
        (-1 != fcntl(STDOUT_FILENO, F_GETFD)))
        return 11;

    char *report = report_read(report_path);

    if (0 == report) {
        kill(pid, SIGKILL);
        return 12;
    }

    int result = 0;

    if (pid != report_number(report, "pid"))
        result = 13;

    else if (3 != report_number(report, "argc"))
        result = 14;

    else if (!report_has(report, "argv0=ov_os_test.run"))
        result = 15;

    /* Detached there is /dev/null. Attached it gets what we have: stderr,
     * and nothing of the pipe. */
    else if (!report_has(report, detached ? "fds=0,1,2," : "fds=2,"))
        result = 16;

    else if (detached && !report_has(report, "stdin=/dev/null"))
        result = 17;

    else if (detached == (getpid() == report_number(report, "ppid")))
        result = 18;

    free(report);

    if (0 != kill(pid, SIGTERM))
        return 19;

    if (!process_gone(pid))
        return 20;

    return result;
}

/*----------------------------------------------------------------------------*/

int test_spawn_without_stdio(void) {

    char report_path[PATH_MAX + 32] = {0};
    snprintf(report_path, sizeof(report_path), "%s/report_stdio", g_dir);

    for (int detached = 0; detached < 2; detached++) {

        fflush(stdout);
        fflush(stderr);

        pid_t helper = fork();
        testrun(0 <= helper);

        if (0 == helper)
            _exit(spawn_without_stdio(0 != detached, report_path));

        int status = 0;
        testrun(helper == waitpid(helper, &status, 0));
        testrun(WIFEXITED(status));

        if (0 != WEXITSTATUS(status))
            fprintf(stderr, "spawn_without_stdio(%i): check %i failed\n",
                    detached, WEXITSTATUS(status));

        testrun(0 == WEXITSTATUS(status));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* No further process is allowed to the user of this process (RLIMIT_NPROC of
 * 1). The limit does not hold for root: as root the real and effective user
 * become nobody for the time of the limit, the saved one stays root to return
 * to. Where that is not possible, limit_processes() returns 1. */
typedef struct {

    rlim_t soft;
    bool was_root;

} process_limit;

static int limit_processes(process_limit *limit) {

    struct rlimit nproc = {0};

    if (0 != getrlimit(RLIMIT_NPROC, &nproc))
        return -1;

    limit->soft = nproc.rlim_cur;
    limit->was_root = (0 == geteuid());

    if (limit->was_root) {

#if defined(__linux__)
        if (0 != setresuid(NOBODY_UID, NOBODY_UID, 0))
            return -1;
#else
        return 1;
#endif
    }

    nproc.rlim_cur = 1;

    if (0 != setrlimit(RLIMIT_NPROC, &nproc))
        return -1;

    return 0;
}

static bool unlimit_processes(process_limit *limit) {

    struct rlimit nproc = {0};

    if (0 != getrlimit(RLIMIT_NPROC, &nproc))
        return false;

    nproc.rlim_cur = limit->soft;

    if (0 != setrlimit(RLIMIT_NPROC, &nproc))
        return false;

#if defined(__linux__)
    if (limit->was_root && !return_to_root())
        return false;
#endif

    return true;
}

/* Within a process which is not allowed to start a further one */
static int spawn_without_process(bool detached) {

    char const *none[] = {0};
    int fds[2] = {-1, -1};
    int again[2] = {-1, -1};

    if (0 != pipe(fds))
        return 11;
    close(fds[0]);
    close(fds[1]);

    int r = ov_os_spawn("/", BIN_TRUE, none, detached);

    if (-OV_ERROR_CODE_UNKNOWN != r)
        return 12;

    // nothing was started, nothing is open or blocked
    if ((-1 != waitpid(-1, 0, WNOHANG)) || (ECHILD != errno))
        return 13;

    if (0 != children_remembered())
        return 14;

    sigset_t blocked;
    sigemptyset(&blocked);
    pthread_sigmask(SIG_SETMASK, 0, &blocked);

    if (sigismember(&blocked, SIGTERM))
        return 15;

    if (0 != pipe(again))
        return 16;

    r = ((fds[0] == again[0]) && (fds[1] == again[1])) ? 0 : 17;

    close(again[0]);
    close(again[1]);

    return r;
}

/*----------------------------------------------------------------------------*/

int test_spawn_fork_fails(void) {

    /* A process which is not allowed to open a file, and to start a further
     * process then. It ends with exit(): a coverage build writes its
     * counters then. */

    for (int detached = 0; detached < 2; detached++) {

        fflush(stdout);
        fflush(stderr);

        pid_t helper = fork();
        testrun(0 <= helper);

        if (0 == helper) {

            char const *none[] = {0};
            int r = 0;

            /* 1. Not allowed to open a file: there is no pipe for the
             *    report of the process */
            struct rlimit files = {0};

            if (0 != getrlimit(RLIMIT_NOFILE, &files))
                exit(2);

            const rlim_t soft = files.rlim_cur;
            files.rlim_cur = 0;

            if (0 != setrlimit(RLIMIT_NOFILE, &files))
                exit(3);

            r = ov_os_spawn("/", BIN_TRUE, none, 0 != detached);

            files.rlim_cur = soft;

            if (0 != setrlimit(RLIMIT_NOFILE, &files))
                exit(4);

            if (-OV_ERROR_CODE_UNKNOWN != r)
                exit(5);

            if ((-1 != waitpid(-1, 0, WNOHANG)) || (ECHILD != errno))
                exit(6);

            // with files allowed again it is started
            r = ov_os_spawn("/", BIN_TRUE, none, 0 != detached);

            if (0 >= r)
                exit(7);

            if (!process_gone(r))
                exit(8);

            /* 2. Not allowed to start a further process */
            process_limit limit = {0};

            r = limit_processes(&limit);

            if (1 == r) {
                fprintf(stderr, "spawn with fork failing: no process limit "
                                "as root here, check skipped\n");
                exit(0);
            }

            if (0 != r)
                exit(9);

            r = spawn_without_process(0 != detached);

            /* (allowed again before the exit: a leak check at the exit,
             * as of LeakSanitizer, starts a thread) */
            if (!unlimit_processes(&limit))
                exit(10);

            exit(r);
        }

        int status = 0;
        testrun(helper == waitpid(helper, &status, 0));
        testrun(WIFEXITED(status));

        if (0 != WEXITSTATUS(status))
            fprintf(stderr, "spawn with fork failing (%i): check %i failed\n",
                    detached, WEXITSTATUS(status));

        testrun(0 == WEXITSTATUS(status));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* child_run() called within a process forked here, which is prepared by
 * `prepare` before (it may change the handle of the report and the parent
 * handed over). */
typedef struct {

    message msgs[4];
    size_t count;
    bool garbage;
    int status;

} child_result;

static bool child_run_result(void (*prepare)(int *report_fd, pid_t *parent),
                             char const *workdir, bool detach,
                             child_result *result) {

    memset(result, 0, sizeof(*result));

    int report[2] = {-1, -1};
    int alive[2] = {-1, -1};

    if ((0 != pipe(report)) || (0 != pipe(alive)))
        return false;

    fflush(stdout);
    fflush(stderr);

    pid_t helper = fork();

    if (0 > helper)
        return false;

    if (0 == helper) {

        g_exit_writes_counters = true;

        close(report[0]);
        close(alive[0]);

        static char *argv[] = {"true", 0};
        static char *env[] = {0};

        int report_fd = report[1];
        pid_t parent = getppid();

        if (0 != prepare)
            prepare(&report_fd, &parent);

        child_run(workdir, BIN_TRUE, argv, env, detach, parent, report_fd,
                  1024);
    }

    close(report[1]);
    close(alive[1]);

    while (true) {

        message msg = {0};
        ssize_t r = read(report[0], &msg, sizeof(msg));

        if ((-1 == r) && (EINTR == errno))
            continue;

        if (0 >= r)
            break;

        if ((sizeof(msg) != (size_t)r) || (4 <= result->count)) {
            result->garbage = true;
            break;
        }

        result->msgs[result->count++] = msg;
    }

    /* Whatever was started there is gone as soon as nobody holds the pipe */
    char byte = 0;
    ssize_t r = 0;

    do {
        r = read(alive[0], &byte, 1);
    } while ((-1 == r) && (EINTR == errno));

    close(report[0]);
    close(alive[0]);

    pid_t waited = 0;

    do {
        waited = waitpid(helper, &result->status, 0);
    } while ((-1 == waited) && (EINTR == errno));

    return (0 == r) && (helper == waited) && !result->garbage;
}

/*----------------------------------------------------------------------------*/

/* The value of the one message of this type, -1 if there is none or several
 * (both processes of a detached start write, in any order) */
static int child_result_value(child_result const *result, int type) {

    int value = -1;
    size_t found = 0;

    for (size_t i = 0; i < result->count; i++) {

        if (type != result->msgs[i].type)
            continue;

        value = result->msgs[i].value;
        found++;
    }

    return (1 == found) ? value : -1;
}

/*----------------------------------------------------------------------------*/

static void prepare_wrong_parent(int *report_fd, pid_t *parent) {

    (void)report_fd;
    *parent = getpid();
}

/* The report is to be written to stdin, which is closed */
static void prepare_report_stdin_closed(int *report_fd, pid_t *parent) {

    (void)parent;
    close(STDIN_FILENO);
    *report_fd = STDIN_FILENO;
}

/* The report is to be written to a handle beyond 3, which is closed */
static void prepare_report_closed(int *report_fd, pid_t *parent) {

    (void)parent;
    int fd = fcntl(*report_fd, F_DUPFD, 20);
    close(fd);
    *report_fd = fd;
}

/* The report is to be written to 3, which is closed */
static void prepare_report_3_closed(int *report_fd, pid_t *parent) {

    (void)parent;
    close(3);
    *report_fd = 3;
}

/* The leader of a group of processes cannot start a session */
static void prepare_group_leader(int *report_fd, pid_t *parent) {

    (void)report_fd;
    (void)parent;
    setpgid(0, 0);
}

static void prepare_no_process_allowed(int *report_fd, pid_t *parent) {

    (void)report_fd;
    (void)parent;

    /* (allowed again at the exit, see os_test_exit()) */
    process_limit limit = {0};

    if (0 == limit_processes(&limit))
        g_exit_returns_to_root = limit.was_root;
}

static void prepare_no_file_allowed(int *report_fd, pid_t *parent) {

    (void)report_fd;
    (void)parent;

    struct rlimit limit = {0};
    getrlimit(RLIMIT_NOFILE, &limit);
    limit.rlim_cur = 0;
    setrlimit(RLIMIT_NOFILE, &limit);
}

/* stdin and stdout are closed, the report is to be written to stdout:
 * /dev/null becomes stdin, stdout is closed still */
static void prepare_report_stdout_closed(int *report_fd, pid_t *parent) {

    (void)parent;
    close(STDIN_FILENO);
    close(STDOUT_FILENO);
    *report_fd = STDOUT_FILENO;
}

/*----------------------------------------------------------------------------*/

int test_child_run_errors(void) {

    /* What the process does after the fork if it cannot go on: the reason is
     * reported through the pipe (if there is one to write to), the process
     * ends with 127 and nothing is executed. */

    child_result res = {0};

    /* 1. Attached: the parent is not the one which forked */
    testrun(child_run_result(prepare_wrong_parent, "/", false, &res));
    testrun(1 == res.count);
    testrun(MSG_ERROR == res.msgs[0].type);
    testrun(ESRCH == res.msgs[0].value);
    testrun(WIFEXITED(res.status));
    testrun(127 == WEXITSTATUS(res.status));

    /* 2. Attached: the handle of the report is one of stdin .. stderr, but
     *    not open: it cannot be moved away */
    testrun(child_run_result(prepare_report_stdin_closed, "/", false, &res));
    testrun(0 == res.count);
    testrun(WIFEXITED(res.status));
    testrun(127 == WEXITSTATUS(res.status));

    /* 3. The handle of the report is not open: it cannot become 3 */
    testrun(child_run_result(prepare_report_closed, "/", false, &res));
    testrun(0 == res.count);
    testrun(WIFEXITED(res.status));
    testrun(127 == WEXITSTATUS(res.status));

    /* 4. The handle of the report is 3, but not open: it cannot be set to
     *    close with the execve */
    testrun(child_run_result(prepare_report_3_closed, "/", false, &res));
    testrun(0 == res.count);
    testrun(WIFEXITED(res.status));
    testrun(127 == WEXITSTATUS(res.status));

    /* 5. The working dir does not exist: reported with its reason */
    testrun(child_run_result(0, "/tmp/there/is/no/such/dir", false, &res));
    testrun(1 == res.count);
    testrun(MSG_ERROR == res.msgs[0].type);
    testrun(ENOENT == res.msgs[0].value);
    testrun(WIFEXITED(res.status));
    testrun(127 == WEXITSTATUS(res.status));

    // ... no dir at all
    testrun(child_run_result(0, BIN_TRUE, false, &res));
    testrun(1 == res.count);
    testrun(MSG_ERROR == res.msgs[0].type);
    testrun(ENOTDIR == res.msgs[0].value);
    testrun(127 == WEXITSTATUS(res.status));

    /* 6. Detached: the process cannot start a session */
    testrun(child_run_result(prepare_group_leader, "/", true, &res));
    testrun(1 == res.count);
    testrun(MSG_ERROR == res.msgs[0].type);
    testrun(EPERM == res.msgs[0].value);
    testrun(WIFEXITED(res.status));
    testrun(127 == WEXITSTATUS(res.status));

    /* 7. Detached: the process in between reports the PID of the one it
     *    forked and ends with 0, the forked one reports why it failed */
    testrun(child_run_result(0, "/tmp/there/is/no/such/dir", true, &res));
    testrun(2 == res.count);
    testrun(1 < child_result_value(&res, MSG_PID));
    testrun(getpid() != child_result_value(&res, MSG_PID));
    testrun(ENOENT == child_result_value(&res, MSG_ERROR));
    testrun(WIFEXITED(res.status));
    testrun(0 == WEXITSTATUS(res.status));

    // (it ended, and was no child of ours)
    testrun(process_gone(child_result_value(&res, MSG_PID)));

    /* 8. Detached: stdin .. stderr cannot be opened */
    testrun(child_run_result(prepare_no_file_allowed, "/", true, &res));
    testrun(2 == res.count);
    testrun(1 < child_result_value(&res, MSG_PID));
    testrun(EMFILE == child_result_value(&res, MSG_ERROR));
    testrun(WIFEXITED(res.status));
    testrun(0 == WEXITSTATUS(res.status));
    testrun(process_gone(child_result_value(&res, MSG_PID)));

    /* 9. Detached: the handle of the report is one of stdin .. stderr, but
     *    not open. There is nothing to report through, the process in
     *    between ends as ever. */
    testrun(child_run_result(prepare_report_stdout_closed, "/", true, &res));
    testrun(0 == res.count);
    testrun(WIFEXITED(res.status));
    testrun(0 == WEXITSTATUS(res.status));

    /* 10. Detached: no further process is allowed (root is allowed any: as
     *     root the process becomes nobody for it, see limit_processes(),
     *     which is possible on Linux only) */
#if !defined(__linux__)
    if (0 == geteuid())
        fprintf(stderr, "child_run errors: no process limit as root here, "
                        "check 10 skipped\n");
    else
#endif
    {

        testrun(
            child_run_result(prepare_no_process_allowed, "/", true, &res));
        testrun(1 == res.count);
        testrun(MSG_ERROR == res.msgs[0].type);
        testrun(EAGAIN == res.msgs[0].value);
        testrun(WIFEXITED(res.status));
        testrun(127 == WEXITSTATUS(res.status));
    }

    // no child of ours is left
    testrun(-1 == waitpid(-1, 0, WNOHANG));
    testrun(ECHILD == errno);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_spawn_huge_file_limit(void) {

    /* More files allowed than are ever closed one by one: the process is
     * started as ever. Within a process of its own, which ends with exit():
     * a coverage build writes its counters then. */

    for (int detached = 0; detached < 2; detached++) {

        fflush(stdout);
        fflush(stderr);

        pid_t helper = fork();
        testrun(0 <= helper);

        if (0 == helper) {

            struct rlimit files = {0};

            if (0 != getrlimit(RLIMIT_NOFILE, &files))
                exit(2);

            files.rlim_cur = 2 * 1048576;

            // (not allowed everywhere: nothing to be tested then)
            if (0 != setrlimit(RLIMIT_NOFILE, &files))
                exit(0);

            char report_path[PATH_MAX + 32] = {0};
            snprintf(report_path, sizeof(report_path), "%s/report_limit",
                     g_dir);

            char const *args[] = {"--child", report_path, 0};

            int pid = ov_os_spawn(g_dir, g_self, args, 0 != detached);

            if (0 >= pid)
                exit(3);

            char *report = report_read(report_path);

            if (0 == report) {
                kill(pid, SIGKILL);
                exit(4);
            }

            int result = 0;

            if (pid != report_number(report, "pid"))
                result = 5;

            // nothing but stdin, stdout, stderr is open there
            else if (!report_has(report, "fds=0,1,2,"))
                result = 6;

            free(report);

            if (0 != kill(pid, SIGTERM))
                exit(7);

            if (!process_gone(pid))
                exit(8);

            exit(result);
        }

        int status = 0;
        testrun(helper == waitpid(helper, &status, 0));
        testrun(WIFEXITED(status));

        if (0 != WEXITSTATUS(status))
            fprintf(stderr, "spawn with huge file limit (%i): check %i failed\n",
                    detached, WEXITSTATUS(status));

        testrun(0 == WEXITSTATUS(status));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static _Atomic bool g_owner_stop = false;
static _Atomic uint64_t g_owner_rounds = 0;

/* The owner of slot 13: clears the note to look again, over and over */
static void *slot_owner(void *arg) {

    const uint64_t claimed = *(uint64_t *)arg;

    while (!atomic_load(&g_owner_stop)) {
        atomic_store(&g_children[13], claimed);
        atomic_fetch_add(&g_owner_rounds, 1);
    }

    return 0;
}

/* Somebody else who looks at the slots at the same time (as SIGCHLD does
 * within any thread) */
static void *slot_reaper(void *arg) {

    (void)arg;

    while (!atomic_load(&g_owner_stop))
        reap_children();

    return 0;
}

int test_reap_children_claimed_concurrently(void) {

    /* A slot whose owner works on it while we look at it: it is never taken
     * over, the process is not reaped, and the note to look again is left
     * whenever the owner does not clear it any more. */

    testrun(0 == children_remembered());

    sigset_t chld;
    sigset_t old;
    sigemptyset(&chld);
    sigaddset(&chld, SIGCHLD);
    testrun(0 == pthread_sigmask(SIG_BLOCK, &chld, &old));

    pid_t pid = waiting_child();
    testrun(0 < pid);
    testrun(0 == kill(pid, SIGKILL));
    testrun(becomes_zombie(pid));

    uint64_t claimed = ((uint64_t)(uint32_t)pid) | CHILD_CLAIMED;
    atomic_store(&g_children[13], claimed);

    atomic_store(&g_owner_stop, false);
    atomic_store(&g_owner_rounds, 0);

    pthread_t owner;
    testrun(0 == pthread_create(&owner, 0, slot_owner, &claimed));

    pthread_t reaper;
    testrun(0 == pthread_create(&reaper, 0, slot_reaper, 0));

    bool intact = true;

    for (int i = 0; (i < 20000) || (0 == atomic_load(&g_owner_rounds)); i++) {

        reap_children();

        uint64_t val = atomic_load(&g_children[13]);

        if ((claimed != val) && ((claimed | CHILD_RECHECK) != val))
            intact = false;
    }

    atomic_store(&g_owner_stop, true);
    testrun(0 == pthread_join(owner, 0));
    testrun(0 == pthread_join(reaper, 0));

    testrun(intact);
    testrun(is_zombie(pid));

    // the owner is done: the note is set and kept
    reap_children();
    testrun((claimed | CHILD_RECHECK) == atomic_load(&g_children[13]));
    reap_children();
    testrun((claimed | CHILD_RECHECK) == atomic_load(&g_children[13]));
    testrun(is_zombie(pid));

    // released: reaped
    atomic_store(&g_children[13], (uint64_t)(uint32_t)pid);
    reap_children();
    testrun(0 == atomic_load(&g_children[13]));
    testrun(-1 == waitpid(pid, 0, WNOHANG));
    testrun(ECHILD == errno);

    testrun(0 == pthread_sigmask(SIG_SETMASK, &old, 0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void *release_slot_later(void *arg) {

    uint64_t pid = *(uint64_t *)arg;

    usleep(100 * 1000);
    atomic_store(&g_children[7], pid);

    return 0;
}

int test_ov_os_terminate(void) {

    char const *args[] = {"30", 0};

    testrun(!ov_os_terminate(0, SIGTERM));
    testrun(!ov_os_terminate(-1, SIGTERM));
    testrun(!ov_os_terminate(getpid(), 0));

    // a child started with ov_os_spawn: signaled once, then reaped

    int pid = ov_os_spawn("/", "/bin/sleep", args, false);
    testrun(0 < pid);
    testrun(ov_os_terminate(pid, SIGTERM));
    testrun(process_gone(pid));
    testrun(!ov_os_terminate(pid, SIGTERM));

    // a detached one is no child: never signaled

    pid = ov_os_spawn("/", "/bin/sleep", args, true);
    testrun(0 < pid);
    testrun(!ov_os_terminate(pid, SIGTERM));
    testrun(0 == kill(pid, 0));
    testrun(0 == kill(pid, SIGKILL));
    testrun(process_gone(pid));

    sigset_t chld;
    sigset_t old;
    sigemptyset(&chld);
    sigaddset(&chld, SIGCHLD);
    testrun(0 == pthread_sigmask(SIG_BLOCK, &chld, &old));

    // a child of us, but not started with ov_os_spawn: not signaled

    pid_t other = waiting_child();
    testrun(0 < other);
    testrun(!ov_os_terminate(other, SIGKILL));
    testrun(0 == waitpid(other, 0, WNOHANG));

    /* A slot held by the reaper of another thread: waited for, the signal
     * goes to the child afterwards, and it is reaped with it */

    uint64_t plain = (uint64_t)(uint32_t)other;
    atomic_store(&g_children[7], plain | CHILD_CLAIMED);

    pthread_t releaser;
    testrun(0 == pthread_create(&releaser, 0, release_slot_later, &plain));

    testrun(ov_os_terminate(other, SIGKILL));
    testrun(0 == pthread_join(releaser, 0));

    testrun(becomes_zombie(other) || (0 == atomic_load(&g_children[7])));
    reap_children();
    testrun(0 == atomic_load(&g_children[7]));
    testrun(-1 == waitpid(other, 0, WNOHANG));
    testrun(ECHILD == errno);

    // reaped: the PID is no child of us any more, nothing is sent

    testrun(!ov_os_terminate(other, SIGKILL));

    testrun(0 == pthread_sigmask(SIG_SETMASK, &old, 0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int tear_down(void) {

    testrun(0 == rmdir(g_dir));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

/*----------------------------------------------------------------------------*/

int test_ov_os_protect_process(void) {

    // (in a child: this one stays dumpable for the leak check)
    pid_t pid = fork();
    testrun(pid >= 0);

    if (0 == pid) {
        bool ok = ov_os_protect_process();
#if defined(__linux__) && !defined(OV_OS_SANITIZED)
        ok = ok && (0 == prctl(PR_GET_DUMPABLE, 0, 0, 0, 0));
#endif
        _exit(ok ? 0 : 1);
    }

    int status = 0;
    testrun(pid == waitpid(pid, &status, 0));
    testrun(WIFEXITED(status) && (0 == WEXITSTATUS(status)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_os_systemd_notify_and_watchdog(void) {

    /* Save/clear environment first */
    unsetenv("NOTIFY_SOCKET");
    unsetenv("WATCHDOG_USEC");
    unsetenv("WATCHDOG_PID");

    /* Invalid state arguments fail even without NOTIFY_SOCKET */
    testrun(!ov_os_systemd_notify(NULL));
    testrun(!ov_os_systemd_notify(""));

    /* Unset NOTIFY_SOCKET is a clean no-op */
    testrun(ov_os_systemd_notify("READY=1"));
    testrun(0 == ov_os_systemd_watchdog_usec());
    testrun(ov_os_systemd_ready(NULL));
    testrun(ov_os_systemd_stopping(NULL));

    /* WatchDOG_USEC / WATCHDOG_PID parsing */
    testrun(0 == setenv("WATCHDOG_USEC", "notanumber", 1));
    testrun(0 == ov_os_systemd_watchdog_usec());
    testrun(0 == setenv("WATCHDOG_USEC", "-100", 1));
    testrun(0 == ov_os_systemd_watchdog_usec());
    testrun(0 == setenv("WATCHDOG_USEC", "0", 1));
    testrun(0 == ov_os_systemd_watchdog_usec());
    testrun(0 == setenv("WATCHDOG_USEC", "40000", 1));
    testrun(40000ULL == ov_os_systemd_watchdog_usec());

    /* Wrong WATCHDOG_PID disables watchdog */
    char pid_buf[32] = {0};
    snprintf(pid_buf, sizeof(pid_buf), "%ld", (long)getpid() + 999999L);
    testrun(0 == setenv("WATCHDOG_PID", pid_buf, 1));
    testrun(0 == ov_os_systemd_watchdog_usec());

    /* Matching WATCHDOG_PID enables watchdog */
    snprintf(pid_buf, sizeof(pid_buf), "%ld", (long)getpid());
    testrun(0 == setenv("WATCHDOG_PID", pid_buf, 1));
    testrun(40000ULL == ov_os_systemd_watchdog_usec());

    /* Invalid relative socket path fails */
    testrun(0 == setenv("NOTIFY_SOCKET", "relative/path.sock", 1));
    testrun(!ov_os_systemd_notify("READY=1"));

    /* Real AF_UNIX SOCK_DGRAM server to verify READY=1, WATCHDOG=1, STOPPING=1 */
    char sock_path[96] = {0};
    snprintf(sock_path, sizeof(sock_path), "/tmp/ov_sd_notify_%ld.sock",
             (long)getpid());
    unlink(sock_path);

    int srv = socket(AF_UNIX, SOCK_DGRAM, 0);
    testrun(srv >= 0);

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, sock_path, strlen(sock_path) + 1);
    testrun(0 == bind(srv, (struct sockaddr *)&addr,
                      (socklen_t)(offsetof(struct sockaddr_un, sun_path) +
                                  strlen(sock_path) + 1)));

    int fl = fcntl(srv, F_GETFL, 0);
    testrun(fl >= 0);
    testrun(0 == fcntl(srv, F_SETFL, fl | O_NONBLOCK));

    testrun(0 == setenv("NOTIFY_SOCKET", sock_path, 1));

    ov_event_loop *loop =
        ov_event_loop_default((ov_event_loop_config){.max.sockets = 16,
                                                     .max.timers = 16});
    testrun(NULL != loop);

    testrun(ov_os_systemd_ready(loop));

    /* Run loop for 80ms: with WATCHDOG_USEC=40000 -> interval=20ms, expect >=2 pings */
    testrun(loop->run(loop, 80000ULL));

    testrun(ov_os_systemd_stopping(loop));

    int ready_count = 0;
    int watchdog_count = 0;
    int stopping_count = 0;
    char msg[64];
    for (;;) {
        ssize_t n = recv(srv, msg, sizeof(msg) - 1, 0);
        if (n <= 0)
            break;
        msg[n] = '\0';
        if (0 == strcmp(msg, "READY=1"))
            ready_count++;
        else if (0 == strcmp(msg, "WATCHDOG=1"))
            watchdog_count++;
        else if (0 == strcmp(msg, "STOPPING=1"))
            stopping_count++;
    }

    testrun(1 == ready_count);
    testrun(watchdog_count >= 2);
    testrun(1 == stopping_count);

    loop = ov_event_loop_free(loop);
    close(srv);
    unlink(sock_path);
    unsetenv("NOTIFY_SOCKET");
    unsetenv("WATCHDOG_USEC");
    unsetenv("WATCHDOG_PID");

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int count_watchdogs(int srv) {

    int count = 0;
    char msg[64];
    for (;;) {
        ssize_t n = recv(srv, msg, sizeof(msg) - 1, 0);
        if (n <= 0) break;
        msg[n] = '\0';
        if (0 == strcmp(msg, "WATCHDOG=1")) count++;
    }
    return count;
}

/* One timer which could not be set ended the heartbeat for good, and systemd
 * killed a service which works */
static uint32_t (*g_timer_set)(ov_event_loop *, uint64_t, void *,
                               bool (*)(uint32_t, void *)) = NULL;
static int g_timer_calls = 0;
static uint64_t g_timer_usec = 0;
static int g_timer_fail_from = 0;
static int g_timer_fail_to = 0;

static uint32_t timer_set_failing(ov_event_loop *loop, uint64_t usec,
                                  void *data,
                                  bool (*callback)(uint32_t, void *)) {

    g_timer_calls++;
    g_timer_usec = usec;

    if ((g_timer_calls >= g_timer_fail_from) &&
        (g_timer_calls <= g_timer_fail_to))
        return OV_TIMER_INVALID;

    return g_timer_set(loop, usec, data, callback);
}

static int test_ov_os_systemd_watchdog_timer_fails(void) {

    char interval[32] = {0};
    snprintf(interval, sizeof(interval), "%i", 400 * 1000);
    testrun(0 == setenv("WATCHDOG_USEC", interval, 1));

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 16, .max.timers = 16});
    testrun(loop);

    g_timer_set = loop->timer.set;
    loop->timer.set = timer_set_failing;

    // the first one of ready
    g_timer_calls = 0;
    g_timer_fail_from = 1;
    g_timer_fail_to = 1;
    testrun(ov_os_systemd_ready(loop));
    testrun(2 == g_timer_calls);
    testrun(loop == g_systemd_watchdog.loop);
    testrun(OV_TIMER_INVALID != g_systemd_watchdog.timer_id);

    // the one of a tick, twice
    g_timer_calls = 0;
    g_timer_fail_to = 2;
    uint32_t timer = g_systemd_watchdog.timer_id;
    testrun(loop->timer.unset(loop, timer, NULL));
    testrun(systemd_watchdog_tick(
        timer, (void *)(uintptr_t)g_systemd_watchdog.generation));
    testrun(3 == g_timer_calls);
    testrun(OV_TIMER_INVALID != g_systemd_watchdog.timer_id);

    // a heartbeat which cannot be sent is tried again soon
    g_timer_calls = 0;
    g_timer_fail_to = 0;
    testrun(0 == setenv("WATCHDOG_USEC", "60000000", 1));
    testrun(ov_os_systemd_ready(loop));
    testrun(OV_SYSTEMD_WATCHDOG_RETRY_USEC < g_timer_usec);
    testrun(0 == setenv("NOTIFY_SOCKET", "/nonexistent/ov.sock", 1));
    timer = g_systemd_watchdog.timer_id;
    testrun(loop->timer.unset(loop, timer, NULL));
    testrun(systemd_watchdog_tick(
        timer, (void *)(uintptr_t)g_systemd_watchdog.generation));
    testrun(OV_SYSTEMD_WATCHDOG_RETRY_USEC == g_timer_usec);
    unsetenv("NOTIFY_SOCKET");
    timer = g_systemd_watchdog.timer_id;
    testrun(loop->timer.unset(loop, timer, NULL));
    testrun(systemd_watchdog_tick(
        timer, (void *)(uintptr_t)g_systemd_watchdog.generation));
    testrun(OV_SYSTEMD_WATCHDOG_RETRY_USEC < g_timer_usec);
    g_timer_fail_from = 1;

    // none at all: it ends, with an error in the log
    g_timer_calls = 0;
    g_timer_fail_to = 1000;
    timer = g_systemd_watchdog.timer_id;
    testrun(loop->timer.unset(loop, timer, NULL));
    testrun(systemd_watchdog_tick(
        timer, (void *)(uintptr_t)g_systemd_watchdog.generation));
    testrun(OV_SYSTEMD_WATCHDOG_ARM_TRIES == g_timer_calls);
    testrun(OV_TIMER_INVALID == g_systemd_watchdog.timer_id);

    testrun(ov_os_systemd_stopping(loop));
    loop->timer.set = g_timer_set;
    testrun(NULL == ov_event_loop_free(loop));
    unsetenv("WATCHDOG_USEC");

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* ready with another loop: the timer of the earlier one is not touched (it
 * may be freed), and a tick of it sends no heartbeat any more */
static int test_ov_os_systemd_ready_other_loop(void) {

    unsetenv("WATCHDOG_PID");
    unsetenv("NOTIFY_SOCKET");
    testrun(0 == setenv("WATCHDOG_USEC", "40000", 1));

    ov_event_loop_config cfg = {.max.sockets = 16, .max.timers = 16};

    // freed without ov_os_systemd_stopping (use after free up to 4.6.6)
    ov_event_loop *a = ov_event_loop_default(cfg);
    testrun(a);
    testrun(ov_os_systemd_ready(a));
    a = ov_event_loop_free(a);

    ov_event_loop *b = ov_event_loop_default(cfg);
    testrun(b);
    testrun(ov_os_systemd_ready(b));
    testrun(ov_os_systemd_stopping(b));
    b = ov_event_loop_free(b);

    // two loops which run: the earlier one is stale
    char sock_path[96] = {0};
    snprintf(sock_path, sizeof(sock_path), "/tmp/ov_sd_other_%ld.sock",
             (long)getpid());
    unlink(sock_path);

    int srv = socket(AF_UNIX, SOCK_DGRAM, 0);
    testrun(srv >= 0);

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, sock_path, strlen(sock_path) + 1);
    testrun(0 == bind(srv, (struct sockaddr *)&addr,
                      (socklen_t)(offsetof(struct sockaddr_un, sun_path) +
                                  strlen(sock_path) + 1)));
    int fl = fcntl(srv, F_GETFL, 0);
    testrun(fl >= 0);
    testrun(0 == fcntl(srv, F_SETFL, fl | O_NONBLOCK));
    testrun(0 == setenv("NOTIFY_SOCKET", sock_path, 1));

    a = ov_event_loop_default(cfg);
    b = ov_event_loop_default(cfg);
    testrun(a && b);

    testrun(ov_os_systemd_ready(a));
    testrun(ov_os_systemd_ready(b));
    (void)count_watchdogs(srv);

    testrun(a->run(a, 80000ULL));
    testrun(0 == count_watchdogs(srv));

    testrun(b->run(b, 80000ULL));
    testrun(2 <= count_watchdogs(srv));

    // ready on the same loop again replaces its timer: one heartbeat only
    testrun(ov_os_systemd_ready(b));
    testrun(b->run(b, 50000ULL));
    int n = count_watchdogs(srv);
    testrun((1 <= n) && (n <= 3));

    testrun(ov_os_systemd_stopping(b));
    testrun(b->run(b, 50000ULL));
    testrun(0 == count_watchdogs(srv));

    a = ov_event_loop_free(a);
    b = ov_event_loop_free(b);
    close(srv);
    unlink(sock_path);
    unsetenv("NOTIFY_SOCKET");
    unsetenv("WATCHDOG_USEC");

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int aba_fired = 0;

static int g_fake_sets = 0;
static int g_fake_unsets = 0;
static ov_event_loop g_fake_loop;

static uint32_t fake_timer_set(ov_event_loop *self, uint64_t usec, void *data,
                               bool (*callback)(uint32_t id, void *data)) {
    (void)self;
    (void)usec;
    (void)data;
    (void)callback;
    return (uint32_t)++g_fake_sets;
}

static bool fake_timer_unset(ov_event_loop *self, uint32_t id,
                             void **userdata) {
    (void)self;
    (void)id;
    if (userdata)
        *userdata = NULL;
    g_fake_unsets++;
    return true;
}

static void fake_loop_reset(void) {
    memset(&g_fake_loop, 0, sizeof(g_fake_loop));
    g_fake_loop.timer.set = fake_timer_set;
    g_fake_loop.timer.unset = fake_timer_unset;
    g_fake_sets = 0;
    g_fake_unsets = 0;
}

static bool aba_timer_cb(uint32_t id, void *data) {
    (void)id;
    ov_event_loop *loop = data;
    aba_fired++;
    loop->stop(loop);
    return true;
}

/* A loop freed without ov_os_systemd_stopping, a new one at the same address
 * (as malloc mostly gives it): the timer id of the old registration is one
 * of the application on the new loop. Up to 4.6.7 ov_os_systemd_ready (and
 * ov_os_systemd_stopping) unset it. */
static int test_ov_os_systemd_ready_aba(void) {

    unsetenv("WATCHDOG_PID");
    unsetenv("NOTIFY_SOCKET");
    testrun(0 == setenv("WATCHDOG_USEC", "20000000", 1));

    ov_event_loop_config cfg = {.max.sockets = 16, .max.timers = 16};

    for (size_t stop = 0; stop < 2; stop++) {

        ov_event_loop *a = ov_event_loop_default(cfg);
        testrun(a);
        testrun(ov_os_systemd_ready(a));
        void *address = a;
        a = ov_event_loop_free(a);

        ov_event_loop *b = ov_event_loop_default(cfg);
        testrun(b);
        testrun_log("loop at the same address: %s",
                    ((void *)b == address) ? "yes" : "no");

        aba_fired = 0;
        uint32_t mine = b->timer.set(b, 50000, b, aba_timer_cb);
        testrun(OV_TIMER_INVALID != mine);

        if (0 == stop) {
            testrun(ov_os_systemd_ready(b));
        } else {
            testrun(ov_os_systemd_stopping(b));
        }

        testrun(b->run(b, 2000000ULL));
        testrun(1 == aba_fired);

        testrun(ov_os_systemd_stopping(b));
        b = ov_event_loop_free(b);
    }

    /* The same with one loop of the test, at one address for sure (the
     * sanitizers do not give a freed one again): its timers are recorded.
     * Whatever loop is at the address of an earlier registration, its
     * timers are never unset by ready or stopping. */
    for (size_t stop = 0; stop < 2; stop++) {

        fake_loop_reset();
        ov_event_loop *c = &g_fake_loop;

        testrun(ov_os_systemd_ready(c));
        testrun(1 == g_fake_sets);

        // "freed", "a new one" at the address: the id is the application's
        if (0 == stop) {
            testrun(ov_os_systemd_ready(c));
            testrun(2 == g_fake_sets);
        } else {
            testrun(ov_os_systemd_stopping(c));
        }

        testrun(0 == g_fake_unsets);
    }

    unsetenv("WATCHDOG_USEC");

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(init);
    testrun_test(test_arguments);
    testrun_test(test_ov_os_protect_process);
    testrun_test(test_ov_os_systemd_notify_and_watchdog);
    testrun_test(test_ov_os_systemd_watchdog_timer_fails);
    testrun_test(test_ov_os_systemd_ready_other_loop);
    testrun_test(test_ov_os_systemd_ready_aba);
    testrun_test(test_spawn_attached);
    testrun_test(test_spawn_detached);
    testrun_test(test_ends_with_parent);
    testrun_test(test_no_zombies);
    testrun_test(test_concurrent_spawns);
    testrun_test(test_argv_and_environment);
    testrun_test(test_reap_children);
    testrun_test(test_reaper_init);
    testrun_test(test_spawn_without_stdio);
    testrun_test(test_spawn_fork_fails);
    testrun_test(test_child_run_errors);
    testrun_test(test_spawn_huge_file_limit);
    testrun_test(test_reap_children_claimed_concurrently);
    testrun_test(test_ov_os_terminate);
    testrun_test(tear_down);

    return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

int main(int argc, char *argv[]) {

    if ((3 <= argc) && (0 == strcmp(argv[1], "--child")))
        return child_main(argc, argv);

    clock_t start = clock();
    testrun_log("\ntestrun\t%s", argv[0]);
    testrun_installation_before();

    int result = all_tests();

    if (result > 0)
        testrun_log("ALL TESTS RUN SUCCESSFUL (%i tests)", result);

    testrun_log_clock(start, clock());
    testrun_log("");
    testrun_installation_after();

    return (result >= 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
