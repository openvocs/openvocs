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
        @file           ov_interconnect_media_test.c
        @author         Töpfer, Markus

        @date           2026-01-15

        Unit tests for ov_interconnect_media.c.

        ------------------------------------------------------------------------
*/
#include "ov_interconnect_media.c"
#include "ov_interconnect_session_internal.h"
#include "ov_interconnect_test_helper.h"

#include <poll.h>

static bool get_first_session(const void *key, void *val, void *data) {

    if (!key)
        return true;

    ov_interconnect_session **out = (ov_interconnect_session **)data;
    if (!*out)
        *out = (ov_interconnect_session *)val;

    return true;
}

/*----------------------------------------------------------------------------*/

static ov_interconnect_session *first_session(ov_interconnect *self) {

    ov_interconnect_session *session = NULL;
    ov_dict_for_each(self->session.by_signaling, &session, get_first_session);
    return session;
}

/*----------------------------------------------------------------------------*/

/* Server and client instance: register, connect_media, DTLS handshake,
 * connect_loops. */
static bool instances_connected(ov_event_loop *loop, ov_interconnect *server,
                                ov_interconnect *client, uint64_t usecs) {

    uint64_t start = ov_time_get_current_time_usecs();

    while (ov_time_get_current_time_usecs() - start < usecs) {

        loop->run(loop, 10 * 1000);

        ov_interconnect_session *session = first_session(client);
        Peer *peer = ov_interconnect_i_peer_get(client, client->socket.signaling);

        // loops_added: SRTP is ready, the loops were sent to the server
        if (session && peer && first_session(server) &&
            ov_interconnect_session_loops_added(session) && !peer->sent.loops)
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

int check_interconnect(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));
    testrun(ov_interconnect_cast(self));

    ov_value *loops = generate_loop_config();
    testrun(loops);
    testrun(ov_interconnect_load_loops(self, loops));

    ov_interconnect_config config = self->config;

    config.socket.client = true;
    config.socket.mixer = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});
    config.socket.internal = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"});
    config.socket.media = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"});

    strcpy(config.name, "client");

    ov_interconnect *client = ov_interconnect_create(config);
    testrun(client);
    testrun(ov_interconnect_load_loops(client, loops));
    loops = ov_value_free(loops);

    // (1) the whole setup

    testrun(instances_connected(loop, self, client, 10000000));

    testrun(1 == ov_dict_count(self->session.by_signaling));
    testrun(1 == ov_dict_count(self->session.by_media_remote));
    testrun(1 == ov_dict_count(client->session.by_signaling));
    testrun(1 == ov_dict_count(client->session.by_media_remote));
    testrun(1 == ov_dict_count(self->peers));
    testrun(1 == ov_dict_count(client->peers));

    testrun(0 < client->socket.signaling);
    testrun(ov_interconnect_i_peer_is_registered(
        self, ov_interconnect_session_get_signaling_socket(first_session(self))));

    // the server did not send any password to the client
    testrun(!ov_interconnect_i_peer_is_registered(client, client->socket.signaling));

    // (2) mixers of both

    int mixer1 = add_mixer(self, loop, true);
    int mixer2 = add_mixer(self, loop, true);
    int mixer3 = add_mixer(self, loop, true);

    int mixer4 = add_mixer(client, loop, true);
    int mixer5 = add_mixer(client, loop, true);
    int mixer6 = add_mixer(client, loop, true);

    testrun(-1 != mixer1);
    testrun(-1 != mixer2);
    testrun(-1 != mixer3);
    testrun(-1 != mixer4);
    testrun(-1 != mixer5);
    testrun(-1 != mixer6);

    run_loop(loop, 200 * 1000);

    /* (3) the session of the client is reset (keepalive without response):
     * the connection is closed, the client connects and sets up the
     * session again */

    ov_interconnect_session *session = first_session(client);
    testrun(session);

    testrun(ov_interconnect_reset_session(
        client, "test", ov_interconnect_session_get_signaling_socket(session)));

    testrun(0 == ov_dict_count(client->session.by_signaling));
    testrun(0 == ov_dict_count(client->peers));
    testrun(-1 == client->socket.signaling);

    testrun(instances_connected(loop, self, client, 10000000));

    testrun(1 == ov_dict_count(self->session.by_signaling));
    testrun(1 == ov_dict_count(self->session.by_media_remote));
    testrun(1 == ov_dict_count(client->session.by_signaling));
    testrun(1 == ov_dict_count(client->session.by_media_remote));
    testrun(1 == ov_dict_count(self->peers));
    testrun(1 == ov_dict_count(client->peers));

    // (4) the same for a reset of the session of the server

    session = first_session(self);
    testrun(session);

    testrun(ov_interconnect_reset_session(
        self, "test", ov_interconnect_session_get_signaling_socket(session)));

    testrun(0 == ov_dict_count(self->session.by_signaling));
    testrun(0 == ov_dict_count(self->peers));

    // the client is told of the close
    run_loop(loop, 200 * 1000);

    testrun(instances_connected(loop, self, client, 10000000));

    testrun(1 == ov_dict_count(self->session.by_signaling));
    testrun(1 == ov_dict_count(client->session.by_signaling));

    // (5) the keepalive of both is answered: the sessions stay

    session = first_session(client);
    run_loop(loop, 3000000);
    testrun(session == first_session(client));

    // (6) the server is gone, the client stays without session

    testrun(NULL == ov_interconnect_free(self));
    run_loop(loop, 500 * 1000);

    testrun(0 == ov_dict_count(client->session.by_signaling));
    testrun(0 == ov_dict_count(client->session.by_media_remote));
    testrun(0 == ov_dict_count(client->peers));

    close(mixer1);
    close(mixer2);
    close(mixer3);
    close(mixer4);
    close(mixer5);
    close(mixer6);

    testrun(NULL == ov_interconnect_free(client));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool wait_readable(int socket, int msecs) {

    struct pollfd fd = {.fd = socket, .events = POLLIN};
    return (1 == poll(&fd, 1, msecs));
}

