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
        @file           fuzz_packet.c

        What arrives at the socket of a session: STUN, TURN, DTLS, SRTP and
        whatever else, from the peer and from someone else.

        The input is a sequence of datagrams,

            [flags] [length, 2 octets] [datagram] ...

        sent to a session which was offered and answered. A fuzzer does not
        guess a HMAC, so for a datagram which is a STUN frame

            flags & 1   the frame is completed like a peer does it: the
                        username of the stream, message integrity with the
                        password of the stream (a request) or of the peer
                        (a response), fingerprint
            flags & 2   the transaction id is the one of the last request
                        the session sent (so the frame is an answer to it)
            flags & 4   the datagram is sent from a second socket, which is
                        not the candidate of the peer

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

#include <ov_net/ov_event_loop.h>
#include <ov_sdp/ov_sdp.h>
#include <ov_ice/ov_ice.h>
#include <ov_ice/ov_stun_attributes_rfc5389.h>
#include <ov_ice/ov_stun_frame.h>

#define REMOTE_PASS "0123456789012345678901"

static const char *OFFER = "v=0\r\n"
                           "o=- 1 1 IN IP4 0.0.0.0\r\n"
                           "s=-\r\n"
                           "t=0 0\r\n"
                           "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
                           "a=rtpmap:100 opus/48000/2\r\n";

static const char *ANSWER = "v=0\r\n"
                            "o=- 1 1 IN IP4 0.0.0.0\r\n"
                            "s=-\r\n"
                            "t=0 0\r\n"
                            "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
                            "a=rtpmap:100 opus/48000/2\r\n"
                            "a=ice-ufrag:abcd\r\n"
                            "a=ice-pwd:" REMOTE_PASS "\r\n"
                            "a=ice-options:trickle\r\n"
                            "a=fingerprint:sha-256 AA:BB\r\n"
                            "a=setup:active\r\n"
                            "a=rtcp-mux\r\n"
                            "a=ssrc:1234 cname:x\r\n";

static ov_event_loop *loop = NULL;
static ov_ice *ice = NULL;

static int peer = -1;
static int other = -1;
static uint16_t peer_port = 0;

/*----------------------------------------------------------------------------*/

static int udp_socket(uint16_t *port) {

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    FUZZ_CHECK(-1 < fd);
    int flags = fcntl(fd, F_GETFL, 0);
    FUZZ_CHECK(-1 != flags);
    FUZZ_CHECK(0 == fcntl(fd, F_SETFL, flags | O_NONBLOCK));

    struct sockaddr_in sa = {.sin_family = AF_INET};
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    FUZZ_CHECK(0 == bind(fd, (struct sockaddr *)&sa, sizeof(sa)));

    socklen_t len = sizeof(sa);
    FUZZ_CHECK(0 == getsockname(fd, (struct sockaddr *)&sa, &len));

    *port = ntohs(sa.sin_port);
    return fd;
}

/*----------------------------------------------------------------------------*/

static void setup(void) {

    if (ice)
        return;

    fuzz_setup();

    loop = ov_event_loop_default(ov_event_loop_config_default());
    FUZZ_CHECK(loop);

    ov_ice_config config = {.loop = loop};
    strcpy(config.dtls.cert, OV_TEST_CERT);
    strcpy(config.dtls.key, OV_TEST_CERT_KEY);

    ice = ov_ice_create(&config);
    FUZZ_CHECK(ice);
    FUZZ_CHECK(ov_ice_add_interface(ice, "127.0.0.1"));

    uint16_t port = 0;
    peer = udp_socket(&peer_port);
    other = udp_socket(&port);
}

/*----------------------------------------------------------------------------*/

static bool attribute_of(const char *sdp, const char *key, char *out,
                         size_t size) {

    const char *start = strstr(sdp, key);
    if (!start)
        return false;

    start += strlen(key);
    size_t len = strcspn(start, "\r\n ");

    if (len >= size)
        return false;

    memcpy(out, start, len);
    out[len] = 0;
    return true;
}

/*----------------------------------------------------------------------------*/

static size_t complete(uint8_t *out, size_t size, const uint8_t *in,
                       size_t length, const char *user, const char *pass) {

    /* The frame without what a peer adds at its end, then that. */

    uint8_t *attr[50] = {0};

    if ((length < 20) || (length + 200 > size) ||
        !ov_stun_frame_is_valid(in, length) ||
        !ov_stun_frame_slice(in, length, attr, 50))
        return 0;

    memcpy(out, in, 20);
    uint8_t *ptr = out + 20;

    if (ov_stun_frame_class_is_request(in, length) &&
        !ov_stun_username_encode(ptr, size - (ptr - out), &ptr, (uint8_t *)user,
                                 strlen(user)))
        return 0;

    for (size_t i = 0; (i < 50) && attr[i]; i++) {

        uint16_t type = ov_stun_attribute_get_type(attr[i], 4);

        if ((STUN_USERNAME == type) || (STUN_MESSAGE_INTEGRITY == type) ||
            (STUN_FINGERPRINT == type))
            continue;

        size_t len = 4 + ov_stun_attribute_get_length(attr[i], 4);
        len += (4 - (len % 4)) % 4;

        if ((attr[i] + len > in + length) || (ptr + len > out + size - 100))
            return 0;

        memcpy(ptr, attr[i], len);
        ptr += len;
    }

    size_t len = ptr - out;
    uint8_t *next = NULL;

    if (!ov_stun_frame_set_length(out, size, len - 20) ||
        !ov_stun_add_message_integrity(out, size, out + len, &next,
                                       (uint8_t *)pass, strlen(pass)))
        return 0;

    len = next - out;

    if (!ov_stun_frame_set_length(out, size, len - 20) ||
        !ov_stun_add_fingerprint(out, size, out + len, NULL))
        return 0;

    return len + ov_stun_fingerprint_encoding_length();
}

