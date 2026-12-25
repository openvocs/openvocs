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
        @file           ov_vocs.c
        @author         Markus Töpfer
        @date           2026-12-07


        ------------------------------------------------------------------------
*/
#include "../include/ov_vocs.h"
#include "../include/ov_vocs_api.h"

#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_error_codes.h>
#include <ov_base/ov_id.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>

#include <ov_app/ov_core_admin.h>
#include <ov_app/ov_core_client.h>
#include <ov_vocs_db/ov_vocs_db.h>
#include <ov_vocs_db/ov_vocs_db_changes.h>
#include <ov_net/ov_timer_keep.h>
#include <ov_vocs_db/ov_vocs_db_persistance.h>

#include <errno.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define OV_VOCS_MAGIC_BYTES 0x70c5

/* URI of the websocket of the clients */
#define API_URI "/api"

/* Interval to look for changes of the plugins, as the one of ov_core */
#define CHECK_USEC 250000

/* Changes not answered are sent again (replaced by tests) */
#ifndef ANSWER_USEC
#define ANSWER_USEC (10ULL * 1000 * 1000)
#endif

/* Time a plugin which changed the DB has to tell so, before an update of the
 * control replaces it (replaced by tests) */
#ifndef TELL_USEC
#define TELL_USEC (3ULL * 1000 * 1000)
#endif

/* An update of the control which could not be used is tried again after this
 * time, twice of it, and so on (replaced by tests) */
#ifndef APPLY_USEC
#define APPLY_USEC (1000ULL * 1000)
#endif

/* The number of times. Without memory for a copy it goes on with the longest
 * time, about 8 minutes: it is no fault of the update. */
#define RETRIES 10

/*----------------------------------------------------------------------------*/

struct ov_vocs {

    uint16_t magic_bytes;
    ov_vocs_config config;

    ov_core_client *control;

    /* Users, roles and loops of the control, NULL if none were received */
    ov_value *auth;

    uint32_t timer; // see cb_check

    /* What plugins changed, sent to the control. Used by the thread of the
     * event loop only, but told. */
    struct {

        atomic_bool told; // by a plugin, not taken yet
        bool waiting;     // auth is to be applied by some cb_check
        uint64_t waiting_usec; // since then
        unsigned tries;        // of auth, which failed one after the other
        bool failed;           // to take what a plugin changed, logged once

        // users, roles and loops of the DB, when the last changes were taken
        ov_value *base;

        ov_value *list;     // not confirmed by the control, NULL if there are none
        char uuid[37];      // of the message with them, empty: not sent yet

        /* Changes since list was sent. Within list they were sent with another
         * uuid: if the control had accepted the former message already, its
         * changes were made twice, and undid what somebody changed there
         * meanwhile. */
        ov_value *next;

        uint64_t sent_usec; // 0: to be sent

    } changes;

    /* Whatever is started with a configuration of the control, each NULL if
     * not started. It is started and stopped as a whole: with an ov_io of its
     * own, as the domains of an ov_io cannot be changed. */

    ov_value *configuration;
    ov_io *io;
    ov_vocs_db *db;
    ov_vocs_db_persistance *persistance;
    ov_vocs_api *api;
};

/*----------------------------------------------------------------------------*/

/* Users, roles and loops of the DB, an empty object if there is nothing within
 * yet.
 * @returns NULL without memory. Not an empty one: all domains seemed to be
 *          deleted, and the control was told so. */
static ov_value *eject(ov_vocs *self) {

    errno = 0;
    ov_value *out = ov_vocs_db_eject(self->db, OV_VOCS_DB_TYPE_AUTH);

    return (out || (0 != errno)) ? out : ov_value_object();
}

/*----------------------------------------------------------------------------*/

/* Take what plugins changed, to be sent to the control
 * @param now  users, roles and loops of the DB
 * @returns false without memory: to be done once more, with the same base */
static bool take_changes(ov_vocs *self, const ov_value *now) {

    ov_value *added = ov_vocs_db_changes_create(self->changes.base, now);
    if (!added) return false;

    if (0 == ov_value_array_count(added)) {
        ov_value_free(added);
        return true;
    }

    // what was sent stays as it is until it is answered
    const bool sent = (0 != self->changes.uuid[0]);
    ov_value **list = sent ? &self->changes.next : &self->changes.list;

    if (!*list) *list = ov_value_array();

    // (with the same ones once more they replace each other)
    return ov_vocs_db_changes_add(*list, added);
}

