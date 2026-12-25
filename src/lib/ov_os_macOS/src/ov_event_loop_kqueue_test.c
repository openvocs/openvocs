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
        @file           ov_event_loop_kqueue_test.c
        @author         Markus Toepfer

        @date           2026-12-10

        @ingroup        ov_event_loop

        @brief          Unit and interface tests for ov_event_loop_kqueue.

        ------------------------------------------------------------------------
*/
#include <ov_test/ov_test.h>

#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) ||      \
    defined(__NetBSD__)

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/resource.h>
#include <time.h>

/* Optional one-shot failure injector for kqueue_add_filter() rollback tests */
static int g_fail_add_fd = -1;
static int16_t g_fail_add_filter = 0;

static bool test_fail_kqueue_add(int fd, int16_t filter) {

    if ((g_fail_add_fd == fd) && (g_fail_add_filter == filter)) {
        g_fail_add_fd = -1;
        g_fail_add_filter = 0;
        return true;
    }
    return false;
}

#define OV_KQUEUE_TEST_FAIL_ADD(fd, filter) test_fail_kqueue_add((fd), (filter))

#include "ov_event_loop_kqueue.c"
#include "../../ov_net/src/ov_event_loop_test_interface.c"

/*----------------------------------------------------------------------------*/

struct kq_loop_thread {
    ov_event_loop *loop;
    uint64_t max_usec;
    bool result;
    uint64_t elapsed_usec;
};

static void *run_kq_thread(void *arg) {

    struct kq_loop_thread *lt = arg;
    uint64_t start = ov_time_get_current_time_usecs();
    lt->result = lt->loop->run(lt->loop, lt->max_usec);
    lt->elapsed_usec = ov_time_get_current_time_usecs() - start;
    return NULL;
}

/*----------------------------------------------------------------------------*/

static int test_ov_event_loop_kqueue_init(void) {

    ov_event_loop_config config = {.max.sockets = 1, .max.timers = 1};
    ov_event_loop *loop = ov_event_loop_kqueue(config);
    testrun(NULL != loop);

    KqueueLoop *kq_loop = AS_KQUEUE_LOOP(loop);
    testrun(NULL != kq_loop);
    testrun(1 == kq_loop->config.max.sockets);
    testrun(1 == kq_loop->config.max.timers);

    int kq_fd = atomic_load(&kq_loop->kq);
    testrun(kq_fd >= 0);
    int flags = fcntl(kq_fd, F_GETFD);
    testrun(-1 != flags);
    testrun(0 != (flags & FD_CLOEXEC));

    testrun(loop->free == impl_kqueue_event_loop_free);
    testrun(loop->is_running == impl_kqueue_event_loop_is_running);
    testrun(loop->stop == impl_kqueue_event_loop_stop);
    testrun(loop->run == impl_kqueue_event_loop_run);
    testrun(loop->callback.set == impl_kqueue_event_loop_callback_set);
    testrun(loop->callback.unset == impl_kqueue_event_loop_callback_unset);
    testrun(loop->timer.set == impl_kqueue_event_loop_timer_set);
    testrun(loop->timer.unset == impl_kqueue_event_loop_timer_unset);

    testrun(NULL == loop->free(NULL));
    loop->magic_byte = 0;
    testrun(loop == loop->free(loop));
    loop->magic_byte = OV_EVENT_LOOP_MAGIC_BYTE;
    testrun(NULL == ov_event_loop_free(loop));

    /* Zero config falls back to minimum */
    loop = ov_event_loop_kqueue((ov_event_loop_config){0});
    testrun(NULL != loop);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_kqueue_timeout_calculation(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 16,
                                                    .max.timers = 16});
    testrun(NULL != loop);
    KqueueLoop *kq = AS_KQUEUE_LOOP(loop);

    struct timespec ts = {.tv_sec = 99, .tv_nsec = 99};
    uint64_t now = ov_time_get_current_time_usecs();

    /* OV_RUN_ONCE -> {0, 0} */
    testrun(calculate_timeout_unsafe(kq, now, OV_RUN_ONCE, now, &ts));
    testrun((0 == ts.tv_sec) && (0 == ts.tv_nsec));

    /* OV_RUN_MAX with no timers -> unbounded (false) */
    testrun(!calculate_timeout_unsafe(kq, now, OV_RUN_MAX, now, &ts));

    /* Sub-millisecond deadline preserves microsecond precision */
    testrun(calculate_timeout_unsafe(kq, now, 250, now, &ts));
    testrun((0 == ts.tv_sec) && (250000 == ts.tv_nsec));

    /* Already expired -> {0, 0} */
    testrun(calculate_timeout_unsafe(kq, now, 500, now + 500, &ts));
    testrun((0 == ts.tv_sec) && (0 == ts.tv_nsec));

    /* Huge finite deadline is clamped safely to <= 24h (avoids macOS EINVAL) */
    testrun(calculate_timeout_unsafe(kq, now, UINT64_MAX - 1, now, &ts));
    testrun((86400 == ts.tv_sec) && (0 == ts.tv_nsec));

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct order_ctx {
    size_t order[32];
    size_t count;
};

struct order_item {
    struct order_ctx *ctx;
    size_t rank;
};

static bool order_timer_cb(uint32_t id, void *data) {

    (void)id;
    struct order_item *item = data;
    if (item->ctx->count < 32)
        item->ctx->order[item->ctx->count++] = item->rank;
    return true;
}

struct rearm_ctx {
    ov_event_loop *loop;
    size_t fired;
    size_t rearm;
    bool unset_own;
    uint32_t last_id;
    bool id_mismatch;
};

static bool rearm_timer_cb(uint32_t id, void *data) {

    struct rearm_ctx *r = data;
    r->fired++;
    if (id != r->last_id)
        r->id_mismatch = true;
    if (r->unset_own)
        r->loop->timer.unset(r->loop, id, NULL);
    if (r->fired <= r->rearm)
        r->last_id = r->loop->timer.set(r->loop, 1000, r, rearm_timer_cb);
    return true;
}

static bool inc_timer_cb(uint32_t id, void *data) {

    (void)id;
    (*(size_t *)data)++;
    return true;
}

static int test_kqueue_timer_heap_and_ids(void) {

    /* 1. Out-of-order timers fire in ascending deadline order */
    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 16,
                                                    .max.timers = 32});
    testrun(NULL != loop);

    struct order_ctx ctx = {0};
    struct order_item items[10] = {0};
    const size_t perm[10] = {7, 2, 9, 0, 5, 3, 8, 1, 6, 4};

    for (size_t i = 0; i < 10; i++) {
        size_t rank = perm[i];
        items[rank].ctx = &ctx;
        items[rank].rank = rank;
        uint32_t id = loop->timer.set(loop, (rank + 1) * 5000ULL, &items[rank],
                                      order_timer_cb);
        testrun(OV_TIMER_INVALID != id);
    }

    for (size_t i = 0; (i < 100) && (ctx.count < 10); i++)
        testrun(loop->run(loop, 10 * 1000));

    testrun(10 == ctx.count);
    for (size_t i = 0; i < 10; i++)
        testrun(i == ctx.order[i]);

    /* 2. Re-arming from inside callback (with & without unsetting own ID) */
    for (size_t variant = 0; variant < 2; variant++) {
        struct rearm_ctx r = {
            .loop = loop, .rearm = 3, .unset_own = (1 == variant)};
        r.last_id = loop->timer.set(loop, 1000, &r, rearm_timer_cb);
        testrun(OV_TIMER_INVALID != r.last_id);

        for (size_t i = 0; (i < 100) && (r.fired < 4); i++)
            testrun(loop->run(loop, 10 * 1000));

        testrun(4 == r.fired);
        testrun(!r.id_mismatch);
    }

    /* 3. Stale ID cannot cancel newer timer; unset returns userdata */
    size_t fired_a = 0, fired_b = 0;
    uint32_t id_a = loop->timer.set(loop, 1000, &fired_a, inc_timer_cb);
    testrun(OV_TIMER_INVALID != id_a);
    for (size_t i = 0; (i < 100) && (0 == fired_a); i++)
        testrun(loop->run(loop, 10 * 1000));
    testrun(1 == fired_a);

    uint32_t id_b = loop->timer.set(loop, 1000, &fired_b, inc_timer_cb);
    testrun(OV_TIMER_INVALID != id_b);
    testrun(id_a != id_b);

    void *ud = (void *)1;
    testrun(loop->timer.unset(loop, id_a, &ud));
    testrun(NULL == ud);

    for (size_t i = 0; (i < 100) && (0 == fired_b); i++)
        testrun(loop->run(loop, 10 * 1000));
    testrun(1 == fired_b);

    uint32_t id_c = loop->timer.set(loop, 10 * 1000 * 1000, &fired_b,
                                    inc_timer_cb);
    testrun(OV_TIMER_INVALID != id_c);
    testrun(loop->timer.unset(loop, id_c, &ud));
    testrun(&fired_b == ud);

    testrun(!loop->timer.unset(loop, OV_TIMER_INVALID, NULL));
    testrun(loop->timer.unset(loop, 9999999, NULL));

    /* 4. Max timer limit enforced */
    ov_event_loop *small =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 4,
                                                    .max.timers = 2});
    testrun(NULL != small);
    uint32_t t1 = small->timer.set(small, 1000000, NULL, inc_timer_cb);
    uint32_t t2 = small->timer.set(small, 1000000, NULL, inc_timer_cb);
    uint32_t t3 = small->timer.set(small, 1000000, NULL, inc_timer_cb);
    testrun(OV_TIMER_INVALID != t1);
    testrun(OV_TIMER_INVALID != t2);
    testrun(OV_TIMER_INVALID == t3);
    testrun(small->timer.unset(small, t1, NULL));
    t3 = small->timer.set(small, 1000000, NULL, inc_timer_cb);
    testrun(OV_TIMER_INVALID != t3);
    testrun(NULL == ov_event_loop_free(small));

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool atomic_timer_cb(uint32_t id, void *data) {

    (void)id;
    atomic_fetch_add((atomic_int *)data, 1);
    return true;
}

static bool atomic_read_cb(int fd, uint8_t events, void *data) {

    (void)events;
    char buf[16];
    ssize_t r = read(fd, buf, sizeof(buf));
    if (r > 0)
        atomic_fetch_add((atomic_int *)data, 1);
    return true;
}

static int test_kqueue_wakeup_from_other_thread(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 16,
                                                    .max.timers = 16});
    testrun(NULL != loop);

    struct kq_loop_thread lt = {.loop = loop, .max_usec = OV_RUN_MAX};
    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, run_kq_thread, &lt));

    while (!loop->is_running(loop))
        usleep(500);
    usleep(20 * 1000);

    /* Adding a short timer from another thread must wake blocked kevent() */
    atomic_int timer_hits = 0;
    uint64_t t0 = ov_time_get_current_time_usecs();
    uint32_t tid = loop->timer.set(loop, 5000, &timer_hits, atomic_timer_cb);
    testrun(OV_TIMER_INVALID != tid);

    while ((0 == atomic_load(&timer_hits)) &&
           ((ov_time_get_current_time_usecs() - t0) < 1000 * 1000))
        usleep(1000);

    testrun(1 == atomic_load(&timer_hits));
    testrun((ov_time_get_current_time_usecs() - t0) < 300 * 1000);

    /* Adding a socket from another thread must wake blocked kevent() */
    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));
    atomic_int io_hits = 0;
    testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, &io_hits,
                               atomic_read_cb));
    testrun(1 == write(sv[1], "k", 1));

    t0 = ov_time_get_current_time_usecs();
    while ((0 == atomic_load(&io_hits)) &&
           ((ov_time_get_current_time_usecs() - t0) < 1000 * 1000))
        usleep(1000);
    testrun(1 == atomic_load(&io_hits));

    testrun(loop->callback.unset(loop, sv[0], NULL));
    close(sv[0]);
    close(sv[1]);

    /* stop() wakes immediately */
    t0 = ov_time_get_current_time_usecs();
    testrun(loop->stop(loop));
    testrun(0 == pthread_join(thread, NULL));
    testrun(lt.result);
    testrun((ov_time_get_current_time_usecs() - t0) < 300 * 1000);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct busy_kq {
    atomic_uint calls;
    atomic_bool nested_called;
    atomic_bool nested_result;
    ov_event_loop *loop;
};

static bool busy_kq_cb(int fd, uint8_t events, void *data) {

    (void)fd;
    (void)events;
    struct busy_kq *b = data;
    atomic_fetch_add(&b->calls, 1);
    usleep(2000);
    return true;
}

