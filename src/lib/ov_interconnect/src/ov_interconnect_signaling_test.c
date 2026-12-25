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
        @file           ov_interconnect_signaling_test.c
        @author         Töpfer, Markus

        @date           2026-01-15

        Unit tests for ov_interconnect_signaling.c.

        ------------------------------------------------------------------------
*/
/* fake.random: RAND_bytes of the signaling fails */

#include <openssl/rand.h>
#include <stdbool.h>

static struct {

    bool random;

} fake;

static int fake_random(unsigned char *buffer, int size) {

    return fake.random ? 0 : RAND_bytes(buffer, size);
}

#define RAND_bytes fake_random
#include "ov_interconnect_signaling.c"
#undef RAND_bytes

#include "ov_interconnect_session_internal.h"
#include "ov_interconnect_test_helper.h"

int test_register(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    testrun(ov_interconnect_i_password_is_valid(self, TEST_PASSWORD));
    testrun(!ov_interconnect_i_password_is_valid(self, TEST_PASSWORD "x"));
    testrun(!ov_interconnect_i_password_is_valid(self, "passwor"));
    testrun(!ov_interconnect_i_password_is_valid(self, "passwore"));
    testrun(!ov_interconnect_i_password_is_valid(self, ""));
    testrun(!ov_interconnect_i_password_is_valid(self, NULL));
    testrun(!ov_interconnect_i_password_is_valid(NULL, TEST_PASSWORD));

    Client client = {0};
    testrun(client_open(loop, self, &client));

    // no parameter
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            client_request_code(
                loop, &client,
                ov_value_api_message_create("register", NULL, 0)));
    testrun(0 == ov_dict_count(self->peers));

    // wrong password
    testrun(OV_ERROR_CODE_AUTH ==
            client_request_code(loop, &client, msg_register("wrong")));
    testrun(0 == ov_dict_count(self->peers));

    testrun(OV_ERROR_CODE_AUTH ==
            client_request_code(loop, &client, msg_register("")));
    testrun(0 == ov_dict_count(self->peers));

    // nothing without registration
    uint16_t port = 0;
    int udp = udp_open(&port);
    testrun(-1 != udp);

    testrun(OV_ERROR_CODE_AUTH ==
            client_request_code(loop, &client, msg_connect_media(self, port)));
    testrun(OV_ERROR_CODE_AUTH ==
            client_request_code(loop, &client, msg_connect_loops()));
    testrun(0 == ov_dict_count(self->session.by_signaling));
    testrun(0 == ov_dict_count(self->session.by_media_remote));

    // right password
    ov_value *res =
        client_request(loop, &client, msg_register(TEST_PASSWORD));
    testrun(res);
    testrun(0 == ov_value_api_get_error_code(res));
    testrun(0 == strcmp("interconnect",
                        ov_value_get_string(ov_value_pointer_get(
                            res, "/" OV_KEY_RESPONSE "/" OV_KEY_NAME))));
    res = ov_value_free(res);

    testrun(1 == ov_dict_count(self->peers));

    // registered, but without session
    testrun(OV_ERROR_CODE_SESSION_UNKNOWN ==
            client_request_code(loop, &client, msg_connect_loops()));

    // a wrong password ends the registration
    testrun(OV_ERROR_CODE_AUTH ==
            client_request_code(loop, &client, msg_register("wrong")));
    testrun(OV_ERROR_CODE_AUTH ==
            client_request_code(loop, &client, msg_connect_media(self, port)));
    testrun(0 == ov_dict_count(self->session.by_signaling));

    /* The registration fails (no peer kept): answered anyway, the remote
     * waited forever */
    ov_dict *peers = self->peers;
    self->peers = NULL;
    testrun(OV_ERROR_CODE_PROCESSING_ERROR ==
            client_request_code(loop, &client, msg_register(TEST_PASSWORD)));
    self->peers = peers;
    testrun(OV_ERROR_CODE_AUTH ==
            client_request_code(loop, &client, msg_connect_media(self, port)));

    client_close(&client);
    run_loop(loop, 100 * 1000);
    testrun(0 == ov_dict_count(self->peers));

    close(udp);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_unrequested_responses(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    ov_value *loops = generate_loop_config();
    testrun(ov_interconnect_load_loops(self, loops));
    loops = ov_value_free(loops);

    uint16_t port = 0;
    int udp = udp_open(&port);
    testrun(-1 != udp);

    const char *fingerprint = ov_dtls_get_fingerprint(self->dtls);
    testrun(fingerprint);

    Client client = {0};
    testrun(client_open(loop, self, &client));

    for (size_t i = 0; i < 2; i++) {

        /* (1) "response" to a register: the instance sent a connect_media
         * to whoever sent it */

        ov_value *msg = msg_response("register", port, fingerprint);
        testrun(client_send(&client, msg));
        msg = ov_value_free(msg);

        bool closed = false;
        testrun(!client_recv(loop, &client, 300 * 1000, &closed));
        testrun(!closed);

        /* (2) "response" to a connect_media: the instance created a
         * session and started a DTLS handshake to the address of it */

        msg = msg_response("connect_media", port, fingerprint);
        testrun(client_send(&client, msg));
        msg = ov_value_free(msg);

        testrun(!client_recv(loop, &client, 300 * 1000, &closed));
        testrun(!closed);

        testrun(0 == ov_dict_count(self->session.by_signaling));
        testrun(0 == ov_dict_count(self->session.by_media_remote));
        testrun(!udp_got_something(udp));

        // the same with a fingerprint which is no string of that size
        msg = msg_response("connect_media", port, "x");
        testrun(client_send(&client, msg));
        msg = ov_value_free(msg);

        testrun(!client_recv(loop, &client, 300 * 1000, &closed));
        testrun(!closed);
        testrun(0 == ov_dict_count(self->session.by_signaling));
        testrun(!udp_got_something(udp));

        // (3) "response" to a connect_loops

        msg = msg_response("connect_loops", port, fingerprint);
        testrun(client_send(&client, msg));
        msg = ov_value_free(msg);

        testrun(!client_recv(loop, &client, 300 * 1000, &closed));
        testrun(!closed);

        // the second run is the same for a registered remote

        if (0 == i) {
            testrun(0 == client_request_code(loop, &client,
                                             msg_register(TEST_PASSWORD)));
        }
    }

    // STUN is answered for the media address of a session only

    uint8_t stun[20] = {0x00, 0x01, 0x00, 0x00, 0x21, 0x12, 0xa4, 0x42,
                        1,    2,    3,    4,    5,    6,    7,    8,
                        9,    10,   11,   12};

    struct sockaddr_storage media = {0};
    testrun(ov_socket_fill_sockaddr_storage(&media, AF_INET,
                                            self->config.socket.media.host,
                                            self->config.socket.media.port));

    testrun(ov_stun_frame_is_valid(stun, sizeof(stun)));

    testrun(sizeof(stun) == sendto(udp, stun, sizeof(stun), 0,
                                   (struct sockaddr *)&media,
                                   sizeof(struct sockaddr_in)));

    run_loop(loop, 200 * 1000);
    testrun(!udp_got_something(udp));

    testrun(0 == client_request_code(loop, &client,
                                     msg_connect_media(self, port)));
    testrun(1 == ov_dict_count(self->session.by_signaling));

    testrun(sizeof(stun) == sendto(udp, stun, sizeof(stun), 0,
                                   (struct sockaddr *)&media,
                                   sizeof(struct sockaddr_in)));

    run_loop(loop, 200 * 1000);
    testrun(udp_got_something(udp));

    client_close(&client);
    close(udp);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool get_first_key(const void *key, void *val, void *data) {

    if (!key)
        return true;
    UNUSED(val);

    intptr_t *out = (intptr_t *)data;
    if (0 == *out)
        *out = (intptr_t)key;

    return true;
}

/*----------------------------------------------------------------------------*/

int test_socket_reuse(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    uint16_t port = 0;
    int udp = udp_open(&port);
    testrun(-1 != udp);

    Client client = {0};
    testrun(client_open(loop, self, &client));

    testrun(0 ==
            client_request_code(loop, &client, msg_register(TEST_PASSWORD)));
    testrun(0 == client_request_code(loop, &client,
                                     msg_connect_media(self, port)));

    testrun(1 == ov_dict_count(self->peers));
    testrun(1 == ov_dict_count(self->session.by_signaling));
    testrun(1 == ov_dict_count(self->session.by_media_remote));

    intptr_t socket = 0;
    ov_dict_for_each(self->peers, &socket, get_first_key);
    testrun(0 < socket);

    // the remote is gone, and whatever was kept for its socket with it

    client_close(&client);
    run_loop(loop, 200 * 1000);

    testrun(0 == ov_dict_count(self->peers));
    testrun(0 == ov_dict_count(self->session.by_signaling));
    testrun(0 == ov_dict_count(self->session.by_media_remote));
    testrun(!ov_interconnect_i_peer_is_registered(self, (int)socket));

    // the next connection gets the socket number which is free again

    testrun(client_open(loop, self, &client));

    testrun(OV_ERROR_CODE_AUTH ==
            client_request_code(loop, &client, msg_connect_media(self, port)));
    testrun(OV_ERROR_CODE_AUTH ==
            client_request_code(loop, &client, msg_connect_loops()));

    testrun(0 == ov_dict_count(self->session.by_signaling));

    // ... it is the same socket number indeed
    testrun(OV_ERROR_CODE_AUTH ==
            client_request_code(loop, &client, msg_register("wrong")));
    testrun(0 ==
            client_request_code(loop, &client, msg_register(TEST_PASSWORD)));

    intptr_t reused = 0;
    ov_dict_for_each(self->peers, &reused, get_first_key);
    testrun(reused == socket);

    client_close(&client);
    close(udp);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_connect_media(void) {

    char long_string[OV_HOST_NAME_MAX + 300] = {0};
    memset(long_string, 'x', sizeof(long_string) - 1);

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    const char *fingerprint = ov_dtls_get_fingerprint(self->dtls);

    uint16_t port1 = 0;
    uint16_t port2 = 0;
    int udp1 = udp_open(&port1);
    int udp2 = udp_open(&port2);
    testrun(-1 != udp1);
    testrun(-1 != udp2);

    Client one = {0};
    Client two = {0};
    testrun(client_open(loop, self, &one));
    testrun(client_open(loop, self, &two));

    testrun(0 == client_request_code(loop, &one, msg_register(TEST_PASSWORD)));
    testrun(0 == client_request_code(loop, &two, msg_register(TEST_PASSWORD)));

    // (1) invalid parameter

    ov_value *msg = msg_connect_media(self, port1);
    ov_value *par = ov_value_api_get_parameter(msg);
    testrun(ov_value_object_set(par, OV_KEY_HOST, ov_value_string(long_string)));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            client_request_code(loop, &one, msg));

    msg = msg_connect_media(self, port1);
    par = ov_value_api_get_parameter(msg);
    testrun(ov_value_object_set(par, OV_KEY_NAME, ov_value_string(long_string)));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            client_request_code(loop, &one, msg));

    msg = msg_connect_media(self, port1);
    par = ov_value_api_get_parameter(msg);
    testrun(ov_value_object_set(par, OV_KEY_FINGERPRINT,
                               ov_value_string(long_string)));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            client_request_code(loop, &one, msg));

    double ports[] = {0, -1, 65536, 1.5, 1e30};

    for (size_t i = 0; i < sizeof(ports) / sizeof(ports[0]); i++) {

        msg = msg_connect_media(self, port1);
        par = ov_value_api_get_parameter(msg);
        testrun(ov_value_object_set(par, OV_KEY_PORT, ov_value_number(ports[i])));
        testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
                client_request_code(loop, &one, msg));
    }

    msg = msg_connect_media(self, port1);
    par = ov_value_api_get_parameter(msg);
    testrun(ov_value_object_set(par, OV_KEY_PORT, ov_value_string("1234")));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            client_request_code(loop, &one, msg));

    msg = msg_connect_media(self, port1);
    par = ov_value_api_get_parameter(msg);
    testrun(ov_value_object_set(par, OV_KEY_CODEC, ov_value_string("pcm")));
    testrun(OV_ERROR_CODE_CODEC_ERROR == client_request_code(loop, &one, msg));

    // (2) no fingerprint, but encryption

    msg = ov_interconnect_msg_connect_media(
        "test", OV_INTERCONNECT_DEFAULT_CODEC, "127.0.0.1", port1, NULL);
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            client_request_code(loop, &one, msg));

    testrun(0 == ov_dict_count(self->session.by_signaling));
    testrun(0 == ov_dict_count(self->session.by_media_remote));

    // (3) session

    ov_value *res =
        client_request(loop, &one, msg_connect_media(self, port1));
    testrun(res);
    testrun(0 == ov_value_api_get_error_code(res));
    testrun(self->config.socket.media.port ==
            ov_value_get_number(
                ov_value_pointer_get(res, "/" OV_KEY_RESPONSE "/" OV_KEY_PORT)));
    testrun(0 == strcmp(self->config.socket.media.host,
                        ov_value_get_string(ov_value_pointer_get(
                            res, "/" OV_KEY_RESPONSE "/" OV_KEY_HOST))));
    testrun(0 == strcmp(fingerprint,
                        ov_value_get_string(ov_value_pointer_get(
                            res, "/" OV_KEY_RESPONSE "/" OV_KEY_FINGERPRINT))));
    res = ov_value_free(res);

    testrun(1 == ov_dict_count(self->session.by_signaling));
    testrun(1 == ov_dict_count(self->session.by_media_remote));

    ov_socket_data remote = {.host = "127.0.0.1", .port = port1};
    ov_interconnect_session *session =
        ov_interconnect_i_get_session_by_media_remote(self, &remote);
    testrun(session);

    /* (4) a second session of the same connection: the first was freed, but
     * still the session of its media address */

    testrun(OV_ERROR_CODE_PROCESSING_ERROR ==
            client_request_code(loop, &one, msg_connect_media(self, port2)));

    testrun(1 == ov_dict_count(self->session.by_signaling));
    testrun(1 == ov_dict_count(self->session.by_media_remote));
    testrun(session == ov_interconnect_i_get_session_by_media_remote(self, &remote));

    remote.port = port2;
    testrun(!ov_interconnect_i_get_session_by_media_remote(self, &remote));

    /* (5) the media address of the session of some other connection */

    testrun(OV_ERROR_CODE_PROCESSING_ERROR ==
            client_request_code(loop, &two, msg_connect_media(self, port1)));

    testrun(1 == ov_dict_count(self->session.by_signaling));
    testrun(1 == ov_dict_count(self->session.by_media_remote));

    remote.port = port1;
    testrun(session == ov_interconnect_i_get_session_by_media_remote(self, &remote));

    testrun(0 ==
            client_request_code(loop, &two, msg_connect_media(self, port2)));

    testrun(2 == ov_dict_count(self->session.by_signaling));
    testrun(2 == ov_dict_count(self->session.by_media_remote));

    // (6) media to the session which is still there (use after free before)

    uint8_t stun[20] = {0x01, 0x01, 0x00, 0x00, 0x21, 0x12, 0xa4, 0x42,
                        1,    2,    3,    4,    5,    6,    7,    8,
                        9,    10,   11,   12};

    struct sockaddr_storage media = {0};
    testrun(ov_socket_fill_sockaddr_storage(&media, AF_INET,
                                            self->config.socket.media.host,
                                            self->config.socket.media.port));

    testrun(sizeof(stun) == sendto(udp1, stun, sizeof(stun), 0,
                                   (struct sockaddr *)&media,
                                   sizeof(struct sockaddr_in)));
    testrun(sizeof(stun) == sendto(udp2, stun, sizeof(stun), 0,
                                   (struct sockaddr *)&media,
                                   sizeof(struct sockaddr_in)));

    run_loop(loop, 200 * 1000);

    // (7) each session is gone with its connection, and only that one

    client_close(&one);
    run_loop(loop, 200 * 1000);

    testrun(1 == ov_dict_count(self->session.by_signaling));
    testrun(1 == ov_dict_count(self->session.by_media_remote));

    remote.port = port1;
    testrun(!ov_interconnect_i_get_session_by_media_remote(self, &remote));
    remote.port = port2;
    testrun(ov_interconnect_i_get_session_by_media_remote(self, &remote));

    testrun(sizeof(stun) == sendto(udp1, stun, sizeof(stun), 0,
                                   (struct sockaddr *)&media,
                                   sizeof(struct sockaddr_in)));

    run_loop(loop, 100 * 1000);

    /* (8) a re-REGISTER which fails ends the session of the connection: its
     * media and SRTP went on for a remote which failed to authenticate */

    testrun(OV_ERROR_CODE_AUTH ==
            client_request_code(loop, &two, msg_register("wrong")));

    testrun(0 == ov_dict_count(self->session.by_signaling));
    testrun(0 == ov_dict_count(self->session.by_media_remote));
    testrun(!ov_interconnect_i_get_session_by_media_remote(self, &remote));

    // no new session without a register
    testrun(OV_ERROR_CODE_AUTH ==
            client_request_code(loop, &two, msg_connect_media(self, port2)));
    testrun(0 == ov_dict_count(self->session.by_signaling));

    testrun(0 == client_request_code(loop, &two, msg_register(TEST_PASSWORD)));
    testrun(0 ==
            client_request_code(loop, &two, msg_connect_media(self, port2)));
    testrun(1 == ov_dict_count(self->session.by_signaling));
    testrun(1 == ov_dict_count(self->session.by_media_remote));

    // (9) reset of the session closes the connection

    session = ov_interconnect_i_get_session_by_media_remote(self, &remote);
    int socket = ov_interconnect_session_get_signaling_socket(session);

    testrun(ov_interconnect_reset_session(self, "test", socket));

    testrun(0 == ov_dict_count(self->session.by_signaling));
    testrun(0 == ov_dict_count(self->session.by_media_remote));
    testrun(0 == ov_dict_count(self->peers));

    bool closed = false;
    testrun(!client_recv(loop, &two, TEST_DEADLINE_USECS, &closed));
    testrun(closed);

    client_close(&two);
    close(udp1);
    close(udp2);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_value *cc_request(ov_event_loop *loop, int socket,
                                 ov_value *msg) {

    char buffer[4096] = {0};

    char *str = ov_value_json_encode(msg);
    msg = ov_value_free(msg);

    if (!str)
        return NULL;

    ssize_t bytes = send(socket, str, strlen(str), 0);
    str = ov_data_pointer_free(str);

    if (bytes <= 0)
        return NULL;

    uint64_t start = ov_time_get_current_time_usecs();
    bytes = -1;

    while ((bytes < 0) &&
           (ov_time_get_current_time_usecs() - start < TEST_DEADLINE_USECS)) {

        loop->run(loop, 10 * 1000);
        bytes = recv(socket, buffer, sizeof(buffer), 0);
    }

    if (bytes <= 0)
        return NULL;

    return ov_value_json_parse(buffer, bytes, ov_value_config_default(), NULL);
}

