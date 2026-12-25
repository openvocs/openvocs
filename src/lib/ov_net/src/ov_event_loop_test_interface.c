/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_event_loop_test_interface.c
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2019-04-05

        @ingroup        ov_event_loop_test_interface

        @brief          Implementation of


        ------------------------------------------------------------------------
*/

#ifndef OV_TEST_RESOURCE_DIR
#error "Must provide -D OV_TEST_RESOURCE_DIR=value while compiling this file."
#endif

#include "../include/ov_event_loop_test_interface.h"
#include <ov_base/ov_utils.h>
#include <stdlib.h>

#include <ov_base/ov_time.h>

#include <sys/socket.h>
#include <sys/types.h>

#define TEST_DEFAULT_WAIT_USEC 20000

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER
 *
 *      ------------------------------------------------------------------------
 */

/*---------------------------------------------------------------------------*/

struct container1 {

    ov_event_loop *loop;
    uint64_t timemax_usec;
    int done; /* set by run_the_loop_with_timeout when it returns */
};

/*---------------------------------------------------------------------------*/

struct container2 {

    int counter;
    uint64_t start;
    uint64_t timestamp;
    uint64_t timeout;
    ov_event_loop *loop;
};

static void clear_container2(struct container2 *container, size_t num) {
    OV_ASSERT(0 != container);

    for (size_t i = 0; i < num; ++i) {
        container[i] = (struct container2){0};
    }
}

/*---------------------------------------------------------------------------*/

static void *run_the_loop(void *arg) {

    /*
     *      Run the loop within a thread
     */

    ov_event_loop *loop = ov_event_loop_cast(arg);
    if (!loop)
        goto error;

    if (!loop->run(loop, OV_RUN_MAX))
        goto error;

    // DONE exit anyway
error:
    pthread_exit(NULL);
}

/*---------------------------------------------------------------------------*/

static void *run_the_loop_with_timeout(void *arg) {

    struct container1 *container = (struct container1 *)arg;

    ov_event_loop *loop = ov_event_loop_cast(container->loop);
    if (!loop) {
        OV_ASSERT(1 == 0);
        goto error;
    }

    if (!loop->run(loop, container->timemax_usec))
        goto error;

    // DONE exit anyway
error:
    __atomic_store_n(&container->done, 1, __ATOMIC_RELEASE);
    pthread_exit(NULL);
}

/*---------------------------------------------------------------------------*/

static bool dummy_socket_callback(int socket, uint8_t events, void *data) {

    if (socket > 0) { /* unused */
    };
    if (events > 0) { /* unused */
    };
    if (data) { /* unused */
    };
    return true;
}

/*---------------------------------------------------------------------------*/

static bool dummy_timer_callback(uint32_t id, void *data) {

    if (id > 0) { /* unused */
    };
    if (data) { /* unused */
    };
    return true;
}

/*---------------------------------------------------------------------------*/

static bool dummy_callback(int socket, uint8_t events, void *data) {

    if (data || (socket == 0) || (events == 0)) { /* whatever */
    };
    return true;
}

/*---------------------------------------------------------------------------*/

static bool counting_called_callback(int socket, uint8_t events, void *data) {

    if (!data)
        return false;

    errno = 0;

    /* Read by the test while the loop runs in another thread */
    int i = __atomic_load_n((int *)data, __ATOMIC_SEQ_CST);

    size_t size = 5;
    char buffer[size];
    memset(buffer, 0, size);

    /*  @DEV NOTE
     *
     *  recv with MSG_WAIT_ALL was not reading all data on macos,
     *  read is working as expected, to empty the sockets read buffer.
     */
    int r = read(socket, buffer, size);
    usleep(100);

    __atomic_store_n((int *)data, i + 1, __ATOMIC_SEQ_CST);

    fprintf(stdout, "read %i bytes at socket %i - counter is at %i\n", r,
            socket, i + 1);

    if ((socket == 0) || (events == 0)) { /* whatever */
    };
    return true;
}

/*---------------------------------------------------------------------------*/

static bool counting_timer_cb(uint32_t id, void *data) {

    /*
     *      Increase int data counter
     */

    if (!data)
        return false;

    if (id == 0) { /* unused */
    };

    int counter = *(int *)data;
    counter++;
    *(int *)data = counter;

    // testrun_log("counting timer callback with ID %i counter %i", id,
    // counter);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool counting_timestamped_cb(uint32_t id, void *data) {

    if (!data || (id == 0))
        return false;

    struct container2 *container = data;

    container->counter++;
    container->timestamp = ov_time_get_current_time_usecs();
    /*
            testrun_log("counting timestamped counter %i | %"PRIu64,
                    container->counter,
                    container->timestamp);
    */
    return true;
}

/*---------------------------------------------------------------------------*/

