/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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

        @author         Michael J. Beer

        ------------------------------------------------------------------------
*/

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>

#include <ov_test/ov_test.h>

#include <ov_net/ov_event_loop.h>

#include "ov_rtp_buffering_io.c"

/*----------------------------------------------------------------------------*/

static bool initialize_rtp_io_resources(ov_rtp_buffering_io_config *cfg) {

    ov_event_loop *loop = 0;

    if (0 == cfg) {

        goto error;
    }

    loop = ov_event_loop_default(ov_event_loop_config_default());

    if (0 == loop) {

        goto error;
    }

    *cfg = (ov_rtp_buffering_io_config){

        .loop = loop,

    };

    return true;

error:

    loop = ov_event_loop_free(loop);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool release_rtp_io_resources(ov_rtp_buffering_io_config *cfg) {

    if (0 == cfg)
        return true;

    cfg->loop = ov_event_loop_free(cfg->loop);

    return (0 == cfg->loop);
}

/*----------------------------------------------------------------------------*/

int test_ov_rtp_buffering_io_create(void) {

    /* Prepare resources we will require */

    ov_rtp_buffering_io_config cfg = {0};

    testrun(initialize_rtp_io_resources(&cfg));

    ov_event_loop *loop = cfg.loop;

    /* Failure cases */

    cfg = (ov_rtp_buffering_io_config){0};

    testrun(0 == ov_rtp_buffering_io_create(cfg));

    testrun(0 == ov_rtp_buffering_io_create(cfg));

    testrun(0 == ov_rtp_buffering_io_create(cfg));

    testrun(0 == ov_rtp_buffering_io_create(cfg));

    cfg.loop = loop;
    testrun(0 != cfg.loop);

    /* Now these cases should succeed */

    ov_rtp_buffering_io *io = ov_rtp_buffering_io_create(cfg);
    testrun(0 != io);

    io = ov_rtp_buffering_io_free(io);
    testrun(0 == io);

    io = ov_rtp_buffering_io_create(cfg);
    testrun(0 != io);

    io = ov_rtp_buffering_io_free(io);
    testrun(0 == io);

    io = ov_rtp_buffering_io_create(cfg);
    testrun(0 != io);

    io = ov_rtp_buffering_io_free(io);
    testrun(0 == io);

    io = ov_rtp_buffering_io_create(cfg);
    testrun(0 != io);

    io = ov_rtp_buffering_io_free(io);
    testrun(0 == io);

    /* clean up */

    cfg = (ov_rtp_buffering_io_config){
        .loop = loop,
    };

    loop = 0;

    testrun(release_rtp_io_resources(&cfg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_rtp_buffering_io_free(void) {

    testrun(0 == ov_rtp_buffering_io_free(0));

    /* Prepare resources we will require */

    ov_rtp_buffering_io_config cfg = {0};

    testrun(initialize_rtp_io_resources(&cfg));

    ov_rtp_buffering_io *io = ov_rtp_buffering_io_create(cfg);

    testrun(0 != io);

    io = ov_rtp_buffering_io_free(io);
    testrun(0 == io);

    /* clean up  - also ensures that the resources we passed to
     * rtp_io_create have not been released / freed */

    testrun(release_rtp_io_resources(&cfg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_rtp_buffering_io_register_socket(void) {

    int fd = -1;

    ov_rtp_buffering_io_config cfg = {0};

    testrun(initialize_rtp_io_resources(&cfg));

    ov_rtp_buffering_io *io = ov_rtp_buffering_io_create(cfg);
    testrun(0 != io);

    ov_socket_configuration scfg = {

        .host = "127.0.0.1",
        .type = UDP,

    };

    ov_socket_error serr;
    fd = ov_socket_create(scfg, false, &serr);
    testrun(0 < fd);

    testrun(!ov_rtp_buffering_io_register_socket(0, -1));
    testrun(!ov_rtp_buffering_io_register_socket(io, -1));
    testrun(!ov_rtp_buffering_io_register_socket(0, fd));
    testrun(ov_rtp_buffering_io_register_socket(io, fd));

    io = ov_rtp_buffering_io_free(io);
    testrun(0 == io);

    testrun(release_rtp_io_resources(&cfg));

    close(fd);
    fd = -1;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_rtp_buffering_io_unregister_socket(void) {

    int fd = -1;

    ov_rtp_buffering_io_config cfg = {0};

    testrun(initialize_rtp_io_resources(&cfg));

    ov_rtp_buffering_io *io = ov_rtp_buffering_io_create(cfg);
    testrun(0 != io);

    ov_socket_configuration scfg = {

        .host = "127.0.0.1",
        .type = UDP,

    };

    ov_socket_error serr;
    fd = ov_socket_create(scfg, false, &serr);
    testrun(0 < fd);

    /* Try without registered fd */
    testrun(!ov_rtp_buffering_io_unregister_socket(0));
    testrun(ov_rtp_buffering_io_unregister_socket(io));

    /* Test again with regsistered fd */

    testrun(ov_rtp_buffering_io_register_socket(io, fd));

    testrun(!ov_rtp_buffering_io_unregister_socket(0));
    testrun(ov_rtp_buffering_io_unregister_socket(io));

    /* release resources */

    io = ov_rtp_buffering_io_free(io);
    testrun(0 == io);

    testrun(release_rtp_io_resources(&cfg));

    close(fd);
    fd = -1;

    return testrun_log_success();
}

/******************************************************************************
 *                      ov_rtp_buffering_io_next_frame_list
 ******************************************************************************/

void send_frame(int fd, uint16_t ssrc, uint16_t seq) {

    uint32_t payload = seq;
    payload += ssrc;

    ov_rtp_frame_expansion fexp = {

        .version = RTP_VERSION_2,
        .sequence_number = seq,
        .timestamp = time(0),
        .ssrc = ssrc,

        .payload.data = (uint8_t *)&payload,
        .payload.length = sizeof(payload),

    };

    ov_rtp_frame *frame = ov_rtp_frame_encode(&fexp);

    OV_ASSERT(0 != frame);

    ssize_t octets_sent = write(fd, frame->bytes.data, frame->bytes.length);

    OV_ASSERT(octets_sent == (ssize_t)frame->bytes.length);

    frame = frame->free(frame);

    OV_ASSERT(0 == frame);
}

/*----------------------------------------------------------------------------*/

/**
 * Takes a list of (SSRC_ID, SEQUENCE_NUMBER)
 * Generates an RTP frame for each tuple and sends it over fd
 */
#define SEND_FRAMES(fd, ...)                                                   \
    send_frames(fd, (uint16_t[][2]){__VA_ARGS__, {0, 0}})

bool send_frames(int fd, uint16_t ssrc_seq_array[][2]) {

    OV_ASSERT(0 < fd);

    uint16_t *current = ssrc_seq_array[0];

    while (!((current[0] == 0) && (current[1] == 0))) {

        send_frame(fd, current[0], current[1]);

        fprintf(stderr, "Sent %" PRIu16 "\n", current[0]);

        current += 2;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

void *run_loop(void *vloop) {

    ov_event_loop *loop = vloop;
    OV_ASSERT(0 != loop);

    loop->run(loop, UINT64_MAX);

    fprintf(stderr, "loop run done\n");

    return 0;
}

/*----------------------------------------------------------------------------*/

void run_loop_in_thread(ov_event_loop *loop, pthread_t *tid) {

    pthread_create(tid, 0, run_loop, loop);

    fprintf(stderr, "Thread created\n");
}

/*----------------------------------------------------------------------------*/

static void wait_until_fd_drained(int fd) {

    struct pollfd pfd = {.fd = fd, .events = POLLIN};
    for (size_t i = 0; i < 100000; ++i) {
        if (0 == poll(&pfd, 1, 0))
            return;
        sched_yield();
    }
}

void stop_loop_thread(ov_event_loop *loop, pthread_t tid) {

    loop->stop(loop);

    pthread_join(tid, 0);
}

/*----------------------------------------------------------------------------*/

ssize_t find_index_for_ssid(uint32_t ssid, uint16_t ssrc_seq_array[][2]) {

    size_t i = 0;
    while ((0 != ssrc_seq_array[i][0]) && (0 != ssrc_seq_array[i][1])) {

        if (ssid == ssrc_seq_array[i][0])
            return i;

        ++i;
    }

    return -1;
}

/*----------------------------------------------------------------------------*/

#define CHECK_FRAMES_RECEIVED(fd, ...)                                         \
    check_frames_received(fd, (uint16_t[][2]){__VA_ARGS__, {0, 0}})

bool check_frames_received(ov_rtp_buffering_io *io,
                           uint16_t ssrc_seq_array[][2]) {

    ov_rtp_frame *frame = 0;

    ov_list *frames = ov_rtp_buffering_io_next_frame_list(io);

    if (0 == frames) {

        fprintf(stderr, "No list received\n");
        return false;
    }

    uint16_t *current = ssrc_seq_array[0];

    size_t no_frames_expected = 0;

    while (!((current[0] == 0) && (current[1] == 0))) {

        ++no_frames_expected;
        current += 2;
    }

    bool ssid_seen[no_frames_expected];

    for (size_t i = 0; i < no_frames_expected; ++i) {

        ssid_seen[i] = false;
    }

    frame = frames->pop(frames);

    while (0 != frame) {

        ssize_t i = find_index_for_ssid(frame->expanded.ssrc, ssrc_seq_array);

        if (0 > i) {

            fprintf(stderr, "%" PRIu32 " not expected\n", frame->expanded.ssrc);

            goto failed;
        }

        if (ssrc_seq_array[i][1] != frame->expanded.sequence_number) {

            fprintf(stderr,
                    "%" PRIu32 ": seq do not match (%" PRIu16 " vs %" PRIu16
                    ")\n",
                    frame->expanded.ssrc, frame->expanded.sequence_number,
                    ssrc_seq_array[i][1]);

            goto failed;
        }

        fprintf(stderr, "clonk: %" PRIu16 " found\n", ssrc_seq_array[i][0]);

        ssid_seen[i] = true;

        frame = frame->free(frame);

        frame = frames->pop(frames);
    }

    frames = ov_list_free(frames);

    OV_ASSERT(0 == frames);

    for (size_t i = 0; i < no_frames_expected; ++i) {

        if (!ssid_seen[i]) {

            fprintf(stderr, "%" PRIu16 " not found\n", ssrc_seq_array[i][0]);
            return false;
        }
    }

    return true;

failed:

    if (0 != frame) {

        frame = frame->free(frame);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

int test_ov_rtp_buffering_io_next_frame_list(void) {

    /* acquire resources */

    ov_rtp_buffering_io_config cfg = {0};

    testrun(initialize_rtp_io_resources(&cfg));

    cfg.num_frames_to_buffer_per_stream = 3;

    ov_rtp_buffering_io *io = ov_rtp_buffering_io_create(cfg);
    testrun(0 != io);

    /* the fds to send the rtp over */

    int fd_pair[2] = {0};

    testrun(0 == socketpair(AF_UNIX, SOCK_DGRAM, 0, fd_pair));

    int send_fd = fd_pair[0];
    int recv_fd = fd_pair[1];

    /* Failure causes */

    testrun(0 == ov_rtp_buffering_io_next_frame_list(0));

    /* 1st: Even without any received data, even without any
     * socket
     * registered, we should get a list, albeit empty ...*/

    ov_list *recv = ov_rtp_buffering_io_next_frame_list(io);

    testrun(0 != recv);
    testrun(0 == recv->count(recv));

    recv = recv->free(recv);
    testrun(0 == recv);

    /* Now try with some frames */

    pthread_t tid;

    testrun(ov_rtp_buffering_io_register_socket(io, recv_fd));

    run_loop_in_thread(cfg.loop, &tid);

    testrun(SEND_FRAMES(send_fd, {1, 1}));

    wait_until_fd_drained(recv_fd);

    stop_loop_thread(cfg.loop, tid);

    testrun(CHECK_FRAMES_RECEIVED(io, {1, 1}));

    /* Test with several frames. The streams go on with each step: a frame
     * which was handed out already is not handed out again. */

    run_loop_in_thread(cfg.loop, &tid);

    testrun(SEND_FRAMES(send_fd, {1, 2}, {2, 10}, {3, 2}));

    wait_until_fd_drained(recv_fd);

    stop_loop_thread(cfg.loop, tid);

    testrun(CHECK_FRAMES_RECEIVED(io, {1, 2}, {2, 10}, {3, 2}));

    /* Check proper buffering (oldest first) */

    run_loop_in_thread(cfg.loop, &tid);

    testrun(SEND_FRAMES(send_fd, {1, 3}, {2, 11}, {3, 3}, {1, 4}));

    wait_until_fd_drained(recv_fd);

    stop_loop_thread(cfg.loop, tid);

    testrun(CHECK_FRAMES_RECEIVED(io, {1, 3}, {2, 11}, {3, 3}));

    /* Check proper buffering - drop oldest if buffer overflows */
    run_loop_in_thread(cfg.loop, &tid);

    testrun(SEND_FRAMES(send_fd, {1, 5}, {2, 12}, {3, 4}, {1, 6}, {1, 7}));

    wait_until_fd_drained(recv_fd);

    stop_loop_thread(cfg.loop, tid);

    testrun(CHECK_FRAMES_RECEIVED(io, {1, 5}, {2, 12}, {3, 4}));

    /* release resources */

    io = ov_rtp_buffering_io_free(io);
    testrun(0 == io);

    testrun(release_rtp_io_resources(&cfg));

    close(send_fd);
    send_fd = -1;

    close(recv_fd);
    recv_fd = -1;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t fd0_events = 0;

static bool count_fd0_events(int fd, uint8_t events, void *userdata) {

    UNUSED(events);
    UNUSED(userdata);

    char c = 0;
    if (1 == read(fd, &c, 1))
        ++fd0_events;

    return true;
}

/*----------------------------------------------------------------------------*/

int check_unregister_without_socket(void) {

    /* An io without socket has fd 0, from calloc. Unregister took it for
     * a registered one and unset fd 0 at the loop, which belongs to
     * someone else. */

    int saved_stdin = dup(0);
    testrun(-1 < saved_stdin);

    int pair[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    testrun(0 == dup2(pair[0], 0));

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    testrun(ov_event_loop_set(loop, 0, OV_EVENT_IO_IN, 0, count_fd0_events));

    ov_rtp_buffering_io *io = ov_rtp_buffering_io_create(
        (ov_rtp_buffering_io_config){.loop = loop});
    testrun(io);

    testrun(ov_rtp_buffering_io_unregister_socket(io));

    fd0_events = 0;
    testrun(1 == write(pair[1], "x", 1));

    for (size_t i = 0; (i < 50) && (0 == fd0_events); i++)
        loop->run(loop, 10 * 1000);

    testrun(1 == fd0_events);

    io = ov_rtp_buffering_io_free(io);
    testrun(0 == io);

    // ... the free neither
    fd0_events = 0;
    testrun(1 == write(pair[1], "x", 1));

    for (size_t i = 0; (i < 50) && (0 == fd0_events); i++)
        loop->run(loop, 10 * 1000);

    testrun(1 == fd0_events);

    testrun(loop->callback.unset(loop, 0, 0));
    loop = ov_event_loop_free(loop);

    testrun(0 == dup2(saved_stdin, 0));
    close(saved_stdin);
    close(pair[0]);
    close(pair[1]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t unset_calls = 0;
static int unset_fd = -1;
static bool (*real_unset)(ov_event_loop *, int, void **) = 0;

static bool spy_unset(ov_event_loop *loop, int fd, void **userdata) {

    unset_calls++;
    unset_fd = fd;
    return real_unset(loop, fd, userdata);
}

static size_t dropped_calls = 0;
static ov_rtp_buffering_io *dropped_io = 0;
static int dropped_fd = -1;
static int dropped_error = -1;
static void *dropped_userdata = 0;
static bool dropped_had_socket = true;

static void count_dropped(ov_rtp_buffering_io *io, int fd, int error,
                          void *userdata) {

    dropped_calls++;
    dropped_io = io;
    dropped_fd = fd;
    dropped_error = error;
    dropped_userdata = userdata;

    // the owner may register the next socket already
    dropped_had_socket = ov_rtp_buffering_io_has_socket(io);
}

static size_t stale_events = 0;

static bool count_stale_events(int fd, uint8_t events, void *userdata) {

    UNUSED(fd);
    UNUSED(events);
    UNUSED(userdata);
    stale_events++;
    return true;
}

int check_failed_socket_is_unregistered(void) {

    /* A socket that failed for good was only forgotten by the io, but
     * stayed registered at the loop with the io as userdata: the free
     * did not unset it, and the next event used the freed io. */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    real_unset = loop->callback.unset;
    loop->callback.unset = spy_unset;

    for (size_t run = 0; run < 2; run++) {

        int pair[2] = {-1, -1};
        testrun(0 == socketpair(AF_UNIX, SOCK_DGRAM, 0, pair));

        int owner = 0;

        ov_rtp_buffering_io *io =
            ov_rtp_buffering_io_create((ov_rtp_buffering_io_config){
                .loop = loop,
                .socket_dropped = count_dropped,
                .userdata = &owner});
        testrun(io);
        testrun(ov_rtp_buffering_io_register_socket(io, pair[0]));

        unset_calls = 0;
        unset_fd = -1;
        dropped_calls = 0;

        if (0 == run) {

            /* the peer hung up, no data: the owner is told (it was not,
             * the io went deaf without a word) */
            testrun(ov_rtp_buffering_io_has_socket(io));
            testrun(!cb_io_udp_media(pair[0], OV_EVENT_IO_CLOSE, io));
            testrun(!ov_rtp_buffering_io_has_socket(io));
            testrun(1 == dropped_calls);
            testrun(io == dropped_io);
            testrun(pair[0] == dropped_fd);
            testrun(0 == dropped_error);
            testrun(&owner == dropped_userdata);
            testrun(!dropped_had_socket);

        } else {

            /* An error which does not pass. No socket gives one on demand:
             * a directory stands in for it, read fails with EISDIR and it
             * has no SO_ERROR (ENOTSOCK). It is not registered at the loop
             * (kqueue / epoll refuse it), only set as the fd of the io. */
            testrun(ov_rtp_buffering_io_unregister_socket(io));

            for (size_t kind = 0; kind < 2; kind++) {

                int dir = open("/", O_RDONLY);
                testrun(-1 < dir);

                io->fd = dir;
                unset_calls = 0;
                unset_fd = -1;
                dropped_calls = 0;

                testrun(!cb_io_udp_media(
                    dir, (0 == kind) ? OV_EVENT_IO_IN : OV_EVENT_IO_ERR, io));

                testrun(1 == dropped_calls);
                testrun(dir == dropped_fd);
                testrun(((0 == kind) ? EISDIR : ENOTSOCK) == dropped_error);
                testrun(1 == unset_calls);
                testrun(dir == unset_fd);
                testrun(-1 == io->fd);
                testrun(!ov_rtp_buffering_io_has_socket(io));

                close(dir);
            }

            unset_calls = 0;
            io = ov_rtp_buffering_io_free(io);
            testrun(0 == io);
            testrun(0 == unset_calls);
            close(pair[0]);
            close(pair[1]);
            continue;
        }

        testrun(1 == unset_calls);
        testrun(pair[0] == unset_fd);
        testrun(-1 == io->fd);

        // an event for another socket leaves the io alone
        unset_calls = 0;
        testrun(ov_rtp_buffering_io_register_socket(io, pair[0]));
        testrun(!cb_io_udp_media(pair[1], OV_EVENT_IO_CLOSE, io));
        testrun(0 == unset_calls);
        testrun(pair[0] == io->fd);
        testrun(!cb_io_udp_media(pair[0], OV_EVENT_IO_CLOSE, io));
        testrun(1 == unset_calls);

        // the free has nothing left to unset ...
        unset_calls = 0;
        io = ov_rtp_buffering_io_free(io);
        testrun(0 == io);
        testrun(0 == unset_calls);

        // ... and data arriving now reaches nobody: the socket is free
        // for someone else
        stale_events = 0;
        testrun(ov_event_loop_set(loop, pair[0], OV_EVENT_IO_IN, 0,
                                  count_stale_events));
        testrun(1 == write(pair[1], "x", 1));

        for (size_t i = 0; (i < 50) && (0 == stale_events); i++)
            loop->run(loop, 10 * 1000);

        testrun(0 < stale_events);
        testrun(loop->callback.unset(loop, pair[0], 0));

        close(pair[0]);
        close(pair[1]);
    }

    loop->callback.unset = real_unset;
    loop = ov_event_loop_free(loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A UDP socket with ECONNREFUSED pending: connected to a port of the
 * loopback nobody takes its datagrams at. The port is the one of *holder,
 * a socket connected to itself (it takes datagrams of itself only), so the
 * port cannot become somebody else's meanwhile.
 * -1 if the error did not arrive (ICMP filtered). */
static int udp_socket_with_pending_error(int *holder) {

    struct sockaddr_in addr = {.sin_family = AF_INET};
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(addr);

    int held = socket(AF_INET, SOCK_DGRAM, 0);
    int fd = socket(AF_INET, SOCK_DGRAM, 0);

    *holder = -1;

    struct pollfd pfd = {.fd = fd, .events = POLLIN};

    if ((0 > held) || (0 > fd) ||
        (0 != bind(held, (struct sockaddr *)&addr, sizeof(addr))) ||
        (0 != getsockname(held, (struct sockaddr *)&addr, &len)) ||
        (0 != connect(held, (struct sockaddr *)&addr, sizeof(addr))) ||
        (0 != fcntl(fd, F_SETFL, O_NONBLOCK)) ||
        (0 != connect(fd, (struct sockaddr *)&addr, sizeof(addr))) ||
        (1 != send(fd, "x", 1, 0)) || (1 > poll(&pfd, 1, 2000)) ||
        (0 == (pfd.revents & (POLLERR | POLLIN)))) {

        if (-1 < held)
            close(held);
        if (-1 < fd)
            close(fd);
        return -1;
    }

    *holder = held;
    return fd;
}

/*----------------------------------------------------------------------------*/

int check_transient_error_keeps_socket(void) {

    /* ECONNREFUSED - the peer is not up yet - unregistered the socket for
     * good, without a word to the owner: nothing was received any more
     * once the peer was there. */

    testrun(ov_rtp_socket_error_is_transient(0));
    testrun(ov_rtp_socket_error_is_transient(ECONNREFUSED));
    testrun(ov_rtp_socket_error_is_transient(EAGAIN));
    testrun(ov_rtp_socket_error_is_transient(EWOULDBLOCK));
    testrun(ov_rtp_socket_error_is_transient(EINTR));
    testrun(ov_rtp_socket_error_is_transient(ENOBUFS));
    testrun(ov_rtp_socket_error_is_transient(EHOSTUNREACH));
    testrun(ov_rtp_socket_error_is_transient(ENETUNREACH));
    testrun(ov_rtp_socket_error_is_transient(ENETDOWN));
    testrun(ov_rtp_socket_error_is_transient(EHOSTDOWN));
    testrun(ov_rtp_socket_error_is_transient(ENOPROTOOPT));
    testrun(ov_rtp_socket_error_is_transient(EMSGSIZE));
#ifdef ENONET
    testrun(ov_rtp_socket_error_is_transient(ENONET));
#endif
    testrun(!ov_rtp_socket_error_is_transient(EBADF));
    testrun(!ov_rtp_socket_error_is_transient(ENOTCONN));
    testrun(!ov_rtp_socket_error_is_transient(ENOTSOCK));
    int error = 0;
    testrun(!ov_rtp_socket_error_take_pending(-1, &error));
    testrun(EBADF == error);

    testrun(!ov_rtp_buffering_io_has_socket(0));

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    real_unset = loop->callback.unset;
    loop->callback.unset = spy_unset;

    ov_rtp_buffering_io *io = ov_rtp_buffering_io_create(
        (ov_rtp_buffering_io_config){.loop = loop});
    testrun(io);
    testrun(!ov_rtp_buffering_io_has_socket(io));

    // an error event whose error was taken already: the socket is kept
    int pair[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_DGRAM, 0, pair));
    testrun(ov_rtp_buffering_io_register_socket(io, pair[0]));
    unset_calls = 0;
    testrun(cb_io_udp_media(pair[0], OV_EVENT_IO_ERR, io));
    testrun(0 == unset_calls);
    testrun(ov_rtp_buffering_io_has_socket(io));
    testrun(ov_rtp_buffering_io_unregister_socket(io));
    close(pair[0]);
    close(pair[1]);

    bool checked = false;

    // the error is reported as error event (Linux) or found by the read
    // (macOS reports the socket readable)
    for (size_t kind = 0; kind < 2; kind++) {

        int holder = -1;
        int udp = udp_socket_with_pending_error(&holder);

        if (0 > udp)
            continue;

        checked = true;

        testrun(ov_rtp_buffering_io_register_socket(io, udp));
        unset_calls = 0;

        testrun(cb_io_udp_media(
            udp, (0 == kind) ? OV_EVENT_IO_IN : OV_EVENT_IO_ERR, io));

        testrun(0 == unset_calls);
        testrun(udp == io->fd);
        testrun(ov_rtp_buffering_io_has_socket(io));

        // the error is taken: the loop has nothing to report again
        struct pollfd pfd = {.fd = udp, .events = POLLIN};
        testrun(0 == poll(&pfd, 1, 0));

        testrun(ov_rtp_buffering_io_unregister_socket(io));
        close(udp);
        close(holder);
    }

    io = ov_rtp_buffering_io_free(io);
    testrun(0 == io);

    loop->callback.unset = real_unset;
    loop = ov_event_loop_free(loop);

    if (!checked) {

        return fprintf(stdout,
                       "\t[SKIPPED]\t%s no pending socket error on this "
                       "host (ICMP filtered?), ECONNREFUSED NOT checked\n",
                       __FUNCTION__);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool refuse_set(ov_event_loop *loop, int fd, uint8_t events,
                       void *userdata,
                       bool (*callback)(int, uint8_t, void *)) {

    UNUSED(loop);
    UNUSED(fd);
    UNUSED(events);
    UNUSED(userdata);
    UNUSED(callback);
    return false;
}

static bool refuse_unset(ov_event_loop *loop, int fd, void **userdata) {

    UNUSED(loop);
    UNUSED(fd);
    UNUSED(userdata);
    return false;
}

/*----------------------------------------------------------------------------*/

int check_callback_and_registration(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_rtp_buffering_io *io = ov_rtp_buffering_io_create(
        (ov_rtp_buffering_io_config){.loop = loop});
    testrun(io);
    testrun(-1 == io->fd);

    int pair[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_DGRAM, 0, pair));
    testrun(0 == fcntl(pair[0], F_SETFL, O_NONBLOCK));

    int other[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_DGRAM, 0, other));

    /* ------------------------------------------------------------------
     * Registration
     * ------------------------------------------------------------------ */

    uint32_t foreign[16] = {0};

    testrun(0 == as_rtp_io(0));
    testrun(0 == as_rtp_io(foreign));
    testrun(io == as_rtp_io(io));

    // the loop refuses the socket: it is not the one of the io
    bool (*real_set)(ov_event_loop *, int, uint8_t, void *,
                     bool (*)(int, uint8_t, void *)) = loop->callback.set;

    loop->callback.set = refuse_set;
    testrun(!ov_rtp_buffering_io_register_socket(io, pair[0]));
    testrun(-1 == io->fd);
    loop->callback.set = real_set;

    // an io without loop
    io->loop = 0;
    testrun(!ov_rtp_buffering_io_register_socket(io, pair[0]));
    testrun(-1 == io->fd);
    io->loop = loop;

    testrun(ov_rtp_buffering_io_register_socket(io, pair[0]));
    testrun(pair[0] == io->fd);

    // one socket only
    testrun(!ov_rtp_buffering_io_register_socket(io, other[0]));
    testrun(pair[0] == io->fd);

    // not unregistered without loop, or if the loop refuses: the socket
    // stays the one of the io
    io->loop = 0;
    testrun(!ov_rtp_buffering_io_unregister_socket(io));
    testrun(pair[0] == io->fd);
    io->loop = loop;

    bool (*unset)(ov_event_loop *, int, void **) = loop->callback.unset;

    loop->callback.unset = refuse_unset;
    testrun(!ov_rtp_buffering_io_unregister_socket(io));
    testrun(pair[0] == io->fd);
    loop->callback.unset = unset;

    /* ------------------------------------------------------------------
     * The callback
     * ------------------------------------------------------------------ */

    // userdata which is no io
    testrun(!cb_io_udp_media(pair[0], OV_EVENT_IO_IN, 0));
    testrun(!cb_io_udp_media(pair[0], OV_EVENT_IO_IN, foreign));
    testrun(pair[0] == io->fd);

    // nothing to read (yet): the socket is kept
    testrun(cb_io_udp_media(pair[0], OV_EVENT_IO_IN, io));
    testrun(pair[0] == io->fd);

    // a datagram which is no RTP is dropped, the socket kept
    testrun(3 == write(pair[1], "abc", 3));
    testrun(cb_io_udp_media(pair[0], OV_EVENT_IO_IN, io));
    testrun(pair[0] == io->fd);

    ov_list *frames = ov_rtp_buffering_io_next_frame_list(io);
    testrun(frames);
    testrun(0 == ov_list_count(frames));
    frames = ov_list_free(frames);

    // data along with an error is read
    send_frame(pair[1], 3, 17);
    testrun(cb_io_udp_media(pair[0], OV_EVENT_IO_IN | OV_EVENT_IO_ERR, io));
    testrun(pair[0] == io->fd);

    // the same frame again is dropped
    send_frame(pair[1], 3, 17);
    testrun(cb_io_udp_media(pair[0], OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));
    testrun(pair[0] == io->fd);

    // another stream
    send_frame(pair[1], 2, 4);
    testrun(cb_io_udp_media(pair[0], OV_EVENT_IO_IN, io));

    frames = ov_rtp_buffering_io_next_frame_list(io);
    testrun(frames);
    testrun(2 == ov_list_count(frames));

    // ordered by SSRC
    ov_rtp_frame *frame = ov_list_get(frames, 1);
    testrun(2 == frame->expanded.ssrc);
    testrun(4 == frame->expanded.sequence_number);

    frame = ov_list_get(frames, 2);
    testrun(3 == frame->expanded.ssrc);
    testrun(17 == frame->expanded.sequence_number);

    frame = ov_list_pop(frames);

    while (0 != frame) {
        frame = ov_rtp_frame_free(frame);
        frame = ov_list_pop(frames);
    }

    frames = ov_list_free(frames);

    // the duplicate was not buffered
    frames = ov_rtp_buffering_io_next_frame_list(io);
    testrun(frames);
    testrun(0 == ov_list_count(frames));
    frames = ov_list_free(frames);

    // a datagram larger than OV_UDP_PAYLOAD_OCTETS was truncated by the
    // read: it is dropped, the socket kept (macOS limits datagrams of
    // AF_UNIX to 2048 octets unless the buffer is larger)
    int octets = 65536;
    testrun(0 == setsockopt(pair[1], SOL_SOCKET, SO_SNDBUF, &octets,
                            sizeof(octets)));
    testrun(0 == setsockopt(pair[0], SOL_SOCKET, SO_RCVBUF, &octets,
                            sizeof(octets)));

    uint8_t large[OV_UDP_PAYLOAD_OCTETS + 1] = {RTP_VERSION_2 << 6};
    large[3] = 1;  // sequence number
    large[11] = 9; // SSRC

    testrun((ssize_t)sizeof(large) == write(pair[1], large, sizeof(large)));
    testrun(cb_io_udp_media(pair[0], OV_EVENT_IO_IN, io));
    testrun(pair[0] == io->fd);

    frames = ov_rtp_buffering_io_next_frame_list(io);
    testrun(frames);
    testrun(0 == ov_list_count(frames));
    frames = ov_list_free(frames);

    // the same of OV_UDP_PAYLOAD_OCTETS is taken
    testrun(OV_UDP_PAYLOAD_OCTETS ==
            write(pair[1], large, OV_UDP_PAYLOAD_OCTETS));
    testrun(cb_io_udp_media(pair[0], OV_EVENT_IO_IN, io));

    frames = ov_rtp_buffering_io_next_frame_list(io);
    testrun(frames);
    testrun(1 == ov_list_count(frames));
    frame = ov_list_pop(frames);
    testrun(9 == frame->expanded.ssrc);
    frame = ov_rtp_frame_free(frame);
    frames = ov_list_free(frames);

    // a frame still buffered is freed along with the io
    send_frame(pair[1], 5, 6);
    testrun(cb_io_udp_media(pair[0], OV_EVENT_IO_IN, io));

    // a socket which cannot be read any more is dropped
    testrun(ov_rtp_buffering_io_unregister_socket(io));
    testrun(-1 == io->fd);
    testrun(!cb_io_udp_media(-1, OV_EVENT_IO_IN, io));
    testrun(-1 == io->fd);

    io = ov_rtp_buffering_io_free(io);
    testrun(0 == io);

    loop = ov_event_loop_free(loop);

    close(pair[0]);
    close(pair[1]);
    close(other[0]);
    close(other[1]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct {
    ov_rtp_buffering_io *io;
    size_t calls;
} FreeingOwner;

static void free_io_when_dropped(ov_rtp_buffering_io *io, int fd, int error,
                                 void *userdata) {

    UNUSED(fd);
    UNUSED(error);

    FreeingOwner *owner = userdata;
    owner->calls++;

    if (owner->io == io)
        owner->io = ov_rtp_buffering_io_free(io);
}

int check_free_within_socket_dropped(void) {

    /* The io MAY be freed within socket_dropped: nothing of it is used
     * after the callback (run with ASan to see a use after free). */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    for (size_t kind = 0; kind < 2; kind++) {

        int pair[2] = {-1, -1};
        testrun(0 == socketpair(AF_UNIX, SOCK_DGRAM, 0, pair));

        FreeingOwner owner = {0};

        owner.io = ov_rtp_buffering_io_create((ov_rtp_buffering_io_config){
            .loop = loop,
            .socket_dropped = free_io_when_dropped,
            .userdata = &owner});
        testrun(owner.io);
        testrun(ov_rtp_buffering_io_register_socket(owner.io, pair[0]));

        int dir = -1;

        if (0 == kind) {

            // the peer hung up
            testrun(!cb_io_udp_media(pair[0], OV_EVENT_IO_CLOSE, owner.io));

        } else {

            /* An error which does not pass: a directory stands in for the
             * socket (read fails with EISDIR) */
            testrun(ov_rtp_buffering_io_unregister_socket(owner.io));
            dir = open("/", O_RDONLY);
            testrun(-1 < dir);
            owner.io->fd = dir;

            testrun(!cb_io_udp_media(dir, OV_EVENT_IO_IN, owner.io));
        }

        testrun(1 == owner.calls);
        testrun(0 == owner.io);

        // the socket is the caller's, and not at the loop any more
        testrun(1 == write(pair[1], "x", 1));
        for (size_t i = 0; i < 5; i++)
            loop->run(loop, 1000);

        if (-1 < dir)
            close(dir);
        close(pair[0]);
        close(pair[1]);
    }

    loop = ov_event_loop_free(loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_rtp_buffering_io", test_ov_rtp_buffering_io_create,
            test_ov_rtp_buffering_io_free,
            test_ov_rtp_buffering_io_register_socket,
            test_ov_rtp_buffering_io_unregister_socket,
            test_ov_rtp_buffering_io_next_frame_list,
            check_unregister_without_socket,
            check_failed_socket_is_unregistered,
            check_transient_error_keeps_socket,
            check_callback_and_registration,
            check_free_within_socket_dropped);
