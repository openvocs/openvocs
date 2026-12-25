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
        @file           ov_app_login.c
        @author         Markus Töpfer

        @date           2026-11-06

        Authentication throttling, login limits, sessions, password/LDAP login flow and public auth API.

        ------------------------------------------------------------------------
*/
#include "ov_app_internal.h"

/*
 *      ------------------------------------------------------------------------
 *
 *      AUTH FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/*----------------------------------------------------------------------------*/


/* Work for the connection of some pending request. Its private keys are
 * removed from the message, which becomes part of the response. domain is to
 * be freed by the caller, after the context is left.
 * @returns the context to be restored */
static Context context_enter(ov_app *self, AppAsyncData *data,
                             char **domain) {

    Context former = ov_app_i_context;

    const char *name = ov_value_get_string(
        ov_value_object_get(data->value, ASYNC_KEY_DOMAIN));

    *domain = name ? ov_string_dup(name) : NULL;

    ov_app_i_context = (Context){
        .app = self,
        .socket = data->socket,
        .connection = (uint64_t)ov_value_get_int(
            ov_value_object_get(data->value, ASYNC_KEY_CONNECTION)),
        .domain = *domain};

    ov_value_object_del(data->value, ASYNC_KEY_CONNECTION);
    ov_value_object_del(data->value, ASYNC_KEY_DOMAIN);
    ov_value_object_del(data->value, ASYNC_KEY_PEER_IP);
    ov_value_object_del(data->value, ASYNC_KEY_DROPS);
    ov_value_object_del(data->value, ASYNC_KEY_ID);

    return former;
}

/*----------------------------------------------------------------------------*/

const char *ov_app_i_socket_domain(ov_app *self, int socket) {

    if ((ov_app_i_context.app == self) && (ov_app_i_context.socket == socket) && ov_app_i_context.domain)
        return ov_app_i_context.domain;

    if (in_loop_thread(self))
        return ov_io_get_socket_domain(self->config.io, socket);

    return NULL;
}

/*----------------------------------------------------------------------------*/


/*----------------------------------------------------------------------------*/

static void async_set_peer_ip(ov_app *self, int socket, uint64_t connection,
                              ov_value *out) {

    if (!lock(&self->connections.lock)) return;

    Connection *conn =
        ov_dict_get(self->connections.dict, (void *)(intptr_t)socket);

    if (conn && (conn->id == connection) && (0 != conn->peer_ip[0])) {
        ov_value *v = ov_value_string(conn->peer_ip);
        if (!v || !ov_value_object_set(out, ASYNC_KEY_PEER_IP, v))
            ov_value_free(v);
    }

    unlock(&self->connections.lock);
}

/*----------------------------------------------------------------------------*/

/* Not checked as too many others are: no failure, see OV_ERROR_CODE_AUTH_BUSY */
static const char LOGIN_BUSY[] = OV_ERROR_DESC_AUTH_BUSY;

/* @returns NULL if the check is begun, or why it is not */
static const char *login_begin_user(ov_app *self, int socket,
                                    const char *user) {

    const char *refused = NULL;
    uint64_t id = ov_app_i_connection_id(self, socket);

    if (!lock(&self->connections.lock)) return "lock error";

    Connection *conn =
        ov_dict_get(self->connections.dict, (void *)(intptr_t)socket);

    if (conn && (conn->id == id)) {

        const char *ip = (0 != conn->peer_ip[0]) ? conn->peer_ip : NULL;

        /* The check is begun at the throttle: failures are counted when
         * a check is done, and as many checks of one name as there are
         * connections got through before the first one was. */
        if (conn->login.pending) {
            refused = "login pending";
        } else {

            switch (ov_auth_throttle_request(self->throttle, socket, ip,
                                             user)) {

                case OV_AUTH_THROTTLE_BEGUN:
                    break;

                case OV_AUTH_THROTTLE_BUSY:
                    refused = LOGIN_BUSY;
                    break;

                default:
                    refused = "too many failed logins, try again later";
            }
        }

        if (!refused) {
            conn->login.pending = true;
            conn->login.user = ov_data_pointer_free(conn->login.user);
            conn->login.user = ov_string_dup(user);
        }

    } else if (self->config.io) {
        refused = "connection closed";
    }

    unlock(&self->connections.lock);
    return refused;
}

/*----------------------------------------------------------------------------*/

/* Queued for the event loop, so it is possible with the connections locked:
 * whoever is told may use the app. */
static void login_tell(ov_app *self, const char *host, uint16_t port,
                       const char *user, ov_app_login_step step,
                       ov_app_login_result result) {

    if (!lock(&self->events.lock)) return;
    const bool wanted = (NULL != self->events.logins);
    unlock(&self->events.lock);
    if (!wanted) return;

    AppMessage *msg = ov_app_i_message_create(APP_MSG_LOGIN_RESULT, -1, 0);
    if (!msg) return;

    msg->login = (ov_app_login){.step = step, .result = result, .port = port};
    msg->user = user ? ov_string_dup(user) : NULL;
    msg->text = host ? ov_string_dup(host) : NULL;

    if (ov_thread_loop_send_message(self->tloop, &msg->public,
                                    OV_RECEIVER_EVENT_LOOP))
        return;

    ov_log_error("login result from %s not told", host ? host : "unknown");
    ov_app_i_message_free(&msg->public);
}

/*----------------------------------------------------------------------------*/

void ov_app_i_login_tell(ov_app *self, int socket, const char *user,
                         ov_app_login_step step, ov_app_login_result result) {

    const uint64_t id = ov_app_i_connection_id(self, socket);

    if (!lock(&self->connections.lock)) return;

    const Connection *conn =
        ov_dict_get(self->connections.dict, (void *)(intptr_t)socket);

    if (conn && (conn->id == id))
        login_tell(self, conn->peer_ip, conn->peer_port, user, step, result);
    else
        login_tell(self, NULL, 0, user, step, result);

    unlock(&self->connections.lock);
}

/*----------------------------------------------------------------------------*/

/* The IP of a connection, empty if it is not known, or closed already */
static void peer_ip_of(ov_app *self, int socket, uint64_t connection,
                       char ip[OV_HOST_NAME_MAX]) {

    ip[0] = 0;

    if (!lock(&self->connections.lock)) return;

    const Connection *conn =
        ov_dict_get(self->connections.dict, (void *)(intptr_t)socket);

    if (conn && (conn->id == connection))
        snprintf(ip, OV_HOST_NAME_MAX, "%s", conn->peer_ip);

    unlock(&self->connections.lock);
}

/*----------------------------------------------------------------------------*/

static void login_end_user(ov_app *self, int socket, uint64_t connection,
                           const char *user, const char *closed_ip,
                           LoginResult result) {

    if (!lock(&self->connections.lock)) return;

    Connection *conn =
        ov_dict_get(self->connections.dict, (void *)(intptr_t)socket);

    bool conn_open = (conn && (conn->id == connection));
    int sock = conn_open ? socket : -1;
    /* A client which closed before its result is counted for the IP it
     * had (closed_ip): otherwise closing skipped the IP throttle. */
    const char *ip = NULL;
    if (user && user[0]) {
        if (conn_open && (0 != conn->peer_ip[0])) {
            ip = conn->peer_ip;
        } else if (!conn_open && closed_ip && closed_ip[0]) {
            ip = closed_ip;
        }
    }

    /* The check ends at the throttle (see login_begin_user), with the name
     * and IP it was begun with: the ones of the connection, or - closed
     * meanwhile - the ones given. */
    if (conn_open && conn->login.pending) {

        ov_auth_throttle_end(self->throttle,
                             (0 != conn->peer_ip[0]) ? conn->peer_ip : NULL,
                             conn->login.user);

    } else if (!conn_open && user && user[0]) {

        ov_auth_throttle_end(self->throttle, ip, user);
    }

    if (conn_open) {
        conn->login.pending = false;
        conn->login.user = ov_data_pointer_free(conn->login.user);
    }

    if (LOGIN_GRANTED == result) {
        ov_auth_throttle_record_success(self->throttle, sock, ip, user, true);
    } else if (LOGIN_REJECTED == result) {
        ov_auth_throttle_record_failure(self->throttle, sock, ip, user);
        login_tell(self, ip ? ip : closed_ip, conn_open ? conn->peer_port : 0,
                   user, OV_APP_LOGIN_PASSWORD, OV_APP_LOGIN_REJECTED);
    }

    /* (the io is told when the login data is set, ov_app_i_login_set: with
     * a second factor to come, the password is not the login) */
    unlock(&self->connections.lock);
}

/*----------------------------------------------------------------------------*/

