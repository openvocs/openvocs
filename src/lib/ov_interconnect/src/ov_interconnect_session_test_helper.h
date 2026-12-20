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
        @file           ov_interconnect_session_test_helper.h
        @author         Töpfer, Markus

        @date           2026-01-15

        Shared mock base and peer helpers for ov_interconnect_session tests.

        ------------------------------------------------------------------------
*/
#ifndef ov_interconnect_session_test_helper_h
#define ov_interconnect_session_test_helper_h

#include "ov_interconnect_session_internal.h"
#include <ov_test/testrun.h>

#include <ov_net/ov_event_loop.h>

#ifndef OV_TEST_CERT_ONE
#error "Must provide -D OV_TEST_CERT_ONE=value while compiling this file."
#endif

#ifndef OV_TEST_CERT_ONE_KEY
#error "Must provide -D OV_TEST_CERT_ONE_KEY=value while compiling this file."
#endif

#ifndef OV_TEST_CERT_TWO
#error "Must provide -D OV_TEST_CERT_TWO=value while compiling this file."
#endif

#ifndef OV_TEST_CERT_TWO_KEY
#error "Must provide -D OV_TEST_CERT_TWO_KEY=value while compiling this file."
#endif

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST BASE
 *
 *      An ov_interconnect opens the sockets of all of its interfaces and
 *      starts mixer processes. The sessions are tested with a base and
 *      loops of the test instead, @see base in ov_interconnect_session.c:
 *      a UDP socket at 127.0.0.1, whose datagrams are handed to one
 *      session, the way ov_interconnect does it.
 *
 *      ------------------------------------------------------------------------
 */

#define TEST_LOOPS 2
#define TEST_INTERVAL_USECS (10 * 1000)
#define TEST_STUN_KEPT 8
#define TEST_STUN_FRAME_MAX 128

struct test_loop {

    char name[32];
    uint32_t ssrc;

    bool mixer;

    size_t sent;
    uint8_t frame[OV_UDP_PAYLOAD_OCTETS];
    size_t length;
};

/*----------------------------------------------------------------------------*/

struct test_base {

    int socket;
    bool encrypted;

    struct test_loop loops[TEST_LOOPS];

    // the session the datagrams of socket are for
    ov_interconnect_session *session;

    // drop DTLS received instead of handing it to the session
    bool deaf;

    // lose this one of the DTLS datagrams received, 0 == none
    size_t lose;

    struct {

        size_t ready;
        size_t reset;
        size_t stun;
        size_t dtls;
        size_t dtls_max;
        size_t rtp;

    } count;

    // last RTP as received from the socket, i.e. protected
    uint8_t rtp[OV_UDP_PAYLOAD_OCTETS];
    size_t rtp_length;

    /* The first TEST_STUN_KEPT STUN binding requests received, to be
     * answered by the test (test_stun_answer) */
    struct {

        uint8_t frame[TEST_STUN_FRAME_MAX];
        size_t length;
        ov_socket_data remote;

    } stun[TEST_STUN_KEPT];
};

/*----------------------------------------------------------------------------*/

static inline struct test_base *as_test_base(const ov_interconnect *self) {

    return (struct test_base *)self;
}

/*----------------------------------------------------------------------------*/

static inline int test_media_socket(const ov_interconnect *self) {

    return as_test_base(self)->socket;
}

/*----------------------------------------------------------------------------*/

static inline bool test_is_encrypted(const ov_interconnect *self) {

    return as_test_base(self)->encrypted;
}

/*----------------------------------------------------------------------------*/

