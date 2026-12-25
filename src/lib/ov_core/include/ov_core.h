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
        @file           ov_core.h
        @author         Markus Töpfer
        @date           2026-12-07

        Centralized ov_vocs_server for delivery of config data and centralized
        logging provision.

        Daemons connect to the socket of the control, log in with a user of
        the DB (event "login") and register themselves (event "register"): an
        admin of the control, or one of the users of the config "daemon_users" (default:
        ov_services). Others are refused. A daemon of type "vocs" has to be
        an admin of the control or one of "vocs_users" (default: ov_vocs,
        OV_CORE_DEFAULT_VOCS_USER), never one of "daemon_users" only.
        Nothing but the login is accepted from a daemon not logged in.
        With a socket of type TLS a daemon needs a certificate in addition.

        Type and name a daemon registers with are its own choice, and it gets
        the configuration stored for them (passwords within). "daemon_identities"
        of the config binds users to what they may register as:

            "daemon_identities" : [
                { "user" : "ov_mixer1", "type" : "mixer", "name" : "host1" },
                { "user" : "ov_vocs", "type" : "vocs" }
            ]

        A user with entries registers with the type and name of one of them
        only, an entry without "type" or "name" allows any. Users without
        entry are not bound, admins of the control included. Type (at most 63
        characters) and name (at most 255) are printable ASCII without spaces,
        a daemon with others is refused.

        Admins of the control are the users of the config "admins". Without it
        there is none (up to 4.6.3 the admins of any domain were), ov_core_create
        logs an error. The admin of a project is none.

        Web clients use websockets (see ov_core_enable_websocket_events).
        They log in with password and MFA. The daemons registered are told to
        admins of the control only (event "get_daemons").

        The same admins set the configuration of a daemon:

            {
                "event"     : "set_configuration",
                "parameter" : {
                    "type"          : "vocs",
                    "name"          : "<name the daemon registers with>",
                    "configuration" : { whatever the daemon reads }
                }
            }

        It replaces the one before, and is kept in config_store.json within
        the path of the control. The daemon does not need to be registered.
        If it is, it is told by the event "configuration_changed". A daemon
        gets its configuration as response to its event "get_configuration",
        an empty object if there is none.

        Users, roles, loops, layouts and passwords are changed at the control
        (see below for the vocs), by the events of web clients OV_VOCS_DB_API_READ and
        OV_VOCS_DB_API_CHANGE (see ov_vocs_db_api.h), e.g.

            {
                "event"     : "db_update",
                "parameter" : {
                    "type" : "project",
                    "id"   : "<id>",
                    "data" : { "name" : "...", "users" : { ... }, ... }
                }
            }

        Admins of a domain may change it and its projects, admins of a project
        this project. With an error the response has "errors", which tell what
        is wrong with the data. A user of "admins", "daemon_users" or
        "vocs_users" logs in with rights of the control: only one of "admins"
        (without "admins": nobody) changes, creates or deletes
        one, sets its password or resets its authenticators. The own password
        is changed by each user.

        With "ldap" the passwords are the ones of LDAP. Its users (and roles)
        are imported into the domain of the config with "db_ldap_import", and
        daily at "ldap/update_time" (local time). The daemons do not use LDAP
        to log in at the control. A vocs does for its users, with the "ldap" of
        its own configuration, but never imports.

        A daemon of type "vocs" gets all of this, once it is registered, and
        after each change (the ones of 250 msec together):

            {
                "event"     : "update_configuration",
                "parameter" : { "auth" : { "<domain>" : { ... } } }
            }

        The password hashes of all users are within: they are sent only if
        the user of the daemon may register a vocs (an admin of the control,
        or one of "vocs_users" - without them the user ov_vocs, not one of
        "daemon_users": else any service could claim to be a vocs), and
        should be sent over TLS. The state of the users
        (e.g. their authenticators) is not sent.

        What a plugin of a vocs changed is sent by the vocs:

            {
                "event"     : "db_changed",
                "uuid"      : "...",
                "parameter" : { "changes" : [ see ov_vocs_db_changes.h ] }
            }

        It is applied as a whole or refused (see ov_vocs_db_api_apply_changes),
        saved, and sent to each vocs as above. It is accepted from a daemon
        registered as "vocs" only, whose user is logged in and may still be a
        vocs, with or without TLS. With a socket of type TLS the changes are
        applied without the rights of that user, so the CA of the daemons
        (client_ca) must not sign certificates for anybody else. Without TLS
        the rights are the ones of the user the vocs is logged in with.

        No vocs changes who logs in at the control, or who is an admin. Changes
        are refused as a whole if they add, remove or change

            -   a user of "admins", "daemon_users" or "vocs_users",
            -   the admins of a domain or project (its role "admin"),
            -   a user who is the admin of some domain or project.

        Without TLS changes which create a domain are refused unless the user
        of the vocs is one of "admins" (as at the web: a domain is a tenant of
        its own, not created by the admin of some other domain).

        These are changed at the control itself. The changes of the plugins of
        the control (db_changed of ov_app_plugin.h) are saved and sent to each
        vocs the same way.

        A message with changes which was accepted is not applied again, but
        answered as before: the vocs sends it again if the answer was lost.
        It is known by its uuid, the user and the name of the vocs: the same
        uuid of another vocs is a message of its own.

        The daemons send all of their log messages (event "log"), as
        ov_core_client does:

            {
                "event"     : "log",
                "uuid"      : "...",
                "parameter" : { "messages" : [ see ov_log_value.h ] }
            }

        They are stored for each host and pid, the ones of the control as well,
        and removed after some days: see ov_core_log.h. The response has no
        "messages" in its request.

        The response to the event "get_configurations" of an admin are all of
        them, as they were set (passwords within included):

            { "vocs" : { "<name>" : { ... } }, "mixer" : { ... } }

        The authenticators (MFA) of a user who lost them are removed by an
        admin, with the event "reset_mfa":

            { "event" : "reset_mfa", "parameter" : { "user" : "<id>" } }

        This may do whoever may set the password of the user (see
        ov_vocs_db_api_may_change_login and above), and each one of "admins".
        The user itself sends its password as well (a connection left open
        is not enough), "current_password" next to "user"; a user of LDAP
        cannot, its admin does. All logins of the user at the control end, the
        connection of the own reset goes back to the state after the password.
        A new authenticator is registered with the next login, as at the first
        one: set a new password as well if the former one may be known to
        somebody else.

        If there is no admin left who is able to log in: write the ids of the
        users to the file "reset_mfa" within the path of the control, one in
        each line, and start the control again. The file is removed.

        Admins of domains, and the ones of "admins", reach the clients of each
        vocs (see ov_core_admin.h):

            { "event" : "admin_broadcast", "parameter" : {
                "message" : { ... },
                "target" : { "type" : "domain|project|role|loop", "id" : ... }
            }}

            { "event" : "admin_state", "parameter" : {} }

        The control asks each registered vocs which told OV_CORE_ADMIN_VERSION
        with its register, with the id of the admin, and answers once each one
        answered or after OV_CORE_ADMIN_TIMEOUT_USEC:

            { "vocs" : [ { "name" : "...", "status" : "ok", <its answer> },
                         { "name" : "...", "status" : "timeout" }, ... ] }

        Admins of domains reach and see the clients of their domains only, the
        target must be within them; the ones of "admins" reach each client. A
        user has one of them open at a time, and asks once a second at most.

        Plugins add events for the web clients, see ov_app_plugin.h.

        NOTE The authenticators used at a vocs are others, they are neither
        removed nor can they be removed there.

        ------------------------------------------------------------------------
