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
        @file           ov_mixer_daemon.h
        @author         Markus Töpfer
        @date           2026-12-13

        ov_mixer_app as a daemon of ov_core: it logs in there and
        registers with type "mixer" (see ov_core_client.h). The mixer is
        started with the configuration the control has for it, not before:

            "response" : {
                "mixer" : { see ov_mixer_app_config_from_value }
            }

        Files named there are the ones of the host of the mixer. A daemon is
        one mixer: several of a host may share a name, and so a configuration.

        Once started the mixer is kept if the connection to the control is
        lost. It is replaced if the control answers with another config, which
        releases it from its user, and kept otherwise, also if there is none
        any more.

        A manager which starts its mixers (ov_interconnect) tells them its
        socket and password (manager, login). These replace the ones of the
        configuration, only the audio settings are taken from there. Such a
        mixer is needed in any case: it starts with the default settings if
        the control did not answer in time, or has no configuration.

        The mixer is started only with a login (login/path). The password
        is sent to the manager: a file named by the control must be an
        absolute path below OV_MIXER_DAEMON_PASSWORD_DIR without "..".
        ov_config.sh puts the password of the services there
        (password_media). The login of a manager of the daemon is not
        restricted: whoever starts the daemon chose it.

        ------------------------------------------------------------------------
*/
#ifndef ov_mixer_daemon_h
#define ov_mixer_daemon_h

#include <ov_app/ov_core_client.h>
#include <ov_io/ov_io.h>
#include <ov_net/ov_event_loop.h>
#include <ov_value/ov_value.h>

#include <limits.h>
#include <stdint.h>

/** Directory of the password files a control may name for the login at
 * the manager. Any other file named by the control is refused. */
#ifndef OV_MIXER_DAEMON_PASSWORD_DIR
#define OV_MIXER_DAEMON_PASSWORD_DIR "/etc/openvocs/services/"
#endif

/** Type of the daemon within the register message. */
#define OV_MIXER_DAEMON_TYPE "mixer"

/** Opaque daemon instance. */
typedef struct ov_mixer_daemon ov_mixer_daemon;

/** Configuration of ov_mixer_daemon_create. */
typedef struct ov_mixer_daemon_config {

    /** Event loop of the daemon, left to the caller (required). */
    ov_event_loop *loop;
    /** ov_io of all connections, left to the caller (required). */
    ov_io *io;

    /** Connection to the control: loop, io, type and callback are set by the
     * daemon. */
    ov_core_client_config control;

    /** Manager of the mixer, instead of the one of the configuration.
     * Optional, not used without a host. */
    ov_socket_configuration manager;

    struct {

        /** File with the password of manager. */
        char path[PATH_MAX];

    } login; /**< Login at manager. */

    struct {

        /** Time to wait for the configuration if there is a manager, 0:
         * default (3 seconds). */
        uint64_t wait_usec;

    } limits; /**< Limits, 0: defaults. */

} ov_mixer_daemon_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
    Create a daemon and start to connect to the control, which does not need
    to be there yet. To be called on the event loop thread.

    @returns NULL on error, e.g. if the password cannot be read
*/
ov_mixer_daemon *
ov_mixer_daemon_create(ov_mixer_daemon_config config);

/**
    Close the connections and free the daemon with its mixer. To be called on
    the event loop thread.
    @returns NULL on success, self if self is no daemon, or still in use
*/
ov_mixer_daemon *
ov_mixer_daemon_free(ov_mixer_daemon *self);

/** data as ov_mixer_daemon, NULL if it is none. */
ov_mixer_daemon *ov_mixer_daemon_cast(const void *data);

/**
    Read the config from input ("control" or the top level), see
    ov_core_client_config_from_value. loop, io, manager and login are left
    to the caller.
*/
ov_mixer_daemon_config
ov_mixer_daemon_config_from_value(const ov_value *input);

#endif /* ov_mixer_daemon_h */
