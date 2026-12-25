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
        @file           ov_core_admin.h
        @author         Markus Töpfer
        @date           2026-12-18

        Events of the admins of ov_cc for the vocs: the control (ov_core.h)
        sends them over the connection of the daemon (ov_core_client.h), the
        vocs (ov_vocs_api.h) answers them. They are the ones an admin has at a
        vocs as well (broadcast, monitor_state_mixer, db_get_clients), for all
        vocs at once.

        A daemon which takes them tells so with its register:

            { "event" : "register", "parameter" : {
                "type" : "vocs", "name" : "...",
                "admin_version" : OV_CORE_ADMIN_VERSION } }

        The control sends them to the daemons with a version it knows only. One
        without (an older vocs) is told as OV_CORE_ADMIN_NOT_SUPPORTED, and is
        sent nothing.

        A message to the clients:

            {
                "event"     : "admin_broadcast",
                "uuid"      : "...",
                "parameter" : {
                    "version" : 1,
                    "admin"   : "<user id of the admin at the control>",
                    "all"     : false,
                    "target"  : { "type" : "domain", "id" : "<id>" },
                    "message" : { ... }
                }
            }

            response    { "reached" : <number of clients> }

        The vocs sends message as the parameter of the event "broadcast" of
        type "system_broadcast" to its clients which registered for it, as it
        does for an admin there: to those whose user or role is of a domain
        the admin is admin of (projects within included). With "all" (an
        admin of the control, see ov_core.h) to all of them. "target" is
        optional, it restricts them to the clients whose

            "domain"    user or role is of the domain (its projects included)
            "project"   user or role is of the project
            "role"      role is this one
            "loop"      role has a permission for the loop

        The state of the clients:

            {
                "event"     : "admin_state",
                "uuid"      : "...",
                "parameter" : { "version" : 1, "admin" : "<id>", "all" : false }
            }

            response    {
                            "version"   : 1,
                            "mixer"     : { "mixer" : <ready>, "used" : <n> },
                            "proxies"   : <number of ICE proxies>,
                            "clients"   : { "<socket>" : { see db_get_clients
                                            of ov_vocs_api.h } },
                            "truncated" : false
                        }

        With the same clients as the broadcast without target, at most
        OV_CORE_ADMIN_CLIENTS_MAX: "truncated" tells that there were more.

        Neither of them reads or changes users, roles or loops of a DB: they are
        about the connections of the clients only.

        ------------------------------------------------------------------------
*/
#ifndef ov_core_admin_h
#define ov_core_admin_h

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Version of these events. Another one which is not compatible gets
 * another number: the control sends them to daemons of this one only. */
#define OV_CORE_ADMIN_VERSION 1

/** Key of the register, and of each response of admin_state. */
#define OV_CORE_ADMIN_KEY_CAPABILITY "admin_version"

/* Events, sent by the control, answered by the daemon */
#define OV_CORE_ADMIN_BROADCAST "admin_broadcast" /**< Event of the control. */
#define OV_CORE_ADMIN_STATE "admin_state"         /**< Event of the control. */

/* Keys of the parameter */
#define OV_CORE_ADMIN_KEY_VERSION "version" /**< Key of the parameter. */
#define OV_CORE_ADMIN_KEY_ADMIN "admin" /**< Key of the parameter. */
#define OV_CORE_ADMIN_KEY_ALL "all" /**< Key of the parameter. */
#define OV_CORE_ADMIN_KEY_TARGET "target" /**< Key of the parameter. */
#define OV_CORE_ADMIN_KEY_MESSAGE "message" /**< Key of the parameter. */

/* Keys of the responses */
#define OV_CORE_ADMIN_KEY_REACHED "reached" /**< Key of the responses. */
#define OV_CORE_ADMIN_KEY_MIXER "mixer" /**< Key of the responses. */
#define OV_CORE_ADMIN_KEY_PROXIES "proxies" /**< Key of the responses. */
#define OV_CORE_ADMIN_KEY_CLIENTS "clients" /**< Key of the responses. */
#define OV_CORE_ADMIN_KEY_TRUNCATED "truncated" /**< Key of the responses. */

/* Types of a target */
#define OV_CORE_ADMIN_TARGET_DOMAIN "domain" /**< Type of a target. */
#define OV_CORE_ADMIN_TARGET_PROJECT "project" /**< Type of a target. */
#define OV_CORE_ADMIN_TARGET_ROLE "role" /**< Type of a target. */
#define OV_CORE_ADMIN_TARGET_LOOP "loop" /**< Type of a target. */

/** Longest message of a broadcast, as JSON. */
#define OV_CORE_ADMIN_MESSAGE_MAX 4096

/** Most clients a daemon tells of in one response. */
#define OV_CORE_ADMIN_CLIENTS_MAX 500

/** Longest response of a daemon, as JSON: the control takes none which is
 * longer, and closes a connection with a message of more than 1 MB. */
#define OV_CORE_ADMIN_RESPONSE_MAX (512 * 1024)

/** Time the control waits for the daemons. */
#define OV_CORE_ADMIN_TIMEOUT_USEC (3ULL * 1000 * 1000)

/* What the control tells of each daemon (status) */
#define OV_CORE_ADMIN_OK "ok" /**< The daemon answered. */
/** The daemon has another OV_CORE_ADMIN_VERSION, or none. */
#define OV_CORE_ADMIN_NOT_SUPPORTED "not_supported"
#define OV_CORE_ADMIN_TIMEOUT "timeout" /**< No answer in time. */
/** The daemon answered an error, or could not be asked. */
#define OV_CORE_ADMIN_ERROR "error"
/** The answer was longer than OV_CORE_ADMIN_RESPONSE_MAX. */
#define OV_CORE_ADMIN_TOO_LARGE "too_large"
/** Not asked: more daemons than the control asks at once. */
#define OV_CORE_ADMIN_NOT_ASKED "not_asked"


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_core_admin_h */
