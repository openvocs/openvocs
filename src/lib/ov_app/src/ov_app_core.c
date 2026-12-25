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
        @file           ov_app_core.c
        @author         Markus Töpfer

        @date           2026-11-06

        Core lifecycle, configuration, async store, socket data, interests and broadcast.

        ------------------------------------------------------------------------
*/
#include "ov_app_internal.h"
#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_utils.h>

_Thread_local Context ov_app_i_context = {0};

/*
 *      ------------------------------------------------------------------------
 *
 *      SOCKET VALUE STORE & ASYNC STORE HELPERS
 *
 *      ------------------------------------------------------------------------
 */

ov_dict *ov_app_i_create_value_socket_dict(void) {

    ov_dict_config cfg = ov_dict_intptr_key_config(255);
    cfg.value.data_function = ov_value_data_functions();
    return ov_dict_create(cfg);
}

/*----------------------------------------------------------------------------*/

void ov_app_i_async_data_clear(AppAsyncData *data) {

    if (!data) return;
    data->value = ov_value_free(data->value);
    memset(data, 0, sizeof(*data));
}

/*----------------------------------------------------------------------------*/

static void *app_async_entry_free(void *ptr) {

    AppAsyncEntry *entry = ptr;
    if (!entry) return NULL;
    ov_app_i_async_data_clear(&entry->data);
    return ov_data_pointer_free(entry);
}

/*----------------------------------------------------------------------------*/

struct async_sweep_ctx {
    ov_list *keys;
    uint64_t now;
};