/* A password check which timed out may still be under way (slow LDAP or DB).
 * It stays begun at the throttle until its result comes, which is counted
 * then: it keeps its place among the checks in work at once, and a wrong
 * password counts as a failure. Kept as long as the throttle keeps a check
 * begun, LOGIN_LATE_USEC. The caller holds connections.lock. */

static void late_drop(ov_app *self, size_t i) {

    struct LateCheck *late = self->login.late;
    size_t last = self->login.late_count - 1;

    late[i].user = ov_data_pointer_free(late[i].user);
    late[i].ip = ov_data_pointer_free(late[i].ip);

    if (i != last) late[i] = late[last];
    memset(&late[last], 0, sizeof(late[last]));
    self->login.late_count = last;
}

/*----------------------------------------------------------------------------*/

static void late_add(ov_app *self, const char *id, const char *user,
                     const char *ip) {

    uint64_t now = ov_auth_throttle_now_usec();
    struct LateCheck *late = self->login.late;

    // forgotten by the throttle already: nothing to end there
    for (size_t i = 0; i < self->login.late_count;) {
        if ((now >= late[i].since_usec) &&
            (now - late[i].since_usec > LOGIN_LATE_USEC)) {
            late_drop(self, i);
        } else {
            ++i;
        }
    }

    // full: the oldest one ends, as it did before at its timeout
    if (LOGIN_LATE_MAX <= self->login.late_count) {

        size_t oldest = 0;
        for (size_t i = 1; i < self->login.late_count; ++i) {
            if (late[i].since_usec < late[oldest].since_usec) oldest = i;
        }

        ov_auth_throttle_end(self->throttle, late[oldest].ip,
                             late[oldest].user);
        late_drop(self, oldest);
    }

    struct LateCheck *l = &late[self->login.late_count];
    snprintf(l->id, sizeof(l->id), "%s", id);
    l->user = user ? ov_string_dup(user) : NULL;
    l->ip = ip ? ov_string_dup(ip) : NULL;
    l->since_usec = now;

    if ((user && !l->user) || (ip && !l->ip)) {
        ov_auth_throttle_end(self->throttle, ip, user);
        l->user = ov_data_pointer_free(l->user);
        l->ip = ov_data_pointer_free(l->ip);
        memset(l, 0, sizeof(*l));
        return;
    }

    self->login.late_count++;
}

/*----------------------------------------------------------------------------*/

bool ov_app_i_login_late_end(ov_app *self, const char *id,
                             ov_ldap_auth_result result) {

    bool found = false;

    if (!self || !id) return false;
    if (!lock(&self->connections.lock)) return false;

    for (size_t i = 0; i < self->login.late_count; ++i) {

        struct LateCheck *l = &self->login.late[i];
        if (0 != strcmp(l->id, id)) continue;

        ov_auth_throttle_end(self->throttle, l->ip, l->user);

        // (the connection may be gone, its socket be one of somebody else)
        if ((OV_LDAP_AUTH_REJECTED == result) && l->user && l->user[0]) {
            ov_auth_throttle_record_failure(self->throttle, -1, l->ip,
                                            l->user);
            login_tell(self, l->ip, 0, l->user, OV_APP_LOGIN_PASSWORD,
                       OV_APP_LOGIN_REJECTED);
        }

        late_drop(self, i);
        found = true;
        break;
    }

    unlock(&self->connections.lock);
    return found;
}

/*----------------------------------------------------------------------------*/

/* As login_end_user with LOGIN_NOT_CHECKED, but the check may still run: it
 * is kept begun at the throttle, with the name and IP it was begun with. */
static void login_time_out_user(ov_app *self, const char *id, int socket,
                                uint64_t connection, const char *user,
                                const char *closed_ip) {

    if (!lock(&self->connections.lock)) return;

    Connection *conn =
        ov_dict_get(self->connections.dict, (void *)(intptr_t)socket);

    bool conn_open = (conn && (conn->id == connection));

    if (conn_open && conn->login.pending) {

        late_add(self, id, conn->login.user,
                 (0 != conn->peer_ip[0]) ? conn->peer_ip : NULL);

    } else if (!conn_open && user && user[0]) {

        late_add(self, id, user,
                 (closed_ip && closed_ip[0]) ? closed_ip : NULL);
    }

    if (conn_open) {
        conn->login.pending = false;
        conn->login.user = ov_data_pointer_free(conn->login.user);
    }

    unlock(&self->connections.lock);
}

/*----------------------------------------------------------------------------*/

void ov_app_i_auth_record_authenticated(ov_app *self, int socket,
                                        const char *user) {

    if (!self)
        return;

    uint64_t id = ov_app_i_connection_id(self, socket);

    if (lock(&self->connections.lock)) {

        Connection *conn =
            ov_dict_get(self->connections.dict, (void *)(intptr_t)socket);

        /* Only for the connection the caller works for: the socket may be
         * the one of somebody else by now, whose failures are not to be
         * cleared by this. */
        if (conn && (conn->id == id)) {
            const char *ip = (0 != conn->peer_ip[0]) ? conn->peer_ip : NULL;
            ov_auth_throttle_record_success(self->throttle, socket, ip, user,
                                            true);
        }

        unlock(&self->connections.lock);
    }

    /* (the io is told by ov_app_i_login_set: a relogin with a session is
     * no complete login if a second factor is required) */
}

/*----------------------------------------------------------------------------*/

bool ov_app_i_auth_throttle_is_blocked(ov_app *self, int socket,
                                     const char *user) {

    uint64_t id = ov_app_i_connection_id(self, socket);
    bool blocked = false;

    if (!lock(&self->connections.lock)) return true;

    Connection *conn =
        ov_dict_get(self->connections.dict, (void *)(intptr_t)socket);
    bool conn_open = (conn && (conn->id == id));
    const char *ip = (conn_open && (0 != conn->peer_ip[0])) ? conn->peer_ip : NULL;

    blocked = ov_auth_throttle_is_blocked(self->throttle,
                                          conn_open ? socket : -1, ip, user);

    unlock(&self->connections.lock);
    return blocked;
}

/*----------------------------------------------------------------------------*/

/* The peer itself: its connection, its IP, its network if it failed
 * before. Not the network alone, which ov_app_i_auth_throttle_is_blocked
 * without a name includes: somebody of the same /24 locked the valid
 * sessions of everybody there out. */
bool ov_app_i_auth_peer_is_blocked(ov_app *self, int socket) {

    uint64_t id = ov_app_i_connection_id(self, socket);
    bool blocked = false;

    if (!lock(&self->connections.lock)) return true;

    Connection *conn =
        ov_dict_get(self->connections.dict, (void *)(intptr_t)socket);
    bool conn_open = (conn && (conn->id == id));
    const char *ip = (conn_open && (0 != conn->peer_ip[0])) ? conn->peer_ip : NULL;

    blocked = ov_auth_throttle_is_peer_blocked(
        self->throttle, conn_open ? socket : -1, ip);

    unlock(&self->connections.lock);
    return blocked;
}

/*----------------------------------------------------------------------------*/

void ov_app_i_auth_throttle_record_failure(ov_app *self, int socket,
                                         const char *user) {

    uint64_t id = ov_app_i_connection_id(self, socket);

    if (!lock(&self->connections.lock)) return;

    Connection *conn =
        ov_dict_get(self->connections.dict, (void *)(intptr_t)socket);
    bool conn_open = (conn && (conn->id == id));
    const char *ip = (conn_open && (0 != conn->peer_ip[0])) ? conn->peer_ip : NULL;

    ov_auth_throttle_record_failure(self->throttle, conn_open ? socket : -1, ip,
                                    user);

    unlock(&self->connections.lock);
}

/*----------------------------------------------------------------------------*/

/* Answers a password check with a timeout. running: the check may still be
 * under way, and its result come later. */
