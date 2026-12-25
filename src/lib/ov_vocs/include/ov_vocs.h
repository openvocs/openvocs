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
        @file           ov_vocs.h
        @author         Markus Töpfer
        @date           2026-12-07

        ov_vocs is a daemon of ov_cc (see ov_core.h). It connects to the
        socket of the control, again and again until it is connected, and
        whenever the connection was lost.

        Once connected it logs in, and registers itself when the login was
        accepted. With a socket of type TLS both sides have to show a
        certificate before:

            {
                "event"     : "register",
                "uuid"      : "...",
                "parameter" : { "type" : "vocs", "name" : "<name>" }
            }

        Then it asks the control for its configuration ("get_configuration").
        The vocs itself is started with the one the control has for it, and not
        before. These are the DB, the API of the clients (ov_vocs_api.h) with
        the managers of the ICE proxies and the mixers, and the web server,
        where the clients connect to `wss://<domain>/api`:

            "response" : {
                "domain"    : "<name of one of the domains>",
                "io"        : { "domain" : { "path" : "<directory>" } },
                "webserver" : { "socket" : { ... } },
                "db"        : { "path" : "<directory>", ... },
                "frontend"  : { ... },
                "backend"   : { ... },

                "vad"       : { ... },
                "session"   : { "path" : "<directory>" },
                "ldap"      : { ... },
                "mfa"       : false,
                "turn"      : { see ov_vocs_turn.h },
                "limits"    : { "threads" : 0, "media_per_user" : 0 },
                "plugins"   : { "load" : { "<name>" : { ... } } }
            }

        see ov_io_config_from_value, ov_io_https_config_from_value,
        ov_vocs_db_config_from_value, ov_vocs_db_persistance_config_from_value,
        and for all others ov_vocs_api_config_from_value. From "vad" on all are
        optional. The files named there are the ones of the host of the vocs.

            -   Without a configuration the vocs asks again each
                limits.retry_usec, as well if it could not be started, e.g. as
                the DB cannot be loaded. It asks at once if the control tells
                "configuration_changed".
            -   Once started it goes on if the connection to the control is
                lost. If the control answers with another configuration, it is
                saved and started again with this one, which closes the
                connections of all clients, proxies and mixers. If there is
                none any more, or one which is incomplete, it goes on as it is.
            -   The DB is saved when the vocs is freed.

        Users, roles and loops are the ones of the DB of the control. They are
        changed there, the import from LDAP included, or by a plugin of a vocs
        (see below). The control sends
        them after each register, and after each change:

            {
                "event"     : "update_configuration",
                "parameter" : { "auth" : { "<domain>" : { ... } } }
            }

            -   They replace the ones of the DB of the vocs as a whole, and
                are saved there at once. The state of users who still exist
                is kept.
            -   Clients stay connected, but the ones of users who are gone
                or have another password: their sessions are dropped, and
                they have to log in again.
            -   Received before the vocs is started, they are used as soon as
                it is. Data the DB refuses, or without any domain, is not
                used: the vocs goes on with the DB it has.

        What a plugin of the vocs changed (see db_changed of ov_app_plugin.h)
        is sent to the control, which saves it and sends its DB to each vocs:

            {
                "event"     : "db_changed",
                "uuid"      : "...",
                "parameter" : { "changes" : [ see ov_vocs_db_changes.h ] }
            }

            -   Until they are confirmed the changes are applied to whatever
                the control sends, and sent again if there is no answer, or no
                connection. They are lost if the vocs is stopped before.
            -   Changes of the same value at several places: the last one to
                arrive at the control counts.
            -   If the control refuses them they are undone, and logged.

        ------------------------------------------------------------------------
*/
#ifndef ov_vocs_h
#define ov_vocs_h

#include <ov_base/ov_utils.h>
#include <ov_io/ov_io.h>
#include <ov_net/ov_event_loop.h>
#include <ov_value/ov_value.h>
#include <ov_license/ov_license.h>

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Type of the daemon within the register message. */
#define OV_VOCS_DAEMON_TYPE "vocs"

