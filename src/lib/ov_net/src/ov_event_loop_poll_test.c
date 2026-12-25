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
        @file           ov_event_loop_poll_test.c
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2018-12-17

        @ingroup        ov_event_loop

        @brief          Unit tests of


        ------------------------------------------------------------------------
*/
#include <fcntl.h>
#include <dirent.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>
#include "../include/ov_event_loop_test_interface.h"
#include "ov_event_loop_poll.c"

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

/*----------------------------------------------------------------------------*/

int test_ov_event_loop_poll(void) {

    ov_event_loop_config config = {

        .max.sockets = 10, .max.timers = 10};

    ov_event_loop *eventloop = ov_event_loop_poll(config);
    testrun(eventloop);
    PollLoop *loop = AS_POLL_LOOP(eventloop);
    testrun(loop);

    // check config
    testrun(loop->config.max.sockets == config.max.sockets);
    testrun(loop->config.max.timers == config.max.timers);

    // check data stores are created
    testrun(loop->fds);
    testrun(loop->cb.socket);

    // check public functions
    testrun(eventloop->free == impl_poll_event_loop_free);

    testrun(eventloop->is_running == impl_poll_event_loop_is_running);
    testrun(eventloop->stop == impl_poll_event_loop_stop);
    testrun(eventloop->run == impl_poll_event_loop_run);

    testrun(eventloop->callback.set == impl_poll_event_loop_callback_set);
    testrun(eventloop->callback.unset == impl_poll_event_loop_callback_unset);

    testrun(eventloop->timer.set == impl_poll_event_loop_timer_set);
    testrun(eventloop->timer.unset == impl_poll_event_loop_timer_unset);

    // check trigger pair
    testrun(loop->wakeup[0] >= 0);
    testrun(loop->wakeup[1] >= 0);
    testrun(0 < send(loop->wakeup[0], "data", 4, 0));

    ov_event_loop_free(eventloop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_flags_ov_to_poll(void) {

    uint8_t ov_flag = 0;
    short poll_flag = 0;

    testrun(!flags_ov_to_poll(NULL, NULL));
    testrun(!flags_ov_to_poll(&ov_flag, NULL));
    testrun(!flags_ov_to_poll(NULL, &poll_flag));

    testrun(flags_ov_to_poll(&ov_flag, &poll_flag));
    testrun(ov_flag == 0);
    testrun(poll_flag == 0);

    ov_flag = OV_EVENT_IO_IN;
    testrun(flags_ov_to_poll(&ov_flag, &poll_flag));
    testrun(ov_flag == OV_EVENT_IO_IN);
    // and the end of its input, see IMPL_POLLRDHUP
    testrun(poll_flag == (POLLIN | IMPL_POLLRDHUP));

    ov_flag = OV_EVENT_IO_OUT;
    testrun(flags_ov_to_poll(&ov_flag, &poll_flag));
    testrun(ov_flag == OV_EVENT_IO_OUT);
    testrun(poll_flag == POLLOUT);

    ov_flag = OV_EVENT_IO_CLOSE;
    testrun(flags_ov_to_poll(&ov_flag, &poll_flag));
    testrun(ov_flag == OV_EVENT_IO_CLOSE);
    testrun(poll_flag == (POLLHUP | IMPL_POLLRDHUP));

    ov_flag = OV_EVENT_IO_ERR;
    testrun(flags_ov_to_poll(&ov_flag, &poll_flag));
    testrun(ov_flag == OV_EVENT_IO_ERR);
    testrun(poll_flag == (POLLERR | IMPL_POLLRDHUP));

    ov_flag =
        OV_EVENT_IO_IN | OV_EVENT_IO_OUT | OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR;

    testrun(flags_ov_to_poll(&ov_flag, &poll_flag));
    testrun(ov_flag == (OV_EVENT_IO_ERR | OV_EVENT_IO_IN | OV_EVENT_IO_OUT |
                        OV_EVENT_IO_CLOSE));

    testrun(poll_flag ==
            (POLLIN | POLLERR | POLLHUP | POLLOUT | IMPL_POLLRDHUP));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct dummy_timer {

    uint32_t id;
    uint64_t timestamp;
    uint64_t rel_timeout;
};

/*----------------------------------------------------------------------------*/

bool dummy_timer_callback(uint32_t id, void *data) {

    struct dummy_timer *dummy = data;

    uint64_t current = ov_time_get_current_time_usecs();

    testrun_log("Got id %i set id %i\n"
                "current usec %" PRIu64 " \n"
                "time    usec %" PRIu64 " \n"
                "diff    usec %" PRIu64 " \n"
                "rel     usec %" PRIu64 " \n",
                id, dummy->id, current, dummy->timestamp,
                current - dummy->timestamp, dummy->rel_timeout);

    testrun(id == dummy->id);
    return true;
};

/*----------------------------------------------------------------------------*/

int check_poll_loop(void) {

    ov_event_loop_config config = {

        .max.sockets = 10, .max.timers = 10};

    ov_event_loop *loop = ov_event_loop_poll(config);
    testrun(loop);

    struct dummy_timer dummy1 = {0};
    struct dummy_timer dummy2 = {0};
    struct dummy_timer dummy3 = {0};
    uint64_t rel = 1 * 1000 * 1000;
    uint64_t max_time = 5 * rel;

    dummy1.id = loop->timer.set(loop, rel / 2, &dummy1, dummy_timer_callback);
    dummy1.rel_timeout = rel / 2;
    dummy1.timestamp = ov_time_get_current_time_usecs();
    testrun(dummy1.id != 0);

    dummy2.id = loop->timer.set(loop, rel, &dummy2, dummy_timer_callback);
    dummy2.rel_timeout = rel;
    dummy2.timestamp = ov_time_get_current_time_usecs();
    testrun(dummy2.id != 0);

    dummy3.id = loop->timer.set(loop, rel * 2, &dummy3, dummy_timer_callback);
    dummy3.rel_timeout = rel * 2;
    dummy3.timestamp = ov_time_get_current_time_usecs();
    testrun(dummy3.id != 0);

    uint64_t start = ov_time_get_current_time_usecs();
    testrun(loop->run(loop, max_time));
    uint64_t stop = ov_time_get_current_time_usecs();
    testrun_log("start - stop %" PRIu64 " usec %" PRIu64 " usec offset",
                stop - start, (stop - start) - max_time);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct container1 {

    ov_event_loop *loop;
    uint64_t timeout_usec;
    int counter;
    uint32_t id;
};

/*----------------------------------------------------------------------------*/

static bool counting_callback(uint32_t id, void *data) {

    if (!data || (0 == id))
        return false;

    struct container1 *container = data;

    // testrun_log("counter %i", container->counter);

    container->counter++;
    // reenable self
    container->id = container->loop->timer.set(
        container->loop, container->timeout_usec, container, counting_callback);

    testrun(OV_TIMER_INVALID != container->id);

    return true;
}

/*----------------------------------------------------------------------------*/

int check_interval_call(void) {

    ov_event_loop_config config = {

        .max.sockets = 10, .max.timers = 10};

    ov_event_loop *loop = ov_event_loop_poll(config);
    testrun(loop);

    struct container1 container = {0};

    /*
     *      @NOTE This timer is relative reenabled.
     *      a very fast intervall test may result in
     *      less than expected run cycles.
     *
     *      Be aware that this timer implementation is NOT
     *      intended to be a realtime based timer implementation.
     *
     *      To check a a specific platform for the
     *      resulution you MAY play around with the settings
     *      below.
     *
     *      STANDARD TEST
     *      10% drift in 100 runs a 10ms, which is 1ms per run cycle
     *
     *      runs            = 100
     *      offset          = 10
     *      timeout_usec    = 10 * 1000
     *
     */

    int runs = 100;
    int offset = 10;
    int timeout_usec = 10 * 1000;
    int runtime_usec = timeout_usec * runs;

    container.loop = loop;
    container.timeout_usec = timeout_usec;
    container.counter = 0;

    testrun(loop->timer.set(loop, container.timeout_usec, &container,
                            counting_callback));

    testrun(loop->run(loop, runtime_usec));
    testrun_log("expect %i result %i offset range %i", runs, container.counter,
                offset);

    /*
     *  Uncommented the check due to test issues (offset to small),
     *  which let to some unpredictable test case
     */
    // testrun(container.counter >= runs - offset);
    // testrun(container.counter <= runs + offset);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_calculate_timeout_msec(void) {

    ov_event_loop_config config = {

        .max.sockets = 10, .max.timers = 10};

    ov_event_loop *loop = ov_event_loop_poll(config);
    testrun(loop);

    int64_t result = 0;

    uint64_t now = ov_time_get_current_time_usecs();
    uint64_t max = OV_TIMER_MAX;

    result = calculate_timeout_msec(AS_POLL_LOOP(loop), now, max, now);
    testrun_log("time %" PRIi64, result);
    testrun(result != 0);

    /* One second at most: a wakeup which could not be sent is noticed
     * with the next turn (this was INT_MAX / 1000 ms, about 35 minutes) */
    testrun(result == 1000);
    testrun(1000 == calculate_timeout_msec(AS_POLL_LOOP(loop), now,
                                           1000 * 1000 + 1, now));
    testrun(1000 == calculate_timeout_msec(AS_POLL_LOOP(loop), now,
                                           1000 * 1000, now));
    testrun(999 == calculate_timeout_msec(AS_POLL_LOOP(loop), now,
                                          1000 * 1000 - 1, now));

    /* Sub-millisecond remaining time must return 1 ms, not 0 (busy-spin) */
    testrun(1 == calculate_timeout_msec(AS_POLL_LOOP(loop), now, 500, now));
    testrun(1 == calculate_timeout_msec(AS_POLL_LOOP(loop), now, 1, now));
    testrun(0 == calculate_timeout_msec(AS_POLL_LOOP(loop), now, 500, now + 500));

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <unistd.h>

struct loop_thread {

    ov_event_loop *loop;
    uint64_t max_usec;
    bool result;
    uint64_t elapsed_usec;
};

static void *run_loop_thread(void *arg) {

    struct loop_thread *lt = arg;
    uint64_t start = ov_time_get_current_time_usecs();
    lt->result = lt->loop->run(lt->loop, lt->max_usec);
    lt->elapsed_usec = ov_time_get_current_time_usecs() - start;
    return NULL;
}

static bool flag_timer_cb(uint32_t id, void *data) {

    (void)id;
    atomic_store((atomic_bool *)data, true);
    return true;
}

static bool flag_io_cb(int socket, uint8_t events, void *data) {

    (void)events;
    char buf[16];
    ssize_t r = read(socket, buf, sizeof(buf));
    (void)r;
    atomic_store((atomic_bool *)data, true);
    return true;
}

static bool wait_for_flag(atomic_bool *flag, uint64_t timeout_usec) {

    uint64_t start = ov_time_get_current_time_usecs();
    while (!atomic_load(flag)) {
        if (ov_time_get_current_time_usecs() - start > timeout_usec)
            return false;
        usleep(1000);
    }
    return true;
}

/*----------------------------------------------------------------------------*/

struct rearm {

    ov_event_loop *loop;
    size_t fired;
    size_t rearm;
    bool unset_own;
    uint32_t last_id;
};

/*----------------------------------------------------------------------------*/

static bool rearm_cb(uint32_t id, void *data) {

    struct rearm *r = data;
    r->fired++;

    testrun(id == r->last_id);

    if (r->unset_own) {
        // common pattern: drop the own id, then set the next one
        r->loop->timer.unset(r->loop, id, NULL);
    }

    if (r->fired <= r->rearm) {
        r->last_id = r->loop->timer.set(r->loop, 1000, r, rearm_cb);
        testrun(OV_TIMER_INVALID != r->last_id);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool run_until_fired(ov_event_loop *loop, size_t *fired, size_t n) {

    for (size_t i = 0; (i < 200) && (*fired < n); i++) {
        loop->run(loop, 10 * 1000);
    }

    return *fired == n;
}

/*----------------------------------------------------------------------------*/

static bool count_cb(uint32_t id, void *data) {

    UNUSED(id);
    (*(size_t *)data)++;
    return true;
}

/*----------------------------------------------------------------------------*/

int check_timer_rearm_and_ids(void) {

    // a timer re-armed from its own callback must not be erased
    for (size_t variant = 0; variant < 2; variant++) {

        ov_event_loop *loop = ov_event_loop_poll(
            (ov_event_loop_config){.max.sockets = 10, .max.timers = 10});
        testrun(loop);

        struct rearm r = {.loop = loop, .rearm = 3, .unset_own = variant};
        r.last_id = loop->timer.set(loop, 1000, &r, rearm_cb);
        testrun(OV_TIMER_INVALID != r.last_id);

        testrun(run_until_fired(loop, &r.fired, 4));

        // no timer left
        loop->run(loop, 20 * 1000);
        testrun(4 == r.fired);

        testrun(NULL == ov_event_loop_free(loop));
    }

    // re-arming works with a single usable slot
    ov_event_loop *loop = ov_event_loop_poll(
        (ov_event_loop_config){.max.sockets = 10, .max.timers = 1});
    testrun(loop);

    struct rearm r = {.loop = loop, .rearm = 2};
    r.last_id = loop->timer.set(loop, 1000, &r, rearm_cb);
    testrun(OV_TIMER_INVALID != r.last_id);
    testrun(run_until_fired(loop, &r.fired, 3));
    testrun(NULL == ov_event_loop_free(loop));

    // a stale id must not unset a newer timer reusing its slot
    loop = ov_event_loop_poll(
        (ov_event_loop_config){.max.sockets = 10, .max.timers = 10});
    testrun(loop);

    size_t fired_a = 0;
    size_t fired_b = 0;

    uint32_t id_a = loop->timer.set(loop, 1000, &fired_a, count_cb);
    testrun(OV_TIMER_INVALID != id_a);
    testrun(run_until_fired(loop, &fired_a, 1));

    uint32_t id_b = loop->timer.set(loop, 1000, &fired_b, count_cb);
    testrun(OV_TIMER_INVALID != id_b);
    testrun(id_a != id_b);

    void *userdata = (void *)1;
    testrun(loop->timer.unset(loop, id_a, &userdata));
    testrun(NULL == userdata);

    testrun(run_until_fired(loop, &fired_b, 1));
    testrun(1 == fired_a);

    // unset returns the userdata of a pending timer
    uint32_t id_c = loop->timer.set(loop, 1000 * 1000, &fired_b, count_cb);
    testrun(OV_TIMER_INVALID != id_c);
    testrun(loop->timer.unset(loop, id_c, &userdata));
    testrun(&fired_b == userdata);
    loop->run(loop, 20 * 1000);
    testrun(1 == fired_b);

    // ids beyond the slot range are harmless (used to index out of bounds)
    testrun(loop->timer.unset(loop, 5000000, NULL));
    testrun(loop->timer.unset(loop, UINT32_MAX, NULL));
    testrun(!loop->timer.unset(loop, OV_TIMER_INVALID, NULL));

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t count_open_fds(void) {

    size_t n = 0;

    // (far above any file handle used here)
    for (int fd = 0; fd < 4096; fd++) {
        if (-1 != fcntl(fd, F_GETFD))
            n++;
    }

    return n;
}

/*----------------------------------------------------------------------------*/

int check_init_failure_closes_wakeup_fds(void) {

    /* With low fd numbers occupied beyond config.max.sockets, the poll loop
     * grows its fd lookup table dynamically for the wakeup socket pair and
     * releases both wakeup fds cleanly on free (no fd leaks). */

    ov_event_loop_config config = {.max.sockets = IMPL_SOCKETS_MIN,
                                   .max.timers = IMPL_TIMERS_MIN};

    int fill[IMPL_SOCKETS_MIN + 1] = {0};
    size_t filled = 0;

    // occupy the low fd numbers
    for (size_t i = 0; i < sizeof(fill) / sizeof(fill[0]); i++) {
        fill[i] = open("/dev/null", O_RDONLY);
        testrun(-1 < fill[i]);
        filled++;
    }

    size_t before = count_open_fds();
    testrun(0 < before);

    for (size_t i = 0; i < 10; i++) {
        ov_event_loop *high_loop = ov_event_loop_poll(config);
        testrun(high_loop);
        PollLoop *pl = AS_POLL_LOOP(high_loop);
        testrun(pl);
        testrun(pl->wakeup[0] >= (int)config.max.sockets);
        testrun(pl->wakeup[1] >= (int)config.max.sockets);
        testrun(2 == pl->active_count);
        testrun(NULL == ov_event_loop_free(high_loop));
    }

    testrun(before == count_open_fds());

    for (size_t i = 0; i < filled; i++) {
        close(fill[i]);
    }

    // with the low numbers free again, creating the loop works
    ov_event_loop *loop = ov_event_loop_poll(config);
    testrun(loop);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_wakeup_from_other_thread(void) {

    /* Timers and sockets set from another thread must be picked up by a
     * poll() already blocking in the loop thread. The loop runs for 5 s,
     * without a working wakeup it would only notice them on timeout. */

    ov_event_loop_config config = {.max.sockets = 20, .max.timers = 10};

    ov_event_loop *loop = ov_event_loop_poll(config);
    testrun(loop);

    struct loop_thread lt = {.loop = loop, .max_usec = 5 * 1000 * 1000};
    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, run_loop_thread, &lt));

    // let the loop block in poll()
    usleep(100 * 1000);

    atomic_bool timer_fired = false;
    testrun(0 != loop->timer.set(loop, 10 * 1000, &timer_fired, flag_timer_cb));
    testrun(wait_for_flag(&timer_fired, 1000 * 1000));

    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));
    testrun((sv[0] < 20) && (sv[1] < 20));

    usleep(50 * 1000);

    atomic_bool io_fired = false;
    testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, &io_fired,
                               flag_io_cb));
    testrun(1 == write(sv[1], "x", 1));
    testrun(wait_for_flag(&io_fired, 1000 * 1000));

    // stop from the other thread ends the loop promptly
    testrun(loop->stop(loop));
    testrun(0 == pthread_join(thread, NULL));
    testrun(lt.result);
    testrun(lt.elapsed_usec < 2 * 1000 * 1000);

    testrun(loop->callback.unset(loop, sv[0], NULL));
    close(sv[0]);
    close(sv[1]);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define STRESS_MAGIC 0x5eed

struct stress_reg {

    uint32_t magic;
    int fd;
    atomic_uint calls;
    unsigned calls_at_unset;
};

static atomic_uint g_stress_mismatch;

static bool stress_io_cb(int socket, uint8_t events, void *data) {

    (void)events;
    struct stress_reg *reg = data;

    // callback and data MUST belong to the same registration
    if (!reg || (STRESS_MAGIC != reg->magic) || (socket != reg->fd)) {
        atomic_fetch_add(&g_stress_mismatch, 1);
        return true;
    }

    char buf[16];
    ssize_t r = read(socket, buf, sizeof(buf));
    (void)r;

    atomic_fetch_add(&reg->calls, 1);
    return true;
}

static bool stress_timer_cb(uint32_t id, void *data) {

    (void)id;
    atomic_fetch_add((atomic_uint *)data, 1);
    return true;
}

/*----------------------------------------------------------------------------*/

int check_cross_thread_registration(void) {

    /* Sockets and timers set and unset from one thread while the loop runs
     * in another. The tables used to be shared without any lock (data races,
     * e.g. a new callback called with the old data), and a callback could
     * still run after unset returned, racing with close() and free().
     * Run under ThreadSanitizer to see the races. Here every callback checks
     * it gets the data of its own registration, and no callback is called
     * after its unset returned. */

    const size_t rounds = 2000;

    ov_event_loop_config config = {.max.sockets = 64, .max.timers = 32};
    ov_event_loop *loop = ov_event_loop_poll(config);
    testrun(loop);

    struct stress_reg *regs = calloc(rounds, sizeof(struct stress_reg));
    testrun(regs);

    atomic_store(&g_stress_mismatch, 0);
    atomic_uint timer_calls = 0;

    struct loop_thread lt = {.loop = loop, .max_usec = 60 * 1000 * 1000};
    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, run_loop_thread, &lt));

    size_t delivered = 0;

    for (size_t i = 0; i < rounds; i++) {

        int sv[2] = {-1, -1};
        testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));
        testrun((sv[0] < 64) && (sv[1] < 64));

        regs[i].magic = STRESS_MAGIC;
        regs[i].fd = sv[0];

        testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, &regs[i],
                                   stress_io_cb));
        testrun(1 == write(sv[1], "x", 1));

        unsigned timer_before = atomic_load(&timer_calls);
        uint32_t id = loop->timer.set(loop, 100, &timer_calls, stress_timer_cb);
        testrun(OV_TIMER_INVALID != id);
        if (i % 2)
            testrun(loop->timer.unset(loop, id, NULL));

        // now and then wait for the delivery, otherwise unset right away
        if (0 == i % 100) {
            uint64_t start = ov_time_get_current_time_usecs();
            while ((0 == atomic_load(&regs[i].calls)) &&
                   (ov_time_get_current_time_usecs() - start < 1000 * 1000))
                usleep(100);
            testrun(0 < atomic_load(&regs[i].calls));
            delivered++;
        }

        if (0 == i % 500) {
            uint64_t start = ov_time_get_current_time_usecs();
            while ((timer_before == atomic_load(&timer_calls)) &&
                   (ov_time_get_current_time_usecs() - start < 1000 * 1000))
                usleep(100);
            testrun(timer_before < atomic_load(&timer_calls));
        }

        // fired by now or unset (a no-op if it fired), never more pending
        testrun(loop->timer.unset(loop, id, NULL));

        testrun(loop->callback.unset(loop, sv[0], NULL));
        regs[i].calls_at_unset = atomic_load(&regs[i].calls);
        close(sv[0]);
        close(sv[1]);
    }

    testrun(loop->stop(loop));
    testrun(0 == pthread_join(thread, NULL));
    testrun(lt.result);

    testrun(0 == atomic_load(&g_stress_mismatch));
    testrun(rounds / 100 == delivered);

    for (size_t i = 0; i < rounds; i++)
        testrun(regs[i].calls_at_unset == atomic_load(&regs[i].calls));
    testrun(0 < atomic_load(&timer_calls));

    free(regs);
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_socket_slot_bounds(void) {

    /* unset read the callback slot before checking the socket against
     * max.sockets (heap overflow, seen with AddressSanitizer). */

    ov_event_loop_config config = {.max.sockets = 20, .max.timers = 10};
    ov_event_loop *loop = ov_event_loop_poll(config);
    testrun(loop);

    /* beyond the slots: never registered, true as by the other loops, no
     * userdata */
    void *userdata = (void *)1;
    testrun(loop->callback.unset(loop, 20, &userdata));
    testrun(NULL == userdata);
    userdata = (void *)1;
    testrun(loop->callback.unset(loop, 1000, &userdata));
    testrun(NULL == userdata);
    userdata = (void *)1;
    testrun(!loop->callback.unset(loop, -1, &userdata));
    testrun((void *)1 == userdata);

    /* High fd numbers beyond config.max.sockets dynamically grow the sparse
     * lookup table while keeping the polled array dense (only active fds). */

    PollLoop *poll_loop = AS_POLL_LOOP(loop);
    testrun(poll_loop);
    testrun(2 == poll_loop->active_count);

    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

    // fds beyond the initial config.max.sockets (20)
    int at_limit = fcntl(sv[0], F_DUPFD, 20);
    int far_behind = fcntl(sv[0], F_DUPFD, 500);
    testrun(20 <= at_limit);
    testrun(500 <= far_behind);

    testrun(!loop->callback.set(loop, -1, OV_EVENT_IO_IN, NULL, stress_io_cb));

    testrun(loop->callback.set(loop, at_limit, OV_EVENT_IO_IN, NULL,
                               stress_io_cb));
    testrun(3 == poll_loop->active_count);
    testrun(loop->callback.set(loop, far_behind, OV_EVENT_IO_IN, NULL,
                               stress_io_cb));
    testrun(4 == poll_loop->active_count);

    // unset shrinks dense active_count back cleanly
    testrun(loop->callback.unset(loop, at_limit, NULL));
    testrun(3 == poll_loop->active_count);
    testrun(loop->callback.unset(loop, far_behind, NULL));
    testrun(2 == poll_loop->active_count);

    // ... and a socket within the initial bounds is set and unset
    testrun(sv[0] < 20);
    testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, NULL,
                               stress_io_cb));
    testrun(3 == poll_loop->active_count);
    testrun(loop->callback.unset(loop, sv[0], NULL));
    testrun(2 == poll_loop->active_count);

    // quota enforcement: at most config.max.sockets user sockets active
    int quota_fds[21];
    for (int i = 0; i < 21; i++) {
        quota_fds[i] = dup(sv[0]);
        testrun(quota_fds[i] >= 0);
    }
    for (int i = 0; i < 20; i++) {
        testrun(loop->callback.set(loop, quota_fds[i], OV_EVENT_IO_IN, NULL,
                                   stress_io_cb));
    }
    testrun(22 == poll_loop->active_count);
    // 21st active user socket exceeds config.max.sockets (20)
    testrun(!loop->callback.set(loop, quota_fds[20], OV_EVENT_IO_IN, NULL,
                                stress_io_cb));
    // replacing an already registered socket still succeeds at full quota
    testrun(loop->callback.set(loop, quota_fds[0], OV_EVENT_IO_IN, NULL,
                               stress_io_cb));
    for (int i = 0; i < 20; i++) {
        testrun(loop->callback.unset(loop, quota_fds[i], NULL));
    }
    testrun(2 == poll_loop->active_count);
    for (int i = 0; i < 21; i++) {
        close(quota_fds[i]);
    }

    close(at_limit);
    close(far_behind);
    close(sv[0]);
    close(sv[1]);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool check_closed_fd_callback(int socket, uint8_t events, void *data) {

    UNUSED(socket);
    UNUSED(events);

    atomic_fetch_add((atomic_int *)data, 1);
    return true;
}

