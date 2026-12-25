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
        @file           ov_event_loop_linux_test.c
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2019-09-04

        @ingroup        ov_event_loop

        ------------------------------------------------------------------------
*/

#include <ov_test/ov_test.h>

#if defined __linux__

#include "ov_event_loop_linux.c"
#include "../../ov_net/src/ov_event_loop_test_interface.c"
#include <poll.h>

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

struct rearm {

    ov_event_loop *loop;
    size_t fired;
    size_t rearm;
    bool unset_own;
    uint32_t last_id;
    bool id_mismatch;
};

/*----------------------------------------------------------------------------*/

static bool rearm_cb(uint32_t id, void *data) {

    struct rearm *r = data;
    r->fired++;

    if (id != r->last_id)
        r->id_mismatch = true;

    if (r->unset_own)
        r->loop->timer.unset(r->loop, id, NULL);

    if (r->fired <= r->rearm)
        r->last_id = r->loop->timer.set(r->loop, 1000, r, rearm_cb);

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

static size_t g_socket_events = 0;

static bool socket_cb(int fd, uint8_t events, void *data) {

    UNUSED(events);
    UNUSED(data);
    char buf[16];
    if (0 < read(fd, buf, sizeof(buf)))
        g_socket_events++;
    return true;
}

/*----------------------------------------------------------------------------*/

int check_timer_ids(void) {

    ov_event_loop_config config = {.max.sockets = 100, .max.timers = 100};

    // re-arming from the callback, with and without unsetting the own id
    for (size_t variant = 0; variant < 2; variant++) {

        ov_event_loop *loop = ov_event_loop_linux(config);
        testrun(loop);

        struct rearm r = {.loop = loop, .rearm = 3, .unset_own = variant};
        r.last_id = loop->timer.set(loop, 1000, &r, rearm_cb);
        testrun(OV_TIMER_INVALID != r.last_id);

        testrun(run_until_fired(loop, &r.fired, 4));
        testrun(!r.id_mismatch);

        loop->run(loop, 20 * 1000);
        testrun(4 == r.fired);

        testrun(NULL == ov_event_loop_free(loop));
    }

    ov_event_loop *loop = ov_event_loop_linux(config);
    testrun(loop);

    // a stale id must not unset a newer timer reusing the cached timer fd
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

    // unset of a pending timer returns its userdata and cancels it
    uint32_t id_c = loop->timer.set(loop, 1000 * 1000, &fired_b, count_cb);
    testrun(OV_TIMER_INVALID != id_c);
    testrun(loop->timer.unset(loop, id_c, &userdata));
    testrun(&fired_b == userdata);
    loop->run(loop, 20 * 1000);
    testrun(1 == fired_b);

    // unknown and invalid ids
    testrun(loop->timer.unset(loop, 5000000, NULL));
    testrun(loop->timer.unset(loop, UINT32_MAX, NULL));
    testrun(!loop->timer.unset(loop, OV_TIMER_INVALID, NULL));

    // an id equal to a socket fd must not touch that socket
    int sp[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sp));
    testrun(loop->callback.set(loop, sp[0], OV_EVENT_IO_IN, NULL, socket_cb));
    testrun(loop->timer.unset(loop, (uint32_t)sp[0], NULL));

    g_socket_events = 0;
    testrun(1 == write(sp[1], "x", 1));
    for (size_t i = 0; (i < 50) && (0 == g_socket_events); i++) {
        loop->run(loop, 10 * 1000);
    }
    testrun(1 == g_socket_events);

    testrun(loop->callback.unset(loop, sp[0], NULL));
    close(sp[0]);
    close(sp[1]);

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

static size_t g_events_a = 0;
static size_t g_events_b = 0;

static bool collide_cb(int fd, uint8_t events, void *data) {

    UNUSED(events);
    char buf[16];
    if (0 < read(fd, buf, sizeof(buf)))
        (*(size_t *)data)++;
    return true;
}

/*----------------------------------------------------------------------------*/

static size_t slots_with_fd(Loop *loop, int fd) {

    size_t n = 0;
    for (size_t i = 0; i < loop->callbacks_size; ++i) {
        if (fd == loop->callbacks[i].fd)
            n++;
    }
    return n;
}

/*----------------------------------------------------------------------------*/

static bool run_until(ov_event_loop *loop, size_t *counter, size_t n) {

    for (size_t i = 0; (i < 50) && (*counter < n); i++) {
        loop->run(loop, 10 * 1000);
    }
    return *counter == n;
}

/*----------------------------------------------------------------------------*/

int check_fd_table_collisions(void) {

    /* Two fds with the same hash: after removing the first, the second used
     * to be unreachable (no callbacks, unset did nothing) and registering
     * it again created a duplicate entry. */

    ov_event_loop *loop = ov_event_loop_linux(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    Loop *l = (Loop *)loop;
    int m = (int)l->max_callbacks;

    int pa[2] = {-1, -1};
    int pb[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, pa));
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, pb));

    // place both read ends on colliding fd numbers
    int fa = 3 * m + 7;
    int fb = 4 * m + 7;
    testrun(fa == dup2(pa[0], fa));
    testrun(fb == dup2(pb[0], fb));
    close(pa[0]);
    close(pb[0]);

    testrun(loop->callback.set(loop, fa, OV_EVENT_IO_IN, &g_events_a,
                               collide_cb));
    testrun(loop->callback.set(loop, fb, OV_EVENT_IO_IN, &g_events_b,
                               collide_cb));
    testrun(1 == slots_with_fd(l, fa));
    testrun(1 == slots_with_fd(l, fb));

    // remove the first entry of the chain
    testrun(loop->callback.unset(loop, fa, NULL));
    testrun(0 == slots_with_fd(l, fa));

    // the second is still found when its event fires
    g_events_b = 0;
    testrun(1 == write(pb[1], "x", 1));
    testrun(run_until(loop, &g_events_b, 1));

    // registering it again does not create a duplicate
    testrun(loop->callback.set(loop, fb, OV_EVENT_IO_IN, &g_events_b,
                               collide_cb));
    testrun(1 == slots_with_fd(l, fb));

    // and unset really removes it
    testrun(loop->callback.unset(loop, fb, NULL));
    testrun(0 == slots_with_fd(l, fb));

    // slots are reused: the chain can be filled again
    testrun(loop->callback.set(loop, fa, OV_EVENT_IO_IN, &g_events_a,
                               collide_cb));
    testrun(loop->callback.set(loop, fb, OV_EVENT_IO_IN, &g_events_b,
                               collide_cb));
    g_events_a = 0;
    g_events_b = 0;
    testrun(1 == write(pa[1], "x", 1));
    testrun(1 == write(pb[1], "x", 1));
    testrun(run_until(loop, &g_events_a, 1));
    testrun(run_until(loop, &g_events_b, 1));

    testrun(loop->callback.unset(loop, fa, NULL));
    testrun(loop->callback.unset(loop, fb, NULL));

    close(fa);
    close(fb);
    close(pa[1]);
    close(pb[1]);

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#include <arpa/inet.h>
#include <dirent.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/resource.h>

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