/*----------------------------------------------------------------------------*/

static uint64_t cc_request_code(ov_event_loop *loop, int socket,
                                ov_value *msg) {

    ov_value *res = cc_request(loop, socket, msg);

    if (!res || !ov_value_api_get_response(res)) {
        ov_value_free(res);
        return UINT64_MAX;
    }

    uint64_t code = ov_value_api_get_error_code(res);
    ov_value_free(res);
    return code;
}

/*----------------------------------------------------------------------------*/

static ov_value *cc_msg_register(const char *password) {

    ov_value *msg = ov_value_api_message_create("register", NULL, 0);
    ov_value *par = ov_value_api_set_parameter(msg);
    ov_value_object_set(par, OV_KEY_PASSWORD, ov_value_string(password));
    return msg;
}

/*----------------------------------------------------------------------------*/

static ov_value *cc_msg_loop(const char *loop1, const char *loop2) {

    ov_value *msg = ov_value_api_message_create("loop", NULL, 0);
    ov_value *par = ov_value_api_set_parameter(msg);

    if (loop1)
        ov_value_object_set(par, "loop1", ov_value_string(loop1));

    if (loop2)
        ov_value_object_set(par, "loop2", ov_value_string(loop2));

    ov_value_object_set(par, "on", ov_value_true());
    return msg;
}

/*----------------------------------------------------------------------------*/

int test_cc(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config io_config = {.loop = loop};
    strncpy(io_config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(io_config);
    testrun(io);

    ov_interconnect_config config = test_config(loop, io);
    config.socket.cc = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    ov_interconnect *self = ov_interconnect_create(config);
    testrun(self);
    testrun(0 < self->socket.cc);

    ov_value *loops = generate_loop_config();
    testrun(ov_interconnect_load_loops(self, loops));
    loops = ov_value_free(loops);

    int cc = ov_socket_create(config.socket.cc, true, NULL);
    testrun(-1 != cc);
    ov_socket_ensure_nonblocking(cc);

    // nothing without the password

    testrun(OV_ERROR_CODE_AUTH ==
            cc_request_code(loop, cc, cc_msg_loop("one", "two")));
    testrun(OV_ERROR_CODE_AUTH ==
            cc_request_code(
                loop, cc, ov_value_api_message_create("restart", NULL, 0)));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            cc_request_code(
                loop, cc, ov_value_api_message_create("register", NULL, 0)));
    testrun(OV_ERROR_CODE_AUTH ==
            cc_request_code(loop, cc, cc_msg_register("wrong")));
    testrun(OV_ERROR_CODE_AUTH ==
            cc_request_code(loop, cc, cc_msg_loop("one", "two")));
    testrun(0 == ov_dict_count(self->registered));

    // a registration at the cc socket is none at the signaling socket

    testrun(0 == cc_request_code(loop, cc, cc_msg_register(TEST_PASSWORD)));
    testrun(1 == ov_dict_count(self->registered));
    testrun(0 == ov_dict_count(self->peers));

    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            cc_request_code(loop, cc, cc_msg_loop("one", NULL)));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            cc_request_code(loop, cc, cc_msg_loop(NULL, "two")));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            cc_request_code(loop, cc, cc_msg_loop("one", "unknown")));
    testrun(0 == cc_request_code(loop, cc, cc_msg_loop("one", "two")));

    // restart: each signaling connection is closed, the listener stays

    uint16_t port = 0;
    int udp = udp_open(&port);
    testrun(-1 != udp);

    Client one = {0};
    Client two = {0};
    testrun(client_open(loop, self, &one));
    testrun(client_open(loop, self, &two));

    testrun(0 == client_request_code(loop, &one, msg_register(TEST_PASSWORD)));
    testrun(0 == client_request_code(loop, &two, msg_register(TEST_PASSWORD)));
    testrun(0 ==
            client_request_code(loop, &one, msg_connect_media(self, port)));

    testrun(2 == ov_dict_count(self->peers));
    testrun(1 == ov_dict_count(self->session.by_signaling));

    int listener = self->socket.signaling;

    testrun(0 == cc_request_code(
                     loop, cc, ov_value_api_message_create("restart", NULL, 0)));

    testrun(0 == ov_dict_count(self->peers));
    testrun(0 == ov_dict_count(self->session.by_signaling));
    testrun(0 == ov_dict_count(self->session.by_media_remote));
    testrun(listener == self->socket.signaling);

    bool closed = false;
    testrun(!client_recv(loop, &one, TEST_DEADLINE_USECS, &closed));
    testrun(closed);
    testrun(!client_recv(loop, &two, TEST_DEADLINE_USECS, &closed));
    testrun(closed);

    client_close(&one);
    client_close(&two);

    testrun(client_open(loop, self, &one));
    testrun(0 == client_request_code(loop, &one, msg_register(TEST_PASSWORD)));
    client_close(&one);

    // the registration is gone with the connection

    close(cc);
    run_loop(loop, 200 * 1000);
    testrun(0 == ov_dict_count(self->registered));

    cc = ov_socket_create(config.socket.cc, true, NULL);
    testrun(-1 != cc);
    ov_socket_ensure_nonblocking(cc);

    testrun(OV_ERROR_CODE_AUTH ==
            cc_request_code(loop, cc, cc_msg_loop("one", "two")));

    /* The registration fails: answered anyway, the client waited forever */
    ov_dict *registered = self->registered;
    self->registered = NULL;
    testrun(OV_ERROR_CODE_PROCESSING_ERROR ==
            cc_request_code(loop, cc, cc_msg_register(TEST_PASSWORD)));
    self->registered = registered;
    testrun(0 == ov_dict_count(self->registered));
    testrun(OV_ERROR_CODE_AUTH ==
            cc_request_code(loop, cc, cc_msg_loop("one", "two")));

    close(cc);
    close(udp);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


