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
        @file           ov_vocs_vad.h
        @author         Markus Töpfer

        @date           2026-12-13

        @brief          Manager of the voice detection (ov_cc_vad).

        ov_cc_vad connects to the socket, logs in with the password and
        registers. It is told the loops to listen to, again after each change
        of them (ov_vocs_vad_update_loops), and tells which loops are active:

            {"event":"vad","parameter":{"loop":"<id>","on":true}}

        callback.active is called for each change. If the voice detection is
        gone, each loop which was active is told to be inactive.

        One voice detection is used at a time, the register of another one is
        refused as long as it is there.

        All functions are to be called by the thread of the event loop, which
        calls the callback as well.

        ------------------------------------------------------------------------
*/
#ifndef ov_vocs_vad_h
#define ov_vocs_vad_h

#include <ov_io/ov_io.h>
#include <ov_net/ov_event_loop.h>
#include <ov_value/ov_vad_config.h>
#include <ov_value/ov_value.h>
#include <ov_vocs_db/ov_vocs_db.h>

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Opaque instance. */
typedef struct ov_vocs_vad ov_vocs_vad;

/** Configuration of ov_vocs_vad_create. */
typedef struct ov_vocs_vad_config {

    /** Event loop, left to the caller (required). */
    ov_event_loop *loop;
    /** ov_io of the connections, left to the caller (required). */
    ov_io *io;
    /** DB with the loops, left to the caller (required). */
    ov_vocs_db *db;

    /** Socket ov_cc_vad connects to, with its TLS settings (required). */
    ov_io_socket_config listener;

    /** Config "plaintext": a login over TCP at a host other than a loopback
     * address is accepted (see ov_peer_login_socket_allowed). */
    bool plaintext;

    struct {

        /** File with the password ov_cc_vad has to log in with (required). */
        char path[PATH_MAX];

    } password; /**< Login (config "password"). */

    struct {

        /** false: ov_cc_vad keeps the thresholds of its own config. */
        bool configure;
        ov_vad_config config; /**< Sent when it registers. */

    } vad; /**< Thresholds (config "vad"). */

    struct {

        void *userdata; /**< Passed to the callback. */

        /** Somebody begins (on) or stops to talk in the loop. Not called
         * within a function of this header. */
        void (*active)(void *userdata, const char *loop, bool on);

    } callback; /**< Callback, optional. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_vocs_vad_config;

/** Create the manager and open its socket. @returns NULL on error */
ov_vocs_vad *ov_vocs_vad_create(ov_vocs_vad_config config);

/** Close all connections and free the manager.
 * @returns NULL on success, self if self is no ov_vocs_vad or still in use */
ov_vocs_vad *ov_vocs_vad_free(ov_vocs_vad *self);

/** data as ov_vocs_vad, NULL if it is none. */
ov_vocs_vad *ov_vocs_vad_cast(const void *data);

/**
    Read the config from input:

        {
            "socket"   : { "host" : "127.0.0.1", "port" : 11603,
                           "type" : "TCP" },
            "password" : { "path" : "<password file>" },
            "vad"      : { "zero_crossings_rate_hertz" : 10000,
                           "powerlevel_density_dbfs" : -50 }
        }

    vad is optional. loop, io, db and callback are left to the caller.
*/
ov_vocs_vad_config ov_vocs_vad_config_from_value(const ov_value *input);

/** Tell ov_cc_vad the loops of the DB, to be called once they were changed. */
void ov_vocs_vad_update_loops(ov_vocs_vad *self);

/** True if some ov_cc_vad is registered. */
bool ov_vocs_vad_is_connected(const ov_vocs_vad *self);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_vocs_vad_h */