struct loop_thread {
    ov_event_loop *loop;
    uint64_t max_usec;
    bool result;
};

static void *run_loop_thread(void *arg) {

    struct loop_thread *lt = arg;
    lt->result = lt->loop->run(lt->loop, lt->max_usec);
    return NULL;
}

/*----------------------------------------------------------------------------*/

int check_cross_thread_registration(void) {

    /* Sockets and timers set and unset from one thread while the loop runs
     * in another. The callback table, timer cache and timer data used to be
     * shared without any lock, and a callback could still run after unset
     * returned, racing with close() and free(). Run under ThreadSanitizer to
     * see the races. Here every callback checks it gets the data of its own
     * registration (an event for a fd registered again with the same number
     * used to reach the new callback), and no callback is called after its
     * unset returned. */

    const size_t rounds = 2000;

    ov_event_loop_config config = {.max.sockets = 64, .max.timers = 32};
    ov_event_loop *loop = ov_event_loop_linux(config);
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

        regs[i].magic = STRESS_MAGIC;
        regs[i].fd = sv[0];

        testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, &regs[i],
                                   stress_io_cb));
        testrun(1 == write(sv[1], "x", 1));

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

            // and for the timer of this round, which is not unset before
            // (i is even): on a slow machine none of the timers had the
            // time to fire otherwise
            while ((0 == atomic_load(&timer_calls)) &&
                   (ov_time_get_current_time_usecs() - start < 1000 * 1000))
                usleep(100);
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
    testrun(0 < atomic_load(&timer_calls));

    for (size_t i = 0; i < rounds; i++)
        testrun(regs[i].calls_at_unset == atomic_load(&regs[i].calls));

    free(regs);
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_epoll_event_data(void) {

    /* An event names the fd and its registration: an event for an earlier
     * registration of the same fd number is dropped. */

    ov_event_loop_config config = {.max.sockets = 64, .max.timers = 32};
    ov_event_loop *loop = ov_event_loop_linux(config);
    testrun(loop);
    Loop *l = cast_to_loop(loop);

    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

    struct stress_reg reg = {.magic = STRESS_MAGIC, .fd = sv[0]};
    testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, &reg, stress_io_cb));
    testrun(1 == write(sv[1], "x", 1));

    struct callback *cb = get_callback_for_fd_unsafe(l, sv[0]);
    testrun(cb);
    uint32_t generation = cb->generation;

    struct epoll_event ev = {.events = EPOLLIN};
    ev.data.u64 = ((uint64_t)generation << 32) | (uint32_t)sv[0];

    // stale registration: dropped
    struct epoll_event stale = ev;
    stale.data.u64 = ((uint64_t)(generation - 1) << 32) | (uint32_t)sv[0];
    testrun(!trigger_callback(l, &stale));
    testrun(0 == atomic_load(&reg.calls));

    // current registration: delivered
    testrun(trigger_callback(l, &ev));
    testrun(1 == atomic_load(&reg.calls));

    // registered again: the earlier event is dropped
    testrun(loop->callback.unset(loop, sv[0], NULL));
    testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, &reg, stress_io_cb));
    testrun(1 == write(sv[1], "x", 1));
    testrun(!trigger_callback(l, &ev));
    testrun(1 == atomic_load(&reg.calls));

    testrun(loop->callback.unset(loop, sv[0], NULL));
    close(sv[0]);
    close(sv[1]);

    testrun(0 == atomic_load(&g_stress_mismatch));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct replace {

    ov_event_loop *loop;
    int x;
    int y;
    atomic_uint x_calls;
    atomic_uint x_replaced_calls;
    atomic_uint y_calls;
    atomic_bool in_callback;
};

static bool replace_drain(int fd) {

    char buf[16];
    ssize_t r = read(fd, buf, sizeof(buf));
    (void)r;
    return true;
}

static bool replace_y_cb(int fd, uint8_t events, void *data) {

    (void)events;
    struct replace *r = data;
    atomic_fetch_add(&r->y_calls, 1);
    return replace_drain(fd);
}

static bool replace_x_replaced_cb(int fd, uint8_t events, void *data) {

    (void)events;
    struct replace *r = data;
    atomic_fetch_add(&r->x_replaced_calls, 1);
    return replace_drain(fd);
}

static bool replace_x_cb(int fd, uint8_t events, void *data) {

    (void)events;
    struct replace *r = data;
    atomic_fetch_add(&r->x_calls, 1);
    replace_drain(fd);

    atomic_store(&r->in_callback, true);

    // the other thread is waiting in callback.set(x) by now
    usleep(200 * 1000);

    // x is unset and y takes its slot of the table
    r->loop->callback.unset(r->loop, r->x, NULL);
    r->loop->callback.set(r->loop, r->y, OV_EVENT_IO_IN, r, replace_y_cb);

    return true;
}

/*----------------------------------------------------------------------------*/