int test_idle_peers(void) {

    /* Signaling is silent as long as the loops are connected. A peer which
     * is registered is never closed for being idle, which dropped its
     * session each idle timeout; one which is not registered is. */

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config io_config = {.loop = loop,
                              .limits.timeout_usec = 200 * 1000,
                              .limits.idle_timeout_usec = 400 * 1000};
    strncpy(io_config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(io_config);
    testrun(io);

    ov_interconnect_config config = test_config(loop, io);
    config.socket.cc = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    ov_interconnect *self = ov_interconnect_create(config);
    testrun(self);

    Client peer = {0};
    testrun(client_open(loop, self, &peer));
    testrun(0 == client_request_code(loop, &peer, msg_register(TEST_PASSWORD)));

    int cc = ov_socket_create(config.socket.cc, true, NULL);
    testrun(-1 != cc);
    testrun(ov_socket_ensure_nonblocking(cc));
    testrun(0 == cc_request_code(loop, cc, cc_msg_register(TEST_PASSWORD)));

    Client unknown = {0};
    testrun(client_open(loop, self, &unknown));

    bool closed = false;
    testrun(!client_recv(loop, &unknown, TEST_DEADLINE_USECS, &closed));
    testrun(closed);
    client_close(&unknown);

    // many times the idle timeout
    testrun(!client_recv(loop, &peer, 2000 * 1000, &closed));
    testrun(!closed);
    testrun(1 == ov_dict_count(self->peers));
    testrun(1 == ov_dict_count(self->registered));

    // the registrations are valid still
    testrun(OV_ERROR_CODE_SESSION_UNKNOWN ==
            client_request_code(loop, &peer, msg_connect_loops()));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            cc_request_code(loop, cc, cc_msg_loop("one", NULL)));

    // a wrong password ends the registration: idle as any other
    testrun(OV_ERROR_CODE_AUTH ==
            client_request_code(loop, &peer, msg_register("wrong")));
    testrun(!client_recv(loop, &peer, TEST_DEADLINE_USECS, &closed));
    testrun(closed);
    client_close(&peer);

    testrun(OV_ERROR_CODE_AUTH ==
            cc_request_code(loop, cc, cc_msg_register("wrong")));
    run_loop(loop, 1500 * 1000);
    char byte = 0;
    testrun(0 == recv(cc, &byte, 1, 0));
    close(cc);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_security_regressions(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));
    testrun(ov_interconnect_cast(self));

    /* H1: failed ov_interconnect_create must not break active DTLS BIO_METHOD */
    ov_interconnect_config bad = self->config;
    snprintf(bad.dtls.cert, sizeof(bad.dtls.cert), "/nonexistent/cert.pem");
    testrun(NULL == ov_interconnect_create(bad));
    BIO *bio = ov_interconnect_dtls_bio_create((ov_interconnect_session *)self);
    testrun(NULL != bio);
    BIO_free(bio);

    /* M6: IP canonicalization accepts IPv4/IPv6 and rejects invalid hosts */
    char out[OV_HOST_NAME_MAX] = {0};
    testrun(canonicalize_ip_host("127.0.0.1", 1234, out, sizeof(out)));
    testrun(0 == strcmp("127.0.0.1", out));
    testrun(canonicalize_ip_host("::0:1", 1234, out, sizeof(out)));
    testrun(0 == strcmp("::1", out));
    testrun(!canonicalize_ip_host("not-an-ip.example", 1234, out, sizeof(out)));
    testrun(!canonicalize_ip_host("", 1234, out, sizeof(out)));

    /* L6: ov_interconnect_i_event_cc_loop rejects loop1 == loop2 and non-bool "on" */
    ov_value *loops = generate_loop_config();
    testrun(ov_interconnect_load_loops(self, loops));
    loops = ov_value_free(loops);

    const char *self_bridge =
        "{\"event\":\"loop\",\"uuid\":\"1\","
        "\"parameter\":{\"loop1\":\"one\",\"loop2\":\"one\",\"on\":true}}";
    ov_value *msg =
        ov_value_json_parse(self_bridge, strlen(self_bridge), ov_value_config_default(), NULL);
    testrun(msg);
    ov_interconnect_i_event_cc_loop(self, "loop", 0, msg);
    msg = ov_value_free(msg);

    const char *bad_on =
        "{\"event\":\"loop\",\"uuid\":\"2\","
        "\"parameter\":{\"loop1\":\"one\",\"loop2\":\"two\",\"on\":\"yes\"}}";
    msg = ov_value_json_parse(bad_on, strlen(bad_on), ov_value_config_default(), NULL);
    testrun(msg);
    ov_interconnect_i_event_cc_loop(self, "loop", 0, msg);
    msg = ov_value_free(msg);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}


/*----------------------------------------------------------------------------*/

static ov_value *json(const char *str) {

    return ov_value_json_parse(str, strlen(str), ov_value_config_default(),
                               NULL);
}

/*----------------------------------------------------------------------------*/

/* Socket of the instance for the (one and only) registered remote. */
static int peer_socket(ov_interconnect *self) {

    intptr_t socket = 0;
    ov_dict_for_each(self->peers, &socket, get_first_key);
    return (int)socket;
}

/*----------------------------------------------------------------------------*/

/* Events for a socket which is no connection of the io: nothing is sent,
 * the state kept for the socket is what the event left. */
