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
        @file           ov_vocs_api.c
        @author         Markus Töpfer
        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include "ov_vocs_api_internal.h"

/*
 *      ------------------------------------------------------------------------
 *
 *      THREAD OF THE EVENT LOOP
 *
 *      ------------------------------------------------------------------------
 */

struct closing {

    int socket;
    uint64_t id; // of the connection
};

static bool get_first(const void *key, void *value, void *data) {

    if (!key) return true;

    *(struct closing *)data = (struct closing){
        .socket = (int)(intptr_t)key, .id = (uint64_t)(uintptr_t)value};
    return false;
}

static void close_connections(ov_vocs_api *self) {

    struct closing first;

    do {

        first = (struct closing){.socket = -1};

        if (!ov_vocs_api_i_lock(self)) return;
        ov_dict_for_each(self->closing, &first, get_first);
        if (-1 != first.socket)
            ov_dict_del(self->closing, ov_vocs_api_i_key_of(first.socket));
        ov_vocs_api_i_unlock(self);

        // calls cb_close. Nobody else closes the socket meanwhile.
        if ((-1 != first.socket) &&
            (first.id == ov_app_get_connection_id(self->app, first.socket)))
            ov_app_close(self->app, first.socket);

    } while (-1 != first.socket);
}

/*----------------------------------------------------------------------------*/

struct came {

    ov_vocs_api *self;
    const Conn *conn;
};

static bool tell_activity(const void *key, void *value, void *data) {

    if (!key) return true;

    Loop *loop = value;
    const struct came *came = data;

    if (loop->came && (OV_VOCS_NONE != loop->state))
        ov_vocs_api_i_tell_activity_unlocked(came->self, came->conn,
                                             loop->name);

    loop->came = false;
    return true;
}

static bool tell_activities_of(const void *key, void *value, void *data) {

    if (!key) return true;

    struct came came = {.self = data, .conn = value};
    return ov_dict_for_each(came.conn->loops, &came, tell_activity);
}