static bool counting_timestamped_reset_cb(uint32_t id, void *data) {

    if (!data || (id == 0))
        return false;

    struct container2 *container = data;

    if (!container->loop || !container->loop->timer.set)
        return false;

    container->counter++;
    container->timestamp = ov_time_get_current_time_usecs();

    container->loop->timer.set(container->loop, container->timeout, container,
                               counting_timestamped_reset_cb);

    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TESTS
 *
 *      ------------------------------------------------------------------------
 */

ov_event_loop *(*event_loop_creator)(ov_event_loop_config config);

/*---------------------------------------------------------------------------*/

int test_impl_event_loop_free(void) {

    ov_event_loop_config config = {

        .max.sockets = 10, .max.timers = 10};

    ov_event_loop *loop = event_loop_creator(config);
    testrun(loop);

    // default empty test
    testrun(NULL == loop->free(NULL));
    testrun(NULL == loop->free(loop));

    // check event_loop verification
    loop = event_loop_creator(ov_event_loop_config_default());
    loop->magic_byte = 0;
    testrun(loop == loop->free(loop));
    loop->magic_byte = OV_EVENT_LOOP_MAGIC_BYTE;
    testrun(NULL == loop->free(loop));

    // check with content
    loop = event_loop_creator(ov_event_loop_config_default());

    ov_socket_configuration socket_config = {.host = "localhost", .type = TCP};

    int socket = ov_socket_create(socket_config, false, NULL);
    testrun(socket >= 0);
    testrun(ov_socket_get_config(socket, &socket_config, NULL, NULL));

    // open a client connection
    int client = ov_socket_create(socket_config, true, NULL);
    testrun(client >= 0);

    int opt = 0;
    socklen_t len = sizeof(opt);
    testrun(0 == getsockopt(socket, SOL_SOCKET, SO_ERROR, &opt, &len));
    testrun(0 == opt);
    testrun(0 == getsockopt(client, SOL_SOCKET, SO_ERROR, &opt, &len));
    testrun(0 == opt);

    testrun(loop->callback.set(loop, socket, OV_EVENT_IO_IN, NULL,
                               dummy_socket_callback));

    uint32_t timer_id =
        loop->timer.set(loop, 1000000, NULL, dummy_timer_callback);

    testrun(timer_id > 0);
    testrun(NULL == loop->free(loop));

    // check socket closed
    testrun(0 != getsockopt(socket, SOL_SOCKET, SO_ERROR, &opt, &len));
    testrun(0 == getsockopt(client, SOL_SOCKET, SO_ERROR, &opt, &len));
    // testrun(0 != opt);
    close(client);
    close(socket);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

/* Waits for the runner thread to have started the loop, at most 10 s (a
 * fixed sleep of 10 ms failed on a loaded host). */
static bool wait_until_running(ov_event_loop *loop) {

    for (size_t i = 0; i < 10000; i++) {

        if (loop->is_running(loop))
            return true;

        usleep(1000);
    }

    return loop->is_running(loop);
}

/*---------------------------------------------------------------------------*/

int test_impl_event_loop_is_running(void) {

    pthread_t thread;

    ov_event_loop_config config = {

        .max.sockets = 10, .max.timers = 10};

    ov_event_loop *loop = event_loop_creator(config);
    testrun(loop);
    testrun(loop->is_running(loop) == false);
    testrun(0 == pthread_create(&thread, NULL, run_the_loop, loop));

    testrun(wait_until_running(loop));
    testrun(loop->stop(loop));
    testrun(loop->is_running(loop) == false);
    testrun(0 == pthread_join(thread, NULL));

    testrun(loop->is_running(loop) == false);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_impl_event_loop_stop(void) {

    pthread_t thread = 0;

    ov_event_loop_config config = {

        .max.sockets = 10, .max.timers = 10};

    ov_event_loop *loop = event_loop_creator(config);
    testrun(loop);
    testrun(loop->is_running(loop) == false);

    testrun(!loop->stop(NULL));
    testrun(loop->stop(loop));
    testrun(loop->is_running(loop) == false);

    // a stop before the run is not lost: this would run forever
    testrun(loop->run(loop, OV_RUN_MAX));
    testrun(loop->is_running(loop) == false);

    // ... and ends that run only
    uint64_t start = ov_time_get_current_time_usecs();
    testrun(loop->run(loop, 50000));
    testrun(ov_time_get_current_time_usecs() - start >= 40000);

    // stop with content

    ov_socket_configuration socket_config = {.host = "localhost", .type = TCP};

    int socket = ov_socket_create(socket_config, false, NULL);
    testrun(socket >= 0);

    // reread the socket config
    testrun(ov_socket_get_config(socket, &socket_config, NULL, NULL));
    int client = ov_socket_create(socket_config, true, NULL);
    testrun(client > 0);

    testrun(loop->callback.set(loop, socket, OV_EVENT_IO_IN, NULL,
                               dummy_socket_callback));

    uint32_t timer_id =
        loop->timer.set(loop, 1000000, NULL, dummy_timer_callback);

    testrun(timer_id > 0);

    testrun(loop->is_running(loop) == false);
    testrun(0 == pthread_create(&thread, NULL, run_the_loop, loop));

    testrun(wait_until_running(loop));
    testrun(loop->stop(loop));
    testrun(loop->is_running(loop) == false);

    // trigger io loop over client
    testrun(0 != send(client, "test", 4, 0));
    testrun(loop->is_running(loop) == false);

    close(client);
    close(socket);
    testrun(0 == pthread_join(thread, NULL));
    testrun(loop->is_running(loop) == false);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

/* Stops the loop of the runner thread and joins it: before a test returns
 * (its container is on the stack of the test). A stop before the runner
 * started its loop is repeated until the runner returned. */
static bool stop_and_join(struct container1 *container, pthread_t thread) {

    for (size_t i = 0; i < 10000; i++) {

        if (__atomic_load_n(&container->done, __ATOMIC_ACQUIRE))
            break;

        container->loop->stop(container->loop);
        usleep(1000);
    }

    return 0 == pthread_join(thread, NULL);
}

/* testrun with a runner thread: stopped and joined before the test fails */
#define testrun_joined(test)                                                   \
    do {                                                                       \
        if (!(test)) {                                                         \
            stop_and_join(&container, thread);                                 \
            testrun(test);                                                     \
        }                                                                      \
    } while (0)

/*---------------------------------------------------------------------------*/

int test_impl_event_loop_run(void) {

    pthread_t thread;

    ov_event_loop_config config = {

        .max.sockets = 10, .max.timers = 10};

    ov_socket_configuration socket_config = {

        .host = "localhost", .type = UDP

    };

    int tcount = 0;
    int scount = 0;

    struct container1 container = {0};

    ov_event_loop *loop = event_loop_creator(config);
    testrun(loop);
    testrun(loop->is_running(loop) == false);

    container.loop = loop;
    container.timemax_usec = 1 * 1000 * 1000;

    testrun(0 == pthread_create(&thread, NULL, run_the_loop_with_timeout,
                                &container));

    // allow some dynamic setup time for the runner
    testrun_joined(wait_until_running(loop));
    testrun_log("testloop is running in thread");

    // it stops after its runtime itself
    testrun(0 == pthread_join(thread, NULL));
    testrun(loop->is_running(loop) == false);

    testrun(!loop->run(NULL, 0));

    // run once
    testrun(loop->run(loop, 0));
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(loop->is_running(loop) == false);

    // run 1 usec
    testrun(loop->run(loop, 1));
    usleep(100);
    testrun(loop->is_running(loop) == false);

    // run max
    container.timemax_usec = OV_RUN_MAX;
    container.done = 0;
    testrun(0 == pthread_create(&thread, NULL, run_the_loop_with_timeout,
                                &container));

    // polled with a deadline (a fixed sleep of 10 ms failed now and then)
    testrun_joined(wait_until_running(loop));

    // open a timer
    int id = loop->timer.set(loop, 10000, &tcount, counting_timer_cb);

    testrun_joined(id > 0);

    // open a socket
    int socket = ov_socket_create(socket_config, false, NULL);
    testrun_joined(socket > 0);

    // open a socket callback
    bool set = loop->callback.set(loop, socket, OV_EVENT_IO_IN, &scount,
                                  counting_called_callback);
    if (!set)
        close(socket);
    testrun_joined(set);

    // stop running
    testrun(stop_and_join(&container, thread));
    // (the loop closes the socket of its callback)
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_event_loop_callback_set(void) {

    pthread_t thread;

    int max_sockets = 100;
    int max_timers = 100;
    int i = 0;

    int sockets[max_sockets];
    memset(sockets, 0, sizeof(sockets));

    int opt = 0;
    socklen_t len = sizeof(opt);

    ov_event_loop_config config = {

        .max.sockets = max_sockets, .max.timers = max_timers};

    ov_socket_configuration socket_config = {

        .host = "127.0.0.1", .type = TCP

    };

    ov_event_loop *loop = event_loop_creator(config);
    testrun(loop);
    testrun(loop->is_running(loop) == false);

    // open and check max_sockets
    int first = -1, last = 0;
    for (i = 0; i < 10; i++) {

        sockets[i] = ov_socket_create(socket_config, false, NULL);
        if (first == -1)
            first = sockets[i];

        testrun(sockets[i] >= 0);
        testrun(0 == getsockopt(sockets[i], SOL_SOCKET, SO_ERROR, &opt, &len));

        testrun(0 == opt);
        last = sockets[i];
    }

    // check behaviour
    testrun(!loop->callback.set(NULL, 0, 0, NULL, NULL));
    testrun(
        !loop->callback.set(NULL, first, OV_EVENT_IO_IN, NULL, dummy_callback));
    // (was fd 0, which is a socket if the test is started with one as stdin)
    testrun(!loop->callback.set(loop, -1, OV_EVENT_IO_IN, NULL, dummy_callback));
    testrun(!loop->callback.set(loop, first, 0, NULL, dummy_callback));
    testrun(!loop->callback.set(loop, first, OV_EVENT_IO_IN, NULL, NULL));

    int counter = 0;

    testrun(loop->callback.set(loop, first, OV_EVENT_IO_IN, &counter,
                               counting_called_callback));

    /*
     *      Performing a FULL functional callback test with set.
     *      This verifies the whole event loop
     *      callback IO related functionality.
     *
     *      TBD Discussion remove here and move somewhere else?
     *      This test is a bit more than testing set, this test
     *      is actually testing and verifying set.
     *
     *      START of Full functional verification test
     */

    // add auto accept server socket callback
    testrun(ov_event_add_default_connection_accept(
        loop, last, OV_EVENT_IO_IN, &counter, counting_called_callback));

    // create client
    testrun(ov_socket_get_config(last, &socket_config, NULL, NULL));
    int client = ov_socket_create(socket_config, true, NULL);
    testrun(client > 0);
    testrun(ov_socket_ensure_nonblocking(client));

    // run server functionality in thread
    struct container1 container = {
        .loop = loop,
        .timemax_usec = 3000 * 1000,
    };

    testrun(0 == pthread_create(&thread, NULL, run_the_loop_with_timeout,
                                &container));

    while (!loop->is_running(loop)) {
        usleep(1000);
    };

    // verify callback
    // (the loop thread writes the counter)
    testrun(0 == __atomic_load_n(&counter, __ATOMIC_SEQ_CST));
    // send some message to check the callback chain
    testrun(-1 != send(client, "test", 4, 0));
    for (int i = 0; i < 2000 && 1 != __atomic_load_n(&counter, __ATOMIC_SEQ_CST);
         i++)
        usleep(1000);
    // callback was called
    testrun(1 == __atomic_load_n(&counter, __ATOMIC_SEQ_CST));
    // send some message to check the callback chain
    testrun(-1 != send(client, "test", 4, 0));
    for (int i = 0; i < 2000 && 2 != __atomic_load_n(&counter, __ATOMIC_SEQ_CST);
         i++)
        usleep(1000);
    // callback was called
    testrun(2 == __atomic_load_n(&counter, __ATOMIC_SEQ_CST));

    // trigger stop
    loop->stop(loop);
    testrun(0 == pthread_join(thread, NULL));
    // clear all auto accept data
    testrun(ov_event_remove_default_connection_accept(loop, last));

    // <--- end of FULL functional verification test

    // override callback
    testrun(loop->callback.set(loop, last, OV_EVENT_IO_IN, &counter,
                               dummy_callback));

    testrun(loop->callback.set(loop, last, OV_EVENT_IO_IN, &counter,
                               counting_called_callback));

    testrun(loop->callback.set(loop, last, OV_EVENT_IO_IN, &counter,
                               dummy_callback));

    testrun(loop->callback.set(loop, last, OV_EVENT_IO_IN, &counter,
                               dummy_callback));

    // try to add without event
    testrun(!loop->callback.set(loop, last, 0, &counter, dummy_callback));

    testrun(loop->callback.set(loop, last, OV_EVENT_IO_IN, &counter,
                               dummy_callback));

    // try to add with closed socket
    close(last);
    testrun(!loop->callback.set(loop, last, OV_EVENT_IO_IN, &counter,
                                dummy_callback));

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_impl_event_loop_callback_unset(void) {

    pthread_t thread;

    int max_sockets = 100;
    int max_timers = 100;

    int sockets[max_sockets];
    memset(sockets, 0, sizeof(sockets));

    ov_event_loop_config config = {

        .max.sockets = max_sockets, .max.timers = max_timers};

    ov_socket_configuration socket_config = {

        .host = "127.0.0.1", .type = UDP

    };

    ov_event_loop *loop = event_loop_creator(config);
    testrun(loop);
    testrun(loop->is_running(loop) == false);

    int socket = ov_socket_create(socket_config, false, NULL);
    testrun(socket > 0);

    // set a callback
    int counter = 0;

    testrun(loop->callback.set(loop, socket, OV_EVENT_IO_IN, &counter,
                               counting_called_callback));

    // check behaviour
    testrun(!loop->callback.unset(NULL, 0, NULL));
    testrun(!loop->callback.unset(NULL, socket, NULL));

    testrun(loop->callback.unset(loop, 0, NULL));
    testrun(loop->callback.unset(loop, socket, NULL));

    /* never registered, also beyond max.sockets: true, no userdata (each
     * loop alike) */
    void *userdata = &counter;
    testrun(loop->callback.unset(loop, socket, &userdata));
    testrun(NULL == userdata);
    userdata = &counter;
    testrun(loop->callback.unset(loop, 100000, &userdata));
    testrun(NULL == userdata);
    userdata = &counter;
    testrun(!loop->callback.unset(loop, -1, &userdata));

    // create client
    testrun(ov_socket_get_config(socket, &socket_config, NULL, NULL));

    int client = ov_socket_create(socket_config, true, NULL);
    testrun(client > 0);
    testrun(ov_socket_ensure_nonblocking(client));

    // run server functionality in thread
    struct container1 container = {
        .loop = loop,
        .timemax_usec = 10 * 1000 * 1000,
    };

    // set callback
    testrun(loop->callback.set(loop, socket, OV_EVENT_IO_IN, &counter,
                               counting_called_callback));

    testrun(0 == pthread_create(&thread, NULL, run_the_loop_with_timeout,
                                &container));

    usleep(TEST_DEFAULT_WAIT_USEC);
    while (!loop->is_running(loop)) {
    };

    // verify callback is set
    testrun(0 == __atomic_load_n(&counter, __ATOMIC_SEQ_CST));
    // send some message to check the callback chain
    testrun(0 < send(client, "test1", 5, 0));
    // sleep to let the thread work
    while (0 == __atomic_load_n(&counter, __ATOMIC_SEQ_CST)) {
        usleep(TEST_DEFAULT_WAIT_USEC);
    }
    // callback was called
    testrun(1 == __atomic_load_n(&counter, __ATOMIC_SEQ_CST));
    // another run
    testrun(0 < send(client, "test2", 5, 0));
    // sleep to let the thread work
    while (1 == __atomic_load_n(&counter, __ATOMIC_SEQ_CST)) {
        usleep(TEST_DEFAULT_WAIT_USEC);
    }
    // callback was called
    testrun(2 == __atomic_load_n(&counter, __ATOMIC_SEQ_CST));

    // Unsetting is undefined if the loop still runs in another thread ->
    // stop thread first, then unset callback, then start thread again
    loop->stop(loop);
    testrun(0 == pthread_join(thread, NULL));

    testrun(loop->callback.unset(loop, socket, NULL));

    testrun(0 == pthread_create(&thread, NULL, run_the_loop_with_timeout,
                                &container));

    while (!loop->is_running(loop))
        usleep(1000);

    // another run
    testrun(0 < send(client, "test3", 5, 0));
    usleep(50 * 1000);
    // callback was NOT called!
    testrun(2 == __atomic_load_n(&counter, __ATOMIC_SEQ_CST));
    // another run
    testrun(0 < send(client, "test4", 5, 0));
    usleep(50 * 1000);
    // callback was NOT called
    testrun(2 == __atomic_load_n(&counter, __ATOMIC_SEQ_CST));

    usleep(TEST_DEFAULT_WAIT_USEC);

    // reset callback
    testrun(loop->callback.set(loop, socket, OV_EVENT_IO_IN, &counter,
                               counting_called_callback));

    // another run
    testrun(0 < send(client, "test5", 5, 0));
    while (2 == __atomic_load_n(&counter, __ATOMIC_SEQ_CST)) {
        usleep(TEST_DEFAULT_WAIT_USEC);
    }

    // callback was called
    // it is not guaranteed that the events in between are stuck within some
    // socket buffer and delivered after re-registering the fd with the loop
    // thus the counter might be anything between 3 and 5
    testrun(2 <= __atomic_load_n(&counter, __ATOMIC_SEQ_CST));

    // trigger stop
    loop->stop(loop);
    testrun(0 == pthread_join(thread, NULL));

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_impl_event_loop_timer_set(void) {

    size_t max_sockets = 100;
    size_t max_timers = 100;

    ov_event_loop_config config = {

        .max.sockets = max_sockets, .max.timers = max_timers};

    ov_event_loop *loop = event_loop_creator(config);
    testrun(loop);
    testrun(loop->is_running(loop) == false);

    uint32_t id = 0;
    uint64_t start = 0;
    uint64_t idle_usec = 1000 * 500; // 500 msec

    testrun(0 == loop->timer.set(NULL, 0, NULL, NULL));
    testrun(0 == loop->timer.set(loop, 0, NULL, NULL));
    testrun(0 == loop->timer.set(NULL, 0, NULL, counting_timer_cb));

    /* It is NOT GUARANTEED that the first timer will receive ID 1 ! -> See
     * specs */
    id = loop->timer.set(loop, 0, NULL, counting_timer_cb);
    testrun(OV_TIMER_INVALID != id);

    testrun(loop->timer.unset(loop, id, NULL));

    /*
     *      Test to log the timing of the
     *      timer implementation.
     *
     */

    struct container2 container = {0};

    testrun_log("Check serial timers with different timespans");

    for (size_t i = 1; i < 20; i++) {

        container.timeout = 1000 * i; // i ms
        container.counter = 0;
        container.timestamp = 0;
        id = loop->timer.set(loop, container.timeout, &container,
                             counting_timestamped_cb);
        start = ov_time_get_current_time_usecs();
        testrun(OV_TIMER_INVALID != id);
        while (0 == container.counter) {
            loop->run(loop, idle_usec);
        }
        testrun(1 == container.counter);
        testrun_log("Timeout %10" PRIu64 " usec "
                    "called after %10" PRIu64 " usec "
                    "offset %10" PRIi64 " usec ",
                    container.timeout, container.timestamp - start,
                    container.timestamp - start - container.timeout);
        testrun(loop->timer.unset(loop, id, NULL));
    }

    for (size_t i = 100; i < 1000; i += 100) {

        container.timeout = 1000 * i; // i ms
        container.counter = 0;
        container.timestamp = 0;
        id = loop->timer.set(loop, container.timeout, &container,
                             counting_timestamped_cb);
        testrun(OV_TIMER_INVALID != id);
        start = ov_time_get_current_time_usecs();
        while (0 == container.counter) {
            loop->run(loop, idle_usec);
        }
        testrun(1 == container.counter);
        testrun_log("Timeout %10" PRIu64 " usec "
                    "called after %10" PRIu64 " usec "
                    "offset %10" PRIi64 " usec ",
                    container.timeout, container.timestamp - start,
                    container.timestamp - start - container.timeout);
        testrun(loop->timer.unset(loop, id, NULL));
    }

    /*
     *      Add multiple timers and check timing.
     *
     */

    struct container2 data[max_timers];
    clear_container2(data, sizeof(data) / sizeof(data[0]));

    uint32_t timer_id[max_timers];
    memset(timer_id, 0, sizeof(timer_id));

    for (size_t i = 1; i < max_timers; i++) {

        data[i].timeout = 1000 * 100 * i; // i ms
        data[i].counter = 0;
        data[i].timestamp = 0;
        timer_id[i] = loop->timer.set(loop, data[i].timeout, &data[i],
                                      counting_timestamped_cb);

        testrun(OV_TIMER_INVALID != timer_id);
    }

    testrun_log("Check %zd parallel timers with different "
                "timespans",
                max_timers);

    start = ov_time_get_current_time_usecs();
    while (0 == data[max_timers - 1].counter) {
        loop->run(loop, idle_usec);
    }

    for (size_t i = 1; i < max_timers; i++) {

        testrun_log("Timeout %10" PRIu64 " usec "
                    "called after %10" PRIu64 " usec "
                    "offset %10" PRIi64 " usec ",
                    data[i].timeout, data[i].timestamp - start,
                    data[i].timestamp - start - data[i].timeout);

        testrun(loop->timer.unset(loop, timer_id[i], NULL));
    }

    /*
     *      Check independent counting timers.
     *
     *      Counting should be
     *
     *      data[1] ++ (each run)
     *      data[2] ++ (each second run)
     *      data[3] ++ (each third run)
     */

    clear_container2(data, sizeof(data) / sizeof(data[0]));
    memset(timer_id, 0, sizeof(timer_id));

    for (size_t i = 1; i < 4; i++) {

        data[i].timeout = (idle_usec * i);
        data[i].counter = 0;
        data[i].timestamp = 0;
        data[i].loop = loop;
        timer_id[i] = loop->timer.set(loop, data[i].timeout, &data[i],
                                      counting_timestamped_reset_cb);
        testrun(OV_TIMER_INVALID != timer_id[i]);
    }

    idle_usec = data[1].timeout;

    int a = 0;
    int b = 0;

    for (size_t i = 1; i < 10; i++) {

        if (i % 2 == 0)
            a++;
        if (i % 3 == 0)
            b++;

        testrun(loop->run(loop, idle_usec));
    }

    testrun(a > 0);
    testrun(b > 0);

    // we let some room for incorrect timing resolution

    testrun((int)data[1].counter - 9 <= 2);
    testrun((int)data[2].counter - 4 <= 2);
    testrun((int)data[3].counter - 3 <= 2);

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_impl_event_loop_timer_unset(void) {

    int max_sockets = 100;
    int max_timers = 100;

    /* 1 sec */
    uint64_t rel_timeout_usecs = 1000 * 1000;

    int counter = 0;

    ov_event_loop_config config = {

        .max.sockets = max_sockets, .max.timers = max_timers};

    ov_event_loop *loop = event_loop_creator(config);
    testrun(loop);
    testrun(loop->is_running(loop) == false);

    uint32_t id = OV_TIMER_INVALID;

    id = loop->timer.set(loop, rel_timeout_usecs, &counter, counting_timer_cb);
    testrun(id != OV_TIMER_INVALID);

    testrun(loop->run(loop, 3 * rel_timeout_usecs / 2));
    testrun(1 == counter);

    testrun(!loop->timer.unset(NULL, 0, NULL));
    testrun(!loop->timer.unset(loop, OV_TIMER_INVALID, NULL));
    testrun(!loop->timer.unset(NULL, id, NULL));

    // unset timer id which is set
    testrun(loop->timer.unset(loop, id, NULL));

    counter = 0;

    testrun(loop->run(loop, 3 * rel_timeout_usecs / 2));
    testrun(0 == counter);

    // unset timer id which is not set
    testrun(loop->timer.unset(loop, id, NULL));

    // Set and immediately unset timer again to check that it won't be triggered
    id = loop->timer.set(loop, rel_timeout_usecs, &counter, counting_timer_cb);
    testrun(id != OV_TIMER_INVALID);

    testrun(loop->timer.unset(loop, id, 0));

    testrun(loop->run(loop, 3 * rel_timeout_usecs / 2));
    testrun(0 == counter);

    // Clean up
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

/* What a callback gets which reads all there is with each call */
struct drained {

    ov_event_loop *loop;

    size_t bytes;
    size_t calls;
    size_t calls_after_end;

    bool end;       // the end of the input was read, or reported
    bool failed;    // a read failed, or the data is not what was sent
};

/*---------------------------------------------------------------------------*/

static bool draining_callback(int socket, uint8_t events, void *data) {

    struct drained *d = data;

    d->calls++;

    if (d->end)
        d->calls_after_end++;

    while (!d->end) {

        uint8_t buffer[4096];
        ssize_t r = recv(socket, buffer, sizeof(buffer), 0);

        if (r > 0) {

            for (ssize_t i = 0; i < r; i++) {

                if (buffer[i] != (uint8_t)((d->bytes + (size_t)i) % 251))
                    d->failed = true;
            }

            d->bytes += (size_t)r;
            continue;
        }

        if (0 == r) {
            d->end = true;
            break;
        }

        if (EINTR == errno)
            continue;

        if ((EAGAIN == errno) || (EWOULDBLOCK == errno)) {

            // nothing left, and the loop tells that nothing will come
            if (events & (OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR))
                d->end = true;

            break;
        }

        d->failed = true;
        d->end = true;
    }

    // done with the socket: unset by the callback, see ov_event_loop.h
    if (d->end)
        d->loop->callback.unset(d->loop, socket, NULL);

    return !d->end;
}

/*---------------------------------------------------------------------------*/

int test_impl_event_loop_input_before_close(void) {

    /* What each loop provides for a peer which sends and ends, however it
     * reports the end (IN and a read of 0, IN with CLOSE, CLOSE alone) and
     * whether it releases the socket with it or not: a callback which is
     * registered for IN and reads all there is with each call gets each
     * byte the peer sent before its end, then the end, and is not called
     * again once it unset the socket. ov_io relies on it.
     *
     * NOT provided by each loop, and not tested here: another call for a
     * callback which left input unread when the end was reported. */

    const size_t sizes[] = {0, 1, 300 * 1024};

    ov_event_loop *loop = event_loop_creator(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    /* (0) the peer closes its socket
     * (1) the peer is done sending only (half close) */

    /* ... registered for input only, and for output too: a loop MAY
     * report the end with an event of its own then (kqueue: OUT|CLOSE of
     * the write filter, in front of the input). The callback is not told
     * by the events what is left to read, it reads. */

    const uint8_t registered[] = {
        OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR,
        OV_EVENT_IO_IN | OV_EVENT_IO_OUT | OV_EVENT_IO_CLOSE |
            OV_EVENT_IO_ERR};

    for (size_t k = 0; k < 2 * sizeof(registered); k++) {

        const size_t how = k % 2;
        const uint8_t events = registered[k / 2];

        for (size_t n = 0; n < sizeof(sizes) / sizeof(sizes[0]); n++) {

            int sp[2] = {-1, -1};
            testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sp));
            testrun(ov_socket_ensure_nonblocking(sp[0]));
            testrun(ov_socket_ensure_nonblocking(sp[1]));

            struct drained d = {.loop = loop};

            testrun(loop->callback.set(loop, sp[0], events, &d,
                                       draining_callback));

            /* As much of the size as the socket takes at once (whatever
             * its buffer is): nothing is read while the peer sends */

            size_t sent = 0;

            while (sent < sizes[n]) {

                uint8_t chunk[4096];
                size_t len = sizes[n] - sent;
                if (len > sizeof(chunk))
                    len = sizeof(chunk);

                for (size_t i = 0; i < len; i++)
                    chunk[i] = (uint8_t)((sent + i) % 251);

                ssize_t w = send(sp[1], chunk, len, 0);
                if (w <= 0)
                    break;

                sent += (size_t)w;
            }

            testrun((0 == sizes[n]) || (sent > 0));

            if (0 == how)
                testrun(0 == close(sp[1]));
            else
                testrun(0 == shutdown(sp[1], SHUT_WR));

            for (size_t i = 0; (i < 500) && !d.end; i++)
                loop->run(loop, 10 * 1000);

            testrun(d.end);
            testrun(!d.failed);
            testrun(sent == d.bytes);
            testrun(d.calls > 0);

            // unset: no further call
            const size_t calls = d.calls;
            loop->run(loop, 10 * 1000);
            testrun(calls == d.calls);
            testrun(0 == d.calls_after_end);

            close(sp[0]);

            if (0 != how)
                close(sp[1]);
        }
    }

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

struct half_close_calls {
    size_t calls;
    uint8_t events;
};

static bool ignoring_callback(int socket, uint8_t events, void *userdata) {

    (void)socket;
    struct half_close_calls *c = userdata;
    c->calls++;
    c->events |= events;
    // neither reads nor unsets
    return true;
}

/*---------------------------------------------------------------------------*/

int test_impl_event_loop_half_close(void) {

    /* A peer which is done sending (half close) is reported as CLOSE by
     * the epoll, kqueue and poll loops alike, for a socket registered for IN or
     * for neither IN nor OUT, and the loop releases the socket once no
     * input is left: a callback which neither reads the end nor unsets is
     * not called again and again (epoll reported IN only, with each pass). */

    const uint8_t registered[] = {
        OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR,
        OV_EVENT_IO_IN, OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR};

    ov_event_loop *loop = event_loop_creator(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    for (size_t k = 0; k < sizeof(registered); k++) {

        int sp[2] = {-1, -1};
        testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sp));
        testrun(ov_socket_ensure_nonblocking(sp[0]));
        testrun(ov_socket_ensure_nonblocking(sp[1]));

        struct half_close_calls c = {0};
        testrun(loop->callback.set(loop, sp[0], registered[k], &c,
                                   ignoring_callback));

        testrun(0 == shutdown(sp[1], SHUT_WR));

        for (size_t i = 0; i < 10; i++)
            loop->run(loop, 10 * 1000);

        testrun(c.calls > 0);
        testrun(c.calls <= 2);
        testrun(c.events & OV_EVENT_IO_CLOSE);

        // released by the loop: the peer can still be written to
        testrun(1 == send(sp[0], "x", 1, 0));

        (void)loop->callback.unset(loop, sp[0], NULL);
        close(sp[0]);
        close(sp[1]);
    }

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

/* The timers of a loop against a model of them, see
 * ov_event_loop_test_timer_model in ov_event_loop_test_interface.h */

#define TIMER_MODEL_PAST 1000 // deadlines 1 .. PAST are due at once
#define TIMER_MODEL_STEPS 6000

// where the model found the loop wrong
#define TIMER_MODEL_FAILED(m)                                                 \
    do {                                                                       \
        if (!(m)->failed)                                                      \
            fprintf(stderr, "timer model: failed at line %d\n", __LINE__);    \
        (m)->failed = true;                                                    \
    } while (0)

typedef enum {

    TIMER_MODEL_NOTHING = 0,
    TIMER_MODEL_REARM,       // sets a new timer (one of the future)
    TIMER_MODEL_UNSET_SELF,  // unsets its own id, which fired
    TIMER_MODEL_UNSET_OTHER  // unsets another timer, pending or not

} timer_model_action;

struct timer_model;

struct timer_model_entry {

    struct timer_model *model;

    uint32_t id;
    uint64_t at; // the deadline (as set_at got it)
    bool pending;

    timer_model_action action;
    struct timer_model_entry *victim;
    uint32_t victim_id;
};

struct timer_model {

    ov_event_loop *loop;
    uint32_t max;
    ov_event_loop_timer_set_at set_at;

    struct timer_model_entry *entries; // 2 * max of them
    size_t pending;

    // of the pass which runs
    uint64_t last_fired_at;
    size_t fired;

    uint32_t rng;
    bool failed;
};

/*---------------------------------------------------------------------------*/

static uint32_t timer_model_random(struct timer_model *m) {

    // xorshift32, fixed seed: the same sequence each time
    uint32_t x = m->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m->rng = x;
    return x;
}

/*---------------------------------------------------------------------------*/

static struct timer_model_entry *timer_model_free_entry(struct timer_model *m) {

    for (size_t i = 0; i < 2 * (size_t)m->max; i++) {

        if (!m->entries[i].pending)
            return &m->entries[i];
    }

    return NULL;
}

/*---------------------------------------------------------------------------*/

static struct timer_model_entry *
timer_model_random_pending(struct timer_model *m) {

    if (0 == m->pending)
        return NULL;

    size_t n = timer_model_random(m) % m->pending;

    for (size_t i = 0; i < 2 * (size_t)m->max; i++) {

        if (!m->entries[i].pending)
            continue;

        if (0 == n)
            return &m->entries[i];

        n--;
    }

    return NULL;
}

/*---------------------------------------------------------------------------*/

static bool timer_model_callback(uint32_t id, void *data);

/*---------------------------------------------------------------------------*/

/* Sets a timer and checks the outcome against the model.
 * @returns the entry, or NULL if the loop is full (as expected) */
static struct timer_model_entry *timer_model_set(struct timer_model *m,
                                                 bool past) {

    struct timer_model_entry *e = timer_model_free_entry(m);

    if (!e) {
        TIMER_MODEL_FAILED(m);
        return NULL;
    }

    uint64_t at = past ? (1 + timer_model_random(m) % TIMER_MODEL_PAST)
                       : (UINT64_MAX - 1 - timer_model_random(m) % 1000);

    uint32_t id = m->set_at(m->loop, at, e, timer_model_callback);

    // max.timers - 1 and max.timers are set, max.timers + 1 is not
    if (m->pending >= m->max) {

        if (OV_TIMER_INVALID != id)
            TIMER_MODEL_FAILED(m);

        return NULL;
    }

    if (OV_TIMER_INVALID == id) {
        TIMER_MODEL_FAILED(m);
        return NULL;
    }

    // never an id in use
    for (size_t i = 0; i < 2 * (size_t)m->max; i++) {

        if (m->entries[i].pending && (m->entries[i].id == id))
            TIMER_MODEL_FAILED(m);
    }

    e->model = m;
    e->id = id;
    e->at = at;
    e->pending = true;
    e->action = TIMER_MODEL_NOTHING;
    e->victim = NULL;
    e->victim_id = OV_TIMER_INVALID;

    m->pending++;
    return e;
}

/*---------------------------------------------------------------------------*/

static void timer_model_unset(struct timer_model *m,
                              struct timer_model_entry *e, uint32_t id) {

    // pending: its data; gone (fired, unset, never set): nothing
    void *expected = (e && e->pending && (e->id == id)) ? e : NULL;
    void *userdata = m;

    if (!m->loop->timer.unset(m->loop, id, &userdata))
        TIMER_MODEL_FAILED(m);

    if (userdata != expected)
        TIMER_MODEL_FAILED(m);

    if (expected) {
        e->pending = false;
        m->pending--;
    }
}

/*---------------------------------------------------------------------------*/

static bool timer_model_callback(uint32_t id, void *data) {

    struct timer_model_entry *e = data;
    struct timer_model *m = e ? e->model : NULL;

    if (!m)
        return false;

    // a pending one of the past, in the order of the deadlines
    if (!e->pending || (e->id != id) || (e->at > TIMER_MODEL_PAST) ||
        (e->at < m->last_fired_at)) {
        TIMER_MODEL_FAILED(m);
        return false;
    }

    m->last_fired_at = e->at;
    m->fired++;

    e->pending = false;
    m->pending--;

    switch (e->action) {

    case TIMER_MODEL_NOTHING:
        break;

    case TIMER_MODEL_REARM:
        timer_model_set(m, false);
        break;

    case TIMER_MODEL_UNSET_SELF:
        timer_model_unset(m, e, id);
        break;

    case TIMER_MODEL_UNSET_OTHER:
        timer_model_unset(m, e->victim, e->victim_id);
        break;
    }

    return true;
}

/*---------------------------------------------------------------------------*/

/* Runs the loop once: each timer of the past fires (or is unset by one
 * which fires before), in the order of the deadlines, none other */
static bool timer_model_pass(struct timer_model *m) {

    size_t due = 0;

    for (size_t i = 0; i < 2 * (size_t)m->max; i++) {

        if (m->entries[i].pending && (m->entries[i].at <= TIMER_MODEL_PAST))
            due++;
    }

    m->last_fired_at = 0;
    m->fired = 0;

    if (!m->loop->run(m->loop, OV_RUN_ONCE))
        return false;

    if (m->fired > due)
        return false;

    for (size_t i = 0; i < 2 * (size_t)m->max; i++) {

        if (m->entries[i].pending && (m->entries[i].at <= TIMER_MODEL_PAST))
            return false;
    }

    return !m->failed;
}

/*---------------------------------------------------------------------------*/

int ov_event_loop_test_timer_model(ov_event_loop *loop, uint32_t max_timers,
                                   ov_event_loop_timer_set_at set_at) {

    testrun(loop);
    testrun(set_at);
    testrun(max_timers > 1);

    struct timer_model m = {
        .loop = loop, .max = max_timers, .set_at = set_at, .rng = 0x2545F491};

    m.entries = calloc(2 * (size_t)max_timers, sizeof(m.entries[0]));
    testrun(m.entries);

    /* (1) random sets, unsets and passes */

    for (size_t step = 0; step < TIMER_MODEL_STEPS; step++) {

        uint32_t r = timer_model_random(&m) % 100;

        if (r < 45) {

            struct timer_model_entry *e =
                timer_model_set(&m, (timer_model_random(&m) % 4) != 0);

            if (e && (e->at <= TIMER_MODEL_PAST)) {

                switch (timer_model_random(&m) % 6) {

                case 0:
                    e->action = TIMER_MODEL_REARM;
                    break;

                case 1:
                    e->action = TIMER_MODEL_UNSET_SELF;
                    break;

                case 2:
                case 3:

                    // pending still (later in the same pass, or not)
                    e->victim = timer_model_random_pending(&m);
                    if (e->victim && (e->victim != e)) {
                        e->action = TIMER_MODEL_UNSET_OTHER;
                        e->victim_id = e->victim->id;
                    }
                    break;

                default:
                    break;
                }
            }

        } else if (r < 70) {

            // in the middle of the heap, or at its top, or at its end
            struct timer_model_entry *e = timer_model_random_pending(&m);
            if (e)
                timer_model_unset(&m, e, e->id);

        } else if (r < 75) {

            // an id which is gone, was never there, or is in use
            uint32_t id = 1 + timer_model_random(&m) % 1000;
            struct timer_model_entry *e = NULL;

            for (size_t i = 0; i < 2 * (size_t)m.max; i++) {

                if (m.entries[i].pending && (m.entries[i].id == id))
                    e = &m.entries[i];
            }

            timer_model_unset(&m, e, id);

        } else {

            testrun(timer_model_pass(&m));
        }

        testrun(!m.failed);
    }

    /* (2) full: max.timers - 1, max.timers, max.timers + 1 (none of the
     * past left from above) */

    testrun(timer_model_pass(&m));

    while (m.pending + 1 < m.max)
        testrun(timer_model_set(&m, false));

    testrun(timer_model_set(&m, true));
    testrun(m.pending == m.max);
    testrun(NULL == timer_model_set(&m, true));
    testrun(!m.failed);

    testrun(timer_model_pass(&m));
    testrun(m.pending + 1 == m.max);

    /* (3) all gone */

    struct timer_model_entry *e = timer_model_random_pending(&m);

    while (e) {

        timer_model_unset(&m, e, e->id);
        e = timer_model_random_pending(&m);
    }

    testrun(0 == m.pending);
    testrun(timer_model_pass(&m));
    testrun(0 == m.fired);
    testrun(!m.failed);

    free(m.entries);

    return testrun_log_success();
}
