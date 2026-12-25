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
        @file           ov_core.c
        @author         Markus Töpfer
        @date           2026-12-07


        ------------------------------------------------------------------------
*/
#include "../include/ov_core.h"
#include "../include/ov_core_config_store.h"
#include "../include/ov_core_log.h"
#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_utils.h>
#include <ov_base/ov_thread_lock.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_dir.h>
#include <ov_base/ov_error_codes.h>
#include <ov_base/ov_file.h>
#include <ov_base/ov_id.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_time.h>

#include "../include/ov_socket_json.h"

#include <ov_app/ov_app.h>
#include <ov_app/ov_app_protocol.h>
#include <ov_app/ov_core_admin.h>
#include <ov_app/ov_core_client.h>
#include <ov_app/ov_peer_login.h>
#include <ov_auth/ov_auth_throttle.h>
#include <ov_auth/ov_password.h>
#include <ov_vocs_db/ov_vocs_db_api.h>
#include <ov_vocs_db/ov_vocs_db_changes.h>
#include <ov_vocs_db/ov_vocs_json.h>
#include <ov_vocs_db/ov_disk_format.h>
#include <ov_net/ov_timer_keep.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAGIC_BYTES 0xf00f

/* Interval to look for changes of the DB: all of them within are distributed
 * at once, as each update contains the whole DB */
#define CHECK_USEC 250000

/* The connection a daemon registered with, within its data (private) */
#define KEY_CONNECTION "_connection"

/* What a daemon tells about itself, see ov_core_client_set_info */
#define KEY_INFO "info"

/* frees the control (replaced by tests, which look at what is freed) */
#ifndef OV_CORE_FREE
#define OV_CORE_FREE ov_data_pointer_free
#endif

// messages of vocs remembered, see db.accepted
#define ACCEPTED_MAX 64
#define ACCEPTED_FILE "accepted.json"

// within the path of the control, see reset_mfa_by_file
#define RESET_MFA_FILE "reset_mfa"
#define RESET_MFA_MAX_BYTES 65536

/* Events of the admins for the vocs, see ov_core_admin.h: requests of the web
 * clients open at once, vocs asked by one of them, and admins whose last
 * request is remembered, see admin_start */
#define ADMIN_OPEN_MAX 8
#define ADMIN_VOCS_MAX 64
#define ADMIN_LAST_MAX 64

/* Time between two requests of one admin (replaced by tests) */
#ifndef ADMIN_INTERVAL_USEC
#define ADMIN_INTERVAL_USEC (1000ULL * 1000)
#endif

/* Longest error description of a vocs which is told to the admin */
#define ADMIN_DESC_MAX 200

/* A vocs asked for a request of an admin */
typedef struct AdminVocs {

    int socket;
    int64_t connection; // id of the connection it registered with
    char name[OV_CORE_DAEMON_NAME_SIZE];
    ov_value *answer; // what is told of it, NULL: not answered yet

} AdminVocs;

/* A request of an admin of the web clients to each vocs */
typedef struct AdminRequest {

    bool used;
    char uuid[37]; // of the messages to the vocs, a new one
    char event[32];
    char admin[256];
    bool all;

    int socket;          // of the web client
    uint64_t connection; // id of its connection
    ov_value *request;   // event and uuid of the web client, to be answered

    uint64_t start_usec;
    ov_value *told; // vocs which were not asked, see admin_start

    size_t count;
    AdminVocs vocs[ADMIN_VOCS_MAX];

} AdminRequest;

struct ov_core {

    uint16_t magic_bytes;
    ov_core_config config;

    ov_core_config_store *config_store;
    ov_core_log *log;

    struct {

        ov_license_store *store;
        uint64_t next_reload_usec;
        atomic_bool check_daemons;

    } license;

    int socket;

    struct {

        ov_app *app;
        ov_app_plugins *plugins; // of app

    } web;

    struct {

        ov_socket_json *sockets;
        ov_app *app;
        atomic_bool registered; // some daemon, see drop_closed

    } daemon;

    struct {

        uint32_t timer;
        atomic_bool changed; // by some worker, see cb_check

        /* Sockets of the vocs which registered and wait for the DB. It is sent
         * by the thread of the event loop only: what a worker sends is queued,
         * and an older DB replaced the newer one sent meanwhile. */
        ov_value *waiting;

        // users to be logged out, as a vocs changed their password
        ov_value *users;

        /* Messages with changes which were accepted: one whose answer was lost
         * with the connection is sent again, and brought back what somebody
         * else deleted meanwhile. Each with the vocs which sent it, as it is
         * there again with another connection: the same uuid of another vocs
         * is not this message, and its changes were not applied. */
        struct {

            char uuid[37];
            char user[256];
            char name[OV_CORE_DAEMON_NAME_SIZE];

        } accepted[ACCEPTED_MAX];

        size_t next; // the oldest one, replaced by the next

        ov_thread_lock lock; // of waiting, users and accepted

        /* Held while changes are looked up, applied and remembered: the same
         * message may be used by two workers at once, if it was sent again with
         * another connection */
        pthread_mutex_t apply;

        time_t next_import;  // from LDAP, 0: never
        time_t retry_import; // of one which failed, 0: none

        // one failed, set by cb_imported
        atomic_bool import_failed;

        /* ov_vocs_db_rehashed when last seen by cb_check: a hash replaced at
         * a login is a change of the DB as well */
        uint64_t rehashed;

    } db;

    /* Requests of admins to the vocs (see ov_core_admin.h). Started by the
     * workers of the web app, answers taken by the ones of the daemon app,
     * finished by the thread of the event loop (see admin_finish): the workers
     * of the daemon app do not use the web app, see ov_core_free. */
    struct {

        pthread_mutex_t lock; // of all of them
        AdminRequest open[ADMIN_OPEN_MAX];

        struct {

            char user[256];
            uint64_t usec;

        } last[ADMIN_LAST_MAX]; // the last request of an admin

        size_t next_last; // the oldest one, replaced by the next

    } admin;

};

/*----------------------------------------------------------------------------*/

static void cb_websocket_close(void *userdata, int socket){

    ov_core *self = ov_core_cast(userdata);
    if (!self) goto error;

    UNUSED(socket);

error:
    return;
}

/*----------------------------------------------------------------------------*/

static void cb_daemon_app_close(void *userdata, int socket){

    ov_core *self = ov_core_cast(userdata);
    if (!self) goto error;

    ov_socket_json_drop(self->daemon.sockets, socket);

error:
    return;
}

/*----------------------------------------------------------------------------*/


/* Data of the daemon registered at socket, NULL if there is none. A worker may
 * store the registration of a connection which was closed meanwhile: the next
 * one at the socket is not that daemon. */
static ov_value *get_daemon(ov_core *self, int socket){

    ov_value *data = ov_socket_json_get(self->daemon.sockets, socket);
    if (!data) return NULL;

    const uint64_t id = ov_app_get_connection_id(self->daemon.app, socket);

    if ((0 == id) ||
        ((int64_t)id != ov_value_get_int(
                            ov_value_object_get(data, KEY_CONNECTION))))
        return ov_value_free(data);

    ov_value_object_del(data, KEY_CONNECTION);
    return data;
}

/*----------------------------------------------------------------------------*/

static bool is_listed(const char *user,
                      char const list[OV_CORE_MAX_DAEMON_USERS][256]){

    bool ok = false;

    for (size_t i = 0; user && !ok && (i < OV_CORE_MAX_DAEMON_USERS); i++)
        ok = (0 != list[i][0]) && (0 == strcmp(user, list[i]));

    return ok;
}

/* Admin of the control itself: the configurations of all daemons (passwords
 * within), and the DB with the password hashes of all domains. One of the
 * config "admins" only: without it there is none (the admin of a domain is
 * none, it was up to 4.6.3). The admin of a project is none. */
static bool is_control_admin(ov_core *self, const char *user){

    if (!user || !self->config.db) return false;

    /* One which was deleted may still be logged in. One of LDAP is none,
     * whatever its name: its owner in the directory logged in with LDAP
     * (an import before the name was reserved, see reserve_config_users) */
    return is_listed(user, self->config.admins) &&
           ov_vocs_db_entity_exists(self->config.db, OV_VOCS_DB_USER, user) &&
           !ov_vocs_db_user_is_ldap(self->config.db, user);
}

/* Users of the config, who log in at the control with rights of its own:
 * admins, daemon_users and vocs_users */
static bool is_config_user(const ov_core *self, const char *user){

    return is_listed(user, self->config.admins) ||
           is_listed(user, self->config.daemon_users) ||
           is_listed(user, self->config.vocs_users);
}

/* A user of the config is changed, created or deleted at the web by an admin
 * of the control only (see ov_vocs_db_api_call): else the admin of its domain
 * set its password, or created one of its name, and got its rights. */
static bool web_may_change_user(const ov_vocs_db_api_call *call,
                                const char *other){

    ov_core *self = ov_core_cast(call->userdata);

    return self && other &&
           (!is_config_user(self, other) || is_control_admin(self, call->user));
}

/* A domain is a tenant of its own: created by an admin of the control only,
 * not by the admin of some other domain */
static bool web_may_create_domain(const ov_vocs_db_api_call *call){

    ov_core *self = ov_core_cast(call->userdata);
    return self && is_control_admin(self, call->user);
}

/*----------------------------------------------------------------------------*/

/* Any user of the DB may log in, the configuration of a daemon (which may have
 * passwords within) is for admins and for the users of the daemons only
 *
 * @param vocs  as a vocs, which gets the password hashes of all users: the
 *              ones of "vocs_users" and the admins only, never any other of
 *              daemon_users. Else any service which was taken over could
 *              register as one. */
