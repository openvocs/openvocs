/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_vocs_db_persistance_internal.h
        @author         Markus

        @date           2022-07-26

        Private internal declarations shared across the ov_vocs_db_persistance
        implementation modules (ov_vocs_db_persistance_core.c,
        ov_vocs_db_persistance_io.c, ov_vocs_db_persistance_ldap.c).
        Not installed publicly.

        ------------------------------------------------------------------------
*/
#ifndef ov_vocs_db_persistance_internal_h
#define ov_vocs_db_persistance_internal_h

#include "../include/ov_vocs_db_persistance.h"

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <lber.h>
#include <ldap.h>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/types.h>

#if defined(__linux__)
#include <sys/syscall.h>
#endif

#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_dir.h>
#include <ov_base/ov_error_codes.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_thread_lock.h>
#include <ov_base/ov_utils.h>
#include "../include/ov_callback.h"
#include <ov_net/ov_thread_loop.h>
#include <ov_net/ov_thread_message.h>
#include <ov_value/ov_value.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

/*----------------------------------------------------------------------------*/

#define OV_VOCS_DB_PERSISTANCE_MAGIC_BYTE 0x01db
#define IMPL_DEFAULT_LOCK_USEC (100 * 1000)          // 100ms
#define IMPL_DEFAULT_LDAP_TIMEOUT_USEC (5000 * 1000) // 5sec
/* state directory of the packages: /opt is read only for the services */
#define IMPL_DEFAULT_PATH "/var/lib/openvocs/db"

#define IMPL_AUTH_DIR "auth"
#define IMPL_STATE_FILE "state.json"
#define IMPL_AUTH_NEW_PREFIX IMPL_AUTH_DIR ".new."
#define IMPL_AUTH_OLD_PREFIX IMPL_AUTH_DIR ".old."
#define IMPL_STATE_TMP_PREFIX IMPL_STATE_FILE ".tmp."

#define IMPL_DIR_MODE (S_IRWXU)            // 0700
#define IMPL_FILE_MODE (S_IRUSR | S_IWUSR) // 0600

/* Longest id of a domain or project used as name of a directory */
#define IMPL_ID_MAX 255

/* Upper limits of the timeouts of the config, a timeout above is a
 * configuration error (and seconds * 1000 * 1000 must not overflow) */
#define IMPL_MAX_TIMEOUT_USEC (3600ULL * 1000 * 1000)  // 1 hour
#define IMPL_MAX_SNAPSHOT_SECONDS (366ULL * 24 * 3600) // 1 year

#define IMPL_MESSAGE_LDAP (OV_THREAD_MESSAGE_START_USER_TYPES + 0x1db)

/* A callback of an LDAP import which did not get its result within this
 * time is dropped by the registry (connect, StartTLS and bind may take
 * the network timeout each, the searches the request timeout each) */
#define IMPL_LDAP_CALLBACK_SLACK_USEC (30ULL * 1000 * 1000)

/* Key of the callback of an LDAP import: a number of the request, unique
 * within the persistance, and the uuid of the requester (for the timeout) */
#define IMPL_LDAP_KEY_FORMAT "%" PRIu64 ":%s"

/* Maximum concurrent in-flight LDAP import requests (matches thread_loop queue) */
#define IMPL_LDAP_IN_FLIGHT_MAX 100

/* Maximum size of a single config.json or state.json, read or written: what
 * was saved is to be loaded again. The limits of the parser for input of
 * others (nodes, depth) do not apply to these files. 1000 users with 1000 loops
 * each are 20 MB of state, 1000 roles and loops, each with each, 50 MB of
 * auth. */
#define IMPL_MAX_JSON_FILE_BYTES (512ULL * 1024ULL * 1024ULL)

/* The file I/O of a save may be replaced by a test which includes this
 * file, to make a save fail on the way. */
#ifndef IMPL_OPEN
#define IMPL_OPEN open
#endif

#ifndef IMPL_MKDIR
#define IMPL_MKDIR mkdir
#endif

