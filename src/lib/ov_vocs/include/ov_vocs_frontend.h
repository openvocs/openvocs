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
        @file           ov_vocs_frontend.h
        @author         Markus Töpfer
        @date           2026-12-13

        ov_vocs_frontend is the manager of ICE proxies, the other side of
        ov_ice_proxy_vocs_app. Any number of proxies connect to its socket,
        log in with the password of the frontend (broker_login) and register.
        Each session is created at the proxy with the fewest sessions, and
        stays there.

        The functions are the ones of ov_ice_proxy_vocs, with two differences
        as the proxy is somewhere else:

            -   Each request has a uuid of the caller. If the function returns
                true, the request is answered exactly once with this uuid:
                callback.session.created for a session to create,
                callback.response for all others. The answer may be an error
                of the proxy, a timeout, or the loss of the proxy. If the
                function returns false there will be no answer.

            -   A proxy may be lost. Its sessions are lost with it, each one
                is told with callback.session.closed.

        Threads: the messages of the proxies are processed by the worker
        threads of ov_app.

            -   The session functions and the counters may be called by any
                thread, also within the callbacks.
            -   create and free are to be called by the thread of the event
                loop, free not within a callback. No other thread may use the
                frontend any more when it is freed.
            -   The callbacks are called by the workers, and by the thread of
                the event loop (timeouts, loss of a proxy): several at once.
                Data they share is to be locked by the callback. None of them
                is called within a function of the frontend, and none with a
                lock of the frontend held.
            -   What a proxy tells is processed in the order it was sent, one
                callback after the other: registered, created, whatever
                follows for the session, closed, and lost. Only the timeout of
                a request may come in between.
            -   The answer to a request may come before the function which
                sent it has returned.

        ------------------------------------------------------------------------
*/
#ifndef ov_vocs_frontend_h
#define ov_vocs_frontend_h

#include <ov_base/ov_result.h>
#include <ov_loop/ov_mc_loop_data.h>
#include <ov_ice/ov_ice_candidate.h>
#include <ov_ice_proxy/ov_ice_proxy_vocs_stream_forward.h>
#include <ov_io/ov_io.h>
#include <ov_net/ov_event_loop.h>
#include <ov_value/ov_value.h>

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Opaque frontend instance. */
typedef struct ov_vocs_frontend ov_vocs_frontend;

/*----------------------------------------------------------------------------*/

/** Session created, the strings are valid during the callback only.
 * Allocated by the library only: members are
 * appended in later versions. */
typedef struct ov_vocs_frontend_session {

    const char *id;    /**< Id of the session, for all further requests. */
    const char *proxy; /**< Id of the proxy of the session. */
    const char *sdp;   /**< SDP offer of the proxy for the client. */

    /** Internal socket and SSRC of the session: RTP sent to the socket is
     * forwarded to the client. */
    ov_ice_proxy_vocs_stream_forward_data stream;

} ov_vocs_frontend_session;

/** Request answered by callback.response. */
typedef enum {

    OV_VOCS_FRONTEND_DROP_SESSION,
    OV_VOCS_FRONTEND_UPDATE_ANSWER,
    OV_VOCS_FRONTEND_CANDIDATE,
    OV_VOCS_FRONTEND_END_OF_CANDIDATES,
    OV_VOCS_FRONTEND_TALK

} ov_vocs_frontend_request;

/** Why a session is gone. */
typedef enum {

    OV_VOCS_FRONTEND_CLOSED_DROPPED,   /**< ov_vocs_frontend_drop_session. */
    OV_VOCS_FRONTEND_CLOSED_FAILED,    /**< ICE failed or timed out. */
    OV_VOCS_FRONTEND_CLOSED_PROXY_LOST /**< Connection to the proxy lost. */

} ov_vocs_frontend_closed;

/*----------------------------------------------------------------------------*/