/* Who talks, for those who came to a loop since the last time */
static void tell_activities(ov_vocs_api *self) {

    if (!ov_vocs_api_i_lock(self)) return;

    if (self->came) {
        self->came = false;
        ov_dict_for_each(self->conns, self, tell_activities_of);
    }

    ov_vocs_api_i_unlock(self);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_api_i_cb_check(uint32_t id, void *userdata) {

    UNUSED(id);

    ov_vocs_api *self = ov_vocs_api_cast(userdata);
    if (!self) return false;

    self->timer = OV_TIMER_INVALID;

    close_connections(self);
    tell_activities(self);
    ov_vocs_merge_send(self->merge);

    ov_vocs_api_i_timer_set(self, CHECK_USEC);
    return true;
}

/*----------------------------------------------------------------------------*/

static void cb_close(void *userdata, int socket) {

    ov_vocs_api *self = ov_vocs_api_cast(userdata);
    if (!self) return;

    if (!ov_vocs_api_i_lock(self)) return;

    /* A worker may be about to create the Conn. (The mark is dropped by the app
     * afterwards) */
    ov_vocs_api_i_mark_closed_unlocked(self, socket);
    ov_dict_del(self->closing, ov_vocs_api_i_key_of(socket));

    Conn *conn = ov_dict_get(self->conns, ov_vocs_api_i_key_of(socket));
    if (conn) ov_vocs_api_i_drop_unlocked(self, conn);

    ov_vocs_api_i_unlock(self);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static ov_app *create_app(ov_vocs_api *self) {

    ov_app_config config = {.loop = self->config.loop,
                            .io = self->config.io,
                            .db = self->config.db,
                            .name = "vocs",
                            .mfa = self->config.mfa,
                            .webauthn.require_user_verification =
                                self->config.webauthn.require_user_verification,
                            .ldap.enabled = self->config.ldap.enabled,
                            .ldap.config = self->config.ldap.config,
                            .callbacks.userdata = self,
                            .callbacks.close = cb_close,
                            .limits.threads = self->config.limits.threads};

    memcpy(config.session, self->config.session.path, sizeof(config.session));

    ov_app *app = ov_app_create(config);

    ov_arch_explicit_bzero(config.ldap.config.pass,
                           sizeof(config.ldap.config.pass));
    return app;
}

/*----------------------------------------------------------------------------*/

ov_vocs_api *ov_vocs_api_create(ov_vocs_api_config config) {

    ov_vocs_api *self = NULL;

    if (!config.loop || !config.io || !config.db) {
        ov_log_error("API without event loop, io or DB");
        goto error;
    }

    self = calloc(1, sizeof(ov_vocs_api));
    if (!self) goto error;

    if (!ov_thread_lock_init(&self->lock, LOCK_USEC)) {
        free(self);
        self = NULL;
        goto error;
    }

    self->magic_bytes = OV_VOCS_API_MAGIC_BYTES;
    self->config = config;
    self->config.plugins.load = NULL; // of the caller
    self->thread = pthread_self();
    self->timer = OV_TIMER_INVALID;

    self->conns = ov_vocs_api_i_dict_by_socket(ov_vocs_api_i_conn_free);
    self->sessions = ov_vocs_api_i_dict_by_string(NULL);
    self->requests = ov_vocs_api_i_dict_by_string(ov_vocs_api_i_request_free);
    self->closing = ov_vocs_api_i_dict_by_socket(NULL);
    self->voices = ov_vocs_api_i_dict_by_string(NULL);
    self->broadcasts = ov_vocs_api_i_dict_by_string(ov_data_pointer_free);
    self->logs = ov_vocs_api_i_dict_by_string(ov_data_pointer_free);

    if (!self->conns || !self->sessions || !self->requests ||
        !self->closing || !self->voices || !self->broadcasts || !self->logs)
        goto error;

    config.frontend.loop = config.loop;
    config.frontend.io = config.io;
    config.frontend.callback.userdata = self;
    config.frontend.callback.proxy.registered = NULL;
    config.frontend.callback.proxy.lost = NULL;
    config.frontend.callback.session.created = ov_vocs_api_i_cb_session_created;
    config.frontend.callback.session.completed =
        ov_vocs_api_i_cb_session_completed;
    config.frontend.callback.session.closed = ov_vocs_api_i_cb_session_closed;
    config.frontend.callback.candidate = ov_vocs_api_i_cb_candidate;
    config.frontend.callback.end_of_candidates =
        ov_vocs_api_i_cb_end_of_candidates;
    config.frontend.callback.response = ov_vocs_api_i_cb_frontend_response;

    config.backend.loop = config.loop;
    config.backend.io = config.io;
    config.backend.callback.userdata = self;
    config.backend.callback.mixer.lost = ov_vocs_api_i_cb_mixer_lost;
    config.backend.callback.response = ov_vocs_api_i_cb_backend_response;

    config.vad.loop = config.loop;
    config.vad.io = config.io;
    config.vad.db = config.db;
    config.vad.callback.userdata = self;
    config.vad.callback.active = ov_vocs_api_i_cb_vad;

    config.merge.loop = config.loop;
    config.merge.io = config.io;
    config.merge.db = config.db;
    config.merge.callback.userdata = self;
    config.merge.callback.changed = ov_vocs_api_i_cb_merges;

    self->frontend = ov_vocs_frontend_create(config.frontend);
    self->backend = ov_vocs_backend_create(config.backend);
    self->app = create_app(self);

    // for the import, which is up to the control. A login binds as the user.
    ov_arch_explicit_bzero(self->config.ldap.config.pass,
                           sizeof(self->config.ldap.config.pass));

    if (!self->frontend || !self->backend || !self->app ||
        !ov_vocs_api_i_register_events(self))
        goto error;

    ov_vocs_turn_check(&self->config.turn);

    if (0 != config.vad.listener.socket.host[0]) {
        self->vad = ov_vocs_vad_create(config.vad);
        if (!self->vad) goto error;
    }

    if (0 != config.merge.listener.socket.host[0]) {
        self->merge = ov_vocs_merge_create(config.merge);
        if (!self->merge) goto error;
    }

    // last of all: they get an API which is complete
    if (ov_license_is_key_embedded() || config.license.configured ||
        (config.license.config.public_key_pem &&
         config.license.config.public_key_pem[0])) {
        self->license = ov_license_store_create(config.license.config);
        if (!self->license) goto error;
        config.plugins.license = self->license;
    }

    self->plugins = ov_app_plugins_create(
        config.plugins, OV_APP_PLUGIN_SERVICE_VOCS, self->app, config.db,
        config.loop, config.callback.userdata, config.callback.db_changed);
    if (!self->plugins) goto error;

    ov_vocs_api_i_timer_set(self, CHECK_USEC);
    if (OV_TIMER_INVALID == self->timer) goto error;

    ov_arch_explicit_bzero(config.ldap.config.pass,
                           sizeof(config.ldap.config.pass));
    return self;
error:
    ov_arch_explicit_bzero(config.ldap.config.pass,
                           sizeof(config.ldap.config.pass));
    ov_vocs_api_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_vocs_api *ov_vocs_api_free(ov_vocs_api *self) {

    if (!ov_vocs_api_cast(self)) return self;

    /* The workers of the app use frontend and backend, and the ones of these
     * the app. So their callbacks do nothing from now on, and the app is freed
     * first, which waits for its workers and does not call cb_close. */
    if (ov_vocs_api_i_lock(self)) {
        self->stopped = true;
        ov_vocs_api_i_unlock(self);
    } else {
        self->stopped = true;
    }

    ov_timer_keep_unset(self->config.loop, self->timer, self,
                        ov_vocs_api_i_cb_check);
    self->timer = OV_TIMER_INVALID;

    ov_app_plugins_stop(self->plugins);

    // whoever still runs uses self: kept in this case
    self->app = ov_app_free(self->app);
    if (self->app) return self;

    // no event is processed any more
    self->plugins = ov_app_plugins_free(self->plugins);
    self->license = ov_license_store_free(self->license);

    self->vad = ov_vocs_vad_free(self->vad);
    if (self->vad) return self;

    self->merge = ov_vocs_merge_free(self->merge);
    if (self->merge) return self;

    self->frontend = ov_vocs_frontend_free(self->frontend);
    if (self->frontend) return self;

    self->backend = ov_vocs_backend_free(self->backend);
    if (self->backend) return self;

    self->requests = ov_dict_free(self->requests);
    self->sessions = ov_dict_free(self->sessions);
    self->conns = ov_dict_free(self->conns);
    self->closing = ov_dict_free(self->closing);
    self->voices = ov_dict_free(self->voices);
    self->broadcasts = ov_dict_free(self->broadcasts);
    self->logs = ov_dict_free(self->logs);

    ov_thread_lock_clear(&self->lock);

    ov_arch_explicit_bzero(self->config.ldap.config.pass,
                           sizeof(self->config.ldap.config.pass));
    self->magic_bytes = 0;
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_api_set_webauthn_relying_party(ov_vocs_api *self,
                                            const ov_value *config) {

    if (!ov_vocs_api_cast(self)) return false;
    return ov_app_set_webauthn_relying_party(self->app, config);
}

/*----------------------------------------------------------------------------*/

ov_vocs_api *ov_vocs_api_cast(const void *data) {

    if (!data || (OV_VOCS_API_MAGIC_BYTES != ov_magic_u16(data))) return NULL;

    return (ov_vocs_api *)data;
}

/*----------------------------------------------------------------------------*/

ov_vocs_api_config ov_vocs_api_config_from_value(const ov_value *input) {

    ov_vocs_api_config out = {0};

    out.frontend = ov_vocs_frontend_config_from_value(
        ov_value_object_get(input, OV_KEY_FRONTEND));
    out.backend = ov_vocs_backend_config_from_value(
        ov_value_object_get(input, OV_KEY_BACKEND));

    out.vad =
        ov_vocs_vad_config_from_value(ov_value_object_get(input, OV_KEY_VAD));

    out.merge = ov_vocs_merge_config_from_value(
        ov_value_object_get(input, OV_KEY_MERGE));

    const char *path = ov_value_get_string(ov_value_pointer_get(
        input, "/" OV_KEY_SESSION "/" OV_KEY_PATH));

    // not cut if it is too long: some other directory was used
    if (path && (strlen(path) < sizeof(out.session.path)))
        memcpy(out.session.path, path, strlen(path) + 1);
    else if (path)
        ov_log_error("API config: path of the sessions is too long, ignored");

    const ov_value *ldap = ov_value_object_get(input, OV_KEY_LDAP);

    if (ov_value_is_object(ldap)) {
        out.ldap.config = ov_ldap_config_from_value(ldap);
        out.ldap.enabled =
            ov_value_is_true(ov_value_object_get(ldap, OV_KEY_ENABLED));
    }

    out.mfa = ov_value_is_true(ov_value_object_get(input, KEY_MFA));
    out.webauthn.require_user_verification = ov_value_is_true(
        ov_value_pointer_get(input, "/webauthn/require_user_verification"));

    out.turn =
        ov_vocs_turn_config_from_value(ov_value_object_get(input, OV_KEY_TURN));

    uint64_t threads = 0;
    const ov_value *val =
        ov_value_pointer_get(input, "/" OV_KEY_LIMITS "/" OV_KEY_THREADS);

    if (val && !ov_value_get_uint64(val, 1024, &threads))
        ov_log_error("API config: threads is no valid number, default used");
    else
        out.limits.threads = (size_t)threads;

    uint64_t media = 0;
    val = ov_value_pointer_get(input, "/" OV_KEY_LIMITS "/" KEY_MEDIA_PER_USER);

    if (val && !ov_value_get_uint64(val, UINT32_MAX, &media))
        ov_log_error("API config: media_per_user is no valid number, default "
                     "used");
    else
        out.limits.media_per_user = (size_t)media;

    out.plugins = ov_app_plugins_config_from_value(input);

    if (0 != out.plugins.path[0])
        ov_log_error("API config: the path of the plugins is ignored, it is up "
                     "to the config file of the service");

    memset(out.plugins.path, 0, sizeof(out.plugins.path));

    return out;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_api_enable_websocket_events(ov_vocs_api *self, const char *domain,
                                         const char *uri) {

    if (!ov_vocs_api_cast(self) || !domain || !uri) return false;

    return ov_app_enable_websocket_events(self->app, domain, uri);
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

size_t ov_vocs_api_count_proxies(const ov_vocs_api *self) {

    if (!ov_vocs_api_cast(self)) return 0;

    return ov_vocs_frontend_count_proxies(self->frontend);
}

/*----------------------------------------------------------------------------*/

struct find_user {

    const char *user;
    Conn *found;
};

static bool find_user(const void *key, void *value, void *data) {

    if (!key) return true;

    Conn *conn = value;
    struct find_user *find = data;

    if (0 != strcmp(conn->user, find->user)) return true;

    find->found = conn;
    return false;
}

void ov_vocs_api_drop_user(ov_vocs_api *self, const char *user) {

    if (!ov_vocs_api_cast(self) || !user) return;

    ov_app_drop_sessions(self->app, user);

    struct find_user find = {.user = user};

    if (!ov_vocs_api_i_lock(self)) return;

    do {

        find.found = NULL;
        ov_dict_for_each(self->conns, &find, find_user);
        if (find.found) ov_vocs_api_i_drop_and_close_unlocked(self, find.found);

    } while (find.found);

    ov_vocs_api_i_unlock(self);

    // the ones logged in without any event since
    if (!ov_app_drop_user(self->app, user))
        ov_log_error("user %s may be logged in still: not all sessions and "
                     "connections could be closed", ov_string_sanitize(user));
}

/*----------------------------------------------------------------------------*/

struct check_rights {

    ov_vocs_api *self;
    Conn *conn;
    Conn *drop;
};

static bool lower_loop(const void *key, void *value, void *data) {

    if (!key) return true;

    Loop *loop = value;
    struct check_rights *check = data;
    ov_vocs_api *self = check->self;

    ov_vocs_permission allowed = ov_vocs_db_get_permission(
        self->config.db, check->conn->role, loop->name);

    /* Queued after whatever was asked for with the former permission. Nothing
     * to do is nothing to ask for: each request collects all participants. */
    if ((OV_VOCS_SEND != allowed) && ((loop->state > allowed) || loop->busy))
        ov_vocs_api_i_loop_request_unlocked(self, check->conn, loop->name,
                                            REQUEST_LOOP, NULL, allowed, 0);

    if (OV_VOCS_NONE != allowed)
        ov_vocs_api_i_loop_update_group_unlocked(self, check->conn, loop);

    return true;
}

/* A loop the client is told of, which its role does not have any more */
struct lost_loop {

    const ov_vocs_api *self;
    const Conn *conn;
    const char *loop;
};

static bool search_lost_loop(const void *key, void *value, void *data) {

    UNUSED(value);

    if (!key) return true;

    struct lost_loop *lost = data;

    if (OV_VOCS_NONE != ov_vocs_db_get_permission(lost->self->config.db,
                                                  lost->conn->role, key))
        return true;

    lost->loop = key;
    return false;
}

static void drop_interests(ov_vocs_api *self, Conn *conn) {

    struct lost_loop lost = {.self = self, .conn = conn};

    do {

        lost.loop = NULL;
        ov_dict_for_each(conn->interests, &lost, search_lost_loop);

    } while (lost.loop && ov_vocs_api_i_set_loop_interest_unlocked(
                              self, conn, lost.loop, false));
}

/*----------------------------------------------------------------------------*/

static bool check_rights(const void *key, void *value, void *data) {

    if (!key) return true;

    struct check_rights *check = data;
    check->conn = value;

    if (!check->conn->role) return true;

    if (!ov_vocs_db_authorize(check->self->config.db, check->conn->user,
                              check->conn->role)) {
        check->drop = check->conn;
        return false;
    }

    ov_dict_for_each(check->conn->loops, check, lower_loop);
    drop_interests(check->self, check->conn);
    return true;
}

void ov_vocs_api_update_rights(ov_vocs_api *self) {

    if (!ov_vocs_api_cast(self)) return;

    ov_vocs_vad_update_loops(self->vad);
    ov_vocs_merge_update_loops(self->merge);

    struct check_rights check = {.self = self};

    if (!ov_vocs_api_i_lock(self)) return;

    do {

        check.drop = NULL;
        ov_dict_for_each(self->conns, &check, check_rights);

        if (check.drop) {
            ov_log_info("%s at %i is no %s any more: closed", check.drop->user,
                        check.drop->socket, check.drop->role);
            ov_vocs_api_i_drop_and_close_unlocked(self, check.drop);
        }

    } while (check.drop);

    ov_vocs_api_i_unlock(self);
}

/*----------------------------------------------------------------------------*/

ov_mixer_registry_count ov_vocs_api_count_mixers(const ov_vocs_api *self) {

    if (!ov_vocs_api_cast(self)) return (ov_mixer_registry_count){0};

    return ov_vocs_backend_count_mixers(self->backend);
}
