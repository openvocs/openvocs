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
        @file           ov_vocs_merge.c
        @author         Markus Töpfer
        @date           2026-12-22

        ------------------------------------------------------------------------
*/
#include "../include/ov_vocs_merge.h"

#include <ov_app/ov_app.h>
#include <ov_app/ov_app_protocol.h>
#include <ov_app/ov_peer_login.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_error_codes.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_thread_lock.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>
#include <ov_value/ov_value_api.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define OV_VOCS_MERGE_MAGIC_BYTES 0x70cb

/* A lock which is waited for that long is logged, see ov_thread_lock_lock */
#define LOCK_USEC (1000ULL * 1000)

/*----------------------------------------------------------------------------*/

typedef struct {

    char *id;
    ov_socket_configuration group; // no host: the loop has none

} MergedLoop;

typedef struct Merge {

    struct Merge *next;

    ov_id id;
    MergedLoop loop[2];

    char *user;
    char *role; // may be NULL
    int64_t created;

    bool active; // told by the service

} Merge;

struct ov_vocs_merge {

    uint16_t magic_bytes;
    ov_vocs_merge_config config;

    ov_app *app; // used by the thread of the event loop only

    /* Held while anything below is used. Never while something is sent, or
     * the callback is called. */
    ov_thread_lock lock;

    int socket; // of the service registered, -1: none
    Merge *merges;
    uint64_t revision;
    bool changed; // since the service was told
};

/*
 *      ------------------------------------------------------------------------
 *
 *      MERGES
 *
 *      ------------------------------------------------------------------------
 */

static bool lock(ov_vocs_merge *self) {
    return ov_vocs_merge_cast(self) && ov_thread_lock_lock(&self->lock);
}

static void unlock(ov_vocs_merge *self) { ov_thread_lock_unlock(&self->lock); }

static void tell(ov_vocs_merge *self) {

    if (self->config.callback.changed)
        self->config.callback.changed(self->config.callback.userdata);
}

/*----------------------------------------------------------------------------*/

static Merge *merge_free(Merge *merge) {

    if (!merge) return NULL;

    free(merge->loop[0].id);
    free(merge->loop[1].id);
    free(merge->user);
    free(merge->role);
    free(merge);
    return NULL;
}

/* The place of the merge within the list, or its end */
static Merge **find_unlocked(ov_vocs_merge *self, const char *id) {

    Merge **pos = &self->merges;
    while (*pos && (0 != strcmp((*pos)->id, id))) pos = &(*pos)->next;
    return pos;
}

static bool same_group(const ov_socket_configuration *a,
                       const ov_socket_configuration *b) {

    return (a->port == b->port) && (0 == strcmp(a->host, b->host));
}

/* Something the service can join: whatever else the DB has for a loop was
 * merged, and never active */
static bool is_group(const ov_socket_configuration *group) {

    struct in_addr address = {0};

    return (0 != group->port) &&
           (1 == inet_pton(AF_INET, group->host, &address)) &&
           IN_MULTICAST(ntohl(address.s_addr));
}

/* Some merge has the loop, or its group: with a second one the audio of a loop
 * came to loops nobody merged it with */
static bool is_merged_unlocked(const ov_vocs_merge *self,
                               const MergedLoop *loop) {

    for (const Merge *merge = self->merges; merge; merge = merge->next)
        for (size_t i = 0; i < 2; i++)
            if ((0 == strcmp(merge->loop[i].id, loop->id)) ||
                same_group(&merge->loop[i].group, &loop->group))
                return true;

    return false;
}

/*----------------------------------------------------------------------------*/

static bool set(ov_value *object, const char *key, ov_value *value) {

    if (value && ov_value_object_set(object, key, value)) return true;

    ov_value_free(value);
    return false;
}