/*----------------------------------------------------------------------------*/

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    setup();

    char id[40] = {0};
    char ufrag[300] = {0};
    char pass[300] = {0};
    char port[20] = {0};
    char user[700] = {0};

    /* A session, offered and answered, with the candidate of the peer */

    ov_sdp_session *sdp = ov_sdp_parse(OFFER, strlen(OFFER));
    FUZZ_CHECK(sdp);

    const char *uuid = ov_ice_create_session_offer(ice, sdp);
    FUZZ_CHECK(uuid);
    FUZZ_CHECK(strlen(uuid) < sizeof(id));
    strcpy(id, uuid);

    char *string = ov_sdp_stringify(sdp, false);
    FUZZ_CHECK(string);
    FUZZ_CHECK(attribute_of(string, "a=ice-ufrag:", ufrag, sizeof(ufrag)));
    FUZZ_CHECK(attribute_of(string, "a=ice-pwd:", pass, sizeof(pass)));
    FUZZ_CHECK(attribute_of(string, "m=audio ", port, sizeof(port)));
    free(string);
    sdp = ov_sdp_session_free(sdp);

    snprintf(user, sizeof(user), "%s:abcd", ufrag);

    struct sockaddr_in to = {.sin_family = AF_INET,
                             .sin_port = htons(atoi(port))};
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    FUZZ_CHECK(0 != to.sin_port);

    sdp = ov_sdp_parse(ANSWER, strlen(ANSWER));
    FUZZ_CHECK(sdp);
    FUZZ_CHECK(ov_ice_session_process_answer(ice, id, sdp));
    sdp = ov_sdp_session_free(sdp);

    ov_ice_candidate candidate = {.type = OV_ICE_HOST,
                                  .transport = UDP,
                                  .component_id = 1,
                                  .priority = 1000,
                                  .port = peer_port};

    strcpy(candidate.addr, "127.0.0.1");
    strcpy((char *)candidate.foundation, "1");

    FUZZ_CHECK(ov_ice_add_candidate(ice, id, 0, &candidate));

    /* The datagrams */

    uint8_t last_request[12] = {0};
    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t out[OV_UDP_PAYLOAD_OCTETS] = {0};

    size_t sent = 0;

    while ((size >= 3) && (sent < 32)) {

        uint8_t flags = data[0];
        size_t length = (data[1] << 8) | data[2];

        data += 3;
        size -= 3;

        if (length > size)
            length = size;

        if (length > sizeof(out) - 300)
            length = sizeof(out) - 300;

        // exactly its size: a read behind it is a read behind the allocation
        uint8_t *datagram = fuzz_copy(data, length);
        const uint8_t *payload = datagram;
        size_t payload_length = length;

        data += length;
        size -= length;

        if ((flags & 2) && (length >= 20))
            memcpy(datagram + 8, last_request, 12);

        if (flags & 1) {

            bool request = (length >= 20) &&
                           ov_stun_frame_is_valid(datagram, length) &&
                           ov_stun_frame_class_is_request(datagram, length);

            size_t done = complete(out, sizeof(out), datagram, length, user,
                                   request ? pass : REMOTE_PASS);

            if (done) {
                payload = out;
                payload_length = done;
            }
        }

        sendto((flags & 4) ? other : peer, payload, payload_length, 0,
               (struct sockaddr *)&to, sizeof(to));

        free(datagram);
        sent++;

        // the session reads it, and sends what it sends
        loop->run(loop, OV_RUN_ONCE);
        loop->run(loop, OV_RUN_ONCE);

        /* What the session sent: the transaction of its last request */

        ssize_t n = 0;

        while (0 < (n = recv(peer, in, sizeof(in), 0))) {

            if ((n >= 20) && ov_stun_frame_is_valid(in, n) &&
                ov_stun_frame_class_is_request(in, n))
                memcpy(last_request, in + 8, 12);
        }

        while (0 < recv(other, in, sizeof(in), 0)) {
        }
    }

    /* Media out of the session, whatever state it is in */

    uint8_t rtp[64] = {0x80, 100, 0, 1};
    ov_ice_stream_send(ice, id, 0, rtp, sizeof(rtp));

    // dropped by an input already, or now
    ov_ice_drop_session(ice, id);

    loop->run(loop, OV_RUN_ONCE);

    while (0 < recv(peer, in, sizeof(in), 0)) {
    }

    while (0 < recv(other, in, sizeof(in), 0)) {
    }

    return 0;
}