static bool async_collect_expired(const void *key, void *val, void *userdata) {

    if (!key) return true;

    struct async_sweep_ctx *ctx = userdata;
    AppAsyncEntry *entry = val;
    if (!ctx || !entry) return false;

    if ((ctx->now >= entry->created_usec) &&
        ((ctx->now - entry->created_usec) > entry->max_lifetime_usec)) {
        ov_list_push(ctx->keys, (void *)key);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

struct async_remove_ctx {
    ov_dict *dict;
    AppAsyncEntry *expired; // linked by themselves: no memory is needed
    AppAsyncEntry **last;
};

static bool async_remove_expired(void *item, void *userdata) {

    struct async_remove_ctx *rc = userdata;
    if (!item || !rc) return false;

    AppAsyncEntry *entry = ov_dict_remove(rc->dict, item);
    if (entry) {
        entry->next = NULL;
        *rc->last = entry;
        rc->last = &entry->next;
    }
    return true;
}

/*----------------------------------------------------------------------------*/

static void async_notify_expired(AppAsyncEntry *entry) {

    if (entry->data.timedout.callback) {
        AppAsyncData data = entry->data;
        entry->data.value = NULL;
        data.timedout.callback(data.timedout.userdata, data);
    }

    app_async_entry_free(entry);
}

/*----------------------------------------------------------------------------*/

static bool app_async_invalidate_run(uint32_t id, void *userdata) {

    AppAsyncStore *store = userdata;

    // (one which was set late has an id only the loop knows, see ov_timer_keep.h)
    if (!store || ((OV_TIMER_INVALID != store->invalidate_timer) &&
                   (id != store->invalidate_timer)))
        return false;

    store->invalidate_timer = OV_TIMER_INVALID;

    if (!ov_thread_lock_try_lock(&store->lock)) goto rearm;

    struct async_sweep_ctx sctx = {
        .keys = ov_linked_list_create((ov_list_config){0}),
        .now = ov_time_get_current_time_usecs()
    };
    struct async_remove_ctx rctx = {.dict = store->dict};
    rctx.last = &rctx.expired;

    // (without memory for the keys: with the next sweep)
    if (sctx.keys) {
        ov_dict_for_each(store->dict, &sctx, async_collect_expired);
        ov_list_for_each(sctx.keys, &rctx, async_remove_expired);
    }

    sctx.keys = ov_list_free(sctx.keys);
    ov_thread_lock_unlock(&store->lock);

    while (rctx.expired) {
        AppAsyncEntry *entry = rctx.expired;
        rctx.expired = entry->next;
        async_notify_expired(entry);
    }

rearm:
    if (store->swept) store->swept(store->userdata);

    return ov_timer_keep_set(store->loop, APP_ASYNC_SWEEP_INTERVAL_USEC, store,
                             app_async_invalidate_run,
                             &store->invalidate_timer);
}

/*----------------------------------------------------------------------------*/

AppAsyncStore *ov_app_i_async_store_free(AppAsyncStore *store) {

    if (!store) return NULL;

    ov_timer_keep_unset(store->loop, store->invalidate_timer, store,
                        app_async_invalidate_run);
    store->invalidate_timer = OV_TIMER_INVALID;

    store->dict = ov_dict_free(store->dict);
    if (store->lock_init) {
        ov_thread_lock_clear(&store->lock);
        store->lock_init = false;
    }

    return ov_data_pointer_free(store);
}

/*----------------------------------------------------------------------------*/

AppAsyncStore *ov_app_i_async_store_create(ov_event_loop *loop,
                                             uint64_t lock_timeout_usec) {

    if (!loop) return NULL;

    AppAsyncStore *store = calloc(1, sizeof(AppAsyncStore));
    if (!store) return NULL;

    store->loop = loop;
    store->invalidate_timer = OV_TIMER_INVALID;

    if (0 == lock_timeout_usec) lock_timeout_usec = 100 * 1000;
    if (!ov_thread_lock_init(&store->lock, lock_timeout_usec))
        return ov_app_i_async_store_free(store);
    store->lock_init = true;

    ov_dict_config dcfg = ov_dict_string_key_config(255);
    dcfg.value.data_function.free = app_async_entry_free;
    store->dict = ov_dict_create(dcfg);
    if (!store->dict) return ov_app_i_async_store_free(store);

    store->invalidate_timer = loop->timer.set(
        loop, APP_ASYNC_SWEEP_INTERVAL_USEC, store, app_async_invalidate_run);
    if (OV_TIMER_INVALID == store->invalidate_timer)
        return ov_app_i_async_store_free(store);

    return store;
}

/*----------------------------------------------------------------------------*/

bool ov_app_i_async_set(AppAsyncStore *store, const char *id,
                          AppAsyncData data, uint64_t max_lifetime_usec) {

    if (!store || !id || !data.value) return false;

    AppAsyncEntry *entry = calloc(1, sizeof(AppAsyncEntry));
    char *key = ov_string_dup(id);
    if (!entry || !key) {
        free(entry);
        free(key);
        return false;
    }

    entry->created_usec = ov_time_get_current_time_usecs();
    entry->max_lifetime_usec = max_lifetime_usec;
    entry->data = data;

    if (!lock(&store->lock)) {
        free(entry);
        free(key);
        return false;
    }

    bool ok = false;
    if (!ov_dict_is_set(store->dict, id)) {
        ok = ov_dict_set(store->dict, key, entry, NULL);
    }

    unlock(&store->lock);

    if (!ok) {
        /* Caller retains ownership of data.value on failure */
        free(entry);
        free(key);
    }

    return ok;
}

/*----------------------------------------------------------------------------*/

AppAsyncData ov_app_i_async_unset(AppAsyncStore *store, const char *id) {

    AppAsyncData out = {0};
    if (!store || !id) return out;

    if (!lock(&store->lock)) return out;
    AppAsyncEntry *entry = ov_dict_remove(store->dict, id);
    unlock(&store->lock);

    if (entry) {
        out = entry->data;
        entry->data.value = NULL;
        app_async_entry_free(entry);
    }

    return out;
}



ov_thread_message *ov_app_i_message_free(ov_thread_message *msg) {

    if (!msg) return NULL;

    AppMessage *self = (AppMessage *)msg;

    self->value = ov_value_free(self->value);
    self->id = ov_data_pointer_free(self->id);
    self->user = ov_data_pointer_free(self->user);
    self->password = wipe_string_free(self->password);
    self->text = ov_data_pointer_free(self->text);
    self->receivers = ov_data_pointer_free(self->receivers);
    self = ov_data_pointer_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

AppMessage *ov_app_i_message_create(int type, int socket,
                                      uint64_t connection) {

    AppMessage *self = calloc(1, sizeof(AppMessage));
    if (!self) return NULL;

    self->public.magic_bytes = OV_THREAD_MESSAGE_MAGIC_BYTES;
    self->public.type = type;
    self->public.socket = socket;
    self->public.free = ov_app_i_message_free;
    self->connection = connection;
    return self;
}

/*----------------------------------------------------------------------------*/

AppMessage *ov_app_i_message_cast(ov_thread_message *msg) {

    if (!msg || (ov_app_i_message_free != msg->free)) return NULL;
    return (AppMessage *)msg;
}



bool ov_app_i_drop_from_unlocked(ov_dict *store, int socket) {

    if (!store) return false;
    ov_value *existing = ov_dict_get(store, (void *)(intptr_t)socket);
    if (existing) wipe_value_secret(existing, "session");
    return ov_dict_del(store, (void *)(intptr_t)socket);
}

/*----------------------------------------------------------------------------*/

void ov_app_i_drop_socket_data(ov_app *self, int socket) {

    ov_app_i_drop_from_unlocked(self->logins, socket);
    ov_app_i_drop_from_unlocked(self->clients, socket);
}

/*----------------------------------------------------------------------------*/

/* To be called with the lock of the connections held: false if the connection
 * this thread works for is closed */
bool ov_app_i_may_change_unlocked(ov_app *self, int socket) {

    if ((ov_app_i_context.app != self) || (ov_app_i_context.socket != socket)) return true;

    Connection *conn =
        ov_dict_get(self->connections.dict, (void *)(intptr_t)socket);

    if (0 == ov_app_i_context.connection) {
        return (!conn || (0 == conn->id));
    }

    return conn && (ov_app_i_context.connection == conn->id);
}

/*----------------------------------------------------------------------------*/

/* Empty data if the connection this thread works for is closed.
 * Checks connection ownership and reads store atomically under connections.lock
 * to prevent FD-reuse TOCTOU. */
ov_value *ov_app_i_store_get(ov_app *self, ov_dict *store, int socket) {

    ov_value *out = NULL;

    if (!self || !store) return NULL;
    if (!lock(&self->connections.lock)) return NULL;

    if (ov_app_i_may_change_unlocked(self, socket)) {
        const ov_value *existing = ov_dict_get(store, (void *)(intptr_t)socket);
        out = existing ? ov_value_clone(existing) : ov_value_object();
    } else {
        out = ov_value_object();
    }

    unlock(&self->connections.lock);
    return out;
}

/*----------------------------------------------------------------------------*/

/* Refused if the connection this thread works for is closed */
static bool store_set(ov_app *self, ov_dict *store, int socket,
                      ov_value **data) {

    if (!self || !store || !data || !*data || !ov_value_cast(*data))
        return false;

    if (!lock(&self->connections.lock)) return false;

    bool ok = false;
    if (ov_app_i_may_change_unlocked(self, socket) &&
        ov_dict_set(store, (void *)(intptr_t)socket, *data, NULL)) {
        *data = NULL;
        ok = true;
    }

    unlock(&self->connections.lock);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* The authentication state of a socket */
ov_value *ov_app_i_login_get(ov_app *self, int socket) {

    return ov_app_i_store_get(self, self->logins, socket);
}

/*----------------------------------------------------------------------------*/

bool ov_app_i_login_set(ov_app *self, int socket, ov_value **data) {

    /* The io keeps a connection of a peer which logged in completely
     * (password, second factor if configured, or session): it is not
     * given up for a new peer when all connections are taken. */

    bool authenticated =
        data && *data && ov_app_i_data_is_authenticated(self, *data);

    if (!store_set(self, self->logins, socket, data))
        return false;

    ov_app_i_io_authenticated(self, socket,
                            ov_app_i_connection_id(self, socket),
                            authenticated);
    return true;
}

/*----------------------------------------------------------------------------*/


static bool init_config(ov_app_config *config){

    if (!config || !config->loop || !config->io) goto error;

    if (config->peer.login_path[0] && !config->events_in_loop) {
        ov_log_error("App logs in at a manager without threads only.");
        goto error;
    }

    if (0 == config->name[0]){
        snprintf(config->name, sizeof(config->name), "%s", "APP");
    }

    if (0 == config->limits.threadlock_timeout_usec)
        config->limits.threadlock_timeout_usec = 500000;

    if (0 == config->limits.response_usec)
        config->limits.response_usec = 5000000;

    if (0 == config->limits.message_queue_capacity)
        config->limits.message_queue_capacity = 10000;

    if (0 == config->limits.max_lifetime_usec)
        config->limits.max_lifetime_usec = 3600000000;

    if (0 == config->limits.threads){

        long num_procs = sysconf(_SC_NPROCESSORS_ONLN);
        config->limits.threads = (num_procs > 0) ? (size_t)num_procs : 1;

    }

    if (config->limits.threads > OV_APP_MAX_THREADS)
        config->limits.threads = OV_APP_MAX_THREADS;

    if (0 == config->limits.connection_inputs)
        config->limits.connection_inputs = 10000;

    if (0 == config->limits.max_connection_bytes)
        config->limits.max_connection_bytes = OV_APP_DEFAULT_MAX_CONNECTION_BYTES;

    if (config->limits.max_connection_bytes > OV_APP_MAX_CONNECTION_BYTES_CAP)
        config->limits.max_connection_bytes = OV_APP_MAX_CONNECTION_BYTES_CAP;

    if (0 == config->limits.login_threads)
        config->limits.login_threads = (config->limits.threads + 1) / 2;

    if (config->limits.login_threads > OV_APP_MAX_THREADS)
        config->limits.login_threads = OV_APP_MAX_THREADS;

    if (0 == config->limits.login_usec)
        config->limits.login_usec = 30000000;

    // writable with ProtectSystem=strict (ReadWritePaths of the units)
    if (0 == config->session[0])
        snprintf(config->session, sizeof(config->session), "%s",
                 OV_EVENT_SESSIONS_PATH);

    return true;
error:
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/* The io was freed before the app, with all sockets of the app closed */
static void io_freed(void *userdata) {

    ov_app *self = ov_app_cast(userdata);
    if (!self) return;

    /* Workers still at work read it with this lock held (a login queued,
     * login_begin_user): written without it, they raced with the free. */
    bool locked = self->connections.lock_init && lock(&self->connections.lock);
    self->config.io = NULL;
    if (locked) unlock(&self->connections.lock);
}

/*----------------------------------------------------------------------------*/

ov_app *ov_app_create(ov_app_config config){

    ov_app *self = NULL;
    char path[2 * PATH_MAX] = {0};

    if (!init_config(&config)) goto error;

    self = calloc(1, sizeof(ov_app));
    if (!self) goto error;

    self->config = config;
    /* the LDAP bind password is for the auth, which hands it to the ldap:
     * none is kept here */
    ov_arch_explicit_bzero(self->config.ldap.config.pass,
                           sizeof(self->config.ldap.config.pass));
    self->loop_thread = pthread_self();
    self->has_loop_thread = true;

    uint64_t usec = config.limits.threadlock_timeout_usec;

    if (!ov_thread_lock_init(&self->connections.lock, usec)) {
        self = ov_data_pointer_free(self);
        goto error;
    }
    self->connections.lock_init = true;

    if (!ov_thread_lock_init(&self->events.lock, usec)) {
        ov_thread_lock_clear(&self->connections.lock);
        self = ov_data_pointer_free(self);
        goto error;
    }
    self->events.lock_init = true;

    self->magic_bytes = MAGIC_BYTES;

    ov_dict_config c_config = ov_dict_intptr_key_config(255);
    c_config.value.data_function.free = ov_app_i_connection_removed;

    self->connections.dict = ov_dict_create(c_config);
    if (!self->connections.dict) goto error;

    // app and io may be freed in any order
    if (!ov_io_register_owner(config.io, self, io_freed)) goto error;

    ov_dict_config d_config = ov_dict_string_key_config(255);
    d_config.value.data_function.free = ov_data_pointer_free;

    self->events.dict = ov_dict_create(d_config);
    if (!self->events.dict) goto error;

    self->clients = ov_app_i_create_value_socket_dict();
    if (!self->clients) goto error;

    self->logins = ov_app_i_create_value_socket_dict();
    if (!self->logins) goto error;

    self->throttle = ov_auth_throttle_create((ov_auth_throttle_config){
        .free_failures = LOGIN_FREE_FAILURES,
        .first_delay_usec = LOGIN_DELAY_USEC,
        .max_delay_usec = LOGIN_DELAY_MAX_USEC,
        .forget_usec = OV_APP_AUTH_THROTTLE_TTL_USEC,
        .max_entries_per_bucket = OV_APP_AUTH_THROTTLE_BUCKETS,
        .connection_failures_max = 0,
        .ip_pending_max = LOGIN_IP_PENDING_MAX,
    });
    if (!self->throttle) goto error;

    if (!ov_app_i_peer_init(self)) goto error;

    // the rest is for the threads, and the login of users
    if (self->config.events_in_loop) goto done;

    ov_auth_config auth_config = (ov_auth_config){
        .loop = self->config.loop,
        .db = self->config.db,
        .ldap.enabled = self->config.ldap.enabled,
        .ldap.config = config.ldap.config,
        .webauthn.require_user_verification =
            self->config.webauthn.require_user_verification};

    self->auth = ov_auth_create(auth_config);
    ov_arch_explicit_bzero(auth_config.ldap.config.pass,
                           sizeof(auth_config.ldap.config.pass));

    if (!self->auth){
        ov_log_error("Failed to init auth.");
        goto error;
    }

    self->async = ov_app_i_async_store_create(
        config.loop, config.limits.threadlock_timeout_usec);

    if (!self->async)
        goto error;

    self->async->swept = ov_app_i_ready_sweep;
    self->async->userdata = self;

    ov_event_session_config session = (ov_event_session_config){
        .loop = config.loop,
        .limit.max_lifetime_usec = config.limits.max_lifetime_usec,
        .limit.threadlock_timeout_usec = config.limits.threadlock_timeout_usec
    };
    
    int r = snprintf(path, sizeof(path), "%s/%s",
                     self->config.session, self->config.name);
    if (r < 0 || (size_t)r >= sizeof(session.path)) {
        ov_log_error("Session path too long.");
        goto error;
    }
    memcpy(session.path, path, (size_t)r + 1);

    self->sessions = ov_event_session_create(session);
    if (!self->sessions) goto error;

    // LDAP has threads of its own, but local DB users (including admin) are
    // still verified in login.tloop so slow password hashes never stall the
    // event loop even when LDAP is enabled.

    if (!self->config.ldap.enabled || self->config.db) {

        self->login.tloop = ov_thread_loop_create(self->config.loop,
            (ov_thread_loop_callbacks){
                .handle_message_in_thread = ov_app_i_handle_in_login_thread,
                .handle_message_in_loop = ov_app_i_handle_in_app_loop
            },
            self);

        if (!self->login.tloop) goto error;

        if (!ov_thread_loop_reconfigure(self->login.tloop,
            (ov_thread_loop_config){
                .disable_to_loop_queue = false,
                // some more than ever used: a full queue drops messages
                .message_queue_capacity = LOGIN_QUEUE_CAPACITY + 2,
                .lock_timeout_usecs = config.limits.threadlock_timeout_usec,
                .num_threads = config.limits.login_threads
            })) goto error;
    }

    // at least one message for each worker, see connection_schedule

    uint64_t capacity = config.limits.message_queue_capacity;

    if (capacity < config.limits.threads + 2)
        capacity = config.limits.threads + 2;

    self->tloop = ov_thread_loop_create(self->config.loop,
        (ov_thread_loop_callbacks){
            .handle_message_in_thread = ov_app_i_handle_in_app_thread,
            .handle_message_in_loop = ov_app_i_handle_in_app_loop
        },
        self);

    if (!self->tloop) goto error;

    if (!ov_thread_loop_reconfigure(self->tloop,
        (ov_thread_loop_config){
            .disable_to_loop_queue = false,
            .message_queue_capacity = capacity,
            .lock_timeout_usecs = config.limits.threadlock_timeout_usec,
            .num_threads = config.limits.threads
        })) goto error;

    if (!ov_thread_loop_start_threads(self->tloop))
        goto error;

    if (self->login.tloop && !ov_thread_loop_start_threads(self->login.tloop))
        goto error;

done:
    ov_arch_explicit_bzero(config.ldap.config.pass,
                           sizeof(config.ldap.config.pass));
    return self;
error:
    ov_arch_explicit_bzero(config.ldap.config.pass,
                           sizeof(config.ldap.config.pass));
    ov_app_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_app *ov_app_free(ov_app *self){

    if (!ov_app_cast(self)) return self;

    if (ov_app_i_context.app == self) {
        ov_log_error("app cannot be freed by a callback of one of its events");
        return self;
    }

    /* free (and thereby stop + join) the worker threads first,
     * they use all resources below */
    if (self->connections.lock_init && lock(&self->connections.lock)) {
        self->ready.stop = true;
        unlock(&self->connections.lock);
    } else {
        self->ready.stop = true;
    }

    /* Workers use the login threads, which use the queue to the workers */
    if (self->tloop) ov_thread_loop_stop_threads(self->tloop);

    self->login.tloop = ov_thread_loop_free(self->login.tloop);
    if (!self->login.tloop)
        self->tloop = ov_thread_loop_free(self->tloop);

    /* A thread loop which could not be stopped is not freed, the
     * threads of it still run: everything they use is kept (leaked) */
    if (self->login.tloop || self->tloop) {
        ov_log_error("app threads still run - not freed");
        return self;
    }

    /* Free auth (and any LDAP threads) before tearing down state stores */
    self->auth = ov_auth_free(self->auth);

    // no worker will get these
    Connection *conn = NULL;

    while ((conn = ov_app_i_ready_pop_unlocked(self))) {
        conn->scheduled = false;
        if (conn->closed) conn = ov_app_i_connection_free(conn);
    }

    /* The io calls back with the app as userdata */

    self->config.callbacks.close = NULL;

    if (self->config.io) {
        ov_io_disable_websocket_events(self->config.io, self);
        ov_io_close_userdata(self->config.io, self);
    }

    self->cc = ov_event_cc_free(self->cc);
    ov_app_i_peer_free(self);
    self->events.dict = ov_dict_free(self->events.dict);
    while (self->events.subscriptions) {

        Subscription *next = self->events.subscriptions->next;
        free(self->events.subscriptions->name);
        free(self->events.subscriptions);
        self->events.subscriptions = next;
    }
    while (self->events.logins) {

        LoginSubscription *next = self->events.logins->next;
        free(self->events.logins);
        self->events.logins = next;
    }
    if (self->events.lock_init)
        ov_thread_lock_clear(&self->events.lock);
    self->clients = ov_dict_free(self->clients);
    self->logins = ov_dict_free(self->logins);
    self->async = ov_app_i_async_store_free(self->async);
    self->sessions = ov_event_session_free(self->sessions);
    self->throttle = ov_auth_throttle_free(self->throttle);
    for (size_t i = 0; i < self->login.late_count; ++i) {
        free(self->login.late[i].user);
        free(self->login.late[i].ip);
    }
    self->login.late_count = 0;
    self->connections.dict = ov_dict_free(self->connections.dict);
    if (self->connections.lock_init)
        ov_thread_lock_clear(&self->connections.lock);

    ov_arch_explicit_bzero(self->config.ldap.config.pass,
                           sizeof(self->config.ldap.config.pass));
    self->magic_bytes = 0;
    self = ov_data_pointer_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_app_set_webauthn_relying_party(ov_app *self, const ov_value *config){

    if (!ov_app_cast(self))
        return false;

    // (events_in_loop: no logins, no MFA)
    if (!self->auth)
        return true;

    return ov_auth_set_webauthn_relying_party(self->auth, config);
}

/*----------------------------------------------------------------------------*/

ov_app *ov_app_cast(const void *data){

    if (!data)
        return NULL;

    if (ov_magic_u16(data) != MAGIC_BYTES)
        return NULL;

    return (ov_app *)data;

}


char *ov_app_get_domain(ov_app *self, int socket){

    if (!ov_app_cast(self) || (socket < 0)) return NULL;

    if ((ov_app_i_context.app == self) && (ov_app_i_context.socket == socket) &&
        ov_app_i_context.domain && (0 != ov_app_i_context.domain[0]))
        return ov_string_dup(ov_app_i_context.domain);

    char *out = NULL;
    if (lock(&self->connections.lock)) {
        Connection *conn =
            ov_dict_get(self->connections.dict, (void *)(intptr_t)socket);
        if (conn && conn->domain && (0 != conn->domain[0]))
            out = ov_string_dup(conn->domain);
        unlock(&self->connections.lock);
    }

    if (!out && in_loop_thread(self)) {
        const char *domain = ov_io_get_socket_domain(self->config.io, socket);
        if (domain && (0 != domain[0])) out = ov_string_dup(domain);
    }

    return out;
}


/*
 *      ------------------------------------------------------------------------
 *
 *      SOCKET DATA FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_value *ov_app_get_socket_data(ov_app *self, int socket){

    if (!self) return NULL;
    return ov_app_i_store_get(self, self->clients, socket);
}

/*----------------------------------------------------------------------------*/

bool ov_app_set_socket_data(ov_app *self, int socket, ov_value **data){

    if (!self || !data) return false;

    return store_set(self, self->clients, socket, data);
}

/*----------------------------------------------------------------------------*/

bool ov_app_drop_socket_data(ov_app *self, int socket){

    if (!self) return false;

    if (!lock(&self->connections.lock)) return false;
    bool ok = ov_app_i_may_change_unlocked(self, socket) &&
              ov_app_i_drop_from_unlocked(self->clients, socket);
    unlock(&self->connections.lock);

    return ok;
}

/*----------------------------------------------------------------------------*/

bool ov_app_set_interest(ov_app *self, int socket, const char *interest,
                         bool on){

    bool ok = false;
    ov_value *created = NULL;

    if (!self || !interest) return false;

    // locked as a whole: some other thread may set another one
    if (!lock(&self->connections.lock)) return false;

    if (!ov_app_i_may_change_unlocked(self, socket)) goto done;

    ov_value *data = ov_dict_get(self->clients, (void *)(intptr_t)socket);
    if (!data) {
        created = ov_value_object();
        if (!created) goto done;
        data = created;
    }

    ov_value *interests = ov_value_object_get(data, OV_APP_KEY_INTERESTS);

    if (!ov_value_is_object(interests)) {

        interests = ov_value_object();

        if (!interests ||
            !ov_value_object_set(data, OV_APP_KEY_INTERESTS, interests)) {
            ov_value_free(interests);
            goto done;
        }
    }

    if (on) {
        ov_value *flag = ov_value_true();
        if (!flag || !ov_value_object_set(interests, interest, flag)) {
            ov_value_free(flag);
            goto done;
        }
    } else if (ov_value_object_get(interests, interest)) {
        ov_value_object_del(interests, interest);
    }

    if (created) {
        if (!ov_dict_set(self->clients, (void *)(intptr_t)socket, created, NULL))
            goto done;
        created = NULL;
    }

    ok = true;

done:
    unlock(&self->connections.lock);
    ov_value_free(created);
    return ok;
}

/*----------------------------------------------------------------------------*/

struct receivers {

    ov_app *self;
    const char *interest;

    bool failed;
    size_t count;
    size_t capacity;
    Receiver *list;
};

/*----------------------------------------------------------------------------*/

/* Called with the connections locked. The connection is kept with the socket,
 * which may be the one of somebody else when the message is sent. */
static bool collect_receiver(const void *key, void *val, void *data){

    if (!key) return true;

    struct receivers *r = data;
    ov_value *value = ov_value_cast(val);

    if (!value || !ov_app_i_data_is_authenticated(r->self, value)) return true;

    int socket = (int)(intptr_t)key;
    uint64_t connection = ov_app_i_connection_id_unlocked(r->self, socket);

    if (0 == connection) return true;

    if (r->interest) {
        ov_value *cdata =
            r->self->clients ? ov_dict_get(r->self->clients, key) : NULL;
        ov_value *interests =
            cdata ? ov_value_object_get(cdata, OV_APP_KEY_INTERESTS) : NULL;
        if (!ov_value_object_get(interests, r->interest)) return true;
    }

    if (r->count == r->capacity) {

        size_t capacity = r->capacity ? 2 * r->capacity : 64;
        Receiver *list = realloc(r->list, capacity * sizeof(Receiver));

        if (!list) {
            r->failed = true;
            return false;
        }

        r->list = list;
        r->capacity = capacity;
    }

    r->list[r->count++] =
        (Receiver){.socket = socket, .connection = connection};
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_app_broadcast(ov_app *self, const ov_value *msg){

    return ov_app_broadcast_loop(self, msg, NULL);
}

/*----------------------------------------------------------------------------*/

bool ov_app_broadcast_loop(ov_app *self, const ov_value *msg,
    const char *interest){

    AppMessage *amsg = NULL;
    char *text = NULL;

    if (!self || !msg) return false;

    struct receivers r = {.self = self, .interest = interest};

    /* Nothing is sent while locked, a send may close a socket, which drops its
     * data. */

    if (!lock(&self->connections.lock))
        return false;
    bool result = ov_dict_for_each(self->logins, &r, collect_receiver);
    unlock(&self->connections.lock);

    if (r.failed) result = false;
    if (0 == r.count) goto done;

    text = ov_value_json_encode(msg);

    if (!text) {
        result = false;
        goto done;
    }

    if (in_loop_thread(self)) {

        if (!ov_app_i_io_broadcast(self, text, r.list, r.count)) result = false;
        goto done;
    }

    // one message for all receivers: either queued as a whole, or not

    amsg = ov_app_i_message_create(APP_MSG_BROADCAST, 0, 0);

    if (!amsg) {
        result = false;
        goto done;
    }

    amsg->text = text;
    amsg->receivers = r.list;
    amsg->count = r.count;
    text = NULL;
    r.list = NULL;

    if (!ov_thread_loop_send_message(self->tloop, &amsg->public,
                                     OV_RECEIVER_EVENT_LOOP)) {
        ov_app_i_message_free(&amsg->public);
        result = false;
    }

done:
    ov_data_pointer_free(text);
    ov_data_pointer_free(r.list);
    return result;
}
