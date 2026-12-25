/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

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

        @author         Michael J. Beer, DLR/GSOC

        ------------------------------------------------------------------------
*/
/*----------------------------------------------------------------------------*/


#include "ov_rtp_app.c"
#include <ov_test/ov_test.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

static size_t frames_received = 0;
static uint16_t last_sequence_number = 0;

static bool count_frames(ov_rtp_frame *frame, void *userdata) {

    UNUSED(userdata);

    if (frame) {
        ++frames_received;
        last_sequence_number = frame->expanded.sequence_number;
    }

    frame = ov_rtp_frame_free(frame);
    return true;
}

/*----------------------------------------------------------------------------*/

static int test_ov_rtp_app_create(void) {

    /* A create which fails closed fd 0 (and unset its callback at the
     * loop): the fd of the app was 0 from calloc. */

    testrun(-1 != fcntl(0, F_GETFD));

    // no handler, no loop
    testrun(0 == ov_rtp_app_create(0, (ov_rtp_app_config){0}));
    testrun(-1 != fcntl(0, F_GETFD));

    // handler, but no loop
    testrun(0 == ov_rtp_app_create(
                     0, (ov_rtp_app_config){
                            .rtp_handler = count_frames,
                            .rtp_socket = {.type = UDP, .host = "127.0.0.1"},
                        }));
    testrun(-1 != fcntl(0, F_GETFD));

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    // loop, but no handler
    testrun(0 == ov_rtp_app_create(loop, (ov_rtp_app_config){0}));
    testrun(-1 != fcntl(0, F_GETFD));

    // a socket which cannot be opened
    testrun(0 ==
            ov_rtp_app_create(
                loop, (ov_rtp_app_config){
                          .rtp_handler = count_frames,
                          .rtp_socket = {.type = UDP, .host = "256.1.1.1"},
                      }));
    testrun(-1 != fcntl(0, F_GETFD));

    ov_rtp_app *app = ov_rtp_app_create(
        loop, (ov_rtp_app_config){
                  .rtp_handler = count_frames,
                  .rtp_socket = {.type = UDP, .host = "127.0.0.1"},
              });

    testrun(app);
    testrun(0 < ov_rtp_app_get_rtp_sd(app));

    ov_socket_configuration socket = {0};
    testrun(ov_rtp_app_get_rtp_socket(app, &socket));
    testrun(0 != socket.port);

    testrun(0 == ov_rtp_app_free(app));
    testrun(0 == ov_rtp_app_free(0));
    testrun(-1 != fcntl(0, F_GETFD));

    loop = ov_event_loop_free(loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_rtp_app_send(void) {

    /* Nothing was ever sent: the address of the pointer to the
     * destination was handed to sendto. */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_rtp_app *app = ov_rtp_app_create(
        loop, (ov_rtp_app_config){
                  .rtp_handler = count_frames,
                  .rtp_socket = {.type = UDP, .host = "127.0.0.1"},
              });

    testrun(app);

    ov_socket_configuration receiver = {0};
    testrun(ov_rtp_app_get_rtp_socket(app, &receiver));

    int sender = ov_socket_create(
        (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"}, false, 0);
    testrun(-1 < sender);

    uint8_t payload[] = {1, 2, 3, 4};

    ov_rtp_frame_expansion data = {
        .version = RTP_VERSION_2,
        .sequence_number = 4711,
        .ssrc = 12,
        .payload.data = payload,
        .payload.length = sizeof(payload),
    };

    ov_rtp_frame *frame = ov_rtp_frame_encode(&data);
    testrun(frame);

    frames_received = 0;

    testrun(!ov_rtp_app_send_to_sockaddr(sender, 0, 0, 0));
    testrun(!ov_rtp_app_send_to_sockaddr(sender, frame, 0, 0));

    testrun(ov_rtp_app_send_socket(sender, frame, receiver, IPV4));

    for (size_t i = 0; (i < 100) && (0 == frames_received); i++)
        loop->run(loop, 10 * 1000);

    testrun(1 == frames_received);
    testrun(4711 == last_sequence_number);

    struct sockaddr_storage dest = {0};
    testrun(ov_socket_fill_sockaddr_storage(&dest, AF_INET, receiver.host,
                                            receiver.port));

    testrun(ov_rtp_app_send_to_sockaddr(sender, frame,
                                        (struct sockaddr *)&dest,
                                        sizeof(struct sockaddr_in)));

    for (size_t i = 0; (i < 100) && (1 == frames_received); i++)
        loop->run(loop, 10 * 1000);

    testrun(2 == frames_received);

    frame = ov_rtp_frame_free(frame);
    close(sender);

    testrun(0 == ov_rtp_app_free(app));
    loop = ov_event_loop_free(loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool send_test_frame(int fd, uint16_t sequence_number) {

    ov_rtp_frame_expansion data = {
        .version = RTP_VERSION_2,
        .sequence_number = sequence_number,
        .ssrc = 12,
    };

    ov_rtp_frame *frame = ov_rtp_frame_encode(&data);

    if (0 == frame)
        return false;

    ssize_t sent = write(fd, frame->bytes.data, frame->bytes.length);
    bool ok = (sent == (ssize_t)frame->bytes.length);

    frame = ov_rtp_frame_free(frame);

    return ok;
}

/*----------------------------------------------------------------------------*/

/* An RTP datagram of `size` octets: header and payload */
static bool send_sized_frame(int fd, uint16_t sequence_number, size_t size) {

    uint8_t datagram[OV_UDP_PAYLOAD_OCTETS + 64] = {0};

    if ((size < 12) || (size > sizeof(datagram)))
        return false;

    datagram[0] = RTP_VERSION_2 << 6;
    datagram[2] = (uint8_t)(sequence_number >> 8);
    datagram[3] = (uint8_t)sequence_number;
    datagram[11] = 12;

    return (ssize_t)size == write(fd, datagram, size);
}

/*----------------------------------------------------------------------------*/

/* A UDP socket with an error pending: it is connected to a port of the
 * loopback nobody receives its datagrams at, the answer to a datagram is
 * "port unreachable".
 *
 * The port is not a free one (a port just closed may be anybody's a moment
 * later): it is the port of *holder, a socket which is connected to itself.
 * A connected UDP socket takes datagrams of its peer only, one of any other
 * sender is answered as if nobody was bound, and the port stays ours as
 * long as *holder is open.
 *
 * -1 if the error did not arrive (ICMP filtered). */
static int socket_with_pending_error(int *holder) {

    struct sockaddr_in addr = {.sin_family = AF_INET};
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(addr);

    int held = socket(AF_INET, SOCK_DGRAM, 0);
    int fd = socket(AF_INET, SOCK_DGRAM, 0);

    *holder = -1;

    if ((0 > held) || (0 > fd) ||
        (0 != bind(held, (struct sockaddr *)&addr, sizeof(addr))) ||
        (0 != getsockname(held, (struct sockaddr *)&addr, &len)) ||
        (0 != connect(held, (struct sockaddr *)&addr, sizeof(addr))) ||
        (0 != fcntl(fd, F_SETFL, O_NONBLOCK)) ||
        (0 != connect(fd, (struct sockaddr *)&addr, sizeof(addr))) ||
        (1 != send(fd, "x", 1, 0))) {

        goto error;
    }

    /* The error is the only event which can arrive: bounded wait for it,
     * it is there within microseconds if it comes at all. */

    struct pollfd pfd = {.fd = fd, .events = POLLIN};

    /* (reported as POLLERR by Linux, as readable by macOS: nothing but
     * the error can be there, *holder never sends) */

    if ((1 > poll(&pfd, 1, 2000)) ||
        (0 == (pfd.revents & (POLLERR | POLLIN))))
        goto error;

    *holder = held;
    return fd;

error:

    if (-1 < held)
        close(held);
    if (-1 < fd)
        close(fd);
    return -1;
}

/*----------------------------------------------------------------------------*/

static int check_io_callback_takes_pending_error(void) {

    /* An error without data left the error pending at the socket: the
     * loops report it again and again (they do not unregister on false),
     * the callback was called with 100 % CPU. */

    struct fd_handler_struct handler = {
        .fd = -1,
        .handler = count_frames,
    };

    // no socket at all: needs no pending error
    testrun(!cb_rtp_io(-1, OV_EVENT_IO_ERR, &handler));

    int holder = -1;
    int fd = socket_with_pending_error(&holder);

    if (0 > fd) {

        /* Not an [OK]: the line of this test in the output says that
         * nothing was checked. (There is no result "skipped", a test
         * which returns 0 has failed.) */
        return fprintf(stdout,
                       "\t[SKIPPED]\t%s no pending socket error on this "
                       "host (ICMP filtered?), NOT checked\n",
                       __FUNCTION__);
    }

    struct pollfd pfd = {.fd = fd, .events = POLLIN};

    // the error is pending, and reported as long as nobody takes it
    testrun(1 == poll(&pfd, 1, 0));
    testrun(0 != (pfd.revents & (POLLERR | POLLIN)));
    pfd.revents = 0;
    testrun(1 == poll(&pfd, 1, 0));

    frames_received = 0;

    // ECONNREFUSED is transient: the socket stays in use
    testrun(cb_rtp_io(fd, OV_EVENT_IO_ERR, &handler));
    testrun(0 == frames_received);

    // the error is taken: nothing is reported for the socket any more
    int pending = -1;
    socklen_t len = sizeof(pending);
    testrun(0 == getsockopt(fd, SOL_SOCKET, SO_ERROR, &pending, &len));
    testrun(0 == pending);

    pfd.revents = 0;
    testrun(0 == poll(&pfd, 1, 0));

    // the socket is still open and the caller's
    testrun(-1 != fcntl(fd, F_GETFD));

    close(fd);
    close(holder);

    // the same error found by the read (macOS reports the socket readable)
    fd = socket_with_pending_error(&holder);

    if (-1 < fd) {
        testrun(cb_rtp_io(fd, OV_EVENT_IO_IN, &handler));
        pfd.fd = fd;
        pfd.revents = 0;
        testrun(0 == poll(&pfd, 1, 0));
        close(fd);
        close(holder);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t dropped_calls = 0;
static int dropped_fd = -1;
static int dropped_error = -1;
static void *dropped_userdata = 0;

static void count_dropped(int fd, int error, void *userdata) {

    dropped_calls++;
    dropped_fd = fd;
    dropped_error = error;
    dropped_userdata = userdata;
}

/*----------------------------------------------------------------------------*/

static size_t app_unset_calls = 0;
static int app_unset_fd = -1;
static bool (*app_real_unset)(ov_event_loop *, int, void **) = 0;

static bool app_spy_unset(ov_event_loop *loop, int fd, void **userdata) {

    app_unset_calls++;
    app_unset_fd = fd;
    return app_real_unset(loop, fd, userdata);
}

static int check_io_callback_error_policy(void) {

    /* One policy with ov_rtp_buffering_io: a transient error keeps the
     * socket, one which does not pass takes it out of the loop (it was
     * left there and reported again and again). */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    app_real_unset = loop->callback.unset;
    loop->callback.unset = app_spy_unset;

    int pair[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_DGRAM, 0, pair));
    testrun(0 == fcntl(pair[0], F_SETFL, O_NONBLOCK));

    int owner = 0;

    struct fd_handler_struct handler = {
        .fd = pair[0],
        .loop = loop,
        .handler = count_frames,
        .dropped = count_dropped,
        .userdata = &owner,
    };

    testrun(install_handler(loop, &handler, cb_rtp_io));

    dropped_calls = 0;

    // an error event without an error at the socket, nothing to read
    app_unset_calls = 0;
    testrun(cb_rtp_io(pair[0], OV_EVENT_IO_ERR, &handler));
    testrun(cb_rtp_io(pair[0], OV_EVENT_IO_IN, &handler));
    testrun(0 == app_unset_calls);
    testrun(0 == dropped_calls);

    // an event of a socket which is not the one of the handler
    testrun(!cb_rtp_io(pair[1], OV_EVENT_IO_CLOSE, &handler));
    testrun(0 == app_unset_calls);
    testrun(0 == dropped_calls);

    /* the peer hung up: the owner is told (it was not, the app went
     * deaf without a word) */
    testrun(!cb_rtp_io(pair[0], OV_EVENT_IO_CLOSE, &handler));
    testrun(1 == app_unset_calls);
    testrun(pair[0] == app_unset_fd);
    testrun(1 == dropped_calls);
    testrun(pair[0] == dropped_fd);
    testrun(0 == dropped_error);
    testrun(&owner == dropped_userdata);

    /* An error which does not pass: a directory stands in for the socket,
     * read fails with EISDIR and it has no SO_ERROR. */
    for (size_t kind = 0; kind < 2; kind++) {

        int dir = open("/", O_RDONLY);
        testrun(-1 < dir);

        handler.fd = dir;
        app_unset_calls = 0;
        app_unset_fd = -1;
        dropped_calls = 0;

        testrun(!cb_rtp_io(
            dir, (0 == kind) ? OV_EVENT_IO_IN : OV_EVENT_IO_ERR, &handler));

        testrun(1 == app_unset_calls);
        testrun(dir == app_unset_fd);
        testrun(1 == dropped_calls);
        testrun(dir == dropped_fd);
        testrun(((0 == kind) ? EISDIR : ENOTSOCK) == dropped_error);

        // a handler without loop: nothing to unset, no crash
        handler.loop = 0;
        testrun(!cb_rtp_io(dir, OV_EVENT_IO_ERR, &handler));
        testrun(!cb_rtp_io(dir, OV_EVENT_IO_ERR, 0));
        testrun(1 == app_unset_calls);
        testrun(1 == dropped_calls);
        handler.loop = loop;

        close(dir);
    }

    loop->callback.unset = app_real_unset;
    loop = ov_event_loop_free(loop);

    close(pair[0]);
    close(pair[1]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_io_callback(void) {

    int pair[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_DGRAM, 0, pair));
    testrun(0 == fcntl(pair[0], F_SETFL, O_NONBLOCK));

    void *marker = &pair;

    struct fd_handler_struct handler = {
        .fd = -1,
        .handler = count_frames,
        .userdata = marker,
    };

    frames_received = 0;
    last_sequence_number = 0;

    // error or close without data: the socket is done
    // no error pending: kept; the peer hung up: not
    testrun(cb_rtp_io(pair[0], OV_EVENT_IO_ERR, &handler));
    testrun(!cb_rtp_io(pair[0], OV_EVENT_IO_CLOSE, &handler));

    // nothing to read (yet): go on
    testrun(cb_rtp_io(pair[0], OV_EVENT_IO_IN, &handler));
    testrun(0 == frames_received);

    // a socket which cannot be read
    testrun(!cb_rtp_io(-1, OV_EVENT_IO_IN, &handler));

    // something which is no RTP is dropped, the socket kept
    testrun(3 == write(pair[1], "abc", 3));
    testrun(cb_rtp_io(pair[0], OV_EVENT_IO_IN, &handler));
    testrun(0 == frames_received);
    // ... and was read
    testrun(cb_rtp_io(pair[0], OV_EVENT_IO_IN, &handler));
    testrun(0 == frames_received);

    // data along with an error is processed
    testrun(send_test_frame(pair[1], 4712));
    testrun(cb_rtp_io(pair[0], OV_EVENT_IO_IN | OV_EVENT_IO_ERR, &handler));
    testrun(1 == frames_received);
    testrun(4712 == last_sequence_number);

    testrun(send_test_frame(pair[1], 4713));
    testrun(cb_rtp_io(pair[0], OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, &handler));
    testrun(2 == frames_received);
    testrun(4713 == last_sequence_number);

    // a datagram larger than OV_UDP_PAYLOAD_OCTETS was truncated by the
    // read: it is dropped, the socket kept (macOS limits datagrams of
    // AF_UNIX to 2048 octets unless the buffer is larger)
    int octets = 65536;
    testrun(0 == setsockopt(pair[1], SOL_SOCKET, SO_SNDBUF, &octets,
                            sizeof(octets)));
    testrun(0 == setsockopt(pair[0], SOL_SOCKET, SO_RCVBUF, &octets,
                            sizeof(octets)));
    testrun(send_sized_frame(pair[1], 4800, OV_UDP_PAYLOAD_OCTETS + 1));
    testrun(cb_rtp_io(pair[0], OV_EVENT_IO_IN, &handler));
    testrun(2 == frames_received);
    testrun(4713 == last_sequence_number);

    // one of OV_UDP_PAYLOAD_OCTETS is not
    testrun(send_sized_frame(pair[1], 4801, OV_UDP_PAYLOAD_OCTETS));
    testrun(cb_rtp_io(pair[0], OV_EVENT_IO_IN, &handler));
    testrun(3 == frames_received);
    testrun(4801 == last_sequence_number);
    frames_received = 2;
    last_sequence_number = 4713;

    // nobody to hand the frame to: nothing is read
    testrun(send_test_frame(pair[1], 4714));
    testrun(!cb_rtp_io(pair[0], OV_EVENT_IO_IN, 0));
    testrun(2 == frames_received);
    // ... the frame is still there
    testrun(cb_rtp_io(pair[0], OV_EVENT_IO_IN, &handler));
    testrun(3 == frames_received);
    testrun(4714 == last_sequence_number);
    frames_received = 2;
    last_sequence_number = 4713;

    handler.handler = 0;
    testrun(send_test_frame(pair[1], 4715));
    testrun(cb_rtp_io(pair[0], OV_EVENT_IO_IN, &handler));
    testrun(2 == frames_received);
    testrun(4713 == last_sequence_number);
    handler.handler = count_frames;

    /* ------------------------------------------------------------------
     * Handler at the loop
     * ------------------------------------------------------------------ */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    testrun(!set_handler_fd(0, pair[0]));
    testrun(!set_handler_fd(&handler, -1));
    testrun(-1 == handler.fd);

    testrun(!install_handler(0, &handler, cb_rtp_io));
    testrun(!install_handler(loop, 0, cb_rtp_io));
    // no socket yet
    testrun(!install_handler(loop, &handler, cb_rtp_io));

    testrun(set_handler_fd(&handler, pair[0]));
    testrun(pair[0] == handler.fd);
    testrun(install_handler(loop, &handler, cb_rtp_io));

    testrun(send_test_frame(pair[1], 4716));

    for (size_t i = 0; (i < 100) && (2 == frames_received); i++)
        loop->run(loop, 10 * 1000);

    testrun(3 == frames_received);
    testrun(4716 == last_sequence_number);

    // without loop or handler nothing is uninstalled
    uninstall_handler(0, &handler);
    uninstall_handler(loop, 0);

    testrun(send_test_frame(pair[1], 4717));

    for (size_t i = 0; (i < 100) && (3 == frames_received); i++)
        loop->run(loop, 10 * 1000);

    testrun(4 == frames_received);

    uninstall_handler(loop, &handler);

    testrun(send_test_frame(pair[1], 4718));
    loop->run(loop, 5 * 1000);
    testrun(4 == frames_received);
    testrun(4717 == last_sequence_number);

    loop = ov_event_loop_free(loop);

    close(pair[0]);
    close(pair[1]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_sockets_and_defaults(void) {

    /* ------------------------------------------------------------------
     * Defaults
     * ------------------------------------------------------------------ */

    ov_socket_configuration cfg =
        or_default_rtp_socket((ov_socket_configuration){.type = UDP}, true);
    testrun(0 == strcmp(DEFAULT_RTP_INTERFACE, cfg.host));
    testrun(OV_DEFAULT_RTP_PORT == cfg.port);
    testrun(UDP == cfg.type);

    // without default port the system chooses one
    cfg = or_default_rtp_socket((ov_socket_configuration){.type = UDP}, false);
    testrun(0 == strcmp(DEFAULT_RTP_INTERFACE, cfg.host));
    testrun(0 == cfg.port);

    cfg = or_default_rtp_socket(
        (ov_socket_configuration){
            .type = UDP, .host = "127.0.0.1", .port = 4000},
        true);
    testrun(0 == strcmp("127.0.0.1", cfg.host));
    testrun(4000 == cfg.port);

    /* ------------------------------------------------------------------
     * RTP / RTCP sockets
     * ------------------------------------------------------------------ */

    // an interface which is none
    cfg = (ov_socket_configuration){.type = UDP, .host = "256.1.1.1"};
    testrun(-1 == create_media_socket(&cfg, false));

    cfg = (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"};
    int media_fd = create_media_socket(&cfg, false);
    testrun(-1 < media_fd);
    // the port it was bound to
    testrun(0 != cfg.port);

    ov_socket_configuration bound = {0};
    testrun(ov_socket_get_config(media_fd, &bound, 0, 0));
    testrun(bound.port == cfg.port);

    testrun(-1 == close_socket(media_fd, false));
    // closed indeed
    testrun(-1 == fcntl(media_fd, F_GETFD));

    /* ------------------------------------------------------------------
     * Getters / send without app, target or socket
     * ------------------------------------------------------------------ */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_rtp_app *app = ov_rtp_app_create(
        loop, (ov_rtp_app_config){
                  .rtp_handler = count_frames,
                  .rtp_socket = {.type = UDP, .host = "127.0.0.1"},
              });
    testrun(app);

    // as large as an app: its magic bytes are read wherever they are
    static ov_rtp_app foreign_object;
    memset(&foreign_object, 0, sizeof(foreign_object));
    ov_rtp_app *foreign = &foreign_object;

    testrun(0 == as_rtp_app(0));
    testrun(0 == as_rtp_app(foreign));
    testrun(app == as_rtp_app(app));

    ov_socket_configuration socket = {0};
    testrun(!ov_rtp_app_get_rtp_socket(app, 0));
    testrun(!ov_rtp_app_get_rtp_socket(0, &socket));
    testrun(!ov_rtp_app_get_rtp_socket((ov_rtp_app *)foreign, &socket));
    testrun(0 == socket.port);
    testrun(-1 == ov_rtp_app_get_rtp_sd(0));
    testrun(-1 == ov_rtp_app_get_rtp_sd((ov_rtp_app *)foreign));

    // what is no app is not freed
    testrun(0 == ov_rtp_app_free((ov_rtp_app *)foreign));

    testrun(ov_rtp_app_get_rtp_socket(app, &socket));
    testrun(0 != socket.port);
    testrun(0 == strcmp("127.0.0.1", socket.host));

    ov_rtp_frame_expansion data = {
        .version = RTP_VERSION_2,
        .sequence_number = 1,
    };

    ov_rtp_frame *frame = ov_rtp_frame_encode(&data);
    testrun(frame);

    int sender = ov_socket_create(
        (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"}, false, 0);
    testrun(-1 < sender);

    frames_received = 0;

    // no socket to send from
    testrun(!ov_rtp_app_send_socket(-1, frame, socket, IPV4));

    // a target which is no address
    ov_socket_configuration no_address = socket;
    strcpy(no_address.host, "no address");
    testrun(!ov_rtp_app_send_socket(sender, frame, no_address, IPV4));

    // an IPv6 target cannot be reached from an IPv4 socket
    ov_socket_configuration v6 = socket;
    strcpy(v6.host, "::1");
    testrun(!ov_rtp_app_send_socket(sender, frame, v6, IPV6));

    testrun(!ov_rtp_app_send_socket(sender, 0, socket, IPV4));

    loop->run(loop, 2 * 1000);
    testrun(0 == frames_received);

    testrun(ov_rtp_app_send_socket(sender, frame, socket, IPV4));

    for (size_t i = 0; (i < 100) && (0 == frames_received); i++)
        loop->run(loop, 10 * 1000);

    testrun(1 == frames_received);

    frame = ov_rtp_frame_free(frame);
    close(sender);

    int sd = ov_rtp_app_get_rtp_sd(app);
    testrun(-1 < sd);
    testrun(0 == ov_rtp_app_free(app));
    // the socket of the app is closed with it
    testrun(-1 == fcntl(sd, F_GETFD));

    loop = ov_event_loop_free(loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

static int check_reception_after_connection_refused(void) {

    /* End to end: the socket of an app sends to a peer which is not up
     * yet (ECONNREFUSED comes back), the app stays in the loop, and the
     * frames of the peer are received once it is there. */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    int owner = 0;

    ov_rtp_app *app = ov_rtp_app_create(
        loop, (ov_rtp_app_config){
                  .rtp_handler = count_frames,
                  .rtp_handler_userdata = &owner,
                  .socket_dropped = count_dropped,
                  .rtp_socket = {.type = UDP, .host = "127.0.0.1"},
              });
    testrun(app);

    int fd = ov_rtp_app_get_rtp_sd(app);
    testrun(-1 < fd);

    /* The peer: a socket connected to itself (it takes nothing of the
     * app, the datagram of the app is answered with "port unreachable") */

    struct sockaddr_in peer = {.sin_family = AF_INET};
    peer.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(peer);

    int remote = socket(AF_INET, SOCK_DGRAM, 0);
    testrun(-1 < remote);
    testrun(0 == bind(remote, (struct sockaddr *)&peer, sizeof(peer)));
    testrun(0 == getsockname(remote, (struct sockaddr *)&peer, &len));
    testrun(0 == connect(remote, (struct sockaddr *)&peer, sizeof(peer)));

    testrun(0 == connect(fd, (struct sockaddr *)&peer, sizeof(peer)));

    frames_received = 0;
    dropped_calls = 0;

    testrun(send_test_frame(fd, 1));

    // the error arrives (or ICMP is filtered: then there is none to take)
    struct pollfd pfd = {.fd = fd, .events = POLLIN};
    bool refused = (1 == poll(&pfd, 1, 2000));

    /* The loop takes the error: until then the socket is reported (poll
     * does not take it). Waited for as long as needed (bounded), not for a
     * fixed time which a slow host may not keep. */

    for (size_t i = 0; (i < 400) && (1 == poll(&pfd, 1, 0)); i++)
        loop->run(loop, 5 * 1000);

    testrun(0 == poll(&pfd, 1, 0));

    int pending = -1;
    socklen_t plen = sizeof(pending);
    testrun(0 == getsockopt(fd, SOL_SOCKET, SO_ERROR, &pending, &plen));
    testrun(0 == pending);
    testrun(0 == dropped_calls);
    testrun(0 == frames_received);

    // the peer is up now
    struct sockaddr_in local = {0};
    len = sizeof(local);
    testrun(0 == getsockname(fd, (struct sockaddr *)&local, &len));
    testrun(0 == connect(remote, (struct sockaddr *)&local, sizeof(local)));
    testrun(send_test_frame(remote, 4712));

    for (size_t i = 0; (i < 100) && (0 == frames_received); i++)
        loop->run(loop, 10 * 1000);

    testrun(1 == frames_received);
    testrun(4712 == last_sequence_number);
    testrun(0 == dropped_calls);

    close(remote);
    testrun(0 == ov_rtp_app_free(app));
    loop = ov_event_loop_free(loop);

    if (!refused) {
        return fprintf(stdout,
                       "\t[SKIPPED]\t%s no ECONNREFUSED on this host (ICMP "
                       "filtered?), only reception checked\n",
                       __FUNCTION__);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct {
    ov_rtp_app *app;
    size_t calls;
} FreeingOwner;

static void free_app_when_dropped(int fd, int error, void *userdata) {

    UNUSED(fd);
    UNUSED(error);

    FreeingOwner *owner = userdata;
    owner->calls++;
    owner->app = ov_rtp_app_free(owner->app);
}

static int check_free_within_socket_dropped(void) {

    /* The app MAY be freed within socket_dropped: nothing of it is used
     * after the callback (run with ASan to see a use after free). */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    for (size_t kind = 0; kind < 2; kind++) {

        FreeingOwner owner = {0};

        owner.app = ov_rtp_app_create(
            loop, (ov_rtp_app_config){
                      .rtp_handler = count_frames,
                      .rtp_handler_userdata = &owner,
                      .socket_dropped = free_app_when_dropped,
                      .rtp_socket = {.type = UDP, .host = "127.0.0.1"},
                  });
        testrun(owner.app);

        int fd = ov_rtp_app_get_rtp_sd(owner.app);
        testrun(-1 < fd);

        struct fd_handler_struct *handler = &owner.app->rtp;

        if (0 == kind) {

            // the peer hung up
            testrun(!cb_rtp_io(fd, OV_EVENT_IO_CLOSE, handler));

        } else {

            /* An error which does not pass: a directory stands in for the
             * socket (read fails with EISDIR), the app closes it when it is
             * freed */
            testrun(loop->callback.unset(loop, fd, 0));
            close(fd);

            fd = open("/", O_RDONLY);
            testrun(-1 < fd);
            handler->fd = fd;

            testrun(!cb_rtp_io(fd, OV_EVENT_IO_IN, handler));
        }

        testrun(1 == owner.calls);
        testrun(0 == owner.app);

        // its socket is closed with it
        testrun(-1 == fcntl(fd, F_GETFD));

        for (size_t i = 0; i < 5; i++)
            loop->run(loop, 1000);
    }

    loop = ov_event_loop_free(loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_rtp_app", test_ov_rtp_app_create, test_ov_rtp_app_send,
            check_io_callback, check_io_callback_takes_pending_error,
            check_io_callback_error_policy,
            check_sockets_and_defaults,
            check_reception_after_connection_refused,
            check_free_within_socket_dropped);
