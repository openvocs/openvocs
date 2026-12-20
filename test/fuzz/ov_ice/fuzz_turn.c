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
        @file           fuzz_turn.c

        What the TURN server of a session sends to it: the answers to
        Allocate, Refresh and CreatePermission, Data indications, and
        whatever else arrives from the address of the server.

        The ICE core is configured with a TURN server, a UDP socket of this
        fuzzer on the loopback. Each input gets a session of its own, which
        sends its Allocate request to that socket. The input is

            [mode] ([flags] [length, 2 octets] [datagram]) ...

        mode decides how far the server answers before the datagrams:

            mode & 1    the Allocate is challenged (401, realm and nonce):
                        the session sends it again, with the long term
                        credential
            mode & 2    (with 1) the allocation succeeds: the relayed
                        candidate is gathered, a remote candidate is
                        added, which makes the session ask for a
                        permission for it
            mode & 4    (with 2) a Refresh is pending, as if its timer ran

        The datagrams are sent from the socket of the server. A fuzzer does
        not guess a HMAC, so for a datagram which is a STUN frame

            flags & 1   the frame is completed like the server does it:
                        MESSAGE-INTEGRITY with the long term key of the
                        allocation (once there is one), FINGERPRINT
            flags & 2   the transaction id is the one of the request the
                        frame answers: of the last CreatePermission for a
                        CreatePermission, of the Allocate (or Refresh)
                        otherwise
            flags & 4   the datagram is sent from a second socket, which is
                        not the server
            flags & 8   (with 1) MESSAGE-INTEGRITY with a wrong key

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <arpa/inet.h>
#include <sys/socket.h>
#include <poll.h>
#include <unistd.h>

#include <ov_ice/ov_ice.h>
#include <ov_ice/ov_stun_attributes_rfc5389.h>
#include <ov_ice/ov_stun_attributes_rfc8656.h>
#include <ov_ice/ov_stun_error_code.h>
#include <ov_ice/ov_stun_frame.h>
#include <ov_ice/ov_stun_nonce.h>
#include <ov_ice/ov_stun_realm.h>
#include <ov_ice/ov_turn_attr_lifetime.h>
#include <ov_ice/ov_turn_allocate.h>
#include <ov_ice/ov_turn_attr_xor_relayed_address.h>
#include <ov_ice/ov_turn_create_permission.h>
#include <ov_net/ov_event_loop.h>
#include <ov_sdp/ov_sdp.h>

#define REMOTE_PASS "0123456789012345678901"
#define TURN_USER "fuzz"
#define TURN_PASS "fuzz-secret"
#define TURN_REALM "openvocs.test"
#define TURN_NONCE "fuzz-nonce"

/* where the relay is, as the server tells it */
#define RELAYED_PORT 40000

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

static int server = -1;
static int other = -1;
static int peer = -1;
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
    server = udp_socket(&port);

    ov_ice_server turn = {.type = OV_ICE_TURN_SERVER};
    turn.socket = (ov_socket_configuration){
        .host = "127.0.0.1", .port = port, .type = UDP};
    strcpy(turn.auth.user, TURN_USER);
    strcpy(turn.auth.pass, TURN_PASS);
    FUZZ_CHECK(ov_ice_add_server(ice, turn));

    other = udp_socket(&port);
    peer = udp_socket(&peer_port);
}

/*----------------------------------------------------------------------------*/

typedef struct {

    const char *id;

    // where the requests of the session come from
    struct sockaddr_storage base;
    socklen_t base_len;

    // the relayed candidate, valid as long as the session is
    ov_ice_candidate *relayed;

    uint8_t permission[12];

} State;

/*----------------------------------------------------------------------------*/

static void server_read(State *state) {

    /* What the session sent to its server */

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    struct sockaddr_storage from = {0};
    socklen_t len = sizeof(from);
    ssize_t n = 0;

    while (0 < (n = recvfrom(server, in, sizeof(in), 0,
                             (struct sockaddr *)&from, &len))) {

        if ((n >= 20) && ov_stun_frame_is_valid(in, n) &&
            ov_stun_frame_class_is_request(in, n)) {

            switch (ov_stun_frame_get_method(in, n)) {

            case TURN_ALLOCATE:

                // the first one of this session, nothing of the last
                if (!state->relayed) {

                    state->relayed = ov_ice_candidate_cast(
                        ov_ice_transaction_peek(ice, in + 8));

                    if (state->relayed) {
                        state->base = from;
                        state->base_len = len;
                    }
                }
                break;

            case TURN_CREATE_PERMISSION:
                memcpy(state->permission, in + 8, 12);
                break;

            default:
                break;
            }
        }

        len = sizeof(from);
    }

    while (0 < recv(other, in, sizeof(in), 0)) {
    }

    while (0 < recv(peer, in, sizeof(in), 0)) {
    }
}

/*----------------------------------------------------------------------------*/

