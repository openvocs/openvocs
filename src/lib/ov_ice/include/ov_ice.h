/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_ice.h
        @author         Markus Töpfer

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#ifndef ov_ice_h
#define ov_ice_h

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Opaque ICE engine handle. */
typedef struct ov_ice ov_ice;

#include "ov_ice_definitions.h"
#include "ov_ice_dtls_config.h"
#include "ov_ice_dtls_cookie.h"
#include "ov_ice_dtls_filter.h"

#include "ov_ice_state.h"

#include "ov_ice_base.h"
#include "ov_ice_candidate.h"
#include "ov_ice_pair.h"
#include "ov_ice_server.h"
#include "ov_ice_session.h"
#include "ov_ice_stream.h"

#include <ov_net/ov_event_loop.h>
#include <ov_sdp/ov_sdp.h>

/*----------------------------------------------------------------------------*/

/** Callback functions invoked by the ICE engine for session, stream, and candidate events. */
typedef struct ov_ice_callbacks {

    void *userdata; /**< Opaque user pointer passed to all callbacks. */

    struct {

        void (*drop)(void *userdata, const char *uuid);                     /**< Called when a session is dropped. */
        void (*state)(void *userdata, const char *uuid, ov_ice_state state); /**< Called when a session state changes. */

    } session; /**< Session lifecycle callbacks. */

    struct {

        void (*io)(void *userdata, const char *session_uuid, int stream_id,
                   uint8_t *buffer, size_t size); /**< Called when decrypted media data arrives on a stream. */

    } stream; /**< Stream I/O callbacks. */

    struct {

        bool (*new)(void *userdata, const char *session_uuid, const char *ufrag,
                    int stream_id, ov_ice_candidate candidate); /**< Called when a local candidate is gathered for trickling. */

        bool (*end_of_candidates)(void *userdata, const char *session_uuid,
                                  int stream_id); /**< Called when candidate gathering completes for a stream. */

    } candidates; /**< Trickle-ICE candidate callbacks. */

    /** For later versions, MUST be NULL. */
    void (*reserved[4])(void);
} ov_ice_callbacks;

/*----------------------------------------------------------------------------*/

