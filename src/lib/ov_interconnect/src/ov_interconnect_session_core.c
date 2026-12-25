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
        @file           ov_interconnect_session_core.c
        @author         Töpfer, Markus

        @date           2026-01-15

        Session lifecycle, keepalive, state reset and media forwarding.

        ------------------------------------------------------------------------
*/
#include "ov_interconnect_internal.h"
#include "ov_interconnect_session_internal.h"
#include <errno.h>
#include <ov_base/ov_time.h>

ov_interconnect_session_base_ops ov_interconnect_session_i_base = {
    .media_socket = ov_interconnect_get_media_socket,
    .is_encrypted = ov_interconnect_is_encrypted,
    .get_loop = ov_interconnect_get_loop,
    .get_lane = ov_interconnect_i_get_lane,
    .release_lanes = ov_interconnect_i_release_lanes,
    .srtp_ready = ov_interconnect_srtp_ready,
    .reset_session = ov_interconnect_reset_session,
    .loop_ssrc = ov_interconnect_loop_get_ssrc,
    .loop_name = ov_interconnect_loop_get_name,
    .loop_has_mixer = ov_interconnect_loop_has_mixer,
    .loop_assign_mixer = ov_interconnect_loop_assign_mixer,
    .loop_send = ov_interconnect_loop_send,
};

/*----------------------------------------------------------------------------*/

static bool reset_session(ov_interconnect_session *self) {

    if (!self)
        return false;

    return ov_interconnect_session_i_base.reset_session(
        self->config.base, self->id,
        ov_interconnect_session_get_signaling_socket(self));
}

/*----------------------------------------------------------------------------*/

static bool send_stun_binding_request(ov_interconnect_session *session) {

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS];
    memset(buffer, 0, sizeof(buffer));

    uint8_t *ptr = buffer;
    uint8_t *nxt = NULL;

    uint8_t transaction_id[14] = {0};

    if (!session)
        goto error;

    /* Each request counts, sent or not: a session whose keepalives cannot
     * be sent is as dead as one whose keepalives are not answered, and was
     * never reset. */
    session->keepalive.open += 1;

    int socket = ov_interconnect_session_i_base.media_socket(session->config.base);
    ov_socket_data local = {0};

    if (!ov_socket_get_data(socket, &local, NULL))
        goto error;

    if (!ov_stun_frame_generate_transaction_id(transaction_id))
        goto error;

    // the oldest one is replaced
    memcpy(session->keepalive.transaction_id[session->keepalive.tx_next],
           transaction_id, sizeof(session->keepalive.transaction_id[0]));
    session->keepalive.tx_next =
        (session->keepalive.tx_next + 1) % KEEPALIVE_OPEN_MAX;
    if (session->keepalive.tx_ids < KEEPALIVE_OPEN_MAX)
        session->keepalive.tx_ids++;

    if (!ov_stun_generate_binding_request_plain(
            ptr, OV_UDP_PAYLOAD_OCTETS, &nxt, transaction_id,
            (uint8_t *)"ov_interconnect", strlen("ov_interconnect"), false)) {

        goto error;
    }

    if (!ov_interconnect_session_keepalive_sign(session, buffer,
                                                sizeof(buffer), nxt, &nxt))
        goto error;

    struct sockaddr_storage dest = {0};
    int dest_family = local.sa.ss_family;
    if (!ov_socket_destination_address_type(session->config.remote.media.host,
                                            &dest_family))
        dest_family = local.sa.ss_family;

    if (!ov_socket_fill_sockaddr_storage(&dest, (sa_family_t)dest_family,
                                         session->config.remote.media.host,
                                         session->config.remote.media.port))
        goto error;

    socklen_t len = sizeof(struct sockaddr_in);
    if (dest.ss_family == AF_INET6)
        len = sizeof(struct sockaddr_in6);

    ssize_t out =
        sendto(socket, ptr, (size_t)(nxt - ptr), 0, (struct sockaddr *)&dest, len);

    if (out < 0)
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* The time to the next keepalive */
static uint64_t keepalive_interval(const ov_interconnect_session *self) {

    if (self->keepalive.probing &&
        (KEEPALIVE_PROBE_USEC < self->config.keepalive_trigger_usec)) {
        return KEEPALIVE_PROBE_USEC;
    }

    return self->config.keepalive_trigger_usec;
}

