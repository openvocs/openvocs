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
        @file           ov_core_client.h
        @author         Markus Töpfer
        @date           2026-12-13

        Client of ov_core, for daemons which get their configuration from
        there.

        It keeps a connection to the socket for daemons of ov_core:
        connects (again and again if the control is not there), and connects
        again whenever the connection was lost.

        Once connected it logs in, and registers the daemon when the login was
        accepted. With a socket of type TLS both sides have to show a
        certificate before:

            {
                "event"     : "register",
                "uuid"      : "...",
                "parameter" : { "type" : "<type>", "name" : "<name>" }
            }

        Then it asks for the configuration of the daemon
        ("get_configuration"), which is the one set at the control for type
        and name ("set_configuration"). It asks again if the control tells
        "configuration_changed", with each new connection, and each
        limits.retry_usec until callback.configuration returns true.

        The control may send data on its own after the register
        ("update_configuration"), see callback.update.

        The daemon may tell the control about itself, e.g. the devices it
        found, see ov_core_client_set_info: "info" within the parameter of the
        register, and the event "info" whenever it changes.

        Changes of the DB made by the daemon are sent to the control, which
        confirms them, see ov_core_client_send_changes:

            {
                "event"     : "db_changed",
                "uuid"      : "...",
                "parameter" : { "changes" : [ see ov_vocs_db_changes.h ] }
            }

        A daemon with callback.admin answers the events of the admins of the
        control (see ov_core_admin.h), and tells so with its register
        ("admin_version"). They are taken from the connection to the control
        only, once it accepted the register: never from anybody else.

        All log messages of the process are sent to the control, if the
        application called ov_log_forward_start (see ov_log_forward.h) before
        it creates the client:

            {
                "event"     : "log",
                "uuid"      : "...",
                "parameter" : { "messages" : [ see ov_log_value.h ] }
            }

        They are sent again if the control does not confirm them, the uuid of
        each message tells the ones which arrive twice. While there is no
        control they are kept, within the limits of ov_log_forward.h.

        ------------------------------------------------------------------------
*/
#ifndef ov_core_client_h
#define ov_core_client_h

#include <ov_base/ov_utils.h>
#include <ov_io/ov_io.h>
#include <ov_net/ov_event_loop.h>
#include <ov_net/ov_socket.h>
#include <ov_value/ov_value.h>

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Opaque client instance. */
typedef struct ov_core_client ov_core_client;

/** Longest message of the control a daemon takes, in bytes: the connection is
 * closed with a longer one. (The one with users, roles and loops for a vocs.) */
#define OV_CORE_CLIENT_MESSAGE_MAX (64 * 1024 * 1024)