*/
#ifndef ov_core_h
#define ov_core_h

#include <ov_app/ov_app_plugins.h>
#include <ov_net/ov_event_loop.h>
#include <ov_net/ov_socket.h>
#include <ov_ldap/ov_ldap.h>
#include <ov_io/ov_io.h>
#include <ov_vocs_db/ov_vocs_db.h>
#include <ov_vocs_db/ov_vocs_db_persistance.h>
#include <ov_license/ov_license.h>

#include "ov_core_log.h"

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Opaque control instance. */
typedef struct ov_core ov_core;

/** Users which may register daemons, at most. */
#define OV_CORE_MAX_DAEMON_USERS 16

/** The one used by ov_core_config_from_value if there is no "daemon_users":
 * created by ov_config.sh */
#define OV_CORE_DEFAULT_DAEMON_USER "ov_services"

/** The one used by ov_core_config_from_value if there is no "vocs_users":
 * created by ov_config.sh */
#define OV_CORE_DEFAULT_VOCS_USER "ov_vocs"

/** Entries of "daemon_identities", at most. */
#define OV_CORE_MAX_DAEMON_IDENTITIES 64

/** Size of the type a daemon registers with, 0 terminated. */
#define OV_CORE_DAEMON_TYPE_SIZE 64

/** Size of the name a daemon registers with, 0 terminated. */
#define OV_CORE_DAEMON_NAME_SIZE 256