static bool is_daemon_user(ov_core *self, int socket, bool vocs){

    bool ok = false;
    char *user = ov_app_get_user(self->daemon.app, socket);

    /* The user may have been deleted since the login, which is checked against
     * the DB only (no LDAP here) */
    if (user && self->config.db &&
        !ov_vocs_db_entity_exists(self->config.db, OV_VOCS_DB_USER, user))
        user = ov_data_pointer_free(user);

    /* A user of LDAP is no user of the config (see is_control_admin) */
    if (user && self->config.db &&
        ov_vocs_db_user_is_ldap(self->config.db, user))
        user = ov_data_pointer_free(user);

    if (!user) return false;

    ok = is_listed(user, self->config.vocs_users) ||
         (!vocs && is_listed(user, self->config.daemon_users));

    ok = ok || is_control_admin(self, user);

    ov_data_pointer_free(user);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* Type or name of a daemon: logged, and the key of its configuration. Printable
 * ASCII without spaces, so that no daemon writes lines of its own to the log.
 *
 * @param size  of the buffer it has to fit in, with its end */
static bool is_daemon_id(const char *str, size_t size){

    if (!str || (0 == str[0]) || (size <= strlen(str))) return false;

    for (; *str; str++)
        if ((*str < 0x21) || (*str > 0x7e)) return false;

    return true;
}

/*----------------------------------------------------------------------------*/

/* Whether the user at socket may be this daemon: one with entries within
 * daemon_identities as one of them only. Else whoever got the password of
 * one service registered as any other, and got its configuration. */
static bool may_register_as(ov_core *self, int socket, const char *type,
                            const char *name){

    char *user = ov_app_get_user(self->daemon.app, socket);
    if (!user) return false;

    bool bound = false;
    bool ok = false;

    for (size_t i = 0; !ok && (i < OV_CORE_MAX_DAEMON_IDENTITIES); i++) {

        const char *as_user = self->config.daemon_identities[i].user;
        const char *as_type = self->config.daemon_identities[i].type;
        const char *as_name = self->config.daemon_identities[i].name;

        if ((0 == as_user[0]) || (0 != strcmp(user, as_user))) continue;

        bound = true;
        ok = ((0 == as_type[0]) || (0 == strcmp(type, as_type))) &&
             ((0 == as_name[0]) || (0 == strcmp(name, as_name)));
    }

    ov_data_pointer_free(user);
    return ok || !bound;
}

static bool has_identities(const ov_core_config *config){

    for (size_t i = 0; i < OV_CORE_MAX_DAEMON_IDENTITIES; i++)
        if (0 != config->daemon_identities[i].user[0]) return true;

    return false;
}

/*----------------------------------------------------------------------------*/

/* A daemon registered may stay as long as it could register again, as what it
 * registered as: a vocs as one of vocs_users (or an admin). Its user may have
 * been deleted, or have lost the right, since: it got configurations, with
 * the passwords within, for as long as its connection was open. */
static bool may_stay(ov_core *self, int socket){

    ov_value *daemon = get_daemon(self, socket);
    const char *type = ov_value_get_string(ov_value_object_get(daemon, "type"));
    const bool vocs = type && (0 == strcmp(type, "vocs"));
    daemon = ov_value_free(daemon);

    if (is_daemon_user(self, socket, vocs)) return true;

    ov_log_error("daemon at socket %i is closed: its user was deleted or may "
                 "not register any more", socket);

    return false;
}

/*----------------------------------------------------------------------------*/

/* Longest message with them, changed by the tests only */
static size_t update_max = OV_CORE_CLIENT_MESSAGE_MAX;

/* Send users, roles and loops to each vocs of sockets. The password hashes of
 * all users are within: for whoever may register only, which was checked once
 * before. (They were for admins only: a vocs of ov_config.sh, which logs in as
 * ov_services, got none.) By the thread of the event loop.
 *
 * @returns false if there was no copy of the DB to be sent */
static bool send_auth(ov_core *self, const int *sockets, size_t count){

    if (!self->config.db) return true;

    bool ok = true;

    // created once for all of them
    ov_value *msg = NULL;

    for (size_t i = 0; i < count; i++) {

        const int socket = sockets[i];

        if (!is_daemon_user(self, socket, true)) {
            ov_log_error("vocs at socket %i gets no users: its user is "
                         "neither an admin nor one of control/vocs_users",
                         socket);
            continue;
        }

        if (!msg) {

            msg = ov_value_api_message_create("update_configuration", NULL, 0);
            ov_value *par = ov_value_api_set_parameter(msg);
            ov_value *auth =
                ov_vocs_db_eject(self->config.db, OV_VOCS_DB_TYPE_AUTH);

            if (!auth || !ov_value_object_set(par, "auth", auth)) {
                ov_value_free(auth);
                ov_log_error("failed to create the users for the vocs");
                ok = false;
                break;
            }

            /* The vocs closes the connection with a longer one, registers
             * again, and would get it again, for ever */
            char *json = ov_value_json_encode(msg);
            const size_t size = json ? strlen(json) : 0;
            if (json) ov_arch_explicit_bzero(json, size);
            free(json);

            if (update_max < size) {
                ov_log_error("users, roles and loops (%zu bytes) are more than "
                             "a vocs takes (%zu): not sent, each vocs goes on "
                             "with the ones it has, so whoever was deleted or "
                             "changed since can log in there as before. Make "
                             "the DB smaller, e.g. the layouts of the roles",
                             size, update_max);
                break;
            }
        }

        if (ov_app_send(self->daemon.app, socket, msg))
            ov_log_info("users, roles and loops sent to the vocs at socket %i",
                        socket);
        else
            ov_log_error("failed to send the users to socket %i", socket);
    }

    ov_value_free(msg);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* Send the DB to the vocs at socket soon, see send_changes. By a worker */
static void send_auth_later(ov_core *self, int socket){

    bool ok = false;
    ov_value *item = ov_value_number(socket);

    if (item && ov_thread_lock_lock(&self->db.lock)) {

        if (!self->db.waiting) self->db.waiting = ov_value_array();
        ok = ov_value_array_push(self->db.waiting, item);
        ov_thread_lock_unlock(&self->db.lock);
    }

    if (ok) return;

    ov_value_free(item);
    atomic_store(&self->db.changed, true); // to each of them, this one too
}

/*----------------------------------------------------------------------------*/

static bool add_vocs(const void *key, void *val, void *data){

    // (the key is the socket: NULL is socket 0)

    const char *type = ov_value_get_string(ov_value_object_get(val, "type"));
    if (!type || (0 != strcmp(type, "vocs"))) return true;

    ov_value *socket = ov_value_number((double)(intptr_t)key);
    if (ov_value_array_push(data, socket)) return true;

    ov_value_free(socket);
    return false;
}

static bool send_auth_to(ov_core *self, const ov_value *sockets){

    const size_t count = ov_value_array_count(sockets);
    if (0 == count) return true;

    int *list = calloc(count, sizeof(int));
    if (!list) {
        ov_log_error("no vocs gets the changes of the DB");
        return false;
    }

    for (size_t i = 0; i < count; i++)
        list[i] = (int)ov_value_get_number(ov_value_array_get(sockets, i));

    const bool ok = send_auth(self, list, count);
    free(list);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* Save the changes of the DB, and send them to each vocs. By the thread of the
 * event loop, which does not wait for the disk. */
static void distribute(ov_core *self){

    // created entities and layouts are not saved by the DB itself
    if (self->config.persistance &&
        !ov_vocs_db_persistance_save_later(self->config.persistance))
        ov_log_error("failed to save the changes of the DB");

    /* Not sent within for_each: a connection which fails may be closed at
     * once, which drops it from the sockets */
    ov_value *sockets = ov_value_array();

    bool ok = ov_socket_json_for_each(self->daemon.sockets, sockets, add_vocs);
    if (!ok) ov_log_error("not each vocs gets the changes of the DB");

    ok = send_auth_to(self, sockets) && ok;
    ov_value_free(sockets);

    // once more with the next cb_check, some vocs kept the former users
    if (!ok) atomic_store(&self->db.changed, true);
}

/*----------------------------------------------------------------------------*/

static void send_changes(ov_core *self){

    ov_value *waiting = NULL;

    if (ov_thread_lock_lock(&self->db.lock)) {
        waiting = self->db.waiting;
        self->db.waiting = NULL;
        ov_thread_lock_unlock(&self->db.lock);
    }

    // (the ones which wait are registered: they get it as well)
    if (atomic_exchange(&self->db.changed, false))
        distribute(self);
    else if (!send_auth_to(self, waiting))
        atomic_store(&self->db.changed, true);

    ov_value_free(waiting);
}

/*----------------------------------------------------------------------------*/

static bool add_socket(const void *key, void *val, void *data){

    UNUSED(val);

    // (the key is the socket: NULL is socket 0)

    ov_value *socket = ov_value_number((double)(intptr_t)key);
    if (ov_value_array_push(data, socket)) return true;

    ov_value_free(socket);
    return false;
}

/* A daemon may have been registered by a worker after its connection was closed.
 * By the thread of the event loop, which closes them: each one which is closed
 * is found. */
static void drop_closed(ov_core *self){

    ov_value *sockets = ov_value_array();

    if (!ov_socket_json_for_each(self->daemon.sockets, sockets, add_socket))
        atomic_store(&self->daemon.registered, true); // once more

    for (size_t i = 0; i < ov_value_array_count(sockets); i++) {

        int socket = (int)ov_value_get_number(ov_value_array_get(sockets, i));

        if (0 == ov_app_get_connection_id(self->daemon.app, socket))
            ov_socket_json_drop(self->daemon.sockets, socket);
    }

    ov_value_free(sockets);
}

/*----------------------------------------------------------------------------*/

/* Close the daemons which may not stay after a change of the DB. By the thread
 * of the event loop. */
static void drop_refused(ov_core *self){

    ov_value *sockets = ov_value_array();

    // (the events of a daemon check it as well)
    if (!ov_socket_json_for_each(self->daemon.sockets, sockets, add_socket))
        ov_log_error("not each daemon is checked after a change of the DB");

    for (size_t i = 0; i < ov_value_array_count(sockets); i++) {

        int socket = (int)ov_value_get_number(ov_value_array_get(sockets, i));

        if ((0 != ov_app_get_connection_id(self->daemon.app, socket)) &&
            !may_stay(self, socket))
            ov_app_close(self->daemon.app, socket);
    }

    ov_value_free(sockets);
}

/*----------------------------------------------------------------------------*/

static bool daemon_license_allowed(ov_core *self, const char *type,
                                   char *reason, size_t reason_size) {

    if (reason && reason_size > 0) reason[0] = '\0';
    if (!self || !self->license.store) return true;

    const char *feature = ov_license_feature_for_daemon(type);
    if (!feature) return true; // core community module of ov_core: always free

    return OV_LICENSE_OK ==
           ov_license_store_check_feature(self->license.store, feature, 0,
                                          reason, reason_size);
}

/* Close any non-core daemons whose license expired or was revoked. By the
 * thread of the event loop. */
static void drop_unlicensed_daemons(ov_core *self) {

    if (!self || !self->license.store) return;

    ov_value *sockets = ov_value_array();
    if (!ov_socket_json_for_each(self->daemon.sockets, sockets, add_socket))
        ov_log_error("license: not each daemon checked after license update");

    for (size_t i = 0; i < ov_value_array_count(sockets); i++) {

        int socket = (int)ov_value_get_number(ov_value_array_get(sockets, i));
        if (0 == ov_app_get_connection_id(self->daemon.app, socket)) continue;

        ov_value *data = get_daemon(self, socket);
        const char *type =
            ov_value_get_string(ov_value_pointer_get(data, "/type"));
        const char *host =
            ov_value_get_string(ov_value_pointer_get(data, "/name"));

        char reason[OV_LICENSE_REASON_MAX] = {0};
        if (type && !daemon_license_allowed(self, type, reason, sizeof(reason))) {
            ov_log_error("license: disconnecting daemon %s %s at socket %i: %s",
                         type, host ? host : "", socket,
                         reason[0] ? reason : "license invalid");
            ov_app_close(self->daemon.app, socket);
        }

        ov_value_free(data);
    }

    ov_value_free(sockets);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      IMPORT FROM LDAP
 *
 *      ------------------------------------------------------------------------
 */

/* Next time of day after now. @returns 0 if time is not "HH:MM:SS" */
// see import_if_due
#define IMPORT_RETRY_SECS (24 * 60 * 60)

/* The next time of day is not further away than that (a day of 25 hours) */
#define IMPORT_NEXT_MAX_SECS (25 * 60 * 60)

/* An import which failed is tried again after that */
#define IMPORT_FAILED_SECS (60 * 60)

static time_t next_time(const char *time, time_t now){

    // hour, minute and second, each with one or two digits
    int item[3] = {0};

    for (size_t i = 0; i < 3; i++) {

        size_t digits = strspn(time, "0123456789");
        if ((0 == digits) || (2 < digits)) return 0;

        for (; 0 < digits; digits--)
            item[i] = 10 * item[i] + (*time++ - '0');

        if ((2 == i) ? (0 != *time) : (':' != *time++)) return 0;
    }

    if ((23 < item[0]) || (59 < item[1]) || (59 < item[2])) return 0;

    struct tm day = {0};
    if (!localtime_r(&now, &day)) return 0;

    for (int i = 0; i < 2; i++) {

        struct tm next = {.tm_year = day.tm_year, .tm_mon = day.tm_mon,
                          .tm_mday = day.tm_mday + i, .tm_hour = item[0],
                          .tm_min = item[1], .tm_sec = item[2], .tm_isdst = -1};

        time_t out = mktime(&next);
        if (out > now) return out;
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

static void cb_imported(void *userdata, const char *uuid, ov_result result){

    UNUSED(uuid);

    ov_core *self = ov_core_cast(userdata);
    if (!self) return;

    if (OV_ERROR_NOERROR != result.error_code)
        ov_log_error("daily import from LDAP failed, tried again in %i "
                     "minutes: %s",
                     IMPORT_FAILED_SECS / 60,
                     result.message ? result.message : "no reason given");
    else
        ov_log_info("daily import from LDAP done");

    if (OV_ERROR_NOERROR != result.error_code)
        atomic_store(&self->db.import_failed, true);

    // (the import may be applied even if it timed out)
    atomic_store(&self->db.changed, true);
}

static void import_if_due(ov_core *self, time_t now){

    if (0 == self->db.next_import) return;

    if (atomic_exchange(&self->db.import_failed, false))
        self->db.retry_import = now + IMPORT_FAILED_SECS;

    /* (the clock may be set back meanwhile, both are times of a clock which
     * was ahead then: there was no import until that time) */
    if ((0 != self->db.retry_import) &&
        (self->db.retry_import - now > IMPORT_FAILED_SECS))
        self->db.retry_import = now + IMPORT_FAILED_SECS;

    const bool ahead = (self->db.next_import - now > IMPORT_NEXT_MAX_SECS);
    const bool due = (now >= self->db.next_import);
    const bool retry =
        (0 != self->db.retry_import) && (now >= self->db.retry_import);

    if (!ahead && !due && !retry) return;

    if (ahead || due)
        self->db.next_import = next_time(self->config.ldap.config.time, now);

    /* The time was checked at the start (init_import): 0 is a time which
     * cannot be found (localtime or mktime failed). Tried again in a day,
     * not disabled for good. */
    if (0 == self->db.next_import) {
        ov_log_error("no time of the next daily import from LDAP found - "
                     "tried again in 24 hours");
        self->db.next_import = now + IMPORT_RETRY_SECS;
    }

    if (!due && !retry) return;

    self->db.retry_import = 0;

    if (!ov_vocs_db_persistance_ldap_import(self->config.persistance,
                                            self->config.ldap.config, "daily",
                                            self, cb_imported)) {
        ov_log_error("daily import from LDAP not started, tried again in %i "
                     "minutes", IMPORT_FAILED_SECS / 60);
        self->db.retry_import = now + IMPORT_FAILED_SECS;
    }
}

/*----------------------------------------------------------------------------*/

static bool reserve_list(ov_value *names,
                         char const list[OV_CORE_MAX_DAEMON_USERS][256]){

    for (size_t i = 0; i < OV_CORE_MAX_DAEMON_USERS; i++) {

        if (0 == list[i][0]) continue;

        ov_value *name = ov_value_string(list[i]);
        if (!name || !ov_value_array_push(names, name)) {
            ov_value_free(name);
            return false;
        }
    }

    return true;
}

/* The users of the config (admins, daemon_users, vocs_users) have rights by
 * their name: an LDAP import never takes one of them, else the owner of a
 * uid of the directory with such a name, which was no user of the DB yet,
 * logged in with LDAP and got the rights */
static bool reserve_config_users(ov_core *self){

    if (!self->config.db) return true;

    ov_value *names = ov_value_array();

    bool ok = names && reserve_list(names, self->config.admins) &&
              reserve_list(names, self->config.daemon_users) &&
              reserve_list(names, self->config.vocs_users) &&
              ov_vocs_db_set_ldap_reserved_users(self->config.db, names);

    ov_value_free(names);

    if (!ok) ov_log_error("users of the config not reserved for LDAP");
    return ok;
}

static bool init_import(ov_core *self){

    const ov_core_config *config = &self->config;

    if (!config->ldap.enabled || (0 == config->ldap.config.time[0]))
        return true;

    if (!config->persistance) {
        ov_log_error("daily import from LDAP needs a persistance");
        return false;
    }

    self->db.next_import = next_time(config->ldap.config.time, time(NULL));
    if (0 != self->db.next_import) return true;

    ov_log_error("ldap/update_time is not HH:MM:SS");
    return false;
}

/*----------------------------------------------------------------------------*/

/* Log somebody out everywhere. What fails is not tried again: told, as the
 * user is one who is gone or has another password. */
static void drop_user(ov_core *self, const char *user){

    // (both of them, whatever the first one returns)
    const bool web = ov_app_drop_user(self->web.app, user);
    const bool daemon = ov_app_drop_user(self->daemon.app, user);

    if (user && (!web || !daemon))
        ov_log_error("user %s may be logged in still: not all sessions and "
                     "connections could be closed", ov_string_sanitize(user));
}

static void drop_users(ov_core *self){

    ov_value *users = NULL;

    if (ov_thread_lock_lock(&self->db.lock)) {
        users = self->db.users;
        self->db.users = NULL;
        ov_thread_lock_unlock(&self->db.lock);
    }

    for (size_t i = 0; i < ov_value_array_count(users); i++) {
        const char *user = ov_value_get_string(ov_value_array_get(users, i));
        drop_user(self, user);
    }

    ov_value_free(users);
}

/*----------------------------------------------------------------------------*/

static void admin_finish(ov_core *self, uint64_t now);

/* (an interval of the configuration may be as long as there are numbers) */
static uint64_t next_reload(uint64_t now, uint64_t interval){

    return (UINT64_MAX - now < interval) ? UINT64_MAX : now + interval;
}

static bool cb_check(uint32_t id, void *userdata){

    UNUSED(id);

    ov_core *self = ov_core_cast(userdata);
    if (!self) return false;

    import_if_due(self, time(NULL));

    if (atomic_exchange(&self->daemon.registered, false)) drop_closed(self);

    drop_users(self);

    uint64_t rehashed = ov_vocs_db_rehashed(self->config.db);
    if (rehashed != self->db.rehashed) {
        self->db.rehashed = rehashed;
        atomic_store(&self->db.changed, true);
    }

    if (atomic_load(&self->db.changed)) drop_refused(self);

    if (self->license.store) {
        if (self->config.license.reload_usec > 0) {
            uint64_t now = ov_time_get_current_time_usecs();
            // (the clock may be set back meanwhile)
            if ((now >= self->license.next_reload_usec) ||
                (self->license.next_reload_usec - now >
                 self->config.license.reload_usec)) {
                ov_license_store_reload(self->license.store);
                self->license.next_reload_usec =
                    next_reload(now, self->config.license.reload_usec);
                atomic_store(&self->license.check_daemons, true);
            }
        }
        if (atomic_exchange(&self->license.check_daemons, false))
            drop_unlicensed_daemons(self);
    }

    send_changes(self);

    admin_finish(self, ov_time_get_current_time_usecs());

    if (!ov_timer_keep_set(self->config.loop, CHECK_USEC, self, cb_check,
                           &self->db.timer))
        ov_log_error("changes of the DB are not distributed any more");

    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS OF THE DAEMONS
 *
 *      ------------------------------------------------------------------------
 */

static bool set_connection(ov_core *self, int socket, ov_value *data){

    ov_value *id = ov_value_int(
        (int64_t)ov_app_get_connection_id(self->daemon.app, socket));

    if (!id || !ov_value_object_set(data, KEY_CONNECTION, id)) {
        ov_value_free(id);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool set_field(ov_value *obj, const char *key, ov_value *val){

    if (!val || !ov_value_object_set(obj, key, val)) {
        ov_value_free(val);
        return false;
    }
    return true;
}

static bool set_string_field(ov_value *obj, const char *key, const char *val){

    return set_field(obj, key, ov_value_string(val));
}

/*----------------------------------------------------------------------------*/

/* What the daemon tells about itself (see ov_core_client_set_info), listed by
 * get_daemons. A missing one is no error, one which is no object or too large
 * is dropped. @returns false if it cannot be set */
static bool set_info(ov_value *data, const ov_value *info, const char *type,
    const char *name){

    if (!info) return true;

    char *json = ov_value_is_object(info) ? ov_value_json_encode(info) : NULL;
    size_t length = json ? strlen(json) : 0;
    free(json);

    if ((0 == length) || (OV_CORE_CLIENT_INFO_MAX < length)) {
        ov_log_warning("info of daemon type %s name %s dropped: no object, "
                       "or more than %d bytes", type, name,
                       OV_CORE_CLIENT_INFO_MAX);
        return true;
    }

    ov_value *copy = ov_value_clone(info);
    if (copy && ov_value_object_set(data, KEY_INFO, copy)) return true;

    ov_value_free(copy);
    return false;
}

/*----------------------------------------------------------------------------*/

/* The version of the events of the admins the daemon takes (see
 * ov_core_admin.h). Without (an older one) it gets none of them, and is told
 * as not supported. @returns false if it cannot be set */
static bool set_admin_version(ov_value *data, const ov_value *input){

    uint64_t version = 0;

    if (!ov_value_get_uint64(
            ov_value_pointer_get(input, "/parameter/" OV_CORE_ADMIN_KEY_CAPABILITY),
            UINT32_MAX, &version) ||
        (0 == version))
        return true;

    ov_value *number = ov_value_number((double)version);
    if (number && ov_value_object_set(data, OV_CORE_ADMIN_KEY_CAPABILITY, number))
        return true;

    ov_value_free(number);
    return false;
}

/*----------------------------------------------------------------------------*/

static void daemon_register(void *userdata, const char *name, int socket,
    const ov_value *input){

    ov_value *out = NULL;
    ov_value *data = NULL;

    ov_core *self = ov_core_cast(userdata);
    if (!self || !name || !input) return;

    const char *type =
        ov_value_get_string(ov_value_pointer_get(input, "/parameter/type"));

    const char *host =
        ov_value_get_string(ov_value_pointer_get(input, "/parameter/name"));

    char reject_reason[OV_LICENSE_REASON_MAX] = {0};

    if (!is_daemon_id(type, OV_CORE_DAEMON_TYPE_SIZE) ||
        !is_daemon_id(host, OV_CORE_DAEMON_NAME_SIZE)) {

        // (neither of them is logged)
        ov_log_error("daemon at socket %i refused: type or name missing, too "
                     "long, or not printable ASCII without spaces", socket);

        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PARAMETER_ERROR, OV_ERROR_DESC_PARAMETER_ERROR);

    } else if (!is_daemon_user(self, socket, 0 == strcmp(type, "vocs"))) {

        ov_log_error("daemon type %s name %s at socket %i refused: its user is "
                     "neither an admin nor one of control/daemon_users (for a "
                     "vocs: control/vocs_users)",
                     type, host, socket);

        out = ov_value_api_create_error_response(input, OV_ERROR_CODE_AUTH,
                                                 OV_ERROR_DESC_AUTH);

    } else if (!may_register_as(self, socket, type, host)) {

        ov_log_error("daemon type %s name %s at socket %i refused: its user "
                     "is none of the ones control/daemon_identities allows "
                     "for it", type, host, socket);

        out = ov_value_api_create_error_response(input, OV_ERROR_CODE_AUTH,
                                                 OV_ERROR_DESC_AUTH);

    } else if (!daemon_license_allowed(self, type, reject_reason,
                                       sizeof(reject_reason))) {

        ov_log_error("daemon type %s name %s at socket %i refused by license: %s",
                     type, host, socket,
                     reject_reason[0] ? reject_reason : OV_ERROR_DESC_AUTH);

        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_AUTH,
            reject_reason[0] ? reject_reason : OV_ERROR_DESC_AUTH);

    } else if (!(data = ov_value_object()) ||
               !set_string_field(data, OV_KEY_TYPE, type) ||
               !set_string_field(data, OV_KEY_NAME, host) ||
               !set_admin_version(data, input) ||
               !set_info(data, ov_value_pointer_get(input, "/parameter/" KEY_INFO),
                         type, host) ||
               !set_connection(self, socket, data) ||
               !ov_socket_json_set(self->daemon.sockets, socket, &data)) {

        ov_value_free(data);
        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PROCESSING_ERROR,
            OV_ERROR_DESC_PROCESSING_ERROR);

    } else {

        ov_app_protocol_check(input, type, socket);
        atomic_store(&self->daemon.registered, true);
        ov_log_info("Daemon type %s name %s registered", type, host);

        out = ov_value_api_create_success_response(input);
        ov_app_send(self->daemon.app, socket, out);
        out = ov_value_free(out);

        if (0 == strcmp(type, "vocs")) send_auth_later(self, socket);
        return;
    }

    ov_app_send(self->daemon.app, socket, out);
    ov_value_free(out);
}

/*----------------------------------------------------------------------------*/

static void daemon_get_configuration(void *userdata, const char *name, int socket,
    const ov_value *input){

    ov_value *data = NULL;
    ov_value *out = NULL;
    ov_value *val = NULL;

    ov_core *self = ov_core_cast(userdata);
    if (!self || !name || !input) goto error;

    data = get_daemon(self, socket);

    const char *type =
        ov_value_get_string(ov_value_pointer_get(data, "/type"));

    const char *host =
        ov_value_get_string(ov_value_pointer_get(data, "/name"));

    char reject_reason[OV_LICENSE_REASON_MAX] = {0};

    if (!type || !host) {

        out = ov_value_api_create_error_response(
            input,
            OV_ERROR_CODE_PROCESSING_ERROR,
            "insufficient registration data.");

    } else if (!may_stay(self, socket)) {

        out = ov_value_api_create_error_response(input, OV_ERROR_CODE_AUTH,
                                                 OV_ERROR_DESC_AUTH);

    } else if (!daemon_license_allowed(self, type, reject_reason,
                                       sizeof(reject_reason))) {

        ov_log_error("get_configuration for %s %s refused by license: %s", type,
                     host,
                     reject_reason[0] ? reject_reason : OV_ERROR_DESC_AUTH);

        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_AUTH,
            reject_reason[0] ? reject_reason : OV_ERROR_DESC_AUTH);

    } else {

        ov_log_debug("get_configuration for %s %s", type, host);

        // the one of the daemon, an empty object if there is none
        out = ov_value_api_create_success_response(input);
        val = ov_core_config_store_get(self->config_store, type, host);
        if (!val || !ov_value_object_set(out, "response", val)) {

            /* Not an empty one: the daemon took it for its configuration,
             * and did not ask again */
            val = ov_value_free(val);
            ov_value_free(out);
            out = ov_value_api_create_error_response(
                input, OV_ERROR_CODE_PROCESSING_ERROR,
                OV_ERROR_DESC_PROCESSING_ERROR);
        }
    }

    ov_app_send(self->daemon.app, socket, out);
    out = ov_value_free(out);
    ov_value_free(data);
    return;
error:
    ov_value_free(data);
    return;
}

/*----------------------------------------------------------------------------*/

/* What a registered daemon tells about itself once it changed (see
 * ov_core_client_set_info). Not answered: the daemon sends it with its next
 * register anyway. */
static void daemon_info(void *userdata, const char *name, int socket,
    const ov_value *input){

    ov_core *self = ov_core_cast(userdata);
    if (!self || !name || !input) return;

    ov_value *daemon = get_daemon(self, socket);

    const char *type = ov_value_get_string(ov_value_object_get(daemon, "type"));
    const char *host = ov_value_get_string(ov_value_object_get(daemon, "name"));

    const ov_value *info =
        ov_value_object_get(ov_value_api_get_parameter(input), KEY_INFO);

    if (!type || !host) {

        ov_log_warning("info of a daemon not registered at socket %i dropped",
                       socket);

    } else if (!may_stay(self, socket)) {

        ov_socket_json_drop(self->daemon.sockets, socket);
        ov_app_close(self->daemon.app, socket);

    } else if (!ov_value_is_object(info)) {

        ov_log_warning("info of daemon type %s name %s is no object", type,
                       host);

    } else {

        if (ov_value_object_has(daemon, KEY_INFO))
            ov_value_object_del(daemon, KEY_INFO);

        // (get_daemon drops the connection, it binds the data to it)
        if (!set_info(daemon, info, type, host) ||
            !set_connection(self, socket, daemon) ||
            !ov_socket_json_set(self->daemon.sockets, socket, &daemon))
            ov_log_error("info of daemon type %s name %s not kept", type,
                         host);
    }

    ov_value_free(daemon);
}

/*----------------------------------------------------------------------------*/

/* Log messages of a daemon. Answered once they are written, the daemon sends
 * them again otherwise. */
static void daemon_log(void *userdata, const char *name, int socket,
    const ov_value *input){

    ov_core *self = ov_core_cast(userdata);
    if (!self || !name || !input) return;

    uint64_t code = 0;
    const char *desc = NULL;
    bool again = false;

    const ov_value *messages =
        ov_value_object_get(ov_value_api_get_parameter(input), "messages");

    ov_value *daemon = get_daemon(self, socket);

    if (!ov_value_get_string(ov_value_object_get(daemon, "type")) ||
        !may_stay(self, socket)) {

        code = OV_ERROR_CODE_AUTH;
        desc = OV_ERROR_DESC_AUTH;

    } else if (!ov_value_is_array(messages)) {

        code = OV_ERROR_CODE_PARAMETER_ERROR;
        desc = OV_ERROR_DESC_PARAMETER_ERROR;

    } else if (!ov_core_log_write_package(self->log, daemon,
                                          ov_value_api_get_uuid(input),
                                          messages, &again)) {

        code = OV_ERROR_CODE_PROCESSING_ERROR;
        desc = OV_ERROR_DESC_PROCESSING_ERROR;

    } else if (!again) {

        // (written: the daemon sends them again only without the answer)
        ov_app_plugins_tell_log(self->web.plugins, daemon, messages);
    }

    // a response contains its request: not all the messages once more
    ov_value *request =
        ov_value_api_message_create(name, ov_value_api_get_uuid(input), 0);

    ov_value *out = code ? ov_value_api_create_error_response(request, code, desc)
                         : ov_value_api_create_success_response(request);

    ov_app_send(self->daemon.app, socket, out);

    ov_value_free(out);
    ov_value_free(request);
    ov_value_free(daemon);
}

/*----------------------------------------------------------------------------*/

/* A message of the vocs which is logged in as user and registered with name.
 * One which does not fit is not kept: its changes are applied once more if it
 * is sent again.
 *
 * @param add  true: add uuid, false: is it there?
 * @returns 1 if found, 0 if not found, -1 if the lock could not be acquired */
static int check_accepted(ov_core *self, const char *uuid, const char *user,
                          const char *name, bool add) {

    if (!uuid || !uuid[0] || !user || !name ||
        (sizeof(self->db.accepted[0].uuid) <= strlen(uuid)) ||
        (sizeof(self->db.accepted[0].user) <= strlen(user)) ||
        (sizeof(self->db.accepted[0].name) <= strlen(name)))
        return 0;

    if (!ov_thread_lock_lock(&self->db.lock)) return -1;

    bool found = false;

    for (size_t i = 0; !found && (i < ACCEPTED_MAX); i++)
        found = (0 == strcmp(uuid, self->db.accepted[i].uuid)) &&
                (0 == strcmp(user, self->db.accepted[i].user)) &&
                (0 == strcmp(name, self->db.accepted[i].name));

    if (add && !found) {

        memset(&self->db.accepted[self->db.next], 0,
               sizeof(self->db.accepted[0]));
        memcpy(self->db.accepted[self->db.next].uuid, uuid, strlen(uuid));
        memcpy(self->db.accepted[self->db.next].user, user, strlen(user));
        memcpy(self->db.accepted[self->db.next].name, name, strlen(name));
        self->db.next = (self->db.next + 1) % ACCEPTED_MAX;
    }

    ov_thread_lock_unlock(&self->db.lock);
    return found ? 1 : 0;
}

/*----------------------------------------------------------------------------*/

/* @returns false with errno set: ENOENT only if there is no such file. (It was
 * the one of some call before else, a file refused as missing.) */
static bool read_regular_file_limited(const char *path, size_t max_bytes,
                                      uint8_t **out_buf, size_t *out_len) {

    if (!path || !path[0] || !out_buf || !out_len) {
        errno = EINVAL;
        return false;
    }
    *out_buf = NULL;
    *out_len = 0;

    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return false;

    struct stat st = {0};
    if ((0 != fstat(fd, &st)) || !S_ISREG(st.st_mode) ||
        (st.st_size < 0) || ((uint64_t)st.st_size > max_bytes)) {
        close(fd);
        errno = EINVAL;
        return false;
    }

    size_t size = (size_t)st.st_size;
    uint8_t *buf = calloc(1, size + 1);
    if (!buf) {
        close(fd);
        errno = ENOMEM;
        return false;
    }

    size_t off = 0;
    while (off < size) {
        ssize_t n = read(fd, buf + off, size - off);
        if (n < 0) {
            if (EINTR == errno) continue;
            free(buf);
            close(fd);
            errno = EIO;
            return false;
        }
        if (0 == n) break;
        off += (size_t)n;
    }

    close(fd);
    buf[off] = '\0';
    *out_buf = buf;
    *out_len = off;
    return true;
}

static bool write_private_atomic(const char *dir, const char *path,
                                 const char *str) {

    if (!dir || !dir[0] || !path || !path[0] || !str) return false;

    char tmp[PATH_MAX + 32] = {0};
    int n = snprintf(tmp, sizeof(tmp), "%s/.accepted.tmp.XXXXXX", dir);
    if ((n <= 0) || ((size_t)n >= sizeof(tmp))) return false;

    int fd = mkstemp(tmp);
    if (fd < 0) return false;
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);

    if (0 != fchmod(fd, 0600)) goto error;

    size_t len = strlen(str);
    size_t done = 0;
    while (done < len) {
        ssize_t w = write(fd, str + done, len - done);
        if (w < 0) {
            if (EINTR == errno) continue;
            goto error;
        }
        done += (size_t)w;
    }

    if (0 != fsync(fd)) goto error;
    if (0 != close(fd)) {
        fd = -1;
        goto error;
    }
    fd = -1;

    if (0 != rename(tmp, path)) goto error;

    if (!ov_dir_sync(dir))
        ov_log_warning("failed to sync directory %s", dir);

    return true;
error:
    if (fd >= 0) close(fd);
    unlink(tmp);
    return false;
}

/* The ones accepted are kept while the control is stopped: a vocs whose answer
 * was lost with the connection sends its changes again after the start. Not
 * after a crash, the DB may not have been saved then. */

static bool accepted_path(const ov_core *self, char out[PATH_MAX]) {

    const int length =
        snprintf(out, PATH_MAX, "%s/%s", self->config.path, ACCEPTED_FILE);

    return self->config.path[0] && (0 < length) && (PATH_MAX > length);
}

// Is there a file which is removed once it was read?
static bool has_files_read_once(const ov_core *self) {

    char path[PATH_MAX] = {0};
    struct stat st = {0};

    if (accepted_path(self, path) && (0 == lstat(path, &st))) return true;

    const int length =
        snprintf(path, sizeof(path), "%s/%s", self->config.path, RESET_MFA_FILE);

    return self->config.path[0] && (0 < length) && (PATH_MAX > length) &&
           (0 == lstat(path, &st));
}

/*----------------------------------------------------------------------------*/

static void save_accepted(ov_core *self) {

    char path[PATH_MAX] = {0};
    ov_value *list = ov_value_array();
    bool ok = true;

    for (size_t i = 0; ok && (i < ACCEPTED_MAX); i++) {

        const size_t pos = (self->db.next + i) % ACCEPTED_MAX;
        if (0 == self->db.accepted[pos].uuid[0]) continue;

        ov_value *item = ov_value_object();
        ok = set_string_field(item, OV_KEY_UUID, self->db.accepted[pos].uuid) &&
             set_string_field(item, OV_KEY_USER, self->db.accepted[pos].user) &&
             set_string_field(item, OV_KEY_NAME, self->db.accepted[pos].name) &&
             ov_value_array_push(list, item);
        if (!ok) ov_value_free(item);
    }

    if ((0 < ov_value_array_count(list)) && accepted_path(self, path)) {
        char *json = ok ? ov_value_json_encode(list) : NULL;
        // (used by a later version meanwhile: not touched)
        if (!json ||
            !ov_disk_format_check(self->config.path, "Accepted changes") ||
            !write_private_atomic(self->config.path, path, json))
            ov_log_error("changes of the DB accepted before are not stored at %s",
                         path);
        free(json);
    }

    ov_value_free(list);
}

static void load_accepted(ov_core *self) {

    char path[PATH_MAX] = {0};
    if (!accepted_path(self, path)) return;

    uint8_t *buf = NULL;
    size_t len = 0;
    if (!read_regular_file_limited(path, 65536, &buf, &len)) {
        if (ENOENT != errno)
            ov_log_error("failed to read %s", path);
        return;
    }

    ov_value *list =
        ov_value_json_parse((const char *)buf, len, ov_value_config_default(),
                            NULL);
    free(buf);

    // (an entry without its vocs is none: nobody is known to have sent it)
    for (size_t i = 0; i < ov_value_array_count(list); i++) {

        const ov_value *item = ov_value_array_get(list, i);

        check_accepted(
            self, ov_value_get_string(ov_value_object_get(item, OV_KEY_UUID)),
            ov_value_get_string(ov_value_object_get(item, OV_KEY_USER)),
            ov_value_get_string(ov_value_object_get(item, OV_KEY_NAME)), true);
    }

    ov_value_free(list);

    if (0 != unlink(path)) ov_log_error("failed to remove %s", path);
}

/*----------------------------------------------------------------------------*/

static bool same_value(const ov_value *a, const ov_value *b){

    if (!a || !b) return a == b;
    return ov_value_equals(a, b);
}

/* users, roles and loops before and after the changes of a vocs */
struct vocs_change {

    const ov_core *self;
    const ov_value *old;
    const ov_value *now;

    // users, projects or domains of the other one of them
    const ov_value *others;
};

struct find_admin {

    const char *user;
    bool found;
};

static bool find_admin(const char *key, ov_value *scope, void *data){

    UNUSED(key);

    struct find_admin *find = data;
    const ov_value *projects = ov_value_object_get(scope, OV_KEY_PROJECTS);

    if (ov_vocs_json_is_admin_user(scope, find->user))
        find->found = true;
    else if (0 < ov_value_object_count(projects))
        ov_value_object_for_each(projects, find, find_admin);

    return !find->found;
}

/* Admin of some domain or project within auth */
static bool is_admin_within(const ov_value *auth, const char *user){

    struct find_admin find = {.user = user};

    if (0 < ov_value_object_count(auth))
        ov_value_object_for_each(auth, &find, find_admin);

    return find.found;
}

/* Whoever logs in at the control with rights of its own: its password is
 * none a vocs sets. */
static bool is_kept_user(const struct vocs_change *change, const char *user){

    return is_config_user(change->self, user) ||
           is_admin_within(change->old, user) ||
           is_admin_within(change->now, user);
}

static bool user_kept(const char *key, ov_value *val, void *data){

    const struct vocs_change *change = data;

    return !is_kept_user(change, key) ||
           same_value(val, ov_value_object_get(change->others, key));
}

/* A domain or project, and whatever is within, against the same one of the
 * other state: missing there if it was created or deleted */
static bool scope_kept(const char *key, ov_value *val, void *data){

    const struct vocs_change *change = data;
    const ov_value *other = ov_value_object_get(change->others, key);

    if (!same_value(
            ov_value_object_get(ov_value_object_get(val, OV_KEY_ROLES),
                                OV_KEY_ADMIN),
            ov_value_object_get(ov_value_object_get(other, OV_KEY_ROLES),
                                OV_KEY_ADMIN)))
        return false;

    struct vocs_change within = *change;

    const ov_value *users = ov_value_object_get(val, OV_KEY_USERS);
    within.others = ov_value_object_get(other, OV_KEY_USERS);

    if ((0 < ov_value_object_count(users)) &&
        !ov_value_object_for_each(users, &within, user_kept))
        return false;

    const ov_value *projects = ov_value_object_get(val, OV_KEY_PROJECTS);
    within.others = ov_value_object_get(other, OV_KEY_PROJECTS);

    return (0 == ov_value_object_count(projects)) ||
           ov_value_object_for_each(projects, &within, scope_kept);
}

struct new_domain {
    const ov_value *old;
    bool found;
};

static bool domain_is_new(const char *key, ov_value *val, void *data){

    UNUSED(val);
    struct new_domain *check = data;

    if (key && !ov_value_object_get(check->old, key))
        check->found = true;

    return true;
}

/* Whether the changes of a vocs leave alone what is changed at the control
 * only: the users of the config (admins, daemon_users, vocs_users), who is the
 * admin of a domain or project, and the users who are. A vocs which was taken
 * over made itself an admin of the control otherwise, or set the password of
 * one, and got the configurations of all daemons. Added and removed ones are
 * found as well: each state is compared with the other one. With the DB
 * locked.
 *
 * A new domain is a tenant of its own, created by an admin of the control
 * only (as at the web, see web_may_create_domain): not by user, the one of
 * the vocs, as the admin of some domain. Unless trusted (user is not used
 * then, see apply_vocs_changes).
 *
 * @returns 0 or an error code */
static uint64_t check_vocs_changes(ov_core *self, bool trusted,
                                   const char *user,
                                   const ov_value *changes){

    uint64_t code = OV_ERROR_CODE_PROCESSING_ERROR;

    ov_value *old = ov_vocs_db_eject(self->config.db, OV_VOCS_DB_TYPE_AUTH);
    ov_value *now = ov_value_clone(old);

    if (!old || !now) goto done;

    if (!ov_vocs_db_changes_apply(now, changes)) {
        code = OV_ERROR_CODE_PARAMETER_ERROR;
        goto done;
    }

    struct vocs_change removed = {
        .self = self, .old = old, .now = now, .others = now};
    struct vocs_change added = {
        .self = self, .old = old, .now = now, .others = old};

    if (((0 < ov_value_object_count(old)) &&
         !ov_value_object_for_each(old, &removed, scope_kept)) ||
        ((0 < ov_value_object_count(now)) &&
         !ov_value_object_for_each(now, &added, scope_kept)))
        code = OV_ERROR_CODE_AUTH;
    else
        code = 0;

    if (!code && !trusted && !is_control_admin(self, user)) {

        struct new_domain check = {.old = old};
        ov_value_object_for_each(now, &check, domain_is_new);

        if (check.found) {
            ov_log_error("changes of the DB by a vocs create a domain: up to "
                         "an admin of the control (control/admins), not %s",
                         user ? user : "(none)");
            code = OV_ERROR_CODE_AUTH;
        }
    }

done:
    ov_value_free(old);
    ov_value_free(now);
    return code;
}

/*----------------------------------------------------------------------------*/

/* Apply the changes of a vocs, all of them or none
 *
 * @param trusted   without the rights of user, see daemon_db_changed
 * @param users     set to the ids of the users to be logged out
 * @param reason    set to the reason of the DB, if it tells one
 * @returns 0 or an error code */
static uint64_t apply_vocs_changes(ov_core *self, bool trusted,
                                   const char *user, const ov_value *changes,
                                   ov_value **users, const char **reason){

    if (!self->config.db) return OV_ERROR_CODE_AUTH;
    if (!ov_value_is_array(changes)) return OV_ERROR_CODE_PARAMETER_ERROR;

    // nobody changes the DB between the check and the change
    if (!ov_vocs_db_lock(self->config.db))
        return OV_ERROR_CODE_PROCESSING_ERROR;

    uint64_t code = check_vocs_changes(self, trusted, user, changes);

    if (OV_ERROR_CODE_AUTH == code)
        ov_log_error("changes of the DB by a vocs change an admin, or a user "
                     "of control/admins, daemon_users or vocs_users: to be "
                     "changed at the control only");

    if (!code) {
        code = ov_vocs_db_api_apply_changes(self->config.db, trusted, user,
                                            changes, users);
        if (code) *reason = ov_vocs_db_refused(self->config.db);
    }

    ov_vocs_db_unlock(self->config.db);
    return code;
}

/*----------------------------------------------------------------------------*/

/* A plugin of a vocs changed its DB. The DB is sent to each vocs then, to the
 * one which changed it as well.
 *
 * Only by a daemon registered as vocs whose user may still be one: it was
 * checked at the register, but the user may have been deleted or have lost
 * the right since. With TLS the changes are applied without the rights of that
 * user (the vocs checked the ones of its own users): nobody is connected
 * without a certificate of the CA of the daemons (see init_ssl). Without TLS
 * the rights are the ones of the user logged in. Admins and the users of the
 * control are changed by neither, see check_vocs_changes. */
static void daemon_db_changed(void *userdata, const char *name, int socket,
    const ov_value *input){

    ov_core *self = ov_core_cast(userdata);
    if (!self || !name || !input) return;

    uint64_t code = OV_ERROR_CODE_AUTH;
    const char *reason = NULL;
    ov_value *users = NULL;
    ov_value *daemon = get_daemon(self, socket);
    char *user = ov_app_get_user(self->daemon.app, socket);

    const char *type = ov_value_get_string(ov_value_object_get(daemon, "type"));
    const char *host = ov_value_get_string(ov_value_object_get(daemon, "name"));

    const bool trusted = (TLS == self->config.socket.type);
    const bool vocs = type && (0 == strcmp(type, "vocs"));

    // Only registered vocs daemons may push DB changes, even over mTLS
    const bool allowed = vocs && is_daemon_user(self, socket, true);

    if (vocs && !allowed)
        ov_log_error("DB changes of vocs %s at socket %i refused: its user "
                     "was deleted or may not be a vocs any more",
                     host ? host : "(not registered)", socket);

    const char *uuid = ov_value_api_get_uuid(input);

    pthread_mutex_lock(&self->db.apply);

    // (the message of this vocs: the same uuid of another one is none)
    int acc = allowed ? check_accepted(self, uuid, user, host, false) : 0;
    const bool again = (1 == acc);
    bool send_again = false;

    if (allowed && (acc < 0)) {
        code = OV_ERROR_CODE_PROCESSING_ERROR;
    } else if (allowed && !again) {
        code = apply_vocs_changes(
            self, trusted, user,
            ov_value_object_get(ov_value_api_get_parameter(input), "changes"),
            &users, &reason);
    }

    if (code && !reason) reason = ov_vocs_db_api_error_desc(code);

    if (allowed && (0 == acc) && !code)
        (void)check_accepted(self, uuid, user, host, true);

    pthread_mutex_unlock(&self->db.apply);

    if (again) {

        code = 0;
        ov_log_info("changes of the DB by vocs %s sent again: accepted before",
                    host ? host : "(not registered)");

        /* More may have been changed since. The vocs put these changes on top
         * of the DB it got meanwhile: a user deleted here was there again, and
         * stayed. (One which is not registered yet gets the DB then.) */
        send_again = vocs;

    } else if (!code) {

        ov_log_info("DB changed by vocs %s at socket %i, user %s",
                    host ? host : "(not registered)", socket,
                    user ? user : "(none)");

        /* Not here: the workers of the daemon app do not use the web app, see
         * ov_core_free */
        if ((0 < ov_value_array_count(users)) &&
            ov_thread_lock_lock(&self->db.lock)) {

            if (!self->db.users) {
                self->db.users = users;
                users = NULL;
            }

            for (size_t i = 0; i < ov_value_array_count(users); i++) {
                ov_value *item = ov_value_clone(ov_value_array_get(users, i));
                if (!ov_value_array_push(self->db.users, item))
                    ov_value_free(item);
            }

            ov_thread_lock_unlock(&self->db.lock);
        }

        atomic_store(&self->db.changed, true);

    } else {

        ov_log_error("changes of the DB by %s %s, user %s, refused: %s",
                     type ? type : "a daemon", host ? host : "without name",
                     user ? user : "unknown", reason);
    }

    // a response contains its request: no password hashes
    ov_value *request =
        ov_value_api_message_create(name, ov_value_api_get_uuid(input), 0);

    ov_value *out = code
        ? ov_value_api_create_error_response(request, code, reason)
        : ov_value_api_create_success_response(request);

    ov_app_send(self->daemon.app, socket, out);

    // after the answer, which makes the vocs wait for it
    if (send_again) send_auth_later(self, socket);

    ov_value_free(out);
    ov_value_free(request);
    ov_value_free(users);
    ov_value_free(daemon);
    ov_data_pointer_free(user);
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS OF THE ADMINS FOR THE VOCS (see ov_core_admin.h)
 *
 *      An admin at the web page sends a message to the clients of each vocs,
 *      or asks for the state of their clients. Each vocs gets one message for
 *      each request, and chooses the clients itself: the ones of the domains
 *      the admin is admin of (all with an admin of the control). The control
 *      checks the same before, and again with the clients told.
 *
 *      Bounded: ADMIN_OPEN_MAX requests at once, one of each admin, one each
 *      ADMIN_INTERVAL_USEC, ADMIN_VOCS_MAX vocs asked, responses of at most
 *      OV_CORE_ADMIN_RESPONSE_MAX, and OV_CORE_ADMIN_TIMEOUT_USEC to answer.
 *      None of them reads or changes the DB of a vocs.
 *
 *      ------------------------------------------------------------------------
 */

/* Whether user may use them, all: for each client (an admin of "admins"
 * only, the admins of domains without "admins" are not) */
static bool admin_may(ov_core *self, const char *user, bool *all){

    *all = false;
    if (!user || !self->config.db) return false;

    *all = is_control_admin(self, user);
    return *all || ov_vocs_db_api_is_domain_admin(self->config.db, user);
}

/*----------------------------------------------------------------------------*/

/* Whether admin is admin of the domain of the entity, as the vocs checks it
 * (see ov_vocs_api_admin.c) */
static bool admin_of_entity(ov_core *self, const char *admin,
                            ov_vocs_db_entity entity, const char *id){

    if (!id) return false;

    ov_value *of = ov_vocs_db_get_entity_domain(self->config.db, entity, id);
    const char *domain =
        ov_value_get_string(ov_value_object_get(of, OV_KEY_DOMAIN));

    bool ok = domain &&
              ov_vocs_db_authorize_domain_admin(self->config.db, admin, domain);

    ov_value_free(of);
    return ok;
}

/* The target of a broadcast has to exist, and to be within the domains of
 * the admin (but for all). The role "admin" is one of each domain and
 * project, it tells none.
 * @returns 0 or an error code */
static uint64_t admin_check_target(ov_core *self, const char *admin, bool all,
                                   const ov_value *target){

    if (!target) return 0;

    const char *type =
        ov_value_get_string(ov_value_object_get(target, OV_KEY_TYPE));
    const char *id = ov_value_get_string(ov_value_object_get(target, OV_KEY_ID));

    ov_vocs_db_entity entity = OV_VOCS_DB_DOMAIN;

    if (!type || !id || (0 == id[0]))
        return OV_ERROR_CODE_PARAMETER_ERROR;
    else if (0 == strcmp(type, OV_CORE_ADMIN_TARGET_DOMAIN))
        entity = OV_VOCS_DB_DOMAIN;
    else if (0 == strcmp(type, OV_CORE_ADMIN_TARGET_PROJECT))
        entity = OV_VOCS_DB_PROJECT;
    else if ((0 == strcmp(type, OV_CORE_ADMIN_TARGET_ROLE)) &&
             (0 != strcmp(id, OV_KEY_ADMIN)))
        entity = OV_VOCS_DB_ROLE;
    else if (0 == strcmp(type, OV_CORE_ADMIN_TARGET_LOOP))
        entity = OV_VOCS_DB_LOOP;
    else
        return OV_ERROR_CODE_PARAMETER_ERROR;

    if (!ov_vocs_db_entity_exists(self->config.db, entity, id))
        return OV_ERROR_CODE_PARAMETER_ERROR;

    return (all || admin_of_entity(self, admin, entity, id))
               ? 0
               : OV_ERROR_CODE_AUTH;
}

/*----------------------------------------------------------------------------*/

static bool admin_message_fits(const ov_value *message){

    if (!ov_value_is_object(message)) return false;

    char *json = ov_value_json_encode(message);
    bool ok = json && (strlen(json) <= OV_CORE_ADMIN_MESSAGE_MAX);
    free(json);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* What is told of a vocs: { "name" : ..., "status" : ... } */
static ov_value *admin_told(const char *name, const char *status){

    ov_value *out = ov_value_object();

    if (set_string_field(out, OV_KEY_NAME, name) &&
        set_string_field(out, OV_KEY_STATUS, status))
        return out;

    return ov_value_free(out);
}

/*----------------------------------------------------------------------------*/

static bool add_admin_vocs(const void *key, void *val, void *data){

    // (the key is the socket: NULL is socket 0)

    const char *type = ov_value_get_string(ov_value_object_get(val, OV_KEY_TYPE));
    if (!type || (0 != strcmp(type, "vocs"))) return true;

    ov_value *item = ov_value_object();
    ov_value *socket = ov_value_number((double)(intptr_t)key);
    ov_value *name = ov_value_clone(ov_value_object_get(val, OV_KEY_NAME));
    ov_value *connection = ov_value_clone(ov_value_object_get(val, KEY_CONNECTION));
    ov_value *version =
        ov_value_clone(ov_value_object_get(val, OV_CORE_ADMIN_KEY_CAPABILITY));

    if (!ov_value_object_set(item, "socket", socket)) ov_value_free(socket);
    if (!name || !ov_value_object_set(item, OV_KEY_NAME, name)) ov_value_free(name);
    if (!connection || !ov_value_object_set(item, KEY_CONNECTION, connection))
        ov_value_free(connection);
    if (!version || !ov_value_object_set(item, OV_KEY_VERSION, version))
        ov_value_free(version);

    if (ov_value_array_push(data, item)) return true;

    ov_value_free(item);
    return false;
}

/*----------------------------------------------------------------------------*/

/* @returns false if user asked within ADMIN_INTERVAL_USEC, else now is
 * remembered. With admin.lock. */
static bool admin_in_time(ov_core *self, const char *user, uint64_t now){

    size_t i = 0;

    for (; i < ADMIN_LAST_MAX; i++)
        if (0 == strcmp(user, self->admin.last[i].user)) break;

    // (the clock may be set back meanwhile)
    if ((i < ADMIN_LAST_MAX) && (now >= self->admin.last[i].usec) &&
        (now - self->admin.last[i].usec < ADMIN_INTERVAL_USEC))
        return false;

    if (i == ADMIN_LAST_MAX) {

        i = self->admin.next_last;
        self->admin.next_last = (self->admin.next_last + 1) % ADMIN_LAST_MAX;
        snprintf(self->admin.last[i].user, sizeof(self->admin.last[i].user),
                 "%s", user);
    }

    self->admin.last[i].usec = now;
    return true;
}

/*----------------------------------------------------------------------------*/

/* A free one for the request of user, NULL if there is none, or if user has
 * one open already. With admin.lock. */
static AdminRequest *admin_slot(ov_core *self, const char *user){

    AdminRequest *free_slot = NULL;

    for (size_t i = 0; i < ADMIN_OPEN_MAX; i++) {

        AdminRequest *request = &self->admin.open[i];

        if (request->used && (0 == strcmp(user, request->admin))) return NULL;
        if (!request->used && !free_slot) free_slot = request;
    }

    return free_slot;
}

/*----------------------------------------------------------------------------*/

/* Ask each vocs, answered by admin_finish
 *
 * @param event     OV_CORE_ADMIN_BROADCAST or OV_CORE_ADMIN_STATE
 * @param par       parameter for the vocs, without admin, all and version:
 *                  taken
 * @returns 0 or an error code for the web client */
static uint64_t admin_start(ov_core *self, int socket, const ov_value *input,
                            const char *event, const char *user, bool all,
                            ov_value *par){

    uint64_t code = 0;
    ov_value *msg = NULL;
    ov_value *list = ov_value_array();

    AdminVocs asked[ADMIN_VOCS_MAX];
    size_t count = 0;
    char uuid[37] = {0};

    // collected first: whatever is sent may drop a vocs from the sockets
    if (!list || !ov_socket_json_for_each(self->daemon.sockets, list,
                                          add_admin_vocs)) {
        code = OV_ERROR_CODE_PROCESSING_ERROR;
        goto done;
    }

    if ((strlen(user) >= sizeof(self->admin.open[0].admin)) ||
        !ov_id_fill_with_uuid(uuid) ||
        !set_string_field(par, OV_CORE_ADMIN_KEY_ADMIN, user) ||
        !set_field(par, OV_CORE_ADMIN_KEY_ALL, ov_value_bool(all)) ||
        !set_field(par, OV_CORE_ADMIN_KEY_VERSION,
                   ov_value_number(OV_CORE_ADMIN_VERSION))) {
        code = OV_ERROR_CODE_PROCESSING_ERROR;
        goto done;
    }

    msg = ov_value_api_message_create(event, uuid, 0);
    if (!msg || !ov_value_object_set(msg, OV_KEY_PARAMETER, par)) {
        code = OV_ERROR_CODE_PROCESSING_ERROR;
        goto done;
    }
    par = NULL;

    const uint64_t now = ov_time_get_current_time_usecs();

    pthread_mutex_lock(&self->admin.lock);

    AdminRequest *request = admin_slot(self, user);

    if (!request || !admin_in_time(self, user, now)) {

        pthread_mutex_unlock(&self->admin.lock);
        code = OV_ERROR_CODE_MAX_ERROR;
        ov_log_warning("%s of admin %s refused: one at a time, and not that "
                       "often", event, user);
        goto done;
    }

    *request = (AdminRequest){.used = true,
                              .all = all,
                              .socket = socket,
                              .start_usec = now,
                              .told = ov_value_array(),
                              .request = ov_value_api_message_create(
                                  event, ov_value_api_get_uuid(input), 0)};

    request->connection = ov_app_get_connection_id(self->web.app, socket);
    memcpy(request->uuid, uuid, sizeof(uuid));
    snprintf(request->event, sizeof(request->event), "%s", event);
    snprintf(request->admin, sizeof(request->admin), "%s", user);

    for (size_t i = 0; i < ov_value_array_count(list); i++) {

        const ov_value *item = ov_value_array_get(list, i);
        const char *name =
            ov_value_get_string(ov_value_object_get(item, OV_KEY_NAME));
        uint64_t version = 0;

        if (!name) continue;

        ov_value_get_uint64(ov_value_object_get(item, OV_KEY_VERSION),
                            UINT32_MAX, &version);

        const char *status = NULL;

        if (OV_CORE_ADMIN_VERSION != version)
            status = OV_CORE_ADMIN_NOT_SUPPORTED;
        else if (ADMIN_VOCS_MAX == request->count)
            status = OV_CORE_ADMIN_NOT_ASKED;

        if (status) {
            ov_value *told = admin_told(name, status);
            if (!ov_value_array_push(request->told, told)) ov_value_free(told);
            continue;
        }

        const int vocs_socket =
            (int)ov_value_get_number(ov_value_object_get(item, "socket"));
        const int64_t connection =
            ov_value_get_int(ov_value_object_get(item, KEY_CONNECTION));

        // closed meanwhile, the socket may be another one's (see get_daemon)
        if ((int64_t)ov_app_get_connection_id(self->daemon.app, vocs_socket) !=
            connection) {
            ov_value *told = admin_told(name, OV_CORE_ADMIN_ERROR);
            if (!ov_value_array_push(request->told, told)) ov_value_free(told);
            continue;
        }

        AdminVocs *vocs = &request->vocs[request->count++];
        vocs->socket = vocs_socket;
        vocs->connection = connection;
        snprintf(vocs->name, sizeof(vocs->name), "%s", name);
    }

    count = request->count;
    memcpy(asked, request->vocs, count * sizeof(AdminVocs));

    pthread_mutex_unlock(&self->admin.lock);

    for (size_t i = 0; i < count; i++) {

        if (ov_app_send(self->daemon.app, asked[i].socket, msg)) continue;

        ov_value *told = admin_told(asked[i].name, OV_CORE_ADMIN_ERROR);

        pthread_mutex_lock(&self->admin.lock);

        // (one which was not answered stays until the timeout)
        for (size_t k = 0; told && (k < ADMIN_OPEN_MAX); k++) {

            AdminRequest *open = &self->admin.open[k];
            if (!open->used || (0 != strcmp(uuid, open->uuid))) continue;

            for (size_t v = 0; told && (v < open->count); v++)
                if ((open->vocs[v].socket == asked[i].socket) &&
                    !open->vocs[v].answer) {
                    open->vocs[v].answer = told;
                    told = NULL;
                }
        }

        pthread_mutex_unlock(&self->admin.lock);
        ov_value_free(told);
    }

    ov_log_info("%s of admin %s%s sent to %zu vocs, %zu others not asked",
                event, user, all ? " (control)" : "", count,
                ov_value_array_count(list) - count);

done:
    ov_value_free(msg);
    ov_value_free(par);
    ov_value_free(list);
    return code;
}

/*----------------------------------------------------------------------------*/

/* What a vocs answered, with its name and status. NULL if it is no answer. */
static ov_value *admin_answer(const char *name, const ov_value *input){

    const ov_value *response = ov_value_api_get_response(input);

    if (ov_value_api_get_error(input)) {

        ov_value *out = admin_told(name, OV_CORE_ADMIN_ERROR);
        const char *desc = ov_value_api_get_error_desc(input);
        char text[ADMIN_DESC_MAX + 1] = {0};

        // told within the web page, as text
        snprintf(text, sizeof(text), "%s", desc ? desc : "");

        ov_value *code =
            ov_value_number((double)ov_value_api_get_error_code(input));

        if (!ov_value_object_set(out, "code", code)) ov_value_free(code);
        if (text[0] && !set_string_field(out, "error", text))
            ov_log_error("error of vocs %s not told", name);

        return out;
    }

    if (!ov_value_is_object(response)) return NULL;

    char *json = ov_value_json_encode(response);
    const bool fits = json && (strlen(json) <= OV_CORE_ADMIN_RESPONSE_MAX);
    free(json);

    if (!fits) {
        ov_log_error("answer of vocs %s is longer than %d bytes, dropped", name,
                     OV_CORE_ADMIN_RESPONSE_MAX);
        return admin_told(name, OV_CORE_ADMIN_TOO_LARGE);
    }

    ov_value *out = ov_value_clone(response);

    if (ov_value_object_has(out, OV_KEY_NAME)) ov_value_object_del(out, OV_KEY_NAME);
    if (ov_value_object_has(out, OV_KEY_STATUS))
        ov_value_object_del(out, OV_KEY_STATUS);

    if (set_string_field(out, OV_KEY_NAME, name) &&
        set_string_field(out, OV_KEY_STATUS, OV_CORE_ADMIN_OK))
        return out;

    return ov_value_free(out);
}

/* The answer of a vocs to one of the events of the admins. One which was not
 * asked for, by another daemon or for another request, is dropped. */
static void daemon_admin_answer(void *userdata, const char *name, int socket,
    const ov_value *input){

    ov_core *self = ov_core_cast(userdata);
    if (!self || !name || !input) return;

    const char *uuid = ov_value_api_get_uuid(input);

    // these are sent by the control only
    if (!ov_value_api_get_response(input) && !ov_value_api_get_error(input)) {
        ov_log_error("%s of the daemon at socket %i ignored: it is no answer",
                     name, socket);
        return;
    }

    if (!uuid) return;

    const int64_t connection =
        (int64_t)ov_app_get_connection_id(self->daemon.app, socket);

    bool found = false;

    pthread_mutex_lock(&self->admin.lock);

    for (size_t i = 0; !found && (i < ADMIN_OPEN_MAX); i++) {

        AdminRequest *request = &self->admin.open[i];

        if (!request->used || (0 != strcmp(uuid, request->uuid)) ||
            (0 != strcmp(name, request->event)))
            continue;

        for (size_t k = 0; !found && (k < request->count); k++) {

            AdminVocs *vocs = &request->vocs[k];

            if ((vocs->socket != socket) || (vocs->connection != connection) ||
                vocs->answer)
                continue;

            found = true;

            // (not much: the size was checked)
            vocs->answer = admin_answer(vocs->name, input);
            if (!vocs->answer)
                vocs->answer = admin_told(vocs->name, OV_CORE_ADMIN_ERROR);
        }
    }

    pthread_mutex_unlock(&self->admin.lock);

    if (!found)
        ov_log_warning("answer %s of the daemon at socket %i not asked for, "
                       "or too late", name, socket);
}

/*----------------------------------------------------------------------------*/

struct keep_clients {

    ov_core *self;
    const char *admin;
    ov_value *dropped; // keys of those which are not kept
};

static bool keep_client(const char *key, ov_value *val, void *data){

    struct keep_clients *keep = data;

    const char *user = ov_value_get_string(ov_value_object_get(val, OV_KEY_USER));
    const char *role = ov_value_get_string(ov_value_object_get(val, OV_KEY_ROLE));

    // the vocs chose them already: checked again with the DB of the control
    if (admin_of_entity(keep->self, keep->admin, OV_VOCS_DB_USER, user) ||
        (role && (0 != strcmp(role, OV_KEY_ADMIN)) &&
         admin_of_entity(keep->self, keep->admin, OV_VOCS_DB_ROLE, role)))
        return true;

    ov_value *name = ov_value_string(key);
    if (!ov_value_array_push(keep->dropped, name)) ov_value_free(name);
    return true;
}

/* Clients of other domains, which a vocs told of nevertheless */
static void admin_filter_clients(ov_core *self, const char *admin,
                                 ov_value *answer){

    ov_value *clients = ov_value_object_get(answer, OV_CORE_ADMIN_KEY_CLIENTS);
    if (0 == ov_value_object_count(clients)) return;

    ov_value *dropped = ov_value_array();
    struct keep_clients keep = {.self = self, .admin = admin, .dropped = dropped};

    ov_value_object_for_each(clients, &keep, keep_client);

    for (size_t i = 0; i < ov_value_array_count(dropped); i++)
        ov_value_object_del(clients, ov_value_get_string(
                                         ov_value_array_get(dropped, i)));

    if (0 < ov_value_array_count(dropped))
        ov_log_error("vocs %s told admin %s of %zu clients of other domains: "
                     "dropped",
                     ov_value_get_string(ov_value_object_get(answer, OV_KEY_NAME)),
                     admin, ov_value_array_count(dropped));

    ov_value_free(dropped);
}

/*----------------------------------------------------------------------------*/

/* Answer the web client of request, which was taken out of the open ones */
static void admin_answer_web(ov_core *self, AdminRequest *request){

    size_t timeout = 0;
    ov_value *list = request->told;
    request->told = NULL;

    if (!list) list = ov_value_array();

    for (size_t i = 0; i < request->count; i++) {

        ov_value *item = request->vocs[i].answer;
        request->vocs[i].answer = NULL;

        if (!item) {
            item = admin_told(request->vocs[i].name, OV_CORE_ADMIN_TIMEOUT);
            timeout++;
        }

        if (!request->all && (0 == strcmp(request->event, OV_CORE_ADMIN_STATE)))
            admin_filter_clients(self, request->admin, item);

        if (!ov_value_array_push(list, item)) ov_value_free(item);
    }

    ov_log_info("%s of admin %s: %zu vocs asked, %zu did not answer in time",
                request->event, request->admin, request->count, timeout);

    ov_value *response = ov_value_object();
    ov_value *out = ov_value_api_create_success_response(request->request);

    if (!ov_value_object_set(response, "vocs", list)) ov_value_free(list);
    if (!ov_value_object_set(out, OV_KEY_RESPONSE, response))
        ov_value_free(response);

    // the connection may be another one by now
    if (out && (0 != request->connection) &&
        (request->connection ==
         ov_app_get_connection_id(self->web.app, request->socket)))
        ov_app_send(self->web.app, request->socket, out);
    else
        ov_log_warning("%s of admin %s not answered: the connection is gone",
                       request->event, request->admin);

    ov_value_free(out);
    request->request = ov_value_free(request->request);
}

/* Answer the requests each vocs answered, or which timed out. By the thread
 * of the event loop. */
static void admin_finish(ov_core *self, uint64_t now){

    for (size_t i = 0; i < ADMIN_OPEN_MAX; i++) {

        AdminRequest done = {0};

        pthread_mutex_lock(&self->admin.lock);

        AdminRequest *request = &self->admin.open[i];
        bool complete = request->used;

        for (size_t k = 0; complete && (k < request->count); k++)
            complete = (NULL != request->vocs[k].answer);

        // (the clock may be set back meanwhile)
        if (request->used && !complete &&
            ((now < request->start_usec) ||
             (now - request->start_usec >= OV_CORE_ADMIN_TIMEOUT_USEC)))
            complete = true;

        if (complete) {
            done = *request;
            *request = (AdminRequest){0};
        }

        pthread_mutex_unlock(&self->admin.lock);

        if (done.used) admin_answer_web(self, &done);
    }
}

/*----------------------------------------------------------------------------*/

/* admin_broadcast and admin_state of a web client, see ov_core_admin.h:
 *
 *  admin_broadcast     { "message" : { ... },
 *                        "target" : { "type" : "domain", "id" : "..." } }
 *  admin_state         {}
 *
 * answered once each vocs answered, or the time is over:
 *
 *  { "vocs" : [ { "name" : "...", "status" : "ok", <its answer> }, ... ] } */
static void web_admin_event(void *userdata, const char *name, int socket,
    const ov_value *input){

    ov_core *self = ov_core_cast(userdata);
    if (!self || !name || !input) return;

    bool all = false;
    uint64_t code = 0;
    const char *desc = NULL;

    const ov_value *par = ov_value_api_get_parameter(input);
    const ov_value *message = ov_value_object_get(par, OV_CORE_ADMIN_KEY_MESSAGE);
    const ov_value *target = ov_value_object_get(par, OV_CORE_ADMIN_KEY_TARGET);
    const bool broadcast = (0 == strcmp(name, OV_CORE_ADMIN_BROADCAST));

    char *user = ov_app_is_authenticated(self->web.app, socket)
                     ? ov_app_get_user(self->web.app, socket)
                     : NULL;

    ov_value *out = ov_value_object();

    if (!admin_may(self, user, &all)) {

        code = OV_ERROR_CODE_AUTH;

    } else if (broadcast && !admin_message_fits(message)) {

        code = OV_ERROR_CODE_PARAMETER_ERROR;
        desc = "message is no object, or too long";

    } else if (broadcast &&
               (code = admin_check_target(self, user, all, target))) {

        if (OV_ERROR_CODE_AUTH == code)
            ov_log_error("%s of admin %s refused: the target is not within "
                         "its domains", name, user);

    } else if (!out) {

        code = OV_ERROR_CODE_PROCESSING_ERROR;

    } else {

        if (broadcast) {

            ov_value *copy = ov_value_clone(message);
            if (!copy ||
                !ov_value_object_set(out, OV_CORE_ADMIN_KEY_MESSAGE, copy)) {
                ov_value_free(copy);
                code = OV_ERROR_CODE_PROCESSING_ERROR;
            }

            if (!code) {
                const char *type = ov_value_get_string(
                    ov_value_object_get(target, OV_KEY_TYPE));
                const char *id = ov_value_get_string(
                    ov_value_object_get(target, OV_KEY_ID));

                // the target as checked, nothing else of it
                if (type && id) {
                    ov_value *to = ov_value_object();
                    if (!to || !set_string_field(to, OV_KEY_TYPE, type) ||
                        !set_string_field(to, OV_KEY_ID, id) ||
                        !ov_value_object_set(out, OV_CORE_ADMIN_KEY_TARGET,
                                             to)) {
                        ov_value_free(to);
                        code = OV_ERROR_CODE_PROCESSING_ERROR;
                    }
                }
            }
        }

        if (!code) {
            code = admin_start(self, socket, input, name, user, all, out);
            out = NULL;

            if (OV_ERROR_CODE_MAX_ERROR == code)
                desc = "one request at a time, try again later";
        }
    }

    ov_value_free(out);

    if (code) {

        if (!desc)
            desc = (OV_ERROR_CODE_AUTH == code) ? OV_ERROR_DESC_AUTH
                   : (OV_ERROR_CODE_PARAMETER_ERROR == code)
                       ? OV_ERROR_DESC_PARAMETER_ERROR
                       : OV_ERROR_DESC_PROCESSING_ERROR;

        // a response contains its request: not the message once more
        ov_value *request =
            ov_value_api_message_create(name, ov_value_api_get_uuid(input), 0);
        ov_value *error = ov_value_api_create_error_response(request, code, desc);
        ov_app_send(self->web.app, socket, error);
        ov_value_free(error);
        ov_value_free(request);
    }

    ov_data_pointer_free(user);
}

/*----------------------------------------------------------------------------*/

static bool register_daemon_events(ov_core *self){

    if (!self || !self->daemon.app) goto error;

    // "register" is for daemons logged in only, see is_daemon_user
    if (!ov_app_enable_login(self->daemon.app)) goto error;

    if (!ov_app_register(self->daemon.app,
        "register",
        self,
        daemon_register)) goto error;

    if (!ov_app_register(self->daemon.app,
        "get_configuration",
        self,
        daemon_get_configuration)) goto error;

    if (!ov_app_register(self->daemon.app,
        "log",
        self,
        daemon_log)) goto error;

    if (!ov_app_register(self->daemon.app,
        KEY_INFO,
        self,
        daemon_info)) goto error;

    /* "public": not refused by the app, it checks itself that a vocs is
     * registered here whose user is logged in, with TLS as well */
    if (!ov_app_register_public(self->daemon.app,
        "db_changed",
        self,
        daemon_db_changed)) goto error;

    // answers of the vocs, see admin_start
    if (!ov_app_register(self->daemon.app,
        OV_CORE_ADMIN_BROADCAST,
        self,
        daemon_admin_answer)) goto error;

    if (!ov_app_register(self->daemon.app,
        OV_CORE_ADMIN_STATE,
        self,
        daemon_admin_answer)) goto error;
                           
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool is_authorized_admin(ov_core *self, int socket) {

    bool ok = false;

    if (!self || !ov_app_is_authenticated(self->web.app, socket))
        return false;

    char *user = ov_app_get_user(self->web.app, socket);

    ok = is_control_admin(self, user);
    ov_data_pointer_free(user);

    return ok;
}

/*----------------------------------------------------------------------------*/

static bool add_daemon(const void *key, void *val, void *data){

    UNUSED(key); // the socket, NULL is socket 0

    ov_value *copy = NULL;
    ov_value *orig = ov_value_cast(val);
    ov_value *store = ov_value_cast(data);
    if (!orig || !store) return false;

    if (!ov_value_copy((void**)&copy, orig)) return false;

    ov_value_object_del(copy, KEY_CONNECTION);

    if (!ov_value_array_push(store, copy)) {
        ov_value_free(copy);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static ov_value *get_daemons(ov_core *self){

    ov_value *out = ov_value_array();
    if (!self) goto error;

    // not a part of the daemons as if it were all of them
    if (!ov_socket_json_for_each(self->daemon.sockets, out, add_daemon))
        goto error;

    return out;

error:
    ov_value_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static void web_get_daemons(void *userdata, const char *name, int socket,
    const ov_value *input){

    ov_value *out = NULL;
    ov_value *val = NULL;

    ov_core *self = ov_core_cast(userdata);
    if (!self || !name || !input) goto error;

    if (!is_authorized_admin(self, socket)){

        out = ov_value_api_create_error_response(
            input,
            OV_ERROR_CODE_AUTH,
            OV_ERROR_DESC_AUTH);

        goto response;
    }

    
    val = get_daemons(self);
    if (!val){

        out = ov_value_api_create_error_response(
            input,
            OV_ERROR_CODE_PROCESSING_ERROR,
            OV_ERROR_DESC_PROCESSING_ERROR);

        goto response;
    }

    out = ov_value_api_create_success_response(input);
    if (!ov_value_object_set(out, "response", val)){
        
        val = ov_value_free(val);
        out = ov_value_free(out);

        out = ov_value_api_create_error_response(
            input,
            OV_ERROR_CODE_PROCESSING_ERROR,
            OV_ERROR_DESC_PROCESSING_ERROR);
    }

response:
    
    ov_app_send(self->web.app, socket, out);
    out = ov_value_free(out);

    return;
error:
    ov_value_free(out);
    return;
}

/*----------------------------------------------------------------------------*/

struct changed {

    ov_core *self;
    const char *type;
    const char *name;
};

/* Tell the daemon to ask for its config again. The config is not sent here: it
 * might overtake an older one, which is the answer to the daemon right now. */
static bool tell_changed(const void *key, void *val, void *data){

    // (the key is the socket: NULL is socket 0)

    struct changed *changed = data;
    int socket = (int)(intptr_t)key;

    const char *type = ov_value_get_string(ov_value_object_get(val, "type"));
    const char *name = ov_value_get_string(ov_value_object_get(val, "name"));

    if (!type || !name || (0 != strcmp(type, changed->type)) ||
        (0 != strcmp(name, changed->name)))
        return true;

    ov_value *msg = ov_value_api_message_create("configuration_changed", NULL, 0);

    // it is stored anyway, the daemon gets it once it asks
    if (!ov_app_send(changed->self->daemon.app, socket, msg))
        ov_log_error("daemon at socket %i not told of its configuration", socket);

    ov_value_free(msg);
    return true;
}

/*----------------------------------------------------------------------------*/

static void web_set_configuration(void *userdata, const char *event, int socket,
    const ov_value *input){

    ov_core *self = ov_core_cast(userdata);
    if (!self || !event || !input) return;

    uint64_t code = 0;
    const char *desc = NULL;

    const ov_value *par = ov_value_api_get_parameter(input);
    const char *type = ov_value_get_string(ov_value_object_get(par, "type"));
    const char *name = ov_value_get_string(ov_value_object_get(par, "name"));
    const ov_value *config = ov_value_object_get(par, "configuration");

    if (!is_authorized_admin(self, socket)) {

        code = OV_ERROR_CODE_AUTH;
        desc = OV_ERROR_DESC_AUTH;

    } else if (!is_daemon_id(type, OV_CORE_DAEMON_TYPE_SIZE) ||
               !is_daemon_id(name, OV_CORE_DAEMON_NAME_SIZE) ||
               !ov_value_is_object(config)) {

        code = OV_ERROR_CODE_INPUT_ERROR;
        desc = OV_ERROR_DESC_INPUT_ERROR;

    } else if (!ov_core_config_store_set(self->config_store, type, name, config)) {

        ov_log_error("failed to store the configuration of a daemon at %s",
                     self->config.path);

        code = OV_ERROR_CODE_PROCESSING_ERROR;
        desc = OV_ERROR_DESC_PROCESSING_ERROR;

    } else {

        // (the daemon does not need to be registered)
        struct changed changed = {.self = self, .type = type, .name = name};

        if (!ov_socket_json_for_each(self->daemon.sockets, &changed, tell_changed))
            ov_log_error("daemons not told of a changed configuration");
    }

    // a response contains its request: never echo configuration secrets back
    ov_value *request =
        ov_value_api_message_create(event, ov_value_api_get_uuid(input), 0);

    ov_value *out = code ? ov_value_api_create_error_response(request, code, desc)
                         : ov_value_api_create_success_response(request);

    ov_app_send(self->web.app, socket, out);
    ov_value_free(out);
    ov_value_free(request);
}

/*----------------------------------------------------------------------------*/

static void web_get_configurations(void *userdata, const char *event,
    int socket, const ov_value *input){

    ov_core *self = ov_core_cast(userdata);
    if (!self || !event || !input) return;

    ov_value *out = NULL;

    // the same users as for set_configuration
    if (!is_authorized_admin(self, socket)) {

        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_AUTH, OV_ERROR_DESC_AUTH);

    } else {

        ov_value *val = ov_core_config_store_get_all(self->config_store);
        out = ov_value_api_create_success_response(input);

        if (!val || !ov_value_object_set(out, "response", val)) {

            ov_value_free(val);
            ov_value_free(out);
            out = ov_value_api_create_error_response(
                input, OV_ERROR_CODE_PROCESSING_ERROR,
                OV_ERROR_DESC_PROCESSING_ERROR);
        }
    }

    ov_app_send(self->web.app, socket, out);
    ov_value_free(out);
}

/*----------------------------------------------------------------------------*/

/* The authenticator of a user is lost: an admin removes it, the user itself
 * with its password only (a connection left open, or a session taken over, is
 * not enough: the connection goes back to the state after the password, where
 * a new authenticator is registered). A user of the config is up to the
 * admins of the control, see web_may_change_user. The last admin uses
 * RESET_MFA_FILE. */
static void web_reset_mfa(void *userdata, const char *event, int socket,
    const ov_value *input){

    ov_core *self = ov_core_cast(userdata);
    if (!self || !event || !input) return;

    ov_value *out = NULL;
    const ov_value *parameter = ov_value_api_get_parameter(input);

    const char *user =
        ov_value_get_string(ov_value_object_get(parameter, OV_KEY_USER));

    char *admin = ov_app_is_authenticated(self->web.app, socket)
                      ? ov_app_get_user(self->web.app, socket)
                      : NULL;

    ov_vocs_db_api_call call = {
        .db = self->config.db,
        .ldap = self->config.ldap.enabled ? &self->config.ldap.config : NULL,
        .user = admin,
        .out = ov_value_object(),
        .may_change_user = web_may_change_user,
        .may_create_domain = web_may_create_domain,
        .userdata = self};

    const bool own = admin && user && (0 == strcmp(admin, user));

    const bool allowed =
        admin && user && (own || web_may_change_user(&call, user)) &&
        (is_control_admin(self, admin) ||
         ov_vocs_db_api_may_change_login(self->config.db, admin, user));

    const uint64_t code =
        (allowed && own)
            ? ov_vocs_db_api_check_password(
                  &call, ov_value_get_string(ov_value_object_get(
                             parameter, OV_AUTH_KEY_CURRENT_PASSWORD)))
            : 0;

    // a password must not be sent back
    ov_value *request = ov_auth_sanitize_request(input);

    if (admin && !user) {

        out = ov_value_api_create_error_response(
            request, OV_ERROR_CODE_PARAMETER_ERROR,
            OV_ERROR_DESC_PARAMETER_ERROR);

    } else if (!allowed) {

        out = ov_value_api_create_error_response(
            request, OV_ERROR_CODE_AUTH, OV_ERROR_DESC_AUTH);

    } else if (code) {

        out = ov_value_api_create_error_response(
            request, code, ov_vocs_db_api_error_desc(code));

        // it tells what is wrong
        if (ov_value_object_set(out, OV_VALUE_API_KEY_RESPONSE, call.out))
            call.out = NULL;

    } else if (ov_app_reset_mfa(self->web.app, user)) {

        ov_log_warning("authenticators of user %s removed by %s", user, admin);
        out = ov_value_api_create_success_response(request);

    } else {

        ov_log_error("failed to remove the authenticators of user %s", user);
        out = ov_value_api_create_error_response(
            request, OV_ERROR_CODE_PROCESSING_ERROR,
            OV_ERROR_DESC_PROCESSING_ERROR);
    }

    ov_app_send(self->web.app, socket, out);
    ov_value_free(out);
    ov_value_free(request);
    ov_value_free(call.out);
    ov_data_pointer_free(admin);
}

/*----------------------------------------------------------------------------*/

/* Users named by whoever has access to the directory of the control, one in
 * each line. The file is removed before it is used: if this is not possible it
 * would remove the new authenticators as well, with each start. */
static void reset_mfa_by_file(ov_core *self) {

    char path[PATH_MAX] = {0};
    int size = snprintf(path, sizeof(path), "%s/%s", self->config.path,
                        RESET_MFA_FILE);

    if ((0 > size) || (PATH_MAX <= size)) return;

    uint8_t *text = NULL;
    size_t length = 0;

    if (!read_regular_file_limited(path, RESET_MFA_MAX_BYTES, &text, &length)) {
        if (ENOENT != errno)
            ov_log_error("failed to read %s, no authenticator removed", path);
        goto done;
    }

    if (0 != unlink(path)) {
        ov_log_error("failed to remove %s, no authenticator removed", path);
        goto done;
    }

    const char *end = (const char *)text + length;

    for (const char *line = (const char *)text; line < end;) {

        const char *next = memchr(line, '\n', (size_t)(end - line));
        if (!next) next = end;

        size_t chars = (size_t)(next - line);
        if ((0 < chars) && ('\r' == line[chars - 1])) chars--;

        char user[256] = {0};

        if (sizeof(user) <= chars) {
            ov_log_error("%s: name too long, ignored", path);
        } else if (0 < chars) {

            memcpy(user, line, chars);

            if (ov_app_reset_mfa(self->web.app, user))
                ov_log_warning("authenticators of user %s removed, as told by "
                               "%s", user, path);
            else
                ov_log_error("failed to remove the authenticators of user %s",
                             user);
        }

        if (next < end)
            line = next + 1;
        else
            break;
    }

done:
    ov_data_pointer_free(text);
}

/*----------------------------------------------------------------------------*/

/* Read or change the DB. What the user may do is checked by the event itself,
 * e.g. the admin of a project may change this project only. */
static void web_db_event(void *userdata, const char *name, int socket,
    const ov_value *input){

    ov_core *self = ov_core_cast(userdata);
    const ov_vocs_db_api_event *event = ov_vocs_db_api_find(name);
    if (!self || !event || !input) return;

    char *user = ov_app_get_user(self->web.app, socket);

    ov_vocs_db_api_call call = {
        .db = self->config.db,
        .ldap = self->config.ldap.enabled ? &self->config.ldap.config : NULL,
        .user = user,
        .input = ov_value_api_get_parameter(input),
        .out = ov_value_object(),
        .may_change_user = web_may_change_user,
        .may_create_domain = web_may_create_domain,
        .userdata = self,
        .want_users = true};

    const bool change = (OV_VOCS_DB_API_CHANGE == event->kind);

    uint64_t code = (user && call.db) ? event->run(&call) : OV_ERROR_CODE_AUTH;
    bool self_deleted = false;

    /* Who is gone, moved or has another password is logged out, the
     * connection this is for as well if its user is gone. Set by changes
     * only, with an error as well if the change is done (an LDAP import which
     * is not saved). */
    for (size_t i = 0; i < ov_value_array_count(call.users); i++) {

        const char *dropped_user =
            ov_value_get_string(ov_value_array_get(call.users, i));
        if (!dropped_user) continue;

        drop_user(self, dropped_user);

        if (!self_deleted && user && (0 == strcmp(dropped_user, user)) &&
            !ov_vocs_db_entity_exists(call.db, OV_VOCS_DB_USER, user)) {
            ov_app_logout(self->web.app, socket);
            self_deleted = true;
        }
    }

    if (!code && change) {

        ov_log_info("%s by user %s", name, user);
        atomic_store(&self->db.changed, true);

    } else if ((OV_ERROR_CODE_PROCESSING_ERROR == code) &&
               (0 == strcmp(event->name, OV_VOCS_DB_LDAP_IMPORT))) {

        /* It may be done but not saved, as the daily one (cb_imported): who was
         * removed kept the rights at each vocs until some other change */
        ov_log_error("%s by user %s failed, or is not saved", name, user);
        atomic_store(&self->db.changed, true);
    }

    ov_value_free(call.users);

    // a password must not be sent back
    ov_value *request = ov_auth_sanitize_request(input);

    ov_value *out = code
        ? ov_value_api_create_error_response(request, code,
                                             ov_vocs_db_api_error_desc(code))
        : ov_value_api_create_success_response(request);

    // with an error as well: it tells what is wrong
    if (!ov_value_object_set(out, OV_VALUE_API_KEY_RESPONSE, call.out))
        ov_value_free(call.out);

    ov_app_send(self->web.app, socket, out);
    if (self_deleted) ov_app_close(self->web.app, socket);
    ov_value_free(out);
    ov_value_free(request);
    ov_data_pointer_free(user);
}

/*----------------------------------------------------------------------------*/
/* Admin WebSocket API for central licensing                                  */
/*----------------------------------------------------------------------------*/

/* @returns false if there is no memory: value is freed then */
static bool license_set(ov_value *object, const char *key, ov_value *value) {

    if (value && ov_value_object_set(object, key, value)) return true;
    ov_value_free(value);
    return false;
}

/*----------------------------------------------------------------------------*/

static void web_license_send_status(ov_core *self, int socket,
                                    const ov_value *input) {

    ov_value *payload = NULL;
    if (self->license.store) {
        payload = ov_license_store_status_to_value(self->license.store, 0);
        if (payload && !license_set(payload, "enabled", ov_value_bool(true)))
            payload = ov_value_free(payload);
    } else {
        payload = ov_value_object();
        if (payload &&
            (!license_set(payload, "enabled", ov_value_bool(false)) ||
             !license_set(payload, "valid", ov_value_bool(true)) ||
             !license_set(payload, "status", ov_value_string("disabled")) ||
             !license_set(payload, "public_key_embedded",
                          ov_value_bool(ov_license_is_key_embedded()))))
            payload = ov_value_free(payload);
    }

    ov_value *out = ov_value_api_create_success_response(input);
    if (!out || !payload || !ov_value_object_set(out, "response", payload)) {
        ov_value_free(payload);
        ov_value_free(out);
        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PROCESSING_ERROR,
            OV_ERROR_DESC_PROCESSING_ERROR);
    }

    if (out) ov_app_send(self->web.app, socket, out);
    ov_value_free(out);
}

static void web_license_status(void *userdata, const char *name, int socket,
                               const ov_value *input) {

    UNUSED(name);
    ov_core *self = ov_core_cast(userdata);
    if (!self || !input) return;

    if (!is_authorized_admin(self, socket)) {
        ov_value *out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_AUTH, OV_ERROR_DESC_AUTH);
        if (out) ov_app_send(self->web.app, socket, out);
        ov_value_free(out);
        return;
    }

    web_license_send_status(self, socket, input);
}

static void web_license_verify(void *userdata, const char *name, int socket,
                               const ov_value *input) {

    UNUSED(name);
    ov_core *self = ov_core_cast(userdata);
    if (!self || !input) return;

    ov_value *out = NULL;
    if (!is_authorized_admin(self, socket)) {
        out = ov_value_api_create_error_response(input, OV_ERROR_CODE_AUTH,
                                                 OV_ERROR_DESC_AUTH);
        goto done;
    }
    if (!self->license.store) {
        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PROCESSING_ERROR, "licensing is not enabled");
        goto done;
    }

    const ov_value *params = ov_value_object_get(input, OV_KEY_PARAMETER);
    const char *lic_json =
        ov_value_get_string(ov_value_object_get(params, "license"));
    const char *feature =
        ov_value_get_string(ov_value_object_get(params, "feature"));
    if (!lic_json || !lic_json[0]) {
        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PARAMETER_ERROR,
            "parameter.license is required");
        goto done;
    }

    ov_license *decoded = NULL;
    ov_license_status st = ov_license_store_verify_candidate(
        self->license.store, lic_json, (feature && feature[0]) ? feature : NULL,
        0, &decoded);

    ov_value *res = ov_value_object();
    const bool complete =
        res &&
        license_set(res, "status",
                    ov_value_string(ov_license_status_to_string(st))) &&
        license_set(res, "valid", ov_value_bool(OV_LICENSE_OK == st)) &&
        (!feature || !feature[0] ||
         license_set(res, "feature", ov_value_string(feature))) &&
        (!decoded || license_set(res, "license", ov_license_to_value(decoded)));
    ov_license_free(decoded);

    out = ov_value_api_create_success_response(input);
    if (!out || !complete || !ov_value_object_set(out, "response", res)) {
        ov_value_free(res);
        ov_value_free(out);
        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PROCESSING_ERROR,
            OV_ERROR_DESC_PROCESSING_ERROR);
    }

done:
    if (out) ov_app_send(self->web.app, socket, out);
    ov_value_free(out);
}

static void web_license_install(void *userdata, const char *name, int socket,
                                const ov_value *input) {

    UNUSED(name);
    ov_core *self = ov_core_cast(userdata);
    if (!self || !input) return;

    ov_value *out = NULL;
    if (!is_authorized_admin(self, socket)) {
        out = ov_value_api_create_error_response(input, OV_ERROR_CODE_AUTH,
                                                 OV_ERROR_DESC_AUTH);
        goto done;
    }
    if (!self->license.store) {
        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PROCESSING_ERROR, "licensing is not enabled");
        goto done;
    }

    const ov_value *params = ov_value_object_get(input, OV_KEY_PARAMETER);
    const char *lic_json =
        ov_value_get_string(ov_value_object_get(params, "license"));
    if (!lic_json || !lic_json[0]) {
        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PARAMETER_ERROR,
            "parameter.license is required");
        goto done;
    }

    ov_license_status st =
        ov_license_store_install(self->license.store, lic_json, 0);
    if (OV_LICENSE_OK != st) {
        char msg[128] = {0};
        snprintf(msg, sizeof(msg), "license installation rejected: %s",
                 ov_license_status_to_string(st));
        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PARAMETER_ERROR, msg);
        goto done;
    }

    ov_log_info("license: new license installed via ov_cc admin API");
    atomic_store(&self->license.check_daemons, true);
    web_license_send_status(self, socket, input);
    return;

done:
    if (out) ov_app_send(self->web.app, socket, out);
    ov_value_free(out);
}

static void web_license_reject(void *userdata, const char *name, int socket,
                               const ov_value *input) {

    UNUSED(name);
    ov_core *self = ov_core_cast(userdata);
    if (!self || !input) return;

    ov_value *out = NULL;
    if (!is_authorized_admin(self, socket)) {
        out = ov_value_api_create_error_response(input, OV_ERROR_CODE_AUTH,
                                                 OV_ERROR_DESC_AUTH);
        goto done;
    }
    if (!self->license.store) {
        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PROCESSING_ERROR, "licensing is not enabled");
        goto done;
    }

    const ov_value *params = ov_value_object_get(input, OV_KEY_PARAMETER);
    const char *crl_json =
        ov_value_get_string(ov_value_object_get(params, "crl"));
    const char *id = ov_value_get_string(ov_value_object_get(params, "id"));
    const char *reason =
        ov_value_get_string(ov_value_object_get(params, "reason"));

    if (crl_json && crl_json[0]) {
        if (!ov_license_store_apply_crl(self->license.store, crl_json)) {
            out = ov_value_api_create_error_response(
                input, OV_ERROR_CODE_PARAMETER_ERROR,
                "signed CRL verification or persistence failed");
            goto done;
        }
        ov_log_info("license: signed revocation list applied via ov_cc");
        atomic_store(&self->license.check_daemons, true);
        web_license_send_status(self, socket, input);
        return;
    }

    if (!id || !id[0]) {
        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PARAMETER_ERROR,
            "parameter.id or parameter.crl is required");
        goto done;
    }

    if (!ov_license_store_reject_id(
            self->license.store, id,
            (reason && reason[0]) ? reason : "rejected by admin")) {
        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PROCESSING_ERROR,
            "failed to persist license rejection");
        goto done;
    }

    ov_log_info("license: license id '%s' rejected via ov_cc", id);
    atomic_store(&self->license.check_daemons, true);
    web_license_send_status(self, socket, input);
    return;