/** Configuration of ov_vocs_frontend_create. */
typedef struct ov_vocs_frontend_config {

    /** Event loop of the frontend, left to the caller (required). */
    ov_event_loop *loop;
    /** ov_io of the connections, left to the caller (required). */
    ov_io *io;

    /** Socket the proxies connect to (required), with its TLS settings. The
     * callbacks are set by the frontend. */
    ov_io_socket_config listener;

    /** Config "plaintext": a login over TCP at a host other than a loopback
     * address is accepted (see ov_peer_login_socket_allowed). */
    bool plaintext;

    struct {

        /** File with the password the proxies have to log in with
         * ("login" of the proxy), required. */
        char path[PATH_MAX];

    } password; /**< Login of the proxies (config "password"). */

    struct {

        /** Time a proxy has to answer a request, 0: default (5 seconds). */
        uint64_t request_usec;
        /** Number of threads, 0: default (number of processors). */
        size_t threads;

    } limits; /**< Limits (config "limits"), each 0 for its default. */

    /** Each one is optional. */
    struct {

        void *userdata; /**< Passed to each callback. */

        struct {

            /** A proxy registered: sessions may be created there. */
            void (*registered)(void *userdata, const char *proxy_id);
            /** A proxy is gone, called after its sessions were closed. */
            void (*lost)(void *userdata, const char *proxy_id);

        } proxy; /**< State of the proxies. */

        struct {

            /** Answer to ov_vocs_frontend_create_session, session is NULL
             * if result is an error. The result is the one of the frontend,
             * valid during the callback only: not to be cleared. */
            void (*created)(void *userdata, const char *uuid,
                            ov_result result,
                            const ov_vocs_frontend_session *session);

            /** ICE is done, media flows between client and proxy. */
            void (*completed)(void *userdata, const char *session_id);

            /** The session is gone, called once for each session created. */
            void (*closed)(void *userdata, const char *session_id,
                           ov_vocs_frontend_closed reason);

        } session; /**< State of the sessions. */

        /** Candidate of the proxy, to be sent to the client. */
        void (*candidate)(void *userdata, const char *session_id,
                          const ov_ice_candidate_info *info);

        /** The proxy has no more candidates, to be sent to the client. */
        void (*end_of_candidates)(void *userdata, const char *session_id);

        /** Answer to any request but ov_vocs_frontend_create_session, for
         * result see session.created. */
        void (*response)(void *userdata, ov_vocs_frontend_request request,
                         const char *uuid, const char *session_id,
                         ov_result result);

    } callback; /**< Callbacks of the frontend. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_vocs_frontend_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
    Create a frontend and open its socket.

    @returns NULL on error, e.g. without password or if the socket is in use
*/
ov_vocs_frontend *ov_vocs_frontend_create(ov_vocs_frontend_config config);

/**
    Close the connections to all proxies (which drop their sessions then) and
    free the frontend. No callback is called, also not for open requests.

    @returns NULL on success, self if self is no ov_vocs_frontend
*/
ov_vocs_frontend *ov_vocs_frontend_free(ov_vocs_frontend *self);

/** data as ov_vocs_frontend, NULL if it is none. */
ov_vocs_frontend *ov_vocs_frontend_cast(const void *data);

/**
    Read the config from input ("frontend" or the top level):

        {
            "socket"   : { "host" : "...", "port" : 11601, "type" : "TCP" },
            "password" : { "path" : "<password file>" },
            "limits"   : { "request_usec" : 0, "threads" : 0 }
        }

    and the TLS settings of the socket, see ov_io_socket_config_from_value.
    loop, io and callback are left to the caller.
*/
ov_vocs_frontend_config
ov_vocs_frontend_config_from_value(const ov_value *input);

/** @returns the number of proxies registered */
size_t ov_vocs_frontend_count_proxies(const ov_vocs_frontend *self);

/** @returns the number of sessions at all proxies */
size_t ov_vocs_frontend_count_sessions(const ov_vocs_frontend *self);

/*
 *      ------------------------------------------------------------------------
 *
 *      SESSION FUNCTIONS
 *
 *      Each one returns false if the request was not sent, e.g. if there is no
 *      proxy or no such session. uuid is returned with the answer, it may be
 *      any string.
 *
 *      ------------------------------------------------------------------------
 */

/** Create a session at the proxy with the fewest sessions. */
bool ov_vocs_frontend_create_session(ov_vocs_frontend *self, const char *uuid);

/** Drop a session. callback.session.closed is called before the response. */
bool ov_vocs_frontend_drop_session(ov_vocs_frontend *self, const char *uuid,
                                   const char *session_id);

/** Send the SDP answer of the client to the proxy of the session. */
bool ov_vocs_frontend_update_answer(ov_vocs_frontend *self, const char *uuid,
                                    const char *session_id, const char *sdp);

/** Send a candidate of the client to the proxy of the session. */
bool ov_vocs_frontend_candidate_in(ov_vocs_frontend *self, const char *uuid,
                                   const char *session_id,
                                   const ov_ice_candidate_info *info);

/** Tell the proxy of the session that the client has no more candidates. */
bool ov_vocs_frontend_end_of_candidates_in(ov_vocs_frontend *self,
                                           const char *uuid,
                                           const char *session_id);

/** Switch the forwarding of the client's audio to a loop on or off. To switch
 * it off data.name is sufficient. */
bool ov_vocs_frontend_talk(ov_vocs_frontend *self, const char *uuid,
                           const char *session_id, bool on,
                           ov_mc_loop_data data);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_vocs_frontend_h */
