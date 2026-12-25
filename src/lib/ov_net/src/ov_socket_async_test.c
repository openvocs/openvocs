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
        @file           ov_socket_async_test.c
        @author         Spacecomms GmbH

        @date           2026-12-11

        @ingroup        ov_socket

        @brief          Unit tests for ov_socket_async and non-blocking
                        numeric socket helpers.

        ------------------------------------------------------------------------
*/
#include <netdb.h>
#include <string.h>
#include <unistd.h>

/* getaddrinfo() hook for the free/detach race test: hosts named
 * "uaf-slow.invalid" / "uaf-fast.invalid" block 300 ms / 30 ms and fail,
 * every other host goes to the real resolver. */
static int test_getaddrinfo(const char *host, const char *service,
                            const struct addrinfo *hints,
                            struct addrinfo **res) {

    if (host && (0 == strncmp(host, "uaf-", 4))) {
        *res = NULL;
        usleep((0 == strncmp(host, "uaf-slow", 8)) ? 300 * 1000 : 30 * 1000);
        return EAI_NONAME;
    }
    return getaddrinfo(host, service, hints, res);
}

#define getaddrinfo test_getaddrinfo
#include "ov_socket_async.c"
#undef getaddrinfo

#include <ov_arch/testrun.h>

/*----------------------------------------------------------------------------*/

typedef struct {
    bool called;
    bool ok;
    char ip[OV_HOST_NAME_MAX];
    uint16_t port;
    int socket;
    ov_socket_error err;
    int cancelled;
    pthread_t cb_thread;
} AsyncTestCtx;

static void on_resolve(void *userdata, bool ok,
                       const struct sockaddr_storage *addr, socklen_t addrlen,
                       const char *ip, uint16_t port, ov_socket_error err) {

    AsyncTestCtx *ctx = userdata;
    ctx->called = true;
    ctx->ok = ok;
    ctx->port = port;
    ctx->err = err;
    ctx->cb_thread = pthread_self();

    if (ok && ip && addr && addrlen > 0) {
        snprintf(ctx->ip, sizeof(ctx->ip), "%s", ip);
    }
}

static void on_connect(void *userdata, int sock, ov_socket_error err) {

    AsyncTestCtx *ctx = userdata;
    ctx->called = true;
    ctx->socket = sock;
    ctx->err = err;
    ctx->cb_thread = pthread_self();
}

static void on_cancel(void *userdata) {

    AsyncTestCtx *ctx = userdata;
    ctx->cancelled++;
}

/*----------------------------------------------------------------------------*/

