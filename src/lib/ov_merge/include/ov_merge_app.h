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
        @file           ov_merge_app.h
        @author         Markus Töpfer
        @date           2026-12-22

        ov_merge_core with a manager: the service ov_cc_vocs, which tells the
        loops to merge.

        The app connects to the manager, logs in (ov_peer_login), sends
        "register", and asks for the "merges" then:

            { "merges" : { "<id>" : { "loops" : [
                { "id" : "loop1",
                  "multicast" : { "host" : "239.255.0.1", "port" : 12345 } },
                { "id" : "loop2", "multicast" : { ... } } ] } } }

        This is always the complete set: whatever is not within it ends. The
        manager sends it again as an event of its own whenever it changes.

        The manager is told the state of each merge with

            { "event" : "merge", "parameter" : { "id" : "<id>",
                                                 "active" : true } }

        All merges end at once if the connection to the manager is lost: a
        merge nobody sees, and nobody can lift, must not go on. They start
        again once the manager is back and tells them.

        ------------------------------------------------------------------------
*/
#ifndef ov_merge_app_h
#define ov_merge_app_h

#include "ov_merge_core.h"

#include <ov_io/ov_io.h>
#include <ov_net/ov_event_loop.h>
#include <ov_net/ov_socket.h>
#include <ov_value/ov_value.h>

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Opaque instance. */
typedef struct ov_merge_app ov_merge_app;

/** Configuration of ov_merge_app_create. */
typedef struct ov_merge_app_config {

    ov_event_loop *loop; /**< Event loop, left to the caller (required). */
    ov_io *io;           /**< Connections, left to the caller (required). */

    ov_io_socket_config cc; /**< Debug socket, optional. */

    ov_socket_configuration manager; /**< Socket of the manager (required). */

    /** Config "plaintext": a login over TCP at a host other than a loopback
     * address is accepted (see ov_peer_login_socket_allowed). */
    bool plaintext;

    struct {

        char path[PATH_MAX]; /**< File with the password (required). */

    } login; /**< Login at the manager. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_merge_app_config;

/** Create the app and start to connect to the manager, which does not need to
 * be there yet.
 * @returns NULL on error, e.g. if the password cannot be read */
ov_merge_app *ov_merge_app_create(ov_merge_app_config config);

/** End all merges, close the connection and free the app.
 * @returns NULL on success, self if self is no app */
ov_merge_app *ov_merge_app_free(ov_merge_app *self);

/** data as ov_merge_app, NULL if it is none. */
ov_merge_app *ov_merge_app_cast(const void *data);

/** Read the config from value, or its "merge": socket, login/path, plaintext
 * and cc. loop and io are left to the caller. */
ov_merge_app_config ov_merge_app_config_from_value(const ov_value *value);

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_merge_app_h */