/** Configuration parameters for creating an ov_ice instance. */
typedef struct ov_ice_config {

    ov_event_loop *loop; /**< Event loop used for timers and socket I/O. */

    ov_ice_dtls_config dtls; /**< DTLS and SRTP configuration. */

    struct {

        uint64_t transaction_lifetime_usecs; /**< Lifetime of pending STUN/TURN transactions in microseconds. The gathering of a candidate at a STUN/TURN server ends after this time at the latest. */
        bool deny_private_candidates;        /**< Reject remote ICE candidates pointing to loopback, RFC 1918, link-local, CGNAT, or ULA addresses. */

        struct {

            uint64_t connectivity_pace_usecs; /**< Pacing interval between STUN connectivity checks in microseconds, at least OV_ICE_CONNECTIVITY_PACE_MIN_USECS. */
            uint64_t session_timeout_usecs;   /**< Time a session has to be completed (ICE and DTLS), in microseconds: it is dropped then. A session which is completed has no such limit. */
            uint64_t keepalive_usecs;         /**< STUN keepalive interval in microseconds. */

        } stun; /**< STUN timing limits. */

    } limits; /**< Timing and resource limits. */

    ov_ice_callbacks callbacks; /**< Event callbacks invoked by the ICE engine. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_ice_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a new ov_ice instance from the given configuration. */
ov_ice *ov_ice_create(ov_ice_config *config);

/** Init libsrtp, once for the process: a second srtp_init fails. To be used by
 * whoever uses SRTP next to ov_ice (which calls it itself). */
bool ov_ice_init_srtp(void);

/** Cast a generic pointer to ov_ice after verifying magic bytes. */
ov_ice *ov_ice_cast(const void *data);
/**
 * Free an ov_ice instance and all associated resources.
 *
 * MUST NOT be called from within a callback of this ICE (ov_ice_callbacks)
 * or of the IO of one of its sockets: the code which called the callback
 * uses the instance after it returned. Such a call is refused, logged, and
 * returns self unchanged; free the instance after the callback returned
 * (e.g. out of a timer). Sessions may be dropped within a callback
 * (ov_ice_drop_session drops them once the callback returned).
 *
 * @returns NULL if freed, self if refused
 */
ov_ice *ov_ice_free(ov_ice *self);

/*
 *      ------------------------------------------------------------------------
 *
 *      CONFIG FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Parse an ov_ice_config structure from a JSON value. */
ov_ice_config ov_ice_config_from_value(const ov_value *input);

/**
 *      Set a port range to be used within ov_ice gathering.
 *
 *      @param self ICE instance to configure
 *      @param min  first port of the range, 0 for any free port (max is
 *                  not used then)
 *      @param max  last port of the range, it is part of the range:
 *                  min == max is exactly one port
 *
 *      @return false for max < min or max > 65535, the range set before
 *      is kept
 */
bool ov_ice_set_port_range(ov_ice *self, uint32_t min, uint32_t max);

/**
 *      Set a server to be used while gathering candidates.
 */
bool ov_ice_add_server(ov_ice *self, ov_ice_server server);

/**
 *      Replace the credentials of a TURN server added before, e.g. a TURN
 *      REST credential which is about to expire.
 *
 *      The server is the one with the same host, port and socket type.
 *      The old password is wiped. Candidates gathered before keep a copy
 *      of the old credentials: only gatherings started afterwards use the
 *      new ones. Call it in the thread of the event loop of the ICE core.
 *
 *      @param self   ICE instance
 *      @param server host, port, socket type and the new auth.user and
 *                    auth.pass; type must be OV_ICE_TURN_SERVER
 *
 *      @return false if there is no such TURN server or the credentials
 *      are empty: nothing is changed then
 */
bool ov_ice_update_server_auth(ov_ice *self, ov_ice_server server);

/**
 *      Add an interface to be used for ICE gathering,
 *      not required if autodiscovery is set.
 */
bool ov_ice_add_interface(ov_ice *self, const char *host);
/** Enable or disable automatic discovery of local network interfaces. */
bool ov_ice_set_autodiscovery(ov_ice *self, bool on);

/**
 *      Set some debug flags.
 */
bool ov_ice_set_debug_stun(ov_ice *self, bool on);
/** Enable or disable ICE debug logging. */
bool ov_ice_set_debug_ice(ov_ice *self, bool on);
/** Enable or disable DTLS debug logging. */
bool ov_ice_set_debug_dtls(ov_ice *self, bool on);

/*
 *      ------------------------------------------------------------------------
 *
 *      EXTERNAL USE FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 *      Create a session as offer, SDP parameters of ICE will be set during the
 *      process.
 *
 *      The SDP is changed in place and persisted (ov_sdp_session_persist):
 *      strings parsed of it before (pointers into its old buffer) are not
 *      valid after the call. A call which fails leaves no reference to
 *      memory of the session within the SDP.
 *
 *      @returns new session uuid, memory of the session: valid until the
 *      session is dropped, copy it to keep it
 */
const char *ov_ice_create_session_offer(ov_ice *self, ov_sdp_session *sdp);

/**
 *      Create a session as answer, SDP parameters of ICE will be set during the
 *      process.
 *
 *      The offer is changed into the answer in place and persisted
 *      (ov_sdp_session_persist): its name (the session uuid), credentials and
 *      candidates are copies within the buffer of the SDP, not borrowed of
 *      the session, so the answer may outlive the session. Strings parsed of
 *      the offer before (pointers into its old buffer) are not valid after
 *      the call. A call which fails leaves no reference to memory of the
 *      session within the SDP.
 *
 *      @returns new session uuid, memory of the session: valid until the
 *      session is dropped, copy it to keep it
 */
const char *ov_ice_create_session_answer(ov_ice *self, ov_sdp_session *sdp);

/** Process a remote SDP answer for an existing ICE session. */
bool ov_ice_session_process_answer(ov_ice *self, const char *session_id,
                                   const ov_sdp_session *sdp);

/** Drop and destroy an ICE session by UUID. */
bool ov_ice_drop_session(ov_ice *self, const char *uuid);

/** Add a remote ICE candidate to a stream of a session. */
bool ov_ice_add_candidate(ov_ice *self, const char *session_uuid,
                          const int stream_id,
                          const ov_ice_candidate *candidate);

/** Signal end-of-candidates for a stream of a session. */
bool ov_ice_add_end_of_candidates(ov_ice *self, const char *session_uuid,
                                  const int stream_id);

/** Get the local SSRC assigned to a stream of a session. */
uint32_t ov_ice_get_stream_ssrc(ov_ice *self, const char *session_uuid,
                                const int stream_id);

/** Send media data over a stream of a session. */
ssize_t ov_ice_stream_send(ov_ice *self, const char *session_uuid,
                           const int stream_id, uint8_t *buffer, size_t size);

/*
 *      ------------------------------------------------------------------------
 *
 *      INTERNAL USE FUNCTIONS
 *
 *      the following functions are defined for internal use within ov_ice.
 *
 *      ------------------------------------------------------------------------
 */

/** Return the event loop associated with this ICE instance. */
ov_event_loop *ov_ice_get_event_loop(const ov_ice *self);
/** Return the local DTLS certificate fingerprint string. */
const char *ov_ice_get_fingerprint(const ov_ice *self);
/** Return the server-side OpenSSL DTLS context. */
SSL_CTX *ov_ice_get_dtls_ctx(const ov_ice *self);
/** Return the client-side OpenSSL DTLS context. */
SSL_CTX *ov_ice_get_dtls_client_ctx(const ov_ice *self);
/** Return the DTLS cookie store used for stateless cookie verification. */
ov_ice_dtls_cookie_store *ov_ice_get_dtls_cookies(const ov_ice *self);
/** Return the number of configured local network interfaces. */
int ov_ice_get_interfaces(const ov_ice *self);
/** Return a copy of the active ICE configuration. */
ov_ice_config ov_ice_get_config(const ov_ice *self);

/** Start candidate gathering on all configured interfaces for a stream. */
bool ov_ice_gather_candidates(ov_ice *self, ov_ice_stream *stream);

/** Return whether STUN debug logging is enabled. */
bool ov_ice_debug_stun(const ov_ice *self);
/** Return whether ICE debug logging is enabled. */
bool ov_ice_debug_ice(const ov_ice *self);
/** Return whether DTLS debug logging is enabled. */
bool ov_ice_debug_dtls(const ov_ice *self);

/** Remove a pending transaction by its transaction ID. */
bool ov_ice_transaction_unset(ov_ice *self, const uint8_t *transaction_id);

/** Generate and register a new STUN/TURN transaction ID mapped to userdata.
 *
 *  The oldest transaction goes if there is no room left (65536 of all, 128 of
 *  one userdata): its answer is ignored then, as a late one is.
 *
 *  @returns false without memory or random numbers only (or for wrong
 *  arguments) */
bool ov_ice_transaction_create(ov_ice *self, uint8_t *buffer, size_t size,
                               void *userdata);

/** Retrieve and remove userdata associated with a transaction ID. */
void *ov_ice_transaction_get(ov_ice *self, const uint8_t *transaction_id);

/**
    Data of a transaction, the transaction is kept (see
    ov_ice_transaction_get, which drops it). A response is checked before its
    transaction is dropped: a forged response used it up and the response of
    the peer was ignored.
*/
void *ov_ice_transaction_peek(ov_ice *self, const uint8_t *transaction_id);

/**
 *  Drop all transactions of `userdata`: to be called before whatever was
 *  given to ov_ice_transaction_create is freed.
 */
bool ov_ice_transaction_drop(ov_ice *self, const void *userdata);

/**
 *  Enclose whatever calls out of the ICE core or processes the IO of a
 *  session: while it runs ov_ice_drop_session does not free the session,
 *  but drops it once the loop is back.
 */
void ov_ice_callback_enter(ov_ice *self);
/** Leave a protected callback/I/O section opened by ov_ice_callback_enter. */
void ov_ice_callback_leave(ov_ice *self);

/** Invoke the configured session state change callback. */
void ov_ice_session_state_callback(ov_ice *self, const char *session_uuid,
                                   ov_ice_state state);

/** Invoke the configured stream I/O callback with decrypted media data. */
void ov_ice_stream_io_callback(ov_ice *self, const char *session_uuid,
                               int stream_id, uint8_t *buffer, size_t size);

/** Invoke the configured session drop callback. */
bool ov_ice_session_drop_callback(ov_ice *self, const char *session_uuid);

/** Invoke the configured trickle-ICE new candidate callback. */
bool ov_ice_trickle_candidate(ov_ice *self, const char *session_uuid,
                              const char *ufrag, int stream_id,
                              const ov_ice_candidate *candidate);

/** Invoke the configured trickle-ICE end-of-candidates callback. */
bool ov_ice_trickle_end_of_candidates(ov_ice *self, const char *session_uuid,
                                      int stream_id);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_h */