static void login_timeout(ov_app *self, AppAsyncData data, bool running) {

    char *domain = NULL;

    if (!self || !data.value) goto error;

    // NOTE never log the message, it may contain secrets
    char safe_event[128] = {0};
    sanitize_log_str(ov_value_api_get_event(data.value), safe_event,
                     sizeof(safe_event));
    ov_log_error("Async timeout at %i | %s", data.socket, safe_event);

    char closed_ip[OV_HOST_NAME_MAX] = {0};
    const char *saved_ip =
        ov_value_get_string(ov_value_object_get(data.value, ASYNC_KEY_PEER_IP));
    if (saved_ip)
        strncpy(closed_ip, saved_ip, sizeof(closed_ip) - 1);
    const char *user = ov_value_get_string(
        ov_value_object_get(ov_value_api_get_parameter(data.value), "user"));

    ov_id id = {0};
    const char *saved_id =
        ov_value_get_string(ov_value_object_get(data.value, ASYNC_KEY_ID));
    if (saved_id) snprintf(id, sizeof(id), "%s", saved_id);

    Context former = context_enter(self, &data, &domain);

    if (running && (0 != id[0])) {
        login_time_out_user(self, id, data.socket,
                            ov_app_i_context.connection, user,
                            closed_ip[0] ? closed_ip : NULL);
    } else {
        login_end_user(self, data.socket, ov_app_i_context.connection, user,
                       closed_ip[0] ? closed_ip : NULL, LOGIN_NOT_CHECKED);
    }

    ov_value *out = ov_value_api_create_error_response(
        data.value, OV_ERROR_TIMEOUT, OV_ERROR_DESC_TIMEOUT);
    ov_app_send(self, data.socket, out);
    out = ov_value_free(out);

    ov_app_i_context = former;

error:
    ov_data_pointer_free(domain);
    ov_app_i_async_data_clear(&data);
    return;
}

/*----------------------------------------------------------------------------*/

/* Called by the event loop */
static void async_timedout(void *userdata, AppAsyncData data) {

    login_timeout(ov_app_cast(userdata), data, true);
}

/*----------------------------------------------------------------------------*/

void ov_app_i_login_expired(ov_app *self, const char *id) {

    if (!self || !id) return;

    AppAsyncData adata = ov_app_i_async_unset(self->async, id);

    if (adata.value) {
        login_timeout(self, adata, false);
    } else {
        ov_app_i_login_late_end(self, id, OV_LDAP_AUTH_ERROR);
    }
}

/*----------------------------------------------------------------------------*/

