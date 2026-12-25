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
        @file           ov_vocs_api_admin.c
        @author         Markus Töpfer
        @date           2026-12-13

        Events of the admins.

        ------------------------------------------------------------------------
*/
#include "ov_vocs_api_internal.h"

#include <ov_app/ov_core_admin.h>
#include <ov_base/ov_time.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS OF ADMINS (workers)
 *
 *      As above. The client has to be admin of some domain. It is told of,
 *      and reaches, the clients whose user or role is of a domain it is admin
 *      of only (projects included). The numbers of the mixers are the ones of
 *      all of them, they tell of no client.
 *
 *      ------------------------------------------------------------------------
 */

/* Whether admin is admin of the domain of the entity (of a project of it as
 * well) */
static bool admin_of_entity(ov_vocs_db *db, const char *admin,
                            ov_vocs_db_entity entity, const char *id) {

    ov_value *of = ov_vocs_db_get_entity_domain(db, entity, id);
    const char *domain =
        ov_value_get_string(ov_value_object_get(of, OV_KEY_DOMAIN));

    bool ok = domain && ov_vocs_db_authorize_domain_admin(db, admin, domain);

    ov_value_free(of);
    return ok;
}

bool ov_vocs_api_i_admin_of_conn(const ov_vocs_api *self, const char *admin,
                                 const Conn *conn) {

    ov_vocs_db *db = self->config.db;

    if (admin_of_entity(db, admin, OV_VOCS_DB_USER, conn->user)) return true;

    // "admin" is a role of each domain, which tells no domain
    return conn->role && (0 != strcmp(conn->role, OV_KEY_ADMIN)) &&
           admin_of_entity(db, admin, OV_VOCS_DB_ROLE, conn->role);
}

/*----------------------------------------------------------------------------*/

/* Whether the user or the role (but "admin", which tells no domain) of conn
 * is part of the domain or project id
 * @param key  OV_KEY_DOMAIN or OV_KEY_PROJECT */
static bool conn_within(ov_vocs_db *db, const Conn *conn, const char *key,
                        const char *id) {

    ov_value *of = ov_vocs_db_get_entity_domain(db, OV_VOCS_DB_USER, conn->user);
    const char *str = ov_value_get_string(ov_value_object_get(of, key));
    bool ok = str && (0 == strcmp(str, id));
    ov_value_free(of);

    if (ok || !conn->role || (0 == strcmp(conn->role, OV_KEY_ADMIN)))
        return ok;

    of = ov_vocs_db_get_entity_domain(db, OV_VOCS_DB_ROLE, conn->role);
    str = ov_value_get_string(ov_value_object_get(of, key));
    ok = str && (0 == strcmp(str, id));
    ov_value_free(of);
    return ok;
}

/* Whether conn is one of the target of a broadcast of the control, see
 * ov_core_admin.h. type NULL: any. */
static bool is_target(ov_vocs_db *db, const Conn *conn, const char *type,
                      const char *id) {

    if (!type) return true;

    if (0 == strcmp(type, OV_CORE_ADMIN_TARGET_DOMAIN))
        return conn_within(db, conn, OV_KEY_DOMAIN, id);

    if (0 == strcmp(type, OV_CORE_ADMIN_TARGET_PROJECT))
        return conn_within(db, conn, OV_KEY_PROJECT, id);

    if (0 == strcmp(type, OV_CORE_ADMIN_TARGET_ROLE))
        return conn->role && (0 == strcmp(conn->role, id));

    if (0 == strcmp(type, OV_CORE_ADMIN_TARGET_LOOP))
        return conn->role &&
               (OV_VOCS_NONE != ov_vocs_db_get_permission(db, conn->role, id));

    return false;
}

/*----------------------------------------------------------------------------*/

struct broadcast {

    ov_vocs_api *self;
    const char *admin;
    bool all;         // of the control: each client, see ov_core_admin.h
    const char *type; // of the target, NULL: any
    const char *id;
    ov_value *msg;
    size_t reached;
    bool failed;
};

static bool send_broadcast(const void *key, void *value, void *data) {

    if (!key) return true;

    const Conn *conn = value;
    struct broadcast *b = data;

    if (!conn->system ||
        (!b->all && !ov_vocs_api_i_admin_of_conn(b->self, b->admin, conn)) ||
        !is_target(b->self->config.db, conn, b->type, b->id))
        return true;

    if (ov_app_send(b->self->app, conn->socket, b->msg))
        b->reached++;
    else
        b->failed = true;

    return true;
}