/*----------------------------------------------------------------------------*/

static bool is_secret_key(const char *key) {

    if (!key) return false;

    return (0 == strcmp(key, OV_KEY_PASSWORD)) ||
           (0 == strcmp(key, "pass")) ||
           (0 == strcmp(key, "secret")) ||
           (0 == strcmp(key, "hash")) ||
           (0 == strcmp(key, "salt")) ||
           (0 == strcmp(key, "token")) ||
           (0 == strcmp(key, "credential"));
}

static void cleanse_value_secrets(ov_value *val, bool wipe_all);

static bool cleanse_object_entry(const char *key, ov_value *val, void *data) {

    bool wipe_all = *(const bool *)data;
    cleanse_value_secrets(val, wipe_all || is_secret_key(key));
    return true;
}

static bool change_path_is_secret(const ov_value *path) {

    const size_t n = ov_value_array_count(path);
    for (size_t i = 0; i < n; i++) {
        if (is_secret_key(ov_value_get_string(ov_value_array_get(path, i))))
            return true;
    }
    return false;
}

static void cleanse_value_secrets(ov_value *val, bool wipe_all) {

    if (!val) return;

    if (ov_value_is_string(val)) {
        if (wipe_all) {
            /* The const is cast away on purpose: each string node of
             * ov_value owns its buffer (inline or a heap copy of its own,
             * ov_value_copy copies it, nothing is interned or counted), and
             * the trees cleansed here are ours, freed right after. */
            const char *s = ov_value_get_string(val);
            if (s) ov_arch_explicit_bzero((void *)s, strlen(s));
        }
        return;
    }

    if (ov_value_is_array(val)) {
        const size_t n = ov_value_array_count(val);
        for (size_t i = 0; i < n; i++)
            cleanse_value_secrets(ov_value_array_get(val, i), wipe_all);
        return;
    }

    if (ov_value_is_object(val)) {
        bool wipe = wipe_all ||
                    change_path_is_secret(ov_value_object_get(val, "path"));
        ov_value_object_for_each(val, &wipe, cleanse_object_entry);
    }
}

static ov_value *cleanse_and_free(ov_value *val) {

    cleanse_value_secrets(val, false);
    return ov_value_free(val);
}