/*----------------------------------------------------------------------------*/

int check_closed_fd_registered(void) {

    /* A fd closed while it is registered is reported with POLLNVAL at
     * once, by every poll, and there is no event for its callback: the
     * loop used all of a CPU until it was stopped. */

    ov_event_loop_config config = {.max.sockets = 64, .max.timers = 32};
    ov_event_loop *loop = ov_event_loop_poll(config);
    testrun(loop);

    int pair[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, pair));

    atomic_int called = 0;

    testrun(loop->callback.set(loop, pair[0],
                               OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE |
                                   OV_EVENT_IO_ERR,
                               &called, check_closed_fd_callback));

    int closed = pair[0];
    close(pair[0]);

    clock_t start = clock();
    testrun(loop->run(loop, 300 * 1000));
    double cpu = (double)(clock() - start) / CLOCKS_PER_SEC;

    testrun_log("300 ms of loop used %.3f s of CPU", cpu);
    testrun(cpu < 0.1);
    testrun(0 == atomic_load(&called));

    // the registration is gone, the slot is free for a new fd
    PollLoop *poll_loop = AS_POLL_LOOP(loop);
    testrun(poll_loop);
    testrun(-1 == poll_loop->fds[closed].fd);
    testrun(NULL == poll_loop->cb.socket[closed].func);

    // a registered fd which is open still works
    int again[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, again));
    testrun(loop->callback.set(loop, again[0], OV_EVENT_IO_IN, &called,
                               check_closed_fd_callback));
    testrun(1 == write(again[1], "x", 1));
    testrun(loop->run(loop, 50 * 1000));
    testrun(0 < atomic_load(&called));

    testrun(loop->callback.unset(loop, again[0], NULL));
    close(again[0]);
    close(again[1]);
    close(pair[1]);

    testrun(NULL == loop->free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct hangup {
    ov_event_loop *loop;
    atomic_int calls;
    bool set_again;
    int peer;
};

static bool hangup_cb(int socket, uint8_t events, void *data) {

    struct hangup *h = data;
    atomic_fetch_add(&h->calls, 1);

    if (!(events & OV_EVENT_IO_CLOSE) || !h->set_again)
        return true;

    /* The callback closes the socket and registers a new one which got
     * the same fd: this new registration is kept. */
    h->set_again = false;
    h->loop->callback.unset(h->loop, socket, NULL);

    int pair[2] = {-1, -1};
    if (0 != socketpair(AF_UNIX, SOCK_STREAM, 0, pair))
        return false;

    if (socket != dup2(pair[0], socket))
        return false;

    close(pair[0]);
    h->peer = pair[1];

    return h->loop->callback.set(h->loop, socket,
                                 OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, h,
                                 hangup_cb);
}

/*----------------------------------------------------------------------------*/

int check_hangup_releases_socket(void) {

    /* poll reports POLLHUP of a socket whose peer hung up on every pass.
     * The registration was kept, a callback which did not unset the socket
     * was called again and again with 100 % CPU. The Linux loop releases
     * the registration after the callback, the socket stays open. */

    ov_event_loop_config config = {.max.sockets = 64, .max.timers = 32};
    ov_event_loop *loop = ov_event_loop_poll(config);
    testrun(loop);
    PollLoop *poll_loop = AS_POLL_LOOP(loop);

    int pair[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, pair));

    struct hangup h = {.loop = loop};

    testrun(loop->callback.set(loop, pair[0],
                               OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, &h,
                               hangup_cb));
    close(pair[1]);

    clock_t start = clock();
    testrun(loop->run(loop, 300 * 1000));
    double cpu = (double)(clock() - start) / CLOCKS_PER_SEC;

    testrun_log("300 ms of loop used %.3f s of CPU", cpu);
    testrun(cpu < 0.1);
    testrun(1 == atomic_load(&h.calls));
    testrun(-1 == poll_loop->fds[pair[0]].fd);
    testrun(NULL == poll_loop->cb.socket[pair[0]].func);

    // the socket was not closed by the loop
    testrun(-1 != fcntl(pair[0], F_GETFD));

    close(pair[0]);

    /* Set again by the callback (same fd, new socket): the new
     * registration stays. */

    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    atomic_store(&h.calls, 0);
    h.set_again = true;
    testrun(loop->callback.set(loop, pair[0],
                               OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, &h,
                               hangup_cb));
    close(pair[1]);
    testrun(loop->run(loop, 100 * 1000));
    testrun(1 == atomic_load(&h.calls));
    testrun(pair[0] == poll_loop->fds[pair[0]].fd);
    testrun(hangup_cb == poll_loop->cb.socket[pair[0]].func);

    testrun(loop->callback.unset(loop, pair[0], NULL));
    close(pair[0]);
    close(h.peer);
    testrun(NULL == loop->free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void noop_signal_handler(int signum) { (void)signum; }

int check_eintr_does_not_stop_loop(void) {

    /* A signal interrupting poll() (EINTR) must neither end the loop nor
     * make run() fail. */

    struct sigaction old = {0};
    struct sigaction action = {
        .sa_handler = noop_signal_handler,
        .sa_flags = 0, // no SA_RESTART, poll() fails with EINTR
    };
    sigemptyset(&action.sa_mask);
    testrun(0 == sigaction(SIGUSR1, &action, &old));

    ov_event_loop_config config = {.max.sockets = 10, .max.timers = 10};

    ov_event_loop *loop = ov_event_loop_poll(config);
    testrun(loop);

    struct loop_thread lt = {.loop = loop, .max_usec = 500 * 1000};
    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, run_loop_thread, &lt));

    usleep(100 * 1000);
    testrun(0 == pthread_kill(thread, SIGUSR1));
    usleep(50 * 1000);
    testrun(0 == pthread_kill(thread, SIGUSR1));

    testrun(0 == pthread_join(thread, NULL));
    testrun(lt.result);
    testrun(lt.elapsed_usec >= 400 * 1000);

    testrun(NULL == ov_event_loop_free(loop));
    testrun(0 == sigaction(SIGUSR1, &old, NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct busy {

    atomic_uint calls;
    atomic_bool nested_result;
    atomic_bool nested_called;
    ov_event_loop *loop;
};

static bool busy_cb(int fd, uint8_t events, void *data) {

    // the socket is not read: it stays ready and is dispatched again
    (void)fd;
    (void)events;
    struct busy *busy = data;
    atomic_fetch_add(&busy->calls, 1);
    usleep(2000);
    return true;
}

static bool drain_cb(int fd, uint8_t events, void *data) {

    (void)events;
    struct busy *busy = data;
    char buf[8];
    ssize_t r = read(fd, buf, sizeof(buf));
    (void)r;
    atomic_fetch_add(&busy->calls, 1);
    return true;
}

static bool nested_run_cb(uint32_t id, void *data) {

    (void)id;
    struct busy *busy = data;
    atomic_store(&busy->nested_result, busy->loop->run(busy->loop, 1000));
    atomic_store(&busy->nested_called, true);
    return true;
}

/*----------------------------------------------------------------------------*/

int check_unset_of_ready_socket(void) {

    /* callback.unset from another thread waited until no callback of the
     * socket was running, and removed the registration then. A socket
     * which stays ready was dispatched again before the waiting thread
     * got the lock: unset took up to some hundred ms, without upper
     * bound. The registration is removed first, at most the callback
     * which is running is waited for. */

    ov_event_loop *loop = ov_event_loop_poll(
        (ov_event_loop_config){.max.sockets = 64, .max.timers = 8});
    testrun(loop);

    struct loop_thread lt = {.loop = loop, .max_usec = 120 * 1000 * 1000};
    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, run_loop_thread, &lt));

    unsigned more_than_one = 0;

    for (size_t round = 0; round < 30; round++) {

        int sv[2] = {-1, -1};
        testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

        struct busy busy = {0};
        void *userdata = NULL;

        testrun(1 == write(sv[1], "x", 1));
        testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, &busy,
                                   busy_cb));

        /* Bounded: if the loop is not woken up for the new socket (the
         * wakeup of callback.set failed), the callback is never called,
         * and this waited without end. 5 s, then the test fails. */
        for (size_t waited = 0;
             (atomic_load(&busy.calls) < 3) && (waited < 25000); waited++)
            usleep(200);

        if (atomic_load(&busy.calls) < 3) {

            // no thread is left behind which uses lt and the loop
            loop->stop(loop);
            pthread_join(thread, NULL);
            close(sv[0]);
            close(sv[1]);
            ov_event_loop_free(loop);
            testrun(!"socket set while the loop runs is not dispatched");
        }

        unsigned before = atomic_load(&busy.calls);
        testrun(loop->callback.unset(loop, sv[0], &userdata));
        unsigned after = atomic_load(&busy.calls);

        testrun(userdata == &busy);

        // the callback running when unset was called, and maybe one
        // which was started before unset got the lock
        if (after > before + 1)
            more_than_one++;

        // not called again
        usleep(10 * 1000);
        testrun(after == atomic_load(&busy.calls));

        // not registered: no data
        userdata = &busy;
        testrun(loop->callback.unset(loop, sv[0], &userdata));
        testrun(NULL == userdata);

        close(sv[0]);
        close(sv[1]);
    }

    testrun(0 == more_than_one);

    testrun(loop->stop(loop));
    testrun(0 == pthread_join(thread, NULL));
    testrun(lt.result);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_one_run_at_a_time(void) {

    /* A run started within a callback, or by a second thread, used the
     * state of the run in progress: an outer run of 2 s ended with a
     * nested run of 1 ms. */

    ov_event_loop *loop = ov_event_loop_poll(
        (ov_event_loop_config){.max.sockets = 64, .max.timers = 8});
    testrun(loop);

    struct busy busy = {.loop = loop};
    atomic_store(&busy.nested_result, true);

    testrun(OV_TIMER_INVALID !=
            loop->timer.set(loop, 20 * 1000, &busy, nested_run_cb));

    uint64_t start = ov_time_get_current_time_usecs();
    testrun(loop->run(loop, 300 * 1000));
    uint64_t used = ov_time_get_current_time_usecs() - start;

    testrun(atomic_load(&busy.nested_called));
    testrun(!atomic_load(&busy.nested_result));
    testrun(used >= 250 * 1000);
    testrun(!loop->is_running(loop));

    // a second thread
    struct loop_thread lt = {.loop = loop, .max_usec = 60 * 1000 * 1000};
    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, run_loop_thread, &lt));

    while (!loop->is_running(loop))
        usleep(1000);
    usleep(20 * 1000);

    testrun(!loop->run(loop, 1000));
    testrun(!loop->run(loop, OV_RUN_ONCE));

    // the run of the thread goes on
    usleep(20 * 1000);
    testrun(loop->is_running(loop));

    testrun(loop->stop(loop));
    testrun(0 == pthread_join(thread, NULL));
    testrun(lt.result);
    testrun(!loop->is_running(loop));

    // and the loop can be run again
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(loop->run(loop, 2000));

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_run_once_dispatches(void) {

    /* OV_RUN_ONCE looks at the events which are pending, once, without
     * waiting. The Linux loop ran it as 1000 usec and did not look at
     * all if less than 1 ms was left when the loop was entered. */

    ov_event_loop *loop = ov_event_loop_poll(
        (ov_event_loop_config){.max.sockets = 64, .max.timers = 8});
    testrun(loop);

    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

    struct busy busy = {0};
    testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, &busy, drain_cb));

    // the registration is picked up
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(loop->run(loop, OV_RUN_ONCE));
    atomic_store(&busy.calls, 0);

    for (unsigned i = 1; i <= 200; i++) {

        testrun(1 == write(sv[1], "x", 1));
        testrun(loop->run(loop, OV_RUN_ONCE));
        testrun(i == atomic_load(&busy.calls));
        testrun(!loop->is_running(loop));
    }

    // nothing pending: returns at once
    // (the best of some rounds: the host may stand still within one)
    uint64_t took = UINT64_MAX;
    for (unsigned n = 0; (n < 50) && (took >= 50 * 1000); n++) {
        const uint64_t start = ov_time_get_current_time_usecs();
        for (unsigned i = 0; i < 100; i++)
            testrun(loop->run(loop, OV_RUN_ONCE));
        took = ov_time_get_current_time_usecs() - start;
    }
    testrun(took < 50 * 1000);
    testrun(200 == atomic_load(&busy.calls));

    testrun(loop->callback.unset(loop, sv[0], NULL));
    close(sv[0]);
    close(sv[1]);

    testrun(NULL == ov_event_loop_free(loop));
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