static size_t complete(uint8_t *out, size_t size, const uint8_t *in,
                       size_t length, const uint8_t *key) {

    /* The frame without what the server adds at its end, then that */

    uint8_t *attr[50] = {0};

    if ((length < 20) || (length + 200 > size) ||
        !ov_stun_frame_is_valid(in, length) ||
        !ov_stun_frame_slice(in, length, attr, 50))
        return 0;

    memcpy(out, in, 20);
    uint8_t *ptr = out + 20;

    for (size_t i = 0; (i < 50) && attr[i]; i++) {

        uint16_t type = ov_stun_attribute_get_type(attr[i], 4);

        if ((STUN_MESSAGE_INTEGRITY == type) || (STUN_FINGERPRINT == type))
            continue;

        size_t len = 4 + ov_stun_attribute_get_length(attr[i], 4);
        len += (4 - (len % 4)) % 4;

        if ((attr[i] + len > in + length) || (ptr + len > out + size - 100))
            return 0;

        memcpy(ptr, attr[i], len);
        ptr += len;
    }

    size_t len = ptr - out;

    if (key) {

        uint8_t *next = NULL;

        if (!ov_stun_frame_set_length(out, size, len - 20) ||
            !ov_stun_add_message_integrity(out, size, out + len, &next,
                                           (uint8_t *)key, 16))
            return 0;

        len = next - out;
    }

    if (!ov_stun_frame_set_length(out, size, len - 20) ||
        !ov_stun_add_fingerprint(out, size, out + len, NULL))
        return 0;

    return len + ov_stun_fingerprint_encoding_length();
}

/*----------------------------------------------------------------------------*/

static bool session_alive(const char *id) {

    return 0 != ov_ice_get_stream_ssrc(ice, id, 0);
}

/*----------------------------------------------------------------------------*/

static bool readable(int fd, int msecs) {

    struct pollfd p = {.fd = fd, .events = POLLIN};
    return 0 < poll(&p, 1, msecs);
}

/*----------------------------------------------------------------------------*/

static void deliver(State *state, int from, const uint8_t *buffer,
                    size_t size) {

    /* The loopback does not always deliver at once: the session gets to
     * read the datagram, and what it sends is waited for if it is a new
     * request of the candidate. Otherwise an input is not what it is the
     * next time. */

    if (0 == state->base_len)
        return;

    uint8_t transaction[12] = {0};
    memcpy(transaction, state->relayed->transaction_id, 12);

    sendto(from, buffer, size, 0, (struct sockaddr *)&state->base,
           state->base_len);

    readable(state->relayed->base->socket, 100);

    // the session reads it, and sends what it sends
    loop->run(loop, OV_RUN_ONCE);
    loop->run(loop, OV_RUN_ONCE);

    if (session_alive(state->id) &&
        (0 != memcmp(transaction, state->relayed->transaction_id, 12)))
        readable(server, 100);

    server_read(state);
}

/*----------------------------------------------------------------------------*/

static size_t response(uint8_t *out, size_t size, uint16_t method,
                       const uint8_t *transaction_id, bool error) {

    memset(out, 0, size);

    if (error) {
        FUZZ_CHECK(ov_stun_frame_set_error_response(out, size));
    } else {
        FUZZ_CHECK(ov_stun_frame_set_success_response(out, size));
    }

    FUZZ_CHECK(ov_stun_frame_set_method(out, size, method));
    FUZZ_CHECK(ov_stun_frame_set_magic_cookie(out, size));
    FUZZ_CHECK(ov_stun_frame_set_transaction_id(out, size, transaction_id));
    FUZZ_CHECK(ov_stun_frame_set_length(out, size, 0));
    return 20;
}

/*----------------------------------------------------------------------------*/