static bool nested_kq_timer_cb(uint32_t id, void *data) {

    (void)id;
    struct busy_kq *b = data;
    atomic_store(&b->nested_result, b->loop->run(b->loop, 1000));
    atomic_store(&b->nested_called, true);
    return true;
}

static int test_kqueue_unset_of_ready_socket(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 64,
                                                    .max.timers = 8});
    testrun(NULL != loop);

    struct kq_loop_thread lt = {.loop = loop, .max_usec = 60 * 1000 * 1000};
    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, run_kq_thread, &lt));

    unsigned more_than_one = 0;

    for (size_t round = 0; round < 20; round++) {

        int sv[2] = {-1, -1};
        testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

        struct busy_kq b = {0};
        void *ud = NULL;

        testrun(1 == write(sv[1], "x", 1));
        testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, &b,
                                   busy_kq_cb));

        while (atomic_load(&b.calls) < 3)
            usleep(200);

        unsigned before = atomic_load(&b.calls);
        testrun(loop->callback.unset(loop, sv[0], &ud));
        unsigned after = atomic_load(&b.calls);

        testrun(ud == &b);
        if (after > before + 1)
            more_than_one++;

        usleep(10 * 1000);
        testrun(after == atomic_load(&b.calls));

        ud = &b;
        testrun(loop->callback.unset(loop, sv[0], &ud));
        testrun(NULL == ud);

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

static int test_kqueue_one_run_at_a_time(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 16,
                                                    .max.timers = 8});
    testrun(NULL != loop);

    struct busy_kq b = {.loop = loop};
    atomic_store(&b.nested_result, true);
    testrun(OV_TIMER_INVALID !=
            loop->timer.set(loop, 15 * 1000, &b, nested_kq_timer_cb));

    uint64_t start = ov_time_get_current_time_usecs();
    testrun(loop->run(loop, 200 * 1000));
    uint64_t used = ov_time_get_current_time_usecs() - start;

    testrun(atomic_load(&b.nested_called));
    testrun(!atomic_load(&b.nested_result));
    testrun(used >= 160 * 1000);
    testrun(!loop->is_running(loop));

    struct kq_loop_thread lt = {.loop = loop, .max_usec = 30 * 1000 * 1000};
    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, run_kq_thread, &lt));

    while (!loop->is_running(loop))
        usleep(500);
    usleep(10 * 1000);

    testrun(!loop->run(loop, 1000));
    testrun(!loop->run(loop, OV_RUN_ONCE));
    testrun(loop->is_running(loop));

    testrun(loop->stop(loop));
    testrun(0 == pthread_join(thread, NULL));
    testrun(lt.result);
    testrun(!loop->is_running(loop));

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_kqueue_run_once_dispatches(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 16,
                                                    .max.timers = 8});
    testrun(NULL != loop);

    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

    atomic_int hits = 0;
    testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, &hits,
                               atomic_read_cb));

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(0 == atomic_load(&hits));

    for (int i = 1; i <= 200; i++) {
        testrun(1 == write(sv[1], "z", 1));
        testrun(loop->run(loop, OV_RUN_ONCE));
        testrun(i == atomic_load(&hits));
        testrun(!loop->is_running(loop));
    }

    uint64_t start = ov_time_get_current_time_usecs();
    for (int i = 0; i < 100; i++)
        testrun(loop->run(loop, OV_RUN_ONCE));
    testrun((ov_time_get_current_time_usecs() - start) < 50 * 1000);

    testrun(loop->callback.unset(loop, sv[0], NULL));
    close(sv[0]);
    close(sv[1]);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void kq_noop_sig(int signum) { (void)signum; }

static int test_kqueue_eintr_does_not_stop_loop(void) {

    struct sigaction old = {0};
    struct sigaction act = {.sa_handler = kq_noop_sig, .sa_flags = 0};
    sigemptyset(&act.sa_mask);
    testrun(0 == sigaction(SIGUSR1, &act, &old));

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 10,
                                                    .max.timers = 10});
    testrun(NULL != loop);

    struct kq_loop_thread lt = {.loop = loop, .max_usec = 300 * 1000};
    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, run_kq_thread, &lt));

    usleep(80 * 1000);
    testrun(0 == pthread_kill(thread, SIGUSR1));
    usleep(50 * 1000);
    testrun(0 == pthread_kill(thread, SIGUSR1));

    testrun(0 == pthread_join(thread, NULL));
    testrun(lt.result);
    testrun(lt.elapsed_usec >= 250 * 1000);

    testrun(NULL == ov_event_loop_free(loop));
    testrun(0 == sigaction(SIGUSR1, &old, NULL));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct hangup_kq {
    ov_event_loop *loop;
    atomic_int calls;
    bool set_again;
    int peer;
    char buf[16];
    ssize_t bytes_read;
};

static bool hangup_kq_cb(int socket, uint8_t events, void *data) {

    struct hangup_kq *h = data;
    atomic_fetch_add(&h->calls, 1);

    if (events & OV_EVENT_IO_IN) {
        ssize_t r = read(socket, h->buf + h->bytes_read,
                         sizeof(h->buf) - (size_t)h->bytes_read);
        if (r > 0)
            h->bytes_read += r;
    }

    if (!(events & OV_EVENT_IO_CLOSE) || !h->set_again)
        return true;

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
                                 hangup_kq_cb);
}

static int test_kqueue_hangup_and_eof_with_buffered_data(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 32,
                                                    .max.timers = 8});
    testrun(NULL != loop);
    KqueueLoop *kq = AS_KQUEUE_LOOP(loop);

    /* 1. Peer writes data and closes immediately: buffered bytes are read */
    int pair[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    testrun(5 == write(pair[1], "hello", 5));
    close(pair[1]);

    struct hangup_kq h = {.loop = loop};
    testrun(loop->callback.set(loop, pair[0],
                               OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, &h,
                               hangup_kq_cb));

    testrun(loop->run(loop, 50 * 1000));
    testrun(5 == h.bytes_read);
    testrun(0 == memcmp(h.buf, "hello", 5));
    testrun(loop->callback.unset(loop, pair[0], NULL));
    close(pair[0]);

    /* 2. Peer closes with no unread data: callback runs once, slot released,
     * no CPU spin, FD stays open */
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    h = (struct hangup_kq){.loop = loop};
    testrun(loop->callback.set(loop, pair[0],
                               OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, &h,
                               hangup_kq_cb));
    close(pair[1]);

    clock_t start = clock();
    testrun(loop->run(loop, 200 * 1000));
    double cpu = (double)(clock() - start) / CLOCKS_PER_SEC;

    testrun(cpu < 0.1);
    testrun(1 == atomic_load(&h.calls));
    testrun(-1 == kq->sockets[pair[0]].fd);
    testrun(-1 != fcntl(pair[0], F_GETFD));
    close(pair[0]);

    /* 3. Callback re-registers same FD via dup2: new registration is kept */
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    h = (struct hangup_kq){.loop = loop, .set_again = true, .peer = -1};
    testrun(loop->callback.set(loop, pair[0],
                               OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, &h,
                               hangup_kq_cb));
    close(pair[1]);

    testrun(loop->run(loop, 80 * 1000));
    testrun(1 == atomic_load(&h.calls));
    testrun(pair[0] == kq->sockets[pair[0]].fd);
    testrun(hangup_kq_cb == kq->sockets[pair[0]].callback);

    testrun(loop->callback.unset(loop, pair[0], NULL));
    close(pair[0]);
    close(h.peer);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool write_flag_cb(int fd, uint8_t events, void *data) {

    (void)fd;
    if (events & OV_EVENT_IO_OUT)
        atomic_fetch_add((atomic_int *)data, 1);
    return true;
}

static int test_kqueue_socket_capacity_and_filters(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 2,
                                                    .max.timers = 4});
    testrun(NULL != loop);

    int sv1[2] = {-1, -1};
    int sv2[2] = {-1, -1};
    int sv3[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv1));
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv2));
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv3));

    /* Active count limit enforced even though FD numbers exceed max.sockets */
    atomic_int out_hits = 0;
    testrun(loop->callback.set(loop, sv1[0], OV_EVENT_IO_OUT, &out_hits,
                               write_flag_cb));
    testrun(loop->callback.set(loop, sv2[0], OV_EVENT_IO_IN, &out_hits,
                               write_flag_cb));
    testrun(!loop->callback.set(loop, sv3[0], OV_EVENT_IO_IN, &out_hits,
                                write_flag_cb));

    /* EVFILT_WRITE triggers */
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 == atomic_load(&out_hits));

    /* Replacing EVFILT_WRITE with EVFILT_READ deletes write filter */
    testrun(loop->callback.set(loop, sv1[0], OV_EVENT_IO_IN, &out_hits,
                               write_flag_cb));
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 == atomic_load(&out_hits));

    /* After unset, third socket fits */
    testrun(loop->callback.unset(loop, sv2[0], NULL));
    testrun(loop->callback.set(loop, sv3[0], OV_EVENT_IO_IN, &out_hits,
                               write_flag_cb));

    testrun(loop->callback.unset(loop, sv1[0], NULL));
    testrun(loop->callback.unset(loop, sv3[0], NULL));
    close(sv1[0]);
    close(sv1[1]);
    close(sv2[0]);
    close(sv2[1]);
    close(sv3[0]);
    close(sv3[1]);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_kqueue_closed_fd_no_spin(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 16,
                                                    .max.timers = 8});
    testrun(NULL != loop);

    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

    atomic_int hits = 0;
    testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, &hits,
                               atomic_read_cb));

    /* Close registered FD without unsetting; kqueue must not busy-spin */
    close(sv[0]);

    clock_t start = clock();
    testrun(loop->run(loop, 150 * 1000));
    double cpu = (double)(clock() - start) / CLOCKS_PER_SEC;

    testrun(cpu < 0.1);
    testrun(0 == atomic_load(&hits));

    testrun(loop->callback.unset(loop, sv[0], NULL));
    close(sv[1]);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool cb_run_once_timer(uint32_t id, void *data) {
    (void)id;
    atomic_int *fired = data;
    atomic_fetch_add(fired, 1);
    return true;
}

static int test_kqueue_run_once_fires_expired_timer(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue(ov_event_loop_config_default());
    testrun(loop);

    atomic_int fired = 0;
    uint32_t tid = loop->timer.set(loop, 1000, &fired, cb_run_once_timer);
    testrun(OV_TIMER_INVALID != tid);

    usleep(5000);
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 == atomic_load(&fired));

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      Rejected calls: foreign loop objects, invalid arguments
 *
 *      ------------------------------------------------------------------------
 */

struct rec_kq {
    ov_event_loop *loop;
    int calls;
    int in_calls;
    int out_calls;
    int close_calls;
    int err_calls;
    uint8_t all_events;
    uint8_t last_events;
    int last_fd;
    char buf[32];
    size_t bytes;
    size_t read_max; /* bytes read per IO_IN, 0: nothing is read */
};

