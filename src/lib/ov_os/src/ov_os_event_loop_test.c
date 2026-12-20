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
        @file           ov_os_event_loop_test.c

        @date           2026-12-10

        Unit tests of ov_os_event_loop.c

        ov_os_event_loop only selects the event loop of the platform. The
        loops themselves are tested where they are implemented: here we
        check that we get the right one, and that it is a working one.

        ------------------------------------------------------------------------
*/
#include "ov_os_event_loop.c"
#include <ov_test/testrun.h>

#include <sys/socket.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

/**
 * The loop ov_os_event_loop is expected to select on this platform
 */
static ov_event_loop *platform_loop(ov_event_loop_config config) {

#if OV_ARCH == OV_LINUX
    return ov_event_loop_linux(config);
#elif OV_ARCH == OV_MACOS
    return ov_event_loop_kqueue(config);
#else
    return ov_event_loop_default(config);
#endif
}

/*----------------------------------------------------------------------------*/

struct io_called {

    size_t calls;
    int fd;
    uint8_t events;
    char received;
};

static bool io_callback(int fd, uint8_t events, void *userdata) {

    struct io_called *called = userdata;

    ++called->calls;
    called->fd = fd;
    called->events = events;

    if (1 != read(fd, &called->received, 1)) {
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool timer_callback(uint32_t id, void *data) {

    (void)id;

    size_t *calls = data;
    ++(*calls);

    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_os_event_loop(void) {

    ov_event_loop_config config = ov_event_loop_config_default();

    ov_event_loop *loop = ov_os_event_loop(config);
    testrun(0 != loop);

    // A complete event loop ...

    testrun(loop == ov_event_loop_cast(loop));
    testrun(OV_EVENT_LOOP_MAGIC_BYTE == loop->magic_byte);

    testrun(0 != loop->free);
    testrun(0 != loop->is_running);
    testrun(0 != loop->stop);
    testrun(0 != loop->run);
    testrun(0 != loop->callback.set);
    testrun(0 != loop->callback.unset);
    testrun(0 != loop->timer.set);
    testrun(0 != loop->timer.unset);

    // ... which is not started by creating it

    testrun(!loop->is_running(loop));

    // ... and it is the one of this platform

    ov_event_loop *reference = platform_loop(config);
    testrun(0 != reference);
    testrun(reference != loop);

    testrun(reference->type == loop->type);
    testrun(reference->free == loop->free);
    testrun(reference->is_running == loop->is_running);
    testrun(reference->stop == loop->stop);
    testrun(reference->run == loop->run);
    testrun(reference->callback.set == loop->callback.set);
    testrun(reference->callback.unset == loop->callback.unset);
    testrun(reference->timer.set == loop->timer.set);
    testrun(reference->timer.unset == loop->timer.unset);

    testrun(0 == ov_event_loop_free(reference));
    testrun(0 == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_os_event_loop_config(void) {

    // Nothing configured: the loop falls back to its minimum

    ov_event_loop *loop = ov_os_event_loop((ov_event_loop_config){0});
    testrun(0 != loop);
    testrun(loop == ov_event_loop_cast(loop));
    testrun(0 == ov_event_loop_free(loop));

    // A small config

    loop = ov_os_event_loop((ov_event_loop_config){
        .max.sockets = 10,
        .max.timers = 10,
    });
    testrun(0 != loop);
    testrun(0 == ov_event_loop_free(loop));

    // The config is handed on. Each config down to the public minimum
    // (OV_EVENT_LOOP_SOCKETS_MIN) gives a loop on each platform: a loop
    // which needs more for itself (the poll loop: 10) raises the config.

    for (uint32_t sockets = 1; sockets < 10; ++sockets) {

        ov_event_loop_config tiny = {
            .max.sockets = sockets,
            .max.timers = 1,
        };

        ov_event_loop *reference = platform_loop(tiny);
        loop = ov_os_event_loop(tiny);

        bool same = ((0 == reference) == (0 == loop));

        testrun(0 != reference);
        testrun(0 != loop);

        reference = ov_event_loop_free(reference);
        loop = ov_event_loop_free(loop);

        testrun(same);
        testrun(0 == reference);
        testrun(0 == loop);
    }

#if (OV_ARCH != OV_LINUX) && (OV_ARCH != OV_MACOS)

    testrun(0 == ov_os_event_loop((ov_event_loop_config){
                     .max.sockets = 9,
                     .max.timers = 10,
                 }));

#endif

    // Each call creates a loop of its own

    ov_event_loop *loop_1 = ov_os_event_loop(ov_event_loop_config_default());
    ov_event_loop *loop_2 = ov_os_event_loop(ov_event_loop_config_default());

    testrun(0 != loop_1);
    testrun(0 != loop_2);
    testrun(loop_1 != loop_2);

    testrun(0 == ov_event_loop_free(loop_1));

    // the other one is still alive
    testrun(loop_2 == ov_event_loop_cast(loop_2));
    testrun(!loop_2->is_running(loop_2));

    testrun(0 == ov_event_loop_free(loop_2));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_os_event_loop_is_usable(void) {

    ov_event_loop *loop = ov_os_event_loop(ov_event_loop_config_default());
    testrun(0 != loop);

    // IO: a socket with something to read triggers its callback

    int sockets[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sockets));

    struct io_called called = {.fd = -1};

    testrun(loop->callback.set(loop, sockets[0], OV_EVENT_IO_IN, &called,
                               io_callback));

    // nothing to read yet

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(0 == called.calls);

    testrun(1 == write(sockets[1], "x", 1));

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 == called.calls);
    testrun(sockets[0] == called.fd);
    testrun(0 != (OV_EVENT_IO_IN & called.events));
    testrun('x' == called.received);

    // it was read: no further call

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 == called.calls);

    // run once returns - the loop is not left running
    testrun(!loop->is_running(loop));

    // Removing the callback hands back our data

    void *userdata = 0;
    testrun(loop->callback.unset(loop, sockets[0], &userdata));
    testrun(&called == userdata);

    testrun(1 == write(sockets[1], "y", 1));

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 == called.calls);

    // Timer: can be set and removed again, without ever being called

    size_t timer_calls = 0;

    uint32_t id = loop->timer.set(loop, 3600ULL * 1000 * 1000, &timer_calls,
                                  timer_callback);
    testrun(OV_TIMER_INVALID != id);

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(0 == timer_calls);

    userdata = 0;
    testrun(loop->timer.unset(loop, id, &userdata));
    testrun(&timer_calls == userdata);

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(0 == timer_calls);

    testrun(0 == ov_event_loop_free(loop));

    close(sockets[0]);
    close(sockets[1]);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_os_event_loop);
    testrun_test(test_ov_os_event_loop_config);
    testrun_test(test_ov_os_event_loop_is_usable);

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