static inline const ov_interconnect_loop *test_get_loop(const ov_interconnect *self,
                                                 const char *name) {

    struct test_base *test = as_test_base(self);

    for (size_t i = 0; i < TEST_LOOPS; i++) {

        if (0 == strcmp(name, test->loops[i].name))
            return (const ov_interconnect_loop *)&test->loops[i];
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

static inline bool test_srtp_ready(ov_interconnect *self,
                            ov_interconnect_session *session) {

    UNUSED(session);
    as_test_base(self)->count.ready++;
    return true;
}

/*----------------------------------------------------------------------------*/

static inline bool test_reset_session(ov_interconnect *self, const char *id,
                               int socket) {

    UNUSED(id);
    UNUSED(socket);

    // counted only, the test frees its sessions
    as_test_base(self)->count.reset++;
    return true;
}

/*----------------------------------------------------------------------------*/

static inline ov_interconnect_loop *
test_get_lane(ov_interconnect *self, const ov_interconnect_session *session,
              const char *name, bool create) {

    UNUSED(session);
    UNUSED(create);

    // one session for each base
    return (ov_interconnect_loop *)ov_interconnect_session_i_base.get_loop(
        self, name);
}

/*----------------------------------------------------------------------------*/

static inline void test_release_lanes(ov_interconnect *self,
                                      const ov_interconnect_session *session) {

    UNUSED(self);
    UNUSED(session);
}

/*----------------------------------------------------------------------------*/

static inline uint32_t test_loop_ssrc(const ov_interconnect_loop *loop) {

    return ((const struct test_loop *)loop)->ssrc;
}

/*----------------------------------------------------------------------------*/

static inline const char *test_loop_name(const ov_interconnect_loop *loop) {

    return ((const struct test_loop *)loop)->name;
}

/*----------------------------------------------------------------------------*/

static inline bool test_loop_has_mixer(const ov_interconnect_loop *loop) {

    return ((const struct test_loop *)loop)->mixer;
}

/*----------------------------------------------------------------------------*/

static inline bool test_loop_assign_mixer(ov_interconnect_loop *loop) {

    ((struct test_loop *)loop)->mixer = true;
    return true;
}

/*----------------------------------------------------------------------------*/

static inline bool test_loop_send(ov_interconnect_loop *loop, const uint8_t *buffer,
                           size_t size) {

    struct test_loop *test = (struct test_loop *)loop;

    if (size > sizeof(test->frame))
        return false;

    memcpy(test->frame, buffer, size);
    test->length = size;
    test->sent++;
    return true;
}

/*----------------------------------------------------------------------------*/

static inline void test_base_set(void) {

    ov_interconnect_session_i_base.media_socket = test_media_socket;
    ov_interconnect_session_i_base.is_encrypted = test_is_encrypted;
    ov_interconnect_session_i_base.get_loop = test_get_loop;
    ov_interconnect_session_i_base.get_lane = test_get_lane;
    ov_interconnect_session_i_base.release_lanes = test_release_lanes;
    ov_interconnect_session_i_base.srtp_ready = test_srtp_ready;
    ov_interconnect_session_i_base.reset_session = test_reset_session;
    ov_interconnect_session_i_base.loop_ssrc = test_loop_ssrc;
    ov_interconnect_session_i_base.loop_name = test_loop_name;
    ov_interconnect_session_i_base.loop_has_mixer = test_loop_has_mixer;
    ov_interconnect_session_i_base.loop_assign_mixer = test_loop_assign_mixer;
    ov_interconnect_session_i_base.loop_send = test_loop_send;
}

/*----------------------------------------------------------------------------*/

/* The dispatch of ov_interconnect for its media socket (RFC 7983). */
static inline bool test_io_media(int socket, uint8_t events, void *userdata) {

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};
    ov_socket_data remote = {0};
    socklen_t len = sizeof(remote.sa);

    struct test_base *test = (struct test_base *)userdata;
    UNUSED(events);

    ssize_t bytes = recvfrom(socket, (char *)buffer, OV_UDP_PAYLOAD_OCTETS, 0,
                             (struct sockaddr *)&remote.sa, &len);

    if (bytes < 1)
        return false;

    if (!ov_socket_parse_sockaddr_storage(&remote.sa, remote.host,
                                          OV_HOST_NAME_MAX, &remote.port))
        return false;

    if (buffer[0] <= 3) {

        /* An answer is checked by the session the way ov_interconnect does
         * it (io_stun), a request is kept for test_stun_answer */
        if (ov_stun_frame_class_is_success_response(buffer, (size_t)bytes)) {

            uint8_t *tx_id =
                ov_stun_frame_get_transaction_id(buffer, (size_t)bytes);

            if (test->session && tx_id)
                ov_interconnect_session_check_keepalive_response(test->session,
                                                                 tx_id, 12);
            return true;
        }

        if ((test->count.stun < TEST_STUN_KEPT) &&
            ((size_t)bytes <= TEST_STUN_FRAME_MAX)) {

            memcpy(test->stun[test->count.stun].frame, buffer, (size_t)bytes);
            test->stun[test->count.stun].length = (size_t)bytes;
            test->stun[test->count.stun].remote = remote;
        }

        test->count.stun++;

    } else if ((buffer[0] >= 20) && (buffer[0] <= 63)) {

        test->count.dtls++;

        if ((size_t)bytes > test->count.dtls_max)
            test->count.dtls_max = bytes;

        if (test->session && !test->deaf && (test->lose != test->count.dtls))
            ov_interconnect_session_media_io_ssl_external(test->session, buffer,
                                                          bytes, &remote);

    } else if ((buffer[0] >= 128) && (buffer[0] <= 191)) {

        test->count.rtp++;

        memcpy(test->rtp, buffer, bytes);
        test->rtp_length = bytes;

        if (test->session)
            ov_interconnect_session_media_io_external(test->session, buffer,
                                                      bytes, &remote);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Send the answer to the binding request number i received by test to
 * where it came from. */
static inline bool test_stun_answer(struct test_base *test, size_t i) {

    if (!test || (i >= TEST_STUN_KEPT) || (i >= test->count.stun))
        return false;

    uint8_t frame[TEST_STUN_FRAME_MAX] = {0};
    size_t length = test->stun[i].length;
    memcpy(frame, test->stun[i].frame, length);

    if (!ov_stun_frame_set_success_response(frame, length))
        return false;

    const ov_socket_data *remote = &test->stun[i].remote;
    socklen_t len = sizeof(struct sockaddr_in);
    if (AF_INET6 == remote->sa.ss_family)
        len = sizeof(struct sockaddr_in6);

    return (ssize_t)length == sendto(test->socket, frame, length, 0,
                                     (const struct sockaddr *)&remote->sa,
                                     len);
}

/*----------------------------------------------------------------------------*/

struct test_peer {

    struct test_base base;
    ov_event_loop *loop;
    ov_dtls *dtls;
    ov_socket_data local;
};

/*----------------------------------------------------------------------------*/

static inline bool test_peer_init(struct test_peer *peer, ov_event_loop *loop,
                           const char *cert, const char *key, const char *ca,
                           uint32_t ssrc) {

    memset(peer, 0, sizeof(*peer));

    peer->loop = loop;
    peer->base.encrypted = true;

    for (size_t i = 0; i < TEST_LOOPS; i++) {
        snprintf(peer->base.loops[i].name, sizeof(peer->base.loops[i].name),
                 "loop%zu", i);
        peer->base.loops[i].ssrc = ssrc + i;
    }

    peer->base.socket = ov_socket_create(
        (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"}, false,
        NULL);

    if (-1 == peer->base.socket)
        return false;

    if (!ov_socket_ensure_nonblocking(peer->base.socket))
        return false;

    if (!ov_socket_get_data(peer->base.socket, &peer->local, NULL))
        return false;

    if (!ov_event_loop_set(loop, peer->base.socket,
                           OV_EVENT_IO_IN | OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE,
                           &peer->base, test_io_media))
        return false;

    ov_dtls_config config = {.loop = loop};

    strncpy(config.cert, cert, PATH_MAX - 1);
    strncpy(config.key, key, PATH_MAX - 1);
    strncpy(config.ca.file, ca, PATH_MAX - 1);
    strncpy(config.srtp.profile, OV_DTLS_SRTP_PROFILES,
            OV_DTLS_PROFILE_MAX - 1);

    peer->dtls = ov_dtls_create(config);

    return (NULL != peer->dtls);
}

/*----------------------------------------------------------------------------*/

static inline void test_peer_clear(struct test_peer *peer) {

    peer->base.session = ov_interconnect_session_free(peer->base.session);
    peer->dtls = ov_dtls_free(peer->dtls);

    if (-1 != peer->base.socket) {
        ov_event_loop_unset(peer->loop, peer->base.socket, NULL);
        close(peer->base.socket);
        peer->base.socket = -1;
    }
}

/*----------------------------------------------------------------------------*/

/* Create the session of peer to remote. */
static inline ov_interconnect_session *test_peer_session(struct test_peer *peer,
                                                  struct test_peer *remote) {

    ov_interconnect_session_config config = {

        .base = (ov_interconnect *)&peer->base,
        .loop = peer->loop,
        .dtls = peer->dtls,
        .signaling = -1,
        .reconnect_interval_usecs = TEST_INTERVAL_USECS,
        .keepalive_trigger_usec = 3600 * 1000 * 1000ull,
    };

    config.remote.media = remote->local;

    peer->base.session = ov_interconnect_session_free(peer->base.session);
    peer->base.session = ov_interconnect_session_create(config);
    return peer->base.session;
}

/*----------------------------------------------------------------------------*/

static inline bool handshaked(const ov_interconnect_session *self) {

    return self && self->dtls.handshaked && self->srtp.ready;
}

/*----------------------------------------------------------------------------*/

/* Run the loop until both sessions are done with their handshake, 10
 * seconds at most: a flight which was lost is sent again by OpenSSL after
 * 1 second, then after 2 more, ... (4 seconds were measured with OpenSSL
 * 3.5 after a remote which did not answer). */
static inline bool run_handshake(ov_event_loop *loop, struct test_peer *one,
                          struct test_peer *two) {

    for (size_t i = 0; i < 1000; i++) {

        if (handshaked(one->base.session) && handshaked(two->base.session))
            return true;

        ov_event_loop_run(loop, TEST_INTERVAL_USECS);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static inline void run(ov_event_loop *loop, size_t intervals) {

    for (size_t i = 0; i < intervals; i++)
        ov_event_loop_run(loop, TEST_INTERVAL_USECS);
}

/*----------------------------------------------------------------------------*/

static inline ov_event_loop *test_loop_create(void) {

    return ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
}

/*----------------------------------------------------------------------------*/

// RTP version 2, payload type 96, sequence number as given, 160 bytes
static inline size_t test_rtp(uint8_t *buffer, uint16_t sequence, uint32_t ssrc) {

    memset(buffer, 0, RTP_HEADER_MIN);

    buffer[0] = 0x80;
    buffer[1] = 96;
    buffer[2] = sequence >> 8;
    buffer[3] = sequence & 0xff;
    buffer[7] = 1;

    uint32_t u32 = htonl(ssrc);
    memcpy(buffer + 8, &u32, 4);

    for (size_t i = RTP_HEADER_MIN; i < RTP_HEADER_MIN + 160; i++)
        buffer[i] = (uint8_t)(i + sequence);

    return RTP_HEADER_MIN + 160;
}

#endif /* ov_interconnect_session_test_helper_h */