static bool rec_kq_cb(int fd, uint8_t events, void *data) {

    struct rec_kq *r = data;
    r->calls++;
    r->last_fd = fd;
    r->last_events = events;
    r->all_events |= events;

    if (events & OV_EVENT_IO_IN)
        r->in_calls++;
    if (events & OV_EVENT_IO_OUT)
        r->out_calls++;
    if (events & OV_EVENT_IO_CLOSE)
        r->close_calls++;
    if (events & OV_EVENT_IO_ERR)
        r->err_calls++;

    if ((events & OV_EVENT_IO_IN) && (0 < r->read_max)) {

        size_t want = sizeof(r->buf) - r->bytes;
        if (want > r->read_max)
            want = r->read_max;

        ssize_t n = read(fd, r->buf + r->bytes, want);
        if (n > 0)
            r->bytes += (size_t)n;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static int test_kqueue_rejects_foreign_loop_and_bad_arguments(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 8,
                                                    .max.timers = 8});
    testrun(NULL != loop);
    KqueueLoop *kq = AS_KQUEUE_LOOP(loop);
    testrun(NULL != kq);

    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

    struct rec_kq r = {.loop = loop};
    size_t fired = 0;
    void *ud = &r;

    /* An event loop of another implementation is not touched */
    loop->type = 0x1234;

    testrun(NULL == AS_KQUEUE_LOOP(loop));
    testrun(!impl_kqueue_event_loop_is_running(loop));
    testrun(!impl_kqueue_event_loop_stop(loop));
    testrun(!impl_kqueue_event_loop_run(loop, OV_RUN_ONCE));
    testrun(!impl_kqueue_event_loop_callback_set(loop, sv[0], OV_EVENT_IO_IN,
                                                 &r, rec_kq_cb));
    testrun(!impl_kqueue_event_loop_callback_unset(loop, sv[0], &ud));
    testrun(&r == ud);
    testrun(OV_TIMER_INVALID ==
            impl_kqueue_event_loop_timer_set(loop, 1000, &fired, inc_timer_cb));
    testrun(!impl_kqueue_event_loop_timer_unset(loop, 1, &ud));
    testrun(&r == ud);
    testrun(loop == impl_kqueue_event_loop_free(loop));

    loop->type = IMPL_KQUEUE_LOOP_TYPE;

    testrun(0 == kq->active_sockets);
    testrun(0 == kq->timer_count);

    /* No loop at all */
    testrun(!impl_kqueue_event_loop_is_running(NULL));
    testrun(!impl_kqueue_event_loop_stop(NULL));
    testrun(!impl_kqueue_event_loop_run(NULL, OV_RUN_ONCE));
    testrun(!impl_kqueue_event_loop_callback_set(NULL, sv[0], OV_EVENT_IO_IN,
                                                 &r, rec_kq_cb));
    testrun(!impl_kqueue_event_loop_callback_unset(NULL, sv[0], NULL));
    testrun(OV_TIMER_INVALID ==
            impl_kqueue_event_loop_timer_set(NULL, 1000, &fired, inc_timer_cb));
    testrun(!impl_kqueue_event_loop_timer_unset(NULL, 1, NULL));
    testrun(!kqueue_loop_init(NULL, (ov_event_loop_config){0}));

    /* Invalid arguments */
    testrun(!loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, &r, NULL));
    testrun(!loop->callback.set(loop, -1, OV_EVENT_IO_IN, &r, rec_kq_cb));
    testrun(!loop->callback.set(loop, sv[0], 0, &r, rec_kq_cb));
    testrun(!loop->callback.set(
        loop, sv[0], (uint8_t)~KQUEUE_VALID_OV_EVENTS, &r, rec_kq_cb));
    testrun(!loop->callback.unset(loop, -1, &ud));
    testrun(&r == ud);

    testrun(OV_TIMER_INVALID ==
            loop->timer.set(loop, 1000, &fired, NULL));

    /* Not a socket, and a closed one */
    int pfd[2] = {-1, -1};
    testrun(0 == pipe(pfd));
    testrun(!loop->callback.set(loop, pfd[0], OV_EVENT_IO_IN, &r, rec_kq_cb));
    close(pfd[0]);
    close(pfd[1]);
    testrun(!loop->callback.set(loop, pfd[0], OV_EVENT_IO_IN, &r, rec_kq_cb));

    testrun(0 == kq->active_sockets);
    testrun(0 == kq->timer_count);

    /* Nothing of the above was registered: data is not delivered */
    testrun(1 == write(sv[1], "a", 1));
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(0 == r.calls);
    testrun(0 == fired);

    /* Unset of a socket never set, within and beyond the table */
    ud = &r;
    testrun(loop->callback.unset(loop, sv[0], &ud));
    testrun(NULL == ud);
    ud = &r;
    testrun(loop->callback.unset(loop, 100000, &ud));
    testrun(NULL == ud);
    testrun(0 == kq->active_sockets);

    /* Unset of a timer before any timer was set */
    ud = &r;
    testrun(0 == kq->timer_index.size);
    testrun(loop->timer.unset(loop, 5, &ud));
    testrun(NULL == ud);

    // one at the end of time is set (practically never)
    uint32_t never = loop->timer.set(loop, UINT64_MAX, &fired, inc_timer_cb);
    testrun(OV_TIMER_INVALID != never);
    testrun(loop->timer.unset(loop, never, NULL));

    close(sv[0]);
    close(sv[1]);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      Loop without (usable) kqueue
 *
 *      ------------------------------------------------------------------------
 */

static int test_kqueue_without_kqueue_handle(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 8,
                                                    .max.timers = 8});
    testrun(NULL != loop);
    KqueueLoop *kq = AS_KQUEUE_LOOP(loop);

    int a[2] = {-1, -1};
    int b[2] = {-1, -1};
    int c[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, a));
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, b));
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, c));

    struct rec_kq ra = {.loop = loop, .read_max = 8};
    struct rec_kq rb = {.loop = loop};
    struct rec_kq rc = {.loop = loop};

    testrun(loop->callback.set(loop, a[0], OV_EVENT_IO_IN, &ra, rec_kq_cb));
    testrun(1 == kq->active_sockets);

    /* 1. The handle is gone (as within free): nothing is done, nothing
     *    crashes */
    int kq_fd = atomic_exchange(&kq->kq, -1);
    testrun(0 <= kq_fd);

    testrun(!loop->stop(loop));
    testrun(!loop->is_running(loop));
    testrun(!loop->run(loop, OV_RUN_ONCE));
    testrun(!loop->run(loop, 1000));
    testrun(!loop->callback.set(loop, b[0], OV_EVENT_IO_IN, &rb, rec_kq_cb));
    testrun(1 == kq->active_sockets);
    testrun(!kqueue_add_filter(-1, b[0], EVFILT_READ, 1, 0));
    testrun(!kqueue_add_filter(kq_fd, -1, EVFILT_READ, 1, 0));

    /* The registration is dropped, even if the filter can not be deleted */
    void *ud = NULL;
    testrun(loop->callback.unset(loop, a[0], &ud));
    testrun(&ra == ud);
    testrun(0 == kq->active_sockets);
    testrun(-1 == kq->sockets[a[0]].fd);

    atomic_store(&kq->kq, kq_fd);

    /* The filter left within the kernel reports the socket, which is not
     * registered any more: no callback */
    testrun(1 == write(a[1], "x", 1));
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(0 == ra.calls);

    /* Registered again, the data is delivered */
    testrun(loop->callback.set(loop, a[0], OV_EVENT_IO_IN, &ra, rec_kq_cb));
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 == ra.calls);
    testrun(OV_EVENT_IO_IN == ra.last_events);
    testrun((1 == ra.bytes) && ('x' == ra.buf[0]));

    /* 2. The kqueue is closed behind the back of the loop: run fails, a
     *    registration which can not be changed is dropped */
    testrun(loop->callback.set(loop, b[0], OV_EVENT_IO_OUT, &rb, rec_kq_cb));
    testrun(2 == kq->active_sockets);

    testrun(0 == close(kq_fd));

    testrun(!loop->run(loop, 10 * 1000));
    testrun(!loop->is_running(loop));
    testrun(!loop->run(loop, OV_RUN_ONCE));

    testrun(!loop->callback.set(loop, a[0], OV_EVENT_IO_IN, &ra, rec_kq_cb));
    testrun(-1 == kq->sockets[a[0]].fd);
    testrun(NULL == kq->sockets[a[0]].callback);
    testrun(1 == kq->active_sockets);

    testrun(!loop->callback.set(loop, b[0], OV_EVENT_IO_OUT, &rb, rec_kq_cb));
    testrun(-1 == kq->sockets[b[0]].fd);
    testrun(0 == kq->active_sockets);

    testrun(!loop->callback.set(loop, c[0], OV_EVENT_IO_IN, &rc, rec_kq_cb));
    testrun(!loop->callback.set(loop, c[0], OV_EVENT_IO_OUT, &rc, rec_kq_cb));
    testrun(!loop->callback.set(loop, c[0], OV_EVENT_IO_CLOSE, &rc, rec_kq_cb));
    testrun(0 == kq->active_sockets);

    /* Timers do not need the kqueue to be set and unset */
    size_t fired = 0;
    uint32_t id = loop->timer.set(loop, 1000, &fired, inc_timer_cb);
    testrun(OV_TIMER_INVALID != id);
    testrun(loop->timer.unset(loop, id, &ud));
    testrun(&fired == ud);

    testrun(1 == ra.calls);
    testrun(0 == rb.calls);
    testrun(0 == rc.calls);

    /* (the number of the handle is not ours any more) */
    atomic_store(&kq->kq, -1);
    testrun(NULL == ov_event_loop_free(loop));

    /* None of the sockets was registered at the end: all are open still */
    testrun(0 == close(a[0]));
    testrun(0 == close(a[1]));
    testrun(0 == close(b[0]));
    testrun(0 == close(b[1]));
    testrun(0 == close(c[0]));
    testrun(0 == close(c[1]));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      Socket table
 *
 *      ------------------------------------------------------------------------
 */

static int test_kqueue_socket_table(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 4,
                                                    .max.timers = 4});
    testrun(NULL != loop);
    KqueueLoop *kq = AS_KQUEUE_LOOP(loop);

    testrun(KQUEUE_INITIAL_SOCKET_CAP == kq->sockets_cap);

    /* Out of range */
    testrun(!sockets_ensure_cap_unsafe(kq, KQUEUE_MAX_FD_INDEX + 1));
    testrun(KQUEUE_INITIAL_SOCKET_CAP == kq->sockets_cap);
    testrun(sockets_ensure_cap_unsafe(kq, 3));
    testrun(KQUEUE_INITIAL_SOCKET_CAP == kq->sockets_cap);

    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

    /* A socket with a high number: the table grows to hold it */
    int low = sv[0];
    int high = fcntl(sv[1], F_DUPFD, 200);
    testrun(200 <= high);
    close(sv[1]);

    struct rec_kq rl = {.loop = loop, .read_max = 8};
    struct rec_kq rh = {.loop = loop, .read_max = 8};

    testrun(loop->callback.set(loop, low, OV_EVENT_IO_IN, &rl, rec_kq_cb));
    testrun(kq->sockets_cap > (size_t)low);
    testrun(kq->sockets_cap <= 200);

    const size_t cap_before = kq->sockets_cap;

    testrun(loop->callback.set(loop, high, OV_EVENT_IO_IN, &rh, rec_kq_cb));
    testrun(kq->sockets_cap > (size_t)high);
    testrun(kq->sockets_cap >= 4 * cap_before);
    testrun(0 == (kq->sockets_cap % cap_before));
    testrun(2 == kq->active_sockets);

    size_t used = 0;
    for (size_t i = 0; i < kq->sockets_cap; i++) {
        if (-1 != kq->sockets[i].fd)
            used++;
    }
    testrun(2 == used);

    testrun(low == kq->sockets[low].fd);
    testrun(&rl == kq->sockets[low].data);
    testrun(rec_kq_cb == kq->sockets[low].callback);
    testrun(OV_EVENT_IO_IN == kq->sockets[low].events);
    testrun(high == kq->sockets[high].fd);
    testrun(&rh == kq->sockets[high].data);
    testrun(kq->sockets[low].generation != kq->sockets[high].generation);

    /* Up to the limit of the table */
    testrun(sockets_ensure_cap_unsafe(kq, (KQUEUE_MAX_FD_INDEX / 2) + 2));
    testrun(KQUEUE_MAX_FD_INDEX == kq->sockets_cap);
    testrun(-1 == kq->sockets[KQUEUE_MAX_FD_INDEX - 1].fd);
    testrun(low == kq->sockets[low].fd);
    testrun(high == kq->sockets[high].fd);

    /* Slots which are not in use, or not there: nothing is released */
    release_socket_slot_unsafe(kq, -1);
    release_socket_slot_unsafe(kq, KQUEUE_MAX_FD_INDEX);
    release_socket_slot_unsafe(kq, high + 1);
    testrun(2 == kq->active_sockets);
    testrun(low == kq->sockets[low].fd);
    testrun(high == kq->sockets[high].fd);

    /* Both are served after the table was moved */
    testrun(2 == write(high, "lo", 2));
    testrun(2 == write(low, "hi", 2));
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 == rl.calls);
    testrun(1 == rh.calls);
    testrun((low == rl.last_fd) && (0 == memcmp(rl.buf, "lo", 2)));
    testrun((high == rh.last_fd) && (0 == memcmp(rh.buf, "hi", 2)));

    /* IO_IN replaced by IO_OUT: data to read is not reported any more */
    uintptr_t generation = kq->sockets[low].generation;

    testrun(loop->callback.set(loop, low, OV_EVENT_IO_OUT, &rl, rec_kq_cb));
    testrun(2 == kq->active_sockets);
    testrun(!kq->sockets[low].has_read);
    testrun(kq->sockets[low].has_write);
    testrun(generation != kq->sockets[low].generation);

    rl = (struct rec_kq){.loop = loop, .read_max = 8};
    testrun(1 == write(high, "x", 1));
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 == rl.calls);
    testrun(OV_EVENT_IO_OUT == rl.last_events);
    testrun(0 == rl.bytes);

    /* IO_IN and IO_OUT */
    testrun(loop->callback.set(loop, low, OV_EVENT_IO_IN | OV_EVENT_IO_OUT,
                               &rl, rec_kq_cb));
    testrun(kq->sockets[low].has_read);
    testrun(kq->sockets[low].has_write);

    rl = (struct rec_kq){.loop = loop, .read_max = 8};
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 <= rl.in_calls);
    testrun(1 <= rl.out_calls);
    testrun((1 == rl.bytes) && ('x' == rl.buf[0]));
    testrun(0 == rl.close_calls);

    /* ... replaced by IO_IN: no IO_OUT any more */
    testrun(loop->callback.set(loop, low, OV_EVENT_IO_IN, &rl, rec_kq_cb));
    testrun(kq->sockets[low].has_read);
    testrun(!kq->sockets[low].has_write);

    rl = (struct rec_kq){.loop = loop, .read_max = 8};
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(0 == rl.calls);

    /* A socket which is written only is unset */
    testrun(loop->callback.set(loop, low, OV_EVENT_IO_OUT, &rl, rec_kq_cb));
    void *ud = NULL;
    testrun(loop->callback.unset(loop, low, &ud));
    testrun(&rl == ud);
    testrun(1 == kq->active_sockets);
    testrun(-1 == kq->sockets[low].fd);
    testrun(!kq->sockets[low].has_write);

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(0 == rl.calls);

    testrun(loop->callback.unset(loop, high, &ud));
    testrun(&rh == ud);
    testrun(0 == kq->active_sockets);

    close(low);
    close(high);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      Events which belong to nobody (any more)
 *
 *      ------------------------------------------------------------------------
 */