/*----------------------------------------------------------------------------*/

typedef ov_value *(*ldap_fetch_function)(const ov_ldap_config *config,
                                         uint64_t timeout_usec);

/*----------------------------------------------------------------------------*/

struct ov_vocs_db_persistance {

    uint16_t magic_byte;
    ov_vocs_db_persistance_config config;

    ov_thread_lock lock;
    bool lock_init;

    /* Coordinates concurrent DB->persistance saves and DB->detach during free */
    struct ov_vocs_db_persistance *lifecycle_next;
    pthread_mutex_t ref_lock;
    pthread_cond_t ref_cond;
    bool ref_lock_init;
    bool freeing;
    size_t active_ops;
    size_t active_db_ops;
    _Atomic size_t ldap_in_flight;
    _Atomic uint64_t ldap_requests; // numbers the keys of the callbacks

    ov_thread_loop *thread_loop;

    struct {

        uint32_t auth_snapshot;
        uint32_t state_snapshot;

    } timer;

    /* Set if a load found data in auth/ it was not able to load. A save
     * would replace that data with whatever the DB contains (possibly
     * nothing), so saving is refused until a load succeeds. */
    bool save_blocked;
    bool state_save_blocked;

    /* the root dir (lock_path), flock'ed exclusively: one process per DB
     * (two replaced each other's changes with their snapshots), -1 if
     * none */
    int lock_fd;
    char lock_path[PATH_MAX];

    /* SHA-256 of the auth data (as JSON) last written to saved_auth_path:
     * a snapshot of the timer which finds the same data again writes
     * nothing (it wrote and synced the whole tree on the thread of the
     * event loop each time). A digest, not the data: that was a second
     * copy of all password hashes, kept for good and never wiped.
     * Used with the lock held. auth_writes counts the writes done. */
    uint8_t saved_auth_digest[32];
    bool saved_auth_set;
    char saved_auth_path[PATH_MAX];
    size_t auth_writes;

    /* The same for the state */
    uint8_t saved_state_digest[32];
    bool saved_state_set;
    char saved_state_path[PATH_MAX];
    size_t state_writes;

    /* Saves which nobody waits for are done by a thread: the event loop
     * stood still until the disk was done. Started with the first one,
     * guarded by ref_lock (and told by ref_cond). */
    struct {

        pthread_t thread;
        bool started;
        bool stop;
        bool busy;

        // what to save
        bool snapshot_auth;
        bool snapshot_state;
        bool all;

    } saver;

    /* A change of auth which was to be saved at once
     * (ov_vocs_db_persistance_i_save_auth) was not saved. Without
     * snapshots of auth the snapshot of the state saves it. Guarded by
     * ref_lock: set when the lock above could not be taken, too. A save
     * takes it before it takes the data out of the DB (it is never
     * cleared afterwards), and sets it again if the save fails. */
    bool auth_dirty;

    /* Used by the thread of the event loop only */
    ov_callback_registry *callbacks;

    /* LDAP I/O, done by the threads. Replaced by tests. */
    struct {

        ldap_fetch_function users;
        ldap_fetch_function roles;

        /* IMPL_LDAP_CALLBACK_SLACK_USEC, lowered by tests */
        uint64_t callback_slack_usec;

    } fetch;
};

/*----------------------------------------------------------------------------*/

struct thread_message_ldap {

    ov_thread_message public;
    ov_vocs_db_persistance *owner;

    ov_ldap_config config;
    uint64_t timeout_usec;

    ldap_fetch_function fetch_users;
    ldap_fetch_function fetch_roles;

    char *uuid;

    /* the key of the callback (IMPL_LDAP_KEY_FORMAT): not the uuid of the
     * requester, which is free again once the callback timed out - a new
     * request with the same uuid got the result of the old one */
    char *key;

    // the result is applied, and has to be saved by the thread
    bool applied;