/* Keep a request until its result is known, without its password */
static bool set_async_timeout(ov_app *self,
    const char *id,
    int socket,
    const ov_value *data,
    uint64_t timeout_usec){

    ov_value *out = NULL;

    if (!self || !id || !data) goto error;

    out = ov_value_clone(data);
    if (!out) goto error;

    ov_value *par = ov_value_api_get_parameter(out);

    if (par) {
        wipe_value_secret(par, "password");
        wipe_value_secret(par, "session");
    }

    // whatever the client sent with these names
    ov_value_object_del(out, ASYNC_KEY_PEER_IP);
    ov_value_object_del(out, ASYNC_KEY_CONNECTION);
    ov_value_object_del(out, ASYNC_KEY_DOMAIN);
    ov_value_object_del(out, ASYNC_KEY_DROPS);
    ov_value_object_del(out, ASYNC_KEY_ID);

    ov_value *drops = ov_value_int((int64_t)atomic_load(&self->drops));
    if (!drops || !ov_value_object_set(out, ASYNC_KEY_DROPS, drops)) {
        ov_value_free(drops);
        goto error;
    }

    uint64_t connection = ov_app_i_connection_id(self, socket);
    if (0 != connection) {
        ov_value *v = ov_value_int((int64_t)connection);
        if (!v || !ov_value_object_set(out, ASYNC_KEY_CONNECTION, v)) {
            ov_value_free(v);
            goto error;
        }
    }

    const char *domain = ov_app_i_socket_domain(self, socket);
    if (domain) {
        ov_value *v = ov_value_string(domain);
        if (!v || !ov_value_object_set(out, ASYNC_KEY_DOMAIN, v)) {
            ov_value_free(v);
            goto error;
        }
    }

    ov_value_object_del(out, ASYNC_KEY_PEER_IP);
    async_set_peer_ip(self, socket, connection, out);

    // to tell the check when it times out
    ov_value *idv = ov_value_string(id);
    if (!idv || !ov_value_object_set(out, ASYNC_KEY_ID, idv)) {
        ov_value_free(idv);
        goto error;
    }

    if (!ov_app_i_async_set(
        self->async, 
        id,
        (AppAsyncData){
            .socket = socket,
            .value = out,
            .timedout.userdata = self,
            .timedout.callback = async_timedout
        },
        timeout_usec)) goto error;

    return true;
error:
    ov_value_free(out);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool set_async(ov_app *self,
    const char *id,
    int socket,
    const ov_value *data){

    if (!self) return false;

    uint64_t timeout = self->config.limits.response_usec;

    // checked by the login threads or LDAP: allow login_usec
    if (timeout < self->config.limits.login_usec)
        timeout = self->config.limits.login_usec;

    return set_async_timeout(self, id, socket, data, timeout);
}

/*----------------------------------------------------------------------------*/

/* A copy of some request without its secrets, for the response */
static ov_value *without_secrets(const ov_value *input) {

    return ov_auth_sanitize_request(input);
}

/*----------------------------------------------------------------------------*/

/* The sessions are stored by it, for as long as they last */
static bool client_valid(const char *client) {

    return !client || (OV_APP_MAX_CLIENT_CHARS >=
                       strnlen(client, OV_APP_MAX_CLIENT_CHARS + 1));
}

/*
 *      ------------------------------------------------------------------------
 *
 *      AUTH STATE
 *
 *      The authentication state of a connection is stored apart from the
 *      socket data, which is set by the user of the app:
 *
 *          user                    user authenticated by password
 *          authenticated_password  password check passed for user
 *          authenticated_mfa       webauthn check passed for user
 *          authenticated_session   session of a former login of user,
 *                                  instead of the password without MFA only
 *          mfa_challenge           last webauthn challenge issued on socket
 *          mfa_type                "webauthn.create" | "webauthn.get"
 *
 *      Every MFA step is bound to the user of the password login AND to the
 *      challenge issued on this socket, so a credential of another user or a
 *      challenge requested on another connection is never accepted.
 *
 *      ------------------------------------------------------------------------
 */


/*----------------------------------------------------------------------------*/

static void auth_state_clear(ov_value *data) {

    if (!data) return;

    ov_value_object_del(data, AUTH_KEY_USER);
    ov_value_object_del(data, AUTH_KEY_PASSWORD);
    ov_value_object_del(data, AUTH_KEY_MFA);
    ov_value_object_del(data, AUTH_KEY_MFA_USEC);
    ov_value_object_del(data, AUTH_KEY_SESSION);
    ov_value_object_del(data, AUTH_KEY_CHALLENGE);
    ov_value_object_del(data, AUTH_KEY_CHALLENGE_TYPE);
    ov_value_object_del(data, "client");
    wipe_value_secret(data, "session");
}

/*----------------------------------------------------------------------------*/

static bool auth_reset_socket(ov_app *self, int socket) {

    if (!self) return false;
    if (!lock(&self->connections.lock)) return false;

    bool ok = ov_app_i_may_change_unlocked(self, socket) &&
              ov_app_i_drop_from_unlocked(self->logins, socket);

    unlock(&self->connections.lock);

    if (ok)
        ov_app_i_io_authenticated(self, socket,
                                  ov_app_i_connection_id(self, socket), false);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* The password was changed, or the user deleted, while the former password or
 * the session was checked: whoever did it found no login to be closed. (Whose it
 * was is not kept, it happens seldom: any other client tries again.)
 *
 * To be asked once the login is stored, it is found by then.
 *
 * @param drops     number of changes before the check
 * @returns true if so, nobody is logged in any more then */
static bool login_outdated(ov_app *self, int socket, const char *user,
                           int64_t drops) {

    if (drops == (int64_t)atomic_load(&self->drops)) return false;

    ov_log_info("users changed while a login was checked, login refused");
    ov_event_session_delete_user(self->sessions, user);
    auth_reset_socket(self, socket);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_app_i_login_outdated(ov_app *self, int socket, const char *user,
                             int64_t drops) {

    return login_outdated(self, socket, user, drops);
}

/*----------------------------------------------------------------------------*/

/**
    Returns the user authenticated by password on socket as allocated string,
    or NULL if the password step was not passed.
*/
char *ov_app_i_auth_password_user(ov_app *self, int socket) {

    char *out = NULL;
    ov_value *data = ov_app_i_login_get(self, socket);
    if (!data) return NULL;

    const char *user = ov_value_get_string(ov_value_object_get(data, AUTH_KEY_USER));

    if (user && ov_value_is_true(ov_value_object_get(data, AUTH_KEY_PASSWORD)))
        out = ov_string_dup(user);

    ov_value_free(data);
    return out;
}

/*----------------------------------------------------------------------------*/

bool ov_app_i_auth_mfa_passed(ov_app *self, int socket) {

    ov_value *data = ov_app_i_login_get(self, socket);
    bool out = ov_value_is_true(ov_value_object_get(data, AUTH_KEY_MFA));
    ov_value_free(data);
    return out;
}

/*----------------------------------------------------------------------------*/

bool ov_app_i_auth_mfa_recent(ov_app *self, int socket) {

    ov_value *data = ov_app_i_login_get(self, socket);

    double at = ov_value_get_number(ov_value_object_get(data, AUTH_KEY_MFA_USEC));
    uint64_t now = ov_time_get_current_time_usecs();

    bool out = ov_value_is_true(ov_value_object_get(data, AUTH_KEY_MFA)) &&
               (at > 0) && ((double)now >= at) &&
               ((double)now - at <= (double)OV_APP_MFA_ADD_KEY_USEC);

    ov_value_free(data);
    return out;
}



/* Sessions are stored by length-prefixed user and client so '/' in user names
 * cannot collide with another user/client pair. */
static char *session_key(const char *client, const char *user) {

    if (!client || !user) return NULL;

    size_t ulen = strlen(user);
    size_t clen = strlen(client);
    size_t size = ulen + clen + 32;
    char *key = calloc(1, size);
    if (key) snprintf(key, size, "%zu:%s/%s", ulen, user, client);
    return key;
}

/*----------------------------------------------------------------------------*/

/* @returns false if there is no session */
bool ov_app_i_session_init(ov_app *self, const char *client, const char *user,
                         ov_id out) {

    char *key = session_key(client, user);
    if (!key) return false;

    bool ok = ov_event_session_init_id(self->sessions, key, user, out);

    ov_data_pointer_free(key);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool session_update(ov_app *self, const char *client, const char *user,
                           const char *id) {

    char *key = session_key(client, user);
    if (!key) return false;

    bool ok = ov_event_session_update(self->sessions, key, user, id);

    ov_data_pointer_free(key);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool session_verify(ov_app *self, const char *client, const char *user,
                           const char *id) {

    char *key = session_key(client, user);
    if (!key) return false;

    bool ok = ov_event_session_verify(self->sessions, key, user, id);
    ov_data_pointer_free(key);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* Does what came as the password have the form of a session id (an
 * ov_id: 8-4-4-4-12 lowercase hex digits)? Asked during the backoff of a
 * name to tell a guess of a session from a password. Whether a session of
 * the client and the name exists was asked before: the answer to the
 * peer (counted or not) told whether a session exists. */
static bool looks_like_session(const char *str) {

    if (!str)
        return false;

    for (size_t i = 0; i < 36; ++i) {

        char c = str[i];

        if ((8 == i) || (13 == i) || (18 == i) || (23 == i)) {
            if ('-' != c)
                return false;
        } else if (!(((c >= '0') && (c <= '9')) || ((c >= 'a') && (c <= 'f')))) {
            return false;
        }
    }

    return 0 == str[36];
}

/*----------------------------------------------------------------------------*/

/* A new id for the session of a relogin, which keeps its time of creation
 * (and with it the absolute lifetime) */
static bool session_renew(ov_app *self, const char *client, const char *user,
                          const char *id, ov_id out) {

    char *key = session_key(client, user);
    if (!key) return false;

    bool ok = ov_event_session_renew_id(self->sessions, key, user, id, out);
    ov_data_pointer_free(key);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* @returns false if the user may have sessions still */
static bool drop_sessions(ov_app *self, const char *user, size_t *dropped) {

    // a login which is checked right now is none any more, see login_outdated
    atomic_fetch_add(&self->drops, 1);

    // (no sessions with events_in_loop)
    return !self->sessions || ov_event_session_delete_user_checked(
                                  self->sessions, user, dropped);
}

size_t ov_app_drop_sessions(ov_app *self, const char *user) {

    size_t dropped = 0;

    if (!self || !user) return 0;

    drop_sessions(self, user, &dropped);
    return dropped;
}

/*----------------------------------------------------------------------------*/

char *ov_app_get_password_user(ov_app *self, int socket) {

    return ov_app_cast(self) ? ov_app_i_auth_password_user(self, socket) : NULL;
}

/*----------------------------------------------------------------------------*/

struct find_login {

    const char *user;
    int except;
    int socket;
    uint64_t connection;
};

static bool find_login(const void *key, void *val, void *data) {

    struct find_login *find = data;
    int socket = (int)(intptr_t)key;

    const char *user =
        ov_value_get_string(ov_value_object_get(val, AUTH_KEY_USER));

    if (!user || (socket == find->except) || (0 != strcmp(user, find->user)))
        return true;

    find->socket = socket;
    return false;
}

/* Back to the state after the password */
static bool drop_mfa(ov_app *self, int socket, const char *user) {

    ov_value *data = ov_app_i_login_get(self, socket);
    const char *current =
        ov_value_get_string(ov_value_object_get(data, AUTH_KEY_USER));

    bool ok = true;

    if (current && (0 == strcmp(current, user))) {

        ov_value_object_del(data, AUTH_KEY_MFA);
        ov_value_object_del(data, AUTH_KEY_MFA_USEC);
        ov_value_object_del(data, AUTH_KEY_CHALLENGE);
        ov_value_object_del(data, AUTH_KEY_CHALLENGE_TYPE);
        ok = ov_app_i_login_set(self, socket, &data);

        ov_app_i_io_authenticated(self, socket,
                                  ov_app_i_connection_id(self, socket),
                                  ov_app_is_authenticated(self, socket));
    }

    ov_value_free(data);
    return ok;
}

bool ov_app_drop_user(ov_app *self, const char *user) {

    if (!ov_app_cast(self) || !user) return false;

    // whatever comes of it, the connections are closed
    bool ok = drop_sessions(self, user, NULL);

    struct find_login find = {
        .user = user,
        .except = (ov_app_i_context.app == self) ? ov_app_i_context.socket : -1};

    do {

        find.socket = -1;

        if (!lock(&self->connections.lock)) return false;

        ov_dict_for_each(self->logins, &find, find_login);

        /* The connection of this login: once unlocked the socket may be the one
         * of somebody else, who was closed instead */
        find.connection = 0;

        if (-1 != find.socket) {
            find.connection =
                ov_app_i_connection_id_unlocked(self, find.socket);
            ov_app_i_drop_from_unlocked(self->logins, find.socket);
        }

        unlock(&self->connections.lock);

        // (one which is closed already needs no close)
        if ((0 != find.connection) &&
            !ov_app_i_close_connection(self, find.socket, find.connection))
            ok = false;

    } while (-1 != find.socket);

    return ok;
}

/*----------------------------------------------------------------------------*/

bool ov_app_reset_mfa(ov_app *self, const char *user) {

    if (!ov_app_cast(self) || !user) return false;

    if (!ov_auth_reset_mfa(self->auth, user)) return false;

    if (!ov_app_drop_user(self, user)) return false;

    if (ov_app_i_context.app != self) return true;

    return drop_mfa(self, ov_app_i_context.socket, user);
}

/*----------------------------------------------------------------------------*/

/* A session is the login of a user of the DB: one deleted meanwhile has
 * none (its sessions are dropped). @returns false for such a user */
static bool session_user_exists(ov_app *self, const char *user) {

    if (!self->config.db) return true;

    if (ov_vocs_db_entity_exists(self->config.db, OV_VOCS_DB_USER, user))
        return true;

    if (0 != ov_event_session_delete_user(self->sessions, user))
        ov_log_info("sessions of a user who is gone dropped");

    return false;
}

/*----------------------------------------------------------------------------*/

static void session_delete(ov_app *self, const char *client, const char *user) {

    char *key = session_key(client, user);
    if (!key) return;

    ov_event_session_delete(self->sessions, key);

    ov_data_pointer_free(key);
}

/*----------------------------------------------------------------------------*/

void ov_app_i_send_auth_error(ov_app *self, int socket,
                            const ov_value *input) {

    ov_value *sanitized = without_secrets(input);
    ov_value *out = ov_value_api_create_error_response(
        sanitized ? sanitized : input, OV_ERROR_CODE_AUTH, OV_ERROR_DESC_AUTH);
    ov_app_send(self, socket, out);
    ov_value_free(out);
    ov_value_free(sanitized);
}

/*----------------------------------------------------------------------------*/

void ov_app_i_login_end_closed(ov_app *self, int socket, uint64_t connection,
                               const AppAsyncData *adata) {

    if (!self || !adata || !adata->value) return;

    const char *peer_ip = ov_value_get_string(
        ov_value_object_get(adata->value, ASYNC_KEY_PEER_IP));
    const char *user = ov_value_get_string(
        ov_value_pointer_get(adata->value, "/parameter/user"));

    login_end_user(self, socket, connection, user, peer_ip, LOGIN_NOT_CHECKED);
}

/*----------------------------------------------------------------------------*/

void ov_app_i_login_end_dropped(ov_app *self, const ov_value *request,
                                ov_ldap_auth_result result) {

    if (!self || !request) return;

    const char *peer_ip =
        ov_value_get_string(ov_value_object_get(request, ASYNC_KEY_PEER_IP));
    const char *user =
        ov_value_get_string(ov_value_pointer_get(request, "/parameter/user"));

    if (!user || (0 == user[0])) return;
    if (peer_ip && (0 == peer_ip[0])) peer_ip = NULL;

    /* As login_end_user does for a connection which is closed, without
     * the lock of the connections: the caller may hold it. */
    ov_auth_throttle_end(self->throttle, peer_ip, user);

    if (OV_LDAP_AUTH_REJECTED == result) {
        ov_auth_throttle_record_failure(self->throttle, -1, peer_ip, user);
        login_tell(self, peer_ip, 0, user, OV_APP_LOGIN_PASSWORD,
                   OV_APP_LOGIN_REJECTED);
    }
}

/*----------------------------------------------------------------------------*/

/* The result of the password check of a pending request */
void ov_app_i_process_auth_result(ov_app *self, AppAsyncData adata,
                                ov_ldap_auth_result result) {

    Context former = ov_app_i_context;
    char *domain = NULL;
    ov_value *out = NULL;
    ov_value *data = NULL;
    ov_id session = {0};
    const char *session_id = NULL;
    char *peer_ip = NULL;

    if (!self || !adata.value) goto error;

    /* The check takes a while: the client may be gone, and the socket be the
     * one of somebody else, who must not be logged in by this. */

    const char *ip_value = ov_value_get_string(
        ov_value_object_get(adata.value, ASYNC_KEY_PEER_IP));
    peer_ip = ip_value ? ov_string_dup(ip_value) : NULL;

    const int64_t drops =
        ov_value_get_int(ov_value_object_get(adata.value, ASYNC_KEY_DROPS));

    context_enter(self, &adata, &domain);

    const char *user =
        ov_value_get_string(ov_value_pointer_get(adata.value, "/parameter/user"));

    /* LDAP says the password of uid=<user> is right, not who that is
     * here: it is the user of that very id of the domain of the LDAP (the
     * ones an import creates). Whoever has a uid in the directory which a
     * user of another domain or of a project has too, or one in another
     * spelling, is not logged in as that one. Users which are not marked
     * "ldap" were checked against the DB (ov_auth_authenticate_password):
     * a local user of the domain of the LDAP is one of them, LDAP
     * compares uids without case and would take "Alice" for "alice". */
    bool by_ldap = (OV_LDAP_AUTH_GRANTED == result) &&
                   self->config.ldap.enabled && self->config.db && user;

    // a grant of the DB is one of a user of the DB
    if (by_ldap && !ov_vocs_db_user_is_ldap(self->config.db, user)) {

        if (!ov_vocs_db_entity_exists(self->config.db, OV_VOCS_DB_USER, user)) {
            ov_log_info("login refused: no user of the DB");
            result = OV_LDAP_AUTH_REJECTED;
        }

    } else if (by_ldap) {

        const char *ldap_domain = self->config.ldap.config.domain;

        // not configured: the one of the db, if it has no other
        if (!ov_vocs_db_user_is_of_domain(
                self->config.db, user,
                (0 != ldap_domain[0]) ? ldap_domain : NULL)) {

            if (0 != ldap_domain[0])
                ov_log_info("login by LDAP refused: no user of its domain");
            else
                ov_log_warning("login by LDAP refused: no user of the only "
                               "domain. With several ones \"domain\" of "
                               "\"ldap\" has to be configured.");

            result = OV_LDAP_AUTH_REJECTED;
        }
    }

    if (!ov_app_i_connection_is_open(self, adata.socket, ov_app_i_context.connection)) {
        login_end_user(self, adata.socket, ov_app_i_context.connection, user,
                       peer_ip,
                       (OV_LDAP_AUTH_REJECTED == result) ? LOGIN_REJECTED
                                                         : LOGIN_NOT_CHECKED);
        ov_log_info("login result for a connection which is closed, ignored");
        goto error;
    }

    const char *client_id =
        ov_value_get_string(ov_value_object_get(adata.value, "client"));

    /* When MFA is enabled, password verification is only the first factor:
     * do not clear throttle counters or grant ov_io eviction immunity until
     * MFA completes. */
    LoginResult lr = LOGIN_REJECTED;
    if (OV_LDAP_AUTH_GRANTED == result)
        lr = self->config.mfa ? LOGIN_NOT_CHECKED : LOGIN_GRANTED;
    else if (OV_LDAP_AUTH_REJECTED != result)
        lr = LOGIN_NOT_CHECKED;

    login_end_user(self, adata.socket, ov_app_i_context.connection, user,
                   peer_ip, lr);

    /* any new password login invalidates all former auth state */
    data = ov_app_i_login_get(self, adata.socket);
    auth_state_clear(data);

    switch (result) {

        case OV_LDAP_AUTH_GRANTED:

            if (!user || !data) goto reject;

            out = ov_value_api_create_success_response(adata.value);

            ov_value *res = ov_value_api_get_response(out);

            /* When MFA is enabled, defer issuing/persisting a session until
             * MFA completes so password-only logins never overwrite or persist
             * sessions. */
            if (!self->config.mfa) {
                if (ov_app_i_session_init(self, client_id, user, session)) {
                    session_id = session;
                    ov_value *v_sess = ov_value_string(session_id);
                    if (!v_sess ||
                        !ov_value_object_set(res, "session", v_sess)) {
                        ov_value_free(v_sess);
                        goto reject;
                    }
                }
            }

            ov_value *v_user = ov_value_string(user);
            ov_value *v_pw = ov_value_true();
            if (!v_user || !ov_value_object_set(data, AUTH_KEY_USER, v_user)) {
                ov_value_free(v_user);
                ov_value_free(v_pw);
                goto reject;
            }
            if (!v_pw || !ov_value_object_set(data, AUTH_KEY_PASSWORD, v_pw)) {
                ov_value_free(v_pw);
                goto reject;
            }
            if (client_id) {
                ov_value *v_cl = ov_value_string(client_id);
                if (!v_cl || !ov_value_object_set(data, "client", v_cl)) {
                    ov_value_free(v_cl);
                    goto reject;
                }
            }

            if (self->config.mfa) {

                /* the password only: the second factor is to follow, with a
                 * challenge (mfa) or the registration of the first one */
                ov_value *required = ov_value_true();
                if (!required ||
                    !ov_value_object_set(res, "mfa_required", required)) {
                    ov_value_free(required);
                    goto reject;
                }

                ov_value *mfa = ov_auth_create_mfa_login_challenge(
                    self->auth, user, ov_app_i_socket_domain(self, adata.socket));

                if (mfa) {
                    const char *challenge =
                        ov_value_get_string(ov_value_object_get(mfa, "challenge"));
                    if (challenge) {
                        ov_value *v_ch = ov_value_string(challenge);
                        ov_value *v_ty = ov_value_string(MFA_TYPE_GET);
                        if (!v_ch ||
                            !ov_value_object_set(data, AUTH_KEY_CHALLENGE, v_ch)) {
                            ov_value_free(v_ch);
                            ov_value_free(v_ty);
                            ov_value_free(mfa);
                            goto reject;
                        }
                        if (!v_ty ||
                            !ov_value_object_set(data, AUTH_KEY_CHALLENGE_TYPE,
                                                 v_ty)) {
                            ov_value_free(v_ty);
                            ov_value_free(mfa);
                            goto reject;
                        }
                    }
                    if (!ov_value_object_set(res, "mfa", mfa)) {
                        ov_value_free(mfa);
                        goto reject;
                    }
                }
            }

            break;

        default:
            goto reject;
    }

    // not logged in if that is not stored
    if (!ov_app_i_login_set(self, adata.socket, &data)) goto reject;

    if (!login_outdated(self, adata.socket, user, drops)) {

        if (!self->config.mfa)
            ov_app_i_login_tell(self, adata.socket, user,
                                OV_APP_LOGIN_PASSWORD, OV_APP_LOGIN_GRANTED);
        goto send;
    }

    out = ov_value_free(out);
    out = ov_value_api_create_error_response(
        adata.value, OV_ERROR_CODE_AUTH_BUSY, OV_ERROR_DESC_AUTH_BUSY);
    goto send;

reject:

    auth_reset_socket(self, adata.socket);

    out = ov_value_free(out);
    if (OV_LDAP_AUTH_ERROR == result)
        out = ov_value_api_create_error_response(adata.value,
            OV_ERROR_CODE_AUTH_NOT_CHECKED,
            OV_ERROR_DESC_AUTH_NOT_CHECKED);
    else
        out = ov_value_api_create_error_response(adata.value,
            OV_ERROR_CODE_AUTH,
            OV_ERROR_DESC_AUTH);

send:

    ov_app_send(self, adata.socket, out);

error:
    ov_arch_explicit_bzero(session, sizeof(session));
    out = ov_value_free(out);
    data = ov_value_free(data);
    ov_app_i_context = former;
    domain = ov_data_pointer_free(domain);
    peer_ip = ov_data_pointer_free(peer_ip);
    ov_app_i_async_data_clear(&adata);
    return;
}

/*----------------------------------------------------------------------------*/

/* Within the thread of the connection */
static void cb_event_auth_password_cb(void *userdata, const char *id,
                                      ov_ldap_auth_result result) {

    ov_app *self = ov_app_cast(userdata);
    if (!self || !id) return;

    AppAsyncData adata = ov_app_i_async_unset(self->async, id);

    if (!adata.value) {
        ov_app_i_login_late_end(self, id, result);
        return;
    }

    ov_app_i_process_auth_result(self, adata, result);
}

/*----------------------------------------------------------------------------*/

/* Callback of the password check: called by the worker of the connection if
 * checked with the db, and by the event loop if checked with LDAP: the result
 * is some input of the connection then. */
static void cb_auth_result(void *userdata, const char *id,
                           ov_ldap_auth_result result) {

    ov_app *self = ov_app_cast(userdata);
    if (!self || !id) return;

    if (ov_app_i_context.app == self) {
        cb_event_auth_password_cb(self, id, result);
        return;
    }

    AppAsyncData adata = ov_app_i_async_unset(self->async, id);
    if (!adata.value) {
        ov_app_i_login_late_end(self, id, result);
        return;
    }

    uint64_t connection = (uint64_t)ov_value_get_int(
        ov_value_object_get(adata.value, ASYNC_KEY_CONNECTION));

    Input *input = NULL;

    if (ov_app_i_connection_is_open(self, adata.socket, connection))
        input = calloc(1, sizeof(Input));

    if (input) {

        input->auth.request = adata.value;
        input->auth.result = result;

        if (ov_app_i_connection_push(self, adata.socket, connection, input)) return;

        input->auth.request = NULL;
        input = ov_app_i_input_free(input);
    }

    const char *closed_user =
        ov_value_get_string(ov_value_pointer_get(adata.value, "/parameter/user"));
    login_end_user(self, adata.socket, connection, closed_user,
                   ov_value_get_string(ov_value_object_get(adata.value,
                                                           ASYNC_KEY_PEER_IP)),
                   (OV_LDAP_AUTH_REJECTED == result) ? LOGIN_REJECTED
                                                     : LOGIN_NOT_CHECKED);
    ov_log_info("login result for a connection which is closed, ignored");
    ov_app_i_async_data_clear(&adata);
}

/*----------------------------------------------------------------------------*/

static void cb_event_login_update(void *userdata, const char *name,
                                            int socket, const ov_value *input) {

    ov_value *out = NULL;
    ov_value *request = NULL;

    ov_app *self = ov_app_cast(userdata);
    if (!self || !name || !input) goto error;

    request = without_secrets(input);
    if (!request) goto error;

    const char *client =
        ov_value_get_string(ov_value_object_get(input, "client"));
    const char *user =
        ov_value_get_string(ov_value_pointer_get(input, "/parameter/user"));
    const char *session =
        ov_value_get_string(ov_value_pointer_get(input, "/parameter/session"));

    if (!client || !session || !user || !client_valid(client)) {

        out = ov_value_api_create_error_response(request,
                            OV_ERROR_CODE_PARAMETER_ERROR,
                            OV_ERROR_DESC_PARAMETER_ERROR);
        goto response;

    }

    /* With MFA a session is no login, it is kept by the one logged in on
     * this connection: the user of the session is that one. Another one,
     * who knew the session, kept the session of somebody else alive. */
    if (self->config.mfa) {

        char *logged_in = ov_app_get_user(self, socket);
        bool own = logged_in && (0 == strcmp(logged_in, user));
        logged_in = ov_data_pointer_free(logged_in);

        if (!own) {
            out = ov_value_api_create_error_response(
                request, OV_ERROR_CODE_AUTH, OV_ERROR_DESC_AUTH);
            goto response;
        }
    }

    /* As in cb_event_login: the backoff of the peer refuses at once, the
     * backoff of the name (which anybody can cause) not a valid session. */
    bool blocked = ov_app_i_auth_throttle_is_blocked(self, socket, user);

    if (blocked && ov_app_i_auth_peer_is_blocked(self, socket)) {

        ov_app_i_login_tell(self, socket, user, OV_APP_LOGIN_SESSION,
                            OV_APP_LOGIN_BLOCKED);
        out = ov_value_api_create_error_response(
            request, OV_ERROR_CODE_AUTH,
            "too many failed logins, try again later");
        goto response;
    }

    if (!session_user_exists(self, user) ||
        !session_update(self, client, user, session)) {

        ov_app_i_login_tell(self, socket, user, OV_APP_LOGIN_SESSION,
                            OV_APP_LOGIN_REJECTED);

        if (blocked) {

            /* A failure of the peer, not one more of the name: sessions
             * cannot be guessed without limit during the backoff. */
            ov_app_i_auth_throttle_record_failure(self, socket, NULL);

            out = ov_value_api_create_error_response(
                request, OV_ERROR_CODE_AUTH,
                "too many failed logins, try again later");
            goto response;
        }

        ov_app_i_auth_throttle_record_failure(self, socket, user);
        out = ov_value_api_create_error_response(request,
                            OV_ERROR_CODE_PROCESSING_ERROR,
                            OV_ERROR_DESC_PROCESSING_ERROR);
        goto response;

    }

    out = ov_value_api_create_success_response(request);
    ov_value *res = ov_value_api_get_response(out);
    {
        ov_value *v_user = ov_value_string(user);
        ov_value *v_sess = ov_value_string(session);
        if (!res || !v_user || !v_sess ||
            !ov_value_object_set(res, "user", v_user)) {
            ov_value_free(v_user);
            ov_value_free(v_sess);
            out = ov_value_free(out);
            out = ov_value_api_create_error_response(
                request, OV_ERROR_CODE_PROCESSING_ERROR,
                OV_ERROR_DESC_PROCESSING_ERROR);
            goto response;
        }
        if (!ov_value_object_set(res, "session", v_sess)) {
            ov_value_free(v_sess);
            out = ov_value_free(out);
            out = ov_value_api_create_error_response(
                request, OV_ERROR_CODE_PROCESSING_ERROR,
                OV_ERROR_DESC_PROCESSING_ERROR);
            goto response;
        }
    }

response:

    ov_app_send(self, socket, out);
    out = ov_value_free(out);
    request = ov_value_free(request);

    return;

error:
    ov_value_free(out);
    return;
}

/*----------------------------------------------------------------------------*/

/* Check the password of the pending request id, which is answered in any case */
void ov_app_i_login_check_password(ov_app *self, const char *id, const char *user,
                                 const char *pass, bool use_ldap) {

    if (ov_auth_i_authenticate_password(
        self->auth,
        id,
        user,
        pass,
        use_ldap,
        (ov_ldap_auth_callback){
            .userdata = self,
            .callback = cb_auth_result
        })) return;

    /* no callback will come, do not leave the request pending */

    char *domain = NULL;

    AppAsyncData adata = ov_app_i_async_unset(self->async, id);
    if (!adata.value) {
        ov_app_i_login_late_end(self, id, OV_LDAP_AUTH_ERROR);
        return;
    }

    char closed_ip[OV_HOST_NAME_MAX] = {0};
    const char *saved_ip =
        ov_value_get_string(ov_value_object_get(adata.value, ASYNC_KEY_PEER_IP));
    if (saved_ip)
        strncpy(closed_ip, saved_ip, sizeof(closed_ip) - 1);

    Context former = context_enter(self, &adata, &domain);

    login_end_user(self, adata.socket, ov_app_i_context.connection, user,
                   closed_ip[0] ? closed_ip : NULL, LOGIN_NOT_CHECKED);

    ov_value *out = ov_value_api_create_error_response(
        adata.value,
        OV_ERROR_CODE_PROCESSING_ERROR,
        OV_ERROR_DESC_PROCESSING_ERROR);

    ov_app_send(self, adata.socket, out);
    out = ov_value_free(out);

    ov_app_i_context = former;
    ov_data_pointer_free(domain);
    ov_app_i_async_data_clear(&adata);
}

/*----------------------------------------------------------------------------*/

static bool login_forward(ov_app *self, int type, int socket, const char *id,
                          const char *user, const char *pass) {

    AppMessage *msg = ov_app_i_message_create(type, socket, ov_app_i_connection_id(self, socket));
    if (!msg) return false;

    uint64_t timeout = self->config.limits.response_usec;
    if (timeout < self->config.limits.login_usec)
        timeout = self->config.limits.login_usec;

    uint64_t now = ov_time_get_current_time_usecs();
    msg->id = ov_string_dup(id);
    msg->user = ov_string_dup(user);
    msg->password = ov_string_dup(pass);
    msg->deadline_usec =
        (timeout > (UINT64_MAX - now)) ? UINT64_MAX : (now + timeout);

    if (!msg->id || !msg->user || !msg->password)
        goto error;

    // bounds the logins which wait, for the DB and LDAP together
    if (LOGIN_QUEUE_CAPACITY > atomic_fetch_add(&self->login.queued, 1)) {

        if (APP_MSG_LDAP == type) {
            if (ov_thread_loop_send_message(self->tloop, &msg->public,
                                            OV_RECEIVER_EVENT_LOOP))
                return true;
        } else {
            if (ov_thread_loop_send_message(self->login.tloop, &msg->public,
                                            OV_RECEIVER_THREAD))
                return true;
        }
    } else {
        ov_log_error("Too many logins, refused");
    }

    atomic_fetch_sub(&self->login.queued, 1);

error:
    ov_app_i_message_free(&msg->public);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_app_i_handle_in_login_thread(ov_thread_loop *tloop,
                                   ov_thread_message *tmsg) {

    AppMessage *msg = ov_app_i_message_cast(tmsg);
    ov_app *self = tloop ? ov_app_cast(ov_thread_loop_get_data(tloop)) : NULL;

    if (!self || !msg || (APP_MSG_LOGIN != tmsg->type)) {
        ov_thread_message_free(tmsg);
        return false;
    }

    atomic_fetch_sub(&self->login.queued, 1);

    bool expired = (0 != msg->deadline_usec) &&
                   (ov_time_get_current_time_usecs() >= msg->deadline_usec);

    bool open = ov_app_i_connection_is_open(self, tmsg->socket, msg->connection);

    if (!expired && open) {

        ov_app_i_login_check_password(self, msg->id, msg->user, msg->password,
                                      false);

    } else if (!open) {

        // gone meanwhile, nobody waits for the result
        AppAsyncData adata = ov_app_i_async_unset(self->async, msg->id);
        if (adata.value) {
            login_end_user(self, tmsg->socket, msg->connection, msg->user,
                           ov_value_get_string(ov_value_object_get(
                               adata.value, ASYNC_KEY_PEER_IP)),
                           LOGIN_NOT_CHECKED);
        } else {
            ov_app_i_login_late_end(self, msg->id, OV_LDAP_AUTH_ERROR);
        }
        ov_app_i_async_data_clear(&adata);

    } else {

        /* Timed out, not checked: answered and ended here, or by the
         * timeout of the async store already, which kept it begun at the
         * throttle as if it ran. */
        ov_app_i_login_expired(self, msg->id);
    }

    ov_thread_message_free(tmsg);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_app_i_data_is_authenticated(const ov_app *self,
                                  const ov_value *data) {

    bool password = ov_value_is_true(ov_value_object_get(data, AUTH_KEY_PASSWORD));

    if (self->config.mfa)
        return password &&
               ov_value_is_true(ov_value_object_get(data, AUTH_KEY_MFA));

    return password ||
           ov_value_is_true(ov_value_object_get(data, AUTH_KEY_SESSION));
}

/*----------------------------------------------------------------------------*/

static void cb_event_login(void *userdata, const char *name, int socket,
    const ov_value *input){

    ov_value *out = NULL;
    ov_value *data = NULL;
    ov_value *request = NULL;

    ov_app *self = ov_app_cast(userdata);
    if (!self || !name || !input) goto error;

    // before the session is looked at, see login_outdated
    const int64_t drops = (int64_t)atomic_load(&self->drops);

    const char *uuid = ov_value_api_get_uuid(input);
    const char *client_id =
        ov_value_get_string(ov_value_object_get(input, "client"));
    const char *user =
        ov_value_get_string(ov_value_pointer_get(input, "/parameter/user"));
    const char *pass =
        ov_value_get_string(ov_value_pointer_get(input, "/parameter/password"));

    request = without_secrets(input);
    if (!request) goto error;

    if (!user || !pass || !uuid || !client_valid(client_id)){

        out = ov_value_api_create_error_response(
            request,
            OV_ERROR_CODE_PARAMETER_ERROR,
            OV_ERROR_DESC_PARAMETER_ERROR);

        goto response;
    }

    /* The throttle is enforced before the session relogin as well as before
     * the password login, but for the peer only (its connection, IP and
     * network): the backoff of the name is checked after the session.
     * Failures for a name are counted whoever the peer is, so with the name
     * checked first anybody kept an account locked out with wrong passwords,
     * the relogin of its valid sessions included. The network counts for
     * a peer which failed itself only (ov_app_i_auth_peer_is_blocked): the
     * backoff of the /24 alone refused the sessions of everybody in it. */
    bool blocked = ov_app_i_auth_throttle_is_blocked(self, socket, user);

    if (blocked && ov_app_i_auth_peer_is_blocked(self, socket)) {

        ov_app_i_login_tell(self, socket, user,
                            looks_like_session(pass) ? OV_APP_LOGIN_SESSION
                                                     : OV_APP_LOGIN_PASSWORD,
                            OV_APP_LOGIN_BLOCKED);
        out = ov_value_api_create_error_response(
            request, OV_ERROR_CODE_AUTH, OV_ERROR_DESC_AUTH);
        goto response;
    }

    // the password may be the session of a former login

    bool session_relogin_allowed = true;
    if (self->config.mfa) {
        ov_value *cur_data = ov_app_i_login_get(self, socket);
        const char *cur_user =
            cur_data ? ov_value_get_string(ov_value_object_get(cur_data, AUTH_KEY_USER))
                     : NULL;
        bool same_user = cur_user && (0 == ov_string_compare(cur_user, user));
        session_relogin_allowed =
            same_user && ov_app_i_data_is_authenticated(self, cur_data);
        ov_value_free(cur_data);
    }

    if (session_relogin_allowed && client_id &&
        session_verify(self, client_id, user, pass) &&
        session_user_exists(self, user)) {

        data = ov_app_i_login_get(self, socket);
        if (!data) goto failed;

        const char *current =
            ov_value_get_string(ov_value_object_get(data, AUTH_KEY_USER));
        bool same = current && (0 == ov_string_compare(current, user));

        /* Sessions are issued before MFA: with MFA they are no login of
         * their own, they just renew the login of the connection. */

        if (self->config.mfa && !(same && ov_app_i_data_is_authenticated(self, data))) {

            out = ov_value_api_create_error_response(
                request, OV_ERROR_CODE_AUTH, OV_ERROR_DESC_AUTH);
            goto response;
        }

        char safe_client[128] = {0};
        sanitize_log_str(client_id, safe_client, sizeof(safe_client));
        ov_log_debug("relogin session for client %s", safe_client);

        ov_id session = {0};
        if (!session_renew(self, client_id, user, pass, session)) {
            ov_arch_explicit_bzero(session, sizeof(session));
            out = ov_value_api_create_error_response(
                request, OV_ERROR_CODE_AUTH, OV_ERROR_DESC_AUTH);
            goto response;
        }
        const char *session_id = session;

        /* a session of another user must never inherit the auth state */
        if (!same) auth_state_clear(data);

        {
            ov_value *v_user = ov_value_string(user);
            ov_value *v_sess_flag = ov_value_true();
            ov_value *v_client = ov_value_string(client_id);
            if (!v_user || !ov_value_object_set(data, AUTH_KEY_USER, v_user)) {
                ov_value_free(v_user);
                ov_value_free(v_sess_flag);
                ov_value_free(v_client);
                ov_arch_explicit_bzero(session, sizeof(session));
                goto failed;
            }
            if (!v_sess_flag ||
                !ov_value_object_set(data, AUTH_KEY_SESSION, v_sess_flag)) {
                ov_value_free(v_sess_flag);
                ov_value_free(v_client);
                ov_arch_explicit_bzero(session, sizeof(session));
                goto failed;
            }
            if (!v_client || !ov_value_object_set(data, "client", v_client)) {
                ov_value_free(v_client);
                ov_arch_explicit_bzero(session, sizeof(session));
                goto failed;
            }
        }

        if (!ov_app_i_login_set(self, socket, &data)) {
            ov_arch_explicit_bzero(session, sizeof(session));
            goto failed;
        }

        if (login_outdated(self, socket, user, drops)) {

            ov_arch_explicit_bzero(session, sizeof(session));
            out = ov_value_api_create_error_response(
                request, OV_ERROR_CODE_AUTH_BUSY, OV_ERROR_DESC_AUTH_BUSY);
            goto response;
        }

        /* Nothing is recorded at the throttle: no password was checked.
         * With the name reset here, whoever holds a session of a name got
         * its free failures back with each relogin, during the backoff of
         * the name too; with the connection reset, whoever holds a session
         * of its own got the free failures of its connection back. */

        ov_app_i_login_tell(self, socket, user, OV_APP_LOGIN_SESSION,
                            OV_APP_LOGIN_GRANTED);

        out = ov_value_api_create_success_response(request);
        if (session_id) {
            ov_value *v_sid = ov_value_string(session_id);
            ov_value *resp = ov_value_api_get_response(out);
            if (!resp || !v_sid || !ov_value_object_set(resp, "session", v_sid)) {
                ov_value_free(v_sid);
                ov_arch_explicit_bzero(session, sizeof(session));
                out = ov_value_free(out);
                goto failed;
            }
        }
        ov_arch_explicit_bzero(session, sizeof(session));
        goto response;
    }

    /* No valid session. What was sent during the backoff of the name is a
     * wrong guess of a session, if it has the form of one: a failure of the
     * peer, not one more of the name, so sessions cannot be guessed without
     * limit during the backoff. Told by the form, not by a session of the
     * client and the name: else whether the peer is counted would tell
     * whether such a session exists. So a session which expired, replayed
     * by a client which held it, counts against its connection, IP and
     * network as a guess does: the answer does not tell which sessions
     * exist.
     * A client replaying stale sessions during the backoff of its name
     * puts its own peer in backoff after the free failures. */
    if (blocked && session_relogin_allowed && client_id &&
        looks_like_session(pass)) {

        ov_app_i_auth_throttle_record_failure(self, socket, NULL);
        ov_app_i_login_tell(self, socket, user, OV_APP_LOGIN_SESSION,
                            OV_APP_LOGIN_REJECTED);

        out = ov_value_api_create_error_response(
            request, OV_ERROR_CODE_AUTH, OV_ERROR_DESC_AUTH);
        goto response;
    }

    /* Else it is a password: the throttle has a reserved check for a peer
     * without failures, as anybody can cause the backoff of the name.
     * Refused unchecked it is no failure: counted, somebody retrying the
     * right password of a name others keep in backoff put its own address
     * in backoff, and with it the valid sessions of everybody behind the
     * same NAT. */

    /* A check which fails before it is under way ends with what it was begun
     * with: the connection may be closed meanwhile, and the check counted at
     * the throttle for good. */
    const uint64_t connection = ov_app_i_connection_id(self, socket);
    char peer_ip[OV_HOST_NAME_MAX] = {0};
    peer_ip_of(self, socket, connection, peer_ip);

    const char *refused = login_begin_user(self, socket, user);

    if (refused) {

        if (blocked)
            ov_app_i_login_tell(self, socket, user, OV_APP_LOGIN_PASSWORD,
                                OV_APP_LOGIN_BLOCKED);

        // (who is blocked is not told more than that)
        out = ov_value_api_create_error_response(
            request,
            (!blocked && (LOGIN_BUSY == refused)) ? OV_ERROR_CODE_AUTH_BUSY
                                                  : OV_ERROR_CODE_AUTH,
            blocked ? OV_ERROR_DESC_AUTH : refused);
        goto response;
    }

    /* drop any former auth state before the new password check */
    if (!auth_reset_socket(self, socket)) {
        login_end_user(self, socket, connection, user, peer_ip,
                       LOGIN_NOT_CHECKED);
        goto failed;
    }

    /* The id of the pending request is NOT the uuid of the client: two
     * requests with the same uuid each get their own result. */

    ov_id id = {0};
    ov_id_fill_with_uuid(id);

    if (!set_async(self, id, socket, request)) {
        login_end_user(self, socket, connection, user, peer_ip,
                       LOGIN_NOT_CHECKED);
        goto failed;
    }

    /* LDAP is used, and calls back, within the event loop. The users of the
     * DB are checked by the workers, also with LDAP on: a slow hash within
     * the loop would stall all of the service. */
    /* The backend chosen as the one of ov_auth_i_authenticate_password: a
     * reserved name (a user of the config of the service) is never one of
     * LDAP, else it was forwarded to the loop and checked by the workers */
    bool ldap = ov_auth_uses_ldap(self->auth, user);

    if (ldap && in_loop_thread(self)) {

        ov_app_i_login_check_password(self, id, user, pass, true);

    } else if (!login_forward(self, ldap ? APP_MSG_LDAP : APP_MSG_LOGIN, socket, id,
                              user, pass)) {

        AppAsyncData adata = ov_app_i_async_unset(self->async, id);
        const bool pending = (NULL != adata.value);
        ov_app_i_async_data_clear(&adata);

        // (ended by the close of the connection, or a timeout, otherwise)
        if (pending)
            login_end_user(self, socket, connection, user, peer_ip,
                           LOGIN_NOT_CHECKED);
        goto failed;
    }

    request = ov_value_free(request);
    return;

failed:
    out = ov_value_api_create_error_response(
        request,
        OV_ERROR_CODE_PROCESSING_ERROR,
        OV_ERROR_DESC_PROCESSING_ERROR);

response:
    ov_app_send(self, socket, out);
error:
    ov_value_free(out);
    ov_value_free(data);
    ov_value_free(request);
    return;
}

/*----------------------------------------------------------------------------*/


bool ov_app_enable_login(ov_app *self){

    if (!self) goto error;

    if (self->config.events_in_loop) {
        ov_log_error("No login of users without threads.");
        goto error;
    }

    if (!ov_app_register_public(self,
        "login",
        self,
        cb_event_login)) goto error;

    if (!ov_app_register_public(self,
        "login_update",
        self,
        cb_event_login_update)) goto error;

    // the same for the web client of the vocs
    if (!ov_app_register_public(self,
        OV_VALUE_API_UPDATE_LOGIN,
        self,
        cb_event_login_update)) goto error;

    if (!ov_app_register_public(self,
        "login_request_mfa_challenge",
        self,
        ov_app_i_cb_event_login_request_mfa_challenge)) goto error;

    if (!ov_app_register_public(self,
        "login_register_mfa_credential",
        self,
        ov_app_i_cb_event_login_mfa_credential)) goto error;

    if (!ov_app_register_public(self,
        "login_request_mfa_login",
        self,
        ov_app_i_cb_event_login_request_mfa_login)) goto error;

    if (!ov_app_register_public(self,
        "login_perform_mfa_login",
        self,
        ov_app_i_cb_event_login_perform_mfa_login)) goto error;

    // the events of the login only, until logged in
    ov_app_i_require_login(self);
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_app_is_authenticated(ov_app *self, int socket){

    if (!self) return false;

    ov_value *data = ov_app_i_login_get(self, socket);
    bool result = data && ov_app_i_data_is_authenticated(self, data);
    ov_value_free(data);
    return result;
}



char *ov_app_get_user(ov_app *self, int socket){

    if (!self) return NULL;

    char *out = NULL;
    ov_value *data = ov_app_i_login_get(self, socket);

    if (data && ov_app_i_data_is_authenticated(self, data)) {

        const char *user =
            ov_value_get_string(ov_value_object_get(data, AUTH_KEY_USER));
        if (user) out = ov_string_dup(user);
    }

    ov_value_free(data);
    return out;
}

/*----------------------------------------------------------------------------*/

bool ov_app_logout(ov_app *self, int socket){

    if (!ov_app_cast(self)) return false;

    ov_value *data = NULL;
    bool ok = false;

    if (!lock(&self->connections.lock)) return false;

    ok = ov_app_i_may_change_unlocked(self, socket);
    if (ok) {
        const ov_value *existing =
            ov_dict_get(self->logins, (void *)(intptr_t)socket);
        if (existing) data = ov_value_clone(existing);
        ov_app_i_drop_from_unlocked(self->logins, socket);
    }

    unlock(&self->connections.lock);

    if (ok)
        ov_app_i_io_authenticated(self, socket,
                                ov_app_i_connection_id(self, socket), false);

    if (ok && data) {
        session_delete(
            self,
            ov_value_get_string(ov_value_object_get(data, "client")),
            ov_value_get_string(ov_value_object_get(data, AUTH_KEY_USER)));
    }

    ov_value_free(data);
    return ok;
}
