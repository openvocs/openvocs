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
        @file           ov_vocs_merge.h
        @author         Markus Töpfer
        @date           2026-12-22

        @brief          Manager of the merges of loops (ov_cc_merge).

        A merge has two loops: whatever is said in one of them is heard in the
        other one as well. The audio is forwarded by the service ov_cc_merge,
        between the multicast groups of both loops.

        ov_cc_merge connects to the socket, logs in with the password and
        registers. It is told all merges, again after each change of them:

            {"event":"merges","parameter":{"merges":{"<id>":{"loops":[
                {"id":"loop1","multicast":{"host":"239.255.0.1","port":12345}},
                {"id":"loop2","multicast":{...}}]}}}}

        and tells which of them are active, i.e. audio is forwarded:

            {"event":"merge","parameter":{"id":"<id>","active":true}}

        If it is gone no merge is active, and all are again once it is back.
        One ov_cc_merge is used at a time, the register of another one is
        refused as long as it is there.

        A loop is part of one merge at most. The merges are kept in memory
        only: the DB is the one of ov_cc and is not changed. A restart of the
        vocs, or another configuration of it, ends all of them.

        Functions marked with (any thread) may be called by any thread, the
        other ones by the thread of the event loop only.

        ------------------------------------------------------------------------
*/
#ifndef ov_vocs_merge_h
#define ov_vocs_merge_h

#include <ov_base/ov_id.h>
#include <ov_io/ov_io.h>
#include <ov_net/ov_event_loop.h>
#include <ov_value/ov_value.h>
#include <ov_vocs_db/ov_vocs_db.h>

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Merges at once. */
#define OV_VOCS_MERGE_MAX 100

/** Opaque instance. */
typedef struct ov_vocs_merge ov_vocs_merge;

/** Configuration of ov_vocs_merge_create. */
typedef struct ov_vocs_merge_config {

    /** Event loop, left to the caller (required). */
    ov_event_loop *loop;
    /** ov_io of the connections, left to the caller (required). */
    ov_io *io;
    /** DB with the loops, left to the caller (required). */
    ov_vocs_db *db;

    /** Socket ov_cc_merge connects to, with its TLS settings (required). */
    ov_io_socket_config listener;

    /** Config "plaintext": a login over TCP at a host other than a loopback
     * address is accepted (see ov_peer_login_socket_allowed). */
    bool plaintext;

    struct {

        /** File with the password ov_cc_merge has to log in with (required). */
        char path[PATH_MAX];

    } password; /**< Login (config "password"). */

    struct {

        void *userdata; /**< Passed to the callback. */

        /** Something ov_vocs_merge_to_value returns was changed, but not by
         * ov_vocs_merge_add or ov_vocs_merge_remove: the ones who call these
         * know. Called by the thread of the event loop, without any lock. */
        void (*changed)(void *userdata);

        /** For later versions, MUST be 0. */
        void (*reserved[4])(void);

    } callback; /**< Callback, optional. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_vocs_merge_config;

/** Create the manager and open its socket. @returns NULL on error */
ov_vocs_merge *ov_vocs_merge_create(ov_vocs_merge_config config);

/** Close all connections and free the manager.
 * @returns NULL on success, self if self is no ov_vocs_merge or in use */
ov_vocs_merge *ov_vocs_merge_free(ov_vocs_merge *self);

/** data as ov_vocs_merge, NULL if it is none. */
ov_vocs_merge *ov_vocs_merge_cast(const void *data);

/**
    Read the config from input:

        {
            "socket"   : { "host" : "127.0.0.1", "port" : 11614,
                           "type" : "TCP" },
            "password" : { "path" : "<password file>" }
        }

    loop, io, db and callback are left to the caller.
*/
ov_vocs_merge_config ov_vocs_merge_config_from_value(const ov_value *input);

/**
    Merge two loops (any thread). Whether the user may do so is up to the
    caller. ov_cc_merge is told by the next ov_vocs_merge_send.

    @param self  manager
    @param loops ids of the loops
    @param user  who merges them, shown to all
    @param role  of the user, may be NULL
    @param id    set to the id of the merge
    @returns 0, or an error code: OV_ERROR_CODE_NOT_ENABLED_ERROR without
    ov_cc_merge, OV_ERROR_CODE_ALREADY_SET if one of the loops, or its group, is
    part of a merge, OV_ERROR_CODE_PARAMETER_ERROR if these are no two loops
    with different multicast groups
*/
uint64_t ov_vocs_merge_add(ov_vocs_merge *self, const char *const loops[2],
                           const char *user, const char *role, ov_id id);

/** End a merge (any thread). ov_cc_merge is told by the next
 * ov_vocs_merge_send.
 * @param self manager
 * @param id   of the merge, as set by ov_vocs_merge_add()
 * @param user who ends it, for the log
 * @returns 0, or an error code: OV_ERROR_CODE_NOT_FOUND */
uint64_t ov_vocs_merge_remove(ov_vocs_merge *self, const char *id,
                              const char *user);

/** Tell ov_cc_merge the merges, if they were changed since it was told. To be
 * called again and again. */
void ov_vocs_merge_send(ov_vocs_merge *self);

/** To be called once loops of the DB were changed: merges of loops which are
 * gone end, the ones of loops with another group use this one. ov_cc_merge
 * is told by the next ov_vocs_merge_send. */
void ov_vocs_merge_update_loops(ov_vocs_merge *self);

/**
    All merges, as they are told to the clients (any thread):

        {
            "enabled"   : true,     // self is not NULL
            "available" : true,     // ov_cc_merge is there
            "revision"  : 7,        // higher after each change
            "merges"    : [ {
                "id"      : "<id>",
                "loops"   : [ { "id" : "loop1", "name" : "Loop 1" }, {...} ],
                "user"    : "alice",
                "role"    : "flight",
                "created" : 1766400000, // seconds since 1970
                "active"  : true
            } ]
        }

    @returns the value, also if self is NULL, or NULL on error
*/
ov_value *ov_vocs_merge_to_value(ov_vocs_merge *self);

/** True if some ov_cc_merge is registered (any thread). */
bool ov_vocs_merge_is_connected(ov_vocs_merge *self);

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_vocs_merge_h */
