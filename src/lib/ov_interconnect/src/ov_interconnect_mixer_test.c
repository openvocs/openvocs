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
        @file           ov_interconnect_mixer_test.c
        @author         Töpfer, Markus

        @date           2026-01-15

        Unit tests for ov_interconnect_mixer.c.

        ------------------------------------------------------------------------
*/
#include "ov_interconnect_mixer.c"
#include "ov_interconnect_test_helper.h"

#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>

int test_ov_interconnect_drop_mixer(void) {

    char buffer[2048] = {0};

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));
    testrun(ov_interconnect_cast(self));

    int mixer = add_mixer(self, loop, true);
    testrun(-1 != mixer);

    testrun(1 == ov_mixer_registry_count_mixers(self->mixers).mixers);

    // to get the mixer socket within the interconnect, we simply assign the
    // mixer
    ov_mixer_data mdata = ov_interconnect_assign_mixer(self, "test");

    testrun(ov_interconnect_drop_mixer(self, mdata.socket));

    ssize_t bytes = -1;
    uint64_t start = ov_time_get_current_time_usecs();

    while ((-1 == bytes) &&
           (ov_time_get_current_time_usecs() - start < 2000000)) {

        loop->run(loop, 10 * 1000);
        bytes = recv(mixer, buffer, sizeof(buffer), 0);
    }

    // close received as expected
    testrun(bytes == 0);
    close(mixer);

    testrun(0 == ov_mixer_registry_count_mixers(self->mixers).mixers);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_mixer_respawn(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    struct sockaddr_storage sa = {0};

    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET, "127.0.0.1", 1));
    testrun(address_is_loopback(&sa));
    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET, "127.1.2.3", 1));
    testrun(address_is_loopback(&sa));
    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET, "128.0.0.1", 1));
    testrun(!address_is_loopback(&sa));
    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET, "10.0.0.1", 1));
    testrun(!address_is_loopback(&sa));
    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET6, "::1", 1));
    testrun(address_is_loopback(&sa));
    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET6, "2001:db8::1", 1));
    testrun(!address_is_loopback(&sa));
    testrun(!address_is_loopback(NULL));

    testrun(setup_interconnect(&loop, &io, &self));
    testrun(ov_interconnect_cast(self));

    ov_value *loops = generate_loop_config();
    testrun(ov_interconnect_load_loops(self, loops));
    loops = ov_value_free(loops);

    // (1) somebody who connects and closes is no reason to start a mixer

    int nobody = add_mixer(self, loop, false);
    testrun(-1 != nobody);
    close(nobody);
    run_loop(loop, 100 * 1000);

    testrun(0 == self->respawn.pending);
    testrun(OV_TIMER_INVALID == self->respawn.timer);

    // (2) a mixer from this host is registered, its close is such a reason

    int mixer1 = add_mixer(self, loop, true);
    int mixer2 = add_mixer(self, loop, true);
    testrun(-1 != mixer1);
    testrun(-1 != mixer2);

    testrun(2 == ov_mixer_registry_count_mixers(self->mixers).mixers);

    close(mixer1);
    close(mixer2);
    run_loop(loop, 100 * 1000);

    testrun(0 == ov_mixer_registry_count_mixers(self->mixers).mixers);
    testrun(2 == self->respawn.pending);
    testrun(OV_TIMER_INVALID != self->respawn.timer);

    // (3) one start for each run of the timer, not all at once

    run_loop(loop, IMPL_MIXER_RESPAWN_USEC + 200 * 1000);

    testrun(1 == self->respawn.pending);
    testrun(OV_TIMER_INVALID != self->respawn.timer);

    run_loop(loop, IMPL_MIXER_RESPAWN_USEC);

    testrun(0 == self->respawn.pending);
    testrun(OV_TIMER_INVALID == self->respawn.timer);

    /* (4) never more starts pending than loops. (The timer MAY start one
     * in between, on a host busy with other tests the 5 rounds take more
     * than IMPL_MIXER_RESPAWN_USEC.) */

    size_t max_pending = 0;

    for (size_t i = 0; i < 5; i++) {

        int mixer = add_mixer(self, loop, true);
        testrun(-1 != mixer);
        close(mixer);
        run_loop(loop, 50 * 1000);

        testrun(self->respawn.pending <= 3);
        if (self->respawn.pending > max_pending)
            max_pending = self->respawn.pending;
    }

    testrun(3 == max_pending);

    // the timer is unset with the instance
    testrun(NULL == ov_interconnect_free(self));
    run_loop(loop, 100 * 1000);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


