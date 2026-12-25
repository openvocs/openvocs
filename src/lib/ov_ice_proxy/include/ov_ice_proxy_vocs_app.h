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
        @file           ov_ice_proxy_vocs_app.h
        @author         Markus Toepfer

        @date           2024-05-08


        ------------------------------------------------------------------------
*/
#ifndef ov_ice_proxy_vocs_app_h
#define ov_ice_proxy_vocs_app_h

#include <stdbool.h>

#include <ov_net/ov_event_loop.h>
#include <ov_io/ov_io.h>

#include "ov_ice_proxy_vocs.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Opaque VOCS ICE proxy application connecting an ov_ice_proxy_vocs to signaling/manager control. */
typedef struct ov_ice_proxy_vocs_app ov_ice_proxy_vocs_app;

/*----------------------------------------------------------------------------*/

/** Configuration for creating an ov_ice_proxy_vocs_app instance. */
typedef struct ov_ice_proxy_vocs_app_config {

    ov_event_loop *loop; /**< Event loop driving application and proxy I/O. */
    ov_io *io;           /**< Shared ov_io layer for control connections. */

    ov_ice_proxy_vocs_config proxy; /**< Underlying VOCS ICE proxy configuration. */
    ov_io_socket_config cc;         /**< Command-and-control socket configuration (replaces manager when set). */

    /**
     *  Socket configuration for connecting to the ICE proxy manager.
     *  The timeouts and reconnect interval are inherited from io (ov_io_config_from_value).
     */
    ov_socket_configuration manager;

    /** Config "plaintext": a login over TCP at a host other than a loopback
     * address is accepted (see ov_peer_login_socket_allowed). */
    bool plaintext;

    /** Login password file configuration required by the manager ("login" : { "path" : ... }). */
    struct {

        char path[PATH_MAX]; /**< Filesystem path to the manager login password file. */

    } login; /**< Login password file configuration for manager authentication. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_ice_proxy_vocs_app_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a VOCS ICE proxy application instance. */
ov_ice_proxy_vocs_app *
ov_ice_proxy_vocs_app_create(ov_ice_proxy_vocs_app_config config);
/** Free a VOCS ICE proxy application instance and close its connections. */
ov_ice_proxy_vocs_app *ov_ice_proxy_vocs_app_free(ov_ice_proxy_vocs_app *self);
/** Safely cast an opaque pointer to ov_ice_proxy_vocs_app. */
ov_ice_proxy_vocs_app *ov_ice_proxy_vocs_app_cast(const void *userdata);

/*----------------------------------------------------------------------------*/

/** Parse an ov_ice_proxy_vocs_app_config from an ov_value configuration object. */
ov_ice_proxy_vocs_app_config
ov_ice_proxy_vocs_app_config_from_value(const ov_value *v);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_proxy_vocs_app_h */
