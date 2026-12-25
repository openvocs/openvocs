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
        @file           ov_ice_proxy_generic.h
        @author         Markus Toepfer

        @date           2024-07-26


        ------------------------------------------------------------------------
*/
#ifndef ov_ice_proxy_generic_h
#define ov_ice_proxy_generic_h

#include <ov_net/ov_event_loop.h>
#include <ov_value/ov_value.h>
#include <ov_sdp/ov_sdp.h>
#include <ov_net/ov_socket.h>

#include <ov_ice/ov_ice_candidate.h>
#include <ov_ice/ov_ice_state.h>

#include "ov_ice_proxy_generic_dtls_config.h"
#include "ov_ice_proxy_generic_dtls_cookie.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#define OV_ICE_PROXY_GENERIC_MAGIC_BYTES 0x01ce /**< Magic bytes identifying an ov_ice_proxy_generic instance. */

#define OV_ICE_PROXY_GENERIC_TURN_USERNAME_MAX 255 /**< Maximum byte length of TURN username. */
#define OV_ICE_PROXY_GENERIC_TURN_PASSWORD_MAX 255 /**< Maximum byte length of TURN password. */

/*----------------------------------------------------------------------------*/

/** Lifecycle state of a generic ICE proxy session. */
typedef enum {

    OV_ICE_PROXY_GENERIC_ERROR = -1,    /**< Unrecoverable error state. */
    OV_ICE_PROXY_GENERIC_INIT = 0,      /**< Session initialized, not yet running. */
    OV_ICE_PROXY_GENERIC_RUNNING = 1,   /**< ICE connectivity checks or handshake in progress. */
    OV_ICE_PROXY_GENERIC_COMPLETED = 2, /**< ICE and DTLS-SRTP completed successfully. */
    OV_ICE_PROXY_GENERIC_FAILED = 3     /**< ICE connectivity or handshake failed. */

} ov_ice_proxy_generic_state;

/*----------------------------------------------------------------------------*/

