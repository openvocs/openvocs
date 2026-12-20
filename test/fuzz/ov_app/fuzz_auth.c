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
*/
#include "fuzz.h"

#include "../../../src/lib/ov_app/src/ov_app_internal.h"

#include <stdlib.h>
#include <string.h>

static ov_app *g_app = NULL;
static ov_event_loop *g_loop = NULL;
static ov_vocs_db *g_db = NULL;

static void init_app_fixture(void) {

    if (g_app)
        return;

    g_loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 64, .max.timers = 64});
    g_db = ov_vocs_db_create((ov_vocs_db_config){0});
    if (g_db) {
        ov_vocs_db_create_entity(g_db, OV_VOCS_DB_DOMAIN, "fuzz.example",
                                 OV_VOCS_DB_SCOPE_DOMAIN, NULL);
        ov_vocs_db_create_entity(g_db, OV_VOCS_DB_USER, "alice",
                                 OV_VOCS_DB_SCOPE_DOMAIN, "fuzz.example");
        ov_vocs_db_create_entity(g_db, OV_VOCS_DB_ROLE, "admin",
                                 OV_VOCS_DB_SCOPE_DOMAIN, "fuzz.example");
    }

    g_app = calloc(1, sizeof(ov_app));
    if (!g_app)
        return;

    g_app->magic_bytes = MAGIC_BYTES;
    g_app->config.loop = g_loop;
    g_app->config.db = g_db;
    g_app->config.mfa = true;
    g_app->config.limits.threadlock_timeout_usec = 1000000;
    snprintf(g_app->config.name, sizeof(g_app->config.name), "fuzz_app");

    g_app->auth = ov_auth_create((ov_auth_config){
        .loop = g_loop,
        .db = g_db,
    });

    ov_thread_lock_init(&g_app->connections.lock, 1000000);
    g_app->connections.lock_init = true;

    ov_dict_config ccfg = ov_dict_intptr_key_config(64);
    ccfg.value.data_function.free = ov_app_i_connection_removed;
    g_app->connections.dict = ov_dict_create(ccfg);

    ov_thread_lock_init(&g_app->events.lock, 1000000);
    g_app->events.lock_init = true;
    g_app->events.dict = ov_dict_create(ov_dict_string_key_config(64));

    g_app->clients = ov_app_i_create_value_socket_dict();
    g_app->logins = ov_app_i_create_value_socket_dict();

    ov_auth_throttle_config tcfg = ov_auth_throttle_config_default();
    tcfg.max_entries_per_bucket = 32;
    g_app->throttle = ov_auth_throttle_create(tcfg);

    g_app->async = ov_app_i_async_store_create(g_loop, 1000000);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();
    init_app_fixture();

    if (!g_app || size < 2 || size > 4096)
        return 0;

    uint8_t mode = data[0];
    ov_value *json = ov_value_json_parse(
        (const char *)(data + 1), size - 1, ov_value_config_default(), NULL);
    if (!json)
        return 0;

    const int sock = 42;
    Connection *conn =
        ov_app_i_connection_create(g_app, sock, 1, "fuzz.example");
    if (conn) {
        snprintf(conn->peer_ip, sizeof(conn->peer_ip), "127.0.0.1");
        if (ov_thread_lock_lock(&g_app->connections.lock)) {
            if (!ov_dict_set(g_app->connections.dict, (void *)(intptr_t)sock,
                             conn, NULL)) {
                ov_app_i_connection_free(conn);
                conn = NULL;
            }
            ov_thread_lock_unlock(&g_app->connections.lock);
        } else {
            ov_app_i_connection_free(conn);
            conn = NULL;
        }
    }

    if (!conn) {
        ov_value_free(json);
        return 0;
    }

    /* Seed optional password-authenticated state to reach post-password MFA
     * challenge/registration/login verification code paths. */
    if (mode & 0x01) {
        ov_value *login = ov_value_object();
        ov_value_object_set(login, AUTH_KEY_USER, ov_value_string("alice"));
        ov_value_object_set(login, AUTH_KEY_PASSWORD, ov_value_true());
        ov_app_i_login_set(g_app, sock, &login);
        ov_value_free(login);
    }

    /* Exercise real ov_app MFA & authentication state-machine dispatchers */
    switch ((mode >> 1) & 0x07) {
    case 0:
        ov_app_i_cb_event_login_request_mfa_challenge(
            g_app, "login_request_mfa_challenge", sock, json);
        break;
    case 1:
        ov_app_i_cb_event_login_mfa_credential(
            g_app, "login_mfa_credential", sock, json);
        break;
    case 2:
        ov_app_i_cb_event_login_request_mfa_login(
            g_app, "login_request_mfa_login", sock, json);
        break;
    case 3:
        ov_app_i_cb_event_login_perform_mfa_login(
            g_app, "login_perform_mfa_login", sock, json);
        break;
    case 4: {
        ov_value *chal = ov_value_object();
        ov_value_object_set(chal, "challenge",
                            ov_value_string("fuzz_challenge_token"));
        ov_app_i_auth_store_challenge(g_app, sock, chal, MFA_TYPE_GET);
        ov_value_free(chal);
        const ov_value *param = ov_value_api_get_parameter(json);
        (void)ov_app_i_auth_consume_challenge(
            g_app, sock, param ? param : json, MFA_TYPE_GET);
        break;
    }
    case 5: {
        char *reg_user = ov_app_i_auth_user_may_register(g_app, sock, json);
        free(reg_user);
        break;
    }
    case 6: {
        (void)ov_app_i_data_is_authenticated(g_app, json);
        (void)ov_app_is_authenticated(g_app, sock);
        char *u = ov_app_get_user(g_app, sock);
        free(u);
        char *d = ov_app_get_domain(g_app, sock);
        free(d);
        ov_auth_config acfg = ov_auth_config_from_value(json);
        (void)acfg;
        break;
    }
    default:
        (void)ov_app_i_auth_throttle_is_blocked(g_app, sock, "alice");
        ov_app_i_auth_throttle_record_failure(g_app, sock, "alice");
        ov_app_i_send_auth_error(g_app, sock, json);
        break;
    }

    /* Reset per-socket state and throttle buckets so memory remains bounded
     * and post-throttle MFA code paths stay reachable across fuzz runs. */
    ov_app_i_drop_socket_data(g_app, sock);
    if (g_app->throttle) {
        ov_auth_throttle_free(g_app->throttle);
        ov_auth_throttle_config tcfg = ov_auth_throttle_config_default();
        tcfg.max_entries_per_bucket = 32;
        g_app->throttle = ov_auth_throttle_create(tcfg);
    }
    if (ov_thread_lock_lock(&g_app->connections.lock)) {
        ov_dict_del(g_app->connections.dict, (void *)(intptr_t)sock);
        ov_thread_lock_unlock(&g_app->connections.lock);
    }

    ov_value_free(json);
    return 0;
}