done:
    if (out) ov_app_send(self->web.app, socket, out);
    ov_value_free(out);
}

static void web_license_unreject(void *userdata, const char *name, int socket,
                                 const ov_value *input) {

    UNUSED(name);
    ov_core *self = ov_core_cast(userdata);
    if (!self || !input) return;

    ov_value *out = NULL;
    if (!is_authorized_admin(self, socket)) {
        out = ov_value_api_create_error_response(input, OV_ERROR_CODE_AUTH,
                                                 OV_ERROR_DESC_AUTH);
        goto done;
    }
    if (!self->license.store) {
        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PROCESSING_ERROR, "licensing is not enabled");
        goto done;
    }

    const ov_value *params = ov_value_object_get(input, OV_KEY_PARAMETER);
    const char *id = ov_value_get_string(ov_value_object_get(params, "id"));
    if (!id || !id[0]) {
        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PARAMETER_ERROR, "parameter.id is required");
        goto done;
    }

    if (!ov_license_store_unreject_id(self->license.store, id)) {
        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PARAMETER_ERROR,
            "license id not found in local rejections");
        goto done;
    }

    ov_log_info("license: local rejection removed for id '%s'", id);
    web_license_send_status(self, socket, input);
    return;

done:
    if (out) ov_app_send(self->web.app, socket, out);
    ov_value_free(out);
}