static bool message_fits(const ov_value *message) {

    if (!ov_value_is_object(message)) return false;

    char *json = ov_value_json_encode(message);
    bool ok = json && (strlen(json) <= OV_CORE_ADMIN_MESSAGE_MAX);
    free(json);
    return ok;
}

/* Users kept with their windows at most: beyond the ones whose window is
 * over are forgotten (admins log in, there are few) */
#define BROADCAST_USERS_MAX 1024

static bool window_over(const BroadcastWindow *w, uint64_t now) {

    // (the clock may be set back)
    return (now < w->start) ||
           (now - w->start >= OV_VOCS_API_BROADCAST_WINDOW_USEC);
}

struct forget_windows {
    uint64_t now;
    ov_list *over;
};

static bool add_window_over(const void *key, void *value, void *data) {

    struct forget_windows *f = data;
    if (!key || !value || !window_over(value, f->now)) return true;
    return ov_list_push(f->over, (void *)key);
}

void ov_vocs_api_i_broadcasts_forget(ov_vocs_api *self, uint64_t now) {

    struct forget_windows f = {
        .now = now, .over = ov_linked_list_create((ov_list_config){0})};
    if (!f.over) return;

    if (ov_dict_for_each(self->broadcasts, &f, add_window_over)) {
        // (the keys are of the dict: collected first, deleted by a copy)
        void *key = NULL;
        while (NULL != (key = ov_list_pop(f.over))) {
            char *copy = ov_string_dup(key);
            if (copy) ov_dict_del(self->broadcasts, copy);
            free(copy);
        }
    }

    ov_list_free(f.over);
}

/* The broadcasts of an admin of a client: OV_VOCS_API_BROADCAST_MAX within
 * OV_VOCS_API_BROADCAST_WINDOW_USEC per user (of all its connections, also
 * after a reconnect). Each one goes to each client of the admin's domains. */
static bool broadcast_allowed(ov_vocs_api *self, const Conn *conn) {

    if (!conn->user) return false;

    uint64_t now = ov_time_get_current_time_usecs();

    BroadcastWindow *w = ov_dict_get(self->broadcasts, conn->user);

    if (!w) {

        if (ov_dict_count(self->broadcasts) >= BROADCAST_USERS_MAX)
            ov_vocs_api_i_broadcasts_forget(self, now);

        if (ov_dict_count(self->broadcasts) >= BROADCAST_USERS_MAX)
            return false;

        w = calloc(1, sizeof(BroadcastWindow));
        char *key = ov_string_dup(conn->user);

        if (!w || !key || !ov_dict_set(self->broadcasts, key, w, NULL)) {
            free(w);
            free(key);
            return false;
        }

        w->start = now;
    }

    if (window_over(w, now)) {
        w->start = now;
        w->count = 0;
    }

    if (w->count >= OV_VOCS_API_BROADCAST_MAX) return false;

    w->count++;
    return true;
}

/* To the clients registered of the domains the admin is admin of (all of them
 * with all), restricted to the target if there is one. The one way of each
 * broadcast of an admin: of a client, and of the control. */
static uint64_t broadcast_unlocked(ov_vocs_api *self, struct broadcast *b,
                                   const ov_value *par) {

    ov_value *msg = ov_value_api_message_create(OV_KEY_BROADCAST, NULL, 0);
    ov_value_api_set_type(msg, OV_BROADCAST_KEY_SYSTEM_BROADCAST);

    b->self = self;
    b->msg = msg;

    /* One client which could not be sent to (closing, too slow) does not
     * make it an error for the others: it is one if none was reached */
    bool ok =
        ov_vocs_api_i_set(msg, OV_VALUE_API_KEY_PARAMETER,
                          ov_value_clone(par)) &&
        ov_dict_for_each(self->conns, b, send_broadcast) &&
        (!b->failed || (0 < b->reached));

    ov_value_free(msg);
    b->msg = NULL;
    return ok ? 0 : OV_ERROR_CODE_PROCESSING_ERROR;
}

