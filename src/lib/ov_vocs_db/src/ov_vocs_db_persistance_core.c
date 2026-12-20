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
        @file           ov_vocs_db_persistance_core.c
        @author         Markus

        @date           2022-07-26

        Lifecycle, configuration, snapshot timers and public load/save entry points.

        ------------------------------------------------------------------------
*/
#include "ov_vocs_db_persistance_internal.h"
#include <ov_base/ov_utils.h>


static pthread_mutex_t g_persistance_lifecycle_lock = PTHREAD_MUTEX_INITIALIZER;
static ov_vocs_db_persistance *g_live_persistance = NULL;

static bool persistance_is_live_locked(const void *ptr) {
    for (ov_vocs_db_persistance *cur = g_live_persistance; cur;
         cur = cur->lifecycle_next) {
        if (cur == ptr)
            return true;
    }
    return false;
}

static void persistance_register_live(ov_vocs_db_persistance *self) {
    if (!self)
        return;
    pthread_mutex_lock(&g_persistance_lifecycle_lock);
    if (!persistance_is_live_locked(self)) {
        self->lifecycle_next = g_live_persistance;
        g_live_persistance = self;
    }
    pthread_mutex_unlock(&g_persistance_lifecycle_lock);
}

static void persistance_unregister_live(ov_vocs_db_persistance *self) {
    if (!self)
        return;
    pthread_mutex_lock(&g_persistance_lifecycle_lock);
    ov_vocs_db_persistance **pp = &g_live_persistance;
    while (*pp) {
        if (*pp == self) {
            *pp = self->lifecycle_next;
            self->lifecycle_next = NULL;
            break;
        }
        pp = &(*pp)->lifecycle_next;
    }
    pthread_mutex_unlock(&g_persistance_lifecycle_lock);
}

