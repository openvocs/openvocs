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
        @file           ov_interconnect_session_dtls.c
        @author         Töpfer, Markus

        @date           2026-01-15

        Active and passive DTLS handshakes and external SSL IO.

        ------------------------------------------------------------------------
*/
#include "ov_interconnect_session_internal.h"

/*
 *      ------------------------------------------------------------------------
 *
 *      #DTLS FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/* The handshake is finished: verify the peer, export the keys and set up
 * SRTP. Only a session which passed all of it is "handshaked" and sends or
 * accepts media.
 *
 * NOTE the active side tells its base, which MAY drop the session: self
 * MUST NOT be used when true was returned for the active side. */
static bool handshake_completed(ov_interconnect_session *self) {

    if (!self || !self->dtls.ssl)
        goto error;

    if (!ov_interconnect_session_i_check_peer(self))
        goto error;

    // the peer is verified: from now on its new keys are used
    ov_interconnect_session_i_dtls_drop_former(self);
    ov_interconnect_session_i_srtp_reset(self);

    const char *profile = ov_interconnect_session_i_get_srtp_keys(
        self, &self->srtp.key_len, &self->srtp.salt_len, self->srtp.server.key,
        self->srtp.server.salt, self->srtp.client.key, self->srtp.client.salt);

    if (!profile) {

        ov_log_error("Session %s no SRTP profile or keys", self->id);
        goto error;
    }

    self->srtp.profile = ov_string_dup(profile);
    if (!self->srtp.profile)
        goto error;

    srtp_err_status_t r = srtp_create(&self->srtp.in.session, NULL);

    if (srtp_err_status_ok != r) {

        ov_log_error("Session %s srtp in failed %i", self->id, r);
        self->srtp.in.session = NULL;
        goto error;
    }

    r = srtp_create(&self->srtp.out.session, NULL);

    if (srtp_err_status_ok != r) {

        ov_log_error("Session %s srtp out failed %i", self->id, r);
        self->srtp.out.session = NULL;
        ov_interconnect_session_i_srtp_reset(self);
        goto error;
    }

    /* The result was ignored: the session was "ready" with a profile
     * without policies or without keys. */

    if (!ov_interconnect_session_i_prepare_streams(self)) {

        ov_log_error("Session %s failed to prepare SRTP streams", self->id);
        goto error;
    }

    self->srtp.ready = true;
    self->dtls.handshaked = true;

    if (OV_TIMER_INVALID != self->timer.handshake) {
        ov_event_loop_timer_unset(self->config.loop, self->timer.handshake,
                                  NULL);
        self->timer.handshake = OV_TIMER_INVALID;
    }

    ov_log_debug("Session %s SRTP READY", self->id);

    if (OV_DTLS_ACTIVE == self->dtls.type) {
        if (!ov_interconnect_session_i_base.srtp_ready(self->config.base, self))
            return false;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool perform_ssl_client_handshake_triggered(uint32_t id, void *userdata);
static bool client_handshake_start(ov_interconnect_session *self);

/*----------------------------------------------------------------------------*/

static bool client_handshake_restart_triggered(uint32_t id, void *userdata) {

    UNUSED(id);

    ov_interconnect_session *self = (ov_interconnect_session *)(userdata);
    if (!self)
        return false;

    self->timer.handshake = OV_TIMER_INVALID;

    // sets the timer for the next try if it fails
    return client_handshake_start(self);
}

/*----------------------------------------------------------------------------*/

/* The handshake of the active side failed, or the connection was closed:
 * drop the DTLS state and try again later.
 *
 * A handshake which failed was left as it was: nothing started a new one,
 * and each datagram received was stored for a SSL which did not read any
 * more. */
static void client_handshake_failed(ov_interconnect_session *self) {

    if (!self)
        return;

    ov_log_error("Session %s DTLS handshake to %s:%i failed", self->id,
                 self->config.remote.media.host,
                 self->config.remote.media.port);

    ov_interconnect_session_i_dtls_reset(self);

    self->timer.handshake = ov_event_loop_timer_set(
        self->config.loop,
        HANDSHAKE_RETRY_INTERVALS * self->config.reconnect_interval_usecs, self,
        client_handshake_restart_triggered);

    // the session stays without SRTP otherwise, as the remote answers STUN
    if (OV_TIMER_INVALID == self->timer.handshake)
        ov_log_error("Session %s has no timer for the next DTLS handshake, "
                     "started with the next keepalive", self->id);
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_session_i_handshake_check(ov_interconnect_session *self) {

    if (!self || (OV_DTLS_ACTIVE != self->dtls.type) || self->dtls.ssl ||
        self->dtls.handshaked || (OV_TIMER_INVALID != self->timer.handshake))
        return;

    client_handshake_start(self);
}

/*----------------------------------------------------------------------------*/

/* A passive side which gave up, or was started again, answers nothing which is
 * not a ClientHello: with DTLS 1.3 OpenSSL waits for it without any end. Longer
 * than the passive side waits, see PASSIVE_HANDSHAKE_TIMEOUT_USEC. */
#define ACTIVE_HANDSHAKE_TIMEOUT_USEC 20000000

static bool perform_ssl_client_handshake(ov_interconnect_session *self) {

    int r = 0, n = 0;

    if (!self || !self->dtls.ssl)
        goto error;

    if (OV_TIMER_INVALID != self->timer.handshake) {

        ov_event_loop_timer_unset(self->config.loop, self->timer.handshake,
                                  NULL);
        self->timer.handshake = OV_TIMER_INVALID;
    }

    /* From the first ClientHello on, not from the timer which leads here: it
     * is of reconnect_interval_usecs, and may take longer than that */
    if (0 == self->dtls.deadline_usec)
        self->dtls.deadline_usec =
            ov_time_get_current_time_usecs() + ACTIVE_HANDSHAKE_TIMEOUT_USEC;

    ERR_clear_error();

    r = SSL_connect(self->dtls.ssl);

    if (1 == r) {

        // self MUST NOT be used after success, @see handshake_completed
        if (handshake_completed(self))
            return true;

        // tell the peer, it is done with its handshake
        SSL_shutdown(self->dtls.ssl);
        goto failed;
    }

    n = SSL_get_error(self->dtls.ssl, r);

    switch (n) {

    case SSL_ERROR_WANT_READ:
    case SSL_ERROR_WANT_WRITE:
    case SSL_ERROR_WANT_CONNECT:
    case SSL_ERROR_WANT_ACCEPT:
    case SSL_ERROR_WANT_X509_LOOKUP:
    case SSL_ERROR_WANT_ASYNC:
    case SSL_ERROR_WANT_ASYNC_JOB:
    case SSL_ERROR_WANT_CLIENT_HELLO_CB:
        break;

    default:

        /* SSL_ERROR_SSL, SSL_ERROR_SYSCALL, SSL_ERROR_ZERO_RETURN: this
         * SSL is done. That includes the timeout of openssl, when none of
         * the retransmissions of a flight is answered. */
        goto failed;
    }

    /*
     *      Handshake not successfull, but also not failed yet.
     *      Need to recall the function, which also retransmits
     *      a flight which timed out. This will be done
     *      via a timed callback.
     */

    if (ov_time_get_current_time_usecs() >= self->dtls.deadline_usec)
        goto failed;

    self->timer.handshake = ov_event_loop_timer_set(
        self->config.loop, self->config.reconnect_interval_usecs, self,
        perform_ssl_client_handshake_triggered);

    if (OV_TIMER_INVALID == self->timer.handshake)
        goto failed;

    return true;

failed:
    client_handshake_failed(self);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool perform_ssl_client_handshake_triggered(uint32_t id, void *userdata) {

    if (!userdata)
        return false;

    ov_interconnect_session *session = (ov_interconnect_session *)(userdata);
    session->timer.handshake = OV_TIMER_INVALID;
    UNUSED(id);
    // handshake function MUST reset any timer if required
    return perform_ssl_client_handshake(session);
}

/*----------------------------------------------------------------------------*/

/* Options and BIOs both roles share. The BIOs belong to the SSL once this
 * function returned true. */
static bool ssl_set_up(ov_interconnect_session *self, SSL *ssl) {

    BIO *read = NULL;
    BIO *write = NULL;

    if (!self || !ssl)
        goto error;

    if (0 != SSL_set_tlsext_use_srtp(
                 ssl, ov_dtls_get_srtp_profile(self->config.dtls)))
        goto error;

    read = BIO_new(BIO_s_mem());
    write = ov_interconnect_dtls_bio_create(self);

    if (!read || !write)
        goto error;

    BIO_set_mem_eof_return(read, -1);

    SSL_set_bio(ssl, read, write);

    // @see ov_interconnect_session_i_verify_peer
    SSL_set_app_data(ssl, self);

    self->dtls.read = read;
    self->dtls.write = write;

    /* The keys of SRTP are exported once, after the handshake which
     * verified the peer. */
    SSL_set_options(ssl, SSL_OP_NO_RENEGOTIATION);

    // @see DTLS_MTU
    SSL_set_options(ssl, SSL_OP_NO_QUERY_MTU);
    SSL_set_mtu(ssl, DTLS_MTU);

    return true;
error:
    if (read)
        BIO_free(read);
    if (write)
        BIO_free(write);
    return false;
}

/*----------------------------------------------------------------------------*/

/* The context of the active side, created once for the session. */
static bool client_ctx_create(ov_interconnect_session *self) {

    SSL_CTX *ctx = NULL;

    if (!self || !self->config.dtls)
        goto error;

    if (self->dtls.ctx)
        return true;

    ctx = SSL_CTX_new(DTLS_client_method());
    if (!ctx)
        goto error;

    if (!ov_pqc_configure_dtls_ctx(ctx))
        goto error;

    // default SSL verify of the chain, and the fingerprint
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, ov_interconnect_session_i_verify_peer);

    // load verify data path from the DTLS config

    const char *file = ov_dtls_get_verify_file(self->config.dtls);
    const char *path = ov_dtls_get_verify_path(self->config.dtls);

    if (0 == ov_string_len(file))
        file = NULL;
    if (0 == ov_string_len(path))
        path = NULL;

    if (file || path) {

        if (1 != SSL_CTX_load_verify_locations(ctx, file, path))
            goto error;
    }

    self->dtls.ctx = ctx;
    return true;
error:
    if (ctx)
        SSL_CTX_free(ctx);
    return false;
}

/*----------------------------------------------------------------------------*/

/* Start the handshake of the active side, the first one as well as each
 * one after a failure. Sets the timer for the next try if it fails. */
static bool client_handshake_start(ov_interconnect_session *self) {

    SSL *ssl = NULL;

    if (!self)
        return false;

    ov_interconnect_session_i_dtls_reset(self);

    self->dtls.type = OV_DTLS_ACTIVE;

    if (!self->config.dtls)
        goto error;

    if (!client_ctx_create(self))
        goto error;

    // create the DTLS session context
    ssl = SSL_new(self->dtls.ctx);
    if (!ssl)
        goto error;

    /* The passive side asks for a certificate and compares it with the
     * fingerprint we signaled, which is the one of the certificate of our
     * DTLS config (ov_dtls_get_fingerprint). */

    SSL_CTX *local = ov_dtls_get_ctx(self->config.dtls);
    X509 *cert = local ? SSL_CTX_get0_certificate(local) : NULL;
    EVP_PKEY *key = local ? SSL_CTX_get0_privatekey(local) : NULL;

    if (!cert || !key)
        goto error;

    if ((1 != SSL_use_certificate(ssl, cert)) ||
        (1 != SSL_use_PrivateKey(ssl, key)))
        goto error;

    // the intermediates of its file as well, for a peer which has the root only
    STACK_OF(X509) *chain = NULL;
    if ((1 == SSL_CTX_get0_chain_certs(local, &chain)) && chain &&
        (1 != SSL_set1_chain(ssl, chain)))
        goto error;

    if (!ssl_set_up(self, ssl))
        goto error;

    SSL_set_connect_state(ssl);

    self->dtls.ssl = ssl;
    self->dtls.dtls = self->config.dtls;
    self->dtls.deadline_usec = 0; // see perform_ssl_client_handshake

    self->timer.handshake = ov_event_loop_timer_set(
        self->config.loop, self->config.reconnect_interval_usecs, self,
        perform_ssl_client_handshake_triggered);

    if (OV_TIMER_INVALID == self->timer.handshake)
        goto error;

    ov_log_debug("started DTLS handshake");

    return true;
error:

    ERR_clear_error();

    // owns the BIOs, if they are set
    if (ssl && !self->dtls.ssl)
        SSL_free(ssl);

    client_handshake_failed(self);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_session_handshake_active(ov_interconnect_session *self,
                                              const char *fingerprint) {

    if (!self || !fingerprint)
        return false;

    /* The fingerprint was copied with the size of the storage, whatever
     * the length of the string. */

    if (!ov_interconnect_session_set_remote_fingerprint(self, fingerprint))
        return false;

    return client_handshake_start(self);
}

/*----------------------------------------------------------------------------*/

/* Bound an incomplete passive DTLS handshake so the session DTLS slot cannot
 * be pinned forever. An unverified DTLS 1.3 ClientHello (before return-routability
 * is proven via a second flight) gets a shorter deadline. */
#define PASSIVE_HANDSHAKE_TIMEOUT_USEC 10000000
#define PASSIVE_DTLS13_HRR_TIMEOUT_USEC 2000000

static bool passive_handshake_timeout_triggered(uint32_t id, void *userdata);

/*----------------------------------------------------------------------------*/

/* The next retransmission of a flight, or the deadline. A flight the passive
 * side did not send again was lost for good with DTLS 1.3: the peer, which got
 * a part of it, sends nothing again itself. */
static bool passive_timer_update(ov_interconnect_session *self) {

    const uint64_t now = ov_time_get_current_time_usecs();

    uint64_t usec = (now < self->dtls.deadline_usec)
                        ? self->dtls.deadline_usec - now
                        : 0;

    // (nothing is sent twice to an address which is not proven)
    struct timeval next = {0};

    if (!self->dtls.passive_dtls13_unverified &&
        (1 == DTLSv1_get_timeout(self->dtls.ssl, &next))) {

        uint64_t retransmit =
            (uint64_t)next.tv_sec * 1000000 + (uint64_t)next.tv_usec;

        if (retransmit < usec)
            usec = retransmit;
    }

    if (usec < 1000)
        usec = 1000;

    if (OV_TIMER_INVALID != self->timer.handshake)
        ov_event_loop_timer_unset(self->config.loop, self->timer.handshake,
                                  NULL);

    self->timer.handshake = ov_event_loop_timer_set(
        self->config.loop, usec, self, passive_handshake_timeout_triggered);

    if (OV_TIMER_INVALID != self->timer.handshake)
        return true;

    ov_log_error("Session %s failed to arm passive DTLS timeout", self->id);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool passive_handshake_timeout_triggered(uint32_t id, void *userdata) {

    UNUSED(id);

    ov_interconnect_session *self = (ov_interconnect_session *)(userdata);
    if (!self)
        return false;

    self->timer.handshake = OV_TIMER_INVALID;

    if (self->dtls.handshaked || (OV_DTLS_PASSIVE != self->dtls.type))
        return true;

    if (self->dtls.ssl &&
        (ov_time_get_current_time_usecs() < self->dtls.deadline_usec)) {

        ERR_clear_error();

        bool ok = (0 <= DTLSv1_handle_timeout(self->dtls.ssl)) &&
                  passive_timer_update(self);

        ERR_clear_error();

        if (ok)
            return true;
    }

    ov_log_debug("Session %s passive DTLS handshake timed out - resetting",
                 self->id);
    ov_interconnect_session_i_dtls_abandon(self);
    return true;
}

/*----------------------------------------------------------------------------*/

/* Continue the handshake of the passive side with what was written to the
 * read BIO. A handshake which failed is dropped: the next ClientHello of
 * the peer starts a new one. */
static bool handshake_passive_continue(ov_interconnect_session *self) {

    if (!self || !self->dtls.ssl)
        goto error;

    ERR_clear_error();

    int r = SSL_do_handshake(self->dtls.ssl);

    if (SSL_is_init_finished(self->dtls.ssl)) {

        if (handshake_completed(self))
            return true;

        // tell the peer, it is done with its handshake
        SSL_shutdown(self->dtls.ssl);
        goto failed;
    }

    if (1 == r)
        return true;

    switch (SSL_get_error(self->dtls.ssl, r)) {

    case SSL_ERROR_WANT_READ:
    case SSL_ERROR_WANT_WRITE:
    case SSL_ERROR_WANT_X509_LOOKUP:
    case SSL_ERROR_WANT_ASYNC:
    case SSL_ERROR_WANT_ASYNC_JOB:
    case SSL_ERROR_WANT_CLIENT_HELLO_CB:
        if (0 == self->dtls.deadline_usec)
            self->dtls.deadline_usec =
                ov_time_get_current_time_usecs() +
                (self->dtls.passive_dtls13_unverified
                     ? PASSIVE_DTLS13_HRR_TIMEOUT_USEC
                     : PASSIVE_HANDSHAKE_TIMEOUT_USEC);

        if (!passive_timer_update(self))
            goto failed;

        return true;

    default:
        break;
    }

    ov_log_error("Session %s DTLS handshake of %s:%i failed", self->id,
                 self->config.remote.media.host,
                 self->config.remote.media.port);

failed:
    ERR_clear_error();
    ov_interconnect_session_i_dtls_abandon(self);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* Count the handshake messages of the peer. Called by the SSL for each one
 * which is complete and the next one in order: neither for a fragment, nor
 * for a message received again, nor for something which is no DTLS. */
static void count_passive_messages(int write_p, int version, int content_type,
                                   const void *buf, size_t len, SSL *ssl,
                                   void *userdata) {

    UNUSED(version);
    UNUSED(buf);
    UNUSED(len);
    UNUSED(ssl);

    ov_interconnect_session *self = userdata;

    if (self && !write_p && (SSL3_RT_HANDSHAKE == content_type))
        self->dtls.passive_messages++;
}

/*----------------------------------------------------------------------------*/

/* A datagram for a passive session without SSL: a ClientHello with a valid
 * cookie starts the handshake, anything else is answered stateless
 * (ClientHello without cookie) or dropped. */
static bool handshake_passive(ov_interconnect_session *self,
                              const uint8_t *buffer, size_t size,
                              const ov_socket_data *remote) {

    SSL *ssl = NULL;
    BIO_ADDR *peer_bio = NULL;

    if (!self || !buffer || !size || (size > INT_MAX) || !remote)
        goto error;

    ov_dtls *dtls = self->config.dtls;
    if (!dtls)
        goto error;

    const bool fingerprint = (0 != self->remote.fingerprint[0]);

    if (!fingerprint && ov_interconnect_session_i_base.is_encrypted(self->config.base)) {

        /* Nothing identifies the peer, and nothing is sent to it: the
         * keys of an encrypted session are for the peer signaling
         * announced only. */

        ov_log_debug("Session %s DTLS from %s:%i without fingerprint of "
                     "the remote - ignoring",
                     self->id, remote->host, remote->port);
        goto error;
    }

    // (with a former association there is nothing to reset)
    if (!self->former.ssl)
        ov_interconnect_session_i_dtls_reset(self);

    self->dtls.type = OV_DTLS_PASSIVE;

    ssl = SSL_new(ov_dtls_get_ctx(dtls));
    if (!ssl)
        goto error;

    SSL_set_accept_state(ssl);

    if (fingerprint) {

        // ask for the certificate of the client
        SSL_set_verify(ssl, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT,
                       ov_interconnect_session_i_verify_peer);
    }

    if (!ssl_set_up(self, ssl))
        goto error;

    self->dtls.ssl = ssl;

    SSL_set_options(ssl, SSL_OP_COOKIE_EXCHANGE);

    SSL_set_msg_callback(ssl, count_passive_messages);
    SSL_set_msg_callback_arg(ssl, self);

    // the DTLS cookie is bound to the address of the peer
    if (!ov_dtls_set_peer(ssl, remote))
        goto error;

    if (0 >= BIO_write(self->dtls.read, buffer, (int)size))
        goto error;

#ifdef DTLS1_3_VERSION
    /* Route genuine DTLS 1.3 ClientHellos via SSL_do_handshake() to negotiate
     * DTLS 1.3 + hybrid PQC (X25519MLKEM768), while routing DTLS 1.2
     * ClientHellos and malformed packets through DTLSv1_listen() to preserve
     * stateless cookie exchange (RFC 6347). Mark the slot unverified until
     * a subsequent flight succeeds so a spoofed ClientHello cannot pin it. */
    if (ov_dtls_client_hello_offers_dtls13(buffer, size)) {
        self->dtls.dtls = dtls;
        self->dtls.passive_dtls13_unverified = true;
        return handshake_passive_continue(self);
    }
#endif
    peer_bio = BIO_ADDR_new();
    if (!peer_bio)
        goto error;

    ERR_clear_error();

    int r = DTLSv1_listen(ssl, peer_bio);

    BIO_ADDR_free(peer_bio);
    peer_bio = NULL;

    if (r < 1) {

        /*
         *      0: no ClientHello with a valid cookie, a request for the
         *      cookie was sent if it was a ClientHello. The peer is
         *      expected to retry. (man DTLSv1_listen)
         *
         *      < 0: fatal.
         *
         *      In both cases no state is kept for a peer which did not
         *      prove its address.
         */

        ERR_clear_error();
        ov_interconnect_session_i_dtls_abandon(self);
        return (0 == r);
    }

    /* The cookie is verified, the ClientHello is still within the SSL.
     * The handshake continues at once: it did so with the retransmission
     * of the ClientHello only, a second later. */

    self->dtls.dtls = dtls;

    return handshake_passive_continue(self);

error:

    ERR_clear_error();

    if (peer_bio)
        BIO_ADDR_free(peer_bio);

    // owns the BIOs, if they are set
    if (ssl && (!self || !self->dtls.ssl))
        SSL_free(ssl);

    ov_interconnect_session_i_dtls_abandon(self);
    return false;
}

/*----------------------------------------------------------------------------*/

/* The peer closed the DTLS connection (or it failed) after the handshake:
 * the keys are gone with it. The active side starts again. */
static void dtls_closed(ov_interconnect_session *self) {

    if (!self)
        return;

    ov_log_info("Session %s DTLS of %s:%i closed", self->id,
                self->config.remote.media.host, self->config.remote.media.port);

    if (OV_DTLS_ACTIVE == self->dtls.type) {
        client_handshake_failed(self);
    } else {
        ov_interconnect_session_i_dtls_reset(self);
    }
}

/*----------------------------------------------------------------------------*/

/* The first fragment of a ClientHello, which is not encrypted (epoch 0) */
static bool starts_client_hello(const uint8_t *buffer, size_t size) {

    const size_t record = DTLS1_RT_HEADER_LENGTH;

    if (size < record + DTLS1_HM_HEADER_LENGTH)
        return false;

    const uint8_t *handshake = buffer + record;

    return (SSL3_RT_HANDSHAKE == buffer[0]) && (0 == buffer[3]) &&
           (0 == buffer[4]) && (SSL3_MT_CLIENT_HELLO == handshake[0]) &&
           (0 == handshake[6]) && (0 == handshake[7]) && (0 == handshake[8]);
}

/*----------------------------------------------------------------------------*/

/* Once per interval: see handshake_logged_usec */
static void log_new_handshake(ov_interconnect_session *self,
                              const ov_socket_data *remote) {

    const uint64_t now = ov_time_get_current_time_usecs();
    const uint64_t last = self->handshake_logged_usec;

    // (the clock may be set back meanwhile)
    if ((0 != last) && (now >= last) && (now - last < CLAIM_LOG_INTERVAL_USEC))
        return;

    self->handshake_logged_usec = now;
    ov_log_info("Session %s new DTLS handshake of %s:%i", self->id,
                remote->host, remote->port);
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_session_media_io_ssl_external(
    ov_interconnect_session *self, uint8_t *buffer, size_t size,
    const ov_socket_data *remote) {

    char buf[OV_DTLS_SSL_BUFFER_SIZE];

    if (!self || !buffer || size < 1 || (size > INT_MAX) || !remote)
        goto error;

    if (!self->dtls.ssl) {

        /* The active side has no SSL between two tries of its handshake:
         * nothing is done with the datagram, and nothing is stored. */

        if (OV_DTLS_ACTIVE == self->dtls.type)
            return true;

        return handshake_passive(self, buffer, size, remote);
    }

    // (a bad record afterwards: OpenSSL 3.1 says it is not finished)
    const bool finished =
        self->dtls.handshaked || SSL_is_init_finished(self->dtls.ssl);

    /* The peer was started again, and knows nothing of the association: it
     * was refused until the keepalives found the old one dead. Anybody may
     * send a ClientHello with the address of the peer, the association in
     * use is kept until the new one is verified. */
    if (finished && self->dtls.handshaked && !self->former.ssl &&
        (OV_DTLS_PASSIVE == self->dtls.type) &&
        starts_client_hello(buffer, size)) {

        log_new_handshake(self, remote);

        self->former = self->dtls;
        self->dtls = (struct ov_interconnect_association){
            .type = OV_DTLS_PASSIVE};

        return handshake_passive(self, buffer, size, remote);
    }

    /* Nobody showed to be the peer so far: its ClientHello is not kept out by
     * the one of somebody else, which was sent with its address. */
    if (!finished && (OV_DTLS_PASSIVE == self->dtls.type) &&
        self->dtls.passive_dtls13_unverified &&
        ov_dtls_starts_other_handshake(self->dtls.ssl, buffer, size)) {

        ov_interconnect_session_i_dtls_abandon(self);
        return ov_interconnect_session_media_io_ssl_external(self, buffer, size,
                                                             remote);
    }

    /* The DTLS cookie is bound to the address of the peer: a cookie is
     * only accepted from the address it was sent to. */
    if ((OV_DTLS_PASSIVE == self->dtls.type) && !finished &&
        !ov_dtls_set_peer(self->dtls.ssl, remote))
        goto error;

    /* Each datagram is read by the SSL before the next one is written.
     * Whatever is left was not read and will not be: it is dropped, the
     * BIO never holds more than one datagram. */
    if (0 < BIO_ctrl_pending(self->dtls.read))
        (void)BIO_reset(self->dtls.read);

    if (0 >= BIO_write(self->dtls.read, buffer, (int)size))
        goto error;

    if (!finished) {

        switch (self->dtls.type) {

        case OV_DTLS_PASSIVE: {
            bool was_unverified = self->dtls.passive_dtls13_unverified;
            if (handshake_passive_continue(self)) {
                if (was_unverified && self->dtls.ssl &&
                    !self->dtls.handshaked &&
                    (1 < self->dtls.passive_messages)) {
                    /* Peer advanced the DTLS 1.3 handshake with a valid
                     * subsequent flight: extend from HRR timeout to full
                     * passive handshake deadline. A datagram the SSL
                     * ignored (junk, the first ClientHello again) returns
                     * as well, and proves nothing: the deadline is kept. */
                    self->dtls.passive_dtls13_unverified = false;
                    self->dtls.deadline_usec =
                        ov_time_get_current_time_usecs() +
                        PASSIVE_HANDSHAKE_TIMEOUT_USEC;
                    if (!passive_timer_update(self)) {
                        ov_interconnect_session_i_dtls_abandon(self);
                        return false;
                    }
                }
            } else if (was_unverified &&
                       (!self->dtls.ssl || self->dtls.handshaked)) {
                /* A spoofed ClientHello previously parked the passive slot;
                 * retry immediately with this datagram so a real peer's
                 * ClientHello is not blocked for the timeout window. */
                return ov_interconnect_session_media_io_ssl_external(
                    self, buffer, size, remote);
            }
            break;
        }

        case OV_DTLS_ACTIVE:
            // self MAY be gone afterwards, @see handshake_completed
            perform_ssl_client_handshake(self);
            break;

        default:
            goto error;
        }

        return true;
    }

    /* Handshake done: nothing but alerts is expected, no application data
     * is sent over DTLS. */

    for (size_t i = 0; i < DTLS_RECORDS_PER_DATAGRAM_MAX; i++) {

        ERR_clear_error();

        int out = SSL_read(self->dtls.ssl, buf, OV_DTLS_SSL_BUFFER_SIZE);

        if (out > 0)
            continue;

        int err = SSL_get_error(self->dtls.ssl, out);

        // (without a reason: a bad record as well, for OpenSSL 3.1)
        if ((SSL_ERROR_SYSCALL == err) && (0 > out) && (0 == ERR_peek_error()))
            err = SSL_ERROR_SSL;

        switch (err) {

        case SSL_ERROR_ZERO_RETURN:
        case SSL_ERROR_SYSCALL:
            ERR_clear_error();
            dtls_closed(self);
            break;

        case SSL_ERROR_SSL:
            /* Drop malformed or unauthenticated post-handshake DTLS datagrams
             * without tearing down the active SRTP session (off-path UDP DoS
             * resilience; authenticated close_notify yields ZERO_RETURN).
             * OpenSSL may read nothing any more, what is left is dropped. */
            ERR_clear_error();
            (void)BIO_reset(self->dtls.read);
            ov_log_debug("Ignoring malformed post-handshake DTLS datagram");
            break;

        default:
            break;
        }

        break;
    }

    return true;

error:
    return false;
}
