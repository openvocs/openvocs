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
        @file           ov_vocs_db_persistance_ldap.c
        @author         Markus

        @date           2022-07-26

        Async LDAP worker thread loop delegating directory fetch and domain
        merge to the unified ov_ldap_import module.

        ------------------------------------------------------------------------
*/
#include "ov_vocs_db_internal.h"
#include "ov_vocs_db_persistance_internal.h"

#include <ov_ldap/ov_ldap_import.h>

/*----------------------------------------------------------------------------*/

static ov_thread_message *thread_message_ldap_free(ov_thread_message *msg) {

    if (!msg || (msg->type != IMPL_MESSAGE_LDAP))
        return msg;

    struct thread_message_ldap *m = (struct thread_message_ldap *)msg;

    m->public.json_message = ov_value_free(m->public.json_message);
    m->users = ov_value_free(m->users);
    m->roles = ov_value_free(m->roles);
    m->uuid = ov_data_pointer_free(m->uuid);
    m->key = ov_data_pointer_free(m->key);

    /* the bind password is not left in freed memory */
    wipe(m->config.pass, sizeof(m->config.pass));

    if (m->owner)
        atomic_fetch_sub(&m->owner->ldap_in_flight, 1);

    free(m);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static struct thread_message_ldap *
thread_message_ldap_create(const ov_vocs_db_persistance *self,
                           const ov_ldap_config *config, const char *uuid) {

    struct thread_message_ldap *msg =
        calloc(1, sizeof(struct thread_message_ldap));
    if (!msg)
        goto error;

    msg->public.magic_bytes = OV_THREAD_MESSAGE_MAGIC_BYTES;
    msg->public.type = IMPL_MESSAGE_LDAP;
    msg->public.free = thread_message_ldap_free;

    msg->config = *config;
    msg->timeout_usec = self->config.timeout.ldap_request_usec;
    msg->fetch_users = self->fetch.users;
    msg->fetch_roles = self->fetch.roles;

    if (uuid) {
        msg->uuid = strdup(uuid);
        if (!msg->uuid)
            goto error;
    }

    return msg;
error:
    if (msg)
        thread_message_ldap_free(&msg->public);
    return NULL;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      LDAP I/O (delegated to ov_ldap_import)
 *
 *      ------------------------------------------------------------------------
 */

ov_value *ov_vocs_db_persistance_i_ldap_fetch_users(
    const ov_ldap_config *config, uint64_t timeout_usec) {

    return ov_ldap_import_fetch_users(config, timeout_usec, ov_vocs_db_valid_id);
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_persistance_i_ldap_fetch_roles(
    const ov_ldap_config *config, uint64_t timeout_usec) {

    return ov_ldap_import_fetch_roles(config, timeout_usec, ov_vocs_db_valid_id);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      LDAP RESULT (applied by the thread of the event loop)
 *
 *      ------------------------------------------------------------------------
 */

static bool apply_ldap_result(ov_vocs_db_persistance *self,
                              const char *domain_id, const ov_value *users,
                              const ov_value *roles) {

    bool locked = false;
    bool db_entered = false;
    ov_vocs_db *db = NULL;
    ov_value *auth = NULL;
    ov_value *users_copy = NULL;
    ov_value *roles_copy = NULL;

    if (!self || !domain_id)
        goto error;

    if (self->ref_lock_init) {
        pthread_mutex_lock(&self->ref_lock);
        db = self->config.db;
        if (db) {
            self->active_db_ops++;
            db_entered = true;
        }
        pthread_mutex_unlock(&self->ref_lock);
    } else {
        db = self->config.db;
    }

    if (!db)
        goto error;

    if (!users && !roles)
        goto done_noop;

    // whatever is changed between eject and inject would be lost
    locked = ov_vocs_db_lock(db);
    if (!locked)
        goto error;

    auth = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    if (!auth)
        goto error;

    ov_value *domain = ov_value_object_get(auth, domain_id);
    if (!domain) {
        ov_log_error("LDAP import for unknown domain %s", domain_id);
        goto error;
    }

    if (users) {
        if (!ov_value_copy((void **)&users_copy, users))
            goto error;
        if (!ov_vocs_db_i_ldap_filter_users(db, domain_id, users_copy))
            goto error;
        if (!ov_ldap_import_merge_users(domain, users_copy, false))
            goto error;
    }

    if (roles) {
        if (!ov_value_copy((void **)&roles_copy, roles))
            goto error;
        if (!ov_vocs_db_i_ldap_filter_roles(db, domain_id, domain, roles_copy))
            goto error;
        if (!ov_ldap_import_merge_roles(domain, roles_copy, false))
            goto error;
    }

    /* inject takes auth on success only */
    if (!ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, auth))
        goto error;

    ov_vocs_db_unlock(db);
    ov_value_free(users_copy);
    ov_value_free(roles_copy);

done_noop:
    if (db_entered) {
        pthread_mutex_lock(&self->ref_lock);
        if (self->active_db_ops > 0)
            self->active_db_ops--;
        if (0 == self->active_db_ops)
            pthread_cond_broadcast(&self->ref_cond);
        pthread_mutex_unlock(&self->ref_lock);
    }
    return true;
error:
    if (locked)
        ov_vocs_db_unlock(db);
    if (db_entered) {
        pthread_mutex_lock(&self->ref_lock);
        if (self->active_db_ops > 0)
            self->active_db_ops--;
        if (0 == self->active_db_ops)
            pthread_cond_broadcast(&self->ref_cond);
        pthread_mutex_unlock(&self->ref_lock);
    }
    ov_value_free(users_copy);
    ov_value_free(roles_copy);
    ov_value_free(auth);
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      THREAD LOOP
 *
 *      ------------------------------------------------------------------------
 */

static bool send_to_loop(ov_thread_loop *loop, ov_thread_message *msg) {

    for (int tries = 0; tries < 10; tries++) {

        if (ov_thread_loop_send_message(loop, msg, OV_RECEIVER_EVENT_LOOP))
            return true;

        usleep(10000);
    }

    ov_log_error("Failed to pass LDAP import result to the loop");
    return false;
}

/*----------------------------------------------------------------------------*/

static void save_import(ov_vocs_db_persistance *self,
                        struct thread_message_ldap *m) {

    /* Not saved (locked or not written): marked as a change not saved yet, a
     * later snapshot saves it. Unmarked, the import was in memory only,
     * without snapshots of auth until the next change of auth. */
    if (ov_vocs_db_persistance_i_save_auth(self)) return;

    ov_log_error("LDAP import applied, but not saved");
    m->error_code = OV_ERROR_CODE_PROCESSING_ERROR;
    m->error_message = "failed to save LDAP import.";
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_persistance_i_handle_in_thread(ov_thread_loop *loop,
                                               ov_thread_message *msg) {

    if (!loop || !msg)
        goto error;

    if (msg->type != IMPL_MESSAGE_LDAP)
        goto error;

    /* Only the LDAP I/O is done here, with what the message contains.
     * The DB is changed by the thread of the event loop
     * (ov_vocs_db_persistance_i_handle_in_loop). */

    struct thread_message_ldap *m = (struct thread_message_ldap *)msg;

    if (m->applied) {

        save_import(ov_vocs_db_persistance_cast(ov_thread_loop_get_data(loop)),
                    m);

        if (!send_to_loop(loop, msg))
            goto error;

        return true;
    }

    if (m->fetch_users) {

        m->users = m->fetch_users(&m->config, m->timeout_usec);

        if (!m->users) {
            ov_log_error("Failed to import LDAP users from %s", m->config.host);
            m->error_code = OV_ERROR_CODE_PROCESSING_ERROR;
            m->error_message = "failed to update users.";
        }
    }

    if ((0 == m->error_code) && m->config.roles && m->fetch_roles) {

        m->roles = m->fetch_roles(&m->config, m->timeout_usec);

        if (!m->roles) {
            ov_log_error("Failed to import LDAP roles from %s", m->config.host);
            m->error_code = OV_ERROR_CODE_PROCESSING_ERROR;
            m->error_message = "failed to update roles.";

            // the members as the users are spelled, see ov_ldap_import_fetch
        } else if (m->users &&
                   !ov_ldap_import_map_members(m->roles, m->users)) {

            ov_log_error("Failed to map the members of LDAP roles from %s",
                         m->config.host);
            m->error_code = OV_ERROR_CODE_PROCESSING_ERROR;
            m->error_message = "failed to update roles.";
        }
    }

    if (0 != m->error_code) {
        m->users = ov_value_free(m->users);
        m->roles = ov_value_free(m->roles);
    }

    wipe(m->config.pass, sizeof(m->config.pass));

    if (!send_to_loop(loop, msg))
        goto error;

    return true;
error:
    ov_thread_message_free(msg);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_persistance_i_handle_in_loop(ov_thread_loop *loop,
                                             ov_thread_message *msg) {

    ov_vocs_db_persistance *self = NULL;

    if (!loop || !msg)
        goto error;

    self = ov_vocs_db_persistance_cast(ov_thread_loop_get_data(loop));

    if (!self || (msg->type != IMPL_MESSAGE_LDAP))
        goto error;

    struct thread_message_ldap *m = (struct thread_message_ldap *)msg;

    if ((0 == m->error_code) && !m->applied) {

        if (!apply_ldap_result(self, m->config.domain, m->users, m->roles)) {

            ov_log_error("Failed to apply LDAP import to domain %s",
                         m->config.domain);
            m->error_code = OV_ERROR_CODE_PROCESSING_ERROR;
            m->error_message = "failed to apply LDAP import.";

        } else if (m->users || m->roles) {

            /* Each file is synced, for each user and role: not within the
             * event loop. The requester is answered afterwards. Marked as
             * not saved until then, see ov_vocs_db_persistance_free. */
            ov_vocs_db_persistance_i_set_auth_dirty(self, true);
            m->applied = true;

            if (ov_thread_loop_send_message(loop, msg, OV_RECEIVER_THREAD))
                return true;

            save_import(self, m);
        }
    }

    ov_callback cb = {0};
    char *uuid_copy = NULL;
    uint64_t err_code = m->error_code;
    const char *err_msg = m->error_message;

    if (m->uuid && m->key) {
        cb = ov_callback_registry_unregister(self->callbacks, m->key);
        if (cb.function)
            uuid_copy = ov_string_dup(m->uuid);
    }

    /* Free msg (decrementing self->ldap_in_flight) BEFORE invoking the user
     * callback so a re-entrant ov_vocs_db_persistance_free(self) inside the
     * callback cannot cause UAF on m->owner->ldap_in_flight. */
    ov_thread_message_free(msg);

    if (cb.function && uuid_copy) {

        void (*function)(void *, const char *, ov_result) = cb.function;

        function(cb.userdata, uuid_copy,
                 (ov_result){.error_code = err_code,
                             .message = (char *)err_msg});
    }

    ov_data_pointer_free(uuid_copy);
    return true;
error:
    ov_thread_message_free(msg);
    return false;
}

/*----------------------------------------------------------------------------*/

void ov_vocs_db_persistance_i_ldap_timeout(void *userdata, const char *key,
                                           ov_callback cb) {

    UNUSED(userdata);

    if (!key || !cb.function)
        return;

    // the uuid of the requester follows the number (IMPL_LDAP_KEY_FORMAT)
    const char *uuid = strchr(key, ':');
    uuid = uuid ? uuid + 1 : key;

    /* The timeout runs from the request on, a request queued behind others
     * may outlive it. Its result is answered to nobody then (the callback
     * is gone): the requester is told now, instead of waiting for good. */
    ov_log_error("LDAP import %s timed out", uuid);

    void (*function)(void *, const char *, ov_result) = cb.function;

    function(cb.userdata, uuid,
             (ov_result){.error_code = OV_ERROR_TIMEOUT,
                         .message = "LDAP import timed out, it may be "
                                    "applied still."});
}

/*----------------------------------------------------------------------------*/

static bool send_ldap_request(ov_vocs_db_persistance *self,
                              const ov_ldap_config *config, const char *uuid,
                              void *userdata,
                              void (*callback)(void *userdata, const char *uuid,
                                               ov_result result)) {

    struct thread_message_ldap *msg = NULL;
    bool registered = false;

    if (!ov_vocs_db_persistance_cast(self) || !config)
        goto error;

    if (callback && !uuid)
        goto error;

    if (!ov_ldap_import_config_is_valid(config, true, IMPL_MAX_TIMEOUT_USEC))
        goto error;

    if (atomic_fetch_add(&self->ldap_in_flight, 1) >= IMPL_LDAP_IN_FLIGHT_MAX) {
        atomic_fetch_sub(&self->ldap_in_flight, 1);
        ov_log_error("LDAP import queue full (%u in flight)",
                     (unsigned)IMPL_LDAP_IN_FLIGHT_MAX);
        goto error;
    }

    msg = thread_message_ldap_create(self, config, uuid);
    if (!msg) {
        atomic_fetch_sub(&self->ldap_in_flight, 1);
        goto error;
    }
    msg->owner = self;

    if (uuid && callback) {

        /* Each request has a key of its own: a request with the uuid of
         * one pending (or timed out) gets its own result */
        uint64_t number = atomic_fetch_add(&self->ldap_requests, 1);
        int len = snprintf(NULL, 0, IMPL_LDAP_KEY_FORMAT, number, uuid);
        if (len < 0)
            goto error;

        msg->key = calloc(1, (size_t)len + 1);
        if (!msg->key ||
            (len != snprintf(msg->key, (size_t)len + 1, IMPL_LDAP_KEY_FORMAT,
                             number, uuid)))
            goto error;

        ov_callback cb =
            (ov_callback){.userdata = userdata, .function = callback};

        uint64_t timeout = 2 * self->config.timeout.ldap_request_usec +
                           self->fetch.callback_slack_usec;

        /* registered before the message is sent, the result may be back
         * before send returns */
        if (!ov_callback_registry_register(self->callbacks, msg->key, cb,
                                           timeout))
            goto error;

        registered = true;
    }

    if (!ov_thread_loop_send_message(self->thread_loop, &msg->public,
                                     OV_RECEIVER_THREAD)) {

        /* the message is still ours */
        goto error;
    }

    return true;
error:
    if (registered && msg)
        ov_callback_registry_unregister(self->callbacks, msg->key);
    if (msg)
        thread_message_ldap_free(&msg->public);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool copy_string(char *dest, size_t size, const char *src) {

    if (!src)
        return false;

    size_t len = strnlen(src, size);
    if (len >= size)
        return false;

    memcpy(dest, src, len);
    dest[len] = 0;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_persistance_ldap_user_import(
    ov_vocs_db_persistance *self, const char *host, const char *base,
    const char *user, const char *pass, const char *domain, const char *uuid,
    void *userdata,
    void (*callback)(void *userdata, const char *uuid, ov_result result)) {

    bool result = false;

    ov_ldap_config *config = calloc(1, sizeof(ov_ldap_config));
    if (!config)
        goto done;

    if (!self || !host || !base || !user || !pass || !domain)
        goto done;

    /* No TLS settings are given with this function, the default of
     * ov_ldap applies: StartTLS with the CA defaults of the library. */
    config->tls.mode = OV_LDAP_TLS_START;
    config->roles = false;

    if (!copy_string(config->host, sizeof(config->host), host) ||
        !copy_string(config->user_dn_tree, sizeof(config->user_dn_tree),
                     base) ||
        !copy_string(config->user, sizeof(config->user), user) ||
        !copy_string(config->pass, sizeof(config->pass), pass) ||
        !copy_string(config->domain, sizeof(config->domain), domain))
        goto done;

    result = send_ldap_request(self, config, uuid, userdata, callback);

done:
    if (config) {
        wipe(config->pass, sizeof(config->pass));
        free(config);
    }
    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_persistance_ldap_import(
    ov_vocs_db_persistance *self, ov_ldap_config config, const char *uuid,
    void *userdata,
    void (*callback)(void *userdata, const char *uuid, ov_result result)) {

    bool result = send_ldap_request(self, &config, uuid, userdata, callback);
    wipe(config.pass, sizeof(config.pass));
    return result;
}
