/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_mixer_app.h
        @author         Markus Töpfer

        @date           2022-11-11

        openvocs Multicast Mixer application

        ov_mixer_core as a client of a manager, which has the users and gives
        them mixers. It connects to the manager (again and again if it is not
        there), logs in, and registers:

            register    { "uuid" : "...", "type" : "audio" }

        A register refused (e.g. a wrong password) closes the connection,
        which is opened again later.

        From then on the manager controls the mixer (see ov_mixer_msg.h):

            configure   audio settings, without response
            acquire     a user, and where to send the mix to
            forward     as acquire, for the user of the mixer
            join        a multicast loop, joined again: socket and volume of it
            volume      of a loop joined
            leave       a loop
            ignore      SSRCs which are not mixed, without response
            release     the mixer from its user
            state       for debugging
            shutdown    stops the event loop, without response

        If the connection is lost the mixer is released.

        ------------------------------------------------------------------------
*/
#ifndef ov_mixer_app_h
#define ov_mixer_app_h

#include <ov_io/ov_io.h>
#include <ov_net/ov_event_loop.h>
#include <ov_net/ov_socket.h>
#include <ov_value/ov_value.h>

#include <limits.h>

#include "ov_mixer_core.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Opaque app instance: one mixer, so one user at a time. */
typedef struct ov_mixer_app ov_mixer_app;

/** Configuration of ov_mixer_app_create. */
typedef struct ov_mixer_app_config {

    ov_event_loop *loop; /**< Event loop, left to the caller (required). */
    ov_io *io;           /**< ov_io of the connection to the manager, left to the
                            caller (required). It has the interval to reconnect. */

    ov_socket_configuration manager; /**< Socket of the manager (required). */

    /** Config "plaintext": a login over TCP at a host other than a loopback
     * address is accepted (see ov_peer_login_socket_allowed). */
    bool plaintext;

    struct {

        char path[PATH_MAX]; /**< File with the password (required). */

    } login; /**< Login at the manager. */

    ov_mixer_config mixer; /**< Audio settings until the manager sends others. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_mixer_app_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a mixer and start to connect to the manager. To be called on the
 * event loop thread. @returns NULL on error, e.g. without a readable
 * password file (login/path) */
ov_mixer_app *ov_mixer_app_create(ov_mixer_app_config config);

/** Close the connection and free the mixer, on the event loop thread. */
ov_mixer_app *ov_mixer_app_free(ov_mixer_app *self);

/** data as ov_mixer_app, NULL if it is none. */
ov_mixer_app *ov_mixer_app_cast(const void *data);

/**
    Read the config from input ("mixer" or the top level):

        {
            "manager" : { "host" : "...", "port" : 11602, "type" : "TCP" },
            "login"   : { "path" : "<password file>" },

            (optional, see ov_mixer_config_from_value)
            "vad"     : { "enabled" : true, "drop" : false, ... },
            "agc"     : { "enabled" : true, "target_level_dbfs" : -18, ... },
            ...
        }

    loop and io are left to the caller.
*/
ov_mixer_app_config ov_mixer_app_config_from_value(const ov_value *input);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_mixer_app_h */