    /* result */
    ov_value *users;
    ov_value *roles;
    uint64_t error_code;
    const char *error_message;
};

struct container_write {

    const char *path;
    bool is_project;
};

/*----------------------------------------------------------------------------*/
/* Inline utility helpers                                                     */
/*----------------------------------------------------------------------------*/

/* explicit_bzero is not available everywhere, the volatile writes are
 * not optimised away */
static inline void wipe(void *ptr, size_t size) {

    volatile unsigned char *p = ptr;

    while (size--)
        *p++ = 0;
}

static inline bool id_is_safe_path_component(const char *id) {

    if (!id)
        return false;

    size_t len = strnlen(id, IMPL_ID_MAX + 1);

    if ((0 == len) || (len > IMPL_ID_MAX))
        return false;

    if ('.' == id[0])
        return false;

    if (0 == strcasecmp(id, OV_VOCS_DB_PERSISTANCE_CONFIG_FILE))
        return false;

    for (size_t i = 0; i < len; i++) {

        unsigned char c = (unsigned char)id[i];

        if ((c < 0x20) || (0x7f == c) || ('/' == c) || ('\\' == c))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_vocs_db_persistance_io.c                     */
/*----------------------------------------------------------------------------*/

bool ov_vocs_db_persistance_i_save_config(const char *key, ov_value *item,
                                          void *data);
bool ov_vocs_db_persistance_i_persist_auth(ov_vocs_db_persistance *self);
/* As ov_vocs_db_persistance_i_persist_auth, but nothing is written if the
 * auth data is the one written last (and still there). */
bool ov_vocs_db_persistance_i_snapshot_auth(ov_vocs_db_persistance *self);
/* Lock the root dir exclusively, see lock_fd: by the first load (if it
 * exists) or save (create: the root is created if missing), kept until
 * free or until the root changes; true if held already. */
bool ov_vocs_db_persistance_i_lock_root(ov_vocs_db_persistance *self,
                                       bool create);

bool ov_vocs_db_persistance_i_persist_state(ov_vocs_db_persistance *self);
/* As ov_vocs_db_persistance_i_persist_state, but nothing is written if the
 * state is the one written last (and still there). */
bool ov_vocs_db_persistance_i_snapshot_state(ov_vocs_db_persistance *self);
ov_vocs_db_load_result
ov_vocs_db_persistance_i_load_unlocked(ov_vocs_db_persistance *self);

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_vocs_db_persistance_ldap.c                   */
/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_persistance_i_ldap_fetch_users(
    const ov_ldap_config *config, uint64_t timeout_usec);
ov_value *ov_vocs_db_persistance_i_ldap_fetch_roles(
    const ov_ldap_config *config, uint64_t timeout_usec);
bool ov_vocs_db_persistance_i_handle_in_thread(ov_thread_loop *loop,
                                               ov_thread_message *msg);
/* Timeout notification of the callback registry: answers the requester
 * of an LDAP import which timed out (OV_ERROR_TIMEOUT) */
void ov_vocs_db_persistance_i_ldap_timeout(void *userdata, const char *uuid,
                                           ov_callback cb);
bool ov_vocs_db_persistance_i_handle_in_loop(ov_thread_loop *loop,
                                             ov_thread_message *msg);

/* Mutual lifecycle detach with ov_vocs_db */
void ov_vocs_db_i_detach_persistance(ov_vocs_db *self,
                                     ov_vocs_db_persistance *persistance);
void ov_vocs_db_persistance_i_detach_db(ov_vocs_db_persistance *self);
bool ov_vocs_db_persistance_i_enter(ov_vocs_db_persistance *self);
void ov_vocs_db_persistance_i_leave(ov_vocs_db_persistance *self);
bool ov_vocs_db_persistance_i_save_auth(ov_vocs_db_persistance *self);
/* see auth_dirty */
void ov_vocs_db_persistance_i_set_auth_dirty(ov_vocs_db_persistance *self,
                                             bool dirty);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_vocs_db_persistance_internal_h */
