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
        @file           ov_vocs_api.h
        @author         Markus Töpfer
        @date           2026-12-13

        API of the clients (web browsers). It connects

            ov_vocs_frontend    the ICE proxies, media of the clients
            ov_vocs_backend     the mixers, loops the clients listen to
            ov_vocs_vad         the voice detection, optional
            ov_vocs_merge       the merges of loops, optional
            ov_vocs_db          users, roles, loops, and what the users set

        The clients connect to a websocket and log in with a user of the DB
        (or LDAP), see ov_app_enable_login. Then the events are:

            login           logout, extend_login_session, is_ldap_enabled,
                            authorize (role of the connection, once)

            get_ice_servers the TURN server(s) with a username and a
                            credential with an end, made of the secret shared
                            with the TURN server (see ov_vocs_turn.h). Error
                            1003 (not enabled) without "turn" in the config,
                            1000 if the secret cannot be read. The client uses
                            its own ICE servers then.

            media           media (type "request" is answered with the offer
                            of a proxy, "answer" is the one of the client),
                            candidate, end_of_candidates. The client is sent
                            candidate, end_of_candidates, and media_ready once
                            it may join loops.

            loops           db_get_role_loops, client_switch_loop_state,
                            client_switch_loop_volume, client_talking

            merges          merge_loops, unmerge_loops, loop_merges

            modules         is_module_enabled {"name":"<name of a plugin>"},
                            answered with {"name", "enabled"}: whether this
                            vocs loaded it (see ov_app_plugins_is_loaded)

            DB              db_get, db_get_user_roles, ..., to read what the
                            user may see, and db_set_user_data (see
                            ov_vocs_db_api.h)

            log             log messages of the client, which are forwarded to
                            ov_cc as the ones of this process:

                            {"messages":[{"uuid", "time", "host", "pid",
                            "application", "level", "file", "function",
                            "line", "message"}, ...]}, see ov_log_value.h

                            The client has to set all of them. ov_cc stores
                            the messages by its host and pid, which have to be
                            the same for the whole connection. Added here is
                            the origin: the user and its address. Either all
                            messages of an event are taken or none, 100 at
                            most, and 1000 (1 MB) within 10 seconds. After an
                            error they may be sent again later.

            admins          monitor_state_mixer, monitor_state_session,
                            db_get_clients, broadcast: about and to the
                            clients whose user or role is of a domain the
                            admin is admin of only. The admins of ov_cc have
                            the same from there, see
                            ov_vocs_api_control_admin.
                            db_get_clients tells of
                            OV_CORE_ADMIN_CLIENTS_MAX clients at most,
                            "truncated" (beside "result") whether there were
                            more. The parameter of a broadcast is an object of
                            OV_CORE_ADMIN_MESSAGE_MAX bytes of JSON at most,
                            OV_VOCS_API_BROADCAST_MAX of them within
                            OV_VOCS_API_BROADCAST_WINDOW_USEC per user (of all its connections)
                            (else OV_ERROR_CODE_MAX_ERROR).

        Each request is answered once. An error has a code and a description,
        for a loop to be switched the response tells the state it is in
        nevertheless.

        A connection has one media session at most: a session of some proxy
        and a mixer, which sends the mix to it. The connection is closed if
        one of them is lost, the client has to connect again. A session is
        requested after authorize only, and a user has limits.media_per_user
        of them at once, over all of its connections.

        The requests for one loop of a connection are done one after the
        other. Other clients are told by broadcasts: the ones which asked for
        the loops of their role about who joins, leaves and talks, the
        connections of the same user about states and volumes it changed.

        Users, roles, loops and layouts are changed at ov_cc only, passwords
        as well, see ov_vocs.h. Users log in here with LDAP ("ldap"), but they
        are imported by ov_cc.

        With a voice detection the clients which asked for the loops of their
        role are told when a loop becomes active or inactive:

            {"event":"vad","type":"loop_broadcast",
             "parameter":{"loop":"<id>","on":true}}

        Merges of loops (config "merge", see ov_vocs_merge.h):

            merge_loops     {"loops":["<id>","<id>"]}, answered with the "id"
                            of the merge. The role has to have the permission
                            to talk in both loops (else
                            OV_ERROR_CODE_AUTH_PERMISSION).
            unmerge_loops   {"id":"<id of the merge>"}, for each client with a
                            role, whatever its permissions are
            loop_merges     all merges, see ov_vocs_merge_to_value. From then
                            on the client is told them again after each
                            change, whether it has the loops or not:

            {"event":"loop_merges","type":"system_broadcast",
             "parameter":{"enabled":true,"available":true,"revision":7,
                          "merges":[...]}}

                            A message may overtake another one: the one with
                            the highest revision counts.

        Messages about recording and SIP are not part of this API.

        Plugins add events of their own, see ov_app_plugin.h.

        Threads: the events are processed by the workers of ov_app, the answers
        of proxies and mixers by the ones of frontend and backend. create, free
        and enable_websocket_events are to be called by the thread of the event
        loop.

        ------------------------------------------------------------------------