static int test_kqueue_ignores_events_of_unknown_idents(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 4,
                                                    .max.timers = 4});
    testrun(NULL != loop);
    KqueueLoop *kq = AS_KQUEUE_LOOP(loop);
    int kq_fd = atomic_load(&kq->kq);

    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

    struct rec_kq r = {.loop = loop, .read_max = 8};
    testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, &r, rec_kq_cb));

    /* Events set by somebody else at the kqueue of the loop: a socket
     * beyond the table, an ident which is no file descriptor, and a filter
     * the loop does not use at a socket it serves */
    int other[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, other));
    int beyond = fcntl(other[0], F_DUPFD, 500);
    testrun(500 <= beyond);
    testrun((size_t)beyond >= kq->sockets_cap);

    const uintptr_t no_fd = (uintptr_t)0x80000001u;

    struct kevent kev[3];
    EV_SET(&kev[0], (uintptr_t)beyond, EVFILT_READ, EV_ADD | EV_ONESHOT, 0, 0,
           NULL);
    EV_SET(&kev[1], no_fd, EVFILT_TIMER, EV_ADD | EV_ONESHOT, 0, 1, NULL);
    EV_SET(&kev[2], (uintptr_t)sv[0], EVFILT_TIMER, EV_ADD | EV_ONESHOT, 0, 1,
           (void *)kq->sockets[sv[0]].generation);
    testrun(0 == kevent(kq_fd, kev, 3, NULL, 0, NULL));

    testrun(1 == write(other[1], "o", 1));
    testrun(1 == write(sv[1], "s", 1));

    for (size_t i = 0; (i < 100) && (0 == r.calls); i++)
        testrun(loop->run(loop, 5 * 1000));
    testrun(loop->run(loop, 20 * 1000));

    /* The loop took all of them (they are one shot, so gone) ... */
    EV_SET(&kev[0], (uintptr_t)beyond, EVFILT_READ, EV_DELETE, 0, 0, NULL);
    testrun(-1 == kevent(kq_fd, &kev[0], 1, NULL, 0, NULL));
    testrun(ENOENT == errno);
    EV_SET(&kev[1], no_fd, EVFILT_TIMER, EV_DELETE, 0, 0, NULL);
    testrun(-1 == kevent(kq_fd, &kev[1], 1, NULL, 0, NULL));
    testrun(ENOENT == errno);
    EV_SET(&kev[2], (uintptr_t)sv[0], EVFILT_TIMER, EV_DELETE, 0, 0, NULL);
    testrun(-1 == kevent(kq_fd, &kev[2], 1, NULL, 0, NULL));
    testrun(ENOENT == errno);

    /* ... and called nobody but the socket it serves, once, for its data */
    testrun(1 == r.calls);
    testrun(OV_EVENT_IO_IN == r.last_events);
    testrun(sv[0] == r.last_fd);
    testrun((1 == r.bytes) && ('s' == r.buf[0]));
    testrun((size_t)beyond >= kq->sockets_cap);
    testrun(1 == kq->active_sockets);

    char c = 0;
    testrun(1 == read(beyond, &c, 1));
    testrun('o' == c);

    testrun(loop->callback.unset(loop, sv[0], NULL));
    close(sv[0]);
    close(sv[1]);
    close(other[0]);
    close(other[1]);
    close(beyond);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

enum pair_mode {
    PAIR_UNSET_SELF,
    PAIR_UNSET_OTHER,
    PAIR_REPLACE_OTHER,
    PAIR_STOP,
};

struct pair_kq {
    ov_event_loop *loop;
    enum pair_mode mode;
    int fd[2];
    int first_calls;
    int first_fds[4];
    int second_calls;
    int second_fd;
    uint8_t events;
    bool api_ok;
};

static bool pair_second_cb(int fd, uint8_t events, void *data) {

    struct pair_kq *p = data;
    char c = 0;

    if (1 != read(fd, &c, 1))
        p->api_ok = false;

    p->second_calls++;
    p->second_fd = fd;
    p->events |= events;
    return true;
}

static bool pair_first_cb(int fd, uint8_t events, void *data) {

    struct pair_kq *p = data;
    int other = (fd == p->fd[0]) ? p->fd[1] : p->fd[0];
    void *ud = NULL;

    if (p->first_calls < 4)
        p->first_fds[p->first_calls] = fd;
    p->first_calls++;
    p->events |= events;

    switch (p->mode) {

    case PAIR_UNSET_SELF:
        /* (the data is left unread) */
        if (!p->loop->callback.unset(p->loop, fd, &ud) || (ud != p))
            p->api_ok = false;
        break;

    case PAIR_UNSET_OTHER:
        if (!p->loop->callback.unset(p->loop, other, &ud) || (ud != p))
            p->api_ok = false;
        break;

    case PAIR_REPLACE_OTHER:
        if (!p->loop->callback.set(p->loop, other, OV_EVENT_IO_IN, p,
                                   pair_second_cb))
            p->api_ok = false;
        break;

    case PAIR_STOP:
        if (!p->loop->stop(p->loop))
            p->api_ok = false;
        break;
    }

    if (PAIR_UNSET_SELF != p->mode) {
        char c = 0;
        if (1 != read(fd, &c, 1))
            p->api_ok = false;
    }

    return true;
}

/* Two sockets with data to read, both reported by one kevent() */
static bool pair_kq_open(struct pair_kq *p, ov_event_loop *loop,
                         enum pair_mode mode, int peers[2]) {

    int a[2] = {-1, -1};
    int b[2] = {-1, -1};

    if ((0 != socketpair(AF_UNIX, SOCK_STREAM, 0, a)) ||
        (0 != socketpair(AF_UNIX, SOCK_STREAM, 0, b)))
        return false;

    *p = (struct pair_kq){.loop = loop,
                          .mode = mode,
                          .fd = {a[0], b[0]},
                          .first_fds = {-1, -1, -1, -1},
                          .second_fd = -1,
                          .api_ok = true};
    peers[0] = a[1];
    peers[1] = b[1];

    return loop->callback.set(loop, a[0], OV_EVENT_IO_IN, p, pair_first_cb) &&
           loop->callback.set(loop, b[0], OV_EVENT_IO_IN, p, pair_first_cb) &&
           (1 == write(a[1], "a", 1)) && (1 == write(b[1], "b", 1));
}

static void pair_kq_close(struct pair_kq *p, int peers[2]) {

    p->loop->callback.unset(p->loop, p->fd[0], NULL);
    p->loop->callback.unset(p->loop, p->fd[1], NULL);
    close(p->fd[0]);
    close(p->fd[1]);
    close(peers[0]);
    close(peers[1]);
}

static int test_kqueue_callbacks_change_registrations(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 16,
                                                    .max.timers = 4});
    testrun(NULL != loop);
    KqueueLoop *kq = AS_KQUEUE_LOOP(loop);

    struct pair_kq p = {0};
    int peers[2] = {-1, -1};

    /* 1. Each callback unsets its own socket: called once each, although the
     *    data is never read */
    testrun(pair_kq_open(&p, loop, PAIR_UNSET_SELF, peers));
    testrun(2 == kq->active_sockets);

    for (size_t i = 0; i < 5; i++)
        testrun(loop->run(loop, OV_RUN_ONCE));

    testrun(p.api_ok);
    testrun(2 == p.first_calls);
    testrun(p.first_fds[0] != p.first_fds[1]);
    testrun(OV_EVENT_IO_IN == p.events);
    testrun(0 == kq->active_sockets);
    testrun(-1 == kq->sockets[p.fd[0]].fd);
    testrun(-1 == kq->sockets[p.fd[1]].fd);
    pair_kq_close(&p, peers);

    /* 2. The callback called first unsets the other socket, whose event was
     *    fetched from the kernel already: it is not called */
    testrun(pair_kq_open(&p, loop, PAIR_UNSET_OTHER, peers));

    for (size_t i = 0; i < 5; i++)
        testrun(loop->run(loop, OV_RUN_ONCE));

    testrun(p.api_ok);
    testrun(1 == p.first_calls);
    testrun(1 == kq->active_sockets);
    testrun(p.first_fds[0] == kq->sockets[p.first_fds[0]].fd);
    pair_kq_close(&p, peers);
    testrun(0 == kq->active_sockets);

    /* 3. The callback called first sets another callback for the other
     *    socket: the event fetched already belongs to the registration
     *    replaced and is dropped, the new callback is called for the data
     *    with the next round */
    testrun(pair_kq_open(&p, loop, PAIR_REPLACE_OTHER, peers));

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(p.api_ok);
    testrun(1 == p.first_calls);
    testrun(0 == p.second_calls);

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(p.api_ok);
    testrun(1 == p.first_calls);
    testrun(1 == p.second_calls);
    testrun(p.second_fd != p.first_fds[0]);
    testrun((p.second_fd == p.fd[0]) || (p.second_fd == p.fd[1]));

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 == p.first_calls);
    testrun(1 == p.second_calls);
    testrun(2 == kq->active_sockets);
    pair_kq_close(&p, peers);

    /* 4. The callback called first stops the loop: the other socket is not
     *    served by this run, but by the next one */
    testrun(pair_kq_open(&p, loop, PAIR_STOP, peers));

    uint64_t start = ov_time_get_current_time_usecs();
    testrun(loop->run(loop, 5 * 1000 * 1000));
    testrun((ov_time_get_current_time_usecs() - start) < 1000 * 1000);

    testrun(p.api_ok);
    testrun(1 == p.first_calls);
    testrun(!loop->is_running(loop));

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(p.api_ok);
    testrun(2 == p.first_calls);
    testrun(p.first_fds[0] != p.first_fds[1]);
    testrun(!loop->is_running(loop));
    pair_kq_close(&p, peers);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      Sockets closed by the peer
 *
 *      ------------------------------------------------------------------------
 */

/* A TCP connection over the loopback interface, port chosen by the OS */
static bool tcp_pair_kq(int *server, int *client) {

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(addr);

    int l = socket(AF_INET, SOCK_STREAM, 0);
    int c = socket(AF_INET, SOCK_STREAM, 0);
    int s = -1;

    bool ok = (0 <= l) && (0 <= c) &&
              (0 == bind(l, (struct sockaddr *)&addr, sizeof(addr))) &&
              (0 == listen(l, 1)) &&
              (0 == getsockname(l, (struct sockaddr *)&addr, &len)) &&
              (0 == connect(c, (struct sockaddr *)&addr, sizeof(addr)));

    if (ok)
        s = accept(l, NULL, NULL);

    if (0 <= l)
        close(l);

    if (0 > s) {
        if (0 <= c)
            close(c);
        return false;
    }

    *server = s;
    *client = c;
    return true;
}

/* Closes with RST instead of FIN: the peer gets ECONNRESET */
static bool tcp_reset_kq(int fd) {

    struct linger lg = {.l_onoff = 1, .l_linger = 0};

    bool ok = (0 == setsockopt(fd, SOL_SOCKET, SO_LINGER, &lg, sizeof(lg)));
    close(fd);
    return ok;
}