int check_config_below_impl_minimum(void) {

    /* The public minimum is 1 socket and 1 timer, the poll loop needs 10
     * of each for itself: a config in between is raised, not refused. */

    for (uint32_t n = OV_EVENT_LOOP_SOCKETS_MIN; n < IMPL_SOCKETS_MIN; n++) {

        ov_event_loop *loop = ov_event_loop_poll(
            (ov_event_loop_config){.max.sockets = n, .max.timers = n});

        testrun(loop);

        PollLoop *poll_loop = (PollLoop *)loop;
        testrun(IMPL_SOCKETS_MIN <= poll_loop->config.max.sockets);
        testrun(IMPL_TIMERS_MIN <= poll_loop->config.max.timers);

        testrun(NULL == ov_event_loop_free(loop));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct gap_io {

    ov_event_loop *loop;
    size_t calls;
    uint8_t events;

    // done by the callback
    bool read;
    int unset;
    int set;
    void *set_data;
    bool set_result;
};

static bool gap_io_cb(int socket, uint8_t events, void *data) {

    struct gap_io *io = data;
    io->calls++;
    io->events = events;

    if (io->read) {
        char buf[8];
        ssize_t r = read(socket, buf, sizeof(buf));
        (void)r;
    }

    if (-1 < io->unset)
        io->loop->callback.unset(io->loop, io->unset, NULL);

    if (-1 < io->set)
        io->set_result = io->loop->callback.set(
            io->loop, io->set, OV_EVENT_IO_IN, io->set_data, gap_io_cb);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool gap_timer_cb(uint32_t id, void *data) {

    (void)id;
    size_t *fired = data;
    (*fired)++;
    return true;
}

/*----------------------------------------------------------------------------*/

int check_no_poll_loop(void) {

    /* A loop of another implementation, and something which is no loop at
     * all, are not used as poll loop. */

    ov_event_loop *no_loop = calloc(1, sizeof(PollLoop));
    ov_event_loop *other = calloc(1, sizeof(PollLoop));
    testrun(no_loop);
    testrun(other);
    testrun(ov_event_loop_set_type(other, 0x7777));

    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

    struct gap_io io = {.unset = -1, .set = -1};
    size_t fired = 0;

    ov_event_loop *loops[] = {no_loop, other, NULL};

    for (size_t i = 0; i < sizeof(loops) / sizeof(loops[0]); i++) {

        ov_event_loop *l = loops[i];
        void *userdata = &io;

        testrun(NULL == AS_POLL_LOOP(l));
        testrun(l == impl_poll_event_loop_free(l));
        testrun(!impl_poll_event_loop_is_running(l));
        testrun(!impl_poll_event_loop_stop(l));
        testrun(!impl_poll_event_loop_run(l, OV_RUN_ONCE));
        testrun(!impl_poll_event_loop_callback_set(l, sv[0], OV_EVENT_IO_IN,
                                                   &io, gap_io_cb));
        testrun(!impl_poll_event_loop_callback_unset(l, sv[0], &userdata));
        testrun(&io == userdata);
        testrun(OV_TIMER_INVALID ==
                impl_poll_event_loop_timer_set(l, 1000, &fired, gap_timer_cb));
        testrun(!impl_poll_event_loop_timer_unset(l, 1, &userdata));
        testrun(&io == userdata);
    }

    testrun(0 == io.calls);
    testrun(0 == fired);

    // (the socket was not made non blocking)
    testrun(0 == (fcntl(sv[0], F_GETFL, 0) & O_NONBLOCK));

    close(sv[0]);
    close(sv[1]);
    free(no_loop);
    free(other);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_loop_without_tables(void) {

    ov_event_loop *loop = ov_event_loop_poll(
        (ov_event_loop_config){.max.sockets = 32, .max.timers = 10});
    testrun(loop);
    PollLoop *pl = AS_POLL_LOOP(loop);
    testrun(pl);

    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

    struct gap_io io = {.unset = -1, .set = -1, .read = true};
    testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, &io, gap_io_cb));
    testrun(1 == write(sv[1], "x", 1));

    /* A loop without one of its tables does not run, and is not left
     * "running" */

    DataSocket *sockets = pl->cb.socket;
    pl->cb.socket = NULL;
    testrun(!loop->run(loop, OV_RUN_ONCE));
    testrun(!loop->run(loop, 1000));
    testrun(!loop->is_running(loop));
    testrun(!pl->dispatch.running);
    void *userdata = &io;
    testrun(!loop->callback.unset(loop, sv[0], &userdata));
    testrun(&io == userdata);
    pl->cb.socket = sockets;

    DataTimer *timers = pl->cb.timer;
    pl->cb.timer = NULL;
    testrun(!loop->run(loop, OV_RUN_ONCE));
    testrun(!loop->is_running(loop));
    pl->cb.timer = timers;

    struct pollfd *fds = pl->fds;
    pl->fds = NULL;
    testrun(!loop->run(loop, OV_RUN_ONCE));
    testrun(!loop->is_running(loop));

    // nothing to close, the wakeup sockets are kept
    int wakeup[2] = {pl->wakeup[0], pl->wakeup[1]};
    testrun(!close_all_sockets(pl));
    testrun(wakeup[0] == pl->wakeup[0]);
    testrun(wakeup[1] == pl->wakeup[1]);
    pl->fds = fds;

    testrun(!close_all_sockets(NULL));

    testrun(0 == io.calls);

    // complete again
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 == io.calls);
    testrun(OV_EVENT_IO_IN == io.events);

    testrun(loop->callback.unset(loop, sv[0], &userdata));
    testrun(&io == userdata);

    /* free of a loop which lost its tables: what is there is freed (run
     * with ASan), the sockets are not closed without the table of them */

    free(pl->fds);
    pl->fds = NULL;
    free(pl->cb.socket);
    pl->cb.socket = NULL;
    free(pl->cb.timer);
    pl->cb.timer = NULL;
    testrun(0 == pthread_cond_destroy(&pl->idle));
    testrun(0 == pthread_mutex_destroy(&pl->lock));
    pl->lock_initialized = false;

    testrun(NULL == loop->free(loop));

    testrun(0 == close(wakeup[0]));
    testrun(0 == close(wakeup[1]));

    close(sv[0]);
    close(sv[1]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The internal wakeup fds are no sockets of the caller: set and unset of
 * them are refused, the wakeup keeps working */
int check_wakeup_fds_refused(void) {

    ov_event_loop *loop = ov_event_loop_poll(
        (ov_event_loop_config){.max.sockets = 32, .max.timers = 10});
    testrun(loop);
    PollLoop *pl = AS_POLL_LOOP(loop);
    testrun(pl);

    for (size_t i = 0; i < 2; i++) {

        int fd = pl->wakeup[i];
        testrun(0 <= fd);

        testrun(!loop->callback.set(loop, fd, OV_EVENT_IO_IN, NULL,
                                    stress_io_cb));
        void *userdata = (void *)1;
        testrun(!loop->callback.unset(loop, fd, &userdata));
        testrun((void *)1 == userdata);

        testrun(just_read_empty == pl->cb.socket[fd].func);
        testrun(pl == pl->cb.socket[fd].data);
        testrun(fd == pl->fds[fd].fd);
    }

    testrun(wakeup_poll(pl));
    testrun(loop->run(loop, OV_RUN_ONCE));

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static atomic_int batch_calls;

static bool stop_in_batch(int socket, uint8_t events, void *userdata) {

    (void)socket;
    (void)events;
    ov_event_loop *loop = userdata;
    atomic_fetch_add(&batch_calls, 1);
    loop->stop(loop);
    return true;
}

/* A stop within a callback ends the run before the next ready socket of the
 * same poll is dispatched (also with OV_RUN_ONCE) */
int check_stop_within_batch(void) {

    ov_event_loop *loop = ov_event_loop_poll(
        (ov_event_loop_config){.max.sockets = 32, .max.timers = 10});
    testrun(loop);

    int a[2] = {-1, -1};
    int b[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, a));
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, b));

    testrun(loop->callback.set(loop, a[0], OV_EVENT_IO_IN, loop,
                               stop_in_batch));
    testrun(loop->callback.set(loop, b[0], OV_EVENT_IO_IN, loop,
                               stop_in_batch));

    // both are ready for the same poll
    testrun(1 == write(a[1], "x", 1));
    testrun(1 == write(b[1], "x", 1));

    atomic_store(&batch_calls, 0);
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 == atomic_load(&batch_calls));

    // the next run dispatches again (nothing was read), one only
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(2 <= atomic_load(&batch_calls));

    atomic_store(&batch_calls, 0);
    testrun(loop->run(loop, 1000 * 1000));
    testrun(1 == atomic_load(&batch_calls));

    testrun(loop->callback.unset(loop, a[0], NULL));
    testrun(loop->callback.unset(loop, b[0], NULL));
    close(a[0]);
    close(a[1]);
    close(b[0]);
    close(b[1]);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_wakeup_socket(void) {

    ov_event_loop *loop = ov_event_loop_poll(
        (ov_event_loop_config){.max.sockets = 32, .max.timers = 10});
    testrun(loop);
    PollLoop *pl = AS_POLL_LOOP(loop);
    testrun(pl);

    /* The wakeup socket is full: a wakeup is pending, which is as good as
     * one sent. errno of the caller is kept. */

    char chunk[1024] = {0};
    while (0 < send(pl->wakeup[0], chunk, sizeof(chunk), 0)) {
    }
    while (1 == send(pl->wakeup[0], chunk, 1, 0)) {
    }

    errno = 0;
    testrun(-1 == send(pl->wakeup[0], chunk, 1, 0));
    testrun((EAGAIN == errno) || (EWOULDBLOCK == errno));

    errno = ERANGE;
    testrun(wakeup_poll(pl));
    testrun(ERANGE == errno);
    testrun(loop->stop(loop));
    testrun(ERANGE == errno);

    testrun(loop->run(loop, OV_RUN_ONCE));

    /* just_read_empty: reads what is there, of a socket of a loop */

    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));
    testrun(3 == write(sv[1], "abc", 3));

    testrun(!just_read_empty(-1, OV_EVENT_IO_IN, pl));
    testrun(!just_read_empty(sv[0], 0, pl));
    testrun(!just_read_empty(sv[0], OV_EVENT_IO_IN, NULL));

    // (nothing was read)
    char buf[8] = {0};
    testrun(3 == recv(sv[0], buf, sizeof(buf), MSG_PEEK | MSG_DONTWAIT));

    testrun(just_read_empty(sv[0], OV_EVENT_IO_IN, pl));
    errno = 0;
    testrun(-1 == recv(sv[0], buf, sizeof(buf), MSG_DONTWAIT));
    testrun((EAGAIN == errno) || (EWOULDBLOCK == errno));

    close(sv[0]);
    close(sv[1]);

    /* Without wakeup socket: nobody is woken up. Sockets and timers are
     * set anyway, the loop picks them up with its next pass. */

    int wakeup = pl->wakeup[0];
    pl->wakeup[0] = -1;

    testrun(!wakeup_poll(pl));
    testrun(!loop->stop(loop));
    testrun(!loop->is_running(loop));

    size_t fired = 0;
    uint32_t id = loop->timer.set(loop, 1, &fired, gap_timer_cb);
    testrun(OV_TIMER_INVALID != id);

    for (size_t i = 0; (i < 100) && (0 == fired); i++)
        testrun(loop->run(loop, 1000));

    testrun(1 == fired);

    pl->wakeup[0] = wakeup;

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_timer_ids_and_limits(void) {

    ov_event_loop *loop = ov_event_loop_poll(
        (ov_event_loop_config){.max.sockets = 32, .max.timers = 10});
    testrun(loop);
    PollLoop *pl = AS_POLL_LOOP(loop);
    testrun(pl);

    size_t fired = 0;
    void *userdata = NULL;

    testrun(NULL == find_timer(pl, OV_TIMER_INVALID));
    testrun(NULL == find_timer(pl, 1));

    testrun(OV_TIMER_INVALID == loop->timer.set(loop, 1000, &fired, NULL));

    for (uint32_t i = 0; i < pl->config.max.timers; i++)
        testrun(!pl->cb.timer[i].enabled);

    /* A timer beyond the end of time is one at the end of it */

    uint32_t id = loop->timer.set(loop, UINT64_MAX, &fired, gap_timer_cb);
    testrun(OV_TIMER_INVALID != id);

    DataTimer *timer = find_timer(pl, id);
    testrun(timer);
    testrun(UINT64_MAX == timer->absolute_usec);
    testrun(&fired == timer->userdata);
    testrun(gap_timer_cb == timer->callback);

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(0 == fired);

    testrun(loop->timer.unset(loop, id, &userdata));
    testrun(&fired == userdata);
    testrun(NULL == find_timer(pl, id));

    // gone: no data
    userdata = &fired;
    testrun(loop->timer.unset(loop, id, &userdata));
    testrun(NULL == userdata);

    /* The ids wrap around: 0 is no id, and ids in use are not used twice */

    pl->last_timer_id = UINT32_MAX;
    uint32_t first = loop->timer.set(loop, 1000 * 1000, &fired, gap_timer_cb);
    testrun(1 == first);

    pl->last_timer_id = 0;
    uint32_t second =
        loop->timer.set(loop, 1000 * 1000, &fired, gap_timer_cb);
    testrun(2 == second);

    pl->last_timer_id = UINT32_MAX;
    uint32_t third = loop->timer.set(loop, 1000 * 1000, &fired, gap_timer_cb);
    testrun(3 == third);

    testrun(find_timer(pl, first) != find_timer(pl, second));
    testrun(find_timer(pl, first) != find_timer(pl, third));
    testrun(find_timer(pl, second) != find_timer(pl, third));

    testrun(loop->timer.unset(loop, second, NULL));
    testrun(find_timer(pl, first));
    testrun(NULL == find_timer(pl, second));
    testrun(find_timer(pl, third));

    testrun(loop->timer.unset(loop, first, NULL));
    testrun(loop->timer.unset(loop, third, NULL));
    testrun(0 == fired);

    testrun(NULL == ov_event_loop_free(loop));

    /* A config of nothing is the minimum of the implementation, and there
     * are no more timers than configured */

    loop = ov_event_loop_poll((ov_event_loop_config){0});
    testrun(loop);
    pl = AS_POLL_LOOP(loop);
    testrun(pl);
    testrun(IMPL_SOCKETS_MIN == pl->config.max.sockets);
    testrun(IMPL_TIMERS_MIN == pl->config.max.timers);

    uint32_t ids[IMPL_TIMERS_MIN] = {0};

    for (size_t i = 0; i < IMPL_TIMERS_MIN; i++) {

        ids[i] = loop->timer.set(loop, 1000 * 1000, &fired, gap_timer_cb);
        testrun(OV_TIMER_INVALID != ids[i]);

        for (size_t k = 0; k < i; k++)
            testrun(ids[k] != ids[i]);
    }

    testrun(OV_TIMER_INVALID ==
            loop->timer.set(loop, 1000 * 1000, &fired, gap_timer_cb));

    testrun(loop->timer.unset(loop, ids[3], &userdata));
    testrun(&fired == userdata);

    uint32_t again = loop->timer.set(loop, 1000 * 1000, &fired, gap_timer_cb);
    testrun(OV_TIMER_INVALID != again);

    for (size_t i = 0; i < IMPL_TIMERS_MIN; i++)
        testrun(ids[i] != again);

    testrun(OV_TIMER_INVALID ==
            loop->timer.set(loop, 1000 * 1000, &fired, gap_timer_cb));

    testrun(0 == fired);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_dispatch_cases(void) {

    ov_event_loop *loop = ov_event_loop_poll(
        (ov_event_loop_config){.max.sockets = 64, .max.timers = 10});
    testrun(loop);
    PollLoop *pl = AS_POLL_LOOP(loop);
    testrun(pl);

    int one[2] = {-1, -1};
    int two[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, one));
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, two));

    // sockets are dispatched in the order of their numbers
    int low = (one[0] < two[0]) ? one[0] : two[0];
    int high = (one[0] < two[0]) ? two[0] : one[0];
    int low_peer = (one[0] < two[0]) ? one[1] : two[1];
    int high_peer = (one[0] < two[0]) ? two[1] : one[1];

    /* A socket which is to be written only */

    struct gap_io out = {.loop = loop, .unset = -1, .set = -1};
    testrun(loop->callback.set(loop, low, OV_EVENT_IO_OUT, &out, gap_io_cb));
    testrun(1 == write(low_peer, "x", 1));

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 == out.calls);
    testrun(OV_EVENT_IO_OUT == out.events);

    void *userdata = NULL;
    testrun(loop->callback.unset(loop, low, &userdata));
    testrun(&out == userdata);

    /* Both are ready, the callback of the first one unsets the second
     * one: its callback is not called for the event polled already */

    struct gap_io a = {.loop = loop, .unset = high, .set = -1, .read = true};
    struct gap_io b = {.loop = loop, .unset = -1, .set = -1, .read = true};

    testrun(1 == write(high_peer, "y", 1));

    testrun(loop->callback.set(loop, low, OV_EVENT_IO_IN, &a, gap_io_cb));
    testrun(loop->callback.set(loop, high, OV_EVENT_IO_IN, &b, gap_io_cb));

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 == a.calls);
    testrun(OV_EVENT_IO_IN == a.events);
    testrun(0 == b.calls);
    testrun(-1 == pl->fds[high].fd);

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 == a.calls);
    testrun(0 == b.calls);

    /* The callback of the first one sets the second one, with other data:
     * the event polled before is not handed to the new callback, the next
     * one is */

    struct gap_io c = {.loop = loop, .unset = -1, .set = -1, .read = true};

    a.unset = -1;
    a.set = high;
    a.set_data = &c;
    testrun(loop->callback.set(loop, high, OV_EVENT_IO_IN, &b, gap_io_cb));
    testrun(1 == write(low_peer, "x", 1));

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(2 == a.calls);
    testrun(a.set_result);
    testrun(0 == b.calls);
    testrun(0 == c.calls);
    testrun(&c == pl->cb.socket[high].data);

    a.set = -1;
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(2 == a.calls);
    testrun(0 == b.calls);
    testrun(1 == c.calls);
    testrun(OV_EVENT_IO_IN == c.events);

    /* A callback sets its own socket again, with other data */

    a.set = low;
    a.set_data = &b;
    a.set_result = false;
    testrun(1 == write(low_peer, "x", 1));

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(3 == a.calls);
    testrun(a.set_result);
    testrun(0 == b.calls);

    testrun(1 == write(low_peer, "x", 1));
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(3 == a.calls);
    testrun(1 == b.calls);
    testrun(1 == c.calls);

    /* poll fails (more sockets than files allowed): the run fails, and the
     * loop is not left "running" */

    struct rlimit saved = {0};
    testrun(0 == getrlimit(RLIMIT_NOFILE, &saved));

    struct rlimit limited = saved;
    /* Dense poll() only passes active_count (4) fds; set rlim_cur below that. */
    limited.rlim_cur = 2;
    testrun(0 == setrlimit(RLIMIT_NOFILE, &limited));

    bool once = loop->run(loop, OV_RUN_ONCE);
    bool longer = loop->run(loop, 1000 * 1000);
    bool running = loop->is_running(loop);

    testrun(0 == setrlimit(RLIMIT_NOFILE, &saved));

    testrun(!once);
    testrun(!longer);
    testrun(!running);
    testrun(!pl->dispatch.running);

    testrun(loop->run(loop, OV_RUN_ONCE));

    testrun(loop->callback.unset(loop, low, NULL));
    testrun(loop->callback.unset(loop, high, NULL));

    close(one[0]);
    close(one[1]);
    close(two[0]);
    close(two[1]);

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct idle_helper {

    PollLoop *loop;
    atomic_bool done;
};