int test_mixer_login(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    // no login, or a wrong password: the register is not listened to

    int mixer = add_mixer_login(self, loop, true, NULL);
    testrun(-1 == mixer);
    testrun(0 == ov_mixer_registry_count_mixers(self->mixers).mixers);

    mixer = add_mixer_login(self, loop, true, "wrong");
    testrun(-1 == mixer);
    testrun(0 == ov_mixer_registry_count_mixers(self->mixers).mixers);

    mixer = add_mixer_login(self, loop, true, TEST_MIXER_PASSWORD);
    testrun(-1 != mixer);
    testrun(1 == ov_mixer_registry_count_mixers(self->mixers).mixers);

    close(mixer);
    run_loop(loop, 100 * 1000);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool file_contains(const char *path, const char *what) {

    char buffer[4096] = {0};
    FILE *fp = fopen(path, "r");
    if (!fp)
        return false;

    size_t bytes = fread(buffer, 1, sizeof(buffer) - 1, fp);
    fclose(fp);
    buffer[bytes] = 0;

    return (NULL != strstr(buffer, what));
}

/*----------------------------------------------------------------------------*/

int test_mixer_spawn(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    char script[64] = {0};
    char out[64] = {0};
    snprintf(script, sizeof(script), "/tmp/ov_interconnect_mixer_%i",
             (int)getpid());
    snprintf(out, sizeof(out), "/tmp/ov_interconnect_mixer_%i.out",
             (int)getpid());

    FILE *fp = fopen(script, "w");
    testrun(fp);
    fprintf(fp, "#!/bin/sh\necho \"$@\" >> %s\n", out);
    fclose(fp);
    testrun(0 == chmod(script, 0700));
    unlink(out);

    testrun(setup_interconnect(&loop, &io, &self));
    ov_interconnect_config config = self->config;
    testrun(NULL == ov_interconnect_free(self));

    config.mixer_process.disabled = false;
    strcpy(config.mixer_process.binary, script);

    self = ov_interconnect_create(config);
    testrun(self);

    // the mixers get the absolute path of the password to log in

    char login[PATH_MAX + 4] = {0};
    char real[PATH_MAX] = {0};
    testrun(realpath(test_mixer_password_path(), real));
    snprintf(login, sizeof(login), "-l %s", real);

    ov_value *loops = generate_loop_config();
    testrun(ov_interconnect_load_loops(self, loops));
    loops = ov_value_free(loops);

    uint64_t start = ov_time_get_current_time_usecs();
    while (!file_contains(out, login) &&
           (ov_time_get_current_time_usecs() - start < 3000000))
        run_loop(loop, 50 * 1000);

    testrun(file_contains(out, login));

    testrun(NULL == ov_interconnect_free(self));

    // a relative binary is started with its absolute path (from /tmp)

    char cwd[PATH_MAX] = {0};
    testrun(getcwd(cwd, sizeof(cwd)));
    testrun(0 == chdir("/tmp"));

    ov_interconnect_config relative = config;
    strcpy(relative.mixer_process.binary, script + strlen("/tmp/"));
    self = ov_interconnect_create(relative);
    testrun(0 == chdir(cwd));
    testrun(self);
    // (/tmp is a link on macOS)
    testrun(realpath(script, real));
    testrun(0 == strcmp(self->config.mixer_process.binary, real));
    testrun(NULL == ov_interconnect_free(self));

    // a binary which went away after the start: the loops fail to load

    self = ov_interconnect_create(config);
    testrun(self);
    unlink(script);

    loops = generate_loop_config();
    testrun(!ov_interconnect_load_loops(self, loops));
    loops = ov_value_free(loops);

    unlink(out);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A mixer as ov_interconnect starts it: with ov_os_spawn, which reaps it
 * when it ends. (It ends after 30 s if a test which fails leaves it.) */
static pid_t spawned_child(void) {

    char const *args[] = {"30", 0};

    return ov_os_spawn("/", "/bin/sleep", args, false);
}

/*----------------------------------------------------------------------------*/

/* Ended and reaped by ov_os: no child of us any more */
static bool reaped(pid_t pid) {

    for (int i = 0; i < 500; i++) {

        if (!mixer_is_own_child(pid))
            return true;

        usleep(10 * 1000);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* Stop signals the processes which are still mixers of this instance
 * only. A mixer which ended is reaped (ov_os), its PID may belong to some
 * unrelated process by then. */
int test_mixer_stop_signals_own_children_only(void) {

    int ctl[2] = {-1, -1};   // closed by the test: the foreign process ends
    int alive[2] = {-1, -1}; // EOF for the test: the foreign process ended
    int pids[2] = {-1, -1};  // PID of the foreign process

    testrun(0 == pipe(ctl));
    testrun(0 == pipe(alive));
    testrun(0 == pipe(pids));

    // a process which is not a child of this one: the child of a child

    pid_t helper = fork();
    testrun(0 <= helper);

    if (0 == helper) {

        pid_t foreign = fork();

        if (0 == foreign) {

            // (the tests exit with a handler of their own)
            signal(SIGTERM, SIG_DFL);
            close(ctl[1]);
            close(alive[0]);
            close(pids[0]);
            close(pids[1]);
            char c = 0;
            while ((-1 == read(ctl[0], &c, 1)) && (EINTR == errno))
                ;
            _exit(0);
        }

        if (sizeof(foreign) != write(pids[1], &foreign, sizeof(foreign)))
            _exit(1);
        _exit(0);
    }

    testrun(0 == close(ctl[0]));
    testrun(0 == close(alive[1]));
    testrun(0 == close(pids[1]));

    pid_t foreign = -1;
    testrun(sizeof(foreign) == read(pids[0], &foreign, sizeof(foreign)));
    testrun(0 < foreign);
    testrun(0 == close(pids[0]));

    int status = 0;
    testrun(helper == waitpid(helper, &status, 0));
    testrun(WIFEXITED(status) && (0 == WEXITSTATUS(status)));

    // a mixer of this instance, which is still running

    pid_t own = spawned_child();
    testrun(0 < own);

    ov_interconnect *self = calloc(1, sizeof(ov_interconnect));
    testrun(self);

    self->spawned_mixers.pids = calloc(4, sizeof(pid_t));
    testrun(self->spawned_mixers.pids);
    self->spawned_mixers.capacity = 4;
    self->spawned_mixers.pids[0] = foreign;
    self->spawned_mixers.pids[1] = own;
    self->spawned_mixers.count = 2;

    testrun(mixer_is_own_child(own));
    testrun(!mixer_is_own_child(foreign));
    testrun(!mixer_is_own_child(0));
    testrun(!mixer_is_own_child(-1));

    ov_interconnect_i_mixer_stop_all(self);

    testrun(NULL == self->spawned_mixers.pids);
    testrun(0 == self->spawned_mixers.count);

    // the own mixer got the signal

    testrun(reaped(own));

    // the foreign process did not: its end of the pipe is still open

    struct pollfd fds = {.fd = alive[0], .events = POLLIN};
    testrun(0 == poll(&fds, 1, 300));
    testrun(0 == kill(foreign, 0));

    // the foreign process ends with the close of its control pipe

    testrun(0 == close(ctl[1]));
    char c = 0;
    testrun(0 == read(alive[0], &c, 1));
    testrun(0 == close(alive[0]));

    // compaction drops whatever is no child (any more)

    self->spawned_mixers.pids = calloc(4, sizeof(pid_t));
    testrun(self->spawned_mixers.pids);
    self->spawned_mixers.capacity = 4;
    self->spawned_mixers.pids[0] = own;
    self->spawned_mixers.pids[1] = getppid();
    self->spawned_mixers.count = 2;

    mixer_pids_compact(self);
    testrun(0 == self->spawned_mixers.count);

    ov_interconnect_i_mixer_stop_all(self);
    free(self);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The roll back of a load which failed stops the mixers of that load. The
 * index of the first of them was taken before the PIDs of mixers which
 * ended were dropped: it pointed behind mixers of the load then, which were
 * left running. */
int test_mixer_load_start_follows_compaction(void) {

    pid_t old_mixer = spawned_child();
    pid_t new_1 = spawned_child();
    pid_t new_2 = spawned_child();

    testrun(0 < old_mixer);
    testrun(0 < new_1);
    testrun(0 < new_2);

    ov_interconnect *self = calloc(1, sizeof(ov_interconnect));
    testrun(self);

    /* 2 mixers which ended a while ago - not children of us in any case -
     * and one which runs, then the load starts */

    self->spawned_mixers.pids = calloc(8, sizeof(pid_t));
    testrun(self->spawned_mixers.pids);
    self->spawned_mixers.capacity = 8;
    self->spawned_mixers.pids[0] = getppid();
    self->spawned_mixers.pids[1] = old_mixer;
    self->spawned_mixers.pids[2] = getppid();
    self->spawned_mixers.count = 3;
    self->spawned_mixers.load_start = 3;

    // what ov_interconnect_i_mixer_spawn does: compact, then append

    mixer_pids_compact(self);
    testrun(1 == self->spawned_mixers.count);
    testrun(1 == self->spawned_mixers.load_start);
    self->spawned_mixers.pids[self->spawned_mixers.count++] = new_1;

    mixer_pids_compact(self);
    testrun(2 == self->spawned_mixers.count);
    testrun(1 == self->spawned_mixers.load_start);
    self->spawned_mixers.pids[self->spawned_mixers.count++] = new_2;

    // a mixer of the load which ended does not move the start

    testrun(ov_os_terminate(new_1, SIGKILL));
    testrun(reaped(new_1));

    mixer_pids_compact(self);
    testrun(2 == self->spawned_mixers.count);
    testrun(1 == self->spawned_mixers.load_start);
    testrun(old_mixer == self->spawned_mixers.pids[0]);
    testrun(new_2 == self->spawned_mixers.pids[1]);

    // the roll back

    ov_interconnect_i_mixer_stop_from(self, self->spawned_mixers.load_start);

    testrun(1 == self->spawned_mixers.count);
    testrun(1 == self->spawned_mixers.load_start);

    testrun(reaped(new_2));

    // the mixer from before the load still runs

    testrun(mixer_is_own_child(old_mixer));
    testrun(mixer_is_running(old_mixer));

    // a start which is out of range is none

    self->spawned_mixers.load_start = 17;
    mixer_pids_compact(self);
    testrun(1 == self->spawned_mixers.count);
    testrun(1 == self->spawned_mixers.load_start);

    /* The signal for a mixer: for children only, and SIGCHLD is as it was
     * afterwards */

    sigset_t before, after;
    testrun(0 == pthread_sigmask(SIG_SETMASK, 0, &before));

    testrun(!mixer_terminate_own_child(0));
    testrun(!mixer_terminate_own_child(-1));
    testrun(!mixer_terminate_own_child(getppid()));
    testrun(!mixer_terminate_own_child(new_2));
    testrun(mixer_terminate_own_child(old_mixer));

    testrun(0 == pthread_sigmask(SIG_SETMASK, 0, &after));
    testrun(sigismember(&before, SIGCHLD) == sigismember(&after, SIGCHLD));

    testrun(reaped(old_mixer));

    ov_interconnect_i_mixer_stop_all(self);
    testrun(0 == self->spawned_mixers.load_start);
    free(self);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_value *json(const char *str) {

    return ov_value_json_parse(str, strlen(str), ov_value_config_default(),
                               NULL);
}

/*----------------------------------------------------------------------------*/

/* Reads whatever is sent to the mixer within usecs, true as soon as it
 * contains what. closed is set if the connection was closed. */
static bool mixer_got(ov_event_loop *loop, int mixer, const char *what,
                      uint64_t usecs, bool *closed) {

    char buffer[8192] = {0};
    size_t have = 0;

    if (closed)
        *closed = false;

    uint64_t start = ov_time_get_current_time_usecs();

    while (ov_time_get_current_time_usecs() - start < usecs) {

        loop->run(loop, 10 * 1000);

        ssize_t bytes =
            recv(mixer, buffer + have, sizeof(buffer) - 1 - have, MSG_DONTWAIT);

        if (bytes > 0)
            have += (size_t)bytes;

        if ((0 == bytes) && closed) {
            *closed = true;
            return false;
        }

        if (what && strstr(buffer, what))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

struct mixer_of_loops {

    int socket;
    size_t loops;
    const ov_interconnect_loop *loop;
};

static bool get_mixer_of_loops(const void *key, void *val, void *data) {

    if (!key)
        return true;

    struct mixer_of_loops *out = (struct mixer_of_loops *)data;

    if (ov_interconnect_loop_has_mixer(val)) {
        out->socket = ov_interconnect_loop_get_mixer(val);
        out->loop = val;
        out->loops++;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* The loops with a mixer: number of loops, socket and loop of the last. */
static struct mixer_of_loops mixer_of_loops(ov_interconnect *self) {

    struct mixer_of_loops out = {0};
    ov_dict_for_each(self->loops, &out, get_mixer_of_loops);
    return out;
}

/*----------------------------------------------------------------------------*/

int test_mixer_events(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    ov_value *loops = generate_loop_config();
    testrun(ov_interconnect_load_loops(self, loops));
    loops = ov_value_free(loops);

    uint16_t no_interconnect = 0;

    ov_value *request = ov_value_api_message_create("acquire", NULL, 0);
    ov_value *success = json("{\"event\":\"acquire\",\"response\":{}}");
    ov_value *failed = json("{\"event\":\"acquire\",\"error\":{\"code\":1,"
                            "\"description\":\"failed\"}}");
    ov_value *reg = ov_value_api_message_create("register", NULL, 0);
    testrun(request && success && failed && reg);

    // (1) the register of a mixer: one loop is the loop of the mixer

    testrun(0 == mixer_of_loops(self).loops);

    int mixer = add_mixer(self, loop, true);
    testrun(-1 != mixer);
    testrun(1 == ov_mixer_registry_count_mixers(self->mixers).mixers);

    struct mixer_of_loops assigned = mixer_of_loops(self);
    testrun(1 == assigned.loops);
    testrun(0 < assigned.socket);

    const int socket = assigned.socket;
    const ov_interconnect_loop *first = assigned.loop;

    ov_socket_data remote = {0};
    testrun(mixer_is_local(socket, &remote));
    testrun(0 == strcmp("127.0.0.1", remote.host));
    testrun(!mixer_is_local(socket, NULL));
    testrun(!mixer_is_local(-1, &remote));

    // (2) acquire

    // no instance, no event name, no message, no response: nothing is done
    ov_interconnect_i_event_mixer_acquire(NULL, "acquire", socket, failed);
    ov_interconnect_i_event_mixer_acquire(&no_interconnect, "acquire", socket,
                                          failed);
    ov_interconnect_i_event_mixer_acquire(self, NULL, socket, failed);
    ov_interconnect_i_event_mixer_acquire(self, "acquire", socket, NULL);
    ov_interconnect_i_event_mixer_acquire(self, "acquire", socket, request);
    testrun(1 == ov_mixer_registry_count_mixers(self->mixers).mixers);
    testrun(socket == ov_interconnect_loop_get_mixer(first));
    testrun(!mixer_got(loop, mixer, "join", 50 * 1000, NULL));

    // acquired: the mixer is told to join the loop
    ov_interconnect_i_event_mixer_acquire(self, "acquire", socket, success);
    testrun(mixer_got(loop, mixer, "\"join\"", 2000000, NULL));
    testrun(socket == ov_interconnect_loop_get_mixer(first));
    testrun(1 == ov_mixer_registry_count_mixers(self->mixers).mixers);

    // (3) join

    ov_value *joined = json("{\"event\":\"join\",\"response\":{}}");
    ov_value *join_request = ov_value_api_message_create("join", NULL, 0);
    ov_value *join_failed = json("{\"event\":\"join\",\"error\":{\"code\":1,"
                                 "\"description\":\"failed\"}}");
    testrun(joined && join_request && join_failed);

    ov_interconnect_i_event_mixer_join(NULL, "join", socket, join_failed);
    ov_interconnect_i_event_mixer_join(&no_interconnect, "join", socket,
                                       join_failed);
    ov_interconnect_i_event_mixer_join(self, NULL, socket, join_failed);
    ov_interconnect_i_event_mixer_join(self, "join", socket, NULL);
    ov_interconnect_i_event_mixer_join(self, "join", socket, join_request);
    ov_interconnect_i_event_mixer_join(self, "join", socket, joined);

    bool closed = false;
    testrun(!mixer_got(loop, mixer, NULL, 50 * 1000, &closed));
    testrun(!closed);
    testrun(socket == ov_interconnect_loop_get_mixer(first));
    testrun(1 == ov_mixer_registry_count_mixers(self->mixers).mixers);

    // a success of some socket which is the mixer of no loop
    ov_interconnect_i_event_mixer_join(self, "join", 4242, joined);
    ov_interconnect_i_event_mixer_acquire(self, "acquire", 4242, success);
    testrun(socket == ov_interconnect_loop_get_mixer(first));
    testrun(1 == ov_mixer_registry_count_mixers(self->mixers).mixers);

    /* (4) the mixer registers again: it is the mixer of one loop, and
     * configured again */

    ov_interconnect_i_event_mixer_register(self, "register", socket, reg);
    testrun(mixer_got(loop, mixer, "\"configure\"", 2000000, NULL));
    testrun(1 == ov_mixer_registry_count_mixers(self->mixers).mixers);
    assigned = mixer_of_loops(self);
    testrun(1 == assigned.loops);
    testrun(socket == assigned.socket);

    // no instance, no event name, no message: nothing is done
    ov_interconnect_i_event_mixer_register(NULL, "register", socket, reg);
    ov_interconnect_i_event_mixer_register(&no_interconnect, "register",
                                           socket, reg);
    ov_interconnect_i_event_mixer_register(self, NULL, socket, reg);
    ov_interconnect_i_event_mixer_register(self, "register", socket, NULL);
    testrun(!mixer_got(loop, mixer, "\"configure\"", 50 * 1000, NULL));
    testrun(1 == mixer_of_loops(self).loops);

    // a socket whose remote is unknown is no mixer of this host
    ov_interconnect_i_event_mixer_register(self, "register", 4242, reg);
    testrun(1 == ov_mixer_registry_count_mixers(self->mixers).mixers);
    testrun(1 == mixer_of_loops(self).loops);

    // not registered, not configured: the loop it had is without mixer
    ov_mixer_registry *registry = self->mixers;
    self->mixers = NULL;
    ov_interconnect_i_event_mixer_register(self, "register", socket, reg);
    self->mixers = registry;
    testrun(!mixer_got(loop, mixer, "\"configure\"", 50 * 1000, NULL));
    testrun(0 == mixer_of_loops(self).loops);

    ov_interconnect_i_event_mixer_register(self, "register", socket, reg);
    testrun(mixer_got(loop, mixer, "\"configure\"", 2000000, NULL));
    assigned = mixer_of_loops(self);
    testrun(1 == assigned.loops);
    testrun(socket == assigned.socket);

    /* (5) join failed: the loop is without mixer, the mixer is dropped and
     * its connection closed */

    ov_interconnect_i_event_mixer_join(self, "join", socket, join_failed);
    testrun(0 == mixer_of_loops(self).loops);
    testrun(0 == ov_mixer_registry_count_mixers(self->mixers).mixers);

    testrun(!mixer_got(loop, mixer, NULL, 2000000, &closed));
    testrun(closed);
    close(mixer);

    // (6) the same for an acquire which failed

    mixer = add_mixer(self, loop, true);
    testrun(-1 != mixer);
    testrun(1 == ov_mixer_registry_count_mixers(self->mixers).mixers);

    assigned = mixer_of_loops(self);
    testrun(1 == assigned.loops);

    ov_interconnect_i_event_mixer_acquire(self, "acquire", assigned.socket,
                                          failed);
    testrun(0 == mixer_of_loops(self).loops);
    testrun(0 == ov_mixer_registry_count_mixers(self->mixers).mixers);

    testrun(!mixer_got(loop, mixer, NULL, 2000000, &closed));
    testrun(closed);
    close(mixer);

    request = ov_value_free(request);
    success = ov_value_free(success);
    failed = ov_value_free(failed);
    reg = ov_value_free(reg);
    joined = ov_value_free(joined);
    join_request = ov_value_free(join_request);
    join_failed = ov_value_free(join_failed);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_mixer_close(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    uint16_t no_interconnect = 0;

    // (1) without loops one start is pending at most

    int mixer1 = add_mixer(self, loop, true);
    int mixer2 = add_mixer(self, loop, true);
    testrun(-1 != mixer1);
    testrun(-1 != mixer2);
    testrun(2 == ov_mixer_registry_count_mixers(self->mixers).mixers);

    close(mixer1);
    close(mixer2);
    run_loop(loop, 100 * 1000);

    testrun(0 == ov_mixer_registry_count_mixers(self->mixers).mixers);
    testrun(1 == self->respawn.pending);
    testrun(OV_TIMER_INVALID != self->respawn.timer);

    // (2) the timer: one start, and again as long as one is pending

    testrun(!mixer_respawn(0, NULL));
    testrun(!mixer_respawn(0, &no_interconnect));
    testrun(1 == self->respawn.pending);

    testrun(ov_event_loop_timer_unset(loop, self->respawn.timer, NULL));
    testrun(mixer_respawn(0, self));
    testrun(0 == self->respawn.pending);
    testrun(OV_TIMER_INVALID == self->respawn.timer);

    // nothing pending
    testrun(mixer_respawn(0, self));
    testrun(0 == self->respawn.pending);
    testrun(OV_TIMER_INVALID == self->respawn.timer);

    self->respawn.pending = 2;
    testrun(mixer_respawn(0, self));
    testrun(1 == self->respawn.pending);
    testrun(OV_TIMER_INVALID != self->respawn.timer);
    testrun(ov_event_loop_timer_unset(loop, self->respawn.timer, NULL));
    self->respawn.timer = OV_TIMER_INVALID;

    // nothing is started by an instance which is closing
    self->closing = true;
    testrun(mixer_respawn(0, self));
    testrun(1 == self->respawn.pending);
    testrun(OV_TIMER_INVALID == self->respawn.timer);
    self->closing = false;
    self->respawn.pending = 0;

    // no process without instance, none if they are disabled
    testrun(!ov_interconnect_i_mixer_spawn(NULL));
    testrun(self->config.mixer_process.disabled);
    testrun(ov_interconnect_i_mixer_spawn(self));

    // (3) close of some socket of the mixer interface

    ov_value *loops = generate_loop_config();
    testrun(ov_interconnect_load_loops(self, loops));
    loops = ov_value_free(loops);

    mixer1 = add_mixer(self, loop, true);
    mixer2 = add_mixer(self, loop, true);
    testrun(-1 != mixer1);
    testrun(-1 != mixer2);
    testrun(2 == ov_mixer_registry_count_mixers(self->mixers).mixers);
    testrun(2 == mixer_of_loops(self).loops);

    int socket = mixer_of_loops(self).socket;
    testrun(0 < socket);

    ov_interconnect_i_cb_mixer_close(NULL, socket);
    ov_interconnect_i_cb_mixer_close(&no_interconnect, socket);
    testrun(2 == ov_mixer_registry_count_mixers(self->mixers).mixers);
    testrun(2 == mixer_of_loops(self).loops);

    // some socket which is no mixer: nothing changes, nothing is started
    ov_interconnect_i_cb_mixer_close(self, 4242);
    testrun(2 == ov_mixer_registry_count_mixers(self->mixers).mixers);
    testrun(2 == mixer_of_loops(self).loops);
    testrun(0 == self->respawn.pending);
    testrun(OV_TIMER_INVALID == self->respawn.timer);

    // the listener
    int listener = self->socket.mixer;
    testrun(0 < listener);
    ov_interconnect_i_cb_mixer_close(self, listener);
    testrun(-1 == self->socket.mixer);
    self->socket.mixer = listener;
    testrun(0 == self->respawn.pending);
    testrun(2 == ov_mixer_registry_count_mixers(self->mixers).mixers);

    /* a mixer of an instance which is closing: its loop is without mixer,
     * no other mixer gets the loop, and none is started */

    self->closing = true;
    ov_interconnect_i_cb_mixer_close(self, socket);
    self->closing = false;

    testrun(1 == ov_mixer_registry_count_mixers(self->mixers).mixers);
    testrun(1 == mixer_of_loops(self).loops);
    testrun(socket != mixer_of_loops(self).socket);
    testrun(0 == self->respawn.pending);
    testrun(OV_TIMER_INVALID == self->respawn.timer);

    // closed twice: it is no mixer any more
    ov_interconnect_i_cb_mixer_close(self, socket);
    testrun(0 == self->respawn.pending);
    testrun(OV_TIMER_INVALID == self->respawn.timer);
    testrun(1 == ov_mixer_registry_count_mixers(self->mixers).mixers);

    // the other one: a start is pending, the timer is set once
    socket = mixer_of_loops(self).socket;
    ov_interconnect_i_cb_mixer_close(self, socket);
    testrun(0 == ov_mixer_registry_count_mixers(self->mixers).mixers);
    testrun(0 == mixer_of_loops(self).loops);
    testrun(1 == self->respawn.pending);
    testrun(OV_TIMER_INVALID != self->respawn.timer);

    // (4) functions of the mixers without instance

    testrun(!ov_interconnect_drop_mixer(NULL, socket));
    testrun(ov_interconnect_drop_mixer(self, socket));
    testrun(0 == ov_interconnect_assign_mixer(NULL, "one").socket);
    testrun(0 == ov_interconnect_assign_mixer(self, NULL).socket);
    testrun(0 == ov_interconnect_assign_mixer(self, "one").socket);
    testrun(!ov_interconnect_send_aquire_mixer(NULL, (ov_mixer_data){0},
                                               (ov_mixer_forward){0}));
    testrun(!assign_mixer_to_loops(NULL, socket));
    testrun(assign_mixer_to_loops(self, socket));
    testrun(0 == mixer_of_loops(self).loops);

    close(mixer1);
    close(mixer2);

    testrun(NULL == ov_interconnect_free(self));
    run_loop(loop, 50 * 1000);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_mixer_loops(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    struct sockaddr_storage sa = {0};

    // (1) addresses of this host

    sa.ss_family = AF_UNIX;
    testrun(address_is_loopback(&sa));
    sa.ss_family = AF_UNSPEC;
    testrun(!address_is_loopback(&sa));

    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET6, "::ffff:127.0.0.1",
                                            1));
    testrun(address_is_loopback(&sa));
    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET6, "::ffff:127.9.9.9",
                                            1));
    testrun(address_is_loopback(&sa));
    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET6, "::ffff:10.0.0.1",
                                            1));
    testrun(!address_is_loopback(&sa));
    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET6, "::", 1));
    testrun(!address_is_loopback(&sa));
    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET, "0.0.0.0", 1));
    testrun(!address_is_loopback(&sa));

    /* A remote which is not this host. UDP sockets are connected for it,
     * which sends nothing; left out on a host without any route. */

    ov_socket_data remote = {0};
    struct sockaddr_storage far = {0};
    testrun(ov_socket_fill_sockaddr_storage(&far, AF_INET, "192.0.2.1", 9));

    int udp = socket(AF_INET, SOCK_DGRAM, 0);
    testrun(-1 != udp);

    // not connected: no remote
    testrun(!mixer_is_local(udp, &remote));

    if (0 == connect(udp, (struct sockaddr *)&far, sizeof(struct sockaddr_in))) {

        ov_socket_data local = {0};
        testrun(ov_socket_get_data(udp, &local, NULL));

        testrun(!mixer_is_local(udp, &remote));
        testrun(0 == strcmp("192.0.2.1", remote.host));
        testrun(9 == remote.port);

        if (127 != (ntohl(((struct sockaddr_in *)&local.sa)->sin_addr.s_addr) >>
                    24)) {

            // the address of this host, which is not the loopback
            int own = socket(AF_INET, SOCK_DGRAM, 0);
            testrun(-1 != own);

            struct sockaddr_in address = *(struct sockaddr_in *)&local.sa;
            address.sin_port = 0;
            testrun(0 == bind(own, (struct sockaddr *)&address,
                              sizeof(address)));

            socklen_t len = sizeof(address);
            testrun(0 ==
                    getsockname(own, (struct sockaddr *)&address, &len));
            testrun(0 == connect(own, (struct sockaddr *)&address,
                                 sizeof(address)));

            testrun(mixer_is_local(own, &remote));
            testrun(0 == strcmp(local.host, remote.host));
            close(own);
        }
    }

    close(udp);

    // (2) the loops of a mixer

    testrun(setup_interconnect(&loop, &io, &self));

    ov_value *loops = generate_loop_config();
    testrun(ov_interconnect_load_loops(self, loops));
    loops = ov_value_free(loops);

    int mixer = add_mixer(self, loop, true);
    testrun(-1 != mixer);

    struct mixer_of_loops assigned = mixer_of_loops(self);
    testrun(1 == assigned.loops);

    ov_interconnect_loop *with = (ov_interconnect_loop *)assigned.loop;
    ov_interconnect_loop *without = NULL;

    const char *names[] = {"one", "two", "three"};

    for (size_t i = 0; i < 3; i++) {

        ov_interconnect_loop *l =
            (ov_interconnect_loop *)ov_interconnect_get_loop(self, names[i]);
        testrun(l);

        if (l != with)
            without = l;
    }

    testrun(without);
    testrun(!ov_interconnect_loop_has_mixer(without));

    // find the loop of a mixer: the first one found

    struct container3 search = {.socket = assigned.socket};
    testrun(find_loop_by_mixer(NULL, with, &search));
    testrun(!search.loop);
    testrun(find_loop_by_mixer("x", without, &search));
    testrun(!search.loop);
    testrun(find_loop_by_mixer("x", with, &search));
    testrun(with == search.loop);
    search.loop = without;
    testrun(find_loop_by_mixer("x", with, &search));
    testrun(without == search.loop);

    // a mixer is assigned to one loop, and no loop without mixers

    struct container2 container = {.self = self, .assigned = true};
    testrun(assign_mixer(NULL, without, &container));
    testrun(assign_mixer("x", without, &container));
    testrun(!ov_interconnect_loop_has_mixer(without));

    container.assigned = false;
    testrun(assign_mixer("x", with, &container));
    testrun(!container.assigned);
    testrun(assign_mixer("x", without, &container));
    testrun(!container.assigned);
    testrun(!ov_interconnect_loop_has_mixer(without));

    testrun(assign_new_mixer(NULL, without, NULL));
    testrun(assign_new_mixer("x", without, NULL));
    testrun(!ov_interconnect_loop_has_mixer(without));
    testrun(assign_new_mixer("x", with, NULL));
    testrun(assigned.socket == ov_interconnect_loop_get_mixer(with));

    // only the loop of the mixer is without mixer when it is gone

    intptr_t other = assigned.socket + 1;
    intptr_t socket = assigned.socket;

    testrun(unassign_mixer(NULL, with, (void *)socket));
    testrun(unassign_mixer("x", with, (void *)other));
    testrun(unassign_mixer("x", without, (void *)socket));
    testrun(assigned.socket == ov_interconnect_loop_get_mixer(with));

    testrun(unassign_mixer_if_match(NULL, with, (void *)socket));
    testrun(unassign_mixer_if_match("x", with, (void *)other));
    testrun(unassign_mixer_if_match("x", NULL, (void *)socket));
    testrun(unassign_mixer_if_match("x", without, (void *)socket));
    testrun(assigned.socket == ov_interconnect_loop_get_mixer(with));

    testrun(unassign_mixer_if_match("x", with, (void *)socket));
    testrun(!ov_interconnect_loop_has_mixer(with));

    // ... which gets the mixer it had again, the registry kept it
    testrun(assign_new_mixer("x", with, NULL));
    testrun(assigned.socket == ov_interconnect_loop_get_mixer(with));
    testrun(1 == mixer_of_loops(self).loops);

    testrun(ov_interconnect_loop_unassign_mixer(with, (int)socket));
    testrun(unassign_mixer("x", with, (void *)socket));
    testrun(0 == mixer_of_loops(self).loops);

    close(mixer);
    run_loop(loop, 50 * 1000);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}


/*----------------------------------------------------------------------------*/

static size_t count_lines(const char *path) {

    size_t lines = 0;
    int c = 0;

    FILE *fp = fopen(path, "r");
    if (!fp)
        return 0;

    while (EOF != (c = fgetc(fp)))
        lines += ('\n' == c);

    fclose(fp);
    return lines;
}

/*----------------------------------------------------------------------------*/

static bool write_script(const char *path, const char *out, const char *end) {

    FILE *fp = fopen(path, "w");
    if (!fp)
        return false;

    fprintf(fp, "#!/bin/sh\necho started >> %s\n%s\n", out, end);
    fclose(fp);

    return (0 == chmod(path, 0700));
}

/*----------------------------------------------------------------------------*/

/* Run the timer of the mixers now. */
static bool respawn_now(ov_interconnect *self) {

    if (OV_TIMER_INVALID == self->respawn.timer)
        return false;

    return ov_event_loop_timer_unset(self->config.loop, self->respawn.timer,
                                     NULL) &&
           mixer_respawn(0, self);
}

/*----------------------------------------------------------------------------*/

/* Wait until none of the processes started runs any more. */
static bool mixers_ended(const ov_interconnect *self) {

    for (size_t i = 0; i < 300; i++) {

        size_t running = 0;

        for (size_t p = 0; p < self->spawned_mixers.count; p++)
            running += mixer_is_running(self->spawned_mixers.pids[p]);

        if (0 == running)
            return true;

        // not the timer of the mixers, which the test runs itself
        usleep(10 * 1000);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool timer_nothing(uint32_t id, void *data) {

    UNUSED(id);
    UNUSED(data);
    return true;
}

/*----------------------------------------------------------------------------*/

/* A mixer which ends before its register, a start which fails, and a timer
 * which is not set: tried again, with a growing interval, and never with more
 * processes than loops. */
int test_mixer_supervise(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    char script[64] = {0};
    char out[64] = {0};
    snprintf(script, sizeof(script), "/tmp/ov_interconnect_super_%i",
             (int)getpid());
    snprintf(out, sizeof(out), "/tmp/ov_interconnect_super_%i.out",
             (int)getpid());
    unlink(out);

    testrun(write_script(script, out, "exit 1"));

    testrun(setup_interconnect(&loop, &io, &self));
    ov_interconnect_config config = self->config;
    testrun(NULL == ov_interconnect_free(self));

    config.mixer_process.disabled = false;
    strcpy(config.mixer_process.binary, script);

    self = ov_interconnect_create(config);
    testrun(self);

    ov_value *value = generate_loop_config();
    testrun(ov_interconnect_load_loops(self, value));
    value = ov_value_free(value);

    const size_t loops = (size_t)ov_dict_count(self->loops);
    testrun(1 < loops);

    // (1) each of them ended without a register

    testrun(mixers_ended(self));
    testrun(loops == count_lines(out));
    testrun(loops == mixers_missing(self));
    testrun(OV_TIMER_INVALID != self->respawn.timer);
    testrun(0 == self->respawn.attempts);

    // ... one more for each run of the timer, the timer itself runs as well
    const uint64_t start = ov_time_get_current_time_usecs();
    while ((loops == count_lines(out)) &&
           (ov_time_get_current_time_usecs() - start < 5000000))
        run_loop(loop, 20 * 1000);

    testrun(loops + 1 == count_lines(out));
    testrun(1 == self->respawn.attempts);
    testrun(OV_TIMER_INVALID != self->respawn.timer);

    testrun(mixers_ended(self));
    testrun(respawn_now(self));
    testrun(mixers_ended(self));
    testrun(loops + 2 == count_lines(out));
    testrun(2 == self->respawn.attempts);

    // the interval grows: no further start within 1.5 seconds
    testrun(respawn_now(self));
    testrun(mixers_ended(self));
    testrun(loops + 3 == count_lines(out));
    run_loop(loop, 1500 * 1000);
    testrun(loops + 3 == count_lines(out));

    // ... up to its limit
    self->respawn.attempts = SIZE_MAX;
    testrun(respawn_now(self));
    testrun(OV_TIMER_INVALID != self->respawn.timer);
    testrun(mixers_ended(self));

    // (2) a start which fails is tried again

    unlink(script);
    self->respawn.attempts = 0;
    self->respawn.pending = 1;
    testrun(respawn_now(self));
    testrun(1 == self->respawn.pending);
    testrun(OV_TIMER_INVALID != self->respawn.timer);

    // (3) processes which run are not started again

    testrun(write_script(script, out, "exec sleep 60"));

    for (size_t i = 0; i < 2 * loops; i++)
        testrun(respawn_now(self));

    testrun(0 == self->respawn.pending);
    testrun(0 == mixers_missing(self));
    testrun(loops == self->spawned_mixers.count);

    // (4) ... and one of them which is killed is, once

    const pid_t killed = self->spawned_mixers.pids[0];
    testrun(0 == kill(killed, SIGKILL));

    for (size_t i = 0; (i < 300) && mixer_is_running(killed); i++)
        usleep(10 * 1000);

    testrun(1 == mixers_missing(self));
    testrun(respawn_now(self));
    testrun(0 == mixers_missing(self));
    testrun(loops == self->spawned_mixers.count);

    // ... as well as a further session of a loop, at once

    int sessions[2] = {0};
    self->respawn.attempts = 0;

    testrun(ov_interconnect_i_get_lane(
        self, (ov_interconnect_session *)&sessions[0], "one", true));
    testrun(loops == self->spawned_mixers.count);

    testrun(ov_interconnect_i_get_lane(
        self, (ov_interconnect_session *)&sessions[1], "one", true));
    testrun(loops + 1 == mixers_wanted(self));
    testrun(loops + 1 == self->spawned_mixers.count);
    testrun(0 == mixers_missing(self));

    ov_interconnect_i_release_lanes(self,
                                    (ov_interconnect_session *)&sessions[0]);
    ov_interconnect_i_release_lanes(self,
                                    (ov_interconnect_session *)&sessions[1]);
    testrun(loops == mixers_wanted(self));

    /* (5) a mixer registers: the interval is the short one again. With a
     * mixer for each loop there is nothing left to do. */

    self->respawn.attempts = 10;

    int mixer[16] = {0};
    testrun(loops < 16);

    mixer[0] = add_mixer(self, loop, true);
    testrun(-1 != mixer[0]);
    testrun(0 == self->respawn.attempts);
    testrun(OV_TIMER_INVALID != self->respawn.timer);

    for (size_t i = 1; i < loops; i++) {
        mixer[i] = add_mixer(self, loop, true);
        testrun(-1 != mixer[i]);
    }

    testrun(!mixers_incomplete(self));
    testrun(respawn_now(self));
    testrun(OV_TIMER_INVALID == self->respawn.timer);

    // (6) no timer left: the next event starts what is missing

    ov_interconnect_i_mixer_stop_all(self);

    uint32_t timers[128] = {0};
    size_t timers_set = 0;

    for (; timers_set < sizeof(timers) / sizeof(timers[0]); timers_set++) {

        timers[timers_set] = ov_event_loop_timer_set(
            loop, 3600 * 1000 * 1000ull, NULL, timer_nothing);

        if (OV_TIMER_INVALID == timers[timers_set])
            break;
    }

    testrun(0 < timers_set);
    testrun(timers_set < sizeof(timers) / sizeof(timers[0]));

    int socket = mixer_of_loops(self).socket;
    ov_interconnect_i_cb_mixer_close(self, socket);
    testrun(OV_TIMER_INVALID == self->respawn.timer);

    // the other mixers are there
    testrun(1 == self->spawned_mixers.count);

    // ... and sets the timer as soon as there is one
    ov_interconnect_i_cb_mixer_close(self, 4242);
    testrun(OV_TIMER_INVALID == self->respawn.timer);
    testrun(ov_event_loop_timer_unset(loop, timers[0], NULL));
    ov_interconnect_i_cb_mixer_close(self, 4242);
    testrun(OV_TIMER_INVALID != self->respawn.timer);

    for (size_t i = 1; i < timers_set; i++)
        testrun(ov_event_loop_timer_unset(loop, timers[i], NULL));

    for (size_t i = 0; i < loops; i++)
        close(mixer[i]);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    unlink(script);
    unlink(out);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

OV_TEST_RUN("ov_interconnect_mixer_test",

            domains_init,

            test_ov_interconnect_drop_mixer,
            test_mixer_respawn,
            test_mixer_supervise,
            test_mixer_login,
            test_mixer_spawn,
            test_mixer_stop_signals_own_children_only,
            test_mixer_load_start_follows_compaction,
            test_mixer_events,
            test_mixer_close,
            test_mixer_loops,

            domains_deinit);