static int test_kqueue_close_only_and_write_hangup(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 32,
                                                    .max.timers = 8});
    testrun(NULL != loop);
    KqueueLoop *kq = AS_KQUEUE_LOOP(loop);

    int sv[2] = {-1, -1};
    struct rec_kq r = {.loop = loop, .read_max = 8};

    /* 1. Registered for IO_CLOSE only: data of the peer is neither reported
     *    nor does it keep the loop busy, the close is reported once (without
     *    IO_IN, although there is data to read) and ends the registration */
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));
    testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_CLOSE, &r, rec_kq_cb));
    testrun(kq->sockets[sv[0]].has_read);
    testrun(!kq->sockets[sv[0]].has_write);

    testrun(4 == write(sv[1], "data", 4));

    clock_t start = clock();
    testrun(loop->run(loop, 100 * 1000));
    double cpu = (double)(clock() - start) / CLOCKS_PER_SEC;

    testrun(cpu < 0.05);
    testrun(0 == r.calls);
    testrun(sv[0] == kq->sockets[sv[0]].fd);

    close(sv[1]);

    for (size_t i = 0; (i < 100) && (0 == r.calls); i++)
        testrun(loop->run(loop, 5 * 1000));
    testrun(loop->run(loop, 20 * 1000));

    testrun(1 == r.calls);
    testrun(OV_EVENT_IO_CLOSE == r.last_events);
    testrun(0 == r.bytes);
    testrun(-1 == kq->sockets[sv[0]].fd);
    testrun(0 == kq->active_sockets);

    /* (the socket is open still, with its data) */
    char buf[8] = {0};
    testrun(4 == read(sv[0], buf, sizeof(buf)));
    testrun(0 == memcmp(buf, "data", 4));
    close(sv[0]);

    /* 2. Registered for IO_OUT, the peer is gone: reported once as
     *    IO_OUT | IO_CLOSE, the registration ends, the socket stays open */
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));
    close(sv[1]);

    r = (struct rec_kq){.loop = loop, .read_max = 8};
    testrun(loop->callback.set(loop, sv[0],
                               OV_EVENT_IO_OUT | OV_EVENT_IO_CLOSE, &r,
                               rec_kq_cb));
    testrun(!kq->sockets[sv[0]].has_read);
    testrun(kq->sockets[sv[0]].has_write);

    start = clock();
    testrun(loop->run(loop, 100 * 1000));
    cpu = (double)(clock() - start) / CLOCKS_PER_SEC;

    testrun(cpu < 0.05);
    testrun(1 == r.calls);
    testrun((OV_EVENT_IO_OUT | OV_EVENT_IO_CLOSE) == r.last_events);
    testrun(-1 == kq->sockets[sv[0]].fd);
    testrun(0 == kq->active_sockets);
    testrun(-1 != fcntl(sv[0], F_GETFD));
    close(sv[0]);

    /* 3. Registered for IO_IN and IO_OUT, the peer wrote and is gone:
     *    IO_OUT | IO_CLOSE is reported once and writing is given up, the
     *    data is delivered nevertheless, then the registration ends */
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));
    testrun(5 == write(sv[1], "hello", 5));
    close(sv[1]);

    r = (struct rec_kq){.loop = loop, .read_max = 3};
    testrun(loop->callback.set(
        loop, sv[0], OV_EVENT_IO_IN | OV_EVENT_IO_OUT | OV_EVENT_IO_CLOSE, &r,
        rec_kq_cb));

    start = clock();
    testrun(loop->run(loop, 100 * 1000));
    cpu = (double)(clock() - start) / CLOCKS_PER_SEC;

    testrun(cpu < 0.05);
    testrun(1 == r.out_calls);
    testrun(5 == r.bytes);
    testrun(0 == memcmp(r.buf, "hello", 5));
    /* 3 bytes, 2 bytes, end of file */
    testrun(3 == r.in_calls);
    testrun(r.calls == r.close_calls);
    testrun(0 == r.err_calls);
    testrun(OV_EVENT_IO_IN & r.last_events);
    testrun(-1 == kq->sockets[sv[0]].fd);
    testrun(0 == kq->active_sockets);
    close(sv[0]);

    /* 4. A connection which was reset is reported with IO_ERR: to somebody
     *    who reads ... */
    int server = -1;
    int client = -1;
    testrun(tcp_pair_kq(&server, &client));

    r = (struct rec_kq){.loop = loop, .read_max = 8};
    testrun(loop->callback.set(loop, server,
                               OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, &r,
                               rec_kq_cb));
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(0 == r.calls);

    testrun(tcp_reset_kq(client));

    for (size_t i = 0; (i < 200) && (0 == r.calls); i++)
        testrun(loop->run(loop, 5 * 1000));
    testrun(loop->run(loop, 20 * 1000));

    testrun(1 == r.calls);
    testrun((OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR) ==
            r.last_events);
    testrun(0 == r.bytes);
    testrun(-1 == kq->sockets[server].fd);
    close(server);

    /* ... and to somebody who writes */
    testrun(tcp_pair_kq(&server, &client));
    testrun(tcp_reset_kq(client));

    /* (until the reset arrived) */
    char probe = 0;
    for (size_t i = 0; i < 1000; i++) {
        if ((-1 == recv(server, &probe, 1, MSG_PEEK | MSG_DONTWAIT)) &&
            (ECONNRESET == errno))
            break;
        usleep(1000);
    }

    r = (struct rec_kq){.loop = loop, .read_max = 8};
    testrun(loop->callback.set(loop, server,
                               OV_EVENT_IO_OUT | OV_EVENT_IO_CLOSE, &r,
                               rec_kq_cb));

    for (size_t i = 0; (i < 200) && (0 == r.calls); i++)
        testrun(loop->run(loop, 5 * 1000));
    testrun(loop->run(loop, 20 * 1000));

    testrun(1 == r.calls);
    testrun(OV_EVENT_IO_OUT & r.last_events);
    testrun(OV_EVENT_IO_CLOSE & r.last_events);
    testrun(!(OV_EVENT_IO_IN & r.last_events));
    testrun(-1 == kq->sockets[server].fd);
    testrun(0 == kq->active_sockets);
    close(server);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A socket set again with other events: the READ filter is there already,
 * and has to change between level triggered (IO_IN) and edge triggered
 * (IO_CLOSE / IO_ERR only, EV_CLEAR).
 *
 * kevent(EV_ADD) for a filter which is there already replaces its udata,
 * but not EV_CLEAR (macOS / XNU): the filter kept the mode it was created
 * with. impl_kqueue_event_loop_callback_set deletes it first when the mode
 * changes. */
static int test_kqueue_set_again_close_only_to_in(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 16,
                                                    .max.timers = 8});
    testrun(NULL != loop);

    /* IO_CLOSE only -> IO_IN: data which is read in parts is reported
     * until all of it is read. (Edge triggered it is reported once, the
     * rest is never read: a stalled read.) */
    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

    struct rec_kq r = {.loop = loop, .read_max = 1};
    testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_CLOSE, &r, rec_kq_cb));
    testrun(loop->callback.set(loop, sv[0],
                               OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, &r,
                               rec_kq_cb));

    testrun(3 == write(sv[1], "abc", 3));

    for (size_t i = 0; i < 10; i++)
        testrun(loop->run(loop, OV_RUN_ONCE));

    testrun(3 == r.bytes);
    testrun(0 == memcmp(r.buf, "abc", 3));
    testrun(3 == r.calls);

    testrun(loop->callback.unset(loop, sv[0], NULL));
    close(sv[0]);
    close(sv[1]);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

static int test_kqueue_set_again_in_to_close_only(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 16,
                                                    .max.timers = 8});
    testrun(NULL != loop);

    /* IO_IN -> IO_CLOSE only: data nobody asked for does not keep the loop
     * busy. (Level triggered kevent() returns at once, again and again:
     * 100 % CPU.) */
    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

    struct rec_kq r = {.loop = loop, .read_max = 1};
    testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, &r, rec_kq_cb));
    testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_CLOSE, &r, rec_kq_cb));

    testrun(3 == write(sv[1], "abc", 3));

    clock_t start = clock();
    testrun(loop->run(loop, 200 * 1000));
    double cpu = (double)(clock() - start) / CLOCKS_PER_SEC;

    testrun(0 == r.calls);
    testrun(cpu < 0.05);

    testrun(loop->callback.unset(loop, sv[0], NULL));
    close(sv[0]);
    close(sv[1]);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      Timers
 *
 *      ------------------------------------------------------------------------
 */

/* The first ID after `after` which belongs to slot `home` of an index of
 * `size` slots */
static uint32_t timer_id_with_home(size_t home, size_t size, uint32_t after) {

    for (uint32_t id = after + 1; 0 != id; id++) {
        if (home == timer_index_home(id, size))
            return id;
    }

    return OV_TIMER_INVALID;
}

/* A timer with the ID wanted, which does not fire within the test */
static bool timer_set_with_id(ov_event_loop *loop, uint32_t id, void *data) {

    KqueueLoop *kq = AS_KQUEUE_LOOP(loop);
    kq->last_timer_id = id - 1;

    return (OV_TIMER_INVALID != id) &&
           (id == loop->timer.set(loop, 3600ULL * 1000 * 1000, data,
                                  inc_timer_cb));
}

/* True if the timer was there with `data`, and is gone now */
static bool timer_unset_expect(ov_event_loop *loop, uint32_t id, void *data) {

    void *ud = (void *)loop;

    if (!loop->timer.unset(loop, id, &ud) || (ud != data))
        return false;

    ud = (void *)loop;
    return loop->timer.unset(loop, id, &ud) && (NULL == ud);
}

