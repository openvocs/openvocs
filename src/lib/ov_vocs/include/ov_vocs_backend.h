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
        @file           ov_vocs_backend.h
        @author         Markus Töpfer
        @date           2026-12-13

        Manager of the mixers (ov_mixer_app.h). The mixers connect to the
        socket of the backend, log in with its password, and register. Each one
        serves one user at a time (ov_mixer_registry.h): it mixes the loops
        joined by the user, and sends the mix to the socket the user acquired
        it for, which is the one of the session of an ICE proxy.

            acquire     some free mixer for the user
            join, leave, volume
                        loops of the user
            forward     sends the mix to some other socket
            release     the mixer is free for other users

        Each request has a uuid of the caller. If the function returns true,
        the request is answered exactly once with this uuid by
        callback.response. The answer may be an error of the mixer, a timeout,
        or the loss of the mixer. If the function returns false there will be
        no answer.

        The requests for a mixer are sent one after the other, in the order of
        the calls: the next one once the one before is answered. So it is not
        necessary to wait for the answer to acquire before a loop is joined,
        and nothing of a user reaches the mixer once it serves the next one.

        A mixer is not used any more, and its connection is closed, if it does
        not answer in time or fails to release: nobody knows what it mixes. It
        releases itself then, and connects again.

        If a user loses the mixer it acquired, callback.mixer.lost is called.
        The user may acquire another one within this callback, not before.

        Threads: the messages of the mixers are processed by the worker threads
        of ov_app.

            -   The user functions and the counters may be called by any
                thread, also within the callbacks.
            -   create and free are to be called by the thread of the event
                loop, free not within a callback. No other thread may use the
                backend any more when it is freed.
            -   The callbacks are called by the workers, and by the thread of
                the event loop (timeouts, loss of a mixer): several at once.
                Data they share is to be locked by the callback. None of them
                is called within a function of the backend, and none with a
                lock of the backend held.
            -   The answer to a request may come before the function which
                sent it has returned.

        ------------------------------------------------------------------------
*/
#ifndef ov_vocs_backend_h
#define ov_vocs_backend_h

#include <ov_base/ov_result.h>
#include <ov_loop/ov_mc_loop_data.h>
#include <ov_loop/ov_mixer_msg.h>
#include <ov_loop/ov_mixer_registry.h>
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

/** Opaque backend instance. */
typedef struct ov_vocs_backend ov_vocs_backend;

/*----------------------------------------------------------------------------*/

/** Request answered by callback.response. */
typedef enum {

    OV_VOCS_BACKEND_ACQUIRE,
    OV_VOCS_BACKEND_FORWARD,
    OV_VOCS_BACKEND_RELEASE,
    OV_VOCS_BACKEND_JOIN,
    OV_VOCS_BACKEND_LEAVE,
    OV_VOCS_BACKEND_VOLUME,
    OV_VOCS_BACKEND_STATE

} ov_vocs_backend_request;

/** Answer to a request, valid during the callback only.
 * Allocated by the library only: members are
 * appended in later versions. */
typedef struct ov_vocs_backend_response {

    ov_vocs_backend_request request; /**< Kind of the request. */

    const char *uuid; /**< uuid of the request. */
    const char *user; /**< User of the request. */
    const char *loop; /**< Loop to join, leave or set the volume of, or NULL. */
    uint8_t volume;   /**< Percent as requested (join and volume). */

    /** Answer of the mixer to OV_VOCS_BACKEND_STATE, else NULL. */
    const ov_value *state;

    /** Error code 0: done. The result is the one of the backend, not to be
     * cleared. */
    ov_result result;

} ov_vocs_backend_response;

/*----------------------------------------------------------------------------*/