static void web_license_remove(void *userdata, const char *name, int socket,
                               const ov_value *input) {

    UNUSED(name);
    ov_core *self = ov_core_cast(userdata);
    if (!self || !input) return;

    ov_value *out = NULL;
    if (!is_authorized_admin(self, socket)) {
        out = ov_value_api_create_error_response(input, OV_ERROR_CODE_AUTH,
                                                 OV_ERROR_DESC_AUTH);
        goto done;
    }
    if (!self->license.store) {
        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PROCESSING_ERROR, "licensing is not enabled");
        goto done;
    }

    if (!ov_license_store_remove(self->license.store)) {
        out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_PROCESSING_ERROR,
            "failed to remove installed license");
        goto done;
    }

    ov_log_info("license: active license removed via ov_cc");
    atomic_store(&self->license.check_daemons, true);
    web_license_send_status(self, socket, input);
    return;

done:
    if (out) ov_app_send(self->web.app, socket, out);
    ov_value_free(out);
}

static void web_license_reload(void *userdata, const char *name, int socket,
                               const ov_value *input) {

    UNUSED(name);
    ov_core *self = ov_core_cast(userdata);
    if (!self || !input) return;

    if (!is_authorized_admin(self, socket)) {
        ov_value *out = ov_value_api_create_error_response(
            input, OV_ERROR_CODE_AUTH, OV_ERROR_DESC_AUTH);
        if (out) ov_app_send(self->web.app, socket, out);
        ov_value_free(out);
        return;
    }

    if (self->license.store) {
        ov_license_store_reload(self->license.store);
        atomic_store(&self->license.check_daemons, true);
    }

    web_license_send_status(self, socket, input);
}