static int test_kqueue_timer_ids_which_collide(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 4,
                                                    .max.timers = 256});
    testrun(NULL != loop);
    KqueueLoop *kq = AS_KQUEUE_LOOP(loop);

    size_t tag[40] = {0};

    /* (creates the index) */
    testrun(timer_set_with_id(loop, 1, &tag[0]));
    testrun(64 == kq->timer_index.size);
    testrun(timer_unset_expect(loop, 1, &tag[0]));
    testrun(0 == kq->timer_count);

    /* 1. Two IDs of one slot, followed by one in its own slot: removing the
     *    first moves the second only */
    uint32_t a1 = timer_id_with_home(10, 64, 0);
    uint32_t a2 = timer_id_with_home(10, 64, a1);
    uint32_t c = timer_id_with_home(12, 64, 0);

    testrun(timer_set_with_id(loop, a1, &tag[1]));
    testrun(timer_set_with_id(loop, a2, &tag[2]));
    testrun(timer_set_with_id(loop, c, &tag[3]));
    testrun(a1 == kq->timer_index.ids[10]);
    testrun(a2 == kq->timer_index.ids[11]);
    testrun(c == kq->timer_index.ids[12]);

    testrun(timer_unset_expect(loop, a1, &tag[1]));
    testrun(a2 == kq->timer_index.ids[10]);
    testrun(OV_TIMER_INVALID == kq->timer_index.ids[11]);
    testrun(c == kq->timer_index.ids[12]);
    testrun(timer_unset_expect(loop, c, &tag[3]));
    testrun(timer_unset_expect(loop, a2, &tag[2]));
    testrun(0 == kq->timer_count);

    /* 2. Two IDs of one slot, followed by one pushed out of its slot: both
     *    are moved back */
    uint32_t b = timer_id_with_home(11, 64, 0);

    testrun(timer_set_with_id(loop, a1, &tag[1]));
    testrun(timer_set_with_id(loop, a2, &tag[2]));
    testrun(timer_set_with_id(loop, b, &tag[3]));
    testrun(b == kq->timer_index.ids[12]);

    /* (an ID which is not there changes nothing) */
    timer_index_del_unsafe(kq, timer_id_with_home(10, 64, a2));
    timer_heap_remove_at_unsafe(kq, kq->timer_count);
    testrun(3 == kq->timer_count);
    testrun(b == kq->timer_index.ids[12]);

    /* (an ID which is there keeps its slot) */
    testrun(timer_index_put_unsafe(kq, b, kq->timer_index.pos[12]));
    testrun(b == kq->timer_index.ids[12]);
    testrun(OV_TIMER_INVALID == kq->timer_index.ids[13]);

    testrun(timer_unset_expect(loop, a1, &tag[1]));
    testrun(a2 == kq->timer_index.ids[10]);
    testrun(b == kq->timer_index.ids[11]);
    testrun(OV_TIMER_INVALID == kq->timer_index.ids[12]);
    testrun(timer_unset_expect(loop, b, &tag[3]));
    testrun(timer_unset_expect(loop, a2, &tag[2]));
    testrun(0 == kq->timer_count);

    /* 3. IDs of the last slots, pushed over the end of the index to its
     *    start: all moved back when the first is removed */
    uint32_t p = timer_id_with_home(62, 64, 0);
    uint32_t q = timer_id_with_home(62, 64, p);
    uint32_t r = timer_id_with_home(62, 64, q);
    uint32_t s = timer_id_with_home(0, 64, 0);

    testrun(timer_set_with_id(loop, p, &tag[1]));
    testrun(timer_set_with_id(loop, q, &tag[2]));
    testrun(timer_set_with_id(loop, r, &tag[3]));
    testrun(timer_set_with_id(loop, s, &tag[4]));
    testrun(p == kq->timer_index.ids[62]);
    testrun(q == kq->timer_index.ids[63]);
    testrun(r == kq->timer_index.ids[0]);
    testrun(s == kq->timer_index.ids[1]);

    testrun(timer_unset_expect(loop, p, &tag[1]));
    testrun(q == kq->timer_index.ids[62]);
    testrun(r == kq->timer_index.ids[63]);
    testrun(s == kq->timer_index.ids[0]);
    testrun(OV_TIMER_INVALID == kq->timer_index.ids[1]);

    testrun(timer_unset_expect(loop, s, &tag[4]));
    testrun(timer_unset_expect(loop, r, &tag[3]));
    testrun(timer_unset_expect(loop, q, &tag[2]));
    testrun(0 == kq->timer_count);

    /* 4. ... and IDs over the end of the index which are where they belong
     *    or as near as possible: none is moved */
    uint32_t q63 = timer_id_with_home(63, 64, 0);
    uint32_t r63 = timer_id_with_home(63, 64, q63);

    testrun(timer_set_with_id(loop, p, &tag[1]));
    testrun(timer_set_with_id(loop, q63, &tag[2]));
    testrun(timer_set_with_id(loop, r63, &tag[3]));
    testrun(timer_set_with_id(loop, s, &tag[4]));
    testrun(p == kq->timer_index.ids[62]);
    testrun(q63 == kq->timer_index.ids[63]);
    testrun(r63 == kq->timer_index.ids[0]);
    testrun(s == kq->timer_index.ids[1]);

    testrun(timer_unset_expect(loop, p, &tag[1]));
    testrun(OV_TIMER_INVALID == kq->timer_index.ids[62]);
    testrun(q63 == kq->timer_index.ids[63]);
    testrun(r63 == kq->timer_index.ids[0]);
    testrun(s == kq->timer_index.ids[1]);

    testrun(timer_unset_expect(loop, r63, &tag[3]));
    testrun(timer_unset_expect(loop, s, &tag[4]));
    testrun(timer_unset_expect(loop, q63, &tag[2]));
    testrun(0 == kq->timer_count);

    /* 5. The index grows with IDs in it which collide in the bigger one as
     *    well: each timer is found with its own data afterwards */
    uint32_t ids[33] = {0};

    ids[0] = 1;
    testrun(timer_set_with_id(loop, ids[0], &tag[0]));

    for (size_t i = 1; i < 33; i++) {

        testrun(64 == kq->timer_index.size);
        ids[i] = (uint32_t)(128 + i);
        testrun(timer_set_with_id(loop, ids[i], &tag[i]));
    }

    testrun(128 == kq->timer_index.size);
    testrun(33 == kq->timer_count);
    testrun(timer_index_home(1, 128) == timer_index_home(129, 128));

    for (size_t i = 0; i < 33; i++)
        testrun(timer_unset_expect(loop, ids[i], &tag[i]));

    testrun(0 == kq->timer_count);

    /* 6. IDs start again after the last one, and never are 0 or the ID of
     *    a timer which is set still */
    kq->last_timer_id = UINT32_MAX - 1;

    uint32_t last = loop->timer.set(loop, 3600ULL * 1000 * 1000, &tag[1],
                                    inc_timer_cb);
    uint32_t first = loop->timer.set(loop, 3600ULL * 1000 * 1000, &tag[2],
                                     inc_timer_cb);
    testrun(UINT32_MAX == last);
    testrun(1 == first);

    kq->last_timer_id = UINT32_MAX - 1;
    uint32_t next = loop->timer.set(loop, 3600ULL * 1000 * 1000, &tag[3],
                                    inc_timer_cb);
    testrun(2 == next);

    testrun(timer_unset_expect(loop, first, &tag[2]));
    testrun(timer_unset_expect(loop, last, &tag[1]));
    testrun(timer_unset_expect(loop, next, &tag[3]));

    /* 0 is no ID */
    testrun(kq->timer_index.size ==
            timer_index_find_slot_unsafe(kq, OV_TIMER_INVALID));

    /* None of the timers fired */
    for (size_t i = 0; i < 40; i++)
        testrun(0 == tag[i]);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_kqueue_timer_heap_removal(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 4,
                                                    .max.timers = 7});
    testrun(NULL != loop);
    KqueueLoop *kq = AS_KQUEUE_LOOP(loop);

    /* All of them are due. Pushed in this order none is moved:
     *
     *              10
     *        100        20
     *     110  120    30  40
     */
    const uint64_t due[7] = {10, 100, 20, 110, 120, 30, 40};
    const uint64_t base = ov_time_get_current_time_usecs() - 1000 * 1000;

    struct order_ctx ctx = {0};
    struct order_item items[7] = {0};
    uint32_t ids[7] = {0};

    for (size_t i = 0; i < 7; i++) {

        items[i] = (struct order_item){.ctx = &ctx, .rank = (size_t)due[i]};
        ids[i] = next_timer_id_unsafe(kq);

        testrun(timer_heap_push_unsafe(
            kq, (KqueueTimer){.id = ids[i],
                              .absolute_usec = base + due[i],
                              .userdata = &items[i],
                              .callback = order_timer_cb}));
        testrun(ids[i] == kq->timers[i].id);
    }

    /* Full: neither directly nor by the interface */
    testrun(!timer_heap_push_unsafe(
        kq, (KqueueTimer){.id = 4711,
                          .absolute_usec = base,
                          .userdata = &items[0],
                          .callback = order_timer_cb}));
    testrun(OV_TIMER_INVALID ==
            loop->timer.set(loop, 1000, &items[0], order_timer_cb));
    testrun(7 == kq->timer_count);

    /* 110 is removed, 40 takes its place and has to go up */
    void *ud = NULL;
    testrun(loop->timer.unset(loop, ids[3], &ud));
    testrun(&items[3] == ud);
    testrun(6 == kq->timer_count);
    testrun(ids[0] == kq->timers[0].id);
    testrun(ids[6] == kq->timers[1].id);
    testrun(ids[1] == kq->timers[3].id);

    /* 20 is removed, 30 takes its place and stays */
    testrun(loop->timer.unset(loop, ids[2], &ud));
    testrun(&items[2] == ud);
    testrun(5 == kq->timer_count);
    testrun(ids[5] == kq->timers[2].id);

    /* The last one is removed: nothing moves */
    testrun(ids[4] == kq->timers[4].id);
    testrun(loop->timer.unset(loop, ids[4], &ud));
    testrun(&items[4] == ud);
    testrun(4 == kq->timer_count);
    testrun(ids[0] == kq->timers[0].id);
    testrun(ids[6] == kq->timers[1].id);
    testrun(ids[5] == kq->timers[2].id);
    testrun(ids[1] == kq->timers[3].id);

    /* The first one is removed: 100 takes its place and has to go down */
    testrun(loop->timer.unset(loop, ids[0], &ud));
    testrun(&items[0] == ud);
    testrun(3 == kq->timer_count);
    testrun(ids[5] == kq->timers[0].id);

    /* What is left fires in the order of the deadlines, with one run */
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(3 == ctx.count);
    testrun(30 == ctx.order[0]);
    testrun(40 == ctx.order[1]);
    testrun(100 == ctx.order[2]);
    testrun(0 == kq->timer_count);

    for (size_t i = 0; i < 7; i++)
        testrun(timer_unset_expect(loop, ids[i], NULL));

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_kqueue_timeout_with_timers(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 4,
                                                    .max.timers = 8});
    testrun(NULL != loop);
    KqueueLoop *kq = AS_KQUEUE_LOOP(loop);

    size_t fired = 0;
    struct timespec ts = {.tv_sec = 99, .tv_nsec = 99};
    const uint64_t now = ov_time_get_current_time_usecs();

    /* A timer as far away as possible: set, and waited for in slices */
    uint32_t far = loop->timer.set(loop, UINT64_MAX - 1, &fired, inc_timer_cb);
    testrun(OV_TIMER_INVALID != far);
    testrun(UINT64_MAX == kq->timers[0].absolute_usec);

    testrun(calculate_timeout_unsafe(kq, now, OV_RUN_MAX, now, &ts));
    testrun((86400 == ts.tv_sec) && (0 == ts.tv_nsec));

    /* The time to wait is the one up to the next timer ... */
    uint32_t near = next_timer_id_unsafe(kq);
    testrun(timer_heap_push_unsafe(kq, (KqueueTimer){.id = near,
                                                     .absolute_usec = now + 300,
                                                     .userdata = &fired,
                                                     .callback = inc_timer_cb}));
    testrun(near == kq->timers[0].id);

    testrun(calculate_timeout_unsafe(kq, now, OV_RUN_MAX, now, &ts));
    testrun((0 == ts.tv_sec) && (300 * 1000 == ts.tv_nsec));

    /* ... or up to the end of the run, whatever is first */
    testrun(calculate_timeout_unsafe(kq, now, 500, now, &ts));
    testrun((0 == ts.tv_sec) && (300 * 1000 == ts.tv_nsec));

    testrun(calculate_timeout_unsafe(kq, now, 200, now, &ts));
    testrun((0 == ts.tv_sec) && (200 * 1000 == ts.tv_nsec));

    testrun(calculate_timeout_unsafe(kq, now, 500, now + 100, &ts));
    testrun((0 == ts.tv_sec) && (200 * 1000 == ts.tv_nsec));

    testrun(calculate_timeout_unsafe(kq, now, 250, now + 100, &ts));
    testrun((0 == ts.tv_sec) && (150 * 1000 == ts.tv_nsec));

    /* A timer which is due: no wait at all */
    testrun(calculate_timeout_unsafe(kq, now, OV_RUN_MAX, now + 300, &ts));
    testrun((0 == ts.tv_sec) && (0 == ts.tv_nsec));
    testrun(calculate_timeout_unsafe(kq, now, 5000, now + 301, &ts));
    testrun((0 == ts.tv_sec) && (0 == ts.tv_nsec));

    /* A clock which went back: nothing of the run is used up */
    testrun(calculate_timeout_unsafe(kq, now + 1000, 100, now, &ts));
    testrun((0 == ts.tv_sec) && (100 * 1000 == ts.tv_nsec));

    /* The timer which is due fires, the far one does not */
    usleep(1000);
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 == fired);
    testrun(1 == kq->timer_count);
    testrun(timer_unset_expect(loop, near, NULL));
    testrun(timer_unset_expect(loop, far, &fired));

    /* 0 is the shortest time possible, not "never" */
    uint32_t zero = loop->timer.set(loop, 0, &fired, inc_timer_cb);
    testrun(OV_TIMER_INVALID != zero);
    usleep(1000);
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(2 == fired);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct chain_kq {
    ov_event_loop *loop;
    size_t fired;
    uint32_t fired_ids[4];
    uint32_t unset_id; /* a timer unset by the callback */
    void *unset_data;
    bool stop;
    bool set_new; /* a timer set by the callback */
    uint32_t new_id;
    bool api_ok;
};

static bool chain_timer_cb(uint32_t id, void *data) {

    struct chain_kq *c = data;

    if (c->fired < 4)
        c->fired_ids[c->fired] = id;
    c->fired++;

    if (OV_TIMER_INVALID != c->unset_id) {

        void *ud = NULL;
        if (!c->loop->timer.unset(c->loop, c->unset_id, &ud) ||
            (ud != c->unset_data))
            c->api_ok = false;
        c->unset_id = OV_TIMER_INVALID;
    }

    if (c->set_new) {

        c->set_new = false;
        c->new_id = c->loop->timer.set(c->loop, 1, c, chain_timer_cb);
        if ((OV_TIMER_INVALID == c->new_id) || (id == c->new_id))
            c->api_ok = false;
    }

    if (c->stop) {

        c->stop = false;
        if (!c->loop->stop(c->loop))
            c->api_ok = false;
    }

    return true;
}