/** Opaque vocs instance. */
typedef struct ov_vocs ov_vocs;

/** Configuration of ov_vocs_create. */
typedef struct ov_vocs_config {

    /** Event loop of the vocs, left to the caller (required). */
    ov_event_loop *loop;
    /** ov_io of the connection to the control, left to the caller (required).
     * Web server, clients, proxies and mixers have an own one, with the
     * domains of the configuration of the control. */
    ov_io *io;

    /** Name of the daemon (config "name"), the hostname if empty. */
    char name[OV_HOST_NAME_MAX];

    /** Connection to the control: socket (required) and its TLS settings,
     * which are required if the type of the socket is TLS, and refused
     * otherwise:
     *
     *  ssl.certificate     certificate and key of the vocs, the control
     *                      accepts no login without
     *  ssl.ca              CA of the control: the password is sent to a
     *                      control with a certificate of this CA only
     *  ssl.domain          name within that certificate, the host of the
     *                      socket if empty
     *
     * The files are read again with each connection. auto_reconnect and the
     * callbacks are set by the vocs. */
    ov_io_socket_config connection;

    /** Config "plaintext": a login over TCP to a control at a host other
     * than a loopback address is sent, as by the other services (see
     * ov_peer_login_socket_allowed). */
    bool plaintext;

    struct {

        /** User of the DB of the control. Without user the vocs registers
         * without login (which ov_core refuses). */
        char user[OV_HOST_NAME_MAX];

        /** File with the password of user, required with user. It is read
         * with each login, the password is not kept. */
        char path[PATH_MAX];

    } login; /**< Login at the control (config "login"). */

    struct {

        /** Time between two attempts to log in and register at a connection
         * if one was refused or not answered, 0: default (60 seconds, more
         * than the longest backoff of the control). */
        uint64_t retry_usec;
        /** Number of threads, 0: default (number of processors). */
        size_t threads;

    } limits; /**< Limits (config "limits"), each 0 for its default. */

    struct {

        /** Directory of the plugins (config "plugins"/"path"), empty:
         * OV_PLUGINS_INSTALLDIR. Which ones are loaded is part of the
         * configuration of the control, see ov_app_plugins.h. */
        char path[PATH_MAX];

    } plugins; /**< Plugins */

    struct {

        ov_license_store_config config; /**< Files of the store */
        bool configured;                /**< "license" is configured */

    } license; /**< Optional license config for plugin gating */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_vocs_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
    Create a vocs and start to connect to the control, which does not need to
    be there yet. To be called on the event loop thread.

    @returns NULL on error, e.g. if the password cannot be read
*/
ov_vocs *ov_vocs_create(ov_vocs_config config);

/**
    Close the connection and free the vocs. To be called on the event loop
    thread. @returns NULL on success, self if self is no ov_vocs.
*/
ov_vocs *ov_vocs_free(ov_vocs *self);

/** data as ov_vocs, NULL if it is none. */
ov_vocs *ov_vocs_cast(const void *data);

/**
    Read the config from input ("control" or the top level), see
    ov_core_client_config_from_value:

        {
            "name"   : "<name of the daemon>",
            "socket" : { "host" : "...", "port" : 11600, "type" : "TCP" },
            "login"  : { "user" : "...", "path" : "<password file>" },
            "limits" : { "retry_usec" : 0, "threads" : 0 },
            "plugins": { "path" : "/usr/lib/openvocs/plugins" }
        }

    and for a socket of type TLS (see ov_io_socket_config_from_value):

            "domain"      : "<name of the control>",
            "certificate" : {
                "certificate" : "<file>",
                "key"         : "<file>",
                "ca"          : { "file" : "<CA of the control>" }
            }

    "login_vocs" is used instead of "login", if there is one: the config file is
    the one of the other services as well, and only the vocs has to be one of the
    "vocs_users" of the control (see ov_core.h).

    loop and io are left to the caller.
*/
ov_vocs_config ov_vocs_config_from_value(const ov_value *input);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_vocs_h */
