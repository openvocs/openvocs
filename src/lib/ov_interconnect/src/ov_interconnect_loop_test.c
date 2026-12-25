/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_interconnect_loop_test.c
        @author         Töpfer, Markus

        @date           2026-01-15


        ------------------------------------------------------------------------
*/
#ifndef _GNU_SOURCE
#define _GNU_SOURCE // unshare
#endif

#include "ov_interconnect_loop.c"
#include <ov_test/testrun.h>

#include <fcntl.h>
#include <poll.h>

#ifdef __linux__
#include <sched.h>
#include <sys/wait.h>
#endif

#include <ov_net/ov_event_loop.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER
 *
 *      The loops are tested without base: an ov_interconnect opens the
 *      sockets of all of its interfaces and starts mixer processes.
 *      Whatever a loop does with its base is done with NULL, which the
 *      functions of the base it uses here refuse.
 *
 *      The "multicast group" of the tests is a UDP socket at 127.0.0.1.
 *
 *      ------------------------------------------------------------------------
 */

#define TEST_INTERVAL_USECS (10 * 1000)

static int test_socket(ov_socket_configuration *config) {

    int socket = ov_socket_create(
        (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"}, false,
        NULL);

    if (-1 == socket)
        return -1;

    ov_socket_data local = {0};

    if (!ov_socket_ensure_nonblocking(socket) ||
        !ov_socket_get_data(socket, &local, NULL)) {
        close(socket);
        return -1;
    }

    *config = (ov_socket_configuration){.type = UDP, .port = local.port};
    strncpy(config->host, local.host, OV_HOST_NAME_MAX - 1);

    return socket;
}

/*----------------------------------------------------------------------------*/

static ssize_t test_receive(int socket, uint8_t *buffer, size_t size) {

    struct pollfd pfd = {.fd = socket, .events = POLLIN};
    if (1 == poll(&pfd, 1, 100))
        return recv(socket, buffer, size, 0);

    return -1;
}

/*----------------------------------------------------------------------------*/

static ov_interconnect_loop_config test_config(ov_event_loop *loop,
                                               ov_socket_configuration group) {

    ov_interconnect_loop_config config = {

        .loop = loop,
        .name = "loop",
        .multicast = group,
        .internal = (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"},
    };

    return config;
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_interconnect_loop_create(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_socket_configuration group = {0};
    int socket = test_socket(&group);
    testrun(-1 != socket);

    ov_interconnect_loop_config config = test_config(loop, group);

    config.loop = NULL;
    testrun(!ov_interconnect_loop_create(config));

    config = test_config(loop, group);
    config.name[0] = 0;
    testrun(!ov_interconnect_loop_create(config));

    config = test_config(loop, group);
    config.multicast.host[0] = 0;
    testrun(!ov_interconnect_loop_create(config));

    config = test_config(loop, group);
    config.multicast.port = 0;
    testrun(!ov_interconnect_loop_create(config));

    config = test_config(loop, group);
    config.internal.host[0] = 0;
    testrun(!ov_interconnect_loop_create(config));

    /* No socket at the internal host. The create went on with socket -1
     * after the log. */
    config = test_config(loop, group);
    strcpy(config.internal.host, "256.256.256.256");
    testrun(!ov_interconnect_loop_create(config));

    // unterminated name
    config = test_config(loop, group);
    memset(config.name, 'n', OV_HOST_NAME_MAX);

    ov_interconnect_loop *self = ov_interconnect_loop_create(config);
    testrun(self);
    testrun(OV_HOST_NAME_MAX - 1 ==
            strlen(ov_interconnect_loop_get_name(self)));
    testrun(NULL == ov_interconnect_loop_free(self));

    config = test_config(loop, group);

    self = ov_interconnect_loop_create(config);
    testrun(self);

    testrun(-1 != self->socket);
    testrun(0 != self->local.port);
    testrun(0 == strcmp("127.0.0.1", self->local.host));

    // a UDP socket of its own, whatever the type and port of the config
    testrun(self->local.port != group.port);

    testrun(0 == strcmp("loop", ov_interconnect_loop_get_name(self)));
    testrun(NULL == ov_interconnect_loop_get_name(NULL));

    // 0 is "no SSRC"
    testrun(0 != ov_interconnect_loop_get_ssrc(self));
    testrun(self->ssrc == ov_interconnect_loop_get_ssrc(self));
    testrun(0 == ov_interconnect_loop_get_ssrc(NULL));

    ov_interconnect_loop *other = ov_interconnect_loop_create(config);
    testrun(other);
    testrun(ov_interconnect_loop_get_ssrc(self) !=
            ov_interconnect_loop_get_ssrc(other));
    testrun(self->local.port != other->local.port);
    testrun(NULL == ov_interconnect_loop_free(other));

    // no mixer
    testrun(!ov_interconnect_loop_has_mixer(NULL));
    testrun(!ov_interconnect_loop_has_mixer(self));
    testrun(-1 == ov_interconnect_loop_get_mixer(NULL));
    testrun(0 == ov_interconnect_loop_get_mixer(self));
    testrun(!ov_interconnect_loop_assign_mixer(NULL));
    testrun(!ov_interconnect_loop_unassign_mixer(NULL, 1));

    self->mixer.socket = 5;
    testrun(ov_interconnect_loop_has_mixer(self));
    testrun(5 == ov_interconnect_loop_get_mixer(self));

    // assigned already
    testrun(ov_interconnect_loop_assign_mixer(self));

    // not the mixer of the loop
    testrun(ov_interconnect_loop_unassign_mixer(self, 6));
    testrun(ov_interconnect_loop_has_mixer(self));
    testrun(ov_interconnect_loop_unassign_mixer(self, 5));
    testrun(!ov_interconnect_loop_has_mixer(self));

    // where the mixer is told to send to
    ov_mixer_forward forward = ov_interconnect_loop_get_forward(self);
    testrun(self->ssrc == forward.ssrc);
    testrun(100 == forward.payload_type);
    testrun(UDP == forward.socket.type);
    testrun(self->local.port == forward.socket.port);
    testrun(0 == strcmp("127.0.0.1", forward.socket.host));

    forward = ov_interconnect_loop_get_forward(NULL);
    testrun(0 == forward.ssrc);
    testrun(0 == forward.socket.port);

    // what the mixer is told to join
    ov_mc_loop_data data = ov_interconnect_loop_get_loop_data(self);
    testrun(0 == strcmp("loop", data.name));
    testrun(group.port == data.socket.port);
    testrun(0 == strcmp(group.host, data.socket.host));

    data = ov_interconnect_loop_get_loop_data(NULL);
    testrun(0 == data.name[0]);

    testrun(NULL == ov_interconnect_loop_free(self));
    testrun(NULL == ov_interconnect_loop_free(NULL));

    close(socket);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_interconnect_loop_send(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_socket_configuration group = {0};
    ov_socket_configuration other = {0};

    int socket = test_socket(&group);
    int socket_other = test_socket(&other);

    testrun(-1 != socket);
    testrun(-1 != socket_other);

    ov_interconnect_loop *self =
        ov_interconnect_loop_create(test_config(loop, group));
    testrun(self);

    uint8_t frame[100] = {0};
    uint8_t buffer[200] = {0};

    for (size_t i = 0; i < sizeof(frame); i++)
        frame[i] = i;

    testrun(!ov_interconnect_loop_send(NULL, frame, sizeof(frame)));
    testrun(!ov_interconnect_loop_send(self, NULL, sizeof(frame)));
    testrun(!ov_interconnect_loop_send(self, frame, 0));

    testrun(ov_interconnect_loop_send(self, frame, sizeof(frame)));

    testrun(sizeof(frame) == test_receive(socket, buffer, sizeof(buffer)));
    testrun(0 == memcmp(frame, buffer, sizeof(frame)));
    testrun(-1 == recv(socket_other, buffer, sizeof(buffer), 0));

    // duplicate to another loop
    ov_mc_loop_data dest = {.socket = other};

    testrun(!ov_interconnect_loop_duplicate(NULL, dest, true));
    testrun(ov_interconnect_loop_duplicate(self, dest, true));

    frame[0] = 0xff;
    memset(buffer, 0, sizeof(buffer));

    testrun(ov_interconnect_loop_send(self, frame, sizeof(frame)));

    testrun(sizeof(frame) == test_receive(socket, buffer, sizeof(buffer)));
    testrun(0 == memcmp(frame, buffer, sizeof(frame)));

    memset(buffer, 0, sizeof(buffer));

    testrun(sizeof(frame) ==
            test_receive(socket_other, buffer, sizeof(buffer)));
    testrun(0 == memcmp(frame, buffer, sizeof(frame)));

    /* A second one does not replace the first one, and each is off alone */

    ov_socket_configuration third = {0};
    int socket_third = test_socket(&third);
    testrun(-1 != socket_third);

    ov_mc_loop_data dest_third = {.socket = third, .name = "third"};
    testrun(ov_interconnect_loop_duplicate(self, dest_third, true));
    // again: not sent twice
    testrun(ov_interconnect_loop_duplicate(self, dest_third, true));

    testrun(ov_interconnect_loop_send(self, frame, sizeof(frame)));
    testrun(sizeof(frame) == test_receive(socket, buffer, sizeof(buffer)));
    testrun(sizeof(frame) ==
            test_receive(socket_other, buffer, sizeof(buffer)));
    testrun(sizeof(frame) ==
            test_receive(socket_third, buffer, sizeof(buffer)));

    testrun(ov_interconnect_loop_duplicate(self, dest, false));
    testrun(ov_interconnect_loop_duplicate(self, dest, false));
    testrun(ov_interconnect_loop_send(self, frame, sizeof(frame)));
    testrun(sizeof(frame) == test_receive(socket, buffer, sizeof(buffer)));
    testrun(sizeof(frame) ==
            test_receive(socket_third, buffer, sizeof(buffer)));

    struct pollfd none = {.fd = socket_other, .events = POLLIN};
    testrun(0 == poll(&none, 1, 10));
    none.fd = socket_third;
    testrun(0 == poll(&none, 1, 10));

    testrun(ov_interconnect_loop_duplicate(self, dest_third, false));
    testrun(0 == self->bridges.count);

    // as many as there is space for
    for (size_t i = 0; i < IMPL_LOOP_BRIDGES_MAX; i++) {
        snprintf(dest_third.name, sizeof(dest_third.name), "%zu", i);
        testrun(ov_interconnect_loop_duplicate(self, dest_third, true));
    }
    testrun(!ov_interconnect_loop_duplicate(self, dest, true));
    testrun(IMPL_LOOP_BRIDGES_MAX == self->bridges.count);
    self->bridges.count = 0;
    close(socket_third);

    // no address, nothing to send to
    strcpy(dest.socket.host, "not an address");
    testrun(!ov_interconnect_loop_duplicate(self, dest, true));
    testrun(0 == self->bridges.count);

    /* A duplicate which cannot be sent is not the failure of the loop.
     * The result was the one of the duplicate. */

    dest.socket = other;
    testrun(ov_interconnect_loop_duplicate(self, dest, true));
    self->bridges.to[0].len = 1;

    testrun(ov_interconnect_loop_send(self, frame, sizeof(frame)));
    testrun(sizeof(frame) == test_receive(socket, buffer, sizeof(buffer)));
    testrun(-1 == recv(socket_other, buffer, sizeof(buffer), 0));

    // off again
    testrun(ov_interconnect_loop_duplicate(self, dest, false));

    testrun(ov_interconnect_loop_send(self, frame, sizeof(frame)));
    testrun(sizeof(frame) == test_receive(socket, buffer, sizeof(buffer)));
    struct pollfd pfd_other = {.fd = socket_other, .events = POLLIN};
    testrun(0 == poll(&pfd_other, 1, 10));
    testrun(-1 == recv(socket_other, buffer, sizeof(buffer), 0));

    // ... and a loop which cannot send at all
    strcpy(self->config.multicast.host, "not an address");
    testrun(!ov_interconnect_loop_send(self, frame, sizeof(frame)));

    testrun(NULL == ov_interconnect_loop_free(self));

    close(socket);
    close(socket_other);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_from_mixer(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_socket_configuration group = {0};

    // the mixer of the test
    int socket = test_socket(&group);
    testrun(-1 != socket);

    ov_interconnect_loop *self =
        ov_interconnect_loop_create(test_config(loop, group));
    testrun(self);

    struct sockaddr_storage dest = {0};
    testrun(ov_socket_fill_sockaddr_storage(&dest, AF_INET, self->local.host,
                                            self->local.port));

    // RTP version 2, payload type 100, 160 bytes
    uint8_t rtp[172] = {0x80, 100, 0, 1, 0, 0, 0, 1, 0, 0, 0x12, 0x34};

    testrun(0 == self->sequence_number);

    /* Unassigned loop must reject incoming UDP packets (anti-injection) */
    testrun(sizeof(rtp) == sendto(socket, rtp, sizeof(rtp), 0,
                                  (struct sockaddr *)&dest,
                                  sizeof(struct sockaddr_in)));
    ov_event_loop_run(loop, TEST_INTERVAL_USECS);
    testrun(0 == self->sequence_number);

    /* ... and whoever reaches the socket must not be able to flood the
     * log: the first datagram ignored is logged, the next ones counted. */
    testrun(1 == self->ignored[IGNORED_UNASSIGNED].logged);
    testrun(0 == self->ignored[IGNORED_UNASSIGNED].suppressed);

    for (uint64_t i = 1; i < 6; i++) {

        testrun(sizeof(rtp) == sendto(socket, rtp, sizeof(rtp), 0,
                                      (struct sockaddr *)&dest,
                                      sizeof(struct sockaddr_in)));
        ov_event_loop_run(loop, TEST_INTERVAL_USECS);
        testrun(0 == self->sequence_number);
        testrun(1 == self->ignored[IGNORED_UNASSIGNED].logged);
        testrun(i == self->ignored[IGNORED_UNASSIGNED].suppressed);
    }

    testrun(0 == self->ignored[IGNORED_UNAUTHORIZED].logged);

    /* A mixer at some other host: its datagrams are ignored the same way.
     * That is another reason, with a first message of its own - it was
     * counted with the datagrams of the loop without mixer, and not to be
     * seen in the log. */
    snprintf(self->mixer.remote.host, sizeof(self->mixer.remote.host), "%s",
             "192.0.2.1");
    char internal[OV_HOST_NAME_MAX] = {0};
    memcpy(internal, self->local.host, sizeof(internal));
    strcpy(self->local.host, "192.0.2.2");

    testrun(sizeof(rtp) == sendto(socket, rtp, sizeof(rtp), 0,
                                  (struct sockaddr *)&dest,
                                  sizeof(struct sockaddr_in)));
    ov_event_loop_run(loop, TEST_INTERVAL_USECS);
    testrun(0 == self->sequence_number);
    testrun(1 == self->ignored[IGNORED_UNAUTHORIZED].logged);
    testrun(0 == self->ignored[IGNORED_UNAUTHORIZED].suppressed);

    testrun(sizeof(rtp) == sendto(socket, rtp, sizeof(rtp), 0,
                                  (struct sockaddr *)&dest,
                                  sizeof(struct sockaddr_in)));
    ov_event_loop_run(loop, TEST_INTERVAL_USECS);
    testrun(1 == self->ignored[IGNORED_UNAUTHORIZED].logged);
    testrun(1 == self->ignored[IGNORED_UNAUTHORIZED].suppressed);

    testrun(1 == self->ignored[IGNORED_UNASSIGNED].logged);
    testrun(5 == self->ignored[IGNORED_UNASSIGNED].suppressed);

    /* The mixer is connected with the loopback address, and sends from the
     * one of the internal network: both are of this host */
    snprintf(self->mixer.remote.host, sizeof(self->mixer.remote.host), "%s",
             "127.0.0.1");
    ov_socket_data source = {.host = "192.0.2.7"};
    testrun(!is_source_of_mixer(self, &source));
    strcpy(self->local.host, "192.0.2.7");
    testrun(is_source_of_mixer(self, &source));
    strcpy(source.host, "192.0.2.8");
    testrun(!is_source_of_mixer(self, &source));
    memcpy(self->local.host, internal, sizeof(internal));
    strcpy(source.host, "127.0.0.1");
    testrun(is_source_of_mixer(self, &source));

    /* Authorize the test mixer host before exercising normal RTP forwarding */
    snprintf(self->mixer.remote.host, sizeof(self->mixer.remote.host), "%s",
             group.host);

    /* The frames are handed to the base with the sequence number of the
     * loop. There is no base here: the frame is read, encoded and
     * refused by ov_interconnect_loop_io. */

    for (uint16_t i = 1; i < 4; i++) {

        testrun(sizeof(rtp) == sendto(socket, rtp, sizeof(rtp), 0,
                                      (struct sockaddr *)&dest,
                                      sizeof(struct sockaddr_in)));

        ov_event_loop_run(loop, TEST_INTERVAL_USECS);
        testrun(i == self->sequence_number);
    }

    // not RTP: too short, and a header which announces more than there is
    uint8_t garbage[172] = {0x9f, 100, 0, 1};

    testrun(4 == sendto(socket, garbage, 4, 0, (struct sockaddr *)&dest,
                        sizeof(struct sockaddr_in)));
    ov_event_loop_run(loop, TEST_INTERVAL_USECS);

    testrun(20 == sendto(socket, garbage, 20, 0, (struct sockaddr *)&dest,
                         sizeof(struct sockaddr_in)));
    ov_event_loop_run(loop, TEST_INTERVAL_USECS);

    // what is no RTP is ignored without a message of its own each time
    testrun(1 == self->ignored[IGNORED_NO_RTP].logged);
    testrun(1 == self->ignored[IGNORED_NO_RTP].suppressed);
    testrun(1 == self->ignored[IGNORED_UNAUTHORIZED].logged);
    testrun(1 == self->ignored[IGNORED_UNAUTHORIZED].suppressed);
    testrun(1 == self->ignored[IGNORED_UNASSIGNED].logged);
    testrun(5 == self->ignored[IGNORED_UNASSIGNED].suppressed);

    // an empty datagram
    testrun(0 == sendto(socket, garbage, 0, 0, (struct sockaddr *)&dest,
                        sizeof(struct sockaddr_in)));
    ov_event_loop_run(loop, TEST_INTERVAL_USECS);

    testrun(3 == self->sequence_number);

    /* larger than the buffer: dropped, not taken cut short (recvfrom
     * took the first OV_UDP_PAYLOAD_OCTETS as RTP) */
    uint8_t big[OV_UDP_PAYLOAD_OCTETS + 100] = {0x80, 100};

    testrun(sizeof(big) == sendto(socket, big, sizeof(big), 0,
                                  (struct sockaddr *)&dest,
                                  sizeof(struct sockaddr_in)));
    ov_event_loop_run(loop, TEST_INTERVAL_USECS);
    testrun(3 == self->sequence_number);

    // nothing left of it at the socket
    uint8_t probe[10] = {0};
    testrun(-1 == recv(self->socket, probe, sizeof(probe), MSG_DONTWAIT));

    // the largest datagram read
    testrun(OV_UDP_PAYLOAD_OCTETS == sendto(socket, big,
                                            OV_UDP_PAYLOAD_OCTETS, 0,
                                            (struct sockaddr *)&dest,
                                            sizeof(struct sockaddr_in)));
    ov_event_loop_run(loop, TEST_INTERVAL_USECS);
    testrun(4 == self->sequence_number);

    // the callback itself
    testrun(!io_from_mixer(self->socket, OV_EVENT_IO_IN, NULL));
    testrun(0 == self->ignored[IGNORED_SOCKET_ERROR].logged);

    /* An error of the socket was a debug message. It is an error now,
     * limited as the other ones, and the socket stays as it is. */

    int fd_before = self->socket;

    testrun(io_from_mixer(self->socket, OV_EVENT_IO_CLOSE, self));
    testrun(1 == self->ignored[IGNORED_SOCKET_ERROR].logged);
    testrun(0 == self->ignored[IGNORED_SOCKET_ERROR].suppressed);

    testrun(io_from_mixer(self->socket, OV_EVENT_IO_ERR, self));
    testrun(io_from_mixer(self->socket, OV_EVENT_IO_ERR | OV_EVENT_IO_IN,
                          self));
    testrun(1 == self->ignored[IGNORED_SOCKET_ERROR].logged);
    testrun(2 == self->ignored[IGNORED_SOCKET_ERROR].suppressed);

    testrun(fd_before == self->socket);
    testrun(-1 != fcntl(self->socket, F_GETFD));
    testrun(0 == ov_socket_take_error(self->socket));

    // the other reasons are not touched
    testrun(1 == self->ignored[IGNORED_NO_RTP].logged);
    testrun(1 == self->ignored[IGNORED_NO_RTP].suppressed);

    // ... and the socket still receives
    testrun(sizeof(rtp) == sendto(socket, rtp, sizeof(rtp), 0,
                                  (struct sockaddr *)&dest,
                                  sizeof(struct sockaddr_in)));
    ov_event_loop_run(loop, TEST_INTERVAL_USECS);
    testrun(5 == self->sequence_number);

    /* After a hang up the event loop drops the socket - here by hand. It
     * got no datagram any more, for good: it is set again by a timer. */

    testrun(OV_TIMER_INVALID != self->register_timer);
    ov_event_loop_unset(loop, self->socket, NULL);

    testrun(sizeof(rtp) == sendto(socket, rtp, sizeof(rtp), 0,
                                  (struct sockaddr *)&dest,
                                  sizeof(struct sockaddr_in)));
    ov_event_loop_run(loop, TEST_INTERVAL_USECS);
    testrun(5 == self->sequence_number);

    // one timer for one hang up, however often it is told
    uint32_t timer = self->register_timer;
    testrun(io_from_mixer(self->socket, OV_EVENT_IO_CLOSE, self));
    testrun(timer == self->register_timer);

    // an error without hang up leaves the socket with the event loop
    testrun(ov_event_loop_timer_unset(loop, timer, NULL));
    self->register_timer = OV_TIMER_INVALID;
    testrun(io_from_mixer(self->socket, OV_EVENT_IO_ERR, self));
    testrun(OV_TIMER_INVALID == self->register_timer);

    testrun(io_from_mixer(self->socket, OV_EVENT_IO_CLOSE, self));
    testrun(OV_TIMER_INVALID != self->register_timer);

    // when the timer is due (that one is the next one of the event loop)
    ov_event_loop_run(loop, REGISTER_AGAIN_USEC + TEST_INTERVAL_USECS);

    // (a busy host: the time of the run was over before)
    for (size_t i = 0; (i < 100) && (6 != self->sequence_number); i++)
        ov_event_loop_run(loop, TEST_INTERVAL_USECS);

    testrun(OV_TIMER_INVALID == self->register_timer);
    testrun(6 == self->sequence_number);

    testrun(!socket_register_again(0, NULL));

    uint64_t unlogged = 0;
    testrun(!ignored_due(NULL, IGNORED_NO_RTP, &unlogged));
    testrun(!ignored_due(self, IGNORED_REASONS, &unlogged));

    // nothing to read (EAGAIN): no error
    testrun(io_from_mixer(self->socket, OV_EVENT_IO_IN, self));
    testrun(6 == self->sequence_number);

    // a timer which is pending goes with the loop
    testrun(io_from_mixer(self->socket, OV_EVENT_IO_CLOSE, self));
    testrun(OV_TIMER_INVALID != self->register_timer);

    // the socket is gone with the loop
    int fd = self->socket;
    testrun(NULL == ov_interconnect_loop_free(self));
    testrun(-1 == fcntl(fd, F_GETFD));

    close(socket);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool timer_noop(uint32_t timer, void *userdata) {

    UNUSED(timer);
    UNUSED(userdata);
    return true;
}

/*----------------------------------------------------------------------------*/

/* A hang up while the event loop has no timer left: the socket was never
 * set again, the loop got no audio of its mixer any more, and nobody was
 * told. It is set with the next frame sent to the loop now. */
int test_register_again_without_timer(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_socket_configuration group = {0};
    int socket = test_socket(&group);
    testrun(-1 != socket);

    ov_interconnect_loop *self =
        ov_interconnect_loop_create(test_config(loop, group));
    testrun(self);

    snprintf(self->mixer.remote.host, sizeof(self->mixer.remote.host), "%s",
             group.host);

    struct sockaddr_storage dest = {0};
    testrun(ov_socket_fill_sockaddr_storage(&dest, AF_INET, self->local.host,
                                            self->local.port));

    uint8_t rtp[172] = {0x80, 100, 0, 1, 0, 0, 0, 1, 0, 0, 0x12, 0x34};
    uint8_t frame[100] = {0};
    uint8_t buffer[200] = {0};

    // all timers of the event loop are taken
    uint32_t timers[10000] = {0};
    size_t taken = 0;
    for (; taken < sizeof(timers) / sizeof(timers[0]); taken++) {
        timers[taken] =
            ov_event_loop_timer_set(loop, 3600000000ULL, NULL, timer_noop);
        if (OV_TIMER_INVALID == timers[taken])
            break;
    }
    testrun(taken < sizeof(timers) / sizeof(timers[0]));

    // the hang up: the event loop drops the socket (here by hand)
    ov_event_loop_unset(loop, self->socket, NULL);
    testrun(io_from_mixer(self->socket, OV_EVENT_IO_CLOSE, self));
    testrun(OV_TIMER_INVALID == self->register_timer);
    testrun(self->register_pending);
    testrun(1 == self->ignored[IGNORED_NO_TIMER].logged);

    testrun(sizeof(rtp) == sendto(socket, rtp, sizeof(rtp), 0,
                                  (struct sockaddr *)&dest,
                                  sizeof(struct sockaddr_in)));
    ov_event_loop_run(loop, TEST_INTERVAL_USECS);
    testrun(0 == self->sequence_number);

    // the next frame to the loop sets the socket again
    testrun(ov_interconnect_loop_send(self, frame, sizeof(frame)));
    testrun(sizeof(frame) == test_receive(socket, buffer, sizeof(buffer)));
    testrun(!self->register_pending);

    // the datagram waiting at the socket, and the next one, are read
    ov_event_loop_run(loop, TEST_INTERVAL_USECS);
    testrun(sizeof(rtp) == sendto(socket, rtp, sizeof(rtp), 0,
                                  (struct sockaddr *)&dest,
                                  sizeof(struct sockaddr_in)));
    ov_event_loop_run(loop, TEST_INTERVAL_USECS);
    testrun(2 == self->sequence_number);

    // ... and so does the spare timer, with nobody talking
    ov_event_loop_unset(loop, self->socket, NULL);
    testrun(io_from_mixer(self->socket, OV_EVENT_IO_CLOSE, self));
    testrun(self->register_pending);
    ov_interconnect_i_loop_register_pending(self);
    testrun(!self->register_pending);
    testrun(sizeof(rtp) == sendto(socket, rtp, sizeof(rtp), 0,
                                  (struct sockaddr *)&dest,
                                  sizeof(struct sockaddr_in)));
    ov_event_loop_run(loop, TEST_INTERVAL_USECS);
    testrun(3 == self->sequence_number);

    for (size_t i = 0; i < taken; i++) {
        testrun(ov_event_loop_timer_unset(loop, timers[i], NULL));
    }

    testrun(NULL == ov_interconnect_loop_free(self));
    close(socket);
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_ignored_log_due(void) {

    ignored_log log = {0};
    uint64_t suppressed = 99;

    testrun(!ignored_log_due(NULL, 1, &suppressed));
    testrun(!ignored_log_due(&log, 1, NULL));
    testrun(0 == log.logged);

    // the first one is logged, whatever the clock says
    testrun(ignored_log_due(&log, 0, &suppressed));
    testrun(0 == suppressed);
    testrun(1 == log.logged);

    // nothing within the interval, but counted
    for (uint64_t i = 1; i <= 1000; i++) {

        suppressed = 99;
        testrun(!ignored_log_due(&log, i % IGNORED_LOG_INTERVAL_USEC,
                                 &suppressed));
        testrun(99 == suppressed);
        testrun(i == log.suppressed);
    }

    testrun(!ignored_log_due(&log, IGNORED_LOG_INTERVAL_USEC - 1, &suppressed));
    testrun(1 == log.logged);
    testrun(1001 == log.suppressed);

    // once the interval is over: one message with the number left out
    testrun(ignored_log_due(&log, IGNORED_LOG_INTERVAL_USEC, &suppressed));
    testrun(1001 == suppressed);
    testrun(0 == log.suppressed);
    testrun(2 == log.logged);

    // the interval starts again with that message
    testrun(!ignored_log_due(&log, 2 * IGNORED_LOG_INTERVAL_USEC - 1,
                             &suppressed));
    testrun(1 == log.suppressed);
    testrun(ignored_log_due(&log, 2 * IGNORED_LOG_INTERVAL_USEC, &suppressed));
    testrun(1 == suppressed);
    testrun(3 == log.logged);

    // a clock which goes back logs nothing in addition
    testrun(!ignored_log_due(&log, IGNORED_LOG_INTERVAL_USEC, &suppressed));
    testrun(3 == log.logged);
    testrun(1 == log.suppressed);

    // a quiet time, then the next one is logged at once
    testrun(ignored_log_due(&log, 100 * IGNORED_LOG_INTERVAL_USEC,
                            &suppressed));
    testrun(1 == suppressed);
    testrun(4 == log.logged);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A loop which replaces another one goes on with the SSRC of its session, and
 * with the sequence numbers of it */
int test_take_lanes(void) {

    ov_interconnect_loop former = {.session = (void *)&former,
                                   .ssrc = 17,
                                   .sequence_number = 4711};
    ov_interconnect_loop loop = {.ssrc = 18, .sequence_number = 1};

    ov_interconnect_i_loop_take_lanes(&loop, &former);
    testrun(loop.session && !former.session);
    testrun(17 == loop.ssrc);
    testrun(4711 == loop.sequence_number);

    // without session there is nobody who knows the former one
    former = (ov_interconnect_loop){.ssrc = 20, .sequence_number = 9};
    loop = (ov_interconnect_loop){.ssrc = 18, .sequence_number = 1};
    ov_interconnect_i_loop_take_lanes(&loop, &former);
    testrun(18 == loop.ssrc);
    testrun(1 == loop.sequence_number);

    // the remote of a lane knows it
    ov_interconnect_loop lane = {0};
    former = (ov_interconnect_loop){
        .ssrc = 20, .sequence_number = 9, .lanes = &lane};
    ov_interconnect_i_loop_take_lanes(&loop, &former);
    testrun(&lane == loop.lanes);
    testrun(!former.lanes);
    testrun(20 == loop.ssrc);
    testrun(9 == loop.sequence_number);

    // duplicated to the same loops, at the address they have now
    former = (ov_interconnect_loop){.local.sa.ss_family = AF_INET};
    loop = (ov_interconnect_loop){.local.sa.ss_family = AF_INET,
                                  .lanes = NULL};
    ov_mc_loop_data dest = {
        .socket = {.type = UDP, .host = "224.0.0.7", .port = 1000}};
    snprintf(dest.name, sizeof(dest.name), "other");
    testrun(ov_interconnect_loop_duplicate(&former, dest, true));

    ov_interconnect_i_loop_take_lanes(&loop, &former);
    testrun(1 == loop.bridges.count);
    testrun(0 == strcmp("other", loop.bridges.to[0].name));

    const struct sockaddr_in *sa =
        (const struct sockaddr_in *)&loop.bridges.to[0].sa;
    testrun(1000 == ntohs(sa->sin_port));

    dest.socket.port = 2000;
    ov_interconnect_i_loop_bridge_moved(&loop, "any", dest.socket);
    testrun(1000 == ntohs(sa->sin_port));
    ov_interconnect_i_loop_bridge_moved(&loop, "other", dest.socket);
    testrun(2000 == ntohs(sa->sin_port));
    testrun(1 == loop.bridges.count);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#ifdef __linux__

static bool ip(const char *command) { return 0 == system(command); }

#define IP_DUMMY(name, net)                                                    \
    "ip link add " name " type dummy && ip addr add " net ".1/24 dev " name    \
    " && ip link set " name " up multicast on"

#define IP_NETWORK                                                             \
    "ip link set lo up && " IP_DUMMY("dummy0", "10.99.0") " && "               \
    IP_DUMMY("dummy1", "10.98.0") " && ip route add default dev dummy0"

#define NETRUN(x)                                                              \
    do {                                                                       \
        if (!(x)) {                                                            \
            fprintf(stderr, "%s:%i failed: %s\n", __func__, __LINE__, #x);     \
            return 1;                                                          \
        }                                                                      \
    } while (0)

/* Member of the group at the interface with this address only */
static int join_group(const char *address,
                      const ov_socket_configuration *group) {

    struct ip_mreq request = {0};
    struct sockaddr_in sa = {.sin_family = AF_INET,
                             .sin_port = htons(group->port)};

    inet_pton(AF_INET, group->host, &sa.sin_addr);
    request.imr_multiaddr = sa.sin_addr;
    inet_pton(AF_INET, address, &request.imr_interface);

    const int on = 1;
    const int off = 0;

    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);

    if ((-1 < fd) &&
        ((0 != setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on))) ||
         (0 != setsockopt(fd, IPPROTO_IP, IP_MULTICAST_ALL, &off,
                          sizeof(off))) ||
         (0 != bind(fd, (const struct sockaddr *)&sa, sizeof(sa))) ||
         (0 != setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &request,
                          sizeof(request))))) {
        close(fd);
        fd = -1;
    }

    return fd;
}

/*----------------------------------------------------------------------------*/

static bool received(int member) {

    uint8_t buffer[20] = {0};
    return 10 == test_receive(member, buffer, sizeof(buffer));
}

/*----------------------------------------------------------------------------*/

static int groups_of_the_network(void) {

    const uint8_t frame[10] = {0x80};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    NETRUN(loop);

    const ov_socket_configuration group = {
        .type = UDP, .host = "239.1.2.3", .port = 12345};
    const ov_mc_loop_data other = {
        .name = "other",
        .socket = {.type = UDP, .host = "239.1.2.4", .port = 12345}};

    int member = join_group("10.99.0.1", &group);
    int member1 = join_group("10.98.0.1", &group);
    int member_other = join_group("10.99.0.1", &other.socket);
    NETRUN((-1 < member) && (-1 < member1) && (-1 < member_other));

    // a loopback address: the interface of the routing table
    ov_interconnect_loop *self =
        ov_interconnect_loop_create(test_config(loop, group));
    NETRUN(self);
    NETRUN(ov_interconnect_loop_duplicate(self, other, true));
    NETRUN(ov_interconnect_loop_send(self, frame, sizeof(frame)));
    NETRUN(received(member));
    NETRUN(received(member_other));
    NETRUN(!received(member1));

    // there is no route for a while, then another one
    NETRUN(ip("ip route del default"));
    NETRUN(!ov_interconnect_loop_send(self, frame, sizeof(frame)));
    NETRUN(0 != self->not_sent.logged_usec);
    const uint64_t logged = self->not_sent.logged_usec;
    NETRUN(!ov_interconnect_loop_send(self, frame, sizeof(frame)));
    NETRUN(logged == self->not_sent.logged_usec);
    NETRUN(0 < self->not_sent.failed);

    NETRUN(ip("ip route add default dev dummy1"));
    NETRUN(ov_interconnect_loop_send(self, frame, sizeof(frame)));
    NETRUN(received(member1));
    NETRUN(!received(member));
    ov_interconnect_loop_free(self);

    // the address of a network: its interface, whatever the route is
    ov_interconnect_loop_config config = test_config(loop, group);
    snprintf(config.internal.host, sizeof(config.internal.host), "10.99.0.1");
    self = ov_interconnect_loop_create(config);
    NETRUN(self);
    NETRUN(ov_interconnect_loop_send(self, frame, sizeof(frame)));
    NETRUN(received(member));
    NETRUN(!received(member1));
    ov_interconnect_loop_free(self);

    // the interface which is set
    NETRUN(ov_mc_socket_set_interface("10.99.0.1"));
    self = ov_interconnect_loop_create(test_config(loop, group));
    NETRUN(self);
    NETRUN(ov_interconnect_loop_send(self, frame, sizeof(frame)));
    NETRUN(received(member));
    NETRUN(!received(member1));

    // ... is created again: opened again, once per second at most
    NETRUN(ip("ip link del dummy0"));
    close(member);
    NETRUN(!ov_interconnect_loop_send(self, frame, sizeof(frame)));
    NETRUN(ip(IP_DUMMY("dummy0", "10.99.0")));
    member = join_group("10.99.0.1", &group);
    NETRUN(-1 < member);

    const uint64_t start = ov_time_get_current_time_usecs();
    bool sent = false;

    while (!sent && (ov_time_get_current_time_usecs() - start < 10000000)) {
        sent = ov_interconnect_loop_send(self, frame, sizeof(frame));
        if (!sent)
            usleep(20 * 1000);
    }

    NETRUN(sent);
    NETRUN(received(member));
    ov_interconnect_loop_free(self);

    // groups at the loopback interface
    NETRUN(ov_mc_socket_set_interface("127.0.0.1"));
    int member_lo = join_group("127.0.0.1", &group);
    NETRUN(-1 < member_lo);
    self = ov_interconnect_loop_create(test_config(loop, group));
    NETRUN(self);
    NETRUN(ov_interconnect_loop_send(self, frame, sizeof(frame)));
    NETRUN(received(member_lo));
    ov_interconnect_loop_free(self);

    close(member);
    close(member1);
    close(member_other);
    close(member_lo);
    ov_event_loop_free(loop);
    return 0;
}

#endif /* __linux__ */

/*----------------------------------------------------------------------------*/

/* The socket at the internal address sent to the groups as well: from a
 * loopback address, the one recommended, nobody on the network got it. */
int check_groups_of_the_network(void) {

#ifdef __linux__

    fflush(NULL);
    pid_t pid = fork();
    testrun(-1 != pid);

    if (0 == pid) {

        if ((0 != geteuid()) || (0 != unshare(CLONE_NEWNET)) ||
            !ip("{ " IP_NETWORK "; } 2>/dev/null"))
            _exit(77);

        int result = groups_of_the_network();
        fflush(NULL);
        _exit(result);
    }

    int status = -1;
    testrun(pid == waitpid(pid, &status, 0));
    testrun(WIFEXITED(status));

    if (77 == WEXITSTATUS(status)) {
        fprintf(stdout, "no network of its own (not root?): skipped\n");
        return testrun_log_success();
    }

    testrun(0 == WEXITSTATUS(status));
#endif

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
    testrun_test(test_ov_interconnect_loop_create);
    testrun_test(test_ov_interconnect_loop_send);
    testrun_test(test_io_from_mixer);
    testrun_test(test_register_again_without_timer);
    testrun_test(check_ignored_log_due);
    testrun_test(test_take_lanes);
    testrun_test(check_groups_of_the_network);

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
