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
           (ov_time_get_current_time_usecs() - start < TEST_DEADLINE_USECS)) {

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

    /* (3) one start for each run of the timer, not all at once. The machine
     * may stand still for longer than IMPL_MIXER_RESPAWN_USEC: each run of
     * the loop is looked at, not the time. */

    uint64_t start = ov_time_get_current_time_usecs();
    size_t max_pending = 0;
    size_t last = 0;

    do {
        loop->run(loop, 10 * 1000);

        testrun(self->respawn.pending + 1 >= last);
        testrun((0 == self->respawn.pending) ==
                (OV_TIMER_INVALID == self->respawn.timer));

        last = self->respawn.pending;
        if (last > max_pending)
            max_pending = last;

    } while (((0 == max_pending) || (0 != last)) &&
             (ov_time_get_current_time_usecs() - start < TEST_DEADLINE_USECS));

    testrun(0 == ov_mixer_registry_count_mixers(self->mixers).mixers);
    testrun(2 == max_pending);
    testrun(0 == self->respawn.pending);
    testrun(OV_TIMER_INVALID == self->respawn.timer);

    // two starts, one IMPL_MIXER_RESPAWN_USEC after the other
    testrun(ov_time_get_current_time_usecs() - start >=
            2 * IMPL_MIXER_RESPAWN_USEC - 100 * 1000);

    /* (4) never more starts pending than loops. Without its timer, which
     * starts as many as are added here on a host busy with other tests. */

    max_pending = 0;
    start = ov_time_get_current_time_usecs();

    for (size_t i = 0; (i < 5) || ((3 != max_pending) &&
                                   (ov_time_get_current_time_usecs() - start <
                                    TEST_DEADLINE_USECS));
         i++) {

        int mixer = add_mixer(self, loop, true);
        testrun(-1 != mixer);
        close(mixer);
        run_loop(loop, 50 * 1000);

        testrun(self->respawn.pending <= 3);
        if (self->respawn.pending > max_pending)
            max_pending = self->respawn.pending;

        if (OV_TIMER_INVALID != self->respawn.timer) {
            testrun(ov_event_loop_timer_unset(loop, self->respawn.timer, NULL));
            self->respawn.timer = OV_TIMER_INVALID;
        }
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
           (ov_time_get_current_time_usecs() - start < TEST_DEADLINE_USECS))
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

/* What the spare timer does, without waiting for it */
static bool cb_spare_timer_now(ov_interconnect *self) {

    ov_interconnect_i_spare_timer(self);
    ov_interconnect_i_mixer_supervise(self);
    return OV_TIMER_INVALID != self->spare_timer;
}

/*----------------------------------------------------------------------------*/

/* A mixer whose process runs, but which does not register, was counted as
 * there for ever */
int test_mixer_silent(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    char script[64] = {0};
    char out[64] = {0};
    snprintf(script, sizeof(script), "/tmp/ov_interconnect_silent_%i",
             (int)getpid());
    snprintf(out, sizeof(out), "/tmp/ov_interconnect_silent_%i.out",
             (int)getpid());
    unlink(out);

    // SIGTERM is not enough
    testrun(write_script(script, out,
                         "trap '' TERM\nwhile true; do sleep 1; done"));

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

    const size_t loops = self->spawned_mixers.count;
    testrun(1 < loops);
    testrun(loops < 16);
    testrun(respawn_now(self));
    testrun(loops == self->watch.count);

    // the scripts trap SIGTERM from their first output on
    for (size_t i = 0; (i < 1000) && (count_lines(out) < loops); i++)
        usleep(10 * 1000);
    testrun(loops == count_lines(out));
    usleep(300 * 1000);

    // a mixer which is registered tells no PID: which one is it?
    int mixer = add_mixer(self, loop, true);
    testrun(-1 != mixer);
    const int socket = mixer_of_loops(self).socket;

    for (size_t i = 0; i < loops; i++)
        self->watch.items[i].since_usec -= IMPL_MIXER_SILENT_USEC;

    testrun(respawn_now(self));
    for (size_t i = 0; i < loops; i++)
        testrun(0 == self->watch.items[i].ended_usec);

    // it is the one of the first process: the others are ended
    const pid_t first = self->spawned_mixers.pids[0];
    char msg[256] = {0};
    snprintf(msg, sizeof(msg),
             "{\"event\":\"register\",\"parameter\":{\"pid\":%i}}",
             (int)first);
    value = json(msg);
    testrun(value);
    mixer_watch_registered(self, socket, value);
    value = ov_value_free(value);
    testrun(socket == self->watch.items[0].socket);

    testrun(respawn_now(self));
    testrun(0 == self->watch.items[0].ended_usec);
    for (size_t i = 1; i < loops; i++) {
        testrun(0 != self->watch.items[i].ended_usec);
        self->watch.items[i].ended_usec -= IMPL_MIXER_KILL_USEC;
    }

    const pid_t second = self->spawned_mixers.pids[1];
    testrun(mixer_is_running(second));
    testrun(respawn_now(self));
    for (size_t i = 0; (i < 1000) && mixer_is_running(second); i++)
        usleep(10 * 1000);
    testrun(!mixer_is_running(second));
    testrun(mixer_is_running(first));

    // ... and others started for them
    testrun(0 < mixers_missing(self));
    testrun(respawn_now(self));
    for (size_t i = 0; (i < 1000) && (count_lines(out) == loops); i++)
        usleep(10 * 1000);
    testrun(loops < count_lines(out));

    // the connection of the first one is gone: its time starts now
    const uint64_t now = ov_time_get_current_time_usecs();
    ov_interconnect_i_cb_mixer_close(self, socket);
    testrun(first == self->watch.items[0].pid);
    testrun(-1 == self->watch.items[0].socket);
    testrun(now <= self->watch.items[0].since_usec);

    for (size_t i = 0; i < self->spawned_mixers.count; i++)
        (void)ov_os_terminate((int)self->spawned_mixers.pids[i], SIGKILL);

    close(mixer);
    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    unlink(script);
    unlink(out);

    return testrun_log_success();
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
           (ov_time_get_current_time_usecs() - start < TEST_DEADLINE_USECS))
        run_loop(loop, 20 * 1000);

    testrun(loops + 1 == count_lines(out));
    testrun(1 == self->respawn.attempts);
    testrun(OV_TIMER_INVALID != self->respawn.timer);

    testrun(mixers_ended(self));
    testrun(respawn_now(self));
    testrun(mixers_ended(self));
    testrun(loops + 2 == count_lines(out));
    testrun(2 == self->respawn.attempts);

    /* the interval grows (4 seconds after 3 attempts): no further start within
     * 1.5 seconds, unless the machine stood still meanwhile */
    const uint64_t grown = ov_time_get_current_time_usecs();
    testrun(respawn_now(self));
    testrun(3 == self->respawn.attempts);
    testrun(mixers_ended(self));
    testrun(loops + 3 == count_lines(out));
    run_loop(loop, 1500 * 1000);

    const size_t lines = count_lines(out);
    testrun((loops + 3 == lines) || (ov_time_get_current_time_usecs() - grown >=
                                     4 * IMPL_MIXER_RESPAWN_USEC));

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

    // ... not even the spare one
    testrun(OV_TIMER_INVALID != self->spare_timer);
    testrun(ov_event_loop_timer_unset(loop, self->spare_timer, NULL));
    self->spare_timer = OV_TIMER_INVALID;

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

    /* The spare timer stands in for the one of the mixers, and starts what
     * waits without one */

    testrun(ov_event_loop_timer_unset(loop, self->respawn.timer, NULL));
    self->respawn.timer = OV_TIMER_INVALID;
    ov_interconnect_i_spare_timer(self);
    testrun(OV_TIMER_INVALID != self->spare_timer);
    ov_interconnect_i_cb_mixer_close(self, 4242);
    testrun(OV_TIMER_INVALID != self->respawn.timer);
    testrun(OV_TIMER_INVALID == self->spare_timer);

    for (size_t i = 1; i < timers_set; i++)
        testrun(ov_event_loop_timer_unset(loop, timers[i], NULL));

    testrun(ov_event_loop_timer_unset(loop, self->respawn.timer, NULL));
    self->respawn.timer = OV_TIMER_INVALID;
    testrun(cb_spare_timer_now(self));
    testrun(OV_TIMER_INVALID != self->respawn.timer);
    testrun(OV_TIMER_INVALID != self->spare_timer);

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

/* A mixer of the test, and what it was told */
struct told {

    int socket;

    char *text;
    size_t length;

    size_t messages; // ignore, since the last look
    uint32_t ssrcs[OV_MIXER_MSG_IGNORE_MAX];
    size_t count;
};

#define TOLD_TEXT_MAX (256 * 1024)

/*----------------------------------------------------------------------------*/

/* Each message is one line or not: they are told apart by their brackets (no
 * string of them has any) */
static size_t message_length(const char *text, size_t length) {

    size_t open = 0;

    for (size_t i = 0; i < length; i++) {

        if ('{' == text[i])
            open++;

        if (('}' == text[i]) && (0 == --open))
            return i + 1;
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

static bool read_told(struct told *told) {

    const ssize_t bytes = recv(told->socket, told->text + told->length,
                               TOLD_TEXT_MAX - told->length, 0);

    if (0 < bytes)
        told->length += (size_t)bytes;

    size_t used = 0;

    while (0 != (used = message_length(told->text, told->length))) {

        ov_value *msg = ov_value_json_parse(told->text, used,
                                            ov_value_config_default(), NULL);
        if (!msg)
            return false;

        if (ov_value_api_event_is(msg, OV_MIXER_MSG_IGNORE)) {
            told->messages++;
            if (!ov_mixer_msg_ignore_get_ssrcs(msg, told->ssrcs, &told->count))
                told->messages = SIZE_MAX / 2;
        }

        ov_value_free(msg);
        told->length -= used;
        memmove(told->text, told->text + used, told->length);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Runs for 100 ms, and until the timers of the messages are done */
static bool run_told(ov_interconnect *self, ov_event_loop *loop,
                     struct told *told, size_t count) {

    const uint64_t start = ov_time_get_current_time_usecs();

    for (size_t i = 0; i < count; i++)
        told[i].messages = 0;

    do {

        run_loop(loop, 100 * 1000);

        for (size_t i = 0; i < count; i++) {
            if (!read_told(&told[i]))
                return false;
        }

    } while ((OV_TIMER_INVALID != self->ignore.timer) &&
             (ov_time_get_current_time_usecs() - start < TEST_DEADLINE_USECS));

    return OV_TIMER_INVALID == self->ignore.timer;
}

/*----------------------------------------------------------------------------*/

static bool told_ssrc(const struct told *told, const ov_interconnect_loop *lane) {

    for (size_t i = 0; i < told->count; i++) {
        if (told->ssrcs[i] == ov_interconnect_loop_get_ssrc(lane))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* The next mixer, whichever loop it gets. What it is told is not read yet. */
static bool told_add(ov_interconnect *self, ov_event_loop *loop,
                     struct told *told) {

    *told = (struct told){.text = calloc(1, TOLD_TEXT_MAX),
                          .socket = add_mixer(self, loop, false)};

    if (!told->text || (-1 == told->socket) ||
        !mixer_login(loop, told->socket, TEST_MIXER_PASSWORD))
        return false;

    const size_t mixers = ov_mixer_registry_count_mixers(self->mixers).mixers;
    const uint64_t start = ov_time_get_current_time_usecs();

    ov_value *msg = ov_value_api_message_create("register", NULL, 0);
    char *str = ov_value_json_encode(msg);
    ov_value_free(msg);

    const bool sent = str && (0 < send(told->socket, str, strlen(str), 0));
    free(str);

    while (sent &&
           (ov_time_get_current_time_usecs() - start < TEST_DEADLINE_USECS)) {

        if (mixers < ov_mixer_registry_count_mixers(self->mixers).mixers)
            return true;

        loop->run(loop, 10 * 1000);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* The mixer of the test which is the one of the lane: by the port it has */
static struct told *told_of(struct told *told, size_t count,
                            const ov_interconnect_loop *lane) {

    ov_socket_data remote = {0};
    ov_socket_get_data(ov_interconnect_loop_get_mixer(lane), NULL, &remote);

    for (size_t i = 0; i < count; i++) {

        ov_socket_data local = {0};
        ov_socket_get_data(told[i].socket, &local, NULL);

        if ((0 != local.port) && (local.port == remote.port))
            return &told[i];
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

/* Each mixer is told the SSRCs of all lanes of its session, and none of
 * another session, whatever the order in which they come and go */
int test_mixer_ignore(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    ov_value *loops = generate_loop_config();
    testrun(ov_interconnect_load_loops(self, loops));

    int sessions[2] = {0};
    const ov_interconnect_session *x = (ov_interconnect_session *)&sessions[0];
    const ov_interconnect_session *y = (ov_interconnect_session *)&sessions[1];

    // nothing of it has to be there
    ov_interconnect_i_lanes_changed(NULL);
    ov_interconnect_i_ignore_update(NULL);
    ov_interconnect_i_ignore_lane(NULL, NULL);
    ov_interconnect_i_ignore_lane(self, NULL);
    testrun(OV_TIMER_INVALID == self->ignore.timer);

    struct told told[6] = {0};
    for (size_t i = 0; i < 3; i++)
        testrun(told_add(self, loop, &told[i]));

    // (1) loops without session, and the only one of a session: no message

    testrun(run_told(self, loop, told, 3));

    ov_interconnect_loop *one = ov_interconnect_i_get_lane(self, x, "one", true);
    testrun(one);
    testrun(run_told(self, loop, told, 3));
    for (size_t i = 0; i < 3; i++)
        testrun(0 == told[i].messages);

    // (2) more of them at once: one message for each mixer

    ov_interconnect_loop *two = ov_interconnect_i_get_lane(self, x, "two", true);
    ov_interconnect_loop *three =
        ov_interconnect_i_get_lane(self, x, "three", true);
    testrun(two && three);
    testrun(run_told(self, loop, told, 3));

    for (size_t i = 0; i < 3; i++) {
        testrun(1 == told[i].messages);
        testrun(3 == told[i].count);
        testrun(told_ssrc(&told[i], one));
        testrun(told_ssrc(&told[i], two));
        testrun(told_ssrc(&told[i], three));
    }

    // nothing changed
    ov_interconnect_i_lanes_changed(self);
    testrun(run_told(self, loop, told, 3));
    for (size_t i = 0; i < 3; i++)
        testrun(0 == told[i].messages);

    /* (3) another session with two loops: its mixers are told with the
     * acquire, the ones of the first session are not concerned */

    ov_interconnect_loop *y_one = ov_interconnect_i_get_lane(self, y, "one", true);
    ov_interconnect_loop *y_two = ov_interconnect_i_get_lane(self, y, "two", true);
    testrun(y_one && y_two && (y_one != one) && (y_two != two));

    for (size_t i = 3; i < 5; i++)
        testrun(told_add(self, loop, &told[i]));

    testrun(run_told(self, loop, told, 5));
    for (size_t i = 0; i < 3; i++)
        testrun(0 == told[i].messages);

    for (size_t i = 3; i < 5; i++) {
        testrun(2 == told[i].count);
        testrun(told_ssrc(&told[i], y_one));
        testrun(told_ssrc(&told[i], y_two));
        testrun(!told_ssrc(&told[i], one));
    }

    // (4) a mixer is gone, the one which takes its place is told as well

    struct told *gone = told_of(told, 5, two);
    testrun(gone);
    close(gone->socket);
    free(gone->text);
    *gone = (struct told){0};
    testrun(run_told(self, loop, gone, 0));
    testrun(!ov_interconnect_loop_has_mixer(two));
    testrun(0 == ov_interconnect_i_loop_get_ignored(two));

    testrun(told_add(self, loop, gone));
    testrun(run_told(self, loop, told, 5));
    testrun(gone == told_of(told, 5, two));
    testrun(3 == gone->count);
    testrun(told_ssrc(gone, one) && told_ssrc(gone, three));

    /* (5) the loops are loaded again: they keep their SSRCs, and the new
     * mixers are told */

    testrun(ov_interconnect_load_loops(self, loops));

    for (size_t i = 0; i < 5; i++) {
        close(told[i].socket);
        free(told[i].text);
        testrun(told_add(self, loop, &told[i]));
    }

    testrun(run_told(self, loop, told, 5));

    size_t of_x = 0;
    for (size_t i = 0; i < 5; i++) {
        testrun((2 == told[i].count) || (3 == told[i].count));
        of_x += (3 == told[i].count);
    }
    testrun(3 == of_x);

    /* (6) the first session ends, the second one takes the third loop: all
     * mixers of it are told the new SSRC */

    ov_interconnect_i_release_lanes(self, x);
    three = ov_interconnect_i_get_lane(self, y, "three", true);
    testrun(three);
    testrun(run_told(self, loop, told, 5));

    y_one = ov_interconnect_i_get_lane(self, y, "one", false);
    y_two = ov_interconnect_i_get_lane(self, y, "two", false);

    const ov_interconnect_loop *lanes[] = {y_one, y_two, three};
    for (size_t i = 0; i < 3; i++) {
        struct told *of = told_of(told, 5, lanes[i]);
        testrun(of);
        testrun(1 == of->messages);
        testrun(3 == of->count);
        for (size_t k = 0; k < 3; k++)
            testrun(told_ssrc(of, lanes[k]));
    }

    /* (7) a loop which is the only one of a new session: its mixer mixes what
     * it had to ignore for the one before */

    ov_interconnect_i_release_lanes(self, y);
    one = ov_interconnect_i_get_lane(self, x, "one", true);
    testrun(one);
    testrun(run_told(self, loop, told, 5));

    struct told *of_one = told_of(told, 5, one);
    testrun(of_one);
    testrun(1 == of_one->messages);
    testrun(0 == of_one->count);

    /* (8) without any timer: the spare one tells them */

    testrun(ov_interconnect_i_get_lane(self, x, "two", true));
    testrun(OV_TIMER_INVALID != self->ignore.timer);
    ov_event_loop_timer_unset(loop, self->ignore.timer, NULL);
    self->ignore.timer = OV_TIMER_INVALID;
    ov_interconnect_i_ignore_update(self);
    testrun(run_told(self, loop, told, 5));
    testrun(1 == of_one->messages);
    testrun(2 == of_one->count);

    // (9) a mixer which cannot be told is tried again, later

    testrun(ov_interconnect_i_get_lane(self, x, "three", true));
    ov_app *app = self->app.mixer;
    self->app.mixer = NULL;
    ov_interconnect_i_ignore_update(self);
    testrun(self->ignore.retry || (OV_TIMER_INVALID != self->ignore.timer));
    ov_event_loop_timer_unset(loop, self->ignore.timer, NULL);
    self->ignore.timer = OV_TIMER_INVALID;
    ov_interconnect_i_ignore_update(self);
    testrun(self->ignore.retry);

    // ... at once with the next change
    ov_interconnect_i_lanes_changed(self);
    testrun(!self->ignore.retry);
    self->app.mixer = app;
    testrun(run_told(self, loop, told, 5));
    testrun(1 == of_one->messages);
    testrun(3 == of_one->count);

    for (size_t i = 0; i < 5; i++) {
        close(told[i].socket);
        free(told[i].text);
    }

    ov_interconnect_i_release_lanes(self, x);

    loops = ov_value_free(loops);
    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* More mixers than are told at once: each of them is told, once */
int test_mixer_ignore_batches(void) {

    enum { LOOPS_USED = IMPL_IGNORE_BATCH + 3 };

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    ov_value *conf = ov_value_object();
    ov_value *interconnect = ov_value_object();
    ov_value *loops = ov_value_object();
    testrun(ov_value_object_set(conf, "interconnect", interconnect));
    testrun(ov_value_object_set(interconnect, "loops", loops));

    char name[20] = {0};

    for (uint16_t i = 0; i < LOOPS_USED; i++) {
        snprintf(name, sizeof(name), "loop%i", i);
        testrun(ov_value_object_set(
            loops, name,
            generate_loop((ov_socket_configuration){
                .host = "224.0.0.1", .port = 60000 + i, .type = UDP})));
    }

    testrun(ov_interconnect_load_loops(self, conf));
    conf = ov_value_free(conf);

    struct told *told = calloc(LOOPS_USED, sizeof(struct told));
    testrun(told);

    for (size_t i = 0; i < LOOPS_USED; i++)
        testrun(told_add(self, loop, &told[i]));

    testrun(run_told(self, loop, told, LOOPS_USED));

    int session = 0;

    for (size_t i = 0; i < LOOPS_USED; i++) {
        snprintf(name, sizeof(name), "loop%zu", i);
        testrun(ov_interconnect_i_get_lane(
            self, (ov_interconnect_session *)&session, name, true));
    }

    testrun(run_told(self, loop, told, LOOPS_USED));

    for (size_t i = 0; i < LOOPS_USED; i++) {
        testrun(1 == told[i].messages);
        testrun(LOOPS_USED == told[i].count);
        close(told[i].socket);
        free(told[i].text);
    }

    free(told);
    ov_interconnect_i_release_lanes(self, (ov_interconnect_session *)&session);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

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
            test_mixer_silent,
            test_mixer_login,
            test_mixer_spawn,
            test_mixer_stop_signals_own_children_only,
            test_mixer_load_start_follows_compaction,
            test_mixer_events,
            test_mixer_close,
            test_mixer_loops,
            test_mixer_ignore,
            test_mixer_ignore_batches,

            domains_deinit);