/*----------------------------------------------------------------------------*/

/* The number of keepalives without answer which ends the session */
static uint64_t keepalive_open_max(const ov_interconnect_session *self) {

    return self->keepalive.probing ? KEEPALIVE_OPEN_MAX : KEEPALIVE_OPEN_NORMAL;
}

/*----------------------------------------------------------------------------*/

static bool send_keepalive(uint32_t timer, void *data) {

    UNUSED(timer);
    ov_interconnect_session *self = (ov_interconnect_session *)(data);
    if (!self)
        goto error;

    self->timer.keepalive = OV_TIMER_INVALID;

    // the reset frees self, nothing of self is used afterwards
    if (self->keepalive.open >= keepalive_open_max(self)) {
        reset_session(self);
        return true;
    }

    ov_log_debug("sending STUN keepalive for %s", self->id);

    send_stun_binding_request(self);
    ov_interconnect_session_i_handshake_check(self);

    self->timer.keepalive = ov_event_loop_timer_set(
        self->config.loop, keepalive_interval(self), self, send_keepalive);

    if (OV_TIMER_INVALID == self->timer.keepalive) {
        ov_log_error("Failed to rearm STUN keepalive timer for %s", self->id);
        reset_session(self);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_session_i_probe(ov_interconnect_session *self) {

    if (!self)
        return false;

    if (self->keepalive.probing)
        return true;

    /* A peer which answered a probe a moment ago is alive: whoever claims
     * its address again and again does not make it answer each time. */
    uint64_t now = ov_time_get_current_time_usecs();
    uint64_t answered = self->keepalive.probe_answered_usec;

    if ((0 != answered) && (now >= answered) &&
        (now - answered < KEEPALIVE_PROBE_HOLDOFF_USEC)) {
        return true;
    }

    self->keepalive.probing = true;

    /* The timer of the probe first: without it, the old one stays */
    uint32_t timer = ov_event_loop_timer_set(
        self->config.loop, keepalive_interval(self), self, send_keepalive);

    if (OV_TIMER_INVALID == timer) {
        ov_log_error("Failed to arm STUN probe timer for %s", self->id);
        self->keepalive.probing = false;
        return false;
    }

    if (OV_TIMER_INVALID != self->timer.keepalive) {
        ov_event_loop_timer_unset(self->config.loop, self->timer.keepalive,
                                  NULL);
    }

    self->timer.keepalive = timer;

    ov_log_debug("probing session %s", self->id);

    /* Counts as a keepalive which is not answered yet, even if it cannot
     * be sent (send_stun_binding_request). Not reset from here: the
     * caller may still use the session. */
    send_stun_binding_request(self);

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_session_i_claim_log_due(ov_interconnect_session *self,
                                             uint64_t now_usec,
                                             uint64_t *suppressed) {

    if (!self || !suppressed)
        return false;

    if (self->claims.logged &&
        ((now_usec < self->claims.last_usec) ||
         (now_usec - self->claims.last_usec < CLAIM_LOG_INTERVAL_USEC))) {

        self->claims.suppressed++;
        return false;
    }

    *suppressed = self->claims.suppressed;
    self->claims.suppressed = 0;
    self->claims.last_usec = now_usec;
    self->claims.logged = true;
    return true;
}

/*----------------------------------------------------------------------------*/

/* A keepalive is answered: none is open any more */
static void keepalive_answered(ov_interconnect_session *self) {

    if (self->keepalive.probing)
        self->keepalive.probe_answered_usec = ov_time_get_current_time_usecs();

    self->keepalive.open = 0;
    self->keepalive.tx_ids = 0;
    self->keepalive.tx_next = 0;
    self->keepalive.probing = false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #SRTP / #DTLS STATE
 *
 *      ------------------------------------------------------------------------
 */

/* Drop the SRTP session and all key material of it. */
void ov_interconnect_session_i_srtp_reset(ov_interconnect_session *self) {

    if (!self)
        return;

    if (self->srtp.in.session)
        srtp_dealloc(self->srtp.in.session);

    if (self->srtp.out.session)
        srtp_dealloc(self->srtp.out.session);

    ov_data_pointer_free(self->srtp.profile);

    /* No stream of the keys dropped is left: the frames of the SSRCs
     * replaced fail the check of the next keys. */
    if (self->retired)
        ov_dict_clear(self->retired);

    // keys, salts and the policies pointing to them
    OPENSSL_cleanse(&self->srtp, sizeof(self->srtp));

    self->srtp.key_len = OV_DTLS_KEY_MAX;
    self->srtp.salt_len = OV_DTLS_SALT_MAX;
}

/*----------------------------------------------------------------------------*/

/* Back to the state before any handshake: no SSL, no keys, no timer. The
 * role (dtls.type), the context of the active side and the fingerprint of
 * the remote are kept, a new handshake MAY start.
 *
 * Whatever was written to the read BIO is gone with the SSL: a SSL which
 * failed does not read any more, the datagrams of the peer (or of whoever
 * uses its address) were collected without limit. */
void ov_interconnect_session_i_dtls_reset(ov_interconnect_session *self) {

    if (!self)
        return;

    if (OV_TIMER_INVALID != self->timer.handshake) {
        ov_event_loop_timer_unset(self->config.loop, self->timer.handshake,
                                  NULL);
        self->timer.handshake = OV_TIMER_INVALID;
    }

    if (self->dtls.ssl)
        SSL_free(self->dtls.ssl);

    self->dtls.ssl = NULL;
    self->dtls.read = NULL;
    self->dtls.write = NULL;
    self->dtls.dtls = NULL;
    self->dtls.handshaked = false;
    self->dtls.passive_dtls13_unverified = false;
    self->dtls.passive_messages = 0;
    self->dtls.deadline_usec = 0;

    ov_interconnect_session_i_dtls_drop_former(self);
    ov_interconnect_session_i_srtp_reset(self);
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_session_i_dtls_drop_former(ov_interconnect_session *self) {

    if (!self)
        return;

    if (self->former.ssl)
        SSL_free(self->former.ssl);

    self->former = (struct ov_interconnect_association){0};
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_session_i_dtls_abandon(ov_interconnect_session *self) {

    if (!self)
        return;

    if (!self->former.ssl) {
        ov_interconnect_session_i_dtls_reset(self);
        return;
    }

    if (OV_TIMER_INVALID != self->timer.handshake)
        ov_event_loop_timer_unset(self->config.loop, self->timer.handshake,
                                  NULL);

    self->timer.handshake = OV_TIMER_INVALID;

    if (self->dtls.ssl)
        SSL_free(self->dtls.ssl);

    self->dtls = self->former;
    self->former = (struct ov_interconnect_association){0};
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_interconnect_session *
ov_interconnect_session_create(ov_interconnect_session_config config) {

    ov_interconnect_session *self = NULL;

    if (!config.loop)
        goto error;
    if (!config.base)
        goto error;

    if (0 == config.reconnect_interval_usecs)
        config.reconnect_interval_usecs = 100000;
    else if (config.reconnect_interval_usecs >
             (UINT64_MAX / HANDSHAKE_RETRY_INTERVALS))
        config.reconnect_interval_usecs =
            UINT64_MAX / HANDSHAKE_RETRY_INTERVALS;

    if (0 == config.keepalive_trigger_usec)
        config.keepalive_trigger_usec = KEEPALIVE_DEFAULT_USEC;

    self = calloc(1, sizeof(ov_interconnect_session));
    if (!self)
        goto error;

    self->config = config;

    if (self->config.keepalive.length > sizeof(self->config.keepalive.key))
        goto error;

    // strncpy of the caller MAY have left the strings unterminated
    self->config.remote.interface[OV_INTERCONNECT_INTERFACE_NAME_MAX - 1] = 0;
    self->config.remote.media.host[OV_HOST_NAME_MAX - 1] = 0;
    self->config.remote.signaling.host[OV_HOST_NAME_MAX - 1] = 0;

    self->srtp.key_len = OV_DTLS_KEY_MAX;
    self->srtp.salt_len = OV_DTLS_SALT_MAX;

    ov_id_fill_with_uuid(self->id);

    ov_dict_config d_config = ov_dict_intptr_key_config(255);
    d_config.value.data_function.free = ov_data_pointer_free;

    self->ssrcs = ov_dict_create(d_config);
    if (!self->ssrcs)
        goto error;

    d_config = ov_dict_string_key_config(255);
    d_config.value.data_function.free = NULL;

    self->loops = ov_dict_create(d_config);
    if (!self->loops)
        goto error;

    self->retired = ov_dict_create(ov_dict_intptr_key_config(255));
    if (!self->retired)
        goto error;

    ov_log_debug("created session %s", self->id);

    self->timer.keepalive = ov_event_loop_timer_set(
        self->config.loop, self->config.keepalive_trigger_usec, self,
        send_keepalive);

    if (OV_TIMER_INVALID == self->timer.keepalive) {
        ov_log_error("Failed to arm STUN keepalive timer for %s", self->id);
        goto error;
    }

    return self;
error:
    ov_interconnect_session_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

void *ov_interconnect_session_free(void *data) {

    if (!data)
        return NULL;

    ov_interconnect_session *self = (ov_interconnect_session *)data;

    ov_log_debug("dropping session %s", self->id);

    // handshake timer, SSL, SRTP session and keys
    ov_interconnect_session_i_dtls_reset(self);

    if (OV_TIMER_INVALID != self->timer.keepalive) {
        ov_event_loop_timer_unset(self->config.loop, self->timer.keepalive,
                                  NULL);
        self->timer.keepalive = OV_TIMER_INVALID;
    }

    ov_interconnect_session_i_base.release_lanes(self->config.base, self);

    self->ssrcs = ov_dict_free(self->ssrcs);
    self->loops = ov_dict_free(self->loops);
    self->retired = ov_dict_free(self->retired);

    if (self->dtls.ctx) {
        SSL_CTX_free(self->dtls.ctx);
        self->dtls.ctx = NULL;
    }

    OPENSSL_cleanse(&self->config.keepalive, sizeof(self->config.keepalive));

    self = ov_data_pointer_free(self);
    return self;
}


int ov_interconnect_session_send(ov_interconnect_session *self,
                                 const uint8_t *buffer, size_t size) {

    if (!self || !buffer || !size || (size > INT_MAX))
        goto error;

    int socket = ov_interconnect_session_i_base.media_socket(self->config.base);
    if (-1 == socket)
        goto error;

    if (!self->media_dest.valid ||
        (self->media_dest.port != self->config.remote.media.port) ||
        (0 != strcmp(self->media_dest.host, self->config.remote.media.host))) {

        self->media_dest.valid = false;
        int type = AF_INET;
        if (!ov_socket_destination_address_type(self->config.remote.media.host,
                                                &type))
            goto error;

        memset(&self->media_dest.sa, 0, sizeof(self->media_dest.sa));
        if (!ov_socket_fill_sockaddr_storage(&self->media_dest.sa,
                                             (sa_family_t)type,
                                             self->config.remote.media.host,
                                             self->config.remote.media.port))
            goto error;

        snprintf(self->media_dest.host, sizeof(self->media_dest.host), "%s",
                 self->config.remote.media.host);
        self->media_dest.port = self->config.remote.media.port;
        self->media_dest.len =
            (self->media_dest.sa.ss_family == AF_INET6)
                ? (socklen_t)sizeof(struct sockaddr_in6)
                : (socklen_t)sizeof(struct sockaddr_in);
        self->media_dest.valid = true;
    }

    int out = (int)(sendto(socket, buffer, size, 0,
                           (struct sockaddr *)&self->media_dest.sa,
                           self->media_dest.len));

    return out;
error:
    /* Nothing was sent, and not because of the socket. The DTLS writer
     * reads errno to tell "try again" from a failure: errno was whatever
     * was in there before (or what looking up the address left), EAGAIN
     * included. Sending the same once more would not help. */
    errno = EINVAL;
    return -1;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_session_add(ov_interconnect_session *self,
                                 const char *loop_name, uint32_t remote_ssrc) {

    char *name = NULL;
    char *key = NULL;

    if (!self || !loop_name || !remote_ssrc)
        goto error;

    const uintptr_t key_ssrc = remote_ssrc;
    const uint32_t old_ssrc =
        (uint32_t)(uintptr_t)ov_dict_get(self->loops, loop_name);

    // announced again
    if (old_ssrc == remote_ssrc)
        return true;

    /* One SSRC is one loop: the SSRC is all a RTP frame tells about its
     * loop. */
    if (ov_dict_is_set(self->ssrcs, (void *)key_ssrc)) {

        ov_log_error("%s loop %s SSRC %" PRIu32 " is the SSRC of another loop",
                     self->id, loop_name, remote_ssrc);
        goto error;
    }

    /* A SSRC given up is not used again with these keys: its new stream
     * would accept the frames of the former one again (replay window). */
    if (ov_dict_is_set(self->retired, (void *)key_ssrc)) {

        ov_log_error("%s loop %s SSRC %" PRIu32 " was replaced before, "
                     "refused until the next keys",
                     self->id, loop_name, remote_ssrc);
        goto error;
    }

    if ((0 != old_ssrc) && (ov_dict_count(self->retired) >=
                            OV_INTERCONNECT_SESSION_RETIRED_SSRCS_MAX)) {

        ov_log_error("%s loop %s SSRC %" PRIu32 " refused, %i SSRCs replaced "
                     "with these keys",
                     self->id, loop_name, remote_ssrc,
                     OV_INTERCONNECT_SESSION_RETIRED_SSRCS_MAX);
        goto error;
    }

    if ((0 == old_ssrc) &&
        (ov_dict_count(self->loops) >= OV_INTERCONNECT_SESSION_LOOPS_MAX)) {

        ov_log_error("%s loop %s refused, %i loops in session", self->id,
                     loop_name, OV_INTERCONNECT_SESSION_LOOPS_MAX);
        goto error;
    }

    const ov_interconnect_loop *loop =
        ov_interconnect_session_i_base.get_loop(self->config.base, loop_name);

    /* Sent and received streams of the session share the SSRCs of one
     * SRTP session. */
    if (loop && (ov_interconnect_session_i_base.loop_ssrc(loop) == remote_ssrc)) {

        ov_log_error("%s loop %s SSRC %" PRIu32 " is the local SSRC", self->id,
                     loop_name, remote_ssrc);
        goto error;
    }

    name = ov_string_dup(loop_name);
    key = ov_string_dup(loop_name);

    if (!name || !key)
        goto error;

    bool retired_added = false;

    if (0 != old_ssrc) {
        if (!ov_dict_set(self->retired, (void *)(uintptr_t)old_ssrc, (void *)1,
                         NULL))
            goto error;
        retired_added = true;
    }

    if (!ov_dict_set(self->ssrcs, (void *)key_ssrc, name, NULL)) {
        if (retired_added)
            ov_dict_del(self->retired, (void *)(uintptr_t)old_ssrc);
        goto error;
    }

    name = NULL;

    if (!ov_dict_set(self->loops, key, (void *)key_ssrc, NULL)) {
        ov_dict_del(self->ssrcs, (void *)key_ssrc);
        if (retired_added)
            ov_dict_del(self->retired, (void *)(uintptr_t)old_ssrc);
        goto error;
    }

    key = NULL;

    if (0 != old_ssrc) {

        /* A loop announced again replaces its SSRC. The former ones were
         * kept, with their stream: a remote was able to add SSRCs and
         * streams without limit. */

        ov_dict_del(self->ssrcs, (void *)(uintptr_t)old_ssrc);

        // SSRC in network byte order (srtp.h)
        if (self->srtp.in.session)
            srtp_remove_stream(self->srtp.in.session, htonl(old_ssrc));
    }

    /* ADD SSRC STREAM FOR LOOP */

    if (!loop)
        goto done;

    ov_interconnect_loop *lane = ov_interconnect_session_i_base.get_lane(
        self->config.base, self, loop_name, true);

    if (lane && !ov_interconnect_session_i_base.loop_has_mixer(lane))
        ov_interconnect_session_i_base.loop_assign_mixer(lane);

    /* Without keys (handshake not done yet) the streams are added once
     * the keys are there, @see ov_interconnect_session_i_prepare_streams */

    if (self->srtp.ready)
        ov_interconnect_session_i_srtp_add_loop_streams(self, loop_name, remote_ssrc);

done:

    ov_log_info("%s added loop %s|%" PRIu32, self->id, loop_name, remote_ssrc);
    return true;
error:
    ov_data_pointer_free(name);
    ov_data_pointer_free(key);
    return false;
}

/*----------------------------------------------------------------------------*/

/* The sequence number of RTP has 16 bit, both sides count its rollovers on
 * their own. If more than half a round of frames of the remote were lost,
 * the count of this side is behind, and each frame of the stream fails the
 * SRTP check from then on - while STUN, DTLS and signaling are fine.
 *
 * Neither the number of frames which fail nor their source address proves
 * anything: anybody is able to send junk from the address of the remote, a
 * remote MAY be silent at the same time. The proof is a frame which is
 * authenticated by the keys of the session with a later rollover counter
 * than the own one: only the remote is able to create it, and no frame which
 * was received (or recorded) before is of a later counter.
 *
 * @param buffer    the frame as it was received
 * @return true     if the frame is of the remote, ahead of this side
 */
static bool srtp_lost_rollover(ov_interconnect_session *self,
                               const uint8_t *buffer, size_t size) {

    uint8_t frame[OV_UDP_PAYLOAD_OCTETS + SRTP_MAX_TRAILER_LEN];

    uint32_t ssrc = 0;
    uint32_t counter = 0;

    if (size > sizeof(frame))
        return false;

    const uint64_t now = ov_time_get_current_time_usecs();
    const uint64_t last = self->srtp.rollover_check_usec;

    if ((0 != last) && (now >= last) && (now - last < SRTP_ROLLOVER_CHECK_USEC))
        return false;

    memcpy(&ssrc, buffer + 8, sizeof(ssrc));
    ssrc = ntohl(ssrc);

    srtp_t srtp = self->srtp.in.session;

    if (srtp_err_status_ok != srtp_get_stream_roc(srtp, ssrc, &counter))
        return false;

    self->srtp.rollover_check_usec = now;

    for (uint32_t i = 1; i <= SRTP_ROLLOVER_AHEAD_MAX; i++) {

        if (counter > UINT32_MAX - i)
            break;

        if (srtp_err_status_ok != srtp_set_stream_roc(srtp, ssrc, counter + i))
            break;

        // changed by each check
        memcpy(frame, buffer, size);
        int length = (int)size;

        if (srtp_err_status_ok == srtp_unprotect(srtp, frame, &length))
            return true;
    }

    /* srtp_set_stream_roc does not change the counter of the stream: it
     * sets the counter to use for the next frame instead of the estimated
     * one (pending_roc of libsrtp), which becomes the counter of the stream
     * only with a frame which is authenticated with it. srtp_get_stream_roc
     * returned the one of the stream all the time. 0 is "none pending":
     * the next frame is checked with the counter of the stream again, which
     * is what it was before the check. */
    srtp_set_stream_roc(srtp, ssrc, 0);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_session_media_io_external(ov_interconnect_session *self,
                                               uint8_t *buffer, size_t size,
                                               const ov_socket_data *remote) {

    /* Remote is external media remote.
     *
     * NOTE whatever is wrong with a datagram is logged with debug level
     * only: anybody is able to send datagrams with the address of the
     * remote, each one was an error in the log. */

    if (!self || !buffer || !size || !remote)
        goto error;

    if (size > INT_MAX)
        goto error;

    /* No media before the handshake is done and the peer is verified,
     * with or without encryption. */

    if (!ov_interconnect_session_i_handshaked(self) || !self->srtp.ready ||
        !self->srtp.in.session) {
        ov_log_debug("%s RTP before DTLS handshake - ignoring", self->id);
        goto ignore;
    }

    if (size < RTP_HEADER_MIN) {
        ov_log_debug("Short RTP datagram (%zu bytes) - ignoring", size);
        goto ignore;
    }

    /* RTP version 2 required; ignore RFC 5761 RTCP packet types 192..223 */
    if (((buffer[0] >> 6) != 2) ||
        ((buffer[1] >= 192) && (buffer[1] <= 223))) {
        goto ignore;
    }

    int l = (int)size;

    if (ov_interconnect_session_i_base.is_encrypted(self->config.base)) {

        // a check which fails MAY change the buffer
        uint8_t received[OV_UDP_PAYLOAD_OCTETS + SRTP_MAX_TRAILER_LEN];
        const bool kept = (size <= sizeof(received));

        if (kept)
            memcpy(received, buffer, size);

        srtp_err_status_t r =
            srtp_unprotect(self->srtp.in.session, buffer, &l);

        if (srtp_err_status_ok != r) {

            ov_log_debug("SRTP unprotect error %i", r);

            /* Probe strictly later ROCs (i >= 1 inside srtp_lost_rollover):
             * a missed rollover can surface as auth_fail OR replay_old when
             * the wrapped sequence number falls behind the old replay window,
             * while replays from the current ROC fail auth for all i >= 1. */
            if (kept && srtp_lost_rollover(self, received, size)) {

                ov_log_error("Session %s lost the SRTP rollover counter of "
                             "%s:%i - setting up the session again",
                             self->id, self->config.remote.media.host,
                             self->config.remote.media.port);

                /* Both directions: the remote MAY have lost the frames of
                 * this side as well. Frees self. */
                reset_session(self);
            }

            goto ignore;
        }
    }

    if (l < RTP_HEADER_MIN)
        goto ignore;

    /* Nothing bigger than a datagram of the loops is forwarded to a loop
     * (unencrypted, or what the SRTP trailer leaves) */
    if ((size_t)l > OV_UDP_PAYLOAD_OCTETS) {
        ov_log_debug("RTP of %i bytes, more than %i - ignoring", l,
                     (int)OV_UDP_PAYLOAD_OCTETS);
        goto ignore;
    }

    uint32_t remote_ssrc = 0;
    memcpy(&remote_ssrc, buffer + 8, sizeof(remote_ssrc));
    remote_ssrc = ntohl(remote_ssrc);

    char *loop_name =
        ov_dict_get(self->ssrcs, (void *)(uintptr_t)remote_ssrc);

    if (!loop_name) {
        ov_log_debug("Could not find loopname.");
        goto ignore;
    }

    // the frames of each session have a SSRC of their own
    ov_interconnect_loop *loop = ov_interconnect_session_i_base.get_lane(
        self->config.base, self, loop_name, false);

    if (!loop) {
        ov_log_debug("Could not find loop");
        goto ignore;
    }

    // ov_log_debug("IO recv %s %zu bytes", loop_name, l);

    uint32_t ssrc_to_set = ov_interconnect_session_i_base.loop_ssrc(loop);

    /* set SSRC to internal SSRC */
    uint32_t u32 = htonl(ssrc_to_set);
    memcpy(buffer + 8, &u32, 4);

    if (!ov_interconnect_session_i_base.loop_send(loop, buffer, (size_t)l)) {
        ov_log_debug("Could not send at loop %s", loop_name);
        goto ignore;
    }

ignore:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_session_forward_loop_io(ov_interconnect_session *self,
                                             const ov_interconnect_loop *loop,
                                             uint8_t *buffer, size_t size) {

    // room for whatever SRTP appends
    uint8_t buf[OV_UDP_PAYLOAD_OCTETS + SRTP_MAX_TRAILER_LEN];

    if (!self || !loop || !buffer || !size)
        goto error;

    /* (1) check if the session is interessted in the loop */

    const char *name = ov_interconnect_session_i_base.loop_name(loop);

    if (!name || !ov_dict_is_set(self->loops, name))
        goto done;

    /* The mixer of some other lane does not leave out the frames of this
     * remote: it would get them back. */

    if (loop != ov_interconnect_session_i_base.get_lane(self->config.base,
                                                        self, name, false))
        goto done;

    /* (2) Nothing is sent before the handshake is done and the peer is
     * verified. The loops MAY be added before: srtp_protect was called
     * without SRTP session (with encryption), and plain RTP was sent to an
     * address nobody had answered from yet (without). */

    if (!ov_interconnect_session_i_handshaked(self) || !self->srtp.ready ||
        !self->srtp.out.session)
        goto done;

    if ((size < RTP_HEADER_MIN) || (size > OV_UDP_PAYLOAD_OCTETS)) {
        ov_log_debug("%s RTP of %zu bytes not forwarded", self->id, size);
        goto done;
    }

    memcpy(buf, buffer, size);

    /* (3) set ssrc and payload type */

    // the SSRC announced to the remote, whatever lane the session has
    uint32_t ssrc_to_set = ov_interconnect_session_i_base.loop_ssrc(
        ov_interconnect_session_i_base.get_loop(self->config.base, name));

    uint32_t u32 = htonl(ssrc_to_set);
    memcpy(buf + 8, &u32, 4);

    // we set payload type to 100
    buf[1] = 0x80 & buf[1];
    buf[1] |= 0X64;

    int out = (int)size;

    if (ov_interconnect_session_i_base.is_encrypted(self->config.base)) {

        srtp_err_status_t r = srtp_protect(self->srtp.out.session, buf, &out);

        if (srtp_err_status_ok != r) {
            ov_log_debug("SRTP protect error %i cannot send.", r);
            goto done;
        }
    }

    /* A send which fails is the problem of this session and its remote
     * only, it is not an error of the forwarding: the caller forwards to
     * the other sessions. */

    ssize_t bytes = ov_interconnect_session_send(self, buf, (size_t)out);
    if (bytes < out)
        ov_log_debug("%s failed to send RTP of %s", self->id, name);

done:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

int ov_interconnect_session_get_signaling_socket(
    const ov_interconnect_session *self) {

    if (!self)
        return -1;

    return self->config.signaling;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_session_i_handshaked(const ov_interconnect_session *self) {

    if (!self)
        return false;

    return self->dtls.handshaked || self->former.handshaked;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_session_loops_added(const ov_interconnect_session *self) {

    if (!self)
        return false;

    return self->loops_added;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_session_added_loops(ov_interconnect_session *self) {

    if (!self)
        return false;

    self->loops_added = true;
    return true;
}

/*----------------------------------------------------------------------------*/

ov_socket_data
ov_interconnect_session_get_media_remote(ov_interconnect_session *self) {

    if (!self)
        return (ov_socket_data){0};
    return self->config.remote.media;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_session_set_keepalive_response(
    ov_interconnect_session *self) {

    if (!self)
        return false;

    keepalive_answered(self);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_session_check_keepalive_response(
    ov_interconnect_session *self, const uint8_t *transaction_id, size_t len) {

    if (!self || !transaction_id ||
        (len != sizeof(self->keepalive.transaction_id[0])))
        return false;

    /* Any of the last requests: the answer to an earlier one may arrive
     * after the next request was sent (a round trip longer than the
     * interval of the probes). Each is compared, the time does not tell
     * which one matched. */
    int match = 0;

    for (size_t i = 0; i < self->keepalive.tx_ids; i++) {
        match |= (0 == CRYPTO_memcmp(self->keepalive.transaction_id[i],
                                     transaction_id, len));
    }

    if (!match)
        return false;

    keepalive_answered(self);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_session_keepalive_verify(
    const ov_interconnect_session *self, const uint8_t *buffer, size_t bytes) {

    uint8_t *attr[KEEPALIVE_ATTRIBUTES_MAX + 1] = {0};

    if (!self || !buffer)
        return false;

    if (0 == self->config.keepalive.length)
        return true;

    if (!ov_stun_frame_slice(buffer, bytes, attr,
                             sizeof(attr) / sizeof(attr[0])))
        return false;

    /* The message is not changed by the check, the key is used as it is
     * (neither of them is const there). */
    return ov_stun_check_message_integrity(
        (uint8_t *)buffer, bytes, attr, KEEPALIVE_ATTRIBUTES_MAX,
        (uint8_t *)self->config.keepalive.key, self->config.keepalive.length,
        true);
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_session_keepalive_sign(
    const ov_interconnect_session *self, uint8_t *buffer, size_t size,
    uint8_t *start, uint8_t **next) {

    if (!self || !buffer || !start || !next)
        return false;

    if (0 == self->config.keepalive.length) {
        *next = start;
        return true;
    }

    return ov_stun_add_message_integrity(buffer, size, start, next,
                                         self->config.keepalive.key,
                                         self->config.keepalive.length);
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_session_set_keepalive_error(ov_interconnect_session *self,
                                                 int counter) {

    if (!self || (counter < 0))
        return false;

    self->keepalive.open = (uint64_t)counter;
    return true;
}