/** Configuration of ov_core_client_create. */
typedef struct ov_core_client_config {

    /** Event loop of the client, left to the caller (required). */
    ov_event_loop *loop;
    /** ov_io of the connection, left to the caller (required). */
    ov_io *io;

    /** Type of the daemon, left to the caller (required). */
    char type[OV_HOST_NAME_MAX];
    /** Name of the daemon (config "name"), the hostname if empty. Several
     * daemons of a type at one host need a name each, to get a configuration
     * of their own. */
    char name[OV_HOST_NAME_MAX];

    /** Connection to the control: socket (required) and its TLS settings,
     * which are required if the type of the socket is TLS, and refused
     * otherwise:
     *
     *  ssl.certificate     certificate and key of the daemon, the control
     *                      accepts no login without
     *  ssl.ca              CA of the control: the password is sent to a
     *                      control with a certificate of this CA only
     *  ssl.domain          name within that certificate, the host of the
     *                      socket if empty
     *
     * The files are read again with each connection. auto_reconnect and the
     * callbacks are set by the client. */
    ov_io_socket_config connection;

    /** Config "plaintext": a login over TCP at a host other than a loopback
     * address is accepted (see ov_peer_login_socket_allowed). */
    bool plaintext;

    struct {

        /** User of the DB of the control. Without user the daemon registers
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
        /** Number of threads, 0: default (1). */
        size_t threads;

    } limits; /**< Limits (config "limits"), each 0 for its default. */

    struct {

        void *userdata; /**< Passed to the callbacks. */

        /** The configuration of the daemon, an empty object if none is set at
         * the control. Called on the event loop thread, with each answer of
         * the control: also if nothing changed. The client must not be freed
         * within.
         *
         * @returns true if the daemon runs with a configuration, false to be
         * asked again after limits.retry_usec */
        bool (*configuration)(void *userdata, const ov_value *config);

        /** Optional: the parameter of an "update_configuration" sent by the
         * control. Called on the event loop thread, before callback.
         * configuration if both were received meanwhile. Of several updates
         * received meanwhile the last one is told only. The client must not
         * be freed within.
         *
         * parameter is a copy for this call, freed after it: a value may be
         * taken out of it (ov_value_object_remove) instead of copied. */
        void (*update)(void *userdata, const ov_value *parameter);

        /** Optional: the answer of the control to the changes with uuid, the
         * last ones sent (see ov_core_client_send_changes). Called on the
         * event loop thread, before an update received at the same time if they
         * were refused, after it if they were accepted. The client must not be
         * freed within. */
        void (*changes)(void *userdata, const char *uuid, bool accepted);

        /** Optional: an event of the admins of the control (see
         * ov_core_admin.h), received with the connection to the control,
         * which accepted the register. Called on the event loop thread, the
         * client must not be freed within. A response longer than
         * OV_CORE_ADMIN_RESPONSE_MAX is not sent, the control gets an error.
         *
         * @param event     OV_CORE_ADMIN_BROADCAST or OV_CORE_ADMIN_STATE
         * @param out       set to the response, freed by the client
         * @returns 0 or the error code of the answer */
        uint64_t (*admin)(void *userdata, const char *event,
                          const ov_value *parameter, ov_value **out);

    } callback; /**< Callbacks of the client. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_core_client_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
    Create a client and start to connect to the control, which does not need
    to be there yet. To be called on the event loop thread.

    @returns NULL on error, e.g. if the password cannot be read
*/
ov_core_client *ov_core_client_create(ov_core_client_config config);

/**
    Close the connection and free the client. To be called on the event loop
    thread, there is no callback any more afterwards.
    @returns NULL on success, self if self is no client, or still in use
*/
ov_core_client *ov_core_client_free(ov_core_client *self);

/** Longest message with changes: the control closes a connection with more than
 * 1 MB. */
#define OV_CORE_CLIENT_CHANGES_MAX (1000 * 1000)

/**
    Send changes of the DB to the control. They are not kept: the caller sends
    them again if there is no answer, see callback.changes. To be called on the
    event loop thread.

    @param self     client
    @param changes  see ov_vocs_db_changes.h
    @param uuid     of the message, up to 36 characters
    @returns false if there is no connection, if the daemon is not registered
    (yet: its registration was not accepted by the control, with TLS and a
    certificate of the client as well), without callback.changes, for changes
    which are no array, for a uuid which is empty or too long, or if sending
    failed.
*/
bool ov_core_client_send_changes(ov_core_client *self,
                                    const ov_value *changes, const char *uuid);

/** Events of the admins of the control received, and not taken by the event
 * loop yet: more are refused (the control asks once for each admin, see
 * ov_core.h). */
#define OV_CORE_CLIENT_ADMIN_QUEUE_MAX 8

/** Longest info of a daemon, as JSON. */
#define OV_CORE_CLIENT_INFO_MAX (64 * 1024)

/**
    Tell the control about the daemon, e.g. the devices it found: info is sent
    as parameter "info" of each register, and at once if the daemon is
    registered already:

        {
            "event"     : "info",
            "uuid"      : "...",
            "parameter" : { "info" : { ... } }
        }

    The control keeps the last one of each daemon, and lists it with its
    daemons (see "get_daemons" of ov_core). To be called on the event loop
    thread.

    @param self     client
    @param info     object, copied, at most OV_CORE_CLIENT_INFO_MAX as JSON
    @returns false if info is no object, or too large
*/
bool ov_core_client_set_info(ov_core_client *self, const ov_value *info);

/** data as ov_core_client, NULL if it is none. */
ov_core_client *ov_core_client_cast(const void *data);

/**
    Read the config from the object input:

        {
            "name"   : "<name of the daemon>",
            "socket" : { "host" : "...", "port" : 11600, "type" : "TCP" },
            "login"  : { "user" : "...", "path" : "<password file>" },
            "limits" : { "retry_usec" : 0, "threads" : 0 }
        }

    and for a socket of type TLS (see ov_io_socket_config_from_value):

            "domain"      : "<name of the control>",
            "certificate" : {
                "certificate" : "<file>",
                "key"         : "<file>",
                "ca"          : { "file" : "<CA of the control>" }
            }

    loop, io, type and callback are left to the caller.
*/
ov_core_client_config
ov_core_client_config_from_value(const ov_value *input);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_core_client_h */