/** Configuration for a generic ICE proxy implementation. */
typedef struct ov_ice_proxy_generic_config {

    ov_event_loop *loop; /**< Event loop driving proxy sockets and timers. */

    ov_socket_configuration external; /**< External socket configuration facing remote ICE peers. */

    /** Settings used only by the dynamic ICE proxy (ignored by multiplexing proxy). */
    struct {

        /** Ephemeral UDP port range for dynamic ICE sockets. */
        struct {

            uint32_t min; /**< Lower bound of the dynamic port range. */
            uint32_t max; /**< Upper bound of the dynamic port range. */

        } ports; /**< Ephemeral UDP port range for dynamic ICE sockets. */

        /** STUN server settings for server-reflexive candidate gathering. */
        struct {

            ov_socket_configuration server; /**< STUN server socket configuration. */

        } stun; /**< STUN server settings for server-reflexive candidate gathering. */

        /** TURN relay server settings and credentials. */
        struct {

            ov_socket_configuration server; /**< TURN server socket configuration. */
            char username[OV_ICE_PROXY_GENERIC_TURN_USERNAME_MAX]; /**< TURN authentication username. */
            char password[OV_ICE_PROXY_GENERIC_TURN_PASSWORD_MAX]; /**< TURN authentication password. */

        } turn; /**< TURN relay server settings and credentials. */

    } dynamic; /**< Settings used only by the dynamic ICE proxy. */

    /** Protocol, limit, and timeout parameters. */
    struct {

        ov_ice_proxy_generic_dtls_config dtls; /**< DTLS and SRTP configuration. */

        /** Transaction and resource limits. */
        struct {

            uint64_t transaction_lifetime_usecs; /**< Maximum STUN transaction lifetime in microseconds. */
            bool deny_private_candidates;        /**< Reject remote ICE candidates pointing to private/loopback/link-local addresses. */
            bool allow_plain_stun;               /**< Answer unauthenticated non-ICE STUN binding requests (disabled by default). */

        } limits; /**< Transaction and resource limits. */

        /** Protocol timeout settings. */
        struct {

            /** STUN/ICE timing intervals. */
            struct {

                uint64_t connectivity_pace_usecs; /**< Pacing interval between STUN connectivity checks in microseconds. */
                uint64_t session_timeout_usecs;   /**< Time a session has to be completed (ICE and DTLS), in microseconds: it is dropped then. A session which is completed has no such limit. */
                uint64_t keepalive_usecs;         /**< STUN keepalive interval in microseconds. */

            } stun; /**< STUN/ICE timing intervals. */

        } timeouts; /**< Protocol timeout settings. */

    } config; /**< Protocol, limit, and timeout parameters. */

    /** Callbacks invoked by the ICE proxy on session, stream, and candidate events. */
    struct {

        void *userdata; /**< Opaque userdata pointer passed to all callbacks. */

        /** Session lifecycle callbacks. */
        struct {

            /** Invoked when a session is dropped by the proxy. */
            void (*drop)(void *userdata, const char *uuid);
            /** Invoked when a session transitions to a new ICE state. */
            void (*state)(void *userdata, const char *uuid,
                          ov_ice_proxy_generic_state state);

        } session; /**< Session lifecycle callbacks. */

        /** Media stream I/O callbacks. */
        struct {

            /** Invoked when decrypted RTP/media data arrives on a stream. */
            void (*io)(void *userdata, const char *session_id, int stream_id,
                       uint8_t *buffer, size_t size);

        } stream; /**< Media stream I/O callbacks. */

        /** ICE candidate trickling callbacks. */
        struct {

            /** Invoked to emit a newly gathered local ICE candidate to signaling. */
            bool (*send)(void *userdata, ov_value *out);
            /** Invoked when local candidate gathering completes for a session. */
            void (*end_of_candidates)(void *userdata, const char *session_id);

        } candidate; /**< ICE candidate trickling callbacks. */

    } callbacks; /**< Callbacks invoked by the ICE proxy. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_ice_proxy_generic_config;

/*----------------------------------------------------------------------------*/

/** Generic ICE proxy interface type. */
typedef struct ov_ice_proxy_generic ov_ice_proxy_generic;

/** Polymorphic base structure for ICE proxy implementations (dynamic or multiplexing). */
struct ov_ice_proxy_generic {

    uint16_t magic_bytes; /**< Magic bytes (OV_ICE_PROXY_GENERIC_MAGIC_BYTES) for runtime type checking. */
    uint16_t type;        /**< Concrete proxy implementation type identifier. */

    ov_ice_proxy_generic_config config; /**< Active proxy configuration. */

    /** Implementation-specific destructor freeing the proxy instance. */
    ov_ice_proxy_generic *(*free)(ov_ice_proxy_generic *self);

    /** Virtual session management operations. */
    struct {

        /** Create an ICE session from an SDP template and return its session UUID. */
        const char *(*create)(ov_ice_proxy_generic *self, ov_sdp_session *sdp);

        /** Drop and clean up the session identified by session_id. */
        bool (*drop)(ov_ice_proxy_generic *self, const char *session_id);

        /** Apply a remote SDP update/answer to an existing session. */
        bool (*update)(ov_ice_proxy_generic *self, const char *session_id,
                       const ov_sdp_session *sdp);

    } session; /**< Virtual session management operations. */

    /** Virtual stream candidate and media transport operations. */
    struct {

        /** Feed a remote trickle ICE candidate into a session stream. */
        bool (*candidate_in)(ov_ice_proxy_generic *self, const char *session_id,
                             uint32_t stream_id,
                             const ov_ice_candidate *candidate);

        /** Notify a session stream that the remote peer finished sending candidates. */
        bool (*end_of_candidates_in)(ov_ice_proxy_generic *self,
                                     const char *session_id,
                                     uint32_t stream_id);

        /** Query the local SSRC associated with a session stream, 0 for
         * none (unknown session or stream). */
        uint32_t (*get_ssrc)(ov_ice_proxy_generic *self, const char *session_id,
                             uint32_t stream_id);

        /** Encrypt and send an RTP/media packet over the specified session stream. */
        ssize_t (*send)(ov_ice_proxy_generic *self, const char *session_id,
                        uint32_t stream_id, uint8_t *buffer, size_t size);

    } stream; /**< Virtual stream candidate and media transport operations. */

    /** For later versions, MUST be NULL. */
    void (*reserved[4])(void);
};

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Parse an ov_ice_proxy_generic_config from an ov_value configuration object. */
ov_ice_proxy_generic_config
ov_ice_proxy_generic_config_from_value(const ov_value *input);

/*----------------------------------------------------------------------------*/

/** Free a generic ICE proxy instance via its virtual destructor. */
ov_ice_proxy_generic *ov_ice_proxy_generic_free(ov_ice_proxy_generic *self);

/*----------------------------------------------------------------------------*/

/** Safely cast an opaque pointer to ov_ice_proxy_generic. */
ov_ice_proxy_generic *ov_ice_proxy_generic_cast(const void *data);

/*----------------------------------------------------------------------------*/

/** Create a new ICE session on the proxy and return its session UUID. */
const char *ov_ice_proxy_generic_create_session(ov_ice_proxy_generic *self,
                                                ov_sdp_session *sdp);

/*----------------------------------------------------------------------------*/

/** Drop an existing ICE session identified by session_id. */
bool ov_ice_proxy_generic_drop_session(ov_ice_proxy_generic *self,
                                       const char *session_id);

/*----------------------------------------------------------------------------*/

/** Update an existing ICE session with a remote SDP description.
 *
 * The fingerprint counts for associations which are not verified yet: an answer
 * with another one does not end the association which is in use. A peer which
 * starts anew (another certificate, or DTLS again from the same address and
 * port) needs a new session. */
bool ov_ice_proxy_generic_update_session(ov_ice_proxy_generic *self,
                                         const char *session_id,
                                         const ov_sdp_session *sdp);

/*----------------------------------------------------------------------------*/

/** Pass an incoming remote ICE candidate to the specified session stream. */
bool ov_ice_proxy_generic_stream_candidate_in(
    ov_ice_proxy_generic *self, const char *session_id, uint32_t stream_id,
    const ov_ice_candidate *candidate);

/*----------------------------------------------------------------------------*/

/** Signal end-of-candidates for the specified session stream. */
bool ov_ice_proxy_generic_stream_end_of_candidates_in(
    ov_ice_proxy_generic *self, const char *session_id, uint32_t stream_id);

/*----------------------------------------------------------------------------*/

/** Return the SSRC assigned to the specified session stream, 0 for none
 * (unknown session or stream). */
uint32_t ov_ice_proxy_generic_stream_get_ssrc(ov_ice_proxy_generic *self,
                                              const char *session_id,
                                              uint32_t stream_id);

/*----------------------------------------------------------------------------*/

/** Send a media buffer over the specified session stream. */
ssize_t ov_ice_proxy_generic_stream_send(ov_ice_proxy_generic *self,
                                         const char *session_id,
                                         uint32_t stream_id, uint8_t *buffer,
                                         size_t size);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_proxy_generic_h */