static int test_kqueue_timers_changed_by_timer_callbacks(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 4,
                                                    .max.timers = 8});
    testrun(NULL != loop);
    KqueueLoop *kq = AS_KQUEUE_LOOP(loop);

    /* 1. Two timers are due, the first unsets the second: it does not fire */
    struct chain_kq c = {.loop = loop, .api_ok = true};
    size_t other = 0;

    uint32_t t1 = loop->timer.set(loop, 1, &c, chain_timer_cb);
    uint32_t t2 = loop->timer.set(loop, 200, &other, inc_timer_cb);
    testrun(OV_TIMER_INVALID != t1);
    testrun(OV_TIMER_INVALID != t2);
    testrun(t1 == kq->timers[0].id);

    c.unset_id = t2;
    c.unset_data = &other;

    usleep(2000);
    for (size_t i = 0; i < 3; i++)
        testrun(loop->run(loop, OV_RUN_ONCE));

    testrun(c.api_ok);
    testrun(1 == c.fired);
    testrun(t1 == c.fired_ids[0]);
    testrun(0 == other);
    testrun(0 == kq->timer_count);

    /* 2. A timer set by a timer callback fires with a later round, not
     *    within the one which is run (no endless loop of timers) */
    c = (struct chain_kq){.loop = loop, .api_ok = true, .set_new = true};
    t1 = loop->timer.set(loop, 1, &c, chain_timer_cb);
    testrun(OV_TIMER_INVALID != t1);

    usleep(2000);
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(c.api_ok);
    testrun(1 == c.fired);
    testrun(1 == kq->timer_count);
    testrun(c.new_id == kq->timers[0].id);

    usleep(2000);
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(2 == c.fired);
    testrun(c.new_id == c.fired_ids[1]);
    testrun(0 == kq->timer_count);

    /* 3. Two timers are due, the first stops the loop: the second fires with
     *    the next run */
    c = (struct chain_kq){.loop = loop, .api_ok = true, .stop = true};
    t1 = loop->timer.set(loop, 1, &c, chain_timer_cb);
    t2 = loop->timer.set(loop, 200, &c, chain_timer_cb);
    testrun(OV_TIMER_INVALID != t1);
    testrun(OV_TIMER_INVALID != t2);

    usleep(2000);
    uint64_t start = ov_time_get_current_time_usecs();
    testrun(loop->run(loop, 5 * 1000 * 1000));
    testrun((ov_time_get_current_time_usecs() - start) < 1000 * 1000);

    testrun(c.api_ok);
    testrun(1 == c.fired);
    testrun(t1 == c.fired_ids[0]);
    testrun(!loop->is_running(loop));
    testrun(1 == kq->timer_count);

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(2 == c.fired);
    testrun(t2 == c.fired_ids[1]);
    testrun(0 == kq->timer_count);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      Other threads wait for a callback which runs
 *
 *      ------------------------------------------------------------------------
 */

struct slow_kq {
    atomic_int entered;
    atomic_int done;
    atomic_int calls;
};

static bool slow_timer_cb(uint32_t id, void *data) {

    (void)id;
    struct slow_kq *s = data;
    atomic_store(&s->entered, 1);
    usleep(30 * 1000);
    atomic_store(&s->done, 1);
    return true;
}

static bool slow_socket_cb(int fd, uint8_t events, void *data) {

    (void)events;
    struct slow_kq *s = data;
    char c = 0;

    atomic_fetch_add(&s->calls, 1);
    atomic_store(&s->entered, 1);
    usleep(30 * 1000);
    if (1 == read(fd, &c, 1))
        atomic_store(&s->done, 1);
    return true;
}

static int test_kqueue_other_thread_waits_for_callback(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 16,
                                                    .max.timers = 8});
    testrun(NULL != loop);
    KqueueLoop *kq = AS_KQUEUE_LOOP(loop);

    struct kq_loop_thread lt = {.loop = loop, .max_usec = OV_RUN_MAX};
    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, run_kq_thread, &lt));

    while (!loop->is_running(loop))
        usleep(500);

    /* 1. A timer is unset while its callback runs: the unset returns when
     *    the callback is done */
    struct slow_kq st = {0};
    uint32_t id = loop->timer.set(loop, 1000, &st, slow_timer_cb);
    testrun(OV_TIMER_INVALID != id);

    for (size_t i = 0; (i < 5000) && (0 == atomic_load(&st.entered)); i++)
        usleep(200);
    testrun(1 == atomic_load(&st.entered));

    void *ud = &st;
    testrun(loop->timer.unset(loop, id, &ud));
    testrun(1 == atomic_load(&st.done));
    testrun(NULL == ud);

    /* 2. A socket is set again while its callback runs: the set returns
     *    when the callback is done, and the new callback is the one called
     *    from then on */
    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

    struct slow_kq ss = {0};
    atomic_int hits = 0;

    testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, &ss,
                               slow_socket_cb));
    testrun(1 == write(sv[1], "1", 1));

    for (size_t i = 0; (i < 5000) && (0 == atomic_load(&ss.entered)); i++)
        usleep(200);
    testrun(1 == atomic_load(&ss.entered));

    testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, &hits,
                               atomic_read_cb));
    testrun(1 == atomic_load(&ss.done));
    testrun(1 == atomic_load(&ss.calls));
    testrun(&hits == kq->sockets[sv[0]].data);
    testrun(1 == kq->active_sockets);

    testrun(1 == write(sv[1], "2", 1));

    for (size_t i = 0; (i < 5000) && (0 == atomic_load(&hits)); i++)
        usleep(200);
    testrun(1 == atomic_load(&hits));
    testrun(1 == atomic_load(&ss.calls));

    testrun(loop->callback.unset(loop, sv[0], &ud));
    testrun(&hits == ud);

    testrun(loop->stop(loop));
    testrun(0 == pthread_join(thread, NULL));
    testrun(lt.result);

    close(sv[0]);
    close(sv[1]);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct eof_kq {
    ov_event_loop *loop;
    int calls;
    int again_calls;
    bool unset;     /* unsets itself when the peer is gone */
    bool set_again; /* sets another callback for itself then */
    bool api_ok;
};

static bool eof_again_cb(int fd, uint8_t events, void *data) {

    (void)fd;
    struct eof_kq *e = data;
    if (events & OV_EVENT_IO_CLOSE)
        e->again_calls++;
    return true;
}

static bool eof_kq_cb(int fd, uint8_t events, void *data) {

    struct eof_kq *e = data;
    void *ud = NULL;
    e->calls++;

    if (!(events & OV_EVENT_IO_CLOSE))
        return true;

    if (e->unset &&
        (!e->loop->callback.unset(e->loop, fd, &ud) || (ud != e)))
        e->api_ok = false;

    if (e->set_again &&
        !e->loop->callback.set(e->loop, fd,
                               OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, e,
                               eof_again_cb))
        e->api_ok = false;

    return true;
}

static int test_kqueue_callback_changes_socket_at_hangup(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 16,
                                                    .max.timers = 4});
    testrun(NULL != loop);
    KqueueLoop *kq = AS_KQUEUE_LOOP(loop);

    /* A socket which stays registered all the time */
    int keep[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, keep));
    struct rec_kq rk = {.loop = loop, .read_max = 8};
    testrun(loop->callback.set(loop, keep[0], OV_EVENT_IO_IN, &rk, rec_kq_cb));

    /* 1. The callback unsets its socket when the peer is gone: the loop
     *    does not release it once more */
    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

    struct eof_kq e = {.loop = loop, .unset = true, .api_ok = true};
    testrun(loop->callback.set(loop, sv[0],
                               OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, &e,
                               eof_kq_cb));
    testrun(2 == kq->active_sockets);
    close(sv[1]);

    for (size_t i = 0; i < 5; i++)
        testrun(loop->run(loop, OV_RUN_ONCE));

    testrun(e.api_ok);
    testrun(1 == e.calls);
    testrun(-1 == kq->sockets[sv[0]].fd);
    testrun(1 == kq->active_sockets);
    testrun(keep[0] == kq->sockets[keep[0]].fd);
    close(sv[0]);

    /* 2. The callback sets another callback for its socket when the peer
     *    is gone: this registration is not released by the loop, but
     *    called and released for the hangup itself */
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

    e = (struct eof_kq){.loop = loop, .set_again = true, .api_ok = true};
    testrun(loop->callback.set(loop, sv[0],
                               OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, &e,
                               eof_kq_cb));
    close(sv[1]);

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(e.api_ok);
    testrun(1 == e.calls);
    testrun(0 == e.again_calls);
    testrun(sv[0] == kq->sockets[sv[0]].fd);
    testrun(eof_again_cb == kq->sockets[sv[0]].callback);
    testrun(2 == kq->active_sockets);

    for (size_t i = 0; i < 5; i++)
        testrun(loop->run(loop, OV_RUN_ONCE));

    testrun(1 == e.calls);
    testrun(1 == e.again_calls);
    testrun(-1 == kq->sockets[sv[0]].fd);
    testrun(1 == kq->active_sockets);
    close(sv[0]);

    /* The other socket is served still */
    testrun(1 == write(keep[1], "k", 1));
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 == rk.calls);
    testrun((1 == rk.bytes) && ('k' == rk.buf[0]));

    testrun(loop->callback.unset(loop, keep[0], NULL));
    close(keep[0]);
    close(keep[1]);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Changes the limit of open files of the process, and sets it back.
 * Returns 0, or the number of the check which failed. */
static int kq_check_no_file_allowed(void) {

    struct rlimit limit = {0};

    if (0 != getrlimit(RLIMIT_NOFILE, &limit))
        return 1;

    const rlim_t soft = limit.rlim_cur;

    /* No file at all: no socket to serve, a config which is not supported */
    limit.rlim_cur = 0;
    if (0 != setrlimit(RLIMIT_NOFILE, &limit))
        return 2;

    ov_event_loop *none = ov_event_loop_kqueue(
        (ov_event_loop_config){.max.sockets = 16, .max.timers = 16});

    /* Some files, all of them in use: there is no kqueue */
    limit.rlim_cur = 3;
    if (0 != setrlimit(RLIMIT_NOFILE, &limit))
        return 3;

    KqueueLoop on_stack;
    memset(&on_stack, 0xff, sizeof(on_stack));

    ov_event_loop *no_kqueue = ov_event_loop_kqueue(
        (ov_event_loop_config){.max.sockets = 16, .max.timers = 16});
    bool initialized = kqueue_loop_init(
        &on_stack, (ov_event_loop_config){.max.sockets = 16, .max.timers = 16});

    limit.rlim_cur = soft;
    if (0 != setrlimit(RLIMIT_NOFILE, &limit))
        return 4;

    if (NULL != none)
        return 5;

    if (NULL != no_kqueue)
        return 6;

    /* What is left of a loop which was not initialized is no loop, and holds
     * nothing */
    if (initialized)
        return 7;

    if ((-1 != atomic_load(&on_stack.kq)) || on_stack.lock_initialized ||
        (NULL != on_stack.sockets) || (NULL != on_stack.timers) ||
        (NULL != AS_KQUEUE_LOOP(&on_stack)))
        return 8;

    /* With files allowed again there is a loop, with the next free file */
    int probe = open("/dev/null", O_RDONLY);
    if (0 > probe)
        return 9;
    close(probe);

    ov_event_loop *loop = ov_event_loop_kqueue(
        (ov_event_loop_config){.max.sockets = 16, .max.timers = 16});

    if (NULL == loop)
        return 10;

    if (probe != atomic_load(&AS_KQUEUE_LOOP(loop)->kq))
        return 11;

    if (NULL != ov_event_loop_free(loop))
        return 12;

    return 0;
}