static bool push(ov_value *array, ov_value *value) {

    if (value && ov_value_array_push(array, value)) return true;

    ov_value_free(value);
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      MESSAGES TO THE SERVICE (thread of the event loop)
 *
 *      ------------------------------------------------------------------------
 */

/* {"loops":[{"id":"<id>","multicast":{...}},{...}]} */
static ov_value *merge_to_service(const Merge *merge) {

    ov_value *out = ov_value_object();
    ov_value *loops = ov_value_array();
    bool ok = true;

    for (size_t i = 0; i < 2; i++) {

        ov_value *loop = ov_value_object();
        ov_value *group = NULL;

        ok = set(loop, OV_KEY_ID, ov_value_string(merge->loop[i].id)) && ok;
        ok = ov_socket_configuration_to_value(merge->loop[i].group, &group) &&
             ok;
        ok = set(loop, OV_KEY_MULTICAST, group) && ok;
        ok = push(loops, loop) && ok;
    }

    if (set(out, OV_KEY_LOOPS, loops) && ok) return out;

    return ov_value_free(out);
}

/* Add "merges" to object: always all of them */
static bool set_merges_unlocked(const ov_vocs_merge *self, ov_value *object) {

    ov_value *merges = ov_value_object();
    bool ok = true;

    for (const Merge *merge = self->merges; merge; merge = merge->next)
        ok = set(merges, merge->id, merge_to_service(merge)) && ok;

    return set(object, OV_KEY_MERGES, merges) && ok;
}

/*----------------------------------------------------------------------------*/

void ov_vocs_merge_send(ov_vocs_merge *self) {

    if (!lock(self)) return;

    if (!self->changed || (-1 == self->socket)) {
        // the service asks once it registered
        unlock(self);
        return;
    }

    ov_value *msg = ov_value_api_message_create(OV_KEY_MERGES, NULL, 0);
    const bool ok =
        set_merges_unlocked(self, ov_value_api_set_parameter(msg));
    const int socket = self->socket;

    self->changed = false;
    unlock(self);

    if (!ok || !ov_app_send(self->app, socket, msg)) {

        ov_log_error("failed to tell the merges to the service at %i", socket);

        // tried again: a merge which was lifted must not go on
        if (lock(self)) {
            self->changed = true;
            unlock(self);
        }
    }

    ov_value_free(msg);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS OF THE SERVICE (logged in, see ov_app_config.peer)
 *
 *      ------------------------------------------------------------------------
 */

/* @param out  response, taken, may be NULL */
static void answer(ov_vocs_merge *self, int socket, const ov_value *input,
                   uint64_t code, const char *desc, ov_value *out) {

    ov_value *msg =
        code ? ov_value_api_create_error_response(input, code, desc)
             : ov_value_api_create_success_response(input);

    if (out) set(msg, OV_VALUE_API_KEY_RESPONSE, out);

    if (!ov_app_send(self->app, socket, msg))
        ov_log_error("failed to answer the merge service at %i", socket);

    ov_value_free(msg);
}

/*----------------------------------------------------------------------------*/

static void cb_register(void *userdata, const char *name, int socket,
                        const ov_value *input) {

    UNUSED(name);

    ov_vocs_merge *self = ov_vocs_merge_cast(userdata);
    if (!lock(self)) return;

    const int former = self->socket;

    if (-1 == former) {
        self->socket = socket;
        self->revision++;
    }

    unlock(self);

    if ((-1 != former) && (socket != former)) {

        // it closes the connection, and tries again later on
        ov_log_error("merge service at %i refused: there is one at %i", socket,
                     former);
        answer(self, socket, input, OV_ERROR_CODE_ALREADY_SET,
               "another merge service is registered", NULL);
        return;
    }

    answer(self, socket, input, 0, NULL, NULL);

    if (-1 == former) {
        ov_app_protocol_check(input, "merge service", socket);
        ov_log_info("merge service registered at socket %i", socket);
        tell(self);
    }
}

/*----------------------------------------------------------------------------*/

static void cb_merges(void *userdata, const char *name, int socket,
                      const ov_value *input) {

    UNUSED(name);

    ov_vocs_merge *self = ov_vocs_merge_cast(userdata);
    if (!lock(self)) return;

    ov_value *out = ov_value_object();
    const bool ok =
        (socket == self->socket) && set_merges_unlocked(self, out);

    if (ok) self->changed = false;

    unlock(self);

    if (ok) {
        answer(self, socket, input, 0, NULL, out);
        return;
    }

    ov_value_free(out);
    answer(self, socket, input, OV_ERROR_CODE_PROCESSING_ERROR,
           "not registered, or no merges", NULL);
}

/*----------------------------------------------------------------------------*/

static void cb_merge(void *userdata, const char *name, int socket,
                     const ov_value *input) {

    UNUSED(name);

    ov_vocs_merge *self = ov_vocs_merge_cast(userdata);

    const ov_value *par = ov_value_api_get_parameter(input);
    const char *id = ov_value_get_string(ov_value_object_get(par, OV_KEY_ID));
    const ov_value *state = ov_value_object_get(par, OV_KEY_ACTIVE);

    if (!id || !ov_value_is_bool(state)) {
        ov_log_error("merge service sent an invalid event");
        return;
    }

    const bool active = ov_value_is_true(state);

    if (!lock(self)) return;

    // (it may have been lifted meanwhile)
    Merge *merge = (socket == self->socket) ? *find_unlocked(self, id) : NULL;
    const bool changed = merge && (active != merge->active);

    if (changed) {
        merge->active = active;
        self->revision++;
    }

    unlock(self);

    if (!changed) return;

    if (active)
        ov_log_info("merge %s is active", ov_string_sanitize(id));
    else
        ov_log_error("merge %s is not active any more", ov_string_sanitize(id));

    tell(self);
}

/*----------------------------------------------------------------------------*/

static void cb_close(void *userdata, int socket) {

    ov_vocs_merge *self = ov_vocs_merge_cast(userdata);
    if (!lock(self)) return;

    const bool gone = (socket == self->socket);

    if (gone) {

        self->socket = -1;
        self->revision++;

        // it ends them as well, see ov_merge_app.h
        for (Merge *merge = self->merges; merge; merge = merge->next)
            merge->active = false;
    }

    unlock(self);

    if (!gone) return;

    ov_log_error("merge service at socket %i is gone", socket);
    tell(self);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_vocs_merge *ov_vocs_merge_create(ov_vocs_merge_config config) {

    if (!config.loop || !config.io || !config.db) return NULL;

    if (0 == config.listener.socket.host[0]) {
        ov_log_error("merge config without socket for the merge service");
        return NULL;
    }

    if (!ov_peer_login_socket_allowed(&config.listener.socket, config.plaintext,
                                      "socket for the merge service"))
        return NULL;

    if (0 == config.password.path[0]) {
        ov_log_error("merge config without password of the merge service");
        return NULL;
    }

    ov_vocs_merge *self = calloc(1, sizeof(ov_vocs_merge));
    if (!self) return NULL;

    // (free needs the lock)
    if (!ov_thread_lock_init(&self->lock, LOCK_USEC)) {
        free(self);
        return NULL;
    }

    self->magic_bytes = OV_VOCS_MERGE_MAGIC_BYTES;
    self->config = config;
    self->socket = -1;

    ov_app_config app = {.loop = config.loop,
                         .io = config.io,
                         .name = "vocs_merge",
                         .events_in_loop = true,
                         .callbacks.userdata = self,
                         .callbacks.close = cb_close};

    memcpy(app.peer.password_path, config.password.path,
           sizeof(app.peer.password_path));

    self->app = ov_app_create(app);

    if (!self->app ||
        !ov_app_register(self->app, OV_KEY_REGISTER, self, cb_register) ||
        !ov_app_register(self->app, OV_KEY_MERGES, self, cb_merges) ||
        !ov_app_register(self->app, OV_KEY_MERGE, self, cb_merge))
        goto error;

    if (-1 == ov_app_open_listener(self->app, config.listener)) {
        ov_log_error("failed to open the socket for the merge service %s:%i",
                     config.listener.socket.host, config.listener.socket.port);
        goto error;
    }

    return self;
error:
    // outside of a callback the app is always freed, and self with it
    // NOLINTBEGIN(clang-analyzer-unix.Malloc)
    ov_vocs_merge_free(self);
    return NULL;
    // NOLINTEND(clang-analyzer-unix.Malloc)
}

/*----------------------------------------------------------------------------*/

ov_vocs_merge *ov_vocs_merge_free(ov_vocs_merge *self) {

    if (!ov_vocs_merge_cast(self)) return self;

    // calls back with self: kept as long as it is there
    self->app = ov_app_free(self->app);
    if (self->app) return self;

    while (self->merges) {
        Merge *merge = self->merges;
        self->merges = merge->next;
        merge_free(merge);
    }

    ov_thread_lock_clear(&self->lock);

    self->magic_bytes = 0;
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_vocs_merge *ov_vocs_merge_cast(const void *data) {

    if (!data || (OV_VOCS_MERGE_MAGIC_BYTES != ov_magic_u16(data))) return NULL;

    return (ov_vocs_merge *)data;
}

/*----------------------------------------------------------------------------*/

ov_vocs_merge_config ov_vocs_merge_config_from_value(const ov_value *input) {

    ov_vocs_merge_config out = {0};

    out.listener = ov_io_socket_config_from_value(input);
    out.plaintext = ov_value_is_true(ov_value_object_get(input, "plaintext"));

    const char *path = ov_value_get_string(
        ov_value_pointer_get(input, "/" OV_KEY_PASSWORD "/" OV_KEY_PATH));

    // not cut if it is too long: some other file was used
    if (path && (strlen(path) < sizeof(out.password.path)))
        memcpy(out.password.path, path, strlen(path) + 1);
    else if (path)
        ov_log_error("merge config: password path is too long, ignored");

    return out;
}

/*----------------------------------------------------------------------------*/

static Merge *merge_create(const char *const loops[2], const char *user,
                           const char *role) {

    Merge *merge = calloc(1, sizeof(Merge));
    if (!merge) return NULL;

    for (size_t i = 0; i < 2; i++)
        merge->loop[i].id = ov_string_dup(loops[i]);

    merge->user = ov_string_dup(user);
    if (role) merge->role = ov_string_dup(role);
    merge->created = (int64_t)time(NULL);

    if (merge->loop[0].id && merge->loop[1].id && merge->user &&
        (!role || merge->role) && ov_id_fill_with_uuid(merge->id))
        return merge;

    return merge_free(merge);
}

/*----------------------------------------------------------------------------*/

uint64_t ov_vocs_merge_add(ov_vocs_merge *self, const char *const loops[2],
                           const char *user, const char *role, ov_id id) {

    if (!ov_vocs_merge_cast(self)) return OV_ERROR_CODE_NOT_ENABLED_ERROR;

    if (!loops || !loops[0] || !loops[1] || !user || !id)
        return OV_ERROR_CODE_PARAMETER_ERROR;

    Merge *merge = merge_create(loops, user, role);
    if (!merge) return OV_ERROR_CODE_PROCESSING_ERROR;

    MergedLoop *a = &merge->loop[0];
    MergedLoop *b = &merge->loop[1];

    if (!lock(self)) {
        merge_free(merge);
        return OV_ERROR_CODE_PROCESSING_ERROR;
    }

    /* With the lock: a loop which is changed after this is seen by
     * ov_vocs_merge_update_loops, which finds the merge then. Read before, the
     * merge went on with a group the loop did not have any more. */
    a->group = ov_vocs_db_get_multicast_group(self->config.db, a->id);
    b->group = ov_vocs_db_get_multicast_group(self->config.db, b->id);

    uint64_t code = 0;
    size_t count = 0;

    for (const Merge *other = self->merges; other; other = other->next) count++;

    if ((0 == strcmp(a->id, b->id)) || !is_group(&a->group) ||
        !is_group(&b->group) || same_group(&a->group, &b->group)) {

        // (names of the user, one after the other: one buffer for both)
        ov_log_error("%s cannot merge %s", user, ov_string_sanitize(a->id));
        ov_log_error("... and %s: two loops with different multicast groups "
                     "are required",
                     ov_string_sanitize(b->id));
        code = OV_ERROR_CODE_PARAMETER_ERROR;

    } else if (-1 == self->socket)
        code = OV_ERROR_CODE_NOT_ENABLED_ERROR;
    else if (is_merged_unlocked(self, a) || is_merged_unlocked(self, b))
        code = OV_ERROR_CODE_ALREADY_SET;
    else if (OV_VOCS_MERGE_MAX <= count)
        code = OV_ERROR_CODE_PROCESSING_ERROR;

    if (0 == code) {

        memcpy(id, merge->id, sizeof(ov_id));
        ov_log_info("%s merged the loops %s and %s: merge %s", user, a->id,
                    b->id, merge->id);

        // the last one: the order for the clients is the one of the creation
        Merge **pos = &self->merges;
        while (*pos) pos = &(*pos)->next;
        *pos = merge;
        merge = NULL;

        self->revision++;
        self->changed = true;
    }

    unlock(self);
    merge_free(merge);
    return code;
}

/*----------------------------------------------------------------------------*/

uint64_t ov_vocs_merge_remove(ov_vocs_merge *self, const char *id,
                              const char *user) {

    if (!id) return OV_ERROR_CODE_PARAMETER_ERROR;
    if (!lock(self)) return OV_ERROR_CODE_NOT_FOUND;

    Merge **pos = find_unlocked(self, id);
    Merge *merge = *pos;

    if (merge) {

        ov_log_info("%s ended merge %s of the loops %s and %s",
                    user ? user : "somebody", merge->id, merge->loop[0].id,
                    merge->loop[1].id);

        *pos = merge->next;
        self->revision++;
        self->changed = true;
    }

    unlock(self);

    if (!merge) return OV_ERROR_CODE_NOT_FOUND;

    merge_free(merge);
    return 0;
}

/*----------------------------------------------------------------------------*/

/* @returns false if one of the loops is gone */
static bool update_unlocked(ov_vocs_merge *self, Merge *merge) {

    for (size_t i = 0; i < 2; i++) {

        MergedLoop *loop = &merge->loop[i];

        if (!ov_vocs_db_entity_exists(self->config.db, OV_VOCS_DB_LOOP,
                                      loop->id))
            return false;

        const ov_socket_configuration group =
            ov_vocs_db_get_multicast_group(self->config.db, loop->id);

        if (same_group(&group, &loop->group)) continue;

        // the service tells once it is again
        loop->group = group;
        merge->active = false;
    }

    return true;
}

void ov_vocs_merge_update_loops(ov_vocs_merge *self) {

    if (!lock(self)) return;

    // also without any other change: a loop may have another name
    const bool changed = (NULL != self->merges);

    Merge **pos = &self->merges;

    while (*pos) {

        Merge *merge = *pos;

        if (update_unlocked(self, merge)) {
            pos = &merge->next;
            continue;
        }

        ov_log_warning("merge %s of the loops %s and %s ends: a loop is gone",
                       merge->id, merge->loop[0].id, merge->loop[1].id);
        *pos = merge->next;
        merge_free(merge);
    }

    if (changed) {
        self->revision++;
        self->changed = true;
    }

    unlock(self);

    if (!changed) return;

    // (the service by the next ov_vocs_merge_send)
    tell(self);
}

/*----------------------------------------------------------------------------*/

/* loops: the ones of the DB */
static ov_value *merge_to_client(const Merge *merge, const ov_value *loops) {

    ov_value *out = ov_value_object();
    ov_value *both = ov_value_array();
    bool ok = true;

    for (size_t i = 0; i < 2; i++) {

        const char *id = merge->loop[i].id;
        const char *name = ov_value_get_string(
            ov_value_object_get(ov_value_object_get(loops, id), OV_KEY_NAME));

        ov_value *loop = ov_value_object();
        ok = set(loop, OV_KEY_ID, ov_value_string(id)) && ok;
        ok = set(loop, OV_KEY_NAME, ov_value_string(name ? name : id)) && ok;
        ok = push(both, loop) && ok;
    }

    ok = set(out, OV_KEY_LOOPS, both) && ok;
    ok = set(out, OV_KEY_ID, ov_value_string(merge->id)) && ok;
    ok = set(out, OV_KEY_USER, ov_value_string(merge->user)) && ok;
    ok = set(out, OV_KEY_ROLE,
             merge->role ? ov_value_string(merge->role) : ov_value_null()) &&
         ok;
    ok = set(out, OV_KEY_CREATED, ov_value_int(merge->created)) && ok;
    ok = set(out, OV_KEY_ACTIVE, ov_value_bool(merge->active)) && ok;

    return ok ? out : ov_value_free(out);
}

ov_value *ov_vocs_merge_to_value(ov_vocs_merge *self) {

    ov_value *out = ov_value_object();
    ov_value *merges = ov_value_array();
    ov_value *loops = NULL;

    bool ok = true;
    bool available = false;
    uint64_t revision = 0;

    const bool enabled = lock(self);

    if (enabled) {

        available = (-1 != self->socket);
        revision = self->revision;

        if (self->merges) loops = ov_vocs_db_get_loops(self->config.db);

        for (const Merge *merge = self->merges; merge; merge = merge->next)
            ok = push(merges, merge_to_client(merge, loops)) && ok;

        unlock(self);
    }

    ov_value_free(loops);

    ok = set(out, "enabled", ov_value_bool(enabled)) && ok;
    ok = set(out, OV_KEY_AVAILABLE, ov_value_bool(available)) && ok;
    ok = set(out, "revision", ov_value_int((int64_t)revision)) && ok;
    ok = set(out, OV_KEY_MERGES, merges) && ok;

    return ok ? out : ov_value_free(out);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_merge_is_connected(ov_vocs_merge *self) {

    if (!lock(self)) return false;

    const bool connected = (-1 != self->socket);
    unlock(self);
    return connected;
}