static void *idle_helper_thread(void *arg) {

    struct idle_helper *helper = arg;

    usleep(2000);

    // "the callback returns"
    pthread_mutex_lock(&helper->loop->lock);
    atomic_store(&helper->done, true);
    callback_done(helper->loop);
    pthread_mutex_unlock(&helper->loop->lock);

    return NULL;
}

/*----------------------------------------------------------------------------*/

int check_set_waits_for_running_callback(void) {

    /* callback.set of a socket whose callback runs within another thread
     * returns when that callback returned. The state of the dispatch is
     * set here, without a loop which runs. */

    ov_event_loop *loop = ov_event_loop_poll(
        (ov_event_loop_config){.max.sockets = 64, .max.timers = 10});
    testrun(loop);
    PollLoop *pl = AS_POLL_LOOP(loop);
    testrun(pl);

    int one[2] = {-1, -1};
    int two[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, one));
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, two));

    struct gap_io a = {.loop = loop, .unset = -1, .set = -1};
    struct gap_io b = {.loop = loop, .unset = -1, .set = -1};

    testrun(loop->callback.set(loop, one[0], OV_EVENT_IO_IN, &a, gap_io_cb));
    testrun(loop->callback.set(loop, two[0], OV_EVENT_IO_IN, &a, gap_io_cb));

    /* The thread of the loop itself (a callback) does not wait for itself */

    pthread_mutex_lock(&pl->lock);
    pl->dispatch.running = true;
    pl->dispatch.thread = pthread_self();
    pl->dispatch.socket = one[0];
    pthread_mutex_unlock(&pl->lock);

    testrun(loop->callback.set(loop, one[0], OV_EVENT_IO_IN, &b, gap_io_cb));
    testrun(&b == pl->cb.socket[one[0]].data);
    testrun(one[0] == pl->dispatch.socket);

    /* Another thread waits, but not for the callback of another socket */

    struct idle_helper helper = {.loop = pl};
    pthread_t thread;

    pthread_mutex_lock(&pl->lock);
    testrun(0 == pthread_create(&thread, NULL, idle_helper_thread, &helper));
    pl->dispatch.thread = thread;
    pthread_mutex_unlock(&pl->lock);

    testrun(loop->callback.set(loop, two[0], OV_EVENT_IO_IN, &b, gap_io_cb));
    testrun(&b == pl->cb.socket[two[0]].data);

    testrun(loop->callback.set(loop, one[0], OV_EVENT_IO_IN, &a, gap_io_cb));
    testrun(atomic_load(&helper.done));
    testrun(-1 == pl->dispatch.socket);
    testrun(&a == pl->cb.socket[one[0]].data);

    testrun(0 == pthread_join(thread, NULL));

    pthread_mutex_lock(&pl->lock);
    pl->dispatch.running = false;
    pthread_mutex_unlock(&pl->lock);

    // the loop works as before
    testrun(1 == write(one[1], "x", 1));
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 == a.calls);
    testrun(0 == b.calls);

    testrun(loop->callback.unset(loop, one[0], NULL));
    testrun(loop->callback.unset(loop, two[0], NULL));

    close(one[0]);
    close(one[1]);
    close(two[0]);
    close(two[1]);

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_init_with_limited_files(void) {

    ov_event_loop_config config = {.max.sockets = 100, .max.timers = 100};

    testrun(!poll_loop_init(NULL, config));

    struct rlimit saved = {0};
    testrun(0 == getrlimit(RLIMIT_NOFILE, &saved));

    /* Less files allowed than the loop needs sockets for itself */

    PollLoop *pl = calloc(1, sizeof(PollLoop));
    testrun(pl);

    struct rlimit limited = saved;
    limited.rlim_cur = IMPL_SOCKETS_MIN - 1;
    testrun(0 == setrlimit(RLIMIT_NOFILE, &limited));

    ov_event_loop_config adapted =
        ov_event_loop_config_adapt_to_runtime(config);
    bool init = poll_loop_init(pl, config);
    ov_event_loop *loop = ov_event_loop_poll(config);

    testrun(0 == setrlimit(RLIMIT_NOFILE, &saved));

    testrun(IMPL_SOCKETS_MIN - 1 == adapted.max.sockets);
    testrun(IMPL_SOCKETS_MIN - 1 == adapted.max.timers);
    testrun(!init);
    testrun(NULL == loop);
    testrun(NULL == pl->fds);
    testrun(NULL == pl->cb.socket);
    testrun(NULL == pl->cb.timer);
    testrun(!pl->lock_initialized);
    testrun(-1 == pl->wakeup[0]);
    testrun(-1 == pl->wakeup[1]);

    /* No files allowed at all */

    limited.rlim_cur = 0;
    testrun(0 == setrlimit(RLIMIT_NOFILE, &limited));

    adapted = ov_event_loop_config_adapt_to_runtime(config);
    loop = ov_event_loop_poll(config);

    testrun(0 == setrlimit(RLIMIT_NOFILE, &saved));

    testrun(0 == adapted.max.sockets);
    testrun(0 == adapted.max.timers);
    testrun(NULL == loop);

    /* Enough for the tables, but no file left for the wakeup sockets */

    int fill[IMPL_SOCKETS_MIN + 1] = {0};
    size_t filled = 0;

    for (size_t i = 0; i < sizeof(fill) / sizeof(fill[0]); i++) {

        fill[i] = open("/dev/null", O_RDONLY);
        testrun(-1 < fill[i]);
        filled++;

        // each number below is in use
        if (fill[i] >= IMPL_SOCKETS_MIN - 1)
            break;
    }

    size_t before = count_open_fds();

    limited.rlim_cur = IMPL_SOCKETS_MIN;
    testrun(0 == setrlimit(RLIMIT_NOFILE, &limited));

    init = poll_loop_init(pl, config);
    loop = ov_event_loop_poll(config);

    testrun(0 == setrlimit(RLIMIT_NOFILE, &saved));

    testrun(!init);
    testrun(NULL == loop);
    testrun(NULL == pl->fds);
    testrun(NULL == pl->polled);
    testrun(NULL == pl->generation);
    testrun(NULL == pl->polled_generation);
    testrun(NULL == pl->cb.socket);
    testrun(NULL == pl->cb.timer);
    testrun(!pl->lock_initialized);
    testrun(-1 == pl->wakeup[0]);
    testrun(-1 == pl->wakeup[1]);
    testrun(before == count_open_fds());

    for (size_t i = 0; i < filled; i++)
        close(fill[i]);

    // with the limit of before, the same memory makes a loop
    testrun(poll_loop_init(pl, config));
    testrun(pl->lock_initialized);
    testrun(-1 < pl->wakeup[0]);
    testrun(NULL == ov_event_loop_free(pl));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A timer with an absolute deadline: set as each one is, then moved */
static uint32_t poll_set_at(ov_event_loop *self, uint64_t absolute_usec,
                            void *data,
                            bool (*callback)(uint32_t id, void *data)) {

    PollLoop *loop = AS_POLL_LOOP(self);
    if (!loop)
        return OV_TIMER_INVALID;

    uint32_t id = self->timer.set(self, 3600ULL * 1000 * 1000, data, callback);
    if (OV_TIMER_INVALID == id)
        return id;

    pthread_mutex_lock(&loop->lock);

    uint32_t pos = 0;
    if (timer_index_find(loop, id, &pos) && (pos < loop->timer_count)) {

        loop->cb.timer[pos].absolute_usec = absolute_usec;
        timer_heap_sift_up(loop, pos);

        if (timer_index_find(loop, id, &pos))
            timer_heap_sift_down(loop, pos);
    }

    pthread_mutex_unlock(&loop->lock);
    return id;
}

/*----------------------------------------------------------------------------*/

/* Each timer is found where the index says, the heap is a heap */
static bool poll_timers_consistent(PollLoop *loop) {

    for (uint32_t i = 0; i < loop->timer_count; i++) {

        uint32_t pos = UINT32_MAX;

        if (!timer_index_find(loop, loop->cb.timer[i].id, &pos) || (pos != i))
            return false;

        if ((i > 0) && (loop->cb.timer[i].absolute_usec <
                        loop->cb.timer[(i - 1) / 2].absolute_usec))
            return false;
    }

    size_t used = 0;

    for (size_t j = 0; j < loop->timer_index.size; j++) {

        if (OV_TIMER_INVALID != loop->timer_index.ids[j])
            used++;
    }

    return used == loop->timer_count;
}

/*----------------------------------------------------------------------------*/

int check_timer_model(void) {

    /* The heap and the index of the timers (d7f7730f) against a model, see
     * ov_event_loop_test_timer_model: with ids from the start, and with
     * ids which wrap around within the run */

    for (size_t n = 0; n < 2; n++) {

        ov_event_loop *loop = ov_event_loop_poll(
            (ov_event_loop_config){.max.sockets = 32, .max.timers = 64});
        testrun(loop);
        PollLoop *pl = AS_POLL_LOOP(loop);
        testrun(pl);
        testrun(64 == pl->config.max.timers);

        if (1 == n)
            pl->last_timer_id = UINT32_MAX - 1000;

        testrun(ov_event_loop_test_timer_model(loop, 64, poll_set_at));

        testrun(0 == pl->timer_count);
        testrun(poll_timers_consistent(pl));

        // wrapped (0 is no id)
        if (1 == n)
            testrun(pl->last_timer_id < UINT32_MAX - 1000);

        testrun(NULL == ov_event_loop_free(loop));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool count_timer_cb(uint32_t id, void *data) {

    UNUSED(id);
    size_t *count = data;
    (*count)++;
    return true;
}

/*----------------------------------------------------------------------------*/

int check_timer_index_collisions(void) {

    /* Ids which all have the same home within the index, the last one at
     * its end (a probe which wraps around): each is found, unset in the
     * middle of a chain, and set again */

    ov_event_loop *loop = ov_event_loop_poll(
        (ov_event_loop_config){.max.sockets = 32, .max.timers = 16});
    testrun(loop);
    PollLoop *pl = AS_POLL_LOOP(loop);
    testrun(pl);

    const uint32_t max = pl->config.max.timers;
    const size_t size = pl->timer_index.size;
    testrun(size >= 2 * (size_t)max);

    // home: the last slot (wraps), then each other one
    uint32_t ids[16] = {0};
    testrun(max == 16);

    for (size_t home = size - 1, k = 0; k < max;) {

        for (uint32_t id = 1; (id < UINT32_MAX) && (k < max); id++) {

            if (timer_index_home(id, size) != home)
                continue;

            bool used = false;
            for (size_t i = 0; i < k; i++)
                used = used || (ids[i] == id);

            if (!used)
                ids[k++] = id;

            // half of them at the end, the others one slot before
            if (k == max / 2)
                break;
        }

        home--;
    }

    size_t fired = 0;

    for (size_t round = 0; round < 3; round++) {

        for (size_t k = 0; k < max; k++) {

            pl->last_timer_id = ids[k] - 1;

            testrun(ids[k] == poll_set_at(loop, 1000 + ((k * 7) % max),
                                          &fired, count_timer_cb));
            testrun(poll_timers_consistent(pl));
        }

        testrun(OV_TIMER_INVALID ==
                poll_set_at(loop, 1, &fired, count_timer_cb));

        for (size_t k = 0; k < max; k++)
            testrun(find_timer(pl, ids[k]));

        // the middle of the chains first, then the rest
        for (size_t k = 1 + round; k < max; k += 3) {

            void *userdata = NULL;
            testrun(loop->timer.unset(loop, ids[k], &userdata));
            testrun(&fired == userdata);
            testrun(NULL == find_timer(pl, ids[k]));
            testrun(poll_timers_consistent(pl));

            for (size_t i = 0; i < max; i++) {

                if ((i >= 1 + round) && (0 == (i - 1 - round) % 3) &&
                    (i <= k))
                    continue;

                testrun(find_timer(pl, ids[i]));
            }
        }

        size_t left = pl->timer_count;
        fired = 0;

        testrun(loop->run(loop, OV_RUN_ONCE));
        testrun(left == fired);
        testrun(0 == pl->timer_count);
        testrun(poll_timers_consistent(pl));
    }

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct slow_reader {

    size_t bytes;
    size_t calls;
};

static bool read_one_byte_cb(int socket, uint8_t events, void *data) {

    UNUSED(events);

    struct slow_reader *r = data;
    char byte = 0;

    r->calls++;
    if (1 == recv(socket, &byte, 1, MSG_DONTWAIT))
        r->bytes++;

    return true;
}

/*----------------------------------------------------------------------------*/

int check_hangup_keeps_unread_input(void) {

    /* A peer which sends and closes: what the callback did not read with
     * the event of the close is reported again, until all is read */

    ov_event_loop *loop = ov_event_loop_poll(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 10});
    testrun(loop);

    int sp[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sp));
    testrun(10 == send(sp[1], "0123456789", 10, 0));
    testrun(0 == close(sp[1]));

    struct slow_reader r = {0};
    testrun(loop->callback.set(loop, sp[0],
                               OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE |
                                   OV_EVENT_IO_ERR,
                               &r, read_one_byte_cb));

    testrun(loop->run(loop, 100 * 1000));
    testrun(10 == r.bytes);

    // released behind the last of it, not called again and again
    testrun(r.calls <= 11);

    testrun(loop->callback.unset(loop, sp[0], NULL));
    testrun(0 == close(sp[0]));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_event_loop_poll);
    testrun_test(check_config_below_impl_minimum);
    testrun_test(check_flags_ov_to_poll);
    testrun_test(check_poll_loop);

    testrun_test(check_interval_call);
    testrun_test(check_calculate_timeout_msec);
    testrun_test(check_wakeup_from_other_thread);
    testrun_test(check_eintr_does_not_stop_loop);
    testrun_test(check_unset_of_ready_socket);
    testrun_test(check_one_run_at_a_time);
    testrun_test(check_run_once_dispatches);
    testrun_test(check_timer_rearm_and_ids);
    testrun_test(check_init_failure_closes_wakeup_fds);
    testrun_test(check_cross_thread_registration);
    testrun_test(check_socket_slot_bounds);
    testrun_test(check_closed_fd_registered);
    testrun_test(check_hangup_releases_socket);
    testrun_test(check_hangup_keeps_unread_input);
    testrun_test(check_no_poll_loop);
    testrun_test(check_loop_without_tables);
    testrun_test(check_wakeup_socket);
    testrun_test(check_wakeup_fds_refused);
    testrun_test(check_stop_within_batch);
    testrun_test(check_timer_ids_and_limits);
    testrun_test(check_dispatch_cases);
    testrun_test(check_set_waits_for_running_callback);
    testrun_test(check_init_with_limited_files);
    testrun_test(check_timer_model);
    testrun_test(check_timer_index_collisions);

    OV_EVENT_LOOP_PERFORM_INTERFACE_TESTS(ov_event_loop_poll);
    testrun_test(test_impl_event_loop_half_close);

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