/** Admin WebSocket events for license management when licensing is active. */
#define OV_CORE_EVENT_LICENSE_STATUS "license_status"
/** Check a license, it is not installed. */
#define OV_CORE_EVENT_LICENSE_VERIFY "license_verify"
/** Install a license. */
#define OV_CORE_EVENT_LICENSE_INSTALL "license_install"
/** Reject a license ID, or apply a signed revocation list. */
#define OV_CORE_EVENT_LICENSE_REJECT "license_reject"
/** Remove a local rejection. */
#define OV_CORE_EVENT_LICENSE_UNREJECT "license_unreject"
/** Remove the installed license. */
#define OV_CORE_EVENT_LICENSE_REMOVE "license_remove"
/** Read the files of the store again. */
#define OV_CORE_EVENT_LICENSE_RELOAD "license_reload"

/**
    Configuration of ov_core_create.
*/
typedef struct ov_core_config {

    /** Event loop of the control, left to the caller (required). */
    ov_event_loop *loop;
    /** ov_io instance of the control, left to the caller. */
    ov_io *io;

    /** DB of the users, left to the caller. Without it nobody is able to
     * log in (no daemon to register, no admin to ask for them). */
    ov_vocs_db *db;
    /** Persistance of db, left to the caller: to be freed after the control.
     * Without it entities created and layouts are saved with whatever saves
     * the DB next, and there is no daily import from LDAP. */
    ov_vocs_db_persistance *persistance;

    /** Socket the control listens on (config "socket"). */
    ov_socket_configuration socket;
    /** TLS of socket (config "certificate" and "domain"), required if its
     * type is TLS and refused otherwise:
     *
     *  certificate     certificate and key of the control
     *  ca.client_ca    CA of the daemons: a daemon without certificate of
     *                  this CA gets no connection, thus no login. It is the
     *                  only CA used, ca.file and ca.path are ignored.
     *  domain          name a daemon which asks for one (SNI) has to use */
    ov_io_ssl_config ssl;

    /** Config "plaintext": a login over TCP at a host other than a loopback
     * address is accepted (see ov_peer_login_socket_allowed). */
    bool plaintext;

    /** Users of the DB which are admins of the control (config "admins", an
     * array of names). Without any: none (up to 4.6.3 the admins of each
     * domain). */
    char admins[OV_CORE_MAX_DAEMON_USERS][256];
    /** There is an "admins" in the config (set by
     * ov_core_config_from_value). Informational only: the rights depend on
     * the names within admins alone, without any there is no admin of the
     * control whatever admins_set is. */
    bool admins_set;

    /** Users of the DB which may register daemons, in addition to the admins
     * (config "daemon_users", an array of names): any other user neither
     * gets the configuration of a daemon nor sends log messages. Unused
     * entries are empty. */
    char daemon_users[OV_CORE_MAX_DAEMON_USERS][256];

    /** The ones of them which may be a vocs (config "vocs_users", an array of
     * names): it gets all users with their password hashes. They need not to
     * be within daemon_users. Nobody else but the admins may be a vocs: none
     * within it are none. Without "vocs_users" in the config it is
     * OV_CORE_DEFAULT_VOCS_USER. */
    char vocs_users[OV_CORE_MAX_DAEMON_USERS][256];
    /** There is a "vocs_users" in the config. */
    bool vocs_users_set;

    /** What a user may register as (config "daemon_identities", an array of
     * objects with "user", "type" and "name"): a user of some entry registers
     * with the type and name of one of its entries only, an empty type or
     * name allows any. Users without entry register as anything they may by
     * daemon_users and vocs_users. Unused entries have an empty user. */
    struct {

        char user[256];                      /**< User, empty: unused. */
        char type[OV_CORE_DAEMON_TYPE_SIZE]; /**< Type, empty: any. */
        char name[OV_CORE_DAEMON_NAME_SIZE]; /**< Name, empty: any. */

    } daemon_identities[OV_CORE_MAX_DAEMON_IDENTITIES]; /**< See above. */

    /** Set by ov_core_config_from_value if some entry of "daemon_identities"
     * is not usable, or if there are too many: ov_core_create refuses such a
     * config, as a user whose entry is left out was not bound any more. */
    bool daemon_identities_invalid;

    /** Directory of the control (config "path"), 0 terminated. */
    char path[PATH_MAX];

    /** Set by ov_core_config_from_value if the configured path did not
     * fit in path (which is empty then): ov_core_create refuses such
     * a config instead of using the default path. */
    bool path_invalid;

    struct {

        /** Longest life of an entry in usec, 0: default. */
        uint64_t max_lifetime_usec;
        /** Longest wait for a thread lock in usec, 0: default. */
        uint64_t threadlock_timeout_usec;
        /** Capacity of the message queue, 0: default. */
        uint64_t message_queue_capacity;
        /** Longest wait for a response in usec, 0: default. */
        uint64_t response_usec;
        /** Number of threads, 0: default. */
        size_t threads;

    } limits; /**< Limits (config "limits"), each 0 for its default. */

    struct {

        /** Use LDAP (config "ldap/enabled"). */
        bool enabled;
        /** LDAP connection, and what is imported. Its password is kept for
         * the import, and wiped by ov_core_free. "time" ("HH:MM:SS") is
         * the one of the daily import, empty: none. */
        ov_ldap_config config;

    } ldap; /**< LDAP settings. */

    struct {

        /** Require user verification (PIN, biometrics) at the WebAuthn
         * login of the web page (config "webauthn" with
         * "require_user_verification", of the control or at the top level
         * as for ov_mfa). false: user presence is enough. */
        bool require_user_verification;

    } webauthn; /**< WebAuthn options of the web page. */

    /** Log messages of the daemons and of the control (config "messages":
     * "path", "key", "days", "max_mb"). Default: the directory log and the
     * file log.key within path, the directory /var/log/openvocs/messages if
     * path is below /etc. */
    ov_core_log_config log;

    /** Plugins for the web clients (config "plugins": "path", "load"). The
     * ones to load are left to the caller, they are used by ov_core_create
     * only. */
    ov_app_plugins_config plugins;

    /** Licensing configuration (config "license": "path", "public_key", "file",
     * "crl", "reload_interval_sec"). Automatically active when a compile-time
     * embedded Ed25519 public key is compiled into libov_license. All core
     * community modules of ov_core remain free; non-core daemons and all
     * loadable .so plugins require a valid license when active. */
    struct {

        ov_license_store_config config; /**< Files of the store */
        bool configured;                /**< "license" is configured */
        uint64_t reload_usec;           /**< 0: never reloaded */

    } license; /**< Licensing */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_core_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** The configuration of an ov_io for a control. Each change of the DB is sent to
    the vocs as a whole: if limits.max_send_queue_bytes is 0 it is set to the
    longest one (OV_CORE_CLIENT_MESSAGE_MAX) and the default of ov_io. With the
    latter alone a large one closed the connection if anything else was waiting
    to be sent, e.g. the change before it.

    @param config   as configured, everything else is left as it is */
ov_io_config ov_core_io_config(ov_io_config config);

/*----------------------------------------------------------------------------*/

/**
    Create the control and open its socket for daemons. To be called on the
    event loop thread. The password of config.ldap stays in the config of the
    caller: the caller wipes it.

    @returns NULL on error, e.g. if the socket is in use
*/
ov_core *ov_core_create(ov_core_config config);

/** Free a control: NULL on success, self if self is no ov_core. */
ov_core *ov_core_free(ov_core *self);

/**
    Optional relying party of the WebAuthn MFA of the web logins:
    "webauthn"/"rp_id" and "allowed_origins" of the control's config (or of
    input itself), see ov_webauthn_set_relying_party. To be called after
    ov_core_create with the config ov_core_config_from_value read.
*/
bool ov_core_set_webauthn_relying_party(ov_core *self, const ov_value *input);

/** data as ov_core, NULL if it is none. */
ov_core *ov_core_cast(const void *data);

/**
    Enable the events of the web clients (e.g. "get_daemons") for websockets
    at uri of domain. To be called on the event loop thread.
*/
bool ov_core_enable_websocket_events(ov_core *self, const char *domain,
                                        const char *uri);

/**
    Close callback for the connections of the webserver, to be used with the
    control as userdata. NULL if self is no ov_core.
*/
void (*ov_core_get_close_callback(ov_core *self))(void *userdata,
                                                        int socket);

/**
    Read the config from input ("control", "central" or the top level).

    loop and io are left to the caller. The plugins to load are part of input,
    which has to be there until ov_core_create was called. A "path" which does not fit in
    ov_core_config.path (PATH_MAX - 1 characters) is neither cut nor
    returned unterminated: path is the empty string then (all of it
    zero), path_invalid is set, and ov_core_create refuses the config
    instead of using the default path.
*/
ov_core_config ov_core_config_from_value(const ov_value *input);

/**
    Wipe and delete the bind password of LDAP ("ldap/password" of "control",
    "central" or the top level, the ones ov_core_config_from_value reads)
    from input: the caller keeps the config it read for the run, the
    password has no business there once ov_core_create has its own copy.

    @returns the number of passwords wiped
*/
size_t ov_core_config_wipe_secrets(ov_value *input);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_core_h */