/*----------------------------------------------------------------------------*/

/* Sends the datagram to the media socket of the instance and hands it to
 * the IO function of the socket, as the eventloop does. False if the
 * datagram did not arrive, the result of the IO function is set in result. */
static bool media_io(ov_interconnect *self, int from, const uint8_t *buffer,
                     size_t size, bool *result) {

    struct sockaddr_storage media = {0};

    if (!ov_socket_fill_sockaddr_storage(&media, AF_INET,
                                         self->config.socket.media.host,
                                         self->config.socket.media.port))
        return false;

    if ((ssize_t)size != sendto(from, buffer, size, 0,
                                (struct sockaddr *)&media,
                                sizeof(struct sockaddr_in)))
        return false;

    if (!wait_readable(self->socket.media, 2000))
        return false;

    *result = ov_interconnect_i_io_external_media(self->socket.media,
                                                  OV_EVENT_IO_IN, self);
    return true;
}

/*----------------------------------------------------------------------------*/

/* Bytes of the datagram received within 2 seconds, -1 if there is none
 * within 50 msecs, when none is expected. */
static ssize_t udp_recv(int socket, uint8_t *buffer, size_t size,
                        bool expected) {

    if (!wait_readable(socket, expected ? 2000 : 50))
        return -1;

    return recv(socket, buffer, size, MSG_DONTWAIT);
}

/*----------------------------------------------------------------------------*/