/* list was answered: the next ones are to be sent */
static void next_changes(ov_vocs *self) {

    cleanse_and_free(self->changes.list);
    self->changes.list = self->changes.next;
    self->changes.next = NULL;
    self->changes.uuid[0] = 0;
    self->changes.sent_usec = 0;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      START AND STOP
 *
 *      ------------------------------------------------------------------------
 */

/* @returns false if something is still in use */
static bool stop(ov_vocs *self) {

    // started completely, so the DB is the one which was loaded
    bool save = (NULL != self->api);

    // uses all of the others
    self->api = ov_vocs_api_free(self->api);
    if (self->api) return false;

    // told by a plugin at last: the DB is another one afterwards
    if (self->db && atomic_exchange(&self->changes.told, false)) {
        ov_value *now = eject(self);
        if (!now || !take_changes(self, now))
            ov_log_error("no memory for the last changes of the DB: they are "
                         "not sent to the control");
        cleanse_and_free(now);
    }

    self->io = ov_io_free(self->io);
    if (self->io) return false;

    // volumes and states are saved by snapshots only
    if (save && !ov_vocs_db_persistance_save(self->persistance))
        ov_log_error("failed to save the DB");

    if (self->db) ov_vocs_db_set_persistance(self->db, NULL);

    self->persistance = ov_vocs_db_persistance_free(self->persistance);
    if (self->persistance) return false;

    self->db = ov_vocs_db_free(self->db);
    if (self->db) return false;

    self->configuration = cleanse_and_free(self->configuration);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool start_db(ov_vocs *self, const ov_value *input) {

    ov_vocs_db_config db = ov_vocs_db_config_from_value(input);

    /* The hashes are the ones of the control: one replaced here at a login
     * was a change of the DB nobody told about, undone with the next DB of
     * the control. */
    db.password.no_upgrade = true;

    self->db = ov_vocs_db_create(db);
    if (!self->db) return false;

    ov_vocs_db_persistance_config config =
        ov_vocs_db_persistance_config_from_value(input);
    config.loop = self->config.loop;
    config.db = self->db;

    self->persistance = ov_vocs_db_persistance_create(config);
    if (!self->persistance) return false;

    /* Not with an empty DB instead of one which cannot be loaded: nobody
     * could log in. Nothing saved yet (the first start) is no error. */
    switch (ov_vocs_db_persistance_load(self->persistance)) {

        case OV_VOCS_DB_LOAD_FAILED:
            ov_log_error("failed to load the DB at %s", config.path);
            return false;

        case OV_VOCS_DB_LOAD_NO_STATE:

            /* Without it the volumes and settings of the users are missing,
             * but with MFA everybody could register a new authenticator */
            if (ov_value_is_true(ov_value_object_get(input, "mfa"))) {
                ov_log_error("failed to load the state of the users at %s",
                             config.path);
                return false;
            }

            ov_log_error("started without the state of the users (volumes and "
                         "settings), the one at %s is not usable: they are not "
                         "saved until it is removed or repaired", config.path);
            break;

        case OV_VOCS_DB_LOAD_EMPTY:
            ov_log_warning("no DB at %s: started without users", config.path);
            break;

        case OV_VOCS_DB_LOAD_OK:
            break;
    }

    return ov_vocs_db_set_persistance(self->db, self->persistance);
}

/*----------------------------------------------------------------------------*/

/* Users, roles and loops of the DB were changed from old to now */
static void use_changes(ov_vocs *self, const ov_value *old,
                        const ov_value *now) {

    ov_value *users = ov_vocs_db_changes_users(old, now);

    for (size_t i = 0; i < ov_value_array_count(users); i++)
        ov_vocs_api_drop_user(
            self->api, ov_value_get_string(ov_value_array_get(users, i)));

    ov_value_free(users);
    ov_vocs_api_update_rights(self->api);

    // created entities and layouts are not saved by the DB itself
    if (!ov_vocs_db_persistance_save_later(self->persistance))
        ov_log_error("failed to save users, roles and loops");
}

/*----------------------------------------------------------------------------*/

/* A plugin changed the DB. By any thread, see cb_check */
static void cb_db_changed(void *userdata) {

    ov_vocs *self = ov_vocs_cast(userdata);
    if (self) atomic_store(&self->changes.told, true);
}

/*----------------------------------------------------------------------------*/

/* The ones of the control
 * @param changes  with what was changed here
 * @param memory   set if there is no memory to copy them */
static ov_value *merge(const ov_vocs *self, bool changes, bool *memory) {

    ov_value *out = ov_value_clone(self->auth);

    if (!out) {
        *memory = true;
        return NULL;
    }

    const ov_value *lists[] = {self->changes.list, self->changes.next};

    for (size_t i = 0; changes && (i < 2); i++)
        if (lists[i] && !ov_vocs_db_changes_apply(out, lists[i]))
            return cleanse_and_free(out);

    return out;
}

/* Replace the ones of the DB by merge
 * @param old  within the DB
 * @param now  NULL, or within the DB instead of old. Set to a copy of what is
 *             within afterwards, if this is another one: made before, as there
 *             has to be one (see changes.base)
 * @returns false if they are not usable, nothing is changed then */
static bool replace(ov_vocs *self, bool changes, const ov_value *old,
                    ov_value **now, bool *memory) {

    ov_value *new = merge(self, changes, memory);
    if (!new) return false;

    if (ov_value_equals(*now ? *now : old, new)) {
        cleanse_and_free(new);
        return true;
    }

    ov_value *copy = ov_value_clone(new);
    if (!copy) *memory = true;

    if (!copy || !ov_vocs_db_inject(self->db, OV_VOCS_DB_TYPE_AUTH, new)) {
        cleanse_and_free(copy);
        cleanse_and_free(new);
        return false;
    }

    cleanse_and_free(*now);
    *now = copy;
    return true;
}

/*----------------------------------------------------------------------------*/

/* The ones of the control are not in use: with some next cb_check, later each
 * time. Whoever was removed there could log in here until its next change. */
static void try_again(ov_vocs *self) {

    if (0 == self->changes.tries)
        ov_log_error("users, roles and loops of the control cannot be used (no "
                     "memory?), the former ones are in use: trying again");

    if (RETRIES > self->changes.tries) self->changes.tries++;
    self->changes.waiting = true;
    self->changes.waiting_usec = ov_time_get_current_time_usecs();
}

/*----------------------------------------------------------------------------*/

/* Replace users, roles and loops of the DB with the ones of the control
 * @param now  false: wait for a while, if something else was changed which a
 *             plugin may be about to tell */
static void apply_auth(ov_vocs *self, bool now) {

    if (!self->changes.waiting)
        self->changes.waiting_usec = ov_time_get_current_time_usecs();

    self->changes.waiting = false;

    // see start
    if (!self->auth || !self->api) return;

    // nobody changes the DB between the copy and the new one
    if (!ov_vocs_db_lock(self->db)) {
        self->changes.waiting = true;
        return;
    }

    ov_value *old = eject(self);

    if (!old) {
        ov_vocs_db_unlock(self->db);
        try_again(self);
        return;
    }

    if (!atomic_load(&self->changes.told) &&
        !ov_value_equals(old, self->changes.base)) {

        if (!now) {
            ov_vocs_db_unlock(self->db);
            cleanse_and_free(old);
            self->changes.waiting = true;
            return;
        }

        ov_log_warning("users, roles or loops were changed here, but nobody "
                       "told so (db_changed): replaced by the control");
    }

    // (whoever changes the DB has to wait, so nothing told is missing in old)
    const bool told = atomic_exchange(&self->changes.told, false);

    if (told && !take_changes(self, old)) {
        // replaced now, they were lost
        atomic_store(&self->changes.told, true);
        ov_vocs_db_unlock(self->db);
        cleanse_and_free(old);
        try_again(self);
        return;
    }

    ov_value *new = NULL;
    bool memory = false;
    bool ok = replace(self, true, old, &new, &memory);

    if (!ok && self->changes.list &&
        replace(self, false, old, &new, &memory)) {

        /* Used without the changes: these do not fit, e.g. an id which was
         * created at the control as well, or there was no memory for a moment.
         * So once more with them, before they are dropped. */
        memory = false;
        ok = replace(self, true, old, &new, &memory);

        if (!ok && !memory) {
            ok = true;
            ov_log_error("changes of the DB do not fit to the ones of the "
                         "control, undone");
            next_changes(self);
            next_changes(self);
        }
    }

    // (as the DB has it, which may drop what refers to nothing)
    if (new) {
        ov_value *within = eject(self);
        if (within) {
            cleanse_and_free(new);
            new = within;
        }
    }

    ov_vocs_db_unlock(self->db);

    if (told) use_changes(self, self->changes.base, old);
    cleanse_and_free(self->changes.base);

    if (new) {
        use_changes(self, old, new);
        ov_log_info("users, roles and loops of the control in use");
        self->changes.base = new;
        cleanse_and_free(old);
    } else {
        self->changes.base = old;
    }

    if (ok) {
        self->changes.tries = 0;
    } else if (memory || (RETRIES > self->changes.tries)) {
        try_again(self);
    } else {
        ov_log_error("users, roles and loops of the control not usable, the "
                     "former ones are kept");
    }
}

/*----------------------------------------------------------------------------*/

static bool changes_fit(const ov_value *list) {

    char *json = ov_value_json_encode(list);
    bool ok = json && (strlen(json) < OV_CORE_CLIENT_CHANGES_MAX);

    // password hashes
    if (json) ov_arch_explicit_bzero(json, strlen(json));
    free(json);
    return ok;
}

static void undo_changes(ov_vocs *self) {

    next_changes(self);

    if (!self->auth)
        ov_log_error("no users of the control: changes of the DB are kept "
                     "until it sends them");

    apply_auth(self, true);
}

/*----------------------------------------------------------------------------*/

/* Send the changes until the control confirmed them */
static void send_changes(ov_vocs *self) {

    if (!self->changes.list) return;

    const uint64_t now = ov_time_get_current_time_usecs();

    // (the clock may be set back meanwhile)
    if ((0 != self->changes.sent_usec) && (now >= self->changes.sent_usec) &&
        (now - self->changes.sent_usec < ANSWER_USEC))
        return;

    if (0 == self->changes.uuid[0]) {

        if (!changes_fit(self->changes.list)) {
            ov_log_error("too many changes of the DB at once, undone");
            undo_changes(self);
            return;
        }

        if (!ov_id_fill_with_uuid(self->changes.uuid)) return;
    }

    if (ov_core_client_send_changes(self->control, self->changes.list,
                                       self->changes.uuid))
        self->changes.sent_usec = now;
}

/*----------------------------------------------------------------------------*/

/* The answer of the control */
static void cb_changes(void *userdata, const char *uuid, bool accepted) {

    ov_vocs *self = ov_vocs_cast(userdata);
    if (!self || !self->changes.list ||
        (0 != strcmp(uuid, self->changes.uuid)))
        return;

    if (!accepted) {
        ov_log_error("changes of the DB refused by the control, undone");
        undo_changes(self);
        return;
    }

    // until the control sends its DB, which follows
    if (self->auth &&
        !ov_vocs_db_changes_apply(self->auth, self->changes.list))
        ov_log_error("changes of the DB are not within the users, roles and "
                     "loops of the control until it sends them");

    next_changes(self);
    ov_log_info("changes of the DB accepted by the control");
}

/*----------------------------------------------------------------------------*/

static bool cb_check(uint32_t id, void *userdata) {

    UNUSED(id);

    ov_vocs *self = ov_vocs_cast(userdata);
    if (!self) return false;

    if (self->changes.waiting) {

        const uint64_t usec = ov_time_get_current_time_usecs();

        // (the clock may be set back meanwhile)
        const uint64_t waited = (usec < self->changes.waiting_usec)
                                    ? UINT64_MAX
                                    : usec - self->changes.waiting_usec;

        const unsigned tries = self->changes.tries;

        if ((0 == tries) || (waited >= (APPLY_USEC << (tries - 1))))
            apply_auth(self, waited >= TELL_USEC);
    }

    // (told first: a change while the copy is made is told once more)
    if (self->api && atomic_exchange(&self->changes.told, false)) {

        ov_value *now = eject(self);

        if (now && take_changes(self, now)) {

            use_changes(self, self->changes.base, now);
            cleanse_and_free(self->changes.base);
            self->changes.base = now;
            self->changes.failed = false;

        } else {

            // with the next cb_check
            cleanse_and_free(now);
            atomic_store(&self->changes.told, true);

            if (!self->changes.failed)
                ov_log_error("no memory for the changes of the DB: trying "
                             "again");
            self->changes.failed = true;
        }
    }

    send_changes(self);

    if (!ov_timer_keep_set(self->config.loop, CHECK_USEC, self, cb_check,
                           &self->timer))
        ov_log_error("changes of the DB are not sent any more");

    return true;
}

/*----------------------------------------------------------------------------*/

static bool start_api(ov_vocs *self, const ov_value *input) {

    ov_vocs_api_config config = ov_vocs_api_config_from_value(input);
    config.loop = self->config.loop;
    config.io = self->io;
    config.db = self->db;
    config.callback.userdata = self;
    config.callback.db_changed = cb_db_changed;
    memcpy(config.plugins.path, self->config.plugins.path,
           sizeof(config.plugins.path));

    if (ov_value_object_get(input, "license"))
        ov_log_error("vocs: the license configuration is ignored, it is up to "
                     "the config file of the service");

    config.license.config = self->config.license.config;
    config.license.configured = self->config.license.configured;

    self->api = ov_vocs_api_create(config);

    // the copy of the bind password is ours to wipe
    ov_arch_explicit_bzero(config.ldap.config.pass,
                           sizeof(config.ldap.config.pass));

    // optional: "webauthn" : { "rp_id", "allowed_origins" } of the vocs
    if (self->api &&
        !ov_vocs_api_set_webauthn_relying_party(self->api, input)) {
        ov_log_error("vocs: webauthn rp_id / allowed_origins invalid");
        self->api = ov_vocs_api_free(self->api);
    }

    return NULL != self->api;
}

/*----------------------------------------------------------------------------*/

/* Start with a configuration of the control. If this fails something may be
 * started, see stop. */
static bool start(ov_vocs *self, const ov_value *input) {

    const char *domain =
        ov_value_get_string(ov_value_object_get(input, OV_KEY_DOMAIN));

    // the DB first: the sockets of the others are open at once
    if (!start_db(self, input)) {
        ov_log_error("failed to start the DB");
        return false;
    }

    ov_io_config io_config = ov_io_config_from_value(input);
    io_config.loop = self->config.loop;

    self->io = ov_io_create(io_config);
    if (!self->io) {
        ov_log_error("failed to create the io with the domains at %s",
                     io_config.domain.path);
        return false;
    }

    // before the plugins, which may change it
    atomic_store(&self->changes.told, false);
    cleanse_and_free(self->changes.base);
    self->changes.base = eject(self);
    self->changes.tries = 0;

    if (!self->changes.base) {
        ov_log_error("no memory for users, roles and loops of the DB");
        return false;
    }

    if (!start_api(self, input)) {
        ov_log_error("failed to start the API");
        return false;
    }

    // before anybody is able to log in
    apply_auth(self, true);

    if (!ov_vocs_api_enable_websocket_events(self->api, domain, API_URI)) {
        ov_log_error("failed to enable the API at domain %s", domain);
        return false;
    }

    // last of all: a client which connects can use it
    ov_io_https_config https = ov_io_https_config_from_value(input);

    if (-1 == ov_io_open_https(self->io, https)) {
        ov_log_error("failed to start the web server at %s:%i",
                     https.socket.host, https.socket.port);
        return false;
    }

    ov_log_info("vocs started, web server at %s:%i", https.socket.host,
                https.socket.port);
    return true;
}

/*----------------------------------------------------------------------------*/

/* Whatever start cannot do without */
static bool is_complete(const ov_value *input) {

    const char *objects[] = {OV_KEY_IO,       "webserver",     OV_KEY_DB,
                             OV_KEY_FRONTEND, OV_KEY_BACKEND};

    for (size_t i = 0; i < sizeof(objects) / sizeof(objects[0]); i++) {

        if (ov_value_is_object(ov_value_object_get(input, objects[i])))
            continue;

        ov_log_error("configuration of the control without %s", objects[i]);
        return false;
    }

    if (ov_value_get_string(ov_value_object_get(input, OV_KEY_DOMAIN)))
        return true;

    ov_log_error("configuration of the control without domain");
    return false;
}

/*----------------------------------------------------------------------------*/

/* The configuration assigned by the control
 * @returns false if the vocs is not started */
static bool cb_configuration(void *userdata, const ov_value *input) {

    ov_vocs *self = ov_vocs_cast(userdata);
    if (!self) return false;

    if (0 == ov_value_object_count(input)) {
        ov_log_info("no configuration assigned by the control");
        return NULL != self->api;
    }

    if (!is_complete(input)) return NULL != self->api;

    // the same as before: the sessions are kept
    if (self->api && ov_value_equals(input, self->configuration)) return true;

    if (self->api)
        ov_log_warning("another configuration assigned: started again");

    // the sockets may be the ones used before
    if (!stop(self)) {
        ov_log_error("failed to stop the vocs");
        return false;
    }

    if (ov_value_copy((void **)&self->configuration, input) &&
        start(self, input))
        return true;

    ov_log_error("failed to start with the configuration of the control");

    // not saved: the DB may not be the one which was loaded
    self->api = ov_vocs_api_free(self->api);
    stop(self);
    return false;
}

/*----------------------------------------------------------------------------*/

/* Sent by the control after the register, and after each change */
static void cb_update(void *userdata, const ov_value *parameter) {

    ov_vocs *self = ov_vocs_cast(userdata);
    if (!self) return;

    const ov_value *auth = ov_value_object_get(parameter, "auth");

    // nobody could log in any more
    if (!ov_value_is_object(auth) || (0 == ov_value_object_count(auth))) {
        ov_log_error("update of the control without users ignored");
        return;
    }

    /* Taken, not copied: a copy fails without memory, and the update is sent
     * once only, so users who were removed could log in until the next one.
     * (parameter is a copy for this call, see ov_core_client.h) */
    ov_value *taken =
        ov_value_object_remove((ov_value *)(intptr_t)parameter, "auth");

    cleanse_and_free(self->auth);
    self->auth = taken;
    self->changes.tries = 0;

    apply_auth(self, false);
}

/*----------------------------------------------------------------------------*/

/* An event of the admins of the control (see ov_core_admin.h), by the
 * connection to the control only. Users, roles and loops are not touched:
 * the DB is the one of the control, as it was sent. */
static uint64_t cb_admin(void *userdata, const char *event,
                         const ov_value *parameter, ov_value **out) {

    ov_vocs *self = ov_vocs_cast(userdata);
    if (!self) return OV_ERROR_CODE_PROCESSING_ERROR;

    if (!self->api) {
        ov_log_warning("%s of the control: the vocs is not started", event);
        return OV_ERROR_CODE_NOT_ENABLED_ERROR;
    }

    return ov_vocs_api_control_admin(self->api, event, parameter, out);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_vocs *ov_vocs_create(ov_vocs_config config) {

    ov_vocs *self = calloc(1, sizeof(ov_vocs));
    if (!self) goto error;

    self->magic_bytes = OV_VOCS_MAGIC_BYTES;
    self->config = config;
    self->timer = OV_TIMER_INVALID;
    atomic_init(&self->changes.told, false);

    if (!config.loop) goto error;

    ov_core_client_config client = {
        .loop = config.loop,
        .io = config.io,
        .type = OV_VOCS_DAEMON_TYPE,
        .connection = config.connection,
        .plaintext = config.plaintext,
        .limits.retry_usec = config.limits.retry_usec,
        .limits.threads = config.limits.threads,
        .callback.userdata = self,
        .callback.configuration = cb_configuration,
        .callback.update = cb_update,
        .callback.changes = cb_changes,
        .callback.admin = cb_admin};

    memcpy(client.name, config.name, sizeof(client.name));
    memcpy(client.login.user, config.login.user, sizeof(client.login.user));
    memcpy(client.login.path, config.login.path, sizeof(client.login.path));

    self->control = ov_core_client_create(client);
    if (!self->control) goto error;

    self->timer =
        config.loop->timer.set(config.loop, CHECK_USEC, self, cb_check);
    if (OV_TIMER_INVALID == self->timer) goto error;

    return self;
error:
    ov_vocs_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_vocs *ov_vocs_free(ov_vocs *self) {

    if (!ov_vocs_cast(self)) return self;

    // calls back with self: kept as long as it is there
    self->control = ov_core_client_free(self->control);
    if (self->control) return self;

    ov_timer_keep_unset(self->config.loop, self->timer, self, cb_check);
    self->timer = OV_TIMER_INVALID;

    if (!stop(self)) return self;

    if (self->changes.list || atomic_load(&self->changes.told))
        ov_log_error("changes of the DB were not confirmed by the control: "
                     "they are lost with its next update");

    self->auth = cleanse_and_free(self->auth);
    self->changes.base = cleanse_and_free(self->changes.base);
    self->changes.list = cleanse_and_free(self->changes.list);
    self->changes.next = cleanse_and_free(self->changes.next);

    self->magic_bytes = 0;
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_vocs *ov_vocs_cast(const void *data) {

    if (!data || (OV_VOCS_MAGIC_BYTES != ov_magic_u16(data))) return NULL;

    return (ov_vocs *)data;
}

/*----------------------------------------------------------------------------*/

ov_vocs_config ov_vocs_config_from_value(const ov_value *input) {

    ov_vocs_config out = {0};

    const ov_value *config = ov_value_object_get(input, "control");
    if (!config) config = input;

    ov_core_client_config client =
        ov_core_client_config_from_value(config);

    memcpy(out.name, client.name, sizeof(out.name));
    out.connection = client.connection;
    // as for the other services of the host, they share this config
    out.plaintext = client.plaintext;
    out.limits.retry_usec = client.limits.retry_usec;
    out.limits.threads = client.limits.threads;

    // of the vocs only, the config is the one of the other services as well
    const ov_value *login = ov_value_object_get(config, "login_vocs");

    if (login) {

        ov_value *own = ov_value_object();
        ov_value *copy = ov_value_clone(login);
        if (!ov_value_object_set(own, "login", copy)) ov_value_free(copy);
        client = ov_core_client_config_from_value(own);
        ov_value_free(own);
    }

    memcpy(out.login.user, client.login.user, sizeof(out.login.user));
    memcpy(out.login.path, client.login.path, sizeof(out.login.path));

    ov_app_plugins_config plugins = ov_app_plugins_config_from_value(config);
    memcpy(out.plugins.path, plugins.path, sizeof(out.plugins.path));

    out.license.config = ov_license_store_config_from_value(
        config, &out.license.configured, NULL);

    return out;
}
