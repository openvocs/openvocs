/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_mixer_loop_test.c
        @author         Markus

        @date           2022-11-10


        ------------------------------------------------------------------------
*/
#include "ov_mixer_loop.c"
#include <ov_base/ov_utils.h>
#include <ov_test/testrun.h>

struct userdata {

    ov_mc_loop_data data;
    char buffer[2048];
    size_t bytes;
    ov_socket_data remote;
};

/*----------------------------------------------------------------------------*/

static bool userdata_clear(struct userdata *data) {

    memset(data->buffer, 0, 2048);
    data->bytes = 0;
    data->data = (ov_mc_loop_data){0};
    data->remote = (ov_socket_data){0};
    return true;
}

/*----------------------------------------------------------------------------*/

static void cb_io(void *userdata, const ov_mc_loop_data *data,
                  const uint8_t *buffer, size_t bytes,
                  const ov_socket_data *remote) {

    struct userdata *d = (struct userdata *)userdata;
    userdata_clear(d);
    d->bytes = bytes;
    d->data = *data;
    d->remote = *remote;
    memcpy(d->buffer, buffer, bytes);
    return;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_mixer_loop_create(void) {

    struct userdata userdata = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_mixer_loop_config config =
        (ov_mixer_loop_config){.loop = loop,
                            .data = (ov_mc_loop_data){.socket.host = "229.0.0."
                                                                     "1",
                                                      .socket.port = 12345,
                                                      .socket.type = UDP,
                                                      .name = "loop1",
                                                      .volume = 50},
                            .callback.userdata = &userdata,
                            .callback.io = cb_io};

    ov_mixer_loop *l = ov_mixer_loop_create(config);
    testrun(l);
    testrun(ov_mixer_loop_cast(l));
    testrun(l->rtp_fhd > 0);

    testrun(NULL == ov_mixer_loop_free(l));

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_loop_free(void) {

    struct userdata userdata = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_mixer_loop_config config =
        (ov_mixer_loop_config){.loop = loop,
                            .data = (ov_mc_loop_data){.socket.host = "229.0.0."
                                                                     "1",
                                                      .socket.port = 12345,
                                                      .socket.type = UDP,
                                                      .name = "loop1",
                                                      .volume = 50},
                            .callback.userdata = &userdata,
                            .callback.io = cb_io};

    ov_mixer_loop *l = ov_mixer_loop_create(config);
    testrun(l);
    testrun(ov_mixer_loop_cast(l));

    testrun(NULL == ov_mixer_loop_free(l));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_loop_cast(void) {

    struct userdata userdata = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_mixer_loop_config config =
        (ov_mixer_loop_config){.loop = loop,
                            .data = (ov_mc_loop_data){.socket.host = "229.0.0."
                                                                     "1",
                                                      .socket.port = 12345,
                                                      .socket.type = UDP,
                                                      .name = "loop1",
                                                      .volume = 50},
                            .callback.userdata = &userdata,
                            .callback.io = cb_io};

    ov_mixer_loop *l = ov_mixer_loop_create(config);
    testrun(l);
    testrun(ov_mixer_loop_cast(l));

    for (size_t i = 0; i < 0xffff; i++) {

        l->magic_byte = i;

        if (i == OV_MIXER_LOOP_MAGIC_BYTES) {
            testrun(ov_mixer_loop_cast(l));
        } else {
            testrun(!ov_mixer_loop_cast(l));
        }
    }

    l->magic_byte = OV_MIXER_LOOP_MAGIC_BYTES;

    testrun(NULL == ov_mixer_loop_free(l));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_loop_set_volume(void) {

    struct userdata userdata = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_mixer_loop_config config =
        (ov_mixer_loop_config){.loop = loop,
                            .data = (ov_mc_loop_data){.socket.host = "229.0.0."
                                                                     "1",
                                                      .socket.port = 12345,
                                                      .socket.type = UDP,
                                                      .name = "loop1",
                                                      .volume = 50},
                            .callback.userdata = &userdata,
                            .callback.io = cb_io};

    ov_mixer_loop *l = ov_mixer_loop_create(config);
    testrun(l);

    testrun(ov_mixer_loop_set_volume(l, 10));
    testrun(l->config.data.volume == 10);
    testrun(ov_mixer_loop_set_volume(l, 20));
    testrun(l->config.data.volume == 20);
    testrun(ov_mixer_loop_set_volume(l, 30));
    testrun(l->config.data.volume == 30);

    testrun(NULL == ov_mixer_loop_free(l));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_loop_get_volume(void) {

    struct userdata userdata = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_mixer_loop_config config =
        (ov_mixer_loop_config){.loop = loop,
                            .data = (ov_mc_loop_data){.socket.host = "229.0.0."
                                                                     "1",
                                                      .socket.port = 12345,
                                                      .socket.type = UDP,
                                                      .name = "loop1",
                                                      .volume = 50},
                            .callback.userdata = &userdata,
                            .callback.io = cb_io};

    ov_mixer_loop *l = ov_mixer_loop_create(config);
    testrun(l);
    testrun(ov_mixer_loop_cast(l));

    testrun(ov_mixer_loop_set_volume(l, 10));
    testrun(ov_mixer_loop_get_volume(l) == 10);
    testrun(ov_mixer_loop_set_volume(l, 20));
    testrun(ov_mixer_loop_get_volume(l) == 20);
    testrun(ov_mixer_loop_set_volume(l, 30));
    testrun(ov_mixer_loop_get_volume(l) == 30);

    testrun(NULL == ov_mixer_loop_free(l));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_loop_to_value(void) {

    struct userdata userdata = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_mixer_loop_config config =
        (ov_mixer_loop_config){.loop = loop,
                            .data = (ov_mc_loop_data){.socket.host = "229.0.0."
                                                                     "1",
                                                      .socket.port = 12345,
                                                      .socket.type = UDP,
                                                      .name = "loop1",
                                                      .volume = 50},
                            .callback.userdata = &userdata,
                            .callback.io = cb_io};

    ov_mixer_loop *l = ov_mixer_loop_create(config);
    testrun(l);
    testrun(ov_mixer_loop_cast(l));

    testrun(ov_mixer_loop_set_volume(l, 10));

    ov_value *val = ov_mixer_loop_to_value(l);
    testrun(val);
    // ov_value_dump(stdout, val);
    val = ov_value_free(val);

    testrun(NULL == ov_mixer_loop_free(l));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_multicast_sender(void) {

    struct userdata userdata = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_mixer_loop_config config =
        (ov_mixer_loop_config){.loop = loop,
                            .data = (ov_mc_loop_data){.socket.host = "229.0.0."
                                                                     "1",
                                                      .socket.port = 12345,
                                                      .socket.type = UDP,
                                                      .name = "loop1",
                                                      .volume = 50},
                            .callback.userdata = &userdata,
                            .callback.io = cb_io};

    ov_mixer_loop *l = ov_mixer_loop_create(config);
    testrun(l);

    // some datagram of a known sender at some UDP socket

    ov_socket_configuration udp =
        (ov_socket_configuration){.host = "127.0.0.1", .port = 0, .type = UDP};

    int receiver = ov_socket_create(udp, false, NULL);
    int sender = ov_socket_create(udp, false, NULL);
    testrun(receiver > 0);
    testrun(sender > 0);

    ov_socket_data local_receiver = {0};
    ov_socket_data local_sender = {0};
    testrun(ov_socket_get_data(receiver, &local_receiver, NULL));
    testrun(ov_socket_get_data(sender, &local_sender, NULL));
    testrun(0 != local_sender.port);

    testrun(4 == sendto(sender, "test", 4, 0,
                        (struct sockaddr *)&local_receiver.sa,
                        sizeof(struct sockaddr_in)));

    usleep(10000);

    testrun(io_multicast(receiver, OV_EVENT_IO_IN, l));
    testrun(4 == userdata.bytes);
    testrun(0 == memcmp(userdata.buffer, "test", 4));
    testrun(local_sender.port == userdata.remote.port);
    testrun(0 == strcmp("127.0.0.1", userdata.remote.host));

    /* A datagram larger than the buffer is dropped, not passed on cut */
    userdata_clear(&userdata);
    uint8_t big[OV_UDP_PAYLOAD_OCTETS + 100];
    memset(big, 0x80, sizeof(big));
    int sndbuf = 65536;
    setsockopt(sender, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));
    testrun((ssize_t)sizeof(big) ==
            sendto(sender, big, sizeof(big), 0,
                   (struct sockaddr *)&local_receiver.sa,
                   sizeof(struct sockaddr_in)));

    usleep(10000);

    testrun(io_multicast(receiver, OV_EVENT_IO_IN, l));
    testrun(0 == userdata.bytes);

    // the next one is read
    testrun(4 == sendto(sender, "next", 4, 0,
                        (struct sockaddr *)&local_receiver.sa,
                        sizeof(struct sockaddr_in)));
    usleep(10000);
    testrun(io_multicast(receiver, OV_EVENT_IO_IN, l));
    testrun(4 == userdata.bytes);
    testrun(0 == memcmp(userdata.buffer, "next", 4));

    // nothing there: no error (non blocking)
    userdata_clear(&userdata);
    testrun(ov_socket_ensure_nonblocking(receiver));
    testrun(io_multicast(receiver, OV_EVENT_IO_IN, l));
    testrun(0 == userdata.bytes);
    testrun(0 == l->recv_error.count);

    /* Any other error is counted and logged, at most one per interval */
    int closed = dup(receiver);
    testrun(-1 != closed);
    close(closed);
    testrun(io_multicast(closed, OV_EVENT_IO_IN, l));
    testrun(1 == l->recv_error.count);
    testrun(1 == l->recv_error.logged);
    testrun(0 != l->recv_error.last_usec);
    testrun(io_multicast(closed, OV_EVENT_IO_IN, l));
    testrun(io_multicast(closed, OV_EVENT_IO_IN, l));
    testrun(3 == l->recv_error.count);
    testrun(1 == l->recv_error.logged);
    testrun(2 == l->recv_error.since);

    // the interval is over: logged again
    l->recv_error.last_usec -= RECV_ERROR_LOG_INTERVAL_USECS;
    testrun(io_multicast(closed, OV_EVENT_IO_IN, l));
    testrun(4 == l->recv_error.count);
    testrun(2 == l->recv_error.logged);
    testrun(0 == l->recv_error.since);
    testrun(0 == userdata.bytes);

    close(receiver);
    close(sender);

    testrun(NULL == ov_mixer_loop_free(l));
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

int check_volume_and_errors(void) {

    struct userdata userdata = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_mixer_loop_config config = (ov_mixer_loop_config){
        .loop = loop,
        .data = (ov_mc_loop_data){.socket.host = "229.0.0.1",
                                  .socket.port = 12345,
                                  .socket.type = UDP,
                                  .name = "loop1",
                                  .volume = 0},
        .callback.userdata = &userdata,
        .callback.io = cb_io};

    /* A muted loop was joined with 50 */
    ov_mixer_loop *l = ov_mixer_loop_create(config);
    testrun(l);
    testrun(0 == ov_mixer_loop_get_volume(l));

    /* Without userdata the log of an error read NULL */
    testrun(!io_multicast(l->rtp_fhd, OV_EVENT_IO_ERR, NULL));

    /* On an error the socket stayed, nothing was received anymore */
    testrun(io_multicast(l->rtp_fhd, OV_EVENT_IO_ERR, l));
    testrun(l->rtp_fhd > 0);

    testrun(NULL == ov_mixer_loop_free(l));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool refuse_set(ov_event_loop *self, int socket, uint8_t events,
                       void *userdata,
                       bool (*callback)(int socket_fd, uint8_t events,
                                        void *userdata)) {

    UNUSED(self);
    UNUSED(socket);
    UNUSED(events);
    UNUSED(userdata);
    UNUSED(callback);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool run_until_open(ov_event_loop *loop, ov_mixer_loop *l,
                           uint64_t max_usec) {

    const uint64_t end = ov_time_get_current_time_usecs() + max_usec;

    while ((-1 == l->rtp_fhd) && (ov_time_get_current_time_usecs() < end))
        loop->run(loop, 10000);

    return -1 != l->rtp_fhd;
}

/* The loop stayed silent for good if it could not be joined again at once */
int check_joined_again(void) {

    struct userdata userdata = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_mixer_loop_config config = (ov_mixer_loop_config){
        .loop = loop,
        .data = (ov_mc_loop_data){.socket.host = "229.0.0.1",
                                  .socket.port = 12345,
                                  .socket.type = UDP,
                                  .name = "loop1",
                                  .volume = 50},
        .callback.userdata = &userdata,
        .callback.io = cb_io};

    ov_mixer_loop *l = ov_mixer_loop_create(config);
    testrun(l);

    g_reopen_interval_usecs = 50 * 1000;

    bool (*set)(ov_event_loop *, int, uint8_t, void *,
                bool (*)(int, uint8_t, void *)) = loop->callback.set;

    // no socket can be set for a while
    loop->callback.set = refuse_set;

    testrun(io_multicast(l->rtp_fhd, OV_EVENT_IO_ERR, l));
    testrun(-1 == l->rtp_fhd);
    testrun(OV_TIMER_INVALID != l->reopen.timer);
    testrun(!run_until_open(loop, l, 200 * 1000));
    testrun(OV_TIMER_INVALID != l->reopen.timer);

    loop->callback.set = set;

    testrun(run_until_open(loop, l, 5 * 1000 * 1000));
    testrun(OV_TIMER_INVALID == l->reopen.timer);

    // one which fails right away is not opened at once
    g_reopen_interval_usecs = REOPEN_INTERVAL_USECS;
    testrun(io_multicast(l->rtp_fhd, OV_EVENT_IO_CLOSE, l));
    testrun(-1 == l->rtp_fhd);
    testrun(OV_TIMER_INVALID != l->reopen.timer);

    // freed while it waits
    testrun(NULL == ov_mixer_loop_free(l));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_loop_refuses_socket(void) {

    struct userdata userdata = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_mixer_loop_config config = (ov_mixer_loop_config){
        .loop = loop,
        .data = (ov_mc_loop_data){.socket.host = "229.0.0.1",
                                  .socket.port = 12345,
                                  .socket.type = UDP,
                                  .name = "loop1",
                                  .volume = 200},
        .callback.userdata = &userdata,
        .callback.io = cb_io};

    ov_mixer_loop *l = ov_mixer_loop_create(config);
    testrun(l);
    testrun(100 == ov_mixer_loop_get_volume(l));

    bool (*set)(ov_event_loop *, int, uint8_t, void *,
                bool (*)(int, uint8_t, void *)) = loop->callback.set;
    loop->callback.set = refuse_set;

    // no new loop, and the socket of it is not left open
    testrun(!ov_mixer_loop_create(config));

    // not joined again: without socket, but still valid and to be freed
    testrun(io_multicast(l->rtp_fhd, OV_EVENT_IO_CLOSE, l));
    testrun(-1 == l->rtp_fhd);

    // an error of a socket already closed joins again once it is possible
    loop->callback.set = set;
    testrun(OV_TIMER_INVALID != l->reopen.timer);
    testrun(ov_event_loop_timer_unset(loop, l->reopen.timer, NULL));
    testrun(cb_reopen(l->reopen.timer, l));
    testrun(-1 != l->rtp_fhd);

    testrun(NULL == ov_mixer_loop_free(l));

    // data no loop is created of
    config.data.name[0] = 0;
    testrun(!ov_mixer_loop_create(config));
    config.data.socket.host[0] = 0;
    testrun(!ov_mixer_loop_create(config));
    config.loop = NULL;
    testrun(!ov_mixer_loop_create(config));
    testrun(0 == ov_mixer_loop_get_volume(NULL));
    testrun(!ov_mixer_loop_set_volume(NULL, 1));
    testrun(!ov_mixer_loop_to_value(NULL));
    testrun(-1 == open_mc_udp_socket(NULL, 1));

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static uint32_t refuse_timer(ov_event_loop *loop, uint64_t usec, void *data,
                             bool (*callback)(uint32_t, void *)) {

    UNUSED(loop);
    UNUSED(usec);
    UNUSED(data);
    UNUSED(callback);
    return OV_TIMER_INVALID;
}

static int test_ov_mixer_loop_check(void) {

    struct userdata userdata = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_mixer_loop_config config = (ov_mixer_loop_config){
        .loop = loop,
        .data = (ov_mc_loop_data){.socket.host = "229.0.0.1",
                                  .socket.port = 12345,
                                  .socket.type = UDP,
                                  .name = "loop1",
                                  .volume = 50},
        .callback.userdata = &userdata,
        .callback.io = cb_io};

    testrun(!ov_mixer_loop_check(NULL));

    ov_mixer_loop *l = ov_mixer_loop_create(config);
    testrun(l);
    int fd = l->rtp_fhd;
    testrun(ov_mixer_loop_check(l));
    testrun(fd == l->rtp_fhd);
    testrun(0 == l->reopen.last_usec);

    // the membership is gone, as with an interface which is created again
    testrun(ov_mc_socket_drop_membership(l->rtp_fhd));
    testrun(ov_mixer_loop_check(l));
    testrun(0 != l->reopen.last_usec);
    testrun(!ov_mc_socket_membership_lost(l->rtp_fhd));

    // the socket fails, and there is no timer to open it later
    uint32_t (*timer_set)(ov_event_loop *, uint64_t, void *,
                          bool (*)(uint32_t, void *)) = loop->timer.set;
    loop->timer.set = refuse_timer;
    testrun(io_multicast(l->rtp_fhd, OV_EVENT_IO_ERR, l));
    testrun(-1 == l->rtp_fhd);
    testrun(OV_TIMER_INVALID == l->reopen.timer);

    bool (*set)(ov_event_loop *, int, uint8_t, void *,
                bool (*)(int, uint8_t, void *)) = loop->callback.set;
    loop->callback.set = refuse_set;
    testrun(!ov_mixer_loop_check(l));
    testrun(-1 == l->rtp_fhd);
    loop->callback.set = set;
    testrun(ov_mixer_loop_check(l));
    testrun(-1 != l->rtp_fhd);
    loop->timer.set = timer_set;

    // with a timer it is left to it
    testrun(io_multicast(l->rtp_fhd, OV_EVENT_IO_ERR, l));
    testrun(OV_TIMER_INVALID != l->reopen.timer);
    testrun(!ov_mixer_loop_check(l));

    testrun(NULL == ov_mixer_loop_free(l));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_mixer_loop_create);
    testrun_test(test_ov_mixer_loop_free);
    testrun_test(test_ov_mixer_loop_cast);

    testrun_test(test_ov_mixer_loop_set_volume);
    testrun_test(test_ov_mixer_loop_get_volume);

    testrun_test(test_ov_mixer_loop_to_value);
    testrun_test(test_io_multicast_sender);

    testrun_test(check_volume_and_errors);
    testrun_test(check_loop_refuses_socket);
    testrun_test(check_joined_again);
    testrun_test(test_ov_mixer_loop_check);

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