int check_replace_while_callback_runs(void) {

    /* callback.set of a registered fd from another thread waits while the
     * callback runs. It looked up the slot of the table before waiting and
     * wrote to it afterwards: if the callback unset the fd and registered
     * another fd into that slot, the registration of the other fd was
     * overwritten. Its callback was never called again and the loop used
     * 100 % CPU for the event it could not deliver. */

    ov_event_loop_config config = {.max.sockets = 4, .max.timers = 1};
    ov_event_loop *loop = ov_event_loop_linux(config);
    testrun(loop);
    Loop *l = cast_to_loop(loop);

    int sx[2] = {-1, -1};
    int sy[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sx));
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sy));

    struct replace r = {.loop = loop, .x = sx[0]};

    // y uses the same slot of the table as x
    r.y = r.x + (int)l->max_callbacks;
    while (-1 != fcntl(r.y, F_GETFD))
        r.y += (int)l->max_callbacks;

    testrun(r.y == dup2(sy[0], r.y));

    testrun(loop->callback.set(loop, r.x, OV_EVENT_IO_IN, &r, replace_x_cb));
    testrun(1 == write(sx[1], "x", 1));

    struct loop_thread lt = {.loop = loop, .max_usec = 60 * 1000 * 1000};
    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, run_loop_thread, &lt));

    while (!atomic_load(&r.in_callback))
        usleep(1000);

    // waits for replace_x_cb
    testrun(loop->callback.set(loop, r.x, OV_EVENT_IO_IN, &r,
                               replace_x_replaced_cb));

    testrun(1 == atomic_load(&r.x_calls));

    // both registrations exist and are called
    testrun(1 == write(sy[1], "y", 1));
    testrun(1 == write(sx[1], "x", 1));

    uint64_t start = ov_time_get_current_time_usecs();
    while (((0 == atomic_load(&r.y_calls)) ||
            (0 == atomic_load(&r.x_replaced_calls))) &&
           (ov_time_get_current_time_usecs() - start < 2 * 1000 * 1000))
        usleep(1000);

    testrun(1 == atomic_load(&r.y_calls));
    testrun(1 == atomic_load(&r.x_replaced_calls));
    testrun(1 == atomic_load(&r.x_calls));

    testrun(loop->stop(loop));
    testrun(0 == pthread_join(thread, NULL));

    testrun(loop->callback.unset(loop, r.x, NULL));
    testrun(loop->callback.unset(loop, r.y, NULL));

    close(sx[0]);
    close(sx[1]);
    close(sy[0]);
    close(sy[1]);
    close(r.y);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t count_open_fds(void) {

    size_t count = 0;
    DIR *dir = opendir("/proc/self/fd");
    if (!dir)
        return 0;

    while (readdir(dir))
        count++;

    closedir(dir);
    return count;
}

/*----------------------------------------------------------------------------*/