static int test_kqueue_init_without_files(void) {

    /* (Not within a process of its own: a fork() within this file changes
     * what a coverage build of clang records for all of it.) */
    int failed = kq_check_no_file_allowed();

    if (0 != failed)
        fprintf(stderr, "init without files: check %i failed\n", failed);

    testrun(0 == failed);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A timer with an absolute deadline: set as each one is, then moved */
static uint32_t kqueue_set_at(ov_event_loop *self, uint64_t absolute_usec,
                              void *data,
                              bool (*callback)(uint32_t id, void *data)) {

    KqueueLoop *loop = AS_KQUEUE_LOOP(self);
    if (!loop)
        return OV_TIMER_INVALID;

    uint32_t id = self->timer.set(self, 3600ULL * 1000 * 1000, data, callback);
    if (OV_TIMER_INVALID == id)
        return id;

    pthread_mutex_lock(&loop->lock);

    size_t slot = timer_index_find_slot_unsafe(loop, id);

    if (slot < loop->timer_index.size) {

        size_t pos = loop->timer_index.pos[slot];

        if (pos < loop->timer_count) {

            loop->timers[pos].absolute_usec = absolute_usec;
            timer_heap_sift_up_unsafe(loop, pos);

            slot = timer_index_find_slot_unsafe(loop, id);
            if (slot < loop->timer_index.size)
                timer_heap_sift_down_unsafe(loop, loop->timer_index.pos[slot]);
        }
    }

    pthread_mutex_unlock(&loop->lock);
    return id;
}

/*----------------------------------------------------------------------------*/

int test_kqueue_timer_model(void) {

    /* The heap and the index of the timers against a model, see
     * ov_event_loop_test_timer_model: with ids from the start, and with
     * ids which wrap around within the run */

    for (size_t n = 0; n < 2; n++) {

        ov_event_loop *loop = ov_event_loop_kqueue(
            (ov_event_loop_config){.max.sockets = 32, .max.timers = 64});
        testrun(loop);
        KqueueLoop *kq = AS_KQUEUE_LOOP(loop);
        testrun(kq);

        if (1 == n)
            kq->last_timer_id = UINT32_MAX - 1000;

        testrun(ov_event_loop_test_timer_model(loop, 64, kqueue_set_at));
        testrun(0 == kq->timer_count);

        // wrapped (0 is no id)
        if (1 == n)
            testrun(kq->last_timer_id < UINT32_MAX - 1000);

        testrun(NULL == ov_event_loop_free(loop));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_event_loop *kq_eval_once(size_t *count, ov_event_loop *loop) {

    (*count)++;
    return loop;
}

static bool clobber_errno_eintr_cb(uint32_t id, void *data) {

    (void)id;
    atomic_fetch_add((atomic_int *)data, 1);
    errno = EINTR;
    return true;
}

struct clobber_ebadf_ctx {
    ov_event_loop *loop;
    atomic_int hits;
    atomic_bool active;
};

static bool clobber_errno_ebadf_cb(uint32_t id, void *data) {

    (void)id;
    struct clobber_ebadf_ctx *ctx = data;
    atomic_fetch_add(&ctx->hits, 1);
    if (atomic_load(&ctx->active))
        ctx->loop->timer.set(ctx->loop, 1000, ctx, clobber_errno_ebadf_cb);
    errno = EBADF;
    return true;
}

static int test_kqueue_errno_and_macro_safety(void) {

    /* 1. AS_KQUEUE_LOOP(x) evaluates its argument exactly once */
    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 16,
                                                    .max.timers = 16});
    testrun(NULL != loop);

    size_t evals = 0;
    KqueueLoop *kq = AS_KQUEUE_LOOP(kq_eval_once(&evals, loop));
    testrun(NULL != kq);
    testrun(1 == evals);

    evals = 0;
    testrun(NULL == AS_KQUEUE_LOOP(kq_eval_once(&evals, NULL)));
    testrun(1 == evals);

    /* 2. EBADF from kevent() is preserved even if a due timer callback
     *    overwrites errno with EINTR */
    atomic_int eintr_hits = 0;
    uint64_t now = ov_time_get_current_time_usecs();
    testrun(OV_TIMER_INVALID !=
            kqueue_set_at(loop, (now > 1000) ? (now - 1000) : 0, &eintr_hits,
                          clobber_errno_eintr_cb));

    int kq_fd = atomic_load(&kq->kq);
    testrun(0 <= kq_fd);
    testrun(0 == close(kq_fd));

    testrun(!loop->run(loop, OV_RUN_ONCE));
    testrun(1 == atomic_load(&eintr_hits));
    testrun(!loop->is_running(loop));

    atomic_store(&kq->kq, -1);
    testrun(NULL == ov_event_loop_free(loop));

    /* 3. EINTR on kevent() is not turned into a fatal error when a timer
     *    callback clobbers errno to EBADF */
    struct sigaction old = {0};
    struct sigaction act = {.sa_handler = kq_noop_sig, .sa_flags = 0};
    sigemptyset(&act.sa_mask);
    testrun(0 == sigaction(SIGUSR1, &act, &old));

    loop = ov_event_loop_kqueue(
        (ov_event_loop_config){.max.sockets = 16, .max.timers = 16});
    testrun(NULL != loop);

    struct clobber_ebadf_ctx ctx = {.loop = loop};
    atomic_init(&ctx.hits, 0);
    atomic_init(&ctx.active, true);
    testrun(OV_TIMER_INVALID !=
            loop->timer.set(loop, 1000, &ctx, clobber_errno_ebadf_cb));

    struct kq_loop_thread lt = {.loop = loop, .max_usec = 250 * 1000};
    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, run_kq_thread, &lt));

    while (!loop->is_running(loop))
        usleep(500);

    for (size_t i = 0; i < 15; i++) {
        usleep(5000);
        if (!loop->is_running(loop))
            break;
        (void)pthread_kill(thread, SIGUSR1);
    }

    atomic_store(&ctx.active, false);
    testrun(0 == pthread_join(thread, NULL));
    testrun(lt.result);
    testrun(0 < atomic_load(&ctx.hits));

    testrun(NULL == ov_event_loop_free(loop));
    testrun(0 == sigaction(SIGUSR1, &old, NULL));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_kqueue_run_once_stop_halts_batch(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 16,
                                                    .max.timers = 8});
    testrun(NULL != loop);
    KqueueLoop *kq = AS_KQUEUE_LOOP(loop);

    /* 1. Two sockets ready in OV_RUN_ONCE: first calls stop(), second waits
     *    for the next run */
    struct pair_kq p = {0};
    int peers[2] = {-1, -1};
    testrun(pair_kq_open(&p, loop, PAIR_STOP, peers));

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(p.api_ok);
    testrun(1 == p.first_calls);
    testrun(!loop->is_running(loop));

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(p.api_ok);
    testrun(2 == p.first_calls);
    testrun(p.first_fds[0] != p.first_fds[1]);
    testrun(!loop->is_running(loop));
    pair_kq_close(&p, peers);

    /* 2. Two timers due in OV_RUN_ONCE: first calls stop(), second waits for
     *    the next run */
    struct chain_kq c = {.loop = loop, .api_ok = true, .stop = true};
    uint32_t t1 = loop->timer.set(loop, 1, &c, chain_timer_cb);
    uint32_t t2 = loop->timer.set(loop, 200, &c, chain_timer_cb);
    testrun(OV_TIMER_INVALID != t1);
    testrun(OV_TIMER_INVALID != t2);

    usleep(2000);
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(c.api_ok);
    testrun(1 == c.fired);
    testrun(t1 == c.fired_ids[0]);
    testrun(!loop->is_running(loop));
    testrun(1 == kq->timer_count);

    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(2 == c.fired);
    testrun(t2 == c.fired_ids[1]);
    testrun(!loop->is_running(loop));
    testrun(0 == kq->timer_count);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_kqueue_modify_failure_preserves_registration(void) {

    ov_event_loop *loop =
        ov_event_loop_kqueue((ov_event_loop_config){.max.sockets = 16,
                                                    .max.timers = 8});
    testrun(NULL != loop);
    KqueueLoop *kq = AS_KQUEUE_LOOP(loop);

    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sv));

    struct rec_kq orig = {.loop = loop, .read_max = 8};
    struct rec_kq other = {.loop = loop, .read_max = 8};

    testrun(loop->callback.set(loop, sv[0], OV_EVENT_IO_IN, &orig, rec_kq_cb));
    uintptr_t orig_gen = kq->sockets[sv[0]].generation;
    testrun(1 == kq->active_sockets);

    /* 1. Replacing IO_IN with IO_IN | IO_OUT where EVFILT_WRITE fails:
     *    original IO_IN registration must remain active and working */
    g_fail_add_fd = sv[0];
    g_fail_add_filter = EVFILT_WRITE;
    testrun(!loop->callback.set(loop, sv[0], OV_EVENT_IO_IN | OV_EVENT_IO_OUT,
                                &other, rec_kq_cb));
    testrun(1 == kq->active_sockets);
    testrun(sv[0] == kq->sockets[sv[0]].fd);
    testrun(OV_EVENT_IO_IN == kq->sockets[sv[0]].events);
    testrun(kq->sockets[sv[0]].has_read);
    testrun(!kq->sockets[sv[0]].has_write);
    testrun(&orig == kq->sockets[sv[0]].data);
    testrun(orig_gen == kq->sockets[sv[0]].generation);

    testrun(1 == write(sv[1], "a", 1));
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(1 == orig.calls);
    testrun((1 == orig.bytes) && ('a' == orig.buf[0]));
    testrun(0 == other.calls);

    /* 2. Replacing IO_IN with IO_OUT where EVFILT_WRITE fails:
     *    original IO_IN registration must remain active */
    g_fail_add_fd = sv[0];
    g_fail_add_filter = EVFILT_WRITE;
    testrun(!loop->callback.set(loop, sv[0], OV_EVENT_IO_OUT, &other,
                                rec_kq_cb));
    testrun(1 == kq->active_sockets);
    testrun(sv[0] == kq->sockets[sv[0]].fd);
    testrun(OV_EVENT_IO_IN == kq->sockets[sv[0]].events);
    testrun(kq->sockets[sv[0]].has_read);
    testrun(!kq->sockets[sv[0]].has_write);
    testrun(&orig == kq->sockets[sv[0]].data);

    testrun(1 == write(sv[1], "b", 1));
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(2 == orig.calls);
    testrun((2 == orig.bytes) && ('b' == orig.buf[1]));

    /* 3. Replacing IO_IN with IO_CLOSE (edge-triggered mode change) where
     *    EVFILT_READ fails: level-triggered IO_IN must be restored */
    g_fail_add_fd = sv[0];
    g_fail_add_filter = EVFILT_READ;
    testrun(!loop->callback.set(loop, sv[0], OV_EVENT_IO_CLOSE, &other,
                                rec_kq_cb));
    testrun(1 == kq->active_sockets);
    testrun(sv[0] == kq->sockets[sv[0]].fd);
    testrun(OV_EVENT_IO_IN == kq->sockets[sv[0]].events);
    testrun(kq->sockets[sv[0]].has_read);
    testrun(&orig == kq->sockets[sv[0]].data);

    testrun(1 == write(sv[1], "c", 1));
    testrun(loop->run(loop, OV_RUN_ONCE));
    testrun(3 == orig.calls);
    testrun((3 == orig.bytes) && ('c' == orig.buf[2]));

    testrun(loop->callback.unset(loop, sv[0], NULL));
    close(sv[0]);
    close(sv[1]);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_event_loop_kqueue_init);
    testrun_test(test_kqueue_timeout_calculation);
    testrun_test(test_kqueue_timer_heap_and_ids);
    testrun_test(test_kqueue_wakeup_from_other_thread);
    testrun_test(test_kqueue_unset_of_ready_socket);
    testrun_test(test_kqueue_one_run_at_a_time);
    testrun_test(test_kqueue_run_once_dispatches);
    testrun_test(test_kqueue_run_once_fires_expired_timer);
    testrun_test(test_kqueue_eintr_does_not_stop_loop);
    testrun_test(test_kqueue_hangup_and_eof_with_buffered_data);
    testrun_test(test_kqueue_socket_capacity_and_filters);
    testrun_test(test_kqueue_closed_fd_no_spin);
    testrun_test(test_kqueue_rejects_foreign_loop_and_bad_arguments);
    testrun_test(test_kqueue_without_kqueue_handle);
    testrun_test(test_kqueue_socket_table);
    testrun_test(test_kqueue_ignores_events_of_unknown_idents);
    testrun_test(test_kqueue_callbacks_change_registrations);
    testrun_test(test_kqueue_close_only_and_write_hangup);

    testrun_test(test_kqueue_set_again_close_only_to_in);
    testrun_test(test_kqueue_set_again_in_to_close_only);

    testrun_test(test_kqueue_timer_ids_which_collide);
    testrun_test(test_kqueue_timer_heap_removal);
    testrun_test(test_kqueue_timeout_with_timers);
    testrun_test(test_kqueue_timers_changed_by_timer_callbacks);
    testrun_test(test_kqueue_other_thread_waits_for_callback);
    testrun_test(test_kqueue_callback_changes_socket_at_hangup);
    testrun_test(test_kqueue_init_without_files);
    testrun_test(test_kqueue_timer_model);
    testrun_test(test_kqueue_errno_and_macro_safety);
    testrun_test(test_kqueue_run_once_stop_halts_batch);
    testrun_test(test_kqueue_modify_failure_preserves_registration);

    OV_EVENT_LOOP_PERFORM_INTERFACE_TESTS(ov_event_loop_kqueue);
    testrun_test(test_impl_event_loop_half_close);

    return testrun_counter;
}

testrun_run(all_tests);

#else

int all_tests(void) {

    testrun_init();
    return testrun_counter;
}

testrun_run(all_tests);

#endif /* kqueue platforms */