int test_events_without_connection(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    const int socket = 4242;
    uint16_t no_interconnect = 0;

    ov_value *msg = msg_register(TEST_PASSWORD);
    testrun(msg);

    // (1) no instance, no event name, no message: nothing is done

    ov_interconnect_i_event_signaling_register(NULL, "register", socket, msg);
    ov_interconnect_i_event_signaling_register(&no_interconnect, "register",
                                               socket, msg);
    ov_interconnect_i_event_signaling_register(self, NULL, socket, msg);
    ov_interconnect_i_event_signaling_register(self, "register", socket, NULL);
    testrun(0 == ov_dict_count(self->peers));
    testrun(!ov_auth_throttle_is_blocked(self->throttle, socket, NULL, NULL));

    // (2) register without peer address

    ov_interconnect_i_event_signaling_register(self, "register", socket, msg);
    testrun(1 == ov_dict_count(self->peers));
    testrun(ov_interconnect_i_peer_is_registered(self, socket));

    // a register without name is no new registration, and ends none
    ov_value *noname = json("{\"event\":\"register\","
                            "\"parameter\":{\"password\":\"" TEST_PASSWORD
                            "\"}}");
    testrun(noname);
    ov_interconnect_i_event_signaling_register(self, "register", socket + 1,
                                               noname);
    testrun(!ov_interconnect_i_peer_get(self, socket + 1));
    ov_interconnect_i_event_signaling_register(self, "register", socket,
                                               noname);
    testrun(ov_interconnect_i_peer_is_registered(self, socket));
    noname = ov_value_free(noname);

    // an "error" is no request: it is no registration
    ov_value *error = json("{\"event\":\"register\","
                           "\"error\":{\"code\":1},"
                           "\"parameter\":{\"name\":\"x\",\"password\":\""
                           TEST_PASSWORD "\"}}");
    testrun(error);
    ov_interconnect_i_event_signaling_register(self, "register", socket + 1,
                                               error);
    testrun(!ov_interconnect_i_peer_get(self, socket + 1));
    error = ov_value_free(error);

    // (3) the free failures of a connection, then it is blocked

    ov_value *wrong = msg_register("wrong");
    testrun(wrong);

    for (size_t i = 0; i < OV_AUTH_THROTTLE_DEFAULT_FREE_FAILURES; i++) {

        testrun(
            !ov_auth_throttle_is_blocked(self->throttle, socket, NULL, NULL));
        ov_interconnect_i_event_signaling_register(self, "register", socket,
                                                   wrong);
        testrun(!ov_interconnect_i_peer_is_registered(self, socket));
    }

    testrun(ov_auth_throttle_is_blocked(self->throttle, socket, NULL, NULL));

    // the right password is not even checked
    ov_interconnect_i_event_signaling_register(self, "register", socket, msg);
    testrun(!ov_interconnect_i_peer_is_registered(self, socket));

    // some other connection is not blocked
    ov_interconnect_i_event_signaling_register(self, "register", socket + 1,
                                               msg);
    testrun(ov_interconnect_i_peer_is_registered(self, socket + 1));

    // the close of the connection ends the block and the registration
    ov_interconnect_i_cb_signaling_close(NULL, socket);
    ov_interconnect_i_cb_signaling_close(&no_interconnect, socket);
    testrun(ov_auth_throttle_is_blocked(self->throttle, socket, NULL, NULL));
    testrun(2 == ov_dict_count(self->peers));

    int listener = self->socket.signaling;
    ov_interconnect_i_cb_signaling_close(self, socket);
    testrun(!ov_auth_throttle_is_blocked(self->throttle, socket, NULL, NULL));
    testrun(1 == ov_dict_count(self->peers));
    testrun(!ov_interconnect_i_peer_get(self, socket));
    testrun(listener == self->socket.signaling);

    /* (4) connect_media of a registered remote, whose address is not to be
     * found: no session */

    ov_value *media = msg_connect_media(self, 1234);
    testrun(media);

    ov_interconnect_i_event_signaling_connect_media(NULL, "connect_media",
                                                    socket + 1, media);
    ov_interconnect_i_event_signaling_connect_media(self, NULL, socket + 1,
                                                    media);
    ov_interconnect_i_event_signaling_connect_media(self, "connect_media",
                                                    socket + 1, NULL);
    ov_interconnect_i_event_signaling_connect_media(self, "connect_media",
                                                    socket + 1, media);
    testrun(0 == ov_dict_count(self->session.by_signaling));
    testrun(0 == ov_dict_count(self->session.by_media_remote));
    media = ov_value_free(media);

    // (5) connect_loops without session

    ov_value *loops = msg_connect_loops();
    testrun(loops);
    ov_interconnect_i_event_signaling_connect_loops(NULL, "connect_loops",
                                                    socket + 1, loops);
    ov_interconnect_i_event_signaling_connect_loops(self, NULL, socket + 1,
                                                    loops);
    ov_interconnect_i_event_signaling_connect_loops(self, "connect_loops",
                                                    socket + 1, NULL);
    ov_interconnect_i_event_signaling_connect_loops(self, "connect_loops",
                                                    socket + 1, loops);
    testrun(0 == ov_dict_count(self->session.by_signaling));
    loops = ov_value_free(loops);

    /* (6) the connected callback of the client role: the peer is new, the
     * register is outstanding only if it was sent */

    Peer *peer = ov_interconnect_i_peer_get(self, socket + 1);
    testrun(peer && peer->registered);

    ov_interconnect_i_cb_signaling_connected(NULL, socket + 1);
    testrun(listener == self->socket.signaling);
    testrun(ov_interconnect_i_peer_is_registered(self, socket + 1));

    ov_interconnect_i_cb_signaling_connected(self, socket + 1);
    testrun(socket + 1 == self->socket.signaling);
    peer = ov_interconnect_i_peer_get(self, socket + 1);
    testrun(peer);
    testrun(!peer->registered);
    testrun(!peer->sent.reg);

    // no peer, no register
    ov_dict *peers = self->peers;
    self->peers = NULL;
    ov_interconnect_i_cb_signaling_connected(self, socket + 2);
    testrun(socket + 2 == self->socket.signaling);
    self->peers = peers;
    testrun(!ov_interconnect_i_peer_get(self, socket + 2));
    testrun(1 == ov_dict_count(self->peers));

    // the close of the connection of the client role
    ov_interconnect_i_cb_signaling_close(self, socket + 2);
    testrun(-1 == self->socket.signaling);
    self->socket.signaling = listener;

    // (7) the request of the client role is outstanding only if sent

    testrun(!send_connect_media(NULL, socket + 1, peer));
    testrun(!send_connect_media(self, socket + 1, NULL));
    testrun(!send_connect_media(self, socket + 1, peer));
    testrun(!peer->sent.media);

    msg = ov_value_free(msg);
    wrong = ov_value_free(wrong);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Responses for a socket which is no connection of the io: the request is
 * outstanding no longer, whatever the response, and no session is created. */
int test_responses_without_connection(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    ov_value *loops = generate_loop_config();
    testrun(ov_interconnect_load_loops(self, loops));
    loops = ov_value_free(loops);

    const int socket = 4242;
    const char *fingerprint = ov_dtls_get_fingerprint(self->dtls);

    Peer *peer = ov_interconnect_i_peer_create(self, socket);
    testrun(peer);

    // (1) register

    ov_value *ok = msg_response("register", 1234, fingerprint);
    ov_value *failed = json("{\"event\":\"register\","
                            "\"error\":{\"code\":5000}}");
    ov_value *failed_desc =
        json("{\"event\":\"register\",\"response\":{},"
             "\"error\":{\"code\":5000,\"description\":\"auth\"}}");
    testrun(ok && failed && failed_desc);

    event_register_response(NULL, socket, ok);
    event_register_response(self, socket, NULL);
    testrun(!peer->sent.reg);

    // not requested
    ov_interconnect_i_event_signaling_register(self, "register", socket, ok);
    testrun(!peer->sent.reg && !peer->sent.media);

    peer->sent.reg = true;
    ov_interconnect_i_event_signaling_register(self, "register", socket,
                                               failed);
    testrun(!peer->sent.reg && !peer->sent.media);

    peer->sent.reg = true;
    ov_interconnect_i_event_signaling_register(self, "register", socket,
                                               failed_desc);
    testrun(!peer->sent.reg && !peer->sent.media);

    // success: the connect_media is not sent, so it is not outstanding
    peer->sent.reg = true;
    ov_interconnect_i_event_signaling_register(self, "register", socket, ok);
    testrun(!peer->sent.reg && !peer->sent.media);

    ok = ov_value_free(ok);
    failed = ov_value_free(failed);
    failed_desc = ov_value_free(failed_desc);

    // (2) connect_media

    ok = msg_response("connect_media", 1234, fingerprint);
    failed = json("{\"event\":\"connect_media\","
                  "\"error\":{\"code\":5000}}");
    failed_desc = json("{\"event\":\"connect_media\",\"response\":{},"
                       "\"error\":{\"code\":5000,\"description\":\"auth\"}}");
    testrun(ok && failed && failed_desc);

    event_connect_media_response(NULL, socket, ok);
    event_connect_media_response(self, socket, NULL);

    peer->sent.media = true;
    ov_interconnect_i_event_signaling_connect_media(self, "connect_media",
                                                    socket, failed);
    testrun(!peer->sent.media);

    peer->sent.media = true;
    ov_interconnect_i_event_signaling_connect_media(self, "connect_media",
                                                    socket, failed_desc);
    testrun(!peer->sent.media);

    // each item of the response is required
    const char *items[] = {OV_KEY_HOST, OV_KEY_NAME, OV_KEY_FINGERPRINT,
                           OV_KEY_PORT};

    for (size_t i = 0; i < sizeof(items) / sizeof(items[0]); i++) {

        ov_value *copy = NULL;
        testrun(ov_value_copy((void **)&copy, ok));
        testrun(ov_value_object_del(ov_value_api_get_response(copy),
                                    items[i]));

        peer->sent.media = true;
        ov_interconnect_i_event_signaling_connect_media(
            self, "connect_media", socket, copy);
        testrun(!peer->sent.media);
        testrun(0 == ov_dict_count(self->session.by_signaling));
        copy = ov_value_free(copy);
    }

    // empty strings are no items
    ov_value *copy = NULL;
    testrun(ov_value_copy((void **)&copy, ok));
    testrun(ov_value_object_set(ov_value_api_get_response(copy), OV_KEY_NAME,
                                ov_value_string("")));
    peer->sent.media = true;
    ov_interconnect_i_event_signaling_connect_media(self, "connect_media",
                                                    socket, copy);
    testrun(!peer->sent.media);
    testrun(0 == ov_dict_count(self->session.by_signaling));
    copy = ov_value_free(copy);

    // everything given, but the address of the remote is not to be found
    peer->sent.media = true;
    ov_interconnect_i_event_signaling_connect_media(self, "connect_media",
                                                    socket, ok);
    testrun(!peer->sent.media);
    testrun(0 == ov_dict_count(self->session.by_signaling));
    testrun(0 == ov_dict_count(self->session.by_media_remote));

    ok = ov_value_free(ok);
    failed = ov_value_free(failed);
    failed_desc = ov_value_free(failed_desc);

    // (3) connect_loops

    ok = msg_response("connect_loops", 1234, fingerprint);
    failed = json("{\"event\":\"connect_loops\","
                  "\"error\":{\"code\":5000}}");
    failed_desc = json("{\"event\":\"connect_loops\",\"response\":{},"
                       "\"error\":{\"code\":5000,\"description\":\"auth\"}}");
    testrun(ok && failed && failed_desc);

    event_connect_loops_response(NULL, socket, ok);
    event_connect_loops_response(self, socket, NULL);

    peer->sent.loops = true;
    ov_interconnect_i_event_signaling_connect_loops(self, "connect_loops",
                                                    socket, failed);
    testrun(!peer->sent.loops);

    peer->sent.loops = true;
    ov_interconnect_i_event_signaling_connect_loops(self, "connect_loops",
                                                    socket, failed_desc);
    testrun(!peer->sent.loops);

    // no session the loops are for
    peer->sent.loops = true;
    ov_interconnect_i_event_signaling_connect_loops(self, "connect_loops",
                                                    socket, ok);
    testrun(!peer->sent.loops);
    testrun(0 == ov_dict_count(self->session.by_signaling));

    ok = ov_value_free(ok);
    failed = ov_value_free(failed);
    failed_desc = ov_value_free(failed_desc);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool udp_got_dtls(ov_event_loop *loop, int socket, uint64_t usecs) {

    uint8_t buf[2048] = {0};
    uint64_t start = ov_time_get_current_time_usecs();

    while (ov_time_get_current_time_usecs() - start < usecs) {

        loop->run(loop, 10 * 1000);

        ssize_t bytes = recv(socket, buf, sizeof(buf), MSG_DONTWAIT);

        // RFC 7983
        if ((bytes > 0) && (buf[0] >= 20) && (buf[0] <= 63))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* The requests of the client role, sent to a remote which answers them. */
int test_client_role(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    ov_value *loops = generate_loop_config();
    testrun(ov_interconnect_load_loops(self, loops));
    loops = ov_value_free(loops);

    const char *fingerprint = ov_dtls_get_fingerprint(self->dtls);
    const int listener = self->socket.signaling;

    uint16_t port = 0;
    int udp = udp_open(&port);
    testrun(-1 != udp);

    Client client = {0};
    testrun(client_open(loop, self, &client));
    testrun(0 ==
            client_request_code(loop, &client, msg_register(TEST_PASSWORD)));

    int socket = peer_socket(self);
    testrun(0 < socket);

    // (1) connected: the register with the password is sent

    ov_interconnect_i_cb_signaling_connected(self, socket);
    testrun(socket == self->socket.signaling);
    self->socket.signaling = listener;

    Peer *peer = ov_interconnect_i_peer_get(self, socket);
    testrun(peer);
    testrun(peer->sent.reg);
    testrun(!peer->registered);

    ov_value *msg = client_recv(loop, &client, TEST_DEADLINE_USECS, NULL);
    testrun(msg);
    testrun(!ov_value_api_get_response(msg));
    testrun(0 == strcmp("register", ov_value_api_get_event(msg)));
    testrun(0 == strcmp("interconnect",
                        ov_value_get_string(ov_value_pointer_get(
                            msg, "/" OV_KEY_PARAMETER "/" OV_KEY_NAME))));
    testrun(0 == strcmp(TEST_PASSWORD,
                        ov_value_get_string(ov_value_pointer_get(
                            msg, "/" OV_KEY_PARAMETER "/" OV_KEY_PASSWORD))));
    testrun(OV_INTERCONNECT_MSG_PROTOCOL ==
            ov_interconnect_msg_get_version(ov_value_api_get_parameter(msg)));
    msg = ov_value_free(msg);

    // (2) register response: the connect_media is sent

    msg = msg_response("register", port, fingerprint);
    testrun(client_send(&client, msg));
    msg = ov_value_free(msg);

    msg = client_recv(loop, &client, TEST_DEADLINE_USECS, NULL);
    testrun(msg);
    testrun(!ov_value_api_get_response(msg));
    testrun(0 == strcmp("connect_media", ov_value_api_get_event(msg)));
    testrun(0 == strcmp(self->config.socket.media.host,
                        ov_value_get_string(ov_value_pointer_get(
                            msg, "/" OV_KEY_PARAMETER "/" OV_KEY_HOST))));
    testrun(self->config.socket.media.port ==
            ov_value_get_number(
                ov_value_pointer_get(msg, "/" OV_KEY_PARAMETER "/" OV_KEY_PORT)));
    testrun(0 == strcmp(fingerprint,
                        ov_value_get_string(ov_value_pointer_get(
                            msg, "/" OV_KEY_PARAMETER "/" OV_KEY_FINGERPRINT))));
    testrun(0 == strcmp(OV_INTERCONNECT_DEFAULT_CODEC,
                        ov_value_get_string(ov_value_pointer_get(
                            msg, "/" OV_KEY_PARAMETER "/" OV_KEY_CODEC))));
    testrun(0 == strcmp("interconnect",
                        ov_value_get_string(ov_value_pointer_get(
                            msg, "/" OV_KEY_PARAMETER "/" OV_KEY_NAME))));
    msg = ov_value_free(msg);

    testrun(!peer->sent.reg);
    testrun(peer->sent.media);
    testrun(0 == ov_dict_count(self->session.by_signaling));

    /* (3) connect_media response: the session of the media address of the
     * remote, which starts the DTLS handshake to it */

    msg = msg_response("connect_media", port, fingerprint);
    testrun(client_send(&client, msg));
    msg = ov_value_free(msg);

    testrun(udp_got_dtls(loop, udp, TEST_DEADLINE_USECS));

    testrun(!peer->sent.media);
    testrun(1 == ov_dict_count(self->session.by_signaling));
    testrun(1 == ov_dict_count(self->session.by_media_remote));

    ov_interconnect_session *session =
        ov_interconnect_i_get_session_by_signaling_socket(self, socket);
    testrun(session);

    ov_socket_data remote = {.host = "127.0.0.1", .port = port};
    testrun(session ==
            ov_interconnect_i_get_session_by_media_remote(self, &remote));
    testrun(socket == ov_interconnect_session_get_signaling_socket(session));
    testrun(OV_DTLS_ACTIVE == session->dtls.type);
    testrun(0 == strcmp(fingerprint, session->remote.fingerprint));
    testrun(0 == strcmp("test", session->config.remote.interface));

    // a second response is not the response of another session
    uint16_t port2 = 0;
    int udp2 = udp_open(&port2);
    testrun(-1 != udp2);

    msg = msg_response("connect_media", port2, fingerprint);
    peer->sent.media = true;
    ov_interconnect_i_event_signaling_connect_media(self, "connect_media",
                                                    socket, msg);
    msg = ov_value_free(msg);

    testrun(!peer->sent.media);
    testrun(1 == ov_dict_count(self->session.by_signaling));
    testrun(session ==
            ov_interconnect_i_get_session_by_signaling_socket(self, socket));
    remote.port = port2;
    testrun(!ov_interconnect_i_get_session_by_media_remote(self, &remote));

    // a register response with a session: no second connect_media
    msg = msg_response("register", port, fingerprint);
    peer->sent.reg = true;
    ov_interconnect_i_event_signaling_register(self, "register", socket, msg);
    msg = ov_value_free(msg);
    testrun(!peer->sent.reg);
    testrun(!peer->sent.media);

    // (4) connect_loops response: the loops of the session

    msg = msg_response("connect_loops", port, fingerprint);

    // not requested
    ov_interconnect_i_event_signaling_connect_loops(self, "connect_loops",
                                                    socket, msg);
    testrun(0 == ov_dict_count(session->loops));

    peer->sent.loops = true;
    testrun(client_send(&client, msg));
    msg = ov_value_free(msg);

    bool closed = false;
    testrun(!client_recv(loop, &client, 100 * 1000, &closed));
    testrun(!closed);

    testrun(!peer->sent.loops);
    testrun(1 == ov_dict_count(session->loops));
    testrun(1234 == (uintptr_t)ov_dict_get(session->loops, "one"));

    /* loops which are none, of some other instance, or with the SSRC of
     * another loop are not added */

    // (the ones no loop is taken of: see test_failed_paths_close)

    const char *invalid[] = {
        "{\"event\":\"connect_loops\",\"response\":{\"loops\":["
        "{\"name\":\"unknown\",\"ssrc\":77}]}}",
        "{\"event\":\"connect_loops\",\"response\":{\"loops\":["
        "{\"name\":\"two\",\"ssrc\":1234}]}}",
        "{\"event\":\"connect_loops\",\"response\":{\"loops\":["
        "{\"name\":\"one\",\"ssrc\":1234},{\"ssrc\":77},"
        "{\"name\":\"two\",\"ssrc\":78}]}}"};

    const char *reasons[] = {
        "this instance has no loop of this name: unknown",
        "the remote has no loop of this name, or does not allow it: ",
        "the remote has no loop of this name, or does not allow it: "};

    FILE *log = tmpfile();
    testrun(log);
    ov_log_output output = {.filehandle = fileno(log)};
    ov_log_set_output("ov_interconnect_core.c", 0, OV_LOG_WARNING, output);
    peer->unconnected.logged = false;

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        testrun(0 == ftruncate(fileno(log), 0));
        testrun(0 == lseek(fileno(log), 0, SEEK_SET));

        msg = json(invalid[i]);
        testrun(msg);
        peer->sent.loops = true;
        ov_interconnect_i_event_signaling_connect_loops(self, "connect_loops",
                                                        socket, msg);
        msg = ov_value_free(msg);

        testrun(!peer->sent.loops);
        testrun(1 == ov_dict_count(session->loops));
        testrun(!ov_dict_is_set(session->loops, "two"));
        testrun(!ov_dict_is_set(session->loops, "unknown"));

        // told: ours are missing in the answer, or one of it is unknown
        testrun(peer->unconnected.logged);
        peer->unconnected.logged = false;

        char text[2000] = {0};
        testrun(0 < pread(fileno(log), text, sizeof(text) - 1, 0));
        testrun(strstr(text, reasons[i]));
    }

    output.filehandle = STDERR_FILENO;
    ov_log_set_output("ov_interconnect_core.c", 0, OV_LOG_WARNING, output);
    fclose(log);

    // as many loops as a session has
    msg = json("{\"event\":\"connect_loops\",\"response\":{\"loops\":[]}}");
    testrun(msg);
    ov_value *array =
        ov_value_pointer_get(msg, "/" OV_KEY_RESPONSE "/" OV_KEY_LOOPS);
    testrun(array);

    // (one more: see test_failed_paths_close)
    for (size_t i = 0; i < OV_INTERCONNECT_SESSION_LOOPS_MAX; i++) {

        ov_value *item = ov_value_object();
        ov_value_object_set(item, OV_KEY_NAME, ov_value_string("two"));
        ov_value_object_set(item, OV_KEY_SSRC, ov_value_number(78));
        testrun(ov_value_array_push(array, item));
    }

    testrun(OV_INTERCONNECT_SESSION_LOOPS_MAX == ov_value_array_count(array));
    peer->sent.loops = true;
    ov_interconnect_i_event_signaling_connect_loops(self, "connect_loops",
                                                    socket, msg);
    testrun(78 == (uintptr_t)ov_dict_get(session->loops, "two"));
    testrun(2 == ov_dict_count(session->loops));
    msg = ov_value_free(msg);

    /* (5) the media address of the session is not the address of the
     * session of some other connection: that one is closed */

    Client two = {0};
    testrun(client_open(loop, self, &two));
    testrun(0 == client_request_code(loop, &two, msg_register(TEST_PASSWORD)));
    testrun(2 == ov_dict_count(self->peers));

    msg = msg_response("connect_media", port, fingerprint);
    testrun(client_send(&two, msg));
    msg = ov_value_free(msg);

    // not requested
    testrun(!client_recv(loop, &two, 100 * 1000, &closed));
    testrun(!closed);
    testrun(2 == ov_dict_count(self->peers));

    for (int i = 3; i < 1024; i++) {

        Peer *other = ov_interconnect_i_peer_get(self, i);
        if (other && (other != peer))
            other->sent.media = true;
    }

    msg = msg_response("connect_media", port, fingerprint);
    testrun(client_send(&two, msg));
    msg = ov_value_free(msg);

    testrun(!client_recv(loop, &two, TEST_DEADLINE_USECS, &closed));
    testrun(closed);
    testrun(1 == ov_dict_count(self->peers));
    testrun(1 == ov_dict_count(self->session.by_signaling));
    remote.port = port;
    testrun(session ==
            ov_interconnect_i_get_session_by_media_remote(self, &remote));
    client_close(&two);

    // (6) a response with a host which is no address closes the connection

    testrun(client_open(loop, self, &two));
    testrun(0 == client_request_code(loop, &two, msg_register(TEST_PASSWORD)));
    testrun(2 == ov_dict_count(self->peers));

    for (int i = 3; i < 1024; i++) {

        Peer *other = ov_interconnect_i_peer_get(self, i);
        if (other && (other != peer))
            other->sent.media = true;
    }

    msg = msg_response("connect_media", port2, fingerprint);
    testrun(ov_value_object_set(ov_value_api_get_response(msg), OV_KEY_HOST,
                                ov_value_string("not-an-ip.example")));
    testrun(client_send(&two, msg));
    msg = ov_value_free(msg);

    testrun(!client_recv(loop, &two, TEST_DEADLINE_USECS, &closed));
    testrun(closed);
    testrun(1 == ov_dict_count(self->peers));
    testrun(1 == ov_dict_count(self->session.by_signaling));
    testrun(1 == ov_dict_count(self->session.by_media_remote));
    testrun(!udp_got_something(udp2));
    client_close(&two);

    // (7) an error as response to the register closes the connection

    ov_interconnect_i_cb_signaling_connected(self, socket);
    self->socket.signaling = listener;

    // the session of the former connection is gone
    testrun(0 == ov_dict_count(self->session.by_signaling));
    testrun(0 == ov_dict_count(self->session.by_media_remote));

    msg = client_recv(loop, &client, TEST_DEADLINE_USECS, NULL);
    testrun(msg);
    ov_value *res = ov_value_api_create_error_response(msg, OV_ERROR_CODE_AUTH,
                                                       OV_ERROR_DESC_AUTH);
    testrun(res);
    testrun(client_send(&client, res));
    res = ov_value_free(res);
    msg = ov_value_free(msg);

    testrun(!client_recv(loop, &client, TEST_DEADLINE_USECS, &closed));
    testrun(closed);
    testrun(0 == ov_dict_count(self->peers));
    testrun(listener == self->socket.signaling);

    client_close(&client);
    close(udp);
    close(udp2);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* What cannot go on is closed, for the client role to start anew: the remote
 * stayed registered, but without media, until somebody restarted it */
int test_failed_paths_close(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    ov_value *loops = generate_loop_config();
    testrun(ov_interconnect_load_loops(self, loops));
    loops = ov_value_free(loops);

    const char *fingerprint = ov_dtls_get_fingerprint(self->dtls);
    const int listener = self->socket.signaling;

    uint16_t port = 0;
    int udp = udp_open(&port);
    testrun(-1 != udp);

    const char *invalid[] = {
        "{\"event\":\"connect_loops\",\"response\":{}}",
        "{\"event\":\"connect_loops\",\"response\":{\"loops\":{}}}",
        "{\"event\":\"connect_loops\",\"response\":{\"loops\":["
        "{\"ssrc\":77},{\"name\":\"two\",\"ssrc\":78}]}}",
        "{\"event\":\"connect_loops\",\"response\":{\"loops\":["
        "{\"name\":\"two\",\"ssrc\":0}]}}",
        "{\"event\":\"connect_loops\",\"response\":{\"loops\":[1]}}",
        NULL,  // more loops than a session has
        "none" // valid, but there is no session
    };

    const size_t count = sizeof(invalid) / sizeof(invalid[0]);

    // count: no connect_media to be sent, count + 1: no answer to one
    for (size_t i = 0; i < count + 2; i++) {

        Client client = {0};
        testrun(client_open(loop, self, &client));
        testrun(0 == client_request_code(loop, &client,
                                         msg_register(TEST_PASSWORD)));

        int socket = peer_socket(self);
        testrun(0 < socket);

        ov_value *msg = NULL;

        if (count + 1 == i) {

            // the server role
            fake.random = true;
            msg = ov_interconnect_msg_connect_media(
                "test", OV_INTERCONNECT_DEFAULT_CODEC, "127.0.0.1", port,
                fingerprint);
            uint8_t part[OV_INTERCONNECT_KEEPALIVE_KEY_SIZE] = {1};
            testrun(ov_interconnect_msg_set_keepalive_key(
                ov_value_api_get_parameter(msg), part, sizeof(part)));

        } else {

            ov_interconnect_i_cb_signaling_connected(self, socket);
            self->socket.signaling = listener;
            msg = client_recv(loop, &client, TEST_DEADLINE_USECS, NULL);
            testrun(msg);
            msg = ov_value_free(msg);

            Peer *peer = ov_interconnect_i_peer_get(self, socket);
            testrun(peer);

            if (count == i) {

                fake.random = true;
                msg = msg_response("register", port, fingerprint);

            } else {

                peer->sent.reg = false;

                if (count - 1 != i) {

                    peer->sent.media = true;
                    msg = msg_response("connect_media", port, fingerprint);
                    ov_interconnect_i_event_signaling_connect_media(
                        self, "connect_media", socket, msg);
                    msg = ov_value_free(msg);
                    testrun(1 == ov_dict_count(self->session.by_signaling));
                }

                peer->sent.loops = true;

                if (invalid[i] && (count - 1 != i))
                    msg = json(invalid[i]);
                else
                    msg = msg_response("connect_loops", port, fingerprint);

                for (size_t k = 0; !invalid[i] &&
                                   (k < OV_INTERCONNECT_SESSION_LOOPS_MAX);
                     k++) {

                    ov_value *item = ov_value_object();
                    ov_value_object_set(item, OV_KEY_NAME,
                                        ov_value_string("two"));
                    ov_value_object_set(item, OV_KEY_SSRC, ov_value_number(78));
                    testrun(ov_value_array_push(
                        ov_value_pointer_get(
                            msg, "/" OV_KEY_RESPONSE "/" OV_KEY_LOOPS),
                        item));
                }
            }
        }

        testrun(msg);
        testrun(client_send(&client, msg));
        msg = ov_value_free(msg);

        bool closed = false;
        testrun(!client_recv(loop, &client, TEST_DEADLINE_USECS, &closed));
        testrun(closed);
        testrun(0 == ov_dict_count(self->peers));
        testrun(0 == ov_dict_count(self->session.by_signaling));
        testrun(0 == ov_dict_count(self->session.by_media_remote));

        fake.random = false;
        client_close(&client);
    }

    close(udp);
    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The client role with require_signed_keepalive: a server which sends no
 * part of the keepalive key gets no session, its connection is closed. */
int test_client_requires_signed_keepalive(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    const char *fingerprint = ov_dtls_get_fingerprint(self->dtls);
    const int listener = self->socket.signaling;

    uint16_t port = 0;
    int udp = udp_open(&port);
    testrun(-1 != udp);

    Client client = {0};
    testrun(client_open(loop, self, &client));
    testrun(0 ==
            client_request_code(loop, &client, msg_register(TEST_PASSWORD)));

    int socket = peer_socket(self);
    testrun(0 < socket);

    ov_interconnect_i_cb_signaling_connected(self, socket);
    self->socket.signaling = listener;

    ov_value *msg = client_recv(loop, &client, TEST_DEADLINE_USECS, NULL);
    testrun(msg);
    msg = ov_value_free(msg);

    msg = msg_response("register", port, fingerprint);
    testrun(client_send(&client, msg));
    msg = ov_value_free(msg);

    msg = client_recv(loop, &client, TEST_DEADLINE_USECS, NULL);
    testrun(msg);
    testrun(0 == strcmp("connect_media", ov_value_api_get_event(msg)));
    msg = ov_value_free(msg);

    Peer *peer = ov_interconnect_i_peer_get(self, socket);
    testrun(peer && peer->sent.media && peer->keepalive.set);

    self->config.require_signed_keepalive = true;

    // the response carries no keepalive key
    msg = msg_response("connect_media", port, fingerprint);
    testrun(!ov_value_pointer_get(
        msg, "/" OV_KEY_RESPONSE "/" OV_INTERCONNECT_MSG_KEEPALIVE_KEY));
    testrun(client_send(&client, msg));
    msg = ov_value_free(msg);

    bool closed = false;
    testrun(!client_recv(loop, &client, TEST_DEADLINE_USECS, &closed));
    testrun(closed);
    testrun(0 == ov_dict_count(self->session.by_signaling));
    testrun(0 == ov_dict_count(self->session.by_media_remote));
    testrun(!udp_got_dtls(loop, udp, 100 * 1000));

    client_close(&client);
    close(udp);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A message of the instance of up to 256k, NULL if there is none within 2
 * seconds. */
static ov_value *client_recv_long(ov_event_loop *loop, Client *client) {

    const size_t size = 256 * 1024;
    char *buffer = calloc(1, size);
    if (!buffer)
        return NULL;

    ov_value *out = NULL;
    size_t have = 0;

    uint64_t start = ov_time_get_current_time_usecs();

    for (size_t i = 0; (i < TEST_RUNS_MAX) && !out && (have < size - 1) &&
                       (ov_time_get_current_time_usecs() - start < TEST_DEADLINE_USECS);
         i++) {

        loop->run(loop, 10 * 1000);

        int r = SSL_read(client->ssl, buffer + have, (int)(size - 1 - have));

        if (r <= 0)
            continue;

        have += (size_t)r;
        out = ov_value_json_parse(buffer, have, ov_value_config_default(),
                                  NULL);
    }

    free(buffer);
    return out;
}

/*----------------------------------------------------------------------------*/

/* Requests of a registered remote. */
int test_server_role_requests(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    ov_value *loops = generate_loop_config();
    testrun(ov_interconnect_load_loops(self, loops));
    loops = ov_value_free(loops);

    uint16_t port = 0;
    int udp = udp_open(&port);
    testrun(-1 != udp);

    Client client = {0};
    testrun(client_open(loop, self, &client));
    testrun(0 ==
            client_request_code(loop, &client, msg_register(TEST_PASSWORD)));

    int socket = peer_socket(self);
    testrun(0 < socket);

    // (1) connect_media: the host is an address, each string is set

    ov_value *msg = msg_connect_media(self, port);
    ov_value *par = ov_value_api_get_parameter(msg);
    testrun(ov_value_object_set(par, OV_KEY_HOST,
                                ov_value_string("not-an-ip.example")));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            client_request_code(loop, &client, msg));

    const char *strings[] = {OV_KEY_HOST, OV_KEY_NAME, OV_KEY_FINGERPRINT};

    for (size_t i = 0; i < sizeof(strings) / sizeof(strings[0]); i++) {

        msg = msg_connect_media(self, port);
        par = ov_value_api_get_parameter(msg);
        testrun(ov_value_object_set(par, strings[i], ov_value_string("")));
        testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
                client_request_code(loop, &client, msg));

        msg = msg_connect_media(self, port);
        par = ov_value_api_get_parameter(msg);
        testrun(ov_value_object_set(par, strings[i], ov_value_number(1)));
        testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
                client_request_code(loop, &client, msg));
    }

    msg = msg_connect_media(self, port);
    par = ov_value_api_get_parameter(msg);
    testrun(ov_value_object_del(par, OV_KEY_CODEC));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            client_request_code(loop, &client, msg));

    msg = msg_connect_media(self, port);
    par = ov_value_api_get_parameter(msg);
    testrun(ov_value_object_del(par, OV_KEY_PORT));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            client_request_code(loop, &client, msg));

    testrun(0 == ov_dict_count(self->session.by_signaling));
    testrun(0 == ov_dict_count(self->session.by_media_remote));

    /* (2) without encryption a remote without fingerprint gets a session,
     * which has none */

    self->config.encryption = false;

    ov_value *res = client_request(
        loop, &client,
        ov_interconnect_msg_connect_media("test", OV_INTERCONNECT_DEFAULT_CODEC,
                                          "127.0.0.1", port, NULL));
    testrun(res);
    testrun(ov_value_api_get_response(res));
    testrun(0 == ov_value_api_get_error_code(res));
    testrun(0 == strcmp("interconnect",
                        ov_value_get_string(ov_value_pointer_get(
                            res, "/" OV_KEY_RESPONSE "/" OV_KEY_NAME))));
    res = ov_value_free(res);

    self->config.encryption = true;

    ov_interconnect_session *session =
        ov_interconnect_i_get_session_by_signaling_socket(self, socket);
    testrun(session);
    testrun(0 == session->remote.fingerprint[0]);
    testrun(port == ov_interconnect_session_get_media_remote(session).port);
    testrun(0 == strcmp("test", session->config.remote.interface));

    // (3) connect_loops

    msg = msg_connect_loops();
    par = ov_value_api_get_parameter(msg);
    testrun(ov_value_object_set(par, OV_KEY_LOOPS, ov_value_string("one")));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            client_request_code(loop, &client, msg));

    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            client_request_code(loop, &client,
                                ov_interconnect_msg_connect_loops()));

    const char *invalid[] = {
        "{\"event\":\"connect_loops\",\"parameter\":{\"loops\":["
        "{\"name\":\"one\",\"ssrc\":1},{\"ssrc\":2}]}}",
        "{\"event\":\"connect_loops\",\"parameter\":{\"loops\":["
        "{\"name\":\"one\",\"ssrc\":0}]}}",
        "{\"event\":\"connect_loops\",\"parameter\":{\"loops\":["
        "{\"name\":\"one\",\"ssrc\":4294967296}]}}",
        "{\"event\":\"connect_loops\",\"parameter\":{\"loops\":["
        "{\"name\":\"one\",\"ssrc\":1.5}]}}",
        "{\"event\":\"connect_loops\",\"parameter\":{\"loops\":["
        "{\"name\":1,\"ssrc\":1}]}}",
        "{\"event\":\"connect_loops\",\"parameter\":{\"loops\":["
        "{\"name\":\"one\"}]}}"};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
                client_request_code(loop, &client, json(invalid[i])));
        testrun(0 == ov_dict_count(session->loops));
    }

    testrun(!validate_loop_item(0, NULL, NULL));

    /* Each loop of this instance once, with the SSRC of it. Not added: a
     * loop named twice, a loop of the remote only, a loop with the SSRC of
     * another one. */

    const ov_interconnect_loop *one = ov_interconnect_get_loop(self, "one");
    const ov_interconnect_loop *three = ov_interconnect_get_loop(self, "three");
    testrun(one && three);

    res = client_request(
        loop, &client,
        json("{\"event\":\"connect_loops\",\"parameter\":{\"loops\":["
             "{\"name\":\"one\",\"ssrc\":1234},"
             "{\"name\":\"one\",\"ssrc\":1235},"
             "{\"name\":\"unknown\",\"ssrc\":1236},"
             "{\"name\":\"two\",\"ssrc\":1234},"
             "{\"name\":\"three\",\"ssrc\":4294967295}]}}"));
    testrun(res);
    testrun(0 == ov_value_api_get_error_code(res));

    const ov_value *added =
        ov_value_pointer_get(res, "/" OV_KEY_RESPONSE "/" OV_KEY_LOOPS);
    testrun(ov_value_is_array(added));
    testrun(2 == ov_value_array_count(added));

    testrun(0 == strcmp("one", ov_value_get_string(ov_value_pointer_get(
                                   added, "/0/" OV_KEY_NAME))));
    testrun(ov_interconnect_loop_get_ssrc(one) ==
            ov_value_get_number(ov_value_pointer_get(added, "/0/" OV_KEY_SSRC)));
    testrun(0 == strcmp("three", ov_value_get_string(ov_value_pointer_get(
                                     added, "/1/" OV_KEY_NAME))));
    testrun(ov_interconnect_loop_get_ssrc(three) ==
            ov_value_get_number(ov_value_pointer_get(added, "/1/" OV_KEY_SSRC)));
    res = ov_value_free(res);

    testrun(2 == ov_dict_count(session->loops));
    testrun(1234 == (uintptr_t)ov_dict_get(session->loops, "one"));
    testrun(UINT32_MAX == (uintptr_t)ov_dict_get(session->loops, "three"));
    testrun(!ov_dict_is_set(session->loops, "two"));
    testrun(!ov_dict_is_set(session->loops, "unknown"));

    // more loops than a session has
    ov_value *msg_many = msg_connect_loops();
    ov_value *many =
        ov_value_pointer_get(msg_many, "/" OV_KEY_PARAMETER "/" OV_KEY_LOOPS);
    testrun(many);

    while (ov_value_array_count(many) <= OV_INTERCONNECT_SESSION_LOOPS_MAX) {

        ov_value *entry = ov_value_object();
        ov_value_object_set(entry, OV_KEY_NAME, ov_value_string("two"));
        ov_value_object_set(entry, OV_KEY_SSRC, ov_value_number(5));
        testrun(ov_value_array_push(many, entry));
    }

    ov_interconnect_i_event_signaling_connect_loops(self, "connect_loops",
                                                    socket, msg_many);
    msg_many = ov_value_free(msg_many);

    // the response has the request, which is more than client_recv reads
    res = client_recv_long(loop, &client);
    testrun(res);
    testrun(ov_value_api_get_response(res));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR == ov_value_api_get_error_code(res));
    res = ov_value_free(res);
    testrun(!ov_dict_is_set(session->loops, "two"));

    // (4) the items of the loops without session or instance

    ov_value *array = ov_value_array();
    uint32_t remote_ssrcs[3] = {0};
    struct container container = {.self = self,
                                  .session = session,
                                  .array = array,
                                  .peer = ov_interconnect_i_peer_get(self,
                                                                     socket),
                                  .socket = socket,
                                  .remote_ssrcs = remote_ssrcs,
                                  .remote_ssrcs_capacity = 3};
    ov_value *item = json("{\"name\":\"two\",\"ssrc\":5}");
    ov_value *noname = json("{\"ssrc\":5}");
    ov_value *nossrc = json("{\"name\":\"two\"}");
    testrun(array && item && noname && nossrc);
    testrun(!add_loops(0, NULL, &container));
    testrun(!add_loops(0, item, NULL));
    testrun(!add_loops(0, noname, &container));
    testrun(!add_loops(0, nossrc, &container));
    testrun(!add_loops_response(0, NULL, &container));
    testrun(!add_loops_response(0, item, NULL));
    testrun(!ov_dict_is_set(session->loops, "two"));
    testrun(0 == ov_value_array_count(array));

    // an item, added without the names seen so far
    const ov_interconnect_loop *two = ov_interconnect_get_loop(self, "two");
    testrun(two);
    testrun(add_loops(0, item, &container));
    testrun(1 == ov_value_array_count(array));
    testrun(ov_interconnect_loop_get_ssrc(two) ==
            ov_value_get_number(ov_value_pointer_get(array, "/0/" OV_KEY_SSRC)));
    testrun(5 == remote_ssrcs[0]);

    /* Collected only: a request which failed half way left the loops up to
     * there in the session, and told the remote that none was added */
    testrun(!ov_dict_is_set(session->loops, "two"));

    // no room for the SSRC of another one: fails, the session untouched
    ov_value *item_one = json("{\"name\":\"one\",\"ssrc\":6}");
    ov_value *item_three = json("{\"name\":\"three\",\"ssrc\":1234}");
    testrun(item_one && item_three);
    container.remote_ssrcs_capacity = 1;
    testrun(!add_loops(0, item_one, &container));
    testrun(1 == ov_value_array_count(array));
    testrun(!ov_dict_is_set(session->loops, "two"));
    container.remote_ssrcs_capacity = 3;

    // one which the session refuses: 1234 is the SSRC of "one" already
    testrun(add_loops(0, item_three, &container));
    testrun(add_loops(0, item_one, &container));
    testrun(3 == ov_value_array_count(array));

    testrun(!apply_added_loops(NULL));
    container.remote_ssrcs_capacity = 2;
    testrun(!apply_added_loops(&container));
    testrun(!ov_dict_is_set(session->loops, "two"));
    container.remote_ssrcs_capacity = 3;

    testrun(apply_added_loops(&container));
    testrun(5 == (uintptr_t)ov_dict_get(session->loops, "two"));
    testrun(6 == (uintptr_t)ov_dict_get(session->loops, "one"));
    testrun(UINT32_MAX == (uintptr_t)ov_dict_get(session->loops, "three"));
    testrun(2 == ov_value_array_count(array));
    testrun(0 == strcmp("two", ov_value_get_string(ov_value_pointer_get(
                                   array, "/0/" OV_KEY_NAME))));
    testrun(0 == strcmp("one", ov_value_get_string(ov_value_pointer_get(
                                   array, "/1/" OV_KEY_NAME))));

    item_one = ov_value_free(item_one);
    item_three = ov_value_free(item_three);

    item = ov_value_free(item);
    noname = ov_value_free(noname);
    nossrc = ov_value_free(nossrc);
    array = ov_value_free(array);

    client_close(&client);
    close(udp);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The name of the loop at index of the loops of a response, "" without one */