int check_init_failure(void) {

    /* loop_init freed the loop on failure, ov_event_loop_linux freed it
     * again (double free); the timer cache and wakeup fds leaked. With all
     * fds in use, epoll_create1 fails. */

    ov_event_loop_config config = {.max.sockets = 64, .max.timers = 32};

    struct rlimit limit = {0};
    testrun(0 == getrlimit(RLIMIT_NOFILE, &limit));

    // a low soft limit for this test, restored below
    struct rlimit low = limit;
    low.rlim_cur = 256;
    testrun(0 == setrlimit(RLIMIT_NOFILE, &low));

    // fill all free fds below the soft limit
    size_t max = 256;
    int *fill = calloc(max, sizeof(int));
    testrun(fill);

    size_t filled = 0;
    while (filled < max) {
        int fd = dup(0);
        if (fd < 0)
            break;
        fill[filled++] = fd;
    }

    testrun(EMFILE == errno);

    size_t before = count_open_fds();
    testrun(NULL == ov_event_loop_linux(config));
    testrun(NULL == ov_event_loop_linux(config));

    // room for epoll, not for the wakeup pair
    close(fill[--filled]);
    testrun(NULL == ov_event_loop_linux(config));
    fill[filled++] = dup(0);

    testrun(before == count_open_fds());

    for (size_t i = 0; i < filled; i++)
        close(fill[i]);
    free(fill);

    testrun(0 == setrlimit(RLIMIT_NOFILE, &limit));

    ov_event_loop *loop = ov_event_loop_linux(config);
    testrun(loop);
    testrun(NULL == ov_event_loop_free(loop));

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

    ov_event_loop *loop = ov_event_loop_linux(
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

        while (atomic_load(&busy.calls) < 3)
            usleep(200);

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

    ov_event_loop *loop = ov_event_loop_linux(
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

    ov_event_loop *loop = ov_event_loop_linux(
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


/*----------------------------------------------------------------------------*/

static bool noop_timer_cb(uint32_t id, void *data) {

    (void)id;
    (void)data;
    return true;
}

/*----------------------------------------------------------------------------*/

int check_timer_cost_with_large_table(void) {

    /* The services size the loop to the file limit. A timer id was looked
     * up by going through all of the table: 3.9 ms for each timer set and
     * unset with a limit of 1048576, under the lock of the loop. */

    ov_event_loop *loop = ov_event_loop_linux((ov_event_loop_config){
        .max.sockets = 1048576, .max.timers = 1048576});
    testrun(loop);

    Loop *l = cast_to_loop(loop);

    // (was allocated for all of them at once)
    testrun(l->callbacks_size < 4096);

    uint32_t ids[1000] = {0};

    uint64_t start = ov_time_get_current_time_usecs();

    for (size_t round = 0; round < 10; round++) {

        for (size_t i = 0; i < 1000; i++) {
            ids[i] = loop->timer.set(loop, 10 * 1000 * 1000, ids + i,
                                     noop_timer_cb);
            testrun(OV_TIMER_INVALID != ids[i]);
        }

        // each one found by its id
        for (size_t i = 0; i < 1000; i++) {
            void *data = 0;
            testrun(loop->timer.unset(loop, ids[i], &data));
            testrun(data == ids + i);
        }
    }

    uint64_t used = ov_time_get_current_time_usecs() - start;

    // 10000 timers (it was more than 30 s)
    testrun(used < 2 * 1000 * 1000);

    testrun(0 == l->timer_index.used);

    // an id which is gone is not found
    testrun(loop->timer.unset(loop, ids[0], 0));

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_timer_index(void) {

    ov_event_loop *loop = ov_event_loop_linux(
        (ov_event_loop_config){.max.sockets = 16, .max.timers = 1000});
    testrun(loop);

    Loop *l = cast_to_loop(loop);

    /* Removed in any order: the entries of the index are moved back, each
     * one stays reachable */

    uint32_t ids[1000] = {0};

    for (size_t i = 0; i < 1000; i++) {
        ids[i] = loop->timer.set(loop, 10 * 1000 * 1000, ids + i,
                                 noop_timer_cb);
        testrun(OV_TIMER_INVALID != ids[i]);
    }

    testrun(1000 == l->timer_index.used);

    for (size_t step = 0; step < 7; step++) {

        for (size_t i = step; i < 1000; i += 7) {

            void *data = 0;
            testrun(loop->timer.unset(loop, ids[i], &data));
            testrun(data == ids + i);

            // all of the others are still there
            if (0 == (i % 101)) {

                for (size_t k = 0; k < 1000; k++) {

                    bool gone = ((k % 7) < step) ||
                                (((k % 7) == step) && (k <= i));

                    testrun(gone == (0 > timer_fd_for_id_unsafe(l, ids[k])));
                }
            }
        }
    }

    testrun(0 == l->timer_index.used);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool dummy_io_cb(int fd, uint8_t events, void *data) {

    (void)fd;
    (void)events;
    (void)data;
    return true;
}

/*----------------------------------------------------------------------------*/

int check_registration_limit(void) {

    // 2 for the wakeup pair, 4 sockets, 1 timer
    ov_event_loop *loop = ov_event_loop_linux(
        (ov_event_loop_config){.max.sockets = 4, .max.timers = 1});
    testrun(loop);

    Loop *l = cast_to_loop(loop);
    testrun(7 == l->max_callbacks);
    testrun(2 == l->registered);

    int sv[6][2];

    for (size_t i = 0; i < 6; i++)
        testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv[i]));

    for (size_t i = 0; i < 4; i++)
        testrun(loop->callback.set(loop, sv[i][0], OV_EVENT_IO_IN, 0,
                                   dummy_io_cb));

    // full, but a timer has a place of its own
    testrun(!loop->callback.set(loop, sv[4][0], OV_EVENT_IO_IN, 0,
                                dummy_io_cb));
    testrun(!loop->callback.set(loop, sv[5][0], OV_EVENT_IO_IN, 0,
                                dummy_io_cb));
    testrun(6 == l->registered);
    uint32_t timer = loop->timer.set(loop, 1000000, 0, noop_timer_cb);
    testrun(OV_TIMER_INVALID != timer);
    testrun(OV_TIMER_INVALID ==
            loop->timer.set(loop, 1000000, 0, noop_timer_cb));

    // set again: no new registration
    testrun(loop->callback.set(loop, sv[0][0], OV_EVENT_IO_IN, 0, dummy_io_cb));
    testrun(7 == l->registered);

    testrun(loop->callback.unset(loop, sv[0][0], 0));
    testrun(6 == l->registered);

    testrun(loop->callback.set(loop, sv[5][0], OV_EVENT_IO_IN, 0,
                                dummy_io_cb));

    /* Registered and removed again and again, with high fds: nothing is
     * left behind (removed entries stayed markers each lookup went
     * through) */

    testrun(loop->callback.unset(loop, sv[5][0], 0));

    for (int i = 0; i < 2000; i++) {

        int fd = dup2(sv[5][0], 600 + (i % 300));
        testrun(-1 != fd);

        testrun(loop->callback.set(loop, fd, OV_EVENT_IO_IN, 0, dummy_io_cb));
        testrun(loop->callback.unset(loop, fd, 0));
        close(fd);
    }

    testrun(6 == l->registered);

    for (size_t i = 1; i < 4; i++)
        testrun(loop->callback.unset(loop, sv[i][0], 0));

    testrun(loop->timer.unset(loop, timer, NULL));

    testrun(2 == l->registered);

    for (size_t i = 0; i < 6; i++) {
        close(sv[i][0]);
        close(sv[i][1]);
    }

    // no socket
    int p[2] = {-1, -1};
    testrun(0 == pipe(p));
    testrun(!loop->callback.set(loop, p[0], OV_EVENT_IO_IN, 0, dummy_io_cb));
    close(p[0]);
    close(p[1]);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool error_cb(int fd, uint8_t events, void *data) {

    int *error = data;

    int so_error = 0;
    socklen_t len = sizeof(so_error);

    if ((0 != (events & OV_EVENT_IO_ERR)) &&
        (0 == getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &len)))
        *error = so_error;

    return true;
}

/*----------------------------------------------------------------------------*/

int check_pending_error_kept(void) {

    /* Registering read the pending error of the socket (SO_ERROR), which
     * clears it: the error was lost for the callback, which was not even
     * called. */

    ov_event_loop *loop = ov_event_loop_linux(
        (ov_event_loop_config){.max.sockets = 16, .max.timers = 4});
    testrun(loop);

    // a port nobody uses
    int closed = socket(AF_INET, SOCK_DGRAM, 0);
    testrun(0 <= closed);

    struct sockaddr_in sa = {.sin_family = AF_INET};
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t sa_len = sizeof(sa);

    testrun(0 == bind(closed, (struct sockaddr *)&sa, sa_len));
    testrun(0 == getsockname(closed, (struct sockaddr *)&sa, &sa_len));
    close(closed);

    // ICMP port unreachable: ECONNREFUSED pending
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    testrun(0 <= fd);
    testrun(0 == connect(fd, (struct sockaddr *)&sa, sa_len));
    testrun(1 == send(fd, "x", 1, 0));
    usleep(50 * 1000);

    int error = 0;
    testrun(loop->callback.set(loop, fd, OV_EVENT_IO_IN | OV_EVENT_IO_ERR,
                               &error, error_cb));

    for (size_t i = 0; (i < 50) && (0 == error); i++)
        loop->run(loop, 10 * 1000);

    testrun(ECONNREFUSED == error);

    testrun(loop->callback.unset(loop, fd, 0));
    close(fd);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_free_closes_registered(void) {

    /* The contract of both loops (ov_event_loop.h): sockets still
     * registered are closed with the loop, sockets unset are not. */

    ov_event_loop *loop = ov_event_loop_linux(
        (ov_event_loop_config){.max.sockets = 16, .max.timers = 4});
    testrun(loop);

    int registered[2] = {-1, -1};
    int unset[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, registered));
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, unset));

    testrun(loop->callback.set(loop, registered[0], OV_EVENT_IO_IN, 0,
                               dummy_io_cb));
    testrun(loop->callback.set(loop, unset[0], OV_EVENT_IO_IN, 0,
                               dummy_io_cb));
    testrun(loop->callback.unset(loop, unset[0], 0));

    testrun(OV_TIMER_INVALID !=
            loop->timer.set(loop, 1000000, 0, noop_timer_cb));

    testrun(NULL == ov_event_loop_free(loop));

    testrun(-1 == fcntl(registered[0], F_GETFD));
    testrun(-1 != fcntl(unset[0], F_GETFD));

    close(registered[1]);
    close(unset[0]);
    close(unset[1]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_event_to_str(void) {

    char out[64] = {0};

    epoll_event_to_str(EPOLLIN | EPOLLOUT | EPOLLHUP, out, sizeof(out));
    testrun(0 == strcmp("IN|OUT|HUP", out));

    epoll_event_to_str(0, out, sizeof(out));
    testrun(0 == strcmp("", out));

    /* All flags into a buffer too small: cut, nothing written behind it
     * (the terminator was written behind the end of the buffer) */

    char buf[16];
    memset(buf, 'X', sizeof(buf));

    epoll_event_to_str(0xffffffff, buf, 8);
    testrun(strlen(buf) < 8);
    for (size_t i = 8; i < sizeof(buf); i++)
        testrun('X' == buf[i]);

    // written to a log fd, 0 included
    int p[2] = {-1, -1};
    testrun(0 == pipe(p));

    struct epoll_event event = {.events = EPOLLIN | EPOLLERR, .data.u64 = 7};
    log_epoll_event(p[1], &event);

    char line[128] = {0};
    testrun(0 < read(p[0], line, sizeof(line) - 1));
    testrun(0 == strcmp("    ep-evt: (7) events: IN|ERR\n", line));

    close(p[0]);
    close(p[1]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct batch {

    ov_event_loop *loop;
    int fds[2];
    atomic_uint calls[2];
    bool stop;
};

static bool batch_cb(int fd, uint8_t events, void *data) {

    (void)events;
    struct batch *b = data;

    size_t me = (fd == b->fds[0]) ? 0 : 1;
    atomic_fetch_add(&b->calls[me], 1);

    char buf[8];
    ssize_t r = read(fd, buf, sizeof(buf));
    (void)r;

    if (b->stop) {
        b->loop->stop(b->loop);
    } else {
        // the other one, whose event MAY be within the same batch
        b->loop->callback.unset(b->loop, b->fds[1 - me], 0);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

int check_batch(void) {

    ov_event_loop *loop = ov_event_loop_linux(
        (ov_event_loop_config){.max.sockets = 16, .max.timers = 4});
    testrun(loop);

    int a[2] = {-1, -1};
    int b[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, a));
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, b));

    struct batch batch = {.loop = loop, .fds = {a[0], b[0]}};

    /* Both ready, each callback unsets the other: the event of the one
     * unset is within the batch, and dropped */

    testrun(loop->callback.set(loop, a[0], OV_EVENT_IO_IN, &batch, batch_cb));
    testrun(loop->callback.set(loop, b[0], OV_EVENT_IO_IN, &batch, batch_cb));
    testrun(1 == write(a[1], "a", 1));
    testrun(1 == write(b[1], "b", 1));

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 == atomic_load(&batch.calls[0]) + atomic_load(&batch.calls[1]));

    loop->callback.unset(loop, a[0], 0);
    loop->callback.unset(loop, b[0], 0);

    /* Stopped by the first callback: the second waits for the next run */

    batch.stop = true;
    atomic_store(&batch.calls[0], 0);
    atomic_store(&batch.calls[1], 0);

    testrun(loop->callback.set(loop, a[0], OV_EVENT_IO_IN, &batch, batch_cb));
    testrun(loop->callback.set(loop, b[0], OV_EVENT_IO_IN, &batch, batch_cb));
    testrun(1 == write(a[1], "a", 1));
    testrun(1 == write(b[1], "b", 1));

    testrun(loop->run(loop, 1000 * 1000));
    testrun(1 == atomic_load(&batch.calls[0]) + atomic_load(&batch.calls[1]));

    testrun(loop->run(loop, 1000 * 1000));
    testrun(1 == atomic_load(&batch.calls[0]));
    testrun(1 == atomic_load(&batch.calls[1]));

    /* Stopped by the first callback in OV_RUN_ONCE: the second waits for the
     * next run */

    atomic_store(&batch.calls[0], 0);
    atomic_store(&batch.calls[1], 0);

    testrun(1 == write(a[1], "a", 1));
    testrun(1 == write(b[1], "b", 1));

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(!loop->is_running(loop));
    testrun(1 == atomic_load(&batch.calls[0]) + atomic_load(&batch.calls[1]));

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(!loop->is_running(loop));
    testrun(1 == atomic_load(&batch.calls[0]));
    testrun(1 == atomic_load(&batch.calls[1]));

    loop->callback.unset(loop, a[0], 0);
    loop->callback.unset(loop, b[0], 0);

    close(a[0]);
    close(a[1]);
    close(b[0]);
    close(b[1]);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct closing {
    ov_event_loop *loop;
    atomic_bool closed;
    atomic_bool go_on;
    atomic_bool gave_up;
};

static bool closing_cb(int fd, uint8_t events, void *data) {

    UNUSED(events);
    struct closing *c = data;

    c->loop->callback.unset(c->loop, fd, NULL);
    close(fd);
    atomic_store(&c->closed, true);

    for (size_t i = 0; (i < 5000) && !atomic_load(&c->go_on); i++)
        usleep(1000);

    atomic_store(&c->gave_up, !atomic_load(&c->go_on));
    return true;
}

/*----------------------------------------------------------------------------*/

int check_timer_set_while_callback_runs(void) {

    /* A callback closes its socket and goes on. The timer set by another
     * thread has the same fd number: it waited for the callback, for good if
     * the callback waits for that thread */

    ov_event_loop *loop = ov_event_loop_linux(
        (ov_event_loop_config){.max.sockets = 64, .max.timers = 16});
    testrun(loop);

    Loop *l = cast_to_loop(loop);
    testrun(l);

    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

    struct closing c = {.loop = loop};
    testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, &c, closing_cb));
    testrun(1 == write(sv[1], "x", 1));

    struct loop_thread lt = {.loop = loop, .max_usec = 60 * 1000 * 1000};
    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, run_loop_thread, &lt));

    while (!atomic_load(&c.closed))
        usleep(1000);

    size_t fired = 0;
    uint32_t id = loop->timer.set(loop, 30 * 1000 * 1000, &fired, count_cb);

    pthread_mutex_lock(&l->lock);
    int fd = timer_fd_for_id_unsafe(l, id);
    pthread_mutex_unlock(&l->lock);

    atomic_store(&c.go_on, true);

    testrun(OV_TIMER_INVALID != id);
    testrun(sv[0] == fd);

    testrun(loop->timer.unset(loop, id, NULL));
    testrun(loop->stop(loop));
    testrun(0 == pthread_join(thread, NULL));
    testrun(!atomic_load(&c.gave_up));

    close(sv[1]);
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_unset_of_timer_fd(void) {

    /* The fd of a socket which was closed MAY be the one of a timer now:
     * callback.unset of it removed the timer, returned its internal data
     * as userdata, and leaked the fd and the entry of the index. */

    ov_event_loop *loop = ov_event_loop_linux(
        (ov_event_loop_config){.max.sockets = 16, .max.timers = 16});
    testrun(loop);

    Loop *l = cast_to_loop(loop);
    testrun(l);

    size_t fired = 0;

    uint32_t id = loop->timer.set(loop, 20 * 1000, &fired, count_cb);
    testrun(OV_TIMER_INVALID != id);

    pthread_mutex_lock(&l->lock);
    int fd = timer_fd_for_id_unsafe(l, id);
    pthread_mutex_unlock(&l->lock);
    testrun(0 <= fd);

    void *userdata = &fired;
    testrun(loop->callback.unset(loop, fd, &userdata));
    testrun(NULL == userdata);

    // the timer is there still, and fires with its data
    pthread_mutex_lock(&l->lock);
    testrun(fd == timer_fd_for_id_unsafe(l, id));
    pthread_mutex_unlock(&l->lock);
    testrun(1 == l->timer_index.used);

    testrun(run_until_fired(loop, &fired, 1));
    testrun(0 == l->timer_index.used);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_timers_limit(void) {

    /* max.timers on its own: the timers took the room of the sockets */

    ov_event_loop *loop = ov_event_loop_linux(
        (ov_event_loop_config){.max.sockets = 16, .max.timers = 4});
    testrun(loop);

    Loop *l = cast_to_loop(loop);
    testrun(l);

    size_t fired = 0;
    uint32_t ids[4] = {0};

    // max - 1, max
    for (size_t i = 0; i < 4; i++) {
        ids[i] = loop->timer.set(loop, 10 * 1000 * 1000, &fired, count_cb);
        testrun(OV_TIMER_INVALID != ids[i]);
    }

    // max + 1
    testrun(OV_TIMER_INVALID ==
            loop->timer.set(loop, 10 * 1000 * 1000, &fired, count_cb));
    testrun(4 == l->timer_index.used);

    testrun(loop->timer.unset(loop, ids[2], NULL));
    ids[2] = loop->timer.set(loop, 10 * 1000 * 1000, &fired, count_cb);
    testrun(OV_TIMER_INVALID != ids[2]);

    testrun(OV_TIMER_INVALID ==
            loop->timer.set(loop, 10 * 1000 * 1000, &fired, count_cb));

    // sockets are still registered
    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));
    testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, 0, dummy_io_cb));
    testrun(loop->callback.unset(loop, sv[0], 0));
    close(sv[0]);
    close(sv[1]);

    for (size_t i = 0; i < 4; i++)
        testrun(loop->timer.unset(loop, ids[i], NULL));

    testrun(0 == fired);
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_timer_cache_limit(void) {

    /* A burst of timers leaves at most OV_EVENT_LOOP_LINUX_TIMER_CACHE_MAX
     * idle timerfds open behind it, not max.timers (up to 1024) */

    const size_t burst = 200;

    ov_event_loop *loop = ov_event_loop_linux(
        (ov_event_loop_config){.max.sockets = 16, .max.timers = 1000});
    testrun(loop);

    Loop *l = cast_to_loop(loop);
    testrun(l);
    testrun(OV_EVENT_LOOP_LINUX_TIMER_CACHE_MAX == l->timers_available.size);

    size_t fired = 0;
    uint32_t ids[200] = {0};

    for (size_t round = 0; round < 2; round++) {

        for (size_t i = 0; i < burst; i++) {
            ids[i] = loop->timer.set(loop, 10 * 1000 * 1000, &fired, count_cb);
            testrun(OV_TIMER_INVALID != ids[i]);
        }

        // the cache was used up first
        testrun(0 == l->timers_available.current);

        for (size_t i = 0; i < burst; i++)
            testrun(loop->timer.unset(loop, ids[i], NULL));

        testrun(OV_EVENT_LOOP_LINUX_TIMER_CACHE_MAX ==
                l->timers_available.current);
    }

    // a loop with fewer timers caches fewer
    testrun(NULL == ov_event_loop_free(loop));
    loop = ov_event_loop_linux(
        (ov_event_loop_config){.max.sockets = 16, .max.timers = 8});
    testrun(loop);
    l = cast_to_loop(loop);
    testrun(8 == l->timers_available.size);

    testrun(0 == fired);
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A timer with an absolute deadline (OV_CLOCK_ID): set as each one is,
 * then moved */
static uint32_t epoll_set_at(ov_event_loop *self, uint64_t absolute_usec,
                             void *data,
                             bool (*callback)(uint32_t id, void *data)) {

    Loop *loop = cast_to_loop(self);
    if (!loop)
        return OV_TIMER_INVALID;

    uint32_t id = self->timer.set(self, 3600ULL * 1000 * 1000, data, callback);
    if (OV_TIMER_INVALID == id)
        return id;

    pthread_mutex_lock(&loop->lock);

    int fd = timer_fd_for_id_unsafe(loop, id);
    struct callback *cb = get_callback_for_fd_unsafe(loop, fd);
    struct timer_data *tdata = cb ? cast_to_timer_data(cb->data) : NULL;

    if (tdata) {

        // (far in the future is the end of time_t of the kernel, ktime)
        uint64_t sec = absolute_usec / (1000 * 1000);
        if (sec > (uint64_t)INT32_MAX)
            sec = (uint64_t)INT32_MAX;

        struct itimerspec spec = {0};
        spec.it_value.tv_sec = (time_t)sec;
        spec.it_value.tv_nsec = (long)((absolute_usec % (1000 * 1000)) * 1000);
        spec.it_interval.tv_nsec = TIMER_NAGGING_INTERVAL_USEC * 1000;

        // (moved within the heap of the deadlines)
        timer_heap_remove_unsafe(loop, tdata);
        tdata->deadline_usec = absolute_usec;
        if (!timer_heap_insert_unsafe(loop, tdata))
            id = OV_TIMER_INVALID;

        if ((OV_TIMER_INVALID != id) &&
            (0 != timerfd_settime(fd, TFD_TIMER_ABSTIME, &spec, 0)))
            id = OV_TIMER_INVALID;

        /* A deadline of the past is due at once for the model, but the
         * kernel marks the timer expired a moment after the set (by the
         * interrupt of the hrtimer): a run at once MAY not see it yet. */
        struct pollfd pfd = {.fd = fd, .events = POLLIN};

        // (one which does not get due is found by the model)
        if ((OV_TIMER_INVALID != id) &&
            (absolute_usec <= ov_time_get_current_time_usecs()))
            poll(&pfd, 1, 1000);
    }

    pthread_mutex_unlock(&loop->lock);
    return id;
}

/*----------------------------------------------------------------------------*/

int check_timer_model(void) {

    /* The timers against a model, see ov_event_loop_test_timer_model: with
     * ids from the start, and with ids which wrap around within the run */

    for (size_t n = 0; n < 2; n++) {

        ov_event_loop *loop = ov_event_loop_linux(
            (ov_event_loop_config){.max.sockets = 32, .max.timers = 64});
        testrun(loop);
        Loop *l = cast_to_loop(loop);
        testrun(l);

        if (1 == n)
            l->last_timer_id = UINT32_MAX - 1000;

        testrun(ov_event_loop_test_timer_model(loop, 64, epoll_set_at));
        testrun(0 == l->timer_index.used);

        // wrapped (0 is no id)
        if (1 == n)
            testrun(l->last_timer_id < UINT32_MAX - 1000);

        testrun(NULL == ov_event_loop_free(loop));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct full_batch {
    ov_event_loop *loop;
    size_t socket_calls;
    uint32_t fired[2];
    size_t timers_fired;
};

static bool full_batch_socket_cb(int fd, uint8_t events, void *data) {

    (void)events;
    struct full_batch *fb = data;

    // the first one stops the loop and leaves its input: it stays ready
    if (0 == fb->socket_calls++) {
        fb->loop->stop(fb->loop);
        return true;
    }

    char buf[8];
    ssize_t r = read(fd, buf, sizeof(buf));
    (void)r;
    return true;
}

static bool full_batch_timer_cb(uint32_t id, void *data) {

    struct full_batch *fb = data;

    if (fb->timers_fired < 2)
        fb->fired[fb->timers_fired] = id;

    if (2 == ++fb->timers_fired)
        fb->loop->stop(fb->loop);

    return true;
}

static bool wait_timer_due(ov_event_loop *self, uint32_t id) {

    Loop *loop = cast_to_loop(self);
    if (!loop)
        return false;

    pthread_mutex_lock(&loop->lock);
    int fd = timer_fd_for_id_unsafe(loop, id);
    pthread_mutex_unlock(&loop->lock);

    struct pollfd pfd = {.fd = fd, .events = POLLIN};
    return (0 <= fd) && (1 == poll(&pfd, 1, 1000));
}

/*----------------------------------------------------------------------------*/

int check_timer_order_across_batches(void) {

    /* Timers fire in the order of their deadlines (as with poll and
     * kqueue) also if they are due with more events than one epoll_wait
     * takes: a timer which was left behind in the ready list of epoll
     * (here: the loop was stopped before it) came behind a later one,
     * which fired first with a batch the earlier one did not fit in. */

    const size_t sockets = MAX_NO_READY_EVENTS - 1;

    ov_event_loop *loop = ov_event_loop_linux(
        (ov_event_loop_config){.max.sockets = 4 * MAX_NO_READY_EVENTS,
                               .max.timers = 4});
    testrun(loop);

    struct full_batch fb = {.loop = loop};

    int sp[MAX_NO_READY_EVENTS - 1][2];

    for (size_t i = 0; i < sockets; i++) {

        testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sp[i]));
        testrun(loop->callback.set(loop, sp[i][0], OV_EVENT_IO_IN, &fb,
                                   full_batch_socket_cb));
        testrun(1 == write(sp[i][1], "x", 1));
    }

    // the earlier one, then the later one: ready behind the sockets
    uint32_t early = loop->timer.set(loop, 1000, &fb, full_batch_timer_cb);
    testrun(OV_TIMER_INVALID != early);
    testrun(wait_timer_due(loop, early));

    uint32_t late = loop->timer.set(loop, 1000, &fb, full_batch_timer_cb);
    testrun(OV_TIMER_INVALID != late);
    testrun(wait_timer_due(loop, late));

    /* More events are ready than one batch takes: one of them is left
     * behind, the earlier timer MAY be the one. The first socket stops a
     * run, the rest of its batch is left for the next one. In which order
     * epoll returns them (its ready list) is its own: whatever the batches
     * are, the earlier timer fires first. */
    for (size_t i = 0; (i < 100) && (fb.timers_fired < 2); i++)
        testrun(loop->run(loop, 1000 * 1000));

    testrun(2 == fb.timers_fired);
    testrun(early == fb.fired[0]);
    testrun(late == fb.fired[1]);

    for (size_t i = 0; i < sockets; i++) {
        loop->callback.unset(loop, sp[i][0], 0);
        close(sp[i][0]);
        close(sp[i][1]);
    }

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct many_timers {
    uint64_t last_at;
    size_t fired;
    bool out_of_order;
};

/*----------------------------------------------------------------------------*/

struct many_entry {
    struct many_timers *mt;
    uint64_t at;
};

static bool many_entry_cb(uint32_t id, void *data) {

    (void)id;

    struct many_entry *e = data;

    if (e->at < e->mt->last_at)
        e->mt->out_of_order = true;

    e->mt->last_at = e->at;
    e->mt->fired++;
    return true;
}

/*----------------------------------------------------------------------------*/

int check_timer_batches_many(void) {

    /* More timers are due than one batch of epoll takes, in an order of
     * epoll (the order they became due) which is not the one of their
     * deadlines: each fires once, in the order of the deadlines, and each
     * batch fires as many of them as it has events of timers. The timers
     * of a batch later than one left behind were held back: they were
     * fired one round of epoll_wait after the other (as a selection sort
     * of them). */

    const size_t n = 5 * MAX_NO_READY_EVENTS;

    ov_event_loop *loop = ov_event_loop_linux(
        (ov_event_loop_config){.max.sockets = 32, .max.timers = 2 * n});
    testrun(loop);

    struct many_timers mt = {0};
    struct many_entry *entries = calloc(n, sizeof(struct many_entry));
    testrun(entries);

    // the deadlines (all of the past), in an order of their own
    uint32_t x = 0x2545F491;

    for (size_t i = 0; i < n; i++) {

        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;

        entries[i].mt = &mt;
        entries[i].at = 1 + x % 100000;

        testrun(OV_TIMER_INVALID !=
                epoll_set_at(loop, entries[i].at, &entries[i], many_entry_cb));
    }

    size_t runs = 0;

    for (; (runs < 10 * n) && (mt.fired < n); runs++)
        testrun(loop->run(loop, OV_RUN_ONCE));

    testrun(n == mt.fired);
    testrun(!mt.out_of_order);

    // (one more for a timer which was not seen as expired yet)
    testrun(runs <= n / MAX_NO_READY_EVENTS + 2);

    // none more
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(n == mt.fired);

    testrun(NULL == ov_event_loop_free(loop));
    free(entries);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The comparisons of the first batch of due timers, with armed timers
 * which are not due beside them */
static bool batch_work(size_t armed, uint64_t *work) {

    const size_t due = MAX_NO_READY_EVENTS + 8;

    ov_event_loop *loop = ov_event_loop_linux(
        (ov_event_loop_config){.max.sockets = 32,
                               .max.timers = (uint32_t)(armed + due + 8)});
    if (!loop)
        return false;

    Loop *l = cast_to_loop(loop);
    struct many_timers mt = {0};
    struct many_entry *entries = calloc(due, sizeof(struct many_entry));
    bool ok = (NULL != l) && (NULL != entries);

    for (size_t i = 0; ok && (i < armed); i++)
        ok = (OV_TIMER_INVALID !=
              loop->timer.set(loop, 3600ULL * 1000 * 1000, NULL,
                              noop_timer_cb));

    uint32_t x = 0x2545F491;

    for (size_t i = 0; ok && (i < due); i++) {

        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;

        entries[i].mt = &mt;
        entries[i].at = 1 + x % 100000;
        ok = (OV_TIMER_INVALID !=
              epoll_set_at(loop, entries[i].at, &entries[i], many_entry_cb));
    }

    if (ok) {

        l->order_work = 0;
        ok = loop->run(loop, OV_RUN_ONCE);
        *work = l->order_work;

        // a full batch, all of it in order
        ok = ok && (MAX_NO_READY_EVENTS == mt.fired) && !mt.out_of_order;
    }

    loop = ov_event_loop_free(loop);
    free(entries);

    return ok && (NULL == loop);
}

/*----------------------------------------------------------------------------*/

int check_timer_batch_cost(void) {

    /* The order of a batch which is full: each one went through all of
     * the timer index, and for each pending timer through the timers of
     * the batch, with the lock of the loop held. Its cost does not grow
     * with the timers which are armed (but not due). */

    // (as many as the file limit allows, besides the ones of the test)
    size_t armed = 800;

    struct rlimit rl = {0};
    if ((0 == getrlimit(RLIMIT_NOFILE, &rl)) && (rl.rlim_cur != RLIM_INFINITY)) {

        if (rl.rlim_cur < 300)
            return testrun_log_success();

        if (armed > rl.rlim_cur - 200)
            armed = rl.rlim_cur - 200;
    }

    uint64_t without = 0;
    uint64_t with = 0;

    testrun(batch_work(0, &without));
    testrun(batch_work(armed, &with));

    /* The 64 earliest of the heap: at most 2 * 8 comparisons for each of
     * them in the heap of the places to look at, and the order of the
     * batch (sorted already) */
    const uint64_t bound = MAX_NO_READY_EVENTS * 16 + 4 * MAX_NO_READY_EVENTS;

    testrun(without <= bound);
    testrun(with <= bound);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_rel_timeout_underflow(void) {

    /* Clock step backwards (now < start) must not underflow to UINT64_MAX
     * and return 0 immediately. */
    uint64_t future = ov_time_get_current_time_usecs() + 10ULL * 1000 * 1000;

    testrun(0 == get_rel_timeout_msecs(future, OV_RUN_ONCE));
    testrun(50 == get_rel_timeout_msecs(future, 50 * 1000));
    testrun(1 == get_rel_timeout_msecs(future, 1));
    testrun(INT_MAX == get_rel_timeout_msecs(future, OV_RUN_MAX));
    testrun(0 == get_rel_timeout_msecs(0, 1));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(check_timer_ids);
    testrun_test(check_fd_table_collisions);
    testrun_test(check_cross_thread_registration);
    testrun_test(check_epoll_event_data);
    testrun_test(check_replace_while_callback_runs);
    testrun_test(check_unset_of_ready_socket);
    testrun_test(check_one_run_at_a_time);
    testrun_test(check_run_once_dispatches);
    testrun_test(check_init_failure);
    testrun_test(check_timer_cost_with_large_table);
    testrun_test(check_timer_index);
    testrun_test(check_registration_limit);
    testrun_test(check_pending_error_kept);
    testrun_test(check_free_closes_registered);
    testrun_test(check_event_to_str);
    testrun_test(check_batch);
    testrun_test(check_timer_set_while_callback_runs);
    testrun_test(check_unset_of_timer_fd);
    testrun_test(check_timers_limit);
    testrun_test(check_timer_cache_limit);
    testrun_test(check_timer_model);
    testrun_test(check_timer_order_across_batches);
    testrun_test(check_timer_batches_many);
    testrun_test(check_timer_batch_cost);
    testrun_test(check_rel_timeout_underflow);

    OV_EVENT_LOOP_PERFORM_INTERFACE_TESTS(ov_event_loop_linux);
    testrun_test(test_impl_event_loop_half_close);

    return testrun_counter;
}

testrun_run(all_tests);

#else

OV_TEST_RUN("OV_EVENT_LOOP_LINUX", NULL);

#endif /* linux */