static int test_ov_socket_resolve_numeric(void) {

    struct sockaddr_storage sa = {0};
    socklen_t len = 0;
    char ip[OV_HOST_NAME_MAX] = {0};

    testrun(!ov_socket_resolve_numeric(NULL, 80, &sa, &len, ip, sizeof(ip)));
    testrun(!ov_socket_resolve_numeric("", 80, &sa, &len, ip, sizeof(ip)));
    testrun(
        !ov_socket_resolve_numeric("localhost", 80, &sa, &len, ip, sizeof(ip)));
    testrun(!ov_socket_resolve_numeric("example.com", 80, &sa, &len, ip,
                                       sizeof(ip)));

    testrun(ov_socket_resolve_numeric("127.0.0.1", 5060, &sa, &len, ip,
                                      sizeof(ip)));
    testrun(AF_INET == sa.ss_family);
    testrun(sizeof(struct sockaddr_in) == len);
    testrun(0 == strcmp(ip, "127.0.0.1"));
    testrun(5060 == ntohs(((struct sockaddr_in *)&sa)->sin_port));

    testrun(ov_socket_resolve_numeric("[::1]", 5061, &sa, &len, ip,
                                      sizeof(ip)));
    testrun(AF_INET6 == sa.ss_family);
    testrun(sizeof(struct sockaddr_in6) == len);
    testrun(0 == strcmp(ip, "::1"));
    testrun(5061 == ntohs(((struct sockaddr_in6 *)&sa)->sin6_port));

    testrun(
        ov_socket_resolve_numeric("2001:0db8::0001", 443, &sa, &len, ip,
                                  sizeof(ip)));
    testrun(0 == strcmp(ip, "2001:db8::1"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_socket_connect_nonblocking_literal(void) {

    bool in_progress = false;
    ov_socket_error err = {0};

    // Hostname rejected without DNS lookup
    int fd = ov_socket_connect_nonblocking_literal(
        (ov_socket_configuration){
            .host = "localhost", .port = 80, .type = TCP},
        &in_progress, &err);
    testrun(fd < 0);
    testrun(EAI_NONAME == err.gai);

    // Invalid transport rejected
    fd = ov_socket_connect_nonblocking_literal(
        (ov_socket_configuration){
            .host = "127.0.0.1", .port = 80, .type = LOCAL},
        &in_progress, &err);
    testrun(fd < 0);
    testrun(EINVAL == err.err);

    // Loopback TCP listener + non-blocking numeric literal connect
    ov_socket_configuration srv_cfg = {.host = "127.0.0.1", .type = TCP};
    int server = ov_socket_open_server(&srv_cfg);
    testrun(server >= 0);

    fd = ov_socket_connect_nonblocking_literal(srv_cfg, &in_progress, &err);
    testrun(fd >= 0);

    if (in_progress) {
        struct pollfd pfd = {.fd = fd, .events = POLLOUT};
        testrun(1 == poll(&pfd, 1, 1000));
        int so_err = -1;
        socklen_t slen = sizeof(so_err);
        testrun(0 == getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &slen));
        testrun(0 == so_err);
    }

    close(fd);
    close(server);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The answer to a datagram nobody took is taken once */
static int test_ov_socket_take_error(void) {

    testrun(EBADF == ov_socket_take_error(-1));

    struct sockaddr_in sa = {.sin_family = AF_INET,
                             .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof(sa);
    int closed = socket(AF_INET, SOCK_DGRAM, 0);
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    testrun((-1 != closed) && (-1 != fd));
    testrun(0 == bind(closed, (struct sockaddr *)&sa, len));
    testrun(0 == getsockname(closed, (struct sockaddr *)&sa, &len));
    testrun(0 == connect(fd, (struct sockaddr *)&sa, len));
    testrun(0 == ov_socket_take_error(fd));
    testrun(0 == close(closed));

    testrun(1 == send(fd, "x", 1, 0));
    int error = 0;
    for (int i = 0; (i < 100) && (0 == error); i++) {
        usleep(10000);
        error = ov_socket_take_error(fd);
    }
    testrun(ECONNREFUSED == error);
    testrun(0 == ov_socket_take_error(fd));
    testrun(0 == close(fd));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_socket_async_resolve(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 64, .max.timers = 32});
    testrun(loop);

    testrun(NULL == ov_socket_async_create(NULL, 16, 1));

    ov_socket_async *async = ov_socket_async_create(loop, 8, 1);
    testrun(async);
    testrun(0 == ov_socket_async_pending(async));

    // Invalid inputs
    testrun(!ov_socket_async_resolve(NULL, "127.0.0.1", 80, TCP, AF_UNSPEC,
                                     NULL, on_resolve, NULL));
    testrun(!ov_socket_async_resolve(async, NULL, 80, TCP, AF_UNSPEC, NULL,
                                     on_resolve, NULL));
    testrun(!ov_socket_async_resolve(async, "", 80, TCP, AF_UNSPEC, NULL,
                                     on_resolve, NULL));
    testrun(!ov_socket_async_resolve(async, "127.0.0.1", 80, TCP, AF_UNSPEC,
                                     NULL, NULL, NULL));

    // Async resolve of numeric literal
    AsyncTestCtx ctx = {.socket = -1};
    testrun(ov_socket_async_resolve(async, "127.0.0.1", 5060, UDP, AF_INET,
                                    &ctx, on_resolve, on_cancel));

    for (size_t i = 0; (i < 200) && !ctx.called; i++)
        loop->run(loop, 10 * 1000);

    testrun(ctx.called);
    testrun(ctx.ok);
    testrun(0 == strcmp(ctx.ip, "127.0.0.1"));
    testrun(5060 == ctx.port);
    testrun(pthread_equal(pthread_self(), ctx.cb_thread));
    testrun(0 == ctx.cancelled);
    testrun(0 == ov_socket_async_pending(async));

    // Async resolve of "localhost"
    ctx = (AsyncTestCtx){.socket = -1};
    testrun(ov_socket_async_resolve(async, "localhost", 8080, TCP, AF_INET,
                                    &ctx, on_resolve, on_cancel));

    for (size_t i = 0; (i < 200) && !ctx.called; i++)
        loop->run(loop, 10 * 1000);

    testrun(ctx.called);
    testrun(ctx.ok);
    testrun((0 == strcmp(ctx.ip, "127.0.0.1")) || (0 == strcmp(ctx.ip, "::1")));
    testrun(8080 == ctx.port);
    testrun(pthread_equal(pthread_self(), ctx.cb_thread));

    testrun(NULL == ov_socket_async_free(async));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_socket_async_connect(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 64, .max.timers = 32});
    testrun(loop);

    ov_socket_async *async = ov_socket_async_create(loop, 8, 1);
    testrun(async);

    ov_socket_configuration srv_cfg = {.host = "127.0.0.1", .type = TCP};
    int server = ov_socket_open_server(&srv_cfg);
    testrun(server >= 0);

    AsyncTestCtx ctx = {.socket = -1};
    testrun(ov_socket_async_connect(async, srv_cfg, 1000, &ctx, on_connect,
                                    on_cancel));

    for (size_t i = 0; (i < 200) && !ctx.called; i++)
        loop->run(loop, 10 * 1000);

    testrun(ctx.called);
    testrun(ctx.socket >= 0);
    testrun(pthread_equal(pthread_self(), ctx.cb_thread));
    close(ctx.socket);
    close(server);

    // Connecting to closed port fails cleanly on loop thread
    ctx = (AsyncTestCtx){.socket = -1};
    testrun(ov_socket_async_connect(async, srv_cfg, 500, &ctx, on_connect,
                                    on_cancel));

    for (size_t i = 0; (i < 200) && !ctx.called; i++)
        loop->run(loop, 10 * 1000);

    testrun(ctx.called);
    testrun(ctx.socket < 0);
    testrun(0 == ov_socket_async_pending(async));

    // Verify clean free with pending/in-flight requests (no leaks or crashes)
    AsyncTestCtx cancel_ctx = {.socket = -1};
    testrun(ov_socket_async_resolve(async, "127.0.0.1", 80, TCP, AF_INET,
                                    &cancel_ctx, on_resolve, on_cancel));
    testrun(NULL == ov_socket_async_free(async));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct {
    ov_socket_async *async;
    bool called;
    size_t pending_in_callback;
    ov_socket_async *freed;
} FreeInCallbackCtx;

static void free_on_resolve(void *userdata, bool ok,
                            const struct sockaddr_storage *addr,
                            socklen_t addrlen, const char *ip, uint16_t port,
                            ov_socket_error err) {

    (void)ok;
    (void)addr;
    (void)addrlen;
    (void)ip;
    (void)port;
    (void)err;

    FreeInCallbackCtx *ctx = userdata;
    ctx->called = true;
    ctx->pending_in_callback = ov_socket_async_pending(ctx->async);
    ctx->freed = ov_socket_async_free(ctx->async);
}

static void free_on_connect(void *userdata, int sock, ov_socket_error err) {

    (void)err;

    if (sock >= 0)
        close(sock);

    FreeInCallbackCtx *ctx = userdata;
    ctx->called = true;
    ctx->pending_in_callback = ov_socket_async_pending(ctx->async);
    ctx->freed = ov_socket_async_free(ctx->async);
}

/*----------------------------------------------------------------------------*/

static int check_free_within_callback(void) {

    /* The handle is freed within the callback of one of its requests: the
     * request was released (pending counted down, at the freed handle)
     * when the callback returned. It is released before the callback now,
     * which is to be seen at the count within the callback. */

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 64, .max.timers = 32});
    testrun(loop);

    // resolve

    ov_socket_async *async = ov_socket_async_create(loop, 8, 1);
    testrun(async);

    FreeInCallbackCtx ctx = {.async = async, .freed = async};
    testrun(ov_socket_async_resolve(async, "127.0.0.1", 5060, UDP, AF_INET,
                                    &ctx, free_on_resolve, NULL));
    testrun(1 == ov_socket_async_pending(async));

    for (size_t i = 0; (i < 200) && !ctx.called; i++)
        loop->run(loop, 10 * 1000);

    testrun(ctx.called);
    testrun(0 == ctx.pending_in_callback);
    testrun(NULL == ctx.freed);

    // the loop is not called for the handle any more
    loop->run(loop, 10 * 1000);

    // connect, to a port nobody listens at

    int listener = socket(AF_INET, SOCK_STREAM, 0);
    testrun(listener >= 0);
    struct sockaddr_in sin = {.sin_family = AF_INET,
                              .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof(sin);
    testrun(0 == bind(listener, (struct sockaddr *)&sin, len));
    testrun(0 == getsockname(listener, (struct sockaddr *)&sin, &len));

    async = ov_socket_async_create(loop, 8, 1);
    testrun(async);

    ov_socket_configuration config = {.type = TCP, .port = ntohs(sin.sin_port)};
    snprintf(config.host, sizeof(config.host), "127.0.0.1");

    ctx = (FreeInCallbackCtx){.async = async, .freed = async};
    testrun(ov_socket_async_connect(async, config, 500, &ctx, free_on_connect,
                                    NULL));

    for (size_t i = 0; (i < 400) && !ctx.called; i++)
        loop->run(loop, 10 * 1000);

    testrun(ctx.called);
    testrun(0 == ctx.pending_in_callback);
    testrun(NULL == ctx.freed);

    loop->run(loop, 10 * 1000);

    close(listener);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A server which does not accept, its queue is full: the timeout holds (a
 * blocking connect waited without end on Linux), and the socket of the server
 * is not taken by another one (the connect of the check is refused on macOS,
 * as if nobody listened). */
static int check_local_server_busy(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 64, .max.timers = 32});
    testrun(loop);

    ov_socket_async *async = ov_socket_async_create(loop, 8, 1);
    testrun(async);

    ov_socket_configuration local = {.type = LOCAL};
    snprintf(local.host, sizeof(local.host), "/tmp/ov_async_busy_%i",
             (int)getpid());
    unlink(local.host);

    int server = ov_socket_create(local, false, NULL);
    testrun(server >= 0);
    testrun(0 == listen(server, 1));

    AsyncTestCtx ctx = {.socket = -1};
    testrun(ov_socket_async_connect(async, local, 1000, &ctx, on_connect,
                                    on_cancel));
    for (size_t i = 0; (i < 200) && !ctx.called; i++)
        loop->run(loop, 10 * 1000);
    testrun(ctx.called);
    testrun(ctx.socket >= 0);

    int open[64];
    size_t used = 0;
    while (used < 64) {
        open[used] = ov_socket_connect_nonblocking_local(local.host, NULL);
        if (open[used] < 0)
            break;
        used++;
    }
    testrun(used < 64);

    AsyncTestCtx late = {.socket = -1};
    testrun(ov_socket_async_connect(async, local, 100, &late, on_connect,
                                    on_cancel));
    for (size_t i = 0; (i < 200) && !late.called; i++)
        loop->run(loop, 10 * 1000);
    testrun(late.called);
    testrun(late.socket < 0);
    testrun((ETIMEDOUT == late.err.err) || (ECONNREFUSED == late.err.err));

#ifndef __APPLE__
    testrun(ETIMEDOUT == late.err.err);
    testrun(-1 == ov_socket_create(local, false, NULL));
    testrun(0 == access(local.host, F_OK));

    // stopped while it waits
    AsyncTestCtx stopped = {.socket = -1};
    testrun(ov_socket_async_connect(async, local, 60000, &stopped, on_connect,
                                    on_cancel));
    loop->run(loop, 50 * 1000);
#endif

    testrun(NULL == ov_socket_async_free(async));

    for (size_t i = 0; i < used; i++)
        close(open[i]);
    close(ctx.socket);
    close(server);

    // nobody there: taken
    server = ov_socket_create(local, false, NULL);
    testrun(server >= 0);
    close(server);
    unlink(local.host);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct {
    atomic_int cancelled;
    atomic_bool called;
} DetachTestCtx;

static void detach_on_resolve(void *userdata, bool ok,
                              const struct sockaddr_storage *addr,
                              socklen_t addrlen, const char *ip, uint16_t port,
                              ov_socket_error err) {

    (void)ok;
    (void)addr;
    (void)addrlen;
    (void)ip;
    (void)port;
    (void)err;

    DetachTestCtx *ctx = userdata;
    atomic_store(&ctx->called, true);
}

static void detach_on_cancel(void *userdata) {

    DetachTestCtx *ctx = userdata;
    atomic_fetch_add(&ctx->cancelled, 1);
}

static int check_free_does_not_block_on_hung_worker(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 64, .max.timers = 32});
    testrun(loop);

    ov_socket_async *async = ov_socket_async_create(loop, 8, 1);
    testrun(async);

    /* Simulate a worker blocked in a slow getaddrinfo() call (400 ms). */
    pthread_mutex_lock(&async->lock);
    async->test_worker_delay_msec = 400;
    pthread_mutex_unlock(&async->lock);

    DetachTestCtx ctx = {0};
    testrun(ov_socket_async_resolve(async, "127.0.0.1", 5060, UDP, AF_INET,
                                    &ctx, detach_on_resolve, detach_on_cancel));

    /* Give worker time to pick up the request and enter the 400 ms block. */
    usleep(30 * 1000);

    uint64_t t0 = ov_time_get_current_time_usecs();
    testrun(NULL == ov_socket_async_free(async));
    uint64_t elapsed_ms = (ov_time_get_current_time_usecs() - t0) / 1000ULL;

    /* Must return promptly (~50 ms grace), well before the 400 ms worker. */
    testrun(elapsed_ms < 250ULL);

    /* Event loop can be freed immediately while detached worker is still busy. */
    testrun(NULL == ov_event_loop_free(loop));

    /* Wait for detached worker to finish, fire on_cancel, and self-free. */
    for (int i = 0; (i < 100) && (0 == atomic_load(&ctx.cancelled)); i++)
        usleep(10 * 1000);

    testrun(1 == atomic_load(&ctx.cancelled));
    testrun(!atomic_load(&ctx.called));

    /* Brief grace so detached worker finishes async_destroy() before exit. */
    usleep(30 * 1000);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct {
    atomic_int cancelled;
    uint32_t sleep_msec;
} LateCancelCtx;

static void late_on_resolve(void *userdata, bool ok,
                            const struct sockaddr_storage *addr,
                            socklen_t addrlen, const char *ip, uint16_t port,
                            ov_socket_error err) {

    (void)userdata;
    (void)ok;
    (void)addr;
    (void)addrlen;
    (void)ip;
    (void)port;
    (void)err;
}

static void late_on_cancel(void *userdata) {

    LateCancelCtx *ctx = userdata;
    /* keep the caller inside ov_socket_async_free() while the slow worker
     * finishes and frees the async object */
    if (ctx->sleep_msec > 0)
        usleep(ctx->sleep_msec * 1000);
    atomic_fetch_add(&ctx->cancelled, 1);
}

static int check_free_late_cancel_after_detach(void) {

    /* Two workers: one blocked 300 ms, one finishing inside the 50 ms join
     * window of ov_socket_async_free(). The finished request is cancelled on
     * the caller thread after the slow worker owns (and frees) the async
     * object; that cancel must not touch the freed object (ASan/TSan). */
    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 64, .max.timers = 32});
    testrun(loop);

    ov_socket_async *async = ov_socket_async_create(loop, 8, 2);
    testrun(async);

    LateCancelCtx slow = {0};
    LateCancelCtx fast = {.sleep_msec = 600};

    testrun(ov_socket_async_resolve(async, "uaf-slow.invalid", 1, UDP, AF_INET,
                                    &slow, late_on_resolve, late_on_cancel));
    testrun(ov_socket_async_resolve(async, "uaf-fast.invalid", 1, UDP, AF_INET,
                                    &fast, late_on_resolve, late_on_cancel));

    usleep(10 * 1000);

    testrun(NULL == ov_socket_async_free(async));

    /* both callbacks ran on the caller thread before free returned */
    testrun(1 == atomic_load(&fast.cancelled));
    testrun(1 == atomic_load(&slow.cancelled));

    testrun(NULL == ov_event_loop_free(loop));

    /* grace for the detached worker to finish async_destroy() */
    usleep(100 * 1000);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_socket_resolve_numeric);
    testrun_test(test_ov_socket_connect_nonblocking_literal);
    testrun_test(test_ov_socket_take_error);
    testrun_test(test_ov_socket_async_resolve);
    testrun_test(test_ov_socket_async_connect);
    testrun_test(check_free_within_callback);
    testrun_test(check_local_server_busy);
    testrun_test(check_free_does_not_block_on_hung_worker);
    testrun_test(check_free_late_cancel_after_detach);
    return testrun_counter;
}

testrun_run(all_tests);
