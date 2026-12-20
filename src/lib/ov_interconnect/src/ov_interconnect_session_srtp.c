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
        @file           ov_interconnect_session_srtp.c
        @author         Töpfer, Markus

        @date           2026-01-15

        X509 fingerprint verification and SRTP keying, policies and streams.

        ------------------------------------------------------------------------
*/
#include "ov_interconnect_session_internal.h"
#include <ov_ice/ov_ice_stream.h>
#include <ov_encryption/ov_dtls.h>

/* SRTP key export is consolidated in ov_encryption/ov_dtls.h */

/*
 *      ------------------------------------------------------------------------
 *
 *      #FINGERPRINT
 *
 *      ------------------------------------------------------------------------
 */

bool ov_interconnect_session_set_remote_fingerprint(
    ov_interconnect_session *self, const char *fingerprint) {

    if (!self || !fingerprint)
        return false;

    size_t len = strnlen(fingerprint, OV_DTLS_FINGERPRINT_MAX);

    // terminated within the storage, and not empty
    if ((0 == len) || (len >= OV_DTLS_FINGERPRINT_MAX))
        return false;

    memset(self->remote.fingerprint, 0, OV_DTLS_FINGERPRINT_MAX);
    memcpy(self->remote.fingerprint, fingerprint, len);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool has_remote_fingerprint(const ov_interconnect_session *self,
                                   const X509 *cert) {

    if (!self || !cert || (0 == self->remote.fingerprint[0]))
        return false;

    return ov_dtls_verify_peer_fingerprint(cert, self->remote.fingerprint);
}

/*----------------------------------------------------------------------------*/

/* Verify callback of both roles, the session is the app data of the SSL.
 *
 * The certificate of the peer MUST have the fingerprint signaled. A
 * handshake with another certificate fails here, i.e. before the peer is
 * done with its handshake.
 *
 * The chain is verified by the active side only (verify locations of the
 * DTLS config), the passive side accepts any chain: the DTLS config of a
 * server never needed verify locations, and the fingerprint is what binds
 * the certificate to the remote of the signaling connection.
 *
 * NOTE openssl is not required to call this for the certificate of the
 * peer if the chain is broken, @see ov_interconnect_session_i_check_peer for the check which counts.
 */
int ov_interconnect_session_i_verify_peer(int preverify_ok, X509_STORE_CTX *ctx) {

    if (!ctx)
        return 0;

    SSL *ssl =
        X509_STORE_CTX_get_ex_data(ctx, SSL_get_ex_data_X509_STORE_CTX_idx());

    ov_interconnect_session *self = ssl ? SSL_get_app_data(ssl) : NULL;

    if (!self)
        return 0;

    if ((0 == X509_STORE_CTX_get_error_depth(ctx)) &&
        !has_remote_fingerprint(self, X509_STORE_CTX_get_current_cert(ctx))) {

        ov_log_error("Session %s fingerprint of peer certificate is not "
                     "the one signaled",
                     self->id);

        X509_STORE_CTX_set_error(ctx, X509_V_ERR_APPLICATION_VERIFICATION);
        return 0;
    }

    if (OV_DTLS_PASSIVE == self->dtls.type)
        return 1;

    return preverify_ok;
}

/*----------------------------------------------------------------------------*/

/* Is the peer of the finished handshake the one signaling announced?
 * @see ov_interconnect_session_i_verify_peer for what is verified.
 *
 * The passive side did not check anything: whoever was able to send from,
 * and to receive at, the media address signaled got the SRTP keys. */
bool ov_interconnect_session_i_check_peer(ov_interconnect_session *self) {

    X509 *cert = NULL;

    if (!self || !self->dtls.ssl)
        goto error;

    if (0 == self->remote.fingerprint[0]) {

        /* Without encryption the handshake of a peer which announced no
         * fingerprint is accepted as before, there is nothing to keep
         * secret. With encryption such a handshake is not even started
         * (handshake_passive). */

        if ((OV_DTLS_PASSIVE == self->dtls.type) &&
            !ov_interconnect_session_i_base.is_encrypted(self->config.base))
            return true;

        ov_log_error("Session %s no fingerprint of the remote", self->id);
        goto error;
    }

    cert = SSL_get_peer_certificate(self->dtls.ssl);
    if (!cert) {

        ov_log_error("Session %s peer without certificate", self->id);
        goto error;
    }

    if ((OV_DTLS_ACTIVE == self->dtls.type) &&
        (X509_V_OK != SSL_get_verify_result(self->dtls.ssl))) {

        ov_log_error("Session %s verify of peer certificate failed", self->id);
        goto error;
    }

    if (!has_remote_fingerprint(self, cert)) {

        ov_log_error("Session %s fingerprint of peer certificate is not "
                     "the one signaled",
                     self->id);
        goto error;
    }

    X509_free(cert);
    return true;
error:
    if (cert)
        X509_free(cert);
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #SRTP FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

bool ov_interconnect_session_i_srtp_has_stream(srtp_t srtp_session, uint32_t ssrc) {

    uint32_t roc = 0;

    if (!srtp_session)
        return false;

    return (srtp_err_status_ok == srtp_get_stream_roc(srtp_session, ssrc, &roc));
}

/*----------------------------------------------------------------------------*/

/* Add the stream of a SSRC, once. libsrtp adds a second stream for a SSRC
 * without complaint, and a stream sent which starts again reuses the key
 * stream of the packets sent so far. */
static bool srtp_add_stream_once(srtp_t srtp_session, srtp_policy_t *policy,
                                 uint8_t *key, uint32_t ssrc) {

    if (!srtp_session || !policy || !key || !ssrc)
        return false;

    if (ov_interconnect_session_i_srtp_has_stream(srtp_session, ssrc))
        return true;

    policy->ssrc.type = ssrc_specific;
    policy->ssrc.value = ssrc;
    policy->key = key;
    policy->next = NULL;

    return (srtp_err_status_ok == srtp_add_stream(srtp_session, policy));
}

/*----------------------------------------------------------------------------*/

/* Streams of a loop: the one received with the SSRC of the remote, and the
 * one sent with the SSRC of the local loop. */
bool ov_interconnect_session_i_srtp_add_loop_streams(ov_interconnect_session *self,
                                  const char *name, uint32_t remote_ssrc) {

    if (!self || !name || !self->srtp.in.session || !self->srtp.out.session)
        return false;

    const ov_interconnect_loop *loop = ov_interconnect_session_i_base.get_loop(self->config.base, name);

    // not a loop of this interconnect: nothing to send or to receive
    if (!loop)
        return true;

    uint32_t local_ssrc = ov_interconnect_session_i_base.loop_ssrc(loop);
    if (0 == local_ssrc)
        return true;

    bool result = true;

    if (!srtp_add_stream_once(self->srtp.in.session, &self->srtp.in.policy,
                              self->srtp.in.key, remote_ssrc)) {

        ov_log_error("SRTP %s failed to add stream of remote", name);
        result = false;
    }

    if (!srtp_add_stream_once(self->srtp.out.session, &self->srtp.out.policy,
                              self->srtp.out.key, local_ssrc)) {

        ov_log_error("SRTP %s failed to add stream of loop", name);
        result = false;
    }

    return result;
}

/*----------------------------------------------------------------------------*/

static bool add_srtp_stream(const void *key, void *val, void *data) {

    if (!key)
        return true;

    uint32_t remote_ssrc = (uint32_t)(intptr_t)key;
    const char *name = (const char *)val;
    ov_interconnect_session *self = (ov_interconnect_session *)(data);

    if (!self || !name)
        return false;

    // one loop without streams is no reason to drop the other ones
    ov_interconnect_session_i_srtp_add_loop_streams(self, name, remote_ssrc);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_session_i_prepare_streams(ov_interconnect_session *session) {

    if (!session)
        goto error;

    if (!session->srtp.in.session || !session->srtp.out.session)
        goto error;

    /* Step 1 - prepare policy */

    if (!session->srtp.profile)
        goto error;

    /* A profile without policy is an error: the session was "ready"
     * without any stream, whatever profile was configured. */

    if (!ov_ice_srtp_policy_from_profile(session->srtp.profile,
                                         &session->srtp.in.policy.rtp,
                                         &session->srtp.in.policy.rtcp) ||
        !ov_ice_srtp_policy_from_profile(session->srtp.profile,
                                         &session->srtp.out.policy.rtp,
                                         &session->srtp.out.policy.rtcp)) {

        ov_log_error("SRTP profile %s not supported", session->srtp.profile);
        goto error;
    }

    /* Step 2 - prepare keys */

    if ((session->srtp.key_len + session->srtp.salt_len) > OV_DTLS_KEY_MAX)
        goto error;

    memset(session->srtp.in.key, 0x00, OV_DTLS_KEY_MAX);
    memset(session->srtp.out.key, 0x00, OV_DTLS_KEY_MAX);

    switch (session->dtls.type) {

    case OV_DTLS_ACTIVE:

        /* We are the client: we receive what is protected with the key of
         * the server and send with the key of the client. */

        memcpy(session->srtp.in.key, session->srtp.server.key,
               session->srtp.key_len);

        memcpy(session->srtp.out.key, session->srtp.client.key,
               session->srtp.key_len);

        srtp_append_salt_to_key(session->srtp.in.key, session->srtp.key_len,
                                session->srtp.server.salt,
                                session->srtp.salt_len);

        srtp_append_salt_to_key(session->srtp.out.key, session->srtp.key_len,
                                session->srtp.client.salt,
                                session->srtp.salt_len);

        break;

    case OV_DTLS_PASSIVE:

        /* We are the server: we receive what is protected with the key of
         * the client and send with the key of the server. */

        memcpy(session->srtp.in.key, session->srtp.client.key,
               session->srtp.key_len);

        memcpy(session->srtp.out.key, session->srtp.server.key,
               session->srtp.key_len);

        srtp_append_salt_to_key(session->srtp.in.key, session->srtp.key_len,
                                session->srtp.client.salt,
                                session->srtp.salt_len);

        srtp_append_salt_to_key(session->srtp.out.key, session->srtp.key_len,
                                session->srtp.server.salt,
                                session->srtp.salt_len);

        break;

    default:
        goto error;
    }

    /* Step 3 prepare streams */

    if (!ov_dict_for_each(session->ssrcs, session, add_srtp_stream))
        goto error;

    return true;
error:
    return false;
}

/*---------------------------------------------------------------------------*/

const char *ov_interconnect_session_i_get_srtp_keys(ov_interconnect_session *self,
                                         uint32_t *key_len, uint32_t *salt_len,
                                         uint8_t *server_key,
                                         uint8_t *server_salt,
                                         uint8_t *client_key,
                                         uint8_t *client_salt) {

    if (!self)
        return NULL;

    return ov_dtls_export_srtp_keys(self->dtls.ssl, key_len, salt_len,
                                    server_key, server_salt, client_key,
                                    client_salt);
}
