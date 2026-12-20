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
        @file           ov_vad_daemon.h
        @author         Markus Töpfer
        @date           2026-12-13

        ov_vad_app as a daemon of ov_core: it logs in there and
        registers with type "vad" (see ov_core_client.h). The VAD is
        started with the configuration the control has for it, not before:

            "response" : {
                "vad" : { see ov_vad_app_config_from_value }
            }

        Files named there are the ones of the host of the VAD. The password
        is sent to the manager: login/path must be an absolute path below
        OV_VAD_DAEMON_PASSWORD_DIR without "..", where ov_config.sh puts the
        password of the services (password_media).

        Once started the VAD is kept if the connection to the control is
        lost. It is replaced if the control answers with another config, and
        kept otherwise, also if there is none any more.

        ------------------------------------------------------------------------
*/
#ifndef ov_vad_daemon_h
#define ov_vad_daemon_h

#include <ov_app/ov_core_client.h>
#include <ov_io/ov_io.h>
#include <ov_net/ov_event_loop.h>
#include <ov_value/ov_value.h>

/** Directory of the password files the VAD may send to its manager.
 * Any other file named by the control is refused. */
#ifndef OV_VAD_DAEMON_PASSWORD_DIR
#define OV_VAD_DAEMON_PASSWORD_DIR "/etc/openvocs/services/"
#endif

/** Type of the daemon within the register message. */
#define OV_VAD_DAEMON_TYPE "vad"

/** Opaque daemon instance. */
typedef struct ov_vad_daemon ov_vad_daemon;

/** Configuration of ov_vad_daemon_create. */
typedef struct ov_vad_daemon_config {

    /** Event loop of the daemon, left to the caller (required). */
    ov_event_loop *loop;
    /** ov_io of all connections, left to the caller (required). */
    ov_io *io;

    /** Connection to the control: loop, io, type and callback are set by the
     * daemon. */
    ov_core_client_config control;

} ov_vad_daemon_config;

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
ov_vad_daemon *
ov_vad_daemon_create(ov_vad_daemon_config config);

/**
    Close the connections and free the daemon with its VAD. To be called on
    the event loop thread.
    @returns NULL on success, self if self is no daemon, or still in use
*/
ov_vad_daemon *
ov_vad_daemon_free(ov_vad_daemon *self);

/** data as ov_vad_daemon, NULL if it is none. */
ov_vad_daemon *ov_vad_daemon_cast(const void *data);

/**
    Read the config from input ("control" or the top level), see
    ov_core_client_config_from_value. loop and io are left to the caller.
*/
ov_vad_daemon_config
ov_vad_daemon_config_from_value(const ov_value *input);

#endif /* ov_vad_daemon_h */