static void prologue(State *state, const char *id, uint8_t mode) {

    uint8_t frame[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t out[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t *ptr = NULL;

    if (!(mode & 1) || !state->relayed)
        return;

    /* 401 with realm and nonce */

    response(frame, sizeof(frame), TURN_ALLOCATE,
             state->relayed->transaction_id, true);

    ptr = frame + 20;
    FUZZ_CHECK(ov_stun_error_code_encode(ptr, sizeof(frame) - 20, &ptr, 401,
                                         (uint8_t *)"Unauthorized", 12));
    FUZZ_CHECK(ov_stun_realm_encode(ptr, sizeof(frame) - (ptr - frame), &ptr,
                                    (uint8_t *)TURN_REALM,
                                    strlen(TURN_REALM)));
    FUZZ_CHECK(ov_stun_nonce_encode(ptr, sizeof(frame) - (ptr - frame), &ptr,
                                    (uint8_t *)TURN_NONCE,
                                    strlen(TURN_NONCE)));
    FUZZ_CHECK(ov_stun_frame_set_length(frame, sizeof(frame),
                                        (ptr - frame) - 20));

    size_t len = complete(out, sizeof(out), frame, ptr - frame, NULL);
    FUZZ_CHECK(len);
    deliver(state, server, out, len);

    if (!(mode & 2) || !session_alive(id) || !state->relayed->turn.key_valid)
        return;

    /* The allocation */

    response(frame, sizeof(frame), TURN_ALLOCATE,
             state->relayed->transaction_id, false);

    struct sockaddr_in relayed = {.sin_family = AF_INET,
                                  .sin_port = htons(RELAYED_PORT)};
    relayed.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    struct sockaddr_storage address = {0};
    memcpy(&address, &relayed, sizeof(relayed));

    ptr = frame + 20;
    FUZZ_CHECK(ov_turn_attr_xor_relayed_address_encode(
        ptr, sizeof(frame) - 20, frame, &ptr, &address));
    FUZZ_CHECK(ov_stun_xor_mapped_address_encode(
        ptr, sizeof(frame) - (ptr - frame), frame, &ptr, &state->base));
    FUZZ_CHECK(ov_turn_attr_lifetime_encode(ptr, sizeof(frame) - (ptr - frame),
                                            &ptr, 600));
    FUZZ_CHECK(ov_stun_frame_set_length(frame, sizeof(frame),
                                        (ptr - frame) - 20));

    len = complete(out, sizeof(out), frame, ptr - frame,
                   state->relayed->turn.key);
    FUZZ_CHECK(len);
    deliver(state, server, out, len);

    if (!session_alive(id) ||
        (OV_ICE_GATHERING_SUCCESS != state->relayed->gathering))
        return;

    /* A peer: the pair of it and the relayed candidate asks for a
     * permission */

    ov_ice_candidate candidate = {.type = OV_ICE_HOST,
                                  .transport = UDP,
                                  .component_id = 1,
                                  .priority = 1000,
                                  .port = peer_port};

    strcpy(candidate.addr, "127.0.0.1");
    strcpy((char *)candidate.foundation, "1");

    ov_ice_add_candidate(ice, id, 0, &candidate);

    // the CreatePermission request
    readable(server, 100);
    server_read(state);

    if (!(mode & 4) || !session_alive(id))
        return;

    /* What the timer of the refresh does, without waiting for it: one
     * request of the candidate pending */

    ov_ice_transaction_unset(ice, state->relayed->transaction_id);
    FUZZ_CHECK(ov_ice_transaction_create(ice, state->relayed->transaction_id,
                                         13, state->relayed));
}

/*----------------------------------------------------------------------------*/

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    setup();

    if (size < 1)
        return 0;

    uint8_t mode = data[0];
    data++;
    size--;

    char id[40] = {0};
    State state = {0};

    /* A session, offered and answered: it allocates at the server */

    ov_sdp_session *sdp = ov_sdp_parse(OFFER, strlen(OFFER));
    FUZZ_CHECK(sdp);

    const char *uuid = ov_ice_create_session_offer(ice, sdp);
    FUZZ_CHECK(uuid);
    FUZZ_CHECK(strlen(uuid) < sizeof(id));
    strcpy(id, uuid);
    sdp = ov_sdp_session_free(sdp);

    sdp = ov_sdp_parse(ANSWER, strlen(ANSWER));
    FUZZ_CHECK(sdp);
    FUZZ_CHECK(ov_ice_session_process_answer(ice, id, sdp));
    sdp = ov_sdp_session_free(sdp);

    state.id = id;

    // the Allocate request (behind what the last session sent, maybe)
    for (size_t i = 0; (i < 10) && !state.relayed; i++) {
        readable(server, 100);
        server_read(&state);
    }

    FUZZ_CHECK(state.relayed);

    prologue(&state, id, mode);

    /* The datagrams */

    uint8_t out[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t sent = 0;

    while ((size >= 3) && (sent < 32) && session_alive(id)) {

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

        if ((flags & 2) && (length >= 20)) {

            if (TURN_CREATE_PERMISSION ==
                ov_stun_frame_get_method(datagram, length)) {
                memcpy(datagram + 8, state.permission, 12);
            } else {
                memcpy(datagram + 8, state.relayed->transaction_id, 12);
            }
        }

        if (flags & 1) {

            static const uint8_t wrong[16] = {1};

            const uint8_t *key = NULL;

            if (flags & 8) {
                key = wrong;
            } else if (state.relayed->turn.key_valid) {
                key = state.relayed->turn.key;
            }

            size_t done = complete(out, sizeof(out), datagram, length, key);

            if (done) {
                payload = out;
                payload_length = done;
            }
        }

        deliver(&state, (flags & 4) ? other : server, payload,
                payload_length);

        free(datagram);
        sent++;
    }

    /* Media out of the session, whatever state it is in */

    uint8_t rtp[64] = {0x80, 100, 0, 1};
    ov_ice_stream_send(ice, id, 0, rtp, sizeof(rtp));

    // dropped by an input already, or now (with a Refresh of lifetime 0)
    ov_ice_drop_session(ice, id);

    loop->run(loop, OV_RUN_ONCE);

    state.relayed = NULL;
    server_read(&state);

    return 0;
}
