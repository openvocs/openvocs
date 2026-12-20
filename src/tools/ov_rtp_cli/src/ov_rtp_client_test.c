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
        @file           ov_rtp_client_test.c

        ------------------------------------------------------------------------
*/

#include "ov_rtp_client.c"

#include <fcntl.h>
#include <ov_base/ov_registered_cache.h>
#include <ov_test/ov_test.h>

/*----------------------------------------------------------------------------*/

static bool socket_is_empty(int fd) {

    uint8_t buf[16];
    ssize_t r = recv(fd, buf, sizeof(buf), MSG_DONTWAIT);
    return (0 > r) && ((EAGAIN == errno) || (EWOULDBLOCK == errno));
}

/*----------------------------------------------------------------------------*/

static int test_receive_rtcp_handler(void) {

    int sv[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_DGRAM, 0, sv));

    ov_rtp_client client = {0};

    /* Garbage was not consumed by the decoder: an endless loop */
    uint8_t garbage[] = {0xff};
    testrun(sizeof(garbage) == send(sv[1], garbage, sizeof(garbage), 0));
    testrun(receive_rtcp_handler(sv[0], OV_EVENT_IO_IN, &client));
    testrun(socket_is_empty(sv[0]));

    uint8_t truncated[] = {0x81, 0xca, 0x00, 0x10, 0x00};
    testrun(sizeof(truncated) == send(sv[1], truncated, sizeof(truncated), 0));
    testrun(receive_rtcp_handler(sv[0], OV_EVENT_IO_IN, &client));
    testrun(socket_is_empty(sv[0]));

    /* An empty datagram was not read: signalled again, forever */
    testrun(0 == send(sv[1], garbage, 0, 0));
    testrun(receive_rtcp_handler(sv[0], OV_EVENT_IO_IN, &client));
    testrun(socket_is_empty(sv[0]));

    /* A valid SDES followed by garbage */
    ov_rtcp_message *msg = ov_rtcp_message_sdes("test", 1234);
    testrun(0 != msg);
    ov_buffer *encoded = ov_rtcp_message_encode(msg);
    msg = ov_rtcp_message_free(msg);
    testrun(0 != encoded);

    uint8_t data[512] = {0};
    testrun(encoded->length + 3 < sizeof(data));
    memcpy(data, encoded->start, encoded->length);
    size_t len = encoded->length + 3;
    encoded = ov_buffer_free(encoded);

    testrun((ssize_t)len == send(sv[1], data, len, 0));
    testrun(receive_rtcp_handler(sv[0], OV_EVENT_IO_IN, &client));
    testrun(socket_is_empty(sv[0]));

    close(sv[0]);
    close(sv[1]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_rtp_client_create(void) {

    ov_rtp_client_parameters cp = {
        .mode = SEND,
        .local_if = "127.0.0.1",
        .remote_if = "127.0.0.1",
        .remote_port = 55555,
    };

    ov_rtp_client_audio_parameters ap = {
        .general_config.sample_rate_hertz = 48000,
        .general_config.frame_length_usecs = 20000,
        .send.type = OV_SINUSOIDS,
        .send.sinusoids.frequency_hertz = 1000,
        .codec_name = "no such codec",
    };

    /* A failure closed fd 0 (sockets of 0 after calloc) */
    testrun(-1 < fcntl(0, F_GETFD));
    testrun(0 == ov_rtp_client_create(&cp, &ap));
    testrun(-1 < fcntl(0, F_GETFD));
    testrun(0 == g_event);

    cp.mode = RECEIVE;
    ap.receive.file_name = "/nonexistent/directory/out.pcm";
    testrun(0 == ov_rtp_client_create(&cp, &ap));
    testrun(-1 < fcntl(0, F_GETFD));

    /* A file that cannot be opened was ignored - a crash with the first
     * frame */
    ap.codec_name = "pcm16_signed";
    testrun(0 == ov_rtp_client_create(&cp, &ap));
    testrun(-1 < fcntl(0, F_GETFD));
    testrun(0 == g_event);

    /* An input file that cannot be read was ignored - a crash with the
     * first frame */
    cp.mode = SEND;
    ap.send.type = OV_FROM_FILE;
    ap.send.file.file_name = "/nonexistent/directory/in.pcm";
    testrun(0 == ov_rtp_client_create(&cp, &ap));
    testrun(-1 < fcntl(0, F_GETFD));

    /* Works */
    ap.send.type = OV_SINUSOIDS;
    ap.send.sinusoids.frequency_hertz = 1000;
    ov_rtp_client *client = ov_rtp_client_create(&cp, &ap);
    testrun(0 != client);
    testrun(g_event == client->event);
    testrun(-1 < client->udp_socket);
    testrun(-1 < client->rtcp_socket);
    testrun(0 != client->send.rtcp_dest_sockaddr);

    int udp = client->udp_socket;

    client = ov_rtp_client_free(client);
    testrun(0 == client);
    testrun(0 == g_event);

    /* closed once - by the client, not by the loop and the client */
    testrun(-1 == fcntl(udp, F_GETFD));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int tear_down(void) {

    ov_codec_factory_free(0);
    ov_registered_cache_free_all();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_rtp_client", test_receive_rtcp_handler,
            test_ov_rtp_client_create, tear_down);
