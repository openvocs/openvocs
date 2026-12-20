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
        @file           ov_rtp_client_receive_test.c

        ------------------------------------------------------------------------
*/

#include "ov_rtp_client_receive.c"

#include <ov_base/ov_registered_cache.h>
#include <ov_os/ov_os_event_loop.h>
#include <ov_test/ov_test.h>
#include <sys/socket.h>

/*----------------------------------------------------------------------------*/

static bool socket_is_empty(int fd) {

    uint8_t buf[16];
    ssize_t r = recv(fd, buf, sizeof(buf), MSG_DONTWAIT);
    return (0 > r) && ((EAGAIN == errno) || (EWOULDBLOCK == errno));
}

/*----------------------------------------------------------------------------*/

static size_t rtp(uint8_t *out, uint16_t seq, uint8_t const *payload,
                  size_t len) {

    uint8_t header[] = {0x80, 0x00, seq >> 8, seq & 0xff, 0, 0,
                        0,    0,    0,        0,          0, 1};
    memcpy(out, header, sizeof(header));
    memcpy(out + sizeof(header), payload, len);
    return sizeof(header) + len;
}

/*----------------------------------------------------------------------------*/

static off_t file_size(char const *path) {

    struct stat st = {0};
    if (0 != stat(path, &st))
        return -1;
    return st.st_size;
}

/*----------------------------------------------------------------------------*/

static int test_receive_to_file(void) {

    char path[] = "/tmp/ov_rtp_client_receive_test_XXXXXX";
    int tmp = mkstemp(path);
    testrun(-1 < tmp);

    /* An existing file was not truncated */
    testrun(10 == write(tmp, "0123456789", 10));
    close(tmp);

    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_DGRAM, 0, sv));

    ov_rtp_client_parameters cp = {.mode = RECEIVE};

    ov_rtp_client_audio_parameters ap = {
        .general_config.sample_rate_hertz = 48000,
        .general_config.frame_length_usecs = 20000,
        .receive.file_name = path,
    };

    ov_rtp_client client = {
        .mode = RECEIVE,
        .audio = ap,
        .udp_socket = sv[0],
        .rtcp_socket = -1,
    };

    client.receive.file.fd = -1;
    client.event = ov_os_event_loop(ov_event_loop_config_default());
    testrun(0 != client.event);

    ov_value *params = ov_value_object();
    testrun(ov_codec_parameters_set_sample_rate_hertz(params, 48000));
    client.codec =
        ov_codec_factory_get_codec(0, ov_codec_pcm16_signed_id(), 0, params);
    params = ov_value_free(params);
    testrun(0 != client.codec);

    testrun(setup_receiving_client(&client, &cp, &ap));
    testrun(-1 < client.receive.file.fd);
    testrun(0 == file_size(path));

    uint8_t datagram[2048] = {0};
    uint8_t payload[] = {1, 2, 3, 4};

    size_t len = rtp(datagram, 1, payload, sizeof(payload));
    testrun((ssize_t)len == send(sv[1], datagram, len, 0));
    testrun(receive_udp_handler(sv[0], OV_EVENT_IO_IN, &client));
    testrun(socket_is_empty(sv[0]));
    testrun(4 == file_size(path));

    /* The first packet is sent 5 times: it was written each time */
    testrun((ssize_t)len == send(sv[1], datagram, len, 0));
    testrun(receive_udp_handler(sv[0], OV_EVENT_IO_IN, &client));
    testrun(socket_is_empty(sv[0]));
    testrun(4 == file_size(path));

    /* An empty datagram was not read: signalled again, forever */
    testrun(0 == send(sv[1], datagram, 0, 0));
    testrun(receive_udp_handler(sv[0], OV_EVENT_IO_IN, &client));
    testrun(socket_is_empty(sv[0]));

    /* No RTP */
    testrun(3 == send(sv[1], "abc", 3, 0));
    testrun(receive_udp_handler(sv[0], OV_EVENT_IO_IN, &client));
    testrun(socket_is_empty(sv[0]));
    testrun(4 == file_size(path));

    /* RTP without payload */
    len = rtp(datagram, 2, payload, 0);
    testrun((ssize_t)len == send(sv[1], datagram, len, 0));
    testrun(receive_udp_handler(sv[0], OV_EVENT_IO_IN, &client));
    testrun(4 == file_size(path));

    /* A payload larger than a frame of 20 ms was dropped */
    uint8_t large[1920 + 64] = {0};
    len = rtp(datagram, 3, large, sizeof(large));
    testrun((ssize_t)len == send(sv[1], datagram, len, 0));
    testrun(receive_udp_handler(sv[0], OV_EVENT_IO_IN, &client));
    testrun(4 + (off_t)sizeof(large) == file_size(path));

    /* Sequence numbers wrapping */
    client.receive.last_sequence_number = UINT16_MAX;
    len = rtp(datagram, 0, payload, sizeof(payload));
    testrun((ssize_t)len == send(sv[1], datagram, len, 0));
    testrun(receive_udp_handler(sv[0], OV_EVENT_IO_IN, &client));
    testrun(0 == client.receive.last_sequence_number);

    shutdown_receiving_client(&client);
    testrun(-1 == client.receive.file.fd);
    testrun(0 == client.receive.file.codec);

    client.event->callback.unset(client.event, sv[0], 0);
    client.event = client.event->free(client.event);
    client.codec = ov_codec_free(client.codec);

    close(sv[0]);
    close(sv[1]);
    unlink(path);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_setup_write_to_file(void) {

    ov_rtp_client client = {
        .mode = RECEIVE,
        .audio.general_config.sample_rate_hertz = 48000,
        .audio.general_config.frame_length_usecs = 20000,
        .audio.receive.file_name = "/nonexistent/directory/out.pcm",
    };

    client.receive.file.fd = -1;

    /* Failed, but the output was set anyway */
    testrun(!setup_write_to_file(&client));
    testrun(-1 == client.receive.file.fd);
    testrun(0 == client.receive.output_pcm);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int tear_down(void) {

    ov_codec_factory_free(0);
    ov_registered_cache_free_all();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_rtp_client_receive", test_receive_to_file,
            test_setup_write_to_file, tear_down);
