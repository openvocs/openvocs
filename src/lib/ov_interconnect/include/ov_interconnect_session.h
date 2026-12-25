/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_interconnect_session.h
        @author         Töpfer, Markus

        @date           2026-01-15


        ------------------------------------------------------------------------
*/
#ifndef ov_interconnect_session_h
#define ov_interconnect_session_h

#include <ov_net/ov_socket.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Opaque handle representing a media session with a remote interconnect. */
typedef struct ov_interconnect_session ov_interconnect_session;

/*----------------------------------------------------------------------------*/

#include "ov_interconnect.h"

/*----------------------------------------------------------------------------*/

/** Loops of one session. A remote MAY announce each loop of the local
 * interconnect once, the limit is for whatever else it announces. */
#define OV_INTERCONNECT_SESSION_LOOPS_MAX 1024

/** SSRCs of the remote a session keeps as used after they were replaced,
 * until the next SRTP keys (see ov_interconnect_session_add). */
#define OV_INTERCONNECT_SESSION_RETIRED_SSRCS_MAX 4096

/*----------------------------------------------------------------------------*/

/** Configuration for creating an ov_interconnect_session. */
typedef struct {

    ov_interconnect *base; /**< Owning interconnect instance. */
    ov_event_loop *loop;   /**< Event loop for timers and I/O. */
    ov_dtls *dtls;         /**< DTLS context used for handshakes. */

    int signaling; /**< Signaling socket descriptor for this session. */

    ov_socket_configuration internal; /**< Internal interface configuration. */

    struct {

        char interface[OV_INTERCONNECT_INTERFACE_NAME_MAX]; /**< Remote name. */
        ov_socket_data signaling; /**< Remote signaling peer address. */
        ov_socket_data media;     /**< Remote media UDP endpoint address. */

    } remote; /**< Remote peer identification and endpoint addresses. */

    uint64_t reconnect_interval_usecs; /**< DTLS handshake retry interval (us). */
    uint64_t keepalive_trigger_usec;   /**< STUN keepalive interval (us),
                                          0: 30 seconds. */

    struct {

        /** Key of the MESSAGE-INTEGRITY of the keepalives, which both
         * instances agreed on within signaling. With length 0 there is
         * none (a remote which does not sign its keepalives): they are
         * neither signed nor verified. */
        uint8_t key[OV_INTERCONNECT_KEEPALIVE_KEY_SIZE];
        size_t length; /**< Bytes of key, 0 without one. */

    } keepalive; /**< Authentication of the STUN keepalives. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_interconnect_session_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      A session is the media connection to one remote interconnect: the
 *      DTLS handshake over the media socket of the base, the SRTP keys
 *      exported from it and the loops (SSRCs) exchanged with the remote.
 *
 *      All functions MUST be called from the thread of the event loop.
 *
 *      A session
 *
 *      (1) sends keepalives (STUN binding requests) to the media address
 *          of the remote, and asks its base to reset it when 4 of them
 *          (5 of a probe) were not answered (ov_interconnect_reset_session), which frees
 *          the session. With a key (config.keepalive) requests and
 *          responses have a MESSAGE-INTEGRITY: whatever comes without a
 *          valid one is neither answered nor counted as an answer,
 *
 *      (2) neither sends nor accepts media before its DTLS handshake is
 *          done and the certificate of the peer has the fingerprint of the
 *          remote, with or without encryption,
 *
 *      (3) drops its DTLS state and keys when the handshake fails or the
 *          peer closes DTLS. The active side starts a new handshake on
 *          its own, the passive side with the next ClientHello.
 *
 *      (4) asks its base to reset it when so many frames of the remote were
 *          lost that their SRTP rollover counter is not known any more
 *          (32768 frames, 11 minutes at 50 frames per second): no further
 *          frame would be accepted. Frames which are not authenticated by
 *          the keys of the session, how many ever, do not cause this.
 *
 *      ------------------------------------------------------------------------
 */

/**
 * @param config    base, loop and dtls are required and MUST outlive the
 *                  session. remote.media is the address datagrams are
 *                  sent to, a numeric host is expected.
 */
ov_interconnect_session *
ov_interconnect_session_create(ov_interconnect_session_config config);

/**
 * Unsets the timers, frees DTLS and SRTP state and clears the keys.
 * The owner MUST have removed the session from wherever it is found by its
 * media address or signaling socket.
 *
 * @returns NULL
 */
void *ov_interconnect_session_free(void *self);

/*
 *      ------------------------------------------------------------------------
 *
 *      IO FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 * Send a datagram to the media address of the remote, as it is.
 * Used by the DTLS of the session.
 *
 * @returns bytes sent, -1 on error
 */
int ov_interconnect_session_send(ov_interconnect_session *self,
                                 const uint8_t *buffer, size_t size);

/*----------------------------------------------------------------------------*/

/**
 * (S)RTP received from the media address of the remote.
 *
 * Frames received before the handshake is done, frames which fail the SRTP
 * check and frames of unknown SSRCs are dropped. A frame of a known SSRC
 * is unprotected within buffer, gets the SSRC of this session within the
 * local loop and is sent to the loop. With one session for the loop this is
 * the SSRC of the loop, each further session has one of its own.
 *
 * NOTE the session MAY be reset (freed) by its base from within this
 * function, it MUST NOT be used afterwards.
 *
 * @returns false if a parameter is missing, true otherwise - also for
 * frames dropped.
 */
bool ov_interconnect_session_media_io_external(ov_interconnect_session *self,
                                               uint8_t *buffer, size_t bytes,
                                               const ov_socket_data *remote);

/*----------------------------------------------------------------------------*/

/**
 * DTLS datagram received from the media address of the remote.
 *
 * For a session without handshake this is the start of the passive
 * handshake. With encryption enabled the fingerprint of the remote MUST be
 * set before (ov_interconnect_session_set_remote_fingerprint), otherwise
 * the datagram is dropped and nothing is answered.
 *
 * NOTE the active side tells the base when its handshake is done
 * (ov_interconnect_srtp_ready), from within this function.
 *
 * @returns false if a parameter is missing or the datagram was refused
 */
bool ov_interconnect_session_media_io_ssl_external(
    ov_interconnect_session *self, uint8_t *buffer, size_t bytes,
    const ov_socket_data *remote);

/*----------------------------------------------------------------------------*/

/**
 * Set the fingerprint of the DTLS certificate of the remote, as announced
 * in signaling ("sha-256 AB:CD:..", RFC 8122, as ov_dtls_get_fingerprint
 * returns it).
 *
 * The passive side asks the peer for its certificate if a fingerprint is
 * set, and the handshake fails unless the certificate has that fingerprint.
 * The chain of the certificate is not verified by the passive side.
 *
 * @returns false if fingerprint is NULL, empty or does not fit
 * (OV_DTLS_FINGERPRINT_MAX including the terminating zero). The fingerprint
 * set before is kept in that case.
 */
bool ov_interconnect_session_set_remote_fingerprint(
    ov_interconnect_session *self, const char *fingerprint);

/*----------------------------------------------------------------------------*/

/**
 * Start the DTLS handshake as client. The certificate of the DTLS config
 * is presented to the remote, the certificate of the remote MUST verify
 * with the verify locations of the DTLS config AND have the fingerprint
 * given. So an expired certificate of the remote, or one of a CA which is
 * not known here, is refused although its fingerprint was signaled: that
 * is wanted, whoever runs the signaling alone does not get the media. A
 * session which is set up goes on when the certificate expires, the next
 * handshake (after a reset, a reconnect, a restart) fails. (The passive
 * side compares the fingerprint only.)
 *
 * A handshake which fails is started again by the session.
 *
 * @param self          session instance
 * @param fingerprint   @see ov_interconnect_session_set_remote_fingerprint
 *
 * @returns false if the fingerprint was refused or the handshake could not
 * be started. In the latter case the session tries again on its own.
 */
bool ov_interconnect_session_handshake_active(ov_interconnect_session *self,
                                              const char *fingerprint);

/*----------------------------------------------------------------------------*/

/**
 * Forward a RTP frame of a local loop to the remote: with the SSRC of the
 * loop, payload type 100 and protected, if encryption is enabled. buffer
 * is not changed.
 *
 * Nothing is sent if the remote did not add the loop, if the frame is of the
 * mixer of another session (it contains the audio of this remote), before the handshake
 * is done, or if the frame is no RTP of at most OV_UDP_PAYLOAD_OCTETS.
 *
 * @returns false if a parameter is missing, true otherwise. Whether
 * something was sent is not reported, a failure to send to this remote
 * MUST NOT stop the caller from forwarding to other sessions.
 */
bool ov_interconnect_session_forward_loop_io(ov_interconnect_session *self,
                                             const ov_interconnect_loop *loop,
                                             uint8_t *buffer, size_t size);

/*
 *      ------------------------------------------------------------------------
 *
 *      DEFINITION FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 * Add a loop the remote announced with its SSRC. MAY be called before the
 * handshake is done.
 *
 * A loop added again replaces its SSRC (and SRTP stream). The SSRC replaced
 * is not accepted again (for any loop) as long as the SRTP keys are the same:
 * its stream would start with a new replay window, frames of it recorded
 * before would be accepted again.
 *
 * @returns false if ssrc_remote is 0, the SSRC of another loop of the
 * session, a SSRC replaced with the current keys or the SSRC of the local
 * loop, if the session has OV_INTERCONNECT_SESSION_LOOPS_MAX loops, or
 * if OV_INTERCONNECT_SESSION_RETIRED_SSRCS_MAX SSRCs were replaced with the
 * current keys.
 */
bool ov_interconnect_session_add(ov_interconnect_session *self,
                                 const char *name, uint32_t ssrc_remote);

/** Return the signaling socket descriptor of the session, or -1 on error. */
int ov_interconnect_session_get_signaling_socket(
    const ov_interconnect_session *self);

/** Return true if local loops have already been announced on this session. */
bool ov_interconnect_session_loops_added(const ov_interconnect_session *self);

/** Mark that local loops have been announced to the remote on this session. */
bool ov_interconnect_session_added_loops(ov_interconnect_session *self);

/** Return the remote media endpoint socket address of this session. */
ov_socket_data
ov_interconnect_session_get_media_remote(ov_interconnect_session *self);

/**
 * A keepalive was answered from the media address of the remote.
 */
bool ov_interconnect_session_set_keepalive_response(
    ov_interconnect_session *self);

/** Verify a STUN keepalive response transaction ID and reset missed count.
 * The response itself is to be checked before
 * (ov_interconnect_session_keepalive_verify). */
bool ov_interconnect_session_check_keepalive_response(
    ov_interconnect_session *self, const uint8_t *transaction_id, size_t len);

/**
 * Check a STUN message received from the media address of the remote.
 *
 * @returns true if the message has a valid MESSAGE-INTEGRITY of the key of
 * the session - or if the session has no key. Compared in constant time.
 */
bool ov_interconnect_session_keepalive_verify(
    const ov_interconnect_session *self, const uint8_t *buffer, size_t bytes);

/**
 * Append the MESSAGE-INTEGRITY of the key of the session to a STUN message.
 * Nothing is appended by a session without key.
 *
 * @param self      session of the key
 * @param buffer    start of the message
 * @param size      size of the buffer
 * @param start     end of the message within buffer, where the attribute
 *                  is written
 * @param next      end of the message afterwards
 */
bool ov_interconnect_session_keepalive_sign(
    const ov_interconnect_session *self, uint8_t *buffer, size_t size,
    uint8_t *start, uint8_t **next);

/**
 * Set the number of keepalives without response.
 */
bool ov_interconnect_session_set_keepalive_error(ov_interconnect_session *self,
                                                 int counter);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_interconnect_session_h */