int test_io_external_media(void) {

    uint8_t buffer[2048] = {0};

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    uint16_t port = 0;
    uint16_t port_other = 0;
    int udp = udp_open(&port);
    int other = udp_open(&port_other);
    testrun(-1 != udp);
    testrun(-1 != other);

    // the session of the media address of udp

    ov_interconnect_session_config config = {
        .base = self,
        .loop = loop,
        .dtls = self->dtls,
        .signaling = 4242,
        .keepalive_trigger_usec = 3600 * 1000 * 1000ull,
    };

    config.remote.media = (ov_socket_data){.host = "127.0.0.1", .port = port};

    ov_interconnect_session *session =
        ov_interconnect_i_session_create(self, config, 4242);
    testrun(session);

    bool result = false;

    // (1) STUN binding request: answered with the address it came from

    uint8_t request[20] = {0x00, 0x01, 0x00, 0x00, 0x21, 0x12, 0xa4, 0x42,
                           1,    2,    3,    4,    5,    6,    7,    8,
                           9,    10,   11,   12};

    testrun(media_io(self, udp, request, sizeof(request), &result));
    testrun(result);

    ssize_t bytes = udp_recv(udp, buffer, sizeof(buffer), true);
    testrun(32 == bytes);

    // binding success response with the transaction id of the request
    testrun(0x01 == buffer[0]);
    testrun(0x01 == buffer[1]);
    testrun(0x00 == buffer[2]);
    testrun(12 == buffer[3]);
    testrun(0 == memcmp(buffer + 4, request + 4, 16));

    // XOR-MAPPED-ADDRESS, IPv4, port and address XORed with the cookie
    testrun(0x00 == buffer[20]);
    testrun(0x20 == buffer[21]);
    testrun(0x00 == buffer[22]);
    testrun(8 == buffer[23]);
    testrun(0x01 == buffer[25]);
    testrun(port == (uint16_t)(((buffer[26] << 8) | buffer[27]) ^ 0x2112));
    testrun((127 ^ 0x21) == buffer[28]);
    testrun((0 ^ 0x12) == buffer[29]);
    testrun((0 ^ 0xa4) == buffer[30]);
    testrun((1 ^ 0x42) == buffer[31]);

    // a request with attributes gets the same response, and nothing of them
    uint8_t long_request[20 + 36] = {0x00, 0x01, 0x00, 36,   0x21, 0x12, 0xa4,
                                     0x42, 12,   11,   10,   9,    8,    7,
                                     6,    5,    4,    3,    2,    1,    0x80,
                                     0x22, 0x00, 32,   'x',  'x',  'x',  'x'};
    memset(long_request + 24, 'x', 32);

    testrun(media_io(self, udp, long_request, sizeof(long_request), &result));
    testrun(result);

    memset(buffer, 0, sizeof(buffer));
    bytes = udp_recv(udp, buffer, sizeof(buffer), true);
    testrun(32 == bytes);
    testrun(0x01 == buffer[0]);
    testrun(0x01 == buffer[1]);
    testrun(12 == buffer[3]);
    testrun(0 == memcmp(buffer + 8, long_request + 8, 12));
    testrun(0x20 == buffer[21]);
    testrun(port == (uint16_t)(((buffer[26] << 8) | buffer[27]) ^ 0x2112));

    // (2) STUN which is not answered

    // somebody who is not the remote of a session
    testrun(media_io(self, other, request, sizeof(request), &result));
    testrun(result);
    testrun(-1 == udp_recv(other, buffer, sizeof(buffer), false));

    struct {
        uint8_t byte0;
        uint8_t byte1;
        uint8_t length;
        uint8_t cookie;
        size_t size;
    } ignored[] = {
        {0x00, 0x01, 4, 0x21, 20},  // length is not the length
        {0x00, 0x01, 0, 0x20, 20},  // no magic cookie
        {0x00, 0x01, 0, 0x21, 19},  // no STUN header
        {0x00, 0x11, 0, 0x21, 20},  // binding indication
        {0x01, 0x11, 0, 0x21, 20},  // binding error response
        {0x00, 0x02, 0, 0x21, 20},  // request, which is no binding
        {0x01, 0x02, 0, 0x21, 20},  // success response, which is no binding
    };

    for (size_t i = 0; i < sizeof(ignored) / sizeof(ignored[0]); i++) {

        uint8_t frame[20] = {0};
        memcpy(frame, request, sizeof(frame));
        frame[0] = ignored[i].byte0;
        frame[1] = ignored[i].byte1;
        frame[3] = ignored[i].length;
        frame[4] = ignored[i].cookie;

        testrun(media_io(self, udp, frame, ignored[i].size, &result));
        testrun(result);
        testrun(-1 == udp_recv(udp, buffer, sizeof(buffer), false));
    }

    /* (3) STUN binding success response: the response of the keepalive of
     * the session, if it has the transaction id of it */

    uint8_t response[20] = {0x01, 0x01, 0x00, 0x00, 0x21, 0x12, 0xa4, 0x42,
                            21,   22,   23,   24,   25,   26,   27,   28,
                            29,   30,   31,   32};

    testrun(ov_interconnect_session_set_keepalive_error(session, 3));
    testrun(3 == session->keepalive.open);

    // no keepalive was sent
    testrun(0 == session->keepalive.tx_ids);
    testrun(media_io(self, udp, response, sizeof(response), &result));
    testrun(result);
    testrun(3 == session->keepalive.open);

    memcpy(session->keepalive.transaction_id[0], response + 8, 12);
    session->keepalive.tx_ids = 1;
    session->keepalive.tx_next = 1;

    // some other transaction
    response[19] = 33;
    testrun(media_io(self, udp, response, sizeof(response), &result));
    testrun(result);
    testrun(3 == session->keepalive.open);
    testrun(1 == session->keepalive.tx_ids);

    // not from the media address of the session
    response[19] = 32;
    testrun(media_io(self, other, response, sizeof(response), &result));
    testrun(result);
    testrun(3 == session->keepalive.open);
    testrun(1 == session->keepalive.tx_ids);

    testrun(media_io(self, udp, response, sizeof(response), &result));
    testrun(result);
    testrun(0 == session->keepalive.open);
    testrun(0 == session->keepalive.tx_ids);
    testrun(-1 == udp_recv(udp, buffer, sizeof(buffer), false));

    // (4) whatever is neither STUN, DTLS nor RTP is dropped (RFC 7983)

    uint8_t first[] = {4, 16, 19, 64, 79, 127, 192, 255};

    for (size_t i = 0; i < sizeof(first); i++) {

        uint8_t datagram[64] = {0};
        datagram[0] = first[i];

        testrun(media_io(self, udp, datagram, sizeof(datagram), &result));
        testrun(result);
        testrun(-1 == udp_recv(udp, buffer, sizeof(buffer), false));
        testrun(!session->dtls.ssl);
    }

    // (5) RTP and DTLS without session, or before the handshake

    uint8_t rtp[64] = {0x80, 96, 0, 1, 0, 0, 0, 1, 0, 0, 0, 5};
    uint8_t dtls[64] = {22, 0xfe, 0xfd};

    uint8_t limits_rtp[] = {128, 191};
    uint8_t limits_dtls[] = {20, 63};

    for (size_t i = 0; i < 2; i++) {

        rtp[0] = limits_rtp[i];
        dtls[0] = limits_dtls[i];

        testrun(media_io(self, other, rtp, sizeof(rtp), &result));
        testrun(result);
        testrun(media_io(self, other, dtls, sizeof(dtls), &result));
        testrun(result);
        testrun(media_io(self, udp, rtp, sizeof(rtp), &result));
        testrun(result);
        testrun(media_io(self, udp, dtls, sizeof(dtls), &result));
        testrun(result);

        testrun(-1 == udp_recv(udp, buffer, sizeof(buffer), false));
        testrun(-1 == udp_recv(other, buffer, sizeof(buffer), false));

        // no handshake was started by something which is no ClientHello
        testrun(!session->dtls.ssl);
        testrun(!session->dtls.handshaked);
    }

    ov_socket_data remote = {.host = "127.0.0.1", .port = port};
    ov_socket_data unknown = {.host = "127.0.0.1", .port = port_other};

    testrun(!io_external_media_rtp(NULL, rtp, sizeof(rtp), &remote));
    testrun(!io_external_media_rtp(self, NULL, sizeof(rtp), &remote));
    testrun(!io_external_media_rtp(self, rtp, 0, &remote));
    testrun(!io_external_media_rtp(self, rtp, sizeof(rtp), NULL));
    testrun(io_external_media_rtp(self, rtp, sizeof(rtp), &remote));
    testrun(io_external_media_rtp(self, rtp, sizeof(rtp), &unknown));

    testrun(!io_external_media_ssl(NULL, dtls, sizeof(dtls), &remote));
    testrun(!io_external_media_ssl(self, NULL, sizeof(dtls), &remote));
    testrun(!io_external_media_ssl(self, dtls, 0, &remote));
    testrun(!io_external_media_ssl(self, dtls, sizeof(dtls), NULL));
    testrun(io_external_media_ssl(self, dtls, sizeof(dtls), &remote));
    testrun(io_external_media_ssl(self, dtls, sizeof(dtls), &unknown));
    testrun(!session->dtls.ssl);

    // (6) the IO function without instance, socket or datagram

    uint16_t no_interconnect = 0;

    testrun(!ov_interconnect_i_io_external_media(self->socket.media,
                                                 OV_EVENT_IO_IN, NULL));
    testrun(!ov_interconnect_i_io_external_media(
        self->socket.media, OV_EVENT_IO_IN, &no_interconnect));

    // nothing to read
    testrun(ov_interconnect_i_io_external_media(self->socket.media,
                                                OV_EVENT_IO_IN, self));

    // no socket
    testrun(!ov_interconnect_i_io_external_media(-1, OV_EVENT_IO_IN, self));

    // close and error do not read: the datagram is still there

    struct sockaddr_storage media = {0};
    testrun(ov_socket_fill_sockaddr_storage(&media, AF_INET,
                                            self->config.socket.media.host,
                                            self->config.socket.media.port));
    testrun(sizeof(request) == sendto(udp, request, sizeof(request), 0,
                                      (struct sockaddr *)&media,
                                      sizeof(struct sockaddr_in)));
    testrun(wait_readable(self->socket.media, 2000));

    testrun(ov_interconnect_i_io_external_media(self->socket.media,
                                                OV_EVENT_IO_CLOSE, self));
    testrun(ov_interconnect_i_io_external_media(self->socket.media,
                                                OV_EVENT_IO_ERR, self));
    testrun(-1 == udp_recv(udp, buffer, sizeof(buffer), false));

    testrun(ov_interconnect_i_io_external_media(self->socket.media,
                                                OV_EVENT_IO_IN, self));
    testrun(32 == udp_recv(udp, buffer, sizeof(buffer), true));

    /* The same request at the start of a datagram larger than the buffer
     * (MSG_TRUNC): dropped, not answered, nothing left at the socket */

    uint8_t oversized[OV_UDP_PAYLOAD_OCTETS + SRTP_MAX_TRAILER_LEN + 100] = {0};
    memcpy(oversized, request, sizeof(request));
    testrun(sizeof(oversized) == sendto(udp, oversized, sizeof(oversized), 0,
                                        (struct sockaddr *)&media,
                                        sizeof(struct sockaddr_in)));
    testrun(wait_readable(self->socket.media, 2000));
    testrun(ov_interconnect_i_io_external_media(self->socket.media,
                                                OV_EVENT_IO_IN, self));
    testrun(-1 == udp_recv(udp, buffer, sizeof(buffer), false));
    testrun(-1 == recv(self->socket.media, buffer, sizeof(buffer),
                       MSG_DONTWAIT));
    testrun((EAGAIN == errno) || (EWOULDBLOCK == errno));

    // the request itself still is answered
    testrun(sizeof(request) == sendto(udp, request, sizeof(request), 0,
                                      (struct sockaddr *)&media,
                                      sizeof(struct sockaddr_in)));
    testrun(wait_readable(self->socket.media, 2000));
    testrun(ov_interconnect_i_io_external_media(self->socket.media,
                                                OV_EVENT_IO_IN, self));
    testrun(32 == udp_recv(udp, buffer, sizeof(buffer), true));

    // (7) RTP of a loop: for each session, none is an error

    ov_value *loops = generate_loop_config();
    testrun(ov_interconnect_load_loops(self, loops));
    loops = ov_value_free(loops);

    ov_interconnect_loop *one =
        (ov_interconnect_loop *)ov_interconnect_get_loop(self, "one");
    testrun(one);

    testrun(!ov_interconnect_loop_io(NULL, one, rtp, sizeof(rtp)));
    testrun(!ov_interconnect_loop_io(self, NULL, rtp, sizeof(rtp)));
    testrun(!ov_interconnect_loop_io(self, one, NULL, sizeof(rtp)));

    // nothing is sent to a session before its handshake is done
    testrun(ov_interconnect_session_add(session, "one", 1234));
    testrun(ov_interconnect_loop_io(self, one, rtp, sizeof(rtp)));
    testrun(-1 == udp_recv(udp, buffer, sizeof(buffer), false));

    struct container1 container = {
        .self = self, .loop = one, .buffer = rtp, .size = sizeof(rtp)};
    testrun(forward_loop_io_to_session(NULL, session, &container));
    testrun(forward_loop_io_to_session("x", session, &container));
    testrun(-1 == udp_recv(udp, buffer, sizeof(buffer), false));

    testrun(ov_interconnect_i_drop_session_by_signaling_socket(self, 4242));
    testrun(ov_interconnect_loop_io(self, one, rtp, sizeof(rtp)));

    // without session the STUN request is not answered any more
    testrun(media_io(self, udp, request, sizeof(request), &result));
    testrun(result);
    testrun(-1 == udp_recv(udp, buffer, sizeof(buffer), false));

    close(udp);
    close(other);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}


