/***
        ------------------------------------------------------------------------

        Copyright (c) 2018 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_event_loop_test.c
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2018-12-17

        @ingroup        ov_event_loop

        @brief          Unit tests of ov_event_loop implementation.


        ------------------------------------------------------------------------
*/
#include "../include/ov_event_loop_test_interface.h"
#include "ov_event_loop.c"
#include <poll.h>

#define TEST_SLEEP_USEC 20000

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

/*---------------------------------------------------------------------------*/

int test_ov_event_loop_config_default(void) {

    ov_event_loop_config config = ov_event_loop_config_default();

    testrun(config.max.sockets == OV_EVENT_LOOP_MAX_SOCKETS_DEFAULT);
    testrun(config.max.timers == OV_EVENT_LOOP_MAX_TIMERS_DEFAULT);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_ov_event_loop_config_adapt_to_runtime(void) {

    ov_event_loop_config config = {0};

    struct rlimit file_limit = {0};

    testrun(0 == getrlimit(RLIMIT_NOFILE, &file_limit));

    /*
     *  NOTE on macOS we get RLIM_INFINITY
     */

    // check we got a limit range
    testrun(file_limit.rlim_max > 1);
    // testrun(file_limit.rlim_max != RLIM_INFINITY);

    config = ov_event_loop_config_adapt_to_runtime(config);
    testrun(config.max.sockets == OV_EVENT_LOOP_SOCKETS_MIN);
    testrun(config.max.timers == OV_EVENT_LOOP_TIMERS_MIN);

    config.max.sockets = file_limit.rlim_max + 1;

    config = ov_event_loop_config_adapt_to_runtime(config);
    // testrun(config.max.sockets == file_limit.rlim_max);
    testrun(config.max.timers == OV_EVENT_LOOP_TIMERS_MIN);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int check_config_timers_max(void) {

    /* Timers are capped whatever the limit of files is: the poll loop
     * allocated UINT32_MAX of them with an unlimited one, and indexes its
     * heap with 32 bits */

    struct rlimit limit = {0};
    testrun(0 == getrlimit(RLIMIT_NOFILE, &limit));

    const uint32_t max = OV_EVENT_LOOP_TIMERS_MAX;

    ov_event_loop_config below = ov_event_loop_config_adapt_to_runtime(
        (ov_event_loop_config){.max.timers = max - 1});
    ov_event_loop_config at = ov_event_loop_config_adapt_to_runtime(
        (ov_event_loop_config){.max.timers = max});
    ov_event_loop_config above = ov_event_loop_config_adapt_to_runtime(
        (ov_event_loop_config){.max.timers = max + 1});
    ov_event_loop_config most = ov_event_loop_config_adapt_to_runtime(
        (ov_event_loop_config){.max.timers = UINT32_MAX});

    testrun(below.max.timers <= max - 1);
    testrun(at.max.timers <= max);
    testrun(above.max.timers <= max);
    testrun(most.max.timers <= max);

    // a limit of files above it: the cap is what limits
    if ((RLIM_INFINITY == limit.rlim_cur) || (limit.rlim_cur > max)) {

        testrun(max - 1 == below.max.timers);
        testrun(max == at.max.timers);
        testrun(max == above.max.timers);
        testrun(max == most.max.timers);

    } else {

        testrun_log("limit of files %" PRIu64 " not above the cap: "
                    "cap not tested on its own",
                    (uint64_t)limit.rlim_cur);
    }

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_ov_event_loop_cast(void) {

    ov_event_loop loop = {0};

    testrun(!ov_event_loop_cast(&loop));
    testrun(ov_event_loop_set_type(&loop, 0));
    testrun(ov_event_loop_cast(&loop));

    for (uint32_t i = 0; i <= 0xffff; i++) {

        loop.magic_byte = i;
        if (i == OV_EVENT_LOOP_MAGIC_BYTE) {
            testrun(ov_event_loop_cast(&loop));
        } else {
            testrun(!ov_event_loop_cast(&loop));
        }

        loop.magic_byte = OV_EVENT_LOOP_MAGIC_BYTE;
        loop.type = i;
        testrun(ov_event_loop_cast(&loop));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static volatile sig_atomic_t g_signum = -1;

static void sighandler_sigpipe(int signum) { g_signum = signum; }

/*----------------------------------------------------------------------------*/

static volatile sig_atomic_t g_stopped = 0;

static bool event_loop_stop_mockup(ov_event_loop *loop) {

    UNUSED(loop);
    g_stopped = 1;

    return true;
}

/*----------------------------------------------------------------------------*/

int test_ov_event_loop_setup_signals(void) {

    testrun(!ov_event_loop_setup_signals(0));

    testrun(SIGPIPE != g_signum);

    signal(SIGPIPE, sighandler_sigpipe);

    // POSIX delivers unblocked self-signals synchronously before kill() returns
    kill(getpid(), SIGPIPE);

    testrun(SIGPIPE == g_signum);
    g_signum = -1;

    ov_event_loop loop = {

        .stop = event_loop_stop_mockup,
    };

    testrun(ov_event_loop_set_type(&loop, 0x1234));

    testrun(ov_event_loop_setup_signals(&loop));

    struct sigaction sigpipe_action = {0};
    testrun(0 == sigaction(SIGPIPE, NULL, &sigpipe_action));
    testrun(SIG_IGN == sigpipe_action.sa_handler);
    testrun(0 == (sigpipe_action.sa_flags & (SA_NOCLDSTOP | SA_NOCLDWAIT)));

    kill(getpid(), SIGINT);

    testrun(g_signum == -1);

    kill(getpid(), SIGINT);

    testrun(g_signum == -1);
    testrun(g_stopped == 1);

    // SIGTERM stops the loop as well, instead of ending the process
    g_stopped = 0;
    kill(getpid(), SIGTERM);

    testrun(g_stopped == 1);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_ov_event_loop_set_type(void) {

    ov_event_loop loop = {0};

    testrun(!ov_event_loop_set_type(NULL, 0));

    for (uint32_t i = 0; i <= 0xffff; i++) {

        loop.magic_byte = i;
        testrun(ov_event_loop_set_type(&loop, i));
        testrun(loop.magic_byte == OV_EVENT_LOOP_MAGIC_BYTE);
        testrun(loop.type == i);
    }

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_ov_event_loop_free(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());

    testrun(loop);
    testrun(loop->free);

    ov_event_loop *(*free_loop)(ov_event_loop *) = NULL;

    testrun(NULL == ov_event_loop_free(NULL));

    loop->magic_byte = 1;
    testrun(loop == ov_event_loop_free(loop));
    loop->magic_byte = OV_EVENT_LOOP_MAGIC_BYTE;
    testrun(NULL == ov_event_loop_free(loop));

    loop = ov_event_loop_default(ov_event_loop_config_default());

    free_loop = loop->free;
    loop->free = NULL;
    testrun(loop == ov_event_loop_free(loop));

    loop->free = free_loop;
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_event_loop_default(void) {

    /* just check we have a default loop providing all functionatily
     * actual functionality is tested over interface tests */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());

    testrun(loop);
    testrun(loop->free);

    testrun(loop->is_running);
    testrun(loop->stop);
    testrun(loop->run);

    testrun(loop->callback.set);
    testrun(loop->callback.unset);

    testrun(loop->timer.set);
    testrun(loop->timer.unset);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool cb(int socket, uint8_t events, void *data) {

    if (socket == 0) { /* unused */
    };
    if (events == 0) { /* unused */
    };

    char *buffer = (char *)data;

    if (buffer)
        recv(socket, buffer, 512, 0);

    return true;
}

/*----------------------------------------------------------------------------*/

int test_ov_event_add_default_connection_accept(void) {

    char buffer[512] = {0};

    int max_sockets = 100;
    int max_timers = 100;

    int sockets[max_sockets];
    memset(sockets, 0, sizeof(sockets));

    ov_event_loop_config config = {

        .max.sockets = max_sockets, .max.timers = max_timers};

    ov_socket_configuration socket_config = {

        .host = "localhost", .type = TCP

    };

    ov_event_loop *loop = ov_event_loop_default(config);
    testrun(loop);
    testrun(loop->is_running(loop) == false);

    socket_config.type = TCP;
    int socketTCP = ov_socket_create(socket_config, false, NULL);
    socket_config.type = UDP;
    int socketUDP = ov_socket_create(socket_config, false, NULL);
    socket_config.type = LOCAL;
    int socketLOCAL = ov_socket_create(socket_config, false, NULL);

    testrun(0 < socketTCP);
    testrun(0 < socketUDP);
    testrun(0 < socketLOCAL);

    testrun(!ov_event_add_default_connection_accept(NULL, 0, 0, NULL, NULL));
    testrun(!ov_event_add_default_connection_accept(
        NULL, socketTCP, OV_EVENT_IO_IN, &buffer, cb));
    /* -1: 0 is stdin, a socket when the test runs with one as stdin */
    testrun(!ov_event_add_default_connection_accept(loop, -1, OV_EVENT_IO_IN,
                                                    &buffer, cb));
    testrun(!ov_event_add_default_connection_accept(loop, socketTCP, 0, &buffer,
                                                    cb));
    testrun(!ov_event_add_default_connection_accept(
        loop, socketTCP, OV_EVENT_IO_IN, NULL, NULL));

    // TCP OK
    testrun(ov_event_add_default_connection_accept(
        loop, socketTCP, OV_EVENT_IO_IN, &buffer, cb));

    // LOCAL OK
    testrun(ov_event_add_default_connection_accept(
        loop, socketLOCAL, OV_EVENT_IO_IN, &buffer, cb));

    // UDP NOK
    testrun(!ov_event_add_default_connection_accept(
        loop, socketUDP, OV_EVENT_IO_IN, &buffer, cb));

    testrun(ov_socket_get_config(socketTCP, &socket_config, NULL, NULL));
    int client = ov_socket_create(socket_config, true, NULL);
    testrun(client > 0);
    testrun(strlen(buffer) == 0);
    loop->run(loop, OV_RUN_ONCE);
    testrun(0 < send(client, "1234", 4, 0));

    /* the accept and the data may take a run of the loop each: poll with
     * timeout so the loop wakes immediately when the socket is ready */
    for (size_t i = 0; (i < 100) && (0 == buffer[0]); ++i) {
        loop->run(loop, 10 * 1000);
    }

    fprintf(stdout, "buffer %s\n", buffer);

    // check data from buffer (MUST be accepted, as data was send)
    testrun(0 == strncmp(buffer, "1234", 4));

    testrun(ov_event_remove_default_connection_accept(loop, socketTCP));
    testrun(ov_event_remove_default_connection_accept(loop, socketLOCAL));

    // remove allready removed
    testrun(ov_event_remove_default_connection_accept(loop, socketTCP));
    testrun(ov_event_remove_default_connection_accept(loop, socketLOCAL));

    // remove on non accept socket
    testrun(ov_event_remove_default_connection_accept(loop, socketUDP));

    testrun(NULL == ov_event_loop_free(loop));
    unlink("localhost");

    close(socketTCP);
    close(socketUDP);
    close(socketLOCAL);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_event_remove_default_connection_accept(void) {

    // tested with @see test_ov_event_add_default_connection_accept
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_event_loop_config_from_value(void) {

    ov_value *obj = NULL;
    ov_value *val = NULL;
    ov_value *input = ov_value_object();

    ov_event_loop_config config = ov_event_loop_config_from_value(NULL);
    testrun(0 == config.max.sockets);
    testrun(0 == config.max.timers);

    config = ov_event_loop_config_from_value(input);
    testrun(0 == config.max.sockets);
    testrun(0 == config.max.timers);

    val = ov_value_number(1);
    testrun(ov_value_object_set(input, OV_EVENT_LOOP_KEY_MAX_SOCKETS, val));

    config = ov_event_loop_config_from_value(input);
    testrun(1 == config.max.sockets);
    testrun(0 == config.max.timers);

    val = ov_value_number(2);
    testrun(ov_value_object_set(input, OV_EVENT_LOOP_KEY_MAX_TIMERS, val));

    config = ov_event_loop_config_from_value(input);
    testrun(1 == config.max.sockets);
    testrun(2 == config.max.timers);

    /*
     *      Check outer object with KEY OV_EVENT_LOOP_KEY
     */

    obj = ov_value_object();

    config = ov_event_loop_config_from_value(obj);
    testrun(0 == config.max.sockets);
    testrun(0 == config.max.timers);

    testrun(ov_value_object_set(obj, OV_EVENT_LOOP_KEY, input));

    config = ov_event_loop_config_from_value(obj);
    testrun(1 == config.max.sockets);
    testrun(2 == config.max.timers);

    testrun(NULL == ov_value_free(obj));

    /*
     *      Check out of range
     */

    input = ov_value_object();

    val = ov_value_number(UINT32_MAX + 1);
    testrun(ov_value_object_set(input, OV_EVENT_LOOP_KEY_MAX_SOCKETS, val));

    config = ov_event_loop_config_from_value(input);
    testrun(0 == config.max.sockets);
    testrun(0 == config.max.timers);

    testrun(ov_value_object_del(input, OV_EVENT_LOOP_KEY_MAX_SOCKETS));

    val = ov_value_number(UINT32_MAX);
    testrun(ov_value_object_set(input, OV_EVENT_LOOP_KEY_MAX_SOCKETS, val));

    config = ov_event_loop_config_from_value(input);
    testrun(UINT32_MAX == config.max.sockets);
    testrun(0 == config.max.timers);

    testrun(ov_value_object_del(input, OV_EVENT_LOOP_KEY_MAX_SOCKETS));

    val = ov_value_number(UINT32_MAX + 1);
    testrun(ov_value_object_set(input, OV_EVENT_LOOP_KEY_MAX_SOCKETS, val));

    config = ov_event_loop_config_from_value(input);
    testrun(0 == config.max.sockets);
    testrun(0 == config.max.timers);

    /* input was created anew for the range checks, the timers were never
     * set in it (deleting a missing key is false with ov_value) */
    testrun(!ov_value_object_has(input, OV_EVENT_LOOP_KEY_MAX_TIMERS));
    testrun(!ov_value_object_del(input, OV_EVENT_LOOP_KEY_MAX_TIMERS));

    val = ov_value_number(UINT32_MAX);
    testrun(ov_value_object_set(input, OV_EVENT_LOOP_KEY_MAX_TIMERS, val));

    config = ov_event_loop_config_from_value(input);
    testrun(0 == config.max.sockets);
    testrun(UINT32_MAX == config.max.timers);

    testrun(NULL == ov_value_free(input));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_event_loop_config_to_value(void) {

    ov_value *val = NULL;
    ov_event_loop_config config = {0};

    val = ov_event_loop_config_to_value(config);
    testrun(val);
    testrun(0 == ov_value_get_number(
                     ov_value_object_get(val, OV_EVENT_LOOP_KEY_MAX_TIMERS)));
    testrun(0 == ov_value_get_number(
                     ov_value_object_get(val, OV_EVENT_LOOP_KEY_MAX_SOCKETS)));
    val = ov_value_free(val);

    val = ov_event_loop_config_to_value(config);
    testrun(val);
    testrun(0 == ov_value_get_number(
                     ov_value_object_get(val, OV_EVENT_LOOP_KEY_MAX_TIMERS)));
    testrun(0 == ov_value_get_number(
                     ov_value_object_get(val, OV_EVENT_LOOP_KEY_MAX_SOCKETS)));
    val = ov_value_free(val);

    config.max.sockets = 15;
    config.max.timers = 1;

    val = ov_event_loop_config_to_value(config);
    testrun(val);
    testrun(1 == ov_value_get_number(
                     ov_value_object_get(val, OV_EVENT_LOOP_KEY_MAX_TIMERS)));
    testrun(15 == ov_value_get_number(
                      ov_value_object_get(val, OV_EVENT_LOOP_KEY_MAX_SOCKETS)));
    val = ov_value_free(val);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

static size_t accepted_connections = 0;

static bool count_connection_io(int socket, uint8_t events, void *data) {

    UNUSED(socket);
    UNUSED(events);
    UNUSED(data);
    ++accepted_connections;
    return true;
}

/*----------------------------------------------------------------------------*/

int check_accept_without_descriptors(void) {

    /* No file descriptor is left for a connection: it stayed in the queue
     * of the listener, which stayed readable - the accept callback was
     * called over and over. The connection is closed instead. */

    // less sockets than the limit set below: poll refuses more entries
    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 32, .max.timers = 32});
    testrun(loop);

    ov_socket_configuration socket_config = {.host = "127.0.0.1",
                                             .type = TCP};

    int server = ov_socket_create(socket_config, false, NULL);
    testrun(0 < server);
    testrun(ov_socket_ensure_nonblocking(server));
    testrun(ov_socket_get_config(server, &socket_config, NULL, NULL));

    testrun(ov_event_add_default_connection_accept(
        loop, server, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR,
        NULL, count_connection_io));

    int client = ov_socket_create(socket_config, true, NULL);
    testrun(0 < client);
    testrun(ov_socket_ensure_nonblocking(client));

    // use up all file descriptors
    struct rlimit saved = {0};
    testrun(0 == getrlimit(RLIMIT_NOFILE, &saved));

    struct rlimit limited = saved;
    limited.rlim_cur = 64;
    testrun(0 == setrlimit(RLIMIT_NOFILE, &limited));

    int used[64] = {0};
    size_t count = 0;

    for (; count < 64; count++) {
        used[count] = dup(server);
        if (used[count] < 0)
            break;
    }

    testrun(count < 64);
    testrun(EMFILE == errno);

    accepted_connections = 0;
    loop->run(loop, 100 * 1000);

    for (size_t i = 0; i < count; i++)
        close(used[i]);

    testrun(0 == setrlimit(RLIMIT_NOFILE, &saved));

    testrun(0 == accepted_connections);

    // the connection is closed, it does not wait for a descriptor
    char byte = 0;
    ssize_t bytes = -1;
    struct pollfd pfd = {.fd = client, .events = POLLIN};

    for (size_t i = 0; (i < 100) && (bytes < 0); i++) {

        if (0 < poll(&pfd, 1, 10)) {
            bytes = recv(client, &byte, 1, 0);
            if ((bytes < 0) && (ECONNRESET == errno))
                bytes = 0;
        }
    }

    testrun(0 == bytes);
    close(client);

    // ... and the listener accepts again
    client = ov_socket_create(socket_config, true, NULL);
    testrun(0 < client);
    testrun(1 == send(client, "x", 1, 0));

    for (size_t i = 0; (i < 50) && (0 == accepted_connections); i++)
        loop->run(loop, 10 * 1000);

    testrun(0 < accepted_connections);

    close(client);
    testrun(ov_event_remove_default_connection_accept(loop, server));
    testrun(NULL == ov_event_loop_free(loop));
    close(server);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_free_of_implementation(void) {

    /* A loop freed by its own free was still the loop the signal handler
     * stops. */

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 10, .max.timers = 10});
    testrun(loop);

    // whatever the tests before left registered
    g_event_loop = 0;

    testrun(ov_event_loop_setup_signals(loop));
    testrun(loop == g_event_loop);

    testrun(NULL == loop->free(loop));
    testrun(NULL == g_event_loop);

    // not stop() of freed memory
    event_loop_stop_sighandler(SIGINT);

    // another loop is not forgotten by the free of this one
    ov_event_loop *one = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 10, .max.timers = 10});
    ov_event_loop *two = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 10, .max.timers = 10});
    testrun(one);
    testrun(two);

    testrun(ov_event_loop_setup_signals(one));
    testrun(one == g_event_loop);
    testrun(NULL == two->free(two));
    testrun(one == g_event_loop);

    testrun(NULL == ov_event_loop_free(one));
    testrun(NULL == g_event_loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A loop which records what it is called with. */

static struct {

    ov_event_loop *self;

    size_t run_calls;
    uint64_t run_usec;
    bool run_result;

    size_t stop_calls;
    bool stop_result;

    size_t free_calls;
    bool free_refused;

    size_t set_calls;
    int set_socket;
    uint8_t set_events;
    void *set_userdata;
    bool (*set_callback)(int, uint8_t, void *);
    bool set_result;

    size_t unset_calls;
    int unset_socket;
    void *unset_userdata;
    bool unset_result;

    size_t timer_set_calls;
    uint64_t timer_usec;
    void *timer_data;
    bool (*timer_callback)(uint32_t, void *);
    uint32_t timer_result;

    size_t timer_unset_calls;
    uint32_t timer_unset_id;
    void *timer_unset_userdata;
    bool timer_unset_result;

} mock = {0};

static bool mock_run(ov_event_loop *self, uint64_t max_runtime_usec) {

    mock.self = self;
    mock.run_calls++;
    mock.run_usec = max_runtime_usec;
    return mock.run_result;
}

static bool mock_stop(ov_event_loop *self) {

    mock.self = self;
    mock.stop_calls++;
    return mock.stop_result;
}

static ov_event_loop *mock_free(ov_event_loop *self) {

    mock.self = self;
    mock.free_calls++;
    return mock.free_refused ? self : NULL;
}

static bool mock_set(ov_event_loop *self, int socket, uint8_t events,
                     void *userdata,
                     bool (*callback)(int socket_fd, uint8_t events,
                                      void *userdata)) {

    mock.self = self;
    mock.set_calls++;
    mock.set_socket = socket;
    mock.set_events = events;
    mock.set_userdata = userdata;
    mock.set_callback = callback;
    return mock.set_result;
}

static bool mock_unset(ov_event_loop *self, int socket, void **userdata) {

    mock.self = self;
    mock.unset_calls++;
    mock.unset_socket = socket;
    if (userdata)
        *userdata = mock.unset_userdata;
    return mock.unset_result;
}

static uint32_t mock_timer_set(ov_event_loop *self, uint64_t relative_usec,
                               void *data,
                               bool (*callback)(uint32_t id, void *data)) {

    mock.self = self;
    mock.timer_set_calls++;
    mock.timer_usec = relative_usec;
    mock.timer_data = data;
    mock.timer_callback = callback;
    return mock.timer_result;
}

static bool mock_timer_unset(ov_event_loop *self, uint32_t id,
                             void **userdata) {

    mock.self = self;
    mock.timer_unset_calls++;
    mock.timer_unset_id = id;
    if (userdata)
        *userdata = mock.timer_unset_userdata;
    return mock.timer_unset_result;
}

static bool mock_timer_callback(uint32_t id, void *data) {

    UNUSED(id);
    UNUSED(data);
    return true;
}

static ov_event_loop mock_loop(void) {

    memset(&mock, 0, sizeof(mock));

    ov_event_loop loop = {
        .run = mock_run,
        .stop = mock_stop,
        .free = mock_free,
        .callback.set = mock_set,
        .callback.unset = mock_unset,
        .timer.set = mock_timer_set,
        .timer.unset = mock_timer_unset,
    };

    ov_event_loop_set_type(&loop, 0x4d4d);
    return loop;
}

static size_t count_accept_containers(const ov_event_loop *loop, int socket) {

    size_t count = 0;

    for (struct accept_container *c = g_accept_containers; c; c = c->next) {

        if ((c->loop == loop) && ((-1 == socket) || (c->socket == socket)))
            count++;
    }

    return count;
}

/*----------------------------------------------------------------------------*/

int check_loop_functions_forwarded(void) {

    ov_event_loop loop = mock_loop();
    /* On the heap: gcc 13 follows the pointer into the free of the accept
     * containers (which never frees what it does not track) and refuses
     * to build with a stack object there */
    int *marker = calloc(1, sizeof(int));
    testrun(marker);

    // run
    testrun(!ov_event_loop_run(NULL, 100));
    testrun(0 == mock.run_calls);

    testrun(!ov_event_loop_run(&loop, 100));
    testrun(1 == mock.run_calls);
    testrun(100 == mock.run_usec);
    testrun(&loop == mock.self);

    mock.run_result = true;
    testrun(ov_event_loop_run(&loop, UINT64_MAX));
    testrun(2 == mock.run_calls);
    testrun(UINT64_MAX == mock.run_usec);

    // stop
    testrun(!ov_event_loop_stop(NULL));
    testrun(0 == mock.stop_calls);
    testrun(!ov_event_loop_stop(&loop));
    testrun(1 == mock.stop_calls);
    mock.stop_result = true;
    testrun(ov_event_loop_stop(&loop));
    testrun(2 == mock.stop_calls);

    // timers
    testrun(OV_TIMER_INVALID ==
            ov_event_loop_timer_set(NULL, 10, marker, mock_timer_callback));
    testrun(0 == mock.timer_set_calls);

    mock.timer_result = 4711;
    testrun(4711 ==
            ov_event_loop_timer_set(&loop, 10, marker, mock_timer_callback));
    testrun(1 == mock.timer_set_calls);
    testrun(10 == mock.timer_usec);
    testrun(marker == mock.timer_data);
    testrun(mock_timer_callback == mock.timer_callback);

    void *userdata = NULL;
    testrun(!ov_event_loop_timer_unset(NULL, 4711, &userdata));
    testrun(0 == mock.timer_unset_calls);
    testrun(NULL == userdata);

    mock.timer_unset_userdata = marker;
    testrun(!ov_event_loop_timer_unset(&loop, 4711, &userdata));
    testrun(1 == mock.timer_unset_calls);
    testrun(4711 == mock.timer_unset_id);
    testrun(marker == userdata);

    mock.timer_unset_result = true;
    testrun(ov_event_loop_timer_unset(&loop, 12, NULL));
    testrun(2 == mock.timer_unset_calls);
    testrun(12 == mock.timer_unset_id);

    // socket callbacks
    mock.set_result = true;
    testrun(!ov_event_loop_set(NULL, 5, OV_EVENT_IO_IN, marker, cb));
    testrun(!ov_event_loop_set(&loop, -1, OV_EVENT_IO_IN, marker, cb));
    testrun(!ov_event_loop_set(NULL, -1, OV_EVENT_IO_IN, marker, cb));
    testrun(0 == mock.set_calls);

    testrun(ov_event_loop_set(&loop, 5, OV_EVENT_IO_IN | OV_EVENT_IO_ERR,
                              marker, cb));
    testrun(1 == mock.set_calls);
    testrun(5 == mock.set_socket);
    testrun((OV_EVENT_IO_IN | OV_EVENT_IO_ERR) == mock.set_events);
    testrun(marker == mock.set_userdata);
    testrun(cb == mock.set_callback);

    // 0 is a descriptor
    testrun(ov_event_loop_set(&loop, 0, OV_EVENT_IO_OUT, NULL, cb));
    testrun(2 == mock.set_calls);
    testrun(0 == mock.set_socket);
    testrun(OV_EVENT_IO_OUT == mock.set_events);
    testrun(NULL == mock.set_userdata);

    mock.set_result = false;
    testrun(!ov_event_loop_set(&loop, 5, OV_EVENT_IO_IN, marker, cb));
    testrun(3 == mock.set_calls);

    userdata = NULL;
    testrun(!ov_event_loop_unset(NULL, 5, &userdata));
    testrun(0 == mock.unset_calls);

    mock.unset_userdata = marker;
    testrun(!ov_event_loop_unset(&loop, 5, &userdata));
    testrun(1 == mock.unset_calls);
    testrun(5 == mock.unset_socket);
    testrun(marker == userdata);

    mock.unset_result = true;
    testrun(ov_event_loop_unset(&loop, 6, NULL));
    testrun(2 == mock.unset_calls);
    testrun(6 == mock.unset_socket);

    free(marker);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_loop_registration(void) {

    // whatever the tests before left registered
    g_event_loop = 0;

    ov_event_loop one = mock_loop();
    ov_event_loop two = mock_loop();

    // nobody to stop
    event_loop_stop_sighandler(SIGINT);
    testrun(0 == mock.stop_calls);
    testrun(0 == g_sighandler_active);

    testrun(!register_loop(NULL));
    testrun(NULL == g_event_loop);

    testrun(ov_event_loop_setup_signals(&one));
    testrun(&one == g_event_loop);

    // one loop only, the first one stays
    testrun(!ov_event_loop_setup_signals(&two));
    testrun(&one == g_event_loop);
    testrun(!ov_event_loop_setup_signals(&one));
    testrun(&one == g_event_loop);

    // the signal stops the loop registered
    mock.stop_result = true;
    kill(getpid(), SIGINT);
    testrun(1 == mock.stop_calls);
    testrun(&one == mock.self);

    kill(getpid(), SIGTERM);
    testrun(2 == mock.stop_calls);
    testrun(0 == g_sighandler_active);

    // a loop without stop
    one.stop = NULL;
    kill(getpid(), SIGINT);
    testrun(2 == mock.stop_calls);
    testrun(0 == g_sighandler_active);
    one.stop = mock_stop;

    // another loop does not unregister the one registered
    testrun(!unregister_event_loop(&two));
    testrun(&one == g_event_loop);

    ov_event_loop_forget(NULL);
    testrun(&one == g_event_loop);
    ov_event_loop_forget(&two);
    testrun(&one == g_event_loop);

    // ... neither when it is freed
    testrun(NULL == ov_event_loop_free(&two));
    testrun(1 == mock.free_calls);
    testrun(&two == mock.self);
    testrun(&one == g_event_loop);

    // forget
    ov_event_loop_forget(&one);
    testrun(NULL == g_event_loop);

    kill(getpid(), SIGINT);
    testrun(2 == mock.stop_calls);

    // nothing registered
    testrun(unregister_event_loop(&one));
    testrun(NULL == g_event_loop);

    // unregister the loop registered
    testrun(ov_event_loop_setup_signals(&two));
    testrun(&two == g_event_loop);
    testrun(unregister_event_loop(&two));
    testrun(NULL == g_event_loop);

    // free unregisters, whatever the free of the loop says
    testrun(ov_event_loop_setup_signals(&one));
    testrun(&one == g_event_loop);

    mock.free_refused = true;
    testrun(&one == ov_event_loop_free(&one));
    testrun(2 == mock.free_calls);
    testrun(&one == mock.self);
    testrun(NULL == g_event_loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_config_adapt_to_limit(void) {

    struct rlimit saved = {0};
    testrun(0 == getrlimit(RLIMIT_NOFILE, &saved));

    struct rlimit limited = saved;
    limited.rlim_cur = 100;

    if ((RLIM_INFINITY != saved.rlim_max) && (saved.rlim_max < 100))
        limited.rlim_cur = saved.rlim_max;

    uint32_t limit = (uint32_t)limited.rlim_cur;

    testrun(0 == setrlimit(RLIMIT_NOFILE, &limited));

    ov_event_loop_config more = ov_event_loop_config_adapt_to_runtime(
        (ov_event_loop_config){.max.sockets = limit + 1,
                               .max.timers = limit + 1});

    ov_event_loop_config most = ov_event_loop_config_adapt_to_runtime(
        (ov_event_loop_config){.max.sockets = UINT32_MAX,
                               .max.timers = UINT32_MAX});

    ov_event_loop_config same = ov_event_loop_config_adapt_to_runtime(
        (ov_event_loop_config){.max.sockets = limit, .max.timers = limit});

    ov_event_loop_config less = ov_event_loop_config_adapt_to_runtime(
        (ov_event_loop_config){.max.sockets = limit - 1, .max.timers = 2});

    ov_event_loop_config mixed = ov_event_loop_config_adapt_to_runtime(
        (ov_event_loop_config){.max.sockets = 3, .max.timers = limit + 10});

    ov_event_loop_config none =
        ov_event_loop_config_adapt_to_runtime((ov_event_loop_config){0});

    testrun(0 == setrlimit(RLIMIT_NOFILE, &saved));

    testrun(limit == more.max.sockets);
    testrun(limit == more.max.timers);
    testrun(limit == most.max.sockets);
    testrun(limit == most.max.timers);
    testrun(limit == same.max.sockets);
    testrun(limit == same.max.timers);
    testrun(limit - 1 == less.max.sockets);
    testrun(2 == less.max.timers);
    testrun(3 == mixed.max.sockets);
    testrun(limit == mixed.max.timers);
    testrun(OV_EVENT_LOOP_SOCKETS_MIN == none.max.sockets);
    testrun(OV_EVENT_LOOP_TIMERS_MIN == none.max.timers);

#if defined(__APPLE__)

    /* never more than poll() takes, whatever the limit is: the poll loop
     * polls 2 wakeup sockets more (a limit above OPEN_MAX, if allowed) */
    struct rlimit high = saved;
    if ((RLIM_INFINITY == high.rlim_max) || (high.rlim_max > OPEN_MAX + 100))
        high.rlim_cur = OPEN_MAX + 100;
    const bool raised = (0 == setrlimit(RLIMIT_NOFILE, &high));

    most = ov_event_loop_config_adapt_to_runtime(
        (ov_event_loop_config){.max.sockets = UINT32_MAX, .max.timers = 5});

    testrun(0 == setrlimit(RLIMIT_NOFILE, &saved));

    testrun(most.max.sockets <= OPEN_MAX - 2);
    if (raised && (high.rlim_cur > OPEN_MAX))
        testrun(OPEN_MAX - 2 == most.max.sockets);
    testrun(5 == most.max.timers);

#endif

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_config_from_value_range(void) {

    ov_value *input = ov_value_object();
    testrun(input);

    // one number out of range: none is used
    testrun(ov_value_object_set(input, OV_EVENT_LOOP_KEY_MAX_SOCKETS,
                                ov_value_number(10)));
    testrun(ov_value_object_set(input, OV_EVENT_LOOP_KEY_MAX_TIMERS,
                                ov_value_number(20)));

    ov_event_loop_config config = ov_event_loop_config_from_value(input);
    testrun(10 == config.max.sockets);
    testrun(20 == config.max.timers);

    testrun(ov_value_object_set(input, OV_EVENT_LOOP_KEY_MAX_SOCKETS,
                                ov_value_number(-1)));
    config = ov_event_loop_config_from_value(input);
    testrun(0 == config.max.sockets);
    testrun(0 == config.max.timers);

    testrun(ov_value_object_set(input, OV_EVENT_LOOP_KEY_MAX_SOCKETS,
                                ov_value_double(1e300)));
    config = ov_event_loop_config_from_value(input);
    testrun(0 == config.max.sockets);
    testrun(0 == config.max.timers);

    testrun(ov_value_object_set(input, OV_EVENT_LOOP_KEY_MAX_SOCKETS,
                                ov_value_number(10)));
    testrun(ov_value_object_set(input, OV_EVENT_LOOP_KEY_MAX_TIMERS,
                                ov_value_number(-1)));
    config = ov_event_loop_config_from_value(input);
    testrun(0 == config.max.sockets);
    testrun(0 == config.max.timers);

    testrun(ov_value_object_set(input, OV_EVENT_LOOP_KEY_MAX_TIMERS,
                                ov_value_number((double)UINT32_MAX + 1)));
    config = ov_event_loop_config_from_value(input);
    testrun(0 == config.max.sockets);
    testrun(0 == config.max.timers);

    ov_value *infinite = ov_value_double(INFINITY);

    if (infinite) {

        testrun(ov_value_object_set(input, OV_EVENT_LOOP_KEY_MAX_TIMERS,
                                    infinite));
        config = ov_event_loop_config_from_value(input);
        testrun(0 == config.max.sockets);
        testrun(0 == config.max.timers);
    }

    infinite = ov_value_double(-INFINITY);

    if (infinite) {

        testrun(ov_value_object_set(input, OV_EVENT_LOOP_KEY_MAX_TIMERS,
                                    ov_value_number(20)));
        testrun(ov_value_object_set(input, OV_EVENT_LOOP_KEY_MAX_SOCKETS,
                                    infinite));
        config = ov_event_loop_config_from_value(input);
        testrun(0 == config.max.sockets);
        testrun(0 == config.max.timers);
    }

    // both at the end of the range
    testrun(ov_value_object_set(input, OV_EVENT_LOOP_KEY_MAX_SOCKETS,
                                ov_value_number(UINT32_MAX)));
    testrun(ov_value_object_set(input, OV_EVENT_LOOP_KEY_MAX_TIMERS,
                                ov_value_number(UINT32_MAX)));
    config = ov_event_loop_config_from_value(input);
    testrun(UINT32_MAX == config.max.sockets);
    testrun(UINT32_MAX == config.max.timers);

    // written and read back
    config = (ov_event_loop_config){.max.sockets = 123, .max.timers = 456};
    ov_value *written = ov_event_loop_config_to_value(config);
    testrun(written);
    testrun(2 == ov_value_object_count(written));

    ov_event_loop_config read = ov_event_loop_config_from_value(written);
    testrun(123 == read.max.sockets);
    testrun(456 == read.max.timers);

    written = ov_value_free(written);
    input = ov_value_free(input);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_accept_callback_descriptor_0(void) {

    /* A process without stdin: its first socket is 0, and no connection was
     * accepted at a listener 0. */

    ov_event_loop loop = mock_loop();

    struct accept_container container = {
        .loop = &loop, .events = OV_EVENT_IO_IN, .callback = cb};

    ov_socket_configuration config = {.host = "127.0.0.1", .type = TCP};

    int server = ov_socket_create(config, false, NULL);
    testrun(0 < server);
    testrun(ov_socket_ensure_nonblocking(server));
    testrun(ov_socket_get_config(server, &config, NULL, NULL));

    int client = ov_socket_create(config, true, NULL);
    testrun(0 < client);

    struct pollfd pfd = {.fd = server, .events = POLLIN};
    testrun(1 == poll(&pfd, 1, 10000));

    // (-1: there is none, closed again below)
    const int in = dup(0);
    const bool moved = (0 == dup2(server, 0));

    mock.set_result = true;
    const bool accepted = accept_callback(0, OV_EVENT_IO_IN, &container);

    if (-1 != in) {
        dup2(in, 0);
        close(in);
    } else {
        close(0);
    }

    testrun(moved);
    testrun(accepted);
    testrun(1 == mock.set_calls);
    testrun(0 < mock.set_socket);

    close(mock.set_socket);
    close(client);
    close(server);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_accept_callback_cases(void) {

    ov_event_loop loop = mock_loop();
    int marker = 0;

    struct accept_container container = {
        .loop = &loop,
        .socket = 5,
        .events = OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE,
        .data = &marker,
        .callback = cb,
    };

    struct accept_container no_loop = container;
    no_loop.loop = NULL;

    ov_socket_configuration socket_config = {.host = "127.0.0.1",
                                             .type = TCP};

    int server = ov_socket_create(socket_config, false, NULL);
    testrun(0 < server);
    testrun(ov_socket_ensure_nonblocking(server));
    testrun(ov_socket_get_config(server, &socket_config, NULL, NULL));

    // arguments
    testrun(!accept_callback(server, OV_EVENT_IO_IN, NULL));
    testrun(!accept_callback(server, OV_EVENT_IO_IN, &no_loop));
    testrun(!accept_callback(0, OV_EVENT_IO_IN, &container));
    testrun(!accept_callback(-1, OV_EVENT_IO_IN, &container));
    testrun(0 == mock.set_calls);
    testrun(0 == mock.unset_calls);

    // not readable: nothing to accept
    testrun(!accept_callback(server, 0, &container));
    testrun(!accept_callback(server, OV_EVENT_IO_OUT, &container));
    testrun(0 == mock.set_calls);
    testrun(0 == mock.unset_calls);

    // readable, but nobody connected
    testrun(!accept_callback(server, OV_EVENT_IO_IN, &container));
    testrun(0 == mock.set_calls);

    // no socket
    int fds[2] = {-1, -1};
    testrun(0 == pipe(fds));
    testrun(!accept_callback(fds[0], OV_EVENT_IO_IN, &container));
    testrun(0 == mock.set_calls);
    close(fds[0]);
    close(fds[1]);

    // no listener
    ov_socket_configuration udp_config = {.host = "127.0.0.1", .type = UDP};
    int udp = ov_socket_create(udp_config, false, NULL);
    testrun(0 < udp);
    testrun(ov_socket_ensure_nonblocking(udp));
    testrun(!accept_callback(udp, OV_EVENT_IO_IN, &container));
    testrun(0 == mock.set_calls);
    close(udp);

    /* A connection: it is set in the loop with what the container holds. */

    int client = ov_socket_create(socket_config, true, NULL);
    testrun(0 < client);

    ov_socket_data client_data = {0};
    testrun(ov_socket_get_data(client, &client_data, NULL));

    mock.set_result = true;

    struct pollfd pfd = {.fd = server, .events = POLLIN};
    testrun(1 == poll(&pfd, 1, 1000));

    testrun(accept_callback(server, OV_EVENT_IO_IN, &container));
    testrun(1 == mock.set_calls);
    testrun(&loop == mock.self);
    testrun(container.events == mock.set_events);
    testrun(&marker == mock.set_userdata);
    testrun(cb == mock.set_callback);

    int connection = mock.set_socket;
    testrun(0 < connection);
    testrun(connection != server);
    testrun(connection != client);

    // nonblocking, not handed on to a process started, and of the client
    testrun(0 != (O_NONBLOCK & fcntl(connection, F_GETFL, 0)));
    testrun(0 != (FD_CLOEXEC & fcntl(connection, F_GETFD, 0)));

    ov_socket_data remote = {0};
    testrun(ov_socket_get_data(connection, NULL, &remote));
    testrun(remote.port == client_data.port);

    testrun(3 == send(client, "abc", 3, 0));

    pfd = (struct pollfd){.fd = connection, .events = POLLIN};
    testrun(1 == poll(&pfd, 1, 1000));

    char buffer[10] = {0};
    testrun(3 == recv(connection, buffer, sizeof(buffer), 0));
    testrun(0 == memcmp(buffer, "abc", 3));

    close(connection);
    close(client);

    /* The loop does not take the connection: it is closed. */

    client = ov_socket_create(socket_config, true, NULL);
    testrun(0 < client);

    pfd = (struct pollfd){.fd = server, .events = POLLIN};
    testrun(1 == poll(&pfd, 1, 1000));

    mock.set_result = false;
    mock.set_socket = -1;

    testrun(!accept_callback(server, OV_EVENT_IO_IN | OV_EVENT_IO_OUT,
                             &container));
    testrun(2 == mock.set_calls);

    connection = mock.set_socket;
    testrun(0 < connection);

    errno = 0;
    testrun(-1 == fcntl(connection, F_GETFD, 0));
    testrun(EBADF == errno);

    // the client sees the end of the connection
    pfd = (struct pollfd){.fd = client, .events = POLLIN};
    testrun(1 == poll(&pfd, 1, 1000));

    ssize_t bytes = recv(client, buffer, sizeof(buffer), 0);
    testrun((0 == bytes) || ((-1 == bytes) && (ECONNRESET == errno)));
    close(client);

    /* Close and error of the listener: its callback is unset. */

    // the loop does not know the socket
    mock.unset_result = false;
    testrun(!accept_callback(server, OV_EVENT_IO_CLOSE, &container));
    testrun(1 == mock.unset_calls);
    testrun(server == mock.unset_socket);

    testrun(!accept_callback(server, OV_EVENT_IO_ERR, &container));
    testrun(2 == mock.unset_calls);

    // unset, without userdata
    mock.unset_result = true;
    mock.unset_userdata = NULL;
    testrun(accept_callback(server, OV_EVENT_IO_CLOSE, &container));
    testrun(3 == mock.unset_calls);

    // unset, with userdata which is no container known: not freed
    mock.unset_userdata = &container;
    testrun(accept_callback(server, OV_EVENT_IO_ERR | OV_EVENT_IO_IN,
                            &container));
    testrun(4 == mock.unset_calls);
    testrun(server == mock.unset_socket);
    testrun(&loop == container.loop);
    testrun(cb == container.callback);

    // close wins over readable: nothing was accepted
    testrun(2 == mock.set_calls);

    // unset, with a container known: removed and freed
    struct accept_container *known = calloc(1, sizeof(struct accept_container));
    testrun(known);
    *known = container;
    known->socket = server;
    known->next = NULL;

    accept_container_register(known);
    testrun(1 == count_accept_containers(&loop, server));

    mock.unset_userdata = known;
    testrun(accept_callback(server, OV_EVENT_IO_CLOSE, known));
    testrun(5 == mock.unset_calls);
    testrun(0 == count_accept_containers(&loop, -1));

    close(server);

    /* A local listener. */

    char dir[] = "/tmp/ov_event_loop_test_XXXXXX";
    testrun(mkdtemp(dir));

    ov_socket_configuration local_config = {.type = LOCAL};
    snprintf(local_config.host, sizeof(local_config.host), "%s/s", dir);

    server = ov_socket_create(local_config, false, NULL);
    testrun(0 < server);

    client = ov_socket_create(local_config, true, NULL);
    testrun(0 < client);

    mock.set_result = true;
    mock.set_socket = -1;

    testrun(accept_callback(server, OV_EVENT_IO_IN, &container));
    testrun(3 == mock.set_calls);

    connection = mock.set_socket;
    testrun(0 < connection);
    testrun(0 != (O_NONBLOCK & fcntl(connection, F_GETFL, 0)));

    testrun(2 == send(client, "xy", 2, 0));

    pfd = (struct pollfd){.fd = connection, .events = POLLIN};
    testrun(1 == poll(&pfd, 1, 1000));
    testrun(2 == recv(connection, buffer, sizeof(buffer), 0));
    testrun(0 == memcmp(buffer, "xy", 2));

    close(connection);
    close(client);
    testrun(0 == ov_socket_close_local(server));
    testrun(0 == rmdir(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_accept_containers(void) {

    ov_event_loop loop = mock_loop();
    ov_event_loop other = mock_loop();
    /* On the heap, as gcc 13 refuses to build a free which could reach a
     * stack object: what is not tracked is not freed */
    int *marker = calloc(1, sizeof(int));
    testrun(marker);

    ov_socket_configuration socket_config = {.host = "127.0.0.1",
                                             .type = TCP};

    int server = ov_socket_create(socket_config, false, NULL);
    int second = ov_socket_create(socket_config, false, NULL);
    testrun(0 < server);
    testrun(0 < second);

    testrun(!ov_event_remove_default_connection_accept(NULL, server));
    testrun(0 == mock.unset_calls);

    // the loop refuses the socket: no container is kept
    mock.set_result = false;
    testrun(!ov_event_add_default_connection_accept(
        &loop, server, OV_EVENT_IO_IN, marker, cb));
    testrun(1 == mock.set_calls);
    testrun(0 == count_accept_containers(&loop, -1));

    // no socket
    int fds[2] = {-1, -1};
    testrun(0 == pipe(fds));
    testrun(!ov_event_add_default_connection_accept(
        &loop, fds[0], OV_EVENT_IO_IN, marker, cb));
    testrun(1 == mock.set_calls);
    close(fds[0]);
    close(fds[1]);

    /* The listener is set for IN, CLOSE and ERR, whatever the events of
     * the connections are. */

    mock.set_result = true;
    testrun(ov_event_add_default_connection_accept(
        &loop, server, OV_EVENT_IO_OUT, marker, cb));
    testrun(2 == mock.set_calls);
    testrun(&loop == mock.self);
    testrun(server == mock.set_socket);
    testrun((OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR) ==
            mock.set_events);
    testrun(accept_callback == mock.set_callback);

    struct accept_container *container = mock.set_userdata;
    testrun(container);
    testrun(&loop == container->loop);
    testrun(server == container->socket);
    testrun(OV_EVENT_IO_OUT == container->events);
    testrun(marker == container->data);
    testrun(cb == container->callback);

    testrun(1 == count_accept_containers(&loop, server));

    // a spare descriptor is kept for the day none is left
    testrun(-1 != g_spare_fd);

    // set again: one container for the socket, the new one
    testrun(ov_event_add_default_connection_accept(
        &loop, server, OV_EVENT_IO_IN, NULL, count_connection_io));
    testrun(3 == mock.set_calls);
    testrun(1 == count_accept_containers(&loop, server));

    container = mock.set_userdata;
    testrun(OV_EVENT_IO_IN == container->events);
    testrun(NULL == container->data);
    testrun(count_connection_io == container->callback);
    testrun(container == g_accept_containers);

    // more listeners, more loops
    testrun(ov_event_add_default_connection_accept(
        &loop, second, OV_EVENT_IO_IN, NULL, cb));
    struct accept_container *of_second = mock.set_userdata;

    testrun(ov_event_add_default_connection_accept(
        &other, server, OV_EVENT_IO_IN, NULL, cb));

    testrun(2 == count_accept_containers(&loop, -1));
    testrun(1 == count_accept_containers(&loop, server));
    testrun(1 == count_accept_containers(&loop, second));
    testrun(1 == count_accept_containers(&other, -1));

    // remove: the container the loop hands back is freed
    mock.unset_calls = 0;
    mock.unset_result = true;
    mock.unset_userdata = container;

    testrun(ov_event_remove_default_connection_accept(&loop, server));
    testrun(1 == mock.unset_calls);
    testrun(server == mock.unset_socket);
    testrun(0 == count_accept_containers(&loop, server));
    testrun(1 == count_accept_containers(&loop, second));
    testrun(1 == count_accept_containers(&other, server));

    // the loop knows nothing of the socket
    mock.unset_result = false;
    mock.unset_userdata = NULL;
    testrun(!ov_event_remove_default_connection_accept(&loop, server));
    testrun(2 == mock.unset_calls);
    testrun(1 == count_accept_containers(&loop, -1));

    // free of nothing, and of something which is no container known
    testrun(NULL == accept_container_free(NULL));
    testrun(NULL == accept_container_free(marker));
    testrun(1 == count_accept_containers(&loop, -1));
    testrun(1 == count_accept_containers(&other, -1));

    // a container in the middle of the list
    testrun(ov_event_add_default_connection_accept(
        &loop, server, OV_EVENT_IO_IN, NULL, cb));
    testrun(2 == count_accept_containers(&loop, -1));
    testrun(NULL == accept_container_free(of_second));
    testrun(0 == count_accept_containers(&loop, second));
    testrun(1 == count_accept_containers(&loop, server));
    testrun(1 == count_accept_containers(&other, server));

    // a loop forgotten leaves the containers of the others
    testrun(ov_event_add_default_connection_accept(
        &loop, second, OV_EVENT_IO_IN, NULL, cb));
    testrun(2 == count_accept_containers(&loop, -1));

    ov_event_loop_forget(&loop);
    testrun(0 == count_accept_containers(&loop, -1));
    testrun(1 == count_accept_containers(&other, -1));

    // a loop freed as well, if it is freed indeed
    mock.free_refused = true;
    testrun(&other == ov_event_loop_free(&other));
    testrun(1 == count_accept_containers(&other, -1));

    mock.free_refused = false;
    testrun(NULL == ov_event_loop_free(&other));
    testrun(0 == count_accept_containers(&other, -1));

    accept_containers_purge_loop(NULL);

    close(server);
    close(second);

    free(marker);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_spare_descriptor(void) {

    ov_socket_configuration socket_config = {.host = "127.0.0.1",
                                             .type = TCP};

    int server = ov_socket_create(socket_config, false, NULL);
    testrun(0 < server);
    testrun(ov_socket_ensure_nonblocking(server));
    testrun(ov_socket_get_config(server, &socket_config, NULL, NULL));

    // without a descriptor in reserve the connection stays where it is
    if (-1 != g_spare_fd) {
        close(g_spare_fd);
        g_spare_fd = -1;
    }

    int client = ov_socket_create(socket_config, true, NULL);
    testrun(0 < client);

    struct pollfd pfd = {.fd = server, .events = POLLIN};
    testrun(1 == poll(&pfd, 1, 1000));

    ov_event_loop_drain_emfile_accept(server);
    testrun(-1 == g_spare_fd);

    int connection = accept(server, NULL, NULL);
    testrun(-1 < connection);
    close(connection);
    close(client);

    // reserved once
    ov_event_loop_reserve_spare_fd();
    testrun(-1 != g_spare_fd);

    int spare = g_spare_fd;
    ov_event_loop_reserve_spare_fd();
    testrun(spare == g_spare_fd);
    testrun(0 != (FD_CLOEXEC & fcntl(spare, F_GETFD, 0)));

    // with it the connection is accepted and closed
    client = ov_socket_create(socket_config, true, NULL);
    testrun(0 < client);

    pfd = (struct pollfd){.fd = server, .events = POLLIN};
    testrun(1 == poll(&pfd, 1, 1000));

    ov_event_loop_drain_emfile_accept(server);

    // ... a descriptor is in reserve again
    testrun(-1 != g_spare_fd);
    testrun(-1 != fcntl(g_spare_fd, F_GETFD, 0));

    errno = 0;
    testrun(-1 == accept(server, NULL, NULL));
    testrun((EAGAIN == errno) || (EWOULDBLOCK == errno));

    pfd = (struct pollfd){.fd = client, .events = POLLIN};
    testrun(1 == poll(&pfd, 1, 1000));

    char byte = 0;
    ssize_t bytes = recv(client, &byte, 1, 0);
    testrun((0 == bytes) || ((-1 == bytes) && (ECONNRESET == errno)));

    close(client);

    // nothing to accept: the reserve is kept
    ov_event_loop_drain_emfile_accept(server);
    testrun(-1 != g_spare_fd);
    testrun(-1 != fcntl(g_spare_fd, F_GETFD, 0));

    close(server);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_event_loop_config_from_value);
    testrun_test(test_ov_event_loop_config_to_value);

    testrun_test(test_ov_event_loop_config_default);
    testrun_test(test_ov_event_loop_config_adapt_to_runtime);

    testrun_test(test_ov_event_loop_cast);
    testrun_test(check_config_timers_max);
    testrun_test(test_ov_event_loop_setup_signals);
    testrun_test(test_ov_event_loop_set_type);
    testrun_test(test_ov_event_loop_free);

    testrun_test(test_ov_event_add_default_connection_accept);
    testrun_test(test_ov_event_remove_default_connection_accept);
    testrun_test(check_accept_without_descriptors);
    testrun_test(check_free_of_implementation);

    testrun_test(check_loop_functions_forwarded);
    testrun_test(check_loop_registration);
    testrun_test(check_config_adapt_to_limit);
    testrun_test(check_config_from_value_range);
    testrun_test(check_accept_callback_cases);
    testrun_test(check_accept_callback_descriptor_0);
    testrun_test(check_accept_containers);
    testrun_test(check_spare_descriptor);

    OV_EVENT_LOOP_PERFORM_INTERFACE_TESTS(ov_event_loop_default);

    return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

testrun_run(all_tests);
