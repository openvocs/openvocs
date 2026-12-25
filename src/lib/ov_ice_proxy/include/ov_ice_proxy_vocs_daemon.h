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
        @file           ov_ice_proxy_vocs_daemon.h
        @author         Markus Töpfer
        @date           2026-12-13

        ov_ice_proxy_vocs_app as a daemon of ov_core: it logs in there and
        registers with type "ice_proxy" (see ov_core_client.h). The proxy is
        started with the configuration the control has for it, not before:

            "response" : {
                "proxy" : { see ov_ice_proxy_vocs_app_config_from_value }
            }

        The manager within this configuration is the socket of the frontend
        (ov_vocs_frontend.h). The files named there are the ones of the host of
        the proxy.

        The password sent to the manager and "plaintext" are never the ones
        of the configuration assigned by the control: whoever controls ov_cc
        could send the password to a host of its choice, or in the clear.
        They are "control/service/login/path" of the local config file
        (default OV_ICE_PROXY_VOCS_DAEMON_PASSWORD_DIR "password_media", where
        ov_config.sh puts the password of the services) and
        "control/service/plaintext" (default false), see
        ov_peer_login_local_from_value. A manager the control assigns is
        reached over TLS, or over TCP at a loopback address only.

        Once started the proxy is kept if the connection to the control is
        lost. It is replaced if the control answers with another config, which
        closes all sessions, and kept otherwise, also if there is none any
        more.

        ------------------------------------------------------------------------
*/
#ifndef ov_ice_proxy_vocs_daemon_h
#define ov_ice_proxy_vocs_daemon_h

#include <ov_app/ov_core_client.h>
#include <ov_io/ov_io.h>
#include <ov_net/ov_event_loop.h>
#include <ov_value/ov_value.h>

#include <limits.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Directory of the password of the services: the default login/path is
 * OV_ICE_PROXY_VOCS_DAEMON_PASSWORD_DIR "password_media". */
#ifndef OV_ICE_PROXY_VOCS_DAEMON_PASSWORD_DIR
#define OV_ICE_PROXY_VOCS_DAEMON_PASSWORD_DIR "/etc/openvocs/services/"
#endif

/** Type of the daemon within the register message. */
#define OV_ICE_PROXY_VOCS_DAEMON_TYPE "ice_proxy"

/** Opaque daemon instance. */
typedef struct ov_ice_proxy_vocs_daemon ov_ice_proxy_vocs_daemon;

/** Configuration of ov_ice_proxy_vocs_daemon_create. */
typedef struct ov_ice_proxy_vocs_daemon_config {

    /** Event loop of the daemon, left to the caller (required). */
    ov_event_loop *loop;
    /** ov_io of all connections, left to the caller (required). */
    ov_io *io;

    /** Connection to the control: loop, io, type and callback are set by the
     * daemon. */
    ov_core_client_config control;

    struct {

        /** File with the password of the manager, empty: the default of the
         * services (see above). Never the one of the control. */
        char path[PATH_MAX];

    } login; /**< Login at the manager. */

    /** A login over TCP at a host other than a loopback address is allowed
     * (local config "control/service/plaintext"), never by the control. */
    bool plaintext;

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_ice_proxy_vocs_daemon_config;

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
ov_ice_proxy_vocs_daemon *
ov_ice_proxy_vocs_daemon_create(ov_ice_proxy_vocs_daemon_config config);

/**
    Close the connections and free the daemon with its proxy. To be called on
    the event loop thread.
    @returns NULL on success, self if self is no daemon, or still in use
*/
ov_ice_proxy_vocs_daemon *
ov_ice_proxy_vocs_daemon_free(ov_ice_proxy_vocs_daemon *self);

/** data as ov_ice_proxy_vocs_daemon, NULL if it is none. */
ov_ice_proxy_vocs_daemon *ov_ice_proxy_vocs_daemon_cast(const void *data);

/**
    Read the config from input ("control" or the top level), see
    ov_core_client_config_from_value, with login/path and plaintext of
    "service" (see ov_peer_login_local_from_value). loop and io are left to
    the caller.
*/
ov_ice_proxy_vocs_daemon_config
ov_ice_proxy_vocs_daemon_config_from_value(const ov_value *input);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_proxy_vocs_daemon_h */