/** Configuration of ov_vocs_backend_create. */
typedef struct ov_vocs_backend_config {

    /** Event loop of the backend, left to the caller (required). */
    ov_event_loop *loop;
    /** ov_io of the connections, left to the caller (required). */
    ov_io *io;

    /** Socket the mixers connect to (required), with its TLS settings. The
     * callbacks are set by the backend. */
    ov_io_socket_config listener;

    /** Config "plaintext": a login over TCP at a host other than a loopback
     * address is accepted (see ov_peer_login_socket_allowed). */
    bool plaintext;

    struct {

        /** File with the password the mixers have to log in with
         * ("login" of the mixer), required. */
        char path[PATH_MAX];

    } password; /**< Login of the mixers (config "password"). */

    struct {

        /** false: the mixers keep the settings of their own config. */
        bool configure;
        /** Sent to each mixer before it is used. */
        ov_mixer_config config;

    } mixer; /**< Audio settings of the mixers (config "mixer"). */

    struct {

        /** Time a mixer has to answer a request, 0: default (5 seconds). It
         * starts when the request is sent. */
        uint64_t request_usec;
        /** Number of threads, 0: default (number of processors). */
        size_t threads;

    } limits; /**< Limits (config "limits"), each 0 for its default. */

    /** Each one is optional. */
    struct {

        void *userdata; /**< Passed to each callback. */

        struct {

            /** The mixer of the user is gone. Called once, after all requests
             * of the user were answered, and only if the user acquired the
             * mixer successfully and did not release it. */
            void (*lost)(void *userdata, const char *user);

        } mixer; /**< State of the mixers. */

        /** Answer to a request. */
        void (*response)(void *userdata,
                         const ov_vocs_backend_response *response);

    } callback; /**< Callbacks of the backend. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_vocs_backend_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
    Create a backend and open its socket.

    @returns NULL on error, e.g. without password or if the socket is in use
*/
ov_vocs_backend *ov_vocs_backend_create(ov_vocs_backend_config config);

/**
    Close the connections to all mixers (which release themselves then) and
    free the backend. No callback is called, also not for open requests.

    @returns NULL on success, self if self is no ov_vocs_backend
*/
ov_vocs_backend *ov_vocs_backend_free(ov_vocs_backend *self);

/** data as ov_vocs_backend, NULL if it is none. */
ov_vocs_backend *ov_vocs_backend_cast(const void *data);

/**
    Read the config from input ("backend" or the top level):

        {
            "socket"   : { "host" : "...", "port" : 11602, "type" : "TCP" },
            "password" : { "path" : "<password file>" },
            "mixer"    : { see ov_mixer_config_from_value },
            "limits"   : { "request_usec" : 0, "threads" : 0 }
        }

    and the TLS settings of the socket, see ov_io_socket_config_from_value.
    Without "mixer" the mixers keep the settings of their own.
    loop, io and callback are left to the caller.
*/
ov_vocs_backend_config ov_vocs_backend_config_from_value(const ov_value *input);

/** @returns the number of mixers ready to be used, and how many are in use */
ov_mixer_registry_count
ov_vocs_backend_count_mixers(const ov_vocs_backend *self);

/** @returns the mixer of the user, all 0 if there is none */
ov_mixer_data ov_vocs_backend_get_mixer(const ov_vocs_backend *self,
                                        const char *user);

/*
 *      ------------------------------------------------------------------------
 *
 *      USER FUNCTIONS
 *
 *      Each one returns false if nothing is requested: invalid input, or (but
 *      for acquire) a user without mixer. uuid is returned with the answer, it
 *      may be any string.
 *
 *      ------------------------------------------------------------------------
 */

/**
    Acquire a mixer for the user (shorter than OV_HOST_NAME_MAX), which sends
    the mix to forward. If it fails the user has no mixer.

    @returns false also if no mixer is free, if the user has one already, or
    if callback.mixer.lost is still to be called for the user
*/
bool ov_vocs_backend_acquire(ov_vocs_backend *self, const char *uuid,
                             const char *user, ov_mixer_forward forward);

/** Send the mix to some other socket. The mixer leaves all loops: they are to
 * be joined again. */
bool ov_vocs_backend_forward(ov_vocs_backend *self, const char *uuid,
                             const char *user, ov_mixer_forward forward);

/** Release the mixer of the user. It is free for other users at once. */
bool ov_vocs_backend_release(ov_vocs_backend *self, const char *uuid,
                             const char *user);

/** Join a loop. The volume of the loop is in percent, as for
 * ov_vocs_backend_volume. */
bool ov_vocs_backend_join(ov_vocs_backend *self, const char *uuid,
                          const char *user, ov_mc_loop_data loop);

/** Leave a loop. */
bool ov_vocs_backend_leave(ov_vocs_backend *self, const char *uuid,
                           const char *user, const char *loop);

/** Set the volume of a loop joined, 0 .. 100 percent. */
bool ov_vocs_backend_volume(ov_vocs_backend *self, const char *uuid,
                            const char *user, const char *loop,
                            uint8_t percent);

/** Ask the mixer of the user for its state (debugging). */
bool ov_vocs_backend_state(ov_vocs_backend *self, const char *uuid,
                           const char *user);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_vocs_backend_h */