/* To the clients registered of the domains the admin is admin of */
uint64_t ov_vocs_api_i_event_broadcast(ov_vocs_api *self, Conn *conn,
                                       const ov_value *input, ov_value **out) {

    const ov_value *par = ov_value_api_get_parameter(input);

    // as large as one of the control at most
    if (!message_fits(par)) return OV_ERROR_CODE_PARAMETER_ERROR;

    if (!broadcast_allowed(self, conn)) {
        ov_log_warning("broadcast of admin %s: more than %d within %d s - "
                       "refused",
                       conn->user ? conn->user : "", OV_VOCS_API_BROADCAST_MAX,
                       (int)(OV_VOCS_API_BROADCAST_WINDOW_USEC / 1000000));
        return OV_ERROR_CODE_MAX_ERROR;
    }

    struct broadcast b = {.admin = conn->user};
    uint64_t code = broadcast_unlocked(self, &b, par);

    // how many clients got it, as for one of the control
    *out = ov_value_object();
    if (!ov_vocs_api_i_set(*out, OV_CORE_ADMIN_KEY_REACHED,
                           ov_value_number((double)b.reached)))
        return OV_ERROR_CODE_PROCESSING_ERROR;

    return code;
}

/*----------------------------------------------------------------------------*/

uint64_t ov_vocs_api_i_event_state_mixer(ov_vocs_api *self, Conn *conn,
                                         const ov_value *input,
                                         ov_value **out) {

    UNUSED(conn);
    UNUSED(input);

    ov_mixer_registry_count count =
        ov_vocs_backend_count_mixers(self->backend);

    *out = ov_value_object();

    return (ov_vocs_api_i_set(*out, OV_KEY_MIXER,
                              ov_value_number((double)count.mixers)) &&
            ov_vocs_api_i_set(*out, OV_KEY_USED,
                              ov_value_number((double)count.used)))
               ? 0
               : OV_ERROR_CODE_PROCESSING_ERROR;
}

/*----------------------------------------------------------------------------*/

static bool add_loop(const void *key, void *value, void *data) {

    if (!key) return true;

    const Loop *loop = value;
    return ov_vocs_api_i_set(
        data, loop->name,
        ov_value_string(ov_vocs_permission_to_string(loop->state)));
}

static void set_string(ov_value *out, const char *key, const char *string) {

    ov_vocs_api_i_set(out, key,
                      string ? ov_value_string(string) : ov_value_null());
}

ov_value *ov_vocs_api_i_session_to_value_unlocked(const Conn *conn) {

    ov_value *out = ov_value_object();
    ov_value *loops = ov_value_object();
    bool session = (0 != conn->session[0]);

    set_string(out, OV_KEY_USER, conn->user);
    set_string(out, OV_KEY_ROLE, conn->role);
    set_string(out, OV_KEY_CLIENT, conn->client);
    set_string(out, OV_KEY_SESSION, session ? conn->session : NULL);
    set_string(out, OV_KEY_PROXY, session ? conn->proxy : NULL);
    ov_vocs_api_i_set(out, OV_KEY_ICE, ov_value_bool(conn->ice));
    ov_vocs_api_i_set(out, OV_KEY_MEDIA_READY, ov_value_bool(conn->ready));

    ov_dict_for_each(conn->loops, loops, add_loop);
    ov_vocs_api_i_set(out, OV_KEY_LOOPS, loops);

    return out;
}

uint64_t ov_vocs_api_i_event_state_session(ov_vocs_api *self, Conn *conn,
                                           const ov_value *input,
                                           ov_value **out) {

    const char *id = ov_vocs_api_i_parameter(input, OV_KEY_SESSION);
    if (!id) return OV_ERROR_CODE_PARAMETER_ERROR;

    const Conn *other = ov_vocs_api_i_conn_of_session_unlocked(self, id);

    // the sessions of other domains are not told to exist
    if (!other || !ov_vocs_api_i_admin_of_conn(self, conn->user, other))
        return OV_ERROR_CODE_SESSION_UNKNOWN;

    Request *request =
        ov_vocs_api_i_request_create_unlocked(conn, REQUEST_STATE, input);
    if (!ov_vocs_api_i_request_store_unlocked(self, request))
        return OV_ERROR_CODE_PROCESSING_ERROR;

    // completed by the state of the mixer, see
    // ov_vocs_api_i_cb_backend_response
    if (ov_vocs_backend_state(self->backend, request->id, id)) return LATER;

    *out = ov_value_object();
    ov_vocs_api_i_set(*out, OV_KEY_FRONTEND,
                      ov_vocs_api_i_session_to_value_unlocked(other));

    ov_vocs_api_i_request_free(
        ov_vocs_api_i_request_take_unlocked(self, request->id));
    conn->open--;
    return 0;
}