static bool persistance_timer_enter(void *data, uint32_t id, bool is_auth,
                                    ov_vocs_db_persistance **out_self) {
    pthread_mutex_lock(&g_persistance_lifecycle_lock);
    if (!persistance_is_live_locked(data)) {
        pthread_mutex_unlock(&g_persistance_lifecycle_lock);
        return false;
    }
    ov_vocs_db_persistance *self = (ov_vocs_db_persistance *)data;
    if (!self->ref_lock_init) {
        pthread_mutex_unlock(&g_persistance_lifecycle_lock);
        return false;
    }
    pthread_mutex_lock(&self->ref_lock);
    if (self->freeing) {
        pthread_mutex_unlock(&self->ref_lock);
        pthread_mutex_unlock(&g_persistance_lifecycle_lock);
        return false;
    }
    if (is_auth) {
        if (id == self->timer.auth_snapshot)
            self->timer.auth_snapshot = OV_TIMER_INVALID;
    } else {
        if (id == self->timer.state_snapshot)
            self->timer.state_snapshot = OV_TIMER_INVALID;
    }
    self->active_ops++;
    pthread_mutex_unlock(&self->ref_lock);
    pthread_mutex_unlock(&g_persistance_lifecycle_lock);
    *out_self = self;
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      SAVER - saves nobody waits for, see saver
 *
 *      ------------------------------------------------------------------------
 */

static bool auth_is_dirty(ov_vocs_db_persistance *self) {

    if (!self || !self->ref_lock_init)
        return false;

    pthread_mutex_lock(&self->ref_lock);
    bool dirty = self->auth_dirty;
    pthread_mutex_unlock(&self->ref_lock);
    return dirty;
}

/*----------------------------------------------------------------------------*/

/* A change of auth which was not saved when it was made, and no snapshots
 * of auth to save it later */
static bool auth_left_to_state_snapshot(ov_vocs_db_persistance *self) {

    if (!auth_is_dirty(self))
        return false;

    pthread_mutex_lock(&self->ref_lock);
    bool left = (0 == self->config.timeout.auth_snapshot_seconds);
    pthread_mutex_unlock(&self->ref_lock);
    return left;
}

/*----------------------------------------------------------------------------*/

static void save_requested(ov_vocs_db_persistance *self, bool auth, bool state,
                           bool all) {

    if (!ov_thread_lock_lock(&self->lock)) {
        ov_log_error("DB not saved: busy, tried again with the next snapshot");
        if (all) ov_vocs_db_persistance_i_set_auth_dirty(self, true);
        return;
    }

    /* (written only if changed since the last write) */
    if (all || auth || (state && auth_left_to_state_snapshot(self))) {

        if (!ov_vocs_db_persistance_i_snapshot_auth(self)) {
            ov_log_error("DB failed to save auth");
            if (all) ov_vocs_db_persistance_i_set_auth_dirty(self, true);
        }
    }

    if ((all || state) && !ov_vocs_db_persistance_i_snapshot_state(self))
        ov_log_error("DB failed to save the state");

    if (!ov_thread_lock_unlock(&self->lock))
        ov_log_error("DB persistance failed to unlock after a save");
}

/*----------------------------------------------------------------------------*/

static void *run_saver(void *data) {

    ov_vocs_db_persistance *self = data;

    pthread_mutex_lock(&self->ref_lock);

    while (true) {

        bool auth = self->saver.snapshot_auth;
        bool state = self->saver.snapshot_state;
        bool all = self->saver.all;

        if (!auth && !state && !all) {

            // what was requested before is saved
            if (self->saver.stop) break;

            pthread_cond_wait(&self->ref_cond, &self->ref_lock);
            continue;
        }

        self->saver.snapshot_auth = false;
        self->saver.snapshot_state = false;
        self->saver.all = false;
        self->saver.busy = true;
        pthread_mutex_unlock(&self->ref_lock);

        save_requested(self, auth, state, all);

        pthread_mutex_lock(&self->ref_lock);
        self->saver.busy = false;
        pthread_cond_broadcast(&self->ref_cond);
    }

    pthread_mutex_unlock(&self->ref_lock);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* @param what  flag of saver */
static bool request_save(ov_vocs_db_persistance *self, bool *what) {

    bool ok = false;

    pthread_mutex_lock(&self->ref_lock);

    if (self->saver.stop) goto done;

    if (!self->saver.started) {

        // signals are for the threads which are there already
        sigset_t all, old;
        sigfillset(&all);
        pthread_sigmask(SIG_SETMASK, &all, &old);
        int error =
            pthread_create(&self->saver.thread, NULL, run_saver, self);
        pthread_sigmask(SIG_SETMASK, &old, NULL);

        if (0 != error) {
            ov_log_error("DB failed to start the thread which saves");
            goto done;
        }

        self->saver.started = true;
    }

    *what = true;
    pthread_cond_broadcast(&self->ref_cond);
    ok = true;

done:
    pthread_mutex_unlock(&self->ref_lock);
    return ok;
}

/*----------------------------------------------------------------------------*/

static void stop_saver(ov_vocs_db_persistance *self) {

    if (!self->ref_lock_init) return;

    pthread_mutex_lock(&self->ref_lock);
    bool started = self->saver.started;
    self->saver.stop = true;
    self->saver.started = false;
    pthread_cond_broadcast(&self->ref_cond);
    pthread_mutex_unlock(&self->ref_lock);

    if (started) pthread_join(self->saver.thread, NULL);
}

/*----------------------------------------------------------------------------*/

static bool timer_auth_snapshot(uint32_t id, void *data) {

    ov_vocs_db_persistance *self = NULL;
    if (!persistance_timer_enter(data, id, true, &self))
        return false;

    request_save(self, &self->saver.snapshot_auth);

    pthread_mutex_lock(&self->ref_lock);
    bool freeing = self->freeing;
    ov_event_loop *loop = self->config.loop;
    uint64_t interval_usec =
        self->config.timeout.auth_snapshot_seconds * 1000ULL * 1000ULL;
    pthread_mutex_unlock(&self->ref_lock);

    if (freeing) {
        ov_vocs_db_persistance_i_leave(self);
        return false;
    }

    uint32_t new_id =
        ov_event_loop_timer_set(loop, interval_usec, self, timer_auth_snapshot);

    if (OV_TIMER_INVALID == new_id) {
        ov_log_error("DB failed to re-arm auth snapshot timer");
    } else {
        pthread_mutex_lock(&self->ref_lock);
        if (self->freeing) {
            pthread_mutex_unlock(&self->ref_lock);
            ov_event_loop_timer_unset(loop, new_id, NULL);
            ov_vocs_db_persistance_i_leave(self);
            return false;
        }
        self->timer.auth_snapshot = new_id;
        pthread_mutex_unlock(&self->ref_lock);
    }

    ov_vocs_db_persistance_i_leave(self);
    return true;
}

void ov_vocs_db_persistance_i_set_auth_dirty(ov_vocs_db_persistance *self,
                                             bool dirty) {

    if (!self || !self->ref_lock_init)
        return;

    pthread_mutex_lock(&self->ref_lock);
    self->auth_dirty = dirty;
    pthread_mutex_unlock(&self->ref_lock);
}

/*----------------------------------------------------------------------------*/

static bool timer_state_snapshot(uint32_t id, void *data) {

    ov_vocs_db_persistance *self = NULL;
    if (!persistance_timer_enter(data, id, false, &self))
        return false;

    request_save(self, &self->saver.snapshot_state);

    pthread_mutex_lock(&self->ref_lock);
    bool freeing = self->freeing;
    ov_event_loop *loop = self->config.loop;
    uint64_t interval_usec =
        self->config.timeout.state_snapshot_seconds * 1000ULL * 1000ULL;
    pthread_mutex_unlock(&self->ref_lock);

    if (freeing) {
        ov_vocs_db_persistance_i_leave(self);
        return false;
    }

    uint32_t new_id = ov_event_loop_timer_set(loop, interval_usec, self,
                                              timer_state_snapshot);

    if (OV_TIMER_INVALID == new_id) {
        ov_log_error("DB failed to re-arm state snapshot timer");
    } else {
        pthread_mutex_lock(&self->ref_lock);
        if (self->freeing) {
            pthread_mutex_unlock(&self->ref_lock);
            ov_event_loop_timer_unset(loop, new_id, NULL);
            ov_vocs_db_persistance_i_leave(self);
            return false;
        }
        self->timer.state_snapshot = new_id;
        pthread_mutex_unlock(&self->ref_lock);
    }

    ov_vocs_db_persistance_i_leave(self);
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */


ov_vocs_db_persistance *
ov_vocs_db_persistance_create(ov_vocs_db_persistance_config config) {

    ov_vocs_db_persistance *self = NULL;

    if (!config.loop || !config.db)
        goto error;

    /* config_from_value returns an unterminated path if the configured one
     * does not fit */
    if (!memchr(config.path, 0, PATH_MAX)) {
        ov_log_error("DB persistance path too long");
        goto error;
    }

    if ((config.timeout.thread_lock_usec > IMPL_MAX_TIMEOUT_USEC) ||
        (config.timeout.ldap_request_usec > IMPL_MAX_TIMEOUT_USEC) ||
        (config.timeout.state_snapshot_seconds > IMPL_MAX_SNAPSHOT_SECONDS) ||
        (config.timeout.auth_snapshot_seconds > IMPL_MAX_SNAPSHOT_SECONDS)) {
        ov_log_error("DB persistance timeout out of range");
        goto error;
    }

    if (0 == config.timeout.thread_lock_usec)
        config.timeout.thread_lock_usec = IMPL_DEFAULT_LOCK_USEC;

    if (0 == config.timeout.ldap_request_usec)
        config.timeout.ldap_request_usec = IMPL_DEFAULT_LDAP_TIMEOUT_USEC;

    if (0 == config.path[0])
        strncpy(config.path, IMPL_DEFAULT_PATH, PATH_MAX - 1);

    self = calloc(1, sizeof(ov_vocs_db_persistance));
    if (!self)
        goto error;

    self->magic_byte = OV_VOCS_DB_PERSISTANCE_MAGIC_BYTE;
    self->config = config;
    self->lock_fd = -1;
    self->timer.auth_snapshot = OV_TIMER_INVALID;
    self->timer.state_snapshot = OV_TIMER_INVALID;
    self->fetch.users = ov_vocs_db_persistance_i_ldap_fetch_users;
    self->fetch.roles = ov_vocs_db_persistance_i_ldap_fetch_roles;
    self->fetch.callback_slack_usec = IMPL_LDAP_CALLBACK_SLACK_USEC;

    if (0 != pthread_mutex_init(&self->ref_lock, NULL))
        goto error;
    if (0 != pthread_cond_init(&self->ref_cond, NULL)) {
        pthread_mutex_destroy(&self->ref_lock);
        goto error;
    }
    self->ref_lock_init = true;
    persistance_register_live(self);

    if (!ov_thread_lock_init(&self->lock, config.timeout.thread_lock_usec))
        goto error;
    self->lock_init = true;

    self->callbacks = ov_callback_registry_create(
        (ov_callback_registry_config){.loop = config.loop});

    if (!self->callbacks)
        goto error;

    if (!ov_callback_registry_set_timeout_callback(
            self->callbacks, self, ov_vocs_db_persistance_i_ldap_timeout))
        goto error;

    if (0 != config.timeout.state_snapshot_seconds) {

        self->timer.state_snapshot = config.loop->timer.set(
            config.loop, config.timeout.state_snapshot_seconds * 1000 * 1000,
            self, timer_state_snapshot);

        if (OV_TIMER_INVALID == self->timer.state_snapshot)
            goto error;
    }

    if (0 != config.timeout.auth_snapshot_seconds) {

        self->timer.auth_snapshot = config.loop->timer.set(
            config.loop, config.timeout.auth_snapshot_seconds * 1000 * 1000,
            self, timer_auth_snapshot);

        if (OV_TIMER_INVALID == self->timer.auth_snapshot)
            goto error;
    }

    self->thread_loop = ov_thread_loop_create(
        config.loop,
        (ov_thread_loop_callbacks){.handle_message_in_thread = ov_vocs_db_persistance_i_handle_in_thread,
                                   .handle_message_in_loop = ov_vocs_db_persistance_i_handle_in_loop},
        self);

    if (!self->thread_loop)
        goto error;

    if (!ov_thread_loop_reconfigure(
            self->thread_loop,
            (ov_thread_loop_config){.message_queue_capacity = 100,
                                    .lock_timeout_usecs =
                                        config.timeout.thread_lock_usec,
                                    .num_threads = 2}))
        goto error;

    if (!ov_thread_loop_start_threads(self->thread_loop))
        goto error;

    return self;
error:
    ov_vocs_db_persistance_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_persistance_i_enter(ov_vocs_db_persistance *self) {

    if (!ov_vocs_db_persistance_cast(self) || !self->ref_lock_init)
        return false;

    pthread_mutex_lock(&self->ref_lock);
    if (self->freeing) {
        pthread_mutex_unlock(&self->ref_lock);
        return false;
    }
    self->active_ops++;
    pthread_mutex_unlock(&self->ref_lock);
    return true;
}

/*----------------------------------------------------------------------------*/

void ov_vocs_db_persistance_i_leave(ov_vocs_db_persistance *self) {

    if (!self || !self->ref_lock_init)
        return;

    pthread_mutex_lock(&self->ref_lock);
    if (self->active_ops > 0)
        self->active_ops--;
    if (self->freeing && (0 == self->active_ops))
        pthread_cond_broadcast(&self->ref_cond);
    pthread_mutex_unlock(&self->ref_lock);
}

/*----------------------------------------------------------------------------*/

void ov_vocs_db_persistance_i_detach_db(ov_vocs_db_persistance *self) {

    if (!ov_vocs_db_persistance_cast(self))
        return;

    if (self->ref_lock_init) {
        pthread_mutex_lock(&self->ref_lock);
        self->config.db = NULL;
        while (self->active_db_ops > 0)
            pthread_cond_wait(&self->ref_cond, &self->ref_lock);
        pthread_mutex_unlock(&self->ref_lock);
    } else {
        self->config.db = NULL;
    }
}

/*----------------------------------------------------------------------------*/

ov_vocs_db_persistance *
ov_vocs_db_persistance_free(ov_vocs_db_persistance *self) {

    if (!self || !ov_vocs_db_persistance_cast(self))
        return self;

    persistance_unregister_live(self);

    // needs the DB still, e.g. an import the thread did not save yet
    if (auth_is_dirty(self)) request_save(self, &self->saver.all);
    stop_saver(self);

    ov_vocs_db *db_to_detach = NULL;
    uint32_t state_timer = OV_TIMER_INVALID;
    uint32_t auth_timer = OV_TIMER_INVALID;
    ov_event_loop *loop = self->config.loop;

    if (self->ref_lock_init) {
        pthread_mutex_lock(&self->ref_lock);
        self->freeing = true;
        db_to_detach = self->config.db;
        state_timer = self->timer.state_snapshot;
        auth_timer = self->timer.auth_snapshot;
        self->timer.state_snapshot = OV_TIMER_INVALID;
        self->timer.auth_snapshot = OV_TIMER_INVALID;
        pthread_mutex_unlock(&self->ref_lock);
    } else {
        db_to_detach = self->config.db;
        state_timer = self->timer.state_snapshot;
        auth_timer = self->timer.auth_snapshot;
        self->timer.state_snapshot = OV_TIMER_INVALID;
        self->timer.auth_snapshot = OV_TIMER_INVALID;
    }

    /* Cancel snapshot timers before waiting for active_ops so no new timer
     * callback can fire during teardown. */
    if (loop && OV_TIMER_INVALID != state_timer) {
        loop->timer.unset(loop, state_timer, NULL);
    }
    if (loop && OV_TIMER_INVALID != auth_timer) {
        loop->timer.unset(loop, auth_timer, NULL);
    }

    /* Detach from the DB before taking self->lock so lock ordering matches
     * db->lock -> persistance->lock and no dangling pointer remains in db. */
    if (db_to_detach) {
        ov_vocs_db_i_detach_persistance(db_to_detach, self);
    }

    /* Wait for any in-flight DB->persistance save calls to finish before
     * tearing down locks and worker threads. */
    if (self->ref_lock_init) {
        pthread_mutex_lock(&self->ref_lock);
        while (self->active_ops > 0)
            pthread_cond_wait(&self->ref_cond, &self->ref_lock);
        pthread_mutex_unlock(&self->ref_lock);
    }

    /* The threads are stopped first: the callbacks were freed while threads were
     * still working on requests. Messages on their way to the loop are freed with
     * the thread loop, ov_vocs_db_persistance_i_handle_in_loop is not called any
     * more.
     *
     * Not with self->lock held: a thread which saves an import waits for it. */

    if (self->thread_loop)
        ov_thread_loop_stop_threads(self->thread_loop);

    self->thread_loop = ov_thread_loop_free(self->thread_loop);

    /* A thread loop which could not be stopped is not freed, the
     * threads of it still run: everything they use is kept (leaked) */
    if (self->thread_loop) {
        ov_log_error("persistance threads still run - not freed");
        return self;
    }

    if (self->lock_init) {

        bool locked = false;
        for (size_t attempt = 0; attempt < 50; attempt++) {
            if (ov_thread_lock_lock(&self->lock)) {
                locked = true;
                break;
            }
        }
        if (!locked) {
            ov_log_error("DB persistance failed to acquire lock for free");
            return self;
        }
    }

    if (loop && OV_TIMER_INVALID != self->timer.state_snapshot) {

        loop->timer.unset(loop, self->timer.state_snapshot, NULL);
        self->timer.state_snapshot = OV_TIMER_INVALID;
    }

    if (loop && OV_TIMER_INVALID != self->timer.auth_snapshot) {

        loop->timer.unset(loop, self->timer.auth_snapshot, NULL);
        self->timer.auth_snapshot = OV_TIMER_INVALID;
    }

    self->callbacks = ov_callback_registry_free(self->callbacks);
    self->saved_auth_set = false;
    memset(self->saved_auth_digest, 0, sizeof(self->saved_auth_digest));
    memset(self->saved_state_digest, 0, sizeof(self->saved_state_digest));

    // (closing it releases the flock)
    if (-1 < self->lock_fd) {
        close(self->lock_fd);
        self->lock_fd = -1;
    }

    if (self->lock_init) {
        /* unlock */
        if (!ov_thread_lock_unlock(&self->lock)) {
            ov_log_error("DB persistance failed to unlock during free");
            return self;
        }

        /* clear lock */
        if (!ov_thread_lock_clear(&self->lock)) {
            ov_log_error("DB persistance failed to clear lock during free");
            return self;
        }
    }

    if (self->ref_lock_init) {
        pthread_cond_destroy(&self->ref_cond);
        pthread_mutex_destroy(&self->ref_lock);
        self->ref_lock_init = false;
    }

    self->magic_byte = 0;
    self = ov_data_pointer_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_vocs_db_persistance *ov_vocs_db_persistance_cast(const void *self) {

    if (!self)
        goto error;

    if (ov_magic_u16(self) == OV_VOCS_DB_PERSISTANCE_MAGIC_BYTE)
        return (ov_vocs_db_persistance *)self;
error:
    return NULL;
}



ov_vocs_db_load_result
ov_vocs_db_persistance_load(ov_vocs_db_persistance *self) {

    ov_vocs_db_load_result result = OV_VOCS_DB_LOAD_FAILED;

    if (!ov_vocs_db_persistance_cast(self))
        return OV_VOCS_DB_LOAD_FAILED;

    if (!ov_thread_lock_lock(&self->lock))
        return OV_VOCS_DB_LOAD_FAILED;

    // one process per DB, see lock_fd
    if (ov_vocs_db_persistance_i_lock_root(self, false)) {
        result = ov_vocs_db_persistance_i_load_unlocked(self);
    } else {
        self->save_blocked = true;
        self->state_save_blocked = true;
    }

    if (!ov_thread_lock_unlock(&self->lock)) {
        ov_log_error("DB persistance failed to unlock after load");
        return OV_VOCS_DB_LOAD_FAILED;
    }

    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_persistance_save(ov_vocs_db_persistance *self) {

    bool result = false;

    if (!ov_vocs_db_persistance_cast(self))
        goto error;

    if (!ov_thread_lock_lock(&self->lock))
        goto error;

    result = ov_vocs_db_persistance_i_persist_auth(self) && ov_vocs_db_persistance_i_persist_state(self);

    if (!ov_thread_lock_unlock(&self->lock)) {
        ov_log_error("DB persistance failed to unlock after save");
        goto error;
    }

    return result;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_persistance_save_later(ov_vocs_db_persistance *self) {

    if (!ov_vocs_db_persistance_cast(self) || !self->ref_lock_init)
        return false;

    return request_save(self, &self->saver.all);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_persistance_i_save_auth(ov_vocs_db_persistance *self) {

    if (!ov_vocs_db_persistance_cast(self))
        return false;

    /* Not saved: marked, the next snapshot which can saves it (the one of
     * auth does anyway, the one of the state if there is none of auth).
     * Unmarked, it was never saved without snapshots of auth. */
    if (!ov_thread_lock_lock(&self->lock)) {
        ov_vocs_db_persistance_i_set_auth_dirty(self, true);
        return false;
    }

    bool result = ov_vocs_db_persistance_i_persist_auth(self);

    if (!result)
        ov_vocs_db_persistance_i_set_auth_dirty(self, true);

    if (!ov_thread_lock_unlock(&self->lock)) {
        ov_log_error("DB persistance failed to unlock after save of auth");
        return false;
    }

    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_persistance_save_state(ov_vocs_db_persistance *self) {

    if (!ov_vocs_db_persistance_cast(self))
        return false;

    if (!ov_thread_lock_lock(&self->lock))
        return false;

    bool result = ov_vocs_db_persistance_i_persist_state(self);

    if (!ov_thread_lock_unlock(&self->lock)) {
        ov_log_error("DB persistance failed to unlock after save_state");
        return false;
    }

    return result;
}

/*----------------------------------------------------------------------------*/

/**
    A timeout of the config. Negative, fractional beyond range, NaN or
    too large values were converted to uint64_t as they were (undefined
    for negative values), they are 0 (the default) now.
*/
static uint64_t timeout_from_value(const ov_value *conf, const char *ptr,
                                  uint64_t max) {

    const ov_value *val = ov_value_pointer_get(conf, ptr);
    if (!val)
        return 0;

    double number = ov_value_get_number(val);

    if (!ov_value_is_number(val) || !isfinite(number) || (number < 0) ||
        (number > (double)max)) {

        ov_log_error("DB persistance config %s out of range - ignored", ptr);
        return 0;
    }

    return (uint64_t)number;
}

/*----------------------------------------------------------------------------*/

ov_vocs_db_persistance_config
ov_vocs_db_persistance_config_from_value(const ov_value *value) {

    ov_vocs_db_persistance_config config = {0};

    const ov_value *conf = ov_value_object_get(value, OV_KEY_DB);
    if (!conf)
        conf = value;

    config.timeout.thread_lock_usec = timeout_from_value(
        conf, "/" OV_KEY_TIMEOUT "/" OV_KEY_THREAD_LOCK_TIMEOUT,
        IMPL_MAX_TIMEOUT_USEC);

    /* ldap_request_usec is the key of ov_vocs_db and of the examples,
     * ldap the old key of the persistence, still accepted */
    const char *ldap_ptr = "/" OV_KEY_TIMEOUT "/ldap_request_usec";

    if (!ov_value_pointer_get(conf, ldap_ptr))
        ldap_ptr = "/" OV_KEY_TIMEOUT "/" OV_KEY_LDAP;

    config.timeout.ldap_request_usec =
        timeout_from_value(conf, ldap_ptr, IMPL_MAX_TIMEOUT_USEC);

    config.timeout.state_snapshot_seconds = timeout_from_value(
        conf, "/" OV_KEY_TIMEOUT "/" OV_KEY_STATE_SNAPSHOT_TIMEOUT,
        IMPL_MAX_SNAPSHOT_SECONDS);

    config.timeout.auth_snapshot_seconds = timeout_from_value(
        conf, "/" OV_KEY_TIMEOUT "/" OV_KEY_AUTH_SNAPSHOT_TIMEOUT,
        IMPL_MAX_SNAPSHOT_SECONDS);

    const char *path = ov_value_get_string(ov_value_pointer_get(conf, "/" OV_KEY_PATH));

    if (path) {

        size_t len = strnlen(path, PATH_MAX);

        if (len >= PATH_MAX) {

            /* strncpy left the path without terminating zero. A path
             * which does not fit is returned without one on purpose:
             * ov_vocs_db_persistance_create refuses it (an empty path
             * would silently be the default path). */

            ov_log_error("DB persistance path too long");
            memset(config.path, '/', PATH_MAX);

        } else {

            memcpy(config.path, path, len);
        }
    }

    return config;
}

