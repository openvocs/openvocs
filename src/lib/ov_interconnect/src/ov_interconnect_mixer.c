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
        @file           ov_interconnect_mixer.c
        @author         Töpfer, Markus

        @date           2026-01-15

        Mixer registration, assignment, respawn and callbacks.

        ------------------------------------------------------------------------
*/
#include "ov_interconnect_internal.h"
#include <errno.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      #MIXER #EVENTS
 *
 *      ------------------------------------------------------------------------
 */

struct container2 {

    ov_interconnect *self;
    int mixer_socket;
    bool assigned;
};

/*----------------------------------------------------------------------------*/

static bool assign_mixer(const void *key, void *val, void *data) {

    if (!key)
        return true;
    struct container2 *container = (struct container2 *)data;

    if (container->assigned)
        return true;

    ov_interconnect_loop *loop = (ov_interconnect_loop *)val;

    if (!ov_interconnect_loop_has_mixer(loop)) {

        if (ov_interconnect_loop_assign_mixer(loop)) {
            container->assigned = true;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool assign_mixer_to_loops(ov_interconnect *self, int socket) {

    if (!self)
        goto error;

    struct container2 container = (struct container2){
        .self = self, .mixer_socket = socket, .assigned = false};

    return ov_interconnect_i_for_each_lane(self->loops, &container,
                                           assign_mixer);

error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool address_is_loopback(const struct sockaddr_storage *sa) {

    if (!sa)
        return false;

    switch (sa->ss_family) {

    case AF_UNIX:
        return true;

    case AF_INET: {

        const struct sockaddr_in *in = (const struct sockaddr_in *)sa;
        return (127 == (ntohl(in->sin_addr.s_addr) >> 24));
    }

    case AF_INET6: {

        const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)sa;

        if (IN6_IS_ADDR_LOOPBACK(&in6->sin6_addr))
            return true;

        if (IN6_IS_ADDR_V4MAPPED(&in6->sin6_addr))
            return (127 == in6->sin6_addr.s6_addr[12]);

        return false;
    }

    default:
        break;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* The mixers are processes this instance starts at its own host. They log
 * in with the password of mixer_process.password (the app of the mixers
 * requires it), and in addition, whoever connects from some other host is
 * no mixer of this instance. */
static bool mixer_is_local(int socket, ov_socket_data *remote) {

    ov_socket_data local = {0};

    if (!remote || !ov_socket_get_data(socket, &local, remote))
        return false;

    if (address_is_loopback(&remote->sa))
        return true;

    if (local.sa.ss_family != remote->sa.ss_family)
        return false;

    local.host[OV_HOST_NAME_MAX - 1] = 0;
    remote->host[OV_HOST_NAME_MAX - 1] = 0;

    return ((0 != local.host[0]) && (0 == strcmp(local.host, remote->host)));
}

/*----------------------------------------------------------------------------*/

static bool unassign_mixer_if_match(const void *key, void *val, void *data) {

    if (!key)
        return true;

    int socket = (int)(intptr_t)data;
    ov_interconnect_loop *loop = (ov_interconnect_loop *)val;

    if (loop && (ov_interconnect_loop_get_mixer(loop) == socket))
        ov_interconnect_loop_unassign_mixer(loop, socket);

    return true;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_event_mixer_register(void *userdata, const char *event_name,
                                 int socket, const ov_value *input) {

    ov_interconnect *self = ov_interconnect_cast(userdata);
    if (!self || !event_name || !input)
        goto error;

    ov_socket_data remote = {0};

    if (!mixer_is_local(socket, &remote)) {

        ov_log_error("mixer register at %i from %s:%i, which is not this "
                     "host - closing",
                     socket, remote.host, remote.port);

        ov_app_close(self->app.mixer, socket);
        goto error;
    }

    // unassign any loop still holding this socket if mixer re-registers
    ov_interconnect_i_for_each_lane(self->loops, (void *)(intptr_t)socket,
                                    unassign_mixer_if_match);

    if (!ov_mixer_registry_register_mixer(self->mixers, socket, &remote))
        goto error;

    ov_log_debug("registered mixer %s:%i", remote.host, remote.port);

    /* The mixers start and log in: the ones which are still missing do not
     * wait any longer for it */

    if ((1 < self->respawn.attempts) &&
        (OV_TIMER_INVALID != self->respawn.timer)) {

        ov_event_loop_timer_unset(self->config.loop, self->respawn.timer, NULL);
        self->respawn.timer = OV_TIMER_INVALID;
    }

    self->respawn.attempts = 0;
    ov_interconnect_i_mixer_supervise(self);

    if (self->config.mixer_configure) {

        ov_value *out = ov_mixer_msg_configure(self->config.mixer);
        ov_app_send(self->app.mixer, socket, out);
        out = ov_value_free(out);
    }

    assign_mixer_to_loops(self, socket);

    return;
error:
    return;
}

/*----------------------------------------------------------------------------*/

struct container3 {

    int socket;
    ov_interconnect_loop *loop;
};

/*----------------------------------------------------------------------------*/

static bool find_loop_by_mixer(const void *key, void *val, void *data) {

    if (!key)
        return true;

    struct container3 *container = (struct container3 *)data;

    if (container->loop)
        return true;

    ov_interconnect_loop *loop = (ov_interconnect_loop *)val;
    int socket = ov_interconnect_loop_get_mixer(loop);

    if (socket == container->socket)
        container->loop = loop;

    return true;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_event_mixer_acquire(void *userdata, const char *event_name,
                                int socket, const ov_value *input) {

    ov_interconnect *self = ov_interconnect_cast(userdata);
    if (!self || !event_name || !input)
        goto error;

    if (!ov_value_api_get_response(input) && !ov_value_api_get_error(input))
        goto error;

    bool success = false;

    if (0 == ov_value_api_get_error_code(input))
        success = true;

    struct container3 container =
        (struct container3){.loop = NULL, .socket = socket};

    ov_interconnect_i_for_each_lane(self->loops, &container,
                                    find_loop_by_mixer);

    if (success && container.loop) {

        ov_value *out = ov_mixer_msg_join(
            ov_interconnect_loop_get_loop_data(container.loop));

        ov_app_send(self->app.mixer, socket, out);
        out = ov_value_free(out);

    } else {

        ov_log_error("Acquire not successful for mixer socket %i", socket);
        if (container.loop)
            ov_interconnect_loop_unassign_mixer(container.loop, socket);
        ov_interconnect_drop_mixer(self, socket);
    }

    return;
error:
    return;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_event_mixer_join(void *userdata, const char *event_name, int socket,
                             const ov_value *input) {

    ov_interconnect *self = ov_interconnect_cast(userdata);
    if (!self || !event_name || !input)
        goto error;

    if (!ov_value_api_get_response(input) && !ov_value_api_get_error(input))
        goto error;

    bool success = false;

    if (0 == ov_value_api_get_error_code(input))
        success = true;

    struct container3 container =
        (struct container3){.loop = NULL, .socket = socket};

    ov_interconnect_i_for_each_lane(self->loops, &container,
                                    find_loop_by_mixer);

    if (success && container.loop) {

        ov_log_info("MIXER for loop %s - joined",
                    ov_interconnect_loop_get_name(container.loop));

    } else {

        ov_log_error("Join not successful for mixer socket %i", socket);
        if (container.loop)
            ov_interconnect_loop_unassign_mixer(container.loop, socket);
        ov_interconnect_drop_mixer(self, socket);
    }

    return;
error:
    return;
}



/*
 *      ------------------------------------------------------------------------
 *
 *      CALLBACK FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/*----------------------------------------------------------------------------*/

static bool unassign_mixer(const void *key, void *val, void *data){

    if (!key) return true;

    ov_interconnect_loop *loop = (ov_interconnect_loop *)val;
    int socket = (int)(intptr_t)data;

    // the loops of the mixer only, each loop "lost" its mixer otherwise
    if (ov_interconnect_loop_get_mixer(loop) == socket)
        ov_interconnect_loop_unassign_mixer(loop, socket);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool assign_new_mixer(const void *key, void *val, void *data){

    if (!key) return true;
    UNUSED(data);

    ov_interconnect_loop *loop = (ov_interconnect_loop *)val;

    if (!ov_interconnect_loop_has_mixer(loop)) {
        ov_interconnect_loop_assign_mixer(loop);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* True as long as pid is a child of this process which was not reaped
 * yet. The mixers which ended are reaped by ov_os (SIGCHLD), from then on
 * the system may give the PID to any other process: a PID which is no
 * child of us any more must not get a signal. WNOWAIT leaves the child
 * to be reaped by ov_os. */
static bool mixer_is_own_child(pid_t pid) {

    if (pid <= 0)
        return false;

    siginfo_t info = {0};
    int r = 0;

    do {
        r = waitid(P_PID, (id_t)pid, &info, WEXITED | WNOHANG | WNOWAIT);
    } while ((-1 == r) && (EINTR == errno));

    return (0 == r);
}

/*----------------------------------------------------------------------------*/

/* A child which ended does not run, whether it was reaped or not */
static bool mixer_is_running(pid_t pid) {

    if (pid <= 0)
        return false;

    siginfo_t info = {0};
    int r = 0;

    do {
        info.si_pid = 0;
        r = waitid(P_PID, (id_t)pid, &info, WEXITED | WNOHANG | WNOWAIT);
    } while ((-1 == r) && (EINTR == errno));

    return (0 == r) && (0 == info.si_pid);
}

/*----------------------------------------------------------------------------*/

static void mixer_pids_compact(ov_interconnect *self) {

    if (!self || !self->spawned_mixers.pids)
        return;

    /* Each PID dropped in front of load_start moves the mixers of the load
     * one to the front: an index taken before pointed behind the first of
     * them, and the roll back of a failed load left those running. */

    size_t load_start = self->spawned_mixers.load_start;

    if (load_start > self->spawned_mixers.count)
        load_start = self->spawned_mixers.count;

    size_t dropped_before_load = 0;

    size_t write = 0;
    for (size_t i = 0; i < self->spawned_mixers.count; i++) {
        pid_t pid = self->spawned_mixers.pids[i];
        if (!mixer_is_own_child(pid)) {
            if (i < load_start)
                dropped_before_load++;
            continue;
        }
        self->spawned_mixers.pids[write++] = pid;
    }
    self->spawned_mixers.count = write;
    self->spawned_mixers.load_start = load_start - dropped_before_load;
}

/*----------------------------------------------------------------------------*/

/* SIGTERM for pid if it is a child of us which was not reaped yet. ov_os
 * keeps it from being reaped while the signal is sent: the PID cannot be
 * given to another process in between. */
static bool mixer_terminate_own_child(pid_t pid) {

    return ov_os_terminate((int)pid, SIGTERM);
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_mixer_stop_from(ov_interconnect *self,
                                       size_t start_index) {

    if (!self || !self->spawned_mixers.pids)
        return;

    if (start_index > self->spawned_mixers.count)
        return;

    for (size_t i = start_index; i < self->spawned_mixers.count; i++) {
        (void)mixer_terminate_own_child(self->spawned_mixers.pids[i]);
    }
    self->spawned_mixers.count = start_index;

    if (self->spawned_mixers.load_start > start_index)
        self->spawned_mixers.load_start = start_index;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_mixer_stop_all(ov_interconnect *self) {

    if (!self)
        return;

    ov_interconnect_i_mixer_stop_from(self, 0);
    free(self->spawned_mixers.pids);
    self->spawned_mixers.pids = NULL;
    self->spawned_mixers.count = 0;
    self->spawned_mixers.capacity = 0;
    self->spawned_mixers.load_start = 0;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_i_mixer_spawn(ov_interconnect *self) {

    if (!self)
        return false;

    if (self->config.mixer_process.disabled)
        return true;

    mixer_pids_compact(self);

    if (self->spawned_mixers.count >= self->spawned_mixers.capacity) {
        size_t new_cap = (0 == self->spawned_mixers.capacity)
                             ? 16
                             : self->spawned_mixers.capacity * 2;
        if (new_cap < self->spawned_mixers.capacity ||
            new_cap > (SIZE_MAX / sizeof(pid_t))) {
            return false;
        }
        pid_t *next =
            realloc(self->spawned_mixers.pids, new_cap * sizeof(pid_t));
        if (!next)
            return false;
        self->spawned_mixers.pids = next;
        self->spawned_mixers.capacity = new_cap;
    }

    char port[32] = {0};
    snprintf(port, sizeof(port), "%i", self->config.socket.mixer.port);

    char const *args[] = {"-h", self->config.socket.mixer.host,
                          "-p", port,
                          "-l", self->mixer_login,
                          NULL, NULL,
                          NULL};

    char working_dir[PATH_MAX] = "/";

    if (0 != self->config.mixer_process.control[0]) {

        args[6] = "-c";
        args[7] = self->config.mixer_process.control;

        // the paths within the config are the same as for us
        if (!getcwd(working_dir, sizeof(working_dir))) {
            ov_log_error("failed to get the working directory of the mixers");
            return false;
        }
    }

    int r = ov_os_spawn(working_dir, self->config.mixer_process.binary, args,
                        false);

    if (r <= 0) {
        ov_log_error("failed to start a mixer process %s.",
                     self->config.mixer_process.binary);
        return false;
    }

    self->spawned_mixers.pids[self->spawned_mixers.count++] = (pid_t)r;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool count_lane(const void *key, void *loop, void *data) {

    if (key && loop)
        (*(size_t *)data)++;

    return true;
}

/*----------------------------------------------------------------------------*/

/* One mixer for each loop, and one for each additional lane */
static size_t mixers_wanted(const ov_interconnect *self) {

    size_t count = 0;
    ov_interconnect_i_for_each_lane(self->loops, &count, count_lane);
    return count;
}

/*----------------------------------------------------------------------------*/

static size_t mixers_registered(ov_interconnect *self) {

    return ov_mixer_registry_count_mixers(self->mixers).mixers;
}

/*----------------------------------------------------------------------------*/

/* Some mixer this instance starts is not registered (yet) */
static bool mixers_incomplete(ov_interconnect *self) {

    return !self->config.mixer_process.disabled &&
           (mixers_registered(self) < mixers_wanted(self));
}

/*----------------------------------------------------------------------------*/

/* The number of processes to be started: a process which runs is not
 * missing, it registers (again) on its own. */
static size_t mixers_missing(ov_interconnect *self) {

    if (!mixers_incomplete(self))
        return 0;

    const size_t wanted = mixers_wanted(self);
    const size_t registered = mixers_registered(self);

    size_t running = 0;

    for (size_t i = 0; i < self->spawned_mixers.count; i++) {

        if (mixer_is_running(self->spawned_mixers.pids[i]))
            running++;
    }

    const size_t there = (registered > running) ? registered : running;

    return (wanted > there) ? wanted - there : 0;
}

/*----------------------------------------------------------------------------*/

static bool mixer_respawn(uint32_t timer, void *data);

/* Set the timer if it is needed and not set. false if there is none. */
static bool mixer_respawn_arm(ov_interconnect *self) {

    if (OV_TIMER_INVALID != self->respawn.timer)
        return true;

    if ((0 == self->respawn.pending) && !mixers_incomplete(self))
        return true;

    uint64_t delay = IMPL_MIXER_RESPAWN_USEC;

    for (size_t i = 1;
         (i < self->respawn.attempts) && (delay < IMPL_MIXER_RESPAWN_MAX_USEC);
         i++)
        delay *= 2;

    if (delay > IMPL_MIXER_RESPAWN_MAX_USEC)
        delay = IMPL_MIXER_RESPAWN_MAX_USEC;

    self->respawn.timer = ov_event_loop_timer_set(self->config.loop, delay,
                                                  self, mixer_respawn);

    if (OV_TIMER_INVALID != self->respawn.timer)
        return true;

    ov_log_error("no timer to start the missing mixers");
    return false;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_mixer_supervise(ov_interconnect *self) {

    if (!self || self->closing)
        return;

    if (mixer_respawn_arm(self))
        return;

    /* Without timer nobody looks after the mixers until the next call: the
     * start is not delayed. What fails now is tried with the next call. */

    if ((0 < mixers_missing(self)) && ov_interconnect_i_mixer_spawn(self) &&
        (0 < self->respawn.pending))
        self->respawn.pending--;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_mixer_start_missing(ov_interconnect *self) {

    if (!self || self->closing)
        return;

    size_t missing = (0 == self->respawn.attempts) ? mixers_missing(self) : 0;

    while ((0 < missing) && ov_interconnect_i_mixer_spawn(self))
        missing--;

    ov_interconnect_i_mixer_supervise(self);
}

/*----------------------------------------------------------------------------*/

/* One process for each run of the timer, as long as some mixer is missing.
 * A start which failed is still pending. */
static bool mixer_respawn(uint32_t timer, void *data) {

    UNUSED(timer);

    ov_interconnect *self = ov_interconnect_cast(data);
    if (!self)
        return false;

    self->respawn.timer = OV_TIMER_INVALID;

    if (self->closing)
        return true;

    bool started = true;

    if (0 < mixers_missing(self))
        started = ov_interconnect_i_mixer_spawn(self);

    if (started && (0 < self->respawn.pending))
        self->respawn.pending--;

    if (mixers_incomplete(self) && (self->respawn.attempts < SIZE_MAX))
        self->respawn.attempts++;

    mixer_respawn_arm(self);

    return true;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_cb_mixer_close(void *userdata, int socket) {

    ov_interconnect *self = ov_interconnect_cast(userdata);
    if (!self)
        return;

    if (socket == self->socket.mixer)
        self->socket.mixer = -1;

    /* Each close of whatever connection of the mixer socket started a new
     * mixer process at once: the close of the listener, as well as
     * anybody who connected and closed again, as often as he wanted to. */

    ov_mixer_data mixer = ov_mixer_registry_get_socket(self->mixers, socket);
    bool registered = ((socket > 0) && (mixer.socket == socket));

    intptr_t id = socket;
    ov_interconnect_i_for_each_lane(self->loops, (void *)id, unassign_mixer);
    ov_mixer_registry_unregister_mixer(self->mixers, socket);

    if (self->closing)
        return;

    ov_interconnect_i_for_each_lane(self->loops, NULL, assign_new_mixer);

    if (!registered) {

        // a mixer which failed before its register, or anybody else
        ov_interconnect_i_mixer_supervise(self);
        return;
    }

    /* A mixer is gone, another one is started for it: at most one process
     * within IMPL_MIXER_RESPAWN_USEC, and never more processes than loops
     * waiting for their start. A mixer which fails right after its
     * register is started again and again otherwise, as fast as it
     * fails. */

    size_t max = mixers_wanted(self);
    if (0 == max)
        max = 1;

    if (self->respawn.pending < max)
        self->respawn.pending++;

    ov_interconnect_i_mixer_supervise(self);

    return;
}



bool ov_interconnect_drop_mixer(ov_interconnect *self, int socket) {

    if (!self)
        goto error;

    ov_app_close(self->app.mixer, socket);
    ov_mixer_registry_unregister_mixer(self->mixers, socket);
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_mixer_data ov_interconnect_assign_mixer(ov_interconnect *self,
                                           const char *name) {

    if (!self || !name)
        return (ov_mixer_data){0};

    return ov_mixer_registry_acquire_user(self->mixers, name);
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_send_aquire_mixer(ov_interconnect *self,
                                       ov_mixer_data data,
                                       ov_mixer_forward forward) {

    if (!self)
        return false;

    ov_value *out = ov_mixer_msg_acquire(data.user, forward);
    if (!out)
        return false;

    bool ok = ov_app_send(self->app.mixer, data.socket, out);
    out = ov_value_free(out);
    return ok;
}

