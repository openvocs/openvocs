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
*/
#include "ov_ice_proxy_multiplexing_internal.h"
#include <errno.h>
#include <ov_arch/ov_arch_compile.h>
#include <ov_encryption/ov_dtls.h>
#include <ov_encryption/ov_dtls_cookie.h>

/*----------------------------------------------------------------------------*/

/* SRTP key export, BIO filter & cert loading consolidated in ov_encryption/ov_dtls.h */

static int dtls_bio_write(BIO *bio, const char *in, int size);

static ov_dtls_bio_filter g_mux_dtls_filter =
    OV_DTLS_BIO_FILTER_INIT("ICE proxy DTLS writer", dtls_bio_write);

/*----------------------------------------------------------------------------*/
/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool srtp_profiles_supported(const char *profiles) {

    if (!profiles || (0 == profiles[0]))
        return false;

    const char *ptr = profiles;

    while (ptr) {

        const char *colon = strchr(ptr, ':');
        size_t len = colon ? (size_t)(colon - ptr) : strlen(ptr);

        bool known =
            ((len == strlen("SRTP_AEAD_AES_256_GCM")) &&
             ((0 == strncmp(ptr, "SRTP_AEAD_AES_256_GCM", len)) ||
              (0 == strncmp(ptr, "SRTP_AEAD_AES_128_GCM", len)))) ||
            ((len == strlen("SRTP_AES128_CM_SHA1_80")) &&
             (0 == strncmp(ptr, "SRTP_AES128_CM_SHA1_80", len)));

        if (!known)
            return false;

        ptr = colon ? colon + 1 : NULL;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool stream_callback_selected_ready(Stream *stream) {

    /* local is for what the peer sends, remote for what is sent to it */
    srtp_policy_t local = {0};
    srtp_policy_t remote = {0};
    uint8_t local_key[OV_ICE_PROXY_SRTP_KEY_MAX] = {0};
    uint8_t remote_key[OV_ICE_PROXY_SRTP_KEY_MAX] = {0};

    // keys of the stream within libsrtp, to be removed on error
    bool in_use = false;

    if (!stream)
        goto error;

    in_use = (OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);

    if (!stream->selected)
        goto error;
    if (!stream->selected->srtp.profile)
        goto error;

    const Pair *pair = stream->selected;

    if (pair->srtp.key_len + pair->srtp.salt_len > OV_ICE_SRTP_KEY_MAX)
        goto error;

    srtp_t srtp_in = stream->session->srtp.in;
    srtp_t srtp_out = stream->session->srtp.out;
    if (!srtp_in || !srtp_out)
        goto error;

    /* Step 1 - prepare policies and keys, as ov_ice does */

    if ((OV_ICE_PROXY_GENERIC_DTLS_ACTIVE != pair->dtls.type) &&
        (OV_ICE_PROXY_GENERIC_DTLS_PASSIVE != pair->dtls.type))
        goto error;

    if (!ov_ice_srtp_policies_from_dtls(
            pair->srtp.profile,
            OV_ICE_PROXY_GENERIC_DTLS_ACTIVE == pair->dtls.type,
            pair->srtp.key_len, pair->srtp.salt_len, pair->srtp.client.key,
            pair->srtp.client.salt, pair->srtp.server.key,
            pair->srtp.server.salt, &local, local_key, &remote, remote_key,
            sizeof(local_key)))
        goto error;

    /* Without an SSRC of the peer the keys are added for the first SSRC
     * authenticated with them (io_external_rtp), not as "any SSRC": libsrtp
     * has one such entry per SRTP session, which is shared by the streams
     * of the session, and it cannot be removed again. */

    if (stream->remote.ssrc_known) {

        local.ssrc.type = ssrc_specific;
        local.ssrc.value = stream->remote.ssrc;

    } else if (stream->remote.ssrc_is_seen) {

        // kept with the same keys, see below
        local.ssrc.type = ssrc_specific;
        local.ssrc.value = stream->remote.ssrc_seen;

    } else {

        local.ssrc.type = ssrc_any_inbound;
        local.ssrc.value = 0;
    }

    remote.ssrc.type = ssrc_specific;
    remote.ssrc.value = stream->local.ssrc;

    /* Step 3 prepare streams
     *
     * A stream of libsrtp whose keys and SSRC stay the same is left as it
     * is, e.g. if another pair is selected with the same DTLS association.
     * It holds the rollover counter and the replay window: added anew, the
     * media of both sides fails after the first wrap of the sequence
     * number, packets are encrypted twice with the same key stream, and
     * old ones are accepted again. */

    bool keep_in =
        in_use && ov_ice_srtp_policy_is_same(&stream->local.policy, &local);
    bool keep_out =
        in_use && ov_ice_srtp_policy_is_same(&stream->remote.policy, &remote);

    stream->state_protocol.srtp = OV_ICE_PROXY_GENERIC_RUNNING;

    if (in_use && !keep_in &&
        (ssrc_specific == stream->local.policy.ssrc.type))
        srtp_remove_stream(srtp_in, htonl(stream->local.policy.ssrc.value));

    if (!keep_in && !stream->remote.ssrc_known) {

        // the SSRC of the peer is learned with the new keys
        stream->remote.ssrc_seen = 0;
        stream->remote.ssrc_is_seen = false;
        local.ssrc.type = ssrc_any_inbound;
        local.ssrc.value = 0;
    }

    if (!keep_in)
        ov_ice_srtp_probe_free(&stream->remote.ssrc_probe);

    if (in_use && !keep_out)
        srtp_remove_stream(srtp_out, htonl(stream->remote.policy.ssrc.value));

    stream->local.policy = local;
    stream->remote.policy = remote;
    memcpy(stream->local.key, local_key, sizeof(stream->local.key));
    memcpy(stream->remote.key, remote_key, sizeof(stream->remote.key));
    stream->local.policy.key = stream->local.key;
    stream->remote.policy.key = stream->remote.key;

    if (!keep_out && (srtp_err_status_ok !=
                      srtp_add_stream(srtp_out, &stream->remote.policy))) {

        if (keep_in && (ssrc_specific == stream->local.policy.ssrc.type))
            srtp_remove_stream(srtp_in,
                               htonl(stream->local.policy.ssrc.value));
        goto error;
    }

    if (!keep_in && (ssrc_specific == stream->local.policy.ssrc.type) &&
        (srtp_err_status_ok !=
         srtp_add_stream(srtp_in, &stream->local.policy))) {

        srtp_remove_stream(srtp_out, htonl(stream->local.ssrc));
        goto error;
    }

    OPENSSL_cleanse(local_key, sizeof(local_key));
    OPENSSL_cleanse(remote_key, sizeof(remote_key));

    ov_log_debug("Session %s stream %i|%s - completed SRTP",
                 stream->session->uuid, stream->index, stream->uuid);

    stream->state_protocol.srtp = OV_ICE_PROXY_GENERIC_COMPLETED;
    stream_state_change(stream);

    return true;
error:
    OPENSSL_cleanse(local_key, sizeof(local_key));
    OPENSSL_cleanse(remote_key, sizeof(remote_key));
    if (stream) {

        /* Nothing of keys which were in use is left behind, kept ones
         * included (in_use: the state is RUNNING while keys are added). An
         * SSRC without keys is not found by libsrtp. */
        if (in_use && stream->session && stream->session->srtp.in &&
            stream->session->srtp.out) {

            if (ssrc_specific == stream->local.policy.ssrc.type)
                srtp_remove_stream(stream->session->srtp.in,
                                   htonl(stream->local.policy.ssrc.value));
            srtp_remove_stream(stream->session->srtp.out,
                               htonl(stream->remote.policy.ssrc.value));
        }

        ov_ice_srtp_probe_free(&stream->remote.ssrc_probe);
        stream->state_protocol.srtp = OV_ICE_PROXY_GENERIC_FAILED;
        stream_state_change(stream);
    }
    return false;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL void stream_update_remote_ssrc(Stream *stream) {

    // without keys in use the SSRC is taken once they are
    if (!stream || !stream->session || !stream->session->srtp.in ||
        (OV_ICE_PROXY_GENERIC_COMPLETED != stream->state_protocol.srtp))
        return;

    srtp_policy_t *policy = &stream->local.policy;
    bool added = (ssrc_specific == policy->ssrc.type);

    if (stream->remote.ssrc_known) {

        if (added && (policy->ssrc.value == stream->remote.ssrc)) {
            stream->remote.ssrc_seen = 0;
            stream->remote.ssrc_is_seen = false;
            return;
        }

    } else if (!added || stream->remote.ssrc_is_seen) {

        // still learned from the media, or already learned
        return;
    }

    if (added)
        srtp_remove_stream(stream->session->srtp.in,
                           htonl(policy->ssrc.value));

    stream->remote.ssrc_seen = 0;
    stream->remote.ssrc_is_seen = false;
    ov_ice_srtp_probe_free(&stream->remote.ssrc_probe);

    if (!stream->remote.ssrc_known) {

        // the announced SSRC was dropped: learned from the media
        policy->ssrc.type = ssrc_any_inbound;
        policy->ssrc.value = 0;
        return;
    }

    policy->ssrc.type = ssrc_specific;
    policy->ssrc.value = stream->remote.ssrc;
    policy->next = NULL;

    if (srtp_err_status_ok !=
        srtp_add_stream(stream->session->srtp.in, policy)) {

        ov_log_error("Session %s stream %i no SRTP keys for the SSRC of the "
                     "answer",
                     stream->session->uuid, stream->index);

        /* Nothing of the peer is decrypted any more. Told by the event loop
         * later on, the session is there still. */
        stream->state_protocol.srtp = OV_ICE_PROXY_GENERIC_FAILED;
        stream_state_change(stream);
    }
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool stream_complete_dtls(Stream *stream, Pair *pair) {

    if (!stream || !pair)
        goto error;

    stream->state_protocol.dtls = OV_ICE_PROXY_GENERIC_COMPLETED;

    ov_log_debug("Session %s stream %i|%s - completed DTLS",
                 stream->session->uuid, stream->index, stream->uuid);

    if (!stream->selected) {

        // STUN not done
        ov_log_debug("STUN and DTLS intermixed.");

        return true;
    }

    if (pair != stream->selected) {

        /* All pairs of a stream belong to the one DTLS association of the
         * peer (RFC 8842 6), which was verified by the fingerprint of the
         * SDP. The handshake was done over another pair than the one STUN
         * selected (e.g. nominated while the handshake was running): the
         * association moves to the pair selected, as it does when STUN
         * selects after DTLS.
         *
         * A pair selected with keys in use gets the new ones as well: the
         * certificate of this handshake has the fingerprint of the SDP
         * (get_profile), so it is a new association of the peer itself
         * (RFC 5763 6.6, e.g. the peer was restarted), which no longer has
         * the old keys. Ignored, as it was, the media of the peer was
         * dropped from there on. Nobody else is able to get here: a
         * handshake is not completed by replayed datagrams. */

        ov_log_debug("STUN and DTLS selected different pairs - "
                     "moving DTLS to the pair selected.");

        if (!pair_adopt_dtls(stream->selected, pair)) {

            stream->state_protocol.dtls = OV_ICE_PROXY_GENERIC_FAILED;
            stream->state_protocol.srtp = OV_ICE_PROXY_GENERIC_FAILED;
            stream_state_change(stream);

            return true;
        }
    }

    stream_callback_selected_ready(stream);

    return true;
error:
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #session FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static bool certificate_matches(const Stream *stream, X509 *cert) {

    if (!stream || !cert)
        return false;

    return ov_dtls_verify_peer_fingerprint(cert, stream->remote.fingerprint);
}

/*----------------------------------------------------------------------------*/

static bool peer_certificate_matches(Pair *pair) {

    if (!pair || !pair->dtls.ssl)
        return false;

    X509 *cert = SSL_get_peer_certificate(pair->dtls.ssl);
    if (!cert)
        return false;

    bool result = certificate_matches(pair->stream, cert);

    X509_free(cert);
    return result;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool create_fingerprint_cert(const char *path,
                                                 ov_hash_function hash,
                                                 char *out) {

    return ov_dtls_cert_file_fingerprint(
        path, hash, out, ov_ice_proxy_generic_dtls_FINGERPRINT_MAX);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #io FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static const char *dtls_get_srtp_keys(Pair *pair, uint32_t *key_len,
                                      uint32_t *salt_len, uint8_t *server_key,
                                      uint8_t *server_salt, uint8_t *client_key,
                                      uint8_t *client_salt) {

    if (!pair)
        return NULL;

    return ov_dtls_export_srtp_keys(pair->dtls.ssl, key_len, salt_len,
                                    server_key, server_salt, client_key,
                                    client_salt);
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool srtp_unset_data(Pair *pair) {

    if (!pair)
        return false;

    pair->srtp.ready = false;
    pair->srtp.profile = ov_data_pointer_free(pair->srtp.profile);
    pair->srtp.key_len = OV_ICE_PROXY_SRTP_KEY_MAX;
    pair->srtp.salt_len = OV_ICE_PROXY_SRTP_SALT_MAX;

    OPENSSL_cleanse(pair->srtp.server.key, OV_ICE_PROXY_SRTP_KEY_MAX);
    OPENSSL_cleanse(pair->srtp.client.key, OV_ICE_PROXY_SRTP_KEY_MAX);
    OPENSSL_cleanse(pair->srtp.server.salt, OV_ICE_PROXY_SRTP_SALT_MAX);
    OPENSSL_cleanse(pair->srtp.client.salt, OV_ICE_PROXY_SRTP_SALT_MAX);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool dtls_retransmit_timer(uint32_t timer_id, void *data);

static void dtls_timer_cancel(Pair *pair) {

    if (!pair || OV_TIMER_INVALID == pair->dtls.timer)
        return;

    ov_event_loop *loop =
        (pair->stream && pair->stream->session && pair->stream->session->proxy)
            ? pair->stream->session->proxy->public.config.loop
            : NULL;

    if (loop && loop->timer.unset)
        loop->timer.unset(loop, pair->dtls.timer, NULL);

    pair->dtls.timer = OV_TIMER_INVALID;
}

/*----------------------------------------------------------------------------*/

static bool dtls_is_done(const Pair *pair) {

    return pair->dtls.ssl &&
           (pair->dtls.handshaked || SSL_is_init_finished(pair->dtls.ssl));
}

/*----------------------------------------------------------------------------*/

/* The handshake is done, but there is nothing to check the certificate with
 * yet: the peer was faster than its answer (see get_profile) */
static bool dtls_waits_for_answer(const Pair *pair) {

    return dtls_is_done(pair) && !pair->srtp.ready && pair->stream &&
           (0 == pair->stream->remote.fingerprint[0]);
}

/*----------------------------------------------------------------------------*/

static uint64_t answer_timeout_usecs(const Pair *pair) {

    const uint64_t usecs =
        (pair->stream && pair->stream->session && pair->stream->session->proxy)
            ? pair->stream->session->proxy->public.config.config.timeouts.stun
                  .session_timeout_usecs
            : 0;

    return (usecs < OV_ICE_PROXY_DTLS_HANDSHAKE_USECS)
               ? OV_ICE_PROXY_DTLS_HANDSHAKE_USECS
               : usecs;
}

/*----------------------------------------------------------------------------*/

static void dtls_timer_update(Pair *pair) {

    if (!pair)
        return;

    dtls_timer_cancel(pair);

    if (!pair->dtls.ssl)
        return;

    const bool waits = dtls_waits_for_answer(pair);

    if (!waits && dtls_is_done(pair))
        return;

    /* The peer is done and does not start again: kept as long as the session
     * waits to be completed. With the 15 s of a handshake, an answer later
     * than that gave no audio. */
    if (waits && !pair->dtls.waits_for_answer) {
        pair->dtls.waits_for_answer = true;
        pair->dtls.handshake_deadline_usec =
            ov_time_get_current_time_usecs() + answer_timeout_usecs(pair);
    }

    bool have_timeout = false;
    uint64_t usec = 0;

    struct timeval tv = {0};
    if (!waits && (1 == DTLSv1_get_timeout(pair->dtls.ssl, &tv))) {
        have_timeout = true;
        if (tv.tv_sec > 0 || tv.tv_usec > 0)
            usec = (uint64_t)tv.tv_sec * 1000000ULL + (uint64_t)tv.tv_usec;
    }

    if (0 != pair->dtls.handshake_deadline_usec) {
        uint64_t now = ov_time_get_current_time_usecs();
        uint64_t rem = (now < pair->dtls.handshake_deadline_usec)
                           ? (pair->dtls.handshake_deadline_usec - now)
                           : 1000;
        if (!have_timeout || (rem < usec)) {
            usec = rem;
            have_timeout = true;
        }
    }

    if (!have_timeout)
        return;

    ov_event_loop *loop =
        (pair->stream && pair->stream->session && pair->stream->session->proxy)
            ? pair->stream->session->proxy->public.config.loop
            : NULL;

    if (usec < 1000)
        usec = 1000;

    if (loop && loop->timer.set)
        pair->dtls.timer =
            loop->timer.set(loop, usec, pair, dtls_retransmit_timer);

    /* The timer is the deadline of the association as well: without it,
     * the association was kept for as long as the session. */

    if (OV_TIMER_INVALID == pair->dtls.timer)
        dtls_drop(pair);
}

/*----------------------------------------------------------------------------*/

static bool dtls_retransmit_timer(uint32_t timer_id, void *data) {

    UNUSED(timer_id);
    Pair *pair = (Pair *)data;
    if (!pair)
        return false;

    pair->dtls.timer = OV_TIMER_INVALID;

    if (!pair->dtls.ssl)
        return true;

    const bool waits = dtls_waits_for_answer(pair);

    if (!waits && dtls_is_done(pair)) {

        // the answer is there by now (dtls_answer_known)
        if (!pair->srtp.ready)
            get_profile(pair);

        return true;
    }

    /* Bound passive DTLS handshakes (e.g. DTLS 1.3 HRR where OpenSSL does
     * not retransmit and DTLSv1_handle_timeout() stays 0) so an uncompleted
     * handshake cannot pin the pair's DTLS slot for the full session TTL. */
    if ((0 != pair->dtls.handshake_deadline_usec) &&
        (ov_time_get_current_time_usecs() >=
         pair->dtls.handshake_deadline_usec)) {
        dtls_drop(pair);
        return true;
    }

    if (waits) {
        dtls_timer_update(pair);
        return true;
    }

    ERR_clear_error();
    int r = (int)DTLSv1_handle_timeout(pair->dtls.ssl);
    if (r < 0) {
        /* The handshake of this pair was given up. That is not the
         * failure of the stream, see get_profile: whoever got a pair
         * registered may start a handshake and abandon it. */
        ERR_clear_error();
        dtls_drop(pair);
        return true;
    }

    dtls_timer_update(pair);
    return true;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL void dtls_drop(Pair *pair) {

    if (!pair)
        return;

    dtls_timer_cancel(pair);

    /* The protection of a returned cookie is given once to a pair whose
     * check was not answered (pair_may_make_room): one which ends is not
     * renewed by an association started again. */
    if (pair->dtls.ssl && !pair->dtls.handshaked &&
        (OV_ICE_PROXY_GENERIC_DTLS_ACTIVE != pair->dtls.type) &&
        (0 == pair->success_count) &&
        ov_dtls_cookie_is_returned(pair->dtls.ssl))
        pair->dtls.cookie_protection_spent = true;

    if (pair->dtls.ssl)
        SSL_free(pair->dtls.ssl);

    // the BIOs belong to the SSL
    pair->dtls.ssl = NULL;
    pair->dtls.read = NULL;
    pair->dtls.write = NULL;
    pair->dtls.handshaked = false;
    pair->dtls.handshake_deadline_usec = 0;
    pair->dtls.waits_for_answer = false;

    srtp_unset_data(pair);
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool pair_adopt_dtls(Pair *pair, Pair *from) {

    if (!pair || !from || (pair == from) ||
        (!from->dtls.ssl && !from->srtp.ready))
        return false;

    if (pair->stream != from->stream)
        return false;

    dtls_drop(pair);
    dtls_timer_cancel(from);

    pair->dtls.ssl = from->dtls.ssl;
    pair->dtls.ctx = from->dtls.ctx;
    pair->dtls.read = from->dtls.read;
    pair->dtls.write = from->dtls.write;
    pair->dtls.type = from->dtls.type;
    pair->dtls.handshaked = from->dtls.handshaked;
    pair->dtls.handshake_deadline_usec = from->dtls.handshake_deadline_usec;
    pair->dtls.waits_for_answer = from->dtls.waits_for_answer;

    pair->srtp.ready = from->srtp.ready;
    pair->srtp.profile = from->srtp.profile;
    pair->srtp.key_len = from->srtp.key_len;
    pair->srtp.salt_len = from->srtp.salt_len;
    pair->srtp.server = from->srtp.server;
    pair->srtp.client = from->srtp.client;

    from->dtls.ssl = NULL;
    from->dtls.ctx = NULL;
    from->srtp.profile = NULL;
    dtls_drop(from);

    if (pair->dtls.write)
        BIO_set_data(pair->dtls.write, pair);

    if (pair->dtls.ssl)
        dtls_timer_update(pair);

    return true;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL void dtls_answer_known(Stream *stream) {

    if (!stream || !stream->session || !stream->session->proxy ||
        (0 == stream->remote.fingerprint[0]))
        return;

    ov_event_loop *loop = stream->session->proxy->public.config.loop;

    for (Pair *pair = stream->pairs; pair; pair = ov_node_next(pair)) {

        if (!dtls_is_done(pair) || pair->srtp.ready)
            continue;

        /* Not at once: the answer is still processed, and whoever is told
         * that the session is completed may drop it */

        dtls_timer_cancel(pair);

        if (loop && loop->timer.set)
            pair->dtls.timer =
                loop->timer.set(loop, 1, pair, dtls_retransmit_timer);

        if (OV_TIMER_INVALID == pair->dtls.timer)
            dtls_drop(pair);
    }
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool get_profile(Pair *pair) {

    if (!pair || !pair->dtls.ssl)
        return false;

    // (not only SSL_is_init_finished: with OpenSSL 3.0 one forged record
    // after the handshake makes that false for good, see dtls_io)
    if (!dtls_is_done(pair))
        return false;

    /* The peer was faster than its answer (a lost segment of its WebSocket,
     * a busy vocs): nothing to check the certificate with yet. The
     * association is kept without keys until then (dtls_answer_known), no
     * longer than the session waits to be completed. It was dropped, while it was done for the
     * peer: there was no audio for the whole session. */
    if (dtls_waits_for_answer(pair))
        return false;

    if (!peer_certificate_matches(pair)) {

        ov_log_error("Stream %s DTLS certificate of %s:%i does not match the "
                     "fingerprint of the SDP",
                     pair->stream->uuid, pair->remote.socket.host,
                     pair->remote.socket.port);

        /* Only the association of this pair is dropped, the stream never
         * fails by it: anyone able to get a pair registered (e.g. with a
         * captured Binding request sent again from another address) must
         * not be able to fail the stream with a handshake of some
         * certificate - neither once the peer of the SDP is done, nor
         * while it still sets up. A stream nobody completes ends with the
         * timeout of its session. */

        dtls_drop(pair);
        return false;
    }

    srtp_unset_data(pair);

    const char *profile = dtls_get_srtp_keys(
        pair, &pair->srtp.key_len, &pair->srtp.salt_len, pair->srtp.server.key,
        pair->srtp.server.salt, pair->srtp.client.key, pair->srtp.client.salt);

    if (!profile)
        return false;

    pair->srtp.profile = ov_data_pointer_free(pair->srtp.profile);
    pair->srtp.profile = strdup(profile);
    if (!pair->srtp.profile) {
        srtp_unset_data(pair);
        return false;
    }
    pair->srtp.ready = true;

    stream_complete_dtls(pair->stream, pair);

    return true;
}

/*----------------------------------------------------------------------------*/

static int dtls_bio_write(BIO *bio, const char *in, int size) {

    if (size <= 0 || !bio || !in)
        return -1;

    Pair *pair = (Pair *)BIO_get_data(bio);
    if (!pair)
        return -1;

    /* The error of the send itself decides whether the write is to be
     * repeated. pair_send fails without a system call as well (no socket,
     * no address): errno is cleared before, so the errno of whatever was
     * called earlier (EAGAIN of the last read of the event loop) is not
     * taken for it. */

    errno = 0;
    int result = (int)pair_send(pair, (uint8_t *)in, (size_t)size);
    int error = (result < 0) ? errno : 0;

    return ov_dtls_bio_write_result_error(bio, result, error);
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool dtls_filter_init(void) {
    return ov_dtls_bio_filter_init(&g_mux_dtls_filter);
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL void dtls_filter_deinit(void) {
    ov_dtls_bio_filter_deinit(&g_mux_dtls_filter);
}

/*----------------------------------------------------------------------------*/

static BIO *dtls_filter_pair_bio_create(Pair *pair) {
    return ov_dtls_bio_filter_create_bio(&g_mux_dtls_filter, pair);
}

/*----------------------------------------------------------------------------*/

/* What SSL_get_error says about the first step of a passive handshake:
 * true if the handshake waits for more of the peer, false if it failed
 * (which is logged). */
static bool dtls_handshake_is_pending(int ssl_error) {

    char errorstring[OV_ICE_PROXY_SSL_ERROR_STRING_BUFFER_SIZE] = {0};

    switch (ssl_error) {

    case SSL_ERROR_NONE:
    case SSL_ERROR_WANT_READ:
    case SSL_ERROR_WANT_CONNECT:
    case SSL_ERROR_WANT_ACCEPT:
    case SSL_ERROR_WANT_X509_LOOKUP:
    case SSL_ERROR_WANT_WRITE:
        return true;

    case SSL_ERROR_SYSCALL: {
        char errbuf[128] = {0};
        ov_log_error("SSL_ERROR_SYSCALL - errno %d | %s", errno,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        return false;
    }

    case SSL_ERROR_SSL:
        ERR_error_string_n(ERR_get_error(), errorstring,
                           OV_ICE_PROXY_SSL_ERROR_STRING_BUFFER_SIZE);
        ov_log_error("socket SSL_ERROR_SSL - %s", errorstring);
        return false;

    case SSL_ERROR_ZERO_RETURN: // connection closed
    default:
        return false;
    }
}

/*----------------------------------------------------------------------------*/

/* true if the cookie is one of the address of the pair */
static bool cookie_is_of_pair(ov_ice_proxy *self, const Pair *pair,
                              const uint8_t *cookie, size_t cookie_len) {

    return ov_ice_proxy_generic_dtls_cookie_store_verify(
        self->dtls.cookies, &pair->remote.socket, cookie, cookie_len);
}

/*----------------------------------------------------------------------------*/

/* The address the cookie of a ClientHello is checked for: the one of the
 * pair.
 *
 * The pair selected takes the cookie of the address of another pair of its
 * stream as well: the peer got its HelloVerifyRequest there, the pair of
 * another of its addresses was nominated then, and the peer returns the
 * cookie from there (RFC 6347 4.2.1 lets a client go on with the cookie it
 * has). A second HelloVerifyRequest is ignored by the client (OpenSSL): the
 * peer was never answered. The address of the pair selected is checked by
 * ICE, and so is the other address: a check of it was answered. A pair made
 * for a Binding request whose check was never answered may be one of
 * anybody who sent a captured Binding request again; one of a signaled
 * candidate which was not checked may be one of anybody who has that
 * address (a private address of the peer, in the LAN of a stranger):
 * whoever got a cookie there returned it from the address of the pair
 * selected (spoofed), and its handshake was the one of that pair until its
 * deadline - the peer was not answered. */
static const ov_socket_data *cookie_address(ov_ice_proxy *self,
                                            const Pair *pair,
                                            const uint8_t *buffer,
                                            size_t size) {

    const uint8_t *cookie = NULL;
    size_t cookie_len = 0;

    if (!pair->stream || (pair != pair->stream->selected) ||
        !ov_dtls_client_hello_cookie(buffer, size, NULL, &cookie,
                                     &cookie_len) ||
        !cookie || cookie_is_of_pair(self, pair, cookie, cookie_len))
        return &pair->remote.socket;

    for (const Pair *other = pair->stream->pairs; other;
         other = ov_node_next((void *)other)) {

        if (other == pair)
            continue;

        if (0 == other->success_count)
            continue;

        if (cookie_is_of_pair(self, other, cookie, cookie_len))
            return &other->remote.socket;
    }

    return &pair->remote.socket;
}

/*----------------------------------------------------------------------------*/

/* Starts the window of passive DTLS 1.3 handshakes again once it is over */
static void passive_window_update(Pair *pair) {

    uint64_t now = ov_time_get_current_time_usecs();

    if (now - pair->dtls.passive_window >=
        OV_ICE_PROXY_DTLS_PASSIVE_WINDOW_USEC) {
        pair->dtls.passive_window = now;
        pair->dtls.passive_attempts = 0;
    }
}

/* A passive DTLS 1.3 handshake counts once the peer returned our cookie: it
 * receives at its address. ClientHellos which only claim the address of the
 * peer (spoofed) do not use up its attempts: 5 of them in the window had kept
 * the peer from any handshake at the pair. */
static void count_passive_attempt(Pair *pair) {

    if (!pair->dtls.passive_uncounted || !pair->dtls.ssl ||
        !ov_dtls_cookie_is_returned(pair->dtls.ssl))
        return;

    pair->dtls.passive_uncounted = false;
    passive_window_update(pair);
    pair->dtls.passive_attempts++;
}

/*----------------------------------------------------------------------------*/

static bool renew_dtls_keys(uint32_t timer_id, void *data);

static bool dtls_handshake_passive(ov_ice_proxy *self, Pair *pair,
                                   uint8_t *buffer, size_t size) {

    int r = 0;

    if (!self || !pair || !buffer || !size || (size > INT_MAX))
        goto error;

    /* If a previous timer.set() failed during key renewal, re-arm it here. */
    if ((OV_TIMER_INVALID == self->timer.dtls_key_renew) &&
        self->dtls.cookies && self->public.config.loop) {
        self->timer.dtls_key_renew = self->public.config.loop->timer.set(
            self->public.config.loop,
            self->public.config.config.dtls.dtls.keys.lifetime_usec, self,
            renew_dtls_keys);
    }

    dtls_drop(pair);

    pair->dtls.type = OV_ICE_PROXY_GENERIC_DTLS_PASSIVE;
    pair->dtls.ssl = SSL_new(self->dtls.ctx);
    pair->dtls.passive_uncounted = false;

    if (!pair->dtls.ssl)
        goto error;

    /* the cookie is valid for the address of the pair (see cookie_address);
     * OpenSSL checks it again with the ClientHello it processes after
     * DTLSv1_listen */
    if (!ov_ice_proxy_generic_dtls_cookie_set_peer(
            pair->dtls.ssl, cookie_address(self, pair, buffer, size)))
        goto error;

    SSL_set_accept_state(pair->dtls.ssl);

    OV_ASSERT(1 == SSL_is_server(pair->dtls.ssl));

    r = SSL_set_tlsext_use_srtp(pair->dtls.ssl,
                                self->public.config.config.dtls.srtp.profile);
    if (0 != r)
        goto error;

    BIO *read = BIO_new(BIO_s_mem());
    BIO *write = dtls_filter_pair_bio_create(pair);

    if (!read || !write) {

        if (read)
            BIO_free(read);
        if (write)
            BIO_free(write);

        goto error;
    }

    BIO_set_mem_eof_return(read, -1);

    // the SSL owns the BIOs from here
    SSL_set_bio(pair->dtls.ssl, read, write);
    pair->dtls.read = read;
    pair->dtls.write = write;
    SSL_set_options(pair->dtls.ssl, SSL_OP_COOKIE_EXCHANGE);

    r = BIO_write(pair->dtls.read, buffer, (int)size);
    if (r <= 0)
        goto error;

#ifdef DTLS1_3_VERSION
    /* Route genuine DTLS 1.3 ClientHellos via SSL_do_handshake() to negotiate
     * DTLS 1.3 + hybrid PQC (X25519MLKEM768); route DTLS 1.2 ClientHellos and
     * malformed packets through DTLSv1_listen() to preserve stateless cookie
     * exchange. */
    if (ov_dtls_client_hello_offers_dtls13(buffer, size)) {
        /* Counted in a window: counted for the lifetime of the pair, 5
         * handshakes broken off refused DTLS 1.3 at it for good. Counted
         * once our cookie is returned (count_passive_attempt). */
        passive_window_update(pair);

        if (pair->dtls.passive_attempts >=
            OV_ICE_PROXY_DTLS_PASSIVE_ATTEMPTS_MAX)
            goto error;
        pair->dtls.passive_uncounted = true;

        ERR_clear_error();
        r = SSL_do_handshake(pair->dtls.ssl);
        count_passive_attempt(pair);

        if (r >= 1) {
            pair->dtls.handshaked = SSL_is_init_finished(pair->dtls.ssl);
            get_profile(pair);
            goto done;
        }

        if (!dtls_handshake_is_pending(SSL_get_error(pair->dtls.ssl, r)))
            goto error;

        // the deadline of the handshake is set at done
        goto done;
    }
#endif
    BIO_ADDR *peer_bio = BIO_ADDR_new();
    if (!peer_bio)
        goto error;

    ERR_clear_error();
    r = DTLSv1_listen(pair->dtls.ssl, peer_bio);

    BIO_ADDR_free(peer_bio);
    peer_bio = NULL;

    if (r >= 1) {

        /* What DTLSv1_listen left in the error queue of the thread is no
         * error of the handshake: SSL_get_error looks at the queue first */
        ERR_clear_error();

        /* The ClientHello with a valid cookie: the handshake continues
         * (man DTLSv1_listen), the ServerHello was sent with the next
         * datagram of the peer only, i.e. its retransmission. */

        int hr = SSL_do_handshake(pair->dtls.ssl);
        if (hr <= 0) {
            int ssl_err = SSL_get_error(pair->dtls.ssl, hr);
            if ((SSL_ERROR_WANT_READ != ssl_err) &&
                (SSL_ERROR_WANT_WRITE != ssl_err)) {
                dtls_drop(pair);
                goto error;
            }
        }

        pair->dtls.handshaked = SSL_is_init_finished(pair->dtls.ssl);
        get_profile(pair);
        goto done;

    } else if (r == 0) {

        /*
         *      Non Fatal error, usercode is expected to
         *      retry operation. (man DTLSv1_listen)
         */

        dtls_drop(pair);

    } else {

        if (!dtls_handshake_is_pending(SSL_get_error(pair->dtls.ssl, r)))
            goto error;

        /* DTLSv1_listen() did not verify a cookie: drop the uncommitted
         * SSL object so subsequent packets cannot bypass DTLSv1_listen()
         * via dtls_io() or pin the pair without a deadline. */
        ERR_clear_error();
        dtls_drop(pair);
        return true;
    }

done:

    /* Whatever the version: an association which is not done is given 15
     * seconds, then the one of this pair is dropped (dtls_retransmit_timer).
     * DTLS 1.2 had none: whoever returned a cookie and nothing else kept
     * the association as long as OpenSSL sent its flight again. */

    if (pair->dtls.ssl && !pair->dtls.handshaked &&
        (0 == pair->dtls.handshake_deadline_usec))
        pair->dtls.handshake_deadline_usec =
            ov_time_get_current_time_usecs() + OV_ICE_PROXY_DTLS_HANDSHAKE_USECS;

    dtls_timer_update(pair);
    ERR_clear_error();
    return true;
error:
    // (the queue is the one of the thread, of all connections)
    ERR_clear_error();
    dtls_drop(pair);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool dtls_io(Pair *pair, uint8_t *buffer, size_t size) {

    char buf[OV_ICE_PROXY_SSL_BUFFER_SIZE] = {0};

    int r = 0;

    if (!pair || !buffer || !size || (size > INT_MAX))
        goto error;

    if (!pair->dtls.ssl)
        goto error;
    if (!pair->dtls.read)
        goto error;

    /* Cap buffered unread bytes so a peer cannot grow the memory BIO unbounded
     * while still allowing fragmented DTLS 1.3 PQC ClientHellos to reassemble */
    if (BIO_ctrl_pending(pair->dtls.read) > 65536) {
        dtls_drop(pair);
        goto error;
    }

    r = BIO_write(pair->dtls.read, buffer, (int)size);
    if (r <= 0)
        goto error;

    // (a bad record afterwards: OpenSSL 3.1 says it is not finished)
    if (!pair->dtls.handshaked && !SSL_is_init_finished(pair->dtls.ssl)) {

        switch (pair->dtls.type) {

        case OV_ICE_PROXY_GENERIC_DTLS_PASSIVE:

            ERR_clear_error();
            r = SSL_do_handshake(pair->dtls.ssl);
            count_passive_attempt(pair);

            if (r <= 0) {
                int err = SSL_get_error(pair->dtls.ssl, r);
                switch (err) {
                case SSL_ERROR_WANT_READ:
                case SSL_ERROR_WANT_WRITE:
                    break;
                case SSL_ERROR_ZERO_RETURN:
                case SSL_ERROR_SSL:
                case SSL_ERROR_SYSCALL:
                default:
                    ERR_clear_error();
                    dtls_drop(pair);
                    goto error;
                }
            }

            if (SSL_is_init_finished(pair->dtls.ssl)) {
                pair->dtls.handshaked = true;
            }

            break;

        default:
            goto error;
        }

        get_profile(pair);
        dtls_timer_update(pair);

    } else {

        // drain DTLS records (e.g. alerts) and drop on fatal error/close
        for (size_t i = 0; i < 8; i++) {
            ERR_clear_error();
            int out =
                SSL_read(pair->dtls.ssl, buf, OV_ICE_PROXY_SSL_BUFFER_SIZE);
            if (out > 0)
                continue;

            int err = SSL_get_error(pair->dtls.ssl, out);
            // (without a reason: a bad record as well, for OpenSSL 3.1)
            if ((err == SSL_ERROR_SYSCALL) && (0 > out) &&
                (0 == ERR_peek_error()))
                err = SSL_ERROR_SSL;

            if ((err == SSL_ERROR_ZERO_RETURN) || (err == SSL_ERROR_SYSCALL)) {
                ERR_clear_error();
                dtls_drop(pair);
                goto error;
            }
            if (err == SSL_ERROR_SSL) {
                /* Post-handshake bad DTLS record (e.g. off-path spoofed UDP):
                 * ignore without tearing down the active DTLS/SRTP pair.
                 * OpenSSL may read nothing any more, what is left is dropped:
                 * it counted for the limit above, which ends the pair. */
                ERR_clear_error();
                (void)BIO_reset(pair->dtls.read);
                break;
            }
            break;
        }

        if (!pair->srtp.profile)
            get_profile(pair);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* true if a datagram of the pair selected, which has no association, starts
 * a handshake of its own there.
 *
 * The peer may have started its handshake over another pair before this one
 * was nominated, and go on from the address nominated: with its next flight,
 * or with its ClientHello again (after a HelloRetryRequest, or sent again).
 * Such a ClientHello has the random of the handshake it belongs to (RFC
 * 8446 4.1.2, RFC 6347 4.2.1).
 *
 * The random alone does not tell whose handshake it is: whoever reads along
 * gets the random of the first ClientHello of the peer, and starts a
 * handshake of that random at a pair of its own (with a cookie for its own
 * address, the cookie is of the address only). The ClientHello of the peer
 * was taken for one of that handshake, given to it and never answered. So
 * a ClientHello of the pair selected is always one of its own if it is the
 * first ClientHello of a handshake (message_seq 0: no handshake of the peer
 * is under way elsewhere which it could belong to), or if it returns a
 * cookie of the address of the pair selected (DTLS 1.2: the peer got its
 * HelloVerifyRequest here). Only a ClientHello which answers a
 * HelloVerifyRequest or HelloRetryRequest of another address goes to the
 * handshake of its random - with a cookie (DTLS 1.2) only to one held at
 * the address of the cookie. */
static bool dtls_is_new_handshake(ov_ice_proxy *self, const Stream *stream,
                                  const uint8_t *buffer, size_t size,
                                  const ov_socket_data *remote) {

    uint8_t random[OV_DTLS_CLIENT_RANDOM_SIZE] = {0};

    // no ClientHello, or not the fragment which starts one
    const uint8_t *hello = ov_dtls_client_hello_random(buffer, size);
    if (!hello)
        return false;

    uint16_t message_seq = 0;
    const uint8_t *cookie = NULL;
    size_t cookie_len = 0;

    if (ov_dtls_client_hello_cookie(buffer, size, &message_seq, &cookie,
                                    &cookie_len)) {

        if (0 == message_seq)
            return true;

        if (cookie && ov_ice_proxy_generic_dtls_cookie_store_verify(
                          self->dtls.cookies, remote, cookie, cookie_len))
            return true;
    }

    for (const Pair *holder = stream->pairs; holder;
         holder = ov_node_next((void *)holder)) {

        if (!holder->dtls.ssl || holder->srtp.ready)
            continue;

        if ((sizeof(random) !=
             SSL_get_client_random(holder->dtls.ssl, random, sizeof(random))) ||
            (0 != memcmp(random, hello, sizeof(random))))
            continue;

        /* The random alone is read by whoever reads along. A ClientHello
         * which returns a cookie is one of the handshake of the holder only
         * if the cookie is one of the address of the holder: its handshake
         * was started with such a cookie, the client sends it again with
         * each ClientHello of the handshake. The one of the peer with the
         * cookie of another address starts the handshake of the pair
         * selected (cookie_address). */

        if (cookie && !cookie_is_of_pair(self, holder, cookie, cookie_len))
            continue;

        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* A datagram of the pair selected, which has no association, and which does
 * not start one (dtls_is_new_handshake): the peer goes on with a handshake
 * it started over another pair. It is offered to the handshakes of the
 * stream which are not done. Only the one it belongs to takes it (and moves
 * to the pair selected once it is done, stream_complete_dtls): a record of
 * another handshake is dropped by OpenSSL, or fails that handshake, which
 * is dropped then - never completed. */
static void dtls_io_unfinished(Stream *stream, uint8_t *buffer, size_t size) {

    Pair *selected = stream->selected;
    Pair *holder = stream->pairs;

    while (holder && selected && !selected->dtls.ssl) {

        Pair *next = ov_node_next(holder);

        if ((holder != selected) && holder->dtls.ssl && !holder->srtp.ready)
            dtls_io(holder, buffer, size);

        holder = next;
    }
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool io_external_ssl(ov_ice_proxy *self, uint8_t *buffer, size_t size,
                            const ov_socket_data *remote) {

    if (!self || !buffer || !size || !remote)
        goto error;

    Stream *stream = get_stream_by_remote(self, remote);
    if (!stream)
        goto ignore;

    Pair *pair = get_pair_by_remote(stream, remote);
    if (!pair)
        goto ignore;

    /* Somebody else sent a ClientHello with the address of the peer: it does
     * not keep the one of the peer out (for OV_ICE_PROXY_DTLS_HANDSHAKE_USECS) */
    if (pair->dtls.ssl && !pair->dtls.handshaked &&
        ov_dtls_starts_other_handshake(pair->dtls.ssl, buffer, size))
        dtls_drop(pair);

    if (!pair->dtls.ssl) {

        /* An association is started by a ClientHello, at the pair of the
         * address it came from, and belongs to that address: it is never
         * given the first ClientHello of another one. */

        if ((pair == stream->selected) &&
            !dtls_is_new_handshake(self, stream, buffer, size, remote)) {

            dtls_io_unfinished(stream, buffer, size);
            goto ignore;
        }

        if (!dtls_handshake_passive(self, pair, buffer, size))
            goto ignore;

        goto ignore;
    }

    dtls_io(pair, buffer, size);

ignore:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool load_certificates(SSL_CTX *ctx,
                              const ov_ice_proxy_generic_config *config,
                              const char *type) {

    if (!ctx || !config || !type)
        return false;

    return ov_dtls_ctx_load_certificates(ctx, config->config.dtls.cert,
                                         config->config.dtls.key, type);
}

/*----------------------------------------------------------------------------*/

static bool renew_dtls_keys(uint32_t timer_id, void *data) {

    UNUSED(timer_id);
    ov_ice_proxy *self = as_ice_proxy(data);
    if (!self)
        return false;

    self->timer.dtls_key_renew = OV_TIMER_INVALID;

    uint64_t next_usec =
        self->public.config.config.dtls.dtls.keys.lifetime_usec;

    if (!ov_ice_proxy_generic_dtls_cookie_store_initialize(
            self->dtls.cookies,
            self->public.config.config.dtls.dtls.keys.quantity,
            self->public.config.config.dtls.dtls.keys.length)) {
        ov_log_error("Failed to rotate DTLS cookie keys - will retry");
        if (next_usec > 10000000ULL)
            next_usec = 10000000ULL;
    }

    ov_dtls_ctx_log_expiry_daily(self->dtls.ctx,
                                 self->public.config.config.dtls.cert,
                                 &self->dtls.expiry_logged_usec);
    sessions_timers_retry(self);

    if (self->public.config.loop) {
        self->timer.dtls_key_renew = self->public.config.loop->timer.set(
            self->public.config.loop, next_usec, self, renew_dtls_keys);
    }

    if (OV_TIMER_INVALID == self->timer.dtls_key_renew) {
        ov_log_error("Failed to re-arm DTLS cookie key renewal timer - will "
                     "retry on next handshake");
        goto error;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static int accept_self_signed(int preverify_ok, X509_STORE_CTX *ctx) {

    /* The certificates of WebRTC peers are self signed, there is no chain
     * to verify. The peer is identified by the fingerprint of its
     * certificate, which is compared once the handshake is done. */

    UNUSED(preverify_ok);
    UNUSED(ctx);
    return 1;
}

/*----------------------------------------------------------------------------*/

static int ice_proxy_stateless_cookie_generate(SSL *ssl, unsigned char *cookie,
                                               size_t *cookie_len) {

    if (!cookie_len)
        return 0;

    unsigned int len = 0;
    int r = ov_ice_proxy_generic_dtls_cookie_generate(ssl, cookie, &len);
    if (1 == r)
        *cookie_len = len;
    return r;
}

/*----------------------------------------------------------------------------*/

static int ice_proxy_stateless_cookie_verify(SSL *ssl,
                                             const unsigned char *cookie,
                                             size_t cookie_len) {

    if (cookie_len > DTLS1_COOKIE_LENGTH)
        return 0;

    return ov_ice_proxy_generic_dtls_cookie_verify(ssl, cookie,
                                                   (unsigned int)cookie_len);
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool configure_dtls(ov_ice_proxy *self) {

    OV_ASSERT(self);

    if (!self)
        goto error;

    if (!self->dtls.ctx) {
        self->dtls.ctx = SSL_CTX_new(DTLS_server_method());
    }

    if (!self->dtls.ctx)
        goto error;

    /* No sessions are resumed: each of them verifies the certificate of the
     * peer. (A client which tried to failed, as there is no session id
     * context.) */
    SSL_CTX_set_options(self->dtls.ctx, SSL_OP_NO_TICKET);
    SSL_CTX_set_session_cache_mode(self->dtls.ctx, SSL_SESS_CACHE_OFF);

    if (!self->dtls.cookies) {
        self->dtls.cookies = ov_ice_proxy_generic_dtls_cookie_store_create();
        if (!self->dtls.cookies)
            goto error;
    }

    if (OV_TIMER_INVALID != self->timer.dtls_key_renew) {

        self->public.config.loop->timer.unset(self->public.config.loop,
                                              self->timer.dtls_key_renew, NULL);
    }

    self->timer.dtls_key_renew = OV_TIMER_INVALID;

    if (!load_certificates(self->dtls.ctx, &self->public.config, "DTLS"))
        goto error;

    self->dtls.expiry_logged_usec = 0;
    ov_dtls_ctx_log_expiry_daily(self->dtls.ctx,
                                 self->public.config.config.dtls.cert,
                                 &self->dtls.expiry_logged_usec);

    if (!ov_ice_proxy_generic_dtls_cookie_store_initialize(
            self->dtls.cookies,
            self->public.config.config.dtls.dtls.keys.quantity,
            self->public.config.config.dtls.dtls.keys.length))
        goto error;

    if (!ov_pqc_configure_dtls_ctx(self->dtls.ctx))
        goto error;

    /* The peer MUST present a certificate, without one there is no
     * fingerprint to compare. It was never asked for one. */

    SSL_CTX_set_verify(self->dtls.ctx,
                       SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT,
                       accept_self_signed);

    // cookies are generated and checked with the keys of this proxy
    if (!ov_ice_proxy_generic_dtls_cookie_store_attach(self->dtls.cookies,
                                                       self->dtls.ctx))
        goto error;

    SSL_CTX_set_cookie_generate_cb(self->dtls.ctx,
                                   ov_ice_proxy_generic_dtls_cookie_generate);

    SSL_CTX_set_cookie_verify_cb(self->dtls.ctx,
                                 ov_ice_proxy_generic_dtls_cookie_verify);

    SSL_CTX_set_stateless_cookie_generate_cb(
        self->dtls.ctx, ice_proxy_stateless_cookie_generate);

    SSL_CTX_set_stateless_cookie_verify_cb(self->dtls.ctx,
                                           ice_proxy_stateless_cookie_verify);

    self->timer.dtls_key_renew = self->public.config.loop->timer.set(
        self->public.config.loop,
        self->public.config.config.dtls.dtls.keys.lifetime_usec, self,
        renew_dtls_keys);

    if (OV_TIMER_INVALID == self->timer.dtls_key_renew)
        goto error;

    if (0 ==
        SSL_CTX_set_tlsext_use_srtp(
            self->dtls.ctx, self->public.config.config.dtls.srtp.profile)) {

        ov_log_debug("SSL context enabled SRTP profiles %s",
                     self->public.config.config.dtls.srtp.profile);

    } else {

        ov_log_error("SSL failed to enabled SRTP profiles %s",
                     self->public.config.config.dtls.srtp.profile);

        goto error;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