/*----------------------------------------------------------------------------*/

static bool register_web_events(ov_core *self){

    if (!self || !self->web.app) goto error;

    if (!ov_app_enable_login(self->web.app)) goto error;

    if (!ov_app_register(self->web.app,
        "get_daemons",
        self,
        web_get_daemons)) goto error;

    if (!ov_app_register(self->web.app,
        "set_configuration",
        self,
        web_set_configuration)) goto error;

    if (!ov_app_register(self->web.app,
        "get_configurations",
        self,
        web_get_configurations)) goto error;

    if (!ov_app_register(self->web.app,
        "reset_mfa",
        self,
        web_reset_mfa)) goto error;

    if (!ov_app_register(self->web.app,
        OV_CORE_ADMIN_BROADCAST,
        self,
        web_admin_event)) goto error;

    if (!ov_app_register(self->web.app,
        OV_CORE_ADMIN_STATE,
        self,
        web_admin_event)) goto error;

    if (!ov_app_register(self->web.app, OV_CORE_EVENT_LICENSE_STATUS, self,
                         web_license_status))
        goto error;
    if (!ov_app_register(self->web.app, OV_CORE_EVENT_LICENSE_VERIFY, self,
                         web_license_verify))
        goto error;
    if (!ov_app_register(self->web.app, OV_CORE_EVENT_LICENSE_INSTALL, self,
                         web_license_install))
        goto error;
    if (!ov_app_register(self->web.app, OV_CORE_EVENT_LICENSE_REJECT, self,
                         web_license_reject))
        goto error;
    if (!ov_app_register(self->web.app, OV_CORE_EVENT_LICENSE_UNREJECT, self,
                         web_license_unreject))
        goto error;
    if (!ov_app_register(self->web.app, OV_CORE_EVENT_LICENSE_REMOVE, self,
                         web_license_remove))
        goto error;
    if (!ov_app_register(self->web.app, OV_CORE_EVENT_LICENSE_RELOAD, self,
                         web_license_reload))
        goto error;

    size_t count = 0;
    const ov_vocs_db_api_event *list = ov_vocs_db_api_events(&count);

    for (size_t i = 0; i < count; i++)
        if ((OV_VOCS_DB_API_OWN != list[i].kind) &&
            !ov_app_register(self->web.app, list[i].name, self, web_db_event))
            goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* TLS is used with certificates of both sides only */
static bool init_ssl(ov_core_config *config){

    ov_io_ssl_config *ssl = &config->ssl;

    bool cert = (0 != ssl->certificate.cert[0]);
    bool key = (0 != ssl->certificate.key[0]);
    bool client_ca = (0 != ssl->ca.client_ca[0]);

    if (TLS != config->socket.type) {

        if (cert || key || client_ca) {
            ov_log_error("control with certificates, but the type of the socket "
                         "is not TLS: they would not be used");
            return false;
        }

        return ov_peer_login_socket_allowed(&config->socket, config->plaintext,
                                            "control socket");
    }

    /* Without certificate of its own the listener of the io uses the domains,
     * and asks no client for a certificate */
    if (!cert || !key || !client_ca) {
        ov_log_error("control with TLS needs certificate, key and the CA of "
                     "the daemons (client_ca)");
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* dir/name if out is not set, not cut if it is too long: ov_core_log refuses
 * an empty one */
static void default_path(char out[PATH_MAX], const char *dir, const char *name){

    if (0 != out[0]) return;

    int size = snprintf(out, PATH_MAX, "%s/%s", dir, name);
    if ((0 > size) || (PATH_MAX <= size)) out[0] = 0;
}

/*----------------------------------------------------------------------------*/

static bool init_config(ov_core_config *config){

    if (!config || !config->loop || !config->io) goto error;

    // a path set by the caller without its end
    if (!memchr(config->path, 0, PATH_MAX)) goto error;

    // the configured path did not fit: not replaced by the default
    if (config->path_invalid) goto error;

    // an entry left out: its user was not bound any more
    if (config->daemon_identities_invalid) {
        ov_log_error("control config: daemon_identities is not usable");
        goto error;
    }

    for (size_t i = 0; i < OV_CORE_MAX_DAEMON_IDENTITIES; i++)
        if (!memchr(config->daemon_identities[i].user, 0,
                    sizeof(config->daemon_identities[i].user)) ||
            !memchr(config->daemon_identities[i].type, 0,
                    sizeof(config->daemon_identities[i].type)) ||
            !memchr(config->daemon_identities[i].name, 0,
                    sizeof(config->daemon_identities[i].name)))
            goto error;

    if (0 == config->socket.host[0])
        goto error;

    if (0 == config->socket.port)
        goto error;

    if (!init_ssl(config))
        goto error;

    if (0 == config->limits.threadlock_timeout_usec)
        config->limits.threadlock_timeout_usec = 500000;

    if (0 == config->limits.response_usec)
        config->limits.response_usec = 5000000;

    if (0 == config->limits.message_queue_capacity)
        config->limits.message_queue_capacity = 10000;

    if (0 == config->limits.max_lifetime_usec)
        config->limits.max_lifetime_usec = 3600000000;

    if (0 == config->path[0])
        /* the state directory of the packages, ov_cc may write there */
        snprintf(config->path, sizeof(config->path), "%s",
                 OV_CORE_CONFIG_STORE_PATH);

    /* Messages are no configuration: they grow, and /etc may be a small
     * partition of the system */
    if (0 == strncmp(config->path, "/etc/", 5))
        default_path(config->log.path, "/var/log/openvocs", "messages");
    else
        default_path(config->log.path, config->path, "log");

    default_path(config->log.key, config->path, "log.key");

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* A plugin changed the DB: sent to each vocs, see cb_check */
static void plugin_db_changed(void *userdata){

    ov_core *self = ov_core_cast(userdata);
    if (self) atomic_store(&self->db.changed, true);
}

/* an admin of the control, see ov_app_plugin_host.is_service_admin */
static bool plugin_is_service_admin(void *userdata, const char *user){

    ov_core *self = ov_core_cast(userdata);
    return self && is_control_admin(self, user);
}

/*----------------------------------------------------------------------------*/

ov_io_config ov_core_io_config(ov_io_config config) {

    if (0 == config.limits.max_send_queue_bytes)
        config.limits.max_send_queue_bytes =
            OV_CORE_CLIENT_MESSAGE_MAX + OV_IO_DEFAULT_MAX_SEND_QUEUE_BYTES;

    return config;
}

/*----------------------------------------------------------------------------*/

ov_core *ov_core_create(ov_core_config config){

    ov_core *self = NULL;
    if (!init_config(&config)) goto error;

    self = calloc(1, sizeof(ov_core));
    if (!self) goto error;

    self->magic_bytes = MAGIC_BYTES;
    self->config = config;
    self->config.plugins.load = NULL; // of the caller
    self->socket = -1;

    // needed for the import, wiped by ov_core_free
    if (!config.ldap.enabled)
        ov_arch_explicit_bzero(self->config.ldap.config.pass,
                               sizeof(self->config.ldap.config.pass));

    self->db.timer = OV_TIMER_INVALID;
    atomic_init(&self->db.changed, false);
    self->db.rehashed = ov_vocs_db_rehashed(self->config.db);

    if (!ov_thread_lock_init(&self->db.lock,
                             config.limits.threadlock_timeout_usec)) {
        ov_arch_explicit_bzero(self->config.ldap.config.pass,
                               sizeof(self->config.ldap.config.pass));
        self = OV_CORE_FREE(self);
        goto error;
    }

    if (0 != pthread_mutex_init(&self->db.apply, NULL)) {
        ov_thread_lock_clear(&self->db.lock);
        ov_arch_explicit_bzero(self->config.ldap.config.pass,
                               sizeof(self->config.ldap.config.pass));
        self = OV_CORE_FREE(self);
        goto error;
    }

    if (0 != pthread_mutex_init(&self->admin.lock, NULL)) {
        pthread_mutex_destroy(&self->db.apply);
        ov_thread_lock_clear(&self->db.lock);
        ov_arch_explicit_bzero(self->config.ldap.config.pass,
                               sizeof(self->config.ldap.config.pass));
        self = OV_CORE_FREE(self);
        goto error;
    }

    if (!reserve_config_users(self) || !init_import(self)) goto error;

    if (0 == self->config.admins[0][0])
        ov_log_error("control without admins: nobody is an admin of the "
                     "control, nobody sees or sets the configurations of the "
                     "daemons or creates domains (an admin of a domain was "
                     "one up to 4.6.3). Set control/admins, e.g. "
                     "\"admins\" : [ \"admin\" ].");

    if (!has_identities(&self->config))
        ov_log_warning("control without daemon_identities: each user of a "
                       "daemon registers with any type and name, and gets the "
                       "configuration stored for them");

    /* These are removed when they are read. With files of a later version there
     * the start failed only behind it, and they were gone for the later version
     * as well. (Without them a path is refused by who uses it, as before.) */
    if (has_files_read_once(self) &&
        !ov_disk_format_check(self->config.path, "Control"))
        goto error;

    load_accepted(self);

    ov_app_config web_app_config = (ov_app_config){
        .loop = config.loop,
        .io = config.io,
        .db = config.db,
        .mfa = true,
        .ldap.enabled = config.ldap.enabled,
        .ldap.config = config.ldap.config,
        .webauthn.require_user_verification =
            config.webauthn.require_user_verification,
        .callbacks.userdata = self,
        .callbacks.close = cb_websocket_close,
        .limits.max_lifetime_usec = config.limits.max_lifetime_usec,
        .limits.threadlock_timeout_usec = config.limits.threadlock_timeout_usec,
        .limits.message_queue_capacity = config.limits.message_queue_capacity,
        .limits.response_usec = config.limits.response_usec,
        .limits.threads = config.limits.threads
    };

    snprintf(web_app_config.name, sizeof(web_app_config.name), "%s", "cc_web");

    if (0 != config.path[0])
        snprintf(web_app_config.session, sizeof(web_app_config.session), "%s", config.path);

    self->web.app = ov_app_create(web_app_config);
    ov_arch_explicit_bzero(web_app_config.ldap.config.pass,
                           sizeof(web_app_config.ldap.config.pass));
    if (!self->web.app) goto error;

    ov_app_config daemon_app_config = (ov_app_config){
        .loop = config.loop,
        .io = config.io,
        .db = config.db,
        .mfa = false,
        .callbacks.userdata = self,
        .callbacks.close = cb_daemon_app_close,
        .limits.max_lifetime_usec = config.limits.max_lifetime_usec,
        .limits.threadlock_timeout_usec = config.limits.threadlock_timeout_usec,
        .limits.message_queue_capacity = config.limits.message_queue_capacity,
        .limits.response_usec = config.limits.response_usec,
        .limits.threads = config.limits.threads
    };

    snprintf(daemon_app_config.name, sizeof(daemon_app_config.name), "%s", "cc_daemon");

    if (0 != config.path[0])
        snprintf(daemon_app_config.session, sizeof(daemon_app_config.session), "%s", config.path);

    self->daemon.app = ov_app_create(daemon_app_config);
    if (!self->daemon.app) goto error;

    self->daemon.sockets = ov_socket_json_create((ov_socket_json_config){
        .loop = self->config.loop,
        .limits.threadlock_timeout_usec = self->config.limits.threadlock_timeout_usec
    });

    if (!self->daemon.sockets) goto error;

    // no reason not to start: the daemons keep their messages
    self->log = ov_core_log_create(config.log);
    if (!self->log) ov_log_error("no log of the daemons");

    if (!register_daemon_events(self)) goto error;
    if (!register_web_events(self)) goto error;

    reset_mfa_by_file(self);

    ov_core_config_store_config store_config = {
        .loop = config.loop,
        .limits.threadlock_timeout_usec = config.limits.threadlock_timeout_usec
    };
    snprintf(store_config.path, sizeof(store_config.path), "%s", config.path);

    self->config_store = ov_core_config_store_create(store_config);
    if (!self->config_store) goto error;

    if (ov_license_is_key_embedded() || config.license.configured ||
        (config.license.config.public_key_pem &&
         config.license.config.public_key_pem[0])) {

        self->license.store = ov_license_store_create(config.license.config);
        if (!self->license.store) goto error;

        if (config.license.reload_usec > 0) {
            self->license.next_reload_usec =
                next_reload(ov_time_get_current_time_usecs(),
                            config.license.reload_usec);
        }
        atomic_init(&self->license.check_daemons, false);
        config.plugins.license = self->license.store;

        char reason[OV_LICENSE_REASON_MAX] = {0};
        ov_license_status st = ov_license_store_check_feature(
            self->license.store, NULL, 0, reason, sizeof(reason));
        ov_log_info("license: central enforcement active (key=%s, status=%s)",
                    ov_license_is_key_embedded() ? "embedded" : "configured",
                    ov_license_status_to_string(st));
    }

    config.plugins.is_service_admin = plugin_is_service_admin;

    self->web.plugins = ov_app_plugins_create(
        config.plugins, OV_APP_PLUGIN_SERVICE_CONTROL, self->web.app,
        config.db, config.loop, self, plugin_db_changed);
    if (!self->web.plugins) goto error;

    self->socket = ov_app_open_listener(self->daemon.app,
        (ov_io_socket_config){
            .socket = config.socket,
            .ssl = config.ssl
        });

    if (-1 == self->socket) {
        ov_log_error("Failed to open the socket for daemons at %s:%i",
                     config.socket.host, config.socket.port);
        goto error;
    }

    self->db.timer =
        config.loop->timer.set(config.loop, CHECK_USEC, self, cb_check);
    if (OV_TIMER_INVALID == self->db.timer) goto error;

    ov_arch_explicit_bzero(config.ldap.config.pass,
                           sizeof(config.ldap.config.pass));
    return self;
error:
    ov_arch_explicit_bzero(config.ldap.config.pass,
                           sizeof(config.ldap.config.pass));
    ov_core_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_core *ov_core_free(ov_core *self){

    if (!ov_core_cast(self)) return self;

    ov_timer_keep_unset(self->config.loop, self->db.timer, self, cb_check);

    self->db.timer = OV_TIMER_INVALID;

    /* Stop plugins and drain any in-flight daemon_log -> tell_log calls before
     * freeing web.app (plugins hold host->app == web.app). */
    ov_app_plugins_stop(self->web.plugins);

    /* Free web.app before daemon.app: web workers send to daemon.app, whereas
     * daemon workers only reached web.plugins via tell_log (stopped above). */
    self->web.app = ov_app_free(self->web.app);
    self->daemon.app = ov_app_free(self->daemon.app);

    // everything below is used by their threads, which are not to be stopped
    if (self->web.app || self->daemon.app) {
        ov_log_error("threads of the control still run, it is not freed");
        return self;
    }

    // used by the workers of web.app and daemon.app, both joined by now
    self->web.plugins = ov_app_plugins_free(self->web.plugins);

    /* Changes since the last cb_check, e.g. by a plugin at last: nobody else
     * saves them */
    if (atomic_exchange(&self->db.changed, false) && self->config.persistance &&
        !ov_vocs_db_persistance_save_later(self->config.persistance))
        ov_log_error("failed to save the last changes of the DB");

    save_accepted(self);

    // used by the workers of the daemon app, joined by now
    self->daemon.sockets = ov_socket_json_free(self->daemon.sockets);
    self->config_store = ov_core_config_store_free(self->config_store);
    self->license.store = ov_license_store_free(self->license.store);

    self->log = ov_core_log_free(self->log);

    self->db.waiting = ov_value_free(self->db.waiting);
    self->db.users = ov_value_free(self->db.users);
    ov_thread_lock_clear(&self->db.lock);
    pthread_mutex_destroy(&self->db.apply);

    // used by the workers of both apps, joined by now
    for (size_t i = 0; i < ADMIN_OPEN_MAX; i++) {

        AdminRequest *request = &self->admin.open[i];
        request->request = ov_value_free(request->request);
        request->told = ov_value_free(request->told);
        for (size_t k = 0; k < request->count; k++)
            request->vocs[k].answer = ov_value_free(request->vocs[k].answer);
    }

    pthread_mutex_destroy(&self->admin.lock);
    ov_arch_explicit_bzero(self->config.ldap.config.pass,
                           sizeof(self->config.ldap.config.pass));

    self->magic_bytes = 0;
    self = OV_CORE_FREE(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_core_set_webauthn_relying_party(ov_core *self, const ov_value *input){

    if (!ov_core_cast(self))
        return false;

    /* Of the control, or at the top level, like
     * webauthn/require_user_verification */
    const ov_value *config = ov_value_object_get(input, "control");
    if (!config) config = ov_value_object_get(input, "central");
    if (!ov_value_object_get(config, "webauthn")) config = input;

    return ov_app_set_webauthn_relying_party(self->web.app, config);
}

/*----------------------------------------------------------------------------*/

ov_core *ov_core_cast(const void *data){

    if (!data)
        goto error;

    if (ov_magic_u16(data) == MAGIC_BYTES)
        return (ov_core *)data;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_core_enable_websocket_events(ov_core *self, const char *domain,
                                        const char *uri){

    if (!ov_core_cast(self) || !domain || !uri) return false;

    return ov_app_enable_websocket_events(self->web.app, domain, uri);
}

/*----------------------------------------------------------------------------*/

void (*ov_core_get_close_callback(ov_core *self))(void *userdata,
                                                        int socket){

    if (!ov_core_cast(self)) return NULL;

    return cb_websocket_close;
}

/*----------------------------------------------------------------------------*/

static uint64_t json_number_to_uint64(const ov_value *v, uint64_t max) {

    uint64_t out = 0;
    return ov_value_get_uint64(v, max, &out) ? out : 0;
}

/*----------------------------------------------------------------------------*/

/* Not cut if it is too long: the default is used */
static void copy_path(char out[PATH_MAX], const ov_value *value) {

    const char *path = ov_value_get_string(value);

    if (path && (strlen(path) < PATH_MAX))
        memcpy(out, path, strlen(path) + 1);
    else if (path)
        ov_log_error("control config: path of the messages too long, ignored");
}

/*----------------------------------------------------------------------------*/

static void users_from_value(char out[OV_CORE_MAX_DAEMON_USERS][256],
                             const ov_value *users, const char *key){

    size_t used = 0;

    for (size_t i = 0; i < ov_value_array_count(users); i++) {

        const char *name = ov_value_get_string(ov_value_array_get(users, i));

        // a name which was cut is the one of somebody else
        if (!name || (0 == name[0]) ||
            (OV_CORE_MAX_DAEMON_USERS <= used) ||
            (sizeof(out[0]) <= strlen(name))) {
            ov_log_error("control config: entry %zu of %s ignored", i, key);
            continue;
        }

        memcpy(out[used++], name, strlen(name) + 1);
    }
}

static void daemon_users_from_value(ov_core_config *out,
                                    const ov_value *config){

    const ov_value *users = ov_value_object_get(config, "daemon_users");

    if (users)
        users_from_value(out->daemon_users, users, "daemon_users");
    else
        snprintf(out->daemon_users[0], sizeof(out->daemon_users[0]), "%s",
                 OV_CORE_DEFAULT_DAEMON_USER);

    // if none of them is usable it is nobody but the admins, not anybody
    users = ov_value_object_get(config, "admins");
    out->admins_set = (NULL != users);
    users_from_value(out->admins, users, "admins");

    users = ov_value_object_get(config, "vocs_users");
    out->vocs_users_set = (NULL != users);

    if (users)
        users_from_value(out->vocs_users, users, "vocs_users");
    else
        snprintf(out->vocs_users[0], sizeof(out->vocs_users[0]), "%s",
                 OV_CORE_DEFAULT_VOCS_USER);
}

/*----------------------------------------------------------------------------*/

/* "type" or "name" of an entry of daemon_identities, any if there is none
 * @returns false if it is no type or name of a daemon */
static bool identity_from_value(char *out, size_t size, const ov_value *value){

    if (!value) return true;

    const char *str = ov_value_get_string(value);
    if (!is_daemon_id(str, size)) return false;

    memcpy(out, str, strlen(str) + 1);
    return true;
}

static void daemon_identities_from_value(ov_core_config *out,
                                         const ov_value *config){

    const ov_value *list = ov_value_object_get(config, "daemon_identities");
    if (!list) return;

    const size_t count = ov_value_array_count(list);

    if (!ov_value_is_array(list) || (OV_CORE_MAX_DAEMON_IDENTITIES < count)) {
        ov_log_error("control config: daemon_identities is no array of at "
                     "most %d entries", OV_CORE_MAX_DAEMON_IDENTITIES);
        out->daemon_identities_invalid = true;
        return;
    }

    for (size_t i = 0; i < count; i++) {

        const ov_value *item = ov_value_array_get(list, i);
        const char *user =
            ov_value_get_string(ov_value_object_get(item, OV_KEY_USER));

        // a name which was cut is the one of somebody else
        if (user && (0 != user[0]) &&
            (sizeof(out->daemon_identities[i].user) > strlen(user)) &&
            identity_from_value(out->daemon_identities[i].type,
                                sizeof(out->daemon_identities[i].type),
                                ov_value_object_get(item, OV_KEY_TYPE)) &&
            identity_from_value(out->daemon_identities[i].name,
                                sizeof(out->daemon_identities[i].name),
                                ov_value_object_get(item, OV_KEY_NAME))) {

            memcpy(out->daemon_identities[i].user, user, strlen(user) + 1);
            continue;
        }

        ov_log_error("control config: entry %zu of daemon_identities is not "
                     "usable", i);
        out->daemon_identities_invalid = true;
    }
}

/*----------------------------------------------------------------------------*/

static size_t wipe_ldap_password(ov_value *config){

    ov_value *ldap = ov_value_object_get(config, OV_KEY_LDAP);
    const ov_value *pass = ov_value_object_get(ldap, OV_KEY_PASSWORD);
    if (!pass) return 0;

    // (our own string within the value: wiped before it is freed)
    const char *str = ov_value_get_string(pass);
    if (str) ov_arch_explicit_bzero((void *)str, strlen(str));

    ov_value_object_del(ldap, OV_KEY_PASSWORD);
    return 1;
}

size_t ov_core_config_wipe_secrets(ov_value *input){

    if (!input) return 0;

    return wipe_ldap_password(ov_value_object_get(input, "control")) +
           wipe_ldap_password(ov_value_object_get(input, "central")) +
           wipe_ldap_password(input);
}

/*----------------------------------------------------------------------------*/

ov_core_config ov_core_config_from_value(const ov_value *input){

    ov_core_config out = {0};
    const ov_value *config = ov_value_object_get(input, "control");

    /* The library was named ov_central and read the key "central": configs
     * written for it are still read, "control" is used if both are set. */
    if (!config) config = ov_value_object_get(input, "central");

    if (!config) config = input;

    out.socket = ov_socket_configuration_from_value(
        ov_value_pointer_get(config, "/socket"), (ov_socket_configuration){0});

    out.ssl = ov_io_socket_config_from_value(config).ssl;
    out.plaintext = ov_value_is_true(ov_value_object_get(config, "plaintext"));

    out.ldap.config = ov_ldap_config_from_value(config);
    out.ldap.enabled = false;

    if (ov_value_is_true(ov_value_pointer_get(config, "/ldap/enabled")))
        out.ldap.enabled = true;

    /* Of the control, or at the top level: the key of ov_mfa */
    const char *uv = "/webauthn/require_user_verification";
    const ov_value *verification = ov_value_pointer_get(config, uv);
    if (!verification)
        verification = ov_value_pointer_get(input, uv);

    out.webauthn.require_user_verification = ov_value_is_true(verification);

    out.limits.threadlock_timeout_usec = json_number_to_uint64(
        ov_value_pointer_get(config, "/limits/threadlock_timeout_usec"), UINT64_MAX);

    out.limits.max_lifetime_usec = json_number_to_uint64(
        ov_value_pointer_get(config, "/limits/max_lifetime_usec"), UINT64_MAX);

    out.limits.message_queue_capacity = json_number_to_uint64(
        ov_value_pointer_get(config, "/limits/message_queue_capacity"), UINT64_MAX);

    out.limits.response_usec = json_number_to_uint64(
        ov_value_pointer_get(config, "/limits/response_usec"), UINT64_MAX);

    out.limits.threads = (size_t)json_number_to_uint64(
        ov_value_pointer_get(config, "/limits/threads"), SIZE_MAX);

    out.log.days = (uint32_t)json_number_to_uint64(
        ov_value_pointer_get(config, "/messages/days"), UINT32_MAX);

    copy_path(out.log.path, ov_value_pointer_get(config, "/messages/path"));
    copy_path(out.log.key, ov_value_pointer_get(config, "/messages/key"));

    out.log.max_bytes = 1024 * 1024 *
        json_number_to_uint64(ov_value_pointer_get(config, "/messages/max_mb"),
                              UINT64_MAX / (1024 * 1024));

    daemon_users_from_value(&out, config);
    daemon_identities_from_value(&out, config);

    // the file of ov_cc itself: the path as well
    out.plugins = ov_app_plugins_config_from_value(config);

    out.license.config = ov_license_store_config_from_value(
        config, &out.license.configured, &out.license.reload_usec);

    /* A path which does not fit was cut once, and some other directory
     * used, and returned unterminated then (whoever read it as a string
     * read beyond it). Now it is returned empty and path_invalid is set,
     * so ov_core_create does not use the default. (The mark was within
     * the path once, behind its end: a caller with a 1 there by chance was
     * refused, one which copied the string lost it.) */
    const char *str = ov_value_get_string(ov_value_pointer_get(config, "/path"));
    size_t len = str ? strlen(str) : 0;

    if (len >= PATH_MAX) {
        out.path_invalid = true;
    } else if (len > 0) {
        memcpy(out.path, str, len);
    }

    return out;
}
