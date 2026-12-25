/***
        ------------------------------------------------------------------------

        Copyright (c) 2025 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_vad_app.h
        @author         Markus Töpfer

        @date           2025-01-10


        ------------------------------------------------------------------------
*/
#ifndef ov_vad_app_h
#define ov_vad_app_h

#include "ov_vad_core.h"
#include <ov_net/ov_socket.h>
#include <ov_io/ov_io.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Opaque VAD service application handle connecting ov_vad_core to the manager. */
typedef struct ov_vad_app ov_vad_app;

/** Configuration for ov_vad_app_create(). */
typedef struct ov_vad_app_config {

    ov_event_loop *loop; /**< Event loop driving timers and sockets (required). */
    ov_io *io;           /**< TLS/TCP IO multiplexer (required). */

    ov_io_socket_config cc; /**< Optional control-channel socket configuration. */

    ov_socket_configuration manager; /**< Manager endpoint to connect to (required). */

    /** Config "plaintext": a login over TCP at a host other than a loopback
     * address is accepted (see ov_peer_login_socket_allowed). */
    bool plaintext;

    /**
     * Manager login credentials file ("login" : { "path" : ... }).
     * Required, along with the manager socket; ov_vad_app_create() fails if
     * omitted or unreadable.
     */
    struct {

        char path[PATH_MAX]; /**< Path to password file (relative to workdir or absolute). */

    } login; /**< Manager login credentials configuration. */

    ov_vad_core_config core; /**< Underlying VAD core configuration. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_vad_app_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create and start a new ov_vad_app instance, or return NULL on error. */
ov_vad_app *ov_vad_app_create(ov_vad_app_config config);
/**
 * Stop and free an ov_vad_app instance (NULL is safe).
 *
 * @return NULL if freed, else self, which is not freed: self is no
 * ov_vad_app (NULL included), or it was called from within the VAD
 * callback of its core (@see ov_vad_core_free).
 */
ov_vad_app *ov_vad_app_free(ov_vad_app *self);
/** Cast an untyped pointer to ov_vad_app if magic bytes match. */
ov_vad_app *ov_vad_app_cast(const void *data);

/** Parse an ov_vad_app_config from a configuration ov_value object. */
ov_vad_app_config ov_vad_app_config_from_value(const ov_value *v);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_vad_app_h */