*/
#ifndef ov_vocs_api_h
#define ov_vocs_api_h

#include "ov_vocs_backend.h"
#include "ov_vocs_frontend.h"
#include "ov_vocs_merge.h"
#include "ov_vocs_turn.h"
#include "ov_vocs_vad.h"

#include <ov_app/ov_app_plugins.h>
#include <ov_io/ov_io.h>
#include <ov_ldap/ov_ldap.h>
#include <ov_net/ov_event_loop.h>
#include <ov_value/ov_value.h>
#include <ov_vocs_db/ov_vocs_db.h>

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Media sessions of one user at once, if not configured: some consoles of
 * the user, each one connected again while the former connection is not
 * closed yet. */
#define OV_VOCS_API_MEDIA_PER_USER_DEFAULT 10

/** Broadcasts an admin may send per connection within the window. */
#define OV_VOCS_API_BROADCAST_MAX 10
/** Window of OV_VOCS_API_BROADCAST_MAX in microseconds (10 s). */
#define OV_VOCS_API_BROADCAST_WINDOW_USEC (10ULL * 1000 * 1000)

/** Opaque API instance. */
typedef struct ov_vocs_api ov_vocs_api;

/** Configuration of ov_vocs_api_create. */
typedef struct ov_vocs_api_config {

    /** Event loop of the API, left to the caller (required). */
    ov_event_loop *loop;
    /** ov_io of the connections, left to the caller (required). */
    ov_io *io;

    /** DB, left to the caller (required). */
    ov_vocs_db *db;

    /** Manager of the ICE proxies (config "frontend"), created by the API,
     * which sets loop, io and callbacks. */
    ov_vocs_frontend_config frontend;

    /** Manager of the mixers (config "backend"), as the frontend. */
    ov_vocs_backend_config backend;

    /** Manager of the voice detection (config "vad"), as the frontend. Not
     * used without a socket. */
    ov_vocs_vad_config vad;

    /** Manager of the merges of loops (config "merge"), as the frontend. Not
     * used without a socket. */
    ov_vocs_merge_config merge;

    struct {

        /** Directory to keep the sessions of the logins in, which have to
         * outlast a restart. Empty: /var/lib/openvocs/sessions. */
        char path[PATH_MAX];

    } session; /**< Sessions (config "session"). */

    struct {

        bool enabled;          /**< Passwords are checked by LDAP. */
        ov_ldap_config config; /**< See ov_ldap_config_from_value. */

    } ldap; /**< LDAP (config "ldap"). */

    /** Second factor required to log in (config "mfa"). */
    bool mfa;

    struct {

        /** With mfa: the user has to be verified by the authenticator (PIN,
         * biometrics), see ov_app_config.webauthn. */
        bool require_user_verification;

    } webauthn; /**< WebAuthn (config "webauthn"). */

    /** Passwords with an end for the TURN server (config "turn"), see
     * ov_vocs_turn.h. Not used without secret and urls. */
    ov_vocs_turn_config turn;

    struct {

        /** Number of threads, 0: default (number of processors). */
        size_t threads;

        /** Media sessions of one user at once, over all of its connections
         * (config "media_per_user"), 0: OV_VOCS_API_MEDIA_PER_USER_DEFAULT.
         * Each session takes a mixer. */
        size_t media_per_user;

    } limits; /**< Limits (config "limits"), each 0 for its default. */

    /** Plugins (config "plugins"). The path is NOT read from the config, which
     * is the one ov_cc sent: whoever may change it there chooses among the
     * plugins installed at this host, but cannot run other code. */
    ov_app_plugins_config plugins;

    struct {

        ov_license_store_config config; /**< Files of the store */
        bool configured;                /**< "license" is configured */

    } license; /**< Optional license config for plugin gating */

    struct {

        void *userdata; /**< Passed to the callbacks. */

        /** Optional: a plugin changed users, roles or loops of the DB. Called
         * by any thread. */
        void (*db_changed)(void *userdata);

    } callback; /**< Callbacks, left to the caller. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_vocs_api_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
    Create an API with its frontend and backend.

    @returns NULL on error, e.g. if one of the sockets is in use
*/
ov_vocs_api *ov_vocs_api_create(ov_vocs_api_config config);

/**
    Close all connections and free the API, its frontend and backend.

    @returns NULL on success, self if self is no ov_vocs_api
*/
ov_vocs_api *ov_vocs_api_free(ov_vocs_api *self);

/** data as ov_vocs_api, NULL if it is none. */
ov_vocs_api *ov_vocs_api_cast(const void *data);

/**
    Read the config from input:

        {
            "frontend" : { see ov_vocs_frontend_config_from_value },
            "backend"  : { see ov_vocs_backend_config_from_value },
            "vad"      : { see ov_vocs_vad_config_from_value },
            "merge"    : { see ov_vocs_merge_config_from_value },
            "session"  : { "path" : "<directory>" },
            "ldap"     : { "enabled" : false, see ov_ldap_config_from_value },
            "mfa"      : false,
            "turn"     : { see ov_vocs_turn_config_from_value },
            "limits"   : { "threads" : 0, "media_per_user" : 0 },
            "plugins"  : { "load" : { see ov_app_plugins.h } }
        }

    loop, io and db are left to the caller. The plugins are part of input, which
    has to be there until ov_vocs_api_create was called.
*/
ov_vocs_api_config ov_vocs_api_config_from_value(const ov_value *input);

/**
    Optional relying party of the WebAuthn MFA of the logins (with "mfa"):
    "webauthn"/"rp_id" and "allowed_origins" of config, see
    ov_webauthn_set_relying_party. ov_vocs calls it with the configuration
    the control assigned.
*/
bool ov_vocs_api_set_webauthn_relying_party(ov_vocs_api *self,
                                            const ov_value *config);

/** Accept clients at the websocket uri of domain, which has to be one of the
 * webserver of io. */
bool ov_vocs_api_enable_websocket_events(ov_vocs_api *self, const char *domain,
                                         const char *uri);

/** To be called for a user whose password was changed within the DB, or who
 * was deleted there. The sessions are dropped (see ov_app_drop_sessions), and
 * all connections of the user are closed, which releases their media: whoever
 * logged in with the former password is not to go on, as at ov_cc. The
 * password is changed at ov_cc, so none of the connections here is the one
 * which changed it. */
void ov_vocs_api_drop_user(ov_vocs_api *self, const char *user);

/** To be called once users, roles or loops of the DB were changed: the voice
 * detection gets the loops, clients who lost their role are closed, and whoever
 * lost the permission for a loop leaves it, or is not heard there any more. */
void ov_vocs_api_update_rights(ov_vocs_api *self);

/**
    An event of the admins of the control, OV_CORE_ADMIN_BROADCAST or
    OV_CORE_ADMIN_STATE with its parameter (see ov_core_admin.h). For the
    connection to the control only: no client gets here, these are no events
    of the clients. The admin is checked with the DB of the vocs (but with
    "all"), the clients are chosen here. The DB is neither read for anything
    else nor changed. Any thread but one which holds a lock of the API.

    @param self       the API
    @param event      OV_CORE_ADMIN_BROADCAST or OV_CORE_ADMIN_STATE
    @param parameter  parameter of the event
    @param out        set to the response, to be freed by the caller
    @returns 0 or an error code: OV_ERROR_CODE_AUTH if the admin is admin of no
    domain here, OV_ERROR_CODE_PARAMETER_ERROR without admin, with a message
    which is no object or longer than OV_CORE_ADMIN_MESSAGE_MAX, or with a
    target which is none
*/
uint64_t ov_vocs_api_control_admin(ov_vocs_api *self, const char *event,
                                   const ov_value *parameter, ov_value **out);

/** Number of ICE proxies registered. */
size_t ov_vocs_api_count_proxies(const ov_vocs_api *self);

/** Number of mixers ready, and of the ones used by some client. */
ov_mixer_registry_count ov_vocs_api_count_mixers(const ov_vocs_api *self);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_vocs_api_h */
