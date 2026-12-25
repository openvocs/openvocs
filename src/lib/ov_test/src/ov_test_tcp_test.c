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
#include "../include/ov_test.h"
#include "ov_test_tcp.c"

#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <netinet/in.h>
#include <sys/resource.h>
#include <sys/stat.h>

/*----------------------------------------------------------------------------*/

static int connect_to(int port) {

    int fd = socket(AF_INET, SOCK_STREAM, 0);

    struct sockaddr_in sa = {
        .sin_family = AF_INET,
        .sin_port = htons(port),
        .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
    };

    if (0 != connect(fd, (struct sockaddr *)&sa, sizeof(sa))) {
        close(fd);
        return -1;
    }

    return fd;
}

/*----------------------------------------------------------------------------*/

static double now_secs(void) {

    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/*----------------------------------------------------------------------------*/

static off_t log_size(pid_t pid) {

    char name[64] = {0};
    snprintf(name, sizeof(name), "/tmp/test_tcp-%i.log", pid);

    struct stat st = {0};

    if (0 != stat(name, &st)) {
        return 0;
    }

    return st.st_size;
}

static bool log_exists(pid_t pid) {

    char name[64] = {0};
    snprintf(name, sizeof(name), "/tmp/test_tcp-%i.log", pid);

    struct stat st = {0};
    return 0 == stat(name, &st);
}

static void remove_log(pid_t pid) {

    char name[64] = {0};
    snprintf(name, sizeof(name), "/tmp/test_tcp-%i.log", pid);
    unlink(name);
}

/*----------------------------------------------------------------------------*/

static int test_loopback_server(void) {

    pid_t pid = 0;
    int port = 0;

    testrun(ov_test_tcp_server(
        &pid, &port,
        (ov_test_tcp_server_config){.serve_client_callback =
                                        ov_test_tcp_server_loopback}));
    testrun(0 < pid);
    testrun(0 < port);

    int fd = connect_to(port);
    testrun(0 <= fd);

    testrun(ov_test_tcp_send(fd, "hello"));
    testrun(ov_test_tcp_received(fd, "hello"));

    // The client goes without "quit": The server must not spin
    close(fd);
    usleep(300 * 1000);

    // Another client is served
    fd = connect_to(port);
    testrun(0 <= fd);
    testrun(ov_test_tcp_send(fd, "again"));
    testrun(ov_test_tcp_received(fd, "again"));
    testrun(ov_test_tcp_send(fd, "quit"));
    testrun(ov_test_tcp_received(fd, "quit"));
    close(fd);

    // No flood of logs by the client which went without "quit"
    testrun(log_exists(pid));
    testrun(100000 > log_size(pid));

    // SIGTERM ends the server at once ...
    double start = now_secs();
    testrun(ov_test_tcp_stop_process(pid));
    testrun(1.5 > now_secs() - start);

    // ... and its log goes with it: one file was left in /tmp for each server
    testrun(!log_exists(pid));
    remove_log(pid);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void close_at_once(int fd, void *userdata) {
    (void)fd;
    (void)userdata;
}

static int test_received_after_close(void) {

    pid_t pid = 0;
    int port = 0;

    testrun(ov_test_tcp_server(
        &pid, &port,
        (ov_test_tcp_server_config){.serve_client_callback = close_at_once}));

    int fd = connect_to(port);
    testrun(0 <= fd);

    // The server closes without sending: No hang
    double start = now_secs();
    testrun(!ov_test_tcp_received(fd, "hello"));
    testrun(5 > now_secs() - start);

    close(fd);
    testrun(ov_test_tcp_stop_process(pid));
    testrun(!log_exists(pid));
    remove_log(pid);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_stop_process(void) {

    // Would signal the own process group or every process
    testrun(!ov_test_tcp_stop_process(0));
    testrun(!ov_test_tcp_stop_process(-1));
    testrun(!ov_test_tcp_stop_process(-12345));

    /* A process which is no server of ov_test_tcp_server: the file with
     * its pid in the name is not a log of ours, it was removed. */
    fflush(0);
    pid_t pid = fork();
    testrun(0 <= pid);

    if (0 == pid) {
        /* A failed check below leaves the test before the child is
         * stopped: it ends itself after a while instead of staying for
         * good. */
        alarm(30);
        for (;;)
            pause();
    }

    char name[64] = {0};
    snprintf(name, sizeof(name), "/tmp/test_tcp-%i.log", pid);

    int fd = open(name, O_WRONLY | O_CREAT | O_NOFOLLOW, S_IRUSR | S_IWUSR);

    if (0 > fd) {
        kill(pid, SIGKILL);
        waitpid(pid, 0, 0);
        testrun(!"log file not created");
    }

    close(fd);

    testrun(ov_test_tcp_stop_process(pid));
    testrun(log_exists(pid));
    remove_log(pid);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool server_pid_known(pid_t pid) {

    for (size_t i = 0; i < SERVER_PIDS_MAX; i++) {
        if (pid == g_server_pids[i])
            return true;
    }
    return false;
}

static int check_stop_forgets_reaped_server(void) {

    /* waitpid failed (here: the server was reaped already, ECHILD) and the
     * pid stayed in g_server_pids for good. Once the pid was taken by
     * another process, stopping that one unlinked the file of its name. */

    pid_t pid = 0;
    int port = 0;

    testrun(ov_test_tcp_server(&pid, &port, (ov_test_tcp_server_config){0}));
    testrun(0 < pid);
    testrun(server_pid_known(pid));

    testrun(0 == kill(pid, SIGKILL));
    int status = 0;
    testrun(pid == waitpid(pid, &status, 0));

    testrun(!ov_test_tcp_stop_process(pid));
    testrun(!server_pid_known(pid));
    testrun(!log_exists(pid));
    remove_log(pid);

    for (size_t i = 0; i < SERVER_PIDS_MAX; i++)
        testrun(0 == g_server_pids[i]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_stop_does_not_signal_foreign_process(void) {

    /* SIGTERM went to any pid: one which is not our child (here: our
     * grandchild) was terminated, and only then refused by waitpid. */

    int pid_pipe[2] = {-1, -1};
    int alive_pipe[2] = {-1, -1};
    testrun(0 == pipe(pid_pipe));
    testrun(0 == pipe(alive_pipe));

    fflush(0);
    pid_t child = fork();
    testrun(0 <= child);

    if (0 == child) {

        close(pid_pipe[0]);
        close(alive_pipe[0]);

        pid_t grandchild = fork();

        if (0 == grandchild) {
            // holds the write end of alive_pipe until it ends
            close(pid_pipe[1]);
            alarm(30);
            for (;;)
                pause();
        }

        close(alive_pipe[1]);

        if ((0 > grandchild) ||
            (sizeof(grandchild) !=
             write(pid_pipe[1], &grandchild, sizeof(grandchild)))) {
            _exit(1);
        }

        close(pid_pipe[1]);
        waitpid(grandchild, 0, 0);
        _exit(0);
    }

    close(pid_pipe[1]);
    close(alive_pipe[1]);

    pid_t grandchild = 0;
    ssize_t got = read(pid_pipe[0], &grandchild, sizeof(grandchild));
    close(pid_pipe[0]);

    bool ok = (sizeof(grandchild) == got) && (0 < grandchild);
    bool refused = false;
    bool alive = false;

    if (ok) {

        refused = !ov_test_tcp_stop_process(grandchild);

        // a terminated grandchild closes its end: poll sees the EOF
        struct pollfd pfd = {.fd = alive_pipe[0], .events = POLLIN};
        alive = (0 == poll(&pfd, 1, 300));

        // ended already: its pid may be someone else's by now
        if (alive)
            kill(grandchild, SIGKILL);
    }

    close(alive_pipe[0]);
    waitpid(child, 0, 0);

    testrun(ok);
    testrun(refused);
    testrun(alive);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_receive_has_one_deadline(void) {

    /* The timeout of from_socket started again with each chunk: a peer
     * which sends a byte now and then was waited for without end. */

    int fds[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, fds));

    const int64_t timeout = g_receive_timeout_msecs;

    // all there in time
    testrun(5 == write(fds[1], "hello", 5));
    g_receive_timeout_msecs = 200;
    uint8_t *got = from_socket(fds[0], 5);
    testrun(got);
    testrun(0 == memcmp(got, "hello", 5));
    free(got);

    fflush(0);
    pid_t pid = fork();
    testrun(0 <= pid);

    if (0 == pid) {
        /* one byte each 50 ms: 10 s for all of them. A timeout started
         * again with each byte waits that long, far beyond the bound
         * below, which leaves a loaded host enough slack. */
        close(fds[0]);
        for (size_t i = 0; i < 200; i++) {
            if (1 != write(fds[1], "x", 1))
                break;
            usleep(50 * 1000);
        }
        _exit(0);
    }

    close(fds[1]);

    int64_t start = monotonic_msecs();
    got = from_socket(fds[0], 200);
    int64_t waited = monotonic_msecs() - start;

    g_receive_timeout_msecs = timeout;

    close(fds[0]);
    kill(pid, SIGKILL);
    waitpid(pid, 0, 0);

    testrun(NULL == got);
    testrun(200 <= waited);
    testrun(5000 > waited);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_server_pids(void) {

    // the servers we started, see ov_test_tcp_stop_process
    for (size_t i = 0; i < SERVER_PIDS_MAX; i++)
        testrun(0 == g_server_pids[i]);

    testrun(!forget_server_pid(1));
    testrun(!forget_server_pid(0));
    testrun(!forget_server_pid(-1));
    testrun(!remember_server_pid(0));
    testrun(!remember_server_pid(-1));

    // limit - 1, limit, limit + 1
    for (size_t i = 0; i < SERVER_PIDS_MAX - 1; i++)
        testrun(remember_server_pid((pid_t)(1000 + i)));

    testrun(0 == g_server_pids[SERVER_PIDS_MAX - 1]);
    testrun(remember_server_pid((pid_t)(1000 + SERVER_PIDS_MAX - 1)));
    testrun(0 != g_server_pids[SERVER_PIDS_MAX - 1]);

    // full: not remembered, its log would stay
    testrun(!remember_server_pid((pid_t)(1000 + SERVER_PIDS_MAX)));
    testrun(!forget_server_pid((pid_t)(1000 + SERVER_PIDS_MAX)));

    // each one once
    testrun(forget_server_pid(1000));
    testrun(!forget_server_pid(1000));
    testrun(remember_server_pid((pid_t)(1000 + SERVER_PIDS_MAX)));

    for (size_t i = 1; i <= SERVER_PIDS_MAX; i++)
        testrun(forget_server_pid((pid_t)(1000 + i)));

    for (size_t i = 0; i < SERVER_PIDS_MAX; i++)
        testrun(0 == g_server_pids[i]);

    // one name for the server which writes and the parent which removes
    char name[64] = {0};
    char own[64] = {0};
    snprintf(own, sizeof(own), "/tmp/test_tcp-%i.log", getpid());
    testrun(name == log_file_name_of(getpid(), name, sizeof(name)));
    testrun(0 == strcmp(name, own));

    char made[64] = {0};
    testrun(made == make_log_file_name(made, sizeof(made)));
    testrun(0 == strcmp(made, own));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_server_without_socket(void) {

    fflush(0);

    pid_t child = fork();

    if (0 == child) {

        // No fd left for a socket
        int highest = dup(0);
        close(highest);

        struct rlimit rl = {.rlim_cur = (rlim_t)highest,
                            .rlim_max = (rlim_t)highest};
        setrlimit(RLIMIT_NOFILE, &rl);

        pid_t pid = 0;
        int port = 77;

        bool started =
            ov_test_tcp_server(&pid, &port, (ov_test_tcp_server_config){0});

        _exit(started ? 1 : 0);
    }

    int status = 0;
    testrun(child == waitpid(child, &status, 0));
    testrun(WIFEXITED(status) && (0 == WEXITSTATUS(status)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_test_tcp_read_int(void) {

    int fds[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, fds));

    int value = 0x01020304;
    uint8_t const *bytes = (uint8_t const *)&value;

    // In two parts
    testrun(1 == write(fds[0], bytes, 1));
    testrun(3 == write(fds[0], bytes + 1, 3));

    int target = 0;
    testrun(sizeof(int) == ov_test_tcp_read_int(fds[1], &target));
    testrun(value == target);

    // EOF: 0 - the fd stays the caller's
    close(fds[0]);
    testrun(0 == ov_test_tcp_read_int(fds[1], &target));
    testrun(-1 != fcntl(fds[1], F_GETFD));
    close(fds[1]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_test_tcp_send(void) {

    testrun(!ov_test_tcp_send(-1, "x"));
    testrun(!ov_test_tcp_send(0, 0));

    int fds[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, fds));

    // More than fits into the buffer at once: Sent in parts
    size_t len = 4 * 1024 * 1024;
    char *msg = calloc(1, len + 1);
    memset(msg, 'm', len);

    fflush(0);
    pid_t reader = fork();

    if (0 == reader) {
        close(fds[0]);
        char buf[4096];
        size_t total = 0;
        ssize_t n = 0;
        while (0 < (n = read(fds[1], buf, sizeof(buf)))) {
            total += (size_t)n;
        }
        _exit(total == len ? 0 : 1);
    }

    close(fds[1]);
    testrun(ov_test_tcp_send(fds[0], msg));
    close(fds[0]);

    int status = 0;
    testrun(reader == waitpid(reader, &status, 0));
    testrun(WIFEXITED(status) && (0 == WEXITSTATUS(status)));

    // To a closed peer: false, no SIGPIPE
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, fds));
    close(fds[1]);
    testrun(!ov_test_tcp_send(fds[0], "x"));
    close(fds[0]);

    free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_test_get_random_port(void) {

    /* The port was a random number, in use or not. It is one which was
     * bound: a port in use is told from one which is not ... */

    int listener = socket(AF_INET, SOCK_STREAM, 0);
    testrun(0 <= listener);

    struct sockaddr_in sa = {
        .sin_family = AF_INET,
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    socklen_t len = sizeof(sa);

    testrun(0 == bind(listener, (struct sockaddr *)&sa, sizeof(sa)));
    testrun(0 == listen(listener, 1));
    testrun(0 == getsockname(listener, (struct sockaddr *)&sa, &len));

    int used = ntohs(sa.sin_port);
    testrun(0 < used);
    testrun(-1 == bound_port(SOCK_STREAM, used));

    /* A port in use on the loopback only is in use as well: who binds the
     * port handed out to INADDR_ANY did not get it */
    const int types[] = {SOCK_STREAM, SOCK_DGRAM};
    for (size_t t = 0; t < sizeof(types) / sizeof(types[0]); t++) {

        int local_port = 0;
        int local = ov_test_bind_random_port(types[t], &local_port);
        testrun(0 <= local);
        testrun(-1 == bound_port(types[t], local_port));
        close(local);
    }

    /* A port in use on IPv6 only (IPV6_V6ONLY) is in use as well (only
     * IPv4 was checked up to 4.6.7): who binds the port handed out to
     * in6addr_any did not get it */
    bool ipv6 = (-2 != bound_port6(SOCK_STREAM, 0));
    testrun_log("IPv6: %s", ipv6 ? "yes" : "no");

    int used6 = -1;
    int listener6 = -1;

    if (ipv6) {

        for (size_t t = 0; t < sizeof(types) / sizeof(types[0]); t++) {

            int fd6 = socket(AF_INET6, types[t], 0);
            testrun(0 <= fd6);
            int on = 1;
            testrun(0 == setsockopt(fd6, IPPROTO_IPV6, IPV6_V6ONLY, &on,
                                    sizeof(on)));

            struct sockaddr_in6 sa6 = {
                .sin6_family = AF_INET6,
                .sin6_addr = in6addr_any,
            };
            socklen_t len6 = sizeof(sa6);
            testrun(0 == bind(fd6, (struct sockaddr *)&sa6, sizeof(sa6)));
            testrun(0 == getsockname(fd6, (struct sockaddr *)&sa6, &len6));

            int port6 = ntohs(sa6.sin6_port);
            testrun(0 < port6);
            testrun(-1 == bound_port6(types[t], port6));

            // free on IPv4 (mostly), not free at all
            testrun(!port_is_free(port6));

            if (SOCK_STREAM == types[t]) {
                testrun(0 == listen(fd6, 1));
                listener6 = fd6;
                used6 = port6;
            } else {
                close(fd6);
            }
        }
    }

    // ... and the ports handed out can be bound, for TCP and for UDP
    for (size_t i = 0; i < 50; i++) {

        int port = ov_test_get_random_port();
        testrun(1024 <= port);
        testrun(UINT16_MAX >= port);
        testrun(used != port);
        testrun(used6 != port);
        testrun(port == bound_port(SOCK_STREAM, port));
        testrun(port == bound_port(SOCK_DGRAM, port));
        if (ipv6) {
            testrun(port == bound_port6(SOCK_STREAM, port));
            testrun(port == bound_port6(SOCK_DGRAM, port));
        }
        testrun(port_is_free(port));
    }

    if (0 <= listener6)
        close(listener6);

    testrun(!port_is_free(0));
    testrun(!port_is_free(-1));

    close(listener);

    int port = unchecked_random_port();
    testrun(1024 <= port);
    testrun(UINT16_MAX > port);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_bind_random_port(void) {

    int port = 0;

    testrun(-1 == ov_test_bind_random_port(SOCK_RAW, &port));
    testrun(-1 == port);

    // a listening TCP socket: the port is taken, a client connects
    int tcp = ov_test_bind_random_port(SOCK_STREAM, &port);
    testrun(0 <= tcp);
    testrun(0 < port);
    testrun(UINT16_MAX >= port);
    testrun(-1 == bound_port(SOCK_STREAM, port));
    testrun(FD_CLOEXEC & fcntl(tcp, F_GETFD));

    // bound to the loopback only
    struct sockaddr_in local = {0};
    socklen_t local_len = sizeof(local);
    testrun(0 == getsockname(tcp, (struct sockaddr *)&local, &local_len));
    testrun(htonl(INADDR_LOOPBACK) == local.sin_addr.s_addr);

    int client = socket(AF_INET, SOCK_STREAM, 0);
    testrun(0 <= client);
    struct sockaddr_in sa = {
        .sin_family = AF_INET,
        .sin_port = htons((uint16_t)port),
        .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
    };
    testrun(0 == connect(client, (struct sockaddr *)&sa, sizeof(sa)));
    int accepted = accept(tcp, 0, 0);
    testrun(0 <= accepted);
    close(accepted);
    close(client);
    close(tcp);

    // UDP, port optional
    int udp = ov_test_bind_random_port(SOCK_DGRAM, &port);
    testrun(0 <= udp);
    testrun(-1 == bound_port(SOCK_DGRAM, port));
    close(udp);

    udp = ov_test_bind_random_port(SOCK_DGRAM, 0);
    testrun(0 <= udp);
    close(udp);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_test_tcp", test_loopback_server, test_received_after_close,
            test_stop_process, check_stop_forgets_reaped_server,
            check_stop_does_not_signal_foreign_process,
            check_receive_has_one_deadline,
            test_server_pids,
            test_server_without_socket,
            test_ov_test_tcp_read_int, test_ov_test_tcp_send,
            test_ov_test_get_random_port, check_bind_random_port);