/*----------------------------------------------------------------------------*/

struct clients {

    const ov_vocs_api *self;
    const char *admin;
    bool all;   // of the control: each client, see ov_core_admin.h
    size_t max; // told of at most
    size_t count;
    bool truncated; // there were more than max
    ov_value *out;
};

static bool add_client(const void *key, void *value, void *data) {

    if (!key) return true;

    const Conn *conn = value;
    struct clients *clients = data;
    ov_value *out = clients->out;

    if (!clients->all &&
        !ov_vocs_api_i_admin_of_conn(clients->self, clients->admin, conn))
        return true;

    if (clients->count >= clients->max) {
        clients->truncated = true;
        return true;
    }

    clients->count++;

    char name[20] = {0};
    snprintf(name, sizeof(name), "%i", conn->socket);

    ov_value *client = ov_vocs_api_i_session_to_value_unlocked(conn);

    ov_socket_data remote = {0};
    if (ov_socket_get_data(conn->socket, NULL, &remote))
        ov_vocs_api_i_set(client, OV_KEY_REMOTE,
                          ov_socket_data_to_value(&remote));

    ov_vocs_api_i_set(out, name, client);
    return true;
}

uint64_t ov_vocs_api_i_event_get_clients(ov_vocs_api *self, Conn *conn,
                                         const ov_value *input,
                                         ov_value **out) {

    UNUSED(input);

    // at most as many as the control is told of, see control_state
    struct clients clients = {.self = self,
                              .admin = conn->user,
                              .max = OV_CORE_ADMIN_CLIENTS_MAX,
                              .out = ov_value_object()};
    ov_dict_for_each(self->conns, &clients, add_client);

    *out = ov_value_object();
    bool ok = ov_vocs_api_i_set(*out, OV_KEY_RESULT, clients.out);
    ok = ov_vocs_api_i_set(*out, OV_CORE_ADMIN_KEY_TRUNCATED,
                           ov_value_bool(clients.truncated)) &&
         ok;
    return ok ? 0 : OV_ERROR_CODE_PROCESSING_ERROR;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS OF THE CONTROL (see ov_core_admin.h)
 *
 *      The same as the ones of admins above, for an admin at the control. They
 *      come with the connection to the control only, never with one of a
 *      client: they are no event of the app of the clients. The vocs checks
 *      the admin with its own DB, and chooses the clients itself.
 *
 *      ------------------------------------------------------------------------
 */

/* The admin of a request of the control, NULL if there is none */
static const char *control_admin(const ov_value *par) {

    const char *admin = ov_value_get_string(
        ov_value_object_get(par, OV_CORE_ADMIN_KEY_ADMIN));

    if (!admin || (0 == admin[0]) || (255 < strlen(admin))) return NULL;
    return admin;
}

/* Whether the admin may: an admin of the control (all), or the admin of some
 * domain within the DB of this vocs */
static bool control_admin_allowed(ov_vocs_api *self, const char *admin,
                                  bool all) {

    return all || ov_vocs_db_api_is_domain_admin(self->config.db, admin);
}

/*----------------------------------------------------------------------------*/

static bool is_target_type(const char *type) {

    return type && ((0 == strcmp(type, OV_CORE_ADMIN_TARGET_DOMAIN)) ||
                    (0 == strcmp(type, OV_CORE_ADMIN_TARGET_PROJECT)) ||
                    (0 == strcmp(type, OV_CORE_ADMIN_TARGET_ROLE)) ||
                    (0 == strcmp(type, OV_CORE_ADMIN_TARGET_LOOP)));
}

static uint64_t control_broadcast(ov_vocs_api *self, const char *admin,
                                  bool all, const ov_value *par,
                                  ov_value **out) {

    const ov_value *target =
        ov_value_object_get(par, OV_CORE_ADMIN_KEY_TARGET);
    const ov_value *message =
        ov_value_object_get(par, OV_CORE_ADMIN_KEY_MESSAGE);

    struct broadcast b = {.admin = admin, .all = all};

    if (target) {
        b.type = ov_value_get_string(ov_value_object_get(target, OV_KEY_TYPE));
        b.id = ov_value_get_string(ov_value_object_get(target, OV_KEY_ID));
    }

    if (!message_fits(message) ||
        (target && (!is_target_type(b.type) || !b.id || (0 == b.id[0]))))
        return OV_ERROR_CODE_PARAMETER_ERROR;

    if (!ov_vocs_api_i_lock(self)) return OV_ERROR_CODE_PROCESSING_ERROR;
    uint64_t code = broadcast_unlocked(self, &b, message);
    ov_vocs_api_i_unlock(self);

    ov_log_info("broadcast of admin %s%s by the control to %s %s: %zu clients",
                admin, all ? " (control)" : "", b.type ? b.type : "all",
                b.id ? b.id : "clients", b.reached);

    *out = ov_value_object();
    if (!ov_vocs_api_i_set(*out, OV_CORE_ADMIN_KEY_REACHED,
                           ov_value_number((double)b.reached)))
        return OV_ERROR_CODE_PROCESSING_ERROR;

    return code;
}

/*----------------------------------------------------------------------------*/

static uint64_t control_state(ov_vocs_api *self, const char *admin, bool all,
                              ov_value **out) {

    ov_value *mixer = NULL;

    // the same as monitor_state_mixer, which uses no connection
    if (ov_vocs_api_i_event_state_mixer(self, NULL, NULL, &mixer)) {
        ov_value_free(mixer);
        return OV_ERROR_CODE_PROCESSING_ERROR;
    }

    struct clients clients = {.self = self,
                              .admin = admin,
                              .all = all,
                              .max = OV_CORE_ADMIN_CLIENTS_MAX,
                              .out = ov_value_object()};

    if (!ov_vocs_api_i_lock(self)) {
        ov_value_free(mixer);
        ov_value_free(clients.out);
        return OV_ERROR_CODE_PROCESSING_ERROR;
    }

    ov_dict_for_each(self->conns, &clients, add_client);
    ov_vocs_api_i_unlock(self);

    ov_log_info("state of the clients for admin %s%s by the control: %zu "
                "clients%s", admin, all ? " (control)" : "", clients.count,
                clients.truncated ? ", more left out" : "");

    *out = ov_value_object();

    // (each one is taken, also if another one failed)
    bool ok = ov_vocs_api_i_set(*out, OV_CORE_ADMIN_KEY_MIXER, mixer);
    ok = ov_vocs_api_i_set(*out, OV_CORE_ADMIN_KEY_CLIENTS, clients.out) && ok;
    ok = ov_vocs_api_i_set(*out, OV_CORE_ADMIN_KEY_VERSION,
                           ov_value_number(OV_CORE_ADMIN_VERSION)) &&
         ok;
    ok = ov_vocs_api_i_set(
             *out, OV_CORE_ADMIN_KEY_PROXIES,
             ov_value_number((double)ov_vocs_api_count_proxies(self))) &&
         ok;
    ok = ov_vocs_api_i_set(*out, OV_CORE_ADMIN_KEY_TRUNCATED,
                           ov_value_bool(clients.truncated)) &&
         ok;

    return ok ? 0 : OV_ERROR_CODE_PROCESSING_ERROR;
}

/*----------------------------------------------------------------------------*/

uint64_t ov_vocs_api_control_admin(ov_vocs_api *self, const char *event,
                                   const ov_value *parameter, ov_value **out) {

    if (!ov_vocs_api_cast(self) || !event || !out)
        return OV_ERROR_CODE_PROCESSING_ERROR;

    *out = NULL;

    const char *admin = control_admin(parameter);
    const bool all = ov_value_is_true(
        ov_value_object_get(parameter, OV_CORE_ADMIN_KEY_ALL));

    if (!admin) return OV_ERROR_CODE_PARAMETER_ERROR;

    if (!control_admin_allowed(self, admin, all)) {
        ov_log_error("%s of the control refused: %s is no admin of a domain "
                     "here", event, admin);
        return OV_ERROR_CODE_AUTH;
    }

    if (0 == strcmp(event, OV_CORE_ADMIN_BROADCAST))
        return control_broadcast(self, admin, all, parameter, out);

    if (0 == strcmp(event, OV_CORE_ADMIN_STATE))
        return control_state(self, admin, all, out);

    return OV_ERROR_CODE_UNKNOWN_EVENT_ERROR;
}