/* A session with a key for its keepalives: STUN without the
 * MESSAGE-INTEGRITY of the key is neither answered nor an answer. */
int test_io_stun_integrity(void) {

    uint8_t buffer[2048] = {0};

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    uint16_t port = 0;
    int udp = udp_open(&port);
    testrun(-1 != udp);

    ov_interconnect_session_config config = {
        .base = self,
        .loop = loop,
        .dtls = self->dtls,
        .signaling = 4242,
        .keepalive_trigger_usec = 3600 * 1000 * 1000ull,
    };

    config.remote.media = (ov_socket_data){.host = "127.0.0.1", .port = port};

    for (size_t i = 0; i < sizeof(config.keepalive.key); i++)
        config.keepalive.key[i] = (uint8_t)(i + 1);

    // a key which is longer than a key is none
    config.keepalive.length = sizeof(config.keepalive.key) + 1;
    testrun(!ov_interconnect_i_session_create(self, config, 4242));

    config.keepalive.length = sizeof(config.keepalive.key);

    ov_interconnect_session *session =
        ov_interconnect_i_session_create(self, config, 4242);
    testrun(session);

    uint8_t other_key[OV_INTERCONNECT_KEEPALIVE_KEY_SIZE] = {0};
    memcpy(other_key, config.keepalive.key, sizeof(other_key));
    other_key[5] ^= 0x01;

    bool result = false;

    // (1) binding requests

    uint8_t plain[20] = {0x00, 0x01, 0x00, 0x00, 0x21, 0x12, 0xa4, 0x42,
                         1,    2,    3,    4,    5,    6,    7,    8,
                         9,    10,   11,   12};

    uint8_t request[44] = {0};
    uint8_t *next = NULL;

    // no MESSAGE-INTEGRITY
    testrun(media_io(self, udp, plain, sizeof(plain), &result));
    testrun(result);
    testrun(-1 == udp_recv(udp, buffer, sizeof(buffer), false));

    // of some other key
    memcpy(request, plain, sizeof(plain));
    testrun(ov_stun_add_message_integrity(request, sizeof(request),
                                          request + 20, &next, other_key,
                                          sizeof(other_key)));
    testrun(next == request + sizeof(request));
    testrun(!ov_interconnect_session_keepalive_verify(session, request,
                                                      sizeof(request)));
    testrun(media_io(self, udp, request, sizeof(request), &result));
    testrun(result);
    testrun(-1 == udp_recv(udp, buffer, sizeof(buffer), false));

    // of the key of the session: answered, and the answer has one as well
    memcpy(request, plain, sizeof(plain));
    testrun(ov_interconnect_session_keepalive_sign(session, request,
                                                   sizeof(request),
                                                   request + 20, &next));
    testrun(next == request + sizeof(request));
    testrun(ov_interconnect_session_keepalive_verify(session, request,
                                                     sizeof(request)));

    // changed on its way
    request[10] ^= 0x01;
    testrun(media_io(self, udp, request, sizeof(request), &result));
    testrun(result);
    testrun(-1 == udp_recv(udp, buffer, sizeof(buffer), false));
    request[10] ^= 0x01;

    testrun(media_io(self, udp, request, sizeof(request), &result));
    testrun(result);

    ssize_t bytes = udp_recv(udp, buffer, sizeof(buffer), true);
    testrun(32 + 24 == bytes);
    testrun(0x01 == buffer[0]);
    testrun(0x01 == buffer[1]);
    testrun(12 + 24 == buffer[3]);
    testrun(0 == memcmp(buffer + 8, plain + 8, 12));
    // XOR-MAPPED-ADDRESS and MESSAGE-INTEGRITY
    testrun(0x20 == buffer[21]);
    testrun(0x08 == buffer[33]);
    testrun(ov_interconnect_session_keepalive_verify(session, buffer,
                                                     (size_t)bytes));
    buffer[30] ^= 0x01;
    testrun(!ov_interconnect_session_keepalive_verify(session, buffer,
                                                      (size_t)bytes));

    // (2) the keepalive of the session is signed

    testrun(ov_interconnect_session_i_probe(session));
    testrun(1 == session->keepalive.open);
    testrun(1 == session->keepalive.tx_ids);

    bytes = udp_recv(udp, buffer, sizeof(buffer), true);
    testrun(44 < bytes);
    testrun(0x00 == buffer[0]);
    testrun(0x01 == buffer[1]);
    testrun(0 == memcmp(buffer + 8, session->keepalive.transaction_id[0], 12));
    testrun(ov_interconnect_session_keepalive_verify(session, buffer,
                                                     (size_t)bytes));

    /* (3) binding success responses: whoever is on the path knows the
     * transaction id, but not the key */

    uint8_t response[44] = {0x01, 0x01, 0x00, 0x00, 0x21, 0x12, 0xa4, 0x42};
    memcpy(response + 8, session->keepalive.transaction_id[0], 12);

    testrun(media_io(self, udp, response, 20, &result));
    testrun(result);
    testrun(1 == session->keepalive.open);
    testrun(session->keepalive.probing);

    testrun(ov_stun_add_message_integrity(response, sizeof(response),
                                          response + 20, &next, other_key,
                                          sizeof(other_key)));
    testrun(media_io(self, udp, response, sizeof(response), &result));
    testrun(result);
    testrun(1 == session->keepalive.open);
    testrun(1 == session->keepalive.tx_ids);

    response[2] = 0;
    response[3] = 0;
    testrun(ov_interconnect_session_keepalive_sign(session, response,
                                                   sizeof(response),
                                                   response + 20, &next));
    testrun(media_io(self, udp, response, sizeof(response), &result));
    testrun(result);
    testrun(0 == session->keepalive.open);
    testrun(0 == session->keepalive.tx_ids);
    testrun(!session->keepalive.probing);

    // (4) parameters

    testrun(!ov_interconnect_session_keepalive_verify(NULL, request,
                                                      sizeof(request)));
    testrun(!ov_interconnect_session_keepalive_verify(session, NULL,
                                                      sizeof(request)));
    testrun(!ov_interconnect_session_keepalive_verify(session, request, 19));
    testrun(!ov_interconnect_session_keepalive_sign(NULL, request,
                                                    sizeof(request),
                                                    request + 20, &next));
    testrun(!ov_interconnect_session_keepalive_sign(session, NULL,
                                                    sizeof(request),
                                                    request + 20, &next));
    testrun(!ov_interconnect_session_keepalive_sign(session, request,
                                                    sizeof(request), NULL,
                                                    &next));
    testrun(!ov_interconnect_session_keepalive_sign(session, request,
                                                    sizeof(request),
                                                    request + 20, NULL));
    // no room for it
    testrun(!ov_interconnect_session_keepalive_sign(session, request, 43,
                                                    request + 20, &next));

    // (5) a session without key: nothing is signed, nothing is required

    testrun(ov_interconnect_i_drop_session_by_signaling_socket(self, 4242));

    config.keepalive.length = 0;
    session = ov_interconnect_i_session_create(self, config, 4242);
    testrun(session);

    next = NULL;
    testrun(ov_interconnect_session_keepalive_sign(session, request,
                                                   sizeof(request),
                                                   request + 20, &next));
    testrun(next == request + 20);
    testrun(ov_interconnect_session_keepalive_verify(session, plain,
                                                     sizeof(plain)));

    testrun(media_io(self, udp, plain, sizeof(plain), &result));
    testrun(result);
    testrun(32 == udp_recv(udp, buffer, sizeof(buffer), true));

    close(udp);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Server and client with peers: each one is the only peer of the other, with
 * a password of their own, and the loops both of them allow. */
int check_interconnect_peers(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config io_config = {.loop = loop};
    io_config.limits.reconnect_interval_usec = 100 * 1000;
    strncpy(io_config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(io_config);
    testrun(io);

    char *file = test_password_file("site.pw", "password of both sites");
    char *file_other = test_password_file("other.pw", "some other password");
    testrun(file && file_other);

    ov_value *loops = generate_loop_config();
    testrun(loops);

    // the server: the client gets the loops one and two

    ov_value *peers = test_peers("client", file, "[\"one\",\"two\"]", "");
    testrun(peers);

    ov_interconnect_config config = test_config(loop, io);
    config.password[0] = 0;
    config.peers = peers;

    ov_interconnect *server = ov_interconnect_create(config);
    testrun(server);
    testrun(ov_interconnect_load_loops(server, loops));
    peers = ov_value_free(peers);

    // the client: the server gets the loops one and three

    config.socket.client = true;
    config.socket.mixer = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});
    config.socket.internal = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"});
    config.socket.media = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"});

    strcpy(config.name, "client");

    peers = test_peers("interconnect", file, "[\"one\",\"three\"]", "");
    testrun(peers);
    config.peers = peers;

    ov_interconnect *client = ov_interconnect_create(config);
    testrun(client);
    testrun(ov_interconnect_load_loops(client, loops));
    peers = ov_value_free(peers);

    testrun(instances_connected(loop, server, client, 10000000));
    run_loop(loop, 200 * 1000);

    ov_interconnect_session *session_server = first_session(server);
    ov_interconnect_session *session_client = first_session(client);
    testrun(session_server && session_client);

    // who the remote is
    Peer *peer = ov_interconnect_i_peer_get(
        server, ov_interconnect_session_get_signaling_socket(session_server));
    testrun(peer && peer->identity);
    testrun(0 == strcmp("client", peer->identity->name));

    // the loop both of them allow, and no other
    testrun(1 == ov_dict_count(session_server->loops));
    testrun(ov_dict_is_set(session_server->loops, "one"));
    testrun(1 == ov_dict_count(session_client->loops));
    testrun(ov_dict_is_set(session_client->loops, "one"));

    // one key for the keepalives of both, which are answered
    testrun(OV_INTERCONNECT_KEEPALIVE_KEY_SIZE ==
            session_server->config.keepalive.length);
    testrun(OV_INTERCONNECT_KEEPALIVE_KEY_SIZE ==
            session_client->config.keepalive.length);
    testrun(0 == memcmp(session_server->config.keepalive.key,
                        session_client->config.keepalive.key,
                        OV_INTERCONNECT_KEEPALIVE_KEY_SIZE));

    run_loop(loop, 3000000);
    testrun(session_server == first_session(server));
    testrun(session_client == first_session(client));
    testrun(0 == session_server->keepalive.open);
    testrun(0 == session_client->keepalive.open);

    testrun(NULL == ov_interconnect_free(client));
    run_loop(loop, 200 * 1000);
    testrun(0 == ov_dict_count(server->session.by_signaling));

    // a client with the name of the peer, but some other password

    peers = test_peers("interconnect", file_other, "[\"one\"]", "");
    testrun(peers);
    config.peers = peers;

    client = ov_interconnect_create(config);
    testrun(client);
    peers = ov_value_free(peers);

    testrun(!instances_connected(loop, server, client, 1000000));
    testrun(0 == ov_dict_count(server->session.by_signaling));
    testrun(0 == ov_dict_count(server->peers));
    testrun(NULL == ov_interconnect_free(client));

    /* A client whose peer has some other name than the server: the
     * password is right, but the server is not the one configured */

    peers = test_peers("some other server", file, "[\"one\"]", "");
    testrun(peers);
    config.peers = peers;

    client = ov_interconnect_create(config);
    testrun(client);
    peers = ov_value_free(peers);

    testrun(!instances_connected(loop, server, client, 1000000));
    testrun(0 == ov_dict_count(client->session.by_signaling));
    testrun(NULL == ov_interconnect_free(client));

    loops = ov_value_free(loops);

    testrun(NULL == ov_interconnect_free(server));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    file = test_password_file_free(file);
    file_other = test_password_file_free(file_other);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

OV_TEST_RUN("ov_interconnect_media_test",

            domains_init,

            check_interconnect,
            check_interconnect_peers,
            test_io_external_media,
            test_io_stun_integrity,

            domains_deinit);