static const char *response_loop(const ov_value *res, size_t index) {

    const char *name = ov_value_get_string(ov_value_object_get(
        ov_value_array_get(ov_value_pointer_get(
                               res, "/" OV_KEY_RESPONSE "/" OV_KEY_LOOPS),
                           index),
        OV_KEY_NAME));

    return name ? name : "";
}

/*----------------------------------------------------------------------------*/

static ov_value *msg_connect_loops_named(const char *names[], size_t count) {

    ov_value *out = ov_interconnect_msg_connect_loops();
    ov_value *par = ov_value_api_set_parameter(out);
    ov_value *loops = ov_value_array();
    ov_value_object_set(par, OV_KEY_LOOPS, loops);

    for (size_t i = 0; i < count; i++) {

        ov_value *item = ov_value_object();
        ov_value_object_set(item, OV_KEY_NAME, ov_value_string(names[i]));
        ov_value_object_set(item, OV_KEY_SSRC, ov_value_number(1000 + i));
        ov_value_array_push(loops, item);
    }

    return out;
}

/*----------------------------------------------------------------------------*/

/* Loops only one of both instances has are told once in a while */
int test_unconnected_loops(void) {

    Unconnected loops = {0};
    Peer peer = {0};

    testrun(!ov_interconnect_i_unconnected_log(&peer, 1, "x", &loops));
    testrun(!peer.unconnected.logged);

    ov_interconnect_i_unconnected_add(NULL, "one");
    ov_interconnect_i_unconnected_add(&loops, NULL);
    testrun(0 == loops.count);

    ov_interconnect_i_unconnected_add(&loops, "one");
    ov_interconnect_i_unconnected_add(&loops, "two");
    testrun(2 == loops.count);
    testrun(0 == strcmp(loops.names, "one, two"));

    testrun(!ov_interconnect_i_unconnected_log(NULL, 1, "x", &loops));
    testrun(!ov_interconnect_i_unconnected_log(&peer, 1, NULL, &loops));
    testrun(!ov_interconnect_i_unconnected_log(&peer, 1, "x", NULL));
    testrun(ov_interconnect_i_unconnected_log(&peer, 1, "x", &loops));
    testrun(!ov_interconnect_i_unconnected_log(&peer, 1, "x", &loops));

    peer.unconnected.last_usec -= IMPL_UNCONNECTED_LOG_INTERVAL_USEC;
    testrun(ov_interconnect_i_unconnected_log(&peer, 1, "x", &loops));

    // the clock was set back
    peer.unconnected.last_usec += IMPL_UNCONNECTED_LOG_INTERVAL_USEC;
    testrun(ov_interconnect_i_unconnected_log(&peer, 1, "x", &loops));

    // any number of them, of any length
    char name[2 * IMPL_UNCONNECTED_NAMES_MAX] = {0};
    memset(name, 'n', sizeof(name) - 1);
    loops = (Unconnected){0};
    ov_interconnect_i_unconnected_add(&loops, name);
    testrun(0 < strlen(loops.names));
    for (size_t i = 0; i < 1000; i++)
        ov_interconnect_i_unconnected_add(&loops, "some loop");
    testrun(1001 == loops.count);
    testrun(sizeof(loops.names) > strlen(loops.names));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Peers, each with a name, a password, loops, sessions and a media network
 * of its own, and a password of the cc socket which is none of them. */
int test_peer_identities(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config io_config = {.loop = loop};
    strncpy(io_config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(io_config);
    testrun(io);

    char *file_alpha = test_password_file("alpha.pw", "secret of alpha");
    char *file_beta = test_password_file("beta.pw", "secret of beta");
    char *file_command = test_password_file("command.pw", "secret of cc");
    testrun(file_alpha && file_beta && file_command);

    char buffer[4 * PATH_MAX] = {0};
    snprintf(buffer, sizeof(buffer),
             "{\"alpha\":{\"password\":{\"path\":\"%s\"},"
             "\"loops\":[\"one\",\"two\",\"unknown\"]},"
             "\"beta\":{\"password\":{\"path\":\"%s\"},\"loops\":[],"
             "\"sessions\":2,\"media\":\"127.0.0.0/8\"}}",
             file_alpha, file_beta);

    ov_value *peers = json(buffer);
    testrun(peers);

    ov_interconnect_config config = test_config(loop, io);
    config.password[0] = 0;
    config.peers = peers;
    strncpy(config.command.password, file_command, PATH_MAX - 1);
    config.socket.cc = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    ov_interconnect *self = ov_interconnect_create(config);
    testrun(self);

    // the config is read, not kept
    peers = ov_value_free(peers);
    testrun(NULL == self->config.peers);
    testrun(NULL == self->legacy);
    testrun(2 == ov_dict_count(self->identities));

    ov_value *loops = generate_loop_config();
    testrun(ov_interconnect_load_loops(self, loops));
    loops = ov_value_free(loops);

    uint16_t port = 0;
    uint16_t port_two = 0;
    uint16_t port_three = 0;
    int udp = udp_open(&port);
    int udp_two = udp_open(&port_two);
    int udp_three = udp_open(&port_three);
    testrun((-1 != udp) && (-1 != udp_two) && (-1 != udp_three));

    // (1) a peer registers with its name and its password, with no other

    Client alpha = {0};
    testrun(client_open(loop, self, &alpha));

    testrun(OV_ERROR_CODE_AUTH ==
            client_request_code(loop, &alpha,
                                msg_register_as("alpha", "secret of beta")));
    testrun(OV_ERROR_CODE_AUTH ==
            client_request_code(loop, &alpha,
                                msg_register_as("gamma", "secret of alpha")));
    testrun(0 == ov_dict_count(self->peers));

    testrun(0 == client_request_code(
                     loop, &alpha, msg_register_as("alpha", "secret of alpha")));

    int socket_alpha = peer_socket(self);
    Peer *peer = ov_interconnect_i_peer_get(self, socket_alpha);
    testrun(peer && peer->registered && peer->identity);
    testrun(0 == strcmp("alpha", peer->identity->name));
    testrun(peer->identity == ov_dict_get(self->identities, "alpha"));

    // neither the password of the cc socket nor of the instance is one
    testrun(!ov_interconnect_i_authenticate(self, "alpha", "secret of cc"));
    testrun(!ov_interconnect_i_authenticate(self, "alpha", TEST_PASSWORD));
    testrun(!ov_interconnect_i_authenticate(self, "alpha", ""));
    testrun(!ov_interconnect_i_authenticate(self, "", "secret of alpha"));
    testrun(!ov_interconnect_i_authenticate(self, NULL, "secret of alpha"));
    testrun(!ov_interconnect_i_authenticate(self, "alpha", NULL));
    testrun(!ov_interconnect_i_authenticate(NULL, "alpha", "secret of alpha"));

    /* (2) the media address is the address of the signaling connection,
     * unless the peer has a media network */

    const char *refused[] = {"127.0.0.2", "192.0.2.1", "224.0.0.1",
                             "0.0.0.0",   "::",        "ff02::1",
                             "255.255.255.255"};

    ov_value *msg = NULL;
    ov_value *par = NULL;

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {

        msg = msg_connect_media(self, port);
        par = ov_value_api_get_parameter(msg);
        testrun(ov_value_object_set(par, OV_KEY_HOST,
                                    ov_value_string(refused[i])));
        testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
                client_request_code(loop, &alpha, msg));
        testrun(0 == ov_dict_count(self->session.by_signaling));
    }

    /* (3) a request with a key for the keepalives is answered with one,
     * and the session signs its keepalives */

    uint8_t part[OV_INTERCONNECT_KEEPALIVE_KEY_SIZE] = {1, 2, 3};
    uint8_t answer[OV_INTERCONNECT_KEEPALIVE_KEY_SIZE] = {0};

    msg = msg_connect_media(self, port);
    par = ov_value_api_get_parameter(msg);
    testrun(ov_interconnect_msg_set_keepalive_key(par, part, sizeof(part)));

    ov_value *res = client_request(loop, &alpha, msg);
    testrun(res);
    testrun(0 == ov_value_api_get_error_code(res));
    testrun(ov_interconnect_msg_get_keepalive_key(
        ov_value_api_get_response(res), answer, sizeof(answer)));
    res = ov_value_free(res);

    ov_interconnect_session *session =
        ov_interconnect_i_get_session_by_signaling_socket(self, socket_alpha);
    testrun(session);
    testrun(OV_INTERCONNECT_KEEPALIVE_KEY_SIZE ==
            session->config.keepalive.length);

    ov_interconnect_session_config expected = {0};
    set_keepalive_key(&expected, part, answer);
    testrun(0 == memcmp(expected.keepalive.key, session->config.keepalive.key,
                        sizeof(expected.keepalive.key)));

    // (4) one session for alpha: a second connection of it gets none

    Client second = {0};
    testrun(client_open(loop, self, &second));
    testrun(0 == client_request_code(
                     loop, &second,
                     msg_register_as("alpha", "secret of alpha")));
    testrun(OV_ERROR_CODE_MAX_ERROR ==
            client_request_code(loop, &second,
                                msg_connect_media(self, port_two)));
    testrun(1 == ov_dict_count(self->session.by_signaling));

    // the session in use is probed: it ends if its remote is gone
    testrun(session->keepalive.probing);

    /* (5) the loops of alpha, whatever it asks for: "three" is a loop of
     * the instance, "unknown" is none */

    const char *names[] = {"three", "two", "unknown", "one"};

    res = client_request(loop, &alpha, msg_connect_loops_named(names, 4));
    testrun(res);
    testrun(0 == ov_value_api_get_error_code(res));
    testrun(2 == ov_value_array_count(ov_value_pointer_get(
                     res, "/" OV_KEY_RESPONSE "/" OV_KEY_LOOPS)));
    testrun(0 == strcmp("two", response_loop(res, 0)));
    testrun(0 == strcmp("one", response_loop(res, 1)));
    res = ov_value_free(res);

    testrun(ov_dict_is_set(session->loops, "one"));
    testrun(ov_dict_is_set(session->loops, "two"));
    testrun(!ov_dict_is_set(session->loops, "three"));
    testrun(2 == ov_dict_count(session->loops));

    // logged once, and counted from then on
    testrun(peer->refused.logged);
    testrun(0 == peer->refused.suppressed);

    // and so is the one which does not exist: its name may be misspelled
    testrun(peer->unconnected.logged);
    res = client_request(loop, &alpha, msg_connect_loops_named(names, 1));
    testrun(res);
    testrun(0 == ov_value_array_count(ov_value_pointer_get(
                     res, "/" OV_KEY_RESPONSE "/" OV_KEY_LOOPS)));
    res = ov_value_free(res);
    testrun(1 == peer->refused.suppressed);
    testrun(2 == ov_dict_count(session->loops));

    /* (6) beta: no loop at all, two sessions, a media network. A request
     * without key for the keepalives gets a session which does not sign */

    Client beta = {0};
    testrun(client_open(loop, self, &beta));
    testrun(0 == client_request_code(
                     loop, &beta, msg_register_as("beta", "secret of beta")));

    msg = msg_connect_media(self, port_three);
    par = ov_value_api_get_parameter(msg);
    testrun(ov_value_object_set(par, OV_KEY_HOST, ov_value_string("127.0.0.2")));

    // refused while signed keepalives are required
    ov_value *copy = NULL;
    testrun(ov_value_copy((void **)&copy, msg));
    self->config.require_signed_keepalive = true;
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            client_request_code(loop, &beta, copy));
    testrun(1 == ov_dict_count(self->session.by_signaling));
    self->config.require_signed_keepalive = false;

    res = client_request(loop, &beta, msg);
    testrun(res);
    testrun(0 == ov_value_api_get_error_code(res));
    testrun(!ov_value_pointer_get(
        res, "/" OV_KEY_RESPONSE "/" OV_INTERCONNECT_MSG_KEEPALIVE_KEY));
    res = ov_value_free(res);
    testrun(2 == ov_dict_count(self->session.by_signaling));

    ov_socket_data media = {.host = "127.0.0.2", .port = port_three};
    ov_interconnect_session *session_beta =
        ov_interconnect_i_get_session_by_media_remote(self, &media);
    testrun(session_beta);
    testrun(0 == session_beta->config.keepalive.length);

    res = client_request(loop, &beta, msg_connect_loops_named(names, 4));
    testrun(res);
    testrun(0 == ov_value_api_get_error_code(res));
    testrun(0 == ov_value_array_count(ov_value_pointer_get(
                     res, "/" OV_KEY_RESPONSE "/" OV_KEY_LOOPS)));
    res = ov_value_free(res);
    testrun(0 == ov_dict_count(session_beta->loops));

    /* (7) a connection which registers as another peer loses its session:
     * it was the session of the peer which asked for it */

    testrun(0 == client_request_code(
                     loop, &alpha, msg_register_as("beta", "secret of beta")));
    testrun(!ov_interconnect_i_get_session_by_signaling_socket(self,
                                                               socket_alpha));
    testrun(1 == ov_dict_count(self->session.by_signaling));
    testrun(0 == strcmp("beta", peer->identity->name));

    // alpha has a session left now
    testrun(0 == client_request_code(loop, &second,
                                     msg_connect_media(self, port_two)));
    testrun(2 == ov_dict_count(self->session.by_signaling));

    // (8) the cc socket has a password of its own

    int cc = ov_socket_create(config.socket.cc, true, NULL);
    testrun(-1 != cc);
    ov_socket_ensure_nonblocking(cc);

    testrun(OV_ERROR_CODE_AUTH ==
            cc_request_code(loop, cc, cc_msg_register("secret of alpha")));
    testrun(OV_ERROR_CODE_AUTH ==
            cc_request_code(loop, cc, cc_msg_register(TEST_PASSWORD)));
    testrun(0 == ov_dict_count(self->registered));
    testrun(0 == cc_request_code(loop, cc, cc_msg_register("secret of cc")));
    testrun(1 == ov_dict_count(self->registered));
    testrun(0 == cc_request_code(loop, cc, cc_msg_loop("one", "two")));

    // ... which is no password of a peer
    Client other = {0};
    testrun(client_open(loop, self, &other));
    testrun(OV_ERROR_CODE_AUTH ==
            client_request_code(loop, &other,
                                msg_register_as("alpha", "secret of cc")));

    close(cc);
    client_close(&alpha);
    client_close(&second);
    client_close(&beta);
    client_close(&other);
    close(udp);
    close(udp_two);
    close(udp_three);

    run_loop(loop, 100 * 1000);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    file_alpha = test_password_file_free(file_alpha);
    file_beta = test_password_file_free(file_beta);
    file_command = test_password_file_free(file_command);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* One password for all: any name, each loop - and the cc socket */
int test_legacy_password(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config io_config = {.loop = loop};
    strncpy(io_config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(io_config);
    testrun(io);

    ov_interconnect_config config = test_config(loop, io);
    config.socket.cc = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    ov_interconnect *self = ov_interconnect_create(config);
    testrun(self);
    testrun(self->legacy);
    testrun(self->legacy->legacy);
    testrun(NULL == self->legacy->loops);
    testrun(IMPL_LOOP_LANES_MAX == self->legacy->sessions);
    testrun(0 == ov_dict_count(self->identities));

    testrun(self->legacy ==
            ov_interconnect_i_authenticate(self, "anybody", TEST_PASSWORD));
    testrun(self->legacy ==
            ov_interconnect_i_authenticate(self, "", TEST_PASSWORD));
    testrun(!ov_interconnect_i_authenticate(self, "anybody", "wrong"));
    testrun(self->legacy == ov_interconnect_i_server_identity(self));

    ov_value *loops = generate_loop_config();
    testrun(ov_interconnect_load_loops(self, loops));
    loops = ov_value_free(loops);

    uint16_t port = 0;
    uint16_t port_two = 0;
    int udp = udp_open(&port);
    int udp_two = udp_open(&port_two);
    testrun((-1 != udp) && (-1 != udp_two));

    Client one = {0};
    Client two = {0};
    testrun(client_open(loop, self, &one));
    testrun(client_open(loop, self, &two));

    testrun(0 == client_request_code(
                     loop, &one, msg_register_as("one", TEST_PASSWORD)));
    testrun(0 == client_request_code(
                     loop, &two, msg_register_as("two", TEST_PASSWORD)));

    // more than one session, each loop
    testrun(0 ==
            client_request_code(loop, &one, msg_connect_media(self, port)));
    testrun(0 == client_request_code(loop, &two,
                                     msg_connect_media(self, port_two)));
    testrun(2 == ov_dict_count(self->session.by_signaling));

    const char *names[] = {"one", "two", "three"};

    ov_value *res =
        client_request(loop, &one, msg_connect_loops_named(names, 3));
    testrun(res);
    testrun(3 == ov_value_array_count(ov_value_pointer_get(
                     res, "/" OV_KEY_RESPONSE "/" OV_KEY_LOOPS)));
    res = ov_value_free(res);

    // the media address is the one of the connection all the same
    Client three = {0};
    testrun(client_open(loop, self, &three));
    testrun(0 == client_request_code(
                     loop, &three, msg_register_as("three", TEST_PASSWORD)));

    ov_value *msg = msg_connect_media(self, port);
    testrun(ov_value_object_set(ov_value_api_get_parameter(msg), OV_KEY_HOST,
                                ov_value_string("192.0.2.1")));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            client_request_code(loop, &three, msg));
    testrun(2 == ov_dict_count(self->session.by_signaling));

    // the cc socket as before
    int cc = ov_socket_create(config.socket.cc, true, NULL);
    testrun(-1 != cc);
    ov_socket_ensure_nonblocking(cc);
    testrun(0 == cc_request_code(loop, cc, cc_msg_register(TEST_PASSWORD)));
    testrun(1 == ov_dict_count(self->registered));

    close(cc);
    client_close(&one);
    client_close(&two);
    client_close(&three);
    close(udp);
    close(udp_two);

    run_loop(loop, 100 * 1000);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_cc_events(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io_config io_config = {.loop = loop};
    strncpy(io_config.domain.path, test_resource_dir, PATH_MAX - 1);

    ov_io *io = ov_io_create(io_config);
    testrun(io);

    ov_interconnect_config config = test_config(loop, io);
    config.socket.cc = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    ov_interconnect *self = ov_interconnect_create(config);
    testrun(self);

    ov_value *loops = generate_loop_config();
    testrun(ov_interconnect_load_loops(self, loops));
    loops = ov_value_free(loops);

    int cc = ov_socket_create(config.socket.cc, true, NULL);
    testrun(-1 != cc);
    ov_socket_ensure_nonblocking(cc);

    testrun(0 == cc_request_code(loop, cc, cc_msg_register(TEST_PASSWORD)));
    testrun(1 == ov_dict_count(self->registered));

    // (1) loop: two loops of the instance, to be switched on or off

    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            cc_request_code(loop, cc,
                            json("{\"event\":\"loop\",\"parameter\":{"
                                 "\"loop1\":\"one\",\"loop2\":\"two\","
                                 "\"on\":\"yes\"}}")));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            cc_request_code(loop, cc,
                            json("{\"event\":\"loop\",\"parameter\":{"
                                 "\"loop1\":\"one\",\"loop2\":\"two\"}}")));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            cc_request_code(loop, cc, cc_msg_loop("one", "one")));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            cc_request_code(loop, cc, cc_msg_loop("unknown", "one")));

    ov_value *res =
        cc_request(loop, cc,
                   json("{\"event\":\"loop\",\"parameter\":{"
                        "\"loop1\":\"one\",\"loop2\":\"two\","
                        "\"on\":false}}"));
    testrun(res);
    testrun(ov_value_api_get_response(res));
    testrun(0 == ov_value_api_get_error_code(res));
    testrun(0 == strcmp("loop", ov_value_api_get_event(res)));
    res = ov_value_free(res);

    // (2) restart without any connection of the signaling socket

    int listener = self->socket.signaling;
    testrun(0 == cc_request_code(
                     loop, cc, ov_value_api_message_create("restart", NULL, 0)));
    testrun(listener == self->socket.signaling);
    testrun(restart_signaling(self));
    testrun(!restart_signaling(NULL));

    struct sockets sockets = {0};
    int array[1] = {0};
    sockets.array = array;
    sockets.size = 1;
    testrun(collect_socket(NULL, NULL, &sockets));
    testrun(0 == sockets.count);
    testrun(collect_socket((void *)(intptr_t)7, NULL, &sockets));
    testrun(1 == sockets.count);
    testrun(7 == array[0]);
    // no space left
    testrun(collect_socket((void *)(intptr_t)8, NULL, &sockets));
    testrun(1 == sockets.count);
    testrun(7 == array[0]);

    // (3) events for a socket which is no connection

    const int socket = 4242;
    uint16_t no_interconnect = 0;

    ov_value *reg = cc_msg_register(TEST_PASSWORD);
    ov_value *wrong = cc_msg_register("wrong");
    ov_value *restart = ov_value_api_message_create("restart", NULL, 0);
    ov_value *bridge = cc_msg_loop("one", "two");
    testrun(reg && wrong && restart && bridge);

    ov_interconnect_i_event_cc_register(NULL, "register", socket, reg);
    ov_interconnect_i_event_cc_register(&no_interconnect, "register", socket,
                                        reg);
    ov_interconnect_i_event_cc_register(self, NULL, socket, reg);
    ov_interconnect_i_event_cc_register(self, "register", socket, NULL);
    testrun(1 == ov_dict_count(self->registered));

    ov_interconnect_i_event_cc_register(self, "register", socket, reg);
    testrun(2 == ov_dict_count(self->registered));
    testrun(ov_dict_is_set(self->registered, (void *)(intptr_t)socket));

    ov_interconnect_i_event_cc_restart(NULL, "restart", socket, restart);
    ov_interconnect_i_event_cc_restart(self, NULL, socket, restart);
    ov_interconnect_i_event_cc_restart(self, "restart", socket, NULL);
    ov_interconnect_i_event_cc_loop(NULL, "loop", socket, bridge);
    ov_interconnect_i_event_cc_loop(self, NULL, socket, bridge);
    ov_interconnect_i_event_cc_loop(self, "loop", socket, NULL);
    testrun(2 == ov_dict_count(self->registered));

    // the free failures of a connection, then it is blocked

    for (size_t i = 0; i < OV_AUTH_THROTTLE_DEFAULT_FREE_FAILURES; i++) {

        testrun(
            !ov_auth_throttle_is_blocked(self->throttle, socket, NULL, NULL));
        ov_interconnect_i_event_cc_register(self, "register", socket, wrong);
        testrun(!ov_dict_is_set(self->registered, (void *)(intptr_t)socket));
    }

    testrun(ov_auth_throttle_is_blocked(self->throttle, socket, NULL, NULL));
    ov_interconnect_i_event_cc_register(self, "register", socket, reg);
    testrun(!ov_dict_is_set(self->registered, (void *)(intptr_t)socket));
    testrun(1 == ov_dict_count(self->registered));

    // (4) close: registration and block of the connection are gone

    ov_interconnect_i_event_cc_register(self, "register", socket + 1, reg);
    testrun(ov_dict_is_set(self->registered, (void *)(intptr_t)(socket + 1)));

    ov_interconnect_i_cb_cc_close(NULL, socket + 1);
    ov_interconnect_i_cb_cc_close(&no_interconnect, socket + 1);
    testrun(ov_dict_is_set(self->registered, (void *)(intptr_t)(socket + 1)));

    int cc_listener = self->socket.cc;
    testrun(0 < cc_listener);

    ov_interconnect_i_cb_cc_close(self, socket + 1);
    testrun(!ov_dict_is_set(self->registered, (void *)(intptr_t)(socket + 1)));
    testrun(cc_listener == self->socket.cc);

    ov_interconnect_i_cb_cc_close(self, socket);
    testrun(!ov_auth_throttle_is_blocked(self->throttle, socket, NULL, NULL));

    // the listener itself
    ov_interconnect_i_cb_cc_close(self, cc_listener);
    testrun(-1 == self->socket.cc);
    self->socket.cc = cc_listener;

    // the connection is still registered
    testrun(0 == cc_request_code(loop, cc, cc_msg_loop("one", "two")));

    reg = ov_value_free(reg);
    wrong = ov_value_free(wrong);
    restart = ov_value_free(restart);
    bridge = ov_value_free(bridge);

    close(cc);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_strings_and_addresses(void) {

    char out[OV_HOST_NAME_MAX] = {0};

    // an address with a port, and somewhere to write it to
    testrun(!canonicalize_ip_host(NULL, 1234, out, sizeof(out)));
    testrun(!canonicalize_ip_host("127.0.0.1", 1234, NULL, sizeof(out)));
    testrun(!canonicalize_ip_host("127.0.0.1", 1234, out, 0));
    testrun(!canonicalize_ip_host("127.0.0.1", 0, out, sizeof(out)));
    testrun(0 == out[0]);

    testrun(canonicalize_ip_host("::ffff:127.0.0.1", 65535, out, sizeof(out)));
    testrun(canonicalize_ip_host("0:0:0:0:0:0:0:1", 65535, out, sizeof(out)));
    testrun(0 == strcmp("::1", out));

    // a string of a message: set, and shorter than its buffer
    ov_value *val = ov_value_string("1234");
    testrun(val);
    testrun(0 == strcmp("1234", json_get_string(val, 5)));
    testrun(!json_get_string(val, 4));
    testrun(!json_get_string(val, 0));
    testrun(!json_get_string(NULL, 5));
    val = ov_value_free(val);

    val = ov_value_string("");
    testrun(!json_get_string(val, 5));
    val = ov_value_free(val);

    val = ov_value_number(1);
    testrun(!json_get_string(val, 5));
    val = ov_value_free(val);

    // a number of a message: an integer within its range
    uint64_t number = 7;
    val = ov_value_number(5);
    testrun(!json_get_uint(val, 0, 10, NULL));
    testrun(json_get_uint(val, 5, 5, &number));
    testrun(5 == number);
    testrun(!json_get_uint(val, 6, 10, &number));
    testrun(!json_get_uint(val, 0, 4, &number));
    testrun(!json_get_uint(NULL, 0, 10, &number));
    testrun(5 == number);
    val = ov_value_free(val);

    val = ov_value_number(INFINITY);
    testrun(!json_get_uint(val, 0, UINT64_MAX, &number));
    val = ov_value_free(val);
    val = ov_value_number(NAN);
    testrun(!json_get_uint(val, 0, UINT64_MAX, &number));
    val = ov_value_free(val);
    val = ov_value_string("5");
    testrun(!json_get_uint(val, 0, 10, &number));
    val = ov_value_free(val);
    testrun(5 == number);

    // a path of a file
    testrun(!path_is_regular_file(NULL));
    testrun(!path_is_regular_file(""));
    testrun(!path_is_regular_file("/"));
    testrun(!path_is_regular_file("/nonexistent/file"));
    testrun(path_is_regular_file(OV_TEST_CERT));

    return testrun_log_success();
}


/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

OV_TEST_RUN("ov_interconnect_signaling_test",

            domains_init,

            test_register,
            test_unrequested_responses,
            test_socket_reuse,
            test_connect_media,
            test_cc,
            test_idle_peers,
            test_security_regressions,
            test_events_without_connection,
            test_responses_without_connection,
            test_client_role,
            test_failed_paths_close,
            test_client_requires_signed_keepalive,
            test_server_role_requests,
            test_unconnected_loops, test_peer_identities,
            test_legacy_password,
            test_cc_events,
            test_strings_and_addresses,

            domains_deinit);
